# Browser Graphics Parity Audit: Emscripten WebGPU & Proposed WebGL2 Fallback

> [!IMPORTANT]
> **Repository Status**: The Emscripten browser target (`webgpu` preset in `CMakePresets.json:354-382`) currently builds **Zero Hour (`z_generals` / `GeneralsXZH`) only**, backed exclusively by `Core/Drivers/Graphics/WebGPU/`. **Zero WebGL / WebGL2 code exists anywhere in the repository today** (`cmake/graphics-options.cmake:86-88` explicitly disables `SAGE_GFX_OPENGL` on Emscripten). Part B below provides a verified feasibility analysis and architecture blueprint for adding `Core/Drivers/Graphics/WebGL/`.

---

## PART A: Existing Emscripten WebGPU Backend (`Core/Drivers/Graphics/WebGPU/`)

### A.1 Executive Summary — Active Spec Bugs & Architecture Gaps

While `WebGPUBackend` was the prototype from which `D3D8Frontend` was extracted, all four desktop native backends (`D3D11`, `Vulkan`, `Metal`, `OpenGL`) have surpassed it by implementing the GPU FFP fast path (`supportsGpuFixedFunction = true`) and `D3DTOP_DOTPRODUCT3`. Worse, `WebGPUBackend` currently ships several **active WebGPU spec validation violations**:

| Severity | Finding | Exact Citation |
|---|---|---|
| **P0 — Spec Violation (BC Tail Mips)** | `uploadTextureMip()` passes `{ width, height, 1 }` instead of block-aligned multiples of 4 (`(w+3)&~3`, `(h+3)&~3`) — `2x2`/`1x1` tail mips fail validation and stay black. Unnecessary 256-byte row-padding allocs also run on every mip. | `WebGPUBackend.cpp:763, 844-878` |
| **P0 — Spec Violation (MSAA + Custom RT)** | When `sampleCount == 4`, binding a 1× custom color RT with `useDefaultDepth == true` pairs a 1× color view with the **4× MSAA `m_depthView`** -> render pass validation failure. `m_multisampleTexture` allocation failure is also unchecked. | `WebGPUBackend.cpp:542, 638, 695, 943-975` |
| **P0 — Spec Violation (Sampler Anisotropy)** | Sets `maxAnisotropy > 1` while `mipmapFilter == Nearest` (`mipFilter != Linear`), violating WebGPU's requirement that all 3 filters be `Linear` whenever `maxAnisotropy > 1`. | `WebGPUBackend.cpp:1083-1099` |
| **P0 — Spec Violation (Sampled Depth)** | Sampled `Depth24PlusStencil8` textures use a `DepthOnly` view bound against a `Float` + `Filtering` bind group layout, failing validation. | `WebGPUBackend.cpp:450-455, 794-805` |
| **P0 — Clear Bug (Shared `m_frameLoaded`)** | Single `m_frameLoaded` is shared across the swapchain and custom RTs — an early offscreen pass flips `m_frameLoaded = true`, causing subsequent first swapchain loads to read uninitialized contents. | `WebGPUBackend.cpp:977-979, 1015` |
| **P0 — Missing `DOTPRODUCT3` (op 24)** | WGSL `combine_color` omits `case 24u` (`D3DTOP_DOTPRODUCT3`), falling through to multiply — unlike all 4 desktop RHI backends. | `WebGPUBackend.cpp:298-322` |
| **P1 — 100% CPU Vertex T&L (`supportsGpuFixedFunction = false`)** | No GPU buffers or WGSL FFP VS exist. Every draw runs full CPU `convertVertex()` in single-threaded WASM, triples vertex copies across JS/Dawn, and reserves **114 MiB GPU + ~114 MiB CPU vectors** inside a fixed **2 GiB** heap. | `WebGPUBackend.cpp:46-48, 92, 155-180, 494-516`, `cmake/webgpu.cmake:22-25` |
| **P1 — Lifecycle / Device Lost / Coupling** | Missing `deviceLostCallbackInfo`; `Outdated`/`Lost` surfaces never reconfigure (`resize()` skips same-size calls); no `HighPerformance` preference; blind sRGB `formats[0]`; `probe`/`shutdown`/`getLastError = nullptr`; hidden-tab `pumpWorker` wastes GPU submissions; `#ifdef SAGE_USE_WEBGPU` leaks in `WW3D2`. | Citations below |

---

### A.2 Capabilities, Adapter Discovery & Driver Hooks (`WebGPUBackend.cpp`, `WebGPUContext.cpp`, `WebGPUGraphicsDriver.cpp`)

