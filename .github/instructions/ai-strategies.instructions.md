---
applyTo: 'Core/GeneralsX/AI/**,**/GameLogic/AIPlayer.h,**/GameLogic/AISkirmishPlayer.h,**/GameLogic/AI/AIPlayer.cpp,**/GameLogic/AI/AISkirmishPlayer.cpp,Core/GameEngine/Include/GameClient/ChallengeGenerals.h,Core/GameEngine/Source/GameNetwork/GameInfo.cpp'
---

# Modular AI Strategy Architecture (`Core/GeneralsX/AI/`)

All custom GeneralsX AI behaviors live under `Core/GeneralsX/AI/` behind `IAIStrategy` and `AIStrategyDescriptor`. Upstream `Generals/` and `GeneralsMD/` `GameLogic/AI/` files (`AIPlayer.{h,cpp}`, `AISkirmishPlayer.{h,cpp}`) must only hold thin `m_aiStrategy` delegation hooks, and retail AI paths (`m_aiStrategy == nullptr`) must remain untouched for replay CRC parity.

## Directory Layout

```text
Core/GeneralsX/
├── CMakeLists.txt                              # Adds AI subdirectory
└── AI/
    ├── CMakeLists.txt                          # INTERFACE targets: corei_generalsx_ai_{public,private}
    ├── Include/GeneralsX/AI/
    │   ├── AIInfluenceMap.h                    # Per-AI tactical influence grid
    │   ├── AIStrategyFactory.h                 # createStrategy() & legacy default xfer helpers
    │   ├── AIStrategyRegistry.h                # AIStrategyDescriptor, AIGameMode & discovery/UI helpers
    │   └── IAIStrategy.h                       # Pure virtual strategy interface & AIStrategyType enum
    ├── Source/
    │   ├── AIInfluenceMap.cpp                  # Shared across Generals and GeneralsMD
    │   └── AIStrategyFactory.cpp               # Descriptor table, lookups, combo box populator, factory
    └── Maverick/
        ├── CMakeLists.txt                      # Private target: corei_generalsx_ai_maverick_private
        ├── Include/GeneralsX/AI/Maverick/
        │   └── MaverickAIStrategy.h            # Maverick state + getMaverickDescriptor()
        └── Source/
            └── MaverickAIStrategy.cpp          # Maverick AI logic (with #if RTS_ZEROHOUR guards)
```

## Public Contracts

1. **`GeneralsX::AI::IAIStrategy`** (`Core/GeneralsX/AI/Include/GeneralsX/AI/IAIStrategy.h`):
   - Self-contained header (`Lib/BaseType.h`, `Precompiled/CppMacros.h`).
   - `AIStrategyType::{Retail = 0, Maverick = 1}` and `ScienceAction::{Consider, Skip, WaitAndStop}`.
   - `m_aiStrategy == nullptr` represents `Retail` and keeps original `AIPlayer`/`AISkirmishPlayer` behavior intact.
   - `adjustTeamTimer(UnsignedInt cash, ...)` uses `UnsignedInt` to match `Money::countMoney()` without signed overflow on large scripted grants.
2. **`GeneralsX::AI::AIStrategyDescriptor` & Registry** (`Core/GeneralsX/AI/Include/GeneralsX/AI/AIStrategyRegistry.h`):
   - Each compiled strategy exports a static descriptor declaring `type`, `id`, `displayName`, `challengeLabel`, `slotState` (`SlotState`), `wireCode` (`char`), mode flags (`skirmishEnabled`, `lanEnabled`, `onlineEnabled`, `challengeEnabled`, `challengeMapReveal`), and `create()` factory pointer.
   - `getRegisteredAIStrategies()`, `findAIStrategyByType()`, `findAIStrategyById()`, `findAIStrategyBySlotState()`, `findAIStrategyByWireCode()`, `isCustomAISlotState()`, and `populateAIStrategyComboBox()` eliminate hardcoded `SLOT_MAVERICK_AI` / `"Maverick Army"` blocks in menus and lobbies.
3. **`AIStrategyFactory`** (`Core/GeneralsX/AI/Include/GeneralsX/AI/AIStrategyFactory.h`):
   - `createStrategy(type)` instantiates via the descriptor table.
   - `xferDefaultPlayerState()` and `xferDefaultSkirmishState()` consume/emit the default V2/V3 Maverick fields when `m_aiStrategy == nullptr` so legacy saves keep their exact binary layout.

## Dynamic UI, Lobby & Match Setup Integration

- **Skirmish / LAN / Online combo boxes**: `SkirmishGameOptionsMenu.cpp`, `LanGameOptionsMenu.cpp`, and `WOLGameSetupMenu.cpp` (both `Generals` and `GeneralsMD`) call `populateAIStrategyComboBox(comboBox, color, AIGameMode::*)`.
- **Slot labels, tooltips & wire serialization**: `GameInfo.cpp`, `GameInfoWindow.cpp`, `LobbyUtils.cpp`, and `NGMPGame.cpp` query `isCustomAISlotState()`, `findAIStrategyBySlotState()`, and `findAIStrategyByWireCode()`.
- **General's Challenge**: `MainMenu.cpp` (`GeneralsMD`) loops `getRegisteredAIStrategies()` for `challengeEnabled == TRUE`, dynamically creates/stacks difficulty buttons, adjusts panel geometry cleanly on init/shutdown, and sets `TheChallengeGenerals->setAIStrategyType(type)`. `GameLogic.cpp` applies `setAIStrategyType()` and `desc->challengeMapReveal` on enemy computer players.
- **Skirmish startup keys**: `GameLogic.cpp` writes `TheKey_skirmishAIStrategy` (`(Int)desc->type`); `Player.cpp` checks `TheKey_skirmishAIStrategy` first and falls back to legacy `TheKey_skirmishMaverickAI`.

