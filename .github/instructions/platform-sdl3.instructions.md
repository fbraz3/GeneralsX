---
applyTo: 'Core/GeneralsX/Platform/**,Core/GameEngineDevice/Source/W3DDevice/GameClient/W3DDisplay.cpp,Generals/Code/Main/SDL3Main.cpp,GeneralsMD/Code/Main/SDL3Main.cpp,Generals/Code/Main/WinMain.cpp,GeneralsMD/Code/Main/WinMain.cpp,Generals/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DGameClient.h,GeneralsMD/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DGameClient.h'
---

# SDL3 Platform Isolation Rules

GeneralsX isolates SDL3 windowing, input, splash screen, and OS utilities inside `Core/GeneralsX/Platform/` to simplify maintenance and minimize upstream merge conflicts with TheSuperHackers.

## Directory Layout

- `Core/GeneralsX/Platform/Include/Platform/` — Public facade headers (zero `<SDL3/SDL.h>` includes):
  - `PlatformOS.h`: `openBrowserURL()`, `canOpenBrowser()`, `getLogicalCPUCores()`, `getSystemRAMMB()`.
  - `PlatformWindow.h`: `WindowInitConfig`, `initializeWindow()`, `shutdownWindow()`, `showSplashScreen()`, `dismissSplashScreen()`, `showWindowAndDismissSplash()`, `getNativeDisplaySize()`, `getWindowSizeInPixels()`, `applyWindowMode()`.
  - `PlatformInput.h`: `createGameEngine()`, `createKeyboard()`, `createMouse()`.
- `Core/GeneralsX/Platform/SDL3/` — Private SDL3 implementation:
  - `Include/SDL3Platform/`: `SDL3GameEngine.h`, `SDL3Keyboard.h`, `SDL3Mouse.h`, `SDL3SplashScreen.h`.
  - `Source/`: `PlatformOS.cpp`, `SDL3Window.cpp`, `SDL3OSDisplay.cpp`, `SDL3GameEngine.cpp`, `SDL3EmscriptenBridge.cpp`, `SDL3Keyboard.cpp`, `SDL3Mouse.cpp`, `SDL3PlatformFactory.cpp`.

## Golden Rules

1. **No SDL3 header leaks in public facades**: Headers under `Core/GeneralsX/Platform/Include/Platform/` must never include `<SDL3/SDL.h>`.
2. **No SDL3 includes in game/engine code**: Files under `Core/GameEngine/`, `Core/GameEngineDevice/`, `Core/Libraries/Source/Platform/`, `Generals/`, and `GeneralsMD/` must never include `<SDL3/SDL.h>`.
   - Graphics drivers under `Core/GeneralsX/Drivers/Graphics/`, `Core/GeneralsX/CompatLib/Source/wnd_compat.cpp`, and `Core/Tools/MapEditor/Engine/EngineView.cpp` are GeneralsX-owned and may use SDL3 directly.
3. **Single canonical `TheSDL3Window`**: Defined solely in `Core/GeneralsX/Platform/SDL3/Source/SDL3Window.cpp`. Do not redefine it in `SDL3Main.cpp`, `WinMain.cpp`, or `EngineStart.cpp`.
4. **Keep `ApplicationHWnd` / `__argc` / `__argv` in entry points**: Do not move them into `SDL3Window.cpp`, or `MapEditorEngine` will hit duplicate symbol errors against `EngineStart.cpp`.
5. **Emscripten isolation**: Keep browser JS/WASM exports in `SDL3EmscriptenBridge.cpp` (compiled only when `EMSCRIPTEN`).
6. **CMake wiring**:
   - `core_gx_platform_os` links `SDL3::SDL3` as `PRIVATE` and is exposed through `corei_gx_platform_public` (linked by `corei_platform`, `corei_gameengine_public`, and `corei_gameenginedevice_public`).
   - `corei_gx_platform_private` supplies the unified SDL3 windowing/input sources and is linked by `corei_gameenginedevice_private`.