1. **Unprobed Adapter Info & Limits (`WebGPUBackend.cpp:158-178`, `WebGPUContext.cpp:65-66, 183-195`)**:
   - Hardcodes `driverName = "WebGPU"`, `description = "Chrome WebGPU"`, `vendorId = 0`, `deviceId = 0`, `availableTextureMem = 256 MiB`, and `maxTextureSize = 8192` (`:163`). Never calls `wgpuAdapterGetInfo()` or `wgpuDeviceGetLimits()`.
   - `WGPURequestAdapterOptions` omits `powerPreference = WGPUPowerPreference_HighPerformance` (`WebGPUContext.cpp:65-66`).
   - Hardcodes only 6 display modes up to `1920x1080@60Hz` (`WebGPUBackend.cpp:170-178`, default `1024x768`) instead of inspecting `window.screen` / viewport size.
2. **Missing Driver Hooks (`WebGPUGraphicsDriver.cpp:56-61, 75-107`)**:
   - `probe = nullptr` (`:99`), `shutdown = nullptr` (`:102`), `getLastError = nullptr` (`:104`).
   - `preInit()` (`:56-61`) duplicates env vars already set in `SDL3Main.cpp:150-153`.
3. **Mipmap Upload Overhead & Validation (`WebGPUBackend.cpp:844-878`)**:
   - **BC Extent Rule**: `wgpuQueueWriteTexture` requires BC1–BC3 extents rounded up to multiples of 4 (`(w+3)&~3`), and `createTexture()` (`:763`) fails on non-multiple-of-4 mip-0 BC textures.
   - **Unnecessary Staging Allocations**: `uploadTextureMip()` allocates a 256-byte padded `std::vector<uint8_t>` (`:858-866`) for every mip even though `wgpuQueueWriteTexture` (unlike `copyBufferToTexture`) has **no 256-byte `bytesPerRow` alignment requirement**.

---

### A.3 GPU FFP Fast Path Gap & WASM Memory Footprint

1. **Current CPU Bottleneck (`D3D8Frontend.cpp:1813-2285`, `WebGPUBackend.cpp:1347-1417`)**:
   - `supportsGpuFixedFunction` defaults to `false` (`IGfxBackend.h:303`), forcing 100% of draws through `convertVertex()`: recalculating `worldView` determinants and inverse-transpose normal matrices *per vertex*, transforming every light *per vertex*, expanding strips/fans into 68-byte canonical vertices (1.9x–2.8x expansion), triple-copying (`m_scratchVertices -> frame.vertices -> wgpuQueueWriteBuffer`), and burning ~228 MiB across 3 upload frames (`3 * (32 + 4 + 2)` MiB GPU + CPU vectors) inside `-sINITIAL_MEMORY=2147483648` (`cmake/webgpu.cmake:22-25`).
   - Exceeding 32 MiB verts, 4 MiB indices, or 2 MiB uniforms (`8,192` draws at 256 B alignment) silently drops draws (`WebGPUBackend.cpp:1271, 1338, 1342`).
2. **What GPU FFP on WebGPU Requires**:
   - Override `createBuffer`, `destroyBuffer`, `updateBuffer`, and `drawGpuBuffers` in `WebGPUBackend`.
   - Round buffer sizes up to 4 bytes and pad 2-byte-aligned 16-bit IB partial updates (`D3D8Frontend.cpp:2478-2483`) using a shadow buffer because `wgpuQueueWriteBuffer` requires 4-byte-aligned `offset` and `size`.
   - Write WGSL `ffp_vertex_main` (respecting 16-byte struct alignment, WebGPU `[0, 1]` clip Z, no Y-flip, `.bgra` swizzle on `Unorm8x4` color, and binding a 64-byte slot-1 `Instance`/`0`-stride default buffer for absent FVF attributes).
   - Replace the 64-bit `m_pipelines` key (`WebGPUBackend.cpp:1114-1132`, which also truncates `WGPUTextureFormat` to 5 bits at `:1121`) with a struct `PipelineKey` containing `GfxVertexLayout` and **`primitive.stripIndexFormat`** (mandatory in WebGPU for `LineStrip`/`TriangleStrip`, currently unset at `:1217`).
   - Use `wgpuRenderPassEncoderDrawIndexed(..., firstIndex = draw.indexStart, baseVertex = draw.baseVertex, 0)` to sidestep 2-byte IB binding offset issues.
   - Maintain per-frame fenced dynamic `Discard` buffer pools, persist `WGPUBindGroup` objects across frames instead of destroying them every 3 frames (`:735-740, 1311`), fix `uintptr_t` handle aliasing (`destroyTexture` at `:827-842` never invalidates `frame.bindGroups`), and deduplicate draw state (`SetPipeline`/`SetBindGroup`).

