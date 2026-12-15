# WorldBuilder (`MapEditor`) Linux Readiness Notes

Status snapshot of the Qt 6 WorldBuilder (`MapEditor` + `MapEditorEngine`) before building and testing on a Linux host.

## Already Linux-Ready

- **User map and game data discovery** (`Core/Tools/MapEditor/App/AppState.cpp`):
  - **User maps**: checks `$XDG_DATA_HOME/GeneralsX/{Generals,GeneralsZH}/Maps`, `~/.local/share/GeneralsX/{Generals,GeneralsZH}/Maps`, `~/GeneralsX/{Generals,GeneralsZH}/Maps`, and legacy Documents folders.
  - **3D game data**: honors `$CNC_GENERALS_PATH` and `$CNC_GENERALS_ZH_PATH` overrides, falling back to `~/GeneralsX/{Generals,GeneralsZH,GeneralsMD,data/...}`, `$XDG_DATA_HOME/GeneralsX/...`, `~/.local/share/GeneralsX/...`, and `/opt/GeneralsX/...`.
- **Dynamic engine library loading** (`Core/Tools/MapEditor/App/EngineClient.cpp`):
  - Resolves and loads `libMapEditorEngine.so` from the `MapEditor` executable directory (`build/<preset>/Core/`) via `QLibrary`.
- **Shared POSIX fixes already landed** (during macOS bring-up, shared directly with Linux):
  - `GAMEMEMORY_SYSTEM_NEW_OPERATORS` in `Core/GameEngine/Source/Common/System/GameMemory.cpp` and `Core/Tools/MapEditor/CMakeLists.txt`: routes global `operator new`/`delete` inside `MapEditorEngine` to system `calloc`/`free` so host/STL allocations do not collide with `TheDynamicMemoryAllocator`.
  - `std::setlocale(LC_NUMERIC, "C")` in `Core/Tools/MapEditor/App/main.cpp` and `Core/Tools/MapEditor/Engine/EngineStart.cpp`: prevents Qt's OS locale initialization (e.g., `pt_BR.UTF-8` decimal commas) from breaking INI float parsing (such as `Data\INI\Roads.ini`).
  - `WW3D::Set_Thumbnail_Enabled(false)` in `Core/Tools/MapEditor/Engine/EngineView.cpp` and synchronous texture loading fallback in `Core/Libraries/Source/WWVegas/WW3D2/textureloader.cpp`: prevents both the infinite hang in `Flush_Pending_Load_Tasks()` and permanent magenta `MissingTexture` fallbacks when `_TextureLoadThread` is inactive on `_UNIX`.
  - `TheFramePacer` initialization in `Core/Tools/MapEditor/Engine/EngineStart.cpp`: prevents null dereference in `WaterRenderObjClass::update()`.
  - Native system font resolution via `QFontDatabase::systemFont(QFontDatabase::GeneralFont)` in `Core/Tools/EditorCommon/Theme.cpp` on non-Windows hosts.

## Linux-Specific Items to Validate / Address

1. **Wayland vs X11 for the 3D Viewport** *(most critical)*:
   - `Core/Tools/MapEditor/Engine/EngineView.cpp` passes Qt's `Viewport3D::winId()` via `SDL_PROP_WINDOW_CREATE_X11_WINDOW_NUMBER` to `SDL_CreateWindowWithProperties`.
   - **Under X11 / XWayland** (`QT_QPA_PLATFORM=xcb` + `SDL_VIDEODRIVER=x11`): expected to work directly with `VulkanBackend`, `OpenGLBackend`, and `DXVK`, all of which consume the resulting `SDL_Window*`.
   - **Under pure Wayland**: Qt's `winId()` is not an X11 window ID, so `SDL_PROP_WINDOW_CREATE_X11_WINDOW_NUMBER` will fail. Either force XCB/X11 at startup or implement Wayland subsurface embedding (`SDL_PROP_WINDOW_CREATE_WAYLAND_WL_SURFACE_POINTER`).

2. **X11 Embedded `SDL_Window` Sizing and Input Forwarding**:
   - Verify that `SDL_GetWindowSizeInPixels(s_sdlWindow, ...)` in `VulkanBackend` / `OpenGLBackend` tracks `Viewport3D` resize events properly.
   - Verify that mouse and keyboard events continue reaching Qt's `Viewport3D` rather than being swallowed by the embedded SDL X11 child window.

3. **Qt 6 Build Dependencies & CMake / Docker Configuration**:
   - `RTS_BUILD_MAPEDITOR` defaults to `OFF` in root `CMakeLists.txt`; pass `-DRTS_BUILD_MAPEDITOR=ON` when configuring.
   - Native Linux hosts need `qt6-base-dev` and `libqt6svg6-dev` (or distro equivalents) for `Qt6::Widgets` and `Qt6::Svg`.
   - If building inside Docker, `resources/dockerbuild/Dockerfile.linux` does not currently include Qt 6 development packages and will need those packages added before rebuilding `generalsx/linux-builder:latest`.

4. **Case-Sensitive Filesystem (`ext4`)**:
   - Check `#include` casing in `Core/Tools/MapEditor/` and `Core/Tools/EditorCommon/` as well as shader lookup paths (`shaders\...`) on first Linux build; run `scripts/tooling/cpp/fixIncludesCase.sh` if any case mismatches surface.

## Quick-Start Test Steps on Linux

```bash
# 1. Install Qt 6 dev packages (Debian/Ubuntu)
sudo apt-get install -y qt6-base-dev libqt6svg6-dev

# 2. Configure and build MapEditor + MapEditorEngine
cmake --preset linux64-deploy -DRTS_BUILD_MAPEDITOR=ON
cmake --build build/linux64-deploy --target MapEditorEngine MapEditor -j$(nproc)

# 3. Launch (on Wayland sessions, isolate X11/Vulkan first)
QT_QPA_PLATFORM=xcb SDL_VIDEODRIVER=x11 ./build/linux64-deploy/Core/MapEditor
```
