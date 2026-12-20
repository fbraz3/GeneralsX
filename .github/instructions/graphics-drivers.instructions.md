---
applyTo: 'Core/GeneralsX/Drivers/Graphics/**,Core/Libraries/Source/WWVegas/WW3D2/dx8wrapper.cpp,Core/GameEngineDevice/Source/W3DDevice/GameClient/W3DDisplay.cpp,GeneralsMD/Code/Main/SDL3Main.cpp,Generals/Code/Main/SDL3Main.cpp,GeneralsMD/Code/Main/WinMain.cpp,Generals/Code/Main/WinMain.cpp'
---

# Modular Graphics Driver Architecture (`Core/GeneralsX/Drivers/Graphics/`)

All cross-platform graphics backends in GeneralsX live under `Core/GeneralsX/Drivers/Graphics/` behind the backend-agnostic contract in `Core/GeneralsX/Drivers/Graphics/Include/GraphicsDriver/GraphicsDriver.h`. Game logic, `WW3D2`, `W3DDisplay`, and entry points (`SDL3Main.cpp`, `WinMain.cpp`) must never `#include` backend-specific headers (`gx_d3d8to9.h`, `WebGPUD3D8.h`, `<SDL3/SDL_vulkan.h>`, `<dlfcn.h>`) or branch on `#ifdef SAGE_GFX_*` / `#ifdef SAGE_USE_WEBGPU`.

## Directory Layout

