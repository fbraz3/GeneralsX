# GeneralsX @feature Codex 04/08/2026 Define the shared Emscripten browser runtime contract.
if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "Emscripten browser builds require Emscripten")
endif()

# GeneralsX @build Codex 04/08/2026 Keep the browser runtime single-threaded until game work is explicitly moved to workers.
# GeneralsX @performance Mr. Meeseeks 25/12/2026 Enable deterministic WASM SIMD128 and -O3 for Release/RelWithDebInfo.
add_compile_options(
    -fexceptions
    -msimd128
    $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:-O3>
)

add_library(emscripten_runtime INTERFACE)
target_compile_options(emscripten_runtime INTERFACE
    -fexceptions
    -msimd128
    $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:-O3>
)
target_link_options(emscripten_runtime INTERFACE
    -fexceptions
    -msimd128
    $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:-O3>
    # GeneralsX @feature Codex 04/08/2026 Suspend synchronous legacy initialization while async browser requests resolve.
    "-sASYNCIFY=1"
    # GeneralsX @port Codex 04/08/2026 Match the native process stack required by legacy global-data initialization.
    "-sSTACK_SIZE=1048576"
    # GeneralsX @build Codex 05/08/2026 Fixed 2 GiB heap. Do NOT raise: growth detaches WASM heap views
    # (black canvas), resizable buffers break TextDecoder, and >2GiB heaps hit signed-pointer casts all over this
    # 2003 codebase (also black canvas). More memory = MEMORY64 rebuild + pointer audit, tracked separately.
    "-sINITIAL_MEMORY=2147483648"
    # GeneralsX @feature Codex 05/08/2026 IDBFS keeps the user data dir (Options.ini, saves) across page loads.
    "-lidbfs.js"
)
