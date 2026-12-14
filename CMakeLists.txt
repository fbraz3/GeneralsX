cmake_minimum_required(VERSION 3.28)

# Use packagename_ROOT for FindPackage.
if(POLICY CMP0074)
    cmake_policy(SET CMP0074 NEW)
endif()

# Disable default MSVC setting CRT type so we can set it ourselves.
if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

# Disable default MSVC warning level so we can set it ourselves.
if(POLICY CMP0092)
    cmake_policy(SET CMP0092 NEW)
endif()

# Allow specifying MSVC debug configurations.
#if(POLICY CMP0141)
#    cmake_policy(SET CMP0141 NEW)
#endif()

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_SOURCE_DIR}/cmake/")

include(FeatureSummary)
include(CMakeDependentOption)

# We don't support in tree builds, so help people make the right choice.
if (CMAKE_BINARY_DIR STREQUAL CMAKE_SOURCE_DIR)
    message(FATAL_ERROR "Building in-source is not supported! Create a build dir and remove ${CMAKE_SOURCE_DIR}/CMakeCache.txt")
endif()

# Define VCPKG feature before the project block
# since they need to be initialized before the toolchain is
include(cmake/config-vcpkg.cmake)

# Top level project, doesn't really affect anything.
project(genzh LANGUAGES C CXX)

# GeneralsX @build BenderAI 10/02/2026
# Linux port: Make CompatLib headers globally accessible so Core libraries (WWLib, WWMath, etc.)
# can access platform compatibility types when building for non-Windows platforms
if(UNIX)
    include_directories(${CMAKE_SOURCE_DIR}/Generals/Code/CompatLib/Include)
endif()

# Compiler cache (ccache) – must be included before compilers.cmake so the
# launcher is registered before CMake finalizes the compiler selection.
include(cmake/ccache.cmake)

# This file handles extra settings wanted/needed for different compilers.
include(cmake/compilers.cmake)

# Debug symbol stripping for Release builds (MinGW)
include(cmake/debug_strip.cmake)

include(FetchContent)

# GeneralsX @build Mr. Meeseeks 08/12/2026 Normalize graphics driver options early.
include(cmake/graphics-options.cmake)

# GeneralsX @feature Configure WebAssembly, WebGPU, and WebGL2 before backend selection.
if(EMSCRIPTEN)
    include(cmake/emscripten.cmake)
endif()

if(SAGE_GFX_WEBGPU)
    include(cmake/webgpu.cmake)
endif()

if(SAGE_GFX_WEBGL2)
    include(cmake/webgl.cmake)
endif()

# MinGW-w64 specific configuration
if(MINGW)
    include(cmake/mingw.cmake)
endif()

# Always include Direct3D 8 API headers (decoupled from DXVK runtime)
include(cmake/d3d8-headers.cmake)
include(cmake/dxvk.cmake)

# GeneralsX @build BenderAI 10/02/2026
# Linux/macOS port: Make D3D8/Wine compatibility headers accessible globally so Core libraries
# (Debug, WWLib, WWMath, etc.) can access platform compatibility and Windows base types
if(UNIX AND SAGE_D3D8_HEADER_INCLUDE_DIRS)
    include_directories(${SAGE_D3D8_HEADER_INCLUDE_DIRS})
endif()

# SDL3 windowing/input for Linux builds (Phase 1)
# GeneralsX @build BenderAI 11/02/2026
if(SAGE_USE_SDL3)
    include(cmake/sdl3.cmake)
endif()

if (IS_VS6_BUILD)
    include(cmake/stlport.cmake)
else()
    add_library(stlport INTERFACE)
endif()

include(cmake/config.cmake)
include(cmake/icu.cmake)
include(cmake/gamespy.cmake)
if (IS_VS6_BUILD)
    add_library(gamemath INTERFACE)
else()
    include(cmake/gamemath.cmake)
endif()
include(cmake/lzhl.cmake)
include(cmake/stb.cmake)

# GeneralsX @bugfix fbraz 10/03/2026 Include openal.cmake here (before Core subdirectory)
# so OpenAL::OpenAL target is available when Core/GameEngineDevice/CMakeLists.txt processes.
# openal.cmake is self-guarded with if(SAGE_USE_OPENAL), so this is always safe to include.
include(cmake/openal.cmake)

# GeneralsX @feature fbraz 11/06/2026 Include miniaudio.cmake here (before Core subdirectory)
# so miniaudio_lib target is available when Core/GameEngineDevice/CMakeLists.txt processes.
# miniaudio.cmake is self-guarded with if(SAGE_USE_MINIAUDIO), so this is always safe to include.
include(cmake/miniaudio.cmake)