```text
Core/GeneralsX/Drivers/Graphics/
├── CMakeLists.txt                   # Builds core_graphics_driver (STATIC) & corei_graphics_driver_public (INTERFACE)
├── Include/GraphicsDriver/
│   ├── GpuSelection.h               # Hardware-free GPU ranking (Discrete > Integrated > Cpu) & feature formatting
│   ├── GraphicsDriver.h             # Public factory, probe/error diagnostics, pre-init lifecycle, and UI discovery API
│   └── IGfxBackend.h                # Backend-agnostic RHI contract (no D3D8 or GPU SDK headers)
├── Source/
│   ├── GpuSelection.cpp
│   └── GraphicsDriverFactory.cpp    # Static GraphicsDriverDescriptor registry & fallback dispatch
├── Common/
│   ├── CMakeLists.txt               # Builds core_gfx_d3d8_frontend (STATIC) shared by custom backends
│   ├── Include/GraphicsDriver/Common/
│   │   ├── D3D8FormatUtils.h        # D3DFORMAT pitch/row calculations, DXT1-5 decoder, RGBA8 conversion
│   │   ├── D3D8Frontend.h           # createD3D8Frontend(std::unique_ptr<RHI::IGfxBackend>)
│   │   ├── D3D8ShaderIR.h           # vs_1_1 & ps_1_1 bytecode parser + software VS evaluator
│   │   └── D3D8VertexLayout.h       # Decode D3DFVF_* masks into GfxVertexLayout descriptors
│   └── Source/                      # D3D8FormatUtils.cpp, D3D8Frontend.cpp, D3D8ShaderIR.cpp, D3D8VertexLayout.cpp
├── Null/
│   └── Include/
│       └── NullGraphicsDriver.h     # Headless / no-graphics fallback descriptor (GeneralsX::Graphics::Null)
├── DXVK/
│   ├── CMakeLists.txt               # Links ${CMAKE_DL_LIBS} privately to core_graphics_driver
│   ├── Include/DXVKGraphicsDriver.h
│   └── Source/DXVKGraphicsDriver.cpp# DXVK_WSI_DRIVER, DXVK_CONFIG, Linux Vulkan ICD filter, SDL_Vulkan_LoadLibrary, dlopen
├── D3D8To9/
│   ├── CMakeLists.txt               # Links gx_d3d8to9 privately to core_graphics_driver
│   ├── Include/D3D8To9GraphicsDriver.h
│   └── Source/D3D8To9GraphicsDriver.cpp
├── D3D11/
│   ├── CMakeLists.txt               # Links core_gfx_d3d8_frontend onto core_graphics_driver (NOMINMAX)
│   ├── Include/                     # D3D11GraphicsDriver.h, D3D11Backend.h, D3D11Shaders.h
│   └── Source/                      # D3D11GraphicsDriver.cpp, D3D11Backend.cpp, D3D11Shaders.cpp
├── D3D8Native/
│   ├── CMakeLists.txt
│   ├── Include/D3D8NativeGraphicsDriver.h
│   └── Source/D3D8NativeGraphicsDriver.cpp
├── OpenGL/
│   ├── CMakeLists.txt               # Links core_gfx_d3d8_frontend onto core_graphics_driver
│   ├── Include/                     # OpenGLGraphicsDriver.h, OpenGLBackend.h, GLFunctions.h, GLShaders.h
│   └── Source/                      # OpenGLGraphicsDriver.cpp, OpenGLBackend.cpp, GLFunctions.cpp, GLShaders.cpp
├── Metal/
│   ├── CMakeLists.txt               # Compiles MetalBackend.mm (-x objective-c++ -fobjc-arc) & links Metal/QuartzCore/Foundation
│   ├── Include/                     # MetalGraphicsDriver.h, MetalBackend.h, MetalShaders.h
│   └── Source/                      # MetalGraphicsDriver.cpp, MetalBackend.mm, MetalShaders.cpp
├── Vulkan/
│   ├── CMakeLists.txt               # Adds Vulkan headers + VK_NO_PROTOTYPES (dynamic SDL_Vulkan_GetVkGetInstanceProcAddr loader)
│   ├── Include/                     # VulkanGraphicsDriver.h, VulkanBackend.h, VulkanFunctions.h, VulkanShaders.h
│   ├── Shaders/                     # canonical.vert, ffp.vert, combiner.frag (compiled to SPIR-V)
│   └── Source/                      # VulkanGraphicsDriver.cpp, VulkanBackend.cpp, VulkanFunctions.cpp, VulkanShaders.cpp
├── WebGL/
│   ├── CMakeLists.txt               # Links core_gfx_d3d8_frontend + core_emscripten_bridge
│   ├── Include/
│   │   ├── WebGLBackend.h           # IGfxBackend implementation backed by WebGL2 / GLES 3.0
│   │   └── WebGLGraphicsDriver.h    # Priority 60 (Emscripten fallback behind WebGPU)
│   └── Source/                      # WebGLGraphicsDriver.cpp, WebGLBackend.cpp, WebGLShaders.cpp, WebGLResources.cpp
└── WebGPU/
    ├── CMakeLists.txt               # Defines webgpu_context + webgpu_context_probe and links core_gfx_d3d8_frontend + core_emscripten_bridge
    ├── Include/
    │   ├── WebGPUBackend.h          # IGfxBackend implementation backed by Chrome WebGPU
    │   ├── WebGPUGraphicsDriver.h
    │   └── WebGPUDevice/            # WebGPUContext.h, WebGPUD3D8.h
    └── Source/                      # WebGPUGraphicsDriver.cpp, WebGPUBackend.cpp, WebGPUD3D8.cpp, WebGPUContext.cpp, WebGPUContextProbe.cpp
```

## Public Contract (`GeneralsX::Graphics`)

- **`GraphicsDriverDescriptor`** (`Core/GeneralsX/Drivers/Graphics/Include/GraphicsDriver/GraphicsDriver.h`):
  - Declares `id`, optional `alias`, `displayName`, `requirement`, `supportedPlatforms` (`GraphicsPlatform` bitmask verified with `static_assert`), `defaultPriority` (`Null = 0`), `selectableInUI` (`false` for `Null`), `GraphicsDriverCaps` (`supportsNativeMSAA`, `preferImmediatePresent`, `needsHighPixelDensity`, `allowsWindowResize`, `supportsWindowPositioning`, `supportsSplashScreen`, `needsVulkanLoader`), `getSDLWindowFlags()`, optional `probe(reasonBuffer, size)`, optional idempotent `preInit()`, `createDirect3D8(uint32_t sdkVersion)`, optional `shutdown()`, optional `canSubmitFrame()`, and optional `getLastError()`.
  - `probeGraphicsDriver()` and `getLastGraphicsDriverError()` expose structured diagnostics when a backend cannot start; `GpuSelection.h` provides API-independent GPU ranking (`Discrete > Integrated > Virtual > Other > Cpu`).
