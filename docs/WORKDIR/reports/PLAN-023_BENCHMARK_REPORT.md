# PLAN-023 — Hardware Performance Benchmark Report (Before & After)

> [!NOTE]
> Release-ready benchmark summary for the `PLAN-023` hardware performance optimization cycle on branch `hardware_performance_optimization_analysis`.
> **Parent Roadmap**: [PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md](../planning/PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md)
> **Status**: All planned platform waves complete — macOS (`Metal`, `DXVK`), WebAssembly (`WebGPU`), Linux (`Vulkan`, `OpenGL`, `DXVK` — Wave 5A), and Windows x64 (`D3D11`, `d3d8to9` — Wave 5B, iGPU + dGPU).

## Executive Summary

- **Native Metal (macOS, Apple M1)**:
  - Mid-pass render breaks reduced from **`112.0/s` (peak `321/s`)** down to **`0.0/s`** (**-100%** across 3,319+ texture uploads).
  - Real CPU + GPU-encoding render cost (`render - present`) dropped from **`3.27 ms`** to **`2.15–2.52 ms`** (**-23% to -34%**).
  - Post-load first-second spike (`w=2`) improved from **`7.25 ms` (`41.5 FPS`)** to **`3.02–3.53 ms`** (**~2.1×–2.4× faster**).
  - Per-draw CPU cost dropped **`-10%` to `-24.5%`** vs Wave 3.5, overtaking DXVK by **`10%–19%` per draw** (`6.42–8.27 µs` vs `7.96–9.15 µs`) with **zero pipeline compilation stutters**.
- **DXVK over MoltenVK (macOS, Apple M1)**:
  - Steady-state `render - present` improved from **`2.78 ms`** to **`2.38–2.51 ms`** (**-10% to -14%**); `p95` peak dropped **`-22%`** (`32.95 ms` → `25.70 ms`).
- **Linux Native Vulkan 1.1+ & OpenGL 3.3 Core (Wave 5A)**:
  - **Vulkan** (Radeon 540X dGPU): `w1` load dropped **`1980.03 ms` → `585.32 ms`** (**-70.4%** warm cache), `w2` spike **`46.19 ms` → `4.20 ms`** (**-90.9%**), steady `r-p` **`2.35 ms` avg (`2.16 ms` med, `7.4 µs/draw`, `59.8 FPS`)**, `pass_breaks` **`22.60/s` → `0.28/s`** (**-98.8%**, `0.00/s` post-replay), and **`2,092` sub-allocations packed into `18` `vkAllocateMemory` calls** (**-99.1%**).
  - **OpenGL 3.3 Core** (Vega 8 iGPU, `PersistentRings: yes`): `w1` load dropped **`838.16 ms` → `519.52 ms`** (**-38.0%**) and per-draw CPU cost fell **`11.7 µs/draw` → `8.8 µs/draw`** (**-25%**), **`0.00/s` pass breaks**.
- **WebAssembly + WebGPU (Browser on Apple M1)**:
  - Locked **`60.0 FPS`** across menu (`2.5–3.3 ms`), gameplay (`4.5–7.2 ms` up to `1,040 draws/frame`), and `ScoreScreen.wnd` (`4.23 ms` at `1,327 draws/frame`), with **`0` pass breaks**.
  - Full `24:39` retail replay simulated headlessly in Node.js in **`43.69 s` (~34× real-time)** with **`443/443` CRC checks verified**.
- **Windows x64 Native D3D11 & `d3d8to9` (Wave 5B)**:
  - **D3D11** (AMD Radeon Vega 8 iGPU): locked **`59.9–60.0 FPS`**, steady `r-p` **`1.016 ms` → `0.958 ms` avg (`0.934 ms` med, `5.08 µs/draw`, −6.4%)**, **`0.00/s` pass breaks**, **`3.2×` faster per draw** than `d3d8to9` (`16.33 µs/draw`).
  - **D3D11** (Radeon 540X Series dGPU, auto-selected after DXGI 1.6 LUID fix): locked **`60.0 FPS`**, steady `r-p` **`1.391 ms` avg (`7.34 µs/draw`)** on `linux_2p_vanilla_map.rep` and **`1.635 ms` avg (`7.15 µs/draw`)** on `macos_2p_vanilla_map.rep`, **`2.1×–2.2×` faster per draw** than `d3d8to9` (`15.00–16.08 µs/draw`), **`0.00/s` pass breaks**.
- **Cross-Platform Determinism**: **`0` Out of Sync** across every verified macOS Metal/DXVK, WebGPU/WebGL2, Linux `linux_2p_vanilla_map.rep`, and Windows `linux_2p_vanilla_map.rep` / `macos_2p_vanilla_map.rep` replay run. `graphics_driver_test`: **`37/37 PASSED`** (macOS) / **`40/40 PASSED`** (Linux) / **`46/46 PASSED`** (Windows).

---

## Test Hardware & Software Environment (macOS)

| Component | Specification |
|---|---|
| **SoC / CPU** | Apple M1 (8 cores: 4 Performance + 4 Efficiency, ARM64) |
| **Memory** | 8 GB Unified Memory (UMA) |
| **GPU** | Apple M1 8-core Integrated GPU (Metal 4 support) |
| **Displays** | 2560×1600 Retina (built-in) + 1920×1080 FHD (external) |
| **Operating System** | macOS 27.3 (Build `26C62`, `arm64-apple-darwin27.3.0`) |
| **Native Compiler** | Apple Clang `21.0.0` (`clang-2100.5.3.3`) |
| **Native Build Preset** | `macos-vulkan` (`RelWithDebInfo`, `-O3`, ThinLTO `RTS_BUILD_OPTION_LTO=ON`, `-ffp-contract=off`) |
| **DXVK Stack** | DXVK v2.6 (`generalsx-macos-v2.6`) over LunarG Vulkan SDK `1.4.341.1` / MoltenVK |
| **WASM Toolchain** | Homebrew Emscripten `7.0.1-git` (LLVM/Clang `24.0.0`), `Release`, `-O3`, `-msimd128`, `-ffp-contract=off` (`aabtreebuilder.cpp` isolated with `-mno-simd128`) |
| **Primary Workload** | Retail Zero Hour replay `macos_2p_vanilla_map.rep` (`1×` speed, 60 FPS cap, no fast-forward, `-perfStats` CSV telemetry, full render + audio + CRC checks) |
| **Browser Workload** | Local `serve-webgpu.py` serving `web/dist` + dual-driver `GeneralsXZH.{js,wasm,data}` with `?driver=webgpu&args=-perfStats` |
| **Headless WASM Workload** | `scripts/qa/smoke/run-wasm-replay.mjs` (`macos_2p_vanilla_map.rep`, full `24:39` 30 Hz match) |

