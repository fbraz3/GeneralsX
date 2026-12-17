# GeneralsX @feature Codex 04/08/2026 Define the Emscripten WebGPU contract.
if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "WebGPU browser builds require Emscripten")
endif()

add_library(webgpu_runtime INTERFACE)
target_compile_definitions(webgpu_runtime INTERFACE SAGE_USE_WEBGPU)
target_compile_options(webgpu_runtime INTERFACE
    --use-port=emdawnwebgpu
)
target_link_options(webgpu_runtime INTERFACE
    --use-port=emdawnwebgpu
)
target_link_libraries(webgpu_runtime INTERFACE emscripten_runtime)
