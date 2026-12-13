# GeneralsX @feature Mr. Meeseeks 12/12/2026 Define the Emscripten WebGL2 contract.
if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "WebGL2 browser builds require Emscripten")
endif()

add_library(webgl2_runtime INTERFACE)
target_compile_definitions(webgl2_runtime INTERFACE SAGE_GFX_WEBGL2)
target_link_options(webgl2_runtime INTERFACE
    "-sMIN_WEBGL_VERSION=2"
    "-sMAX_WEBGL_VERSION=2"
    "-sFULL_ES3=1"
)
target_link_libraries(webgl2_runtime INTERFACE emscripten_runtime)
