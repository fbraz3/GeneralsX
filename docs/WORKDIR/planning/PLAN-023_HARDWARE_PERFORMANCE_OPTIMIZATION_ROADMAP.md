# PLAN-023: Hardware Performance Optimization Roadmap

> [!NOTE]
> **Branch**: `hardware_performance_optimization_analysis`
> **Goal**: Improve frame time, memory footprint, and frame pacing on older / low-end CPUs and GPUs across macOS, Linux, Windows, and WebAssembly while preserving 100% retail replay compatibility and cross-platform determinism (`ARM64` ↔ `x86_64`).
> **Benchmark Report (Before & After)**: [PLAN-023_BENCHMARK_REPORT.md](../reports/PLAN-023_BENCHMARK_REPORT.md)

## Overview & Profiling Methodology

All optimizations are validated against real replays and lightweight runtime instrumentation:

- **Runtime Telemetry (`core_gx_perf_stats`)**:
  - CLI: `-perfStats [csv_path]`
  - Environment: `GENERALSX_PERF_STATS=1`, `GENERALSX_PERF_CSV=<path>`
  - Available in both Release and Debug builds with relaxed-atomic early-out when disabled.
- **Tracy Profiling Presets**: `macos-profile`, `linux64-profile`, and `win64-profile` (`RTS_BUILD_OPTION_PROFILE_TRACY=ON`).
- **Dual-Game Parity**: Shared modules under `Core/` cover both `GeneralsXZH` (`z_generals`) and `GeneralsX` (`g_generals`); game-specific rendering/logic changes under `GeneralsMD/` are mirrored to `Generals/`.

```mermaid
flowchart LR
    W0["Wave 0: PerfStats & Tracy (Done)"] --> W1["Wave 1: RHI, Audio & DeepCRC (Done)"]
    W1 --> W2["Wave 2: Render Pipeline (Done)"]
    W2 --> W3["Wave 3 / 3.5: Metal Zero Pass-Breaks & CPU (Done)"]
    W3 --> W4["Wave 4: Cross-Platform Engine, CPU & W3D (Done)"]
    W3 --> W5["Wave 5: Linux / Windows / WASM Backends (Done)"]
    W4 --> W6["Wave 6: GPU Visuals — Instancing, Shadows, UI, Particles (Done)"]
    W5 --> W6
    W4 --> W7["Wave 7: Deterministic Late-Game CPU — Pathfinder & Partition (Done)"]
    W5 --> W7
```

---

## Completed Work — Waves 0 to 3.5

All Waves 0 through 3.5 are implemented, built with `-O3`, verified by unit tests and real 1x replays on macOS, and committed on `hardware_performance_optimization_analysis`:

| Commit | Summary |
|---|---|
| `2f262b83a` | `feat(diagnostics): add PerfStats runtime telemetry and Tracy profile presets` |
| `59942d99b` | `perf(graphics): optimize D3D8 frontend and RHI backends` |
| `f7cf2f6fd` | `perf(render): optimize shroud, radar, post-process, shadows, terrain, and 2D UI` |
| `8a751977f` | `perf(audio): add LRU decoded PCM cache to MiniAudioManager` |
| `a9b454097` | `perf(engine): optimize DeepCRC, FPU guard, frame pacing, and RelWithDebInfo flags` |

### Wave 0 — Telemetry & Profiling Infrastructure
- [x] Zero-dependency `core_gx_perf_stats` STATIC library (`Core/GeneralsX/Diagnostics/PerfStats/`) with per-second summary and CSV export.
- [x] Wired `PerfStats` timers/counters across `GameEngine` (both games), `W3DDisplay::draw()`, `DX8Wrapper::End_Scene()`, `D3D8Frontend`, `MetalBackend`, `VulkanBackend`, `MiniAudioManager`, and `GameLogic::getCRC()` (both games).
- [x] Added `PROFILER_SECTION_NAME` Tracy zones in `GameEngine`, `GameLogic`, `W3DDisplay`, `W3DPostProcess`, `W3DShroud`, `W3DTreeBuffer`, `W3DVolumetricShadow`, `W3DProjectedShadow`, and `MiniAudioManager`.
- [x] Added `linux64-profile`, `macos-profile`, and `win64-profile` presets in `CMakePresets.json`.

### Wave 1 — RHI Frontend, Audio & DeepCRC Quick Wins
- [x] `D3D8Frontend.cpp`: Redundancy filtering across `SetRenderState`, `SetTransform`, `SetViewport`, `SetMaterial`, `SetLight`, `LightEnable`, `SetClipPlane`, `SetTextureStageState`, `SetTexture`, `SetStreamSource`, `SetIndices`, `SetVertexShader`, `SetPixelShader`, and `ApplyStateBlock`.
- [x] `D3D8Frontend.cpp`: Granular `renderStateAffectsVertexUniforms()` dirty check; fixed arrays for standard transforms (`0..6`) and lights (`0..7`) with precomputed spot-light cosines; 16-slot FVF layout cache; empty-`m_vertexShaders` fast path; 16-byte-aligned streaming UP ring sub-allocator (`Discard` → `NoOverwrite`, reset on `Present`/`Reset`).
- [x] `IGfxBackend.h` + all 6 backends (`D3D11`, `Metal`, `OpenGL`, `Vulkan`, `WebGL`, `WebGPU`): switched `GfxGpuDrawDesc::vertexUniforms` to `const GfxVertexUniforms *` with null checks (eliminates ~2 KB stack copy per draw).
- [x] `OpenGLBackend` & `VulkanBackend`: cached `SDL_GetWindowSizeInPixels()` to once per frame; added optional `vkGetPipelineCacheData` loading and atomic disk persistence for `VkPipelineCache`. *(Validated on Linux in Wave 5A.)*
- [x] `MiniAudioManager`: 64 MB LRU decoded PCM cache (`CachedPcmSample`, clips ≤ 4 MB), zero-copy `ma_audio_buffer_init()`, direct pre-sized planar interleave with 16-bit/32-bit fast paths.
- [x] `DeepCRC` (`XferDeepCRC.{h,cpp}` + both `GameLogic.cpp` files): lazy allocation (removed upfront 72 MB constructor alloc), `explicit XferDeepCRC(Bool recordToMemory = TRUE)` preserving bit-identical length-prefixed string hashing while skipping memory recording & ASCII log pass outside MP / `GENERALSX_DEEP_CRC=1`, O(1) `swap()` in `storeCRCBuffer()`, and buffer clearing on `reset()`.

### Wave 2 — Telemetry-Driven Render Pipeline & RHI Optimizations
- [x] `W3DShroud.{h,cpp}` (both games): added `m_shroudDirty` tracking to skip `TestCooperativeLevel()`/`Lock()`/`memcpy()` when shroud cells are unchanged.
- [x] `D3D8Frontend.cpp`: pre-pass dirty texture queue (`m_dirtyTextures`, `flushDirtyTextures()`), lightweight `m_preTransformedUniforms` for `D3DFVF_XYZRHW`, incremental 9-bit vertex uniform dirty mask (`kVuDirtyWorld`..`kVuDirtyRenderState`) with cached `m_cachedWorldView`, and lazy 3×3 inverse-transpose `normalMatrix`.
- [x] `MetalBackend.mm`: timed `[m_impl->metalLayer nextDrawable]` in `PerfStats::addPresentUs` to isolate VSync wait from `render_ms`.
- [x] `W3DPostProcess.{h,cpp}` + `W3DDisplay.cpp`: static quad VBs (`m_quadVB1`, `m_quadVB2`, `m_quadVB4`) eliminating `DrawPrimitiveUP`, removed redundant `TestCooperativeLevel()`, and added `willActivate()` to skip the redundant backbuffer clear when post-processing redirects and clears `m_sceneSurface`.
- [x] `W3DVolumetricShadow.{h,cpp}` (both games): dynamic VB/IB discard epochs (`s_shadowVbDiscardEpoch`/`s_shadowIbDiscardEpoch`) + cached Pass 1 batch offsets for zero-lock Pass 2 reuse.
- [x] `W3DProjectedShadow.cpp` (both games): hoisted 13-state `GetRenderState()` save/restore out of per-shadow `renderProjectedTerrainShadow()` into a loop-scoped batch guard.
- [x] `HeightMap.cpp` & `BaseHeightMap.cpp`: collect visible extra-blend / shoreline tiles into reusable vectors first so `DynamicVB`/`DynamicIB` lock only exact visible tile counts.

