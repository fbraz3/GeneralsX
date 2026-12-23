#include "GameNetwork/GeneralsOnline/OnlineServices_Manager.h"
#include "GameNetwork/GeneralsOnline/NGMPGame.h"
#include "GameNetwork/GeneralsOnline/NetworkMesh.h"
#include "GameNetwork/GeneralsOnline/NGMP_Helpers.h"
#include "GameNetwork/GeneralsOnline/ngmp_curl_utils.h"
#include "GameNetwork/GeneralsOnline/NGMPWebSocket.h"
#include "GameNetwork/GeneralsOnline/OnlineServices_LobbyInterface.h"
#include "GameNetwork/GeneralsOnline/OnlineServices_RoomsInterface.h"
#include "GameNetwork/GeneralsOnline/OnlineServices_StatsInterface.h"
#include "GameNetwork/GameSpy/PeerDefs.h"
#include "GameNetwork/GameSpy/StagingRoomGameInfo.h"
#include "GameNetwork/GameSpyOverlay.h"
#include "GameClient/MapUtil.h"
#include "Common/Money.h"
#include "Common/GlobalData.h"
#include "Common/PlayerList.h"
#include <cstdio>
#include <cinttypes>
#include <thread>
#include <curl/curl.h>
#include "GameNetwork/GeneralsOnline/NGMP_json.h"

using json = nlohmann::json;

NGMP_OnlineServicesManager& NGMP_OnlineServicesManager::getInstance() {
    static NGMP_OnlineServicesManager instance;
    return instance;
}

NetworkMesh* NGMP_OnlineServicesManager::GetNetworkMesh() {
    return getInstance().getNetworkMesh();
}

NGMP_OnlineServicesManager::NGMP_OnlineServicesManager() = default;
NGMP_OnlineServicesManager::~NGMP_OnlineServicesManager() {
    shutdown();
    stopReplayWorker();
}

// GeneralsX @bugfix felipebraz 15/12/2026 Identify matchmaking failure events from superseded attempts
bool NGMP_OnlineServicesManager::isStaleMatchmakingEvent(const NGMPEvent& ev) const {
    return ev.type == NGMPEvent::EVENT_MATCHMAKING_MESSAGE &&
           ev.generation != 0 &&
           ev.generation != m_matchmakingGeneration.load();
}

// GeneralsX @bugfix fbraz3 22/12/2026 Drop lobby create/join events whose generation was invalidated by leave (caller holds m_eventMutex)
bool NGMP_OnlineServicesManager::isStaleLobbyEventLocked(const NGMPEvent& ev) const {
    return (ev.type == NGMPEvent::EVENT_LOBBY_CREATED ||
            ev.type == NGMPEvent::EVENT_LOBBY_JOINED ||
            ev.type == NGMPEvent::EVENT_LOBBY_CREATE_FAILED ||
            ev.type == NGMPEvent::EVENT_LOBBY_JOIN_FAILED) &&
           ev.generation != 0 &&
           ev.generation != m_lobbyDetailsGeneration;
}

void NGMP_OnlineServicesManager::postEvent(const NGMPEvent& event) {
    std::lock_guard<std::mutex> lock(m_eventMutex);
    m_eventQueue.push(event);
}

// GeneralsX @bugfix khiziresmars 20/12/2026 Copy lobby details fetched by requestLobbyDetailsAsync into the current lobby (main thread only)
void NGMP_OnlineServicesManager::applyPendingCurrentLobby(const LobbyEntry& details) {
    NGMP_OnlineServices_LobbyInterface* pLobbyInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_LobbyInterface>();
    if (!pLobbyInterface) {
        return;
    }
    LobbyEntry& curLobby = pLobbyInterface->GetCurrentLobby();
    curLobby.lobbyID = details.lobbyID;
    curLobby.match_id = details.match_id;
    curLobby.owner = details.owner;
    curLobby.name = details.name;
    curLobby.map_name = details.map_name;
    curLobby.map_path = details.map_path;
    curLobby.map_official = details.map_official;
    curLobby.starting_cash = details.starting_cash;
    curLobby.limit_superweapons = details.limit_superweapons;
    curLobby.track_stats = details.track_stats;
    curLobby.allow_observers = details.allow_observers;
    curLobby.rng_seed = details.rng_seed;
    curLobby.exe_crc = details.exe_crc;
    curLobby.ini_crc = details.ini_crc;
    curLobby.max_players = details.max_players;
    curLobby.current_players = details.current_players;
    curLobby.members = details.members;
}

void NGMP_OnlineServicesManager::applyPendingLobbyDetails() {
    std::unique_ptr<LobbyEntry> pendingCurrentLobby;
    {
        std::lock_guard<std::mutex> lock(m_eventMutex);
        pendingCurrentLobby = std::move(m_pendingCurrentLobby);
        if (m_hasPendingLobbyPlayers) {
            m_lobbyPlayers = std::move(m_pendingLobbyPlayers);
            m_pendingLobbyPlayers.clear();
            m_hasPendingLobbyPlayers = false;
        }
    }
    if (pendingCurrentLobby) {
        applyPendingCurrentLobby(*pendingCurrentLobby);
    }
}

int64_t NGMP_OnlineServicesManager::invalidatePendingLobbyData() {
    std::lock_guard<std::mutex> lock(m_eventMutex);
    const int64_t previousLobbyId = m_currentLobbyId.load();
    ++m_lobbyDetailsGeneration;
    // Clear the lobby identity now rather than when the DELETE request completes, so WebSocket updates
    // arriving in between do not start new details requests for the lobby we are leaving.
    m_currentLobbyId = -1;
    m_hostUserId = -1;
    m_isLobbyOwner = false;
    m_pendingCurrentLobby.reset();
    m_pendingLobbyPlayers.clear();
    m_hasPendingLobbyPlayers = false;
    return previousLobbyId;
}

