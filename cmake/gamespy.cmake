set(GS_OPENSSL FALSE)
set(GAMESPY_SERVER_NAME "server.cnc-online.net")

if(WIN32 AND NOT DEFINED gamespy_SHARED_LIBS)
    # GeneralsX @feature fbraz 26/11/2026 Windows DLLs do not auto-export data globals (gcd_gamename, gcd_secret_key);
    # keep GameSpy static on WIN32 even when SDL3_image sets BUILD_SHARED_LIBS=ON in cache.
    set(gamespy_SHARED_LIBS OFF CACHE BOOL "Build GameSpy as a static library on Windows" FORCE)
endif()

FetchContent_Declare(
    gamespy
    GIT_REPOSITORY https://github.com/TheSuperHackers/GamespySDK.git
    GIT_TAG        b1b77d8f1f30d289b4b4910d305a377f706a0bf7
)

if(SAGE_USE_GAMESPY)
    FetchContent_MakeAvailable(gamespy)

    # The SDK passes GSI_WINSOCK2 to consumers, so the GameSpy headers include winsock2.h.
    # The game code does not define WIN32_LEAN_AND_MEAN, so windows.h already includes winsock.h,
    # and winsock2.h then redefines every socket type. GS_WINSOCK2 OFF would build the SDK itself with winsock1.
    # TheSuperHackers @todo Define WIN32_LEAN_AND_MEAN for the whole project, then remove this block.
    get_target_property(GAMESPY_INTERFACE_DEFINITIONS gamespy INTERFACE_COMPILE_DEFINITIONS)
    if(GAMESPY_INTERFACE_DEFINITIONS)
        list(REMOVE_ITEM GAMESPY_INTERFACE_DEFINITIONS GSI_WINSOCK2)
        set_target_properties(gamespy PROPERTIES INTERFACE_COMPILE_DEFINITIONS "${GAMESPY_INTERFACE_DEFINITIONS}")
    endif()
else()
    # GeneralsX @build Codex 04/08/2026 Preserve shared data declarations without linking unsupported browser sockets.
    FetchContent_GetProperties(gamespy)
    if(NOT gamespy_POPULATED)
        FetchContent_Populate(gamespy)
    endif()
    add_library(gamespy_disabled INTERFACE)
    target_include_directories(gamespy_disabled INTERFACE
        ${gamespy_SOURCE_DIR}/include
        ${gamespy_SOURCE_DIR}/include/gamespy
    )
    add_library(gamespy::gamespy ALIAS gamespy_disabled)
endif()
