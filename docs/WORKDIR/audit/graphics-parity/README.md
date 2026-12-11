# Graphics Backends 1:1 Parity Audit (`DXVK` / Native Direct3D 8 Baseline)

> [!NOTE]
> **AI-Generated Technical Audit**: This document suite captures a deep, line-by-line architectural and behavioral parity audit of every graphics backend in GeneralsX against the **DXVK / Native Direct3D 8 (`D3D8`)** baseline (verified on branch `modular_graphics_drivers`). Every finding cites exact repository paths and line numbers.

## 1. Purpose & Architecture Overview

GeneralsX renders Command & Conquer: Generals and Zero Hour through a Direct3D 8 abstraction (`DX8Wrapper` / `WW3D2`) layered over `Core/Drivers/Graphics/`. Each graphics backend takes one of two architectural routes:

1. **Direct Wrapper Drivers (1:1 Reference Baselines)**:
   - **`DXVK`** (`dxvk`, Linux / macOS): `libdxvk_d3d8` implements Direct3D 8 directly over D3D9 and Vulkan 1.1+.
   - **`D3D8To9`** (`d3d8to9`, Windows x64 fallback): Vendored `crosire/d3d8to9` (v1.16.0 + GeneralsX patches `0001`–`0005`) translates Direct3D 8 calls directly to native Windows `System32\d3d9.dll`.
   - **`D3D8Native`** (`d3d8`, Windows 32-bit legacy): Loads retail `D3D8.DLL` directly.
2. **Modular Native RHI Backends (`core_gfx_d3d8_frontend` + `IGfxBackend`)**:
   - **`D3D11`** (`d3d11`, Windows x64 primary, priority 100)
   - **`Vulkan`** (`vulkan`, Linux primary / opt-in Win & macOS, priority 100)
   - **`Metal`** (`metal`, macOS primary, priority 100)
   - **`OpenGL`** (`opengl`, Linux low-end fallback, priority 40)
   - **`WebGPU`** (`webgpu`, Emscripten browser primary, priority 100)
   - **`WebGL2`** *(Proposed, Emscripten fallback, priority 60 — no implementation exists yet)*

Because all modular native backends share `D3D8Frontend` (`Core/Drivers/Graphics/Common/Source/D3D8Frontend.cpp`), `D3D8ShaderIR` (`D3D8ShaderIR.cpp`), `D3D8FormatUtils` (`D3D8FormatUtils.cpp`), `D3D8VertexLayout` (`D3D8VertexLayout.cpp`), and `IGfxBackend` (`Core/Drivers/Graphics/Include/GraphicsDriver/IGfxBackend.h`), achieving **1:1 visual and functional parity with DXVK / Native D3D8** requires fixing three classes of gaps:

- **Shared `D3D8Frontend` / `IGfxBackend` / `D3D8ShaderIR` gaps** that currently block all five native backends simultaneously (`W3DPostProcess` Bloom/HDR/FXAA, GPU readback/screenshots/smudges, specular highlights, TexGen, projected UVs, Z-bias, wireframe, blend ops, missing `D3DCAPS8` bits).
- **Cross-backend shader bugs** mirrored across every shader translation (`coords.zw = (0, 1)` freezing 2D UV scroll/grid animations, `D3DRS_ZENABLE == FALSE` writing depth on OpenGL/Metal/Vulkan, `XYZRHW` ignoring `rhw`).
- **Backend-specific bugs, memory-safety defects, WSI/HiDPI/VSync issues, MSAA resolve, and performance bottlenecks** unique to each API (`D3D11`, `Vulkan`, `OpenGL`, `Metal`, `WebGPU`, plus the proposed `WebGL2` architecture).

---

## 2. Companion Documents

| Document | Scope | Primary Platforms | Priority |
|---|---|---|---|
| [WRAPPERS_BASELINE.md](WRAPPERS_BASELINE.md) | 1:1 reference behavior (`DXVK`, `D3D8To9`, `D3D8Native`) and remaining wrapper caveats | Linux / macOS / Windows | Baseline |
| [D3D11.md](D3D11.md) | Native Direct3D 11 (`Core/Drivers/Graphics/D3D11/`) parity & performance audit | Windows x64 (Primary) | 100 |
| [VULKAN.md](VULKAN.md) | Native Vulkan 1.1+ (`Core/Drivers/Graphics/Vulkan/`) safety, WSI & parity audit | Linux (Primary), Win/macOS (Opt-in) | 100 |
| [OPENGL.md](OPENGL.md) | Native OpenGL 3.3 Core (`Core/Drivers/Graphics/OpenGL/`) parity & performance audit | Linux (Low-end fallback) | 40 |
| [METAL.md](METAL.md) | Native macOS Metal (`Core/Drivers/Graphics/Metal/`) safety, Retina & parity audit | macOS (Primary) | 100 |
| [WEBGPU_WEBGL.md](WEBGPU_WEBGL.md) | Emscripten WebGPU audit + WebGL2 feasibility & `Core/Drivers/Graphics/WebGL/` design | WebAssembly / Browser | 100 / 60 (Planned) |

