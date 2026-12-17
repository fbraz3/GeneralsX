# Native OpenGL 3.3 Core Backend Parity Audit (`Core/Drivers/Graphics/OpenGL/`)

> [!NOTE]
> **Target Platform & Priority**: Linux low-end hardware compatibility fallback (`id = "opengl"`, `alias = "gl"`, `defaultPriority = 40`, `OpenGLGraphicsDriver.cpp:110-124`), behind `Vulkan` (`100`) and `DXVK` (`80`); opt-in on Windows and macOS (explicitly blocked on Emscripten at `cmake/graphics-options.cmake:86-88`). Uses OpenGL 3.3 Core with dynamic GL function loading (`GLFunctions.h/.cpp`).

---

## 1. Highest-Impact Parity Gaps vs. `DXVK` / Native D3D8

| Severity | Finding | Exact Citation |
|---|---|---|
| **P0 — Depth Write Corruption** | `D3DRS_ZENABLE == FALSE` enables `GL_DEPTH_TEST` with `GL_ALWAYS` and still writes depth when `D3DRS_ZWRITEENABLE == TRUE` (default), corrupting the Z-buffer on UI/HUD/skybox draws. | `OpenGLBackend.cpp:1267-1280`, `D3D8Frontend.cpp:1569-1570` |
| **P0 — Frozen 2D UV Animations** | `computeStageUV()` pads passthrough 2D UVs as `coords.zw = vec2(0.0, 1.0)` instead of `(1.0, 0.0)`, zeroing out row-2 (`_31/_32`) translations from `LinearOffset` / `Grid` texture mappers and stripping 3D/4D UVs. | `GLShaders.cpp:162-163`, `D3D8Frontend.cpp:2139`, `mapper.cpp:181-184, 261-262` |
| **P0 — `W3DPostProcess` & Shaders Broken** | Only 4 hardcoded `ps_1_1` terrain/road modes exist; all 7 `W3DPostProcess` shaders (Bloom/HDR/FXAA), `monochrome.pso`, `W3DWater::reflectionShaderBytecode`, and `ps_1_4` fail `CreatePixelShader`. | `D3D8ShaderIR.cpp:155-299`, `GLShaders.cpp:457-482`, `W3DPostProcess.cpp:140-159` |
| **P0 — Screenshots & Smudges Black** | `glReadPixels` is not even loaded in `GLFunctions.h/.cpp`; `GetFrontBuffer()` returns `D3DERR_INVALIDCALL`; `CopyRects()` only copies CPU shadow memory. | `D3D8Frontend.cpp:416, 942-974`, `dx8wrapper.cpp:3544` |
| **P1 — Broken Pre-Device Caps & Missing `probe`** | `initializeAdapter()` never creates a GL probe context, returning dummy `maxTextureSize=4096`, `supportsBCCompression=false`, `vendorId/deviceId=0`; `probe = nullptr`. | `OpenGLBackend.cpp:234-248, 362-384`, `OpenGLGraphicsDriver.cpp:124` |
| **P1 — Hardcoded VSync OFF, Resize Drift & Minimize Spin** | Forces `SDL_GL_SetSwapInterval(0)` contradicting `preferImmediatePresent = false`; framebuffer size lags 1 frame on resize; `canSubmitFrame = nullptr` renders/swaps while minimized; no HiDPI flag. | `OpenGLBackend.cpp:353, 939-954, 1655`, `OpenGLGraphicsDriver.cpp:58, 116-117, 128` |
| **P1 — `Clear()` Outside Viewport & Offscreen Depth Bugs** | `Clear()` disables `GL_SCISSOR_TEST` and wipes the entire attachment; offscreen FBO unconditionally allocates/reuses a single `m_offscreenDepthRBO` ignoring `useDefaultDepth` and interleaving RT sizes. | `OpenGLBackend.cpp:918-937, 1014-1091` |
| **P1 — `XYZRHW`, Specular, TexGen, `PROJECTED`, `ZBIAS`, Wireframe, MSAA, Sampler `mipDisable`** | `XYZRHW` drops `rhw`; specular unused; missing `TCI_NORMAL`/`REFLECTION` & `PROJECTED`; missing `ZBIAS`/`FILLMODE`/`BLENDOP`/clip planes/border/`LODBias`; `mipDisable` ignores `GL_TEXTURE_MIN_LOD`; no MSAA 4x; no gamma ramp. | Citations below |
| **P2 — Frame Ring Orphaning & VAO Churn** | Unconditionally orphans ~8.7 MB/frame in `present()`; maps/unmaps UBO/draw rings on every draw; dynamic VB update unnecessarily invalidates `m_ffpAttribsValid`; single shared `m_ffpVAO` churns 8 attribs per draw. | `OpenGLBackend.cpp:51-54, 142, 865-914, 1211-1219, 1433-1486, 1662-1675` |