void NGMP_OnlineServicesManager::update() {
    std::queue<NGMPEvent> pendingEvents;
    {
        std::lock_guard<std::mutex> lock(m_eventMutex);
        std::swap(pendingEvents, m_eventQueue);
        if (m_hasPendingLobbies) {
            m_lobbies = std::move(m_pendingLobbies);
            m_pendingLobbies.clear();
            m_hasPendingLobbies = false;
        }
    }
    // GeneralsX @bugfix khiziresmars 20/12/2026 Apply lobby data from worker threads here, on the main thread,
    // before the events they posted afterwards are handled.
    applyPendingLobbyDetails();

    std::vector<NGMPEvent> uiEvents;
    while (!pendingEvents.empty()) {
        NGMPEvent ev = pendingEvents.front();
        pendingEvents.pop();

        switch (ev.type) {
            case NGMPEvent::EVENT_AUTH_SUCCESS:
                fprintf(stderr, "[NGMP-MainThread] Event: Auth Success (user=%s id=%lld)\n", m_username.c_str(), (long long)m_userId);
                ClearGSMessageBoxes();
                m_isLoggedIn = true;
                if (TheGameSpyInfo) {
                    TheGameSpyInfo->setLocalName(AsciiString(m_username.c_str()));
                    TheGameSpyInfo->setLocalProfileID(static_cast<Int>(m_userId));
                }
                ensureWebSocketConnected();
                break;
            case NGMPEvent::EVENT_AUTH_FAILURE:
                fprintf(stderr, "[NGMP-MainThread] Event: Auth Failure: %s\n", ev.payload.c_str());
                ClearGSMessageBoxes();
                // GeneralsX @bugfix khiziresmars 20/12/2026 Show the ban notice here, on the main thread, instead of from the login thread
                if (ev.payload == "Account Banned") {
                    GSMessageBoxOk(UnicodeString(L"Account Banned"),
                                   UnicodeString(L"You are banned. You can file an appeal in Discord."),
                                   nullptr);
                } else {
                    GSMessageBoxOk(UnicodeString(L"Login Failed"), UnicodeString(L"Authentication failed or timed out. Please try again."), nullptr);
                }
                break;
            case NGMPEvent::EVENT_AUTH_CANCELLED:
                fprintf(stderr, "[NGMP-MainThread] Event: Auth Cancelled\n");
                ClearGSMessageBoxes();
                break;
            // GeneralsX @feature fbraz3 12/09/2026 Dispatch fallback to browser login on silent auth failure
            case NGMPEvent::EVENT_AUTH_FALLBACK_BROWSER:
                fprintf(stderr, "[NGMP-MainThread] Event: Auth Fallback to Browser\n");
                beginBrowserLogin();
                break;
            case NGMPEvent::EVENT_LOBBY_LIST_UPDATED:
                fprintf(stderr, "[NGMP-MainThread] Event: Lobby list updated (%zu lobbies)\n", m_lobbies.size());
                break;
            case NGMPEvent::EVENT_CHAT_MESSAGE_RECEIVED:
                {
                    fprintf(stderr, "[NGMP-MainThread] Event: Chat msg: %s\n", ev.payload.c_str());
                    UnicodeString uMsg = NGMP::UTF8ToUnicode(ev.payload);
                    NGMP_OnlineServices_LobbyInterface* pLobby = GetInterface<NGMP_OnlineServices_LobbyInterface>();
                    if (pLobby) {
                        pLobby->InvokeChatCallback(uMsg, GameSpyColor[GSCOLOR_DEFAULT]);
                    }
                    NGMP_OnlineServices_RoomsInterface* pRooms = GetInterface<NGMP_OnlineServices_RoomsInterface>();
                    if (pRooms) {
                        pRooms->InvokeChatCallback(uMsg, GameSpyColor[GSCOLOR_DEFAULT]);
                    }
                }
                break;
            case NGMPEvent::EVENT_CHAT_CONNECTED:
                fprintf(stderr, "[NGMP-MainThread] Event: Chat connected\n");
                break;
            case NGMPEvent::EVENT_CHAT_DISCONNECTED:
                fprintf(stderr, "[NGMP-MainThread] Event: Chat disconnected\n");
                break;
            case NGMPEvent::EVENT_MOTD_FETCHED:
                if (TheGameSpyInfo) {
                    TheGameSpyInfo->setMOTD(AsciiString(ev.payload.c_str()));
                }
                break;
            case NGMPEvent::EVENT_OUTCOME_COMMITTED:
                if (TheNGMPGame) {
                    if (ev.payload == "1") {
                        TheNGMPGame->SetHasCommittedOutcome(true);
                    } else {
                        TheNGMPGame->SetCommittingOutcome(false);
                    }
                }
                break;
            case NGMPEvent::EVENT_WEBSOCKET_MESSAGE:
                {
                    try {
                        fprintf(stderr, "[NGMP] EVENT_WEBSOCKET_MESSAGE raw: %s\n", ev.payload.c_str());
                        fflush(stderr);
                        auto jsonMsg = nlohmann::json::parse(ev.payload);
                        if (jsonMsg.contains("msg_id") && jsonMsg["msg_id"].is_number_integer()) {
                            int msgId = jsonMsg["msg_id"].get<int>();
                            
                            // GeneralsX @refactor fbraz3 23/08/2026 Process WebSocket events into UI event queue for main-thread dispatch
                            if (msgId == 4) { // NETWORK_ROOM_MEMBER_LIST_UPDATE
                                if (jsonMsg.contains("members") && jsonMsg["members"].is_array()) {
                                    std::vector<NGMPLobbyPlayer> updatedPlayers;
                                    for (const auto& member : jsonMsg["members"]) {
                                        NGMPLobbyPlayer player;
                                        if (member.contains("UserID") && !member["UserID"].is_null()) {
                                            if (member["UserID"].is_number()) player.id = member["UserID"].get<int64_t>();
                                            else if (member["UserID"].is_string()) player.id = std::stoll(member["UserID"].get<std::string>());
                                        } else if (member.contains("user_id") && !member["user_id"].is_null()) {
                                            if (member["user_id"].is_number()) player.id = member["user_id"].get<int64_t>();
                                            else if (member["user_id"].is_string()) player.id = std::stoll(member["user_id"].get<std::string>());
                                        }

                                        if (member.contains("Name") && member["Name"].is_string()) {
                                            player.name = member["Name"].get<std::string>();
                                        } else if (member.contains("name") && member["name"].is_string()) {
                                            player.name = member["name"].get<std::string>();
                                        } else if (member.contains("display_name") && member["display_name"].is_string()) {
                                            player.name = member["display_name"].get<std::string>();
                                        } else if (member.contains("DisplayName") && member["DisplayName"].is_string()) {
                                            player.name = member["DisplayName"].get<std::string>();
                                        }

                                        if (member.contains("IsAdmin") && member["IsAdmin"].is_boolean()) {
                                            player.isAdmin = member["IsAdmin"].get<bool>();
                                        } else if (member.contains("is_admin") && member["is_admin"].is_boolean()) {
                                            player.isAdmin = member["is_admin"].get<bool>();
                                        }
                                        updatedPlayers.push_back(player);
                                    }
                                    {
                                        std::lock_guard<std::mutex> lock(m_eventMutex);
                                        m_lobbyPlayers = std::move(updatedPlayers);
                                        // GeneralsX @bugfix khiziresmars 20/12/2026 This roster supersedes a REST roster staged
                                        // earlier; otherwise the next update() would put the older roster back.
                                        m_pendingLobbyPlayers.clear();
                                        m_hasPendingLobbyPlayers = false;
                                    }
                                    fprintf(stderr, "[NGMP] Updated lobby player roster (%zu players)\n", m_lobbyPlayers.size());
                                    for (const auto& p : m_lobbyPlayers) {
                                        fprintf(stderr, "  [LobbyPlayer] id=%lld, name='%s', isAdmin=%d\n", (long long)p.id, p.name.c_str(), p.isAdmin);
                                    }
                                    fflush(stderr);

                                    NGMPEvent playersEv;
                                    playersEv.type = NGMPEvent::EVENT_PLAYERS_UPDATED;
                                    uiEvents.push_back(playersEv);
                                }
                            }
                            else if (msgId == 2) { // NETWORK_ROOM_CHAT_FROM_SERVER
                                std::string msgText = "";
                                if (jsonMsg.contains("message") && jsonMsg["message"].is_string()) {
                                    msgText = jsonMsg["message"].get<std::string>();
                                }
                                fprintf(stderr, "[NGMP] Room Chat received: '%s'\n", msgText.c_str());
                                fflush(stderr);

                                NGMPEvent chatEv;
                                chatEv.type = NGMPEvent::EVENT_CHAT_MESSAGE_RECEIVED;
                                chatEv.payload = msgText;
                                uiEvents.push_back(chatEv);
                            }
                            else if (msgId == 6) { // LOBBY_CURRENT_LOBBY_UPDATE
                                fprintf(stderr, "[NGMP] WS msg_id=6 (LOBBY_CURRENT_LOBBY_UPDATE), refreshing lobby %lld\n", (long long)m_currentLobbyId);
                                fflush(stderr);
                                if (m_currentLobbyId >= 0) {
                                    requestLobbyDetailsAsync(m_currentLobbyId);
                                }
                            }
                            else if (msgId == 7) { // NETWORK_ROOM_LOBBY_LIST_UPDATE
                                requestLobbyListAsync();
                                if (m_currentLobbyId >= 0 && !m_isLobbyOwner) {
                                    requestLobbyDetailsAsync(m_currentLobbyId);
                                }
                            }
                            else if (msgId == 11) { // LOBBY_CHAT_FROM_SERVER
                                std::string msgText = "";
                                if (jsonMsg.contains("message") && jsonMsg["message"].is_string()) {
                                    msgText = jsonMsg["message"].get<std::string>();
                                } else if (jsonMsg.contains("Message") && jsonMsg["Message"].is_string()) {
                                    msgText = jsonMsg["Message"].get<std::string>();
                                }
                                fprintf(stderr, "[NGMP] Lobby Chat received: '%s'\n", msgText.c_str());
                                fflush(stderr);

                                NGMPEvent chatEv;
                                chatEv.type = NGMPEvent::EVENT_CHAT_MESSAGE_RECEIVED;
                                chatEv.payload = msgText;
                                uiEvents.push_back(chatEv);
                            }
                            else if (msgId == 13) { // START_GAME
                                // GeneralsX @feature fbraz3 27/08/2026 Dispatch START_GAME to UI thread for simultaneous launch
                                fprintf(stderr, "[NGMP] WS msg_id=13 (START_GAME): received, dispatching game start event\n");
                                fflush(stderr);

                                NGMPEvent startEv;
                                startEv.type = NGMPEvent::EVENT_GAME_START;
                                uiEvents.push_back(startEv);
                            }
                            else if (msgId == 12 || msgId == 16) { // NETWORK_SIGNAL
                                if (m_pNetworkMesh) {
                                    std::vector<uint8_t> signalBytes;
                                    if (jsonMsg.contains("signal")) {
                                        const auto& sig = jsonMsg["signal"];
                                        if (sig.is_binary()) {
                                            const auto& bin = sig.get_binary();
                                            signalBytes.assign(bin.begin(), bin.end());
                                        } else if (sig.is_object() && sig.contains("bytes") && sig["bytes"].is_array()) {
                                            for (const auto& b : sig["bytes"]) {
                                                if (b.is_number()) signalBytes.push_back(b.get<uint8_t>());
                                            }
                                        } else if (sig.is_array()) {
                                            for (const auto& b : sig) {
                                                if (b.is_number()) signalBytes.push_back(b.get<uint8_t>());
                                            }
                                        }
                                    } else if (jsonMsg.contains("payload") && jsonMsg["payload"].is_array()) {
                                        for (const auto& b : jsonMsg["payload"]) {
                                            if (b.is_number()) signalBytes.push_back(b.get<uint8_t>());
                                        }
                                    }
                                    if (!signalBytes.empty()) {
                                        m_pNetworkMesh->PushIncomingSignal(signalBytes);
                                    }
                                }
                            }
                            else if (msgId == 17) { // START_SIGNALLING
                                if (m_pNetworkMesh) {
                                    int64_t targetUserId = -1;
                                    uint16_t preferredPort = 0;
                                    if (jsonMsg.contains("target_user_id") && jsonMsg["target_user_id"].is_number()) {
                                        targetUserId = jsonMsg["target_user_id"].get<int64_t>();
                                    } else if (jsonMsg.contains("user_id") && jsonMsg["user_id"].is_number()) {
                                        targetUserId = jsonMsg["user_id"].get<int64_t>();
                                    }
                                    if (jsonMsg.contains("preferred_port") && jsonMsg["preferred_port"].is_number()) {
                                        preferredPort = jsonMsg["preferred_port"].get<uint16_t>();
                                    }
                                    if (targetUserId != -1) {
                                        fprintf(stderr, "[NGMP] START_SIGNALLING for target_user_id=%lld port=%u\n", (long long)targetUserId, preferredPort);
                                        fflush(stderr);
                                        m_pNetworkMesh->StartConnectionSignalling("", targetUserId, preferredPort);
                                    }
                                }
                            }
                            else if (msgId == 18) { // NETWORK_CONNECTION_DISCONNECT_PLAYER
                                int64_t disconnectedUserId = -1;
                                if (jsonMsg.contains("user_id") && jsonMsg["user_id"].is_number()) {
                                    disconnectedUserId = jsonMsg["user_id"].get<int64_t>();
                                }
                                fprintf(stderr, "[NGMP] WS msg_id=18 (NETWORK_CONNECTION_DISCONNECT_PLAYER): user %lld disconnected (host=%lld, me=%lld)\n",
                                    (long long)disconnectedUserId, (long long)m_hostUserId, (long long)m_userId);
                                fflush(stderr);

                                // If the host disconnected and we are a guest in the staging room, exit the lobby immediately
                                if (!m_isLobbyOwner && disconnectedUserId == m_hostUserId && m_currentLobbyId >= 0) {
                                    fprintf(stderr, "[NGMP] Host %lld left the lobby, exiting staging room to custom matches list\n", (long long)disconnectedUserId);
                                    fflush(stderr);
                                    m_currentLobbyId = -1;
                                    m_isLobbyOwner = false;
                                    m_hostUserId = -1;
                                    NGMPEvent leftEv;
                                    leftEv.type = NGMPEvent::EVENT_LOBBY_LEFT;
                                    uiEvents.push_back(leftEv);
                                } else if (m_currentLobbyId >= 0) {
                                    requestLobbyDetailsAsync(m_currentLobbyId);
                                }
                            }
                            else if (msgId == 20) { // MATCHMAKING_ACTION_JOIN_PREARRANGED_LOBBY
                                int64_t lobbyId = -1;
                                if (jsonMsg.contains("lobby_id") && jsonMsg["lobby_id"].is_number()) {
                                    lobbyId = jsonMsg["lobby_id"].get<int64_t>();
                                } else if (jsonMsg.contains("lobbyID") && jsonMsg["lobbyID"].is_number()) {
                                    lobbyId = jsonMsg["lobbyID"].get<int64_t>();
                                }
                                fprintf(stderr, "[NGMP] WS msg_id=20 (MATCHMAKING_ACTION_JOIN_PREARRANGED_LOBBY): joining lobby %lld\n", (long long)lobbyId);
                                fflush(stderr);

                                NGMPEvent matchFoundEv;
                                matchFoundEv.type = NGMPEvent::EVENT_MATCHMAKING_MATCH_FOUND;
                                matchFoundEv.payload = std::to_string(lobbyId);
                                uiEvents.push_back(matchFoundEv);

                                if (lobbyId >= 0) {
                                    joinLobbyAsync(lobbyId, "");
                                }
                            }
                            else if (msgId == 21) { // MATCHMAKING_ACTION_START_GAME
                                fprintf(stderr, "[NGMP] WS msg_id=21 (MATCHMAKING_ACTION_START_GAME): starting matchmaking game\n");
                                fflush(stderr);

                                NGMPEvent startEv;
                                startEv.type = NGMPEvent::EVENT_GAME_START;
                                uiEvents.push_back(startEv);
                            }
                            else if (msgId == 22) { // MATCHMAKING_MESSAGE
                                std::string msgText = "";
                                if (jsonMsg.contains("message") && jsonMsg["message"].is_string()) {
                                    msgText = jsonMsg["message"].get<std::string>();
                                } else if (jsonMsg.contains("Message") && jsonMsg["Message"].is_string()) {
                                    msgText = jsonMsg["Message"].get<std::string>();
                                }
                                fprintf(stderr, "[NGMP] WS msg_id=22 (MATCHMAKING_MESSAGE): '%s'\n", msgText.c_str());
                                fflush(stderr);

                                NGMPEvent mmMsgEv;
                                mmMsgEv.type = NGMPEvent::EVENT_MATCHMAKING_MESSAGE;
                                mmMsgEv.payload = msgText;
                                uiEvents.push_back(mmMsgEv);
                            }
                        }
                    } catch (const std::exception& e) {
                        fprintf(stderr, "[NGMP] Failed to parse WS message (%s): %s\n", e.what(), ev.payload.c_str());
                        fflush(stderr);
                    } catch (...) {
                        fprintf(stderr, "[NGMP] Failed to parse WS message: %s\n", ev.payload.c_str());
                        fflush(stderr);
                    }
                }
                break;
            default:
                break;
        }
        // GeneralsX @bugfix felipebraz 15/12/2026 Drop stale matchmaking failure events before queueing to UI
        if (isStaleMatchmakingEvent(ev)) {
            continue;
        }
        // GeneralsX @bugfix fbraz3 22/12/2026 Drop lobby create/join events invalidated by leave before queueing to UI
        {
            std::lock_guard<std::mutex> lock(m_eventMutex);
            if (isStaleLobbyEventLocked(ev)) {
                continue;
            }
        }
        if (ev.type != NGMPEvent::EVENT_WEBSOCKET_MESSAGE && ev.type != NGMPEvent::EVENT_MOTD_FETCHED) {
            uiEvents.push_back(ev);
        }
    }
    
    if (!uiEvents.empty()) {
        std::lock_guard<std::mutex> lock(m_eventMutex);
        for (const auto& ev : uiEvents) {
            m_uiEventQueue.push(ev);
        }
    }

    // GeneralsX @bugfix fbraz3 22/12/2026 Hold m_eventMutex across mesh creation and TURN credential read
    // so workers storing new credentials cannot race with update().
    if (m_isLoggedIn) {
        std::lock_guard<std::mutex> lock(m_eventMutex);
        if (!m_pNetworkMesh) {
            m_pNetworkMesh = std::make_unique<NetworkMesh>();
            if (!m_turnUsername.empty() && !m_turnToken.empty()) {
                m_pNetworkMesh->SetTURNCredentials(m_turnUsername, m_turnToken);
            }
        }
    }
    if (m_pNetworkMesh) {
        m_pNetworkMesh->Tick();
    }

    // GeneralsX @feature fbraz3 03/10/2026 Periodic match progress telemetry (every 120s)
    if (m_isLoggedIn) {
        NGMP_OnlineServices_LobbyInterface* pLobby = GetInterface<NGMP_OnlineServices_LobbyInterface>();
        uint64_t currentMatchId = pLobby ? pLobby->GetCurrentMatchID() : 0;
        if (currentMatchId > 0 && ThePlayerList && ThePlayerList->getLocalPlayer()) {
            auto now = std::chrono::steady_clock::now();
            if (m_lastMatchProgressMatchId != currentMatchId || m_lastMatchProgressTime == std::chrono::steady_clock::time_point{}) {
                m_lastMatchProgressMatchId = currentMatchId;
                m_lastMatchProgressTime = now;
            } else if (std::chrono::duration_cast<std::chrono::seconds>(now - m_lastMatchProgressTime).count() >= 120) {
                m_lastMatchProgressTime = now;
                NGMP_OnlineServices_StatsInterface* pStats = GetInterface<NGMP_OnlineServices_StatsInterface>();
                if (pStats) {
                    pStats->SendMatchProgress(false);
                }
            }
        } else {
            m_lastMatchProgressTime = {};
            m_lastMatchProgressMatchId = 0;
        }
    } else {
        m_lastMatchProgressTime = {};
        m_lastMatchProgressMatchId = 0;
    }
}

