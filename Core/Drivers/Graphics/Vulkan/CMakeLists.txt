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

# Optional runtime GLSL->SPIR-V compilation via shaderc (enables custom vs_1_x / ps_1_x GPU shaders on Linux/macOS/Windows SDK)
find_path(SAGE_SHADERC_INCLUDE_DIR NAMES shaderc/shaderc.hpp HINTS ${Vulkan_INCLUDE_DIRS} $ENV{VULKAN_SDK}/include)
find_library(SAGE_SHADERC_LIBRARY NAMES shaderc_combined shaderc_shared shaderc HINTS $ENV{VULKAN_SDK}/lib $ENV{VULKAN_SDK}/Lib)
if(SAGE_SHADERC_INCLUDE_DIR AND SAGE_SHADERC_LIBRARY)
    target_compile_definitions(core_graphics_driver PRIVATE SAGE_VULKAN_HAS_SHADERC=1)
    target_include_directories(core_graphics_driver PRIVATE ${SAGE_SHADERC_INCLUDE_DIR})
    target_link_libraries(core_graphics_driver PRIVATE ${SAGE_SHADERC_LIBRARY})
    if(UNIX AND SAGE_SHADERC_LIBRARY MATCHES "\\.a$")
        foreach(_shaderc_dep IN ITEMS
            SPIRV
            glslang
            MachineIndependent
            OSDependent
            OGLCompiler
            GenericCodeGen
            glslang-default-resource-limits
            SPIRV-Tools-opt
            SPIRV-Tools
        )
            find_library(_sage_shaderc_dep_${_shaderc_dep} NAMES ${_shaderc_dep} HINTS $ENV{VULKAN_SDK}/lib)
            if(_sage_shaderc_dep_${_shaderc_dep})
                target_link_libraries(core_graphics_driver PRIVATE ${_sage_shaderc_dep_${_shaderc_dep}})
            endif()
        endforeach()
    endif()
    message(STATUS "Vulkan backend: shaderc enabled (${SAGE_SHADERC_LIBRARY}) — runtime vs_1_x/ps_1_x GPU shaders active")
else()
    message(STATUS "Vulkan backend: shaderc not found — custom vs_1_x/ps_1_x shaders fall back to CPU evaluation / FFP")
endif()

find_program(SAGE_GLSLC_EXECUTABLE glslc HINTS $ENV{VULKAN_SDK}/bin $ENV{VULKAN_SDK}/Bin)
if(SAGE_GLSLC_EXECUTABLE AND NOT TARGET vulkan_compile_shaders)
    add_custom_target(vulkan_compile_shaders
        COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/Shaders/compile_shaders.sh"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Shaders"
        COMMENT "Regenerating embedded SPIR-V modules in VulkanShaders.cpp via glslc"
    )
endif()
