<p align="center">
  <img src="assets/generalsx-zh_icon.png" alt="GeneralsX Logo" width="128" height="128">
</p>

<h1 align="center">GeneralsX</h1>

<p align="center">
  <strong>Play Command & Conquer: Generals & Zero Hour on macOS, Linux, and Windows (with native cross-platform online multiplayer), plus Zero Hour single-player in your browser.</strong>
</p>

<p align="center">
  <a href="https://github.com/fbraz3/GeneralsX/releases"><img src="https://img.shields.io/github/v/release/fbraz3/GeneralsX?include_prereleases&sort=date&display_name=tag&style=flat&label=Release" alt="GitHub Release"></a>
  <a href="https://github.com/fbraz3/GeneralsX/wiki"><img src="https://img.shields.io/badge/Wiki-Documentation-blue.svg" alt="Project Wiki"></a>
  <a href="https://github.com/fbraz3/GeneralsX/actions/workflows/ci.yml"><img src="https://github.com/fbraz3/GeneralsX/actions/workflows/ci.yml/badge.svg?branch=main" alt="GeneralsX CI"></a>
  <a href="https://deepwiki.com/fbraz3/GeneralsGameCode"><img src="assets/badges/ask_deepwiki.svg" alt="Ask DeepWiki"></a>
  
</p>

---

**GeneralsX** lets you run **Command & Conquer: Generals** and **Zero Hour** natively on **macOS, Linux, and Windows**. Built on a modern open-source engine stack, it brings back smooth gameplay, seamless cross-platform online multiplayer, and full compatibility with original campaigns, mods, and replays on modern computers.

## ✨ Highlights