std::vector<NGMPEvent> NGMP_OnlineServicesManager::pollEvents() {
    update();
    
    std::vector<NGMPEvent> events;
    std::lock_guard<std::mutex> lock(m_eventMutex);
    while (!m_uiEventQueue.empty()) {
        // GeneralsX @bugfix felipebraz 15/12/2026 Recheck generation when draining UI queue in case attempt was superseded after update()
        if (!isStaleMatchmakingEvent(m_uiEventQueue.front()) && !isStaleLobbyEventLocked(m_uiEventQueue.front())) {
            events.push_back(m_uiEventQueue.front());
        }
        m_uiEventQueue.pop();
    }
    return events;
}

void NGMP_OnlineServicesManager::requestLobbyListAsync() {
    if (m_lobbyRequestInFlight.exchange(true)) {
        fprintf(stderr, "[NGMP] Lobby request already in flight, ignoring duplicate\n");
        fflush(stderr);
        return;
    }

    if (m_lobbyThread.joinable()) {
        m_lobbyThread.join();
    }

    m_lobbyThread = std::thread([this]() {
        CURL* curl = curl_easy_init();
        if (!curl) {
            m_lobbyRequestInFlight = false;
            return;
        }

        std::string url = NGMP::GetAPIEndpoint("Lobbies");
        NGMP::Internal::CurlResponse response;

        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, "Content-Type: application/json");
        // GeneralsX @bugfix khiziresmars 20/12/2026 Read the session token under m_authMutex; this runs on a worker thread
        // while refreshSessionTokenSync may replace it.
        std::string authHeader = "Authorization: Bearer " + getAuthToken();
        headers = curl_slist_append(headers, authHeader.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
        curl_easy_setopt(curl, CURLOPT_VERBOSE, NGMP::IsDevelopment() ? 1L : 0L);

        if (NGMP::IsDevelopment()) {
            fprintf(stderr, "[NGMP-DEBUG] requestLobbyListAsync sending Token: %s\n", getAuthToken().c_str());
            fflush(stderr);
        }

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res == CURLE_OK && httpCode == 200) {
            try {
                if (NGMP::IsDevelopment()) {
                    fprintf(stderr, "[NGMP-DEBUG] Lobbies JSON: %s\n", response.text.c_str());
                    fflush(stderr);
                }
                auto jsonList = json::parse(response.text);
                std::vector<NGMPLobby> lobbies;
                // GeneralsX @bugfix fbraz3 15/08/2026 Parse PascalCase and camelCase lobby fields from server
                if (jsonList.contains("lobbies") && jsonList["lobbies"].is_array()) {
                    for (const auto& item : jsonList["lobbies"]) {
                        NGMPLobby lobby;
                        if (item.contains("LobbyID") && !item["LobbyID"].is_null()) {
                            lobby.id = item["LobbyID"].is_number() ? item["LobbyID"].get<int64_t>() : std::stoll(item["LobbyID"].get<std::string>());
                        } else if (item.contains("lobbyID") && !item["lobbyID"].is_null()) {
                            lobby.id = item["lobbyID"].is_number() ? item["lobbyID"].get<int64_t>() : std::stoll(item["lobbyID"].get<std::string>());
                        } else if (item.contains("lobby_id") && !item["lobby_id"].is_null()) {
                            lobby.id = item["lobby_id"].is_number() ? item["lobby_id"].get<int64_t>() : std::stoll(item["lobby_id"].get<std::string>());
                        }

                        if (item.contains("Name") && item["Name"].is_string()) {
                            lobby.name = item["Name"].get<std::string>();
                        } else if (item.contains("name") && item["name"].is_string()) {
                            lobby.name = item["name"].get<std::string>();
                        }

                        if (item.contains("MapName") && item["MapName"].is_string()) {
                            lobby.mapName = item["MapName"].get<std::string>();
                        } else if (item.contains("map_name") && item["map_name"].is_string()) {
                            lobby.mapName = item["map_name"].get<std::string>();
                        }

                        if (item.contains("NumCurrentPlayers") && item["NumCurrentPlayers"].is_number()) {
                            lobby.currentPlayers = item["NumCurrentPlayers"].get<int>();
                        } else if (item.contains("current_players") && item["current_players"].is_number()) {
                            lobby.currentPlayers = item["current_players"].get<int>();
                        }

                        if (item.contains("MaxPlayers") && item["MaxPlayers"].is_number()) {
                            lobby.maxPlayers = item["MaxPlayers"].get<int>();
                        } else if (item.contains("max_players") && item["max_players"].is_number()) {
                            lobby.maxPlayers = item["max_players"].get<int>();
                        }

                        if (item.contains("IsPassworded") && item["IsPassworded"].is_boolean()) {
                            lobby.hasPassword = item["IsPassworded"].get<bool>();
                        } else if (item.contains("is_passworded") && item["is_passworded"].is_boolean()) {
                            lobby.hasPassword = item["is_passworded"].get<bool>();
                        } else if (item.contains("has_password") && item["has_password"].is_boolean()) {
                            lobby.hasPassword = item["has_password"].get<bool>();
                        }

                        if (item.contains("AnticheatID") && item["AnticheatID"].is_number()) {
                            lobby.anticheatID = item["AnticheatID"].get<int>();
                        } else if (item.contains("anticheat_id") && item["anticheat_id"].is_number()) {
                            lobby.anticheatID = item["anticheat_id"].get<int>();
                        }
                        lobbies.push_back(lobby);
                    }
                }

                // Swap into member under the event mutex for safe handoff
                {
                    std::lock_guard<std::mutex> lock(m_eventMutex);
                    // GeneralsX @bugfix khiziresmars 20/12/2026 Hand the list to update() instead of replacing m_lobbies while the UI may iterate it
                    m_pendingLobbies = lobbies;
                    m_hasPendingLobbies = true;
                }

                NGMPEvent ev;
                ev.type = NGMPEvent::EVENT_LOBBY_LIST_UPDATED;
                postEvent(ev);
            } catch (const std::exception& e) {
                fprintf(stderr, "[NGMP] Lobby JSON parse exception: %s\n", e.what());
                fflush(stderr);
            }
        } else {
            fprintf(stderr, "[NGMP] Lobby request failed (curl=%d, http=%ld)\n", res, httpCode);
            fflush(stderr);
        }

    m_lobbyRequestInFlight = false;
    });
}