---

## 2. Capabilities, Pre-Device Probe & Display Modes (`OpenGLBackend.cpp`, `GLFunctions.cpp`)

1. **Unprobed Dummy Adapter Info Before `createDevice()` (`OpenGLBackend.cpp:234-248` vs `:362-384`)**:
   - `initializeAdapter()` never creates a temporary GL probe context. Before device creation, it hardcodes `vendorId = 0`, `deviceId = 0`, `maxTextureSize = 4096` (`:242`), `maxAnisotropy = 16` (`:243`), `availableTextureMem = 256 MB` (`:244`), `supportsBCCompression = false` (`:245`), `supportsMSAA4x = false` (`:246`).
   - `D3D8Direct3D::initialize()` (`D3D8Frontend.cpp:3066`) caches this dummy `m_adapterInfo` before `CreateDevice()`, so early `GetAdapterIdentifier`, `CheckDeviceFormat`, and `GetDeviceCaps` calls receive wrong values.
   - Even after `createDevice()` refreshes `m_cachedAdapterInfo` (`:374-383`), `vendorId`/`deviceId` stay `0` and `availableTextureMem` stays hardcoded at `256 MB` (never querying `GL_NVX_gpu_memory_info` or `GL_ATI_meminfo`).
2. **Missing Runtime `probe` (`OpenGLGraphicsDriver.cpp:124`)**:
   - `probe = nullptr`; `probeGraphicsDriver("opengl")` always reports available even on headless servers or systems lacking OpenGL 3.3 Core, failing only later inside `createDevice()` (`OpenGLBackend.cpp:338, 363`).
3. **MSAA 4x Unsupported (`OpenGLGraphicsDriver.cpp:115`, `OpenGLBackend.cpp:246, 382`)**:
   - `supportsNativeMSAA = false` and `supportsMSAA4x = false`. `preInit()` (`OpenGLGraphicsDriver.cpp:64-85`) never configures `SDL_GL_MULTISAMPLEBUFFERS`/`SAMPLES`, `GLFunctions` never loads `glRenderbufferStorageMultisample`/`glTexImage2DMultisample`/`glBlitFramebuffer`, and `m_swapchain.sampleCount` is ignored.
4. **S3TC & Capability Query Edge Cases (`GLFunctions.cpp:231-233, 258, 269-272`)**:
   - `queryGLCapabilities()` only checks `GL_EXT_texture_compression_s3tc` (misses ANGLE/non-standard DXT1-only tokens); calls `gl.GetError()` once after two `GetIntegerv` calls without draining pre-existing errors; omits `numExtensions > 0` guard at `:258`.
   - Shared `D3D8Frontend.cpp:3224` omits `MINFANISOTROPIC | MAGFANISOTROPIC`, disabling AF in `WW3D2`.
5. **Display Modes (`OpenGLBackend.cpp:250-309`)**:
   - Queries only `SDL_GetPrimaryDisplay()` (`:251`) and deduplicates by `(w, h)` (`:279-285`), silently dropping high-refresh modes (120/144 Hz). Does not use `GpuSelection.h`.

