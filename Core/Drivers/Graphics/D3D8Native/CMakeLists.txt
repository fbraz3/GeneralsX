# GeneralsX @refactor Mr. Meeseeks 08/12/2026 Modular native Windows Direct3D 8 graphics driver

target_sources(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/D3D8NativeGraphicsDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/D3D8NativeGraphicsDriver.cpp
)

target_include_directories(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)