---

## 3. Master Parity Matrix Across All Backends

Legend: **Full** = 1:1 with DXVK/D3D8 · **Partial** = works with bugs or omissions · **No / Broken** = missing or produces incorrect output · **Planned** = proposed for WebGL2.

| Capability / Feature | `DXVK` | `D3D8To9` | `D3D8Native` | `D3D11` | `Vulkan` | `OpenGL` | `Metal` | `WebGPU` | `WebGL2` (Proposed) |
|---|---|---|---|---|---|---|---|---|---|
| **GPU FFP T&L (`supportsGpuFixedFunction`)** | Full | Full | Full | Yes | Yes | Yes | Yes | **No** (`false`, CPU T&L) | **Planned (Yes)** |
| **Terrain/Road `ps_1_1` (Modes 1–4)** | Full | Full | Full | Yes | Yes | Yes | Yes | Yes (no sat) | Planned |
| **`ps_1_0`–`ps_1_4` & `W3DPostProcess` (Bloom/HDR/FXAA)** | **Full** | **Full** (`gx_shader_tokens.cpp`) | **Full** | **Broken** | **Broken** | **Broken** | **Broken** | **Broken** | Broken until shared IR fixed |
| **`vs_1_0`/`vs_1_1` Full Opcodes + GPU Path** | **Full** | **Full** | **Full** | **Partial** (6 opcodes, CPU-only) | **Partial** (6 opcodes, CPU-only) | **Partial** (6 opcodes, CPU-only) | **Partial** (6 opcodes, CPU-only) | **Partial** (6 opcodes, CPU-only) | Partial until shared IR fixed |
| **2D UV Transform Translation (`coords.zw = (1,0)`)** | Full | Full | Full | **Broken** (`(0,1)`) | **Broken** (`(0,1)`) | **Broken** (`(0,1)`) | **Broken** (`(0,1)`) | **Broken** (`(0,1)`) | Fix at day 1 (`(1,0)`) |
| **TexGen `CAMERASPACEPOSITION`** | Full | Full | Full | Yes | Yes | Yes | Yes | Yes | Planned |
| **TexGen `NORMAL` & `REFLECTIONVECTOR`** | Full | Full | Full | **No** | **No** | **No** | **No** | **No** | Needs shared `IGfxBackend` |
| **Projective Texturing (`D3DTTFF_PROJECTED`)** | Full | Full | Full | **No** | **No** | **No** | **No** | **No** | Needs `vec3/4` UV varying |
| **Specular Lighting (`D3DRS_SPECULARENABLE`)** | Full | Full | Full | **No** | **No** | **No** | **No** | **No** | Needs shared `IGfxBackend` |
| **Combiner 4 Stages + `DOTPRODUCT3` (op 24)** | Full | Full | Full | Yes (caps disabled) | Yes (caps disabled) | Yes (caps disabled) | Yes (caps disabled) | **No op 24** | Planned (w/ op 24) |
| **Combiner Stages 4–7 & 3-Arg (`COLORARG0`/`TEMP`)** | Full | Full | Full | **No** | **No** | **No** | **No** | **No** | Needs shared `IGfxBackend` |
| **`D3DRS_ZENABLE == FALSE` Respects Depth Write** | Full | Full | Full | Yes (`DepthEnable=FALSE`) | **Broken** (`depthTestEnable=TRUE`) | **Broken** (`Always` + write) | **Broken** (`Always` + write) | Yes | Fix at day 1 |
| **`D3DRS_ZBIAS` (Direct Render State)** | Full | Full | Full | **No** | **No** | **No** | **No** | **No** | Supported (`glPolygonOffset`) |
| **`D3DRS_FILLMODE` (Wireframe / Point)** | Full | Full | Full | **No** | **No** | **No** | **No** | **No** (no core API) | **No** (no core API) |
| **`D3DRS_BLENDOP` (`REVSUBTRACT`, etc.)** | Full | Full | Full | **No** | **No** | **No** | **No** | **No** | Needs shared `IGfxBackend` |
| **User Clip Planes (`SetClipPlane`)** | Full | Full (6 planes) | Full | **No** | **No** | **No** | **No** | **No** | Emulatable via FS `discard` |
| **Samplers: `MAXMIPLEVEL` / `LODBias` / `BORDER`** | Full | Full | Full | **Broken** (`MinLOD=0` bug) | Partial (`maxMip` OK, others no) | Partial (`mipDisable` breaks `MIN_LOD`) | Partial (`NotMipmapped` breaks `lodMin`) | **Spec bug** (`aniso` + `Nearest`) | Planned |
| **Anisotropic Filtering Enabled in Engine** | Full | Full | Full | **Blocked by `D3DCAPS8`** | **Blocked by `D3DCAPS8`** | **Blocked by `D3DCAPS8`** | **Blocked by `D3DCAPS8`** | **Blocked by `D3DCAPS8`** | Blocked until caps fixed |
| **Range Fog Enabled in Engine** | Full | Full | Full | **Blocked by `D3DCAPS8`** | **Blocked by `D3DCAPS8`** | **Blocked by `D3DCAPS8`** | **Blocked by `D3DCAPS8`** | **Blocked by `D3DCAPS8`** | Blocked until caps fixed |
| **Native MSAA 4x** | **Yes** | Disabled by cap (`false`) | **Yes** | **No** | **No** | **No** | **No** | **Partial** (broken w/ 1x RT + default depth) | Planned (MSAA RBO + blit) |
| **Offscreen RT Depth Sharing & Size Matching** | Full | Full | Full | Partial | **Broken / UAF** | **Broken** | **Broken** | **Broken** | Fix per design |
| **Screenshots & Heat-Haze Smudges (`CopyRects`)** | Full | Full (`patch 0004`) | Full | **Broken** (black) | **Broken** (black) | **Broken** (black) | **Broken** (black) | **Broken** (async `mapAsync`) | **Easy** (`glReadPixels`) |
| **Gamma Ramp (`SetGammaRamp`)** | Full | Full | Full | **No** (GDI fallback) | **No** | **No** | **No** | **No** | LUT/shader pass |
| **VSync / Present Interval Control** | Full | Windowed Immediate | Full | **No** (`Present(0,0)` no tearing) | **Broken** (forces `IMMEDIATE`) | **Broken** (forces `SetSwapInterval(0)`) | **Broken** (`displaySyncEnabled=NO`) | rAF-paced | rAF-paced |
| **HiDPI / Retina Scaling** | Full (macOS) | N/A | N/A | **No** | **Broken** (flag omitted) | **No** | **Broken** (flag omitted) | **No** | DevicePixelRatio canvas |
| **Minimize / Device-Lost / Resize Safety** | Full | Full | Full | **Deadlocks / spins** | **P0 UAF & Deadlocks** | **Stale size / spins** | **P0 UAF / 1s stall** | **No deviceLost / no reconfigure** | Context lost/restored |
| **Memory & Sync Safety (No UAF / Races / Crashes)** | High | High | High | Medium (Hybrid GPU/cache limit issues) | **Critical P0 bugs** | Medium | **Critical P0 bugs** | **Critical P0 spec bugs** | Clean by design |

