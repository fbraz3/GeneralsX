// GeneralsX @feature GeneralsOnline NGMP OnlineServices Manager header
// Thread-safe manager for Next-Gen Multiplayer protocol lifecycle and event dispatching.

#ifndef ONLINE_SERVICES_MANAGER_H
#define ONLINE_SERVICES_MANAGER_H

#include "GameNetwork/GeneralsOnline/NGMPWebSocket.h"
#include "Common/GameDefines.h"
#include "GameNetwork/GameSpy/PersistentStorageThread.h"

#if defined(min)
#undef min
#endif
#if defined(max)
#undef max
#endif

#include <string>
#include <vector>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <memory>
#include <thread>
#include <atomic>
#include <chrono>
#include <unordered_map>
#include <type_traits>

struct LobbyEntry;

class NGMP_OnlineServices_AuthInterface;
class NGMP_OnlineServices_LobbyInterface;
class NGMP_OnlineServices_RoomsInterface;
class NGMP_OnlineServices_StatsInterface;
class NGMP_OnlineServices_SocialInterface;
class NetworkMesh;

struct NGMPEvent {
    enum Type {
        EVENT_NONE,
        EVENT_AUTH_SUCCESS,
        EVENT_AUTH_FAILURE,
        EVENT_AUTH_CANCELLED,
        // GeneralsX @feature fbraz3 12/09/2026 Fallback event to initiate browser OAuth when silent token refresh fails
        EVENT_AUTH_FALLBACK_BROWSER,
        EVENT_LOBBY_LIST_UPDATED,
        EVENT_CHAT_MESSAGE_RECEIVED,
        EVENT_CHAT_CONNECTED,
        EVENT_CHAT_DISCONNECTED,
        EVENT_DISCONNECTED,
        EVENT_GLOBAL_STATS_RECEIVED,
        EVENT_PLAYER_STATS_RECEIVED,
        EVENT_WEBSOCKET_MESSAGE,
        EVENT_PLAYLISTS_UPDATED,
        EVENT_LOBBY_JOINED,
        EVENT_LOBBY_JOIN_FAILED,
        EVENT_LOBBY_CREATED,
        EVENT_LOBBY_CREATE_FAILED,
        EVENT_LOBBY_LEFT,
        EVENT_HOST_MIGRATED,
        EVENT_GAME_START, // GeneralsX @feature fbraz3 27/08/2026 START_GAME broadcast
        EVENT_PLAYERS_UPDATED,
        EVENT_MATCHMAKING_MATCH_FOUND,
        EVENT_MATCHMAKING_MESSAGE,
        EVENT_MOTD_FETCHED,
        EVENT_OUTCOME_COMMITTED
    };

    Type type = EVENT_NONE;
    std::string payload;
    // GeneralsX @bugfix felipebraz 15/12/2026 Track matchmaking attempt generation to drop stale failure events
    uint64_t generation = 0;
};

struct NGMPLobby {
    int64_t id = -1;
    std::string name;
    std::string mapName;
    std::string mapPath;
    bool isOfficial = true;
    int maxPlayers = 8;
    int currentPlayers = 0;
    bool hasPassword = false;
    int anticheatID = -1;
};

struct NGMPLobbyPlayer {
    int64_t id = -1;
    std::string name;
    bool isAdmin = false;
};

struct GlobalStats {
    std::vector<int> wins;
    std::vector<int> matches;
};

struct PlaylistMapEntry {
    std::string Name;
    std::string Path;
    bool Custom = false;
};

struct PlaylistEntry {
    uint16_t PlaylistID = -1;
    std::string Name;
    int MinPlayers = -1;
    int DesiredPlayers = -1;
    int MinSelectedMaps = 0;
    bool AllowTeams = false;
    int TeamSize = -1;
    bool AllowArmySelection = false;
    uint16_t GracePeriodAtMinPlayersMSec = 0;
    std::vector<PlaylistMapEntry> Maps;
};

class WebSocket {
public:
    void SendData_ChangeName(UnicodeString& strNewName);
    void SendData_RoomChatMessage(UnicodeString& msg, bool bIsAction);
    void SendData_FriendMessage(UnicodeString& msg, int64_t target_user_id);
    void SendData_LobbyChatMessage(UnicodeString& msg, bool bIsAction, bool bIsAnnouncement, bool bShowAnnouncementToHost);
    void SendData_JoinNetworkRoom(int roomID);
    void SendData_LeaveNetworkRoom();
    void SendData_MarkReady(bool bReady);
    void SendData_StartGame();
    void SendData_CountdownStarted();
    void SendData_RequestSignalling(int64_t target_user_id);
};

