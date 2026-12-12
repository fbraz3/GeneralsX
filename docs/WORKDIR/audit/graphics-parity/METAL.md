# Native macOS Metal Backend Parity Audit (`Core/Drivers/Graphics/Metal/`)

> [!NOTE]
> **Target Platform & Priority**: macOS primary native backend (`id = "metal"`, `alias = "mtl"`, `defaultPriority = 100`, `MetalGraphicsDriver.cpp:94-105`), outranking `DXVK` (`80`). Written in Objective-C++ over Metal (`CAMetalLayer`, 3 frames in flight via `dispatch_semaphore_t`) and MSL 2.x shaders (`MetalShaders.{h,cpp}`).

---

## 1. Executive Summary — P0 Crash / UB Bugs & Highest-Impact Parity Gaps

| Severity | Finding | Exact Citation |
|---|---|---|
| **P0 — CPU Use-After-Free** | `createDirect3D8Impl()` dereferences `rawBackend->lastError()` **after** `createD3D8Frontend()` deletes `backend` on init failure. | `MetalGraphicsDriver.cpp:72-80`, `D3D8Frontend.cpp:3284-3288` |
| **P0 — 16-Byte Stack Over-Read** | `const float defaultAttrs[12]` (48 bytes) is passed to `newBufferWithBytes:length:kDefaultAttrBufferSize` (**64 bytes**) on every Metal startup. | `MetalBackend.mm:72, 1276-1283` |
| **P0 — Crash on Intel / Discrete AMD Macs** | `whiteTexture` and all 2D/BC textures allocate with `MTLStorageModeShared`, which is **illegal for textures on non-UMA discrete GPUs** (and prevents lossless compression on Apple Silicon). | `MetalBackend.mm:1270, 1466` |
| **P0 — Depth Write Corruption** | `D3DRS_ZENABLE == FALSE` sets `MTLCompareFunctionAlways` while leaving `depthWriteEnabled = YES` when `D3DRS_ZWRITEENABLE == TRUE`, corrupting depth on UI/HUD/skybox draws. | `MetalBackend.mm:640-641`, `D3D8Frontend.cpp:1570` |
| **P0 — Dead-Code Bug Breaks Initial Stencil Clear** | `onscreenDepthClearedThisFrame = true` is assigned before `else if (!isOffscreen && !onscreenDepthClearedThisFrame)`, making initial stencil clear **unreachable dead code** and corrupting stencil shadows. | `MetalBackend.mm:1841-1870` |
| **P0 — Fixed 6 MB Uniform Ring Drops Draws** | `kUniformRingBytes = 6 MB` (~3,000 FFP draws/frame) never grows: `drawGpuBuffers()` drops draws (`:2007`) and `applyCommonDrawState()` silently renders with stale uniforms (`:1031-1038`). | `MetalBackend.mm:69, 845-857, 1031-1038, 2005-2008` |
| **P0 — GPU Read/Write Races** | `updateBuffer(Default/NoOverwrite)` overwrites `[res.buffer contents]` in-place without checking GPU completion; `uploadTextureMip()` calls synchronous `replaceRegion:` against in-flight GPU reads. | `MetalBackend.mm:1547-1550, 1661-1666` |
| **P1 — Frozen 2D UV Animations** | `computeStageUV()` sets `coords.zw = float2(0.0, 1.0)` instead of `(1.0, 0.0)`, zeroing out row-2 (`_31/_32`) translations from `LinearOffset` / `Grid` mappers. | `MetalShaders.cpp:185-186`, `D3D8Frontend.cpp:2139` |
| **P1 — Retina HiDPI Flag Contradiction** | `needsHighPixelDensity = true` (`MetalGraphicsDriver.cpp:103`), yet `getWindowFlags()` (`:58`) omits `SDL_WINDOW_HIGH_PIXEL_DENSITY` — breaking Retina scaling (and enabling it exposes logical vs physical pixel bugs). | `MetalGraphicsDriver.cpp:58, 103`, `MetalShaders.cpp:222-226`, `MetalBackend.mm:521, 1798` |
| **P1 — `W3DPostProcess`, Readback, VSync & Feature Parity** | All 7 `W3DPostProcess` shaders fail; screenshots/smudges black (`framebufferOnly = YES`); `displaySyncEnabled = NO` + 1s `nextDrawable` minimize stall; no MSAA 4x; missing specular, `TCI_*`, `PROJECTED`, `ZBIAS`, wireframe, border, `LODBias`, gamma. | Detailed below |