---

## 4. Engine D3D8 Consumer Inventory (`Generals` & `GeneralsMD`)

A full scan of `WW3D2` and `W3DDevice` reveals every shader file, inline shader bytecode array, and non-trivial D3D8 state actually exercised by the game engine.

### 4.1 Shaders (`.pso`, `.vso`, and Inline Bytecode)

| Shader | Consumer Location | Instructions / Features Used | Status on Native Backends |
|---|---|---|---|
| `shaders\terrain.pso` | `W3DShaderManager.cpp:2005` | `ps.1.1`: `tex t0..t1`, `lrp r0, v0.a, t1, t0`, `mul r0, r0, v0` | **Works** (PS Mode 1, 2 tex) |
| `shaders\terrainnoise.pso` | `W3DShaderManager.cpp:2015` | `ps.1.1`: Mode 1 + `mul r0, r0, t2` | **Works** (PS Mode 1, 3 tex) |
| `shaders\terrainnoise2.pso` | `W3DShaderManager.cpp:2026` | `ps.1.1`: Mode 1 + `t2`, `t3` | **Works** (PS Mode 1, 4 tex) |
| `shaders\fterrain.pso` | `W3DShaderManager.cpp:3658` | `ps.1.1`: `tex t0..t1`, `mul r0, t1, t0`, `mul r0, r0, v0` | **Works** (PS Mode 2, 2 tex) |
| `shaders\fterrain0.pso` | `W3DShaderManager.cpp:3663` | `ps.1.1`: `tex t1`, `mov r0, t1`, `mul r0, r0, v0` | **Works** (PS Mode 3) |
| `shaders\fterrainnoise.pso` | `W3DShaderManager.cpp:3668` | `ps.1.1`: Mode 2 + `t2` | **Works** (PS Mode 2, 3 tex) |
| `shaders\fterrainnoise2.pso` | `W3DShaderManager.cpp:3673` | `ps.1.1`: Mode 2 + `t2`, `t3` | **Works** (PS Mode 2, 4 tex) |
| `shaders\roadnoise2.pso` | `W3DShaderManager.cpp:2327` | `ps.1.1`: `tex t0..t2`, `mul t0*t1`, `mul *t2`, `mul *v0` | **Works** (PS Mode 4) |
| `shaders\Trees.vso` | `W3DTreeBuffer.cpp:1362, 1725, 1977-2025` | `vs.1.1`: `mov`, `sub`, `mov a0.x`, `c[a0.x+8]`, `mad`, `m4x4`, `mul`, `add` | **Works via CPU eval** |
| `shaders\Trees.pso` | `W3DTreeBuffer.cpp:1366` (bound under `#if 0` at `:2027`) | `ps.1.1`: `mul_x2 r0.rgb, r0, c1`, `mov r0.a, t0.a` | Fails `CreatePixelShader` (unused `#if 0`) |
| `shaders\monochrome.pso` | `W3DShaderManager.cpp:306, 435-467` | `ps.1.1`: `tex t0`, `dp3 r1, t0, c0`, `mul r1, r1, c1`, `lrp r0, c2, r1, t0` + `SetPixelShaderConstant(0..2)` | **Broken** — falls back to `ScreenBWFilterDOT3`, also broken by missing `DOTPRODUCT3` cap (`:571`) |
| `shaders\wave.pso` & `wave.vso` | `W3DWater.cpp:930, 934, 1940-1941` (`WATER_TYPE_2_PVSHADER`) | EMBM `texbem` wave reflection shader + projection VS | **Broken** (`CreatePixelShader`/`CreateVertexShader` fail) |
| `W3DWater::reflectionShaderBytecode` | `W3DWater.cpp:967-980` | Inline `ps_1_1`: `def c1`, `tex t0`, `dp3 r1.rgb`, `mov 1-r1`, `add`, `mul r0.rgb, r1, c0`, `mov 1-r0`, `+mov r0.a, c0.a` | **Broken** (`m_reflectionPixelShader == 0`) |
| `W3DPostProcessShaders::Copy` | `W3DPostProcess.cpp:140`, `W3DPostProcessShaders.h:37` | Inline `ps_1_1`: `tex t0; mov r0, t0` | **Broken** |
| `W3DPostProcessShaders::BloomExtract` | `W3DPostProcess.cpp:143`, `W3DPostProcessShaders.h:59` | Inline `ps_1_1`: `def c0..c2`, `dp3`, `sub_sat`, `mul`, `+mov` | **Broken** — Bloom disabled (`:284`) |
| `W3DPostProcessShaders::BloomBlur4Tap` | `W3DPostProcess.cpp:146`, `W3DPostProcessShaders.h:88` | Inline `ps_1_1`: `def c0`, `tex t0..t3`, `add`, `mul` | **Broken** — Bloom disabled |
| `W3DPostProcessShaders::BloomComposite` | `W3DPostProcess.cpp:149`, `W3DPostProcessShaders.h:111` | Inline `ps_1_1`: `def c0`, `tex t0..t1`, `mad_sat`, `+mov` | **Broken** — Bloom disabled |
| `W3DPostProcessShaders::BloomCompositeHDR` | `W3DPostProcess.cpp:152`, `W3DPostProcessShaders.h:136` | Inline `ps_1_1`: `def c0..c1`, `mad`, `mul`, `mov 1-r1`, `+mov` | **Broken** — Bloom+HDR disabled |
| `W3DPostProcessShaders::ToneMapOnly` | `W3DPostProcess.cpp:155`, `W3DPostProcessShaders.h:160` | Inline `ps_1_1`: `def c1`, `mul`, `mov 1-r1`, `+mov` | **Broken** — HDR disabled |
| `W3DPostProcessShaders::FXAA` | `W3DPostProcess.cpp:158`, `W3DPostProcessShaders.h:190` | Inline `ps_1_1`: `def c0..c1`, `tex t0..t3`, `add`, `mul`, `sub`, `dp3`, `lrp`, `+mov` | **Broken** — FXAA disabled (`:287`) |
| `W3DProfilerFrameCapture::swizzleShader` | `W3DProfilerFrameCapture.cpp:70-82, 182-188` (`PROFILER_ENABLED`) | Inline `ps_1_4`: `texld`, `mov` swizzles, `mul`, `mad`, `SetPixelShaderConstant(0..2)` | **Broken** (`ps_1_4` rejected) |

