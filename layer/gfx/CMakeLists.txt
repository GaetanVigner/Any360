# any360::gfx: the GPU side of stage 1 (docs/DESIGN.md). `any360_gfx` is portable C++23 over any360_sys: the command
# processor (PM4 execution behind sys::GpuBackend) and the Renderer interface the native Vulkan renderer implements.
# Built from layer/sys/CMakeLists.txt, which adds this directory; `gfx_cp_tests` needs no reference runtime.
add_library(any360_gfx STATIC src/watch_spans.cpp src/command_processor.cpp src/capture.cpp src/async_renderer.cpp src/frame_counter.cpp src/slow_frames.cpp src/texture_patches.cpp src/glyph_pages.cpp)
target_include_directories(any360_gfx PUBLIC include)
target_link_libraries(any360_gfx PUBLIC any360_sys any360_xdk)  # any360_xdk: the D3D records' format (d3d_records.h)
target_compile_options(any360_gfx PRIVATE -Wall -Wextra)
target_compile_definitions(any360_gfx PRIVATE $<$<BOOL:${WIN32}>:_CRT_SECURE_NO_WARNINGS>)

add_executable(gfx_cp_tests tests/gfx_cp_tests.cpp)
target_link_libraries(gfx_cp_tests PRIVATE any360_gfx)
target_compile_options(gfx_cp_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_cp_tests COMMAND gfx_cp_tests)

# The hot packet handlers against a model of what each draw sees, captures' digests (ANY360_CP_CAPTURES), their
# micro-benches (--bench) and a capture's packets by opcode (--profile).
add_executable(gfx_cp_packet_tests tests/gfx_cp_packet_tests.cpp)
target_link_libraries(gfx_cp_packet_tests PRIVATE any360_gfx)
target_compile_options(gfx_cp_packet_tests PRIVATE -Wall -Wextra)
target_compile_definitions(gfx_cp_packet_tests PRIVATE $<$<BOOL:${WIN32}>:_CRT_SECURE_NO_WARNINGS>)
add_test(NAME gfx_cp_packet_tests COMMAND gfx_cp_packet_tests)

# The renderer's descriptor-set caches (flat_key_map.h) against std::map, their allocations; --bench times a batch.
add_executable(gfx_flat_key_map_tests tests/gfx_flat_key_map_tests.cpp)
target_link_libraries(gfx_flat_key_map_tests PRIVATE any360_gfx)
target_compile_options(gfx_flat_key_map_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_flat_key_map_tests COMMAND gfx_flat_key_map_tests)
any360_parallel_tests(gfx_flat_key_map_tests)

