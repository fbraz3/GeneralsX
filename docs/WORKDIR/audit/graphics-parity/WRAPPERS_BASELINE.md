# Wrapper Graphics Backends Baseline (`DXVK`, `D3D8To9`, `D3D8Native`)

> [!NOTE]
> These three drivers bypass `core_gfx_d3d8_frontend` / `IGfxBackend` and implement the `IDirect3D8` ABI directly over native or translation runtimes. Together, **`DXVK`** (Linux / macOS) and embedded **`D3D8To9`** (Windows x64) define the **1:1 visual and behavioral parity target** for every modular native backend.

---

## 1. Driver Roles & Priorities

| Driver ID | Alias | Priority | Target OS | Underlying Stack | Source Directory |
|---|---|---:|---|---|---|
| `dxvk` | `d3d8-dxvk` | `80` | Linux, macOS | `libdxvk_d3d8` (D3D8 -> D3D9 -> Vulkan 1.1+ / MoltenVK) | `Core/Drivers/Graphics/DXVK/` (`DXVKGraphicsDriver.cpp:219, 233`) |
| `d3d8to9` | `dx9` | `80` | Windows (fallback under `d3d11`) | Vendored `crosire/d3d8to9` v1.16.0 -> `System32\d3d9.dll` | `Core/Drivers/Graphics/D3D8To9/`, `Dependencies/d3d8to9/` |
| `d3d8` | `native` | `50` | Windows 32-bit (`win32`, `vc6`, `mingw-w64-i686`) | Native Windows `D3D8.DLL` | `Core/Drivers/Graphics/D3D8Native/` |

*(Note: Priorities were updated on branch `modular_graphics_drivers` so native backends `d3d11`, `vulkan`, and `metal` sit at `100`, while `dxvk` and `d3d8to9` sit at `80` as battle-tested fallback baselines.)*

---

## 2. Embedded `d3d8to9` (`Core/Drivers/Graphics/D3D8To9/`, `Dependencies/d3d8to9/`)

### 2.1 Architecture & GeneralsX Patches (`0001`–`0005`)

GeneralsX vendors `crosire/d3d8to9` v1.16.0 (`Dependencies/d3d8to9/SOURCE.txt`) as a static library (`gx_d3d8to9`) with five custom patches that solve Windows 64-bit, DLL-shadowing, shader-dependency, and readback problems:

1. **Patch `0001` — `System32\d3d9.dll` Isolation (`d3d8to9.cpp:142-160`)**:
   - Explicitly resolves `GetSystemDirectoryW` + `LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_SYSTEM32)` when loading `d3d9.dll`, preventing app-local DXVK drop-in `d3d9.dll` binaries from hijacking the native Windows D3D9 fallback, and disables upstream log files/popup dialogs.
2. **Patch `0002` — 64-bit Shader & StateBlock Handle Tables (`gx_handle_table.hpp`, `d3d8to9.hpp:196-198`)**:
   - Maps 64-bit `IDirect3DVertexShader9*` / `IDirect3DPixelShader9*` / `IDirect3DStateBlock9*` pointers through 32-bit `DWORD` handle tables so `win64` never truncates handles passed across D3D8 `DWORD` APIs.
3. **Patch `0003` + `0005` — Zero-Dependency `vs_1_x` & `ps_1_x` Translation (`gx_shader_tokens.cpp:67-214`)**:
   - Completely removes the runtime dependency on `d3dx9_43.dll` (`D3DXAssembleShader` / disassembler).
   - `gx_ps8to9()` (`:67-97`): Translates **`ps_1_0` through `ps_1_4`** (promoting `ps_1_0` -> `ps_1_1`), properly skipping `OP_COMMENT` and `OP_DEF` float payloads so embedded `0x0000FFFF` bit patterns never truncate a shader (patch `0005`).
   - `gx_vs8to9()` (`:99-214`): Translates **`vs_1_0` and `vs_1_1`**, parses full `D3DVSD` vertex declarations (emitting D3D9 `OP_DCL` for `v0..v16` + `OP_DEF` into `D3DSPR_CONST` for `D3DVSD_TOKEN_CONSTMEM`), and patches D3D8->D3D9 missing scalar replicate swizzles (`.w` on `RCP`, `RSQ`, `EXP`, `LOG`, `EXPP`, `LOGP`).
   - **Parity Result**: **100% compatibility** with all 7 `W3DPostProcess` shaders (Bloom, HDR, FXAA), `W3DShaderManager` (`terrain*.pso`, `fterrain*.pso`, `roadnoise2.pso`, `monochrome.pso`), `W3DWater` (`wave.vso`/`.pso`, `reflectionShaderBytecode`), `W3DTreeBuffer` (`Trees.vso`/`Trees.pso`), and `W3DProfilerFrameCapture` (`ps_1_4`).
