// GeneralsX @feature GeneralsOnline NGMP Auth implementation
// Browser-based gamecode login flow (macOS/Linux via SDL_OpenURL).
// Mirrors GeneralsOnline reference: references/GameClient/GeneralsMD/Code/GameEngine/Source/GameNetwork/GeneralsOnline/OnlineServices_Auth.cpp

#include "GameNetwork/GeneralsOnline/OnlineServices_Manager.h"
#include "GameNetwork/GeneralsOnline/OnlineServices_Auth.h"
#include "GameNetwork/GeneralsOnline/NGMP_Helpers.h"
#include "GameNetwork/GeneralsOnline/ngmp_curl_utils.h"
#include "GameNetwork/GameSpyOverlay.h"
#include "Common/GlobalData.h"
#include <cstdio>
#include <thread>
#include <chrono>
#include "GameNetwork/GeneralsOnline/NGMP_json.h"

using json = nlohmann::json;

// Server-side result enum matching GenOnlineService EPendingLoginState
enum class ELoginPollResult : int {
    CODE_INVALID  = -1,
    WAITING       =  0,
    LOGIN_SUCCESS =  1,
    LOGIN_FAILED  =  2
};

static std::string RequestLoginCodeFromServer() {
    std::string url = NGMP::GetAPIEndpoint("LoginCode");
    fprintf(stderr, "[NGMP] Requesting official LoginCode from %s...\n", NGMP::SanitizeURL(url).c_str());
    fflush(stderr);

    CURL* curl = curl_easy_init();
    if (!curl) {
        return "";
    }

    NGMP::Internal::CurlResponse response;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, NGMP::GetUserAgent().c_str());

    CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    curl_easy_cleanup(curl);

    if (res == CURLE_OK && httpCode == 200 && !response.text.empty()) {
        try {
            auto j = json::parse(response.text);
            if (j.value("success", false)) {
                std::string code = j.value("login_code", "");
                if (!code.empty()) {
                    fprintf(stderr, "[NGMP] Successfully registered LoginCode on server: %s\n", code.c_str());
                    fflush(stderr);
                    return code;
                }
            }
        } catch (...) {
            fprintf(stderr, "[NGMP] Failed to parse LoginCode JSON response\n");
            fflush(stderr);
        }
    } else {
        fprintf(stderr, "[NGMP] RequestLoginCode failed (curl=%d, http=%ld)\n", res, httpCode);
        fflush(stderr);
    }
    return "";
}

