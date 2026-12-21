---
applyTo: 'Core/GeneralsX/Drivers/Audio/**,Core/GameEngine/Include/Common/GameAudio.h,Core/GameEngineDevice/Source/VideoDevice/FFmpeg/FFmpegVideoPlayer.cpp'
---

# Modular Audio Driver Architecture (`Core/GeneralsX/Drivers/Audio/`)

All cross-platform audio backends in GeneralsX live under `Core/GeneralsX/Drivers/Audio/` behind backend-agnostic interfaces (`AudioManager`, `IAudioStream`, and `AudioDriver`). Game logic, video playback, and platform entry points must never `#include` backend-specific headers (`miniaudio.h`, `<AL/al.h>`, `MiniAudioManager.h`, `OpenALAudioManager.h`) or branch on `#ifdef SAGE_USE_MINIAUDIO` / `#ifdef SAGE_USE_OPENAL`.

## Directory Layout

```text
Core/GeneralsX/Drivers/Audio/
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
2. **`GeneralsX::Audio::IAudioStream`** (`Core/GeneralsX/Drivers/Audio/Include/AudioDriver/IAudioStream.h`):
   - Pure virtual PCM stream interface (`bufferData`, `isPlaying`, `update`, `reset`, `play`, `pause`, `stop`, `setVolume`) using `AudioSampleFormat::{Unknown, U8, S16, F32}`.
   - Implemented by `MiniAudioStream` and `OpenALAudioStream`. `FFmpegVideoPlayer.cpp` calls `TheAudio->getVideoAudioStream()` and always checks for `nullptr` (e.g. when `NullAudioManager` is active).
3. **`GeneralsX::Audio` Lifecycle, Descriptor & Discovery** (`Core/GeneralsX/Drivers/Audio/Include/AudioDriver/AudioDriver.h`):
   - `AudioPlatform` & `AudioDriverDescriptor`: each compiled driver exposes a static descriptor (`getDriverDescriptor()`) declaring its canonical `id`, optional `alias`, `displayName`, `supportedPlatforms` bitmask (validated at compile time via `static_assert`), `defaultPriority` (`Null` = `0`), `handlesNoAudioInternally` flag, optional `isAvailableAtRuntime()` probe, optional `preInit()` hook, and `create(dummy)` factory function.
   - `getRegisteredAudioDrivers()`: returns all compiled driver descriptors sorted by `defaultPriority` descending.
   - `preInitAudioDriver(preferredDriver)`: runs the resolved driver's `preInit` hook once (guarded by `runPreInitOnce()`; e.g. `OpenAL::preInitOpenALDriver()` on Linux PipeWire) after `SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_AUDIO)` and before the audio backend initializes its own library/device. Drivers requiring setup *before* SDL audio initialization cannot rely on this hook. **Important:** called before `TheGlobalData` exists — never touch `OptionPreferences` inside `preInitAudioDriver()`.
   - `createAudioManager(dummy, preferredDriver)`: single factory called by `SDL3GameEngine::createAudioManager()` and `Win32GameEngine::createAudioManager()`; runs `preInit` at most once (if not already run for the selected driver) before constructing the backend.
   - `getAvailableAudioDrivers()` / `getAudioDriverDisplayName()` / `getActiveAudioDriverName()`: used by the GeneralsX options UI (`AudioDriver` preference in `Options.ini`).

## Driver Selection Precedence

`AudioDriverFactory.cpp` resolves the driver using the first non-empty source in this order:
1. Explicit `preferredDriver` argument.
2. `GENERALSX_AUDIO_DRIVER` environment variable.
3. `OptionPreferences::getAudioDriver()` (`AudioDriver` key in `Options.ini`, skipped during `preInitAudioDriver()`).
4. Highest-priority usable compiled driver (`MiniAudio` `100` -> `OpenAL` `50` -> `Miles` `25` on Win32 -> `Null` `0`).

Setting the winning source to `"auto"` (or requesting a driver that is uncompiled, unsupported on the target `AudioPlatform`, or returns `false` from `isAvailableAtRuntime()`) selects the highest-priority usable compiled driver without falling through to lower-precedence sources.

On legacy Win32 Miles builds (`!SAGE_USE_MINIAUDIO && !SAGE_USE_OPENAL`), the `"miles"` descriptor sets `handlesNoAudioInternally = true`, so it handles `dummy` before the `!TheGlobalData->m_audioOn` check (`dummy == TRUE` returns `MilesAudioManagerDummy`, and `dummy == FALSE` returns `MilesAudioManager`). For all other drivers, passing `dummy == TRUE` (headless) or `!TheGlobalData->m_audioOn` selects `NullAudioManager`.

## Mandatory Isolation & Safety Rules

- **No backend leaks**: Keep `#ifdef SAGE_USE_MINIAUDIO` and `#ifdef SAGE_USE_OPENAL` confined to `Core/GeneralsX/Drivers/Audio/`.
- **Namespace isolation**: Each driver wraps all internal types (`MAXPROVIDERS`, `PlayingAudioType`, `PlayingAudio`, manager, and stream classes) inside `GeneralsX::Audio::<Driver>` (`Null`, `Miniaudio`, `OpenAL`). Both MiniAudio and OpenAL must remain safe to compile simultaneously in the same binary without ODR/symbol collisions.
- **`INTERFACE` CMake targets only**: `Core/GeneralsX/Drivers/Audio/` targets MUST be `INTERFACE` libraries (never `STATIC`), because `Generals` (`g_gameenginedevice`) and `GeneralsMD` (`z_gameenginedevice`) compile shared sources separately against different game headers and precompiled headers.
- **Keep backend libs private**: Link third-party audio dependencies (`miniaudio_lib`, `OpenAL::OpenAL`) to `*_private` targets only so `corei_audio_driver_public` exposes only `Core/GeneralsX/Drivers/Audio/Include`.
- **vtable / C-struct layout (`MiniAudioStream`)**: `MiniAudioStream` inherits from `IAudioStream` (virtual table pointer at offset 0). Keep `ma_data_source_base` as the first field of a POD `DataSourceWrapper { ma_data_source_base base; MiniAudioStream *owner; }` member instead of casting `ma_data_source *` directly to `MiniAudioStream *`.
- **FPU determinism**: Inject `ScopedFPUGuard` at driver entry points and callbacks to prevent audio DSP threads/APIs from leaking FPU rounding/FTZ flags into simulation math.