### Wave 3 & Wave 3.5 — Zero Metal Pass Breaks, 2D UI Matrix Fix, CPU & Build Flags
- [x] `MetalBackend.mm`: UMA `MTLResourceStorageModeShared` for `Static` buffers + pooled copy-on-write for partial `Default` in-flight updates (≤ 2 MB).
- [x] `MetalBackend.mm` + `MetalShaders.{h,cpp}`: UMA pooled `MTLStorageModeShared` textures with `replaceRegion:` (copy-on-write pool when in-flight for 1-mip textures), O(1) flat vector handle tables (`textureSlots`/`bufferSlots` with free lists), `packMetalVertexUniformBlockInto()` direct-packing into mapped ring buffer (skipping matrices/materials/lights for `XYZRHW` and lights when `lightingEnable == 0`), `combinerVersion` cache, and skipping unused-stage sampler hashing.
- [x] `IGfxBackend.h` + `D3D8Frontend.cpp`: added `GfxDrawBindings::combinerVersion`. *(Consumed across Metal, Vulkan, OpenGL, D3D11, WebGPU, and WebGL2 backends.)*
- [x] `W3DRadar.{h,cpp}`: moved `updateObjectTexture(m_overlayTexture)` pre-pass into `W3DRadar::update()` with per-frame `m_lastOverlayRefreshFrame` dedup.
- [x] `W3DDisplay.cpp` + `render2d.cpp` (both games): set identity 2D transforms once around UI block in `W3DDisplay::draw()` and skip redundant identity matrix sets/restores in `Render2DClass::Render()`.
- [x] `FrameRateLimit.cpp`: tightened busy-wait spin margin (`2.0 ms` → `0.5 ms` POSIX / `1.0 ms` Windows) + `cpuSpinRelax()` (`yield` / `_mm_pause` / `YieldProcessor`).
- [x] `GameLogic.cpp` (both games): `thread_local` hardware FPU register fast-path in `setFPMode()` (`fpcr`/`fpsr` on ARM64, `fcw`/`mxcsr` on x86/x64).
- [x] `cmake/compilers.cmake`: upgraded `RelWithDebInfo` to `-O3` (GCC/Clang non-Emscripten) and `/Ob2` (MSVC) while strictly preserving `-ffp-contract=off` and `/fp:precise`.

### Measured macOS Results (`macos_2p_vanilla_map.rep`, 1x Speed, 60 FPS)

| Backend | Metric | Before (Wave 1/2) | After (Wave 3.5) |
|---|---|---|---|
| **Metal** | `pass_breaks` | `152/s` (max `321/s`) | **`0.0/s`** (0 across 3,319 texture uploads) |
| **Metal** | `render - present` | — | **`2.82 ms` avg** (`2.80 ms` med, `3.52 ms` max, `8.5 µs/dx8-draw`) |
| **Metal** | `up_draws` | `6.0/f` | **`2.0/f`** |
| **Metal** | Post-load spike (`w=2`) | `7.25 ms` | **`3.38 ms`** |
| **Metal** | `crc_ms` / OOS | — | **`0.002 ms` / 0 Out of Sync** |
| **DXVK** | `render - present` | `2.78 ms` avg (`2.86 ms` med) | **`2.34 ms` avg** (`2.23 ms` med, `8.3 µs/dx8-draw`) |
| **DXVK** | `crc_ms` / OOS | — | **`0.003 ms` / 0 Out of Sync** |

