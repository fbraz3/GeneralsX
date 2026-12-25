# Do we want to build extra SDK stuff or just the game binary?
option(RTS_BUILD_CORE_TOOLS "Build core tools" ON)
option(RTS_BUILD_CORE_EXTRAS "Build core extra tools/tests" OFF)
option(RTS_BUILD_ZEROHOUR "Build Zero Hour code." ON)
option(RTS_BUILD_GENERALS "Build Generals code." ON)
option(RTS_BUILD_OPTION_PROFILE "Build code with the \"Profile\" configuration." OFF)
option(RTS_BUILD_OPTION_PROFILE_TRACY "Build code with Tracy profiling enabled." OFF)
option(RTS_BUILD_OPTION_DEBUG "Build code with the \"Debug\" configuration." OFF)
option(RTS_BUILD_OPTION_ASAN "Build code with Address Sanitizer." OFF)
option(RTS_BUILD_OPTION_LTO "Enable ThinLTO / Link-Time Optimization for Release/RelWithDebInfo builds" OFF)
option(RTS_BUILD_OPTION_VC6_FULL_DEBUG "Build VC6 with full debug info." OFF)
option(RTS_BUILD_OPTION_FFMPEG "Enable FFmpeg support" OFF)
option(RTS_BUILD_OPTION_DEEP_CRC "Enable deep CRC snapshots on sync mismatch" ON)
# GeneralsX @feature Codex 26/11/2026 Select the simulation tick rate for both game executables.
option(RTS_EXPERIMENTAL_60HZ_SIMULATION "Use 60 Hz for multiplayer and as the single-player default" OFF)

# Linux/macOS audio and windowing options
option(SAGE_USE_SDL3 "Use SDL3 for windowing/input (Linux/macOS)" OFF)
option(SAGE_USE_OPENAL "Use OpenAL for audio backend (Linux/macOS) [LEGACY/DEPRECATED]" OFF)
option(SAGE_USE_MINIAUDIO "Use MiniAudio for audio backend (Linux/macOS)" OFF)
option(SAGE_USE_GAMESPY "Enable legacy GameSpy networking" ON)

# GeneralsX @feature BenderAI 21/04/2026 In-game update checker via GitHub Releases API (SDL3+libcurl builds only)
# Default ON when SDL3 is enabled, but only if the user has not explicitly set SAGE_UPDATE_CHECK.
# An explicit -DSAGE_UPDATE_CHECK=OFF on the cmake command line is always respected.
if(NOT DEFINED CACHE{SAGE_UPDATE_CHECK})
    set(SAGE_UPDATE_CHECK "${SAGE_USE_SDL3}" CACHE BOOL "Enable in-game update check via GitHub Releases API")
endif()

# Note: SAGE_USE_DX8, SAGE_USE_MOLTENVK, SAGE_USE_WEBGPU, and SAGE_GFX_* are declared in cmake/graphics-options.cmake.

# SagePatch — optional QoL features for casual play (screenshot, cursor lock,
# brightness, camera/scroll INI overrides). Compiles to a separate shared lib
# that is loaded via DYLD_INSERT_LIBRARIES (macOS) / LD_PRELOAD (Linux) at runtime.
option(RTS_BUILD_OPTION_SAGE_PATCH "Build SagePatch QoL extras (macOS/Linux, requires SDL3)" ON)
cmake_dependent_option(RTS_BUILD_OPTION_TESTS "Build the unit tests." OFF "NOT IS_VS6_BUILD" OFF)
cmake_dependent_option(RTS_BUILD_OPTION_BENCHMARKS "Build the benchmarks." OFF "NOT IS_VS6_BUILD" OFF)

if(NOT RTS_BUILD_ZEROHOUR AND NOT RTS_BUILD_GENERALS)
    set(RTS_BUILD_ZEROHOUR TRUE)
    message("You must select one project to build, building Zero Hour by default.")
endif()

