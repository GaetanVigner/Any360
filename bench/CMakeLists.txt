# any360_bench: Any360's own benchmark title (docs/BENCH.md), built from layer/sys/CMakeLists.txt when the reference
# SDK is given (its headers give the PowerPC context type the title code is written against).
# any360_bench_gfx holds what reaches any360::gfx (the scene's content and command stream, the GPU side, the guest
# address space); the executable holds the title code, which sees any360::sys only through its exports.
add_library(any360_bench_gfx STATIC src/city.cpp src/gpu.cpp src/guest_space.cpp src/unit_counts.cpp)
target_include_directories(any360_bench_gfx PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../layer/gfx/tests)
target_link_libraries(any360_bench_gfx PRIVATE any360_gfx_vulkan any360_host_diagnostics)
target_link_libraries(any360_bench_gfx PUBLIC any360_sys psapi)
target_compile_options(any360_bench_gfx PRIVATE -Wall -Wextra)
target_compile_definitions(any360_bench_gfx PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
if(ANY360_SDL3_DIR AND EXISTS "${ANY360_SDL3_DIR}/include/SDL3/SDL.h" AND EXISTS "${ANY360_SDL3_DIR}/lib/SDL3-staticrd.lib")
    target_compile_definitions(any360_bench_gfx PRIVATE ANY360_BENCH_WINDOW=1)
    target_include_directories(any360_bench_gfx SYSTEM PRIVATE "${ANY360_SDL3_DIR}/include")
    target_link_libraries(any360_bench_gfx PRIVATE "${ANY360_SDL3_DIR}/lib/SDL3-staticrd.lib" setupapi winmm imm32 version
                          ole32 oleaut32 user32 gdi32 advapi32 shell32 cfgmgr32 uuid)
endif()

add_executable(any360_bench src/main.cpp src/title.cpp src/stream.cpp src/kernel_calls.cpp src/xdk_calls.cpp src/load_calls.cpp
                            src/switches.cpp)
# The stream scene's pack: LZX chunks from the host's encoder (layer/sys/tests/lzx_cab.h, cabinet.dll).
target_include_directories(any360_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../layer/sys/tests)
target_link_libraries(any360_bench PRIVATE cabinet any360_xdk)
target_link_libraries(any360_bench PRIVATE any360_bench_gfx any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                      "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
target_compile_options(any360_bench PRIVATE -Wall -Wextra)
target_compile_definitions(any360_bench PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
foreach(_dll rexruntimerd.dll TracyClientrd.dll)
    add_custom_command(TARGET any360_bench POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                       "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:any360_bench>")
endforeach()
# The report's pieces, the switches, the frame sizes' bands and the units counted from draws, without a GPU.
add_executable(bench_report_tests tests/report_tests.cpp src/switches.cpp)
target_include_directories(bench_report_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/../layer/gfx/tests)
target_link_libraries(bench_report_tests PRIVATE any360_bench_gfx any360_gfx_vulkan any360_sys)
target_compile_options(bench_report_tests PRIVATE -Wall -Wextra)
target_compile_definitions(bench_report_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
add_test(NAME bench_report_tests COMMAND bench_report_tests)
# The city scene end to end: every frame swapped, no draw failed, the title deterministic (command stream and audio
# hashes), the CPU's texture writes seen through the write watch, the last frame against the expected picture.
add_test(NAME any360_bench_city COMMAND any360_bench --frames 240 --timeout 120 --check ${CMAKE_CURRENT_SOURCE_DIR}/expected/city.txt)

# The bench's XMA2 encoder and the xma scene's sound engine (title code over any360::sys's XMA calls), their tests
# against any360::sys's XMA decoder; the title decodes with it in the xma scene.
add_library(any360_bench_xma STATIC src/xma_encoder.cpp src/xma_voices.cpp)
target_include_directories(any360_bench_xma PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(any360_bench_xma PUBLIC any360_sys)
target_compile_options(any360_bench_xma PRIVATE -Wall -Wextra)
target_link_libraries(any360_bench PRIVATE any360_bench_xma)
if(TARGET any360_sys_xma)
    target_link_libraries(any360_bench PRIVATE any360_sys_xma)
    target_compile_definitions(any360_bench PRIVATE ANY360_BENCH_XMA=1)
    add_executable(bench_xma_tests tests/xma_encoder_tests.cpp)
    target_link_libraries(bench_xma_tests PRIVATE any360_bench_xma any360_sys_xma)
    target_include_directories(bench_xma_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../layer/sys/tests)
    target_compile_options(bench_xma_tests PRIVATE -Wall -Wextra)
    add_test(NAME bench_xma_tests COMMAND bench_xma_tests)
    add_executable(bench_xma_voices_tests tests/xma_voices_tests.cpp)
    target_link_libraries(bench_xma_voices_tests PRIVATE any360_bench_xma any360_sys_xma any360_sys_ppc
                          "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib" "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_include_directories(bench_xma_voices_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../layer/sys/tests)
    target_compile_options(bench_xma_voices_tests PRIVATE -Wall -Wextra)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET bench_xma_voices_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:bench_xma_voices_tests>")
    endforeach()
    add_test(NAME bench_xma_voices_tests COMMAND bench_xma_voices_tests)
endif()
add_test(NAME any360_bench_jobs COMMAND any360_bench --scene jobs --frames 240 --timeout 120 --check ${CMAKE_CURRENT_SOURCE_DIR}/expected/jobs.txt)
add_test(NAME any360_bench_stream COMMAND any360_bench --scene stream --frames 240 --timeout 120 --check ${CMAKE_CURRENT_SOURCE_DIR}/expected/stream.txt)
add_test(NAME any360_bench_kernel COMMAND any360_bench --bench v2 --scene kernel --frames 240 --timeout 120 --check ${CMAKE_CURRENT_SOURCE_DIR}/expected/kernel.txt)
add_test(NAME any360_bench_xdk COMMAND any360_bench --bench v2 --scene xdk --frames 240 --timeout 120 --check ${CMAKE_CURRENT_SOURCE_DIR}/expected/xdk.txt)
add_test(NAME any360_bench_load COMMAND any360_bench --bench v2 --scene load --frames 240 --timeout 120 --check ${CMAKE_CURRENT_SOURCE_DIR}/expected/load.txt)
add_test(NAME any360_bench_xma_call_stats COMMAND any360_bench --scene xma --frames 120 --timeout 120 --call-stats)
set_tests_properties(any360_bench_xma_call_stats PROPERTIES PASS_REGULAR_EXPRESSION "XMAGetOutputBufferWriteOffset +[0-9].*hashes: command stream")
