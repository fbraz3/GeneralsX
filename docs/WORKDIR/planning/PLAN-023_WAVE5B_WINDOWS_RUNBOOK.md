# PLAN-023 — Wave 5B Windows Runbook (`D3D11` & `d3d8to9`)

> [!NOTE]
> Self-contained execution guide for continuing `PLAN-023` on the Windows workstation without broad repository exploration.
> **Branch**: `hardware_performance_optimization_analysis` (tip after Wave 5C: `8a954ddf5`)
> **Parent Roadmap**: [PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md](PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md)

## 1. Context & Baseline

### Already Completed (Do NOT Redo)
- **Waves 0–4B** (macOS verified, shared across all platforms):
  - `core_gx_perf_stats` runtime telemetry (`-perfStats [csv_path]`, `GENERALSX_PERF_STATS=1`, `GENERALSX_PERF_CSV=<path>`) + Tracy presets (`win64-profile`, `linux64-profile`, `macos-profile`).
  - `D3D8Frontend.cpp`: full render-state redundancy filtering, granular `renderStateAffectsVertexUniforms()` dirtying, 9-bit incremental vertex-uniform mask, lightweight `m_preTransformedUniforms` (`XYZRHW`), pre-pass dirty-texture queue (`m_dirtyTextures`), lazy CPU mirrors on dynamic VB/IBs, reusable `m_scratchRgba`, 16-slot FVF cache, and streaming UP ring sub-allocator.
  - `IGfxBackend.h`: `GfxGpuDrawDesc::vertexUniforms` pointer (zero 2 KB stack copy) and `GfxDrawBindings::combinerVersion`.
  - `MiniAudioManager`: 64 MB LRU decoded PCM cache with zero-copy `ma_audio_buffer_init`.
  - `DeepCRC`: lazy allocation and skip memory recording / ASCII log pass outside MP / `GENERALSX_DEEP_CRC=1` (bit-identical CRC hashing preserved).
  - Render pipeline: `W3DShroud` dirty tracking + dirty-rect locks, `W3DPostProcess` static quad VBs + `willActivate()`, `W3DVolumetricShadow` discard epochs + cached stencil quad VB, `W3DProjectedShadow` hoisted state save/restore, `W3DTreeBuffer` cached model shadows, `W3DRadar` pre-pass overlay refresh, `W3DParticleSys` cached texture lookup, `Render2D` identity transform dedup, pure-visual CRT `<cmath>` calls in 11 visual `.cpp` files, Release FPS overlay + Low-End Hardware Preset.
  - Engine/Build: `FrameRateLimit` 1.0 ms Windows spin margin (`cpuSpinRelax()` / `_mm_pause` / `YieldProcessor`), `thread_local` FPU fast-path, `CriticalSection` non-virtual destructors, `GameMemory` single-lock fast path + symmetric `GAMEMEMORY_EXPORT_ALLOC`, MSVC `RelWithDebInfo` `/Ob2` + `/fp:precise`, and `RTS_BUILD_OPTION_LTO=ON` in `win64` / `linux64-deploy` / `macos-vulkan`.
- **Wave 5C (WebAssembly — done)**: WebGPU browser locked at **60.0 FPS** (`4.5–5.8 ms` @ 360–550 draws, `5.3–7.2 ms` @ 1,000–1,040 draws, `4.23 ms` @ 1,327 draws, `passBrk = 0`), Emscripten `-msimd128` + `-O3`, MiniAudio browser cap.

### Reference macOS Baseline (`macos_2p_vanilla_map.rep`, 1x, 60 FPS)
| Backend | `render - present` | `logic` | `pass_breaks` | OOS |
|---|---|---|---|---|
| **Metal** | `2.16–2.52 ms` avg (`6.4–8.3 µs/dx8-draw`) | `0.73–0.76 ms` | `0.0/s` | `0` |
| **DXVK** | `2.48–2.51 ms` avg (`8.0–9.2 µs/dx8-draw`) | — | — | `0` |

- `graphics_driver_test`: **37/37 PASSED**.

