---
applyTo: '**/*.{cpp,h,hpp,c}'
---

## Code Quality & Maintainability

- **Scope discipline**: Focus on the cross-platform port (SDL3, modular Graphics/Audio/Video drivers under `Core/GeneralsX/`). Avoid unrelated refactors.
- **Root cause**: Fix underlying issues, not symptoms. No lazy workarounds.
- **Isolation**: Platform-specific code stays in platform layers (`Core/GeneralsX/`, `Core/GameEngineDevice/`, `Core/Libraries/Source/Platform/`)
- **Fallback paths**: Keep legacy Windows paths (DX8, Miles) intact behind `#ifdef` guards for VC6 baseline.
- **Determinism**: Never break gameplay determinism. Rendering/audio changes must not affect logic.
- **Audio Architecture**: MiniAudio is the primary cross-platform audio backend across all active platforms (Windows x64, Linux, macOS, and WebAssembly). OpenAL is legacy/deprecated and no longer maintained. All audio improvements and fixes should be implemented in MiniAudio.
- **Generals Backporting**: All general bugfixes and improvements must be backported to the Generals base game.

## Code Style & Conventions

- **English only**: All code, comments, identifiers in English.
- **No lazy solutions**: No empty stubs, empty `catch` blocks, or commented-out code.
- **C++ heritage**: Maintain consistency with surrounding legacy code patterns.
- **Change annotation**: Every user-facing code change needs `// GeneralsX @keyword author DD/MM/YYYY Description` above it.
  - Keywords: `@bugfix` / `@feature` / `@performance` / `@refactor` / `@tweak` / `@build`
- **Upstream PR attribution**: When implementing work derived from a specific upstream PR, add an adjacent comment:
  - `// Upstream reference: <author>, PR #<id>` and the full GitHub URL.

## Platform Isolation Patterns

**Good** — Platform and backend code isolated behind modular facades in `Core/GeneralsX/`:
```cpp
// Core/Libraries/Source/WWVegas/WW3D2/dx8wrapper.cpp
#include "GraphicsDriver/GraphicsDriver.h"
// Driver creation dispatched via GeneralsX::Graphics::createDirect3D8(),
// with backend-specific headers and #ifdef SAGE_GFX_* confined to Core/GeneralsX/Drivers/Graphics/.
```

**Bad** — Platform code leaking into game logic:
```cpp
// GeneralsMD/Code/GameEngine/GameLogic/object.cpp -- WRONG
#ifdef __linux__
    // Linux-specific hack in gameplay code
#endif
```

SDL3 is the unified platform layer — no native POSIX (`pthread_*`, `open()`), Win32, or Cocoa calls in game code.