// ──────────────────────────────────────────────────────────────────────────────
// beginBrowserLogin
// Generates a gamecode, opens the web portal in the system browser (SDL_OpenURL),
// shows a "please continue in your browser" message, and starts polling.
// ──────────────────────────────────────────────────────────────────────────────
void NGMP_OnlineServicesManager::beginBrowserLogin() {
    if (m_waitingBrowserLogin.exchange(true)) {
        fprintf(stderr, "[NGMP] Browser login already in progress\n");
        fflush(stderr);
        return;
    }

    if (NGMP::IsDevelopment()) {
        m_gamecode = "ILOVECODE";
        fprintf(stderr, "[NGMP] Development mode detected: using bypass gamecode ILOVECODE\n");
        fflush(stderr);

        // GeneralsX @bugfix fbraz3 26/11/2026 Show cancelable dialog in local dev mode so Online click never stalls the main menu silently
        std::string devMsg = "Connecting to local Generals Online server (" + NGMP::GetServerRESTEndpoint() + ")...";
        ClearGSMessageBoxes();
        GSMessageBoxCancel(UnicodeString(L"Generals Online Login (Dev)"),
                           NGMP::UTF8ToUnicode(devMsg),
                           []() {
                               NGMP_OnlineServicesManager::getInstance().cancelBrowserLogin();
                           });
    } else {
        std::string serverCode = RequestLoginCodeFromServer();
        if (serverCode.empty()) {
            fprintf(stderr, "[NGMP] Error: failed to obtain LoginCode from server\n");
            fflush(stderr);
            m_waitingBrowserLogin = false;
            ClearGSMessageBoxes();
            GSMessageBoxOk(UnicodeString(L"Connection Error"),
                           UnicodeString(L"Could not connect to Generals Online server. Please check your network connection."),
                           nullptr);
            return;
        }

        m_gamecode = serverCode;
        std::string loginURL = NGMP::GetBrowserLoginURL(m_gamecode);

        fprintf(stderr, "[NGMP] Authentication started in browser: gamecode=%s url=%s\n",
                m_gamecode.c_str(), NGMP::SanitizeURL(loginURL).c_str());
        fflush(stderr);

        // Open the browser so the user can authenticate
        NGMP::OpenURL(loginURL);

        // Show cancellable dialog in game
        ClearGSMessageBoxes();
        GSMessageBoxCancel(UnicodeString(L"Generals Online Login"),
                           UnicodeString(L"Please continue authentication in your web browser..."),
                           []() {
                               NGMP_OnlineServicesManager::getInstance().cancelBrowserLogin();
                           });
    }

    // Start background polling thread
    m_pollThreadRunning = true;
    if (m_pollThread.joinable()) {
        m_pollThread.join();
    }

    m_pollThread = std::thread([this]() {
        const int64_t pollIntervalMs = 1000;

        fprintf(stderr, "[NGMP] Poll thread started for gamecode=%s\n", m_gamecode.c_str());
        fflush(stderr);

        while (m_pollThreadRunning && m_waitingBrowserLogin) {
            std::this_thread::sleep_for(std::chrono::milliseconds(pollIntervalMs));

            if (!m_pollThreadRunning || !m_waitingBrowserLogin) {
                break;
            }

            // POST /env/dev/contract/1/CheckLogin
            std::string url = NGMP::GetAPIEndpoint("CheckLogin");

            json requestJson = {
                { "code",           m_gamecode },
                { "client_id",      NGMP_CLIENT_ID },
                { "client_version", NGMP::GetClientVersion() },
                { "reserved_0",     NGMP::GetClientVersion() },
                { "reserved_1",     "" },
                { "reserved_2",     "" }
            };
            std::string requestBody = requestJson.dump(-1, ' ', false, json::error_handler_t::replace);

            CURL* curl = curl_easy_init();
            if (!curl) {
                fprintf(stderr, "[NGMP] curl_easy_init failed in poll thread\n");
                fflush(stderr);
                continue;
            }

            NGMP::Internal::CurlResponse response;
            struct curl_slist* headers = nullptr;
            headers = curl_slist_append(headers, "Content-Type: application/json");

            curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, requestBody.c_str());
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 5L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
            curl_easy_setopt(curl, CURLOPT_USERAGENT, NGMP::GetUserAgent().c_str());
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

            CURLcode res = curl_easy_perform(curl);
            long httpCode = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

            curl_slist_free_all(headers);
            curl_easy_cleanup(curl);

            if (res != CURLE_OK) {
                fprintf(stderr, "[NGMP] Poll HTTP error: %s\n", curl_easy_strerror(res));
                fflush(stderr);
                continue;
            }

            if (NGMP::IsDevelopment()) {
                fprintf(stderr, "[NGMP] CheckLogin response (%ld): %s\n", httpCode, response.text.c_str());
            } else {
                fprintf(stderr, "[NGMP] CheckLogin response (%ld)\n", httpCode);
            }
            fflush(stderr);

            if (httpCode == 426) {
                {
                    std::lock_guard<std::mutex> lock(m_authMutex);
                    if (!m_pollThreadRunning || !m_waitingBrowserLogin) {
                        return;
                    }
                    m_waitingBrowserLogin = false;
                    m_pollThreadRunning   = false;
                }

                fprintf(stderr, "[NGMP] Server rejected login: client version is outdated (HTTP 426 Upgrade Required)\n");
                fflush(stderr);

                NGMPEvent ev;
                ev.type    = NGMPEvent::EVENT_AUTH_FAILURE;
                ev.payload = "UpdateRequired";
                postEvent(ev);
                return;
            }

            // Reject non-2xx HTTP status codes before parsing JSON response
            if (httpCode < 200 || httpCode >= 300) {
                fprintf(stderr, "[NGMP] CheckLogin polling received non-2xx HTTP status (%ld), retrying...\n", httpCode);
                fflush(stderr);
                continue;
            }

            try {
                auto respJson = json::parse(response.text);
                int resultCode = respJson.value("result", -1);
                ELoginPollResult pollResult = static_cast<ELoginPollResult>(resultCode);

                if (pollResult == ELoginPollResult::WAITING) {
                    fprintf(stderr, "[NGMP] Waiting for user to authenticate in browser...\n");
                    fflush(stderr);
                    continue;
                }
                else if (pollResult == ELoginPollResult::CODE_INVALID) {
                    fprintf(stderr, "[NGMP] Gamecode not recognized by server yet, retrying...\n");
                    fflush(stderr);
                    continue;
                }
                else if (pollResult == ELoginPollResult::LOGIN_SUCCESS) {
                    std::string sessionToken  = respJson.value("session_token",  "");
                    std::string refreshToken  = respJson.value("refresh_token",  "");
                    std::string displayName   = respJson.value("display_name",   "");
                    std::string wsUri         = respJson.value("ws_uri",         "");
                    int64_t     userId        = respJson.value("user_id",        int64_t(-1));

                    // GeneralsX @bugfix fbraz3 26/11/2026 Check cancellation state under m_authMutex before committing tokens/login state.
                    {
                        std::lock_guard<std::mutex> lock(m_authMutex);
                        if (!m_pollThreadRunning || !m_waitingBrowserLogin) {
                            return;
                        }
                        m_authToken  = sessionToken;
                        m_username   = displayName;
                        m_userId     = userId;
                        m_wsUri      = wsUri;
                        m_isLoggedIn = true;
                        m_waitingBrowserLogin = false;
                        m_pollThreadRunning   = false;
                    }
                    m_authTokenVersion++;
                    m_sessionGeneration++;

                    try {
                        NGMP::SaveAuthToken(sessionToken);
                        NGMP::SaveRefreshToken(refreshToken);
                    }
                    catch (const std::exception& e) {
                        fprintf(stderr, "[NGMP] Warning: failed to persist auth tokens: %s\n", e.what());
                        fflush(stderr);
                    }

                    fprintf(stderr, "[NGMP] Login successful! user=%s id=%lld\n",
                            displayName.c_str(), (long long)userId);
                    fflush(stderr);

                    // Fetch latest MOTD from the web portal in background
                    try {
                        NGMP::FetchMOTD();
                    }
                    catch (const std::exception& e) {
                        fprintf(stderr, "[NGMP] Warning: failed to fetch MOTD after login: %s\n", e.what());
                        fflush(stderr);
                    }

                    NGMPEvent ev;
                    ev.type    = NGMPEvent::EVENT_AUTH_SUCCESS;
                    ev.payload = sessionToken;
                    postEvent(ev);
                    return;
                }
                else if (pollResult == ELoginPollResult::LOGIN_FAILED) {
                    {
                        std::lock_guard<std::mutex> lock(m_authMutex);
                        if (!m_pollThreadRunning || !m_waitingBrowserLogin) {
                            return;
                        }
                        m_waitingBrowserLogin = false;
                        m_pollThreadRunning   = false;
                    }

                    fprintf(stderr, "[NGMP] Server reported login failure\n");
                    fflush(stderr);

                    NGMPEvent ev;
                    ev.type    = NGMPEvent::EVENT_AUTH_FAILURE;
                    ev.payload = "Login failed";
                    postEvent(ev);
                    return;
                }
            }
            catch (const std::exception& e) {
                fprintf(stderr, "[NGMP] CheckLogin JSON parse error: %s\n", e.what());
                fflush(stderr);
            }
        }

        fprintf(stderr, "[NGMP] Poll thread exiting\n");
        fflush(stderr);
    });
}