### Wave 5B Scope
- **In scope**: Windows x64 (`win64` preset) — native `D3D11` (`Core/GeneralsX/Drivers/Graphics/D3D11/`) and `d3d8to9` comparison baseline + telemetry verification.
- **Out of scope**: Gameplay logic, `/fp:precise` determinism, non-Windows backends (unless fixing a shared header/test regression).

---

## 2. Quick Start: Build, Test & Baseline Capture (PowerShell / x64 Native Tools)

### Build & Unit Tests
```powershell
cmake --preset win64 -DRTS_BUILD_OPTION_TESTS=ON
cmake --build build/win64 --target z_generals g_generals graphics_driver_test --parallel
.\build\win64\Tests\Google\graphics_driver_test.exe --gtest_brief=1
```

### Baseline Replay Profiling (1x Speed — NO Fast-Forward)
Run from the deployed Zero Hour directory using a real `.rep` replay:
```powershell
.\GeneralsXZH.exe -win -graphicsDriver d3d11   -replay <replay.rep> -perfStats C:\Temp\perf_d3d11_before.csv
.\GeneralsXZH.exe -win -graphicsDriver d3d8to9 -replay <replay.rep> -perfStats C:\Temp\perf_d3d8to9_before.csv
```

Also sanity-check on Windows:
- Clean startup of MSVC ThinLTO (`/LTCG` + `/Ob2` + `/fp:precise`) binaries for both `GeneralsXZH.exe` and `GeneralsX.exe`.
- `FrameRateLimit` 1.0 ms Windows spin margin and CPU idle usage at 60 FPS cap.
- Release FPS overlay (`ShowFPS`) and Low-End Hardware Preset in the GeneralsX Options menu.
- `d3d8to9` telemetry (`DX8Wrapper::End_Scene` `present_ms` and `dx8_draws`).

### CSV Summary Helper
```powershell
python -c @"
import csv, statistics
for path in [r'C:\Temp\perf_d3d11_before.csv', r'C:\Temp\perf_d3d8to9_before.csv']:
    try:
        rows = list(csv.DictReader(open(path)))
    except FileNotFoundError:
        continue
    rows = [r for r in rows if float(r.get('draws', 0)) > 50]
    if not rows:
        print(path, 'no gameplay rows'); continue
    rp = [float(r['render_ms']) - float(r['present_ms']) for r in rows]
    fm = [float(r['frame_ms']) for r in rows]
    lg = [float(r['logic_ms']) for r in rows]
    pb = [float(r['pass_breaks']) for r in rows]
    dr = [float(r['draws']) for r in rows]
    print(f'{path} (n={len(rows)}): r-p avg={statistics.mean(rp):.2f} med={statistics.median(rp):.2f} p95={sorted(rp)[int(len(rp)*0.95)]:.2f} ms | frame={statistics.mean(fm):.2f} | logic={statistics.mean(lg):.2f} | draws={statistics.mean(dr):.1f} | passBrk={statistics.mean(pb):.1f}')
"@
```

---

## 3. Task Group A — D3D11 Backend

Target files:
- `Core/GeneralsX/Drivers/Graphics/D3D11/Include/D3D11Backend.h` (138 lines)
- `Core/GeneralsX/Drivers/Graphics/D3D11/Source/D3D11Backend.cpp` (3,411 lines; PIMPL `D3D11Backend::Impl`)
- `Core/GeneralsX/Drivers/Graphics/D3D11/Source/D3D11Shaders.cpp` (1,641 lines)

Line anchors below are verified as of commit `8a954ddf5`.

### A1. Cache `IASetVertexBuffers` & `IASetIndexBuffer`
- **Where**: `drawGpuBuffers()` (~lines `3341`, `3348`), `drawVertices()` (~lines `3257`, `3275`), and quad clear (~line `3166`).
- **Problem**: Unconditionally calls `IASetVertexBuffers` and `IASetIndexBuffer` on every draw call.
- **Fix**: Cache `boundVb0`, `boundVb0Stride`, `boundVb0Offset`, `boundDummyVb1`, `boundIb`, `boundIbFormat`, `boundIbOffset` on `Impl`. Reset them in `destroyDeviceObjectsOnly()`, `destroyBuffer()` (when the destroyed buffer matches), and before issuing redundant-check-free clears if needed.

