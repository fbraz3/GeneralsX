# GeneralsX @refactor Mr. Meeseeks 08/12/2026 Modular DXVK graphics driver

target_sources(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/DXVKGraphicsDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/DXVKGraphicsDriver.cpp
)

target_include_directories(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(core_graphics_driver PRIVATE
    ${CMAKE_DL_LIBS}
)