// ──────────────────────────────────────────────────────────────────────────────
// cancelBrowserLogin — called when the user clicks Cancel in the in-game dialog
// ──────────────────────────────────────────────────────────────────────────────
void NGMP_OnlineServicesManager::cancelBrowserLogin() {
    {
        std::lock_guard<std::mutex> lock(m_authMutex);
        if (!m_waitingBrowserLogin) return;

        fprintf(stderr, "[NGMP] Browser login cancelled by user\n");
        fflush(stderr);

        m_pollThreadRunning   = false;
        m_waitingBrowserLogin = false;
    }

    if (m_pollThread.joinable()) {
        m_pollThread.join();
    }

    ClearGSMessageBoxes();

    NGMPEvent ev;
    ev.type = NGMPEvent::EVENT_AUTH_CANCELLED;
    postEvent(ev);
}

// ──────────────────────────────────────────────────────────────────────────────
// beginLogin — main entry point: tries silent refresh token first, falls back
// to browser OAuth flow if no saved token or if token is expired/invalid.
// ──────────────────────────────────────────────────────────────────────────────
// GeneralsX @feature fbraz3 12/09/2026 Entry point for authentication, prioritizing persistent session token
void NGMP_OnlineServicesManager::beginLogin() {
    std::string refreshToken = NGMP::LoadRefreshToken();
    if (!refreshToken.empty() && !NGMP::IsDevelopment()) {
        loginWithRefreshToken(refreshToken);
    } else {
        beginBrowserLogin();
    }
}