class NGMP_OnlineServicesManager {
public:
    static NGMP_OnlineServicesManager& getInstance();
    static NGMP_OnlineServicesManager* GetInstance() { return &getInstance(); }

    template<typename T>
    static T* GetInterface()
    {
        NGMP_OnlineServicesManager& mgr = getInstance();
        if constexpr (std::is_same_v<T, NGMP_OnlineServices_AuthInterface>)
            return mgr.m_pAuthInterface;
        else if constexpr (std::is_same_v<T, NGMP_OnlineServices_LobbyInterface>)
            return mgr.m_pLobbyInterface;
        else if constexpr (std::is_same_v<T, NGMP_OnlineServices_RoomsInterface>)
            return mgr.m_pRoomInterface;
        else if constexpr (std::is_same_v<T, NGMP_OnlineServices_StatsInterface>)
            return mgr.m_pStatsInterface;
        else if constexpr (std::is_same_v<T, NGMP_OnlineServices_SocialInterface>)
            return mgr.m_pSocialInterface;
        return nullptr;
    }

    static std::shared_ptr<WebSocket> GetWebSocket()
    {
        return getInstance().m_pWebSocketWrapper;
    }

    bool init();
    std::vector<NGMPEvent> pollEvents(); // Main thread UI tick dispatch
    void update(); // Main thread internal state tick
    void Tick() { update(); }

    void shutdown();

    // GeneralsX @feature fbraz3 12/09/2026 Initiate online login flow with persistent token or browser OAuth fallback
    void beginLogin();

    // Browser-based gamecode login flow (macOS/Linux: uses SDL_OpenURL)
    void beginBrowserLogin();
    void cancelBrowserLogin();
    void tickBrowserLogin();
    bool isWaitingBrowserLogin() const { return m_waitingBrowserLogin.load(); }

    // Token-based silent re-login
    void loginWithRefreshToken(const std::string& refreshToken);

    // GeneralsX @feature fbraz3 19/09/2026 Silent synchronous token refresh using saved refresh token
    bool refreshSessionTokenSync(uint32_t knownVersion = 0);
    uint32_t getAuthTokenVersion() const { return m_authTokenVersion.load(); }
    int getOnlinePlayersCount() const { return m_onlinePlayersCount.load(); }

    void logout();
    void endSession();
    bool ensureWebSocketConnected();

    // Async lobby fetch — result delivered via EVENT_LOBBY_LIST_UPDATED
    void requestLobbyListAsync();
    void createLobbyAsync(const std::string& name, const std::string& mapName, const std::string& mapPath, bool isOfficial = true, int maxPlayers = 8, bool vanillaTeamsOnly = false, bool trackStats = false, uint32_t startingCash = 10000, bool isPassworded = false, const std::string& password = "", bool allowObservers = true);
    void joinLobbyAsync(int64_t lobbyId, const std::string& password);

    // Staging room / lobby details synchronization
    int64_t getCurrentLobbyId() const { return m_currentLobbyId; }
    void setCurrentLobbyId(int64_t id) { m_currentLobbyId = id; }
    bool isLobbyOwner() const { return m_isLobbyOwner; }
    // GeneralsX @bugfix khiziresmars 20/12/2026 Main thread only: apply lobby details staged by worker threads now
    // (also called right before a guest launches, so START_GAME never reads an older snapshot).
    void applyPendingLobbyDetails();
    // GeneralsX @bugfix khiziresmars 20/12/2026 Drop staged lobby details/roster when leaving the lobby.
    int64_t invalidatePendingLobbyData();

    void requestLobbyDetailsAsync(int64_t lobbyId = -1);

    // Staging room modification methods (matching ELobbyUpdateField)
    void updateLobbyMap(const std::string& mapName, const std::string& mapPath, bool isOfficial, int maxPlayers);
    void updateLobbyStartingCash(int startingCash);
    void updateLobbyLimitSuperweapons(bool limit);
    void updateLobbyMySide(int side, int startPos);
    void updateLobbyMyColor(int color);
    void updateLobbyMyTeam(int team);
    void updateLobbyMyStartPos(int startPos);
    void updateLobbySlotState(int slotIndex, int slotState);
    void updateLobbyAISide(int slot, int side, int startPos = -1);
    void updateLobbyAIColor(int slot, int color);
    void updateLobbyAITeam(int slot, int team);
    void updateLobbyAIStartPos(int slot, int startPos);
    void updateLobbyHasMap(bool hasMap);
    void updateLobbyForceStart();
    void updateLobbyLeave(int64_t lobbyId = -1);

