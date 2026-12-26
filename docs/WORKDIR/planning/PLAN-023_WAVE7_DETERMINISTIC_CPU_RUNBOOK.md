# PLAN-023 — Wave 7 Deterministic Late-Game CPU Simulation Runbook

> [!NOTE]
> Self-contained execution guide for profiling and optimizing late-game (`4v4` / `6p` / `8p`) CPU simulation bottlenecks (`Pathfinder`, `PartitionManager`, and optional deterministic read-only parallelism) without breaking bit-exact cross-platform lockstep determinism.
> **Branch**: `hardware_performance_optimization_analysis` (tip: `34fe57808`)
> **Parent Roadmap**: [PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md](PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md)
> **Benchmark Report**: [PLAN-023_BENCHMARK_REPORT.md](../reports/PLAN-023_BENCHMARK_REPORT.md)

## 1. Context, Baseline & Why CPU (Not GPU)

### Baseline Context
On 2-player replays (`linux_2p_vanilla_map.rep`, `macos_2p_vanilla_map.rep`), `logic_ms` is already very small:
- **macOS (Apple M1)**: `0.73–0.76 ms/frame`
- **Windows (Ryzen 5 3500U)**: `0.17–0.80 ms/frame`

Wave 7 specifically targets **heavy late-game 4v4 / 6p / 8p battles** where hundreds of units, dense combat, continuous A* path queries, and spatial scans cause `GameLogic::update()` to dominate frame time.

### Why Simulation Stays on CPU (Not GPU)
1. **Bit-exact lockstep determinism**: SAGE compares state CRCs across macOS ARM64, Linux x86_64, Windows x64, and WebAssembly. GPUs do not guarantee bit-identical floating-point rounding, transcendentals, or parallel atomic/reduction order across vendors (Apple vs AMD vs NVIDIA vs Intel vs WebGPU).
2. **Poor SIMT fit**: `AIPlayer`/`AISkirmishPlayer` are branch-heavy state machines/trees; classic per-unit A* pathfinding uses dynamic priority queues and heterogeneous locomotor rules.
3. **Readback stall cost**: `PhysicsUpdate` and `PartitionManager` feed tightly coupled 30 Hz gameplay callbacks; synchronous GPU → CPU readbacks would add more latency than computing directly on CPU.

### Wave 7 Scope
- **In scope**:
  - `Core/GameEngine/Source/GameLogic/AI/AIPathfind.cpp` (7,531 lines)
  - `Core/GameEngine/Include/GameLogic/Pathfinder/PathfindCellList.h` (46 lines) (+ related `PathfindCell.{h,cpp}`)
  - `GeneralsMD/Code/GameEngine/Source/GameLogic/Object/PartitionManager.cpp` (5,989 lines)
  - `Generals/Code/GameEngine/Source/GameLogic/Object/PartitionManager.cpp` (5,947 lines)
  - `Generals{,MD}/Code/GameEngine/Source/GameLogic/System/GameLogic.cpp` (5,827 lines in ZH)
- **Out of scope**: Graphics backends, audio drivers, `WWMath` precision reduction, or breaking `RETAIL_COMPATIBLE_PATHFINDING`.

---

## 2. Task Group A (Wave 7.1) — Heavy 6p/8p Late-Game Tracy Profiling Baseline

**Do NOT modify simulation code before capturing real Tracy hotspot numbers.**

### Build Tracy Profile Presets
```bash
# macOS
cmake --preset macos-profile -DRTS_BUILD_OPTION_TESTS=ON
cmake --build build/macos-profile --target z_generals g_generals -j$(sysctl -n hw.ncpu)

# Linux
cmake --preset linux64-profile -DRTS_BUILD_OPTION_TESTS=ON
cmake --build build/linux64-profile --target z_generals g_generals -j$(nproc)
```
```powershell
# Windows
cmake --preset win64-profile -DRTS_BUILD_OPTION_TESTS=ON
.\scripts\build\windows\build-windows-zh.ps1 -Target z_generals
```

### Key Zones to Measure (Verified Anchors at `34fe57808`)
- `GameLogic::update()` (`GeneralsMD/Code/GameEngine/Source/GameLogic/System/GameLogic.cpp:3995`) — already wrapped with `PROFILER_SECTION_COLOR(0x4CAF50)` and `ScopedFPUGuard` (~line `4001`)
  - `TheAI->UPDATE()` (~line `4212`)
  - `ThePartitionManager->UPDATE()` (~line `4222`)
  - `GameLogic::getCRC()` (~line `4460`)