// ──────────────────────────────────────────────────────────────────────────────
// loginWithRefreshToken — silent token re-login (no browser required)
// ──────────────────────────────────────────────────────────────────────────────
void NGMP_OnlineServicesManager::loginWithRefreshToken(const std::string& refreshToken) {
    if (refreshToken.empty()) return;

    if (m_waitingBrowserLogin.exchange(true)) {
        fprintf(stderr, "[NGMP] Login already in progress\n");
        fflush(stderr);
        return;
    }

    ClearGSMessageBoxes();
    GSMessageBoxCancel(UnicodeString(L"Generals Online Login"),
                       UnicodeString(L"Logging in with saved session..."),
                       []() {
                           NGMP_OnlineServicesManager::getInstance().cancelBrowserLogin();
                       });

    m_pollThreadRunning = true;
    if (m_pollThread.joinable()) {
        m_pollThread.join();
    }

    m_pollThread = std::thread([this, refreshToken]() {
        std::string url = NGMP::GetAPIEndpoint("LoginWithToken");

        // GeneralsX @bugfix fbraz3 14/09/2026 Guard against cleartext token transmission over unencrypted remote HTTP (CWE-319)
        bool isHttps = (url.rfind("https://", 0) == 0);
        bool isSafeLoopback = (url.rfind("http://localhost", 0) == 0 || url.rfind("http://127.0.0.1", 0) == 0);
        if (!isHttps && !isSafeLoopback) {
            fprintf(stderr, "[NGMP] Security check: refusing to transmit refresh token over cleartext HTTP to remote host (%s)\n", NGMP::SanitizeURL(url).c_str());
            fflush(stderr);
            m_waitingBrowserLogin = false;
            m_pollThreadRunning   = false;
            NGMPEvent ev;
            ev.type = NGMPEvent::EVENT_AUTH_FALLBACK_BROWSER;
            postEvent(ev);
            return;
        }

        fprintf(stderr, "[NGMP] Attempting silent login with refresh token at %s...\n", NGMP::SanitizeURL(url).c_str());
        fflush(stderr);

        json requestJson = {
            { "client_version", NGMP::GetClientVersion() },
            { "reserved_0",     NGMP::GetClientVersion() },
            { "reserved_1",     "" },
            { "reserved_2",     "" },
            { "exe_crc", TheGlobalData ? TheGlobalData->m_exeCRC : 0 },
            { "ini_crc", TheGlobalData ? TheGlobalData->m_iniCRC : 0 }
        };
        std::string requestBody = requestJson.dump(-1, ' ', false, json::error_handler_t::replace);

        CURL* curl = curl_easy_init();
        long httpCode = 0;
        NGMP::Internal::CurlResponse response;
        // GeneralsX @bugfix khiziresmars 20/12/2026 Track failures that say nothing about the refresh token
        // (no connection, timeout, non-error status without a session, rate limit, server error, unreadable reply)
        // so the saved login is kept for them. Only an explicit 4xx rejection or a parsed reply without a session clears it.
        bool transientFailure = true;

        if (curl) {
            struct curl_slist* headers = nullptr;
            headers = curl_slist_append(headers, "Content-Type: application/json");
            std::string authHeader = "Authorization: Bearer " + refreshToken;
            headers = curl_slist_append(headers, authHeader.c_str());

            curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, requestBody.c_str());
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 6L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 4L);
            curl_easy_setopt(curl, CURLOPT_USERAGENT, NGMP::GetUserAgent().c_str());
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

            CURLcode res = curl_easy_perform(curl);
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
            curl_slist_free_all(headers);
            curl_easy_cleanup(curl);
            transientFailure = (res != CURLE_OK || httpCode < 400 || httpCode == 429 || httpCode >= 500);

            // If user clicked cancel while request was in-flight, abort cleanly
            if (!m_waitingBrowserLogin || !m_pollThreadRunning) {
                fprintf(stderr, "[NGMP] Silent login aborted (cancelled by user)\n");
                fflush(stderr);
                return;
            }

            if (res == CURLE_OK && httpCode == 200 && !response.text.empty()) {
                try {
                    auto jsonObject = json::parse(response.text);
                    // GeneralsX @bugfix khiziresmars 20/12/2026 Read fields tolerantly (a rejection may carry null tokens) and classify the
                    // rejection before reading fields that only a successful login needs.
                    auto readString = [&jsonObject](const char* key) -> std::string {
                        auto it = jsonObject.find(key);
                        return (it != jsonObject.end() && it->is_string()) ? it->get<std::string>() : std::string();
                    };
                    auto resultIt = jsonObject.find("result");
                    int pollResult = (resultIt != jsonObject.end() && resultIt->is_number_integer()) ? resultIt->get<int>() : 0;
                    std::string sessionToken = readString("session_token");

                    if (pollResult != 1 || sessionToken.empty()) {
                        transientFailure = false;
                    }
                    if (pollResult == 1 && !sessionToken.empty()) {
                        std::string newRefreshToken = readString("refresh_token");
                        auto userIdIt = jsonObject.find("user_id");
                        int64_t userId = (userIdIt != jsonObject.end() && userIdIt->is_number_integer()) ? userIdIt->get<int64_t>() : (int64_t)0;
                        std::string displayName = readString("display_name");
                        std::string wsUri = readString("ws_uri");

                        {
                            std::lock_guard<std::mutex> lock(m_authMutex);
                            m_authToken  = sessionToken;
                            m_username   = displayName;
                            m_userId     = userId;
                            m_wsUri      = wsUri;
                            m_isLoggedIn = true;
                        }
                        m_authTokenVersion++;
                        m_sessionGeneration++;

                        // GeneralsX @bugfix khiziresmars 20/12/2026 The session is already committed: a failure to persist the tokens must not
                        // be treated as a parse error and send the user to the browser fallback.
                        try {
                            NGMP::SaveAuthToken(sessionToken);
                            if (!newRefreshToken.empty()) {
                                NGMP::SaveRefreshToken(newRefreshToken);
                            }
                        } catch (const std::exception& e) {
                            fprintf(stderr, "[NGMP] Warning: failed to persist auth tokens: %s\n", e.what());
                            fflush(stderr);
                        }

                        m_waitingBrowserLogin = false;
                        m_pollThreadRunning   = false;

                        fprintf(stderr, "[NGMP] Silent login successful! user=%s id=%lld\n",
                                displayName.c_str(), (long long)userId);
                        fflush(stderr);

                        NGMP::FetchMOTD();

                        NGMPEvent ev;
                        ev.type    = NGMPEvent::EVENT_AUTH_SUCCESS;
                        ev.payload = sessionToken;
                        postEvent(ev);
                        return;
                    }
                } catch (const std::exception& e) {
                    fprintf(stderr, "[NGMP] LoginWithToken JSON parse error: %s\n", e.what());
                    fflush(stderr);
                    transientFailure = true;
                }
            } else if (httpCode == 426) {
                fprintf(stderr, "[NGMP] Silent login rejected: client version is outdated (HTTP 426 Upgrade Required)\n");
                fflush(stderr);
                m_waitingBrowserLogin = false;
                m_pollThreadRunning   = false;
                NGMPEvent ev;
                ev.type    = NGMPEvent::EVENT_AUTH_FAILURE;
                ev.payload = "UpdateRequired";
                postEvent(ev);
                return;
            } else if (httpCode == 423) {
                fprintf(stderr, "[NGMP] Account is banned\n");
                fflush(stderr);
                m_waitingBrowserLogin = false;
                m_pollThreadRunning   = false;
                NGMP::SaveRefreshToken("");
                ClearGSMessageBoxes();
                GSMessageBoxOk(UnicodeString(L"Account Banned"),
                               UnicodeString(L"You are banned. You can file an appeal in Discord."),
                               nullptr);
                NGMPEvent ev;
                ev.type    = NGMPEvent::EVENT_AUTH_FAILURE;
                ev.payload = "Account Banned";
                postEvent(ev);
                return;
            }
        }

        // Check if cancelled by user while request was in-flight
        if (!m_waitingBrowserLogin || !m_pollThreadRunning) {
            fprintf(stderr, "[NGMP] Silent login aborted (cancelled by user)\n");
            fflush(stderr);
            return;
        }

        // GeneralsX @bugfix khiziresmars 20/12/2026 Only forget the saved login when the server actually rejected it.
        // A short outage at game start used to log every user out and force the browser login again.
        if (transientFailure) {
            fprintf(stderr, "[NGMP] Silent login failed temporarily (HTTP %ld); keeping saved refresh token, falling back to browser login\n", httpCode);
            fflush(stderr);
        } else {
            // Token expired, invalid or server rejected: clear bad token and fall back to browser OAuth flow
            fprintf(stderr, "[NGMP] Saved refresh token rejected or expired (HTTP %ld); falling back to browser login\n", httpCode);
            fflush(stderr);
            NGMP::SaveRefreshToken("");
        }

        m_waitingBrowserLogin = false;
        m_pollThreadRunning   = false;

        NGMPEvent ev;
        ev.type = NGMPEvent::EVENT_AUTH_FALLBACK_BROWSER;
        postEvent(ev);
    });
}