---

## 2. Capabilities, GPU Selection & Display Modes (`MetalBackend.mm`, `MetalGraphicsDriver.cpp`)

1. **Memory Safety Bugs on Startup**:
   - **CPU UAF (`MetalGraphicsDriver.cpp:72-80`)**: Extract `lastError()` before `D3D8Frontend` deletes `backend`, or store error in caller-owned string.
   - **Stack Over-Read (`MetalBackend.mm:72, 1276-1283`)**: Grow `defaultAttrs` from `float[12]` (48 B) to `float[16]` (64 B = `kDefaultAttrBufferSize`).
2. **MSAA 4x Disabled (`MetalGraphicsDriver.cpp:101`, `MetalBackend.mm:1103`)**:
   - `supportsNativeMSAA = false` and `supportsMSAA4x = false`; `swapchain.sampleCount` is ignored; pipelines never set `rasterSampleCount`; depth textures (`:541-550`) are 1x; no MSAA resolve attachment (`MTLStoreActionMultisampleResolve`) exists.
3. **Unprobed `supportsBCCompression` & Hardcoded Limits (`MetalBackend.mm:1091-1105`)**:
   - Hardcodes `supportsBCCompression = true` (`:1102`) without querying `device.supportsBCTextureCompression` (risks assertion/nil texture at `:1483` on virtualized/non-BC Macs).
   - Hardcodes `vendorId = 0`, `deviceId = 0`, `maxTextureSize = 16384` (`:1096`), `maxAnisotropy = 16` (`:1097`) without checking GPU family limits.
4. **Headless GPU Filter Missing (`MetalBackend.mm:326-355`)**:
   - Ranks `hasUnifiedMemory` (`Integrated`) vs `!hasUnifiedMemory` (`Discrete`) at `:339`, without skipping `dev.isHeadless` (risks choosing a compute-only GPU over the display GPU).
5. **Display Modes (`MetalBackend.mm:1107-1166`)**:
   - Queries only `SDL_GetPrimaryDisplay()` (`:1108`), deduplicates strictly by `(w, h)` (`:1136-1141`) dropping ProMotion 120 Hz vs 60 Hz modes, and uses logical point `mode->w`/`mode->h` instead of `mode * pixel_density`.

---

## 3. WSI, Retina HiDPI, VSync & Frame Pacing (`MetalBackend.mm`, `MetalGraphicsDriver.cpp`)

1. **Retina HiDPI Contradiction (`MetalGraphicsDriver.cpp:58, 103`, `MetalShaders.cpp:222-226`, `MetalBackend.mm:521, 1798`)**:
   - `needsHighPixelDensity = true` (`:103`), yet `getWindowFlags()` (`:58`) omits `SDL_WINDOW_HIGH_PIXEL_DENSITY` (unlike `DXVKGraphicsDriver.cpp:128`), locking `SDL_GetWindowSizeInPixels()` (`:521`) to blurry 1x points and never syncing `metalLayer.contentsScale`.
   - **Follow-on bugs once HiDPI is enabled**: `MetalShaders.cpp:222-226` shifts half-pixel offset using logical `u_vs.viewport.zw` (yielding a 1-physical-pixel error on 2x Retina), and `MetalBackend.mm:1798` rejects game-created logical-sized `depthTexture` attachments because `width != pixW`.
2. **Hardcoded VSync OFF (`MetalBackend.mm:1225`, `MetalGraphicsDriver.cpp:102`)**:
   - `metalLayer.displaySyncEnabled = NO` (`:1225`) forces VSync OFF unconditionally (contradicting `preferImmediatePresent = false` at `:102`), ignoring `D3DPRESENT_INTERVAL_*` and never updating in `resetDevice()`.
   - Combined with `kFramesInFlight = 3`, disabling `displaySyncEnabled` allows up to 3 unthrottled queued frames (extra latency + laptop thermal throttling).