4. **Patch `0004` — Software-Free `CopyRects` & Readback (`d3d8to9_device.cpp:453-599, 628-635`)**:
   - `GxCopyRectByLock()` implements CPU->Managed uploads (fonts), GPU render-target readback via `IDirect3DDevice9::GetRenderTargetData` (so `W3DScreenshot.cpp` captures full-frame screenshots without `d3dx9_43.dll`), and GPU-to-GPU `StretchRect` for `D3DPOOL_DEFAULT -> D3DPOOL_DEFAULT` copies (so `W3DSmudge.cpp` heat-haze distortions work).
   - `GetFrontBuffer()` delegates to `GetFrontBufferData()` (`:628-635`).

### 2.2 Full D3D8 Emulation Coverage & Remaining Caveats

- **FFP & Quirk Emulation (`d3d8to9_device.cpp`, `d3d8types.cpp`)**:
  - Hardware D3D9 FFP covers specular lighting, `TCI_CAMERASPACEPOSITION` / `CAMERASPACENORMAL` / `CAMERASPACEREFLECTIONVECTOR`, `D3DTTFF_PROJECTED`, 2D `(u,v,1,0)` texture-matrix translation, all 8 texture stages, 3-arg `COLORARG0`/`ALPHAARG0`/`TEMP` combiners, `D3DTADDRESS_BORDER` + `BORDERCOLOR`, `MAXMIPLEVEL`, `MIPMAPLODBIAS`, `D3DFILL_WIREFRAME`, cube & volume textures (`d3d8to9_device.cpp:304-343, 1032-1089`).
  - `D3DRS_ZBIAS` maps to scaled floating-point `D3DRS_DEPTHBIAS` (`d3d8to9_device.cpp:37-38, 227-228, 660, 821-824`, `d3d8types.cpp:30-50, 118`), advertising `D3DPRASTERCAPS_ZBIAS`.
  - Clip planes (up to 6) stored and re-applied per draw (`:782-797, 816-820, 1191-1214, 1783-1793`).
  - Spotlight cone `Theta /= 1.75f` quirk when `Theta <= Phi` (`:758-766`), `D3DRS_POINTSIZE_MIN = 0.0f` reset (`:34, 224`), `SetGammaRamp`/`GetGammaRamp` (`:260-267`), full `IDirect3DStateBlock9` support (`:857-955`), real `TestCooperativeLevel()`/`Reset()` (`:107-110, 194-232`), and shader/stateblock refcount lifetime emulation (`:65-105, 1795-1816`).
- **Caveats in GeneralsX**:
  - **MSAA disabled at driver descriptor level**: Upstream `d3d8to9` forwards `CheckDeviceMultiSampleType` (`d3d8to9_base.cpp:142-145`) and honors `MultiSampleType` for `D3DSWAPEFFECT_DISCARD` (`d3d8types.cpp:160-174`), **but** `D3D8To9GraphicsDriver.cpp:100` sets `supportsNativeMSAA = false`, causing `dx8wrapper.cpp:1506-1507` to force `D3DMULTISAMPLE_NONE`.
  - **Windowed immediate present**: `d3d8types.cpp:176-182` forces `D3DPRESENT_INTERVAL_IMMEDIATE` when windowed, matching `D3D8To9GraphicsDriver.cpp:101` (`preferImmediatePresent = true`).

---

## 3. `DXVK` (`Core/Drivers/Graphics/DXVK/Source/DXVKGraphicsDriver.cpp`)

- **Runtime Loading (`:167-175`)**: Dynamically opens `libdxvk_d3d8.so` (Linux) or `libdxvk_d3d8.dylib` (macOS).
- **Full Feature Parity**:
  - **Native MSAA**: `supportsNativeMSAA = true` (`:236`) — 2x/4x/8x MSAA works end-to-end with offscreen resolve.
  - **Complete FFP & Shaders**: All 8 texture stages, specular, `TCI_*` modes, `D3DTTFF_PROJECTED`, 2D `(u,v,1,0)` UV translation, `ZBIAS`, wireframe, 6 clip planes, border color, LOD bias, `maxMipLevel`, cube/volume textures, `vs_1_0/1_1`, `ps_1_0..ps_1_4` (**all `W3DPostProcess` Bloom/HDR/FXAA shaders work**), `CopyRects` / `GetFrontBuffer`, state blocks, gamma ramp, real device cooperative-level handling.
- **GeneralsX Integration & Environment Guardrails**:
  - **SDL3 WSI & Borderless Fullscreen**: `DXVK_WSI_DRIVER=SDL3` (`:138`); `dx8wrapper.cpp:1409-1413` presents windowed and lets SDL3 handle borderless fullscreen.
  - **Configuration Overrides (`:141-143`)**: Sets `DXVK_CONFIG="d3d9.countLosableResources = False; d3d9.forceSamplerTypeSpecConstants = False"` so swapchain resets tolerate unreleased `D3DPOOL_DEFAULT` resources.
  - **Linux Software ICD Filtering (`:64-121, 145`)**: Rewrites `VK_DRIVER_FILES` to exclude `lvp`/`lavapipe`/`softpipe`/`llvmpipe` ICD JSONs, preventing the LLVM 20.x static-init crash in `vkEnumerateInstanceExtensionProperties()`. *(Note: `Vulkan` native backend currently lacks this filter.)*
  - **macOS HiDPI (`:128, 239`)**: Explicitly adds `SDL_WINDOW_HIGH_PIXEL_DENSITY` on Apple and sets `needsHighPixelDensity = true` on macOS (`false` on Linux at `:241`).
  - **Missing Runtime Probe (`:249`)**: Sets `probe = nullptr` intentionally to avoid `dlopen`/`dlclose` side effects during driver probing (still requires Vulkan 1.1+ / MoltenVK at `:148-152, 231`).
  - **Upstream Note**: `gx_shader_tokens.cpp:27` notes that upstream DXVK's `TranslateVertexShader8` maps `D3DVSD_TOKEN_CONSTMEM` to `D3DSPR_CONST2` (accepted internally by DXVK D3D9).

