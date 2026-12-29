# GeneralsX @refactor Mr. Meeseeks 08/12/2026 Modular Graphics Driver Subsystem

add_library(corei_graphics_driver_public INTERFACE)
add_library(core_graphics_driver STATIC
    Include/GraphicsDriver/DynamicResolutionController.h
    Include/GraphicsDriver/GpuSelection.h
    Include/GraphicsDriver/GraphicsDriver.h
    Include/GraphicsDriver/IGfxBackend.h
    Null/Include/NullGraphicsDriver.h
    Source/DynamicResolutionController.cpp
    Source/GpuSelection.cpp
    Source/GraphicsDriverFactory.cpp
)

set_property(TARGET core_graphics_driver PROPERTY CXX_STANDARD 20)

target_include_directories(corei_graphics_driver_public INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_include_directories(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
    ${CMAKE_CURRENT_SOURCE_DIR}/Null/Include
    ${CMAKE_SOURCE_DIR}/Core/Libraries/Source/WWVegas/WWLib
)

target_link_libraries(core_graphics_driver PRIVATE
    core_config
    core_gx_perf_stats
    d3d8_headers
    $<$<BOOL:${WIN32}>:deps_dbghelp>
    $<$<BOOL:${SAGE_USE_SDL3}>:SDL3::SDL3>
)

target_link_libraries(corei_graphics_driver_public INTERFACE
    core_graphics_driver
    core_gx_perf_stats
)

add_subdirectory(Common)

if(SAGE_GFX_DXVK)
    add_subdirectory(DXVK)
endif()

if(SAGE_GFX_D3D8TO9)
    add_subdirectory(D3D8To9)
endif()

if(SAGE_GFX_D3D11)
    add_subdirectory(D3D11)
endif()

if(SAGE_GFX_D3D8_NATIVE)
    add_subdirectory(D3D8Native)
endif()

if(SAGE_GFX_OPENGL)
    add_subdirectory(OpenGL)
endif()

if(SAGE_GFX_METAL)
    add_subdirectory(Metal)
endif()

if(SAGE_GFX_VULKAN)
    add_subdirectory(Vulkan)
endif()

if(SAGE_GFX_WEBGPU)
    add_subdirectory(WebGPU)
endif()

if(SAGE_GFX_WEBGL2)
    add_subdirectory(WebGL)
endif()

if(EMSCRIPTEN)
    add_library(core_emscripten_bridge STATIC
        WebGPU/Source/WebGPUBrowserBridge.cpp
    )
    set_property(TARGET core_emscripten_bridge PROPERTY CXX_STANDARD 20)
    target_link_libraries(core_emscripten_bridge PRIVATE emscripten_runtime)
endif()