- **Dual rendering paths in `D3D8Frontend` (`IGfxBackend.h`)**:
  - **Canonical path (`drawVertices`)**: Used by `Null` and as a fallback for `DrawPrimitiveUP`/`DrawIndexedPrimitiveUP`/edge cases.
  - **GPU Fixed-Function fast path (`supportsGpuFixedFunction = true`, `createBuffer`/`updateBuffer`/`drawGpuBuffers`)**: Used by all hardware backends (`D3D11`, `OpenGL 3.3`, `Metal`, `Vulkan`, `WebGPU`, `WebGL2`) to keep static/dynamic VB/IBs on the GPU and evaluate FFP transforms/lights, clip planes, fog, alpha test, and programmable `vs_1_1`/`ps_1_1` in GPU shaders using `GfxVertexLayout` + `GfxVertexUniforms`.
- **Lifecycle order**:
  1. `CommandLine::parseCommandLineForStartup()` records `-graphicsDriver <id>` via `setCommandLineGraphicsDriver()`.
  2. When `TheGlobalData->getPath_UserData()` is populated, callers push `OptionPreferences::getGraphicsDriver()` via `setConfiguredGraphicsDriver()`.
  3. Entry points (`SDL3Main.cpp` / `WinMain.cpp`) call `preInitGraphicsDriver()` before `SDL_CreateWindow()`, query `getActiveGraphicsWindowFlags()` and `getActiveGraphicsDriverCaps()`, and register/clear the live SDL window pointer via `setSDLWindow()` (`getSDLWindow()` is read by OpenGL/native drivers during device creation).
  4. `W3DDisplay::init()` syncs `OptionPreferences::getGraphicsDriver()` right before `WW3D::Init()` (required for `Generals`, whose `m_userDataDir` is populated during `GlobalData::parseGameDataDefinition()`).
  5. `DX8Wrapper::Init()` calls `createDirect3D8(D3D_SDK_VERSION)` and `DX8Wrapper::Shutdown()` calls `shutdownActiveGraphicsDriver()` *after* `D3DInterface->Release()`.

## Driver Selection Precedence

`GraphicsDriverFactory.cpp` resolves the driver using the first non-empty source:
1. Explicit `preferredDriver` argument.
2. CLI flag `-graphicsDriver <id>` (`setCommandLineGraphicsDriver()`).
3. `GENERALSX_GRAPHICS_DRIVER` environment variable.
4. `OptionPreferences::getGraphicsDriver()` (`GraphicsDriver` key in `Options.ini`, pushed via `setConfiguredGraphicsDriver()`).
5. Highest-priority usable compiled driver (`D3D11`/`Metal`/`Vulkan`/`WebGPU` `100` -> `D3D8To9`/`DXVK` `80` -> `WebGL2` `60` -> `D3D8Native` `50` -> `OpenGL` `40` -> `Null` `0`).

Default compiled matrix per OS (`cmake/graphics-options.cmake`, opt-in `-DSAGE_GFX_*=ON` overrides remain available):
- **Windows x64**: `D3D11` (`100`) > `D3D8To9` (`80`)
- **Linux**: `Vulkan` (`100`) > `DXVK` (`80`) > `OpenGL` (`40`)
- **macOS**: `Metal` (`100`) > `DXVK` (`80`)
- **Web/Emscripten**: `WebGPU` (`100`) > `WebGL2` (`60`) (compiled together or independently via `webgpu` / `webgl2` presets)