> **Methodology Note**: `render - present` subtracts VSync/swapchain presentation wait (`[CAMetalLayer nextDrawable]` / `Present()`) from total `render_ms`, isolating real CPU + GPU command-encoding cost per frame. Early Wave 1 runs ran in fast-forward mode and lacked `nextDrawable` timing isolation; Wave 2 onward uses strictly comparable `1×` speed captures.

---

## macOS Native — Metal Backend (Before vs After)

| Metric (`macos_2p_vanilla_map.rep`, 1× / 60 FPS) | Wave 1 / 2 (Before) | Wave 3 | Wave 3.5 | Wave 4A | Wave 4B / Final (ThinLTO) | Total Change |
|---|---:|---:|---:|---:|---:|---|
| **`pass_breaks / s` (avg / peak)** | `112.0` / `321` | `46.6` / `64` | `0.0` / `0` | `0.0` / `0` | **`0.0` / `0`** | **-100%** (0 across 3,319+ uploads) |
| **`render - present` (steady 74s window)** | `3.27 ms` (max `4.39`) | `2.96 ms` (max `3.84`) | `2.82 ms` (med `2.80`, max `3.52`) | `2.69 ms` (med `2.59`) | **`2.15–2.41 ms`** (med `2.08–2.27`) | **-26% to -34%** |
| **`render - present` (full session)** | `3.27 ms` | `2.96 ms` | `2.82 ms` | `2.95 ms` (`449.4` dx8/f) | **`2.16–2.52 ms`** (`329.7` dx8/f) | **-23% to -34%** |
| **CPU cost per draw (`µs / dx8-draw`)** | — | — | `8.50 µs` | `6.67–7.37 µs` | **`6.42–8.27 µs`** | **-10% to -24.5%** vs Wave 3.5 |
| **Post-load spike (`w=2`, 1st sec)** | `7.25 ms` (`41.5 FPS`, `233` pBrk) | `3.63 ms` (`51.3 FPS`, `60` pBrk) | `3.38 ms` (`51.3 FPS`, `0` pBrk) | `3.92 ms` (`0` stutters) | **`3.02–3.53 ms`** | **~2.1×–2.4× faster** |
| **`p95_ms` peak** | `32.93 ms` | `24.18 ms` | — | — | **~18–20 ms** (locked 60 FPS) | **~-39% to -45%** |
| **`logic_ms` (full session)** | — | — | — | `0.851 ms` | **`0.734–0.760 ms`** | **-11% to -14%** vs Wave 4A |
| **`up_draws / frame` (`DrawPrimitiveUP`)** | `6.0/f` (W1) → `1.93/f` (W2) | `2.01/f` | `2.00/f` | — | **`2.00/f`** | **-67%** since Wave 1 |
| **`tex_uploads / s`** | `104–155/s` (W1) → `49.8/s` (W2) | `49.8/s` | `8/s` idle (was `64/s`) | — | **`8/s` idle / `~40–50/s` active** | **-60% to -95%** |
| **`vu_rebuilds / RHI draw`** | `78.7%` (`489/f`) | `71.6%` (`401/f`) | direct-in-place packing | direct-in-place packing | **direct-in-place packing** | **Eliminated 2 KB stack copies** |
| **Audio LRU cache hit rate** | `0%` (decoded per play) | `88.7%` (`0.013 ms` med) | — | `94.8%` (`2,197` / `121`) | **`89%–95%`** | **Zero repeat FFmpeg decode stalls** |
| **`crc_ms` / Out of Sync** | `0.002 ms` / `0` OOS | `0.002 ms` / `0` OOS | `0.002 ms` / `0` OOS | `0.016 ms` (`73` checks) / `0` OOS | **`0.014–0.016 ms` (`31–32` checks) / `0` OOS** | **100% deterministic** |

---

## macOS Native — DXVK (MoltenVK) Backend (Before vs After)

| Metric (`macos_2p_vanilla_map.rep`, 1× / 60 FPS) | Wave 2 | Wave 3 | Wave 3.5 | Wave 4A | Wave 4B / Final (ThinLTO) | Total Change |
|---|---:|---:|---:|---:|---:|---|
| **`render - present` (steady)** | `2.78 ms` (med `2.86`, max `3.62`) | `2.32 ms` (med `2.30`, max `3.29`) | `2.34 ms` (med `2.23`, max `3.09`) | `2.89 ms` (74s) / `2.99 ms` (full `423.6` dx8/f) | **`2.38–2.51 ms`** (med `2.17–2.46`) | **-10% to -17%** |
| **`p95_ms` peak** | `32.95 ms` | `25.70 ms` | — | — | — | **-22%** (W2 → W3) |
| **CPU cost per draw (`µs / dx8-draw`)** | — | — | `8.3 µs` | `7.27–8.21 µs` | **`7.96–9.15 µs`** | Comparable across draw loads |
| **`logic_ms`** | `0.99 ms` | — | `1.094 ms` | `1.016 ms` | **`0.829–0.855 ms`** | **-14% to -18%** |
| **Post-load / shader stutters (`w=2..5`)** | — | `8.80 ms` (`w=2`) | — | `7.94 ms` + `451–750 ms` stutters | `5.02–7.37 ms` + `502 ms` stutter | Pipeline compile hitches remain on DXVK |
| **Audio LRU cache hit rate** | `91.5%` | `91.8%` | `82.6%` | `92.9%` (`1,764` / `135`) | **`83%–93%`** | **Consistent hit rate** |
| **`crc_ms` / Out of Sync** | `0.003 ms` / `0` OOS | `0.002 ms` / `0` OOS | `0.003 ms` / `0` OOS | `0.018 ms` (`62` checks) / `0` OOS | **`0.010–0.020 ms` (`30–38` checks) / `0` OOS** | **100% deterministic** |

### Head-to-Head: Native Metal vs DXVK (Wave 4 Final, Apple M1)