void NGMP_OnlineServicesManager::createLobbyAsync(const std::string& name, const std::string& mapName, const std::string& mapPath, bool isOfficial, int maxPlayers, bool vanillaTeamsOnly, bool trackStats, uint32_t startingCash, bool isPassworded, const std::string& password, bool allowObservers) {
    // GeneralsX @bugfix khiziresmars 20/12/2026 Bind this create to the lobby generation it started in
    const uint64_t requestGeneration = currentLobbyGeneration();
    std::thread([this, name, mapName, mapPath, isOfficial, maxPlayers, vanillaTeamsOnly, trackStats, startingCash, isPassworded, password, allowObservers, requestGeneration]() {
        CURL* curl = curl_easy_init();
        if (!curl) return;

        std::string url = NGMP::GetAPIEndpoint("Lobbies");
        NGMP::Internal::CurlResponse response;

        // Sanitize map path so server's FixMapPathForGame does not duplicate folder prefixes
        std::string sanitizedMapPath = mapPath;
        const char* lastSlash = strrchr(sanitizedMapPath.c_str(), '/');
        if (!lastSlash) lastSlash = strrchr(sanitizedMapPath.c_str(), '\\');
        if (lastSlash) {
            sanitizedMapPath = lastSlash + 1;
        }

        json payload = {
            {"name", name},
            {"map_name", mapName},
            {"map_path", sanitizedMapPath},
            {"map_official", isOfficial},
            {"max_players", maxPlayers},
            {"preferred_port", 0},
            {"vanilla_teams", vanillaTeamsOnly},
            {"track_stats", trackStats},
            {"starting_cash", startingCash},
            {"passworded", isPassworded || !password.empty()},
            {"password", password},
            {"allow_observers", allowObservers},
            {"max_cam_height", 300},
            {"exe_crc", 0},
            {"ini_crc", 0},
            {"anticheat_id", -1}
        };
        std::string payloadStr = payload.dump(-1, ' ', false, json::error_handler_t::replace);

        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, "Content-Type: application/json");
        // GeneralsX @bugfix khiziresmars 20/12/2026 Read the session token under m_authMutex; this runs on a worker thread
        // while refreshSessionTokenSync may replace it.
        std::string authHeader = "Authorization: Bearer " + getAuthToken();
        headers = curl_slist_append(headers, authHeader.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payloadStr.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res == CURLE_OK && (httpCode == 200 || httpCode == 201)) {
            int64_t createdLobbyId = -1;
            std::string turnUsername, turnToken;
            try {
                auto jsonResp = json::parse(response.text);
                if (jsonResp.contains("lobby_id")) {
                    createdLobbyId = jsonResp["lobby_id"].get<int64_t>();
                } else if (jsonResp.contains("LobbyID")) {
                    createdLobbyId = jsonResp["LobbyID"].get<int64_t>();
                }
                if (jsonResp.contains("turn_username") && jsonResp["turn_username"].is_string()) {
                    turnUsername = jsonResp["turn_username"].get<std::string>();
                }
                if (jsonResp.contains("turn_token") && jsonResp["turn_token"].is_string()) {
                    turnToken = jsonResp["turn_token"].get<std::string>();
                }
            } catch (...) {}

            bool stale = false;
            {
                std::lock_guard<std::mutex> lock(m_eventMutex);
                if (requestGeneration != m_lobbyDetailsGeneration) {
                    stale = true;
                } else {
                    m_currentLobbyId = createdLobbyId;
                    m_hostUserId = m_userId;
                    m_isLobbyOwner = true;
                    // GeneralsX @bugfix fbraz3 22/12/2026 Fence TURN credentials and EVENT_LOBBY_CREATED under the same generation check
                    m_turnUsername = turnUsername;
                    m_turnToken = turnToken;
                    if (m_pNetworkMesh && !turnUsername.empty() && !turnToken.empty()) {
                        m_pNetworkMesh->SetTURNCredentials(turnUsername, turnToken);
                    }
                    NGMPEvent ev;
                    ev.type = NGMPEvent::EVENT_LOBBY_CREATED;
                    ev.generation = requestGeneration;
                    m_eventQueue.push(ev);
                }
            }
            if (stale) {
                fprintf(stderr, "[NGMP] Left the lobby screen before lobby %lld was created; leaving it\n", (long long)createdLobbyId);
                fflush(stderr);
                if (createdLobbyId >= 0) {
                    updateLobbyLeave(createdLobbyId);
                }
                return;
            }

            if (createdLobbyId >= 0) {
                requestLobbyDetailsForGeneration(createdLobbyId, requestGeneration);
            }
            requestLobbyListAsync();
        } else {
            fprintf(stderr, "[NGMP] Create lobby failed (curl=%d, http=%ld, resp=%s)\n", res, httpCode, response.text.c_str());
            fflush(stderr);
            NGMPEvent ev;
            ev.type = NGMPEvent::EVENT_LOBBY_CREATE_FAILED;
            ev.generation = requestGeneration;
            postEvent(ev);
        }
    }).detach();
}

void NGMP_OnlineServicesManager::joinLobbyAsync(int64_t lobbyId, const std::string& password) {
    // GeneralsX @bugfix khiziresmars 20/12/2026 Bind this join to the lobby generation it started in
    const uint64_t requestGeneration = currentLobbyGeneration();
    std::thread([this, lobbyId, password, requestGeneration]() {
        CURL* curl = curl_easy_init();
        if (!curl) return;

        std::string url = NGMP::GetAPIEndpoint(("Lobby/" + std::to_string(lobbyId)).c_str());
        NGMP::Internal::CurlResponse response;

        int targetAnticheatId = -1;
        {
            std::lock_guard<std::mutex> lock(m_eventMutex);
            for (const auto& l : m_lobbies) {
                if (l.id == lobbyId) {
                    targetAnticheatId = l.anticheatID;
                    break;
                }
            }
        }

        json payload = {
            {"preferred_port", 0},
            {"anticheat_id", targetAnticheatId},
            {"has_map", true}
        };
        if (!password.empty()) {
            payload["password"] = password;
        }
        std::string payloadStr = payload.dump(-1, ' ', false, json::error_handler_t::replace);

        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, "Content-Type: application/json");
        // GeneralsX @bugfix khiziresmars 20/12/2026 Read the session token under m_authMutex; this runs on a worker thread
        // while refreshSessionTokenSync may replace it.
        std::string authHeader = "Authorization: Bearer " + getAuthToken();
        headers = curl_slist_append(headers, authHeader.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payloadStr.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res == CURLE_OK && (httpCode == 200 || httpCode == 201)) {
            std::string turnUsername, turnToken;
            try {
                auto jsonResp = json::parse(response.text);
                if (jsonResp.contains("turn_username") && jsonResp["turn_username"].is_string()) {
                    turnUsername = jsonResp["turn_username"].get<std::string>();
                }
                if (jsonResp.contains("turn_token") && jsonResp["turn_token"].is_string()) {
                    turnToken = jsonResp["turn_token"].get<std::string>();
                }
            } catch (...) {}

            bool stale = false;
            {
                std::lock_guard<std::mutex> lock(m_eventMutex);
                if (requestGeneration != m_lobbyDetailsGeneration) {
                    stale = true;
                } else {
                    m_currentLobbyId = lobbyId;
                    m_hostUserId = -1;
                    m_isLobbyOwner = false;
                    // GeneralsX @bugfix fbraz3 22/12/2026 Fence TURN credentials and EVENT_LOBBY_JOINED under the same generation check
                    m_turnUsername = turnUsername;
                    m_turnToken = turnToken;
                    if (m_pNetworkMesh && !turnUsername.empty() && !turnToken.empty()) {
                        m_pNetworkMesh->SetTURNCredentials(turnUsername, turnToken);
                    }
                    NGMPEvent ev;
                    ev.type = NGMPEvent::EVENT_LOBBY_JOINED;
                    ev.generation = requestGeneration;
                    m_eventQueue.push(ev);
                }
            }
            if (stale) {
                fprintf(stderr, "[NGMP] Left before joining lobby %lld completed; leaving it\n", (long long)lobbyId);
                fflush(stderr);
                updateLobbyLeave(lobbyId);
                return;
            }

            requestLobbyDetailsForGeneration(lobbyId, requestGeneration);
            requestLobbyListAsync();
        } else {
            fprintf(stderr, "[NGMP] Join lobby failed (curl=%d, http=%ld, resp=%s)\n", res, httpCode, response.text.c_str());
            fflush(stderr);
            NGMPEvent ev;
            ev.type = NGMPEvent::EVENT_LOBBY_JOIN_FAILED;
            ev.generation = requestGeneration;
            postEvent(ev);
        }
    }).detach();
}

