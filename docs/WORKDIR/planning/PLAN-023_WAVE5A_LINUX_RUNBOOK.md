# PLAN-023 — Wave 5A Linux Runbook (`Vulkan` & `OpenGL`)

> [!NOTE]
> Self-contained execution guide for continuing `PLAN-023` on the Linux workstation without broad repository exploration.
> **Branch**: `hardware_performance_optimization_analysis` (tip after Wave 5C: `8a954ddf5`)
> **Parent Roadmap**: [PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md](PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md)

## 1. Context & Baseline

### Already Completed (Do NOT Redo)
- **Waves 0–4B** (macOS verified, shared across all platforms):
  - `core_gx_perf_stats` runtime telemetry (`-perfStats [csv_path]`, `GENERALSX_PERF_STATS=1`, `GENERALSX_PERF_CSV=<path>`) + Tracy presets (`linux64-profile`, `macos-profile`, `win64-profile`).
  - `D3D8Frontend.cpp`: full render-state redundancy filtering, granular `renderStateAffectsVertexUniforms()` dirtying, 9-bit incremental vertex-uniform mask, lightweight `m_preTransformedUniforms` (`XYZRHW`), pre-pass dirty-texture queue (`m_dirtyTextures`), lazy CPU mirrors on dynamic VB/IBs, reusable `m_scratchRgba`, 16-slot FVF cache, and streaming UP ring sub-allocator.
  - `IGfxBackend.h`: `GfxGpuDrawDesc::vertexUniforms` pointer (zero 2 KB stack copy) and `GfxDrawBindings::combinerVersion`.
  - `MiniAudioManager`: 64 MB LRU decoded PCM cache with zero-copy `ma_audio_buffer_init`.
  - `DeepCRC`: lazy allocation and skip memory recording / ASCII log pass outside MP / `GENERALSX_DEEP_CRC=1` (bit-identical CRC hashing preserved).
  - Render pipeline: `W3DShroud` dirty tracking + dirty-rect locks, `W3DPostProcess` static quad VBs + `willActivate()`, `W3DVolumetricShadow` discard epochs + cached stencil quad VB, `W3DProjectedShadow` hoisted state save/restore, `W3DTreeBuffer` cached model shadows, `W3DRadar` pre-pass overlay refresh, `W3DParticleSys` cached texture lookup, `Render2D` identity transform dedup, pure-visual CRT `<cmath>` calls in 11 visual `.cpp` files, Release FPS overlay + Low-End Hardware Preset.
  - Engine/Build: `FrameRateLimit` 0.5 ms POSIX spin margin, `thread_local` FPU fast-path, `CriticalSection` simplified recursive mutex (non-virtual destructors), `GameMemory` single-lock fast path + symmetric `GAMEMEMORY_EXPORT_ALLOC` for ThinLTO, `RTS_BUILD_OPTION_LTO=ON` in `linux64-deploy` / `macos-vulkan` / `win64`.
- **Wave 1 Linux-specific code already in tree (needs runtime validation)**:
  - `OpenGLBackend` and `VulkanBackend`: once-per-frame `SDL_GetWindowSizeInPixels()` cache.
  - `VulkanBackend`: optional on-disk `VkPipelineCache` load + atomic save.
- **Wave 5C (WebAssembly — done)**: WebGPU browser locked at **60.0 FPS** (`4.5–5.8 ms` @ 360–550 draws, `5.3–7.2 ms` @ 1,000–1,040 draws, `4.23 ms` @ 1,327 draws, `passBrk = 0`), Emscripten `-msimd128` + `-O3`, MiniAudio browser cap.

### Reference macOS Baseline (`macos_2p_vanilla_map.rep`, 1x, 60 FPS)
| Backend | `render - present` | `logic` | `pass_breaks` | OOS |
|---|---|---|---|---|
| **Metal** | `2.16–2.52 ms` avg (`6.4–8.3 µs/dx8-draw`) | `0.73–0.76 ms` | `0.0/s` | `0` |
| **DXVK** | `2.48–2.51 ms` avg (`8.0–9.2 µs/dx8-draw`) | — | — | `0` |

- `graphics_driver_test`: **37/37 PASSED**.

