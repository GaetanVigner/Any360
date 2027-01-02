# any360::sys: the native system layer (stage 1 of docs/DESIGN.md). `any360_sys` is portable C++23 with no
# dependency; `any360_sys_ppc` adds the PowerPC ABI adapters a static recompilation binds (needs the reference SDK's
# headers for PPCContext); `sys_io_tests` runs every adapter against the reference runtime's implementation.
#
#   cmake -S layer/sys -B out/sys -G Ninja -DANY360_REFERENCE_SDK=<ReXGlue SDK install (include/, lib/, bin/)>
#   cmake --build out/sys && ctest --test-dir out/sys --output-on-failure
cmake_minimum_required(VERSION 3.25)
project(any360_sys LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The glyph sets (assets/glyphs) beside a title's executable, in glyphs/, where the graphics binding looks for them
# (any360/host/rexglue.h, GraphicsOptions::glyphs_dir): any360_copy_glyphs(<title target>) after each build.
set(ANY360_GLYPH_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/../../assets/glyphs" CACHE INTERNAL "Any360's glyph sets")
function(any360_copy_glyphs target)
  file(GLOB _any360_glyphs "${ANY360_GLYPH_ASSETS}/*.json" "${ANY360_GLYPH_ASSETS}/*_64.png" "${ANY360_GLYPH_ASSETS}/*_128.png")
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/glyphs"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_any360_glyphs} "$<TARGET_FILE_DIR:${target}>/glyphs"
    VERBATIM)
endfunction()

add_library(any360_sys STATIC src/rtl.cpp src/info.cpp src/config.cpp src/error_tables.cpp src/video.cpp src/net.cpp src/online.cpp src/online_friends.cpp src/online_search.cpp src/online_stats.cpp src/xhttp.cpp
            src/threading.cpp src/format.cpp src/objects.cpp src/scheduler.cpp src/processors.cpp src/precise_sleep.cpp src/frame_pacer.cpp src/timer_resolution.cpp src/user_data_copy.cpp src/exit_trace.cpp src/host_names.cpp src/memory.cpp src/pool.cpp src/files.cpp src/host_times.cpp src/xam.cpp src/xam_messages.cpp src/sessions.cpp src/win32.cpp src/input.cpp src/input_bindings.cpp src/input_glyphs.cpp src/input_players.cpp src/json.cpp src/png.cpp src/crypt.cpp src/crypt_blocks.cpp src/crypt_host.cpp src/ldi.cpp src/xmem_stream.cpp src/crypt_more.cpp src/crypt_sched.cpp src/rtl_strings.cpp src/object_queries.cpp src/xmem.cpp src/file_delete.cpp src/xam_win32.cpp src/misc_calls.cpp src/time_zone.cpp
            src/graphics.cpp src/audio.cpp src/variables.cpp src/time_base.cpp src/host_sockets.cpp src/version.cpp src/stop_signals.cpp
            src/title_name.cpp src/window_titles.cpp src/fibers.cpp src/camera.cpp src/camera_mf.cpp src/camera_v4l2.cpp)
target_include_directories(any360_sys PUBLIC include)
# Any360's version (VERSION + commits, tools/any360_version.py) in any360/sys/version_generated.h, refreshed at
# every build: any360::sys::Version() (include/any360/sys/version.h).
set(ANY360_VERSION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/any360/sys/version_generated.h")
add_custom_target(any360_version_header
  COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_CURRENT_SOURCE_DIR}/../.. -DOUT=${ANY360_VERSION_HEADER}
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/any360_version.cmake
  BYPRODUCTS ${ANY360_VERSION_HEADER} VERBATIM)
add_dependencies(any360_sys any360_version_header)
target_include_directories(any360_sys PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
if(WIN32)
  target_link_libraries(any360_sys PUBLIC ws2_32)  # the host's sockets (src/host_sockets.cpp)
  target_link_libraries(any360_sys PUBLIC bcrypt)  # the host's hashes, CNG (src/crypt_host.cpp)
  target_link_libraries(any360_sys PUBLIC user32 gdi32)  # the window title watch: thread hook, icons (src/window_titles.cpp)
  target_link_libraries(any360_sys PUBLIC winmm)  # the timer resolution (src/timer_resolution.cpp)
  target_link_libraries(any360_sys PUBLIC shell32 ole32)  # the known folders (src/user_data_copy.cpp)
  target_link_libraries(any360_sys PUBLIC psapi)  # the loaded modules (src/exit_trace.cpp)
  target_link_libraries(any360_sys PUBLIC mfplat mf mfreadwrite mfuuid ole32)  # the capture devices (src/camera_mf.cpp)
endif()
# std::thread and the condition variables (the scheduler, objects): libpthread on older glibc (Ubuntu 20.04's 2.31).
find_package(Threads REQUIRED)
target_link_libraries(any360_sys PUBLIC Threads::Threads)
target_compile_options(any360_sys PRIVATE -Wall -Wextra)
# Host heap allocations counted per thread (include/any360/sys/alloc_meter.h): the global operator new / delete of
# every executable that links any360_sys or any360_xdk (the benches', the tests', the titles').
add_library(any360_alloc_meter STATIC src/alloc_meter.cpp)
target_include_directories(any360_alloc_meter PUBLIC include)
target_compile_options(any360_alloc_meter PRIVATE -Wall -Wextra)
target_link_libraries(any360_sys PUBLIC any360_alloc_meter)

# The object manager's scenario tests need no reference runtime.
enable_testing()
include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/any360_test_class.cmake)
add_executable(sys_online_search_tests tests/sys_online_search_tests.cpp)
target_link_libraries(sys_online_search_tests PRIVATE any360_sys)
target_compile_options(sys_online_search_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_online_search_tests COMMAND sys_online_search_tests)

add_executable(sys_online_stats_tests tests/sys_online_stats_tests.cpp)
target_link_libraries(sys_online_stats_tests PRIVATE any360_sys)
target_compile_options(sys_online_stats_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_online_stats_tests COMMAND sys_online_stats_tests)

add_executable(sys_online_friends_tests tests/sys_online_friends_tests.cpp)
target_link_libraries(sys_online_friends_tests PRIVATE any360_sys)
target_compile_options(sys_online_friends_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_online_friends_tests COMMAND sys_online_friends_tests)

add_executable(sys_object_tests tests/sys_object_tests.cpp tests/watched_memory.cpp)
target_link_libraries(sys_object_tests PRIVATE any360_sys)
target_compile_options(sys_object_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_object_tests COMMAND sys_object_tests)
# The dispatcher's header writes against pages a host watches under its own global lock (two threads, a time limit).
add_executable(sys_dispatcher_watch_tests tests/sys_dispatcher_watch_tests.cpp)
target_link_libraries(sys_dispatcher_watch_tests PRIVATE any360_sys)
target_compile_options(sys_dispatcher_watch_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_dispatcher_watch_tests COMMAND sys_dispatcher_watch_tests)
set_tests_properties(sys_dispatcher_watch_tests PROPERTIES TIMEOUT 120)
# The waits a set or a pulse of an event releases, with real threads (--bench: ns and allocations a call).
add_executable(sys_event_release_tests tests/sys_event_release_tests.cpp)
target_link_libraries(sys_event_release_tests PRIVATE any360_sys)
target_compile_options(sys_event_release_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_event_release_tests COMMAND sys_event_release_tests)
set_tests_properties(sys_event_release_tests PROPERTIES TIMEOUT 300)
# Waits that return at once, taken without the dispatcher's lock: one winner a signal, closed handles, waits on all.
add_executable(sys_quick_wait_tests tests/sys_quick_wait_tests.cpp)
target_link_libraries(sys_quick_wait_tests PRIVATE any360_sys)
target_compile_options(sys_quick_wait_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_quick_wait_tests COMMAND sys_quick_wait_tests)
set_tests_properties(sys_quick_wait_tests PROPERTIES TIMEOUT 300)
# Waits on an XAM listener's handle, with real threads: what a notification releases, the system UI's close.
add_executable(sys_listener_tests tests/sys_listener_tests.cpp)
target_link_libraries(sys_listener_tests PRIVATE any360_sys)
target_compile_options(sys_listener_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_listener_tests COMMAND sys_listener_tests)
set_tests_properties(sys_listener_tests PROPERTIES TIMEOUT 300)
# Waits that sleep: no host allocation, the order they are released in, lists shared by several objects.
add_executable(sys_blocked_wait_tests tests/sys_blocked_wait_tests.cpp)
target_link_libraries(sys_blocked_wait_tests PRIVATE any360_sys)
target_compile_options(sys_blocked_wait_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_blocked_wait_tests COMMAND sys_blocked_wait_tests)
set_tests_properties(sys_blocked_wait_tests PROPERTIES TIMEOUT 300)

# Delays and timed waits on the high-resolution timer, off and on.
add_executable(sys_hires_sleep_tests tests/sys_hires_sleep_tests.cpp)
target_link_libraries(sys_hires_sleep_tests PRIVATE any360_sys)
target_compile_options(sys_hires_sleep_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_hires_sleep_tests COMMAND sys_hires_sleep_tests)
set_tests_properties(sys_hires_sleep_tests PROPERTIES TIMEOUT 300)
# Critical sections between real threads: the hand-over to a waiter, the states on the way (--bench: waits, ns a call).
add_executable(sys_section_tests tests/sys_section_tests.cpp)
target_link_libraries(sys_section_tests PRIVATE any360_sys)
target_compile_options(sys_section_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_section_tests COMMAND sys_section_tests)
set_tests_properties(sys_section_tests PROPERTIES TIMEOUT 300)
# What a title sets on a file (times, attributes, mode, allocation) read back by every question, after a new start too
add_executable(sys_file_information_tests tests/sys_file_information_tests.cpp)
target_link_libraries(sys_file_information_tests PRIVATE any360_sys)
target_compile_options(sys_file_information_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_file_information_tests COMMAND sys_file_information_tests)
# Guest fibers on host fibers (include/any360/sys/fibers.h): switching, 1000 fibers, deletion, a fiber ended by an
# exception, a host thread's end, a resume from a thread that does not own the fiber.
add_executable(sys_fiber_tests tests/sys_fiber_tests.cpp)
target_link_libraries(sys_fiber_tests PRIVATE any360_sys)
target_compile_options(sys_fiber_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_fiber_tests COMMAND sys_fiber_tests)
# Any360's version as a build reports it (include/any360/sys/version.h).
add_executable(sys_version_tests tests/sys_version_tests.cpp)
target_link_libraries(sys_version_tests PRIVATE any360_sys)
target_compile_options(sys_version_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_version_tests COMMAND sys_version_tests)

add_executable(sys_crypt_more_tests tests/sys_crypt_more_tests.cpp)
target_link_libraries(sys_crypt_more_tests PRIVATE any360_sys)
target_compile_options(sys_crypt_more_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_crypt_more_tests COMMAND sys_crypt_more_tests)
any360_parallel_tests(sys_crypt_more_tests)

add_executable(sys_crypt_sched_tests tests/sys_crypt_sched_tests.cpp)
target_link_libraries(sys_crypt_sched_tests PRIVATE any360_sys)
target_compile_options(sys_crypt_sched_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_crypt_sched_tests COMMAND sys_crypt_sched_tests)
any360_parallel_tests(sys_crypt_sched_tests)
# The first title a window shows names no runtime (include/any360/sys/window_titles.h): real windows on Windows.
add_executable(sys_host_names_tests tests/sys_host_names_tests.cpp)
target_link_libraries(sys_host_names_tests PRIVATE any360_sys)
target_compile_options(sys_host_names_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_host_names_tests COMMAND sys_host_names_tests)
add_executable(sys_exit_trace_tests tests/sys_exit_trace_tests.cpp)
target_link_libraries(sys_exit_trace_tests PRIVATE any360_sys)
target_compile_options(sys_exit_trace_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_exit_trace_tests COMMAND sys_exit_trace_tests)
if(WIN32)
  add_library(sys_exit_trace_late SHARED tests/sys_exit_trace_late_dll.cpp)
  add_dependencies(sys_exit_trace_tests sys_exit_trace_late)
endif()
add_executable(sys_user_data_copy_tests tests/sys_user_data_copy_tests.cpp)
target_link_libraries(sys_user_data_copy_tests PRIVATE any360_sys)
target_compile_options(sys_user_data_copy_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_user_data_copy_tests COMMAND sys_user_data_copy_tests)
add_executable(sys_timer_resolution_tests tests/sys_timer_resolution_tests.cpp)
target_link_libraries(sys_timer_resolution_tests PRIVATE any360_sys)
target_compile_options(sys_timer_resolution_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_timer_resolution_tests COMMAND sys_timer_resolution_tests)
# The frame rate limit: on a clock of the test's own, then never faster than the rate on the host's (--bench: its cost).
add_executable(sys_frame_pacer_tests tests/sys_frame_pacer_tests.cpp)
target_link_libraries(sys_frame_pacer_tests PRIVATE any360_sys)
target_compile_options(sys_frame_pacer_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_frame_pacer_tests COMMAND sys_frame_pacer_tests)
add_executable(sys_fixed_steps_tests tests/sys_fixed_steps_tests.cpp)
target_link_libraries(sys_fixed_steps_tests PRIVATE any360_sys)
target_compile_options(sys_fixed_steps_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_fixed_steps_tests COMMAND sys_fixed_steps_tests)
# The guest's time base: its segments on clocks of the test's own, then the host's clocks (order, rate, origin, drift
# over 10 s). sys_time_base_bench: a read against the host's clock and the counter alone.
add_executable(sys_time_base_tests tests/sys_time_base_tests.cpp)
target_link_libraries(sys_time_base_tests PRIVATE any360_sys)
target_compile_options(sys_time_base_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_time_base_tests COMMAND sys_time_base_tests)
add_test(NAME sys_time_base_tests_49875 COMMAND sys_time_base_tests 10 49875000)
add_test(NAME sys_time_base_tests_processor COMMAND sys_time_base_tests 10 50000000 processor)
add_test(NAME sys_time_base_tests_processor_49875 COMMAND sys_time_base_tests 10 49875000 processor)
set_tests_properties(sys_time_base_tests sys_time_base_tests_49875 sys_time_base_tests_processor
                     sys_time_base_tests_processor_49875 PROPERTIES TIMEOUT 120)
add_executable(sys_time_base_bench tests/sys_time_base_bench.cpp)
target_link_libraries(sys_time_base_bench PRIVATE any360_sys)
target_compile_options(sys_time_base_bench PRIVATE -Wall -Wextra)
add_executable(sys_window_titles_tests tests/sys_window_titles_tests.cpp)
target_link_libraries(sys_window_titles_tests PRIVATE any360_sys)
target_compile_options(sys_window_titles_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_window_titles_tests COMMAND sys_window_titles_tests)
# The compact indirect-call table's entry format (include/any360/sys/dispatch_table.h).
add_executable(sys_dispatch_table_tests tests/sys_dispatch_table_tests.cpp)
target_include_directories(sys_dispatch_table_tests PRIVATE include)
target_compile_options(sys_dispatch_table_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_dispatch_table_tests COMMAND sys_dispatch_table_tests)
# The console's six hardware threads on few host processors (include/any360/sys/processors.h): 4- and 2-processor hosts.
add_executable(sys_processor_tests tests/sys_processor_tests.cpp)
target_link_libraries(sys_processor_tests PRIVATE any360_sys)
target_compile_options(sys_processor_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_processor_tests COMMAND sys_processor_tests)
# SIGTERM and SIGINT as an orderly stop with a hard deadline (include/any360/sys/stop_signals.h); with SDL started before
# and after the install when the reference SDK has SDL3 (SDL used to take the signal: the 2026-12-14 Linux hang).
add_executable(sys_stop_signals_tests tests/sys_stop_signals_tests.cpp)
target_link_libraries(sys_stop_signals_tests PRIVATE any360_sys)
target_compile_options(sys_stop_signals_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_stop_signals_tests COMMAND sys_stop_signals_tests)
if(WIN32 AND ANY360_REFERENCE_SDK AND EXISTS "${ANY360_REFERENCE_SDK}/include/SDL3/SDL.h"
   AND EXISTS "${ANY360_REFERENCE_SDK}/lib/SDL3-staticrd.lib")
  add_executable(sys_stop_signals_sdl_tests tests/sys_stop_signals_tests.cpp)
  target_compile_definitions(sys_stop_signals_sdl_tests PRIVATE ANY360_STOP_SIGNALS_SDL)
  target_include_directories(sys_stop_signals_sdl_tests SYSTEM PRIVATE "${ANY360_REFERENCE_SDK}/include")
  target_link_libraries(sys_stop_signals_sdl_tests PRIVATE any360_sys "${ANY360_REFERENCE_SDK}/lib/SDL3-staticrd.lib"
                        setupapi winmm imm32 version ole32 oleaut32 user32 gdi32 advapi32 shell32 cfgmgr32 uuid)
  target_compile_options(sys_stop_signals_sdl_tests PRIVATE -Wall -Wextra)
  add_test(NAME sys_stop_signals_sdl_tests COMMAND sys_stop_signals_sdl_tests)
  any360_cpu_tests(sys_stop_signals_sdl_tests)
endif()
# The A/B tool's reading of the frame lines (tools/frame_lows.py): frame figures, usage and efficiency.
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME tools_frame_lows_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_frame_lows.py)
  # A title's generated code over several code modules (tools/inventory.py).
  add_test(NAME tools_inventory_modules_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_inventory_modules.py)
  # Any360's version: VERSION + one number a commit (tools/any360_version.py).
  add_test(NAME tools_any360_version_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_any360_version.py)
  add_test(NAME tools_push_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_push.py)
  # No game artwork in the repository (tools/official_assets.py): its tests, then Any360's own files.
  add_test(NAME tools_official_assets_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_official_assets.py)
  add_test(NAME official_assets_check COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/official_assets.py)
  set_tests_properties(tools_any360_version_tests PROPERTIES ENVIRONMENT "ANY360_CMAKE=${CMAKE_COMMAND}")
  # XAPI's fiber functions found in a title's generated code, their bindings written (tools/xapi_fibers.py).
  add_test(NAME tools_xapi_fibers_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_xapi_fibers.py)
  add_test(NAME tools_xapi_kernel_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_xapi_kernel.py)
  # D3DDevice_CreateTexture found in a title's generated code, its binding written (tools/d3d_textures.py).
  add_test(NAME tools_d3d_textures_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_textures.py)
  # The C runtime functions found in a title's generated code, their bindings written (tools/xdk_crt.py).
  add_test(NAME tools_xdk_crt_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_xdk_crt.py)
  # The rows of a title's own-code check: its binds, their parameters, the counted branches (tools/own_code_checks.py).
  add_test(NAME tools_own_code_checks_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_own_code_checks.py)
  # The D3D runtime's GPU wait step found in a title's generated code, its binding written (tools/xdk_d3d_wait.py).
  add_test(NAME tools_xdk_d3d_wait_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_xdk_d3d_wait.py)
  # The form of D3D_LinkShaders read in each title's generated code (tools/d3d_link_shaders.py).
  add_test(NAME tools_d3d_link_shaders_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_link_shaders.py)
  # No wait of any360::sys reads the time base.
  add_test(NAME tools_time_origins_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_time_origins.py)
  # What a guest DLL module's natives call in the executable (module_host.inc), against the natives' headers.
  add_test(NAME tools_module_host_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_module_host.py)
  # Every system call any360::sys exports reaches a title through a list it includes, or is an exception with its reason.
  add_test(NAME tools_export_bindings_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_export_bindings.py)
  # What native_recognise.py reads of a function: the state a D3D setter marks dirty too.
  add_test(NAME tools_native_recognise_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_native_recognise.py)
  # The titles' D3D layouts as their headers and the tests' files give them.
  add_test(NAME tools_d3d_layout_header_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_layout_header.py)
  # A title's build that makes its d3d_layout.h (any360_d3d_layout), built here with this build's programs.
  add_test(NAME tools_d3d_layout_build_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_layout_build.py)
  set_tests_properties(tools_d3d_layout_build_tests PROPERTIES ENVIRONMENT
                       "ANY360_CMAKE=${CMAKE_COMMAND};ANY360_NINJA=${CMAKE_MAKE_PROGRAM};ANY360_CXX=${CMAKE_CXX_COMPILER};ANY360_TEST_DIR=${CMAKE_CURRENT_BINARY_DIR}")
  add_test(NAME tools_d3d_setter_check_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_setter_check.py)
  # The functions the D3D limit bench checks with their callees stood in for (tools/d3d_reference_models.py).
  add_test(NAME tools_d3d_reference_models_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_reference_models.py)
  # DrawVerticesUP's form read from a title's code, and a port's binding checked against it (tools/d3d_draw_up.py).
  add_test(NAME tools_d3d_draw_up_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_draw_up.py)
  add_test(NAME tools_d3d_allocator_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_allocator.py)
  # A port's D3D bindings on a field its layout leaves unread (tools/d3d_unread_binds.py), and RingAlloc's reading.
  add_test(NAME tools_d3d_unread_binds_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_unread_binds.py)
  # The rows of a title written from its port's bindings (tools/d3d_title_rows.py).
  add_test(NAME tools_d3d_title_rows_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_title_rows.py)
  # The bits of the device's flag bytes, read from the shapes of the code that tests and sets them.
  add_test(NAME tools_d3d_flag_bits_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_flag_bits.py)
  add_test(NAME tools_d3d_draw_helpers_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_draw_helpers.py)
  # The titles' shader flush and the form of the native it binds (tools/d3d_flush_shaders.py).
  add_test(NAME tools_d3d_flush_shaders_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_flush_shaders.py)
  # The system calls a title's report counts as on any360::sys: those its port binds (tools/title_progress.py).
  add_test(NAME tools_title_progress_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_title_progress.py)
  # The titles' library functions: ported and proved per title, the database kept consistent (tools/library_progress.py).
  add_test(NAME tools_library_progress_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_library_progress.py)
  # The proofs of the natives in the titles: their shape and what makes one (db/native_proofs.json).
  add_test(NAME tools_native_proofs_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_native_proofs.py)
  # The C runtime names of the titles: their form, and a function of the title at each address (titles/<title>/crt_names.json).
  add_test(NAME tools_crt_names_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_crt_names.py)
  # Data commits put on a main that moved: the source files merged entry by entry (tools/push_data.py).
  add_test(NAME tools_push_data_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_push_data.py)
  # The catalogue of the natives a game can use: every handler in it, bind lines that exist, files up to date.
  add_test(NAME tools_native_catalogue_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_native_catalogue.py)
  # Every library function a title links, one entry a function shared by the titles (tools/library_inventory.py).
  add_test(NAME tools_library_inventory_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_library_inventory.py)
  # The CPU translator's function selection: a call cycle with a failing member drops the cycle (tools/ppc_translate.py).
  add_test(NAME tools_ppc_translate_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_ppc_translate.py)
  # The CPU translator's function discovery on a made-up image (tools/ppc_translate.py).
  add_test(NAME tools_ppc_discover_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_ppc_discover.py)
  # The instruction ids translated, tested and benched (tools/cpu_tested.py), and the database's state against them.
  add_test(NAME tools_cpu_tested_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_cpu_tested.py)
  # What each instruction id is on the Xenon, from the manuals, and the words the translator traps on (tools/xenon_isa.py).
  add_test(NAME tools_xenon_isa_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_xenon_isa.py)
  # The generated functions' index: bodies by address read on demand, hooks, temp-folder cache (tools/ppc_model.py).
  add_test(NAME tools_ppc_model_index_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_ppc_model_index.py)
  # The perf index's limit labels: stub originals, slower rows, stated differences, the limit factor (tools/perf_index.py).
  add_test(NAME tools_perf_index_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_perf_index.py)
  add_test(NAME tools_archive_profile_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_archive_profile.py)
  add_test(NAME tools_system_lookups_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_system_lookups.py)
  # What each system call's implementation rests on (db/system_call_proofs, tools/system_call_proofs.py).
  add_test(NAME tools_system_call_proofs_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_system_call_proofs.py)
  add_test(NAME tools_engines_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_engines.py)
  # The D3D layout mapper on each title: a fresh run keeps every committed field and value (tools/d3d_layout_map.py).
  add_test(NAME tools_d3d_layout_map_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_d3d_layout_map.py)
  # The functions blocking a port: the list's format, marking done with a version, the reports (tools/coverage.py).
  add_test(NAME tools_coverage_blockers_tests COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_coverage_blockers.py)
  any360_parallel_tests(tools_frame_lows_tests tools_inventory_modules_tests tools_any360_version_tests
                        tools_push_tests tools_xapi_fibers_tests tools_d3d_textures_tests tools_xdk_crt_tests
                        tools_own_code_checks_tests tools_xdk_d3d_wait_tests tools_d3d_link_shaders_tests
                        tools_module_host_tests tools_native_recognise_tests tools_d3d_layout_header_tests
                        tools_d3d_layout_build_tests tools_d3d_setter_check_tests tools_d3d_reference_models_tests
                        tools_d3d_draw_up_tests tools_d3d_unread_binds_tests tools_d3d_title_rows_tests
                        tools_d3d_flag_bits_tests tools_library_progress_tests tools_native_proofs_tests
                        tools_crt_names_tests tools_push_data_tests tools_native_catalogue_tests
                        tools_library_inventory_tests tools_ppc_translate_tests tools_ppc_discover_tests tools_cpu_tested_tests
                        tools_ppc_model_index_tests tools_perf_index_tests tools_d3d_layout_map_tests
                        tools_coverage_blockers_tests)
  set_tests_properties(tools_d3d_layout_build_tests PROPERTIES PROCESSORS 2 COST 160)
