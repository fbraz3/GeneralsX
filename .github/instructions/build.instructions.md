---
applyTo: 'cmake/**,CMakeLists.txt,CMakePresets.json'
---

## Build Presets

### Cross-Platform Active Targets
- **`win64`** — MSVC x64 (`RelWithDebInfo`), SDL3 + MiniAudio + FFmpeg + NGMP + native `D3D11` (primary) & embedded `d3d8to9` (fallback) — **PRIMARY WINDOWS**
- **`win64-debug`** — MSVC x64 (`Debug`) variant
- **`linux64-deploy`** — GCC/Clang x86_64, RelWithDebInfo — **PRIMARY LINUX**
- **`macos-vulkan`** — macOS ARM64, RelWithDebInfo — **PRIMARY MACOS**
- **`webgpu`** — Emscripten 32-bit WebAssembly + WebGPU (`z_generals` / `GeneralsXZH`, uses `Core/GeneralsX/Drivers/Graphics/WebGPU/` + `web/` frontend)
- **`webgl2`** — Emscripten 32-bit WebAssembly + WebGL2 / OpenGL ES 3.0 (`z_generals` / `GeneralsXZH`, fallback browser backend via `Core/GeneralsX/Drivers/Graphics/WebGL/`)
- **`mingw-w64-i686`** — exploratory MinGW-w64 cross-compile for Windows

### Legacy / Superseded
- **`vc6`** — Visual Studio 6 (C++98), 32-bit, DirectX 8 + Miles (replaced by `win64`)
- **`win32`** — MSVC 2022 32-bit, experimental upstream path (superseded by `win64`)

## Build Workflow

```bash
# Windows x64 (PowerShell + VS 2022 Build Tools + vcpkg)
./scripts/build/windows/build-windows-zh.ps1
./scripts/build/windows/build-windows-generals.ps1

# Linux (Docker)
./scripts/build/linux/docker-configure-linux.sh linux64-deploy
./scripts/build/linux/docker-build-linux-zh.sh linux64-deploy

# Linux (native)
cmake --preset linux64-deploy
cmake --build build/linux64-deploy --target z_generals

# macOS
cmake --preset macos-vulkan
cmake --build build/macos-vulkan --target z_generals

# WebAssembly + WebGPU / WebGL2 (Emscripten)
cmake --preset webgpu
cmake --build build/webgpu --target z_generals

cmake --preset webgl2
cmake --build build/webgl2 --target z_generals

# Dockerized WASM build (recommended on macOS/Linux hosts without local emsdk/vcpkg setup)
./scripts/build/wasm/docker-build-wasm.sh webgl2
./scripts/build/wasm/docker-build-wasm.sh webgpu

# Windows cross-build (exploratory)
cmake --preset mingw-w64-i686
cmake --build build/mingw-w64-i686 --target z_generals
```

## Graphics Driver Options & D3D8 Header Separation

- `cmake/graphics-options.cmake`: Declares and normalizes per-driver CMake options:
  - `SAGE_GFX_DXVK` — DXVK (Direct3D 8 → Vulkan) runtime on Linux and macOS (default `ON` on Linux, `${SAGE_USE_MOLTENVK}` on macOS, `OFF` on Windows/Emscripten).
  - `SAGE_GFX_D3D11` — Native Windows Direct3D 11 `IGfxBackend` (`Core/GeneralsX/Drivers/Graphics/D3D11/`, default `ON` on Windows SDL3 builds).
  - `SAGE_GFX_D3D8TO9` — Embedded `d3d8to9` (Direct3D 8 → Direct3D 9) fallback on Windows x64 (default `ON` on MSVC x64).
  - `SAGE_GFX_D3D8_NATIVE` — Native Windows Direct3D 8 (`D3D8.DLL`) (default `ON` on 32-bit Windows only; `OFF` by default on Win64).
  - `SAGE_GFX_METAL` — Native macOS Metal `IGfxBackend` (`Core/GeneralsX/Drivers/Graphics/Metal/`, default `ON` on Apple SDL3 builds).
  - `SAGE_GFX_VULKAN` — Native Vulkan 1.1+ `IGfxBackend` with dynamic `SDL_Vulkan_GetVkGetInstanceProcAddr` loader (`Core/GeneralsX/Drivers/Graphics/Vulkan/`, default `ON` on Linux SDL3 builds when Vulkan headers are found; opt-in on Windows/macOS).
  - `SAGE_GFX_OPENGL` — OpenGL 3.3 Core `IGfxBackend` (`Core/GeneralsX/Drivers/Graphics/OpenGL/`, default `ON` on Linux SDL3 builds; opt-in on Windows/macOS).
  - `SAGE_GFX_WEBGPU` — Emscripten WebGPU backend (synchronized with `SAGE_USE_WEBGPU`).
  - `SAGE_GFX_WEBGL2` — Emscripten WebGL2 / OpenGL ES 3.0 backend (`Core/GeneralsX/Drivers/Graphics/WebGL/`, synchronized with `SAGE_USE_WEBGL2`).
- `cmake/emscripten.cmake`, `cmake/webgpu.cmake`, `cmake/webgl.cmake`: Shared Emscripten linker flags (`-sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2`, `-sUSE_WEBGPU`, etc.) and vcpkg host-tool wiring for WASM presets.
- `cmake/d3d8-headers.cmake`: Provides the header-only `d3d8_headers` `INTERFACE` target (`d3d8.h`, `d3d8types.h`, `d3d8caps.h`, and Unix `windows_base.h`) without requiring Meson, Vulkan SDK, or DXVK compilation.
- `cmake/dxvk.cmake`: Conditionally builds/fetches the DXVK runtime libraries only when `SAGE_GFX_DXVK=ON`. (`cmake/dx8.cmake` remains as a thin compatibility wrapper.)

## DXVK Source of Truth (macOS)

- DXVK fixes must live in `generalsx-dxvk` and be pushed to the fork branch `generalsx-macos-v2.6`.
- macOS build tracks that branch via CMake FetchContent (`UPDATE_DISCONNECTED FALSE`).
- Local mode: `-DSAGE_DXVK_USE_LOCAL_FORK=ON` (disables update/fetch).

**Rules**:
1. Never patch DXVK files inside `build/_deps/...`.
2. Do not rely on transient patch scripts.
3. Keep Linux/macOS aligned on DXVK 2.6 branch unless explicitly changed.
4. Validate fix locally → commit/push to fork → CMake consumes from tracked branch.

## Testing Strategy

1. Per-platform smoke tests: launch game, reach main menu, load skirmish map.
2. Replay compatibility: VC6 optimized builds with `RTS_BUILD_OPTION_DEBUG=OFF`.
3. Cross-platform validation: same replays valid across platforms.