- `Pathfinder::findPath()` (`AIPathfind.cpp:2621`) and `Pathfinder::internalFindPath()` (`AIPathfind.cpp:2651`)
- `PartitionManager`:
  - `CellOutwardIterator::nextCell()` (`PartitionManager.cpp:1062`)
  - `CellAndObjectIntersection::addCoverage()` (`PartitionManager.cpp:1163`)
  - `PartitionCell::crc()` (`PartitionManager.cpp:1479`)

*(Add temporary scoped `PROFILER_SECTION_NAME` markers inside the functions above if needed to isolate self-time cleanly; keep permanent markers low-overhead.)*

### Capture Heavy Replays
Run `1×` speed (NO fast-forward) against heavy 6p/8p matches:
- `linux_6p_custom_map.rep`
- `macos_6p_custom_map.rep`
- Any dense 4v4 / 8p late-game battle replay with `-perfStats <csv>` alongside Tracy.

### Required Deliverable
Record a hotspot breakdown table before touching simulation data structures:

| Subsystem | Avg `ms/tick` | Peak `ms/tick` | `% of logic_ms` | Calls/tick | Notes |
|---|---:|---:|---:|---:|---|
| `Pathfinder::internalFindPath` | *TBD* | *TBD* | *TBD* | *TBD* | |
| `PartitionManager` queries / update | *TBD* | *TBD* | *TBD* | *TBD* | |
| `AIPlayer` / `AISkirmishPlayer` | *TBD* | *TBD* | *TBD* | *TBD* | |
| `PhysicsUpdate` | *TBD* | *TBD* | *TBD* | *TBD* | |

---

## 3. Task Group B (Wave 7.2) — Cache-Friendly Data Structures in `Pathfinder` & `PartitionManager`

### B1. `Pathfinder` Open-List & Node Allocation
- **Verified files & anchors (`34fe57808`)**:
  - `Core/GameEngine/Include/GameLogic/Pathfinder/PathfindCellList.h:22–46` — doubly-linked list (`m_head`, `m_tail`) with `#if RETAIL_COMPATIBLE_PATHFINDING` guards.
  - `Core/GameEngine/Source/GameLogic/AI/AIPathfind.cpp`:
    - `putOnSortedOpenList()`: lines `2265`, `2371`, `2611`, `2797`.
    - `removeFromOpenList()`: lines `2368`, `2608`.
    - `m_openList.reset()` / `releaseOpenList()`: lines `127`, `182`, `1111–1113`, `2791`, `2796`.
    - `newInstance(PathNode)` bursts: lines `2123–2131`.
- **Problem**: Linear insertion/removal on a pointer-chasing doubly-linked list degrades to O(N) per cell push/decrease-key during long searches on cluttered 6p/8p maps.
- **Fix**:
  1. Replace the O(N) sorted open-list traversal with a **contiguous flat binary/4-ary min-heap** (`std::vector<PathfindCell*>` with an intrusive heap index stored on `PathfindCell` for O(log N) push, pop, and decrease-key).
  2. **CRITICAL — Exact Tie-Breaking**: Store a monotonic per-search insertion sequence counter alongside cost so equal-cost cells pop in the **exact same order** as the original linked list (verify both `RETAIL_COMPATIBLE_PATHFINDING=1` and `0` paths).
  3. Keep the open-list `std::vector` capacity reserved across searches (reset size to `0`, no per-query heap alloc/free).
  4. Audit `newInstance(PathNode)` bursts and pool/reuse transient search buffers if Tracy shows allocator pressure.

### B2. `PartitionManager` Cell & COI Layout
- **Verified files & anchors (`34fe57808`)**:
  - `GeneralsMD/Code/GameEngine/Source/GameLogic/Object/PartitionManager.cpp` (5,989 lines)
  - `Generals/Code/GameEngine/Source/GameLogic/Object/PartitionManager.cpp` (5,947 lines)
  - `CellOutwardIterator::nextCell()` (~line `1062`)
  - `CellAndObjectIntersection::addCoverage()` (~line `1163`)
  - `PartitionCell::friend_addToCellList()` / `friend_removeFromCellList()` (~lines `1435`, `1445`)
  - **`PartitionCell::crc()` (~line `1479`) — CRITICAL: contributes directly to the simulation CRC.**
