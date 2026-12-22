# GeneralsX @refactor Mr. Meeseeks 21/12/2026 Unified SDL3 platform abstraction module

# Public OS utility library (links SDL3 PRIVATE so SDL3 headers never leak into GameEngine)
add_library(core_gx_platform_os STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Source/PlatformOS.cpp
)

target_include_directories(core_gx_platform_os
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

if(SAGE_USE_SDL3)
    target_link_libraries(core_gx_platform_os PRIVATE core_config SDL3::SDL3)
elseif(WIN32)
    target_link_libraries(core_gx_platform_os PRIVATE core_config shell32)
else()
    target_link_libraries(core_gx_platform_os PRIVATE core_config)
endif()

# Public facade target (zero SDL3 header exposure)
add_library(corei_gx_platform_public INTERFACE)
target_include_directories(corei_gx_platform_public INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)
target_link_libraries(corei_gx_platform_public INTERFACE
    core_gx_platform_os
)

# Private SDL3 implementation target (compiled inside each game's GameEngineDevice context)
add_library(corei_gx_platform_private INTERFACE)

if(SAGE_USE_SDL3 OR NOT WIN32)
    target_include_directories(corei_gx_platform_private INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Include
    )
    target_sources(corei_gx_platform_private INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Include/SDL3Platform/SDL3GameEngine.h
        ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Include/SDL3Platform/SDL3Keyboard.h
        ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Include/SDL3Platform/SDL3Mouse.h
        ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Include/SDL3Platform/SDL3SplashScreen.h
        ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Source/SDL3Window.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Source/SDL3GameEngine.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Source/SDL3Keyboard.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Source/SDL3Mouse.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Source/SDL3PlatformFactory.cpp
    )
    if(EMSCRIPTEN)
        target_sources(corei_gx_platform_private INTERFACE
            ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Source/SDL3EmscriptenBridge.cpp
        )
    endif()
    if(NOT WIN32)
        target_sources(corei_gx_platform_private INTERFACE
            ${CMAKE_CURRENT_SOURCE_DIR}/SDL3/Source/SDL3OSDisplay.cpp
        )
    endif()
    if(SAGE_USE_SDL3)
        target_link_libraries(corei_gx_platform_private INTERFACE sdl3lib)
    endif()
endif()
