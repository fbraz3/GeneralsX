# GeneralsX @refactor Mr. Meeseeks 08/12/2026 Shared Direct3D 8 COM, format, and shader IR frontend

add_library(core_gfx_d3d8_frontend STATIC
    Include/GraphicsDriver/Common/D3D8FormatUtils.h
    Include/GraphicsDriver/Common/D3D8Frontend.h
    Include/GraphicsDriver/Common/D3D8ShaderIR.h
    Include/GraphicsDriver/Common/D3D8VertexLayout.h
    Source/D3D8FormatUtils.cpp
    Source/D3D8Frontend.cpp
    Source/D3D8ShaderIR.cpp
    Source/D3D8VertexLayout.cpp
)

set_property(TARGET core_gfx_d3d8_frontend PROPERTY CXX_STANDARD 20)

target_include_directories(core_gfx_d3d8_frontend PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
    ${CMAKE_CURRENT_SOURCE_DIR}/../Include
)

target_include_directories(core_gfx_d3d8_frontend PRIVATE
    ${CMAKE_SOURCE_DIR}/Core/Libraries/Source/WWVegas/WWLib
)

if(WIN32)
    target_compile_definitions(core_gfx_d3d8_frontend PRIVATE NOMINMAX)
endif()

target_link_libraries(core_gfx_d3d8_frontend PUBLIC
    d3d8_headers
    core_gx_perf_stats
)
