# GeneralsX @feature Mr. Meeseeks 09/12/2026 Native OpenGL 3.3 Core graphics driver

target_sources(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/GLFunctions.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/GLShaders.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/OpenGLBackend.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/OpenGLGraphicsDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/GLFunctions.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/GLShaders.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/OpenGLBackend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/OpenGLGraphicsDriver.cpp
)

target_include_directories(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(core_graphics_driver PRIVATE
    core_gfx_d3d8_frontend
)