3. **`nextDrawable` 1-Second Stall & Semaphore Leak (`MetalBackend.mm:1699-1783`, `MetalGraphicsDriver.cpp:114`)**:
   - `canSubmitFrame` is `nullptr` (`:114`). While minimized/occluded, `[metalLayer nextDrawable]` (`:1778`) blocks the main thread for up to 1 second (`allowsNextDrawableTimeout` defaults to `YES`).
   - If `nextDrawable` returns `nil` (`:1779-1782`), `beginPass()` has already consumed `inFlightSemaphore` (`:1701`), allocated `currentCommandBuffer` (`:1705`), and set `frameStarted = true` (`:1712`), leaking an uncommitted buffer and semaphore permit if `Present()` is skipped on `D3DERR_DEVICELOST`.
4. **`resetDevice()` Gaps (`MetalBackend.mm:1400-1439`)**:
   - Does not clear `offscreenDepthTexture`, does not update `displaySyncEnabled`, and `waitUntilCompleted` (`:1413, 1423`) does not guarantee background `addCompletedHandler` blocks have already signaled `inFlightSemaphore`.

---

## 4. Coordinate System, Render Pass & Shader/FFP Parity (`MetalBackend.mm`, `MetalShaders.*`)

### 4.1 Verified Invariants vs. Critical Bugs
- **Clip Space & Winding**: Metal clip Z `[0, w]`, `+Y` up NDC, top-left texture/viewport origin, `MTLWindingClockwise` (`MetalBackend.mm:963`), and `MTLCullMode` (`:950-968`) match D3D8 natively (no Y-flip needed).
- **`@autoreleasepool` Discipline**: Thoroughly wrapped around device, resource, pass, present, and cache-creation scopes (no Objective-C autorelease bloat detected).
- **CRITICAL — `D3DRS_ZENABLE == FALSE` Writes Depth (`MetalBackend.mm:640-641`)**:
  - `depthCompareFunction = Always`, `depthWriteEnabled = key.depthWriteEnable` (`YES` by default), corrupting the depth buffer on UI/HUD/skybox/sprite draws (`depthWriteEnabled` must be `key.depthTestEnable && key.depthWriteEnable`).
- **CRITICAL — Dead-Code Initial Stencil Clear (`MetalBackend.mm:1837-1870`)**:
  - Lines `:1841` and `:1847` set `onscreenDepthClearedThisFrame = true` *before* line `:1862`: `else if (!isOffscreen && !m_impl->onscreenDepthClearedThisFrame)`. Line `:1862` is unreachable dead code — leaving initial stencil uninitialized (`MTLLoadActionLoad`) unless `GfxClear_Stencil` was explicitly passed!
- **CRITICAL — `Clear()` TBDR Tile Splits & Viewport Leak (`MetalBackend.mm:1726-1735, 1815-1871`)**:
  - Forces `MTLLoadActionClear`, clearing the full surface (ignoring viewport and `D3DRECT`s) and closing/restarting `MTLRenderCommandEncoder` mid-frame (expensive Apple Silicon TBDR tile store+load).
- **CRITICAL — Offscreen RT Depth Matching & Sharing (`MetalBackend.mm:563-572, 1744-1810`)**:
  - Offscreen path (`:1757-1771`) ignores `target.useDefaultDepth` (cannot share `mainDepthTexture`), force-attaches `offscreenDepthTexture` when `depthTexture == NULL`, **does not verify `depthTex` dimensions >= `colorTex` dimensions** (unlike onscreen `:1798`), and reallocates a single `offscreenDepthTexture` destructively when offscreen RT sizes change mid-frame.
- **CRITICAL — `D3DFVF_XYZRHW` (`MetalShaders.cpp:207-214`)**: Hardcodes `clipPos.w = 1.0`, breaking perspective-correct interpolation.