---

## 3. Presentation, WSI, Context Lifecycle & HiDPI

1. **VSync Hardcoded OFF (`OpenGLBackend.cpp:353`, `OpenGLGraphicsDriver.cpp:116`)**:
   - `createDevice()` unconditionally executes `SDL_GL_SetSwapInterval(0)` (`:353`) despite `preferImmediatePresent = false` (`OpenGLGraphicsDriver.cpp:116`), ignoring `D3DPRESENT_INTERVAL_*` (`IGfxBackend.h:308-315` has no `presentInterval`) and never updating in `resetDevice()` (`:581-603`).
2. **Missing HiDPI / Retina Flag (`OpenGLGraphicsDriver.cpp:58, 117`)**:
   - `getWindowFlags()` omits `SDL_WINDOW_HIGH_PIXEL_DENSITY` and `needsHighPixelDensity = false`. On Retina/HiDPI displays, the backbuffer renders at 1x logical resolution.
3. **Stale Resize Size & Uncapped Minimize Spin (`OpenGLBackend.cpp:939-954, 1655`)**:
   - `refreshFramebufferPixelSize()` runs in `createDevice()` (`:455`), `resetDevice()` (`:598`), and *after* `SDL_GL_SwapWindow` (`:1655`) — never at the top of `beginPass()`, leaving the first frame after a resize at stale dimensions.
   - When minimized (`pixW == 0 || pixH == 0`), it retains stale dimensions (`:947`) and `canSubmitFrame` is `nullptr` (`OpenGLGraphicsDriver.cpp:128`), keeping the GPU spinning while hidden.
4. **Context & Rollback Gaps (`OpenGLBackend.cpp:338-352`, `OpenGLGraphicsDriver.cpp:64-85, 127`)**:
   - `SDL_GL_MakeCurrent` is only called at `createDevice()` (`:345`) and `destroyDevice()` (`:476`).
   - `preInit()` mutates global SDL GL attributes with no rollback on driver fallback; `shutdown` is `nullptr`.

---

## 4. Coordinate System & Rendering Invariants (`OpenGLBackend.cpp`, `GLShaders.cpp`)

1. **Z Remap & FBO Y-Flip — Verified Working (with one error-recovery gap)**:
   - `GLShaders.cpp:62, 203` correctly remaps D3D8 `z in [0, w]` to OpenGL `[-w, w]` (`z * 2.0 - w`), with `glDepthRange(minZ, maxZ)` (`OpenGLBackend.cpp:1001`).
   - Offscreen FBO rendering sets `u_flipY = -1.0f` (`OpenGLBackend.cpp:1402`, `:1530`, `GLShaders.cpp:642`), flips `glViewport` Y (`:996-998`), and flips `glFrontFace` (`kGL_CCW` offscreen vs `kGL_CW` onscreen at `:1282, 1295-1299`).
   - *Minor error-recovery caveat*: If `CheckFramebufferStatus != GL_FRAMEBUFFER_COMPLETE` (`:1060-1066`), `m_boundColorTarget`, `m_boundDepthTarget`, and `m_viewportValid` are not cleared.
2. **CRITICAL: `D3DRS_ZENABLE == FALSE` Corrupts Depth (`OpenGLBackend.cpp:1267-1280`)**:
   - Unconditionally enables `GL_DEPTH_TEST` (`:1269`), sets `glDepthFunc(GL_ALWAYS)` when `!pipeline.depthTestEnable` (`:1271`), and sets `glDepthMask(pipeline.depthWriteEnable)` (`:1279`). Because `D3DRS_ZWRITEENABLE` defaults to `TRUE` (`D3D8Frontend.cpp:1570`), any `ZENABLE=FALSE` pass (UI, HUD, skybox, sprites) writes into the depth buffer! Fix: `glDisable(GL_DEPTH_TEST)` when `!depthTestEnable` or `depthTestEnable && depthWriteEnable`.