add_feature_info(CoreTools RTS_BUILD_CORE_TOOLS "Build Core Mod Tools")
add_feature_info(CoreExtras RTS_BUILD_CORE_EXTRAS "Build Core Extra Tools/Tests")
add_feature_info(ZeroHourStuff RTS_BUILD_ZEROHOUR "Build Zero Hour code")
add_feature_info(GeneralsStuff RTS_BUILD_GENERALS "Build Generals code")
add_feature_info(ProfileBuild RTS_BUILD_OPTION_PROFILE "Building as a \"Profile\" build")
add_feature_info(DebugBuild RTS_BUILD_OPTION_DEBUG "Building as a \"Debug\" build")
add_feature_info(AddressSanitizer RTS_BUILD_OPTION_ASAN "Building with address sanitizer")
add_feature_info(LinkTimeOptimization RTS_BUILD_OPTION_LTO "Enable ThinLTO / Link-Time Optimization for Release/RelWithDebInfo builds")
add_feature_info(Vc6FullDebug RTS_BUILD_OPTION_VC6_FULL_DEBUG "Building VC6 with full debug info")
add_feature_info(FFmpegSupport RTS_BUILD_OPTION_FFMPEG "Building with FFmpeg support")
add_feature_info(DeepCRC RTS_BUILD_OPTION_DEEP_CRC "Enable deep CRC snapshots on sync mismatch")
add_feature_info(Experimental60HzSimulation RTS_EXPERIMENTAL_60HZ_SIMULATION "Use 60 Hz for multiplayer and as the single-player default")
add_feature_info(SDL3Windowing SAGE_USE_SDL3 "Using SDL3 for windowing (Linux/macOS)")
add_feature_info(OpenALAudio SAGE_USE_OPENAL "Using OpenAL for audio (Legacy/Deprecated)")
add_feature_info(MiniAudioAudio SAGE_USE_MINIAUDIO "Using MiniAudio for audio (Linux/macOS - Primary)")
add_feature_info(GameSpySupport SAGE_USE_GAMESPY "Using legacy GameSpy networking")
add_feature_info(DXVKGraphics SAGE_GFX_DXVK "Using DXVK graphics driver (Direct3D 8 -> Vulkan)")
add_feature_info(D3D8To9Graphics SAGE_GFX_D3D8TO9 "Using embedded d3d8to9 graphics driver (Direct3D 8 -> Direct3D 9)")
add_feature_info(D3D11Graphics SAGE_GFX_D3D11 "Native Windows Direct3D 11 graphics driver")
add_feature_info(D3D8NativeGraphics SAGE_GFX_D3D8_NATIVE "Using native Windows Direct3D 8 (D3D8.DLL) graphics driver")
add_feature_info(OpenGLGraphics SAGE_GFX_OPENGL "Using native OpenGL 3.3 Core graphics driver")
add_feature_info(MetalGraphics SAGE_GFX_METAL "Native macOS Metal graphics driver")
add_feature_info(VulkanGraphics SAGE_GFX_VULKAN "Native Vulkan 1.1+ graphics driver")
add_feature_info(WebGPURenderer SAGE_GFX_WEBGPU "Using WebGPU renderer through Emscripten")
add_feature_info(UpdateCheck SAGE_UPDATE_CHECK "In-game update check via GitHub Releases API")
add_feature_info(SagePatch RTS_BUILD_OPTION_SAGE_PATCH "Build SagePatch QoL extras (macOS)")
add_feature_info(Tests RTS_BUILD_OPTION_TESTS "Building the unit tests")
add_feature_info(Benchmarks RTS_BUILD_OPTION_BENCHMARKS "Building the benchmarks")

set(RTS_BUILD_OUTPUT_SUFFIX "" CACHE STRING "Suffix appended to output names of installable targets")

if(RTS_BUILD_ZEROHOUR)
    option(RTS_BUILD_ZEROHOUR_TOOLS "Build tools for Zero Hour" ON)
    option(RTS_BUILD_ZEROHOUR_EXTRAS "Build extra tools/tests for Zero Hour" OFF)
    option(RTS_BUILD_ZEROHOUR_DOCS "Build documentation for Zero Hour" OFF)

    add_feature_info(ZeroHourTools RTS_BUILD_ZEROHOUR_TOOLS "Build Zero Hour Mod Tools")
    add_feature_info(ZeroHourExtras RTS_BUILD_ZEROHOUR_EXTRAS "Build Zero Hour Extra Tools/Tests")
    add_feature_info(ZeroHourDocs RTS_BUILD_ZEROHOUR_DOCS "Build Zero Hour Documentation")
