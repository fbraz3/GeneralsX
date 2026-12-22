# GeneralsX @refactor Mr. Meeseeks 21/12/2026 Unified CompatLib header contract
# On Windows expose only the four d3dx8 headers so CompatLib's POSIX windows.h never shadows the Windows SDK.
add_library(corei_gx_compatlib_headers INTERFACE)
if(WIN32)
    set(GX_COMPATLIB_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/compatlib-d3dx8-only")
    file(MAKE_DIRECTORY "${GX_COMPATLIB_INCLUDE_DIR}")
    foreach(_d3dx_hdr IN ITEMS d3dx8.h d3dx8core.h d3dx8math.h d3dx8tex.h)
        configure_file(
            "${CMAKE_CURRENT_SOURCE_DIR}/Include/${_d3dx_hdr}"
            "${GX_COMPATLIB_INCLUDE_DIR}/${_d3dx_hdr}"
            COPYONLY)
    endforeach()
    target_include_directories(corei_gx_compatlib_headers INTERFACE "${GX_COMPATLIB_INCLUDE_DIR}")
elseif(UNIX)
    set(GX_COMPATLIB_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Include")
    target_include_directories(corei_gx_compatlib_headers INTERFACE "${GX_COMPATLIB_INCLUDE_DIR}")
endif()

# On 64-bit Windows, macOS, and Linux: use our d3dx8 implementation (box filter + GLM for math helpers)
# GeneralsX @build BenderAI 24/02/2026 Phase 5 - Skip d3dx8 on macOS/Linux due to GLI/GLM ambiguity
# GeneralsX @build felipebraz 20/06/2025 - Also build d3dx8 STATIC on macOS (D3DX math/texture stubs required for link)
# GeneralsX @bugfix felipebraz 02/03/2026 - Build real d3dx8 STATIC on Linux too (D3DXGetFVFVertexSize / D3DXLoadSurfaceFromSurface required for link)
# d3dx8 is a math/texture helper stub; core game code doesn't require it
if((WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8) OR APPLE OR (UNIX AND NOT APPLE))
list(APPEND SOURCE_D3DX_COMPAT
    d3dx8_compat.cpp
    d3dx8math.cpp
)

list(TRANSFORM SOURCE_D3DX_COMPAT PREPEND "Source/")

add_library(d3dx8 STATIC ${SOURCE_D3DX_COMPAT})
set_property(TARGET d3dx8 PROPERTY CXX_STANDARD 17)

# TheSuperHackers @build 09/02/2025 Bender
# Use vcpkg find_package (like fighter19) instead of FetchContent
# This ensures compatible GLM versions via vcpkg baseline
if(NOT SAGE_USE_GLM)
    message(FATAL_ERROR "GLM is required for d3dx8 compatibility layer")
endif()

find_package(glm CONFIG REQUIRED)
target_link_libraries(d3dx8 PUBLIC glm::glm)

# d3dx8 needs bittype.h from WWLib for Win32 types (DWORD, BYTE, UINT, etc.)
# Add only WWLib directory (not full core_wwcommon to avoid d3d8.h conflicts from WWAudio)
# GeneralsX @build Copilot 25/11/2026 Never publish CompatLib/Include directly on Windows (POSIX windows.h shim).
if(NOT GX_COMPATLIB_INCLUDE_DIR)
    if(WIN32)
        set(GX_COMPATLIB_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/compatlib-d3dx8-only")
        file(MAKE_DIRECTORY "${GX_COMPATLIB_INCLUDE_DIR}")
        foreach(_d3dx_hdr IN ITEMS d3dx8.h d3dx8core.h d3dx8math.h d3dx8tex.h)
            configure_file(
                "${CMAKE_CURRENT_SOURCE_DIR}/Include/${_d3dx_hdr}"
                "${GX_COMPATLIB_INCLUDE_DIR}/${_d3dx_hdr}"
                COPYONLY)
        endforeach()
    else()
        set(GX_COMPATLIB_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Include")
    endif()
endif()
target_include_directories(d3dx8 PUBLIC 
    ${GX_COMPATLIB_INCLUDE_DIR}
    ${CMAKE_SOURCE_DIR}/Core/Libraries/Source/WWVegas/WWLib
)

# Link d3dx8 to d3d8lib to get DirectX8 headers (min-dx8-sdk or DXVK)
target_link_libraries(d3dx8 PUBLIC d3d8lib)

elseif(UNIX)
# Unix only: Create empty d3dx8 stub library to satisfy d3d8lib linkage.
# Win32 uses the native d3dx8 library supplied by min-dx8-sdk.
add_library(d3dx8 INTERFACE)
target_link_libraries(d3dx8 INTERFACE d3d8lib)
endif()

# GeneralsX @build Mr. Meeseeks 08/12/2026 Wire d3d8_headers (header-only contract) into d3d8lib.
if(NOT TARGET d3d8_headers)
    message(FATAL_ERROR "d3d8_headers target missing! Ensure cmake/d3d8-headers.cmake was included")
endif()
target_link_libraries(d3d8lib INTERFACE d3d8_headers)

if(SAGE_USE_DX8)
    if(NOT dx8_SOURCE_DIR)
        message(FATAL_ERROR "DirectX 8 SDK (min-dx8-sdk) not fetched! Ensure cmake/d3d8-headers.cmake was included")
    endif()
    if(NOT (MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8))
        target_link_directories(d3d8lib INTERFACE
            ${dx8_SOURCE_DIR}/lib
        )
    endif()
elseif(SAGE_GFX_DXVK AND UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND dxvk_SOURCE_DIR)
    target_link_directories(d3d8lib INTERFACE
        ${dxvk_SOURCE_DIR}/lib
    )
endif()

if (UNIX)
set(SOURCE_COMPAT
    module_compat.cpp
    string_compat.cpp
    thread_compat.cpp
    time_compat.cpp
    wchar_compat.cpp
    wnd_compat.cpp
)

list(TRANSFORM SOURCE_COMPAT PREPEND "Source/")

add_library(CompatLib STATIC ${SOURCE_COMPAT})

# GeneralsX @build BenderAI 24/02/2026 Phase 5 - Require C++17 for std::filesystem in compat headers
set_property(TARGET CompatLib PROPERTY CXX_STANDARD 17)
set_property(TARGET d3dx8 PROPERTY CXX_STANDARD 17)

# GeneralsX @build Mr. Meeseeks 08/12/2026 d3d8_headers provides configure-time headers; CompatLib/d3dx8 no longer wait for dxvk_macos_build.

target_include_directories(CompatLib PUBLIC 
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

# GeneralsX @build BenderAI 10/02/2026
# Fighter19 pattern: d3d8lib (INTERFACE) links TO CompatLib
# This makes CompatLib includes transitively available to all targets linking d3d8lib
# REVERSED from previous (CompatLib linking TO d3d8lib)
target_link_libraries(d3d8lib INTERFACE CompatLib)

# CompatLib needs d3dx8 for D3DX types
# SDL3 headers available via vcpkg but linking happens in GameEngineDevice/Main
target_link_libraries(CompatLib PUBLIC d3dx8)

endif()