3. **CRITICAL: `D3DFVF_XYZRHW` Discards `rhw` (`GLShaders.cpp:182-189`)**:
   - Sets `clipPos = vec4(xNdc, yNdc, a_position.z, 1.0);`, ignoring `a_position.w` (`rhw`) and breaking perspective-correct interpolation.
4. **Half-Pixel Offset Uses Logical Viewport (`GLShaders.cpp:197-201`)**:
   - Uses `u_vs.viewport.zw`, diverging from half a physical pixel whenever framebuffer scaling is active.
5. **CRITICAL: `Clear()` Disables Scissor & Ignores `D3DRECT` (`OpenGLBackend.cpp:1088-1115`)**:
   - `m_gl.Disable(kGL_SCISSOR_TEST)` (`:1091`) clears the entire attachment even outside sub-viewports (breaking minimap/radar/split-viewport clears) and ignores `Count`/`pRects` (`D3D8Frontend.cpp:1103`).
6. **CRITICAL: Offscreen RT Depth Attachment Bugs (`OpenGLBackend.cpp:918-937, 1014-1081`)**:
   - `targetChanged` (`:1014-1018`) omits `target.useDefaultDepth`.
   - Backbuffer target (`:1068-1074`) ignores custom `target.depthTexture`.
   - Offscreen target with `depthTexture == kInvalidTexture`: ignores `useDefaultDepth` (cannot share default FBO 0 depth, and still attaches `m_offscreenDepthRBO` even when `SetRenderTarget(rt, NULL)` disables depth).
   - A single `m_offscreenDepthRBO` (`OpenGLBackend.h:151`) is destructively reallocated via `glRenderbufferStorage` whenever offscreen RT dimensions change (`:928-935`), wiping contents if differently sized RTs alternate in one frame.
   - `endPass()` (`:1120-1122`) performs no texture/FBO feedback-loop validation.

---

## 5. Shaders, FFP, Combiner & Samplers (`GLShaders.cpp`, `GLShaders.h`, `OpenGLBackend.cpp`)

- **2D UV Texture Transform Padding Bug (`GLShaders.cpp:162-163`, `D3D8Frontend.cpp:2139`)**:
  - `coords.zw = vec2(0.0, 1.0);` instead of `(1.0, 0.0)` zeroes out row-2 (`_31/_32`) UV scroll/grid translations (`mapper.cpp:181-184, 261-262`) and wipes `.zw` on 3D/4D vertex UVs.
- **Missing `D3DTSS_TCI_*` & `D3DTTFF_PROJECTED` (`GLShaders.cpp:151-170`)**:
  - Missing `CAMERASPACENORMAL` (`0x10000`), `CAMERASPACEREFLECTIONVECTOR` (`0x30000`), and `D3DTTFF_PROJECTED` (`0x100`, needs `vec3/4` varyings + `/ uv.z` in FS).
- **Specular Lighting Unimplemented (`GLShaders.h:62-84`, `GLShaders.cpp:206, 241-325, 449-518, 605-666`)**:
  - `materialPower` is not even packed into `GLVertexUniformBlock`; `lightFlags.w`, `materialSpecular`, `lights[i].specular`, and `u_ps.shader_params.z` are unused; no `v_specular` varying or FS addition exists.
- **FFP Lighting & Fog Bugs (`GLShaders.cpp:208-325`)**:
  - Skips lighting when `!hasNormal` (`:242`) instead of `emissive + ambient`; `denom == 0 -> 1.0e30` (`:288`); unguarded spotlight `pow()` (`:306`); non-range fog uses `abs(cameraPos.z)` (`:211`); no table/pixel fog; transforms light vectors per-vertex (`:263-264`).
- **Missing Rasterizer / Blend States (`GLFunctions.h/.cpp`, `OpenGLBackend.cpp`, `GLShaders.cpp`)**:
  - No `D3DRS_ZBIAS` (`glPolygonOffset`), no `D3DRS_FILLMODE` (`glPolygonMode`), no user clip planes (`gl_ClipDistance`), no `D3DRS_BLENDOP` (`glBlendEquation` for `REVSUBTRACT`), no `D3DSHADE_FLAT`.