- **Automated Verification**: `graphics_driver_test` **35/35 PASSED**; `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) built cleanly on `macos-vulkan`; `-fsyntax-only` passed on `VulkanFunctions.cpp`, `VulkanBackend.cpp`, and `OpenGLBackend.cpp`.

---

## Wave 4 — Cross-Platform Engine, Rendering & CPU Optimizations

Ordered by estimated ROI across macOS, Linux, Windows, and WebAssembly.

### 4.1 `W3DTreeBuffer::drawModelShadows()` Caching / Shader Projection
- [x] **Files**: `Core/GameEngineDevice/Source/W3DDevice/GameClient/W3DTreeBuffer.cpp` *(Wave 4A: cached terrain-projected `VertexFormatXYZNDUV2` per mesh keyed by transform, `baseZ`, sun stretch, and terrain object; `memcpy` on hit)*
- **Problem**: `m_shadowsForProps` defaults to `TRUE`. Every frame, CPU transforms every prop/tree shadow vertex and calls `getHeightMapHeight()` per vertex into DynamicVB/IB per texture, plus triggers up to 3x `Invalidate_Cached_Render_States()`.
- **Proposed Fix**: Cache projected shadow geometry per tree/prop chunk (invalidating only on terrain height change, sun direction change, or tree add/remove) or offload projection to a vertex shader; remove redundant cache invalidations when using cached `DX8Wrapper` setters.
- **Verification**: Compare `render_ms` in dense-tree skirmish maps via `-perfStats` and confirm identical shadow visuals.

### 4.2 Isolate `USE_DETERMINISTIC_MATH` (`gm_*f`) to Simulation Scope
- [x] **Pure-visual CRT `<cmath>` replacement** *(Wave 4B: replaced explicit `WWMath::` software calls with `<cmath>` `std::*f` in 11 pure-visual `.cpp` files — `pointgr.cpp`, `part_emt.cpp`, `mapper.cpp`, `texproject.cpp`, `ringobj.cpp`, `motchan.cpp`, `shattersystem.cpp`, `W3DView.cpp`, `W3DMouse.cpp`, `CameraShakeSystem.cpp`, `W3DTreeBuffer.cpp` — without touching `USE_DETERMINISTIC_MATH` or `GM_ENABLE_INTRINSICS` to preserve ODR safety and simulation determinism)*
- **Files**: `Core/Libraries/Source/WWVegas/WW3D2/`, `Core/GameEngineDevice/Source/W3DDevice/GameClient/`
- **Problem**: `USE_DETERMINISTIC_MATH=1` with `GM_ENABLE_INTRINSICS=OFF` leaks into shared math headers used by purely visual/client/WW3D2 code that does not contribute to simulation CRCs.
- **Proposed Fix**: Route visual/client/WW3D2 code paths through standard CRT/SIMD math (`sinf`, `cosf`, `sqrtf`, etc.) while keeping `GameLogic` and shared deterministic primitives strictly on `WWMath` / `gm_*f`.
- **Verification**: Cross-platform replay CRC parity (`macOS ARM64` ↔ `Linux x86_64`) with **0 Out of Sync** plus measurable CPU gain in `client_ms` / `render_ms`.

### 4.3 Low-End Hardware Quality Presets & Release FPS/Stats HUD Toggle
- [x] **Files**: `OptionPreferences.{h,cpp}`, `GlobalData.{h,cpp}` (both games), `W3DDisplay.{h,cpp}`, `GameText.cpp`, `GeneralsXMenu.wnd`, `Core/GeneralsX/UI/Source/GeneralsXMenu.cpp` *(Wave 4B: added Release-accessible `ShowFPS` overlay (`W3DDisplay::drawFpsOverlay()`, 500 ms refresh with avg/1% low/ms/draws) and one-click `Low-End Hardware Preset` button disabling Advanced Shadows, Dynamic Lighting, Post-Processing, and resetting Draw Distance to 100%)*
- **Problem**: `m_enablePostProcessing` (Bloom + HDR, 4–5 RT passes), `m_shadowsForProps`, and `m_useShadowVolumesForSkins` all default to `TRUE`, penalizing older integrated GPUs. There is also no user-facing FPS/stats overlay toggle in Release builds.
- **Proposed Fix**: Introduce a lightweight graphics preset/default tier for older hardware (disabling or downgrading post-processing, prop shadows, and skin shadow volumes when selected) and expose an Options toggle reusing the existing `StatDebugDisplay` (`gatherDebugStats()` / `drawDebugStats()`).
- **Verification**: Toggle preset and HUD in both `GeneralsXZH` and `GeneralsX`; confirm FPS drop removal on low tier and clean overlay rendering in Release.

### 4.4 ThinLTO / Interprocedural Optimization for Deploy Builds
- [x] **Files**: `cmake/config-build.cmake`, `cmake/compilers.cmake`, `CMakePresets.json` *(Wave 4B: added `RTS_BUILD_OPTION_LTO` using `CheckIPOSupported` for Release/RelWithDebInfo while keeping `-ffp-contract=off` / `/fp:precise`; enabled in `macos-vulkan`, `linux64-deploy`, and `win64` presets)*
- **Problem**: Deploy presets now use `-O3` / `/Ob2`, but `CMAKE_INTERPROCEDURAL_OPTIMIZATION` (ThinLTO) is not enabled, leaving cross-TU inlining opportunities across `WW3D2` ↔ `D3D8Frontend` ↔ backends untouched.
- **Proposed Fix**: Evaluate opt-in or deploy-preset ThinLTO (GCC/Clang/MSVC) while strictly preserving `-ffp-contract=off` and `/fp:precise`. Measure link-time cost and binary size impact.
- **Verification**: Replay benchmark before/after + cross-platform determinism check (no FMA contraction introduced by LTO).

### 4.5 Reduce POSIX `CriticalSection` / `GameMemory` / String Lock Overhead
- [x] **Files**: `Core/GeneralsX/CompatLib/Include/threads_compat.h`, `Generals{,MD}/Code/GameEngine/Include/Common/CriticalSection.h` *(Wave 4A: simplified POSIX `CRITICAL_SECTION` to rely directly on `PTHREAD_MUTEX_RECURSIVE` removing `pthread_self()` and fixing skipped intermediate unlocks; removed `virtual` destructors on `CriticalSection` and `ScopedCriticalSection`)*
- [x] **`DynamicMemoryAllocator` single-lock fast path** (`Core/GameEngine/{Include,Source}/Common/GameMemory.h`, `GameMemory.cpp`): *(Wave 4B: `std::atomic<Int> m_usedBlocksInDma` + skip `TheDmaCriticalSection` on release pooled allocations/frees, locking only around `m_rawBlocks` and debug builds)*
- [ ] **Remaining (optional)**: profile string lock contention under Tracy before altering `AsciiString`/`UnicodeString` locking.
- **Problem**: POSIX `CriticalSection` uses `PTHREAD_MUTEX_RECURSIVE` + `pthread_self()`, `ScopedCriticalSection` has a `virtual` destructor, and `DynamicMemoryAllocator` nests two critical sections per alloc/free. `AsciiString`/`UnicodeString` also lock on mutations.
- **Proposed Fix**: Remove the unnecessary `virtual` destructor on `ScopedCriticalSection`, audit single-lock or non-recursive fast paths in `DynamicMemoryAllocator`, and profile lock contention under Tracy before altering string ownership semantics.
- **Verification**: Thread-safety sanity check (audio + main thread + loader) + Tracy lock-wait reduction.

### 4.6 True Dirty-Rect Texture Uploads (`W3DShroud` + `D3D8Texture`)
- [x] **W3DShroud** (`Generals{,MD}/Code/GameEngineDevice/{Include,Source}/W3DDevice/GameClient/W3DShroud.{h,cpp}`): *(Wave 4A: dirty cell bounds `m_dirtyMinX/Y..m_dirtyMaxX/Y` locking/copying only changed sub-rect when `!m_clearDstTexture`)*
- [ ] **Remaining (deferred to Wave 5)**: Propagate dirty sub-rects through `D3D8Texture::UnlockRect()` to backend `replaceRegion` / `TexSubImage2D` / `UpdateSubresource` paths across all 6 GPU backends.
- **Files**: `Generals{,MD}/Code/GameEngineDevice/Source/W3DDevice/GameClient/W3DShroud.cpp`, `Core/GeneralsX/Drivers/Graphics/Common/Source/D3D8Frontend.cpp`
- **Problem**: Wave 2 skips unchanged shroud frames entirely, but when any cell updates (e.g., moving units), `W3DShroud` still locks and copies the entire map texture, and `D3D8Texture::UnlockRect()` marks the entire mip dirty.
- **Proposed Fix**: Track dirty row/rect bounds (`minY..maxY` / `RECT`) in `W3DShroud` and propagate locked sub-rects through `D3D8Texture` to backend `replaceRegion` / `TexSubImage2D` / `UpdateSubresource` paths.
- **Verification**: Lower texture upload byte volume during unit scouting/movement with zero shroud artifacts.

### 4.7 Eliminate Redundant CPU Mirrors & Temporary Allocations in `D3D8Frontend`
- [x] **Files**: `Core/GeneralsX/Drivers/Graphics/Common/Source/D3D8Frontend.cpp` *(Wave 4A: lazy `m_data` mirror on `D3DUSAGE_DYNAMIC` VB/IBs with `m_size` + `hasCpuMirror()` guards; reusable `D3D8Device::m_scratchRgba` across `D3D8Texture::upload()`, `CopyRects()`, and `GetFrontBuffer()`)*
- **Problem**:
  - `D3D8VertexBuffer` and `D3D8IndexBuffer` unconditionally allocate `m_data(length)` even for `D3DUSAGE_DYNAMIC` buffers in `m_directMapped` mode.
  - `CopyRects` and `GetFrontBuffer` allocate a fresh `std::vector<uint8_t> rgba(w * h * 4)` per readback rect.
- **Proposed Fix**: Allocate `m_data` lazily only when non-direct-mapped reads/writes require a CPU shadow mirror; reuse a member scratch buffer for readbacks.
- **Verification**: Lower RSS memory usage and zero regressions in `graphics_driver_test`.

### 4.8 Residual W3D / WW3D2 Pipeline Cleanup
- [x] **`W3DVolumetricShadow::renderStencilShadows()`** (`Generals{,MD}/Code/GameEngineDevice/{Include,Source}/W3DDevice/GameClient/Shadow/W3DVolumetricShadow.{h,cpp}`): *(Wave 4A: replaced fullscreen `DrawPrimitiveUP` quad with lazily-created cached dynamic VB `m_stencilQuadVB`)*
- [x] **`W3DWater::renderWaterMesh()`** (`Core/GameEngineDevice/Source/W3DDevice/GameClient/Water/W3DWater.cpp`): *(Wave 4B: added null/bounds guards and switched `cos` double to `std::cosf`)*
- [x] **`W3DParticleSys.cpp`** (`Core/GameEngineDevice/{Include,Source}/W3DDevice/GameClient/W3DParticleSys.{h,cpp}`): *(Wave 4A: cached resolved `RefCountPtr<TextureClass>` per template with name guard; kept `Find_Or_Insert()` per frame because atlas locations expire on page eviction)*
- [x] **`dx8wrapper.cpp` (`Clear()` & `Draw_Sorting_IB_VB()`)** (`Core/Libraries/Source/WWVegas/WW3D2/dx8wrapper.cpp`): *(Wave 4A: guarded `GetDepthStencilSurface()` + `GetDesc()` inside `if (clear_z_stencil)`; Wave 4B: replaced manual 4-byte copy loop in `Draw_Sorting_IB_VB()` with `memcpy`; `Pillarbox_End()` already uses cached `DX8Wrapper` setters without invalidating)*
- **Verification**: Visual parity in water/particles/shadows/letterbox modes + lower `up_draws` and CPU render overhead.

### 4.9 Residual `MetalBackend.mm` Optimizations
- [x] **Custom VS/PS constant caching** (`Core/GeneralsX/Drivers/Graphics/Metal/Source/MetalBackend.mm`): *(Wave 4A: cached `lastPsConstantsBlock` and `lastVsCustomBlock` with `std::memcmp` skip and clean reset on encoder/FFP↔custom transitions)*
- [ ] **Remaining**: reduce pipeline/state churn on in-pass partial/sub-viewport clears.
- **Problem**: Custom VS/PS constant buffers lack `memcmp`/dirty skip (forcing ring allocations on repeated draws); in-pass partial/sub-viewport clears draw a quad with full pipeline/state churn.
- **Proposed Fix**: Cache last uploaded custom VS/PS constant hashes/contents (skipping ring slices when unchanged) and preserve/restore encoder state cleanly around sub-viewport clears.
- **Verification**: `graphics_driver_test` + macOS `-perfStats` replay.

---

## Wave 5 — Platform-Specific Backend Optimization & Benchmarking

Requires target hardware outside the macOS dev environment.

### 5A. Linux (`linux64-deploy`) — Vulkan 1.1+ & OpenGL 3.3 Core
> **Execution Runbook**: [PLAN-023_WAVE5A_LINUX_RUNBOOK.md](PLAN-023_WAVE5A_LINUX_RUNBOOK.md) (self-contained Linux setup, line anchors, implementation checklist, and CSV benchmarking script).

- [x] **Baseline validation**: Captured 45s 1x replays (`linux_2p_vanilla_map.rep`, **0 Out of Sync**) across `vulkan`, `opengl`, and `dxvk` in `generalsx/linux-builder:latest` (ThinLTO). Confirmed Wave 1 `SDL_GetWindowSizeInPixels` once-per-frame cache and `VkPipelineCache` cold→warm speedup (`vk_pipeline_cache_1002_6987_06802004.bin`, 111K: `w1 r-p` `642.71 ms` → `585.32 ms`, `logic` `3859.56 ms` → `3617.96 ms`). *(Note: `macos_2p_vanilla_map.rep` hit a pre-existing baseline CRC mismatch at frame 100 on Linux — tracked separately outside Wave 5A.)*
- [x] **Vulkan (`Core/GeneralsX/Drivers/Graphics/Vulkan/`)**:
  - **A1**: Isolated `vkWaitForFences` and `vkAcquireNextImageKHR` (including retry) inside `PerfStats::addPresentUs`.
  - **A2**: Added 16 MiB persistent staging rings (per-`FrameSlot` + pre-frame `uploadCmdBuffer` batching) and per-slot `prePassCmdBuffer` recording uploads for resources not yet used in the current frame (`lastUsedInFrame`), eliminating per-mip `vkQueueSubmit`/fence stalls and reducing `pass_breaks` by 98.8%.
  - **A3**: Split descriptor sets into persistent Set 0 (dynamic UBOs per `FrameSlot`) and persistent Set 1 (4-stage `COMBINED_IMAGE_SAMPLER` cached across frames with deferred `vkFreeDescriptorSets` retirement and cached `defaultSampler` for unbound stages); updated `combiner.frag`, `translateD3D8PixelShaderToGLSL450()`, and regenerated embedded SPIR-V.
  - **A4**: Implemented `VulkanMemoryAllocator` slab sub-allocator (32 MiB device-local / 16 MiB host-visible, split by linear vs optimal tiling for `bufferImageGranularity`, coalescing free-lists, dedicated fallback > block/4) — **2,092** sub-allocations packed into **`18` `vkAllocateMemory` calls** (**−99.1%**).
  - **A5**: Adopted O(1) 1-indexed flat vector handle tables (`textureSlots`/`bufferSlots` + free lists), `GfxDrawBindings::combinerVersion` cache (preserving `0u` memcmp fallback), custom VS/PS UBO `memcmp` dirty skip, and direct-in-place `packVulkanVertexUniformBlockInto()`.
- [x] **OpenGL (`Core/GeneralsX/Drivers/Graphics/OpenGL/`)**:
  - **B1**: Added optional `GL_ARB_buffer_storage` / GL 4.4+ loader support (`BufferStorage`, `FenceSync`, `ClientWaitSync`, `DeleteSync`) and triple-buffered persistent-coherent mapped rings (`m_vertexUBO`, `m_combinerUBO`, `m_vsCustomUBO`, `m_psConstUBO`, `m_canonicalVBO`, `m_canonicalIBO`) fenced per frame in `present()` with clean GL 3.3 Core fallback (no unconditional per-frame orphaning).
  - **B2**: Cached `{ program, flipYLoc, lastFlipY }` in `m_customPrograms`, eliminating per-draw `glGetUniformLocation("u_flipY")`.
  - **B3**: Cached validated offscreen FBO attachment combinations in `m_validatedOffscreenFboKeys` to avoid per-target-switch `glCheckFramebufferStatus` stalls.
  - **B4**: Adopted `combinerVersion` cache (preserving `0u` memcmp fallback), custom VS/PS UBO `memcmp` dirty skip, cached `m_defaultSampler`, O(1) flat vector handle tables, and fast-path `packVertexUniformBlock()` skipping unused `XYZRHW`/unlit fields while preserving `lightFlags[2] = normalizeNormals` and zero-init.
- [x] **Dual-game & test fixes**: Fixed pre-existing Linux GCC 15 build/test issues in `Generals/Code/GameEngine/Source/GameLogic/System/GameLogic.cpp` (`PerfStats.h` include order above GameSpy `min`/`max` macros), `OpenGLDriverTest.cpp` (`packVertexUniformBlock` signature + `extraParams` assertion), and `VulkanDriverTest.cpp` (`<algorithm>`).
- **Verified Linux Results (`linux_2p_vanilla_map.rep`, 1x speed, 45s capture, ThinLTO)**:

  | Backend (GPU) | Phase | `w1` load `r-p` | `w2` spike `r-p` | Steady `r-p` (`w≥4`) | Per-draw | `pass_breaks` | `present_ms` | OOS |
  |---|---|---|---|---|---|---|---|---|
  | **Vulkan** (Radeon 540X dGPU) | Before (`125.5` d/f) | `1980.03 ms` (`pb=19`) | `46.19 ms` (`pb=98`) | `48.64 ms` avg (`48.86` med) | — *(wait mixed in)* | `22.60/s` (max `25`) | `0.22 ms` | `0` |
  | **Vulkan** (Radeon 540X dGPU) | After Cold (`315.3` d/f, `59.8 FPS`) | `642.71 ms` (`pb=0`) | `4.31 ms` (`pb=2`) | **`2.43 ms` avg (`2.39` med)** | **`7.7 µs/draw`** | **`0.30/s`** | `13.08 ms` | `0` |
  | **Vulkan** (Radeon 540X dGPU) | After Warm (`316.0` d/f, `59.8 FPS`) | **`585.32 ms`** (`pb=0`) | **`4.20 ms`** (`pb=2`) | **`2.35 ms` avg (`2.16` med)** | **`7.4 µs/draw`** | **`0.28/s`** | `13.57 ms` | `0` |
  | **OpenGL** (Vega 8 iGPU, `PersistentRings: yes`) | Before (`127.7` d/f, `423 FPS`) | `838.16 ms` | `3.00 ms` | `1.50 ms` avg (`1.53` med) | `11.7 µs/draw` | `0.00/s` | `0.41 ms` | `0` |
  | **OpenGL** (Vega 8 iGPU, `PersistentRings: yes`) | After (`317.6` d/f, `59.4 FPS`) | **`519.52 ms`** | `6.17 ms` | **`2.78 ms` avg (`2.82` med)** | **`8.8 µs/draw`** (`−25%`) | **`0.00/s`** | `13.21 ms` | `0` |
  | **DXVK** (Radeon 540X dGPU) | Before (`118.5` d/f, `20 FPS`) | `70.44 ms` | `8.12 ms` | `1.40 ms` avg (`1.42` med) | `11.8 µs/draw` | `0.00/s` | `47.29 ms` | `0` |

  - Host `graphics_driver_test`: **`40/40 PASSED`** (1.59 s vs 6.22 s baseline).
  - Dual-game ThinLTO build: `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) built and deployed cleanly.

