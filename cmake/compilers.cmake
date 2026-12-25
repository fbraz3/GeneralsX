
# Print some information
message(STATUS "CMAKE_CXX_COMPILER: ${CMAKE_CXX_COMPILER}")
message(STATUS "CMAKE_CXX_COMPILER_ID: ${CMAKE_CXX_COMPILER_ID}")
message(STATUS "CMAKE_CXX_COMPILER_VERSION: ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "CMAKE_INSTALL_PREFIX: ${CMAKE_INSTALL_PREFIX}")
if (DEFINED MSVC_VERSION)
    message(STATUS "MSVC_VERSION: ${MSVC_VERSION}")
endif()

# Detect MinGW-w64
if(MINGW)
    message(STATUS "MinGW-w64 detected")
    set(IS_MINGW_BUILD TRUE)
else()
    set(IS_MINGW_BUILD FALSE)
endif()

# Set variable for VS6 to handle special cases.
if (DEFINED MSVC_VERSION AND MSVC_VERSION LESS 1300)
    set(IS_VS6_BUILD TRUE)
else()
    set(IS_VS6_BUILD FALSE)
endif()

# Make release builds have debug information too.
if(MSVC)
    # Create PDB for Release as long as debug info was generated during compile.
    string(APPEND CMAKE_EXE_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")
    string(APPEND CMAKE_SHARED_LINKER_FLAGS_RELEASE " /DEBUG /OPT:REF /OPT:ICF")

    # /INCREMENTAL:NO prevents PDB size bloat in Debug configuration(s).
    add_link_options("/INCREMENTAL:NO")
# GeneralsX @build Avoid incompatible DWARF post-processing in browser release builds.
elseif(NOT EMSCRIPTEN)
    # We go a bit wild here and assume any other compiler we are going to use supports -g for debug info.
    # Add debug symbols to Release builds for crash dump analysis, profiling, and post-mortem debugging.
    # For MinGW, symbols will be stripped to separate .debug files (matching MSVC PDB workflow).
    string(APPEND CMAKE_CXX_FLAGS_RELEASE " -g")
    string(APPEND CMAKE_C_FLAGS_RELEASE " -g")
endif()

set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)  # Ensures only ISO features are used
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

if (NOT IS_VS6_BUILD)
    if (MSVC)
        # GeneralsX @feature fbraz 26/11/2026 Avoid /MP when Ninja + compiler cache (sccache/ccache) handles parallelism
        if (NOT (CMAKE_CXX_COMPILER_LAUNCHER AND CMAKE_GENERATOR MATCHES "Ninja"))
            add_compile_options(/MP)
        endif()
        # Enforce strict __cplusplus version
        add_compile_options(/Zc:__cplusplus)
        # Prevent FMA contraction to avoid cross-platform divergence
        add_compile_options(/fp:precise)
        # GeneralsX @performance Mr. Meeseeks 24/12/2026 Enable full inlining (/Ob2) in RelWithDebInfo while keeping /fp:precise determinism.
        string(REPLACE "/Ob1" "/Ob2" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
        string(REPLACE "/Ob1" "/Ob2" CMAKE_C_FLAGS_RELWITHDEBINFO "${CMAKE_C_FLAGS_RELWITHDEBINFO}")
    else()
        add_compile_options(-Wsuggest-override)
        # Prevent FMA contraction (a*b+c -> fmadd) which skips intermediate
        # rounding and breaks cross-platform deterministic math parity with MSVC (/fp:precise).
        add_compile_options(-ffp-contract=off)
        # GeneralsX @performance Mr. Meeseeks 24/12/2026 Upgrade RelWithDebInfo from -O2 to -O3 while keeping -ffp-contract=off determinism.
        if (NOT EMSCRIPTEN)
            string(REPLACE "-O2" "-O3" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
            string(REPLACE "-O2" "-O3" CMAKE_C_FLAGS_RELWITHDEBINFO "${CMAKE_C_FLAGS_RELWITHDEBINFO}")
        endif()
    endif()
else()
    if(RTS_BUILD_OPTION_VC6_FULL_DEBUG)
        set_property(GLOBAL PROPERTY JOB_POOLS compile=1 link=1)
    else()
        # Define two pools: 'compile' with plenty of slots, 'link' with just one
        set_property(GLOBAL PROPERTY JOB_POOLS compile=0 link=1)
    endif()

    # Tell CMake that all compile steps go into 'compile'
    set(CMAKE_JOB_POOL_COMPILE compile)
    # and all link steps go into 'link' (so only one link ever runs since vc6 can't handle multithreaded linking)
    set(CMAKE_JOB_POOL_LINK link)
endif()

if(RTS_BUILD_OPTION_ASAN)
    if(MSVC)
        set(ENV{ASAN_OPTIONS} "shadow_scale=2")
        add_compile_options(/fsanitize=address)
        add_link_options(/fsanitize=address)
    else()
        add_compile_options(-fsanitize=address)
        add_link_options(-fsanitize=address)
    endif()
endif()

# GeneralsX @performance Mr. Meeseeks 24/12/2026 Optional ThinLTO / IPO for Release & RelWithDebInfo deploy builds (preserves -ffp-contract=off / /fp:precise).
if(RTS_BUILD_OPTION_LTO AND NOT IS_VS6_BUILD AND NOT EMSCRIPTEN AND NOT RTS_BUILD_OPTION_ASAN)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT RTS_LTO_SUPPORTED OUTPUT RTS_LTO_ERROR)
    if(RTS_LTO_SUPPORTED)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
        message(STATUS "GeneralsX: Link-Time Optimization (IPO/ThinLTO) enabled for Release/RelWithDebInfo")
    else()
        message(WARNING "GeneralsX: RTS_BUILD_OPTION_LTO requested but not supported: ${RTS_LTO_ERROR}")
    endif()
endif()