| Metric | **Metal Native** | **DXVK (MoltenVK)** | Advantage |
|---|---:|---:|---|
| **`render - present` (full)** | `2.16–2.52 ms` avg | `2.48–2.51 ms` avg | **Up to -13% lower** (Metal) |
| **CPU cost per draw (full)** | **`6.42–8.27 µs`** | `7.96–9.15 µs` | **10%–19% cheaper per draw** (Metal) |
| **CPU cost per draw (first 74s)** | **`8.23 µs`** | `9.98 µs` | **-17.5% cheaper** (Metal) |
| **Post-load spike (`w=2`)** | **`3.02–3.53 ms`** | `5.02–7.37 ms` | **~1.4×–2.4× faster** (Metal) |
| **Early-match shader compile stutters** | **`0` stutters** | `451–750 ms` spikes | **Stutter-free** (Metal) |
| **`logic_ms` (full)** | **`0.734–0.760 ms`** | `0.829–0.855 ms` | **-11% lower** (Metal) |

> **Why DXVK initially looked slightly ahead in Wave 2**: Metal had `112/s` mid-pass breaks (`pauseEncoderForBlitIfNeeded`), `std::unordered_map` lookups, 2 KB vertex uniform copies, and uncached constants. Once Waves 3–4B eliminated those bottlenecks, native Metal pulled ahead cleanly in both per-draw CPU cost and stutter-free frame pacing while avoiding the entire `DX8 → DX9 → Vulkan → MoltenVK → Metal` translation stack.

---

## WebAssembly + WebGPU (Browser on Apple M1 — Wave 5C)

### Live Browser Telemetry (`-perfStats` via `serve-webgpu.py`)

| Scenario | Draws / Frame | FPS | `frame_ms` | `render_ms` | `logic_ms` | `present_ms` | `pass_breaks` |
|---|---:|---:|---:|---:|---:|---:|---:|
| **Main Menu** | `138–163` | **`60.0`** | `2.5–3.3 ms` | `2.3–3.1 ms` | `0.01–0.02 ms` | `0.06–0.07 ms` | **`0`** |
| **Gameplay (light/medium)** | `360–550` | **`60.0`** | `4.5–5.8 ms` | `3.8–4.7 ms` | `0.3–0.8 ms` | `0.4–0.5 ms` | **`0`** |
| **Gameplay (heavy)** | `1,000–1,040` | **`60.0`** | `5.3–7.2 ms` | `5.1–6.1 ms` | `0.25–1.1 ms` | `0.6–0.7 ms` | **`0`** |
| **`ScoreScreen.wnd`** | `1,327` | **`60.2`** | **`4.23 ms`** | **`4.02 ms`** | `0.01 ms` | `1.09 ms` | **`0`** |

### Headless Node.js Simulation (`macos_2p_vanilla_map.rep`, full `24:39` 30 Hz match)

| Build | Binary Size (`.js` / `.wasm`) | Frame 100 CRC | Full Replay Checks | Wall Time | `AUDIO_SKIP` Spam |
|---|---|---|---|---:|---:|
| **WebGPU** (`-O3 -msimd128`) | `320K` / `16M` | `0x318EE459` (MATCH) | **`443/443` (0 OOS)** | `164.01 s` *(concurrent build)* | **`0`** |
| **WebGL2** (`-O3 -msimd128`) | `277K` / `16M` | `0x318EE459` (MATCH) | **`443/443` (0 OOS)** | **`43.69 s` (~34× real-time)** | **`0`** |

> **Browser Backend Note**: WebGPU is now the primary/sole active browser performance target. In live testing on macOS WebKit/ANGLE-Metal, WebGL2 dropped to `10–12 FPS` even at `350–396 draws/frame` (`render_ms` was only `2.0–2.4 ms` CPU) due to browser IPC and `init_to_zero` overhead. An experimental multi-MB UBO ring buffer in `WebGLBackend` was reverted after triggering zero-fill stalls; removal of the legacy WebGL2 backend is tracked separately outside this branch.

---

## Cross-Platform Engine & Memory Improvements

| Subsystem | Before | After | Benefit |
|---|---|---|---|
| **`DeepCRC`** (`XferDeepCRC`) | 72 MB allocated upfront; memory recording & ASCII log every run | Lazy alloc; skip recording outside MP / `GENERALSX_DEEP_CRC=1` (bit-identical CRC preserved) | Saves 72 MB RAM + eliminates solo/replay overhead |
| **`MiniAudioManager`** | Synchronous FFmpeg decode + copy per play | 64 MB LRU decoded PCM cache + zero-copy `ma_audio_buffer_init` | `89%–95%` cache hit rate, median `0.013–0.021 ms` |
| **`D3D8Frontend`** | Unfiltered state calls, full uniform rebuilds, heap alloc per UP draw | State dedup, 9-bit incremental dirty mask, `XYZRHW` fast path, pre-pass dirty texture queue, UP ring, lazy dynamic CPU mirrors | Fewer backend calls, lower RAM, zero mid-pass texture flushes on UMA |
| **Rendering (`W3D*` / `WW3D2`)** | Unconditional shroud uploads, UP quads in post-process & stencil shadows, per-frame tree shadow projection, `WWMath` software calls in visuals | Dirty-rect shroud, static post-process & stencil quad VBs, cached model shadows, pre-pass radar overlay, CRT `<cmath>` in 11 visual `.cpp` files | Lower CPU + GPU memory churn on all platforms |
| **Build & Tooling** | `-O2` in `RelWithDebInfo`, no LTO, no release FPS HUD | `-O3` / `/Ob2`, ThinLTO (`RTS_BUILD_OPTION_LTO=ON`, deterministic `-ffp-contract=off` / `/fp:precise`), Release FPS overlay + Low-End Hardware Preset | Faster binaries + built-in telemetry & older-GPU preset |
| **Automated Tests** | — | `graphics_driver_test` | **`37/37` (macOS) / `40/40` (Linux) / `46/46` (Windows)** |

---

## Release Notes Highlight Snippet (Ready to Copy)