### 5B. Windows x64 (`win64`) — D3D11 & `d3d8to9`
> **Execution Runbook**: [PLAN-023_WAVE5B_WINDOWS_RUNBOOK.md](PLAN-023_WAVE5B_WINDOWS_RUNBOOK.md) (self-contained Windows setup, line anchors, implementation checklist, and CSV benchmarking script).

- [x] **Baseline validation**: Configured `win64` with `RTS_BUILD_OPTION_LTO=ON` + `RTS_BUILD_OPTION_TESTS=ON` (MSVC 14.44 ThinLTO `/LTCG` + `/Ob2` + `/fp:precise`). Captured 55s 1x replays on AMD Radeon Vega 8 iGPU across `d3d11` and `d3d8to9` for both `linux_2p_vanilla_map.rep` and `macos_2p_vanilla_map.rep` (System32 DLL paths confirmed, **0 Out of Sync**, **0 pass breaks**). Confirmed `D3D11Backend::present()` does not double-count `present_ms` and verified `ShowFPS` / Low-End Hardware Preset symbols in both executables.
- [x] **D3D11 (`Core/GeneralsX/Drivers/Graphics/D3D11/`)**:
  - **A1**: Cached `IASetVertexBuffers` (slots 0 & 1, binding `dummyAttrVB` once via `vb1Changed`) and `IASetIndexBuffer` with pointer-reuse invalidation in `ensureDynamicBuffer()` and `destroyBuffer()`.
  - **A2**: Bound immutable CB pointers (`vsCB`, `vsCustomConstCB`, `psCB`, `psConstCB`) once per device init/reset in `resetCachedState()` and added `std::memcmp` dirty skip for `vsCustomConstCB` in `drawGpuBuffers()`.
  - **A3**: Adopted `GfxDrawBindings::combinerVersion` cache (preserving `0u` memcmp fallback), cached `defaultSampler` for unbound texture stages, and added direct-in-place `packD3D11VertexUniformBlockInto()` skipping unused matrices/materials/lights for `XYZRHW` and unlit draws (preserving `lightFlags[2] = normalizeNormals` and active clip planes/tex matrices).
  - **A4**: Replaced `std::unordered_map` texture/buffer stores with O(1) 1-indexed flat vector handle tables (`textureSlots`/`bufferSlots` + free lists).
  - **A5**: Added `shadowValid` flag, removed `res.shadow.clear(); res.shadow.shrink_to_fit();` churn on `Discard`, and skipped shadow mirroring on `Discard` updates.
  - **A6**: Guarded `PSSetShaderResources` hazard unbinding in `beginPass()` to only clear slots colliding with the incoming RTV/DSV (zero unbinds when targeting the swapchain backbuffer).
  - **A7**: Replaced full 3,800-entry `trimStateCache()` wipe with incremental `evictOldestHalfStateCache()` (LRU tick via `std::nth_element`) strictly preserving currently bound state objects.
