# GeneralsX @refactor Mr. Meeseeks 12/06/2026 Modular OpenAL driver target (INTERFACE to preserve per-game PCH/include isolation)

add_library(corei_audio_driver_openal_public INTERFACE)
add_library(corei_audio_driver_openal_private INTERFACE)

if(TARGET OpenAL::OpenAL)
    # FetchContent-provided openal-soft: interface includes propagated via private target
    target_link_libraries(corei_audio_driver_openal_private INTERFACE OpenAL::OpenAL)
else()
    # System install of OpenAL (Linux with libopenal-dev, etc.)
    find_package(OpenAL REQUIRED)
    target_include_directories(corei_audio_driver_openal_private INTERFACE ${OPENAL_INCLUDE_DIR})
    target_link_libraries(corei_audio_driver_openal_private INTERFACE ${OPENAL_LIBRARY})
endif()

target_sources(corei_audio_driver_openal_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/OpenALAudioManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/OpenALAudioStream.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/OpenALAudioCache.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/OpenALAudioManager.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/OpenALAudioStream.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/OpenALAudioCache.cpp
)

target_include_directories(corei_audio_driver_openal_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
    ${CMAKE_CURRENT_SOURCE_DIR}/Source
)

# FFmpegFile.cpp is required by OpenALAudioCache for audio decoding;
# add it here when RTS_BUILD_OPTION_FFMPEG has not already provided it.
if(NOT RTS_BUILD_OPTION_FFMPEG)
    target_sources(corei_audio_driver_openal_private INTERFACE
        ${CMAKE_SOURCE_DIR}/Core/GameEngineDevice/Source/VideoDevice/FFmpeg/FFmpegFile.cpp
    )
endif()