```markdown
### Performance & Low-End Hardware Optimizations

GeneralsX received a major rendering, audio, memory, and build-time optimization pass across macOS, Linux, Windows, and WebAssembly while preserving 100% deterministic replay parity (**0 Out of Sync**).

**Measured on Apple M1 (8 GB Unified Memory, macOS 27.3, `macos_2p_vanilla_map.rep`, 1× speed / 60 FPS cap):**
- **Native Metal (macOS)**: eliminated all mid-pass render breaks (`112/s` avg, `321/s` peak → **`0/s`**), reduced real render CPU cost by **`23%–34%`** (`3.27 ms` → **`2.15–2.52 ms`**), cut post-load first-second spike by **~2.1×–2.4×** (`7.25 ms` → **`3.02–3.53 ms`**), and overtook DXVK by **`10%–19%` per draw** (`6.42–8.27 µs` vs `7.96–9.15 µs`) with zero shader compilation stutters.
- **DXVK (MoltenVK, macOS)**: lowered steady-state render CPU cost from `2.78 ms` to **`2.38–2.51 ms`** (**-10% to -17%**) and reduced peak `p95` frame times by **`22%`**.
- **Linux Native Vulkan 1.1+ & OpenGL 3.3 Core** (`linux_2p_vanilla_map.rep`, 1× speed):
  - **Vulkan** (Radeon 540X dGPU): `w1` load **`1980.03 ms` → `585.32 ms`** (**-70.4%** warm cache), `w2` spike **`46.19 ms` → `4.20 ms`** (**-90.9%**), steady **`2.35 ms` avg (`7.4 µs/draw`, `59.8 FPS`)**, `pass_breaks` **`22.60/s` → `0.28/s`** (**-98.8%**), and **`2,092` sub-allocations packed into `18` `vkAllocateMemory` calls** (**-99.1%**).
  - **OpenGL 3.3 Core** (Vega 8 iGPU, persistent-coherent mapped rings): `w1` load **`838.16 ms` → `519.52 ms`** (**-38.0%**) and per-draw CPU cost **`11.7 µs/draw` → `8.8 µs/draw`** (**-25%**), **`0.00/s` pass breaks**.
- **Windows x64 Native D3D11 & `d3d8to9`** (Vega 8 iGPU & Radeon 540X dGPU, 1× speed / 60 FPS cap):
  - **D3D11** (Vega 8 iGPU): locked **`59.9–60.0 FPS`**, steady **`0.958 ms` avg (`5.08 µs/draw`, −6.4% vs baseline)**, **`0.00/s` pass breaks**, **`3.2×` faster per draw** than `d3d8to9`.
  - **D3D11** (Radeon 540X dGPU, auto-selected via DXGI 1.6 LUID fix): locked **`60.0 FPS`**, steady **`1.391–1.635 ms` avg (`7.15–7.34 µs/draw`)**, **`2.1×–2.2×` faster per draw** than `d3d8to9`, **`0.00/s` pass breaks**, **0 Out of Sync** on both Linux and macOS replays.
- **WebAssembly + WebGPU**: locked **`60.0 FPS`** in the browser up to `1,000+` draws/frame (`4.5–7.2 ms`, `0` pass breaks), with `-O3` + deterministic `-msimd128` simulating a full `24:39` match headlessly in **`43.69 s` (~34× real-time)**.
- **Memory & Audio**: lazy `DeepCRC` allocation removes **72 MB** upfront RAM in solo/replay sessions; a new **64 MB LRU PCM cache** in MiniAudio reaches **`89%–95%` hit rate** (median `0.013–0.021 ms`).
- **New User-Facing Features**: Release-build **FPS / frame-time overlay** (`ShowFPS`), one-click **Low-End Hardware Preset** in the GeneralsX menu, and runtime `-perfStats [csv]` profiling telemetry.
- **Build Optimizations**: upgraded `RelWithDebInfo` to `-O3` / `/Ob2` and enabled **ThinLTO** (`RTS_BUILD_OPTION_LTO=ON`) for deploy presets while preserving strict cross-platform determinism (`-ffp-contract=off` / `/fp:precise`).
```

---

## Verified Linux Results (`linux64-deploy` — Wave 5A)
> Runbook: [PLAN-023_WAVE5A_LINUX_RUNBOOK.md](../planning/PLAN-023_WAVE5A_LINUX_RUNBOOK.md)
> Captured in `generalsx/linux-builder:latest` (ThinLTO), `linux_2p_vanilla_map.rep`, `1×` speed, 45s window. Host `graphics_driver_test`: **`40/40 PASSED`** (`1.59 s` vs `6.22 s` baseline).

### Test Hardware & Software Environment (Linux x86_64)

| Component | Specification |
|---|---|
| **CPU** | AMD Ryzen 5 3500U with Radeon Vega Mobile Gfx (4 cores / 8 threads, `x86_64`) |
| **Memory** | 9.1 GiB OS-visible RAM (~2 GiB UMA carved out for Vega 8 iGPU) |
| **iGPU** | AMD Radeon Vega 8 Graphics (`0x1002:0x15d8`, Mesa `radeonsi` / ACO OpenGL 4.6 & `RADV RAVEN` Vulkan `1.4.354`) |
| **dGPU** | AMD Radeon 540X Series (`0x1002:0x6987`, Mesa `RADV POLARIS12` Vulkan `1.4.354` — used by Vulkan & DXVK) |
| **Display / Session** | 1366×768 built-in panel (windowed 1280×720), KDE Plasma on Wayland (`XDG_SESSION_TYPE=wayland`) |
| **Operating System** | Ubuntu 26.04.1 LTS (`Linux 7.0.0-48-generic`) |
| **Graphics Stack** | Mesa `26.2.4-1ubuntu1~26.04.1` (`mesa-vulkan-drivers` / `libgl1-mesa-dri`), DXVK v2.6 (SDL3 WSI) |
| **Compiler / Build** | GCC `15.2.0` (`generalsx/linux-builder:latest`, `linux64-deploy` `Release`, `-O3`, ThinLTO `RTS_BUILD_OPTION_LTO=ON`, `-ffp-contract=off`) |
| **Workload** | `linux_2p_vanilla_map.rep` (`1×` speed, VSync / 60 FPS cap, 45s capture, `-perfStats` CSV telemetry) |

### Benchmark Table (Radeon 540X dGPU & Vega 8 iGPU, VSync / 60 FPS Cap)

