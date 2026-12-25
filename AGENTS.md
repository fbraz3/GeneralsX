# GeneralsX: Instructions for AI Coding Agents

## What I Am
GeneralsX is a cross-platform port of Command & Conquer: Generals and Zero Hour for **Windows 64-bit, Linux, macOS, and WebAssembly**, porting legacy Windows DirectX 8 + Miles Sound code to a modern stack (SDL3 + modular Graphics, Audio & Video drivers + 64-bit native). This is a **massive C++ game engine** (~500k LOC) preserving retail gameplay while modernizing the platform layer.

## Key Entry Points
- `GeneralsMD/Code/Main/WinMain.cpp`
- `Generals/Code/Main/WinMain.cpp`
- `Core/GameEngineDevice/Source/`

## Platform Focus
- **Active**: Windows 64-bit (`win64`), Linux (`linux64-deploy`), macOS (`macos-vulkan`), WebAssembly + WebGPU/WebGL2 (`webgpu`, `webgl2`, `GeneralsXZH` / `z_generals`)
- **Future/Exploratory**: Windows MinGW (`mingw-w64-i686`, issue #29)
- **Legacy**: VC6 + DirectX 8 + Miles (replaced by `win64`, reference only)

## Architecture
| Layer   | Technology          | Replaces                     |
|---------|---------------------|------------------------------|
| Graphics| Modular `Core/GeneralsX/Drivers/Graphics/` (D3D11, DXVK, Metal, Vulkan, OpenGL 3.3, d3d8to9, WebGPU, WebGL2, Null) | DirectX 8 (d3d8.dll) |
| Windowing| SDL3 (modular `Core/GeneralsX/Platform/`) | Win32 API                    |
| Audio   | MiniAudio (modular `Core/GeneralsX/Drivers/Audio/`) | Miles Sound System |
| Video   | FFmpeg (modular `Core/GeneralsX/Drivers/Video/`) | Bink Video (intro/videos)    |
| Platform| SDL3 + CompatLib (`Core/GeneralsX/Platform/`, `Core/GeneralsX/CompatLib/`) + libc / Emscripten | Win32 POSIX calls       |

**CRITICAL**: Platform code must be isolated to `Core/GeneralsX/`, `Core/GameEngineDevice/`, and `Core/Libraries/Source/Platform/`. No native Win32/Cocoa/X11 calls in game logic.
**Web/WASM Exception**: The Emscripten WebAssembly targets (`webgpu` / `webgl2` presets) are an explicit exception to "everything in `Core/`": they implement `IGfxBackend` via `Core/GeneralsX/Drivers/Graphics/WebGPU/` and `Core/GeneralsX/Drivers/Graphics/WebGL/` (plus `core_emscripten_bridge` in `Core/GeneralsX/Platform/SDL3/`) and host the browser Vite/TypeScript frontend + static server config under `web/`.

## Golden Rules
1. **Single codebase** – Windows x64, Linux, macOS, and WebAssembly (WebGPU/WebGL2) build from the same source
2. **SDL3 everywhere** – No native platform calls in game code
3. **Modular Graphics Drivers (`Core/GeneralsX/Drivers/Graphics/`)** – Cross-platform graphics stack isolated behind `GraphicsDriverDescriptor`, `IGfxBackend`, and `core_gfx_d3d8_frontend` under `Core/GeneralsX/Drivers/Graphics/` (`D3D11` primary on Windows x64, `Metal` primary on macOS, `Vulkan` 1.1+ primary on Linux, `DXVK` fallback on Linux/macOS, `OpenGL` 3.3 Core fallback on Linux, `D3D8To9` fallback on Windows x64, `D3D8Native` on Win32, `WebGPU` + `WebGL2` on Emscripten, and `Null`), selectable at runtime via `-graphicsDriver <id>`, `GENERALSX_GRAPHICS_DRIVER`, `Options.ini`, or the Options UI (`GeneralsXMenu`). Game code and `WW3D2` must never include backend headers or branch on `#ifdef SAGE_GFX_*` — see [.github/instructions/graphics-drivers.instructions.md](.github/instructions/graphics-drivers.instructions.md).
4. **MiniAudio backend (modular `Core/GeneralsX/Drivers/Audio/`)** – Cross-platform audio stack isolated behind `AudioManager`, `GeneralsX::Audio::IAudioStream`, and `AudioDriver` factory interfaces under `Core/GeneralsX/Drivers/Audio/` (`Miniaudio`, `OpenAL`, `Null`). MiniAudio is the primary and stable audio backend for all platforms; OpenAL is legacy/deprecated. Game code must never include backend headers directly — see [.github/instructions/audio-drivers.instructions.md](.github/instructions/audio-drivers.instructions.md).
5. **64-bit native** – x86_64 and ARM64 desktop targets (32-bit via WebAssembly and VC6 upstream)
6. **Retail compatibility** – Original replays and mods must work
7. **Determinism** – Rendering/audio changes must not affect gameplay logic
8. **No band-aids** – Fix underlying issues, not symptoms
9. **Update worklog** – Update `docs/WORKLOG/YYYY-MM-DIARY.md` before committing (see [.github/instructions/docs.instructions.md](.github/instructions/docs.instructions.md) for details)
10. **Reference repos** – Study patterns, don't copy-paste
11. **Backport to Generals** – Bugfixes and improvements must be backported to the Generals base game.
12. **NGMP over GameSpy** – The legacy GameSpy online backend is being discontinued. NGMP (`GeneralsOnline`) is the sole online multiplayer target. Singleplayer, Skirmish (vs AI), and LAN multiplayer must remain fully functional. GameSpy online compatibility is explicitly NOT required and must NOT block NGMP work. See [ngmp.instructions.md](.github/instructions/ngmp.instructions.md) for the full compatibility policy.

## Cross-Platform Determinism (Mac vs Linux)
To guarantee cross-play between macOS ARM64 and Linux x86_64 without SyncCrash desyncs, you must obey the following rules:

1. **Deterministic Math in GameLogic (Simulation Scope)** – Upstream PR #2670 established the gold standard for cross-platform deterministic math: simulation math in `GameLogic` (and shared math primitives `Trig.cpp`, `Coord2D`, `Coord3D`, `BezierSegment`) must be routed through deterministic `WWMath` wrappers. Rendering, UI, audio, and client visuals (`GameClient`, `W3DDevice`, `WW3D2`) do not contribute to simulation CRCs and should use standard CRT math (`sinf`, `cosf`, `sqrtf`, `tanf`, etc.) to avoid unnecessary overhead.
    Standard `WWMath` functions:
    - `sqrt` / `sqrtf` -> `WWMath::Sqrt` / `WWMath::Sqrtf`
    - `sin` / `sinf` -> `WWMath::Sin` / `WWMath::Sinf`
    - `cos` / `cosf` -> `WWMath::Cos` / `WWMath::Cosf`
    - `tan` / `tanf` -> `WWMath::Tan` / `WWMath::Tanf`
    - `acos` / `acosf` -> `WWMath::Acos` / `WWMath::Acosf`
    - `asin` / `asinf` -> `WWMath::Asin` / `WWMath::Asinf`
    - `atan` / `atanf` -> `WWMath::Atan` / `WWMath::Atanf`
    - `atan2` / `atan2f` -> `WWMath::Atan2` / `WWMath::Atan2f`
    - `ceil` / `ceilf` -> `WWMath::Ceil` / `WWMath::Ceilf`
    - `floor` / `floorf` -> `WWMath::Floor` / `WWMath::Floorf`
    - `pow` / `powf` -> `WWMath::Pow` / `WWMath::Powf`
    - `fabs` / `fabsf` -> `WWMath::Fabs` / `WWMath::Fabsf`
2. **NaN/Inf Division Safety** – ARM64 casts `(Int)NaN` to `0`, while x86 casts it to `INT_MIN`. Any division by potentially zero (e.g. `val / maxHealth`) whose result might be cast to an integer or affect simulation flow MUST be guarded (`if (maxHealth > 0)`) or use `WWMath::Div_Safe(dividend, divisor, default_value)` to avoid immediate CRC desyncs.
3. **Double-Precision Isolation** – Do not allow implicit `double` promotion in transcendental/power math evaluations (e.g. `gm_sqrt`, `gm_pow`, `gm_atan`). x87 (24-bit mantissa) and NEON (53-bit mantissa) diverge by 1-ULP on double-precision. Ensure all `WWMath` wrappers explicitly accept/return `float` or internally downcast `double` to `float` prior to `gm_*f` execution to guarantee cross-platform bit-identical outputs.
4. **FPU Environment State Leaks** – Audio drivers (MiniAudio) and OS callbacks aggressively alter hardware FPU registers (e.g., Flush-To-Zero, Rounding mode) for DSP performance. If this state leaks into the main thread, the simulation math diverges. **Always inject `ScopedFPUGuard`** at the boundaries of `GameLogic::update()`, audio thread callbacks, and mouse-picking logic (e.g., `View::pickDrawable()`).
5. **FMA Contraction** – Fused Multiply-Add combines instructions with infinite intermediate precision, yielding different results on ARM64 vs x86_64. We strictly enforce `-ffp-contract=off` globally (and `/fp:precise` for MSVC). Never bypass this with `-ffast-math` or `/fp:fast`.
6. **Deep CRC Memory Buffer Logging** – When a sync crash occurs and the root cause isn't obvious, the game automatically dumps a `Debug/deep_crc_YYYY-MM-DD-HH-MM-SS.bin` file containing a binary snapshot of the last 64 frames of state transfers. Use `scripts/qa/parse_deep_crc.py` to inspect these dumps and identify the exact object ID and state data that first diverged between players. The implementation lives under `Core/GeneralsX/Diagnostics/DeepCRC/` and requires the `RTS_BUILD_OPTION_DEEP_CRC=ON` CMake flag (which is enabled by default).

## Reference Repositories
- **fighter19-dxvk-port** – Primary graphics/platform reference (DXVK + SDL3 on Linux)
- **jmarshall-win64-modern** – Audio reference (legacy OpenAL implementation, Generals-only)
- **thesuperhackers-main** – Upstream baseline for regression checks

## Build Commands

### Linux (Docker-based)
Docker is the recommended build method on Linux hosts to ensure all toolchain requirements are met.

*   **Configure Build**:
    ```bash
    ./scripts/build/linux/docker-configure-linux.sh linux64-deploy
    ```
*   **Build Zero Hour**:
    ```bash
    ./scripts/build/linux/docker-build-linux-zh.sh linux64-deploy
    ```
*   **Build Generals (Base Game)**:
    ```bash
    ./scripts/build/linux/docker-build-linux-generals.sh linux64-deploy
    ```
*   **Build WorldBuilderX**:
    ```bash
    ./scripts/build/linux/docker-build-linux-worldbuilder.sh linux64-deploy
    ```
*   **Flatpak Bundle Packaging**:
    ```bash
    ./scripts/build/linux/build-linux-flatpak.sh linux64-deploy Generals       # Base game
    ./scripts/build/linux/build-linux-flatpak.sh linux64-deploy GeneralsMD     # Zero Hour
    ./scripts/build/linux/build-linux-flatpak.sh linux64-deploy WorldBuilderX  # Map editor
    ```
*   **Optional MinGW Windows Cross-build**:
    ```bash
    ./scripts/build/linux/docker-build-mingw-zh.sh mingw-w64-i686
    ```

### Native Linux
*   **Configure & Build via CMake**:
    ```bash
    cmake --preset linux64-deploy
    cmake --build build/linux64-deploy --target z_generals
    ```
*   **Deploy**:
    ```bash
    ./scripts/build/linux/deploy-linux.sh     # Generals base game
    ./scripts/build/linux/deploy-linux-zh.sh  # Generals Zero Hour
    ```

### Native macOS
*   **Configure Build**:
    ```bash
    cmake --preset macos-vulkan
    ```
*   **Build via Scripts**:
    ```bash
    ./scripts/build/macos/build-macos-generals.sh  # Generals base game
    ./scripts/build/macos/build-macos-zh.sh        # Generals Zero Hour
    ```
    *(Alternatively, build via CMake: `cmake --build build/macos-vulkan --target z_generals`)*
*   **Deploy**:
    ```bash
    ./scripts/build/macos/deploy-macos-generals.sh  # Generals base game
    ./scripts/build/macos/deploy-macos-zh.sh        # Generals Zero Hour
    ```
*   **App Bundle Packaging**:
    ```bash
    ./scripts/build/macos/bundle-macos-generals.sh      # Generals Mac app bundle
    ./scripts/build/macos/bundle-macos-zh.sh            # Generals Zero Hour Mac app bundle
    ./scripts/build/macos/bundle-macos-worldbuilder.sh  # WorldBuilderX Mac app bundle
    ```

### WebAssembly (Emscripten / Docker)
*   **Dockerized Build** (recommended on macOS/Linux):
    ```bash
    ./scripts/env/docker/docker-build-images.sh wasm   # Build image once
    ./scripts/build/wasm/docker-build-wasm.sh webgl2   # or webgpu
    ```
*   **Native Emscripten (`emsdk`)**:
    ```bash
    cmake --preset webgl2                              # or webgpu
    cmake --build build/webgl2 --target z_generals
    ```

## Target Priority
1. **GeneralsXZH** (Zero Hour) – Primary target, most feature-complete
2. **GeneralsX** (Base game) – Stable and functional. Bugfixes and improvements must be backported.

## Backport Rules
**Backport to Generals when:**
- Change is platform/backend code or in shared modules under `Core/GeneralsX/` (`Platform/`, `CompatLib/`, `UI/`, `Drivers/{Graphics,Audio,Video}/`, `Services/`, `Diagnostics/`, `AI/`) — these automatically cover both games (note: `Core/GeneralsX/Online/` is Zero Hour-only) — or a general bugfix/improvement
- Change is in shared Core libraries
- Change is low-risk and clearly applicable

**Do NOT backport:**
- Zero Hour-specific gameplay/logic
- Expansion-specific features
- High-risk changes to Zero Hour

## DXVK Source of Truth (macOS)
- Default: GitHub fork branch `generalsx-macos-v2.6` (auto-update enabled)
- Local mode: `-DSAGE_DXVK_USE_LOCAL_FORK=ON`
- **Rule**: Never edit files in `build/_deps/...` directly. Always commit fixes in fork repo first.

## Common Pitfalls
- **Linux case sensitivity**: Include paths must match exact case. Use `scripts/tooling/cpp/maintenance/fixIncludesCase.sh`.
- **DXVK / Vulkan need Vulkan runtime & headers**: Install `vulkan-tools`, `mesa-vulkan-drivers` (or GPU drivers) on Linux for runtime, plus `libvulkan-dev` at build time so `find_package(Vulkan)` enables the native Vulkan backend (`SAGE_GFX_VULKAN=ON`). For Docker builds, `resources/dockerbuild/Dockerfile.linux` includes `libvulkan-dev` (rebuild `generalsx/linux-builder:latest` with `./scripts/env/docker/docker-build-images.sh linux` if an older image is cached). On macOS, install LunarG Vulkan SDK / MoltenVK.
- **-logToCon only in debug**: Available only with `RTS_BUILD_OPTION_DEBUG=ON`.
- **SDL3 from source**: Fetched via CMake FetchContent. No system package needed.
- **Manual memory**: Always delete/delete[]. Use STLPort for VC6 legacy builds.
- **Debug options break replays**: Use `RTS_BUILD_OPTION_DEBUG=OFF` for replay tests.
- **Windows executable icons (.ico)**: Windows builds embed `Generals/Code/Main/Generals.ico` and `GeneralsMD/Code/Main/Generals.ico` via `RTS.RC`. If source PNG icon assets (`assets/generalsx_icon.png` or `assets/generalsx-zh_icon.png`) are updated, regenerate the multi-resolution `.ico` files (sizes 16, 24, 32, 48, 64, 128, 256) to keep Windows executables in sync.

## Testing & Validation
### Smoke test
```bash
./scripts/qa/smoke/docker-smoke-test-zh.sh linux64-deploy
```

### Replay testing
```bash
cd ~/GeneralsX/GeneralsMD
./run.sh -win -logToCon 2>&1 | grep -v "D3DRS_PATCHSEGMENTS" | tee ~/GeneralsX/logs/manual_run.log
```

### Debug GDB
```bash
mkdir -p logs && gdb -batch -ex "run -win" -ex "bt full" -ex "thread apply all bt" \
  ./build/linux64-deploy/GeneralsMD/GeneralsXZH 2>&1 | tee logs/gdb.log
```

## Branching & Sync
### TheSuperHackers upstream sync
```bash
git remote add thesuperhackers git@github.com:TheSuperHackers/GeneralsGameCode.git
git fetch thesuperhackers
git merge thesuperhackers/main
```

**Conflict resolution**:
- Platform code (`Core/GameEngineDevice/`): keep ours
- Game logic (`GeneralsMD/Code/GameEngine/`): keep theirs
- Build system: merge carefully, test both versions

## Code Conventions
- **Annotate changes**: `// GeneralsX @keyword author DD/MM/YYYY Description`
- **Keywords**: `@bugfix` / `@feature` / `@performance` / `@refactor` / `@tweak` / `@build`
- **Attribution**: Add upstream PR references with author and GitHub URL
- **English only**: All code, comments, documentation
- **No lazy code**: No empty stubs, empty catch blocks, or commented-out code
- **Console Debug Logging**: For diagnostic/troubleshooting logs that must remain visible in release/non-debug builds (since `DEBUG_LOG` is disabled and compiled out in release builds), use `fprintf(stderr, ...)` paired with `fflush(stderr)` instead of `DEBUG_LOG` to output directly to the console.
  - ✗ *Wrong (compiled out in release builds)*:
    ```cpp
    DEBUG_LOG(("LanLobbyMenuInit - SetLocalIP ok %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(IP)));
    ```
  - ✓ *Right (will print to console in release/testing environments)*:
    ```cpp
    fprintf(stderr, "[LAN86] LanLobbyMenuInit SetLocalIP ok %d.%d.%d.%d\n", PRINTF_IP_AS_4_INTS(IP));
    fflush(stderr);
    ```

## GitHub PR/Issue Formatting
- Use `--body-file` with real Markdown file instead of `--body`
- Avoid literal `\n` sequences; prefer actual newlines in multi-line strings
- Do not write `#<number>` in commit messages, PR descriptions, or comments unless linking that exact GitHub issue/PR (GitHub cross-links it permanently); number local items as `F7` or `item 7` instead

## Git Commit Standards
- **Conventional Commits**: Format must be `<type>(optional scope): <description>`. (e.g. `fix(audio): restart sound groups in reset`)
- **DO NOT use `@` in subject/type**: The commit subject/title must never contain an `@` symbol (e.g. no `@refactor:`). The `// GeneralsX @keyword` format is strictly for inline code annotations in C++ files and must not be appended to commit messages. Note that `@` is permitted in commit bodies/footers for mentions, emails, and `Co-authored-by` trailers.
- **Imperative mood**: Use "add", "fix", "change" (not "added" or "fixes").
- **Read the Docs**: For full details, valid types, and PR standards, you **MUST** read `.github/instructions/git-commit.instructions.md`.

## VS Code Tasks
- Prefer task-first execution for build/test/debug
- Logs captured to `logs/` directory
- Primary labels: `[Linux]`, `[macOS]`, `[Linux] Pipeline: Build + Deploy + Run ZH`

## Docs Workflow
1. Monthly diary in `docs/WORKLOG/YYYY-MM-DIARY.md` (YYYY=year, MM=month only, e.g., `2026-05-DIARY.md`), always including the standard AI-generated content disclosure note at the top
2. Active work notes in `docs/WORKDIR/` (phases/planning/reports/support/audit/lessons)
3. User guides & tutorials reside in the GitHub Wiki (with temporary redirection stubs in `docs/HOWTO/`)
4. Never drop working docs directly under `docs/` root

## GitHub CLI Examples

> [!IMPORTANT]
> When running `gh` commands within the agent sandbox environment, if `GITHUB_TOKEN=github_pat_antigravitydummytoken` is present, it will override local credentials and cause `HTTP 401: Bad credentials`. Unset the dummy token by prepending `env -u GITHUB_TOKEN -u GH_TOKEN` to your `gh` commands.
> 
> Example: `env -u GITHUB_TOKEN -u GH_TOKEN gh pr create ...`

**Create issues:**
```bash
gh issue create \
  --title "Brief, actionable title" \
  --body "## Context\n...\n## Goal\n...\n## Acceptance Criteria\n..." \
  --label bug --label Linux
```

**Create PRs (use temp file for body):**
```bash
cat > /tmp/pr-body.md << 'EOF'
## Description
Fixes #123

## Changes
- Platform isolation
EOF
gh pr create --title "Description" --body-file /tmp/pr-body.md
```

**Verify PR body (check for literal \n):**
```bash
body=$(gh pr view <number> --json body --jq .body)
printf "%s" "$body" | rg '\\n' && echo "HAS_LITERAL_BACKSLASH_N=YES" || echo "HAS_LITERAL_BACKSLASH_N=NO"
```

## Build Presets Reference
- **win64** – MSVC x64, RelWithDebInfo, SDL3 + MiniAudio + FFmpeg + NGMP + native `D3D11` & embedded `d3d8to9` (PRIMARY WINDOWS; **win64-debug** for Debug)
- **linux64-deploy** – GCC/Clang x86_64, RelWithDebInfo (PRIMARY LINUX)
- **macos-vulkan** – macOS ARM64, RelWithDebInfo (PRIMARY MACOS)
- **webgpu** / **webgl2** – Emscripten 32-bit WebAssembly (`WebGPU` / `WebGL2`, `z_generals`)
- **mingw-w64-i686** – MinGW cross-compile (exploratory)
- **vc6** – Visual Studio 6, 32-bit (legacy, replaced by `win64`)
- **win32** – MSVC 2022 32-bit (superseded by `win64`)

## Directories
- `GeneralsMD/`: Zero Hour.
- `Generals/`: base game.
- `Core/`: shared libraries and tools (including `Core/Tools/MapEditor/` for `WorldBuilderX` + `MapEditorEngine`).
- `Core/GeneralsX/`: modular GeneralsX-owned subsystems (`AI/`, `CompatLib/`, `Diagnostics/`, `Drivers/{Audio,Graphics,Video}/`, `Online/`, `Platform/`, `Services/`, `UI/`).
- `flatpak/`: Linux Flatpak manifests and launcher wrappers (`GeneralsX`, `GeneralsXZH`, `WorldBuilderX`).
- `references/`: workspace reference directory (`../references/` with GameClient, GameServer).
- `docs/WORKDIR/`: current work docs.
- `docs/HOWTO/`: redirection stubs pointing to the GitHub Wiki (user tutorials, SagePatch config, etc.)
- `logs/`: build/run/debug logs.

## Instruction Context Loading

The `.github/instructions/` files are scoped VS Code hints — they load only when the file path matches.

You MUST load the files below to your context when the file/dir you are working on matches the applyTo column pattern.

The `**` at applyTo means all files, you MUST load it everytime.

| Instruction File | applyTo | Purpose |
|---|---|---|
| [.github/instructions/git-commit.instructions.md](.github/instructions/git-commit.instructions.md) | `**` | Commit/PR message standards |
| [.github/instructions/cpp-conventions.instructions.md](.github/instructions/cpp-conventions.instructions.md) | `**/*.{cpp,h,hpp,c}` | Code style, annotations, platform isolation |
| [.github/instructions/build.instructions.md](.github/instructions/build.instructions.md) | `cmake/**,CMakeLists.txt,CMakePresets.json` | Build presets, DXVK source of truth |
| [.github/instructions/platform-linux.instructions.md](.github/instructions/platform-linux.instructions.md) | `scripts/build/linux/**,scripts/env/docker/**,Core/GeneralsX/CompatLib/**` | Linux build notes |
| [.github/instructions/platform-macos.instructions.md](.github/instructions/platform-macos.instructions.md) | `scripts/build/macos/**` | macOS/DXVK build notes |
| [.github/instructions/docs.instructions.md](.github/instructions/docs.instructions.md) | `**/*.md` | Documentation structure and workflow |
| [.github/instructions/scripts.instructions.md](.github/instructions/scripts.instructions.md) | `scripts/**` | Script organization and naming |
| [.github/instructions/ngmp.instructions.md](.github/instructions/ngmp.instructions.md) | `Core/GeneralsX/Online/**,**/GeneralsOnline/**,**/NextGenMP/**` | NGMP cross-platform multiplayer integration guidelines |
| [.github/instructions/audio-drivers.instructions.md](.github/instructions/audio-drivers.instructions.md) | `Core/GeneralsX/Drivers/Audio/**,Core/GameEngine/Include/Common/GameAudio.h,Core/GeneralsX/Drivers/Video/FFmpeg/Source/FFmpegVideoPlayer.cpp` | Modular audio driver interfaces, isolation, and factory rules |
| [.github/instructions/graphics-drivers.instructions.md](.github/instructions/graphics-drivers.instructions.md) | `Core/GeneralsX/Drivers/Graphics/**,Core/Libraries/Source/WWVegas/WW3D2/dx8wrapper.cpp,Core/GameEngineDevice/Source/W3DDevice/GameClient/W3DDisplay.cpp,GeneralsMD/Code/Main/SDL3Main.cpp,Generals/Code/Main/SDL3Main.cpp,GeneralsMD/Code/Main/WinMain.cpp,Generals/Code/Main/WinMain.cpp` | Modular graphics driver descriptors, isolation, and factory rules |
| [.github/instructions/ai-strategies.instructions.md](.github/instructions/ai-strategies.instructions.md) | `Core/GeneralsX/AI/**,**/GameLogic/AIPlayer.h,**/GameLogic/AISkirmishPlayer.h,**/GameLogic/AI/AIPlayer.cpp,**/GameLogic/AI/AISkirmishPlayer.cpp,Core/GameEngine/Include/GameClient/ChallengeGenerals.h,Core/GameEngine/Source/GameNetwork/GameInfo.cpp` | Modular AI strategy interfaces, descriptor registry, determinism, and save/network rules |
| [.github/instructions/platform-sdl3.instructions.md](.github/instructions/platform-sdl3.instructions.md) | `Core/GeneralsX/Platform/**,Core/GameEngineDevice/Source/W3DDevice/GameClient/W3DDisplay.cpp,Generals/Code/Main/SDL3Main.cpp,GeneralsMD/Code/Main/SDL3Main.cpp,Generals/Code/Main/WinMain.cpp,GeneralsMD/Code/Main/WinMain.cpp,Generals/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DGameClient.h,GeneralsMD/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DGameClient.h` | Modular SDL3 platform facade, isolation rules, and canonical `TheSDL3Window` ownership |
| [.github/instructions/video-drivers.instructions.md](.github/instructions/video-drivers.instructions.md) | `Core/GeneralsX/Drivers/Video/**,Generals/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DGameClient.h,GeneralsMD/Code/GameEngineDevice/Include/W3DDevice/GameClient/W3DGameClient.h` | Modular video driver factory, FFmpeg backend, and isolation rules |
| [.github/instructions/generalsx-modules.instructions.md](.github/instructions/generalsx-modules.instructions.md) | `Core/GeneralsX/CompatLib/**,Core/GeneralsX/UI/**,Core/GeneralsX/Services/**,Core/GeneralsX/Diagnostics/**` | Shared Core/GeneralsX utility modules (CompatLib Win64 isolation, unified UI, UpdateChecker, DeepCRC) |

Update this table when instruction files are added, removed, or renamed.
