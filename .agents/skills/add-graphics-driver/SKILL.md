---
name: add-graphics-driver
description: Step-by-step workflow for adding a new modular graphics driver backend under Core/GeneralsX/Drivers/Graphics/ using IGfxBackend + D3D8Frontend (or direct IDirect3D8 wrapper), registering its GraphicsDriverDescriptor, wiring CMake options, and verifying with graphics_driver_test and game builds.
---

# Add a New Graphics Driver Workflow

Guide for scaffolding, wiring, and verifying a new modular graphics backend under `Core/GeneralsX/Drivers/Graphics/`.

Always load `.github/instructions/graphics-drivers.instructions.md` for the authoritative isolation rules and backend invariants.

---

## 1. Choose the Right Integration Pattern

| Pattern | When to Use | Examples |
|---|---|---|
| **`IGfxBackend` + `core_gfx_d3d8_frontend`** (preferred for native GPU APIs) | New GPU API (e.g., Metal, Vulkan, OpenGL, WebGPU, WebGL2, console API) | `Metal`, `Vulkan`, `OpenGL`, `WebGPU`, `WebGL`, `D3D11` |
| **Direct `IDirect3D8` wrapper** | Existing library/layer that already exposes `IDirect3D8` | `DXVK`, `D3D8To9`, `D3D8Native`, `Null` |

Using `IGfxBackend` + `GeneralsX::Graphics::Common::createD3D8Frontend(...)` avoids duplicating `IDirect3D8` COM boilerplate, FVF vertex transformation, DXT decompression, and `vs_1_1` / `ps_1_1` parsing.

---

## 2. Directory Layout

Create the new backend directory following the existing convention:

```text
Core/GeneralsX/Drivers/Graphics/<NewDriver>/
├── CMakeLists.txt
├── Include/
│   ├── <NewDriver>Backend.h          # if using IGfxBackend
│   └── <NewDriver>GraphicsDriver.h   # declares getDriverDescriptor()
└── Source/
    ├── <NewDriver>Backend.cpp        # if using IGfxBackend
    └── <NewDriver>GraphicsDriver.cpp # implements GraphicsDriverDescriptor
```

Keep `Core/GeneralsX/Drivers/Graphics/` completely free of `Generals`/`GeneralsMD` headers so `core_graphics_driver` compiles once as a shared `STATIC` library.

---

## 3. Step-by-Step Checklist

### Step 1: Add CMake Option & Feature Metadata
1. In `cmake/graphics-options.cmake`, define `SAGE_GFX_<NEWDRIVER>` with an appropriate platform default (`ON`/`OFF`).
2. In `cmake/config-build.cmake`, expose the `SAGE_GFX_<NEWDRIVER>` compile definition (confined to `Core/GeneralsX/Drivers/Graphics/` and `cmake/`) and register its `add_feature_info(...)` entry.

### Step 2: Implement Backend & Descriptor
1. Wrap **all** classes, helpers, and constants in `namespace GeneralsX::Graphics::<NewDriver>`.
2. If implementing a native GPU backend, subclass `GeneralsX::Graphics::RHI::IGfxBackend` (`Core/GeneralsX/Drivers/Graphics/Include/GraphicsDriver/IGfxBackend.h`) and create the COM object inside `createDirect3D8` via `GeneralsX::Graphics::Common::createD3D8Frontend(...)`.
3. Export `const GraphicsDriverDescriptor &getDriverDescriptor()` in `<NewDriver>GraphicsDriver.h/.cpp`:
   - Declare `supportedPlatforms` using `GraphicsPlatform` bitmask with a compile-time `static_assert(hasGraphicsPlatform(...))`.
   - Set `defaultPriority` appropriately relative to existing backends on that platform.
   - Provide a non-destructive `isAvailableAtRuntime()` probe (never lock a canvas/context prematurely).
   - Multi-frame backends (like Metal/Vulkan) must allocate `GfxBufferUsage::Discard` uploads from frame-fenced pools.

### Step 3: Wire CMake Targets
1. In `Core/GeneralsX/Drivers/Graphics/<NewDriver>/CMakeLists.txt`:
   - Add sources to `core_graphics_driver` (`target_sources(core_graphics_driver PRIVATE ...)`).
   - Add include directories privately (`target_include_directories(core_graphics_driver PRIVATE ...)`).
   - Link third-party libraries privately to `core_graphics_driver` (never leak backend headers through `corei_graphics_driver_public`).
2. In `Core/GeneralsX/Drivers/Graphics/CMakeLists.txt`:
   ```cmake
   if(SAGE_GFX_<NEWDRIVER>)
       add_subdirectory(<NewDriver>)
   endif()
   ```
   Remember that `Core/CMakeLists.txt` adds `GeneralsX/Drivers/Graphics` **before** `Libraries` so `corei_ww3d2` can link `corei_graphics_driver_public`.

### Step 4: Register in `GraphicsDriverFactory.cpp`
In `Core/GeneralsX/Drivers/Graphics/Source/GraphicsDriverFactory.cpp`:
1. Guard the `#include "<NewDriver>GraphicsDriver.h"` with `#ifdef SAGE_GFX_<NEWDRIVER>`.
2. Register `&<NewDriver>::getDriverDescriptor()` inside `getRegisteredGraphicsDrivers()` under `#ifdef SAGE_GFX_<NEWDRIVER>`.

### Step 5: Add Unit Tests
1. Add `Tests/Google/Core/GeneralsX/Drivers/<NewDriver>DriverTest.cpp` (mirroring `Core/GeneralsX/Drivers/`).
2. Wire it in both `Tests/Google/CMakeLists.txt` (`graphics_driver_test`) and `Tests/Google/Core/CMakeLists.txt` (`corei_googletest`), guarding `<NewDriver>/Include` with `if(SAGE_GFX_<NEWDRIVER>)`.

### Step 6: Verify
1. Confirm **no** `#ifdef SAGE_GFX_<NEWDRIVER>` or backend headers leak into `WW3D2`, `GameEngine`, or `GameClient`.
2. Build and run `graphics_driver_test` when tests are enabled.
3. Build both `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`).
4. Smoke-test runtime selection via `-graphicsDriver <id>` and `GENERALSX_GRAPHICS_DRIVER=<id>`.
5. Update `docs/WORKLOG/YYYY-MM-DIARY.md` before committing.

---

## 4. Reference Implementations

- Minimal descriptor & stub: `Core/GeneralsX/Drivers/Graphics/Null/`
- Native `IGfxBackend` examples: `Metal/`, `Vulkan/`, `OpenGL/`, `D3D11/`, `WebGPU/`, `WebGL/`
- Direct `IDirect3D8` wrapper examples: `DXVK/`, `D3D8To9/`