| Backend (GPU) | Phase | FPS | `w1` load `r-p` | `w2` spike `r-p` | Steady `r-p` (`w≥4`) | `p95` | Per-draw | `pass_breaks` | `present_ms` | `logic_ms` | OOS |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **Vulkan** (Radeon 540X dGPU) | Before (`125.5` d/f) | `20.0` *(Wayland occluded)* | `1980.03 ms` (`pb=19`) | `46.19 ms` (`pb=98`) | `48.64 ms` avg (`48.86` med) | `49.29 ms` | — *(wait mixed in)* | `22.60/s` (max `25`) | `0.22 ms` | `0.39 ms` | `0` |
| **Vulkan** (Radeon 540X dGPU) | **After Cold** (`315.3` d/f) | **`59.8`** | `642.71 ms` (`pb=0`) | `4.31 ms` (`pb=2`) | **`2.43 ms` avg (`2.39` med)** | **`2.81 ms`** | **`7.7 µs/draw`** | **`0.30/s`** (max `6`) | `13.08 ms` | `0.24 ms` | `0` |
| **Vulkan** (Radeon 540X dGPU) | **After Warm** (`316.0` d/f) | **`59.8`** | **`585.32 ms`** (`pb=0`, `−70.4%`) | **`4.20 ms`** (`pb=2`, `−90.9%`) | **`2.35 ms` avg (`2.16` med)** | **`2.94 ms`** | **`7.4 µs/draw`** | **`0.28/s`** (`−98.8%`) | `13.57 ms` | `0.22 ms` | `0` |
| **OpenGL** (Vega 8 iGPU, `PersistentRings: yes`) | Before (`127.7` d/f) | `422.7` *(Wayland uncapped)* | `838.16 ms` | `3.00 ms` | `1.50 ms` avg (`1.53` med) | `1.62 ms` | `11.7 µs/draw` | `0.00/s` | `0.41 ms` | `0.04 ms` | `0` |
| **OpenGL** (Vega 8 iGPU, `PersistentRings: yes`) | **After** (`317.6` d/f) | **`59.4`** | **`519.52 ms`** (`−38.0%`) | `6.17 ms` | **`2.78 ms` avg (`2.82` med)** | **`3.25 ms`** | **`8.8 µs/draw`** (`−25%`) | **`0.00/s`** | `13.21 ms` | `0.25 ms` | `0` |
| **DXVK** (Radeon 540X dGPU) | Baseline (`118.5` d/f) | `20.0` *(Wayland occluded)* | `70.44 ms` | `8.12 ms` | `1.40 ms` avg (`1.42` med) | `1.63 ms` | `11.8 µs/draw` | `0.00/s` | `47.29 ms` | `0.42 ms` | `0` |

- **Wayland Presentation & VSync Note**: During the `Before` captures, KDE Wayland occlusion throttling clamped Vulkan/DXVK to **`20.0 FPS`** (`present_ms = 47.29 ms` on DXVK; pre-A1 fence/acquire wait mixed into `r-p = 48.64 ms` on Vulkan) while Mesa EGL left OpenGL uncapped at **`422.7 FPS`** (`present_ms = 0.41 ms`) at `118–128` draws/frame. Focused `After` captures locked cleanly at **`59.4–59.8 FPS`** via default VSync (`SDL_GL_SetSwapInterval(1)` / `VK_PRESENT_MODE_FIFO_KHR`, `present_ms = 13.08–13.57 ms`) at `315–318` draws/frame (~2.5× higher draw load). Normalized per-draw CPU cost (`µs/draw`) isolates true backend speedup (**`7.4 µs/draw`** Vulkan warm and **`8.8 µs/draw`** OpenGL vs **`11.8 µs/draw`** DXVK baseline).
- **Vulkan Memory Sub-Allocator & Pipeline Cache**: **`2,092`** sub-allocations packed into **`18` `vkAllocateMemory` calls** (**−99.1%**, `3` active slab blocks). `VkPipelineCache` persisted to `~/.local/share/GeneralsX/ShaderCache/vk_pipeline_cache_1002_6987_06802004.bin` (`111K`), reducing cold→warm `w1` load by **`−57.4 ms`** (`642.71 ms` → `585.32 ms`) and `w1 logic` by **`−241.6 ms`** (`3859.56 ms` → `3617.96 ms`).
- **Same-Laptop Cross-OS Comparison (Linux vs Windows x64)**: On this identical dual-AMD laptop (`Ryzen 5 3500U` / `Vega 8` / `Radeon 540X`), native Linux Vulkan (**`7.4 µs/draw`**) matches native Windows D3D11 (**`7.34 µs/draw`**) on the discrete `Radeon 540X` for `linux_2p_vanilla_map.rep`.
- **Determinism & Build Parity**: `linux_2p_vanilla_map.rep` ran with **`0` Out of Sync** across all drivers; `macos_2p_vanilla_map.rep` hit a pre-existing baseline CRC mismatch at frame 100 on Linux (tracked separately outside Wave 5A). Dual-game ThinLTO builds (`z_generals` and `g_generals`) built and deployed cleanly.

---

## Verified Windows x64 Results (`win64` — Wave 5B)
> Runbook: [PLAN-023_WAVE5B_WINDOWS_RUNBOOK.md](../planning/PLAN-023_WAVE5B_WINDOWS_RUNBOOK.md)
> Captured on native Windows 11 (`win64` RelWithDebInfo, MSVC `14.44.35207`, ThinLTO `/LTCG` + `/Ob2` + `/fp:precise`), `1×` speed (VSync / 60 FPS cap, no fast-forward), 55s window. Host `graphics_driver_test.exe`: **`46/46 PASSED`** (`5.97 s` / `4.84 s`).

### Test Hardware & Software Environment (Windows x64)

| Component | Specification |
|---|---|
| **CPU** | AMD Ryzen 5 3500U with Radeon Vega Mobile Gfx (4 cores / 8 threads) |
| **iGPU** | AMD Radeon(TM) Vega 8 Graphics (`VEN_1002&DEV_15D8`, 2,033 MB dedicated / 5,089 MB shared, driver `31.0.21925.1001`) |
| **dGPU** | Radeon 540X Series (`VEN_1002&DEV_6987`, 2,029 MB dedicated / 5,089 MB shared, driver `31.0.21925.1001`) |
| **Operating System** | Microsoft Windows 11 Pro `10.0.26200` (Build `26200`) |
| **Compiler / Build** | MSVC `14.44.35207` (`Ninja Multi-Config`, `win64` `RelWithDebInfo`, `/Ob2`, ThinLTO `RTS_BUILD_OPTION_LTO=ON`, `/fp:precise`) |
| **Workloads** | `linux_2p_vanilla_map.rep` and `macos_2p_vanilla_map.rep` (`1×` speed, VSync / 60 FPS cap, `-perfStats` CSV telemetry) |

