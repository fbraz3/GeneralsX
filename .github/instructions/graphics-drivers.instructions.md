---
applyTo: 'Core/Drivers/Graphics/**,Core/Libraries/Source/WWVegas/WW3D2/dx8wrapper.cpp,Core/GameEngineDevice/Source/W3DDevice/GameClient/W3DDisplay.cpp,GeneralsMD/Code/Main/SDL3Main.cpp,Generals/Code/Main/SDL3Main.cpp,GeneralsMD/Code/Main/WinMain.cpp,Generals/Code/Main/WinMain.cpp'
---

# Modular Graphics Driver Architecture (`Core/Drivers/Graphics/`)

All cross-platform graphics backends in GeneralsX live under `Core/Drivers/Graphics/` behind the backend-agnostic contract in `Core/Drivers/Graphics/Include/GraphicsDriver/GraphicsDriver.h`. Game logic, `WW3D2`, `W3DDisplay`, and entry points (`SDL3Main.cpp`, `WinMain.cpp`) must never `#include` backend-specific headers (`gx_d3d8to9.h`, `WebGPUD3D8.h`, `<SDL3/SDL_vulkan.h>`, `<dlfcn.h>`) or branch on `#ifdef SAGE_GFX_*` / `#ifdef SAGE_USE_WEBGPU`.

## Directory Layout

```text
Core/Drivers/Graphics/
├── CMakeLists.txt                   # Builds core_graphics_driver (STATIC) & corei_graphics_driver_public (INTERFACE)
├── Include/GraphicsDriver/
│   └── GraphicsDriver.h             # Public factory, pre-init lifecycle, caps, window flags, and UI discovery API
├── Source/
│   └── GraphicsDriverFactory.cpp    # Static GraphicsDriverDescriptor registry & fallback dispatch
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
├── D3D8Native/
│   ├── CMakeLists.txt
│   ├── Include/D3D8NativeGraphicsDriver.h
│   └── Source/D3D8NativeGraphicsDriver.cpp
└── WebGPU/
    ├── CMakeLists.txt               # Defines webgpu_context + webgpu_context_probe and links webgpu_context privately
    ├── Include/
    │   ├── WebGPUGraphicsDriver.h
    │   └── WebGPUDevice/            # WebGPUContext.h, WebGPUD3D8.h
    └── Source/                      # WebGPUGraphicsDriver.cpp, WebGPUD3D8.cpp, WebGPUContext.cpp, WebGPUBrowserBridge.cpp, WebGPUContextProbe.cpp
```

## Public Contract (`GeneralsX::Graphics`)

- **`GraphicsDriverDescriptor`** (`Core/Drivers/Graphics/Include/GraphicsDriver/GraphicsDriver.h`):
  - Declares `id`, optional `alias`, `displayName`, `supportedPlatforms` (`GraphicsPlatform` bitmask verified with `static_assert`), `defaultPriority` (`Null = 0`), `selectableInUI` (`false` for `Null`), `GraphicsDriverCaps` (`supportsNativeMSAA`, `preferImmediatePresent`, `needsHighPixelDensity`, `allowsWindowResize`, `supportsWindowPositioning`, `supportsSplashScreen`, `needsVulkanLoader`), `getSDLWindowFlags()`, optional `isAvailableAtRuntime()`, optional idempotent `preInit()`, `createDirect3D8(uint32_t sdkVersion)`, optional `shutdown()`, and optional `canSubmitFrame()`.