- **Problem**: Per-cell doubly-linked COI lists (`m_firstCoiInCell`) scatter memory accesses during radial weapon/sight/target scans across hundreds of objects.
- **Fix**:
  1. Replace pointer-chasing COI traversal inside hot cell loops with a **compact contiguous index/pointer array** (or small inline vector per cell with overflow pool) while preserving **exact insertion/iteration order** (do NOT swap-remove if order affects `PartitionCell::crc()` or query tie-breaking!).
  2. Reuse pre-allocated scratch vectors for query results / iterators to eliminate per-query allocations.
  3. **Dual-game parity**: Apply identical changes to both `GeneralsMD/` and `Generals/`.

---

## 4. Task Group C (Wave 7.3) — Deterministic Multi-Threaded CPU Simulation (Conditional)

### Go / No-Go Gate
- **Do NOT implement speculatively.** Proceed **only** for subsystems proven by **Wave 7.1 Tracy traces** to still exceed **`> 2 ms/frame`** *after* Wave 7.2 cache-friendly data structures land.

### Safe Deterministic Pattern (Read-Only Parallel Passes)
1. **Freeze phase boundary**: Snapshot read-only grid/spatial state (e.g., passability flags, dynamic obstacle mask, partition cell snapshot) before dispatching workers.
2. **Zero shared mutations**: Workers compute independent read-only queries (e.g., batched `Pathfinder::internalFindPath` requests or read-only LOS/target scans) writing only to their dedicated per-request result slot.
3. **Protect FPU state on every worker**: Instantiate `ScopedFPUGuard` at the start of every worker task (and keep `-ffp-contract=off` / `/fp:precise` globally).
4. **Canonical commit order**: Join all workers and apply computed paths/results sequentially on the main thread sorted strictly by canonical `ObjectID` / request index.
5. **Diagnostic toggle**: Add a `-singleThreadSim` flag (or env var) to run the exact same code sequentially for automated **1-thread vs N-thread CRC equivalence** testing.

---

## 5. Determinism Guardrails & Verification Matrix

### Mandatory Simulation Rules
1. **Deterministic math only**: Keep all simulation math on `WWMath::*` (`gm_*f`), never introduce raw `std::sinf`/`cosf`/`sqrtf` in `GameLogic` or shared primitives.
2. **NaN/Inf safety**: Guard divisions affecting integer casts or branches with `WWMath::Div_Safe`.
3. **FPU & FMA discipline**: Never relax `-ffp-contract=off` (GCC/Clang) or `/fp:precise` (MSVC); preserve `ScopedFPUGuard` in `GameLogic::update()`, worker threads, audio callbacks, and picking.
4. **Debugging mismatches**: If any CRC diverges, capture `Debug/deep_crc_*.bin` (`GENERALSX_DEEP_CRC=1` or MP) and inspect with `scripts/qa/parse_deep_crc.py` to pinpoint the exact diverging object/cell/field.

### Cross-Platform Replay Parity Matrix (`0 Out of Sync` Required)
| Replay | macOS ARM64 | Linux x86_64 | Windows x64 | WASM (`run-wasm-replay.mjs`) |
|---|---|---|---|---|
| `macos_2p_vanilla_map.rep` | Required | Track baseline note* | Required | Required |
| `linux_2p_vanilla_map.rep` | Required | Required | Required | Optional |
| `macos_6p_custom_map.rep` | Required | Required | Required | Optional |
| `linux_6p_custom_map.rep` | Required | Required | Required | Optional |

*\*Note: `macos_2p_vanilla_map.rep` had a pre-existing baseline CRC mismatch at frame 100 on Linux (tracked separately outside Wave 5A); verify Wave 7 introduces no new mismatch on any replay.*

### Definition of Done
- [ ] Wave 7.1 Tracy hotspot table recorded on heavy 6p/8p replays.
- [ ] Wave 7.2 (`Pathfinder` heap + `PartitionManager` contiguous layout) implemented identically across `GeneralsMD` and `Generals`.
- [ ] Wave 7.3 implemented only if gated `> 2 ms/frame` post-7.2 (with 1-thread vs N-thread identical CRC verification), or explicitly marked skipped with evidence.
- [ ] Both `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) built cleanly.
- [ ] Unit tests passed + **0 Out of Sync** across the replay parity matrix.
- [ ] Before/after `logic_ms`, `avg_ms`, `p95_ms`, and explicit **`FPS`** recorded in [PLAN-023_BENCHMARK_REPORT.md](../reports/PLAN-023_BENCHMARK_REPORT.md).
- [ ] [PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md](PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md) Wave 7 checkboxes marked `[x]` and `docs/WORKLOG/YYYY-MM-DIARY.md` updated.
