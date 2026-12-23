---
applyTo: 'Core/GeneralsX/CompatLib/**,Core/GeneralsX/UI/**,Core/GeneralsX/Services/**,Core/GeneralsX/Diagnostics/**'
---

# Shared `Core/GeneralsX/` Utility Modules

These instructions govern the four shared GeneralsX utility modules under `Core/GeneralsX/`.

## 1. `CompatLib` (`Core/GeneralsX/CompatLib/`)

- **Single source of truth**: Maintain all Win32/D3DX8 compatibility shims solely under `Core/GeneralsX/CompatLib/`. Never duplicate `CompatLib` under `Generals/` or `GeneralsMD/`.
- **Windows header isolation (`corei_gx_compatlib_headers`)**: On `WIN32`, expose ONLY `${CMAKE_CURRENT_BINARY_DIR}/compatlib-d3dx8-only` containing `d3dx8.h`, `d3dx8core.h`, `d3dx8math.h`, and `d3dx8tex.h`. Never add `Core/GeneralsX/CompatLib/Include` directly to Windows include paths, or its POSIX `windows.h` shim will shadow the Windows SDK.
- **Target linkage**: `d3dx8` builds as `STATIC` on Win64, macOS, and Linux (requiring `glm::glm` and `WWLib`). `CompatLib` builds as `STATIC` on Unix only.

## 2. `UI` (`Core/GeneralsX/UI/`)

- **Dual-game `INTERFACE` target**: `corei_gx_ui_private` (`INTERFACE`) compiles `Source/GeneralsXMenu.cpp` separately into both `g_gameengine` (`RTS_ZEROHOUR=0`) and `z_gameengine` (`RTS_ZEROHOUR=1`).
- **PCH & parity rules**: `Source/GeneralsXMenu.cpp` must begin with `#include "PreRTS.h"` and guard Zero Hour-only APIs/widgets with `#if RTS_ZEROHOUR`.

## 3. `Services/UpdateChecker` (`Core/GeneralsX/Services/UpdateChecker/`)

- **Public/private split**: Expose only `Include/GeneralsX/Services/UpdateChecker.h` through `corei_gx_services_public` (`INTERFACE`). Keep `Source/UpdateChecker.cpp` and `CURL::libcurl` confined to `corei_gx_services_private` behind `if(SAGE_UPDATE_CHECK)`.
- **Optional build flag**: Keep both games building and linking cleanly when `-DSAGE_UPDATE_CHECK=OFF` — never introduce unguarded `UpdateChecker` or `libcurl` dependencies in game code.

## 4. `Diagnostics/DeepCRC` (`Core/GeneralsX/Diagnostics/DeepCRC/`)

- **Public/private split**: Expose only `Include/GeneralsX/Diagnostics/DeepCRC.h` through `corei_gx_diagnostics_public` (`INTERFACE`). `Source/XferDeepCRC.cpp` and `Source/DeepCRCDumper.cpp` live in `corei_gx_diagnostics_private` and guard active recording with `RTS_BUILD_OPTION_DEEP_CRC`.
- **Dump format lockstep**: Preserve the binary dump format (`VERSION 1.0.0`) in lockstep with `scripts/qa/parse_deep_crc.py`.
- **Determinism & optional build**: Deep CRC tracing must remain strictly read-only with respect to simulation state and must build and link cleanly when `-DRTS_BUILD_OPTION_DEEP_CRC=OFF`.