- [x] **`d3d8to9`**: Validated `PerfStats` telemetry (`present_ms`, `dx8_draws`, `frame_ms`), 60 FPS pacing, and **0 Out of Sync** parity on both `linux_2p_vanilla_map.rep` and `macos_2p_vanilla_map.rep`.
- [x] **Unit test & dual-game build fixes**: Added `PacksVertexUniformBlockIntoSkipsUnusedFieldsAndPreservesRequired` in `Tests/Google/Core/GeneralsX/Drivers/D3D11DriverTest.cpp` and switched `D3D8FrontendTest.PerfStatsDisabledNoOpAndCsvOutput` from hardcoded `/tmp/...` to `std::filesystem::temp_directory_path()`.
- [x] **Hybrid-GPU adapter selection fix (`D3D11Backend::initializeAdapter()`)**: Disambiguated 2 GB discrete GPUs (`Radeon 540X Series`) from 2 GB carved-out APUs (`Vega 8`) via DXGI 1.6 `HIGH_PERFORMANCE` vs `MINIMUM_POWER` LUID comparison so the dGPU is auto-selected without registry overrides.
- **Verified Windows Results (AMD Radeon Vega 8 iGPU & Radeon 540X dGPU, `win64` RelWithDebInfo + ThinLTO, 1× speed / VSync 60 FPS cap, 55s capture)**:

  | Replay | Backend (GPU) | Phase | FPS | `w1` load `r-p` | `w2` spike `r-p` | Steady `r-p` (`w≥4`) | `p95` | Per-draw | `pass_breaks` | `present_ms` | `logic_ms` | OOS |
  |---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
  | `linux_2p_vanilla_map.rep` | **D3D11** (Vega 8 iGPU) | Before (`187.2` d/f) | **`60.0`** | `509.00 ms` | `2.88 ms` | `1.016 ms` avg (`0.998` med) | `1.129 ms` | `5.43 µs/draw` | `0.00/s` | `15.08 ms` | `0.17 ms` | `0` |
  | `linux_2p_vanilla_map.rep` | **D3D11** (Vega 8 iGPU) | **After** (`188.4` d/f) | **`59.9`** | `530.86 ms` | `4.01 ms` | **`0.958 ms` avg (`0.934` med)** | **`1.082 ms`** | **`5.08 µs/draw`** (`−6.4%`) | **`0.00/s`** | `15.14 ms` | `0.18 ms` | `0` |
  | `linux_2p_vanilla_map.rep` | **d3d8to9** (Vega 8 iGPU) | Baseline (`187.8` dx8 d/f) | **`60.0`** | `114.94 ms` | `4.97 ms` | `3.068 ms` avg (`3.583` med) | `3.738 ms` | `16.33 µs/draw` | `0.00/s` | `12.98 ms` | `0.20 ms` | `0` |
  | `macos_2p_vanilla_map.rep` | **D3D11** (Vega 8 iGPU) | **After** (`227.8` d/f) | **`59.9`** | `486.12 ms` | `3.31 ms` | **`1.218 ms` avg (`1.147` med)** | `1.659 ms` | **`5.35 µs/draw`** | **`0.00/s`** | `14.30 ms` | `0.62 ms` | `0` |
  | `macos_2p_vanilla_map.rep` | **d3d8to9** (Vega 8 iGPU) | Baseline (`224.4` dx8 d/f) | **`59.7`** | `95.99 ms` | `6.12 ms` | `3.277 ms` avg (`3.358` med) | `4.126 ms` | `14.61 µs/draw` | `0.00/s` | `12.21 ms` | `0.65 ms` | `0` |
  | `linux_2p_vanilla_map.rep` | **D3D11** (Radeon 540X dGPU) | **After** (`189.4` d/f) | **`60.0`** | `555.23 ms` | `3.47 ms` | **`1.391 ms` avg (`1.401` med)** | `1.694 ms` | **`7.34 µs/draw`** | **`0.00/s`** | `14.34 ms` | `0.26 ms` | `0` |
  | `macos_2p_vanilla_map.rep` | **D3D11** (Radeon 540X dGPU) | **After** (`228.5` d/f) | **`60.0`** | `481.94 ms` | `4.12 ms` | **`1.635 ms` avg (`1.573` med)** | `2.112 ms` | **`7.15 µs/draw`** | **`0.00/s`** | `13.60 ms` | `0.80 ms` | `0` |
  | `linux_2p_vanilla_map.rep` | **d3d8to9** (Radeon 540X dGPU) | Baseline (`188.0` dx8 d/f) | **`60.0`** | `126.09 ms` | `4.59 ms` | `3.023 ms` avg (`3.538` med) | `3.831 ms` | `16.08 µs/draw` | `0.00/s` | `12.97 ms` | `0.17 ms` | `0` |
  | `macos_2p_vanilla_map.rep` | **d3d8to9** (Radeon 540X dGPU) | Baseline (`225.3` dx8 d/f) | **`59.9`** | `101.72 ms` | `5.83 ms` | `3.378 ms` avg (`3.413` med) | `5.024 ms` | `15.00 µs/draw` | `0.00/s` | `12.12 ms` | `0.64 ms` | `0` |

  - Host `graphics_driver_test.exe`: **`46/46 PASSED`** (`5.97 s` / `4.84 s`).
  - Dual-game ThinLTO build: `z_generals` (`GeneralsXZH.exe`) and `g_generals` (`GeneralsX.exe`) built cleanly under `win64` RelWithDebInfo.
  - Native `d3d11` steady-state per-draw cost is **`3.2×` faster** than `d3d8to9` on Vega 8 (`linux`: `5.08` vs `16.33 µs/draw`) and **`2.1×–2.2×` faster** on Radeon 540X dGPU (`linux`: `7.34` vs `16.08 µs/draw`, `macos`: `7.15` vs `15.00 µs/draw`).