---

### A.4 Shaders, Combiner, Render Targets & WSI/Browser Gaps

- **Combiner & FFP (`WebGPUBackend.cpp:199-424`)**:
  - **Missing `D3DTOP_DOTPRODUCT3` (op 24)** (`:298-322`) — only backend missing it.
  - **Specular (`D3DRS_SPECULARENABLE`)**: `WebGPUBackend.cpp:275` still names the uniform slot `shader_padding0: u32` and never evaluates specular lighting/additive `COLOR1`.
  - **Shared Gaps**: 2D UV `(0, 1)` padding bug (`D3D8Frontend.cpp:2139`), missing `TCI_CAMERASPACENORMAL`/`REFLECTIONVECTOR`, missing `D3DTTFF_PROJECTED` (`uv0..3` are `vec2<f32>`), missing `D3DRS_ZBIAS` (though WebGPU `WGPUDepthStencilState` supports `depthBias`/`depthBiasSlopeScale` natively!), no `D3DRS_FILLMODE` (WebGPU core has no wireframe `polygonMode` — needs `LineList` index expansion or barycentric WGSL), no clip planes (requires FS `discard` for universal browser compat), missing `D3DTA_SPECULAR`/`TEMP` & `COLORARG0`/`ALPHAARG0`/`TEMP`, unconditional 4-texture sampling (`:373-376`), float alpha equality (`:358-369`), and all 7 `W3DPostProcess` shaders / `monochrome.pso` / `ps_1_1` saturation before fog missing.
- **Custom RT Format Bug (`:973`)**: Hardcodes `WGPUTextureFormat_RGBA8Unorm` for any custom RT instead of honoring `target.colorTexture`'s format; `:968` silently drops missing custom depth views; `Clear()` ignores `D3DRECT`s.
- **WSI, Main Loop, Device Lost & Screenshots**:
  - `WebGPUContext::onAdapterRequest()` (`WebGPUContext.cpp:183-195`) never sets `deviceLostCallbackInfo`.
  - `beginPass()` (`:928-933`) returns `false` on `Outdated`/`Lost` surfaces without reconfiguring, and `WebGPUContext::resize()` (`:118-120`) skips reconfiguration when dimensions match.
  - `WebGPUContext.cpp:226` picks `capabilities.formats[0]` blindly without guarding against `-srgb` formats (which would double-gamma-wash).
  - `SDL3GameEngine.cpp:465-466`: `emscripten_set_main_loop_timing` after `simulate_infinite_loop = true` is unreachable dead code.
  - Hidden-tab `pumpWorker` (`web/src/main.ts:333-342`) triggers wasted WebGPU frames because `canSubmitFrame()` (`WebGPUBackend.cpp:641-649`) doesn't check `document.hidden`.
  - Screenshots fail (black CPU backbuffer); `WebGPUContext.cpp:227-234` also omits `WGPUTextureUsage_CopySrc`, and `wgpuBufferMapAsync` requires Asyncify `emscripten_sleep` or `canvas.toBlob()`.
  - `WebGPUGraphicsDriver.cpp:50, 92-93` disables resizing/HiDPI (`devicePixelRatio`).
- **Architectural Coupling & Missing Base Game**:
  - `WebGPUBrowserBridge.cpp` (LAN WebSockets, yield, MiniAudio suspend) is compiled inside `webgpu_context` (`Core/Drivers/Graphics/WebGPU/CMakeLists.txt:10`).
  - `cmake/webgpu.cmake:6-28` mixes generic Emscripten toolchain flags with `--use-port=emdawnwebgpu`.
  - `Core/Libraries/Source/WWVegas/WW3D2/animatedsoundmgr.cpp:43` and `soundrobj.h:38` leak `#ifdef SAGE_USE_WEBGPU` instead of `__EMSCRIPTEN__`.
  - `Generals/Code/Main/CMakeLists.txt` lacks Emscripten build/preload wiring (`web/src/main.ts` also hardcodes `GeneralsXZH`).

---

## PART B: WebGL2 Feasibility Analysis & Proposed Architecture (`Core/Drivers/Graphics/WebGL/`)

