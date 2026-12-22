# GeneralsX @refactor Mr. Meeseeks 21/12/2026 Modular Video Driver Subsystem

add_library(corei_video_driver_public INTERFACE)
add_library(corei_video_driver_private INTERFACE)

target_include_directories(corei_video_driver_public INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_sources(corei_video_driver_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/VideoDriver/VideoDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/VideoDriverFactory.cpp
)

target_include_directories(corei_video_driver_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

if(RTS_BUILD_OPTION_FFMPEG)
    add_subdirectory(FFmpeg)
    target_link_libraries(corei_video_driver_public INTERFACE corei_video_driver_ffmpeg_public)
    target_link_libraries(corei_video_driver_private INTERFACE corei_video_driver_ffmpeg_private)
endif()
