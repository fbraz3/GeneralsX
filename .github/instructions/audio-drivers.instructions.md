---
applyTo: 'Core/Drivers/Audio/**,Core/GameEngine/Include/Common/GameAudio.h,Core/GameEngineDevice/Source/VideoDevice/FFmpeg/FFmpegVideoPlayer.cpp'
---

# Modular Audio Driver Architecture (`Core/Drivers/Audio/`)

All cross-platform audio backends in GeneralsX live under `Core/Drivers/Audio/` behind backend-agnostic interfaces (`AudioManager`, `IAudioStream`, and `AudioDriver`). Game logic, video playback, and platform entry points must never `#include` backend-specific headers (`miniaudio.h`, `<AL/al.h>`, `MiniAudioManager.h`, `OpenALAudioManager.h`) or branch on `#ifdef SAGE_USE_MINIAUDIO` / `#ifdef SAGE_USE_OPENAL`.

## Directory Layout

```text
Core/Drivers/Audio/
├── CMakeLists.txt                 # Exposes INTERFACE targets: corei_audio_driver_public & corei_audio_driver_private
├── Include/AudioDriver/
│   ├── AudioDriver.h              # Public factory, pre-init lifecycle, and driver enumeration API
│   └── IAudioStream.h             # Backend-agnostic PCM stream interface (AudioSampleFormat, IAudioStream)
├── Source/
│   └── AudioDriverFactory.cpp     # Single dispatch point instantiating the active driver
├── Null/
│   └── Include/
│       └── NullAudioManager.h     # Headless / -noaudio silent driver (GeneralsX::Audio::Null)
├── Miniaudio/
│   ├── CMakeLists.txt             # Links miniaudio_lib privately to corei_audio_driver_miniaudio_private
│   ├── Include/                   # MiniAudioManager, MiniAudioStream (: IAudioStream), MiniAudioMusicStream
│   └── Source/
└── OpenAL/
    ├── CMakeLists.txt             # Links OpenAL::OpenAL privately to corei_audio_driver_openal_private
    ├── Include/                   # OpenALAudioManager, OpenALAudioStream (: IAudioStream)
    └── Source/                    # + OpenALAudioCache + preInitOpenALDriver()
```

`Core/GameEngineDevice/{Include,Source}/MilesAudioDevice/` remains in place for VC6/Win32/WorldBuilder compatibility and upstream `TheSuperHackers` sync parity, and is wired into `AudioDriverFactory.cpp` only for the legacy Win32 non-MiniAudio/non-OpenAL fallback.

## Public Contracts

1. **`AudioManager`** (`Core/GameEngine/Include/Common/GameAudio.h`):
   - Primary engine audio contract (`TheAudio`).
   - Exposes `virtual GeneralsX::Audio::IAudioStream *getVideoAudioStream() { return nullptr; }` so video players never cast `void *getHandleForBink()` to concrete driver stream classes.
2. **`GeneralsX::Audio::IAudioStream`** (`Core/Drivers/Audio/Include/AudioDriver/IAudioStream.h`):
   - Pure virtual PCM stream interface (`bufferData`, `isPlaying`, `update`, `reset`, `play`, `pause`, `stop`, `setVolume`) using `AudioSampleFormat::{Unknown, U8, S16, F32}`.
   - Implemented by `MiniAudioStream` and `OpenALAudioStream`. `FFmpegVideoPlayer.cpp` calls `TheAudio->getVideoAudioStream()` and always checks for `nullptr` (e.g. when `NullAudioManager` is active).
3. **`GeneralsX::Audio` Lifecycle & Discovery** (`Core/Drivers/Audio/Include/AudioDriver/AudioDriver.h`):
   - `preInitAudioDriver(preferredDriver)`: runs backend pre-init (e.g. `OpenAL::preInitOpenALDriver()` on Linux PipeWire) after `SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_AUDIO)` and before the audio backend initializes its own library/device. Drivers requiring setup *before* SDL audio initialization cannot rely on this hook. **Important:** called before `TheGlobalData` exists — never touch `OptionPreferences` inside `preInitAudioDriver()`.
   - `createAudioManager(dummy, preferredDriver)`: single factory called by `SDL3GameEngine::createAudioManager()` and `Win32GameEngine::createAudioManager()`.
   - `getAvailableAudioDrivers()` / `getAudioDriverDisplayName()` / `getActiveAudioDriverName()`: used by the GeneralsX options UI (`AudioDriver` preference in `Options.ini`).