void NGMP_OnlineServicesManager::requestLobbyDetailsAsync(int64_t lobbyId) {
    // GeneralsX @bugfix khiziresmars 20/12/2026 Pick the lobby and its generation together, under the lock
    // that leave uses, so a request can never pair a departed lobby with the post-leave generation.
    int64_t targetId = -1;
    uint64_t requestGeneration = 0;
    {
        std::lock_guard<std::mutex> lock(m_eventMutex);
        targetId = (lobbyId >= 0) ? lobbyId : m_currentLobbyId.load();
        requestGeneration = m_lobbyDetailsGeneration;
    }
    requestLobbyDetailsForGeneration(targetId, requestGeneration);
}

uint64_t NGMP_OnlineServicesManager::currentLobbyGeneration() {
    std::lock_guard<std::mutex> lock(m_eventMutex);
    return m_lobbyDetailsGeneration;
}

void NGMP_OnlineServicesManager::requestLobbyDetailsForGeneration(int64_t targetId, uint64_t requestGeneration) {
    if (targetId < 0) return;

    std::thread([this, targetId, requestGeneration]() {
        CURL* curl = curl_easy_init();
        if (!curl) return;

        std::string url = NGMP::GetAPIEndpoint(("Lobby/" + std::to_string(targetId)).c_str());
        NGMP::Internal::CurlResponse response;

        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, "Content-Type: application/json");
        // GeneralsX @bugfix khiziresmars 20/12/2026 Read the session token under m_authMutex; this runs on a worker thread
        // while refreshSessionTokenSync may replace it.
        std::string authHeader = "Authorization: Bearer " + getAuthToken();
        headers = curl_slist_append(headers, authHeader.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res == CURLE_OK && httpCode == 200) {
            try {
                auto jsonRoot = json::parse(response.text);
                auto lobbyIter = jsonRoot.contains("lobby") ? jsonRoot["lobby"] : (jsonRoot.contains("Lobby") ? jsonRoot["Lobby"] : jsonRoot);

                int64_t ownerId = lobbyIter.value("Owner", lobbyIter.value("owner", int64_t(-1)));
                std::string mapName = lobbyIter.value("MapName", lobbyIter.value("map_name", ""));
                std::string mapPath = lobbyIter.value("MapPath", lobbyIter.value("map_path", ""));
                int startingCash = lobbyIter.value("StartingCash", lobbyIter.value("starting_cash", 10000));
                bool limitSuperweapons = lobbyIter.value("IsLimitSuperweapons", lobbyIter.value("is_limit_superweapons", false));
                bool allowObservers = lobbyIter.value("AllowObservers", lobbyIter.value("allow_observers", true));

                const int64_t previousHostUserId = m_hostUserId.load();
                bool bHostMigrated = (previousHostUserId > 0 && ownerId != previousHostUserId);

                int localSlotIndex = -1;
                std::vector<NGMPLobbyPlayer> updatedLobbyPlayers;


                std::vector<LobbyMemberEntry> lobbyMembers;

                // Populate members
                auto membersIter = lobbyIter.contains("Members") ? lobbyIter["Members"] : (lobbyIter.contains("members") ? lobbyIter["members"] : json::array());
                if (membersIter.is_array()) {
                    for (const auto& member : membersIter) {
                        int64_t memberUserId = member.value("UserID", member.value("user_id", int64_t(-1)));
                        int slotIdx = member.value("SlotIndex", member.value("slot_index", -1));
                        int slotState = member.value("SlotState", member.value("slot_state", 0));
                        std::string dispName = member.value("DisplayName", member.value("display_name", ""));
                        int side = member.value("Side", member.value("side", -1));
                        int color = member.value("Color", member.value("color", -1));
                        int team = member.value("Team", member.value("team", -1));
                        int startPos = member.value("StartingPosition", member.value("starting_position", member.value("start_pos", member.value("startpos", member.value("StartPos", -1)))));
                        bool hasMap = member.value("HasMap", member.value("has_map", true));
                        bool isReady = member.value("IsReady", member.value("is_ready", false));

                        if (memberUserId == m_userId && slotIdx >= 0) {
                            localSlotIndex = slotIdx;
                        }

                        if (memberUserId > 0 && !dispName.empty()) {
                            NGMPLobbyPlayer lp;
                            lp.id = memberUserId;
                            lp.name = dispName;
                            lp.isAdmin = (memberUserId == ownerId);
                            updatedLobbyPlayers.push_back(lp);
                        }

                        LobbyMemberEntry lme;
                        lme.user_id = memberUserId;
                        lme.display_name = dispName;
                        lme.side = side;
                        lme.color = color;
                        lme.team = team;
                        lme.startpos = startPos;
                        lme.has_map = hasMap;
                        lme.m_bIsReady = isReady;
                        lme.m_SlotState = static_cast<uint16_t>(slotState);
                        lme.m_SlotIndex = (slotIdx >= 0) ? static_cast<uint16_t>(slotIdx) : static_cast<uint16_t>(9999);
                        lobbyMembers.push_back(lme);

                    }
                }

                // Update NGMP LobbyInterface current lobby cache and roster under mutex
                {
                    // GeneralsX @bugfix khiziresmars 20/12/2026 Parse into a copy; update() copies it into the current lobby on the main thread
                    std::unique_ptr<LobbyEntry> parsedLobby(new LobbyEntry());
                    {
                        LobbyEntry& curLobby = *parsedLobby;
                        curLobby.lobbyID = targetId;
                        curLobby.match_id = lobbyIter.value("MatchID", lobbyIter.value("match_id", uint64_t(0)));
                        curLobby.owner = ownerId;
                        curLobby.name = lobbyIter.value("Name", lobbyIter.value("name", ""));
                        curLobby.map_name = mapName;
                        curLobby.map_path = mapPath;
                        curLobby.map_official = lobbyIter.value("IsMapOfficial", lobbyIter.value("is_map_official", true));
                        curLobby.starting_cash = startingCash;
                        curLobby.limit_superweapons = limitSuperweapons;
                        curLobby.track_stats = lobbyIter.value("IsTrackingStats", lobbyIter.value("is_tracking_stats", true));
                        curLobby.allow_observers = allowObservers;
                        curLobby.rng_seed = lobbyIter.value("RNGSeed", lobbyIter.value("rng_seed", 0));
                        curLobby.exe_crc = lobbyIter.value("ExeCRC", lobbyIter.value("exe_crc", 0));
                        curLobby.ini_crc = lobbyIter.value("IniCRC", lobbyIter.value("ini_crc", 0));
                        curLobby.max_players = lobbyIter.value("MaxPlayers", lobbyIter.value("max_players", 8));
                        curLobby.current_players = lobbyIter.value("NumCurrentPlayers", lobbyIter.value("num_current_players", 1));
                        curLobby.members = std::move(lobbyMembers);
                    }

                    std::lock_guard<std::mutex> lock(m_eventMutex);
                    if (requestGeneration != m_lobbyDetailsGeneration) {
                        // The player left the lobby while this request was in flight; do not restore it.
                        return;
                    }
                    // GeneralsX @bugfix khiziresmars 20/12/2026 Set the lobby identity only after the generation check
                    // (and under the same lock as invalidatePendingLobbyData), so a stale response cannot restore it.
                    m_hostUserId = ownerId;
                    m_currentLobbyId = targetId;
                    m_isLobbyOwner = (ownerId == m_userId);
                    m_pendingCurrentLobby = std::move(parsedLobby);
                    if (!updatedLobbyPlayers.empty()) {
                        m_pendingLobbyPlayers = std::move(updatedLobbyPlayers);
                        m_hasPendingLobbyPlayers = true;
                    }
                }

                // If guest is no longer part of the lobby members list, trigger lobby exit
                bool removedFromLobby = false;
                {
                    std::lock_guard<std::mutex> lock(m_eventMutex);
                    if (requestGeneration == m_lobbyDetailsGeneration && !m_isLobbyOwner && localSlotIndex < 0 && m_currentLobbyId == targetId) {
                        m_currentLobbyId = -1;
                        removedFromLobby = true;
                    }
                }
                if (removedFromLobby) {
                    fprintf(stderr, "[NGMP] Local player %lld no longer in lobby %lld members roster\n",
                        (long long)m_userId, (long long)targetId);
                    fflush(stderr);
                    NGMPEvent leftEv;
                    leftEv.type = NGMPEvent::EVENT_LOBBY_LEFT;
                    postEvent(leftEv);
                    return;
                }

                fprintf(stderr, "[NGMP] Synchronized staging room with Lobby %lld (map=%s, cash=%d, superweapons=%d, isOwner=%d, localSlot=%d)\n",
                    (long long)targetId, mapName.c_str(), startingCash, limitSuperweapons, m_isLobbyOwner ? 1 : 0, localSlotIndex);
                fflush(stderr);

                if (bHostMigrated) {
                    fprintf(stderr, "[NGMP] Host migrated to new owner %lld (previous host=%lld)\n",
                        (long long)ownerId, (long long)previousHostUserId);
                    fflush(stderr);
                }

                if (ownerId <= 0) {
                    bool disbanded = false;
                    {
                        std::lock_guard<std::mutex> lock(m_eventMutex);
                        if (requestGeneration == m_lobbyDetailsGeneration) {
                            m_currentLobbyId = -1;
                            m_isLobbyOwner = false;
                            m_hostUserId = -1;
                            disbanded = true;
                        }
                    }
                    if (disbanded) {
                        fprintf(stderr, "[NGMP] Lobby %lld has no valid owner, disbanding staging room\n", (long long)targetId);
                        fflush(stderr);
                        NGMPEvent leftEv;
                        leftEv.type = NGMPEvent::EVENT_LOBBY_LEFT;
                        postEvent(leftEv);
                    }
                    return;
                }

                NGMPEvent ev;
                ev.type = NGMPEvent::EVENT_PLAYERS_UPDATED;
                postEvent(ev);

            } catch (const std::exception& e) {
                fprintf(stderr, "[NGMP] Failed to parse Lobby details (%s): %s\n", e.what(), response.text.c_str());
                fflush(stderr);
            }
        } else {
            fprintf(stderr, "[NGMP] GET Lobby %lld failed (curl=%d, http=%ld)\n", (long long)targetId, res, httpCode);
            fflush(stderr);
            // GeneralsX @bugfix fbraz3 22/12/2026 Check lobby generation before clearing identity or posting EVENT_LOBBY_LEFT on error
            bool lobbyClosed = false;
            {
                std::lock_guard<std::mutex> lock(m_eventMutex);
                if (requestGeneration == m_lobbyDetailsGeneration && !m_isLobbyOwner &&
                    (httpCode == 404 || httpCode == 400 || httpCode == 410)) {
                    // Lobby was closed / host left
                    m_currentLobbyId = -1;
                    lobbyClosed = true;
                }
            }
            if (lobbyClosed) {
                NGMPEvent leftEv;
                leftEv.type = NGMPEvent::EVENT_LOBBY_LEFT;
                postEvent(leftEv);
            }
        }
    }).detach();
}