---

## 4. `D3D8Native` (`Core/Drivers/Graphics/D3D8Native/Source/D3D8NativeGraphicsDriver.cpp`)

- **Behavior**: Loads `D3D8.DLL` directly via `LoadLibraryA("D3D8.DLL")` (`:72`, without `LOAD_LIBRARY_SEARCH_SYSTEM32`), advertising `supportsNativeMSAA = true` (`:125`), `preferImmediatePresent = false` (`:126`), `needsHighPixelDensity = false` (`:127`), `defaultPriority = 50` (`:122`).
- **Scope**: 100% retail D3D8 reference semantics on 32-bit Windows builds (`win32`, `vc6`, `mingw-w64-i686`). Not natively usable on 64-bit Windows (`win64` System32 ships no 64-bit `D3D8.DLL` unless an external 64-bit shim is supplied, and `SAGE_GFX_D3D8_NATIVE` defaults to `OFF` on `win64`).

---

## 5. What "1:1 Parity" Means for Native RHI Backends

For `D3D11`, `Vulkan`, `Metal`, `OpenGL`, `WebGPU`, and the planned `WebGL2` backend to reach **1:1 visual and functional parity** with `DXVK` and `D3D8To9`, every native backend (plus shared `D3D8Frontend`/`D3D8ShaderIR`) must match the wrapper baseline across all 10 pillars:

1. **Pixel & Vertex Shaders**: Support `ps_1_0`–`ps_1_4` (constants `c0..c7`, `def`, `dp3`, `add`, `sub`, `mad`, `_sat`, co-issue `+`, `1-x`) and full `vs_1_0`/`vs_1_1` on GPU so `W3DPostProcess` (Bloom/HDR/FXAA), `W3DWater`, `monochrome.pso`, and `Trees.vso` work identically.
2. **Texture Transform & TexGen Fidelity**: Pad 2D UVs to `(u, v, 1, 0)` so `LinearOffset` / `Grid` UV animations move; implement `TCI_CAMERASPACENORMAL`, `TCI_CAMERASPACEREFLECTIONVECTOR`, and perspective-divided `D3DTTFF_PROJECTED`.
3. **FFP Lighting & Combiner Completeness**: Blinn-Phong specular (`D3DRS_SPECULARENABLE`, `D3DRS_LOCALVIEWER`, `materialPower`, `COLOR1`), lighting when `!D3DFVF_NORMAL`, full `COLORARG0`/`ALPHAARG0`/`TEMP` combiners, and `D3DTOP_DOTPRODUCT3`.
4. **Rasterizer & Blend Parity**: `D3DRS_ZENABLE == FALSE` gating depth writes, direct `D3DRS_ZBIAS`, `D3DRS_FILLMODE` (where API permits), `D3DRS_BLENDOP` (`REVSUBTRACT`), and user clip planes.
5. **Sampler & Format Completeness**: Fix `maxMipLevel` bugs (`D3D11`, `OpenGL`, `Metal`), add `D3DTSS_MIPMAPLODBIAS`, `D3DTADDRESS_BORDER`/`BORDERCOLOR`, `D3DFMT_V8U8` safe pitch, and non-4x4 BC handling.
6. **Hardware Capabilities Alignment (`D3DCAPS8`)**: Advertise `HWTRANSFORMANDLIGHT`, `FOGRANGE`, `MINFANISOTROPIC|MAGFANISOTROPIC`, `DOTPRODUCT3`, `ZBIAS`, `NEVER|NOTEQUAL`, and `VertexShaderVersion = vs_1_1`.
7. **Render Target, Depth & MSAA 4x Parity**: Support MSAA 4x + resolve, accurate `GetDesc().MultiSampleType`, `SetRenderTarget` viewport reset, RT-to-RT `CopyRects` (`StretchRect` / heat-haze smudges), and proper offscreen/default depth sharing.
8. **GPU Readback (`CopyRects` / `GetFrontBuffer`)**: Produce accurate PNG/JPG screenshots instead of black frames.
9. **WSI, Display, VSync, HiDPI & Gamma**: Real VSync/tearing control matching `FullScreen_PresentationInterval`, working `SetGammaRamp`, HiDPI Retina support where declared, minimize/occlusion gating (`canSubmitFrame`), and full `TestCooperativeLevel` / `DEVICE_LOST` recovery.
10. **Zero Memory-Safety Bugs or Silent Draw Drops**: Eliminate all CPU/GPU UAFs, stack over-reads, GPU upload races, deadlocks, and fixed-size uniform/allocation exhaustion.