### Wave 5A Scope
- **In scope**: `Core/GeneralsX/Drivers/Graphics/Vulkan/` (`VulkanBackend.{h,cpp}`) and `Core/GeneralsX/Drivers/Graphics/OpenGL/` (`OpenGLBackend.{h,cpp}`, `GLFunctions.{h,cpp}`, `GLShaders.cpp`), plus `DXVK` Linux comparison baseline.
- **Out of scope**: Gameplay logic, `USE_DETERMINISTIC_MATH`, `-ffp-contract=off`, Windows/macOS/WASM backends (unless fixing a shared header/test regression).

---

## 2. Quick Start: Build, Deploy & Baseline Capture

### Prerequisites
- Build time: `libvulkan-dev` (so `find_package(Vulkan)` sets `SAGE_GFX_VULKAN=ON`).
- Runtime: `vulkan-tools` and Mesa/GPU Vulkan drivers (e.g., `mesa-vulkan-drivers`).
- If using Docker, rebuild `generalsx/linux-builder:latest` (`./scripts/env/docker/docker-build-images.sh linux`) if the cached image predates `libvulkan-dev`.

### Build Commands
**Native Linux (preferred if toolchain is installed):**
```bash
cmake --preset linux64-deploy -DRTS_BUILD_OPTION_TESTS=ON
cmake --build build/linux64-deploy --target z_generals g_generals graphics_driver_test -j$(nproc)
./build/linux64-deploy/Tests/Google/graphics_driver_test --gtest_brief=1
./scripts/build/linux/deploy-linux-zh.sh
./scripts/build/linux/deploy-linux.sh
```

**Docker-based Linux:**
```bash
./scripts/build/linux/docker-configure-linux.sh linux64-deploy
./scripts/build/linux/docker-build-linux-zh.sh linux64-deploy
./scripts/build/linux/docker-build-linux-generals.sh linux64-deploy
./scripts/build/linux/deploy-linux-zh.sh
./scripts/build/linux/deploy-linux.sh
```

### Baseline Replay Profiling (1x Speed — NO Fast-Forward)
Run from the deployed Zero Hour directory (`~/GeneralsX/GeneralsMD` or equivalent) using a real replay:
```bash
./GeneralsXZH -win -graphicsDriver vulkan -replay <replay.rep> -perfStats /tmp/perf_vulkan_before.csv
./GeneralsXZH -win -graphicsDriver opengl -replay <replay.rep> -perfStats /tmp/perf_opengl_before.csv
./GeneralsXZH -win -graphicsDriver dxvk   -replay <replay.rep> -perfStats /tmp/perf_dxvk_before.csv
```

Also verify Wave 1's `VkPipelineCache` warm-start speedup (run #1 cold vs run #2 warm) and confirm `SDL_GetWindowSizeInPixels()` is only queried once per frame.

### CSV Summary Helper
```bash
python3 - <<'PY'
import csv, statistics, sys
for path in ["/tmp/perf_vulkan_before.csv", "/tmp/perf_opengl_before.csv", "/tmp/perf_dxvk_before.csv"]:
    try:
        rows = list(csv.DictReader(open(path)))
    except FileNotFoundError:
        continue
    rows = [r for r in rows if float(r.get("draws", 0)) > 50]
    if not rows:
        print(path, "no gameplay rows"); continue
    rp = [float(r["render_ms"]) - float(r["present_ms"]) for r in rows]
    fm = [float(r["frame_ms"]) for r in rows]
    lg = [float(r["logic_ms"]) for r in rows]
    pb = [float(r["pass_breaks"]) for r in rows]
    dr = [float(r["draws"]) for r in rows]
    print(f"{path} (n={len(rows)}): r-p avg={statistics.mean(rp):.2f} med={statistics.median(rp):.2f} p95={sorted(rp)[int(len(rp)*0.95)]:.2f} ms | frame={statistics.mean(fm):.2f} | logic={statistics.mean(lg):.2f} | draws={statistics.mean(dr):.1f} | passBrk={statistics.mean(pb):.1f}")
PY
```

---

## 3. Task Group A — Vulkan 1.1+ Backend

Target file: `Core/GeneralsX/Drivers/Graphics/Vulkan/Source/VulkanBackend.cpp` (5,325 lines; PIMPL `VulkanBackend::Impl`). Line anchors are as of commit `8a954ddf5`.