### 4.2 Shaders, FFP, Combiner & Samplers (`MetalShaders.h/.cpp`, `MetalBackend.mm`)
- **2D UV Padding Bug (`MetalShaders.cpp:185-186`)**: `coords.zw = float2(0.0, 1.0);` instead of `(1.0, 0.0)` freezes 2D UV scroll/grid animations (`mapper.cpp:181-184, 261-262`) and wipes 3D/4D vertex UVs.
- **Missing `TCI_*` & `D3DTTFF_PROJECTED` (`MetalShaders.cpp:167-193`)**: Missing `CAMERASPACENORMAL` (`0x10000`), `CAMERASPACEREFLECTIONVECTOR` (`0x30000`), and `D3DTTFF_PROJECTED` (`VertexOut.uv0..3` are `float2`).
- **Specular Lighting Unimplemented (`MetalShaders.h:60-82`, `MetalShaders.cpp:231, 266-354, 455-601`)**: `materialPower` not packed; `lightFlags.w`, `materialSpecular`, `lights[i].specular`, `shader_params.z` unused; no specular interpolator.
- **FFP Lighting & Fog**: Skips lighting when `!hasNormal` (`:267`); `denom == 0 -> 1.0e30` (`:317`); unguarded spotlight `pow()` (`:335`); per-vertex light view transforms (`:292-293`); no table/pixel fog.
- **Missing Pipeline States**: No `[setDepthBias:slopeScale:clamp:]` (`D3DRS_ZBIAS`), no `[setTriangleFillMode:]` (`D3DRS_FILLMODE`), no `[[clip_distance]]` (`SetClipPlane`), no `D3DRS_BLENDOP` (`REVSUBTRACT`), no `D3DSHADE_FLAT`.
- **Sampler Gaps (`MetalBackend.mm:236-244, 604-618`)**:
  - **Bug**: `state.mipDisable == true` selects `MTLSamplerMipFilterNotMipmapped` (`:604-609`), causing Metal to ignore `lodMinClamp`/`lodMaxClamp` (`maxMipLevel`) and always sample mip 0.
  - Missing `D3DTSS_MIPMAPLODBIAS` (requires MSL `bias(lodBias)` uniform since `MTLSamplerDescriptor` has no bias field) and `D3DTADDRESS_BORDER` / `BORDERCOLOR` (`toMTLAddressMode` lacks `ClampToBorderColor` / custom RGBA border shader emulation).
- **Combiner & `W3DPostProcess` (`MetalShaders.cpp:367-534`)**: Missing `D3DTA_SPECULAR`/`TEMP`, `COLORARG0`/`ALPHAARG0`/`RESULTARG`, `BUMPENVMAP*`, `PREMODULATE`, `combine_alpha` ops `15, 18..21, 24..26`, unconditional 4-texture sampling (`:467-470`), float alpha equality (`:447, 450`). All 7 `W3DPostProcess` shaders, `monochrome.pso`, and `W3DWater::reflectionShaderBytecode` fail `D3D8ShaderIR`.

---

## 5. Resource Storage, GPU Races, Caching & Readback (`MetalBackend.mm`)

| Area | Exact Citation | Issue |
|---|---|---|
| **`MTLStorageModeShared` Texture Bug** | `MetalBackend.mm:1270, 1466` | Allocates `whiteTexture` and all color/BC textures with `MTLStorageModeShared`. Illegal on Intel Macs with discrete AMD GPUs (`!hasUnifiedMemory`), and disables GPU lossless compression/optimal tiling on Apple Silicon. Static & RT textures belong in `MTLStorageModePrivate` + blit upload. |
| **CPU-GPU Buffer & Texture Data Races** | `MetalBackend.mm:1547-1550, 1661-1666` | `updateBuffer(Default/NoOverwrite)` overwrites `[res.buffer contents]` in place without tracking GPU frame completion; `uploadTextureMip()` calls synchronous `replaceRegion:` without syncing against in-flight GPU draws (corrupting dynamic textures: video, shroud, minimap, fonts). |
| **Fixed 6 MB Uniform Ring Overflow** | `MetalBackend.mm:69, 845-857, 1031-1038, 2005-2008` | Hard 6 MB cap (~3,000 FFP uniform slices) silently drops draws (`:2007`) and leaves stale uniforms bound (`:1031-1038`) without growing or chaining a new buffer. |
| **`canonicalBuffer` Copy Growth & Unbounded `Discard` Pool** | `MetalBackend.mm:859-880, 1563, 1618-1658` | Growing `canonicalBuffer` mid-frame synchronously `memcpy`s multi-MB prior slice data while keeping old buffer live, and never shrinks; `res.pool` (`:1646`) never evicts unused `Discard` buffers (same-frame consecutive discards also over-allocate via `:1651`); static VBs/IBs use `Shared` instead of `Private`. |
| **PSO Compile Hitches & Bloated Keys** | `MetalBackend.mm:154-186, 479-481, 788, 811-813, 928-933` | Unbounded `pipelineCache`/`depthStencilCache`/`samplerCache`; synchronous `newRenderPipelineStateWithDescriptor:` causes hitches with no `MTLBinaryArchive`/prewarming; `PipelineKey` hashes `srcBlend`/`dstBlend` even when `alphaBlendEnable == false` and `DepthStencilKey` hashes stencil ops when `stencilEnable == false`. |
| **Readback & Gamma Ramp** | `MetalBackend.mm:1224`, `D3D8Frontend.cpp:404, 416, 942-974` | `metalLayer.framebufferOnly = YES` (`:1224`) blocks swapchain readback; no `MTLBlitCommandEncoder` staging readback (`copyFromTexture:toBuffer:`) or GPU `copyFromTexture:toTexture:` for screenshots/smudges; no `SetGammaRamp` LUT. |