### 5C. WebAssembly (`webgpu`, `webgl2`)
- [x] **Emscripten build flags (`cmake/emscripten.cmake`, `Generals{,MD}/Code/Libraries/Source/WWVegas/WW3D2/CMakeLists.txt`)**: Enabled deterministic `-msimd128` (no `relaxed-simd`, keeping `-ffp-contract=off`) and `-O3` for `Release`/`RelWithDebInfo`. Isolated `aabtreebuilder.cpp` with `-mno-simd128` on Emscripten to avoid an LLVM 24.0.0git (`clang-24`) `LowerBUILD_VECTOR` ICE under `-msimd128`. Kept `-sINITIAL_MEMORY=2147483648` and `-sASYNCIFY=1` untouched.
- [x] **`WebGPUBackend.{h,cpp}`**: Replaced `unordered_map` texture/buffer stores with O(1) flat vector handle tables (`m_textureSlots`/`m_bufferSlots` with free lists, eliminating duplicate index buffer lookup in `drawGpuBuffers()`), added `RenderPassEncoder` state cache (reset on `beginPass`/`endPass`), added `combinerVersion` cache + O(1) last-bind-group cache + cached `m_defaultSampler` for unbound stages, switched vertex uniform packing to direct-in-place `packWebGPUVertexUniformBlockInto()` (skipping matrices/materials/lights for `XYZRHW` and lights when `lightingEnable == 0`), and added a pooled recycling list (cap 64) for retired dynamic vertex/index `WGPUBuffer`s.
- [x] **`WebGLBackend.{h,cpp}`, `WebGLShaders.cpp`**: Replaced `unordered_map` texture/buffer stores with O(1) flat vector handle tables, added `combinerVersion` fast-path skip (preserving `memcmp` for unversioned `0u` draws), and skipped unused fields in `packWebGLVertexUniformBlock()` when `preTransformed` or `lightingEnable == 0`. *(A multi-MB UBO ring buffer experiment was reverted after live WebKit/ANGLE-Metal testing showed `glBufferData(nullptr)` zero-fill regressed frame times — WebGPU is now the primary/sole active browser performance target, and WebGL2 deprecation/removal is tracked separately outside this branch.)*
- [x] **Browser Audio (`MiniAudioManager.cpp`)**: Gated `AUDIO_SKIP` `stderr` spam behind `_DEBUG` on Emscripten and capped main-thread `ma_resource_manager_process_next_job()` draining to `4` jobs/frame (`kMaxBrowserAudioJobsPerFrame`) to prevent combat frame spikes.
- [x] **Verification Tooling (`scripts/qa/smoke/run-wasm-replay.mjs`)**: Added `--perf-stats` pass-through (`-perfStats`) and wall-clock replay timing output.
- **Verified Results (native macOS ARM64 Homebrew Emscripten `7.0.1-git` + GNU Make `4.4.1`)**:
  - **Live Browser — WebGPU (`-perfStats` via `serve-webgpu.py`)**:
    - Menu (`138–163 draws/frame`): **`60.0 FPS`**, `frame = 2.5–3.3 ms`, `render = 2.3–3.1 ms`, `passBrk = 0`.
    - Gameplay light/medium (`360–550 draws/frame`): **`60.0 FPS`**, `frame = 4.5–5.8 ms`, `render = 3.8–4.7 ms`, `logic = 0.3–0.8 ms`, `present = 0.4–0.5 ms`, `passBrk = 0`.
    - Gameplay heavy (`1,000–1,040 draws/frame`): **`60.0 FPS`**, `frame = 5.3–7.2 ms`, `render = 5.1–6.1 ms`, `present = 0.6–0.7 ms`, `passBrk = 0`.
    - `ScoreScreen.wnd` (`1,327 draws/frame`): **`60.2 FPS`**, `frame = 4.23 ms`, `render = 4.02 ms`.
  - **Headless Node.js Replay (`macos_2p_vanilla_map.rep`, full `24:39` 30 Hz game)**:
    - `build/webgpu/GeneralsMD/GeneralsXZH.{js,wasm}` (`320K` / `16M`): **`REPLAY_CRC_CHECKPOINT frame=100 inGame=0x318EE459 replay=0x318EE459`**, **`443/443` CRC verified (0 Out of Sync)**, `0` `AUDIO_SKIP` lines (`164.01 s` wall time while `webgl2` compiled concurrently).
    - `build/webgl2/GeneralsMD/GeneralsXZH.{js,wasm}` (`277K` / `16M`): **`VERIFIED Frame 100 InGame CRC: 0x318EE459`**, **`443/443` CRC verified (0 Out of Sync)**, **`43.69 s` wall time (~34× real-time)**.
  - macOS native `graphics_driver_test`: **`37/37 PASSED`**.
  - *Follow-up noted*: `554` `[TEX_MISSING]` stderr prints appeared during the headless replay log (candidate to gate in release builds). WebGL2 deprecation/removal should be handled in a dedicated follow-up PR.

---

## Wave 6 — Long-Term Structural Optimizations (Late-Game / 4v4–8p)
> **Execution Runbook**: [PLAN-023_WAVE6_GPU_VISUALS_RUNBOOK.md](PLAN-023_WAVE6_GPU_VISUALS_RUNBOOK.md) (heavy 6p/8p profiling, verified line anchors, GPU skinning/instancing, conditional Metal parallel encoding, and GPU cosmetic particles/shadow projection).

Higher architectural effort; prioritize based on heavy late-game replay profiles rather than light 2-player maps.

### 6.1 GPU Skinning & Instanced / Batched Mesh Rendering
- [x] **Files**: `Core/Libraries/Source/WWVegas/WW3D2/{dx8renderer.cpp, dx8wrapper.{h,cpp}, dx8polygonrenderer.h, Renderer.h, Backend/DX8Backend.cpp}`, `Core/GeneralsX/Drivers/Graphics/` (`Metal`, `Vulkan`, `D3D11`, `OpenGL`, `WebGPU`, `Common/D3D8Frontend.cpp`, `GraphicsDriverFactory.cpp`), `Tests/Google/Core/GeneralsX/Drivers/`
- **Implemented (`b39db3a2c` + `worldView` depth parity fix)**: Hardware rigid mesh instancing across all 5 native GPU backends (`Metal`, `Vulkan` 1.1+ with compiled `ffp_instanced.vert` SPIR-V, `D3D11`, `OpenGL` 3.3 Core, `WebGPU`) via `DX8TextureCategoryClass::Render()` and `D3D8Device::drawIndexedInstanced()`, with `GENERALSX_DISABLE_INSTANCING=1` runtime toggle and clean fallbacks (`Null`, `d3d8to9`, custom VS, clip planes, non-affine view). `D3D8Device::drawIndexedInstanced()` CPU-premultiplies each instance's world matrix with `view` via `multiplyMatrices()` and reuses `u_vs.worldView` 4th row in all 5 `ffp_instanced` shaders for bit-exact `D3DCMP_EQUAL` multi-pass depth parity (fixing diagonal z-fighting on `ShroudTextureShader` buildings without `[[invariant]]` vertex overhead).
- **GPU skinning skipped (NO-GO gate)**: `skin_render_ms` measured `0.009 ms` avg (`0.000–0.025 ms` on 2p/6p), well below optimization priority.
- **Verified Results (Apple M1 / Metal, 8P unit-packed savegame)**:
  - Isolated Wave 6.1 (`n=443`): `draws/f` **`−20.8%`**, `vu_rebuilds/f` **`−44.6%`** (peak `−68.7%`), `rigid_render_ms` **`−20.1%`** (peak `−67.2%`).
  - Combined Wave 6.1 + 6.3 post-fix (`n=457` matched prefix): `draws/f` `576.6 → 477.7` (**`−17.2%`** avg, `−23.2%` med, `−25.5%` peak), `vu_rebuilds/f` `323.4 → 187.2` (**`−42.1%`** avg, `−45.5%` med, `−52.8%` peak), `rigid_render_ms` `0.320 → 0.259 ms` (**`−19.3%`** avg, `−23.7%` p95), averaging `56.0` instanced draws / `229.8` instances per frame (peak `474.8` instances/f), zero visual artifacts.

