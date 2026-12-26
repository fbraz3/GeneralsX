# GeneralsX @refactor Mr. Meeseeks 12/06/2026 Modular Audio Driver Subsystem

add_library(corei_audio_driver_public INTERFACE)
add_library(corei_audio_driver_private INTERFACE)

target_include_directories(corei_audio_driver_public INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(corei_audio_driver_public INTERFACE
    core_gx_perf_stats
)

target_sources(corei_audio_driver_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/AudioDriver/AudioDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/AudioDriver/IAudioStream.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Null/Include/NullAudioManager.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/AudioDriverFactory.cpp
)

target_include_directories(corei_audio_driver_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
    ${CMAKE_CURRENT_SOURCE_DIR}/Null/Include
)

if(SAGE_USE_OPENAL)
    add_subdirectory(OpenAL)
    target_link_libraries(corei_audio_driver_public INTERFACE corei_audio_driver_openal_public)
    target_link_libraries(corei_audio_driver_private INTERFACE corei_audio_driver_openal_private)
endif()

if(SAGE_USE_MINIAUDIO)
    add_subdirectory(Miniaudio)
    target_link_libraries(corei_audio_driver_public INTERFACE corei_audio_driver_miniaudio_public)
    target_link_libraries(corei_audio_driver_private INTERFACE corei_audio_driver_miniaudio_private)
endif()