---

## 6. Shared Infrastructure Ready & Lessons Learned (from D3D11 1:1 Pass)

> [!NOTE]
> **Shared Layer Now Ready**: `IGfxBackend.h`, `D3D8Frontend.cpp`, `D3D8FormatUtils.{h,cpp}`, and `D3D8ShaderIR.cpp` already implement `PixelShaderHandle` / `createPixelShader()`, `VertexShaderHandle` / `createVertexShader()`, zero-copy dynamic `mapBuffer()`/`unmapBuffer()`, `supportsBgraTextures`, `supportsBumpEnvMap`, `GfxClearParams::rects`, `presentInterval`, `blendOp` / `fillMode` / `zBias` / `clipPlaneMask`, `mipLodBias` / `borderColor` / `GfxAddressMode::Border`, `localViewer` / `clipPlanes` / `version`, `colorArg0` / `alphaArg0` / `texTransformFlags` / `bumpEnvMat` / `bumpEnvLum`, `isDeviceLost()`, `copyTexture()`, `readbackTexture()`, `setGammaRamp()`, `D3DCAPS8` fixes, `DXT2`/`DXT4` un-premultiply, `V8U8`, granular dirty mips, and `StateBlock`s. Metal only needs `.mm` backend & MSL shader consumption.

Apply these concrete lessons learned when upgrading `Core/Drivers/Graphics/Metal/`:
1. **FVF-driven 2D UV expansion & custom `vs_1_x` `oFog` gate**: Pass `Tex0Is2D`..`Tex3Is2D` bits in `MetalVertexUniformBlock` instead of checking `coords.zw`, and pass `fogEnable` to translated `vs_1_x` MSL shaders so `oFog` becomes `1.0` when `D3DRS_FOGENABLE == FALSE`.
2. **Multiplicative alpha blend factors & `BGRA8` format safety**: Map `*_COLOR` alpha blend factors to `MTLBlendFactorSourceAlpha` / `OneMinusSourceAlpha` / `DestinationAlpha` / `OneMinusDestinationAlpha` (`MTLBlendFactorSourceColor` is invalid for alpha channels, matching D3D11). If enabling `supportsBgraTextures = true` (`MTLPixelFormatBGRA8Unorm` natively matches macOS `CAMetalLayer`), keep RT/copy-target textures consistent with `copyTexture()` (`MTLBlitCommandEncoder` requires matching pixel formats & sample counts!).
3. **Partial `Clear(pRects)` via scissor + render quad**: Metal `MTLLoadActionClear` always clears the full attachment — implement `clear.rectCount > 0` using an in-pass scissor-clipped (`setScissorRect:`) canonical quad with gamma LUT bypassed (and loop per rect).
4. **Zero-length `normalize()` NaN guards & live MSL compilation checks**: Guard `normalize()` / `length()` in `MetalShaders.cpp` for zero-norm or zero-pos vertices (`Apple Silicon` Metal fast-math turns `normalize(0)` into `NaN`), and compile all generated MSL (canonical/FFP/combiner + translated `ps_1_x`/`vs_1_x`) at runtime in `MetalDriverTest`.
5. **Versioned uniform skip (`vertexUniforms.version`)**: Use `GfxVertexUniforms::version` to avoid redundant ring slices when consecutive draws share unchanged transforms and lighting.

---

## 7. Prioritized Remediation Checklist (`Metal`)