endif()
# The input bindings (docs/GLYPHS.md): the JSON reader, the launcher's file, layer 1's mapper; --bench times a sample.
add_executable(sys_input_tests tests/sys_input_tests.cpp)
target_link_libraries(sys_input_tests PRIVATE any360_sys)
target_compile_options(sys_input_tests PRIVATE -Wall -Wextra)
target_compile_definitions(sys_input_tests PRIVATE ANY360_GLYPHS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../assets/glyphs")
add_test(NAME sys_input_tests COMMAND sys_input_tests)
target_sources(any360_sys PRIVATE src/input_prompts.cpp)
add_executable(sys_input_prompts_tests tests/sys_input_prompts_tests.cpp)
target_link_libraries(sys_input_prompts_tests PRIVATE any360_sys)
target_compile_options(sys_input_prompts_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_input_prompts_tests COMMAND sys_input_prompts_tests)
add_executable(sys_png_tests tests/sys_png_tests.cpp)
target_link_libraries(sys_png_tests PRIVATE any360_sys)
target_compile_options(sys_png_tests PRIVATE -Wall -Wextra)
target_compile_definitions(sys_png_tests PRIVATE ANY360_GLYPHS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../assets/glyphs")
add_test(NAME sys_png_tests COMMAND sys_png_tests)
# Not a test: step 12's calls timed, with host memory a call, beside what the host offers (Windows' CNG, wcslen);
# results kept in docs/perf/archive/ (sys_step12_bench [repeats]).
add_executable(sys_step12_bench tests/sys_step12_bench.cpp)
target_link_libraries(sys_step12_bench PRIVATE any360_sys any360_alloc_meter)
target_include_directories(sys_step12_bench PRIVATE tests)
if(WIN32)
    target_link_libraries(sys_step12_bench PRIVATE bcrypt cabinet ntdll)
endif()
target_compile_options(sys_step12_bench PRIVATE -Wall -Wextra)

# The network over the host's loopback sockets.
# LDI's LZX decoder and contexts; on Windows checked against cabinet.dll's LZX encoder (FCI).
add_executable(sys_ldi_tests tests/sys_ldi_tests.cpp)
target_link_libraries(sys_ldi_tests PRIVATE any360_sys)
target_include_directories(sys_ldi_tests PRIVATE tests)
target_compile_options(sys_ldi_tests PRIVATE -Wall -Wextra)
if(WIN32)
  target_link_libraries(sys_ldi_tests PRIVATE cabinet)
endif()
add_test(NAME sys_ldi_tests COMMAND sys_ldi_tests)
any360_parallel_tests(sys_ldi_tests)

add_executable(sys_rtl_mem_io_tests tests/sys_rtl_mem_io_tests.cpp)
target_link_libraries(sys_rtl_mem_io_tests PRIVATE any360_sys any360_alloc_meter)
target_include_directories(sys_rtl_mem_io_tests PRIVATE tests)
target_compile_options(sys_rtl_mem_io_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_rtl_mem_io_tests COMMAND sys_rtl_mem_io_tests)
any360_parallel_tests(sys_rtl_mem_io_tests)
add_executable(sys_xam_win32_tests tests/sys_xam_win32_tests.cpp)
target_link_libraries(sys_xam_win32_tests PRIVATE any360_sys any360_alloc_meter)
target_include_directories(sys_xam_win32_tests PRIVATE tests)
target_compile_options(sys_xam_win32_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_xam_win32_tests COMMAND sys_xam_win32_tests)
any360_parallel_tests(sys_xam_win32_tests)
add_executable(sys_xmsg_title_tests tests/sys_xmsg_title_tests.cpp)
target_link_libraries(sys_xmsg_title_tests PRIVATE any360_sys)
target_include_directories(sys_xmsg_title_tests PRIVATE tests)
target_compile_options(sys_xmsg_title_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_xmsg_title_tests COMMAND sys_xmsg_title_tests)
any360_parallel_tests(sys_xmsg_title_tests)
add_executable(sys_misc_calls_tests tests/sys_misc_calls_tests.cpp)
target_link_libraries(sys_misc_calls_tests PRIVATE any360_sys any360_alloc_meter)
target_include_directories(sys_misc_calls_tests PRIVATE tests)
target_compile_options(sys_misc_calls_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_misc_calls_tests COMMAND sys_misc_calls_tests)
any360_parallel_tests(sys_misc_calls_tests)

add_executable(sys_time_zone_tests tests/sys_time_zone_tests.cpp)
target_link_libraries(sys_time_zone_tests PRIVATE any360_sys any360_alloc_meter)
target_include_directories(sys_time_zone_tests PRIVATE tests)
target_compile_options(sys_time_zone_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_time_zone_tests COMMAND sys_time_zone_tests)

add_executable(sys_xmem_stream_tests tests/sys_xmem_stream_tests.cpp)
target_link_libraries(sys_xmem_stream_tests PRIVATE any360_sys)
target_include_directories(sys_xmem_stream_tests PRIVATE tests)
target_compile_options(sys_xmem_stream_tests PRIVATE -Wall -Wextra)
if(WIN32)
  target_link_libraries(sys_xmem_stream_tests PRIVATE cabinet)
endif()
add_test(NAME sys_xmem_stream_tests COMMAND sys_xmem_stream_tests)
# The guest write hook (any360/sys/guest_writes.h): file reads and LDI output into watched guest pages.
add_executable(sys_guest_write_tests tests/sys_guest_write_tests.cpp)
target_link_libraries(sys_guest_write_tests PRIVATE any360_sys)
target_include_directories(sys_guest_write_tests PRIVATE tests)
target_compile_options(sys_guest_write_tests PRIVATE -Wall -Wextra)
if(WIN32)
  target_link_libraries(sys_guest_write_tests PRIVATE cabinet)
endif()
add_test(NAME sys_guest_write_tests COMMAND sys_guest_write_tests)
# Overlapped reads on the layer's I/O threads (FileSystem::ReadFileOverlapped).
add_executable(sys_async_io_tests tests/sys_async_io_tests.cpp)
target_link_libraries(sys_async_io_tests PRIVATE any360_sys)
target_compile_options(sys_async_io_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_async_io_tests COMMAND sys_async_io_tests)
add_executable(sys_xhttp_tests tests/sys_xhttp_tests.cpp)
target_link_libraries(sys_xhttp_tests PRIVATE any360_sys)
if(WIN32)
  target_link_libraries(sys_xhttp_tests PRIVATE winhttp)
endif()
target_compile_options(sys_xhttp_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_xhttp_tests COMMAND sys_xhttp_tests)

add_executable(sys_net_tests tests/sys_net_tests.cpp)
target_link_libraries(sys_net_tests PRIVATE any360_sys)
target_compile_options(sys_net_tests PRIVATE -Wall -Wextra)
add_test(NAME sys_net_tests COMMAND sys_net_tests)

# any360::xdk: native replacements of statically linked library functions, with their tests and benchmark.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../xdk ${CMAKE_CURRENT_BINARY_DIR}/xdk)

# any360::engines: native replacements of studios' engine code, with their tests and benchmarks.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../engines ${CMAKE_CURRENT_BINARY_DIR}/engines)

# any360::cpu: the translator of the titles' PowerPC code, with its instruction and end-to-end tests (Any360's own
# build only, not a title's that adds this folder).
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../cpu ${CMAKE_CURRENT_BINARY_DIR}/cpu)
endif()

# any360::gfx, built with the system layer it sits on.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../gfx ${CMAKE_CURRENT_BINARY_DIR}/gfx)

set(ANY360_REFERENCE_SDK "" CACHE PATH "ReXGlue SDK install used as the reference (include/, lib/, bin/)")
if(ANY360_REFERENCE_SDK)
    add_library(any360_sys_ppc STATIC ppc/exports.cpp)
    target_link_libraries(any360_sys_ppc PUBLIC any360_sys)
    # SSE4.1, as the titles' recompiled code is.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$")
        target_compile_options(any360_sys_ppc PRIVATE -msse4.1)
    endif()
    target_include_directories(any360_sys_ppc SYSTEM PUBLIC "${ANY360_REFERENCE_SDK}/include")
    target_compile_definitions(any360_sys_ppc PUBLIC SPDLOG_COMPILED_LIB SPDLOG_FMT_EXTERNAL $<$<BOOL:${WIN32}>:NOMINMAX WIN32_LEAN_AND_MEAN>)

    # The XMA decoder (an XmaBackend, src/xma.cpp): FFmpeg's xmaframes decoder (FFmpeg is LGPL), always Any360's own
    # build of the SDK's FFmpeg (third_party/ffmpeg, NOTICE.md), with FFmpeg's x86 assembly on the XMA path unless
    # ANY360_FFMPEG_X86ASM is off. Its archives are also given as link options, so that they come first on every
    # link line that has any360_sys_xma: a title whose SDK also builds FFmpeg (libavcodec, libavutil targets under
    # REXSDK_DIR) gets each FFmpeg symbol from Any360's archives.
    if(DEFINED ANY360_FFMPEG_VENDORED AND NOT ANY360_FFMPEG_VENDORED)
        message(FATAL_ERROR "ANY360_FFMPEG_VENDORED=OFF: titles link Any360's FFmpeg (layer/sys/third_party/ffmpeg) "
                            "only; remove the option from the build.")
    endif()
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$")
        message(FATAL_ERROR "Any360's FFmpeg (layer/sys/third_party/ffmpeg) is configured for x86-64 only, "
                            "not ${CMAKE_SYSTEM_PROCESSOR}.")
    endif()
    add_subdirectory(third_party/ffmpeg)
    add_library(any360_sys_xma STATIC src/xma.cpp)
    target_link_libraries(any360_sys_xma PUBLIC any360_sys any360_avcodec any360_avutil)
    target_link_options(any360_sys_xma INTERFACE
        "$<TARGET_LINKER_FILE:any360_avcodec>" "$<TARGET_LINKER_FILE:any360_avutil>")
    target_compile_options(any360_sys_xma PRIVATE -Wall -Wextra -Wno-deprecated-declarations)
    add_test(NAME ffmpeg_glue_tests
             COMMAND "${CMAKE_COMMAND}" "-DANY360_SYS_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
                     "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/ffmpeg_glue_tests" "-DGENERATOR=${CMAKE_GENERATOR}"
                     "-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}" "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
                     "-DC_COMPILER=${CMAKE_C_COMPILER}" "-DREFERENCE_SDK=${ANY360_REFERENCE_SDK}"
                     "-DNASM=${ANY360_NASM}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/ffmpeg_glue_tests.cmake")
    any360_parallel_tests(ffmpeg_glue_tests)
    set_tests_properties(ffmpeg_glue_tests PROPERTIES COST 470)
    if(TARGET any360_sys_xma)
        add_executable(xma_tests tests/xma_tests.cpp)
        # Built with FFmpeg's x86 assembly: the test checks that FFmpeg detects the processor's SIMD (it is live).
        if(ANY360_FFMPEG_X86ASM)
            target_compile_definitions(xma_tests PRIVATE ANY360_FFMPEG_X86ASM=1)
        endif()
        target_link_libraries(xma_tests PRIVATE any360_sys_xma)
        target_compile_options(xma_tests PRIVATE -Wall -Wextra -Wno-deprecated-declarations)
        add_test(NAME xma_tests COMMAND xma_tests)
        # Timings of the frame decoder on a capture from a title (not committed: xma_bench <capture>); on Windows it
        # also counts the C runtime's allocations through the program's import table.
        add_executable(xma_bench tests/xma_bench.cpp)
        target_link_libraries(xma_bench PRIVATE any360_sys_xma)
        target_compile_options(xma_bench PRIVATE -Wall -Wextra -Wno-deprecated-declarations)
    endif()

    # The audio group's output (host/rexglue's audio.cpp) links against a title's SDL: on in a title's build, off
    # when this layer is built on its own (its tests), which has no SDL to link.
    if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        set(_any360_host_audio OFF)
    else()
        set(_any360_host_audio ON)
    endif()
    option(ANY360_HOST_AUDIO "Build the audio group's output (SDL) into the ReXGlue binding" ${_any360_host_audio})

    # The binding of a ReXGlue title to these layers (graphics first): built here to keep it compiling.
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../host/rexglue ${CMAKE_CURRENT_BINARY_DIR}/host/rexglue)

    # Any360's own benchmark title (docs/BENCH.md): scenes run on these layers as a recompiled title runs on them.
    if(WIN32)
        add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../bench ${CMAKE_CURRENT_BINARY_DIR}/bench)
    endif()

    enable_testing()
    add_executable(sys_io_tests tests/sys_io_tests.cpp)
    target_include_directories(sys_io_tests PRIVATE tests)
    target_compile_options(sys_io_tests PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_io_tests PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib" ws2_32)
        foreach(_dll rexruntimerd.dll TracyClientrd.dll)
            add_custom_command(TARGET sys_io_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                               "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:sys_io_tests>")
        endforeach()
    else()
        target_link_libraries(sys_io_tests PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    add_test(NAME sys_io_tests COMMAND sys_io_tests)
    any360_parallel_tests(sys_io_tests)
    # The original against Any360 through the PowerPC ABI for step 12's calls (a benchmark, not a test).
    add_executable(sys_crypt_more_bench tests/sys_crypt_more_bench.cpp)
    target_include_directories(sys_crypt_more_bench PRIVATE tests)
    target_compile_options(sys_crypt_more_bench PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_crypt_more_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(sys_crypt_more_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    add_executable(sys_crypt_sched_bench tests/sys_crypt_sched_bench.cpp)
    target_include_directories(sys_crypt_sched_bench PRIVATE tests)
    target_compile_options(sys_crypt_sched_bench PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_crypt_sched_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(sys_crypt_sched_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    add_executable(sys_rtl_mem_io_bench tests/sys_rtl_mem_io_bench.cpp)
    target_include_directories(sys_rtl_mem_io_bench PRIVATE tests)
    target_compile_options(sys_rtl_mem_io_bench PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_rtl_mem_io_bench PRIVATE any360_sys_ppc any360_alloc_meter
            "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib" "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib"
            "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(sys_rtl_mem_io_bench PRIVATE any360_sys_ppc any360_alloc_meter
            "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    add_executable(sys_xam_win32_bench tests/sys_xam_win32_bench.cpp)
    target_include_directories(sys_xam_win32_bench PRIVATE tests)
    target_compile_options(sys_xam_win32_bench PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_xam_win32_bench PRIVATE any360_sys_ppc any360_alloc_meter
            "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib" "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib"
            "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(sys_xam_win32_bench PRIVATE any360_sys_ppc any360_alloc_meter
            "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    add_executable(sys_misc_calls_bench tests/sys_misc_calls_bench.cpp)
    target_include_directories(sys_misc_calls_bench PRIVATE tests)
    target_compile_options(sys_misc_calls_bench PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_misc_calls_bench PRIVATE any360_sys_ppc any360_alloc_meter
            "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib" "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib"
            "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(sys_misc_calls_bench PRIVATE any360_sys_ppc any360_alloc_meter
            "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    add_executable(sys_abi_bench tests/sys_abi_bench.cpp)
    target_include_directories(sys_abi_bench PRIVATE tests)
    target_compile_options(sys_abi_bench PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_abi_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
        target_link_libraries(sys_abi_bench PRIVATE cabinet)
    else()
        target_link_libraries(sys_abi_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    # Step 12's adapters called as a title calls them (registers in, r3 and guest bytes out).
    add_executable(sys_adapter_tests tests/sys_adapter_tests.cpp)
    target_include_directories(sys_adapter_tests PRIVATE tests)
    target_compile_options(sys_adapter_tests PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_adapter_tests PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(sys_adapter_tests PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    add_test(NAME sys_adapter_tests COMMAND sys_adapter_tests)
    # XNetGetOpt and XnpLogonGetStatus through their adapters.
    add_executable(sys_net_xnp_tests tests/sys_net_xnp_tests.cpp)
    target_include_directories(sys_net_xnp_tests PRIVATE tests)
    target_compile_options(sys_net_xnp_tests PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_net_xnp_tests PRIVATE any360_sys_ppc any360_alloc_meter
                              "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib" "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(sys_net_xnp_tests PRIVATE any360_sys_ppc any360_alloc_meter
                              "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    add_test(NAME sys_net_xnp_tests COMMAND sys_net_xnp_tests)
    any360_parallel_tests(sys_net_xnp_tests)
    # Every call of unknown_calls.inc through its adapter.
    add_executable(sys_unknown_calls_tests tests/sys_unknown_calls_tests.cpp)
    target_include_directories(sys_unknown_calls_tests PRIVATE tests)
    target_compile_options(sys_unknown_calls_tests PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_unknown_calls_tests PRIVATE any360_sys_ppc any360_alloc_meter
                              "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib" "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(sys_unknown_calls_tests PRIVATE any360_sys_ppc any360_alloc_meter
                              "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    add_test(NAME sys_unknown_calls_tests COMMAND sys_unknown_calls_tests)
    any360_parallel_tests(sys_unknown_calls_tests)
    # Imported calls of no known console contract, called as a title calls them.
    add_executable(sys_title_rest_tests tests/sys_title_rest_tests.cpp)
    target_include_directories(sys_title_rest_tests PRIVATE tests)
    target_compile_options(sys_title_rest_tests PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_title_rest_tests PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(sys_title_rest_tests PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    add_test(NAME sys_title_rest_tests COMMAND sys_title_rest_tests)
    any360_parallel_tests(sys_title_rest_tests)

    # The oracle with the reference kernel running: the same libraries, a guest thread of the reference runtime.
    add_executable(sys_runtime_tests tests/sys_runtime_tests.cpp)
    target_include_directories(sys_runtime_tests PRIVATE tests)
    target_compile_options(sys_runtime_tests PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_runtime_tests PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(sys_runtime_tests PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()
    if(WIN32)
        foreach(_dll rexruntimerd.dll TracyClientrd.dll)
            add_custom_command(TARGET sys_runtime_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                               "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:sys_runtime_tests>")
        endforeach()
    endif()
    add_test(NAME sys_runtime_tests COMMAND sys_runtime_tests)
    add_test(NAME sys_runtime_tests_processor COMMAND sys_runtime_tests processor)
    # The xam and xbdm calls titles import, the original against Any360 through the ABI, the reference kernel running.
    add_executable(xam_abi_bench tests/xam_abi_bench.cpp)
    target_compile_options(xam_abi_bench PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(xam_abi_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    else()
        target_link_libraries(xam_abi_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()

    # The xboxkrnl calls timed against the reference with its kernel running, with their lower bounds.
    add_executable(sys_kernel_bench tests/sys_kernel_bench.cpp)
    target_include_directories(sys_kernel_bench PRIVATE tests)
    target_compile_options(sys_kernel_bench PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_kernel_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
        foreach(_dll rexruntimerd.dll TracyClientrd.dll)
            add_custom_command(TARGET sys_kernel_bench POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                               "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:sys_kernel_bench>")
        endforeach()
    else()
        target_link_libraries(sys_kernel_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()

    # Virtual and physical allocations timed against the reference with its kernel running, the address space shared with
    # it as a title's host does (a benchmark, not a test; sys_memory_bench [rows]).
    add_executable(sys_memory_bench tests/sys_memory_bench.cpp)
    target_include_directories(sys_memory_bench PRIVATE tests)
    target_compile_options(sys_memory_bench PRIVATE -Wall -Wextra)
    if(WIN32)
        target_link_libraries(sys_memory_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
        foreach(_dll rexruntimerd.dll TracyClientrd.dll)
            add_custom_command(TARGET sys_memory_bench POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                               "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:sys_memory_bench>")
        endforeach()
    else()
        target_link_libraries(sys_memory_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/librexruntimerd.so")
    endif()

    # The calls a title waits in, with real guest threads: wake latency and processor time (a benchmark, not a test;
    # sys_wait_bench [sections] [affinity]).
    if(WIN32)
        add_executable(sys_wait_bench tests/sys_wait_bench.cpp)
        target_include_directories(sys_wait_bench PRIVATE tests)
        target_compile_options(sys_wait_bench PRIVATE -Wall -Wextra)
        target_link_libraries(sys_wait_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
        foreach(_dll rexruntimerd.dll TracyClientrd.dll)
            add_custom_command(TARGET sys_wait_bench POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                               "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:sys_wait_bench>")
        endforeach()
    endif()
endif()