### 6.2 Parallel Command Encoding on Metal
- [x] **Skipped (NO-GO gate)**: Verified on `macos_6p_custom_map.rep`, `linux_6p_custom_map.rep`, and the 7.5-minute 8P unit-packed savegame on Apple M1 (`r-p = 2.60–2.90 ms` avg, `< 1,500 draws/frame` average, well under the `> 4 ms` CPU encoding gate).

### 6.4 Volumetric Shadow Unified Batching, Extrusion & `Render2DClass` Fast Copy *(Data-Driven from 8P Profiling)*
- [x] **Files**: `Generals{,MD}/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DVolumetricShadow.h`, `Generals{,MD}/Code/GameEngineDevice/Source/W3DDevice/GameClient/Shadow/W3DVolumetricShadow.cpp`, `Generals{,MD}/Code/Libraries/Source/WWVegas/WW3D2/render2d.cpp`
- **Problem**: 7.5-minute 8P savegame breakdown showed `vol_shadow_ms` (`0.630 ms` avg, `1.27 ms` peak) and `ui_2d_ms` (`0.432 ms` avg, `1.64 ms` peak) are the top 2 real render costs — while `skin_render_ms` was only `0.009 ms` avg (`0.000–0.025 ms` on 2p/6p).
- **Wave 6.4 fix**: Increased dynamic shadow ring capacity (`4096/8192` → `32768/65536`), added coarse airborne AABB cull + per-frame cached `s_frameMinTerrainHeight` + CRT `std::fabsf`/`std::sqrtf` before `getGroundHeight()`, batched all non-`SV_DEBUG` dynamic shadow volumes into world-space VB/IB (1 upload + 1 draw per pass), hoisted `Render2DClass::Render()` FVF offsets/stride, and switched index copies to `std::memcpy`.
- **Wave 6.4b fix**: Unified static and dynamic/skinned volumetric shadows outside `SV_DEBUG` by building exact-sized static volumes in CPU memory in 1 pass and merging all visible shadow volumes into a single world-space dynamic VB/IB (`65532` verts / `196608` indices → **2 draw calls total** and 1 identity transform per frame). Added per-`Geometry` cached world-space vertices for stationary casters, `O(E)` generation-stamped silhouette edge chaining (`ShadowEdgeChainScratch`), unnormalized face cross products in `poseSkinMesh()`, identity inverse bypass for skins, hoisted silhouette neighbor/vertex/normal pointers, `std::fabsf`/`std::sqrtf` cleanup, and a 30-frame stationary ground-height cache.
- **Verified Results (Apple M1 / Metal)**:
  - **8P savegame** (matched `t=35..473s`, `n=433`): `vol_shadow_ms` `0.630 → 0.382 ms` (**−39.3%**, peak `1.27 → 0.85 ms`), `draws/f` `877.4 → 568.4` (**−35.2%**, `−309/f`, peak `−64%`), `vu_rebuilds/f` `609.2 → 319.8` (**−47.5%**, `−289/f`, peak `−62%`), `buf_uploads/f` `8.36 → 7.11` (**−15.0%**), `r-p` `2.779 → 2.521 ms` (**−9.3%**).
  - **6P replay (`macos_6p_custom_map.rep`, matched `t=10..118s`, `dx8_draws/f` `293.5 vs 292.8`)**: `vol_shadow_ms` `0.951 → 0.724 ms` (**−23.9%**, peak `1.35 → 0.91 ms`), `draws/f` `444.7 → 301.8` (**−32.1%**), `vu_rebuilds/f` `230.6 → 120.8` (**−47.6%**), `buf_uploads/f` `4.77 → 3.03` (**−36.5%**), `pass_breaks` `0.40 → 0.10` (**−75.0%**), `r-p` `2.912 → 2.707 ms` (**−7.0%**), **`0` Out of Sync**.

### 6.5 2D UI & Text Rendering Fast Paths *(Data-Driven from 8P Profiling)*
- [x] **Files**: `Core/Libraries/Source/WWVegas/WW3D2/render2dsentence.{h,cpp}`, `Core/GameEngineDevice/{Include,Source}/W3DDevice/GameClient/W3DDisplayString.{h,cpp}`, `Core/GameEngineDevice/{Include,Source}/W3DDevice/GameClient/W3DDisplay.{h,cpp}`, `Generals{,MD}/Code/GameEngine/{Include,Source}/GameClient/InGameUI.{h,cpp}`
- **Fix**: Added `Render2DSentenceClass::Move()` and an unclipped position-only translation fast path in `W3DDisplayString::draw()`, a 16-slot batch-scoped UI texture lookup cache in `W3DDisplay::drawImage()`, change-gated formatting in `InGameUI::drawSystemTime()` / `drawGameTime()`, and upfront background-bar batching in `InGameUI::drawPlayerInfoList()`.
- **Verified Results (Apple M1 / Metal)**:
  - **6P observer replay (`macos_6p_custom_map.rep`)**: `ui_2d_ms` `0.293 → 0.271 ms` (**−7.3%** vs `w72b`, **−10.4%** vs `w64`; peak `0.78 → 0.42 ms`, **−46%**).
  - **8P savegame (active HUD)**: `ui_2d_ms` `0.450 → 0.435 ms` (**−3.3%** vs `w64`).

### 6.3 GPU-Offloaded Cosmetic Particles & Shader Shadow/Terrain Projection
- [x] **Files**: `Core/GameEngineDevice/{Include,Source}/W3DDevice/GameClient/W3DParticleSys.{h,cpp}`, `Core/Libraries/Source/WWVegas/WW3D2/{dx8wrapper.{h,cpp}, sortingrenderer.{h,cpp}, pointgr.{h,cpp}, textureatlas.{h,cpp}}`, `Generals{,MD}/Code/GameEngineDevice/Source/W3DDevice/GameClient/Shadow/W3DProjectedShadow.cpp`, `Core/GeneralsX/Diagnostics/PerfStats/`, `Core/GeneralsX/Drivers/Graphics/` (`Metal`, `Vulkan` + `ffp_billboard.vert`, `D3D11`, `OpenGL`, `WebGPU`, `Common/D3D8Frontend.cpp`)
- **Implemented**: GPU billboard particle expansion (`IGfxBackend::drawGpuBillboards()`, `D3D8Device::drawBillboardsInstanced()`, `GENERALSX_DISABLE_GPU_PARTICLES=1`) across all 5 native GPU backends (`Metal`, `Vulkan` with compiled `ffp_billboard.vert` SPIR-V, `D3D11`, `OpenGL` 3.3 Core, `WebGPU`) with CPU fallbacks (`Null`, `d3d8to9`, custom VS, non-default Stage 0 texcoords). Replaced recursive Quicksort in `SortingRendererClass` with an O(N) stable 4-pass 8-bit LSD Radix Sort and O(1) `node_group` batching; added `TextureAtlasClass::Get_Generation()` O(1) atlas cache and single-pass culling in `W3DParticleSys`; added dual-game CPU staging vectors in `W3DProjectedShadow.cpp` (1 VB + 1 IB upload per `flushDecals()`); added `billboard_draws` / `billboard_instances` telemetry in `PerfStats`.
- **GPU tree-shadow projection skipped (NO-GO gate)**: `tree_shadow_ms` measured `0.00–0.09 ms` (Wave 4.1 CPU cache already eliminated per-frame overhead).
- **Verified Results (Apple M1 / Metal, 8P unit-packed savegame, post `worldView` fix, `n=457` matched prefix / `n=486` total)**:
  - **FPS**: `56.10 → 56.48` avg (**`+0.7%`**; `56.32 → 56.97` med = **`+1.2%`**; **`56.57`** overall, max `58.96`).
  - **`render - present`**: `2.527 → 2.461 ms` avg (**`−2.6%`**), p95 `3.541 → 3.377 ms` (**`−4.6%`**), max `9.334 → 8.426 ms` (**`−9.7%`**).
  - **`particles_ms`**: `0.173 → 0.136 ms` avg (**`−21.6%`**), med `0.123 → 0.091 ms` (**`−26.1%`**), max `1.032 → 0.822 ms` (**`−20.3%`**).
  - **`sorting_ms`**: `0.127 → 0.074 ms` avg (**`−42.0%`** vs OFF, **`−48.2%`** vs W6.1), med `0.073 → 0.040 ms` (**`−45.2%`** vs OFF, **`−54.1%`** vs W6.1).
  - **`part + sort`**: `0.301 → 0.210 ms` avg (**`−30.2%`**), med `0.206 → 0.138 ms` (**`−33.3%`**), max `2.275 → 1.768 ms` (**`−22.3%`**).
  - **`proj_shadow_ms`**: p95 `0.232 → 0.178 ms` (**`−23.3%`**), max `0.472 → 0.271 ms` (**`−42.6%`**).
  - **GPU billboard throughput**: `23.3` draws / `756.9` particles per frame avg (peak **`4,239.7`** particles/f).
  - **Validation**: `graphics_driver_test` **`39/39 PASSED`**, Linux Vulkan/OpenGL syntax checks (`VK_RC=0`, `GL_RC=0`), WebGPU WASM `z_generals` build + **`443/443`** CRC verified (`0` OOS), zero visual artifacts on both Generals base and Zero Hour.