    // Async playlists fetch
    void requestPlaylistsAsync();
    const std::vector<PlaylistEntry>& getPlaylists() const { return m_playlists; }
    void startMatchmakingAsync(uint16_t playlistID, const std::vector<int>& selectedMapIndexes);
    void cancelMatchmakingAsync();
    void widenMatchmakingAsync();

    // Async stats fetch
    void requestGlobalStatsAsync();
    bool hasGlobalStats() const;
    uint32_t getGlobalStatsVersion() const { return m_globalStatsVersion; }
    GlobalStats getGlobalStats() const;

    void requestPlayerStatsAsync(int64_t userID);
    bool getCachedPlayerStats(int64_t userID, PSPlayerStats& outStats) const;

    bool sendChatMessage(const std::string& room, const std::string& message);
    bool sendRawWebSocketPayload(const std::string& rawPayload);
    void changeNetworkRoom(int16_t roomID);

    bool isLoggedIn() const {
        std::lock_guard<std::mutex> lock(m_authMutex);
        return m_isLoggedIn;
    }
    std::string getAuthToken() const {
        std::lock_guard<std::mutex> lock(m_authMutex);
        return m_authToken;
    }
    std::string getUsername() const {
        std::lock_guard<std::mutex> lock(m_authMutex);
        return m_username;
    }
    int64_t getUserId() const {
        std::lock_guard<std::mutex> lock(m_authMutex);
        return m_userId;
    }
    // GeneralsX @bugfix fbraz3 03/10/2026 Return active session generation
    uint32_t getSessionGeneration() const { return m_sessionGeneration.load(); }
    const std::vector<NGMPLobby>& getLobbies() const { return m_lobbies; }
    const std::vector<NGMPLobbyPlayer>& getLobbyPlayers() const { return m_lobbyPlayers; }

    static NetworkMesh* GetNetworkMesh();
    NetworkMesh* getNetworkMesh() { return m_pNetworkMesh.get(); }

    // GeneralsX @feature fbraz3 04/10/2026 Replay upload routines for Cloudflare R2
    void commitReplay(const std::string& absoluteReplayPath);
    void setReplayUploadUrl(uint64_t matchId, const std::string& uploadUrl);

    // Internal thread-safe event poster (called from worker threads)
    void postEvent(const NGMPEvent& event);

    NGMP_OnlineServices_AuthInterface* m_pAuthInterface = nullptr;
    NGMP_OnlineServices_LobbyInterface* m_pLobbyInterface = nullptr;
    NGMP_OnlineServices_RoomsInterface* m_pRoomInterface = nullptr;
    NGMP_OnlineServices_StatsInterface* m_pStatsInterface = nullptr;
    NGMP_OnlineServices_SocialInterface* m_pSocialInterface = nullptr;
    std::shared_ptr<WebSocket> m_pWebSocketWrapper;

private:
    NGMP_OnlineServicesManager();
    ~NGMP_OnlineServicesManager();

    NGMP_OnlineServicesManager(const NGMP_OnlineServicesManager&) = delete;
    NGMP_OnlineServicesManager& operator=(const NGMP_OnlineServicesManager&) = delete;

    std::unique_ptr<NetworkMesh> m_pNetworkMesh;

    // GeneralsX @feature fbraz3 19/09/2026 Auth synchronization & single-flight refresh guards
    mutable std::mutex m_authMutex;
    std::mutex m_refreshMutex;
    std::atomic<uint32_t> m_authTokenVersion{0};
    // GeneralsX @bugfix fbraz3 03/10/2026 Track session generation to prevent cross-session request leaks
    std::atomic<uint32_t> m_sessionGeneration{0};
    std::atomic<int> m_onlinePlayersCount{0};

    bool m_initialized = false;
    bool m_isLoggedIn = false;
    std::string m_username;
    int64_t m_userId = 0;
    std::string m_authToken;
    std::string m_wsUri;
    std::vector<NGMPLobby> m_lobbies;
    std::vector<NGMPLobbyPlayer> m_lobbyPlayers;