- **Sampler Gaps (`OpenGLBackend.cpp:1133-1191`, `GLFunctions.h:148-154`)**:
  - **Bug**: When `state.mipDisable == true` (`:1164-1166`), `minFilter` becomes non-mipmap `GL_LINEAR`/`GL_NEAREST`, causing OpenGL to ignore `GL_TEXTURE_MIN_LOD` (`maxMipLevel`) and always sample mip 0!
  - `m_samplers` truncates `maxMipLevel` to 4 bits (`:1142`) and has no eviction cap.
  - `D3DTSS_MIPMAPLODBIAS` (`kGL_TEXTURE_LOD_BIAS`) and `D3DTADDRESS_BORDER` / `BORDERCOLOR` (`GL_CLAMP_TO_BORDER`, `glSamplerParameterfv`) are missing.
- **Combiner & `ps_1_x`/`vs_1_x` (`GLShaders.cpp:362-518`)**:
  - `texture_argument()` drops `D3DTA_SPECULAR`/`TEMP` (`:365-369`); `combine_alpha()` omits ops `15, 18..21, 24..26` (`:402-419`); `MULTIPLYADD`/`LERP` hardcode `current.rgb` (`:397-398`); lacks `BUMPENVMAP*`, `PREMODULATE`, `RESULTARG`; unconditionally samples 4 textures per pixel (`:451-454`); unquantized float alpha equality (`:441, 444`).
  - `W3DPostProcess` (all 7 shaders), `monochrome.pso`, `W3DWater::reflectionShaderBytecode`, and `ps_1_4` fail `D3D8ShaderIR::parsePixelShader()`.

---

## 6. Resource Management & Performance (`OpenGLBackend.cpp`)

1. **8.7 MB/frame Ring Orphaning & Per-Draw `glMapBufferRange` (`:51-54, 1193-1233, 1415-1486, 1662-1682`)**:
   - `present()` unconditionally orphans all 4 rings (`4 MB + 2 MB + ~2.2 MB + 512 KB`) via `glBufferData(NULL)` every frame, even if unused (slow on macOS OpenGL / older drivers).
   - `uploadRingUbo()` (`:1211-1219`) and `drawVertices()` (`:1433-1441, 1471-1479`) call `glMapBufferRange` + `glUnmapBuffer` on every draw/UBO update instead of using persistent mapped fence-synced rings (where supported) or batched updates.
2. **Buffer Update Stalls & VAO Cache Invalidation (`OpenGLBackend.cpp:865-914`)**:
   - `Discard` with `offsetBytes > 0` (`:871, 875`) and `Default` (`:912`) fall through to stalling `glBufferSubData`; `Discard` hardcodes `kGL_STREAM_DRAW` (`:873, 877`) instead of `res.usageHint`.
   - Lines `:865-869` clear `m_ffpAttribsValid` and `m_boundFfpVB` on every dynamic VB update, even though buffer data uploads do not alter VAO attribute bindings — forcing 8 redundant attribute state calls on every dynamic draw.
3. **Synchronous Texture Uploads & Heap Allocations (`OpenGLBackend.cpp:651-657, 735-782`)**:
   - No PBO staging; `createTexture()` (`:655`) allocates a zeroed `std::vector<uint8_t>` for every BC mip (`glCompressedTexImage2D` accepts `nullptr` in OpenGL 3.3 Core); `uploadTextureMip()` (`:748, 769`) heap-allocates a scratch vector on pitch mismatch instead of setting `GL_UNPACK_ROW_LENGTH`; unbinds unit 0 after every create/upload (`:666, 780`).
4. **Single Shared FFP VAO Churn (`:142, 1549-1611`)**:
   - One `m_ffpVAO` is mutated whenever VB, offset, or FVF layout changes, re-emitting up to 8 attribute array/pointer states per draw.
