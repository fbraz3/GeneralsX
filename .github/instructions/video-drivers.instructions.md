---
applyTo: 'Core/GeneralsX/Drivers/Video/**,Generals/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DGameClient.h,GeneralsMD/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DGameClient.h'
---

# Modular Video Driver Rules

GeneralsX isolates video playback backends inside `Core/GeneralsX/Drivers/Video/`, completing the `Drivers/{Graphics,Audio,Video}` triad.

## Layout

- `Include/VideoDriver/VideoDriver.h`: public factory `GeneralsX::Video::createVideoPlayer()` (zero FFmpeg/Bink headers).
- `Source/VideoDriverFactory.cpp`: selects `FFmpegVideoPlayer` (`RTS_HAS_FFMPEG`), legacy `BinkVideoPlayer` (`_WIN32`), or existing `NullVideoPlayer` (`GameClient/VideoPlayer.h`).
- `FFmpeg/`: FFmpeg decoder (`FFmpegFile`) and player (`FFmpegVideoPlayer`) with cross-platform CMake discovery (`FindFFmpeg.cmake` on MSVC/vcpkg, `pkg-config` on Unix/macOS).

## Rules

1. Game code and `W3DGameClient.h` must never include `FFmpegVideoPlayer.h`, `BinkVideoPlayer.h`, or branch on `#ifdef RTS_HAS_FFMPEG` to create the video player — call `GeneralsX::Video::createVideoPlayer()`.
2. Audio drivers that reuse `FFmpegFile` must include `"FFmpegVideo/FFmpegFile.h"` (never `"VideoDevice/FFmpeg/FFmpegFile.h"`).
3. Legacy Windows `BinkVideoPlayer` stays behind `#elif defined(_WIN32)` inside `VideoDriverFactory.cpp`.