static void sendLobbyPostUpdate(const std::string& authToken, int64_t lobbyId, const json& payload) {
    if (lobbyId < 0 || authToken.empty()) return;

    std::thread([authToken, lobbyId, payload]() {
        CURL* curl = curl_easy_init();
        if (!curl) return;

        std::string url = NGMP::GetAPIEndpoint(("Lobby/" + std::to_string(lobbyId)).c_str());
        std::string payloadStr = payload.dump(-1, ' ', false, json::error_handler_t::replace);
        NGMP::Internal::CurlResponse response;

        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, "Content-Type: application/json");
        std::string authHeader = "Authorization: Bearer " + authToken;
        headers = curl_slist_append(headers, authHeader.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payloadStr.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res != CURLE_OK || (httpCode != 200 && httpCode != 204)) {
            fprintf(stderr, "[NGMP] Lobby POST update failed (field=%d, curl=%d, http=%ld, resp=%s)\n",
                payload.value("field", -1), res, httpCode, response.text.c_str());
            fflush(stderr);
        }
    }).detach();
}

void NGMP_OnlineServicesManager::updateLobbyMap(const std::string& mapName, const std::string& mapPath, bool isOfficial, int maxPlayers) {
    std::string sanitizedMapPath = mapPath;
    const char* lastSlash = strrchr(sanitizedMapPath.c_str(), '/');
    if (!lastSlash) lastSlash = strrchr(sanitizedMapPath.c_str(), '\\');
    if (lastSlash) {
        sanitizedMapPath = lastSlash + 1;
    }

    json payload = {
        {"field", 0}, // LOBBY_MAP
        {"map", mapName},
        {"map_path", sanitizedMapPath},
        {"map_official", isOfficial},
        {"max_players", maxPlayers}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyStartingCash(int startingCash) {
    json payload = {
        {"field", 5}, // LOBBY_STARTING_CASH
        {"startingcash", (uint32_t)startingCash}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyLimitSuperweapons(bool limitSuperweapons) {
    json payload = {
        {"field", 6}, // LOBBY_LIMIT_SUPERWEAPONS
        {"limit_superweapons", limitSuperweapons}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyMySide(int side, int updatedStartPos) {
    json payload = {
        {"field", 1}, // MY_SIDE
        {"side", side},
        {"start_pos", updatedStartPos >= 0 ? updatedStartPos : 0}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyMyColor(int color) {
    json payload = {
        {"field", 2}, // MY_COLOR
        {"color", color}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyMyStartPos(int startPos) {
    json payload = {
        {"field", 3}, // MY_START_POS
        {"startpos", startPos}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyMyTeam(int team) {
    json payload = {
        {"field", 4}, // MY_TEAM
        {"team", team}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbySlotState(int slotIndex, int slotState) {
    json payload = {
        {"field", 12}, // HOST_ACTION_SET_SLOT_STATE
        {"slot_index", slotIndex},
        {"slot_state", slotState}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyAISide(int slotIndex, int side, int updatedStartPos) {
    json payload = {
        {"field", 13}, // AI_SIDE
        {"slot", slotIndex},
        {"side", side},
        {"start_pos", updatedStartPos}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyAIColor(int slotIndex, int color) {
    json payload = {
        {"field", 14}, // AI_COLOR
        {"slot", slotIndex},
        {"color", color}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyAITeam(int slotIndex, int team) {
    json payload = {
        {"field", 15}, // AI_TEAM
        {"slot", slotIndex},
        {"team", team}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyAIStartPos(int slotIndex, int startPos) {
    json payload = {
        {"field", 16}, // AI_START_POS
        {"slot", slotIndex},
        {"start_pos", startPos}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyHasMap(bool hasMap) {
    json payload = {
        {"field", 8}, // LOCAL_PLAYER_HAS_MAP
        {"has_map", hasMap}
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyForceStart() {
    json payload = {
        {"field", 7} // HOST_ACTION_FORCE_START
    };
    sendLobbyPostUpdate(getAuthToken(), m_currentLobbyId, payload);
}

void NGMP_OnlineServicesManager::updateLobbyLeave(int64_t lobbyId) {
    int64_t targetId = (lobbyId >= 0) ? lobbyId : m_currentLobbyId.load();
    if (targetId < 0 || getAuthToken().empty()) return;

    std::thread([this, targetId]() {
        CURL* curl = curl_easy_init();
        if (!curl) return;

        std::string url = NGMP::GetAPIEndpoint(("Lobby/" + std::to_string(targetId)).c_str());
        NGMP::Internal::CurlResponse response;

        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, "Content-Type: application/json");
        // GeneralsX @bugfix khiziresmars 20/12/2026 Read the session token under m_authMutex; this runs on a worker thread
        // while refreshSessionTokenSync may replace it.
        std::string authHeader = "Authorization: Bearer " + getAuthToken();
        headers = curl_slist_append(headers, authHeader.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res != CURLE_OK || (httpCode != 200 && httpCode != 204)) {
            fprintf(stderr, "[NGMP] Delete lobby failed (curl=%d, http=%ld, resp=%s)\n", res, httpCode, response.text.c_str());
            fflush(stderr);
        }

        // GeneralsX @bugfix khiziresmars 20/12/2026 The identity was already cleared on leave; only clear it here
        // if it still names this lobby, so a lobby joined while the DELETE was in flight is kept.
        int64_t expectedLobbyId = targetId;
        if (m_currentLobbyId.compare_exchange_strong(expectedLobbyId, -1)) {
            m_isLobbyOwner = false;
        }
    }).detach();
}

void NGMP_OnlineServicesManager::requestPlaylistsAsync() {
    if (getAuthToken().empty()) {
        fprintf(stderr, "[NGMP] Cannot request playlists: not authenticated\n");
        fflush(stderr);
        return;
    }

    if (m_playlistsRequestInFlight.exchange(true)) {
        fprintf(stderr, "[NGMP] Playlists request already in flight, ignoring duplicate\n");
        fflush(stderr);
        return;
    }

    if (m_playlistsThread.joinable()) {
        m_playlistsThread.join();
    }

    m_playlistsThread = std::thread([this]() {
        CURL* curl = curl_easy_init();
        if (!curl) {
            m_playlistsRequestInFlight = false;
            return;
        }

        std::string url = NGMP::GetAPIEndpoint("matchmaking/playlists");
        NGMP::Internal::CurlResponse response;

        struct curl_slist* headers = nullptr;
        // GeneralsX @bugfix khiziresmars 20/12/2026 Read the session token under m_authMutex; this runs on a worker thread
        // while refreshSessionTokenSync may replace it.
        std::string authHeader = "Authorization: Bearer " + getAuthToken();
        headers = curl_slist_append(headers, authHeader.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res == CURLE_OK && httpCode == 200) {
            try {
                auto jsonObject = json::parse(response.text);
                std::vector<PlaylistEntry> playlists;
                
                auto parseItem = [](const json& item) -> PlaylistEntry {
                    PlaylistEntry entry;
                    if (item.contains("PlaylistID")) entry.PlaylistID = item["PlaylistID"].get<uint16_t>();
                    else entry.PlaylistID = item.value("playlistID", -1);

                    if (item.contains("Name")) entry.Name = item["Name"].get<std::string>();
                    else entry.Name = item.value("name", "Unknown Playlist");

                    if (item.contains("MinPlayers")) entry.MinPlayers = item["MinPlayers"].get<int>();
                    else entry.MinPlayers = item.value("minPlayers", 2);

                    if (item.contains("DesiredPlayers")) entry.DesiredPlayers = item["DesiredPlayers"].get<int>();
                    else entry.DesiredPlayers = item.value("desiredPlayers", 2);

                    if (item.contains("MinSelectedMaps")) entry.MinSelectedMaps = item["MinSelectedMaps"].get<int>();
                    else entry.MinSelectedMaps = item.value("minSelectedMaps", 1);

                    if (item.contains("AllowTeams")) entry.AllowTeams = item["AllowTeams"].get<bool>();
                    else entry.AllowTeams = item.value("allowTeams", false);

                    if (item.contains("TeamSize")) entry.TeamSize = item["TeamSize"].get<int>();
                    else entry.TeamSize = item.value("teamSize", -1);

                    if (item.contains("AllowArmySelection")) entry.AllowArmySelection = item["AllowArmySelection"].get<bool>();
                    else entry.AllowArmySelection = item.value("allowArmySelection", true);

                    if (item.contains("GracePeriodAtMinPlayersMSec")) entry.GracePeriodAtMinPlayersMSec = item["GracePeriodAtMinPlayersMSec"].get<uint16_t>();
                    else entry.GracePeriodAtMinPlayersMSec = item.value("gracePeriodAtMinPlayersMSec", 0);

                    const auto& mapsNode = item.contains("Maps") ? item["Maps"] : (item.contains("maps") ? item["maps"] : json());
                    if (mapsNode.is_array()) {
                        for (const auto& mapItem : mapsNode) {
                            PlaylistMapEntry mapEntry;
                            if (mapItem.contains("Name")) mapEntry.Name = mapItem["Name"].get<std::string>();
                            else mapEntry.Name = mapItem.value("name", "");

                            if (mapItem.contains("Path")) mapEntry.Path = mapItem["Path"].get<std::string>();
                            else mapEntry.Path = mapItem.value("path", "");

                            if (mapItem.contains("Custom")) mapEntry.Custom = mapItem["Custom"].get<bool>();
                            else mapEntry.Custom = mapItem.value("custom", false);

                            entry.Maps.push_back(mapEntry);
                        }
                    }
                    return entry;
                };

                if (jsonObject.is_object() && jsonObject.contains("playlists")) {
                    for (const auto& item : jsonObject["playlists"]) {
                        playlists.push_back(parseItem(item));
                    }
                } else if (jsonObject.is_array()) {
                    for (const auto& item : jsonObject) {
                        playlists.push_back(parseItem(item));
                    }
                }

                fprintf(stderr, "[NGMP] Playlists fetched successfully: %zu playlists loaded\n", playlists.size());
                for (const auto& pl : playlists) {
                    fprintf(stderr, "  [Playlist] ID=%u Name='%s' Maps=%zu MinMaps=%d\n",
                        pl.PlaylistID, pl.Name.c_str(), pl.Maps.size(), pl.MinSelectedMaps);
                }
                fflush(stderr);

                // Swap into member under the event mutex for safe handoff
                {
                    std::lock_guard<std::mutex> lock(m_eventMutex);
                    m_playlists = std::move(playlists);
                }

                NGMPEvent ev;
                ev.type = NGMPEvent::EVENT_PLAYLISTS_UPDATED;
                postEvent(ev);
            } catch (const std::exception& e) {
                fprintf(stderr, "[NGMP] Playlists JSON parse exception: %s\n", e.what());
                fflush(stderr);
            }
        } else {
            fprintf(stderr, "[NGMP] Playlists request failed (curl=%d, http=%ld)\n", res, httpCode);
            fflush(stderr);
        }

        m_playlistsRequestInFlight = false;
    });
}

void NGMP_OnlineServicesManager::startMatchmakingAsync(uint16_t playlistID, const std::vector<int>& selectedMapIndexes) {
    // GeneralsX @bugfix felipebraz 15/12/2026 Tag each matchmaking attempt so stale failures cannot reset newer searches
    uint64_t attemptGen = ++m_matchmakingGeneration;
    std::thread([this, playlistID, selectedMapIndexes, attemptGen]() {
        // GeneralsX @bugfix felipebraz 15/12/2026 Notify QuickMatch UI when startMatchmakingAsync fails
        auto postMatchmakingFailure = [this, attemptGen](long httpCode) {
            if (m_matchmakingGeneration.load() != attemptGen) {
                return;
            }
            NGMPEvent ev;
            ev.type = NGMPEvent::EVENT_MATCHMAKING_MESSAGE;
            ev.generation = attemptGen;
            if (httpCode > 0) {
                char buf[128];
                snprintf(buf, sizeof(buf), "Failed to start matchmaking (HTTP %ld).", httpCode);
                ev.payload = buf;
            } else {
                ev.payload = "Failed to start matchmaking.";
            }
            postEvent(ev);
        };

        CURL* curl = curl_easy_init();
        if (!curl) {
            fprintf(stderr, "[NGMP] Failed to initialize curl for matchmaking\n");
            fflush(stderr);
            postMatchmakingFailure(0);
            return;
        }

        json payload;
        payload["playlist"] = playlistID;
        payload["maps"] = selectedMapIndexes;
        payload["exe_crc"] = TheGlobalData ? TheGlobalData->m_exeCRC : 0;
        payload["ini_crc"] = TheGlobalData ? TheGlobalData->m_iniCRC : 0;
        payload["anticheat_id"] = -1;

        std::string payloadStr = payload.dump(-1, ' ', false, json::error_handler_t::replace);
        std::string url = NGMP::GetAPIEndpoint("matchmaking");
        NGMP::Internal::CurlResponse response;

        struct curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, "Content-Type: application/json");
        // GeneralsX @bugfix khiziresmars 20/12/2026 Read the session token under m_authMutex; this runs on a worker thread
        // while refreshSessionTokenSync may replace it.
        std::string authHeader = "Authorization: Bearer " + getAuthToken();
        headers = curl_slist_append(headers, authHeader.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payloadStr.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res == CURLE_OK && (httpCode == 200 || httpCode == 201 || httpCode == 204)) {
            fprintf(stderr, "[NGMP] Matchmaking request accepted (http=%ld)\n", httpCode);
            fflush(stderr);
        } else {
            fprintf(stderr, "[NGMP] Failed to start matchmaking (curl=%d, http=%ld)\n", res, httpCode);
            fflush(stderr);
            postMatchmakingFailure(httpCode);
        }
    }).detach();
}

void NGMP_OnlineServicesManager::cancelMatchmakingAsync() {
    // GeneralsX @bugfix felipebraz 15/12/2026 Invalidate in-flight startMatchmakingAsync attempts on cancel
    ++m_matchmakingGeneration;
    std::thread([this]() {
        CURL* curl = curl_easy_init();
        if (!curl) return;

        std::string url = NGMP::GetAPIEndpoint("matchmaking");
        NGMP::Internal::CurlResponse response;

        struct curl_slist* headers = nullptr;
        // GeneralsX @bugfix khiziresmars 20/12/2026 Read the session token under m_authMutex; this runs on a worker thread
        // while refreshSessionTokenSync may replace it.
        std::string authHeader = "Authorization: Bearer " + getAuthToken();
        headers = curl_slist_append(headers, authHeader.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res == CURLE_OK && httpCode == 200) {
            fprintf(stderr, "[NGMP] Matchmaking cancelled successfully\n");
            fflush(stderr);
        } else {
            fprintf(stderr, "[NGMP] Failed to cancel matchmaking (curl=%d, http=%ld)\n", res, httpCode);
            fflush(stderr);
        }
    }).detach();
}

void NGMP_OnlineServicesManager::widenMatchmakingAsync() {
    std::thread([this]() {
        CURL* curl = curl_easy_init();
        if (!curl) return;

        std::string url = NGMP::GetAPIEndpoint("matchmaking/widen");
        NGMP::Internal::CurlResponse response;

        struct curl_slist* headers = nullptr;
        // GeneralsX @bugfix khiziresmars 20/12/2026 Read the session token under m_authMutex; this runs on a worker thread
        // while refreshSessionTokenSync may replace it.
        std::string authHeader = "Authorization: Bearer " + getAuthToken();
        headers = curl_slist_append(headers, authHeader.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "");
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);

        if (res == CURLE_OK && httpCode == 200) {
            fprintf(stderr, "[NGMP] Matchmaking widen search triggered successfully\n");
            fflush(stderr);
        } else {
            fprintf(stderr, "[NGMP] Failed to widen matchmaking search (curl=%d, http=%ld)\n", res, httpCode);
            fflush(stderr);
        }
    }).detach();
}

bool NGMP_OnlineServicesManager::hasGlobalStats() const {
    return m_hasGlobalStats;
}

GlobalStats NGMP_OnlineServicesManager::getGlobalStats() const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_statsMutex));
    return m_globalStats;
}

bool NGMP_OnlineServicesManager::sendChatMessage(const std::string& room, const std::string& message) {
    if (!m_isLoggedIn) {
        fprintf(stderr, "[NGMP] sendChatMessage ignored: not logged in\n");
        fflush(stderr);
        return false;
    }
    if (m_chatSession && m_chatSession->isConnected()) {
        nlohmann::json payload = {
            {"msg_id", 1},
            {"action", false},
            {"message", message}
        };
        fprintf(stderr, "[NGMP] sendChatMessage: sending '%s'\n", message.c_str());
        fflush(stderr);
        return m_chatSession->sendPayload(payload.dump(-1, ' ', false, json::error_handler_t::replace));
    }
    fprintf(stderr, "[NGMP] sendChatMessage called but no active chat session\n");
    fflush(stderr);
    return false;
}

bool NGMP_OnlineServicesManager::ensureWebSocketConnected() {
    if (!m_isLoggedIn || m_wsUri.empty() || getAuthToken().empty()) {
        return false;
    }
    if (m_chatSession && m_chatSession->isConnected()) {
        return true;
    }
    if (!m_chatSession) {
        m_chatSession.reset(new NGMP::NGMPWebSocket());
        m_chatSession->setMessageCallback([this](const std::string& rawJson) {
            NGMPEvent ev;
            ev.type = NGMPEvent::EVENT_WEBSOCKET_MESSAGE;
            ev.payload = rawJson;
            postEvent(ev);
        });
    }
    fprintf(stderr, "[NGMP] Connecting WebSocket session to %s...\n", m_wsUri.c_str());
    fflush(stderr);
    return m_chatSession->connect(m_wsUri, getAuthToken());
}

bool NGMP_OnlineServicesManager::sendRawWebSocketPayload(const std::string& rawPayload) {
    if (!m_isLoggedIn) {
        fprintf(stderr, "[NGMP] sendRawWebSocketPayload ignored: not logged in\n");
        fflush(stderr);
        return false;
    }
    if (!m_chatSession || !m_chatSession->isConnected()) {
        fprintf(stderr, "[NGMP-WebSocket] WS disconnected, attempting reconnect before sending payload...\n");
        fflush(stderr);
        if (!ensureWebSocketConnected()) {
            fprintf(stderr, "[NGMP-WebSocket] Cannot send payload, WS reconnect failed\n");
            fflush(stderr);
            return false;
        }
    }
    fprintf(stderr, "[NGMP] sendRawWebSocketPayload: sending '%s'\n", rawPayload.c_str());
    fflush(stderr);
    return m_chatSession->sendPayload(rawPayload);
}

void NGMP_OnlineServicesManager::changeNetworkRoom(int16_t roomID) {
    if (!m_isLoggedIn) {
        fprintf(stderr, "[NGMP] changeNetworkRoom(%d) ignored: not logged in\n", roomID);
        fflush(stderr);
        return;
    }
    if (!m_chatSession || !m_chatSession->isConnected()) {
        ensureWebSocketConnected();
    }
    if (m_chatSession && m_chatSession->isConnected()) {
        fprintf(stderr, "[NGMP] changeNetworkRoom(%d): sending msg_id=3 (room=%d)\n", roomID, roomID);
        fflush(stderr);
        nlohmann::json payload = {
            {"msg_id", 3}, // NETWORK_ROOM_CHANGE_ROOM
            {"room", roomID}
        };
        m_chatSession->sendPayload(payload.dump(-1, ' ', false, json::error_handler_t::replace));
    } else {
        fprintf(stderr, "[NGMP] changeNetworkRoom(%d): WS chat session not active or not connected\n", roomID);
        fflush(stderr);
    }
}

// GeneralsX @feature fbraz3 04/10/2026 Commit and cache recorded replay file for S3/R2 upload
void NGMP_OnlineServicesManager::commitReplay(const std::string& absoluteReplayPath) {
    if (m_shuttingDown.load()) {
        return;
    }

    NGMP_OnlineServices_LobbyInterface* pLobby = GetInterface<NGMP_OnlineServices_LobbyInterface>();
    uint64_t matchId = pLobby ? pLobby->GetCurrentMatchID() : 0;
    if (matchId == 0) {
        matchId = m_lastMatchProgressMatchId;
    }
    if (matchId == 0) {
        fprintf(stderr, "[NGMP] commitReplay: match ID is unavailable, skipping replay upload\n");
        fflush(stderr);
        return;
    }

    FILE* pFile = fopen(absoluteReplayPath.c_str(), "rb");
    if (!pFile) {
        fprintf(stderr, "[NGMP] commitReplay: failed to open replay file: %s\n", absoluteReplayPath.c_str());
        fflush(stderr);
        return;
    }

    fseek(pFile, 0, SEEK_END);
    long fileSize = ftell(pFile);
    fseek(pFile, 0, SEEK_SET);

    if (fileSize <= 0) {
        fclose(pFile);
        fprintf(stderr, "[NGMP] commitReplay: replay file is empty: %s\n", absoluteReplayPath.c_str());
        fflush(stderr);
        return;
    }

    std::vector<uint8_t> replayData(fileSize);
    size_t readBytes = fread(replayData.data(), 1, fileSize, pFile);
    fclose(pFile);

    if (readBytes != (size_t)fileSize) {
        fprintf(stderr, "[NGMP] commitReplay: failed to read full file (%zu / %ld bytes)\n", readBytes, fileSize);
        fflush(stderr);
        return;
    }

    fprintf(stderr, "[NGMP] commitReplay: cached %zu bytes for match %" PRIu64 "\n", replayData.size(), matchId);
    fflush(stderr);

    std::vector<uint8_t> bytesToUpload;
    std::string targetUrl;

    {
        std::lock_guard<std::mutex> lock(m_replayMutex);
        if (m_shuttingDown.load() || m_replayWorkerStopping.load()) {
            return;
        }
        auto& entry = m_pendingReplayUploads[matchId];
        entry.bytes = std::move(replayData);

        if (!entry.bytes.empty() && !entry.uploadUrl.empty()) {
            bytesToUpload = std::move(entry.bytes);
            targetUrl = std::move(entry.uploadUrl);
            m_pendingReplayUploads.erase(matchId);
        }
    }

    if (!bytesToUpload.empty() && !targetUrl.empty()) {
        dispatchReplayUpload(matchId, std::move(bytesToUpload), std::move(targetUrl));
    }
}

// GeneralsX @feature fbraz3 04/10/2026 Set presigned S3/R2 upload URL received from server outcome response
void NGMP_OnlineServicesManager::setReplayUploadUrl(uint64_t matchId, const std::string& uploadUrl) {
    if (matchId == 0 || uploadUrl.empty() || m_shuttingDown.load()) {
        return;
    }

    fprintf(stderr, "[NGMP] setReplayUploadUrl: received upload URL for match %" PRIu64 "\n", matchId);
    fflush(stderr);

    std::vector<uint8_t> bytesToUpload;
    std::string targetUrl;

    {
        std::lock_guard<std::mutex> lock(m_replayMutex);
        if (m_shuttingDown.load() || m_replayWorkerStopping.load()) {
            return;
        }
        auto& entry = m_pendingReplayUploads[matchId];
        entry.uploadUrl = uploadUrl;

        if (!entry.bytes.empty() && !entry.uploadUrl.empty()) {
            bytesToUpload = std::move(entry.bytes);
            targetUrl = std::move(entry.uploadUrl);
            m_pendingReplayUploads.erase(matchId);
        }
    }

    if (!bytesToUpload.empty() && !targetUrl.empty()) {
        dispatchReplayUpload(matchId, std::move(bytesToUpload), std::move(targetUrl));
    }
}

// GeneralsX @feature fbraz3 04/10/2026 Dispatch asynchronous HTTP PUT of replay buffer to S3/R2
void NGMP_OnlineServicesManager::dispatchReplayUpload(uint64_t matchId, std::vector<uint8_t> bytes, std::string uploadUrl) {
    if (uploadUrl.rfind("https://", 0) != 0) {
        fprintf(stderr, "[NGMP] dispatchReplayUpload: rejected non-HTTPS upload URL: %s\n", uploadUrl.c_str());
        fflush(stderr);
        return;
    }

    if (m_shuttingDown.load()) {
        fprintf(stderr, "[NGMP] dispatchReplayUpload: manager is shutting down, dropping upload for match %" PRIu64 "\n", matchId);
        fflush(stderr);
        return;
    }

    fprintf(stderr, "[NGMP] dispatchReplayUpload: queueing %zu bytes to storage for match %" PRIu64 "...\n", bytes.size(), matchId);
    fflush(stderr);

    {
        std::lock_guard<std::mutex> lock(m_replayMutex);
        if (m_replayWorkerStopping.load() || m_shuttingDown.load()) {
            return;
        }
        m_replayQueue.push({matchId, std::move(bytes), std::move(uploadUrl)});
        if (!m_replayWorkerThread.joinable()) {
            m_replayWorkerThread = std::thread(&NGMP_OnlineServicesManager::replayWorkerLoop, this);
        }
    }
    m_replayQueueCv.notify_one();
}

void NGMP_OnlineServicesManager::replayWorkerLoop() {
    while (true) {
        ReplayUploadTask task;
        {
            std::unique_lock<std::mutex> lock(m_replayMutex);
            m_replayQueueCv.wait(lock, [this]() {
                return m_replayWorkerStopping.load() || !m_replayQueue.empty();
            });

            if (m_replayQueue.empty()) {
                if (m_replayWorkerStopping.load()) {
                    break;
                }
                continue;
            }

            task = std::move(m_replayQueue.front());
            m_replayQueue.pop();
        }

        fprintf(stderr, "[NGMP] replayWorker: uploading %zu bytes for match %" PRIu64 "...\n", task.bytes.size(), task.matchId);
        fflush(stderr);

        for (int attempt = 1; attempt <= 3; ++attempt) {
            if (m_replayWorkerStopping.load() && attempt > 1) {
                break;
            }

            CURL* curl = curl_easy_init();
            if (!curl) {
                fprintf(stderr, "[NGMP] replayWorker: failed to initialize curl (attempt %d)\n", attempt);
                fflush(stderr);
                break;
            }

            struct curl_slist* headers = nullptr;
            headers = curl_slist_append(headers, "Content-Type: application/octet-stream");

            NGMP::Internal::CurlResponse response;
            curl_easy_setopt(curl, CURLOPT_URL, task.uploadUrl.c_str());
#if defined(CURLOPT_PROTOCOLS_STR)
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
#elif defined(CURLOPT_PROTOCOLS) && defined(CURLPROTO_HTTPS)
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
#endif
            curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, (const char*)task.bytes.data());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)task.bytes.size());
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);

            CURLcode res = curl_easy_perform(curl);
            long httpCode = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
            curl_slist_free_all(headers);
            curl_easy_cleanup(curl);

            if (res == CURLE_OK && httpCode >= 200 && httpCode < 300) {
                fprintf(stderr, "[NGMP] replayWorker: SUCCESS for match %" PRIu64 " (attempt %d, HTTP %ld, %zu bytes uploaded)\n", task.matchId, attempt, httpCode, task.bytes.size());
                fflush(stderr);
                break;
            } else {
                fprintf(stderr, "[NGMP] replayWorker: attempt %d failed for match %" PRIu64 " (res=%d, HTTP %ld, body: %s)\n", attempt, task.matchId, (int)res, httpCode, response.text.c_str());
                fflush(stderr);
                if (attempt < 3 && !m_replayWorkerStopping.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
                }
            }
        }
    }
}

void NGMP_OnlineServicesManager::stopReplayWorker() {
    {
        std::lock_guard<std::mutex> lock(m_replayMutex);
        m_replayWorkerStopping = true;
        std::queue<ReplayUploadTask> emptyQueue;
        std::swap(m_replayQueue, emptyQueue);
    }
    m_replayQueueCv.notify_all();
    if (m_replayWorkerThread.joinable()) {
        m_replayWorkerThread.join();
    }
}

