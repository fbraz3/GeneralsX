# GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolated DeepCRC diagnostic module

add_library(corei_gx_diagnostics_public INTERFACE)
add_library(corei_gx_diagnostics_private INTERFACE)

target_include_directories(corei_gx_diagnostics_public INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_link_libraries(corei_gx_diagnostics_public INTERFACE
    core_gx_perf_stats
)

target_sources(corei_gx_diagnostics_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/GeneralsX/Diagnostics/DeepCRC.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/XferDeepCRC.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/DeepCRCDumper.cpp
)
