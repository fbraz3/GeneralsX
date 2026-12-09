# GeneralsX @refactor Mr. Meeseeks 08/12/2026 Modular WebGPU graphics driver (migrated from WebGPUDevice)

add_library(webgpu_context STATIC
    Include/WebGPUBackend.h
    Include/WebGPUDevice/WebGPUD3D8.h
    Include/WebGPUDevice/WebGPUContext.h
    Source/WebGPUBackend.cpp
    Source/WebGPUD3D8.cpp
    Source/WebGPUContext.cpp
    Source/WebGPUBrowserBridge.cpp
)

target_include_directories(webgpu_context PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
    ${CMAKE_SOURCE_DIR}/Core/Libraries/Source/WWVegas/WWLib
    ${CMAKE_SOURCE_DIR}/Dependencies/Utility
)

target_compile_features(webgpu_context PRIVATE cxx_std_20)
target_link_libraries(webgpu_context PUBLIC webgpu_runtime d3d8_headers)
target_link_libraries(webgpu_context PRIVATE core_gfx_d3d8_frontend)

add_executable(webgpu_context_probe
    Source/WebGPUContextProbe.cpp
)
target_compile_features(webgpu_context_probe PRIVATE cxx_std_20)
target_link_libraries(webgpu_context_probe PRIVATE webgpu_context)
set_target_properties(webgpu_context_probe PROPERTIES
    OUTPUT_NAME WebGPUContextProbe
    SUFFIX ".html"
)

target_sources(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/WebGPUGraphicsDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/WebGPUGraphicsDriver.cpp
)

target_include_directories(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(core_graphics_driver PRIVATE
    webgpu_context
)
