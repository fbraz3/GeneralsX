# Command Line Parameters

Common command line parameters for `GeneralsX` (Generals) and `GeneralsXZH` (Zero Hour).

## Window & Display

| Parameter | Description | Example |
|-----------|-------------|---------|
| `-win` | Forces windowed mode | `./GeneralsXZH -win` |
| `-fullscreen` | Forces fullscreen mode | `./GeneralsXZH -fullscreen` |
| `-xres <width>` | Sets horizontal resolution | `./GeneralsXZH -xres 1920` |
| `-yres <height>` | Sets vertical resolution | `./GeneralsXZH -yres 1080` |

## Development & Testing

| Parameter | Description | Example |
|-----------|-------------|---------|
| `-noshellmap` | Disables the shell map (skip intro) | `./GeneralsXZH -noshellmap` |
| `-quickstart` | Quick launch (skip movies + shell) | `./GeneralsXZH -quickstart` |
| `-debug` | Enable debug mode | `./GeneralsXZH -debug` |
| `-logToCon` | Enables legacy debug-log console routing (`DEBUG_LOG`). **Debug builds only** (`ALLOW_DEBUG_UTILS` / `RTS_BUILD_OPTION_DEBUG=ON`); ignored in release builds. | `./GeneralsXZH -logToCon` |

## Mods & Content

| Parameter | Description | Example |
|-----------|-------------|---------|
| `-mod <path>` | Loads a mod from directory or .big file | `./GeneralsXZH -mod /path/to/mod.big` |

## Replay & Multiplayer

| Parameter | Description | Example |
|-----------|-------------|---------|
| `-replay <file>` | Play at the recorded simulation rate. Repeat to play several files in sequence. | `./GeneralsXZH -replay match.rep` |
| `-jobs <count>` | Number of parallel replay jobs | `./GeneralsXZH -jobs 4 -replay *.rep` |
| `-headless` | Run without graphics (replay testing) | `./GeneralsXZH -headless -replay *.rep` |

## Common Combinations

### Quick Testing
```bash
./GeneralsXZH -win -noshellmap
```
Launch in windowed mode, skip intro.

### Replay Compatibility Testing
```bash
./GeneralsXZH -jobs 4 -headless -replay subfolder/*.rep
```
Test multiple replays in parallel without graphics (requires optimized VC6 build with `RTS_BUILD_OPTION_DEBUG=OFF`).

### High Resolution Testing
```bash
./GeneralsXZH -win -xres 2560 -yres 1440
```
Test in windowed mode at 1440p resolution.

## Ultrawide Camera (Hor+) and UI

On displays wider than 16:9 the tactical camera can keep the 16:9 vertical field of view and widen the horizontal field of view instead, and menus and the HUD can be laid out in a centred 16:9 rect. Both are off by default. They are settings, not command-line flags, and can be changed in the GeneralsX menu (main menu) or here:

| `Options.ini` key | Environment override | Default | Description |
|-------------------|----------------------|---------|-------------|
| `UltrawideHorPlus = yes/no` | `GENERALSX_ULTRAWIDE_HORPLUS=1/0` | `no` | Turns Hor+ on or off. Off keeps the fixed 50 degree horizontal field of view with aspect-scaled camera height. |
| `UltrawideMaxHorizontalFOV = <degrees>` | `GENERALSX_ULTRAWIDE_MAX_HFOV=<degrees>` | `70` | Upper limit for the widened horizontal field of view (50 to 170). Past the limit the remaining width is covered by camera height. |
| `UltrawideUI = yes/no` | `GENERALSX_ULTRAWIDE_UI=1/0` | `no` | Lays out menus and the HUD in a centred 16:9 rect on wider displays instead of stretching them. Read at startup; a change in the menu applies after a restart. |

```bash
GENERALSX_ULTRAWIDE_HORPLUS=1 GENERALSX_ULTRAWIDE_MAX_HFOV=120 ./GeneralsXZH -win -xres 5120 -yres 1440
```
Runs 32:9 with Hor+ and without an effective limit (86 degree horizontal field of view).

## LAN Lobby over VPN Tunnels (WireGuard, Tailscale)