- 🌐 **Cross-Play Online Multiplayer**: Native online matchmaking and lobbies powered by **GeneralsOnline (NGMP)**. Play seamlessly across **macOS, Linux, and Windows** without GameSpy, Hamachi, or VLAN tools.
- 💻 **Native Modern Performance**: Runs natively on **macOS** (Apple Silicon), **Linux** (x86_64), and **Windows**. No legacy 32-bit baggage.
- 🌋 **Modular Modern Graphics**: Replaces the legacy DirectX 8 backend with native **Direct3D 11** (Windows), **Metal** (macOS), **Vulkan** (Linux), and **WebGPU / WebGL2** (browser) drivers, plus runtime-selectable **DXVK**, **OpenGL 3.3**, and **d3d8to9** fallbacks.
- 🔊 **Updated Audio & Video**: Crystal-clear cross-platform audio powered by **MiniAudio** and full video cinematics support via FFmpeg.
- 🎯 **100% Retail Compatibility**: Full support for original singleplayer campaigns, Skirmish vs AI, replays, and community mods.
- 📦 **Generals, Zero Hour & WorldBuilderX**: Play both the base game and the expansion from a unified modern codebase, alongside the cross-platform Qt 6 **WorldBuilderX** map editor.
- 🌍 **Play in Your Browser**: Play **Command & Conquer: Generals Zero Hour** single-player (campaigns and Skirmish vs AI) directly in your browser at **[play.generalsx.org](https://play.generalsx.org/)** (WebAssembly + WebGPU / WebGL2) — no desktop installer required.

---

## 🚀 Getting Started

### 🌍 Play in Your Browser (Zero Hour — Single-Player)
No desktop installer needed — you can play **Command & Conquer: Generals Zero Hour** single-player (campaigns and Skirmish vs AI) directly in your browser via WebAssembly + WebGPU / WebGL2:

* 🎮 **[Play Zero Hour at play.generalsx.org](https://play.generalsx.org/)** – Instant browser play (requires your own original game data files; multiplayer is currently desktop-only)

### Download & Play
Ready-to-run releases are available for macOS, Linux, and Windows:

* 📦 **[Download GeneralsX Releases](https://github.com/fbraz3/GeneralsX/releases)** – Pre-built packages for macOS, Linux, and Windows
* 📖 **[Installation & Game Data Setup Guide](https://github.com/fbraz3/GeneralsX/wiki)**

> *Note: GeneralsX is an engine recreation and requires original game data files from a legitimate copy of Command & Conquer: Generals / Zero Hour (The First Decade, EA App, Steam, or retail CDs).*

### 🌐 Cross-Platform Multiplayer
GeneralsX includes integrated multiplayer powered by **GeneralsOnline**. Players on macOS, Linux, and Windows can host, join lobbies, and battle against each other online with zero network configuration hurdles.

### 📂 Asset Paths & Launcher Workspaces
GeneralsX automatically resolves game assets from multiple sources, preferring complete local workspaces (e.g., [GenHub](https://github.com/community-outpost/GenHub) profiles or portable setups) over the system registry. You can also specify asset paths explicitly:
* **Command-line**: Pass `-assetPath "<path>"` (and `-generalsAssetPath "<path>"` for base Generals data in Zero Hour).
* **Environment variables**: Set `CNC_GENERALS_ZH_PATH` and `CNC_GENERALS_PATH`.
* **Options.ini override**: Add `[Paths]` with `AssetPath = .\` and `GeneralsAssetPath = .\ZH_Generals\`.

See the [Running from a Launcher or Portable Workspace Guide](https://github.com/fbraz3/GeneralsX/wiki/How-to-Install-GeneralsX#running-from-a-launcher-or-portable-workspace) for complete details.

---

## 📱 Ecosystem & Community Ports

The flexibility and modern foundation of GeneralsX have enabled several community-driven ports across mobile and web platforms. Check out our **[Ecosystem & Community Ports discussion](https://github.com/fbraz3/GeneralsX/discussions/436)** to explore highlighted forks and community projects—or share one of your own!

---

## 🛠️ Building from Source

GeneralsX uses CMake with predefined presets for supported platforms:

```bash
# Windows (x64, MSVC + vcpkg)
cmake --preset win64
cmake --build build/win64 --config RelWithDebInfo --target z_generals

# macOS (Apple Silicon)
cmake --preset macos-vulkan
cmake --build build/macos-vulkan --target z_generals

# Linux (x86_64)
cmake --preset linux64-deploy
cmake --build build/linux64-deploy --target z_generals
```

In Generals and Zero Hour, open **GeneralsX > Gameplay > Simulation Rate** to choose
30 or 60 Hz for new single-player games and LAN games you host. Switch between games without
restarting. The setting is independent of the render cap and skirmish game speed.
For normal speed, leave `TickRate` at its default of 30 in `Skirmish.ini` or
`Options.ini`. The skirmish slider controls the rendering limit. Set it to
60 FPS or higher to see the smoother movement at 60 Hz.

New profiles start at 30 Hz. The game keeps the rate saved in `Options.ini`.
If you relied on the 60 Hz build default, select 60 Hz once in Gameplay.

The LAN list shows each room's rate. The match and its replay use the rate
agreed in the room, including through Direct Connect. Your saved preference
stays unchanged.

A 60 Hz room can switch to 30 Hz when it admits a compatible guest who
requests 30 Hz. The countdown stops and players must accept again. The room
stays at 30 Hz until closed. Clients that support this negotiation follow a
60 Hz host even if their own preference is 30 Hz.

Older builds with host rate selection but without fallback support see the
offer as a 30 Hz room. Joining from one of those builds also requests 30 Hz.
An older 60 Hz-only client can join through Direct Connect and locks the room
to 60 Hz. If the offer does not fit, the host advertises a regular 60 Hz room.
Existing compatibility checks still apply, including the executable checksum
in Generals.

GeneralsOnline matches and their recordings use 30 Hz.

The game loads retail 30 Hz and same-edition 60 Hz saves and replays. Each file
selects its own simulation rate without changing the preference for new games.
The load menus show both rates. The game keeps 30 Hz saves and recordings in
`Save` and `Replays`, and 60 Hz files in `60HzSave` and `Replays60Hz`.
If recordings in both folders share a filename, use a full path on the command
line to select one. A bare filename looks in the 30 Hz folder first.
See the [replay verification instructions](Tests/Replays/README.md).

For complete prerequisites, Docker workflows, and packaging guides, check the Wiki:
- 📖 [Building on macOS Guide](https://github.com/fbraz3/GeneralsX/wiki/Building-on-macOS)
- 📖 [Building on Linux Guide](https://github.com/fbraz3/GeneralsX/wiki/Building-on-Linux)

---

## 📜 Project Lineage & Credits

GeneralsX stands on the shoulders of the RTS community and open-source pioneers:

* **[Westwood Studios & EA](https://www.ea.com/)** for creating the Command & Conquer: Generals universe.
* **[TheSuperHackers](https://github.com/TheSuperHackers/GeneralsGameCode)** for foundational code modernization, stability fixes, and upstream preservation.
* **[Fighter19](https://github.com/Fighter19) & [feliwir](https://github.com/feliwir)** for early reference work pioneering SDL3, DXVK, and OpenAL in Zero Hour.

---

## 💖 Support & Contributing

- **[Sponsor on GitHub](https://github.com/sponsors/fbraz3)** – Help fund test hardware, server infrastructure, CI/CD pipelines, and active development.
- **[Contributing Guide](CONTRIBUTING.md)** – Contributions are welcome! Check our issues and pull request guidelines before opening a PR.

---

## 🌟 Star History

<a href="https://www.star-history.com/?repos=fbraz3%2FGeneralsX&type=date&legend=bottom-right">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/chart?repos=fbraz3/GeneralsX&type=date&theme=dark&legend=bottom-right" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/chart?repos=fbraz3/GeneralsX&type=date&legend=bottom-right" />
   <img alt="Star History Chart" src="https://api.star-history.com/chart?repos=fbraz3/GeneralsX&type=date&legend=bottom-right" />
 </picture>
</a>

---

## 📄 License

See the [LICENSE](./LICENSE.md) file for details.  
*EA has not endorsed and does not support this product. Command & Conquer is a trademark of Electronic Arts Inc.*