---

## Wave 7 — Deterministic Late-Game CPU Simulation (`Pathfinder`, `PartitionManager` & Parallel CPU)
> **Execution Runbook**: [PLAN-023_WAVE7_DETERMINISTIC_CPU_RUNBOOK.md](PLAN-023_WAVE7_DETERMINISTIC_CPU_RUNBOOK.md) (Tracy hotspot baseline, verified `AIPathfind`/`PartitionManager` anchors, flat min-heap open list, contiguous COI storage, conditional deterministic MT, and replay parity matrix).

> [!NOTE]
> Simulation workloads (`Pathfinder`, `PhysicsUpdate`, `AIPlayer`/`AISkirmishPlayer`) stay on the CPU rather than GPU to preserve bit-exact lockstep CRC determinism across ARM64 ↔ x86_64 and GPU vendors, avoid SIMT branch-divergence penalties on A*/AI state machines, and avoid synchronous GPU → CPU readback stalls inside the 30 Hz logic tick.

### 7.1 Heavy 6p/8p Late-Game Profiling Baseline
- [x] Captured `PerfStats` sub-phase breakdowns on `macos_6p_custom_map.rep`, `linux_6p_custom_map.rep`, and a 7.5-minute unit-packed **8P savegame** on macOS Apple M1 (`Metal`), identifying `Pathfinder::internalFindPath()` as `91.5%` of `TheAI->UPDATE()` (`10.91 ms/call` avg, `14–19 ms/call` heavy spikes, dropping FPS from `60.0` to `47.5–52.4`).

### 7.2 Cache-Friendly Data Structures in `Pathfinder` & `PartitionManager`
- [x] **`Pathfinder` 4-ary min-heap (`PathfindCellInfo.{h,cpp}`, `PathfindCellList.{h,cpp}`, `PathfindCell.{h,cpp}`, `AIPathfind.{h,cpp}`)**: Contiguous 4-ary min-heap open list (`PathfindOpenList`, 16-byte entry + intrusive `m_openHeapIndex`) with bit-exact FIFO tie-breaking for both fixed and retail-compatible modes.
- [x] **`PartitionManager` contiguous COI storage (`Generals{,MD}/.../PartitionManager.{h,cpp}`)**: Per-cell `std::vector<CellCoiEntry>` (`m_cois` + intrusive `m_cellListIndex`, ordered shift on remove — no swap-remove) with reverse iteration preserving exact LIFO order; `PartitionCell::crc()` untouched.
- [x] **`Pathfinder` per-search `checkForMovement` & unit lookup caches (`AIPathfind.{h,cpp}`)**: Generation-stamped 1-byte cell cache (`m_searchCheckGen`/`m_searchCheckFlags`), 64-entry L1 direct-mapped `CachedUnitCheck`, hoisted invariants, direct `m_map[x][y]` indexing, and early `CELL_CLIFF` check.
- **Verified 8P Savegame Results (Apple M1, matched `t=35..235s` & full 7.5-min session, `0` Out of Sync on `macos_6p`/`macos_2p`)**:
  - `pf ms/call`: `10.91 ms` avg (`11.12 ms` med) → **`7.49 ms` matched (`−31%`) / `6.66 ms` full (`−39%`)**
  - `pathfind_ms`: `1.186 ms` avg (`2.705 ms` Top 20%) → **`0.908 ms` matched / `0.514 ms` full (`1.620 ms` Top 20%, `−40%`)**
  - `logic_ms`: `2.639 ms` avg (`5.368 ms` Top 20%) → **`2.151 ms` matched / `1.690 ms` full (`3.783 ms` Top 20%, `−30%`)**
  - FPS: `55.4` avg (`51.1` Top 20%) → **`56.3` matched / `57.0` full (`54.2` Top 20%)**
- **Cross-Platform Determinism Verification**:
  - macOS native `graphics_driver_test`: **`37/37 PASSED`**; dual-game `z_generals` + `g_generals` ThinLTO clean.
  - WebAssembly WebGPU headless Node.js replay (`macos_2p_vanilla_map.rep`, full `24:39` match): **`REPLAY_CRC_CHECKPOINT frame=100 inGame=0x318EE459 replay=0x318EE459`**, **`REPLAY_CRC_VERIFIED comparisons=443` (`0` Out of Sync)** in `51.28 s` wall time (`42 s` sim).

### 7.3 Deterministic Multi-Threaded CPU Simulation (Read-Only Parallel Passes)
- [x] **Skipped (NO-GO gate)**: After Wave 7.2b, even the Top 20% heaviest 8P logic windows have `pathfind_ms = 1.62 ms/f` (`0.51–0.91 ms/f` avg), below the `> 2 ms/frame` threshold justifying multi-threaded simulation complexity and desync risk.

---

## Verification & Determinism Guardrails

Run this baseline checklist after every optimization wave:

```bash
# Unit tests & dual-game build (macOS example)
cmake --build build/macos-vulkan --target graphics_driver_test z_generals g_generals -j$(sysctl -n hw.ncpu)
./build/macos-vulkan/Tests/Google/graphics_driver_test --gtest_brief=1

# Replay telemetry capture (1x speed, no fast-forward)
./run.sh -win -graphicsDriver metal -replay macos_2p_vanilla_map.rep -perfStats /tmp/perf_metal.csv
./run.sh -win -graphicsDriver dxvk  -replay macos_2p_vanilla_map.rep -perfStats /tmp/perf_dxvk.csv
```

1. **Zero Out of Sync**: Every simulation/math/CRC/build-flag change must pass existing retail/saved replays with zero CRC mismatches.
2. **Cross-Platform Determinism**: Never bypass `-ffp-contract=off` (GCC/Clang) or `/fp:precise` (MSVC); keep `ScopedFPUGuard` at `GameLogic::update()`, audio callbacks, and picking boundaries.
3. **Dual-Game Parity**: Always build and verify both `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) when modifying `Core/` or mirroring `GeneralsMD/` changes to `Generals/`.
4. **No Spurious `pass_breaks` / Allocations**: Re-check `pass_breaks`, `up_draws`, `rs_skipped`, `vu_rebuilds`, and `crc_ms` in CSV outputs after RHI changes.