### Benchmark Table (Vega 8 iGPU & Radeon 540X dGPU, VSync / 60 FPS Cap)

| Replay | Backend (GPU) | Phase | FPS | `w1` load `r-p` | `w2` spike `r-p` | Steady `r-p` (`w≥4`) | `p95` | Per-draw | `pass_breaks` | `present_ms` | `logic_ms` | OOS |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `linux_2p_vanilla_map.rep` | **D3D11** (Vega 8 iGPU) | Before (`187.2` d/f) | **`60.0`** | `509.00 ms` | `2.88 ms` | `1.016 ms` avg (`0.998` med) | `1.129 ms` | `5.43 µs/draw` | `0.00/s` | `15.08 ms` | `0.17 ms` | `0` |
| `linux_2p_vanilla_map.rep` | **D3D11** (Vega 8 iGPU) | **After** (`188.4` d/f) | **`59.9`** | `530.86 ms` | `4.01 ms` | **`0.958 ms` avg (`0.934` med)** | **`1.082 ms`** | **`5.08 µs/draw`** (`−6.4%`) | **`0.00/s`** | `15.14 ms` | `0.18 ms` | `0` |
| `linux_2p_vanilla_map.rep` | **`d3d8to9`** (Vega 8 iGPU) | Baseline (`187.8` dx8 d/f) | **`60.0`** | `114.94 ms` | `4.97 ms` | `3.068 ms` avg (`3.583` med) | `3.738 ms` | `16.33 µs/draw` | `0.00/s` | `12.98 ms` | `0.20 ms` | `0` |
| `macos_2p_vanilla_map.rep` | **D3D11** (Vega 8 iGPU) | **After** (`227.8` d/f) | **`59.9`** | `486.12 ms` | `3.31 ms` | **`1.218 ms` avg (`1.147` med)** | `1.659 ms` | **`5.35 µs/draw`** | **`0.00/s`** | `14.30 ms` | `0.62 ms` | `0` |
| `macos_2p_vanilla_map.rep` | **`d3d8to9`** (Vega 8 iGPU) | Baseline (`224.4` dx8 d/f) | **`59.7`** | `95.99 ms` | `6.12 ms` | `3.277 ms` avg (`3.358` med) | `4.126 ms` | `14.61 µs/draw` | `0.00/s` | `12.21 ms` | `0.65 ms` | `0` |
| `linux_2p_vanilla_map.rep` | **D3D11** (Radeon 540X dGPU) | **After** (`189.4` d/f) | **`60.0`** | `555.23 ms` | `3.47 ms` | **`1.391 ms` avg (`1.401` med)** | `1.694 ms` | **`7.34 µs/draw`** | **`0.00/s`** | `14.34 ms` | `0.26 ms` | `0` |
| `macos_2p_vanilla_map.rep` | **D3D11** (Radeon 540X dGPU) | **After** (`228.5` d/f) | **`60.0`** | `481.94 ms` | `4.12 ms` | **`1.635 ms` avg (`1.573` med)** | `2.112 ms` | **`7.15 µs/draw`** | **`0.00/s`** | `13.60 ms` | `0.80 ms` | `0` |
| `linux_2p_vanilla_map.rep` | **`d3d8to9`** (Radeon 540X dGPU) | Baseline (`188.0` dx8 d/f) | **`60.0`** | `126.09 ms` | `4.59 ms` | `3.023 ms` avg (`3.538` med) | `3.831 ms` | `16.08 µs/draw` | `0.00/s` | `12.97 ms` | `0.17 ms` | `0` |
| `macos_2p_vanilla_map.rep` | **`d3d8to9`** (Radeon 540X dGPU) | Baseline (`225.3` dx8 d/f) | **`59.9`** | `101.72 ms` | `5.83 ms` | `3.378 ms` avg (`3.413` med) | `5.024 ms` | `15.00 µs/draw` | `0.00/s` | `12.12 ms` | `0.64 ms` | `0` |

- **Hybrid-GPU Adapter Selection Fix (`D3D11Backend::initializeAdapter()`)**: On dual-AMD laptops where both the APU (`Vega 8`, `2,033 MB` carved-out UMA) and dGPU (`Radeon 540X`, `2,029 MB`) matched the `<= 2048 MB && shared > 2×vram` heuristic, `D3D11Backend` previously chose the iGPU by a 4 MB tie-breaker. Comparing `DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE` index 0 against `DXGI_GPU_PREFERENCE_MINIMUM_POWER` index 0 LUID now automatically promotes the discrete GPU (`Radeon 540X Series`) with zero registry overrides.
- **Why Vega 8 iGPU shows lower `render - present` than Radeon 540X dGPU**: Both lock cleanly at **`60.0 FPS`** with **`0` pass breaks**, and `d3d11` stays **`2.1×–3.2×` faster per draw** than `d3d8to9` on both GPUs. The `~0.4 ms` higher `r-p` on the discrete 540X reflects PowerXpress / PCIe cross-adapter frame handoff overhead to the iGPU-connected display on this light 2-player workload.
- **Telemetry & Determinism**: System32 DLLs (`d3d11.dll`, `dxgi.dll`, `d3d9.dll`) verified; `D3D11Backend::present()` does not double-count `present_ms`; `ShowFPS` and Low-End Hardware Preset symbols confirmed in both `GeneralsXZH.exe` and `GeneralsX.exe`; **`0` Out of Sync** on both Linux and macOS replays across every driver and GPU.

---

## Verified Late-Game 8P & 6P Results (macOS Apple M1 / Metal — Waves 6.4/6.4b, 6.5 & 7.2/7.2b)
> Branch: `perf/plan-023-wave6-wave7` (follow-up after PR 544). Captured on Apple M1 (`Metal`, `macos-vulkan` RelWithDebInfo + ThinLTO, `-perfStats` CSV telemetry).

### 8P Unit-Packed Savegame — Deterministic Pathfinding (`Wave 7.2 → Wave 7.2b`)

