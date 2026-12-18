# GeneralsX @refactor fbraz3 17/12/2026 Modular Maverick AI Strategy

add_library(corei_generalsx_ai_maverick_private INTERFACE)

target_include_directories(corei_generalsx_ai_maverick_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_sources(corei_generalsx_ai_maverick_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/GeneralsX/AI/Maverick/MaverickAIStrategy.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/MaverickAIStrategy.cpp
)