### A1. Isolate Acquire/Fence Wait in `PerfStats::addPresentUs`
- **Where**: `VulkanBackend::beginPass()` around lines `4666–4708` (`vkWaitForFences` on `slot.inFlightFence` and `vkAcquireNextImageKHR`).
- **Problem**: Both calls block on GPU/swapchain presentation outside `DX8Wrapper::End_Scene()`, inflating `render_ms` instead of `present_ms`.
- **Fix**: Wrap `vkWaitForFences` and `vkAcquireNextImageKHR` in `GeneralsX::Diagnostics::PerfStats::ScopedTimer(&GeneralsX::Diagnostics::PerfStats::addPresentUs)` (same pattern as `MetalBackend.mm`'s `nextDrawable`).

### A2. Staging Ring Buffer & Pre-Pass Batched Uploads (Eliminate Per-Mip Fence Stalls & `pass_breaks`)
- **Where**: `uploadTextureMip()` (~lines `3898–3992`) and `updateBuffer()` `deviceLocal` path (~lines `4370–4445`).
- **Problem**:
  - Every upload calls `createBufferAlloc()` (a brand new `vkAllocateMemory()`).
  - When `!m_impl->frameStarted`, every single mip/buffer does a synchronous `vkQueueSubmit` + `vkWaitForFences`.
  - When `m_impl->frameStarted`, it calls `pauseRenderPassForCommandIfNeeded()` (`PerfStats::incPassBreak()`).
- **Fix**:
  - Add a persistent host-visible staging ring buffer (`kStagingRingBytes`, e.g., 16–32 MiB) per `FrameSlot` (or shared ring tracked by `completedFrameId`), sub-allocated with 256-byte alignment (`optimalBufferCopyOffsetAlignment`).
  - Batch `!frameStarted` uploads into `uploadCmdBuffer` and submit/wait once right before opening the first render pass (instead of once per mip).
  - Inspect `passBrk` in `/tmp/perf_vulkan_before.csv`: if dynamic textures/buffers still trigger mid-pass breaks during gameplay, evaluate host-visible staging copy-on-write or deferred pre-pass flushing (mirroring `MetalBackend.mm` Waves 3/3.5).

### A3. Persistent Descriptor Set Caching (Eliminate Per-Frame Wipe)
- **Where**: Descriptor allocation/update (~lines `2285–2386`) and pool reset in `beginPass()` (~line `4717`).
- **Problem**: `beginPass()` calls `vkResetDescriptorPool` and clears `slot.descriptorCache` every frame, forcing `vkAllocateDescriptorSets` + `vkUpdateDescriptorSets(6 writes)` for every texture/sampler pair every single frame.
- **Fix**:
  - Split descriptor sets (or cache persistently):
    - **Set 0**: dynamic UBOs (`vsBuffer` + `psBuffer`), allocated once per `FrameSlot` at device init (zero per-frame alloc/update!).
    - **Set 1**: persistent 4-stage `COMBINED_IMAGE_SAMPLER` sets cached across frames by `(views[0..3], samplers[0..3])`. Only evict/free entries referencing a texture when `destroyTexture()` retires that texture (after GPU completion).
  - Cache a single `defaultSampler` at init and skip `getOrCreateSampler(bindings.samplers[stage])` (~line `2302`) whenever `bindings.textures[stage] == RHI::kInvalidTexture`.

### A4. Slab / Block GPU Memory Sub-Allocator
- **Where**: `createBufferAlloc()` (~line `1002`), `createTexture()` (~line `3788`), depth/MSAA creation (~lines `1316`, `1379`).
- **Problem**: One `vkAllocateMemory` per resource risks hitting `maxMemoryAllocationCount` (often 4096 on older Intel/AMD/NVIDIA Linux drivers) and adds heavy driver allocation overhead.
- **Fix**: Implement a minimal slab sub-allocator (16–32 MiB `VkDeviceMemory` blocks per `memoryTypeIndex`, free-list sub-allocation respecting `alignment` and `bufferImageGranularity`; dedicated allocation fallback for oversized resources > block size / 4).

### A5. Per-Draw CPU Fast Paths (Parity with Metal & WebGPU)
- **O(1) flat vector handle tables**: Replace `std::unordered_map<RHI::TextureHandle, VkTextureResource> textures` and `buffers` (~lines `922–923`) with 1-indexed `std::vector` slot tables (`alive` flag + free lists).
- **`combinerVersion` cache**: In `bindPipelineAndDescriptors()` (~line `2576`), skip packing and `std::memcmp` when `hasLastCombinerUniforms && bindings.combinerVersion != 0u && bindings.combinerVersion == lastCombinerVersion && boundPsUboOffset != UINT32_MAX`. **Always fall through to `std::memcmp` when `combinerVersion == 0u`.**
- **Custom VS/PS uniform dirty skip**: Cache `lastCustomVsBlock` (~line `2500`) and `lastCustomPsBlock` (~line `2545`) with `std::memcmp` skip (reset cleanly on FFP↔custom transitions and frame reset).
- **Direct-in-place vertex uniform packing**: Replace return-by-value `packVulkanVertexUniformBlock()` (~line `2526`) with `packVulkanVertexUniformBlockInto()` writing directly into `mapped`, skipping matrices/materials/lights for `preTransformed` (`XYZRHW`) and skipping materials/lights when `lightingEnable == 0`.

---

## 4. Task Group B — OpenGL 3.3 Core Backend

Target files:
- `Core/GeneralsX/Drivers/Graphics/OpenGL/Include/OpenGLBackend.h` (340 lines)
- `Core/GeneralsX/Drivers/Graphics/OpenGL/Source/OpenGLBackend.cpp` (3,067 lines)
- `Core/GeneralsX/Drivers/Graphics/OpenGL/Include/GLFunctions.h` (and matching loader `.cpp`)
- `Core/GeneralsX/Drivers/Graphics/OpenGL/Source/GLShaders.cpp`

### B1. Persistent-Coherent Mapped Rings (`GL_ARB_buffer_storage` + 3.3 Core Fallback)
- **Where**: `uploadRingUbo()` (`OpenGLBackend.cpp:2287–2327`), `drawVertices()` (`:2630–2695`), and `present()` (`:3013–3025`).
- **Problem**: Every uniform update and `Draw*UP` call performs `glMapBufferRange` + `glUnmapBuffer`, and `present()` orphans active rings via `glBufferData(..., nullptr, GL_STREAM_DRAW)`.
- **Fix**:
  - Load `glBufferStorage` in `GLFunctions.{h,cpp}` when `GL_ARB_buffer_storage` (or GL 4.4+) is available.
  - Allocate triple-buffered persistent coherent rings (`GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT`) fenced per frame with `glFenceSync` / `glClientWaitSync`, turning per-draw uploads into plain `std::memcpy` + `glBindBufferRange`.
  - Retain the existing `MapBufferRange` + `BufferData` path as a clean fallback for strict OpenGL 3.3 drivers without `ARB_buffer_storage`.

### B2. Cache `u_flipY` Uniform Location
- **Where**: `OpenGLBackend::drawVertices()` (~line `2615`).
- **Problem**: Calls `m_gl.GetUniformLocation(prog, "u_flipY")` on every non-canonical custom-program draw.
- **Fix**: Store `{ GLuint program; GLint flipYLoc; }` in `m_customPrograms`, querying `u_flipY` once when linking in `getOrCreateProgram()`.

### B3. Remove Per-Target-Switch `glCheckFramebufferStatus` Stalls
- **Where**: `OpenGLBackend::beginPass()` (~line `2069`).
- **Problem**: Calls `m_gl.CheckFramebufferStatus(kGL_FRAMEBUFFER)` on target switches, forcing driver validation/sync.
- **Fix**: Gate behind `#if defined(_DEBUG)` or run validation only once when a new FBO attachment combination is created (keep `:1878` init-time check as-is).

### B4. Per-Draw CPU Fast Paths
- **`combinerVersion` cache**: In `applyPipelineAndBindings()` (~line `2526`), skip `packGLCombinerUniformBlock()` + `std::memcmp` when `m_hasLastCombinerBlock && bindings.combinerVersion != 0u && bindings.combinerVersion == m_lastCombinerVersion && useGamma == m_lastCombinerGamma`. Always fall through to `std::memcmp` when `combinerVersion == 0u`.
- **Custom VS/PS uniform dirty skip**: Cache `m_lastPsConstBlock` (`applyPipelineAndBindings()` ~line `2541`) and `m_lastVsCustomBlock` (`drawGpuBuffers()` ~line `2775`) with `std::memcmp` skip; reset in `resetStateCache()` and on FFP↔custom transitions.
- **Default sampler fast path**: Skip `getOrCreateSampler(bindings.samplers[stage])` (~line `2505`) when `bindings.textures[stage] == RHI::kInvalidTexture` using a cached default sampler.
- **O(1) flat vector handle tables**: Replace `m_textures` & `m_buffers` `std::unordered_map`s (`OpenGLBackend.h:328–329`) with 1-indexed `std::vector` slot tables (`alive` flag + free lists).
- **Fast-path `packGLVertexUniformBlock()`** (`GLShaders.cpp`): Skip copying matrices/materials/lights when `preTransformed` (`XYZRHW`) or `lightingEnable == 0` (preserve zero-init so `std::memcmp` remains deterministic).

---

## 5. Guardrails & Lessons from Waves 0–5C

1. **Present Timing**: `DX8Wrapper::End_Scene()` already times `Present()` in `PerfStats::addPresentUs()`. OpenGL's `SDL_GL_SwapWindow()` is already measured there; Vulkan's `vkWaitForFences`/`vkAcquireNextImageKHR` executes inside `beginPass()`, which is why Task A1 must wrap it explicitly.
2. **Determinism**: Never remove `-ffp-contract=off`, never touch `GameLogic` or `USE_DETERMINISTIC_MATH`. Verify **0 Out of Sync** on Linux replays (and ideally cross-check a macOS-recorded `.rep` on Linux).
3. **`combinerVersion == 0u`**: Synthetic/internal draws (e.g., quad clears) pass `0u`; never bypass `std::memcmp` when `combinerVersion == 0u`.
4. **Multi-MB UBO Orphaning Lesson (Wave 5C)**: Never call `glBufferData(nullptr)` on multi-MB rings every frame or mid-frame unless using persistent fenced mapping; prefer `ARB_buffer_storage` rings on OpenGL, and only orphan on wrap in the 3.3 fallback path.
5. **Dual-Game Parity**: Always build and verify BOTH `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) plus `graphics_driver_test`.
6. **Linux Case Sensitivity**: Keep include casing exact (`scripts/tooling/cpp/fixIncludesCase.sh` if needed).
7. **Commit & Docs Standards**:
   - Conventional Commits without `@` in subject/type (e.g., `perf(vulkan): ...`, `perf(opengl): ...`).
   - Do not use `#<number>` unless linking a real GitHub issue/PR.
   - Update `PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md` and `docs/WORKLOG/YYYY-MM-DIARY.md` before committing.

---

## 6. Definition of Done

- [x] Before/after CSV comparison table recorded for `vulkan`, `opengl`, and `dxvk` (1x speed, no fast-forward, `linux_2p_vanilla_map.rep`; see `PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md` Section 5A).
- [x] Wave 1 `VkPipelineCache` warm-start speedup (`vk_pipeline_cache_1002_6987_06802004.bin`, 111K; `w1 r-p` `642.71 ms` → `585.32 ms`) and `SDL_GetWindowSizeInPixels()` cache verified.
- [x] Vulkan `pass_breaks` reduced/eliminated during steady combat (`22.60/s` → `0.28/s`, `0.00/s` post-replay, `w1` `19` → `0`, `w2` `98` → `2`); `vkAllocateMemory` count drastically reduced (`18` calls for `2,092` sub-allocations across `3` active slab blocks).
- [x] `graphics_driver_test` **40/40 PASSED** on host display.
- [x] Both `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) built cleanly with ThinLTO (`linux64-deploy`).
- [x] **0 Out of Sync** on replay verification across all modified drivers (`linux_2p_vanilla_map.rep`). *(Pre-existing `macos_2p_vanilla_map.rep` frame-100 mismatch noted out of scope.)*
- [x] `PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md` Section 5A checked `[x]` and `docs/WORKLOG/YYYY-MM-DIARY.md` updated.
