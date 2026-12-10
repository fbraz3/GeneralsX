# GeneralsX @feature Mr. Meeseeks 09/12/2026 Native Vulkan 1.1+ graphics driver

find_package(Vulkan REQUIRED)

set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/VulkanFunctions.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/VulkanBackend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/VulkanGraphicsDriver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/VulkanShaders.cpp
    TARGET_DIRECTORY core_graphics_driver
    PROPERTIES
        COMPILE_DEFINITIONS VK_NO_PROTOTYPES
)

target_sources(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/VulkanBackend.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/VulkanFunctions.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/VulkanGraphicsDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/VulkanShaders.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/VulkanBackend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/VulkanFunctions.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/VulkanGraphicsDriver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/VulkanShaders.cpp
)

target_include_directories(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
    ${Vulkan_INCLUDE_DIRS}
)

target_link_libraries(core_graphics_driver PRIVATE
    core_gfx_d3d8_frontend
)