## Driver Selection Precedence

`AudioDriverFactory.cpp` resolves the driver using the first non-empty source in this order:
1. Explicit `preferredDriver` argument.
2. `GENERALSX_AUDIO_DRIVER` environment variable.
3. `OptionPreferences::getAudioDriver()` (`AudioDriver` key in `Options.ini`, skipped during `preInitAudioDriver()`).
4. Compile-time default: `MiniAudio` -> `OpenAL` -> `Miles` (Win32) -> `Null`.

Setting the winning source to `"auto"` (or requesting an uncompiled/unknown driver) selects the compile-time default without falling through to lower-precedence sources.

On legacy Win32 Miles builds (`!SAGE_USE_MINIAUDIO && !SAGE_USE_OPENAL`), `DriverKind::Miles` is handled before the `!TheGlobalData->m_audioOn` check (`dummy == TRUE` returns `MilesAudioManagerDummy`, and `dummy == FALSE` returns `MilesAudioManager`). For all other drivers, passing `dummy == TRUE` (headless) or `!TheGlobalData->m_audioOn` selects `NullAudioManager`.

## Mandatory Isolation & Safety Rules

- **No backend leaks**: Keep `#ifdef SAGE_USE_MINIAUDIO` and `#ifdef SAGE_USE_OPENAL` confined to `Core/Drivers/Audio/`.
- **Namespace isolation**: Each driver wraps all internal types (`MAXPROVIDERS`, `PlayingAudioType`, `PlayingAudio`, manager, and stream classes) inside `GeneralsX::Audio::<Driver>` (`Null`, `Miniaudio`, `OpenAL`). Both MiniAudio and OpenAL must remain safe to compile simultaneously in the same binary without ODR/symbol collisions.
- **`INTERFACE` CMake targets only**: `Core/Drivers/Audio/` targets MUST be `INTERFACE` libraries (never `STATIC`), because `Generals` (`g_gameenginedevice`) and `GeneralsMD` (`z_gameenginedevice`) compile shared sources separately against different game headers and precompiled headers.
- **Keep backend libs private**: Link third-party audio dependencies (`miniaudio_lib`, `OpenAL::OpenAL`) to `*_private` targets only so `corei_audio_driver_public` exposes only `Core/Drivers/Audio/Include`.
- **vtable / C-struct layout (`MiniAudioStream`)**: `MiniAudioStream` inherits from `IAudioStream` (virtual table pointer at offset 0). Keep `ma_data_source_base` as the first field of a POD `DataSourceWrapper { ma_data_source_base base; MiniAudioStream *owner; }` member instead of casting `ma_data_source *` directly to `MiniAudioStream *`.
- **FPU determinism**: Inject `ScopedFPUGuard` at driver entry points and callbacks to prevent audio DSP threads/APIs from leaking FPU rounding/FTZ flags into simulation math.

## Checklist: Adding a New Audio Driver

1. Create `Core/Drivers/Audio/<NewDriver>/{CMakeLists.txt,Include/,Source/}`.
2. Wrap all driver classes and helper types in `namespace GeneralsX::Audio::<NewDriver>`.
3. Implement `AudioManager` (including `getVideoAudioStream()`) and, if supporting video audio, `GeneralsX::Audio::IAudioStream`.
4. Add `corei_audio_driver_<newdriver>_{public,private}` `INTERFACE` targets in `<NewDriver>/CMakeLists.txt` and wire them in `Core/Drivers/Audio/CMakeLists.txt`.
5. Register the driver in `Core/Drivers/Audio/Source/AudioDriverFactory.cpp` (`DriverKind`, `isDriverCompiled`, `driverKindToName`, `resolveDriver`, `createAudioManager`, `getAvailableAudioDrivers`, `getAudioDriverDisplayName`). If the driver needs early initialization, also add a branch to `preInitAudioDriver()` calling its pre-init function (without reading `OptionPreferences`, since `TheGlobalData` does not exist yet) and invoke it before driver construction in `createAudioManager()` if `Options.ini` selection also requires it. Note that the driver's pre-init function must be idempotent (or guarded in `createAudioManager()` to run at most once), and that `preInitAudioDriver()` executes *after* `SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_AUDIO)` while the `Options.ini` fallback executes later still inside `createAudioManager()` — drivers requiring setup before SDL audio cannot rely on this hook.
6. Verify both `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) build cleanly, including with multiple drivers enabled simultaneously.
