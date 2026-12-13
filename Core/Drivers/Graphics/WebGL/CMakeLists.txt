# GeneralsX @feature Mr. Meeseeks 12/12/2026 Browser WebGL2 (OpenGL ES 3.0) graphics driver

target_sources(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/WebGLBackend.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/WebGLGraphicsDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/WebGLShaders.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/WebGLBackend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/WebGLGraphicsDriver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/WebGLShaders.cpp
)

target_include_directories(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(core_graphics_driver PRIVATE
    core_gfx_d3d8_frontend
    webgl2_runtime
)