5. **Readback, Gamma & MSAA**: No `glReadPixels`, no MSAA FBO + `glBlitFramebuffer`, no gamma LUT.

---

## 7. Shared Infrastructure Ready & Lessons Learned (from D3D11 1:1 Pass)

> [!NOTE]
> **Shared Layer Now Ready**: `IGfxBackend.h`, `D3D8Frontend.cpp`, `D3D8FormatUtils.{h,cpp}`, and `D3D8ShaderIR.cpp` already provide `PixelShaderHandle` / `createPixelShader()`, `VertexShaderHandle` / `createVertexShader()`, zero-copy dynamic `mapBuffer()`/`unmapBuffer()`, `supportsBgraTextures`, `supportsBumpEnvMap`, `GfxClearParams::rects`, `presentInterval`, `blendOp` / `fillMode` / `zBias` / `clipPlaneMask`, `mipLodBias` / `borderColor` / `GfxAddressMode::Border`, `localViewer` / `clipPlanes` / `version`, `colorArg0` / `alphaArg0` / `texTransformFlags` / `bumpEnvMat` / `bumpEnvLum`, `isDeviceLost()`, `copyTexture()`, `readbackTexture()`, `setGammaRamp()`, `D3DCAPS8` fixes, `DXT2`/`DXT4` un-premultiply, `V8U8`, granular dirty mips, and `StateBlock`s. OpenGL only needs backend/GLSL consumption.

Apply these concrete lessons learned when upgrading `Core/Drivers/Graphics/OpenGL/`:
1. **FVF-driven 2D UV expansion (no value heuristic)**: Pass per-stage `Tex*Is2D` bits in `GLVertexUniformBlock` rather than inspecting `coords.zw`, avoiding broken dummy UVs `(0,0,0,0)` and preserving genuine 3D UVs with `z == 0`.
2. **Gate custom `vs_1_x` `oFog` on `D3DRS_FOGENABLE`**: Custom `Trees.vso`/`wave.vso` shaders translated to GLSL 330 must output `v_fog = 1.0` when `D3DRS_FOGENABLE == FALSE` and keep explicit `oFog == 0.0` when fog is active.
3. **`clear()` scissor & gamma safety**: Remember OpenGL `glClear()` IS affected by `GL_SCISSOR_TEST` — disable `GL_SCISSOR_TEST` for full clears and enable per-`GfxRect` scissor (flipped `fbHeight - rect.bottom` to bottom-left origin!) for partial `Clear(pRects)`, bypassing gamma LUT during clears.
4. **Fog of War & `BGRA` uploads**: Check `glBlendFuncSeparate` (`*_COLOR` in alpha factors is valid in desktop GL 3.3, though mapping consistently matches D3D11/WebGPU); OpenGL supports `GL_BGRA` client pixel format natively into `GL_RGBA8` internal format (`glTexSubImage2D(..., GL_BGRA, GL_UNSIGNED_BYTE, ...)`), allowing `supportsBgraTextures = true` safely even with `RGBA8` RTs!
5. **Zero-length `normalize()` guards & live GLSL compilation tests**: Guard all `normalize()` / `length()` calls in specular and reflection `GLShaders` against zero vectors (`mix/select` fallback) to avoid NaNs on Mesa/Intel drivers, and test-compile `GLShaders` strings cleanly in `OpenGLDriverTest`.

---

## 8. Prioritized Remediation Checklist (`OpenGL`)

> [!NOTE]
> **Implementation Status (Windows MSVC `/W3 /WX` Compile-Verified, Awaiting Linux Runtime Testing)**: All P0, P1, and core P2/P3 items below are implemented in `Core/Drivers/Graphics/OpenGL/` (`GLFunctions.{h,cpp}`, `GLShaders.{h,cpp}`, `OpenGLBackend.{h,cpp}`, `OpenGLGraphicsDriver.cpp`, commit `8230d8f77`). Linux build + in-game validation (including optional future `ARB_buffer_storage` / `ARB_vertex_attrib_binding` tuning if profiling warrants it) remains open until tested on a Linux host.