### 4.2 Non-Trivial Fixed-Function & Device Call Sites

- **2D UV Texture Matrix Translation**: `mapper.cpp:181-184` (`LinearOffsetTextureMapperClass`), `:261-262` (`GridTextureMapperClass`), `:606-609` (`ZigZag`, `Rotate`, `Sine`, `Step`) set `tex_matrix[0].Z` / `tex_matrix[1].Z` (transposed to D3D8 row 2 via `dx8wrapper.h:1330`). Currently **frozen** across all 5 native backends due to `(u, v, 0, 1)` padding instead of `(u, v, 1, 0)`.
- **Environment & Normal TexGen**: `D3DTSS_TCI_CAMERASPACENORMAL` (`0x10000`) and `D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR` (`0x30000`) in `mapper.cpp:627, 653, 710, 712, 811, 826, 841, 870, 1221, 1250` and `matrixmapper.cpp:187` — **ignored** (fall back to `PASSTHRU` UV0).
- **Projective Shadows & Decals**: `D3DTTFF_PROJECTED | D3DTTFF_COUNT3` in `mapper.cpp:902` (`ScreenMapperClass`) and `matrixmapper.cpp:162` (`MatrixMapperClass::PERSPECTIVE_PROJECTION`) — **ignored** (`uv.xy / uv.z` perspective divide absent).
- **Specular Highlights**: `D3DRS_SPECULARENABLE` / `D3DRS_LOCALVIEWER` in `shader.cpp:960` and `W3DWater.cpp:2466-2467` — **dropped** in CPU T&L and all GPU shaders.
- **Direct Depth Bias**: `DX8Wrapper::Set_DX8_Render_State(D3DRS_ZBIAS, 8)` in `W3DWaterTracks.cpp:917, 956`, `dx8renderer.cpp:2226, 2234`, `W3DScene.cpp:996-1089`, `scene.cpp:117-137` — **dropped** (causes z-fighting).
- **Wireframe & Point Fill**: `D3DRS_FILLMODE` in `ww3d.cpp:651-657, 699`, `W3DWater.cpp:2993-2997, 3403-3407`, `W3DScene.cpp:1036-1088`, `scene.cpp:122-136` — **ignored**.
- **Subtractive Camera Fade**: `D3DRS_BLENDOP` (`D3DBLENDOP_REVSUBTRACT`) in `W3DStatusCircle.cpp:364-366` (`ScriptEngine::FADE_SUBTRACT`) — **renders additive** instead of subtractive.
- **Screenshots & Heat-Haze Smudges**: `CopyRects` in `W3DScreenshot.cpp:208` and `W3DSmudge.cpp:186, 487`, plus `GetFrontBuffer` in `dx8wrapper.cpp:3544` — **produce solid black**.
- **Border Address Mode**: `D3DTADDRESS_BORDER` + `D3DTSS_BORDERCOLOR` in `W3DTerrainParticles.cpp:333-335` — **degrades to Clamp** (edge smearing).
- **Hidden Caps Gating Existing Features**: `texturefilter.cpp:217-232` (AF), `dx8wrapper.cpp:754` (Range Fog), `W3DShaderManager.cpp:571` & `render2d.cpp:674` (DOT3 grayscale + `MULTIPLYADD`), `dx8caps.cpp:502, 529` & `dx8wrapper.cpp:878` (`HWTRANSFORMANDLIGHT`).

