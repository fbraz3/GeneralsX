# DXVK runtime provisioning (Direct3D 8 -> Vulkan translation).
# GeneralsX @build Mr. Meeseeks 08/12/2026 Isolate DXVK runtime build/fetch from D3D8 API headers.

include_guard(GLOBAL)

if(NOT SAGE_GFX_DXVK)
    return()
endif()

if(APPLE)
    # macOS: Build DXVK 2.6 from source using Meson + MoltenVK
    # GeneralsX @build BenderAI 24/02/2026 - Phase 5 macOS port (Session 61)
    find_program(MESON_EXECUTABLE meson HINTS /opt/homebrew/bin /usr/local/bin)
    find_program(NINJA_EXECUTABLE ninja HINTS /opt/homebrew/bin /usr/local/bin)

    if(NOT MESON_EXECUTABLE)
        message(FATAL_ERROR "DXVK macOS build requires meson: brew install meson")
    endif()
    if(NOT NINJA_EXECUTABLE)
        message(FATAL_ERROR "DXVK macOS build requires ninja: brew install ninja")
    endif()

    # Detect host architecture so Clang targets the correct slice.
    # IMPORTANT: prefer CMAKE_OSX_ARCHITECTURES (set by the preset) over uname -m.
    if(CMAKE_OSX_ARCHITECTURES)
        list(GET CMAKE_OSX_ARCHITECTURES 0 DXVK_HOST_ARCH)
    else()
        execute_process(
            COMMAND uname -m
            OUTPUT_VARIABLE DXVK_HOST_ARCH
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
    endif()
    message(STATUS "Building DXVK ${DXVK_VERSION} for macOS/${DXVK_HOST_ARCH} with Meson (${MESON_EXECUTABLE})")

    include(ExternalProject)
    if(NOT DEFINED DXVK_LOCAL_FORK_DIR)
        if(EXISTS "${CMAKE_SOURCE_DIR}/../generalsx-dxvk/.git")
            set(DXVK_LOCAL_FORK_DIR "${CMAKE_SOURCE_DIR}/../generalsx-dxvk")
        elseif(EXISTS "${CMAKE_SOURCE_DIR}/references/fbraz3-dxvk/.git")
            set(DXVK_LOCAL_FORK_DIR "${CMAKE_SOURCE_DIR}/references/fbraz3-dxvk")
        else()
            set(DXVK_LOCAL_FORK_DIR "${CMAKE_SOURCE_DIR}/../generalsx-dxvk")
        endif()
    endif()
    option(SAGE_DXVK_USE_LOCAL_FORK "Build DXVK from local generalsx-dxvk checkout" OFF)

    if(SAGE_DXVK_USE_LOCAL_FORK AND EXISTS "${DXVK_LOCAL_FORK_DIR}/.git")
        set(DXVK_SOURCE_DIR "${DXVK_LOCAL_FORK_DIR}")
        message(STATUS "DXVK macOS build: using local fork source at ${DXVK_SOURCE_DIR}")
    else()
        set(DXVK_SOURCE_DIR "${CMAKE_BINARY_DIR}/_deps/dxvk-src-generalsx")
        message(STATUS "DXVK macOS build: using GitHub source clone at ${DXVK_SOURCE_DIR}")
    endif()
    set(DXVK_BUILD_DIR  "${CMAKE_BINARY_DIR}/_deps/dxvk-build-macos")
    set(DXVK_D3D8_LIB  "${DXVK_BUILD_DIR}/src/d3d8/libdxvk_d3d8.0.dylib")
    set(DXVK_D3D9_LIB  "${DXVK_BUILD_DIR}/src/d3d9/libdxvk_d3d9.0.dylib")

    # Detect Vulkan SDK location for Meson configuration.
    set(VULKAN_SDK_ENV "$ENV{VULKAN_SDK}")

    if(VULKAN_SDK_ENV AND EXISTS "${VULKAN_SDK_ENV}/macOS/lib/libMoltenVK.dylib")
        set(VULKAN_SDK_ENV "${VULKAN_SDK_ENV}/macOS")
        message(STATUS "DXVK macOS build: Normalized VULKAN_SDK to platform subdir: ${VULKAN_SDK_ENV}")
    endif()

    if(NOT VULKAN_SDK_ENV OR NOT EXISTS "${VULKAN_SDK_ENV}/lib/libMoltenVK.dylib")
        file(GLOB VULKAN_HOME_DIRS "$ENV{HOME}/VulkanSDK/*/macOS")
        if(VULKAN_HOME_DIRS)
            list(SORT VULKAN_HOME_DIRS)
            list(REVERSE VULKAN_HOME_DIRS)
            list(GET VULKAN_HOME_DIRS 0 POTENTIAL_SDK)
            if(EXISTS "${POTENTIAL_SDK}/lib/libMoltenVK.dylib")
                set(VULKAN_SDK_ENV "${POTENTIAL_SDK}")
            endif()
        endif()
    endif()

    if(NOT VULKAN_SDK_ENV OR NOT EXISTS "${VULKAN_SDK_ENV}/lib/libMoltenVK.dylib")
        foreach(BREW_PATH "/usr/local/Caskroom/vulkan-sdk/latest/VulkanSDK/macOS" "/opt/homebrew/Caskroom/vulkan-sdk/latest/VulkanSDK/macOS")
            if(EXISTS "${BREW_PATH}/lib/libMoltenVK.dylib")
                set(VULKAN_SDK_ENV "${BREW_PATH}")
                break()
            endif()
        endforeach()
    endif()

    if(VULKAN_SDK_ENV AND EXISTS "${VULKAN_SDK_ENV}/lib/libMoltenVK.dylib")
        message(STATUS "DXVK macOS build: Using Vulkan SDK at ${VULKAN_SDK_ENV}")
        set(VULKAN_SDK_ENV_VAR "VULKAN_SDK=${VULKAN_SDK_ENV}")
    else()
        message(WARNING "DXVK macOS build: Vulkan SDK / MoltenVK not found; Meson will search system paths")
        if(VULKAN_SDK_ENV)
            message(STATUS "  VULKAN_SDK checked: ${VULKAN_SDK_ENV}")
        endif()
        set(VULKAN_SDK_ENV_VAR "")
    endif()

    if(SAGE_DXVK_USE_LOCAL_FORK AND EXISTS "${DXVK_LOCAL_FORK_DIR}/.git")
        ExternalProject_Add(dxvk_macos_build
            SOURCE_DIR        ${DXVK_SOURCE_DIR}
            BINARY_DIR        ${DXVK_BUILD_DIR}
            DOWNLOAD_COMMAND  ""
            UPDATE_COMMAND    ""
            PATCH_COMMAND     ""
            CONFIGURE_COMMAND ${CMAKE_COMMAND} -E env CC=clang CXX=clang++ "CFLAGS=-arch ${DXVK_HOST_ARCH} -mcpu=apple-m1" "CXXFLAGS=-arch ${DXVK_HOST_ARCH} -mcpu=apple-m1" "LDFLAGS=-arch ${DXVK_HOST_ARCH}" ${VULKAN_SDK_ENV_VAR} ${MESON_EXECUTABLE} setup ${DXVK_BUILD_DIR} ${DXVK_SOURCE_DIR} --native-file ${CMAKE_SOURCE_DIR}/cmake/meson-arm64-native.ini -Ddxvk_native_wsi=sdl3 --buildtype=release --reconfigure
            BUILD_COMMAND     ${NINJA_EXECUTABLE} -C ${DXVK_BUILD_DIR} src/d3d9/libdxvk_d3d9.0.dylib src/d3d8/libdxvk_d3d8.0.dylib
            INSTALL_COMMAND   ""
            UPDATE_DISCONNECTED TRUE
        )
    else()
        set(DXVK_REMOTE_REF f66da559fd48cd55ddfebca38ed0f708c0f76a24)
        ExternalProject_Add(dxvk_macos_build
            GIT_REPOSITORY    https://github.com/generalsx-project/dxvk.git
            GIT_TAG           ${DXVK_REMOTE_REF}
            GIT_SHALLOW       FALSE
            SOURCE_DIR        ${DXVK_SOURCE_DIR}
            BINARY_DIR        ${DXVK_BUILD_DIR}
            CONFIGURE_COMMAND ${CMAKE_COMMAND} -E env CC=clang CXX=clang++ "CFLAGS=-arch ${DXVK_HOST_ARCH} -mcpu=apple-m1" "CXXFLAGS=-arch ${DXVK_HOST_ARCH} -mcpu=apple-m1" "LDFLAGS=-arch ${DXVK_HOST_ARCH}" ${VULKAN_SDK_ENV_VAR} ${MESON_EXECUTABLE} setup ${DXVK_BUILD_DIR} ${DXVK_SOURCE_DIR} --native-file ${CMAKE_SOURCE_DIR}/cmake/meson-arm64-native.ini -Ddxvk_native_wsi=sdl3 --buildtype=release --reconfigure
            BUILD_COMMAND     ${NINJA_EXECUTABLE} -C ${DXVK_BUILD_DIR} src/d3d9/libdxvk_d3d9.0.dylib src/d3d8/libdxvk_d3d8.0.dylib
            INSTALL_COMMAND   ""
            UPDATE_DISCONNECTED FALSE
        )
    endif()

    # Copy libdxvk_d3d9 + libdxvk_d3d8 to build dir and create unversioned symlinks.
    # d3d8 links against d3d9 via @rpath, so both must be present at runtime.
    add_custom_command(
        OUTPUT  "${CMAKE_BINARY_DIR}/libdxvk_d3d9.0.dylib"
                "${CMAKE_BINARY_DIR}/libdxvk_d3d8.0.dylib"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${DXVK_D3D9_LIB} "${CMAKE_BINARY_DIR}/libdxvk_d3d9.0.dylib"
        COMMAND ${CMAKE_COMMAND} -E create_symlink
                libdxvk_d3d9.0.dylib "${CMAKE_BINARY_DIR}/libdxvk_d3d9.dylib"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${DXVK_D3D8_LIB} "${CMAKE_BINARY_DIR}/libdxvk_d3d8.0.dylib"
        COMMAND ${CMAKE_COMMAND} -E create_symlink
                libdxvk_d3d8.0.dylib "${CMAKE_BINARY_DIR}/libdxvk_d3d8.dylib"
        DEPENDS dxvk_macos_build
        COMMENT "Installing libdxvk_d3d8 + libdxvk_d3d9 to build directory"
    )
    add_custom_target(dxvk_d3d8_install ALL
        DEPENDS "${CMAKE_BINARY_DIR}/libdxvk_d3d8.0.dylib"
                "${CMAKE_BINARY_DIR}/libdxvk_d3d9.0.dylib"
    )

    set(DXVK_INCLUDE_DIR "${DXVK_SOURCE_DIR}/include/native" CACHE PATH "DXVK native headers")
    set(dxvk_SOURCE_DIR "${DXVK_SOURCE_DIR}" CACHE PATH "DXVK source directory (macOS)")
    message(STATUS "DXVK source directory: ${DXVK_SOURCE_DIR}")
    message(STATUS "DXVK d3d8 library:     ${DXVK_D3D8_LIB}")

elseif(UNIX AND NOT EMSCRIPTEN)
    # Linux: Ensure DXVK native pre-built binaries are fetched
    if(NOT dxvk_SOURCE_DIR)
        FetchContent_Declare(
            dxvk
            URL ${DXVK_NATIVE_TARBALL_URL}
        )
        FetchContent_MakeAvailable(dxvk)
    endif()
    message(STATUS "Using DXVK native runtime (Linux DirectX -> Vulkan): ${dxvk_SOURCE_DIR}")
endif()