### B.1 Strategic Rationale & Browser Coverage
While WebGPU (`priority = 100`) works cleanly on modern Chrome/Edge desktops, WebGL2 (OpenGL ES 3.0) raises global browser compatibility to **~98%+** — covering Safari (macOS & iOS since Safari 15), Firefox across OSes, Linux browsers without working Vulkan, Android devices, and VMs/headless environments — with **100% synchronous initialization** (no Asyncify `requestAdapter` spin-wait).

### B.2 WebGL2 vs. Desktop OpenGL 3.3 Core Compatibility Delta

| Feature / API | Desktop `OpenGLBackend` (3.3 Core) | WebGL2 (`#version 300 es` / GLES 3.0) | Adaptation Required |
|---|---|---|---|
| **Shader Language** | `#version 330 core` (`GLShaders.cpp`) | `#version 300 es` + `precision highp float; precision highp int;` | Minimal: `std140` UBOs, `uintBitsToFloat`, `uvec4`, `mat4` are all core GLSL ES 3.00. |
| **`glDrawElementsBaseVertex`** | Used (`OpenGLBackend.cpp:1488, 1626`) | **Absent in WebGL2 core** (extension unavailable on Safari) | Emulate by adding `baseVertex * layout.stride` to `glVertexAttribPointer` byte offset (valid since `D3D8Frontend.cpp:2371` guarantees `baseVertex >= 0`). |
| **`glMapBufferRange`** | Used for rings & `UpdateBuffer` (`OpenGLBackend.cpp:878-900, 1471-1484`) | **Absent in WebGL2** | Replace with `glBufferData(size, nullptr, GL_STREAM_DRAW)` orphaning + `glBufferSubData()` (copies directly from WASM `HEAPU8`). |
| **BC / DXT Textures & Formats** | `GL_EXT_texture_compression_s3tc` + `GL_BGRA` | Optional `WEBGL_compressed_texture_s3tc` (~99% desktop; CPU DXT decode fallback on mobile); **no `GL_BGRA`** | No blocker: `D3D8Frontend.cpp:2825, 2843` already converts uncompressed textures to `RGBA8Unorm`! Tail mips (`1x1`/`2x2`) work natively in `compressedTexSubImage2D`. |
| **Anisotropic Filtering** | `GL_EXT_texture_filter_anisotropic` | Optional `EXT_texture_filter_anisotropic` (~98%+ browsers) | Query & apply via `glSamplerParameterf` (no WebGPU all-linear restriction). |
| **Wireframe (`D3DRS_FILLMODE`)** | `glPolygonMode` | **Absent in WebGL2 core** | Same `LineList` index expansion or barycentric FS emulation needed for WebGPU. |
| **MSAA 4x** | Multisample RBO + `glBlitFramebuffer` | Supported via `glRenderbufferStorageMultisample` offscreen FBO + `glBlitFramebuffer` to default FBO | Avoid fixed context-creation `antialias: true` so MSAA can toggle via `Reset()`. |
| **Depth / Readback** | `GL_DEPTH24_STENCIL8`, `glReadPixels` | Core `GL_DEPTH24_STENCIL8` (`GL_NEAREST` when sampled); **synchronous `glReadPixels`** | Screenshots are dramatically simpler than WebGPU `mapAsync` (only Y-flip needed). |
| **`<canvas>` Context Lock-In Hazard** | N/A | **CRITICAL**: Once `canvas.getContext("webgpu")` touches `#canvas`, `#canvas` can **never** create a `webgl2` context! | `WebGPU::probe()` must NEVER touch `#canvas`; `WebGPUContext::initialize()` must acquire an adapter before calling `wgpuInstanceCreateSurface("#canvas")` so `GraphicsDriverFactory` can cleanly cascade `WebGPU (100)` -> `WebGL2 (60)`. |

### B.3 Proposed File Layout & Prerequisite Decoupling

1. **Prerequisite Platform Split**:
   - Split `cmake/webgpu.cmake` into `cmake/emscripten.cmake` (shared WASM/Asyncify/IDBFS/heap flags), `cmake/webgpu.cmake` (`--use-port=emdawnwebgpu` + `SAGE_USE_WEBGPU`), and `cmake/webgl.cmake` (`-sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sFULL_ES3=1`).
   - Extract `WebGPUBrowserBridge.cpp` into a backend-neutral `core_emscripten_bridge` library.
   - Replace `#ifdef SAGE_USE_WEBGPU` in `animatedsoundmgr.cpp:43` and `soundrobj.h:38` with `#ifdef __EMSCRIPTEN__`.