| Metric | Wave 7.2 (Before `7.2b`) | Wave 7.2b (Matched `t=35..235s`) | Wave 7.2b (Full 7.5-min) | Change |
|---|---:|---:|---:|---:|
| **`pf ms/call`** | `10.91 ms` avg (`11.12` med) | **`7.49 ms`** | **`6.66 ms`** | **`−31.3%` matched / `−39.0%` full** |
| **`pathfind_ms`** (avg / Top 20%) | `1.186 ms` / `2.705 ms` | **`0.908 ms`** | **`0.514 ms` / `1.620 ms`** | **`−40.1%` Top 20%** |
| **`logic_ms`** (avg / Top 20%) | `2.639 ms` / `5.368 ms` | **`2.151 ms`** | **`1.690 ms` / `3.783 ms`** | **`−29.5%` Top 20%** |
| **FPS** (avg / Top 20% heaviest) | `55.4` / `51.1` | **`56.3`** | **`57.0` / `54.2`** | **`+3.1 FPS` Top 20%** |

### 8P Unit-Packed Savegame — Rendering (`w72b → w64 → w64b`, matched `t=35..473s`, `n=433`)

| Metric | `w72b` | `w64` (Dynamic Shadows) | **`w64b` (Unified Shadows + UI)** | `w64 → w64b` | Cumulative `w72b → w64b` |
|---|---:|---:|---:|---:|---:|
| **`vol_shadow_ms`** (avg / max) | `0.630` / `1.27 ms` | `0.513` / `1.41 ms` | **`0.382` / `0.85 ms`** | **`−25.4%`** | **`−39.3%`** (max **`−33%`**) |
| **`draws / frame`** (avg / max) | `877.4` / `3,244` | `735.2` / `2,771` | **`568.4` / `1,173`** | **`−22.7%` (`−167/f`)** | **`−35.2%` (`−309/f`)** (max **`−64%`**) |
| **`vu_rebuilds / frame`** (avg / max) | `609.2` / `1,516` | `466.0` / `2,054` | **`319.8` / `782`** | **`−31.4%` (`−146/f`)** | **`−47.5%` (`−289/f`)** (max **`−48%`**) |
| **`buf_uploads / frame`** | `8.36` | `8.48` | **`7.11`** | **`−16.2%`** | **`−15.0%`** |
| **`r - p` (CPU render − present)** | `2.779 ms` | `2.670 ms` | **`2.521 ms`** | **`−5.6%`** | **`−9.3%`** |
| `ui_2d_ms` | `0.432 ms` | `0.450 ms` | **`0.435 ms`** | `−3.3%` | `+0.8%` |

*(During a stress burst of ~30 MiGs and 7 simultaneous nuclear strikes dropping FPS to `32.5`, CPU stayed well under budget at `logic_ms = 3.86 ms` and `r-p = 5.59 ms`; the dip was GPU fillrate in `present_ms = 18.92 ms` from overlapping full-screen alpha mushroom clouds.)*

### 6P Replay (`macos_6p_custom_map.rep`, matched `t=10..118s`, `dx8_draws/f` `293.5 vs 292.8`)

| Metric | `w72b` | **`w64b` (Unified Shadows + UI)** | Change |
|---|---:|---:|---:|
| **Determinism** | `0` OOS | **`0` OOS** | Exact parity |
| **`draws / frame`** | `444.7` (max `580`) | **`301.8`** (max `375`) | **`−32.1%` (`−143/f`)** |
| **`vu_rebuilds / frame`** | `230.6` (max `326`) | **`120.8`** (max `173`) | **`−47.6%` (`−110/f`)** |
| **`vol_shadow_ms`** | `0.951 ms` (max `1.35`) | **`0.724 ms`** (max `0.91`) | **`−23.9%`** (max **`−33%`**) |
| **`ui_2d_ms`** | `0.293 ms` (max `0.78`) | **`0.271 ms`** (max `0.42`) | **`−7.3%`** (max **`−46%`**) |
| **`buf_uploads / frame`** | `4.77` | **`3.03`** | **`−36.5%`** |
| **`pass_breaks`** | `0.40` | **`0.10`** | **`−75.0%`** |
| **`r - p` (CPU render − present)** | `2.912 ms` (max `3.94`) | **`2.707 ms`** (max `2.99`) | **`−7.0%`** (max **`−24%`**) |