The LAN lobby finds players and hosted games with UDP broadcasts. Layer 3 tunnels such as WireGuard and Tailscale carry unicast packets only, so a player reached through such a tunnel does not show up in the lobby, although Direct Connect by IP works. List the tunnel addresses of the other players as discovery peers and the game also sends its lobby packets to each of them directly. This is a setting, not a command-line flag:

| `Options.ini` key | Environment override | Default | Description |
|-------------------|----------------------|---------|-------------|
| `LANDiscoveryPeers = <ip> <ip> ...` | `GENERALSX_LAN_PEERS="<ip> <ip> ..."` | empty | Up to 16 IPv4 addresses separated by spaces, commas or semicolons. Read every time the LAN lobby or the Direct Connect menu opens. Host names, ports and CIDR ranges are not accepted. |

```bash
GENERALSX_LAN_PEERS="10.8.0.2 10.8.0.3" ./GeneralsXZH -win
```
Shows the lobby players and hosted games at `10.8.0.2` and `10.8.0.3` in the LAN lobby.

- Every player selects the tunnel address as the LAN IP in the options menu, as for Direct Connect. That is the address the others join at. On Linux and macOS, a point-to-point tunnel address with a `/32` netmask is not offered in that list, and on macOS `utun` interfaces are never offered. Setups that need these addresses are not supported by this option.
- A hosted game and the lobby player list show up as soon as one of the two players lists the other, and the game can be joined. Lobby chat only reaches the players on the sender's own list, so both sides list each other to chat both ways.
- List only players who are not on the same local network. A peer that also receives the broadcasts gets every lobby packet twice and sees lobby chat lines twice.
- The tunnel has to pass UDP port 8086 (lobby) and the game ports between the players, as for Direct Connect.

## Rendering Diagnostic Environment Variables

These environment variables disable specific GPU fast paths at startup for troubleshooting and A/B comparisons. They are cached when the graphics device initializes and are not live runtime toggles:

| Environment variable | Value | Description |
|----------------------|-------|-------------|
| `GENERALSX_DISABLE_INSTANCING` | `1` | Disables the hardware rigid-mesh instancing fast path (`drawIndexedInstanced()`), falling back to per-object fixed-function draws. |
| `GENERALSX_DISABLE_GPU_PARTICLES` | `1` | Disables the GPU billboard particle expansion fast path (`drawBillboardsInstanced()`), falling back to CPU quad generation. |

## Platform-Specific Notes

### Windows
- Parameters can use `/` or `-` prefix (both work)
- Paths can use backslashes

### Linux
- Must use `-` prefix
- Paths must use forward slashes
- Some parameters may not work until Linux port is complete
- `-logToCon` sets a debug flag, but many Linux diagnostics still require explicit `fprintf(stderr, ...)` instrumentation because `OutputDebugString` paths are stubbed/non-visible on this platform.
- **`-logToCon` is only available in debug builds** (`RTS_BUILD_OPTION_DEBUG=ON` / `ALLOW_DEBUG_UTILS` defined). It is unrecognized and has no effect in release builds.

## Logging Diagnostics Recipe

Use this when investigating runtime behavior (example: skirmish startup flow):

```bash
cd ~/GeneralsX/GeneralsZH
./run.sh -win -logToCon 2>&1 | grep -v "D3DRS_PATCHSEGMENTS" | tee ~/Projects/GeneralsX/logs/manual_run.log
```

Legacy fallback during migration:

```bash
cd ~/GeneralsX/GeneralsMD
./run.sh -win -logToCon 2>&1 | grep -v "D3DRS_PATCHSEGMENTS" | tee ~/Projects/GeneralsX/logs/manual_run.log
```

Then filter the generated log for targeted markers:

```bash
grep -n "SKIRMISH_DIAG\|ScoreScreen\|SkirmishGameOptionsMenu" ~/Projects/GeneralsX/logs/manual_run.log
```

## Source Code Reference

Command line parsing is implemented in:
- `Core/GameEngine/Source/gameclient.cpp` - Client-side parameters
- `GeneralsMD/Code/Main/WinMain.cpp` - Entry point and initial parsing