### A2. Constant Buffer Binding Dedup & `vsCustomConstCB` Dirty Skip
- **Where**:
  - `vsCustomConstCB` upload & bind: `drawGpuBuffers()` (~lines `3319–3336`).
  - `vsCB` bind: `bindCommonState()` (~line `1543`).
  - `psCB` bind: `bindCommonState()` (~line `1557`).
  - `psConstCB` bind: `bindCommonState()` (~line `1572`).
- **Problem**:
  - `vsCustomConstCB` uploads on every custom-VS draw with no `std::memcmp` dirty skip (unlike `psCB` / `psConstCB`).
  - All 4 CB slots re-call `VSSetConstantBuffers` / `PSSetConstantBuffers` on every upload even though the `ID3D11Buffer *` pointers never change.
- **Fix**:
  - Add `hasLastVsCustomBlock` + `lastVsCustomBlock` with `std::memcmp` skip in `drawGpuBuffers()` (reset on device reset and FFP↔custom VS transitions).
  - Bind `vsCB` (VS slot 0), `vsCustomConstCB` (VS slot 2), `psCB` (PS slot 0), and `psConstCB` (PS slot 1) once on device creation/reset (or track bound CB pointers), so updates only perform `Map(WRITE_DISCARD)` + `memcpy` + `Unmap`.

### A3. `combinerVersion` Cache, Default Sampler Fast Path & Direct-In-Place Vertex Uniform Packing
- **Where**: `bindCommonState()` (~lines `1538`, `1549`, `1591`) and `D3D11Shaders.cpp`.
- **Fix**:
  - **`combinerVersion` cache**: Skip `packD3D11CombinerUniformBlock()` + `std::memcmp` when `hasLastPsBlock && bindings.combinerVersion != 0u && bindings.combinerVersion == lastCombinerVersion && gammaEnable == lastCombinerGamma`. **Always fall through to `std::memcmp` when `combinerVersion == 0u`.**
  - **Default sampler fast path**: Cache a single `defaultSampler` at init and skip `getOrCreateSamplerState(bindings.samplers[s])` (~line `1591`) whenever `bindings.textures[s] == RHI::kInvalidTexture`.
  - **Direct-in-place vertex uniforms**: Replace return-by-value `packD3D11VertexUniformBlock()` (~line `1538`) with `packD3D11VertexUniformBlockInto()` writing directly into `mapped.pData` (`Map(vsCB, WRITE_DISCARD)`), skipping matrices/materials/lights for `preTransformed` (`XYZRHW`) and skipping materials/lights when `lightingEnable == 0`.

### A4. O(1) Flat Vector Handle Tables
- **Where**: `Impl::textures` and `Impl::buffers` (`D3D11Backend.cpp:647–648`).
- **Fix**: Replace both `std::unordered_map`s with 1-indexed `std::vector` slot tables (`alive` flag + free lists). Update all call sites (`createTexture`, `destroyTexture`, `uploadTextureMip`, `copyTexture`, `readbackTexture`, `beginPass`, `bindCommonState`, `createBuffer`, `destroyBuffer`, `updateBuffer`, `mapBuffer`, `unmapBuffer`, `drawGpuBuffers`, `destroyDeviceObjectsOnly`).

### A5. Eliminate `res.shadow` Heap Churn & Unnecessary Full-Buffer Copy
- **Where**: `updateBuffer()` (~lines `2861–2894`) and `mapBuffer()` (~lines `2945–2948`).
- **Problem**: `mapBuffer()` calls `res.shadow.clear(); res.shadow.shrink_to_fit();` on `Discard`, causing repeated heap dealloc/realloc when partial `Default` updates alternate with `Discard`.
- **Fix**: Add `bool shadowValid = false;` and remove `shrink_to_fit()`. Only populate/copy `res.shadow` when a partial `Default` update on a `Dynamic` buffer actually needs to preserve prior bytes across `D3D11_MAP_WRITE_DISCARD`.

