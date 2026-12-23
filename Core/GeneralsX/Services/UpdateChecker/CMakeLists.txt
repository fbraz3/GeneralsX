# GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolated UpdateChecker service module

add_library(corei_gx_services_public INTERFACE)
add_library(corei_gx_services_private INTERFACE)

target_include_directories(corei_gx_services_public INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/Include
)

if(SAGE_UPDATE_CHECK)
    target_sources(corei_gx_services_private INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/Include/GeneralsX/Services/UpdateChecker.h
        ${CMAKE_CURRENT_SOURCE_DIR}/Source/UpdateChecker.cpp
    )
    target_link_libraries(corei_gx_services_private INTERFACE CURL::libcurl)
endif()
