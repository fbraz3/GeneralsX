---
applyTo: 'Core/GeneralsX/Online/**,**/GeneralsOnline/**,**/NextGenMP/**'
---

# NGMP Subsystem Implementation Instructions

These instructions govern the Next-Gen Multiplayer (NGMP) client protocol integration into **GeneralsX**. All changes in `GeneralsOnline` and `NextGenMP` components must adhere strictly to these guidelines.

> [!IMPORTANT]
> **GameSpy Online is being discontinued.** NGMP is the sole multiplayer backend going forward. Compatibility with the legacy GameSpy online flow is **NOT a goal** and must NOT block NGMP development. If making NGMP work requires changing or breaking legacy GameSpy online code paths, that is acceptable and expected. Only the following non-online modes must remain fully functional: **Singleplayer campaigns**, **Skirmish vs AI**, and **LAN multiplayer**.

---

## GameSpy Compatibility Policy

| Mode | Required to keep working | Notes |
|---|---|---|
| Singleplayer / Campaign | ✅ Yes | Must not regress |
| Skirmish (vs AI, offline) | ✅ Yes | Must not regress |
| LAN Multiplayer | ✅ Yes | Must not regress |
| GameSpy Online (WOL) | ❌ No | Being discontinued; may be broken by NGMP changes |
| GameSpy P2P auth/serial | ❌ No | Superseded by NGMP auth |

When a piece of legacy UI code is in the critical path for NGMP but also serves the legacy GameSpy online flow:
- **Modify it** to work correctly with NGMP, even if that removes or changes the GameSpy online behavior.
- If a function or callback is **only** called in the GameSpy online context (never touched in singleplayer, skirmish, or LAN), it may be stubbed out, simplified, or removed to unblock NGMP work.
- Prefer **replacing** legacy `TheGameSpy*` queue calls with equivalent NGMP interface calls rather than maintaining both paths in parallel.
- Dummy/blackhole implementations (like dummy message queues) are a **last resort** workaround — prefer proper NGMP replacements whenever feasible.

---

## Golden Constraints

1. **Strict Prohibition of `<windows.h>` & Win32 APIs in NGMP Sources**:
   - Never include `<windows.h>`, `<winsock2.h>`, `<ws2tcpip.h>`, `<wincred.h>`, or `<shellapi.h>` in NGMP networking sources (`Core/GeneralsX/Online/`, `GeneralsOnline/`, `NextGenMP/`). General platform abstraction layers (`Core/Libraries/Source/Platform/`) implementing OS-specific filesystem/font resolution remain separate and must not be confused with NGMP networking sources.
   - Use standard C++ (`<chrono>`, `<thread>`, `<mutex>`), POSIX networking (`<sys/socket.h>`, `<netinet/in.h>`, `<arpa/inet.h>`), or SDL3 primitives (`SDL_GetTicks()`, `SDL_Delay()`, `SDL_GetPrefPath()`).

2. **Platform Layer Isolation**:
   - Low-level network socket and OS calls must reside exclusively in `Core/GameEngineDevice/`.
   - Higher-level network logic under `Core/GeneralsX/Online/NGMP/` must use pure abstract interfaces and cross-platform abstractions.
   - Engine/logic lifecycle hooks go through `Core/GeneralsX/Online/Include/GeneralsX/Online/OnlineLifecycle.h`. Link `corei_gx_online_{public,private}` ONLY into `z_gameengine` (never `corei_gameengine_public`) so `LoadScreen.cpp`/`UserPreferences.cpp` do not pull NGMP into Generals base.
   - Use CMake `nlohmann_json::nlohmann_json` (`#include <nlohmann/json.hpp>`) for JSON serialization — never re-vendor `json.hpp` inside `Core/GeneralsX/Online/`.

3. **Thread Safety & UI Main Thread Separation**:
   - Network callbacks from HTTP/WebSocket/P2P threads **MUST NOT** directly access or mutate UI controls (`GameWindow`, `WOLLobbyMenu`, etc.).
   - Network events must be posted to a thread-safe thread/FIFO queue, consumed strictly on the main render thread during `Shell::update()`.

4. **Credential & Token Storage**:
   - Do NOT use Windows Credential Manager.
   - Save session JWT tokens in an obfuscated local configuration file under the directory provided by `SDL_GetPrefPath("GeneralsX", "GeneralsOnline")`.

5. **Server Endpoint Environment**:
   - Development backend server target: `ws://192.168.1.120:9001/ws` (WebSocket) and `http://192.168.1.120:9001/api` (REST).
   - Server URLs must be configurable via INI/JSON config rather than hardcoded string literals.

6. **Cross-Platform Math & Endianness**:
   - Ensure network packet data serialization handles network byte order (`htons`/`ntohs`, `htonl`/`ntohl`) explicitly to support cross-play between x86_64 Linux and ARM64 macOS.

7. **Reference repositories**:
   - There are two reference repositories for NGMP located at workspace `../references/`, take a look on these to understand the protocol and implementation details:
     1. `../references/GameClient`: The client-side implementation.
     2. `../references/GameServer`: The server-side implementation.

8. **REST API & Routing Conventions (Lessons Learned)**:
   - **Environment/Contract Prefix**: The C# Kestrel backend strictly requires environment and contract version routing. Do **NOT** use `GetServerRESTEndpoint()` directly to build URLs. Always use `NGMP::GetAPIEndpoint("EndpointName")` (e.g. `NGMP::GetAPIEndpoint("Lobbies")`), which appends the required `/env/dev/contract/1/` prefix automatically.
   - **Authorization**: Almost all endpoints require authorization. You must inject the `Authorization: Bearer <token>` HTTP header in all requests (GET, POST, PUT, DELETE). Missing this will result in a `401 Unauthorized` response.
   - **HTTP Methods & Payloads**: Backend endpoints have strict method bindings (`[HttpGet]`, `[HttpPut]`, `[HttpPost]`). For example, creating a lobby requires `PUT /Lobbies`, while joining a lobby requires `PUT /Lobby/{id}`. The JSON payloads must also contain all expected fields (even if default or empty), or the server will reject the request with `400 Bad Request`.

9. **WebSocket Protocol Conventions (Lessons Learned)**:
   - **Message ID Routing**: The backend `WebSocketController` strictly uses integer `msg_id` values to route actions, NOT string action types (e.g., `msg_id: 1` for sending chat, `msg_id: 2` for receiving chat, `msg_id: 4` for member list updates). Always include the correct `msg_id` in sent JSON payloads and use it to parse incoming messages.
   - **Network Rooms (Lobby Registration)**: The backend requires the client to explicitly register into a network room to receive lobby and player updates. When initializing the global lobby chat, you must send `{"msg_id": 3, "room": 0}` (NETWORK_ROOM_CHANGE_ROOM). If you fail to do this, the server considers you in room `-1`, which causes the HTTP `GET /Lobbies` endpoint to return `0 lobbies` (as it filters by your current room) and prevents you from receiving player list updates (`msg_id: 4`).
   - **Heartbeats**: The WebSocket server automatically drops connections if a PING is not received within a timeout window (often 20s). The client must periodically send `{"msg_id": 8}` (ping) at least every 10 seconds to keep the socket alive.
