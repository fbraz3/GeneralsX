# PLAN-023 — Wave 6 GPU Visuals Runbook (`Skinning`, `Instancing`, `Particles` & `Shadows`)

> [!NOTE]
> Self-contained execution guide for continuing `PLAN-023` Wave 6 across macOS, Linux, Windows, and WebAssembly without broad repository exploration.
> **Branch**: `hardware_performance_optimization_analysis` (tip: `34fe57808`)
> **Parent Roadmap**: [PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md](PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md)
> **Benchmark Report**: [PLAN-023_BENCHMARK_REPORT.md](../reports/PLAN-023_BENCHMARK_REPORT.md)

## 1. Context & Baseline

### Already Completed (Do NOT Redo)
- **Waves 0–5C** (verified across macOS, Linux, Windows, and WebAssembly):
  - **macOS (`macos-vulkan`, Apple M1)**: **Metal** `2.15–2.52 ms` avg (`6.4–8.3 µs/dx8-draw`, `pass_breaks = 0.0/s`, `0` OOS); **DXVK** `2.38–2.51 ms` avg (`8.0–9.2 µs/dx8-draw`, `0` OOS).
  - **Linux (`linux64-deploy`, ThinLTO)**: **Vulkan** (Radeon 540X dGPU) `2.35 ms` avg (`7.4 µs/draw`, `59.8 FPS`, `pass_breaks = 0.28/s`, `18` `vkAllocateMemory` calls, `0` OOS); **OpenGL 3.3 Core** (Vega 8 iGPU) `2.78 ms` avg (`8.8 µs/draw`, `59.4 FPS`, `pass_breaks = 0.00/s`, `0` OOS).
  - **Windows x64 (`win64`, ThinLTO)**: **D3D11** (Vega 8 iGPU) `0.958 ms` avg (`5.08 µs/draw`, `59.9 FPS`, `pass_breaks = 0.00/s`, `0` OOS); **D3D11** (Radeon 540X dGPU, auto-selected via DXGI 1.6 LUID fix) `1.391–1.635 ms` avg (`7.15–7.34 µs/draw`, `60.0 FPS`, `0` OOS); **`d3d8to9`** `3.023–3.378 ms` avg (`14.61–16.33 µs/draw`, `59.7–60.0 FPS`, `0` OOS).
  - **WebAssembly (`webgpu`)**: Browser locked at **`60.0 FPS`** (`4.5–7.2 ms` up to `1,040 draws/frame`, `pass_breaks = 0`, `443/443` CRC checks verified).
  - `graphics_driver_test`: **`37/37` (macOS) / `40/40` (Linux) / `46/46` (Windows)**.

### Why Wave 6 Exists
2-player replays already consume `< 3 ms/frame` on every native hardware backend. Wave 6 targets **heavy late-game 4v4 / 6p / 8p battles** (`> 1,000–2,000 draws/frame`, hundreds of animated infantry/vehicles, dense cosmetic particle clouds, and dozens of dynamic/prop shadows).

### Wave 6 Scope
- **In scope (100% visual / non-CRC)**:
  - `Core/Libraries/Source/WWVegas/WW3D2/` (`mesh.cpp`, `meshmdl.cpp`, `dx8renderer.cpp`)
  - `Core/GameEngineDevice/Source/W3DDevice/GameClient/` (`W3DParticleSys.cpp`, `W3DTreeBuffer.cpp`)
  - `Generals{,MD}/Code/GameEngineDevice/Source/W3DDevice/GameClient/Shadow/W3DProjectedShadow.cpp`
  - `Core/GeneralsX/Drivers/Graphics/` (`IGfxBackend.h`, `Common/Source/D3D8Frontend.cpp`, and native GPU backends: `D3D11`, `Metal`, `Vulkan`, `OpenGL`, `WebGPU`)
- **Out of scope**: `GameLogic`, `WWMath` determinism, `-ffp-contract=off` / `/fp:precise`, `DeepCRC` hashing, and legacy `d3d8to9` / `Null` shaders (both keep CPU fallbacks).

---

## 2. Heavy Late-Game Baseline Capture & Profiling

Before implementing any Wave 6 task, capture `1×` speed (NO fast-forward) heavy-battle baselines using `linux_6p_custom_map.rep`, `macos_6p_custom_map.rep`, or a dense 4v4/8p skirmish replay.

