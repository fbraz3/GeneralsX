# GeneralsX @refactor fbraz3 17/12/2026 Modular AI Strategy Subsystem

add_library(corei_generalsx_ai_public INTERFACE)
add_library(corei_generalsx_ai_private INTERFACE)

target_include_directories(corei_generalsx_ai_public INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

target_sources(corei_generalsx_ai_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/GeneralsX/AI/AIInfluenceMap.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/GeneralsX/AI/AIStrategyFactory.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/GeneralsX/AI/AIStrategyRegistry.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Include/GeneralsX/AI/IAIStrategy.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/AIInfluenceMap.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/AIStrategyFactory.cpp
)

target_include_directories(corei_generalsx_ai_private INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

add_subdirectory(Maverick)
target_link_libraries(corei_generalsx_ai_private INTERFACE corei_generalsx_ai_maverick_private)
