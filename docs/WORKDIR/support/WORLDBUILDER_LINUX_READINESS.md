# WorldBuilder (`WorldBuilderX` / `MapEditor`) Linux Status

Status of the Qt 6 WorldBuilder (`WorldBuilderX` + `libMapEditorEngine.so`) on Linux (`linux64-deploy`).

## Validated & Working on Linux

- **Docker Builder & Qt 6 Dependencies** (`resources/dockerbuild/Dockerfile.linux`, `scripts/build/linux/docker-build-linux-worldbuilder.sh`):
  - `generalsx/linux-builder:latest` provides `qt6-base-dev` (`6.10.2`) and `qt6-svg-dev` (`6.10.2`, providing `Qt6::Svg` / virtual `libqt6svg6-dev`).
  - `./scripts/build/linux/docker-build-linux-worldbuilder.sh linux64-deploy` configures `-DRTS_BUILD_MAPEDITOR=ON`, builds `MapEditorTests`, `MapEditorEngine`, `MapEditor` (`WorldBuilderX`), and `MapTool`, and runs `MapEditorTests` (`722 checks, 0 failures`).
- **Wayland / XWayland & X11 Window Embedding** (`Core/Tools/MapEditor/App/main.cpp`, `Core/Tools/MapEditor/Engine/EngineView.cpp`):
  - `main.cpp` defaults `QT_QPA_PLATFORM=xcb` and `SDL_VIDEODRIVER=x11` on Linux sessions when `DISPLAY` is available and the user has not explicitly passed `-platform` or overridden `QT_QPA_PLATFORM`/`SDL_VIDEODRIVER`, ensuring `Viewport3D::winId()` yields a valid X11 window ID even under Wayland sessions.
  - `meViewAttach()` pre-initializes the active modular graphics driver (`GeneralsX::Graphics::preInitGraphicsDriver()`), disables SDL3 external window input grabbing (`SDL_HINT_VIDEO_X11_EXTERNAL_WINDOW_INPUT=0`) so mouse/keyboard/wheel events stay routed to Qt, passes the driver's `SDL_WINDOW_VULKAN`/`SDL_WINDOW_OPENGL` window creation properties, and registers `s_sdlWindow` via `GeneralsX::Graphics::setSDLWindow()`.
- **External `SDL_Window` Resize Handling** (`Core/Drivers/Graphics/Vulkan/Source/VulkanBackend.cpp`, `Core/Drivers/Graphics/OpenGL/Source/OpenGLBackend.cpp`):
  - Because Qt owns the X11 event loop for `Viewport3D` (`SDL_WINDOW_EXTERNAL`), both `VulkanBackend` and `OpenGLBackend` use `swapchainDesc`/`m_swapchain` dimensions instead of stale `SDL_GetWindowSizeInPixels()` values on external windows.
- **3D Backbuffer Capture (`meViewCapture`)** (`Core/Tools/MapEditor/Engine/EngineView.cpp`):
  - Captures the rendered DX8 backbuffer via `GetBackBuffer()` + `CreateImageSurface()` + `CopyRects()` to 24-bit BMP right after `WW3D::End_Render(false)` and before `Present()`.
- **ELF Shared Library Linking & `$ORIGIN` RPATH** (`Core/Tools/MapEditor/CMakeLists.txt`):
  - `MapEditor` (`WorldBuilderX`) sets `AUTOMOC_PATH_PREFIX ON` (preventing symlinked `build/` path failures in `moc_*.cpp`) and `$ORIGIN` `BUILD_RPATH`/`INSTALL_RPATH`.
  - `MapEditorEngine` (`libMapEditorEngine.so`) uses `-Wl,-Bsymbolic -Wl,--exclude-libs,ALL` on Linux to link static vcpkg libraries (`libavcodec.a`, etc.) cleanly into the shared object without symbol collisions against system Qt 6 libraries, plus `$ORIGIN` relative `BUILD_RPATH` for `libgamespy.so`, `libSDL3.so.0`, and `libSDL3_image.so.0`. Also links against the shared `stb` CMake target (`cmake/stb.cmake`) for both vcpkg and Flatpak (`FetchContent`) builds.
- **Linux Flatpak & CI/Release Packaging** (`flatpak/com.fbraz3.WorldBuilderX.yml`, `scripts/build/linux/build-linux-flatpak.sh`, `.github/workflows/build-linux-flatpak.yml`, `.github/workflows/ci.yml`, `.github/workflows/release.yml`):
  - `com.fbraz3.WorldBuilderX` builds inside `org.kde.Sdk//6.10` (`org.kde.Platform//6.10` runtime with Qt 6.10), bundles `WorldBuilderX`, `libMapEditorEngine.so`, `MapTool`, `Shaders/`, and `worldbuilderx-wrapper.sh`, runs `MapEditorTests` (`722 checks, 0 failures`) during packaging, and passes 3D `--selftest` inside the Flatpak sandbox (`engine started in 484 ms`, Vulkan 3D + Qt 6 UI verified).
  - `.github/workflows/build-linux-flatpak.yml` builds and uploads `linux-x86_64-WorldBuilderX.flatpak` alongside `GeneralsX` and `GeneralsXZH`, and `.github/workflows/release.yml` attaches it as `Linux-WorldBuilderX.flatpak`.

## Build & Run Commands (Linux)

```bash
# 1. Build WorldBuilderX + libMapEditorEngine.so + MapTool + MapEditorTests via Docker
./scripts/build/linux/docker-build-linux-worldbuilder.sh linux64-deploy

# 2. Launch WorldBuilderX GUI (Wayland sessions auto-select xcb/x11 when DISPLAY is set)
./build/linux64-deploy/Core/WorldBuilderX

# 3. Run 3D selftest with Vulkan (default), OpenGL, or DXVK
./build/linux64-deploy/Core/WorldBuilderX --selftest /tmp/wb-selftest-vulkan "/path/to/map.map" --data ~/GeneralsX/GeneralsZH
GENERALSX_GRAPHICS_DRIVER=opengl ./build/linux64-deploy/Core/WorldBuilderX --selftest /tmp/wb-selftest-opengl --data ~/GeneralsX/GeneralsZH
LD_LIBRARY_PATH="$PWD/build/linux64-deploy/_deps/dxvk-src/lib" GENERALSX_GRAPHICS_DRIVER=dxvk ./build/linux64-deploy/Core/WorldBuilderX --selftest /tmp/wb-selftest-dxvk --data ~/GeneralsX/GeneralsZH

# 4. Build, install, and run Linux Flatpak (requires org.kde.Sdk//6.10 & org.kde.Platform//6.10)
./scripts/build/linux/build-linux-flatpak.sh linux64-deploy WorldBuilderX
flatpak --user install -y --reinstall build/linux-x86_64-WorldBuilderX.flatpak
flatpak run com.fbraz3.WorldBuilderX
```
