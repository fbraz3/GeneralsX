# GeneralsX @feature Mr. Meeseeks 24/12/2026 Lightweight runtime performance telemetry module

add_library(core_gx_perf_stats STATIC
    Include/GeneralsX/Diagnostics/PerfStats.h
    Source/PerfStats.cpp
)

set_property(TARGET core_gx_perf_stats PROPERTY CXX_STANDARD 20)

target_include_directories(core_gx_perf_stats PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)