Setting the winning source to `"auto"` (or requesting an unavailable driver) selects the highest-priority usable driver. In `"auto"` mode, if `preInit()` or `createDirect3D8()` fails, `GraphicsDriverFactory.cpp` automatically cascades through remaining non-headless drivers in priority order.

## Mandatory Isolation & Safety Rules

- **No backend leaks**: Keep `#ifdef SAGE_GFX_*` confined to `Core/GeneralsX/Drivers/Graphics/` and `cmake/`.
- **Namespace isolation**: Wrap each driver's internal helpers and descriptor inside `GeneralsX::Graphics::<Driver>` so multiple backends can be compiled into the same binary without ODR/symbol collisions.
- **No `Generals`/`GeneralsMD` headers in `Core/GeneralsX/Drivers/Graphics/`**: Keeping `core_graphics_driver` free of game-specific headers allows it to compile once as a `STATIC` library shared by `Generals`, `GeneralsMD`, tools, and tests.
- **Never `dlopen`/`dlclose` DXVK in `isAvailableAtRuntime()`**: Probing DXVK via `dlopen`/`dlclose` before `preInit()` can trigger Vulkan/LLVM static-init hazards. Keep `isAvailableAtRuntime = nullptr` on `DXVK`.
- **Unload after `Release()`**: `DX8Wrapper::Shutdown()` must release `D3DInterface` before calling `shutdownActiveGraphicsDriver()`.
- **Determinism**: Rendering backends must never mutate `GameLogic` state or leak hardware FPU/MXCSR flags (`ScopedFPUGuard` protects `GameLogic::update()`).

## Backend Implementation Invariants & Pitfalls

- **CMake `TARGET_DIRECTORY core_graphics_driver`**: Any `set_source_files_properties(...)` inside driver subdirectories (`Metal/CMakeLists.txt`, `Vulkan/CMakeLists.txt`) for sources compiled into `core_graphics_driver` MUST specify `TARGET_DIRECTORY core_graphics_driver`; otherwise CMake scopes the properties to the subdirectory and silently drops flags such as `-x objective-c++ -fobjc-arc` or `VK_NO_PROTOTYPES`.
- **Vulkan SPIR-V Regeneration**: `Core/GeneralsX/Drivers/Graphics/Vulkan/Shaders/{canonical.vert,ffp.vert,combiner.frag}` are precompiled into embedded SPIR-V word arrays in `Core/GeneralsX/Drivers/Graphics/Vulkan/Source/VulkanShaders.cpp` (not compiled by CMake at build time). Whenever those GLSL files change, recompile with `glslc -O --target-env=vulkan1.1` and update `VulkanShaders.cpp`.
- **Vulkan Native Invariants**:
  - Never link `Vulkan::Vulkan` statically into `core_graphics_driver` — compile with `VK_NO_PROTOTYPES` and resolve entry points dynamically via `SDL_Vulkan_LoadLibrary` + `SDL_Vulkan_GetVkGetInstanceProcAddr`.
  - Keep `raster.frontFace = VK_FRONT_FACE_CLOCKWISE`: shaders negate `clipPos.y` to map D3D8 Y-up clip space into Vulkan's Y-down framebuffer space, so D3D8 clockwise front faces remain clockwise.
  - Declare the 4 fragment samplers in `VkDescriptorSetLayout` / `VkWriteDescriptorSet` as separate bindings `2..5` (`descriptorCount = 1` each) matching `combiner.frag` for MoltenVK/SPIRV-Cross compatibility.