### Build Profile Presets (Tracy + `-perfStats`)
```bash
# macOS
cmake --preset macos-profile -DRTS_BUILD_OPTION_TESTS=ON
cmake --build build/macos-profile --target z_generals g_generals graphics_driver_test -j$(sysctl -n hw.ncpu)

# Linux
cmake --preset linux64-profile -DRTS_BUILD_OPTION_TESTS=ON
cmake --build build/linux64-profile --target z_generals g_generals graphics_driver_test -j$(nproc)
```
```powershell
# Windows
cmake --preset win64-profile -DRTS_BUILD_OPTION_TESTS=ON
.\scripts\build\windows\build-windows-zh.ps1 -Target z_generals
```

### Heavy Replay Capture
```bash
# macOS / Linux (1x speed, VSync / 60 FPS cap)
./GeneralsXZH -win -graphicsDriver metal  -replay macos_6p_custom_map.rep -perfStats /tmp/perf_w6_metal_before.csv
./GeneralsXZH -win -graphicsDriver vulkan -replay linux_6p_custom_map.rep -perfStats /tmp/perf_w6_vulkan_before.csv
```
```powershell
# Windows (1x speed, VSync / 60 FPS cap)
.\GeneralsXZH.exe -win -graphicsDriver d3d11 -replay linux_6p_custom_map.rep -perfStats C:\Temp\perf_w6_d3d11_before.csv
```

Capture Tracy zones for:
- `DX8SkinFVFCategoryContainer::Render`
- `DX8RigidFVFCategoryContainer::Render`
- `W3DParticleSystemManager::doParticles`
- `W3DTreeBuffer::drawModelShadows`
- `W3DProjectedShadowManager::renderShadows` / `renderProjectedTerrainShadow`

### CSV Summary Helper (Exact Columns, Including Explicit `FPS`)
```python
import csv, statistics, sys
for path in sys.argv[1:]:
    with open(path, newline="") as f:
        rows = list(csv.DictReader(f))
    gp = []
    for x in rows:
        fr = max(1.0, float(x["frames"]))
        d = float(x["draws_total"]) / fr
        dx8 = float(x["dx8_draws_total"]) / fr
        if d > 50 or dx8 > 50:
            gp.append((x, fr, d, dx8))
    if not gp:
        print(path, "no gameplay rows"); continue
    steady = gp[3:] if len(gp) > 4 else gp
    srp = [float(x["render_ms"]) - float(x["present_ms"]) for x, _, _, _ in steady]
    fps = [float(x["fps"]) for x, _, _, _ in steady]
    log = [float(x["logic_ms"]) for x, _, _, _ in steady]
    pb  = [float(x["pass_breaks"]) for x, _, _, _ in steady]
    eff_d = statistics.mean([dx8 if d < 1 else d for _, _, d, dx8 in steady])
    p95 = sorted(srp)[min(len(srp) - 1, int(len(srp) * 0.95))]
    print(f"{path}: n={len(steady)} fps={statistics.mean(fps):.1f} | "
          f"r-p avg={statistics.mean(srp):.3f} med={statistics.median(srp):.3f} p95={p95:.3f} ms | "
          f"logic={statistics.mean(log):.2f} ms | draws={eff_d:.1f} ({statistics.mean(srp)*1000/max(1,eff_d):.2f} us/d) | "
          f"passBrk={statistics.mean(pb):.2f}/s")
```

---

## 3. Task Group A (Wave 6.1) — GPU Skinning & Instanced / Batched Mesh Rendering

Target files (verified as of commit `34fe57808`):
- `Core/Libraries/Source/WWVegas/WW3D2/mesh.cpp` (1,104 lines)
  - `MeshClass::Get_Deformed_Vertices(Vector3*, Vector3*)` (~line `253`)
  - `MeshClass::Get_Deformed_Vertices(Vector3*)` (~line `261`)
  - `DX8SkinFVFCategoryContainer::Add_Visible_Skin(this)` (~line `483`)
- `Core/Libraries/Source/WWVegas/WW3D2/meshmdl.cpp` (729 lines)
  - `MeshModelClass::get_deformed_vertices(...)`