// GeneralsX @bugfix Bluejanis 16/11/2026 Logging out forgets the saved login; ending a session keeps it
void NGMP_OnlineServicesManager::logout() {
    endSession();
    NGMP::SaveAuthToken("");
    NGMP::SaveRefreshToken("");
}

void NGMP_OnlineServicesManager::endSession() {
    {
        std::lock_guard<std::mutex> lock(m_authMutex);
        m_authToken.clear();
        m_username.clear();
        m_isLoggedIn = false;
        // GeneralsX @bugfix fbraz3 03/10/2026 Clear user ID on logout
        m_userId = 0;
    }
    m_authTokenVersion++;
    m_sessionGeneration++;
    m_lastMatchProgressTime = {};
    m_lastMatchProgressMatchId = 0;
}

// GeneralsX @feature fbraz3 19/09/2026 Silent synchronous token refresh using saved refresh token
bool NGMP_OnlineServicesManager::refreshSessionTokenSync(uint32_t knownVersion) {
    std::lock_guard<std::mutex> refreshLock(m_refreshMutex);
    if (knownVersion != 0 && m_authTokenVersion.load() > knownVersion) {
        // Another thread already refreshed the session token
        return true;
    }
    std::string refreshToken = NGMP::LoadRefreshToken();
    if (refreshToken.empty()) {
        return false;
    }

    std::string url = NGMP::GetAPIEndpoint("LoginWithToken");
    bool isHttps = (url.rfind("https://", 0) == 0);
    bool isSafeLoopback = false;
    if (url.rfind("http://", 0) == 0) {
        size_t hostStart = 7;
        size_t pathStart = url.find_first_of("/?", hostStart);
        std::string authority = (pathStart == std::string::npos) ? url.substr(hostStart) : url.substr(hostStart, pathStart - hostStart);
        // Reject userinfo (e.g. user:pass@host or localhost@evil.example)
        if (authority.find('@') == std::string::npos) {
            std::string host;
            if (!authority.empty() && authority.front() == '[') {
                size_t closeBracket = authority.find(']');
                if (closeBracket != std::string::npos) {
                    host = authority.substr(0, closeBracket + 1);
                }
            } else {
                size_t portPos = authority.find(':');
                host = (portPos == std::string::npos) ? authority : authority.substr(0, portPos);
            }
            if (host == "localhost" || host == "127.0.0.1" || host == "[::1]") {
                isSafeLoopback = true;
            }
        }
    }
    if (!isHttps && !isSafeLoopback) {
        fprintf(stderr, "[NGMP] Security check: refusing to transmit refresh token over cleartext HTTP (%s)\n", NGMP::SanitizeURL(url).c_str());
        fflush(stderr);
        return false;
    }

    fprintf(stderr, "[NGMP] Silently refreshing session token via %s...\n", NGMP::SanitizeURL(url).c_str());
    fflush(stderr);

    json requestJson = {
        { "reserved_0", "" },
        { "reserved_1", "" },
        { "reserved_2", "" },
        { "exe_crc", TheGlobalData ? TheGlobalData->m_exeCRC : 0 },
        { "ini_crc", TheGlobalData ? TheGlobalData->m_iniCRC : 0 }
    };
    std::string requestBody = requestJson.dump(-1, ' ', false, json::error_handler_t::replace);

    CURL* curl = curl_easy_init();
    if (!curl) return false;

    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    std::string authHeader = "Authorization: Bearer " + refreshToken;
    headers = curl_slist_append(headers, authHeader.c_str());

    NGMP::Internal::CurlResponse response;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, requestBody.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 4L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, NGMP::GetUserAgent().c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (res == CURLE_OK && httpCode == 200 && !response.text.empty()) {
        try {
            auto jsonObject = json::parse(response.text);
            int pollResult = jsonObject.value("result", 0);
            std::string sessionToken = jsonObject.value("session_token", "");
            std::string newRefreshToken = jsonObject.value("refresh_token", "");
            if (pollResult == 1 && !sessionToken.empty()) {
                {
                    std::lock_guard<std::mutex> lock(m_authMutex);
                    m_authToken = sessionToken;
                }
                m_authTokenVersion++;
                NGMP::SaveAuthToken(sessionToken);
                if (!newRefreshToken.empty()) {
                    NGMP::SaveRefreshToken(newRefreshToken);
                }
                fprintf(stderr, "[NGMP] Session token silently refreshed successfully!\n");
                fflush(stderr);
                return true;
            }
        } catch (const std::exception& e) {
            fprintf(stderr, "[NGMP] refreshSessionTokenSync JSON parse error: %s\n", e.what());
            fflush(stderr);
        }
    } else {
        fprintf(stderr, "[NGMP] refreshSessionTokenSync failed (res=%d http=%ld)\n", res, httpCode);
        fflush(stderr);
    }
    return false;
}