---

## 5. Shared Layer Audit (`D3D8Frontend`, `D3D8ShaderIR`, `D3D8FormatUtils`, `IGfxBackend`)

> [!NOTE]
> **Shared Upgrade Status (Wave 1 + D3D11 Full 1:1 Applied)**: `IGfxBackend.h`, `D3D8Frontend.cpp`, `D3D8FormatUtils.{h,cpp}`, and `D3D8ShaderIR.cpp` now implement the shared `ps_1_0`–`ps_1_4` custom pixel shader path, GPU `vs_1_0`–`vs_1_1` vertex shader hooks, zero-copy dynamic `mapBuffer()`/`unmapBuffer()`, `copyTexture`/`readbackTexture`, `setGammaRamp`, scissor-clipped partial `Clear(pRects)`, `BUMPENVMAP` / `D3DFMT_V8U8`, `BGRA8` zero-swizzle + per-mip dirty tracking + DXT block-aligned `LockRect`/`CopyRects`, `DXT2`/`DXT4` un-premultiply, real `StateBlock`s, `TestCooperativeLevel` + bytecode PS/VS recovery on device loss, `CheckDeviceFormat` RT/format coverage, `GetDisplayMode` refresh rate, `D3DCAPS8` extensions, `(u, v, 1, 0)` UV padding, `TCI_NORMAL`/`REFLECTIONVECTOR`, `D3DTTFF_PROJECTED`, `COLORARG0`/`ALPHAARG0`, `ZBIAS`/`FILLMODE`/`BLENDOP`/`CLIPPLANE`, CPU FFP lighting without normals, and `D3D8ShaderIR` full VS opcodes + `oFog == 0.0f` preservation + `oD0` clamping. `D3D11` consumes all shared hooks; `Vulkan`, `OpenGL`, `Metal`, and `WebGPU` remain on the roadmap below for per-backend wiring.