### A6. Guard `PSSetShaderResources(0, 4, nullSrvs)` in `beginPass()`
- **Where**: `beginPass()` (~lines `2991–2993`).
- **Problem**: Unconditionally unbinds all 4 PS SRV slots on every target switch even when binding the swapchain backbuffer (`target.colorTexture == RHI::kInvalidTexture && target.depthTexture == RHI::kInvalidTexture`), where no RTV/SRV hazard exists.
- **Fix**: Only unbind SRV slots whose `boundSRVs[s]` actually match the incoming `colorTexture` or `depthTexture` SRV.

### A7. Safe Incremental / LRU `trimStateCache()`
- **Where**: `trimStateCache()` (~lines `87–96`), called at lines `1210`, `1247`, `1284`, `1318`, `1354`.
- **Problem**: Wiping 100% of the state cache when reaching `kMaxStateCacheEntries` risks releasing a currently bound D3D11 state object and introduces hitch spikes.
- **Fix**: Evict incrementally (e.g., LRU or oldest half) while strictly preserving currently bound state keys (`boundBlendKey`, `boundDepthStencilKey`, `boundRasterizerKey`, `boundSamplers`, `boundInputLayout`).

---

## 4. Task Group B — `d3d8to9` Baseline & Parity Check

Target directory: `Core/GeneralsX/Drivers/Graphics/D3D8To9/Source/D3D8To9GraphicsDriver.cpp`.

- Compare `d3d8to9` vs `d3d11` on identical replays (`1x` speed, no fast-forward).
- Validate `PerfStats` telemetry (`present_ms`, `dx8_draws`, `frame_ms`), VSync / `FrameRateLimit` pacing, post-process + shadow overhead, and **0 Out of Sync** parity.

---

## 5. Guardrails & Lessons from Waves 0–5C

1. **Determinism**: Strictly preserve `/fp:precise` (never `/fp:fast`). Validate **0 Out of Sync** on Windows replays (and cross-check a macOS-recorded `.rep` on Windows if available).
2. **`Present()` Timing**: `DX8Wrapper::End_Scene()` already times `Present()` in `PerfStats::addPresentUs()`. Ensure `swapChain->Present()` in `D3D11Backend::present()` (~line `3380`) is **not** double-counted.
3. **`combinerVersion == 0u`**: Synthetic/internal draws (e.g., quad clears) pass `0u`; always fall through to `std::memcmp` when `combinerVersion == 0u`.
4. **Dual-Game Parity**: Always build and verify BOTH `z_generals` (`GeneralsXZH.exe`) and `g_generals` (`GeneralsX.exe`) plus `graphics_driver_test.exe`.
5. **Commit & Docs Standards**:
   - Conventional Commits without `@` in subject/type (e.g., `perf(d3d11): ...`).
   - Do not use `#<number>` unless linking a real GitHub issue/PR.
   - Update `PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md` and `docs/WORKLOG/YYYY-MM-DIARY.md` before committing.

---

## 6. Definition of Done

- [ ] Before/after CSV comparison table recorded for `d3d11` and `d3d8to9` (1x speed, no fast-forward).
- [ ] MSVC ThinLTO (`/LTCG` + `/Ob2` + `/fp:precise`) startup, FPS overlay, and Low-End Hardware Preset verified on Windows.
- [ ] `graphics_driver_test.exe` **37/37+ PASSED**.
- [ ] Both `z_generals` (`GeneralsXZH.exe`) and `g_generals` (`GeneralsX.exe`) built cleanly under `win64`.
- [ ] **0 Out of Sync** on replay verification across `d3d11` and `d3d8to9`.
- [ ] `PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md` Section 5B checked `[x]` and `docs/WORKLOG/YYYY-MM-DIARY.md` updated.
