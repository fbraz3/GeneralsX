# Modular Graphics Drivers (must be added before Libraries so corei_ww3d2 can link corei_graphics_driver_public)
add_subdirectory(GeneralsX/Drivers/Graphics)

# Contains base types, functions, macros and pragmas for all game build targets
add_subdirectory(Libraries)

# i stands for Interface
add_library(corei_gameengine_include INTERFACE)
add_library(corei_libraries_source_wwvegas INTERFACE)
add_library(corei_main INTERFACE)
add_library(corei_platform INTERFACE)
add_library(corei_always INTERFACE)
add_library(corei_always_no_pch INTERFACE) # Use this for Shared Libs with MFC AFX

# Create d3d8lib INTERFACE target early so Core/GameEngine can link to it
# This will be configured later by Core/GeneralsX/CompatLib/CMakeLists.txt
# Only create if not already created by min-dx8-sdk CMakeLists
if(NOT TARGET d3d8lib)
    add_library(d3d8lib INTERFACE)
endif()

target_include_directories(corei_gameengine_include INTERFACE "GameEngine/Include")
target_include_directories(corei_libraries_source_wwvegas INTERFACE "Libraries/Source/WWVegas")
target_include_directories(corei_platform INTERFACE "Libraries/Source/Platform")
target_include_directories(corei_main INTERFACE "Main")

target_link_libraries(corei_always INTERFACE
    core_libraries # Gives force included headers. Link early.
    core_config
    deps_utility
    resources
)
target_link_libraries(corei_always_no_pch INTERFACE
    core_libraries # Gives force included headers. Link early.
    core_config
    deps_utility
    resources
)

# Set where the build results will end up
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

# Modular GeneralsX Extensions (linked publicly by GameEngine)
add_subdirectory(GeneralsX)
target_link_libraries(corei_platform INTERFACE corei_gx_platform_public)

# The Core tools belong to neither game, so they have their own version.
set(CORE_FILEINFO_VERSION 1.0.0)

set_common_file_info(
    PRODUCT_NAME "Community C&C Generals Zero Hour Unified"
    VERSION ${CORE_FILEINFO_VERSION}
)

# Base GameEngine library
add_subdirectory(GameEngine)

# Modular Audio Drivers
add_subdirectory(GeneralsX/Drivers/Audio)

# Modular Video Drivers
add_subdirectory(GeneralsX/Drivers/Video)

# Platform specific GameEngine code
add_subdirectory(GameEngineDevice)

add_subdirectory(Tools)
