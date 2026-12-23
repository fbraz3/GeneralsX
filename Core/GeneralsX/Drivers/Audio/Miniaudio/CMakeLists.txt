# GeneralsX @refactor Mr. Meeseeks 12/06/2026 Modular MiniAudio driver target (INTERFACE to preserve per-game PCH/include isolation)

add_library(corei_audio_driver_miniaudio_public INTERFACE)
add_library(corei_audio_driver_miniaudio_private INTERFACE)

if(NOT TARGET miniaudio_lib)
    message(FATAL_ERROR "SAGE_USE_MINIAUDIO is ON but miniaudio_lib target not found. Include cmake/miniaudio.cmake first.")
endif()

set(MINIAUDIO_DRIVER_SRC
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/MiniAudioManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/MiniAudioStream.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/MiniAudioManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/MiniAudioStream.cpp
)

if(RTS_BUILD_OPTION_FFMPEG AND NOT EMSCRIPTEN)
    list(APPEND MINIAUDIO_DRIVER_SRC
        ${CMAKE_CURRENT_SOURCE_DIR}/Include/MiniAudioMusicStream.h
        ${CMAKE_CURRENT_SOURCE_DIR}/Source/MiniAudioMusicStream.cpp
    )
endif()

target_sources(corei_audio_driver_miniaudio_private INTERFACE ${MINIAUDIO_DRIVER_SRC})

target_include_directories(corei_audio_driver_miniaudio_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(corei_audio_driver_miniaudio_private INTERFACE
    miniaudio_lib
)