### P0 — Rendering Corruption & Shader Parity
- [x] Fix `D3DRS_ZENABLE == FALSE` depth-write corruption (`OpenGLBackend.cpp`: disable `GL_DEPTH_TEST` / guard `depthWriteEnable = key.depthTestEnable && key.depthWriteEnable`).
- [x] Fix 2D UV padding in `GLShaders.cpp` (FVF-driven `Tex*Is2D` expansion to `(u, v, 1.0, 0.0)`) and preserve 3D/4D UVs.
- [x] Fix `Clear()` scissor clipping (explicit per-`GfxRect` scissor / sub-viewport clip with bottom-left Y-flip, bypassing gamma LUT) and `D3DFVF_XYZRHW` `rhw` preservation (`GLShaders.cpp`).
- [x] Fix offscreen depth RBO bugs: key `m_offscreenDepthRBOs` by `(width, height, depthFormat)`, respect `useDefaultDepth` / `target.depthTexture`, and reset cache flags on incomplete FBO.
- [x] Support general `ps_1_0`–`ps_1_4` and `vs_1_0`–`vs_1_1` GLSL 330 translation + `SetPixelShaderConstant` (`W3DPostProcess` Bloom/HDR/FXAA, `monochrome.pso`, `W3DWater`, `Trees.vso`).
- [x] Implement `glReadPixels` GPU readback (`readbackTexture`) + FBO `glBlitFramebuffer` (`copyTexture`) so screenshots and heat-haze smudges work.

### P1 — Caps, WSI, MSAA & Full FFP Parity
- [x] Implement `probeOpenGLSupport()` (`OpenGLGraphicsDriver.cpp`) using a temporary SDL GL 3.3 context to report true `maxTextureSize`, `maxAnisotropy`, `supportsBCTextureCompression`, `supportsMSAA4x`, vendor/renderer, and `GL_NVX`/`ATI` VRAM before `CreateDevice()`.
- [x] Fix VSync (`SDL_GL_SetSwapInterval` driven by `presentInterval`), `canSubmitFrame()` minimize check, `refreshFramebufferPixelSize()` inside `beginPass()`, `SDL_GL_MakeCurrent` safety, and HiDPI flag + physical-pixel half-pixel offset.
- [x] Add MSAA 4x offscreen FBO (`m_msaaFBO` + `glBlitFramebuffer` resolve) and expose native MSAA caps.
- [x] Fix `mipDisable` vs `GL_TEXTURE_MIN_LOD`, add `MipLODBias` (`GL_TEXTURE_LOD_BIAS`) and `GL_CLAMP_TO_BORDER` + `BorderColor`, and enable missing `D3DCAPS8` bits via shared caps.
- [x] Implement specular lighting (`materialPower`, `COLOR1`), `TCI_CAMERASPACENORMAL`/`REFLECTIONVECTOR`, `D3DTTFF_PROJECTED`, `D3DRS_ZBIAS` (`glPolygonOffset`), `D3DRS_FILLMODE` (`glPolygonMode`), `D3DRS_BLENDOP`, `gl_ClipDistance`, lighting without normals, and 256x1 `GL_RGB8` gamma LUT.

### P2/P3 — Low-End Performance Optimization
- [x] Stop invalidating `m_ffpAttribsValid` on dynamic `updateBuffer()`, remove zero-fill vector allocs on BC texture creation, use `GL_UNPACK_ROW_LENGTH` instead of pitch-copy vectors, skip redundant `vertexUniforms.version` updates, and implement `mapBuffer()`/`unmapBuffer()` + selective ring orphaning.
- [ ] Optional follow-up after Linux profiling: add dedicated `OpenGLDriverTest` live GLSL compile coverage and evaluate persistent-mapped rings / `ARB_vertex_attrib_binding` if Mesa/Intel draw overhead warrants it.
