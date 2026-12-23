# GeneralsX @feature Antigravity 10/12/2026 Native Windows Direct3D 11 graphics driver

set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/D3D11Backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/D3D11GraphicsDriver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/D3D11Shaders.cpp
    TARGET_DIRECTORY core_graphics_driver
    PROPERTIES
        COMPILE_DEFINITIONS NOMINMAX
)

target_sources(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/D3D11Backend.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/D3D11GraphicsDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/D3D11Shaders.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/D3D11Backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/D3D11GraphicsDriver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/D3D11Shaders.cpp
)

target_include_directories(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(core_graphics_driver PRIVATE
    core_gfx_d3d8_frontend
)
