# GeneralsX @refactor Mr. Meeseeks 08/12/2026 Modular embedded d3d8to9 graphics driver

if(NOT TARGET gx_d3d8to9)
    message(FATAL_ERROR "SAGE_GFX_D3D8TO9 is ON but gx_d3d8to9 target not found.")
endif()

target_sources(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/D3D8To9GraphicsDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/D3D8To9GraphicsDriver.cpp
)

target_include_directories(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(core_graphics_driver PRIVATE
    gx_d3d8to9
)
