# Direct3D 8 API header provisioning (header-only contract, decoupled from DXVK runtime build).
# GeneralsX @build Mr. Meeseeks 08/12/2026 Decouple D3D8 API headers from DXVK runtime.

include_guard(GLOBAL)

if(NOT TARGET d3d8_headers)
    add_library(d3d8_headers INTERFACE)
endif()

if(SAGE_USE_DX8)
    # Windows: Fetch min-dx8-sdk for native DirectX 8
    FetchContent_Declare(
        dx8
        GIT_REPOSITORY https://github.com/TheSuperHackers/min-dx8-sdk.git
        GIT_TAG        7bddff8c01f5fb931c3cb73d4aa8e66d303d97bc
    )
    FetchContent_MakeAvailable(dx8)
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4 AND EXISTS "${dx8_SOURCE_DIR}/d3dx8.lib")
        target_link_libraries(d3d8lib INTERFACE "${dx8_SOURCE_DIR}/d3dx8.lib")
    endif()
    # Strip min-dx8-sdk's x86 import libs from Win64 links (LNK1112); Windows SDK supplies x64 dinput8/dxguid,
    # CompatLib supplies static d3dx8, and d3d8 is loaded at runtime by dx8wrapper.cpp.
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        get_target_property(_dx8_link_dirs d3d8lib INTERFACE_LINK_DIRECTORIES)
        if(_dx8_link_dirs)
            list(REMOVE_ITEM _dx8_link_dirs "${dx8_SOURCE_DIR}" "${dx8_SOURCE_DIR}/lib")
            set_target_properties(d3d8lib PROPERTIES INTERFACE_LINK_DIRECTORIES "${_dx8_link_dirs}")
        endif()
        get_target_property(_dx8_link_libs d3d8lib INTERFACE_LINK_LIBRARIES)
        if(_dx8_link_libs)
            list(REMOVE_ITEM _dx8_link_libs "d3d8")
            set_target_properties(d3d8lib PROPERTIES INTERFACE_LINK_LIBRARIES "${_dx8_link_libs}")
        endif()
    endif()
    set(SAGE_D3D8_HEADER_INCLUDE_DIRS "${dx8_SOURCE_DIR}/include" CACHE INTERNAL "Direct3D 8 API header include directories")
    target_include_directories(d3d8_headers INTERFACE ${SAGE_D3D8_HEADER_INCLUDE_DIRS})
    message(STATUS "Using DirectX 8 SDK (Windows native): ${dx8_SOURCE_DIR}")

elseif(WIN32)
    message(FATAL_ERROR "SAGE_USE_DX8=OFF is not supported on Windows. Set SAGE_USE_DX8=ON so headers come from min-dx8-sdk.")

else()
    # Linux, macOS, and Emscripten: provide Wine-compatible DirectX 8 API headers at configure time
    # without requiring Meson, Vulkan SDK, or DXVK compilation.
    if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND SAGE_GFX_DXVK)
        FetchContent_Declare(
            dxvk
            URL ${DXVK_NATIVE_TARBALL_URL}
        )
        FetchContent_MakeAvailable(dxvk)
        set(SAGE_D3D8_HEADER_INCLUDE_DIRS "${dxvk_SOURCE_DIR}/include/dxvk" CACHE INTERNAL "Direct3D 8 API header include directories")
    else()
        FetchContent_Declare(
            d3d8_unix_headers
            URL ${DXVK_NATIVE_TARBALL_URL}
        )
        FetchContent_MakeAvailable(d3d8_unix_headers)
        set(SAGE_D3D8_HEADER_INCLUDE_DIRS "${d3d8_unix_headers_SOURCE_DIR}/include/dxvk" CACHE INTERNAL "Direct3D 8 API header include directories")
    endif()

    target_include_directories(d3d8_headers INTERFACE ${SAGE_D3D8_HEADER_INCLUDE_DIRS})
    message(STATUS "Direct3D 8 API headers: ${SAGE_D3D8_HEADER_INCLUDE_DIRS}")
endif()