### 5.1 Critical Bugs in `Core/Drivers/Graphics/Common/Source/`

1. **`D3D8ShaderIR::parsePixelShader()` (`D3D8ShaderIR.cpp:155-299`) & `SetPixelShaderConstant` (`D3D8Frontend.cpp:477`)**:
   - Accepts only `D3DPS_VERSION(1, 1)` (`:157`), rejecting `ps_1_0`, `ps_1_2`, `ps_1_3`, `ps_1_4`.
   - Matches only 4 rigid terrain/road patterns (`:259-289`); rejects `DEF`, `ADD`, `SUB`, `MAD`, `DP3`, `DP4`, `CND`, `CMP`, `BEM`, `TEXCOORD`, `TEXKILL`, `TEXBEM`, `TEXLD`, temp `r1..r5`, constants `c0..c7`, co-issue `+`, modifiers (`_sat`, `_x2`, `1-x`, `_bx2`), and partial write masks. Even `tex t0; mov r0, t0` fails (`:292`).
   - `SetPixelShaderConstant()` is a no-op (`D3D8Frontend.cpp:477`).
2. **`D3D8ShaderIR::parseVertexShader()` / `evaluateVertexShader()` (`D3D8ShaderIR.cpp:40-153, 301-537`)**:
   - Accepts only `vs_1_1` (`:42`) on stream 0 (`:64`) with 7 opcodes (`NOP`, `MOV`, `ADD`, `SUB`, `MUL`, `MAD`, `M4x4`). Rejects `RCP`, `RSQ`, `DP3`, `DP4`, `MIN`, `MAX`, `SLT`, `SGE`, `EXP`, `LOG`, `LIT`, `DST`, `FRC`, `M4x3`, `M3x4`, `M3x3`, `M3x2`, `CONSTMEM`.
   - Evaluates exclusively on CPU (`D3D8Frontend.cpp:1816`), discards `oD1`, `oPts`, `oT4..7`, and `.zw` (`:522-536`), and contains a fog bug at `:535` rewriting `oFog == 0.0f` (100% fog) to `1.0f` (0% fog).
3. **2D Texture Coordinate Padding (`D3D8Frontend.cpp:2139`)**:
   - CPU FFP path writes `{ u, v, 0.0f, 1.0f }` instead of `{ u, v, 1.0f, 0.0f }`, and `:2122-2124` truncates `TEXCOORDSIZE3`/`4`.
4. **`D3DCAPS8` Omissions (`D3D8Frontend.cpp:3200-3257`)**:
   - Missing `D3DDEVCAPS_HWTRANSFORMANDLIGHT` (`:3210`), `VertexShaderVersion` left `0` (`:3206`), missing `D3DPRASTERCAPS_FOGRANGE | ZBIAS | ANISOTROPY` (`:3212`), `D3DPTFILTERCAPS_MINFANISOTROPIC | MAGFANISOTROPIC` (`:3224`), `D3DTEXOPCAPS_DOTPRODUCT3` (`:3226-3233`), `D3DPCMPCAPS_NEVER | NOTEQUAL` (`:3213, 3218`), `D3DPMISCCAPS_BLENDOP`, `D3DPTADDRESSCAPS_BORDER`, `D3DCAPS2_FULLSCREENGAMMA`, `D3DSHADECAPS_SPECULARGOURAUDRGB`, `VertexProcessingCaps`, `MaxPointSize > 1.0f`.
5. **Format & Surface Pitch Bugs (`D3D8FormatUtils.cpp`, `D3D8Frontend.cpp:3147-3176`)**:
   - `D3DFMT_V8U8` (`W3DWater.cpp:481, 567`) falls to `w*1` default (`:104`) — **heap buffer overflow risk** if `CheckDeviceFormat` were ever enabled without fixing `formatRowPitch`.
   - `D3DFMT_R8G8B8` uses `w*4` (`:94-95`) and decodes as `L8` (`:305`).
   - `DXT2`/`DXT4` premultiplied alpha is un-handled (`:184, 191`); `LockRect` (`:2759-2777`) & `CopyRects` (`:942-974`) use linear `pitch / width` byte offsets on 4×4 DXT blocks; `CheckDeviceFormat` permits DXT formats with `D3DUSAGE_RENDERTARGET`.
   - `D15S1`/`D24X4S4` return `true` in `isDepthStencilFormat()` (`:126, 129`) yet fail `CheckDeviceFormat` / `CheckDepthStencilMatch`.