endif()

if(RTS_BUILD_GENERALS)
    option(RTS_BUILD_GENERALS_TOOLS "Build tools for Generals" ON)
    option(RTS_BUILD_GENERALS_EXTRAS "Build extra tools/tests for Generals" OFF)
    option(RTS_BUILD_GENERALS_DOCS "Build documentation for Generals" OFF)

    add_feature_info(GeneralsTools RTS_BUILD_GENERALS_TOOLS "Build Generals Mod Tools")
    add_feature_info(GeneralsExtras RTS_BUILD_GENERALS_EXTRAS "Build Generals Extra Tools/Tests")
    add_feature_info(GeneralsDocs RTS_BUILD_GENERALS_DOCS "Build Generals Documentation")
endif()


if(NOT IS_VS6_BUILD)
    # Because we set CMAKE_CXX_STANDARD_REQUIRED and CMAKE_CXX_EXTENSIONS in the compilers.cmake this should be enforced.
    target_compile_features(deps_config INTERFACE cxx_std_20)
endif()

if(IS_VS6_BUILD AND RTS_BUILD_OPTION_VC6_FULL_DEBUG)
    target_compile_options(deps_config INTERFACE ${RTS_FLAGS} /Zi)
else()
    target_compile_options(deps_config INTERFACE ${RTS_FLAGS})
endif()

if(UNIX)
    target_compile_definitions(deps_config INTERFACE _UNIX)
endif()


# This disables a lot of warnings steering developers to use windows only functions/function names.
if(MSVC)
    target_compile_definitions(core_config INTERFACE _CRT_NONSTDC_NO_WARNINGS _CRT_SECURE_NO_WARNINGS $<$<CONFIG:DEBUG>:_DEBUG_CRT>)
endif()

if(UNIX)
    target_compile_definitions(core_config INTERFACE _UNIX)
    # Ubuntu 24.04+ and macOS have strlcpy/strlcat/wcslcpy/wcslcat in libc
    # GeneralsX @TheSuperHackers @build BenderAI 11/02/2026 Added guards for glibc 2.38+
    target_compile_definitions(core_config INTERFACE 
        HAVE_STRLCPY HAVE_STRLCAT HAVE_WCSLCPY HAVE_WCSLCAT)
endif()
if(RTS_BUILD_OPTION_DEBUG)
    target_compile_definitions(core_config INTERFACE RTS_DEBUG WWDEBUG DEBUG)
else()
    target_compile_definitions(core_config INTERFACE RTS_RELEASE NDEBUG)
endif()

if(RTS_BUILD_OPTION_PROFILE)
    target_compile_definitions(core_config INTERFACE RTS_PROFILE_LEGACY)
endif()
# Define a dummy Tracy target when the build option is disabled.
if(RTS_BUILD_OPTION_PROFILE_TRACY)
    include(cmake/tracy.cmake)
else()
    add_library(core_profile_tracy INTERFACE)
endif()
# Linux port options (Phase 1)
if(SAGE_USE_SDL3)
    target_compile_definitions(core_config INTERFACE SAGE_USE_SDL3)
    message(STATUS "SDL3 windowing backend enabled")
endif()

if(SAGE_USE_OPENAL)
    target_compile_definitions(core_config INTERFACE SAGE_USE_OPENAL)
    message(STATUS "OpenAL audio backend enabled")
endif()

# GeneralsX @feature fbraz 11/06/2026 MiniAudio audio backend (alternative to OpenAL)
if(SAGE_USE_MINIAUDIO)
    target_compile_definitions(core_config INTERFACE SAGE_USE_MINIAUDIO)
    message(STATUS "MiniAudio audio backend enabled")
endif()

# GeneralsX @feature BenderAI 21/04/2026 Update check compile definition
if(SAGE_UPDATE_CHECK)
    target_compile_definitions(core_config INTERFACE SAGE_UPDATE_CHECK)
    message(STATUS "In-game update checker enabled")