void NGMP_OnlineServicesManager::requestGlobalStatsAsync() {
    if (m_statsRequestInFlight.exchange(true)) {
        return;
    }

    if (m_statsThread.joinable()) {
        m_statsThread.join();
    }

    m_statsThread = std::thread([this]() {
        std::string url = NGMP::GetAPIEndpoint("GlobalStats");

        auto fetchStats = [this, &url](std::string& responseText, long& httpCode) -> CURLcode {
            CURL* curl = curl_easy_init();
            if (!curl) return CURLE_FAILED_INIT;

            NGMP::Internal::CurlResponse response;
            struct curl_slist* headers = nullptr;
            headers = curl_slist_append(headers, "Content-Type: application/json");
            std::string token = getAuthToken();
            if (!token.empty()) {
                std::string authHeader = "Authorization: Bearer " + token;
                headers = curl_slist_append(headers, authHeader.c_str());
            }

            curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

            CURLcode res = curl_easy_perform(curl);
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

            curl_slist_free_all(headers);
            curl_easy_cleanup(curl);

            if (res == CURLE_OK) {
                responseText = std::move(response.text);
            }
            return res;
        };

        uint32_t tokenVersion = getAuthTokenVersion();
        std::string responseText;
        long httpCode = 0;
        CURLcode res = fetchStats(responseText, httpCode);

        // GeneralsX @bugfix fbraz3 19/09/2026 Retry once if session token expired (HTTP 401)
        if (httpCode == 401) {
            fprintf(stderr, "[NGMP] GlobalStats returned 401 Unauthorized, attempting silent session refresh...\n");
            fflush(stderr);
            if (refreshSessionTokenSync(tokenVersion)) {
                res = fetchStats(responseText, httpCode);
            }
        }

        if (res == CURLE_OK && httpCode == 200) {
            try {
                auto jsonResponse = json::parse(responseText);

                // GeneralsX @feature fbraz3 19/09/2026 Store online player count in synchronized state (main thread applies to GUI)
                if (jsonResponse.contains("online_players") && jsonResponse["online_players"].is_number()) {
                    int onlinePlayers = jsonResponse["online_players"].get<int>();
                    m_onlinePlayersCount.store(onlinePlayers);
                }

                auto globalStatsJson = jsonResponse.value("globalstats", json::object());

                std::vector<int> wins;
                if (globalStatsJson.contains("wins") && globalStatsJson["wins"].is_array()) {
                    wins = globalStatsJson["wins"].get<std::vector<int>>();
                }
                
                std::vector<int> matches;
                if (globalStatsJson.contains("matches") && globalStatsJson["matches"].is_array()) {
                    matches = globalStatsJson["matches"].get<std::vector<int>>();
                }

                if (wins.size() == matches.size()) {
                    {
                        std::lock_guard<std::mutex> lock(m_statsMutex);
                        m_globalStats.wins = wins;
                        m_globalStats.matches = matches;
                        m_hasGlobalStats = true;
                        m_globalStatsVersion++;
                    }

                    NGMPEvent ev;
                    ev.type = NGMPEvent::EVENT_GLOBAL_STATS_RECEIVED;
                    postEvent(ev);
                    
                    fprintf(stderr, "[NGMP] GlobalStats fetched successfully (wins:%zu matches:%zu)\n", wins.size(), matches.size());
                    fflush(stderr);
                } else {
                    fprintf(stderr, "[NGMP] GlobalStats mismatched cardinality: wins:%zu matches:%zu\n", wins.size(), matches.size());
                    fflush(stderr);
                }
            } catch (const std::exception& e) {
                fprintf(stderr, "[NGMP] GlobalStats JSON parse error: %s\n", e.what());
                fflush(stderr);
            }
        } else {
            fprintf(stderr, "[NGMP] GlobalStats request failed (curl=%d, http=%ld)\n", res, httpCode);
            fflush(stderr);
        }

        m_statsRequestInFlight = false;
    });
}