### Validation & Determinism Summary
- **Unit tests**: `graphics_driver_test` **`37/37 PASSED`** (macOS native, 35 ms).
- **Dual-game builds**: `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) built cleanly with ThinLTO.
- **Headless WebGPU WASM replay (`macos_2p_vanilla_map.rep`, full `24:39` match)**: **`REPLAY_CRC_CHECKPOINT frame=100 inGame=0x318EE459 replay=0x318EE459`**, **`REPLAY_CRC_VERIFIED comparisons=443` (`0` Out of Sync)**, **`51.28 s`** wall time (`42 s` sim).
- **Gate outcomes**: **Wave 6.2** (Metal parallel command encoding) and **Wave 7.3** (multi-threaded CPU simulation) confirmed **NO-GO** based on measured M1 data; **Wave 6.1** (Hardware Rigid Mesh Instancing) and **Wave 6.3** (GPU Billboard Particles, LSD Radix Sort & Decal Staging) are documented below.

---

## Verified Late-Game 8P Results — Hardware Rigid Instancing & GPU Billboard Particles (Waves 6.1 & 6.3)
> Branch: `perf/plan-023-wave6-1-instancing`. Captured on Apple M1 (`Metal`, `macos-vulkan` RelWithDebInfo + ThinLTO, unit-packed 8P savegame, `-perfStats` CSV telemetry). Matched gameplay prefix `n=457` windows; full post-fix dataset `n=486` windows for overall p95/max.

| Metric | Wave 6.1 OFF (baseline) | Wave 6.1 ON (pre-W6.3) | **Wave 6.1 + 6.3 ON (post `worldView` fix)** | Total Change vs OFF |
|---|---:|---:|---:|---:|
| **FPS** (avg / med / max) | `56.10` / `56.32` / `58.60` | `55.91` / `56.42` / `58.50` | **`56.48` / `56.97` / `58.96`** (`56.57` overall) | **`+0.7%` avg / `+1.2%` med** |
| **`render - present`** (avg / p95 / max) | `2.527` / `3.541` / `9.334 ms` | `2.515` / `3.524` / `10.295 ms` | **`2.461` / `3.377` / `8.426 ms`** | **`−2.6%` avg / `−4.6%` p95 / `−9.7%` max** |
| **`draws / frame`** (avg / med / max) | `576.6` / `580.8` / `2,382.6` | `459.5` / `439.8` / `1,839.5` | **`477.7` / `445.8` / `1,774.2`** | **`−17.2%` avg / `−23.2%` med / `−25.5%` max** |
| **`vu_rebuilds / frame`** (avg / med / max) | `323.4` / `328.6` / `850.1` | `181.5` / `169.9` / `646.6` | **`187.2` / `179.2` / `400.9`** | **`−42.1%` avg / `−45.5%` med / `−52.8%` max** |
| **`rigid_render_ms`** (avg / p95 / max) | `0.320` / `0.553` / `0.718 ms` | `0.271` / `0.451` / `6.816 ms` | **`0.259` / `0.422` / `0.611 ms`** | **`−19.3%` avg / `−23.7%` p95** |
| **`particles_ms`** (avg / med / max) | `0.173` / `0.123` / `1.032 ms` | `0.165` / `0.114` / `0.943 ms` | **`0.136` / `0.091` / `0.822 ms`** | **`−21.6%` avg / `−26.1%` med / `−20.3%` max** |
| **`sorting_ms`** (avg / med / max) | `0.127` / `0.073` / `1.309 ms` | `0.143` / `0.087` / `1.218 ms` | **`0.074` / `0.040` / `0.946 ms`** | **`−42.0%` avg / `−45.2%` med** (`−48.2%` vs W6.1) |
| **`part + sort`** (avg / med / max) | `0.301` / `0.206` / `2.275 ms` | `0.308` / `0.201` / `2.067 ms` | **`0.210` / `0.138` / `1.768 ms`** | **`−30.2%` avg / `−33.3%` med / `−22.3%` max** |
| **`proj_shadow_ms`** (p95 / max) | `0.232` / `0.472 ms` | `0.206` / `6.855 ms` | **`0.178` / `0.271 ms`** | **`−23.3%` p95 / `−42.6%` max** |
| **GPU Instancing throughput** (avg / peak) | — | `38.1` d / `153.3` inst (`449.3` max) | **`56.0` draws / `229.8` inst (`474.8` max)** | Active on rigid opaque meshes |
| **GPU Billboard throughput** (avg / peak) | — | — | **`23.3` draws / `756.9` particles (`4,239.7` max)** | Active on camera-facing particles |

### Validation & Depth Parity Fix
- **Root cause of diagonal building z-fighting**: `ShroudTextureShader` renders a second pass over buildings with `D3DCMP_EQUAL` via `ffp_vs` (`u_vs.worldView * pos`), which diverged by ±1–4 ULP from Wave 6.1 `ffp_instanced_vs` (`u_vs.view * (instWorld * pos)`).
- **Zero-cost fix**: Removed `[[invariant]]` / `invariant` / `@invariant` qualifiers (which regressed Apple Silicon Metal vertex performance), restored `ffp_vs` to its 2-matmul fast path, and CPU-premultiplied `instWorld * viewMatrix` via `multiplyMatrices()` inside `D3D8Device::drawIndexedInstanced()` across all 5 backends (with clip-plane and non-affine view fallbacks).
- **Unit tests**: `graphics_driver_test` **`39/39 PASSED`** (macOS native, including bit-exact `worldView` premultiplication and `D3DRS_CLIPPLANEENABLE` fallback tests).
- **Cross-backend builds**: Dual-game `z_generals` + `g_generals` ThinLTO clean (macOS), Vulkan/OpenGL syntax check clean (`VK_RC=0`, `GL_RC=0`, `glslc` SPIR-V regenerated), WebGPU WASM `z_generals` clean build (`443/443` CRC verified, **`0` Out of Sync**).
- **Visual & FPS verification**: Zero diagonal z-fighting artifacts on both Generals base and Zero Hour with full gameplay FPS restored.

---

## Verified ShellMap & Fillrate Results — 4-Variant Combiner Fragment Shader Specialization
> Branch: `perf/metal-combiner-specialization`. Captured on Apple M1 (`Metal`, `2560×1600` fullscreen, Bloom/HDR/FXAA enabled, `-perfStats` CSV telemetry). Eliminating unconditional `discard_fragment()` (preserving Apple Silicon TBDR Early-Z/HSR) and specializing `fast_tex0_mod` / `fast_diffuse` fragment shaders removed GPU fillrate saturation; subsequently ported across **Metal, Vulkan, D3D11, OpenGL 3.3 Core, and WebGPU** via `RHI::selectCombinerVariant()`.
>
> **Timing-accounting caveat**: This PR newly records `dispatch_semaphore_wait(inFlightSemaphore)` under `present_ms` (previously lumped into `other_rp`). Consequently, the `render - present` and `other_rp` percentage deltas below include reclassified GPU-wait time, not only reduced CPU/rendering work. Measuring directly comparable rendering-cost reductions requires capturing the baseline with the same timing instrumentation; wall-clock `FPS` and `avg_ms` remain directly comparable.

| Scenario / Metric | Before (Baseline) | **After (Specialized)** | Change |
|---|---:|---:|---:|
| **Generals Base ShellMap FPS** (avg / med / min) | `28.83` / `25.71` / `22.70` (`w=3..33`) | **`59.38` / `60.00` / `57.94`** (`w=4..24`) | **`+105.9%` avg (2.06×) / `+133.4%` med** |
| **Generals Base ShellMap `avg_ms`** (avg / p95) | `35.87` / `43.04 ms` | **`16.84` / `17.18 ms`** | **`−53.1%` avg / `−60.1%` p95** |
| **Generals Base ShellMap `render - present`**\* | `27.82 ms` (`p95 36.42 ms`) | **`3.24 ms`** (`p95 3.77 ms`) | **`−88.4%`** *(includes reclassified wait)* |
| **Generals Base ShellMap `other_rp`**\* | `24.65 ms` | **`0.79 ms`** | **`−96.8%`** *(includes reclassified wait)* |
| **Zero Hour ShellMap FPS** (avg / med / max) | — | **`58.31` / `58.25` / `59.99`** (`w=4..15`) | `r-p = 2.94 ms` |
| **Zero Hour 8P Gameplay Peak** (`204k–230k` bb/s) | ~`32.5 FPS` under fillrate spikes | **`56.6–58.1 FPS`** (`57.3` avg, `57.16` med overall) | Sustained near-60 FPS at ~4,000 particles/f |