- **S3TC/BC Capability Refresh & `Discard` Buffer Pooling**:
  - `D3D8Direct3D::CreateDevice` refreshes `m_adapterInfo = m_backend->queryAdapterInfo()` after device creation so hardware BC1–BC3 support is advertised instead of triggering CPU DXT decoding.
  - Fullscreen HiDPI fallback (`dx8wrapper.cpp`): When a backend's initial `CreateDevice` returns `D3DERR_NOTAVAILABLE` on a fullscreen mode (e.g., macOS Metal with `D3DFMT_UNKNOWN` backbuffer on Retina displays), `Create_Device` must remain free of backend-specific `#ifdef`s and retry with concrete `D3DFMT_A8R8G8B8` / `D3DFMT_X8R8G8B8` + `D3DFMT_D24S8` formats.
  - Multi-frame backends (Metal, Vulkan) must allocate dynamic `GfxBufferUsage::Discard` uploads from frame-fenced buffer pools rather than overwriting GPU memory still in flight.
  - **Emscripten / Browser `#canvas` lock-in**: Browser `<canvas>` elements lock to the first rendering context (`webgpu` vs `webgl2`). `WebGPUGraphicsDriver::isAvailableAtRuntime()` must probe `navigator.gpu` non-destructively **without** calling `canvas.getContext("webgpu")` so fallback to `WebGL2` stays intact. Both `WebGPU` and `WebGL` link the shared `core_emscripten_bridge` target (`Core/GeneralsX/Drivers/Graphics/CMakeLists.txt`).
  - **WebGL2 (`#version 300 es`)**: All FFP transforms, lighting, fog, alpha test, `clipPlanes` (`discard`), and `vs_1_1`/`ps_1_1` shaders run on GPU; `baseVertex` is emulated via byte-offset (`baseVertex * stride`) in `glVertexAttribPointer` / `glVertexAttribIPointer` (no `glDrawElementsBaseVertex` in WebGL2).
- **Optional Pixel Shaders (`W3DPostProcess` / `W3DShaderManager`)**: Any pass depending on optional `CreatePixelShader` handles must guard offscreen RT redirection and intermediate targets (e.g., `m_compositeSurface`) on compiled shader handles (`!= 0`), never solely on `Options.ini` flags.
- **Unit Test Verification**: Build and run the `graphics_driver_test` target (`Tests/Google/Core/GeneralsX/Drivers/`) whenever modifying `Core/GeneralsX/Drivers/Graphics/`.

## Checklist: Adding a New Graphics Driver

1. Create `Core/GeneralsX/Drivers/Graphics/<NewDriver>/{CMakeLists.txt,Include/,Source/}`.
2. For native GPU backends (OpenGL 3.3, Metal, Vulkan, WebGPU), implement `GeneralsX::Graphics::RHI::IGfxBackend` (`Core/GeneralsX/Drivers/Graphics/Include/GraphicsDriver/IGfxBackend.h`), link `core_gfx_d3d8_frontend` privately, and create the COM device in `createDirect3D8` via `GeneralsX::Graphics::Common::createD3D8Frontend(...)` instead of duplicating `IDirect3D8` COM boilerplate, FVF transformation, DXT decompression, or `vs_1_1`/`ps_1_1` parsing.
3. Add a `SAGE_GFX_<NEWDRIVER>` option in `cmake/graphics-options.cmake` and expose its compile definition + feature info in `cmake/config-build.cmake`.
4. Wrap all driver classes and helpers in `namespace GeneralsX::Graphics::<NewDriver>` and export `const GraphicsDriverDescriptor &getDriverDescriptor()` with a `static_assert(hasGraphicsPlatform(...))`.
5. Wire `<NewDriver>/CMakeLists.txt` in `Core/GeneralsX/Drivers/Graphics/CMakeLists.txt` (`if(SAGE_GFX_<NEWDRIVER>) add_subdirectory(<NewDriver>) endif()`) linking third-party libs privately to `core_graphics_driver`.
6. Register `&<NewDriver>::getDriverDescriptor()` inside `getRegisteredGraphicsDrivers()` in `Core/GeneralsX/Drivers/Graphics/Source/GraphicsDriverFactory.cpp`.
7. Verify `z_generals` (`GeneralsXZH`), `g_generals` (`GeneralsX`), and `graphics_driver_test` build and pass cleanly.