endif()

# GeneralsX @feature GeneralsOnline NGMP protocol option
if(IS_VS6_BUILD)
    option(SAGE_USE_NGMP "Use NGMP (GeneralsOnline) multiplayer protocol" OFF)
else()
    option(SAGE_USE_NGMP "Use NGMP (GeneralsOnline) multiplayer protocol" ON)
endif()
add_feature_info(NGMPProtocol SAGE_USE_NGMP "Using NGMP multiplayer protocol (GeneralsOnline)")

if(SAGE_USE_NGMP)
    target_compile_definitions(core_config INTERFACE SAGE_USE_NGMP)
endif()

if(SAGE_USE_GAMESPY)
    target_compile_definitions(core_config INTERFACE SAGE_USE_GAMESPY)
endif()

if(SAGE_GFX_DXVK)
    target_compile_definitions(core_config INTERFACE SAGE_GFX_DXVK)
endif()

if(SAGE_GFX_D3D8TO9)
    target_compile_definitions(core_config INTERFACE SAGE_GFX_D3D8TO9)
endif()

if(SAGE_GFX_D3D11)
    target_compile_definitions(core_config INTERFACE SAGE_GFX_D3D11)
endif()

if(SAGE_GFX_D3D8_NATIVE)
    target_compile_definitions(core_config INTERFACE SAGE_GFX_D3D8_NATIVE)
endif()

if(SAGE_GFX_OPENGL)
    target_compile_definitions(core_config INTERFACE SAGE_GFX_OPENGL)
endif()

if(SAGE_GFX_METAL)
    target_compile_definitions(core_config INTERFACE SAGE_GFX_METAL)
endif()

if(SAGE_GFX_VULKAN)
    target_compile_definitions(core_config INTERFACE SAGE_GFX_VULKAN)
endif()

if(EMSCRIPTEN)
    target_link_libraries(core_config INTERFACE emscripten_runtime)
endif()

if(SAGE_GFX_WEBGPU)
    target_compile_definitions(core_config INTERFACE SAGE_GFX_WEBGPU SAGE_USE_WEBGPU)
    target_link_libraries(core_config INTERFACE webgpu_runtime)
endif()

if(SAGE_GFX_WEBGL2)
    target_compile_definitions(core_config INTERFACE SAGE_GFX_WEBGL2)
    target_link_libraries(core_config INTERFACE webgl2_runtime)
endif()

if(SAGE_USE_GLM)
    target_compile_definitions(core_config INTERFACE SAGE_USE_GLM)
    message(STATUS "GLM math library enabled (DirectX 8 replacement)")
endif()

if(RTS_BUILD_OPTION_DEEP_CRC)
    target_compile_definitions(core_config INTERFACE DEEP_CRC_TO_MEMORY=1)
    message(STATUS "Deep CRC logging on sync mismatch enabled")
endif()

if(RTS_EXPERIMENTAL_60HZ_SIMULATION)
    target_compile_definitions(core_config INTERFACE RTS_EXPERIMENTAL_60HZ_SIMULATION=1)
endif()

# macOS MoltenVK detection (Phase 5)
# GeneralsX @build BenderAI 24/02/2026 - Phase 5 macOS port
if(APPLE AND SAGE_USE_MOLTENVK AND SAGE_GFX_DXVK)
    find_package(Vulkan REQUIRED COMPONENTS MoltenVK)
    if(NOT Vulkan_FOUND)
        message(FATAL_ERROR "MoltenVK not found. Install from https://vulkan.lunarg.com/sdk/home#mac (LunarG installer to ~/VulkanSDK/<version>/macOS)")
    endif()
    
    target_compile_definitions(core_config INTERFACE SAGE_USE_MOLTENVK)
    target_link_libraries(core_config INTERFACE Vulkan::Vulkan)
    message(STATUS "MoltenVK (Vulkan on macOS) detected and enabled")
    message(STATUS "  Vulkan SDK: ${Vulkan_INCLUDE_DIRS}")
    message(STATUS "  MoltenVK: Will translate Vulkan to Metal")
endif()