- `Core/Libraries/Source/WWVegas/WW3D2/dx8renderer.cpp` (2,291 lines)
  - `DX8RigidFVFCategoryContainer::Render()` (~line `800`), `Add_Mesh()` (~line `990`)
  - `DX8SkinFVFCategoryContainer::Render()` (~line `1286`), `65535` vertex clamp (~lines `1298–1303`), `mesh->Get_Deformed_Vertices(loc, norm)` (~line `1355`), `Add_Visible_Skin()` (~line `1460`)
- `Core/GeneralsX/Drivers/Graphics/Include/GraphicsDriver/IGfxBackend.h`
- `Core/GeneralsX/Drivers/Graphics/Common/Source/D3D8Frontend.cpp`
- Native backends: `D3D11`, `Metal`, `Vulkan`, `OpenGL`, `WebGPU`

### A1. GPU Matrix-Palette Skinning
- **Problem**: 100% of animated/skinned meshes perform CPU software skinning via `Get_Deformed_Vertices()` into a dynamic VB clamped at `65,535` vertices every frame.
- **Implementation**:
  1. Extend `IGfxBackend` with an optional capability flag (e.g. `supportsGpuSkinning`) and bone-palette draw metadata (keeping `WW3D2` strictly free of `#ifdef SAGE_GFX_*` and backend headers).
  2. Upload static bind-pose vertices (position, normal, bone index/indices, UV) once per `MeshModelClass` instead of deforming into a dynamic VB per frame.
  3. Upload per-instance bone matrices (compact `3×4` or `4×4` matrices, supporting 64–96 bones per mesh via UBO/SSBO/ring buffer).
  4. Evaluate matrix-palette skinning in GPU vertex shaders across `D3D11`, `Metal`, `Vulkan`, `OpenGL`, and `WebGPU`.
  5. **Keep exact CPU fallback (`Get_Deformed_Vertices()`)** for:
     - `Null`, `d3d8to9`, or `DXVK` paths (when capability is absent),
     - meshes exceeding the bone-palette limit,
     - CPU-side consumers (ray-casts, mouse picking, decal/shadow-volume extraction).

### A2. Static / Rigid Mesh Instancing & Batching
- **Problem**: In `DX8RigidFVFCategoryContainer::Render()` (~line `800`), every visible mesh instance submits its own draw call, world transform, and light environment.
- **Implementation**:
  1. Group visible rigid `MeshClass` instances sharing the same `(MeshModelClass*, MaterialPass/Shader, Texture)` key within a frame pass (preserving strict alpha/sorting order for transparent meshes).
  2. Pack per-instance data (world matrix, tint/house color, primary directional/ambient light params) into a dynamic per-frame instance buffer / SSBO.
  3. Issue instanced draw calls (`DrawIndexedInstanced` / `drawIndexedPrimitives:instanceCount:` / `vkCmdDrawIndexed` / `glDrawElementsInstanced`) through `IGfxBackend`, falling back automatically to individual draws on `Null`/`d3d8to9`.

### A3. Unit Tests & Visual Parity
- Add `graphics_driver_test` coverage for:
  - Bone-palette matrix packing & limit fallback.
  - Instance batching key grouping & non-instanced fallback path.
- Visually verify infantry animations, rotating turrets, house colors, selection circles, and volumetric shadow volumes across `D3D11`, `Metal`, `Vulkan`, and `WebGPU`.

---

## 4. Task Group B (Wave 6.2) — Parallel Command Encoding on Metal (Conditional)

Target file (verified as of commit `34fe57808`):
- `Core/GeneralsX/Drivers/Graphics/Metal/Source/MetalBackend.mm` (3,935 lines)
  - `currentEncoder` (~line `548`)
  - `beginPass()` (~line `3229`)
  - `endPass()` (~line `3620`)
  - `drawGpuBuffers()` (~line `3707`)

### Go / No-Go Gate
- **Do NOT implement speculatively.** Run the heavy 6p/8p capture **after** Wave 6.1 instancing is complete.
- Proceed **only** if Metal still exceeds **`1,500 draws/frame`** AND CPU command encoding in `MetalBackend::drawGpuBuffers()` exceeds **`> 4 ms/frame`**. Otherwise mark `[x] Skipped (not a bottleneck)` with the measured numbers.

### Implementation (Only If Gate Triggers)
- Evaluate `MTLParallelRenderCommandEncoder` or a dedicated submission worker thread consuming recorded draw packets.
- Preserve strict D3D8 painter/transparency draw order and keep `pass_breaks = 0.0/s`.