    // Staging room state
    // GeneralsX @bugfix khiziresmars 20/12/2026 Written by lobby worker threads and read by update() on the main thread
    std::atomic<int64_t> m_currentLobbyId{-1};
    std::atomic<int64_t> m_hostUserId{-1};
    std::atomic<bool> m_isLobbyOwner{false};
    std::string m_turnUsername;
    std::string m_turnToken;

    // Browser-based login state
    std::atomic<bool> m_waitingBrowserLogin = false;
    std::string m_gamecode;
    std::chrono::steady_clock::time_point m_lastPollTime;
    std::thread m_pollThread;
    std::atomic<bool> m_pollThreadRunning = false;

    // Async lobby request state
    std::atomic<bool> m_lobbyRequestInFlight = false;
    std::thread m_lobbyThread;

    // Matchmaking state
    std::atomic<bool> m_playlistsRequestInFlight = false;
    std::vector<PlaylistEntry> m_playlists;
    std::thread m_playlistsThread;

    // Async stats state
    std::atomic<bool> m_hasGlobalStats = false;
    std::atomic<uint32_t> m_globalStatsVersion = 0; // GeneralsX @feature Increment on each global stats fetch
    std::atomic<bool> m_statsRequestInFlight = false;
    std::mutex m_statsMutex;
    GlobalStats m_globalStats;
    std::thread m_statsThread;

    mutable std::mutex m_playerStatsMutex;
    std::unordered_map<int64_t, PSPlayerStats> m_cachedPlayerStats;

    // Chat WebSocket session
    std::unique_ptr<NGMP::NGMPWebSocket> m_chatSession;

    // GeneralsX @feature fbraz3 04/10/2026 Periodic match progress timer
    std::chrono::steady_clock::time_point m_lastMatchProgressTime{};
    uint64_t m_lastMatchProgressMatchId{0};

    // GeneralsX @feature fbraz3 04/10/2026 Replay upload queue & worker state
    struct ReplayUploadTask {
        uint64_t matchId{0};
        std::vector<uint8_t> bytes;
        std::string uploadUrl;
    };
    void dispatchReplayUpload(uint64_t matchId, std::vector<uint8_t> bytes, std::string uploadUrl);
    void replayWorkerLoop();
    void stopReplayWorker();

    struct PendingReplayUpload {
        std::vector<uint8_t> bytes;
        std::string uploadUrl;
    };
    mutable std::mutex m_replayMutex;
    std::unordered_map<uint64_t, PendingReplayUpload> m_pendingReplayUploads;
    std::queue<ReplayUploadTask> m_replayQueue;
    std::condition_variable m_replayQueueCv;
    std::thread m_replayWorkerThread;
    std::atomic<bool> m_replayWorkerStopping{false};
    std::atomic<bool> m_shuttingDown{false};
    std::atomic<uint64_t> m_matchmakingGeneration{0};
    bool isStaleMatchmakingEvent(const NGMPEvent& ev) const;
    bool isStaleLobbyEventLocked(const NGMPEvent& ev) const;

    mutable std::mutex m_eventMutex;
    std::queue<NGMPEvent> m_eventQueue;
    // GeneralsX @bugfix khiziresmars 20/12/2026 Lobby data parsed on worker threads waits here (under m_eventMutex)
    // and is applied on the main thread in update(), so the UI never reads it while a worker rewrites it.
    std::unique_ptr<LobbyEntry> m_pendingCurrentLobby;
    std::vector<NGMPLobbyPlayer> m_pendingLobbyPlayers;
    bool m_hasPendingLobbyPlayers = false;
    std::vector<NGMPLobby> m_pendingLobbies;
    bool m_hasPendingLobbies = false;
    void applyPendingCurrentLobby(const LobbyEntry& details);
    // GeneralsX @bugfix khiziresmars 20/12/2026 Bumped when the player leaves a lobby; details fetched for an
    // older generation are dropped instead of restoring the departed lobby. Start at 1 so generation 0 means untagged.
    uint64_t m_lobbyDetailsGeneration = 1; // guarded by m_eventMutex
    uint64_t currentLobbyGeneration();
    void requestLobbyDetailsForGeneration(int64_t targetId, uint64_t requestGeneration);
    std::queue<NGMPEvent> m_uiEventQueue;
};

#endif // ONLINE_SERVICES_MANAGER_H