> [!NOTE]
> **Implementation Status (macOS AppleClang Compile & Live Runtime Verified)**: All P0, P1, and core P2/P3 parity items below are implemented in `Core/Drivers/Graphics/Metal/` (`MetalShaders.{h,cpp}`, `MetalBackend.{h,mm}`, `MetalGraphicsDriver.cpp`, `d164bec7b` + macOS validation fixes). `graphics_driver_test` passes (25/25), and both `GeneralsXZH` (Zero Hour) and `GeneralsX` (Generals base) are runtime-verified on macOS Apple Silicon in windowed and fullscreen Retina modes. Optional `MTLBinaryArchive` PSO persistence remains as a future optimization.

### P0 — Safety, Crashes & Rendering Corruption
- [x] Fix CPU UAF in `MetalGraphicsDriver.cpp` (`&s_lastError`) and 16-byte stack over-read in `MetalBackend.mm` (`defaultAttrs[16]`).
- [x] Use `MTLStorageModePrivate` + `MTLBlitCommandEncoder` staging (`pauseEncoderForBlitIfNeeded()` + `pendingReopenTarget`) for textures & static buffers, fixing Intel/AMD discrete-GPU Macs and enabling Apple Silicon compression.
- [x] Fix CPU-GPU races in `updateBuffer(Default/NoOverwrite)` and `uploadTextureMip()` via ring/staging uploads + blit encoder and cap `res.pool` (`kMaxDynamicPoolEntries = 6`).
- [x] Fix `depthWriteEnabled = (key.depthTestEnable && key.depthWriteEnable)` and fix unreachable dead-code initial onscreen depth/stencil clear (`needInitialDepthClear`).
- [x] Make uniform rings dynamically overflow/grow cleanly (`overflowUniformRings` / `overflowCanonicalRings`) instead of dropping draws or binding stale uniforms.

### P1 — Retina, WSI, MSAA, Readback & Full Parity
- [x] Align Retina HiDPI: add `SDL_WINDOW_HIGH_PIXEL_DENSITY` to `MetalGraphicsDriver.cpp`, sync `metalLayer.contentsScale`, use physical framebuffer dimensions for `MetalShaders.cpp` half-pixel offset, and fix depth texture size (`>=`) validation.
- [x] Wire `displaySyncEnabled` to `presentInterval`, implement `canSubmitFrame()` + handle `nextDrawable == nil` without leaking `inFlightSemaphore`/command buffer, and reset `offscreenDepthTexture` cleanly in `resetDevice()`.
- [x] Probe `device.supportsBCTextureCompression`, filter `dev.isHeadless`, inspect Apple3/Mac2 GPU family limits (`maxTextureSize`), enumerate ProMotion refresh rates, and implement MSAA 4x (`rasterSampleCount = 4` + `MTLStoreActionMultisampleResolve`).
- [x] Fix FVF-driven `(u, v, 1.0, 0.0)` 2D UV padding (`Tex*Is2D`), offscreen `useDefaultDepth` / size matching, and enable `framebufferOnly = NO` + `copyTexture()` (blit + GPU quad fallback for BGRA/RGBA mismatch) + `readbackTexture()` (`CopyRects` screenshots & smudges).
- [x] Support `ps_1_0`–`ps_1_4` & `vs_1_0`–`vs_1_1` MSL 2.x translation (`W3DPostProcess` Bloom/HDR/FXAA, `monochrome.pso`, water, `Trees.vso`), specular lighting, `TCI_*`, `D3DTTFF_PROJECTED`, `setDepthBias`, `setTriangleFillMode`, `[[clip_distance]]`, `BLENDOP`, `MipLODBias`, `mipDisable` `lodMinClamp`, custom border color emulation, and 256x1 gamma LUT.

### P2/P3 — Apple Silicon Performance & Follow-up
- [x] Implement in-pass scissor-quad partial `Clear(pRects)`, `mapBuffer()`/`unmapBuffer()`, `vertexUniforms.version` uniform skip, and `canonicalBuffer` trimming/bounds safety.
- [ ] Optional macOS follow-up after Xcode testing: pre-warm / persist PSOs with `MTLBinaryArchive`, add a macOS `MetalDriverTest` exercising live MSL compilation (`newLibraryWithSource:`) across all translated shader templates, and trim any remaining redundant pipeline key bits.