bool NGMP_OnlineServicesManager::getCachedPlayerStats(int64_t userID, PSPlayerStats& outStats) const {
    std::lock_guard<std::mutex> lock(m_playerStatsMutex);
    auto it = m_cachedPlayerStats.find(userID);
    if (it != m_cachedPlayerStats.end()) {
        outStats = it->second;
        return true;
    }
    return false;
}

void NGMP_OnlineServicesManager::requestPlayerStatsAsync(int64_t userID) {
    std::thread([this, userID]() {
        std::string url = NGMP::GetAPIEndpoint("PlayerStats") + "/" + std::to_string(userID);

        auto fetchPlayerStats = [this, &url](std::string& responseText, long& httpCode) -> CURLcode {
            CURL* curl = curl_easy_init();
            if (!curl) return CURLE_FAILED_INIT;

            NGMP::Internal::CurlResponse response;
            struct curl_slist* headers = nullptr;
            headers = curl_slist_append(headers, "Content-Type: application/json");
            std::string token = getAuthToken();
            if (!token.empty()) {
                std::string authHeader = "Authorization: Bearer " + token;
                headers = curl_slist_append(headers, authHeader.c_str());
            }

            curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, NGMP::Internal::WriteCallback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

            CURLcode res = curl_easy_perform(curl);
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

            curl_slist_free_all(headers);
            curl_easy_cleanup(curl);

            if (res == CURLE_OK) {
                responseText = std::move(response.text);
            }
            return res;
        };

        uint32_t tokenVersion = getAuthTokenVersion();
        std::string responseText;
        long httpCode = 0;
        CURLcode res = fetchPlayerStats(responseText, httpCode);

        // GeneralsX @bugfix fbraz3 19/09/2026 Retry once if session token expired (HTTP 401)
        if (httpCode == 401) {
            fprintf(stderr, "[NGMP] PlayerStats returned 401 Unauthorized, attempting silent session refresh...\n");
            fflush(stderr);
            if (refreshSessionTokenSync(tokenVersion)) {
                res = fetchPlayerStats(responseText, httpCode);
            }
        }

        if (res == CURLE_OK && httpCode == 200) {
            try {
                auto jsonObject = json::parse(responseText);
                auto jsonObjectRoot = jsonObject["stats"];

                PSPlayerStats stats;
                if (jsonObjectRoot.contains("userID") && !jsonObjectRoot["userID"].is_null()) {
                    jsonObjectRoot["userID"].get_to(stats.id);
                }

                #define PROCESS_JSON_PER_GENERAL_RESULT(name) \
                    if (jsonObjectRoot.contains(#name) && jsonObjectRoot[#name].is_array()) { \
                        int i = 0; \
                        for (const auto& iter : jsonObjectRoot[#name]) { \
                            iter.get_to(stats.name[i++]); \
                        } \
                    }

                PROCESS_JSON_PER_GENERAL_RESULT(wins);
                PROCESS_JSON_PER_GENERAL_RESULT(losses);
                PROCESS_JSON_PER_GENERAL_RESULT(games);
                PROCESS_JSON_PER_GENERAL_RESULT(duration);
                PROCESS_JSON_PER_GENERAL_RESULT(unitsKilled);
                PROCESS_JSON_PER_GENERAL_RESULT(unitsLost);
                PROCESS_JSON_PER_GENERAL_RESULT(unitsBuilt);
                PROCESS_JSON_PER_GENERAL_RESULT(buildingsKilled);
                PROCESS_JSON_PER_GENERAL_RESULT(buildingsLost);
                PROCESS_JSON_PER_GENERAL_RESULT(buildingsBuilt);
                PROCESS_JSON_PER_GENERAL_RESULT(earnings);
                PROCESS_JSON_PER_GENERAL_RESULT(techCaptured);
                PROCESS_JSON_PER_GENERAL_RESULT(discons);
                PROCESS_JSON_PER_GENERAL_RESULT(desyncs);
                PROCESS_JSON_PER_GENERAL_RESULT(surrenders);
                PROCESS_JSON_PER_GENERAL_RESULT(gamesOf2p);
                PROCESS_JSON_PER_GENERAL_RESULT(gamesOf3p);
                PROCESS_JSON_PER_GENERAL_RESULT(gamesOf4p);
                PROCESS_JSON_PER_GENERAL_RESULT(gamesOf5p);
                PROCESS_JSON_PER_GENERAL_RESULT(gamesOf6p);
                PROCESS_JSON_PER_GENERAL_RESULT(gamesOf7p);
                PROCESS_JSON_PER_GENERAL_RESULT(gamesOf8p);
                PROCESS_JSON_PER_GENERAL_RESULT(customGames);
                PROCESS_JSON_PER_GENERAL_RESULT(QMGames);

                #define PROCESS_JSON_STANDARD_RESULT(name) \
                    if (jsonObjectRoot.contains(#name) && !jsonObjectRoot[#name].is_null()) { \
                        jsonObjectRoot[#name].get_to(stats.name); \
                    }

                PROCESS_JSON_STANDARD_RESULT(locale);
                PROCESS_JSON_STANDARD_RESULT(gamesAsRandom);
                PROCESS_JSON_STANDARD_RESULT(options);
                PROCESS_JSON_STANDARD_RESULT(systemSpec);
                PROCESS_JSON_STANDARD_RESULT(lastFPS);
                PROCESS_JSON_STANDARD_RESULT(lastGeneral);
                PROCESS_JSON_STANDARD_RESULT(gamesInRowWithLastGeneral);
                PROCESS_JSON_STANDARD_RESULT(challengeMedals);
                PROCESS_JSON_STANDARD_RESULT(battleHonors);
                PROCESS_JSON_STANDARD_RESULT(QMwinsInARow);
                PROCESS_JSON_STANDARD_RESULT(maxQMwinsInARow);
                PROCESS_JSON_STANDARD_RESULT(winsInARow);
                PROCESS_JSON_STANDARD_RESULT(maxWinsInARow);
                PROCESS_JSON_STANDARD_RESULT(lossesInARow);
                PROCESS_JSON_STANDARD_RESULT(maxLossesInARow);
                PROCESS_JSON_STANDARD_RESULT(disconsInARow);
                PROCESS_JSON_STANDARD_RESULT(maxDisconsInARow);
                PROCESS_JSON_STANDARD_RESULT(desyncsInARow);
                PROCESS_JSON_STANDARD_RESULT(maxDesyncsInARow);
                PROCESS_JSON_STANDARD_RESULT(builtParticleCannon);
                PROCESS_JSON_STANDARD_RESULT(builtNuke);
                PROCESS_JSON_STANDARD_RESULT(builtSCUD);
                PROCESS_JSON_STANDARD_RESULT(lastLadderPort);
                PROCESS_JSON_STANDARD_RESULT(lastLadderHost);

                #undef PROCESS_JSON_PER_GENERAL_RESULT
                #undef PROCESS_JSON_STANDARD_RESULT

                {
                    std::lock_guard<std::mutex> lock(m_playerStatsMutex);
                    m_cachedPlayerStats[userID] = stats;
                }

                NGMPEvent ev;
                ev.type = NGMPEvent::EVENT_PLAYER_STATS_RECEIVED;
                postEvent(ev);
                
                fprintf(stderr, "[NGMP] PlayerStats fetched successfully for userID=%lld\n", (long long)userID);
                fflush(stderr);
            } catch (const std::exception& e) {
                fprintf(stderr, "[NGMP] PlayerStats JSON parse error: %s\n", e.what());
                fflush(stderr);
            }
        } else {
            fprintf(stderr, "[NGMP] PlayerStats request failed (curl=%d, http=%ld)\n", res, httpCode);
            fflush(stderr);
        }
    }).detach();
}

NGMP_OnlineServices_AuthInterface::NGMP_OnlineServices_AuthInterface()
{
}

std::string NGMP_OnlineServices_AuthInterface::GetDisplayName()
{
    return NGMP_OnlineServicesManager::getInstance().getUsername();
}

std::wstring NGMP_OnlineServices_AuthInterface::GetDisplayNameW()
{
    std::string name = GetDisplayName();
    return std::wstring(name.begin(), name.end());
}

int64_t NGMP_OnlineServices_AuthInterface::GetUserID() const
{
    return NGMP_OnlineServicesManager::getInstance().getUserId();
}

std::string NGMP_OnlineServices_AuthInterface::GetAuthToken() const
{
    return NGMP_OnlineServicesManager::getInstance().getAuthToken();
}

bool NGMP_OnlineServices_AuthInterface::IsLoggedIn() const
{
    return NGMP_OnlineServicesManager::getInstance().isLoggedIn();
}

void NGMP_OnlineServices_AuthInterface::BeginLogin()
{
    NGMP_OnlineServicesManager::getInstance().beginLogin();
}

void NGMP_OnlineServices_AuthInterface::LogoutOfMyAccount()
{
    NGMP_OnlineServicesManager::getInstance().logout();
}