2. **New Driver Structure (`Core/Drivers/Graphics/WebGL/`)**:
   - `CMakeLists.txt` (links `core_gfx_d3d8_frontend` privately onto `core_graphics_driver`).
   - `Include/WebGLGraphicsDriver.h`, `Include/WebGLBackend.h`, `Include/WebGLShaders.h`.
   - `Source/WebGLGraphicsDriver.cpp` (`id = "webgl2"`, `alias = "webgl"`, `defaultPriority = 60`, `probe()` via disposable canvas + `WEBGL_lose_context`, `getLastError()`).
   - `Source/WebGLBackend.cpp` (direct `<GLES3/gl3.h>`, `emscripten_webgl_create_context` on `#canvas` with `powerPreference = HIGH_PERFORMANCE`, `webglcontextlost`/`restored` callbacks, `supportsGpuFixedFunction = true`, aggressive GL state cache + 2 ring UBOs + `glBufferSubData`, MSAA 4x RBO resolve, `glReadPixels`).
   - `Source/WebGLShaders.cpp` (`#version 300 es` + `highp`, matching `OpenGL` std140 layout, `(u, v, 1.0, 0.0)` 2D padding fixed at day 1, `ZENABLE == FALSE` depth mask fixed at day 1, `DOTPRODUCT3` op 24 included).
3. **Frontend (`web/`) Updates**:
   - Update `web/src/main.ts:482` to check `("gpu" in navigator) || !!document.createElement("canvas").getContext("webgl2")` and support `?driver=webgpu|webgl2` -> `-graphicsDriver <id>`.
   - Update `web/src/ui.ts:29, 66` to display whichever runtime backend (`WebGPU` or `WebGL2`) initialized.

---

## PART C: Shared Infrastructure Ready & Cross-Backend Lessons Learned

> [!NOTE]
> **Shared Layer Already Complete**: `IGfxBackend.h`, `D3D8Frontend.cpp`, `D3D8FormatUtils.{h,cpp}`, and `D3D8ShaderIR.cpp` now supply `PixelShaderHandle` (`ps_1_0`–`ps_1_4`), `VertexShaderHandle` (`vs_1_0`–`vs_1_1`), zero-copy dynamic `mapBuffer()`/`unmapBuffer()` (note WebGPU keeps `nullptr` fallback due to staging ring model; native Metal/Vulkan/OpenGL can implement `mapBuffer` directly on persistently mapped/shared buffers), `supportsBgraTextures`, `supportsBumpEnvMap`, `GfxClearParams::rects`, `presentInterval`, `blendOp` / `fillMode` / `zBias` / `clipPlaneMask`, `mipLodBias` / `borderColor` / `Border`, `localViewer` / `clipPlanes` / `version`, `colorArg0` / `alphaArg0` / `texTransformFlags` / `bumpEnvMat` / `bumpEnvLum`, `isDeviceLost()`, `copyTexture()`, `readbackTexture()`, `setGammaRamp()`, `D3DCAPS8` updates, `DXT2`/`DXT4` un-premultiply, `V8U8`, granular dirty mips, and `StateBlock`s.

Key lessons learned from the D3D11 1:1 implementation to apply to `WebGPU` and `WebGL2`:
1. **Strict `*_COLOR` alpha blend prohibition**: WebGPU (just like D3D11) forbids `src-color` / `dst-color` in `blend.alpha` (`WebGPUBackend.cpp` must map `*_COLOR` alpha factors to `src-alpha` / `dst-alpha` variants for Fog-of-War multiplicative passes).
2. **FVF `Tex*Is2D` expansion & custom `vs_1_x` `fogEnable` gate**: When upgrading `WebGPU` to GPU FFP (`supportsGpuFixedFunction = true`) or building `WebGL2`, encode per-stage 2D UV flags from `GfxVertexLayout` rather than checking `coords.zw == (0, 1)`, and gate custom `vs_1_x` `oFog` output on `D3DRS_FOGENABLE`.
3. **Partial `Clear(pRects)`, `BGRA8` vs `RGBA8`, & MSAA copies**: WebGPU/WebGL2 clears affect the full attachment unless scissor-clipped via fullscreen quad passes (looping per `GfxRect` and bypassing gamma LUT). Never `copyTextureToTexture` / `glBlitFramebuffer` across mismatched formats (`BGRA8` vs `RGBA8`) or 1x vs 4x MSAA sample counts (`WebGPUBackend` should resolve or read from 1x `backbuffer`/resolved textures cleanly).
4. **Zero-length `normalize()` NaN guards & `BUMPENVMAP`**: WebGPU WGSL / WebGL2 GLSL ES 3.00 `normalize(vec3(0.0))` yields NaNs — guard vector lengths before dividing in specular/reflection calculations, and verify `createShaderModule` / `glCompileShader` across `ps_1_x`/`vs_1_x` variants in automated tests.