# GeneralsX @feature BenderAI 21/04/2026 libcurl for in-game update checker (SAGE_UPDATE_CHECK builds)
# curl.cmake is self-guarded with if(SAGE_UPDATE_CHECK), so always safe to include.
include(cmake/curl.cmake)

# GeneralsX @feature GeneralsOnline NGMP protocol dependency setup
include(cmake/ngmp.cmake)

if(RTS_BUILD_OPTION_TESTS)
    # Must come before the subdirectories that add tests.
    enable_testing()
    include(cmake/googletest.cmake)
endif()

if(RTS_BUILD_OPTION_BENCHMARKS)
    include(cmake/googlebenchmark.cmake)
endif()

add_subdirectory(Dependencies)

add_subdirectory(resources)

add_subdirectory(Core)

# GeneralsX @bugfix GitHubCopilot 14/04/2026 CompatLib must be configured on UNIX (and Win64) even when
# only Generals (not ZH) is built. On UNIX it sets up d3d8lib INTERFACE includes for DXVK headers;
# on Win64 it builds static d3dx8 and strips x86 libs from d3d8lib. When ZH is built,
# GeneralsMD/Code/CMakeLists.txt already includes CompatLib via add_subdirectory.
if((UNIX OR (WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)) AND NOT RTS_BUILD_ZEROHOUR)
    add_subdirectory(GeneralsMD/Code/CompatLib)
endif()

# SagePatch (casual QoL extras: screenshot, cursor lock, brightness, etc.)
# Must be added before the game targets so sage_patch target exists when we
# declare the dependency below.
if(RTS_BUILD_OPTION_SAGE_PATCH AND SAGE_USE_SDL3)
    add_subdirectory(Patches/SagePatch)
endif()

# GeneralsX @feature fbraz3 14/10/2026 Build generalsx.big archive from assets/generalsx-big
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(GENERALSX_BIG_OUTPUT "${CMAKE_BINARY_DIR}/generalsx.big")
file(GLOB_RECURSE GENERALSX_BIG_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/generalsx-big/*")
set(GENERALSX_BIG_MANIFEST "${CMAKE_BINARY_DIR}/generalsx_big_manifest.txt")
string(REPLACE ";" "\n" GENERALSX_BIG_MANIFEST_CONTENT "${GENERALSX_BIG_SOURCES}")
file(GENERATE OUTPUT "${GENERALSX_BIG_MANIFEST}" CONTENT "${GENERALSX_BIG_MANIFEST_CONTENT}\n")
add_custom_command(
    OUTPUT "${GENERALSX_BIG_OUTPUT}"
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/scripts/tooling/build_big.py" pack "${CMAKE_CURRENT_SOURCE_DIR}/assets/generalsx-big" "${GENERALSX_BIG_OUTPUT}"
    DEPENDS ${GENERALSX_BIG_SOURCES} "${CMAKE_CURRENT_SOURCE_DIR}/scripts/tooling/build_big.py" "${GENERALSX_BIG_MANIFEST}"
    COMMENT "Building generalsx.big archive"
    VERBATIM
)
add_custom_target(generalsx_big ALL DEPENDS "${GENERALSX_BIG_OUTPUT}")

# Add main build targets
if(RTS_BUILD_ZEROHOUR)
    add_subdirectory(GeneralsMD)
    if(TARGET sage_patch)
        add_dependencies(z_generals sage_patch)
    endif()
    if(TARGET dxvk_d3d8_install)
        add_dependencies(z_generals dxvk_d3d8_install)
    endif()
    add_dependencies(z_generals generalsx_big)
endif()

if(RTS_BUILD_GENERALS)
    add_subdirectory(Generals)
    if(TARGET sage_patch)
        add_dependencies(g_generals sage_patch)
    endif()
    if(TARGET dxvk_d3d8_install)
        add_dependencies(g_generals dxvk_d3d8_install)
    endif()
    add_dependencies(g_generals generalsx_big)
endif()

option(RTS_BUILD_MAPEDITOR "Build the Qt 6 WorldBuilder / MapEditor" OFF)
if(RTS_BUILD_MAPEDITOR)
    add_subdirectory(Core/Tools/MapEditor)
endif()

if(RTS_BUILD_OPTION_TESTS)
    add_subdirectory(Tests)
endif()

if(RTS_BUILD_OPTION_BENCHMARKS)
    add_subdirectory(Benchmarks)
endif()

feature_summary(WHAT ENABLED_FEATURES DESCRIPTION "Enabled features:")
feature_summary(WHAT DISABLED_FEATURES DESCRIPTION "Disabled features:")