6. **Device Semantics & State Gaps (`D3D8Frontend.cpp`)**:
   - `TestCooperativeLevel()` (`:389`) hardcodes `D3D_OK`; `Reset()` (`:792-840`) fails to reset render states, TSS, matrices, lights, or validate `D3DPOOL_DEFAULT` cleanup.
   - `SetRenderTarget()` (`:986-1008`) does **not** reset `m_viewport` to the new RT dimensions; `D3D8Surface::GetDesc()` (`:2971-2984`) always reports `MultiSampleType = 0` and texture-backed `D3D8Surface` constructor (`:2900-2911`) hardcodes `usage = 0, pool = D3DPOOL_DEFAULT`.
   - `MultiplyTransform()` (`:1130-1152`) computes `current * matrix` instead of D3D8 `matrix * current`.
   - `Clear()` (`:1103-1106`) discards `Count` and `pRects`.
   - `GetFrontBuffer()` (`:416`), `CreateCubeTexture()` (`:408`), `CreateVolumeTexture()` (`:407`), `SetGammaRamp()` (`:404`), `SetClipPlane()` (`:434`), and all `*StateBlock()` methods (`:438-443`) are stubs/no-ops.
   - `LockRect`/`UnlockRect` (`:2759-2787`) ignores `D3DLOCK_READONLY` and re-uploads **all** mip levels whenever one mip changes.
   - Stages `4..7`, `D3DTSS_COLORARG0`/`ALPHAARG0`/`RESULTARG`, `D3DTA_SPECULAR`/`TEMP`, `D3DTOP_BUMPENVMAP*`, `D3DRS_ZBIAS`, `D3DRS_FILLMODE`, `D3DRS_BLENDOP`, `D3DRS_CLIPPLANEENABLE`, `D3DRS_FOGTABLEMODE`, `D3DBLEND_SRCALPHASAT`/`BOTH*`, lighting without `D3DFVF_NORMAL`, and `D3DFVF_XYZRHW` `1/w` perspective are missing or dropped.

### 5.2 Proposed `IGfxBackend` RHI Extension Blueprint (`IGfxBackend.h`)

To unblock all modular backends with one contract upgrade:
1. **Swapchain / WSI (`GfxSwapchainDesc`)**: Add `presentInterval` (0 = immediate, 1+ = vsync) populated from `FullScreen_PresentationInterval`, plus real `isDeviceLost()` / `recreateDevice()` cooperation for `TestCooperativeLevel()`.
2. **Pipeline State (`GfxPipelineState`)**: Add `GfxFillMode fillMode`, `GfxBlendOp blendOp`, `int32_t zBias` (plus `depthBiasClamp`/`slopeScaled`), `bool multisampleAntialias`, `uint32_t clipPlaneMask`, and `bool flatShade`.
3. **Sampler State (`GfxSamplerState`)**: Add `float mipLodBias`, `uint32_t borderColor` (RGBA8), and `GfxAddressMode::Border` / `MirrorOnce`.
4. **Vertex & Combiner Uniforms**:
   - Expose `uint32_t localViewer` and `float materialPower` across all backend vertex uniform packers (`GfxVertexUniforms` already carries `materialPower` at `:411` and `specularEnable` at `:415`, unused by backends).
   - Widen `GfxCanonicalVertex::uv` and backend interpolators from `vec2` to `vec4` (or `vec3`) to carry 3D/4D UVs and `D3DTTFF_PROJECTED` `q`.
   - Add `specular[4]` to `GfxCanonicalVertex` (`COLOR1`) and vertex-to-fragment stage outputs.
   - Add `colorArg0[4]`, `alphaArg0[4]`, `resultArg[4]` (and `TEMP` register support) + `clipPlanes[6][4]` to uniform structs.
5. **Programmable Pixel Shaders (Universal `ps_1_x` IR)**:
   - Replace the 4-mode `psMode` switch (`IGfxBackend.h:198`) with a compact **`GfxPixelShaderProgram` IR** decoded by `D3D8ShaderIR` for all `ps_1_0`–`ps_1_4` opcodes (`def`, `tex`, `texld`, `mov`, `add`, `sub`, `mul`, `mad`, `dp3`, `dp4`, `lrp`, `cnd`, `cmp`, modifiers `_sat`/`_x2`/`_x4`/`_d2`/`1-x`/`-x`/`_bx2`/`_bias`, co-issue `+`, `r0..r5`, `c0..c7`, `v0..v1`), backed by `setPixelShaderConstants()` / dynamic `GfxCombinerUniforms` constant slots (`c0..c7`), **or** compile the decoded IR to tiny per-shader HLSL / SPIR-V / GLSL / MSL / WGSL programs cached per backend (solving `W3DPostProcess` Bloom/HDR/FXAA, `W3DWater::reflectionShaderBytecode`, and `monochrome.pso` simultaneously).