---

## PART D: Prioritized Roadmap (WebGPU + WebGL2)

> [!NOTE]
> **Implementation Status (`5eaa04daf` — Staged for Emscripten Build & Browser Validation)**: `WebGPUBackend` now implements the GPU fixed-function draw fast path (`supportsGpuFixedFunction = true`, `createBuffer`/`destroyBuffer`/`updateBuffer`/`drawGpuBuffers` with `m_ffpShader` + WGSL FFP vertex pipeline cache + versioned uniform skips), native `BGRA8` uploads (`supportsBgraTextures = true`), `D3DTOP_DOTPRODUCT3`, `Tex*Is2D` `(1,0)` UV padding, `TCI_*`, `D3DTTFF_PROJECTED`, specular lighting, `GfxBlendOp`, custom target formats, `depthTestEnable && depthWriteEnable`, and anisotropic `mipmapFilter = Linear`. Requires an Emscripten (`emcc`) build & browser verification; custom `ps_1_x`/`vs_1_x` WGSL translators, WSI/device-lost handling, and `WebGL2` fallback remain open below.

### P0 — Fix Active WebGPU Spec Violations & Regressions (`WebGPUBackend.cpp`, `WebGPUContext.cpp`)
- [ ] Block-align BC1–BC3 `writeTexture` extents (`(w+3)&~3`) and remove redundant 256-byte row-padding heap allocs (`WebGPUBackend.cpp`).
- [x] Enforce `mipmapFilter = Linear` when `anisotropic` is enabled and fix `depthWriteEnabled = state.depthTestEnable && state.depthWriteEnable`.
- [ ] Fix MSAA 4x depth + 1x custom color RT mismatch and check `m_multisampleTexture` allocation.
- [x] Honor custom RT color formats in `beginPass()`.
- [ ] Separate swapchain `m_swapchainLoaded` from custom RT clear tracking and fix sampled `Depth24PlusStencil8` bind group layout.
- [x] Add `case 24u` (`D3DTOP_DOTPRODUCT3`) to WGSL `combine_color`.
- [ ] Register `deviceLostCallbackInfo`, set `powerPreference = HighPerformance`, select non-sRGB `surfaceFormat`, and reconfigure surfaces on `Outdated`/`Lost` (`WebGPUContext.cpp`, `WebGPUBackend.cpp`).

### P1 — Browser Performance & Universal WebGL2 Coverage
- [x] Implement **GPU FFP fast path on WebGPU** (`supportsGpuFixedFunction = true`, `supportsBgraTextures = true`, WGSL `vertex_ffp_main`, vertex/index buffer pool w/ deferred retirement, FFP pipeline cache, and versioned VS uniform skip).
- [ ] Shrink remaining 114 MiB canonical WASM rings (canonical fallback now handles custom `vs_1_x` only), convert `PipelineKey` to full struct hash + `stripIndexFormat`, and add `draw` state caching.
- [ ] Decouple `cmake/emscripten.cmake` + `core_emscripten_bridge`, fix `WW3D2` `SAGE_USE_WEBGPU` guards, and implement **`Core/Drivers/Graphics/WebGL/` (`WebGL2`, priority 60)** with non-destructive `WebGPU::probe()` -> `WebGL::probe()` auto-cascade.

### P2/P3 — Cross-Backend 1:1 Parity & Base Game Emscripten Build
- [x] Inherit FFP GPU upgrades (`Tex*Is2D` 2D UVs, specular highlights, `TCI_*` & `D3DTTFF_PROJECTED`, `GfxBlendOp`, plus shared `D3D8Frontend` `*UP` & `TriangleFan` GPU routing).
- [ ] Add `ps_1_x` / `vs_1_x` WGSL translators (`W3DPostProcess`), `depthBias`, wireframe emulation, `readbackTexture` (plus `CopySrc` on WebGPU surface), gamma LUT, hidden-tab gating, `devicePixelRatio` HiDPI support, and Emscripten CMake/`web/` support for `Generals` (`g_generals`).
