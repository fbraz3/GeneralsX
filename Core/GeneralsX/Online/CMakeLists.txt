# GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolated NGMP / GeneralsOnline module
# CRITICAL: Link corei_gx_online_public and corei_gx_online_private ONLY into z_gameengine
# (never corei_gameengine_public) so LoadScreen.cpp/UserPreferences.cpp do not pull NGMP into Generals base.

add_library(corei_gx_online_public INTERFACE)
add_library(corei_gx_online_private INTERFACE)

target_include_directories(corei_gx_online_public INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include
)

target_sources(corei_gx_online_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/GeneralsX/Online/OnlineLifecycle.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/OnlineLifecycle.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/OnlineServices_Manager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/OnlineServices_Auth.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/OnlineServices_LobbyInterface.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/OnlineServices_RoomsInterface.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/OnlineServices_StatsInterface.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/OnlineServices_SocialInterface.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/NGMP_types.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/NGMP_interfaces.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/NGMP_json.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/NGMPGame.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/NGMP_Helpers.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/NGMPWebSocket.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/ngmp_curl_utils.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/NetworkMesh.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/NextGenTransport.h
    ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Include/GameNetwork/GeneralsOnline/PluginInterfaces.h
)

if(SAGE_USE_NGMP)
    target_sources(corei_gx_online_private INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/OnlineServices_Init.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/OnlineServices_Auth.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/OnlineServices_Manager.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/OnlineServices_WebSocket.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/OnlineServices_LobbyInterface.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/OnlineServices_RoomsInterface.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/OnlineServices_StatsInterface.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/OnlineServices_SocialInterface.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/NGMPGame.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/NGMP_Helpers.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/NetworkMesh.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/NGMP/Source/Core/NextGenTransport.cpp
    )
endif()