# Texture patches (texture_patches.h): the registry, the composed host image and its mips against reference models;
# --bench times a 4x glyph page.
add_executable(gfx_patch_tests tests/gfx_patch_tests.cpp)
target_link_libraries(gfx_patch_tests PRIVATE any360_gfx)
target_compile_options(gfx_patch_tests PRIVATE -Wall -Wextra)
target_compile_definitions(gfx_patch_tests PRIVATE ANY360_GLYPHS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../assets/glyphs")
add_test(NAME gfx_patch_tests COMMAND gfx_patch_tests)
any360_parallel_tests(gfx_patch_tests)
# A sheet of a glyph page for every family (reviewing an adapter's cells and the sets' art; not a test).
add_executable(gfx_glyph_sheet tests/gfx_glyph_sheet.cpp)
target_link_libraries(gfx_glyph_sheet PRIVATE any360_gfx)
target_compile_options(gfx_glyph_sheet PRIVATE -Wall -Wextra)
target_compile_definitions(gfx_glyph_sheet PRIVATE ANY360_GLYPHS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../assets/glyphs")

# The frame counter (--any360_fps_overlay): its statistics, text and bitmap against reference models; --bench times
# what it costs a frame, on and off.
add_executable(gfx_fsr_bench tests/gfx_fsr_bench.cpp)
target_link_libraries(gfx_fsr_bench PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_fsr_bench PRIVATE -Wall -Wextra)
target_compile_definitions(gfx_fsr_bench PRIVATE $<$<BOOL:${WIN32}>:NOMINMAX WIN32_LEAN_AND_MEAN>)

# FSR 1: Fsr1Setup against AMD's constant setup, the EASU and RCAS shaders against the C++ model (tests/fsr1_reference.h).
add_executable(gfx_fsr_tests tests/gfx_fsr_tests.cpp)
target_link_libraries(gfx_fsr_tests PRIVATE any360_gfx_vulkan)
target_include_directories(gfx_fsr_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fsr1)
target_compile_options(gfx_fsr_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_fsr_tests COMMAND gfx_fsr_tests)
any360_gpu_tests(gfx_fsr_tests)

add_executable(gfx_overlay_tests tests/gfx_overlay_tests.cpp)
target_link_libraries(gfx_overlay_tests PRIVATE any360_gfx_vulkan $<$<BOOL:${WIN32}>:psapi>)
target_compile_options(gfx_overlay_tests PRIVATE -Wall -Wextra)
target_compile_definitions(gfx_overlay_tests PRIVATE $<$<BOOL:${WIN32}>:NOMINMAX WIN32_LEAN_AND_MEAN>)
add_test(NAME gfx_overlay_tests COMMAND gfx_overlay_tests)
any360_gpu_tests(gfx_overlay_tests)

# Slow frames split by cause (sys/wait_lanes.h, gfx/slow_frames.h): made-up frames, one a cause; --bench times a wait
# recorded and a frame split.
add_executable(gfx_slow_frames_tests tests/gfx_slow_frames_tests.cpp)
target_link_libraries(gfx_slow_frames_tests PRIVATE any360_gfx)
target_compile_options(gfx_slow_frames_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_slow_frames_tests COMMAND gfx_slow_frames_tests)

# NoteGpuFailure: which Vulkan results it notes, once per call and result, and the line the exit trace gets.
add_executable(gfx_gpu_failure_tests tests/gfx_gpu_failure_tests.cpp)
target_link_libraries(gfx_gpu_failure_tests PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_gpu_failure_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_gpu_failure_tests COMMAND gfx_gpu_failure_tests)
any360_cpu_tests(gfx_gpu_failure_tests)

# any360_xenos_shader: the Xenos microcode -> SPIR-V shader translator, vendored from the ReXGlue SDK (derived from
# Xenia; BSD-3, third_party/xenos_shader/LICENSE and NOTICE.md) with the glslang SPIR-V builder and header-only fmt.
# Vendored files keep their upstream paths; third_party/xenos_shader/shim/ holds our stand-ins for the SDK
# infrastructure the translator includes (logging, cvars, memory, render target cache...). Needs no Vulkan headers.
set(ANY360_XS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xenos_shader)
set(ANY360_GLSLANG ${CMAKE_CURRENT_SOURCE_DIR}/third_party/glslang)
add_library(any360_xenos_shader STATIC
            ${ANY360_XS}/src/core/string_buffer.cpp
            ${ANY360_XS}/src/graphics/format/ucode.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/shader.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/translator.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/translator_disasm.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/spirv.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/spirv_builder.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/spirv_translator.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/spirv_translator_alu.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/spirv_translator_fetch.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/spirv_translator_memexport.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/spirv_translator_rb.cpp
            ${ANY360_XS}/src/graphics/pipeline/shader/interpreter.cpp
            ${ANY360_GLSLANG}/SPIRV/SpvBuilder.cpp
            ${ANY360_GLSLANG}/SPIRV/InReadableOrder.cpp
            ${ANY360_GLSLANG}/SPIRV/Logger.cpp)
# The shim and vendored include trees hold disjoint headers; SYSTEM keeps upstream warnings out of our targets.
target_include_directories(any360_xenos_shader SYSTEM PUBLIC ${ANY360_XS}/shim/include ${ANY360_XS}/include
                           ${ANY360_GLSLANG} ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fmt/include)
# Our fmt copy lives in an inline namespace of its own, so a title that links its own fmt (another 12.x, say) keeps
# both apart instead of mixing two definitions of the same symbols.
target_compile_definitions(any360_xenos_shader PUBLIC FMT_HEADER_ONLY
                           "FMT_BEGIN_NAMESPACE=namespace fmt { inline namespace any360_v12 {" "FMT_END_NAMESPACE=}}"
                           $<$<BOOL:${WIN32}>:NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS>)
# Third-party code: upstream warnings are not ours to fix.
target_compile_options(any360_xenos_shader PRIVATE -w)
# The vendored translator keeps the SDK's class names (rex::graphics::SpirvShaderTranslator, spv::Builder...) with a
# different layout. On ELF a title's executable exports the symbols its runtime library also defines and the library
# then binds to the executable's copies: the runtime's own pipeline cache ran Any360's translator on its objects and
# spun forever (The Simpsons Game on Linux, ReXGlue 0.8). Hidden, our copies stay inside the executable. Windows DLLs
# never bind to an executable's symbols.
if(NOT WIN32)
  target_compile_options(any360_xenos_shader PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
endif()

add_executable(gfx_shader_tests tests/gfx_shader_tests.cpp)
target_link_libraries(gfx_shader_tests PRIVATE any360_xenos_shader)
target_compile_options(gfx_shader_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_shader_tests COMMAND gfx_shader_tests)
any360_parallel_tests(gfx_shader_tests)

# any360_gfx_vulkan: the Vulkan side of the renderer. The loader is opened at run time (VK_NO_PROTOTYPES), so the
# build needs only the vendored Khronos headers (third_party/vulkan-headers) and no Vulkan SDK.
add_library(any360_gfx_vulkan STATIC src/vulkan/device.cpp src/vulkan/renderer.cpp src/vulkan/resolve_state.cpp src/vulkan/textures.cpp
            src/vulkan/presenter.cpp src/vulkan/gamma_shader.cpp src/vulkan/depth_shader.cpp src/vulkan/tess_shader.cpp src/vulkan/depth_word_shader.cpp src/vulkan/memexport_apply_shader.cpp src/vulkan/view_rows_shader.cpp src/vulkan/views_resolve_shader.cpp src/vulkan/draw_extent.cpp
            src/vulkan/scale_shader.cpp src/vulkan/recipe_store.cpp
            src/vulkan/fixed16_shader.cpp src/vulkan/depth_stencil_copy_shader.cpp
            src/vulkan/write_back.cpp src/vulkan/resolve_cpu.cpp src/vulkan/guest_indices.cpp src/vulkan/fsr1_setup.cpp)
target_include_directories(any360_gfx_vulkan PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/fsr1)
target_link_libraries(any360_gfx_vulkan PUBLIC any360_gfx any360_xenos_shader)
target_include_directories(any360_gfx_vulkan PUBLIC include ${CMAKE_CURRENT_SOURCE_DIR}/third_party/vulkan-headers/include)
# The Vulkan idiom {sType} leaves the other fields zero on purpose.
target_compile_options(any360_gfx_vulkan PRIVATE -Wall -Wextra)
target_compile_options(any360_gfx_vulkan PUBLIC -Wno-missing-field-initializers)
if(WIN32)
    target_sources(any360_gfx_vulkan PRIVATE src/vulkan/child_window.cpp)
    target_link_libraries(any360_gfx_vulkan PUBLIC user32 comctl32)
endif()
if(NOT WIN32)
    target_link_libraries(any360_gfx_vulkan PUBLIC ${CMAKE_DL_LIBS})
    # Its inline and template code from the vendored translator's headers stays hidden too (see any360_xenos_shader).
    target_compile_options(any360_gfx_vulkan PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
endif()

# The resolve write-back against its first version (no GPU needed); --bench times both.
# The CPU write watch's spans: a texture's span opened whole at its first write, exact pages alone, through three views
# from four threads, no write lost; --bench: per-page against span on a 256 KB texture rewritten a frame, and the floor.
add_executable(gfx_watch_spans_tests tests/gfx_watch_spans_tests.cpp)
target_link_libraries(gfx_watch_spans_tests PRIVATE any360_gfx)
target_compile_options(gfx_watch_spans_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_watch_spans_tests COMMAND gfx_watch_spans_tests)

# The texture cache's index of spans (span_index.h) against the walk over every texture it replaces, its allocations;
# --bench: ns a call for 100, 1,000 and 10,000 textures (no GPU needed).
add_executable(gfx_span_index_tests tests/gfx_span_index_tests.cpp)
target_link_libraries(gfx_span_index_tests PRIVATE any360_gfx)
target_compile_options(gfx_span_index_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_span_index_tests COMMAND gfx_span_index_tests)
any360_parallel_tests(gfx_span_index_tests)

add_executable(gfx_index_tests tests/gfx_index_tests.cpp)
target_link_libraries(gfx_index_tests PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_index_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_index_tests COMMAND gfx_index_tests)
any360_parallel_tests(gfx_index_tests)
add_executable(gfx_write_back_tests tests/gfx_write_back_tests.cpp)
target_link_libraries(gfx_write_back_tests PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_write_back_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_write_back_tests COMMAND gfx_write_back_tests)
any360_cpu_tests(gfx_write_back_tests)
any360_parallel_tests(gfx_write_back_tests)
# A colour resolve on the CPU (resolve_cpu.h) against the renderer's code as of 0.1.1116, byte for byte, over the formats,
# sizes, samples, biases, swaps and byte orders (no GPU needed); --bench times both on Fable II-like resolves.
add_executable(gfx_resolve_cpu_tests tests/gfx_resolve_cpu_tests.cpp)
target_link_libraries(gfx_resolve_cpu_tests PRIVATE any360_gfx_vulkan any360_sys)
target_compile_options(gfx_resolve_cpu_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_resolve_cpu_tests COMMAND gfx_resolve_cpu_tests)
any360_cpu_tests(gfx_resolve_cpu_tests)
any360_parallel_tests(gfx_resolve_cpu_tests)

# On a real driver: the translated shaders compiled into pipelines, an offscreen target drawn and read back.
add_executable(gfx_vulkan_tests tests/gfx_vulkan_tests.cpp)
target_link_libraries(gfx_vulkan_tests PRIVATE any360_gfx_vulkan any360_xenos_shader)
target_compile_options(gfx_vulkan_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_vulkan_tests COMMAND gfx_vulkan_tests)
any360_gpu_tests(gfx_vulkan_tests)

# End to end: hand-written PM4 through the command processor into the Vulkan renderer, pixels read back.
add_executable(gfx_render_tests tests/gfx_render_tests.cpp)
target_link_libraries(gfx_render_tests PRIVATE any360_gfx_vulkan $<$<BOOL:${WIN32}>:psapi>)
target_compile_options(gfx_render_tests PRIVATE -Wall -Wextra)
target_compile_definitions(gfx_render_tests PRIVATE $<$<BOOL:${WIN32}>:NOMINMAX WIN32_LEAN_AND_MEAN>)
add_test(NAME gfx_render_tests COMMAND gfx_render_tests)
any360_gpu_tests(gfx_render_tests)

# What binding a draw's textures and constants costs by binding model (texture sets, push descriptors, a heap indexed
# by push constants, buffer device addresses, descriptor buffers): ns a draw, every pixel checked
# (gfx_bind_bench --frames N --draws N [device] as a benchmark).
add_executable(gfx_bind_bench tests/gfx_bind_bench.cpp)
target_link_libraries(gfx_bind_bench PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_bind_bench PRIVATE -Wall -Wextra)
add_test(NAME gfx_bind_bench COMMAND gfx_bind_bench)
any360_gpu_tests(gfx_bind_bench)

# Command recording and submission: the command stream each draw sees and the pixels, with 0, 2 and 4 recording
# threads, against a CPU model and the stream pinned before the recording changes; --bench times the hand-off, the
# flush, the submitting and recording threads, and the driver's floor (a vkCmd* call, an empty vkQueueSubmit).
add_executable(gfx_submit_tests tests/gfx_submit_tests.cpp)
target_link_libraries(gfx_submit_tests PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_submit_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_submit_tests COMMAND gfx_submit_tests)
any360_gpu_tests(gfx_submit_tests)
# The same scenes with every draw marked for the GPU and described (ANY360_GPU_CHECKPOINTS, the lost-device
# diagnostic): the diagnostic must not change a pixel.
add_test(NAME gfx_render_tests_checkpoints COMMAND gfx_render_tests)
any360_gpu_tests(gfx_render_tests_checkpoints)
set_tests_properties(gfx_render_tests_checkpoints PROPERTIES ENVIRONMENT "ANY360_GPU_CHECKPOINTS=1")

# The draw path alone: frames of draws through the command processor into Draw, ns a draw by section, allocations,
# every pixel of the last frame checked (gfx_draw_bench --frames N --draws N [device] as a benchmark).
add_executable(gfx_draw_bench tests/gfx_draw_bench.cpp)
target_link_libraries(gfx_draw_bench PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_draw_bench PRIVATE -Wall -Wextra)
add_test(NAME gfx_draw_bench COMMAND gfx_draw_bench)
any360_gpu_tests(gfx_draw_bench)

# Half-float targets resolved to k_2_10_10_10 at the sizes titles resolve: the CPU path against the compute pass, every
# texel compared; --bench N: ms of the calling thread, GPU ms and allocations a resolve on each path.
add_executable(gfx_resolve_bench tests/gfx_resolve_bench.cpp)
target_link_libraries(gfx_resolve_bench PRIVATE any360_gfx_vulkan any360_sys)
target_compile_options(gfx_resolve_bench PRIVATE -Wall -Wextra)
add_test(NAME gfx_resolve_bench COMMAND gfx_resolve_bench)
any360_gpu_tests(gfx_resolve_bench)

# The renderer's per-draw bookkeeping (MarkWritten, ...) against reference models of its earlier code, random states;
# --bench: ns and allocations a call of each against its reference model.
add_executable(gfx_draw_path_tests tests/gfx_draw_path_tests.cpp)
target_link_libraries(gfx_draw_path_tests PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_draw_path_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_draw_path_tests COMMAND gfx_draw_path_tests)
any360_gpu_tests(gfx_draw_path_tests)

# Thousands of frames (textures changing and coming and going, a resolve, a swap): nothing the renderer holds grows
# without bound, the process's memory stops growing; CPU and GPU time a frame reported as a baseline.
add_executable(gfx_resource_tests tests/gfx_resource_tests.cpp)
target_link_libraries(gfx_resource_tests PRIVATE any360_gfx_vulkan $<$<BOOL:${WIN32}>:psapi>)
target_compile_options(gfx_resource_tests PRIVATE -Wall -Wextra)
target_compile_definitions(gfx_resource_tests PRIVATE $<$<BOOL:${WIN32}>:NOMINMAX WIN32_LEAN_AND_MEAN>)
add_test(NAME gfx_resource_tests COMMAND gfx_resource_tests)
any360_gpu_tests(gfx_resource_tests)

# The texture cache under a CPU write watch: writes applied in kick order, one upload a kick for a texture rewritten
# a page at a time; --bench times a streamed texture's frame kick-ordered against applied at once.
add_executable(gfx_texture_watch_tests tests/gfx_texture_watch_tests.cpp)
target_link_libraries(gfx_texture_watch_tests PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_texture_watch_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_texture_watch_tests COMMAND gfx_texture_watch_tests)
any360_gpu_tests(gfx_texture_watch_tests)
# The same GPU tests with every texture lookup by address made by the span index and by the walk it replaces
# (ANY360_TEXTURE_INDEX=check): any difference, no summary or no lookup at all fails (texture_index_check.cmake).
foreach(check_test IN ITEMS gfx_render_tests gfx_texture_watch_tests gfx_resource_tests)
  add_test(NAME ${check_test}_texture_index_check
           COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:${check_test}> -DNAME=${check_test}
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/texture_index_check.cmake)
  any360_gpu_tests(${check_test}_texture_index_check)
  set_tests_properties(${check_test}_texture_index_check PROPERTIES SKIP_REGULAR_EXPRESSION "${check_test}: skipped")
endforeach()

add_executable(gfx_texture_load_tests tests/gfx_texture_load_tests.cpp)
target_link_libraries(gfx_texture_load_tests PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_texture_load_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_texture_load_tests COMMAND gfx_texture_load_tests)
any360_cpu_tests(gfx_texture_load_tests)
any360_parallel_tests(gfx_texture_load_tests)

# The pipeline recipe store (recipe_store.h): its file, the launches and settings it keeps, its bound and pruning.
add_executable(gfx_recipe_store_tests tests/gfx_recipe_store_tests.cpp)
target_link_libraries(gfx_recipe_store_tests PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_recipe_store_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_recipe_store_tests COMMAND gfx_recipe_store_tests)
any360_parallel_tests(gfx_recipe_store_tests)

# Replays a frame capture (capture.h) and reports what its frames need: gfx_replay CAPTURE [--gpu NAME] [--out DIR].
add_executable(gfx_replay tests/gfx_replay.cpp)
target_link_libraries(gfx_replay PRIVATE any360_gfx_vulkan $<$<BOOL:${WIN32}>:winmm psapi>)
target_compile_options(gfx_replay PRIVATE -Wall -Wextra)
target_compile_definitions(gfx_replay PRIVATE $<$<BOOL:${WIN32}>:_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN>)
# Two replays of each capture give the same frames, pixel for pixel (tests/replay_determinism.cmake): the synthetic
# capture gfx_render_tests --capture writes, and title captures named in ANY360_REPLAY_CAPTURES; on the GPUs in
# ANY360_REPLAY_GPUS (else the default device). Skipped when no capture is there.
add_test(NAME gfx_replay_determinism
         COMMAND ${CMAKE_COMMAND} -DREPLAY=$<TARGET_FILE:gfx_replay>
                 -DCAPTURES=${CMAKE_CURRENT_BINARY_DIR}/gfx_render_tests.a360cap
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/replay_determinism.cmake)
any360_gpu_tests(gfx_replay_determinism)
set_tests_properties(gfx_replay_determinism PROPERTIES SKIP_REGULAR_EXPRESSION "gfx_replay_determinism: no capture found, skipped"
                     TIMEOUT 1800)

# The hooks that feed the slow frames' causes, through the real threads: a frame held up on purpose for each cause, over
# a renderer that draws nothing, then over a replayed capture on the GPU (skipped without a device or a capture).
add_executable(gfx_slow_frames_hook_tests tests/gfx_slow_frames_hook_tests.cpp)
target_link_libraries(gfx_slow_frames_hook_tests PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_slow_frames_hook_tests PRIVATE -Wall -Wextra)
add_test(NAME gfx_slow_frames_hook_tests
         COMMAND gfx_slow_frames_hook_tests ${CMAKE_CURRENT_BINARY_DIR}/gfx_render_tests.a360cap)
any360_gpu_tests(gfx_slow_frames_hook_tests)

# The presenter's child window (child_window.h) over hidden windows, and on a device a swapchain on it (skipped without
# one).
if(WIN32)
    add_executable(gfx_child_window_tests tests/gfx_child_window_tests.cpp)
    target_link_libraries(gfx_child_window_tests PRIVATE any360_gfx_vulkan)
    target_compile_options(gfx_child_window_tests PRIVATE -Wall -Wextra)
    add_test(NAME gfx_child_window_tests COMMAND gfx_child_window_tests)
    add_executable(gfx_child_present_tests tests/gfx_child_present_tests.cpp)
    target_link_libraries(gfx_child_present_tests PRIVATE any360_gfx_vulkan)
    target_compile_options(gfx_child_present_tests PRIVATE -Wall -Wextra)
    add_test(NAME gfx_child_present_tests COMMAND gfx_child_present_tests)
    any360_gpu_tests(gfx_child_present_tests)
    set_tests_properties(gfx_child_present_tests PROPERTIES SKIP_RETURN_CODE 77)
endif()

# A window showing the whole chain every frame (PM4 -> command processor -> renderer -> resolve -> swap -> present).
# The window comes from SDL3 (the platform layer's choice); until SDL3 is vendored, its headers and static library
# are taken from the reference SDK install when it has them. Run by hand: gfx_window_demo [--frames N] [--gpu NAME].
set(ANY360_SDL3_DIR "${ANY360_REFERENCE_SDK}" CACHE PATH "An install with include/SDL3 and lib/SDL3-static*.lib")
if(WIN32 AND ANY360_SDL3_DIR AND EXISTS "${ANY360_SDL3_DIR}/include/SDL3/SDL.h" AND EXISTS "${ANY360_SDL3_DIR}/lib/SDL3-staticrd.lib")
    add_executable(gfx_window_demo tests/gfx_window_demo.cpp)
    target_include_directories(gfx_window_demo SYSTEM PRIVATE "${ANY360_SDL3_DIR}/include")
    target_link_libraries(gfx_window_demo PRIVATE any360_gfx_vulkan "${ANY360_SDL3_DIR}/lib/SDL3-staticrd.lib"
                          setupapi winmm imm32 version ole32 oleaut32 user32 gdi32 advapi32 shell32 cfgmgr32 uuid)
    target_compile_options(gfx_window_demo PRIVATE -Wall -Wextra)
    # A batch submitted after a present (FIFO, hidden window) completes without waiting for the display.
    add_executable(gfx_present_queue_tests tests/gfx_present_queue_tests.cpp)
    target_include_directories(gfx_present_queue_tests SYSTEM PRIVATE "${ANY360_SDL3_DIR}/include")
    target_link_libraries(gfx_present_queue_tests PRIVATE any360_gfx_vulkan "${ANY360_SDL3_DIR}/lib/SDL3-staticrd.lib"
                          setupapi winmm imm32 version ole32 oleaut32 user32 gdi32 advapi32 shell32 cfgmgr32 uuid)
    target_compile_options(gfx_present_queue_tests PRIVATE -Wall -Wextra)
    add_test(NAME gfx_present_queue_tests COMMAND gfx_present_queue_tests)
    any360_gpu_tests(gfx_present_queue_tests)
    set_tests_properties(gfx_present_queue_tests PROPERTIES SKIP_RETURN_CODE 77)
endif()

# TextureCache::View's per-draw path and a rewritten texture's upload on a real device (a benchmark, not a test).
add_executable(gfx_texture_view_bench tests/gfx_texture_view_bench.cpp)
target_link_libraries(gfx_texture_view_bench PRIVATE any360_gfx_vulkan)
target_compile_options(gfx_texture_view_bench PRIVATE -Wall -Wextra)

# The title's icon in its Windows executable (cmake/any360_title_icon.cmake): every title including layer/sys gets
# it. Any360's own build checks it on three probes: the helper's .res linked in, the helper's .rc compiled by the
# resource compiler (the same icon, byte for byte), and a target with an icon of its own that the helper leaves alone.
include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/any360_title_icon.cmake)
if(_any360_top_dir STREQUAL _any360_sys_dir)  # Any360's own build, not a title's
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(WIN32 AND Python3_Interpreter_FOUND)
    enable_language(RC)
    set(_icon_fixture ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/title_icon_fixture.png)
    add_executable(title_icon_probe tests/title_icon_probe.cpp)
    any360_title_icon(title_icon_probe PNG ${_icon_fixture})
    add_executable(title_icon_rc_probe tests/title_icon_probe.cpp
                   ${CMAKE_BINARY_DIR}/any360_title_icon/title_icon_probe/title_icon.rc)
    file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/title_icon_own.rc
         CONTENT "1 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/tests/data/title_icon_own.ico\"\n")
    add_executable(title_icon_own_probe tests/title_icon_probe.cpp ${CMAKE_CURRENT_BINARY_DIR}/title_icon_own.rc)
    any360_title_icon(title_icon_own_probe PNG ${_icon_fixture})
  endif()
  if(Python3_Interpreter_FOUND)
    add_test(NAME tools_title_icon_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_title_icon.py)
    any360_parallel_tests(tools_title_icon_tests)
    add_test(NAME tools_title_metadata_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_title_metadata.py)
    any360_parallel_tests(tools_title_metadata_tests)
    if(TARGET title_icon_probe)
      set_tests_properties(tools_title_icon_tests PROPERTIES ENVIRONMENT
        "ANY360_TITLE_ICON_EXE=$<TARGET_FILE:title_icon_probe>;ANY360_TITLE_ICON_RC_EXE=$<TARGET_FILE:title_icon_rc_probe>;ANY360_TITLE_ICON_OWN_EXE=$<TARGET_FILE:title_icon_own_probe>")
    endif()
  endif()
endif()