## Mandatory Isolation, Determinism & Persistence Rules

- **`INTERFACE` CMake targets only**: All `Core/GeneralsX/AI/` targets MUST be `INTERFACE` libraries (never `STATIC`), because `Generals` (`g_gameengine`) and `GeneralsMD` (`z_gameengine`) compile shared `.cpp` files separately against different game headers and precompiled headers (`RTS_ZEROHOUR=0` vs `1`). Every `.cpp` must begin with `#include "PreRTS.h"`.
- **Cross-game API parity**: Guard Generals vs Zero Hour API differences inside `Core/GeneralsX/AI/` with `#if RTS_ZEROHOUR` (e.g., `AutoHealBehaviorModuleData` and `AIPlayer::getPlayerSuperweaponValue`).
- **Keep strategy internals private**: `Maverick/Include` is linked only to `corei_generalsx_ai_private`; `corei_generalsx_ai_public` (linked into `corei_gameengine_public`) exposes only `Core/GeneralsX/AI/Include`.
- **Simulation determinism**: Strategy code runs inside `GameLogic` simulation. Always use `WWMath::*` (`WWMath::Div_Safe`, `WWMath::Sqrtf`), `REAL_TO_INT_*`, and `GameLogicRandomValue` — never CRT `libm` transcendental calls or non-deterministic iteration orders.
- **Exception-safe replacement & raw pointer header**: `AIPlayer::setAIStrategy()` must construct the new strategy before deleting `m_aiStrategy` and return `Bool` (`FALSE` without discarding `m_aiStrategy` if a non-Retail factory returns `nullptr`), while keeping `IAIStrategy *m_aiStrategy` as a raw pointer in `AIPlayer.h` for legacy VC6 header compatibility. `AIPlayer::xfer` must throw `SC_INVALID_DATA` if `setAIStrategy()` fails.
- **Savegame (`xfer`) compatibility**: `AIPlayer::xfer` (V4) and `CampaignManager::xfer` (V7) persist the registered `AIStrategyType` ID, validate it via `findAIStrategyByType()` on load (`throw SC_INVALID_DATA` for unknown non-Retail IDs), and preserve V2/V3/V6 Boolean decoders for older saves.
- **Network wire stability**: Never reuse or change existing `SlotState` enum indices (`GameInfo.h`) or `wireCode` characters (`'E'`, `'M'`, `'H'`, `'X'`) for online strategies; NGMP (`generalsx-server`) and peer clients rely on stable slot values.

## Checklist: Adding a New AI Strategy

1. Add a new enumerator to `GeneralsX::AI::AIStrategyType` in `Core/GeneralsX/AI/Include/GeneralsX/AI/IAIStrategy.h`.
2. For selectable Skirmish/LAN/Online strategies, append a new `SlotState` enumerator at the end of `enum SlotState` in `Core/GameEngine/Include/GameNetwork/GameInfo.h` and assign an unused uppercase ASCII letter (`'A'`–`'Z'`) as `wireCode`, excluding the reserved letters `'E'`, `'M'`, `'H'`, `'X'`, and `'O'` (never use punctuation or control characters such as `','`, `';'`, `':'`, `'\n'`, or `'\0'`, which break options parsing in `GameInfo.cpp`). For Challenge-only strategies (`skirmishEnabled`, `lanEnabled`, and `onlineEnabled` all `FALSE`), set `slotState = GeneralsX::AI::kNoAISlotState` (`-1`, excluded from `findAIStrategyBySlotState()`, `isCustomAISlotState()`, and `populateAIStrategyComboBox()`) and `wireCode = '\0'`.
3. Create `Core/GeneralsX/AI/<Name>/{CMakeLists.txt,Include/GeneralsX/AI/<Name>/,Source/}` implementing `IAIStrategy` and exporting `const AIStrategyDescriptor &get<Name>Descriptor()`.
4. Add `add_subdirectory(<Name>)` and link `corei_generalsx_ai_<name>_private` into `corei_generalsx_ai_private` in `Core/GeneralsX/AI/CMakeLists.txt`, then `#include "GeneralsX/AI/<Name>/<Name>AIStrategy.h"` and register `&get<Name>Descriptor()` in `getRegisteredAIStrategies()` inside `Core/GeneralsX/AI/Source/AIStrategyFactory.cpp`.
5. Verify both `z_generals` (`GeneralsXZH`) and `g_generals` (`GeneralsX`) build cleanly, and confirm `AIPlayer::xfer` / `CampaignManager::xfer` round-trip the new strategy ID.
