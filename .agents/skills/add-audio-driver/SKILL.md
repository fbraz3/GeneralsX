---
name: add-audio-driver
description: Step-by-step workflow for adding a new modular audio driver backend under Core/GeneralsX/Drivers/Audio/, implementing AudioManager and IAudioStream, wiring INTERFACE CMake targets, registering AudioDriverDescriptor, and verifying dual-game builds.
---

# Add a New Audio Driver Workflow

Guide for scaffolding, wiring, and verifying a new modular audio backend under `Core/GeneralsX/Drivers/Audio/`.

Always load `.github/instructions/audio-drivers.instructions.md` for the authoritative isolation, FPU determinism, and CMake rules.

---

## 1. Directory Layout

Create the new backend directory following the existing convention:

```text
Core/GeneralsX/Drivers/Audio/<NewDriver>/
├── CMakeLists.txt
├── Include/
│   ├── <NewDriver>AudioManager.h   # implements AudioManager + getDriverDescriptor()
│   └── <NewDriver>AudioStream.h    # optional: implements IAudioStream for video audio
└── Source/
    ├── <NewDriver>AudioManager.cpp
    └── <NewDriver>AudioStream.cpp
```

---

## 2. Mandatory Constraints

1. **`INTERFACE` CMake targets only**: Audio driver targets MUST be `INTERFACE` libraries (never `STATIC`), because `Generals` (`g_gameenginedevice`) and `GeneralsMD` (`z_gameenginedevice`) compile shared sources separately against different game headers and precompiled headers.
2. **Namespace isolation**: Wrap every internal type (`MAXPROVIDERS`, `PlayingAudioType`, `PlayingAudio`, manager, stream classes, helpers) inside `namespace GeneralsX::Audio::<NewDriver>` so multiple drivers can be compiled into the same binary without ODR or symbol collisions.
3. **No backend leaks**: Keep `#ifdef SAGE_USE_<NEWDRIVER>` and third-party audio headers confined to `Core/GeneralsX/Drivers/Audio/`.
4. **FPU determinism**: Wrap driver entry points and audio thread callbacks in `ScopedFPUGuard` so DSP libraries cannot leak FPU rounding or Flush-To-Zero flags into simulation math.

---

## 3. Step-by-Step Checklist

### Step 1: Implement `AudioManager` (and optional `IAudioStream`)
1. Subclass `::AudioManager` inside `namespace GeneralsX::Audio::<NewDriver>`, including `getVideoAudioStream()`.
2. If the backend supports streaming audio for FFmpeg video playback, implement `GeneralsX::Audio::IAudioStream` (`Core/GeneralsX/Drivers/Audio/Include/AudioDriver/IAudioStream.h`).
   - Note: avoid casting a C-library base struct directly to a polymorphic C++ class with a vtable at offset 0; use a small POD wrapper struct holding a back-pointer (see `MiniAudioStream::DataSourceWrapper`).

### Step 2: Export `AudioDriverDescriptor`
Export `const AudioDriverDescriptor &getDriverDescriptor()` declaring:
- Unique lowercase `id` (used by `-audioDriver <id>` and `GENERALSX_AUDIO_DRIVER`), display name, and optional aliases.
- `supportedPlatforms` (`AudioPlatform` bitmask with compile-time `static_assert(hasAudioPlatform(...))`).
- `defaultPriority` relative to existing backends (`Miniaudio`, `OpenAL`, `Miles`, `Null`).
- Optional `isAvailableAtRuntime()` runtime probe.
- Optional idempotent `preInit()` hook (note: `preInitAudioDriver()` executes *after* `SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_AUDIO)` and runs at most once via `runPreInitOnce()`).
- `create(Bool dummy)` factory returning `NEW <NewDriver>AudioManager` (or dummy variant).

### Step 3: Wire `INTERFACE` CMake Targets
1. In `Core/GeneralsX/Drivers/Audio/<NewDriver>/CMakeLists.txt`, create:
   - `corei_audio_driver_<newdriver>_public` (`INTERFACE`) exposing only public headers/sources needed by factory registration.
   - `corei_audio_driver_<newdriver>_private` (`INTERFACE`) linking third-party dependencies (e.g., SDK libs) so they never leak through `corei_audio_driver_public`.
2. Wire both targets in `Core/GeneralsX/Drivers/Audio/CMakeLists.txt` under `if(SAGE_USE_<NEWDRIVER>)`.
3. Add the `SAGE_USE_<NEWDRIVER>` option and feature registration in CMake if introducing a new toggle.

### Step 4: Register in `AudioDriverFactory.cpp`
In `Core/GeneralsX/Drivers/Audio/Source/AudioDriverFactory.cpp`:
1. Guard `#include "<NewDriver>AudioManager.h"` with `#ifdef SAGE_USE_<NEWDRIVER>`.
2. Register `&<NewDriver>::getDriverDescriptor()` inside `getRegisteredAudioDrivers()` under `#ifdef SAGE_USE_<NEWDRIVER>`.

### Step 5: Verify
1. Build **both** `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`).
2. Verify compilation succeeds with multiple audio drivers enabled simultaneously (no ODR/symbol collisions).
3. Test runtime selection via `-audioDriver <id>` / `GENERALSX_AUDIO_DRIVER=<id>` and confirm fallback to `Null` works cleanly.
4. Confirm audio callbacks use `ScopedFPUGuard` and do not break cross-platform simulation determinism.
5. Update `docs/WORKLOG/YYYY-MM-DIARY.md` before committing.

---

## 4. Reference Implementations

- Minimal stub: `Core/GeneralsX/Drivers/Audio/Null/`
- Primary production backend: `Core/GeneralsX/Drivers/Audio/Miniaudio/`
- Legacy/deprecated reference: `Core/GeneralsX/Drivers/Audio/OpenAL/`
