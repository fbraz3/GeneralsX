# GeneralsX @feature Mr. Meeseeks 09/12/2026 Native macOS Metal graphics driver

set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/MetalBackend.mm
    TARGET_DIRECTORY core_graphics_driver
    PROPERTIES
        LANGUAGE CXX
        COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc"
)

target_sources(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/MetalBackend.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/MetalGraphicsDriver.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/MetalShaders.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/MetalBackend.mm
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/MetalGraphicsDriver.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/MetalShaders.cpp
)

target_include_directories(core_graphics_driver PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(core_graphics_driver PRIVATE
    core_gfx_d3d8_frontend
    "-framework Metal"
    "-framework QuartzCore"
    "-framework Foundation"
    "-framework AppKit"
)