---

## 5. Task Group C (Wave 6.3) — GPU-Offloaded Cosmetic Particles & Shader Shadow/Terrain Projection

Target files (verified as of commit `34fe57808`):
- `Core/GameEngineDevice/Source/W3DDevice/GameClient/W3DParticleSys.cpp` (563 lines)
  - `W3DParticleSystemManager::reset()` (~line `151`)
  - `W3DParticleSystemManager::queueParticleRender()` (~line `179`)
  - `W3DParticleSystemManager::doParticles()` (~line `193`)
  - `W3DParticleSystemManager::initializeBatch()` (~line `525`)
  - `W3DParticleSystemManager::flushParticleBatch()` (~line `532`)
- `Core/GameEngineDevice/Source/W3DDevice/GameClient/W3DTreeBuffer.cpp` (2,631 lines)
  - `W3DTreeBuffer::drawModelShadows()` (~line `2451`)
- `Generals{,MD}/Code/GameEngineDevice/Source/W3DDevice/GameClient/Shadow/W3DProjectedShadow.cpp` (2,695 lines)
  - `W3DProjectedShadowManager::renderProjectedTerrainShadow()` (~line `435`)
  - Per-shadow loop (~line `1588`)

### C1. GPU Billboard Expansion / Instanced Cosmetic Particles
- **Problem**: Heavy explosions/smoke streams expand 4 vertices + 6 indices per particle on CPU and upload large vertex streams every frame.
- **Fix**:
  1. Upload 1 compact per-particle struct (world position, size, rotation angle, RGBA, atlas UV rect) per alive cosmetic particle.
  2. Expand quad corners in the vertex shader (`SV_VertexID` / `gl_VertexID` / `vertex_id` + instancing), cutting CPU vertex generation and upload bandwidth by **~4×**.
  3. *(Optional Phase 2)* Move purely cosmetic particle physics (smoke, sparks, debris with zero gameplay side-effects) to GPU compute / ping-pong buffers when Tracy proves particle CPU update exceeds `> 1.5 ms/frame`.

### C2. Shader-Based Prop & Terrain Shadow Projection
- **Problem**: Wave 4.1 cached tree/prop shadow projections on CPU, but camera/terrain/sun changes and moving unit projected shadows still call `getHeightMapHeight()` per vertex on CPU.
- **Fix**:
  1. Expose a compact read-only heightmap texture (updated only on terrain deformation/load) to the RHI.
  2. Project tree/prop shadows (`W3DTreeBuffer::drawModelShadows()`) and ground shadow decals (`W3DProjectedShadow::renderProjectedTerrainShadow()`) in a vertex/decal shader sampling the heightmap directly.
  3. Retain the existing Wave 4.1 CPU-cached path as fallback for `Null` and `d3d8to9`.

### C3. Strict Client Isolation & Dual-Game Parity
- Never read GPU particle/shadow state back into `GameLogic` or simulation queries.
- Mirror any `GeneralsMD/` changes identically into `Generals/` (`W3DProjectedShadow.cpp`).

---

## 6. Guardrails & Definition of Done

1. **Isolation**: No `#ifdef SAGE_GFX_*` or backend headers in `WW3D2/` or `GameClient/`.
2. **Determinism**: Preserve `-ffp-contract=off` / `/fp:precise` and `WWMath` in `GameLogic`; **0 Out of Sync** across `2p` and `6p` replays (`linux_2p_vanilla_map.rep`, `macos_2p_vanilla_map.rep`, `linux_6p_custom_map.rep`, `macos_6p_custom_map.rep`).
3. **Dual-Game Parity**: Both `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) built and verified.
4. **Tests**: `graphics_driver_test` **100% PASSED** on tested platforms (including new skinning/instancing fallback tests).
5. **Docs & Benchmark Report**:
   - Before/after CSV comparison tables with explicit **`FPS`** column added to [PLAN-023_BENCHMARK_REPORT.md](../reports/PLAN-023_BENCHMARK_REPORT.md).
   - [PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md](PLAN-023_HARDWARE_PERFORMANCE_OPTIMIZATION_ROADMAP.md) Wave 6 checkboxes marked `[x]` and `docs/WORKLOG/YYYY-MM-DIARY.md` updated.
   - Conventional Commits without `@` in subject/type and no stray `#<number>`.