6. **Copy / Readback / Gamma / Clear Hooks**:
   - Add `copyTexture(src, srcMip, srcRect, dst, dstMip, dstPos)` (GPU-to-GPU RT blit/stretch for smudges & mip copies).
   - Add `readbackTexture(src, mipLevel, rect, outBuffer, outPitch)` (for `GetFrontBuffer()` and RT/backbuffer `CopyRects()` screenshots).
   - Add `setGammaRamp(const uint16_t ramp[3][256])` (256×3 1D LUT applied at present/composite time).
   - Pass viewport/rect scissor regions through `clear(flags, color, depth, stencil, rectCount, rects)`.

---

## 6. Cross-Backend Roadmap to 1:1 Parity

| Wave | Scope | Key Deliverables |
|---|---|---|
| **Wave 0: P0 Stability, Memory Safety & Rendering Corruption** | Immediate crash, UB, deadlock & validation fixes | Fix Vulkan & Metal driver-init CPU UAF; fix Metal 16B stack over-read, `MTLStorageModeShared` discrete-Mac texture crash, and dead-code stencil clear; fix Vulkan mid-frame buffer/texture/offscreen-depth UAF, fence deadlocks, `0x0` minimize crash, and VMA/ring limits; fix WebGPU BC tail-mip alignment, `aniso + Nearest`, MSAA 4× depth + 1× RT mismatch, `m_frameLoaded`, sampled depth layout, and add `DOTPRODUCT3`; fix `ZENABLE == FALSE` depth writes on OpenGL/Metal/Vulkan; fix `(u, v, 1, 0)` 2D UV padding everywhere. |
| **Wave 1: Shared Frontend, `D3DCAPS8`, Readback & `W3DPostProcess`** | One-time shared `D3D8Frontend` / `IGfxBackend` / `D3D8ShaderIR` upgrades | Replace hardcoded 4-mode PS matcher with general `ps_1_0`–`ps_1_4` IR + `c0..c7` constants (unlocks all 7 `W3DPostProcess` shaders, `monochrome.pso`, water reflection); add GPU `copyTexture`/`readbackTexture` (unlocks screenshots & smudges); fix `D3DCAPS8` (`HWTRANSFORMANDLIGHT`, `FOGRANGE`, `MINF/MAGFANISOTROPIC`, `DOTPRODUCT3`, `VertexShaderVersion`, `ZBIAS`, `NEVER/NOTEQUAL`); fix `SetRenderTarget` viewport reset, `MultiplyTransform` pre-multiply, `FormatUtils` `V8U8`/`R8G8B8`, and `GetDesc().MultiSampleType`. |
| **Wave 2: Full FFP, State Parity, MSAA 4× & WSI** | Per-backend visual & OS integration parity | Specular highlights (`COLOR1` + `materialPower`), `TCI_CAMERASPACENORMAL` / `REFLECTIONVECTOR`, `D3DTTFF_PROJECTED`, `ZBIAS`, `FILLMODE`, `BLENDOP`, clip planes, `BORDER`/`LODBias`/`MaxMipLevel` fixes, `setGammaRamp` LUT, MSAA 4× offscreen + resolve on D3D11/Vulkan/OpenGL/Metal, VSync/tearing control, HiDPI Retina flags (`Metal`/`Vulkan`/`OpenGL`), `canSubmitFrame` minimize/occlusion gates, `DEVICE_REMOVED`/`LOST` recovery, Optimus/hybrid GPU + software-ICD probing. |
| **Wave 3: Performance, Resource Architecture & Browser Expansion** | Frame pacing, memory reduction & WebGL2 | WebGPU GPU FFP fast path + shrink 114 MiB WASM rings; decouple `cmake/emscripten.cmake` + implement `Core/Drivers/Graphics/WebGL/` (`WebGL2` fallback with safe `#canvas` cascade) + Emscripten `Generals`; D3D11 DXBC cache, zero-swizzle `BGRA8`, single-copy dynamic VBs, state-cache LRU (4096 limit); Vulkan VMA, `VkPipelineCache`, batched staging; OpenGL persistent/dynamic VBO rings & PBOs; Metal `MTLStorageModePrivate` + `MTLBinaryArchive` + GPU-synced uploads. |
