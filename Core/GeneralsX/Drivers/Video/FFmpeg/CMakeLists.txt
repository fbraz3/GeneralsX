# GeneralsX @refactor Mr. Meeseeks 21/12/2026 Modular FFmpeg video backend

add_library(corei_video_driver_ffmpeg_public INTERFACE)
add_library(corei_video_driver_ffmpeg_private INTERFACE)

if(RTS_BUILD_OPTION_FFMPEG)
    if(WIN32 AND MSVC)
        # GeneralsX @build Copilot 25/11/2026 Resolve vcpkg FFmpeg on MSVC via cmake/FindFFmpeg.cmake (no pkg-config needed)
        find_package(FFmpeg REQUIRED COMPONENTS AVCODEC AVFORMAT AVUTIL SWSCALE SWRESAMPLE)
        set(_FFMPEG_TARGET_OR_LIBS ${FFMPEG_LIBRARIES})
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET libavcodec libavformat libavutil libswscale)
        if(APPLE AND CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64")
            # GeneralsX @build bulle21 28/12/2026 Static FFmpeg already lists its frameworks in INTERFACE_LINK_LIBRARIES.
            # CMake deduplicates the repeated "-framework" in INTERFACE_LINK_OPTIONS and breaks the link line.
            set_property(TARGET PkgConfig::FFMPEG PROPERTY INTERFACE_LINK_OPTIONS "")
        endif()
        set(_FFMPEG_TARGET_OR_LIBS PkgConfig::FFMPEG)
    endif()

    if(FFMPEG_FOUND)
        target_include_directories(corei_video_driver_ffmpeg_public INTERFACE
            ${CMAKE_CURRENT_SOURCE_DIR}/Include
        )
        target_compile_definitions(corei_video_driver_ffmpeg_public INTERFACE RTS_HAS_FFMPEG)

        target_sources(corei_video_driver_ffmpeg_private INTERFACE
            ${CMAKE_CURRENT_SOURCE_DIR}/Include/FFmpegVideo/FFmpegFile.h
            ${CMAKE_CURRENT_SOURCE_DIR}/Include/FFmpegVideo/FFmpegVideoPlayer.h
            ${CMAKE_CURRENT_SOURCE_DIR}/Source/FFmpegFile.cpp
            ${CMAKE_CURRENT_SOURCE_DIR}/Source/FFmpegVideoPlayer.cpp
        )
        target_include_directories(corei_video_driver_ffmpeg_private INTERFACE
            ${CMAKE_CURRENT_SOURCE_DIR}/Include
            ${FFMPEG_INCLUDE_DIRS}
        )
        target_link_libraries(corei_video_driver_ffmpeg_private INTERFACE
            ${_FFMPEG_TARGET_OR_LIBS}
        )
    endif()
endif()