- **Lifecycle order**:
  1. `CommandLine::parseCommandLineForStartup()` records `-graphicsDriver <id>` via `setCommandLineGraphicsDriver()`.
  2. When `TheGlobalData->getPath_UserData()` is populated, callers push `OptionPreferences::getGraphicsDriver()` via `setConfiguredGraphicsDriver()`.
  3. Entry points (`SDL3Main.cpp` / `WinMain.cpp`) call `preInitGraphicsDriver()` before `SDL_CreateWindow()`, then query `getActiveGraphicsWindowFlags()` and `getActiveGraphicsDriverCaps()`.
  4. `W3DDisplay::init()` syncs `OptionPreferences::getGraphicsDriver()` right before `WW3D::Init()` (required for `Generals`, whose `m_userDataDir` is populated during `GlobalData::parseGameDataDefinition()`).
  5. `DX8Wrapper::Init()` calls `createDirect3D8(D3D_SDK_VERSION)` and `DX8Wrapper::Shutdown()` calls `shutdownActiveGraphicsDriver()` *after* `D3DInterface->Release()`.

## Driver Selection Precedence

`GraphicsDriverFactory.cpp` resolves the driver using the first non-empty source:
1. Explicit `preferredDriver` argument.
2. CLI flag `-graphicsDriver <id>` (`setCommandLineGraphicsDriver()`).
3. `GENERALSX_GRAPHICS_DRIVER` environment variable.
4. `OptionPreferences::getGraphicsDriver()` (`GraphicsDriver` key in `Options.ini`, pushed via `setConfiguredGraphicsDriver()`).
5. Highest-priority usable compiled driver (`DXVK`/`D3D8To9`/`WebGPU` `100` -> `D3D8Native` `50` -> `Null` `0`).

Setting the winning source to `"auto"` (or requesting an unavailable driver) selects the highest-priority usable driver. In `"auto"` mode, if `preInit()` or `createDirect3D8()` fails, `GraphicsDriverFactory.cpp` automatically cascades through remaining non-headless drivers in priority order.

## Mandatory Isolation & Safety Rules

- **No backend leaks**: Keep `#ifdef SAGE_GFX_*` confined to `Core/Drivers/Graphics/` and `cmake/`.
- **Namespace isolation**: Wrap each driver's internal helpers and descriptor inside `GeneralsX::Graphics::<Driver>` so multiple backends can be compiled into the same binary without ODR/symbol collisions.
- **No `Generals`/`GeneralsMD` headers in `Core/Drivers/Graphics/`**: Keeping `core_graphics_driver` free of game-specific headers allows it to compile once as a `STATIC` library shared by `Generals`, `GeneralsMD`, tools, and tests.
- **Never `dlopen`/`dlclose` DXVK in `isAvailableAtRuntime()`**: Probing DXVK via `dlopen`/`dlclose` before `preInit()` can trigger Vulkan/LLVM static-init hazards. Keep `isAvailableAtRuntime = nullptr` on `DXVK`.
- **Unload after `Release()`**: `DX8Wrapper::Shutdown()` must release `D3DInterface` before calling `shutdownActiveGraphicsDriver()`.
- **Determinism**: Rendering backends must never mutate `GameLogic` state or leak hardware FPU/MXCSR flags (`ScopedFPUGuard` protects `GameLogic::update()`).

## Checklist: Adding a New Graphics Driver

1. Create `Core/Drivers/Graphics/<NewDriver>/{CMakeLists.txt,Include/,Source/}`.
2. Add a `SAGE_GFX_<NEWDRIVER>` option in `cmake/graphics-options.cmake` and expose its compile definition + feature info in `cmake/config-build.cmake`.
3. Wrap all driver classes and helpers in `namespace GeneralsX::Graphics::<NewDriver>` and export `const GraphicsDriverDescriptor &getDriverDescriptor()` with a `static_assert(hasGraphicsPlatform(...))`.
4. Wire `<NewDriver>/CMakeLists.txt` in `Core/Drivers/Graphics/CMakeLists.txt` (`if(SAGE_GFX_<NEWDRIVER>) add_subdirectory(<NewDriver>) endif()`) linking third-party libs privately to `core_graphics_driver`.
5. Register `&<NewDriver>::getDriverDescriptor()` inside `getRegisteredGraphicsDrivers()` in `Core/Drivers/Graphics/Source/GraphicsDriverFactory.cpp`.
6. Verify both `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`), plus `z_googletest` / `g_googletest`, build and pass cleanly.