## Checklist: Adding a New Audio Driver

1. Create `Core/GeneralsX/Drivers/Audio/<NewDriver>/{CMakeLists.txt,Include/,Source/}`.
2. Wrap all driver classes and helper types in `namespace GeneralsX::Audio::<NewDriver>`, export `const AudioDriverDescriptor &getDriverDescriptor()` declaring `supportedPlatforms` (`AudioPlatform` bitmask with a compile-time `static_assert(hasAudioPlatform(...))`), `defaultPriority`, optional `isAvailableAtRuntime()` runtime probe, optional idempotent `preInit()` hook, and `create(Bool dummy)`. Note that `preInitAudioDriver()` executes *after* `SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_AUDIO)` and `createAudioManager()` runs `preInit` at most once (guarded via `runPreInitOnce()`), so drivers requiring setup before SDL audio cannot rely on `preInit`.
3. Implement `AudioManager` (including `getVideoAudioStream()`) and, if supporting video audio, `GeneralsX::Audio::IAudioStream`.
4. Add `corei_audio_driver_<newdriver>_{public,private}` `INTERFACE` targets in `<NewDriver>/CMakeLists.txt` and wire them in `Core/GeneralsX/Drivers/Audio/CMakeLists.txt`.
5. Register `&<NewDriver>::getDriverDescriptor()` once inside `getRegisteredAudioDrivers()` in `Core/GeneralsX/Drivers/Audio/Source/AudioDriverFactory.cpp`.
6. Verify both `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) build cleanly, including with multiple drivers enabled simultaneously.
