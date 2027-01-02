# any360_host_rexglue: binds a title built on the ReXGlue runtime (stage 0) to Any360's layers, a piece at a time
# (include/any360/host/rexglue.h). Compiled in the title's build, against the runtime's headers; layer/sys adds it
# when ANY360_REFERENCE_SDK names a runtime install. A title adds layer/sys with EXCLUDE_FROM_ALL and links this.
# Diagnostics with no runtime or renderer behind them: thread stacks, the hitch tracer (any360/host/hitch_tracer.h),
# the function profiler (any360/host/profiler.h), the process's CPU and GPU usage (any360/host/usage.h).
add_library(any360_host_diagnostics STATIC src/thread_stacks.cpp src/hitch_tracer.cpp src/profiler.cpp src/usage.cpp
            src/guest_fault.cpp)
target_include_directories(any360_host_diagnostics PUBLIC include)
target_compile_options(any360_host_diagnostics PRIVATE -Wall -Wextra)
if(WIN32)
    set_source_files_properties(src/thread_stacks.cpp PROPERTIES COMPILE_OPTIONS "-fasync-exceptions")
endif()
if(WIN32)
  target_link_libraries(any360_host_diagnostics PUBLIC dbghelp psapi winmm gdi32)
else()
  target_link_libraries(any360_host_diagnostics PUBLIC ${CMAKE_DL_LIBS})
endif()
add_library(any360_host_rexglue STATIC src/rexglue.cpp src/system.cpp src/title_window.cpp src/guest_fibers.cpp)
target_include_directories(any360_host_rexglue PUBLIC include)
# The any360_bind_<library> functions below take a title's executable or, with MODULE, a guest DLL module's library that
# any360_bind_module_targets took before (the binding is then compiled into the module: any360/host/module_host.h).
# This adds the binding source they write to `target`, off a module's precompiled header (the generated code's).
function(_any360_add_binding target out module)
  if(module)
    get_target_property(_guest ${target} ANY360_GUEST_MODULE)
    if(NOT _guest)
      message(FATAL_ERROR "${target}: not a guest DLL module of any360_bind_module_targets (call it first)")
    endif()
  endif()
  target_sources(${target} PRIVATE "${out}")
  if(module)
    set_source_files_properties("${out}" TARGET_DIRECTORY ${target} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
  endif()
endfunction()
include(cmake/xaudio_vmaddfp_check.cmake)
# The title's own sources of `target`, for the tools below: a function they bind or define themselves is left to them (no
# symbol defined twice), with a line in the build's log. `list` gets the file naming them (written once a target),
# `sources` the same as an expression to depend on; the generated code and the files these functions write are not in it.
function(_any360_own_sources target list sources)
  set(_own "$<FILTER:$<FILTER:$<TARGET_PROPERTY:${target},SOURCES>,INCLUDE,\\.(c|cc|cpp|cxx|h|hpp|inl)$>,EXCLUDE,(/${target}_(xdk_crt|xapi_fibers|d3d_textures|d3d_gpu_wait)\\.cpp|_recomp\\.[0-9]+\\.cpp)$>")
  get_target_property(_list ${target} ANY360_OWN_SOURCES_LIST)
  if(NOT _list)
    set(_list "${CMAKE_CURRENT_BINARY_DIR}/${target}_own_sources.txt")
    file(GENERATE OUTPUT "${_list}" CONTENT "$<JOIN:${_own},\n>\n")
    set_target_properties(${target} PROPERTIES ANY360_OWN_SOURCES_LIST "${_list}")
  endif()
  set(${list} "${_list}" PARENT_SCOPE)
  set(${sources} "${_own}" PARENT_SCOPE)
endfunction()
# any360_bind_xapi_fibers(<title target> <title's generated folder> [MODULE]): XAPI's fiber functions found in the
# title's generated code (tools/xapi_fibers.py) and bound on Any360's guest fibers (any360/host/guest_fibers.h), the
# bindings written at build time into <target>_xapi_fibers.cpp. A title with no fibers gets no binding.
set(ANY360_XAPI_FIBERS_TOOL "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/xapi_fibers.py" CACHE INTERNAL "tools/xapi_fibers.py")
function(any360_bind_xapi_fibers target generated)
  cmake_parse_arguments(ARG "MODULE" "" "" ${ARGN})
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(_out "${CMAKE_CURRENT_BINARY_DIR}/${target}_xapi_fibers.cpp")
  file(GLOB _sources CONFIGURE_DEPENDS "${generated}/*.cpp")
  _any360_own_sources(${target} _list _own)
  add_custom_command(OUTPUT "${_out}"
    COMMAND Python3::Interpreter -I "${ANY360_XAPI_FIBERS_TOOL}" --generated "${generated}" --out "${_out}"
            --json "${CMAKE_CURRENT_BINARY_DIR}/${target}_xapi_fibers.json"
            --sources "${_list}" --source-dir "${CMAKE_CURRENT_SOURCE_DIR}"
    DEPENDS "${ANY360_XAPI_FIBERS_TOOL}" "${ANY360_XDK_CRT_TOOL}" "${ANY360_XDK_D3D_WAIT_TOOL}" ${_sources} "${_list}"
            "${_own}"
    COMMENT "XAPI fibers of ${target} (tools/xapi_fibers.py)" VERBATIM)
  _any360_add_binding(${target} "${_out}" "${ARG_MODULE}")
  any360_check_binds(${target} "${generated}")
endfunction()
# any360_bind_d3d_textures(<title target> <title's generated folder> [MODULE]): D3DDevice_CreateTexture found in the
# title's generated code (tools/d3d_textures.py) and bound on Any360's native (any360/host/xdk_natives.h D3dCreateTexture),
# written at build time into <target>_d3d_textures.cpp. A folder with no CreateTexture gets no binding.
set(ANY360_D3D_TEXTURES_TOOL "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_textures.py" CACHE INTERNAL "tools/d3d_textures.py")
function(any360_bind_d3d_textures target generated)
  cmake_parse_arguments(ARG "MODULE" "" "" ${ARGN})
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(_out "${CMAKE_CURRENT_BINARY_DIR}/${target}_d3d_textures.cpp")
  file(GLOB _sources CONFIGURE_DEPENDS "${generated}/*.cpp")
  _any360_own_sources(${target} _list _own)
  add_custom_command(OUTPUT "${_out}"
    COMMAND Python3::Interpreter -I "${ANY360_D3D_TEXTURES_TOOL}" --generated "${generated}" --out "${_out}"
            --json "${CMAKE_CURRENT_BINARY_DIR}/${target}_d3d_textures.json"
            --sources "${_list}" --source-dir "${CMAKE_CURRENT_SOURCE_DIR}"
    DEPENDS "${ANY360_D3D_TEXTURES_TOOL}" "${ANY360_XDK_CRT_TOOL}" "${ANY360_XDK_D3D_WAIT_TOOL}" ${_sources} "${_list}"
            "${_own}"
    COMMENT "D3D CreateTexture of ${target} (tools/d3d_textures.py)" VERBATIM)
  _any360_add_binding(${target} "${_out}" "${ARG_MODULE}")
  any360_check_binds(${target} "${generated}")
endfunction()
# any360_bind_xdk_crt(<title target> <title's generated folder> [MODULE] [<addresses left out>]): the C runtime
# functions Any360 has natives for, found in the title's generated code by their instructions (tools/xdk_crt.py), bound at
# build time into <target>_xdk_crt.cpp. They run as host routines with --any360_xdk_unchecked=true. The optional list
# leaves out functions the title still binds to a copy of its own (semicolon- or comma-separated addresses). An
# executable's D3D GPU wait step is bound here too; a module's by any360_bind_d3d_gpu_wait.
set(ANY360_XDK_CRT_TOOL "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/xdk_crt.py" CACHE INTERNAL "tools/xdk_crt.py")
set(ANY360_XDK_CRT_SIGNATURES "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/xdk_crt_signatures.json" CACHE INTERNAL
    "tools/xdk_crt_signatures.json")
function(any360_bind_xdk_crt target generated)
  cmake_parse_arguments(ARG "MODULE" "" "" ${ARGN})
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(_out "${CMAKE_CURRENT_BINARY_DIR}/${target}_xdk_crt.cpp")
  string(REPLACE ";" "," _except "${ARG_UNPARSED_ARGUMENTS}")
  set(_module)
  if(ARG_MODULE)
    set(_module --module)
  endif()
  file(GLOB _sources CONFIGURE_DEPENDS "${generated}/*.cpp")
  _any360_own_sources(${target} _list _own)
  add_custom_command(OUTPUT "${_out}"
    COMMAND Python3::Interpreter -I "${ANY360_XDK_CRT_TOOL}" --generated "${generated}" --out "${_out}"
            --json "${CMAKE_CURRENT_BINARY_DIR}/${target}_xdk_crt.json" "--except=${_except}"
            --sources "${_list}" --source-dir "${CMAKE_CURRENT_SOURCE_DIR}" ${_module}
    DEPENDS "${ANY360_XDK_CRT_TOOL}" "${ANY360_XDK_D3D_WAIT_TOOL}" "${ANY360_XDK_CRT_SIGNATURES}" ${_sources} "${_list}"
            "${_own}"
    COMMENT "C runtime natives of ${target} (tools/xdk_crt.py)" VERBATIM)
  _any360_add_binding(${target} "${_out}" "${ARG_MODULE}")
  any360_check_binds(${target} "${generated}")
endfunction()
# any360_d3d_layout(<target> <title> <generated folder>): the title's D3D layout (d3d_layout.h), made by its build.
include("${CMAKE_CURRENT_LIST_DIR}/cmake/any360_d3d_layout.cmake")
# any360_bind_d3d_gpu_wait(<target> <generated folder> MODULE [EXCEPT <address>...]): a guest DLL module's copy of the
# D3D runtime's GPU wait step, found in the module's generated code by its instructions (tools/xdk_d3d_wait.py) and
# bound on D3dGpuWaitStep (any360_bind_module_targets first), written at build time into <target>_d3d_gpu_wait.cpp. The
# executable's own step is bound by any360_bind_xdk_crt. EXCEPT: a step the title still binds by hand, left out. No
# step: no binding.
set(ANY360_XDK_D3D_WAIT_TOOL "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/xdk_d3d_wait.py" CACHE INTERNAL
    "tools/xdk_d3d_wait.py")
function(any360_bind_d3d_gpu_wait target generated)
  cmake_parse_arguments(ARG "MODULE" "" "EXCEPT" ${ARGN})
  if(NOT ARG_MODULE)
    message(FATAL_ERROR "any360_bind_d3d_gpu_wait(${target}): MODULE only; the executable's step is bound by any360_bind_xdk_crt")
  endif()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(_out "${CMAKE_CURRENT_BINARY_DIR}/${target}_d3d_gpu_wait.cpp")
  string(REPLACE ";" "," _except "${ARG_EXCEPT}")
  file(GLOB _sources CONFIGURE_DEPENDS "${generated}/*.cpp")
  _any360_own_sources(${target} _list _own)
  add_custom_command(OUTPUT "${_out}"
    COMMAND Python3::Interpreter -I "${ANY360_XDK_D3D_WAIT_TOOL}" --generated "${generated}" --out "${_out}"
            --json "${CMAKE_CURRENT_BINARY_DIR}/${target}_d3d_gpu_wait.json" "--except=${_except}" --module
            --sources "${_list}" --source-dir "${CMAKE_CURRENT_SOURCE_DIR}"
    DEPENDS "${ANY360_XDK_D3D_WAIT_TOOL}" "${ANY360_XDK_CRT_TOOL}" ${_sources} "${_list}" "${_own}"
    COMMENT "D3D GPU wait step of ${target} (tools/xdk_d3d_wait.py)" VERBATIM)
  _any360_add_binding(${target} "${_out}" TRUE)
  any360_check_binds(${target} "${generated}")
endfunction()
# The renderer stays private: its vendored headers (fmt among them) must not reach the title's sources.
target_link_libraries(any360_host_rexglue PUBLIC any360_sys_ppc any360_host_diagnostics any360_gfx PRIVATE any360_gfx_vulkan)
target_compile_options(any360_host_rexglue PRIVATE -Wall -Wextra)
# The settings glue logs through the runtime's spdlog: kept apart from the renderer's vendored fmt (its namespace
# renamed) so it compiles against the runtime's fmt. Titles get it with the binding. With it, the native replacements
# of library functions (xdk_natives.h), which log and read settings the same way.
add_library(any360_host_rexglue_settings STATIC src/settings.cpp src/crash_report.cpp src/xdk_natives.cpp src/time_base_check.cpp
            src/engine_natives.cpp src/title_natives.cpp src/d3d_selftest.cpp src/d3d_draw.cpp src/players.cpp src/pointer_lock.cpp
            src/lua_verify.cpp)
target_include_directories(any360_host_rexglue_settings PUBLIC include)
target_link_libraries(any360_host_rexglue_settings PUBLIC any360_sys_ppc any360_xdk any360_engine_lionhead
                      any360_host_diagnostics)
target_compile_options(any360_host_rexglue_settings PRIVATE -Wall -Wextra)
target_link_libraries(any360_host_rexglue PUBLIC any360_host_rexglue_settings)
# The audio group's decoder and output (StartAudio), when the XMA decoder is built and the build is a title's
# (ANY360_HOST_AUDIO: its SDL output links against the title's SDL).
if(TARGET any360_sys_xma AND ANY360_HOST_AUDIO)
    target_sources(any360_host_rexglue PRIVATE src/audio.cpp)
    target_link_libraries(any360_host_rexglue PUBLIC any360_sys_xma)
    target_compile_definitions(any360_host_rexglue PUBLIC ANY360_REXGLUE_AUDIO)
    target_compile_definitions(any360_host_rexglue_settings PRIVATE ANY360_REXGLUE_AUDIO)
    # The settings start the audio group (StartAudio, in the binding's library): a cycle between the two static
    # libraries, said so that CMake repeats them on the link line (GNU ld resolves archives in order; lld does not
    # care).
    target_link_libraries(any360_host_rexglue_settings PRIVATE any360_host_rexglue)
endif()

# Guest DLL modules (include/any360/host/module_imports.h): every module of `executable` (each shared library in the
# title's directory that links the runtime, the targets generated/rexglue.cmake makes from the manifest's [[modules]])
# forwards its imports to the executable, which exports their table, and can bind the library functions it links on
# Any360's natives in its own sources (module_host.h), with the settings, counters and graphics of the executable. Call
# after the title's targets exist; a title with no DLL module needs nothing. Optional MODULES <targets...> names them
# instead.
set(ANY360_HOST_REXGLUE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE INTERNAL "")
function(any360_bind_module_targets executable)
    cmake_parse_arguments(ARG "" "" "MODULES" ${ARGN})
    set(_modules ${ARG_MODULES})
    if(NOT _modules)
        get_property(_targets DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY BUILDSYSTEM_TARGETS)
        foreach(_target IN LISTS _targets)
            get_target_property(_type ${_target} TYPE)
            get_target_property(_links ${_target} LINK_LIBRARIES)
            if(_type STREQUAL "SHARED_LIBRARY" AND _links AND "rex::runtime" IN_LIST _links)
                list(APPEND _modules ${_target})
            endif()
        endforeach()
    endif()
    if(NOT _modules)
        return()
    endif()
    set(_dir "${ANY360_HOST_REXGLUE_DIR}")
    target_sources(${executable} PRIVATE "${_dir}/src/module_exports.cpp" "${_dir}/src/module_natives.cpp")
    set_target_properties(${executable} PROPERTIES ENABLE_EXPORTS ON)
    foreach(_module IN LISTS _modules)
        target_sources(${_module} PRIVATE "${_dir}/src/module_forward.cpp" "${_dir}/src/module_host.cpp")
        target_include_directories(${_module} PRIVATE "${_dir}/include" "${_dir}/../../sys/include"
                                   $<TARGET_PROPERTY:any360_xdk,INTERFACE_INCLUDE_DIRECTORIES>)
        target_compile_definitions(${_module} PRIVATE ANY360_GUEST_MODULE)
        set_target_properties(${_module} PROPERTIES ANY360_GUEST_MODULE ON)
    endforeach()
    # The modules' precompiled header (the generated code's) stays off Any360's sources.
    set_source_files_properties("${_dir}/src/module_forward.cpp" "${_dir}/src/module_host.cpp"
                                TARGET_DIRECTORY ${_modules} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    message(STATUS "Any360: ${executable}'s modules forward their imports to it: ${_modules}")
endfunction()

# The binding inside a running reference runtime (tool mode), with a ring, interrupts and vertical blanks.
if(WIN32)
    enable_testing()
    add_executable(host_rexglue_tests tests/host_rexglue_tests.cpp src/module_natives.cpp)
    target_link_libraries(host_rexglue_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_rexglue_tests PRIVATE -Wall -Wextra)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_rexglue_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_rexglue_tests>")
    endforeach()
    add_test(NAME host_rexglue_tests COMMAND host_rexglue_tests)
    any360_gpu_tests(host_rexglue_tests)
    # The system binding: every override, a group off reaching the runtime, on reaching any360::sys, the dispatcher.
    add_executable(host_players_tests tests/host_players_tests.cpp)
    target_link_libraries(host_players_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_players_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_players_tests COMMAND host_players_tests)
    # One player: every pad and the keyboard on user 0, as the title reads it (players.h, SetOnePlayer); and the time and
    # host memory of a controller poll, several players against one (host_players_bench, not a test).
    foreach(_name host_one_player_tests host_players_bench)
        add_executable(${_name} tests/${_name}.cpp)
        target_link_libraries(${_name} PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
        target_compile_options(${_name} PRIVATE -Wall -Wextra)
    endforeach()
    add_test(NAME host_one_player_tests COMMAND host_one_player_tests)
    any360_cpu_tests(host_one_player_tests)
    add_executable(host_clock_tests tests/host_clock_tests.cpp)
    target_link_libraries(host_clock_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_clock_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_clock_tests COMMAND host_clock_tests)
    foreach(_name host_time_base_tests host_clock_bench)
      add_executable(${_name} tests/${_name}.cpp)
      target_link_libraries(${_name} PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                            "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
      target_compile_options(${_name} PRIVATE -Wall -Wextra)
    endforeach()
    foreach(_name host_clock_tests host_time_base_tests host_clock_bench)
      foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET ${_name} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:${_name}>")
      endforeach()
    endforeach()
    add_test(NAME host_time_base_tests COMMAND host_time_base_tests)
    any360_cpu_tests(host_time_base_tests)
    add_test(NAME host_time_base_tests_49875 COMMAND host_time_base_tests 49875000)
    any360_cpu_tests(host_time_base_tests_49875)
    add_test(NAME host_time_base_tests_processor COMMAND host_time_base_tests 50000000 processor)
    any360_cpu_tests(host_time_base_tests_processor)
    add_executable(host_prompts_tests tests/host_prompts_tests.cpp)
    target_link_libraries(host_prompts_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_prompts_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_prompts_tests COMMAND host_prompts_tests)
    add_executable(host_system_tests tests/host_system_tests.cpp)
    target_link_libraries(host_system_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_system_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_system_tests COMMAND host_system_tests)
    any360_cpu_tests(host_system_tests)
    # The overrides' direct path: each call reaches the side the routing would pick, with and without calls kept.
    add_executable(host_direct_calls_tests tests/host_direct_calls_tests.cpp)
    target_link_libraries(host_direct_calls_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_direct_calls_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_direct_calls_tests COMMAND host_direct_calls_tests)
    any360_cpu_tests(host_direct_calls_tests)
    add_test(NAME host_direct_calls_tests_kept COMMAND host_direct_calls_tests kept)
    any360_cpu_tests(host_direct_calls_tests_kept)
    # The compact indirect-call table (any360/sys/dispatch_table.h) as the runtime writes it, with overrides, near and
    # far: built when the reference runtime has it.
    file(STRINGS "${ANY360_REFERENCE_SDK}/include/rex/system/xmemory.h" _compact_table REGEX "define REX_COMPACT_FUNCTION_TABLE")
    if(_compact_table)
        add_executable(host_dispatch_table_tests tests/host_dispatch_table_tests.cpp)
        target_link_libraries(host_dispatch_table_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
        target_compile_options(host_dispatch_table_tests PRIVATE -Wall -Wextra)
        foreach(_dll rexruntimerd.dll TracyClientrd.dll)
            add_custom_command(TARGET host_dispatch_table_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                               "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_dispatch_table_tests>")
        endforeach()
        add_test(NAME host_dispatch_table_tests COMMAND host_dispatch_table_tests)
    endif()
    # The guest-to-host call path's cost: the ABI floor, adapters, the title's overrides, the runtime's exports.
    add_executable(host_abi_bench tests/host_abi_bench.cpp)
    target_link_libraries(host_abi_bench PRIVATE any360_host_rexglue any360_cpu_bind "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_abi_bench PRIVATE -Wall -Wextra)
    add_test(NAME host_abi_bench_pin COMMAND host_abi_bench --check-pin)
    any360_cpu_tests(host_abi_bench_pin)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_abi_bench POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_abi_bench>")
    endforeach()
    # The XeCrypt digests against the reference's exports and the host's library (bit-exact check, then the timings).
    add_executable(host_crypt_bench tests/host_crypt_bench.cpp)
    target_link_libraries(host_crypt_bench PRIVATE any360_host_rexglue bcrypt "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_crypt_bench PRIVATE -Wall -Wextra)
    add_test(NAME host_crypt_bench_check COMMAND host_crypt_bench --check)
    any360_cpu_tests(host_crypt_bench_check)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_crypt_bench POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_crypt_bench>")
    endforeach()
    # The hitch tracer's sampling on a thread spinning in a known function.
    add_executable(host_diagnostics_tests tests/host_diagnostics_tests.cpp)
    target_link_libraries(host_diagnostics_tests PRIVATE any360_host_diagnostics d3d11)
    target_compile_options(host_diagnostics_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_diagnostics_tests COMMAND host_diagnostics_tests)
    any360_gpu_tests(host_diagnostics_tests)
    # Stacks of threads stopped where the unwinder cannot read on, and names beside another dbghelp session.
    add_executable(host_thread_stacks_tests tests/host_thread_stacks_tests.cpp)
    target_link_libraries(host_thread_stacks_tests PRIVATE any360_host_diagnostics dbghelp)
    target_compile_options(host_thread_stacks_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_thread_stacks_tests COMMAND host_thread_stacks_tests)
    # The verify and bench modes' two sides (src/xdk_sides.h): each run of a replacement on the call's registers, the
    # standing side's bytes kept.
    add_executable(host_xdk_sides_tests tests/host_xdk_sides_tests.cpp)
    target_link_libraries(host_xdk_sides_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_xdk_sides_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_xdk_sides_tests COMMAND host_xdk_sides_tests)
    # Lionhead's Huffman image decoders through their binding (src/engine_natives.cpp): the native path against the
    # reference model, the calls left to the title's code (the caller reading r5, an unknown caller, a layout the
    # native declines), verify mode's comparison, the flush mode and the report's counts.
    add_executable(host_engine_lionhead_tests tests/host_engine_lionhead_tests.cpp)
    target_link_libraries(host_engine_lionhead_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_include_directories(host_engine_lionhead_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../engines/lionhead/tests")
    target_compile_options(host_engine_lionhead_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_engine_lionhead_tests COMMAND host_engine_lionhead_tests)
    # Lionhead's dither and noise-shaping block through its binding: every register and byte against the function's
    # own statements, a declined layout left to the title's code, verify mode's comparison (volatile registers
    # included) and the report's counts.
    add_executable(host_engine_lionhead_noise_tests tests/host_engine_lionhead_noise_tests.cpp)
    target_link_libraries(host_engine_lionhead_noise_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_include_directories(host_engine_lionhead_noise_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../engines/lionhead/tests")
    target_compile_options(host_engine_lionhead_noise_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_engine_lionhead_noise_tests COMMAND host_engine_lionhead_noise_tests)
    # A title's own functions replaced by its port (title_natives.h): the native path, its declines and its settings;
    # the verify, on natives wrong in every way it must find.
    add_executable(host_title_natives_tests tests/host_title_natives_tests.cpp)
    target_link_libraries(host_title_natives_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_title_natives_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_title_natives_tests COMMAND host_title_natives_tests)
    # The C runtime's handlers (floor, ceil, unsigned 64-bit to double, memcpy_s, memmove_s, _wcsicmp, the character
    # classes, strtol and _strtoi64 with their entries) through their registers: every byte of the frames they leave,
    # the registers returned, the calls handed to the title's own code, any360_xdk_unchecked off.
    add_executable(host_xdk_crt_tests tests/host_xdk_crt_tests.cpp)
    target_link_libraries(host_xdk_crt_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_xdk_crt_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_xdk_crt_tests COMMAND host_xdk_crt_tests)
    # XAudio's mix through its binding: the native path, its declines, verify and bench with the lock held around
    # both sides, the kernel imports as stand-ins.
    add_executable(host_xdk_xaudio_mix_tests tests/host_xdk_xaudio_mix_tests.cpp)
    target_link_libraries(host_xdk_xaudio_mix_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_xdk_xaudio_mix_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_xdk_xaudio_mix_tests COMMAND host_xdk_xaudio_mix_tests)
    add_executable(host_xdk_xaudio_i3dl2_tests tests/host_xdk_xaudio_i3dl2_tests.cpp)
    target_link_libraries(host_xdk_xaudio_i3dl2_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_include_directories(host_xdk_xaudio_i3dl2_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../xdk/tests")
    target_compile_options(host_xdk_xaudio_i3dl2_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_xdk_xaudio_i3dl2_tests COMMAND host_xdk_xaudio_i3dl2_tests)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_xdk_xaudio_i3dl2_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_xdk_xaudio_i3dl2_tests>")
    endforeach()
    # XAudio's XMA submit and I3DL2 process in verify mode: the XMA registers through the runtime's MMIO handler and a
    # stand-in decoder that moves a kicked context on, the process's lock through stand-in imports and its call of the
    # reverb's frame seen by the frame's binding. XMemDecompressStream's group through its bindings, the title's code a
    # stand-in on a stream of its own. zlib 1.2.3's inflate_fast in native and verify mode, the model as the title's own
    # code.
    foreach(_test host_xdk_xaudio_xma_verify_tests host_xdk_xaudio_process_verify_tests host_xdk_xmem_tests
                  host_xdk_zlib_123_verify_tests host_xdk_xapi_tests host_xdk_lua_tests
                  host_xdk_lzma_verify_tests host_xdk_leaf_tests)
        add_executable(${_test} tests/${_test}.cpp)
        target_link_libraries(${_test} PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                              "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
        target_compile_options(${_test} PRIVATE -Wall -Wextra)
        add_test(NAME ${_test} COMMAND ${_test})
        foreach(_dll rexruntimerd.dll TracyClientrd.dll)
            add_custom_command(TARGET ${_test} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                               "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:${_test}>")
        endforeach()
    endforeach()
    target_include_directories(host_xdk_zlib_123_verify_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../xdk/tests)
    target_include_directories(host_xdk_lzma_verify_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../xdk/tests)
    target_include_directories(host_xdk_lua_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../xdk/tests)
    target_include_directories(host_xdk_leaf_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../xdk/tests)
    # The smallest C runtime natives through the bound function a title calls against their own code, and the bench
    # mode's two sides, compiled as the titles compile their code; the test runs it short (the same results, checked).
    add_executable(host_xdk_bind_bench tests/host_xdk_bind_bench.cpp)
    target_link_libraries(host_xdk_bind_bench PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_xdk_bind_bench PRIVATE -Wall -Wextra -march=x86-64-v3 -ffp-contract=off)
    add_test(NAME host_xdk_bind_bench_check COMMAND host_xdk_bind_bench 20000)
    any360_cpu_tests(host_xdk_bind_bench_check)
    # Crackdown's bindings written by any360_bind_xdk_crt and compiled against the handlers, when its generated
    # code is on this machine (titles/crackdown/pipeline.json).
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/crackdown/pipeline.json" _crt_pipeline)
    string(JSON _crt_generated ERROR_VARIABLE _crt_no_generated GET "${_crt_pipeline}" generated)
    if(NOT _crt_no_generated AND EXISTS "${_crt_generated}")
      add_library(host_xdk_crt_bindings OBJECT)
      target_link_libraries(host_xdk_crt_bindings PRIVATE any360_host_rexglue)
      target_compile_options(host_xdk_crt_bindings PRIVATE -Wall -Wextra)
      any360_bind_xdk_crt(host_xdk_crt_bindings "${_crt_generated}")
    endif()
    # XAPI's fibers bound on any360::sys's guest fibers (any360/host/guest_fibers.h): both titles' shapes, the whole
    # register file, 1000 fibers, deletion, a fiber's self-delete, the benchmark against the floor.
    add_executable(host_guest_fibers_tests tests/host_guest_fibers_tests.cpp)
    target_link_libraries(host_guest_fibers_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_guest_fibers_tests PRIVATE -Wall -Wextra)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_guest_fibers_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_guest_fibers_tests>")
    endforeach()
    add_test(NAME host_guest_fibers_tests COMMAND host_guest_fibers_tests)
    any360_cpu_tests(host_guest_fibers_tests)
    # XAPI's CreateFiber and ConvertThreadToFiber natives against the titles' own functions through the ABI (their
    # recompiled code made into models by tools/xapi_fiber_models.py into the build folder, for the titles whose
    # generated code is on this machine), the handlers' modes; --bench times them. The titles' fiber bindings
    # (any360_bind_xapi_fibers) compiled against the handlers.
    set(_fiber_models_out "${CMAKE_CURRENT_BINARY_DIR}/xapi_fiber_models")
    set(_fiber_titles forza2 farcry3)
    set(_fiber_inputs)
    foreach(_t ${_fiber_titles})
      file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/${_t}/pipeline.json" _fiber_pipeline)
      string(JSON _fiber_generated ERROR_VARIABLE _fiber_no_generated GET "${_fiber_pipeline}" generated)
      if(NOT _fiber_no_generated AND EXISTS "${_fiber_generated}")
        file(GLOB _fiber_sources CONFIGURE_DEPENDS "${_fiber_generated}/*_recomp.*.cpp")
        list(APPEND _fiber_inputs "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/${_t}/pipeline.json" ${_fiber_sources})
        add_library(host_xapi_fibers_${_t} OBJECT)
        target_link_libraries(host_xapi_fibers_${_t} PRIVATE any360_host_rexglue)
        target_compile_options(host_xapi_fibers_${_t} PRIVATE -Wall -Wextra)
        any360_bind_xapi_fibers(host_xapi_fibers_${_t} "${_fiber_generated}")
      endif()
    endforeach()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_custom_command(OUTPUT "${_fiber_models_out}/xapi_fiber_models.h"
      COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/xapi_fiber_models.py" "${_fiber_models_out}"
              ${_fiber_titles}
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/xapi_fiber_models.py" "${ANY360_XAPI_FIBERS_TOOL}"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py" ${_fiber_inputs}
      COMMENT "The titles' CreateFiber and ConvertThreadToFiber models (tools/xapi_fiber_models.py)" VERBATIM)
    add_executable(host_xapi_fiber_create_tests tests/host_xapi_fiber_create_tests.cpp "${_fiber_models_out}/xapi_fiber_models.h")
    target_include_directories(host_xapi_fiber_create_tests PRIVATE "${_fiber_models_out}")
    target_link_libraries(host_xapi_fiber_create_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_xapi_fiber_create_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                           -Wno-unused-but-set-variable -Wno-unused-parameter)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_xapi_fiber_create_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_xapi_fiber_create_tests>")
    endforeach()
    add_test(NAME host_xapi_fiber_create_tests COMMAND host_xapi_fiber_create_tests)
    # XAPI's SwitchToFiber, DeleteFiber and ConvertFiberToThread bindings against the titles' own functions.
    set(_fiber_switch_out "${CMAKE_CURRENT_BINARY_DIR}/xapi_fiber_switch_models")
    add_custom_command(OUTPUT "${_fiber_switch_out}/xapi_fiber_switch_models.h"
      COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/xapi_fiber_models.py" --switch
              "${_fiber_switch_out}" ${_fiber_titles}
      COMMAND ${CMAKE_COMMAND} -E touch "${_fiber_switch_out}/xapi_fiber_switch_models.h"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/xapi_fiber_models.py" "${ANY360_XAPI_FIBERS_TOOL}"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py" ${_fiber_inputs}
      COMMENT "The titles' SwitchToFiber models (tools/xapi_fiber_models.py)" VERBATIM)
    add_executable(host_xapi_fiber_switch_tests tests/host_xapi_fiber_switch_tests.cpp
                   "${_fiber_switch_out}/xapi_fiber_switch_models.h")
    target_include_directories(host_xapi_fiber_switch_tests PRIVATE "${_fiber_switch_out}")
    target_link_libraries(host_xapi_fiber_switch_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_xapi_fiber_switch_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                           -Wno-unused-but-set-variable -Wno-unused-parameter)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_xapi_fiber_switch_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_xapi_fiber_switch_tests>")
    endforeach()
    add_test(NAME host_xapi_fiber_switch_tests COMMAND host_xapi_fiber_switch_tests)
    any360_cpu_tests(host_xapi_fiber_switch_tests)
    # The XMem decompression context's bindings against the titles' own functions, the allocator a recording stand-in: the
    # title, XMemCreateDecompressionContext, XMemDestroyDecompressionContext, then its allocator and its free (0x...).
set(HOST_XMEM_CONTEXT_BUILDS "gta4 829A4490 829A4440 0x8218BF20 0x8218C018")
    foreach(_build ${HOST_XMEM_CONTEXT_BUILDS})
      separate_arguments(_build)
      list(GET _build 0 _t)
      list(GET _build 1 _create)
      list(GET _build 2 _destroy)
      list(GET _build 3 _alloc)
      list(GET _build 4 _free)
      file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/${_t}/pipeline.json" _pipeline)
      string(JSON _generated ERROR_VARIABLE _no_generated GET "${_pipeline}" generated)
      if(_no_generated OR NOT EXISTS "${_generated}")
        message(STATUS "host_xmem_context_tests_${_t}: skipped, no generated code of ${_t} on this machine")
        continue()
      endif()
      file(GLOB _sources CONFIGURE_DEPENDS "${_generated}/*_recomp.*.cpp")
      set(_out "${CMAKE_CURRENT_BINARY_DIR}/xmem_context_models/${_t}")
      file(MAKE_DIRECTORY "${_out}")
      add_custom_command(OUTPUT "${_out}/xmem_context_model.h"
        COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py" --external ${_alloc}
                --external ${_free} "${_generated}" xmem_context "${_out}/xmem_context_model.h" ${_create} ${_destroy}
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py" ${_sources}
        COMMENT "${_t}'s XMem decompression context models (tools/ppc_model.py)" VERBATIM)
      add_executable(host_xmem_context_tests_${_t} tests/host_xmem_context_tests.cpp "${_out}/xmem_context_model.h")
      target_include_directories(host_xmem_context_tests_${_t} PRIVATE "${_out}")
      target_compile_definitions(host_xmem_context_tests_${_t} PRIVATE ANY360_XMEM_CREATE=sub_${_create}
                                 ANY360_XMEM_DESTROY=sub_${_destroy} ANY360_XMEM_ALLOC=${_alloc}u ANY360_XMEM_FREE=${_free}u)
      target_link_libraries(host_xmem_context_tests_${_t} PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                            "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
      target_compile_options(host_xmem_context_tests_${_t} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                             -Wno-unused-but-set-variable -Wno-unused-parameter)
      foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_xmem_context_tests_${_t} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_xmem_context_tests_${_t}>")
      endforeach()
      add_test(NAME host_xmem_context_tests_${_t} COMMAND host_xmem_context_tests_${_t})
    endforeach()
    # D3DDevice_CreateTexture's native against the titles' own functions through the ABI (every module's recompiled
    # CreateTexture made into a model by tools/d3d_texture_models.py into the build folder, for the titles whose
    # generated code is on this machine), the handler's modes; --bench times them. Each module's binding
    # (any360_bind_d3d_textures) compiled against the handler.
    set(_texture_models_out "${CMAKE_CURRENT_BINARY_DIR}/d3d_texture_models")
    file(GLOB _texture_titles LIST_DIRECTORIES true "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/*")
    set(_texture_inputs)
    foreach(_t_dir ${_texture_titles})
      get_filename_component(_t "${_t_dir}" NAME)
      set(_pipeline "${_t_dir}/pipeline.json")
      if(NOT EXISTS "${_pipeline}")
        set(_pipeline "${_t_dir}/progress.json")
      endif()
      if(NOT EXISTS "${_pipeline}")
        continue()
      endif()
      file(READ "${_pipeline}" _texture_pipeline)
      string(JSON _texture_kind ERROR_VARIABLE _texture_no_generated TYPE "${_texture_pipeline}" generated)
      if(_texture_no_generated)
        continue()
      endif()
      set(_texture_folders)
      if(_texture_kind STREQUAL "ARRAY")
        string(JSON _n LENGTH "${_texture_pipeline}" generated)
        math(EXPR _last "${_n} - 1")
        foreach(_i RANGE ${_last})
          string(JSON _g GET "${_texture_pipeline}" generated ${_i})
          list(APPEND _texture_folders "${_g}")
        endforeach()
      else()
        string(JSON _g GET "${_texture_pipeline}" generated)
        list(APPEND _texture_folders "${_g}")
      endif()
      foreach(_g ${_texture_folders})
        if(EXISTS "${_g}")
          file(GLOB _texture_sources CONFIGURE_DEPENDS "${_g}/*_recomp.*.cpp")
          list(APPEND _texture_inputs "${_pipeline}" ${_texture_sources})
          get_filename_component(_m "${_g}" NAME)
          add_library(host_d3d_textures_${_t}_${_m} OBJECT)
          target_link_libraries(host_d3d_textures_${_t}_${_m} PRIVATE any360_host_rexglue)
          target_compile_options(host_d3d_textures_${_t}_${_m} PRIVATE -Wall -Wextra)
          any360_bind_d3d_textures(host_d3d_textures_${_t}_${_m} "${_g}")
        endif()
      endforeach()
    endforeach()
    list(REMOVE_DUPLICATES _texture_inputs)
    add_custom_command(OUTPUT "${_texture_models_out}/d3d_texture_models.h"
      COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_texture_models.py" "${_texture_models_out}"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_texture_models.py" "${ANY360_D3D_TEXTURES_TOOL}"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py" ${_texture_inputs}
      COMMENT "The titles' CreateTexture models (tools/d3d_texture_models.py)" VERBATIM)
    add_executable(host_d3d_texture_tests tests/host_d3d_texture_tests.cpp "${_texture_models_out}/d3d_texture_models.h")
    target_include_directories(host_d3d_texture_tests PRIVATE "${_texture_models_out}")
    target_link_libraries(host_d3d_texture_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_d3d_texture_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                           -Wno-unused-but-set-variable -Wno-unused-parameter)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_d3d_texture_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_d3d_texture_tests>")
    endforeach()
    add_test(NAME host_d3d_texture_tests COMMAND host_d3d_texture_tests)
    # D3D_LinkShaders' native against each title module's own function (models made by tools/d3d_link_shaders_models.py
    # into the build folder, for the titles whose generated code is on this machine), a test a title; --bench times them.
    set(_link_models_out "${CMAKE_CURRENT_BINARY_DIR}/d3d_link_shaders_models")
    add_custom_command(OUTPUT "${_link_models_out}/d3d_link_shaders_models.h"
      COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_link_shaders_models.py" "${_link_models_out}"
      COMMAND ${CMAKE_COMMAND} -E touch "${_link_models_out}/d3d_link_shaders_models.h"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_link_shaders_models.py"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_link_shaders.py"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_texture_models.py"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_textures.py"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py" ${_texture_inputs}
      COMMENT "The titles' LinkShaders models (tools/d3d_link_shaders_models.py)" VERBATIM)
    add_executable(host_d3d_link_shaders_tests tests/host_d3d_link_shaders_tests.cpp "${_link_models_out}/d3d_link_shaders_models.h")
    target_include_directories(host_d3d_link_shaders_tests PRIVATE "${_link_models_out}")
    target_link_libraries(host_d3d_link_shaders_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_d3d_link_shaders_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                           -Wno-unused-but-set-variable -Wno-unused-parameter)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_d3d_link_shaders_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_d3d_link_shaders_tests>")
    endforeach()
    foreach(_t burnoutparadise codbo crackdown fable2 farcry3 forza2 gta4 mirrorsedge nfsmw simpsons sonic06 splitsecond
            svr2009 tdu)
      add_test(NAME host_d3d_link_shaders_${_t}_tests COMMAND host_d3d_link_shaders_tests ${_t})
      any360_cpu_tests(host_d3d_link_shaders_${_t}_tests)
      any360_parallel_tests(host_d3d_link_shaders_${_t}_tests)
      set_tests_properties(host_d3d_link_shaders_${_t}_tests PROPERTIES SKIP_RETURN_CODE 77)
    endforeach()
    add_test(NAME host_d3d_link_shaders_bench COMMAND host_d3d_link_shaders_tests --bench 5120)
    any360_cpu_tests(host_d3d_link_shaders_bench)
    set_tests_properties(host_d3d_link_shaders_bench PROPERTIES SKIP_RETURN_CODE 77)
    # DrawIndexedVertices, DrawVertices and SetPredication against each title module's own functions on its own layout
    # (models made by tools/d3d_draw_models.py into the build folder), a test a title; --bench times them.
    if(WIN32)
    set(_draw_models_out "${CMAKE_CURRENT_BINARY_DIR}/d3d_draw_models")
    file(GLOB _draw_layouts CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/*/d3d_layout.json")
    add_custom_command(OUTPUT "${_draw_models_out}/d3d_draw_models.h"
      COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_draw_models.py" "${_draw_models_out}"
      COMMAND ${CMAKE_COMMAND} -E touch "${_draw_models_out}/d3d_draw_models.h"
      DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_draw_models.py"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_draw_helpers.py"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_draw_fields.py"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_layout_map.py"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_texture_models.py"
              "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py" ${_draw_layouts} ${_texture_inputs}
      COMMENT "The titles' draw models (tools/d3d_draw_models.py)" VERBATIM)
    add_executable(host_d3d_own_draw_tests tests/host_d3d_own_draw_tests.cpp "${_draw_models_out}/d3d_draw_models.h")
    target_include_directories(host_d3d_own_draw_tests PRIVATE "${_draw_models_out}"
                               "${CMAKE_CURRENT_SOURCE_DIR}/../../xdk/tests")
    target_link_libraries(host_d3d_own_draw_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_d3d_own_draw_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                           -Wno-unused-but-set-variable -Wno-unused-parameter)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_d3d_own_draw_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_d3d_own_draw_tests>")
    endforeach()
    foreach(_t burnoutparadise codbo crackdown fable2 farcry3 forza2 gta4 mirrorsedge simpsons sonic06 splitsecond svr2009)
      add_test(NAME host_d3d_own_draw_${_t}_tests COMMAND host_d3d_own_draw_tests ${_t})
      any360_cpu_tests(host_d3d_own_draw_${_t}_tests)
      any360_parallel_tests(host_d3d_own_draw_${_t}_tests)
      set_tests_properties(host_d3d_own_draw_${_t}_tests PROPERTIES SKIP_RETURN_CODE 77)
    endforeach()
    # The bench reaches its end in every title: its times are not looked at.
    add_test(NAME host_d3d_own_draw_bench_runs COMMAND host_d3d_own_draw_tests --bench 2560)
    any360_cpu_tests(host_d3d_own_draw_bench_runs)
    any360_parallel_tests(host_d3d_own_draw_bench_runs)
    set_tests_properties(host_d3d_own_draw_bench_runs PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
    endif()
    add_executable(host_d3d_ring_tests tests/host_d3d_ring_tests.cpp)
    target_link_libraries(host_d3d_ring_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_d3d_ring_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_d3d_ring_tests COMMAND host_d3d_ring_tests)
    any360_cpu_tests(host_d3d_ring_tests)
    any360_parallel_tests(host_d3d_ring_tests)
    add_executable(host_d3d_ring_bench tests/host_d3d_ring_bench.cpp)
    target_link_libraries(host_d3d_ring_bench PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_d3d_ring_bench PRIVATE -Wall -Wextra)
    add_test(NAME host_d3d_ring_bench COMMAND host_d3d_ring_bench 65536)
    any360_cpu_tests(host_d3d_ring_bench)
    # host_d3d_limit_bench <image.bin> [check | <row>] [runs]: the D3D state natives through their binding against
    # Crackdown's recompiled functions (models made by tools/d3d_reference_models.py into the build folder) and the
    # bare call floor; its check (every byte and r3 on 256 calls a row) runs in the suite when the title's image and
    # generated code are on this machine. host_d3d_limit_bench_<title>: the same rows on another title's functions of
    # the same names (titles/<title>/d3d_names.json) or of d3d_title_rows.json (what its port binds) and its layout.
    find_package(Python3 QUIET COMPONENTS Interpreter)
    # host_d3d_flush_shaders_tests <title> check | control | bench: FlushShaders against each title's own shader flush on
    # its image and layout (models made by tools/d3d_flush_shaders_models.py into the build folder), where they are here.
    if(WIN32 AND Python3_Interpreter_FOUND)
      set(_flush_models_out "${CMAKE_CURRENT_BINARY_DIR}/d3d_flush_shaders_models")
      file(GLOB _flush_layouts CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/*/d3d_layout.json")
      add_custom_command(OUTPUT "${_flush_models_out}/d3d_flush_shaders_models.h"
        COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_flush_shaders_models.py" "${_flush_models_out}"
        COMMAND ${CMAKE_COMMAND} -E touch "${_flush_models_out}/d3d_flush_shaders_models.h"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_flush_shaders_models.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_flush_shaders.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/own_code_checks.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_link_shaders.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_draw_helpers.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_layout_map.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_texture_models.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py" ${_flush_layouts} ${_texture_inputs}
        COMMENT "The titles' shader flush models (tools/d3d_flush_shaders_models.py)" VERBATIM)
      add_executable(host_d3d_flush_shaders_tests tests/host_d3d_flush_shaders_tests.cpp
                     "${_flush_models_out}/d3d_flush_shaders_models.h")
      target_include_directories(host_d3d_flush_shaders_tests PRIVATE "${_flush_models_out}"
                                 "${CMAKE_CURRENT_SOURCE_DIR}/../../xdk/tests")
      target_link_libraries(host_d3d_flush_shaders_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                            "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
      target_compile_options(host_d3d_flush_shaders_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                             -Wno-unused-but-set-variable -Wno-unused-parameter)
      foreach(_dll rexruntimerd.dll TracyClientrd.dll)
        add_custom_command(TARGET host_d3d_flush_shaders_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                           "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_d3d_flush_shaders_tests>")
      endforeach()
      foreach(_t burnoutparadise burnoutparadise_default crackdown forza2 gta4 simpsons)
        string(REPLACE "_" "/" _module ${_t})
        foreach(_mode check control)
          add_test(NAME host_d3d_flush_shaders_${_t}_${_mode} COMMAND host_d3d_flush_shaders_tests ${_module} ${_mode})
          any360_cpu_tests(host_d3d_flush_shaders_${_t}_${_mode})
          any360_parallel_tests(host_d3d_flush_shaders_${_t}_${_mode})
          set_tests_properties(host_d3d_flush_shaders_${_t}_${_mode} PROPERTIES SKIP_RETURN_CODE 77)
        endforeach()
        add_test(NAME host_d3d_flush_shaders_${_t}_bench_runs COMMAND host_d3d_flush_shaders_tests ${_module} bench 2560 1)
        any360_cpu_tests(host_d3d_flush_shaders_${_t}_bench_runs)
        any360_parallel_tests(host_d3d_flush_shaders_${_t}_bench_runs)
        set_tests_properties(host_d3d_flush_shaders_${_t}_bench_runs PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
      endforeach()
    endif()
    foreach(_d3d_ref_title crackdown fable2 sonic06 tdu simpsons gta4 forza2 burnoutparadise mirrorsedge codbo svr2009
                           splitsecond farcry3 nfsmw)
      set(_d3d_ref_config "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/${_d3d_ref_title}/pipeline.json")
      if(NOT EXISTS "${_d3d_ref_config}")
        set(_d3d_ref_config "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/${_d3d_ref_title}/progress.json")
      endif()
      file(READ "${_d3d_ref_config}" _d3d_ref_pipeline)
      string(JSON _d3d_ref_generated ERROR_VARIABLE _d3d_ref_no_generated GET "${_d3d_ref_pipeline}" generated)
      string(JSON _d3d_ref_image ERROR_VARIABLE _d3d_ref_no_image GET "${_d3d_ref_pipeline}" image)
      string(JSON _d3d_ref_kind ERROR_VARIABLE _d3d_ref_no_kind TYPE "${_d3d_ref_pipeline}" generated)
      if(NOT _d3d_ref_no_kind AND _d3d_ref_kind STREQUAL "ARRAY")
        string(JSON _d3d_ref_generated GET "${_d3d_ref_pipeline}" generated 0)
      endif()
      if(_d3d_ref_no_image AND EXISTS "${_d3d_ref_generated}/../../out/image/default_image.bin")
        set(_d3d_ref_image "${_d3d_ref_generated}/../../out/image/default_image.bin")
        set(_d3d_ref_no_image FALSE)
      endif()
      if(NOT WIN32 OR NOT Python3_Interpreter_FOUND OR _d3d_ref_no_generated OR NOT EXISTS "${_d3d_ref_generated}")
        continue()
      endif()
      if(_d3d_ref_title STREQUAL "crackdown")
        set(_d3d_ref_target host_d3d_limit_bench)
      else()
        set(_d3d_ref_target host_d3d_limit_bench_${_d3d_ref_title})
      endif()
      set(_d3d_ref_out ${CMAKE_CURRENT_BINARY_DIR}/d3d_reference_${_d3d_ref_title})
      set(_d3d_ref_rows ${CMAKE_CURRENT_SOURCE_DIR}/tests/d3d_limit_rows.inc)
      set(_d3d_ref_titles ${CMAKE_CURRENT_SOURCE_DIR}/../../../titles)
      set(_d3d_ref_layout "")
      if(EXISTS ${_d3d_ref_titles}/${_d3d_ref_title}/d3d_layout.json)
        set(_d3d_ref_layout ${_d3d_ref_titles}/${_d3d_ref_title}/d3d_layout.json)
      endif()
      add_custom_command(
        OUTPUT ${_d3d_ref_out}/d3d_reference_models.h ${_d3d_ref_out}/d3d_call_models.h ${_d3d_ref_out}/d3d_packets_model.h
               ${_d3d_ref_out}/d3d_role_models.h ${_d3d_ref_out}/d3d_role_rows.inc
        COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_reference_models.py ${_d3d_ref_title}
                ${_d3d_ref_rows} ${_d3d_ref_out}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_reference_models.py
                ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py
                ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_draw_up.py
                ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_level_bytes.py
                ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_textures.py
                ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_texture_models.py
                ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/xaudio_bindings.py
                ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_layout_header.py
                ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_dirty.py ${_d3d_ref_rows}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/d3d_title_rows.json
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/d3d_call_rows.inc
                ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_layout_map.py
                ${_d3d_ref_titles}/crackdown/d3d_names.json ${_d3d_ref_titles}/${_d3d_ref_title}/d3d_names.json
                ${_d3d_ref_layout}
        VERBATIM)
      add_executable(${_d3d_ref_target} tests/host_d3d_limit_bench.cpp ${_d3d_ref_out}/d3d_reference_models.h)
      target_include_directories(${_d3d_ref_target} PRIVATE ${_d3d_ref_out})
      target_link_libraries(${_d3d_ref_target} PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                            "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
      target_compile_options(${_d3d_ref_target} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                             -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-value -falign-functions=64)
      if(NOT _d3d_ref_no_image AND EXISTS "${_d3d_ref_image}")
        add_test(NAME ${_d3d_ref_target}_check COMMAND ${_d3d_ref_target} ${_d3d_ref_image} check)
        any360_cpu_tests(${_d3d_ref_target}_check)
        any360_parallel_tests(${_d3d_ref_target}_check)
        # The rows with roles, given a wrong field of the layout: each must be seen (titles that run at least one).
        if(_d3d_ref_title MATCHES "^(crackdown|tdu|simpsons|sonic06|forza2|gta4|burnoutparadise)$")
          add_test(NAME ${_d3d_ref_target}_control COMMAND ${_d3d_ref_target} ${_d3d_ref_image} control)
          any360_cpu_tests(${_d3d_ref_target}_control)
          any360_parallel_tests(${_d3d_ref_target}_control)
        endif()
        if(_d3d_ref_title STREQUAL "crackdown")
          add_test(NAME ${_d3d_ref_target}_check_high COMMAND ${_d3d_ref_target} ${_d3d_ref_image} check 1 A0010000)
          any360_cpu_tests(${_d3d_ref_target}_check_high)
          any360_parallel_tests(${_d3d_ref_target}_check_high)
        endif()
      endif()
    endforeach()
    add_executable(host_d3d_layout_tests tests/host_d3d_layout_tests.cpp)
    target_link_libraries(host_d3d_layout_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_definitions(host_d3d_layout_tests PRIVATE
                               ANY360_D3D_DRAW_H="${CMAKE_CURRENT_SOURCE_DIR}/include/any360/host/d3d_draw.h"
                               ANY360_D3D_CASES_H="${CMAKE_CURRENT_SOURCE_DIR}/include/any360/host/d3d_cases.h")
    target_compile_options(host_d3d_layout_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_d3d_layout_tests COMMAND host_d3d_layout_tests rest)
    set_tests_properties(host_d3d_layout_tests PROPERTIES COST 290)
    any360_cpu_tests(host_d3d_layout_tests)
    any360_parallel_tests(host_d3d_layout_tests)
    foreach(_reader RANGE 4)
      add_test(NAME host_d3d_layout_tests_unread_${_reader} COMMAND host_d3d_layout_tests unread ${_reader})
      any360_cpu_tests(host_d3d_layout_tests_unread_${_reader})
      any360_parallel_tests(host_d3d_layout_tests_unread_${_reader})
    endforeach()
    # The self-test's own rules: cases refused on a layout that lacks a field they use, differences run again, the
    # physical memory, the draws' inputs against the title's helpers, the character cases.
    add_executable(host_d3d_selftest_tests tests/host_d3d_selftest_tests.cpp)
    target_link_libraries(host_d3d_selftest_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                          "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    target_compile_options(host_d3d_selftest_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_d3d_selftest_tests COMMAND host_d3d_selftest_tests)
    any360_cpu_tests(host_d3d_selftest_tests)
    any360_parallel_tests(host_d3d_selftest_tests)
    # The self-test's DrawVerticesUP on Test Drive Unlimited's own code, whose runtime takes room through a pair of the
    # device: no call reaches the runtime's GPU wait, and one that does is stopped.
    set(_waits_tools ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools)
    set(_waits_title ${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/tdu)
    file(READ ${_waits_title}/pipeline.json _waits_pipeline)
    string(JSON _waits_generated ERROR_VARIABLE _waits_none GET "${_waits_pipeline}" generated)
    if(Python3_Interpreter_FOUND AND NOT _waits_none AND EXISTS "${_waits_generated}")
      set(_waits_out ${CMAKE_CURRENT_BINARY_DIR}/d3d_selftest_waits)
      file(MAKE_DIRECTORY ${_waits_out})
      add_custom_command(
        OUTPUT ${_waits_out}/tdu_draw_up_model.h
        COMMAND Python3::Interpreter -I ${_waits_tools}/ppc_model.py --external 826737B8 --external 82673520
                --external 82673550 --external 82680758 --external 82645BF0 --external 8268EA38 ${_waits_generated}
                tdu_draw_up ${_waits_out}/tdu_draw_up_model.h 82676C48 8267F7E0 82681958
        DEPENDS ${_waits_tools}/ppc_model.py VERBATIM)
      add_custom_command(
        OUTPUT ${_waits_out}/tdu_d3d_layout.h
        COMMAND Python3::Interpreter -I ${_waits_tools}/d3d_layout_header.py tdu --generated ${_waits_generated}
                --out ${_waits_out}/tdu_d3d_layout.h
        DEPENDS ${_waits_tools}/d3d_layout_header.py ${_waits_tools}/d3d_allocator.py ${_waits_tools}/d3d_draw_up.py
                ${_waits_tools}/d3d_layout_map.py ${_waits_title}/d3d_layout.json VERBATIM)
      add_executable(host_d3d_selftest_waits_tests tests/host_d3d_selftest_waits_tests.cpp
                     ${_waits_out}/tdu_draw_up_model.h ${_waits_out}/tdu_d3d_layout.h)
      target_include_directories(host_d3d_selftest_waits_tests PRIVATE ${_waits_out})
      target_link_libraries(host_d3d_selftest_waits_tests PRIVATE any360_host_rexglue
                            "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib" "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib"
                            "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
      target_compile_options(host_d3d_selftest_waits_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                             -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-value)
      add_test(NAME host_d3d_selftest_waits_tests COMMAND host_d3d_selftest_waits_tests)
      any360_cpu_tests(host_d3d_selftest_waits_tests)
    else()
      message(STATUS "host_d3d_selftest_waits_tests: skipped, no Python or no generated code of Test Drive Unlimited")
    endif()
    # Guest DLL modules' imports (module_imports.h): a stand-in module library with the forwarders, and a stand-in
    # title exporting the table; every name lands on the executable's, and what a forwarded call costs.
    add_library(host_module_imports_module SHARED tests/host_module_imports_module.cpp src/module_forward.cpp)
    target_include_directories(host_module_imports_module PRIVATE include ../../sys/include)
    target_include_directories(host_module_imports_module SYSTEM PRIVATE
                               $<TARGET_PROPERTY:any360_sys_ppc,INTERFACE_INCLUDE_DIRECTORIES>)
    target_link_libraries(host_module_imports_module PRIVATE "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib")
    target_compile_options(host_module_imports_module PRIVATE -Wall -Wextra)
    target_compile_definitions(host_module_imports_module PRIVATE $<TARGET_PROPERTY:any360_sys_ppc,INTERFACE_COMPILE_DEFINITIONS>)
    add_executable(host_module_imports_tests tests/host_module_imports_tests.cpp src/module_exports.cpp)
    target_include_directories(host_module_imports_tests PRIVATE include ../../sys/include)
    target_include_directories(host_module_imports_tests SYSTEM PRIVATE
                               $<TARGET_PROPERTY:any360_sys_ppc,INTERFACE_INCLUDE_DIRECTORIES>)
    set_target_properties(host_module_imports_tests PROPERTIES ENABLE_EXPORTS ON)
    target_compile_options(host_module_imports_tests PRIVATE -Wall -Wextra)
    target_compile_definitions(host_module_imports_tests PRIVATE $<TARGET_PROPERTY:any360_sys_ppc,INTERFACE_COMPILE_DEFINITIONS>)
    add_dependencies(host_module_imports_tests host_module_imports_module)
    add_test(NAME host_module_imports_tests COMMAND host_module_imports_tests
             WORKING_DIRECTORY $<TARGET_FILE_DIR:host_module_imports_tests>)
    # Guest DLL modules' natives (module_host.h): a stand-in title and its module, taken by any360_bind_module_targets
    # as a title's are, with a binding of each kind; the same title without its table; a native that does not exist.
    set(_natives_libs "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib" "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib"
        "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
    add_library(host_module_natives_module SHARED tests/host_module_natives_module.cpp
                tests/host_module_natives_bench.cpp)
    target_include_directories(host_module_natives_module SYSTEM PRIVATE
                               $<TARGET_PROPERTY:any360_sys_ppc,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(host_module_natives_module PRIVATE $<TARGET_PROPERTY:any360_sys_ppc,INTERFACE_COMPILE_DEFINITIONS>)
    target_compile_options(host_module_natives_module PRIVATE -Wall -Wextra)
    target_link_libraries(host_module_natives_module PRIVATE ${_natives_libs})
    add_executable(host_module_natives_tests tests/host_module_natives_tests.cpp tests/host_module_natives_bench.cpp)
    target_compile_options(host_module_natives_tests PRIVATE -Wall -Wextra)
    target_link_libraries(host_module_natives_tests PRIVATE any360_host_rexglue ${_natives_libs})
    any360_bind_module_targets(host_module_natives_tests MODULES host_module_natives_module)
    add_dependencies(host_module_natives_tests host_module_natives_module)
    foreach(_dll rexruntimerd.dll TracyClientrd.dll)
      add_custom_command(TARGET host_module_natives_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                         "${ANY360_REFERENCE_SDK}/bin/${_dll}" "$<TARGET_FILE_DIR:host_module_natives_tests>")
    endforeach()
    target_compile_definitions(host_module_natives_tests PRIVATE ANY360_TEST_MODULE="host_module_natives_module")
    foreach(_mode native resolved original verify old_layout old_layout_module clock)
      add_test(NAME host_module_natives_${_mode} COMMAND host_module_natives_tests ${_mode}
               WORKING_DIRECTORY $<TARGET_FILE_DIR:host_module_natives_tests>)
      any360_cpu_tests(host_module_natives_${_mode})
    endforeach()
    add_test(NAME host_module_natives_clock_49875 COMMAND host_module_natives_tests clock 10 49875000
             WORKING_DIRECTORY $<TARGET_FILE_DIR:host_module_natives_tests>)
    any360_cpu_tests(host_module_natives_clock_49875)
    add_test(NAME host_module_natives_clock_processor COMMAND host_module_natives_tests clock 10 50000000 processor
             WORKING_DIRECTORY $<TARGET_FILE_DIR:host_module_natives_tests>)
    any360_cpu_tests(host_module_natives_clock_processor)
    add_test(NAME host_module_natives_bench_check COMMAND host_module_natives_tests bench 20000
             WORKING_DIRECTORY $<TARGET_FILE_DIR:host_module_natives_tests>)
    any360_cpu_tests(host_module_natives_bench_check)
    add_executable(host_module_natives_no_table tests/host_module_natives_tests.cpp tests/host_module_natives_bench.cpp)
    target_compile_definitions(host_module_natives_no_table PRIVATE ANY360_TEST_NO_TABLE
                               ANY360_TEST_MODULE="host_module_natives_module")
    target_compile_options(host_module_natives_no_table PRIVATE -Wall -Wextra -Wno-unused-function -Wno-unneeded-internal-declaration)
    target_link_libraries(host_module_natives_no_table PRIVATE any360_host_rexglue ${_natives_libs})
    add_dependencies(host_module_natives_no_table host_module_natives_module)
    add_test(NAME host_module_natives_no_table COMMAND host_module_natives_no_table
             WORKING_DIRECTORY $<TARGET_FILE_DIR:host_module_natives_no_table>)
    set_tests_properties(host_module_natives_no_table PROPERTIES
                         PASS_REGULAR_EXPRESSION "the executable exports no any360_module_host")
    add_test(NAME host_module_natives_unknown_name
             COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only -DANY360_GUEST_MODULE
                     "-I$<JOIN:$<TARGET_PROPERTY:host_module_natives_module,INCLUDE_DIRECTORIES>,;-I>"
                     "-D$<JOIN:$<TARGET_PROPERTY:any360_sys_ppc,INTERFACE_COMPILE_DEFINITIONS>,;-D>"
                     "${CMAKE_CURRENT_SOURCE_DIR}/tests/host_module_natives_unknown.cpp"
             COMMAND_EXPAND_LISTS)
    any360_parallel_tests(host_module_natives_unknown_name)
    set_tests_properties(host_module_natives_unknown_name PROPERTIES
                         PASS_REGULAR_EXPRESSION "no member named 'NoSuchNative' in namespace 'any360::host::rexglue::xdk'")
    # A title's d3d_layout.h given to SetD3dLayout: an old one builds, and the compiler names the command that makes it
    # again; one tools/d3d_layout_header.py writes now builds without a warning.
    set(_layout_header "${CMAKE_CURRENT_BINARY_DIR}/d3d_layout_new.h")
    set(_layout_compile ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
        "-I$<JOIN:$<TARGET_PROPERTY:host_module_natives_module,INCLUDE_DIRECTORIES>,$<SEMICOLON>-I>"
        "-D$<JOIN:$<TARGET_PROPERTY:any360_sys_ppc,INTERFACE_COMPILE_DEFINITIONS>,$<SEMICOLON>-D>")
    set(_layout_old "-DANY360_TEST_LAYOUT_HEADER=\"d3d_layout_old.h\"" -DANY360_TEST_LAYOUT=title_d3d::kLayout)
    set(_layout_source "${CMAKE_CURRENT_SOURCE_DIR}/tests/host_d3d_layout_header.cpp")
    add_test(NAME host_d3d_layout_header_old_builds COMMAND ${_layout_compile} ${_layout_old} "${_layout_source}"
             COMMAND_EXPAND_LISTS)
    any360_parallel_tests(host_d3d_layout_header_old_builds)
    add_test(NAME host_d3d_layout_header_old_warns COMMAND ${_layout_compile} ${_layout_old} "${_layout_source}"
             COMMAND_EXPAND_LISTS)
    any360_parallel_tests(host_d3d_layout_header_old_warns)
    set_tests_properties(host_d3d_layout_header_old_warns PROPERTIES
                         PASS_REGULAR_EXPRESSION "warning: [^\n]*tools/d3d_layout_header.py <title> --out")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME host_d3d_layout_header_write
             COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_layout_header.py" gta4
                     --out "${_layout_header}")
    any360_parallel_tests(host_d3d_layout_header_write)
    set_tests_properties(host_d3d_layout_header_write PROPERTIES FIXTURES_SETUP d3d_layout_header)
    add_test(NAME host_d3d_layout_header_new_silent
             COMMAND ${_layout_compile} -Werror=deprecated-declarations
                     "-DANY360_TEST_LAYOUT_HEADER=\"${_layout_header}\"" -DANY360_TEST_LAYOUT=gta4_d3d::kLayout
                     "${_layout_source}"
             COMMAND_EXPAND_LISTS)
    any360_parallel_tests(host_d3d_layout_header_new_silent)
    set_tests_properties(host_d3d_layout_header_new_silent PROPERTIES FIXTURES_REQUIRED d3d_layout_header)
    # The command that makes each title's header by hand, and the header compiled alone.
    file(GLOB _layouts CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/*/d3d_layout.json")
    foreach(_layout ${_layouts})
      get_filename_component(_t "${_layout}" DIRECTORY)
      get_filename_component(_t "${_t}" NAME)
      set(_layout_header "${CMAKE_CURRENT_BINARY_DIR}/d3d_layout_${_t}.h")
      add_test(NAME host_d3d_layout_header_${_t}_write
               COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/d3d_layout_header.py" ${_t}
                       --out "${_layout_header}")
      any360_parallel_tests(host_d3d_layout_header_${_t}_write)
      add_test(NAME host_d3d_layout_header_${_t}_compiles
               COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only -x c++ -Wall -Wextra -Werror
                       -Wno-pragma-once-outside-header "-I${CMAKE_CURRENT_SOURCE_DIR}/../../xdk/include" "${_layout_header}")
      any360_parallel_tests(host_d3d_layout_header_${_t}_compiles)
      set_tests_properties(host_d3d_layout_header_${_t}_write PROPERTIES FIXTURES_SETUP d3d_layout_header_${_t})
      set_tests_properties(host_d3d_layout_header_${_t}_compiles PROPERTIES FIXTURES_REQUIRED d3d_layout_header_${_t})
    endforeach()
    # The titles' guest DLL modules: every binding the MODULE form of the functions above writes for them, compiled as
    # in the module, for those whose generated code is on this machine.
    foreach(_t burnoutparadise splitsecond)
      file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/${_t}/progress.json" _module_progress)
      string(JSON _n LENGTH "${_module_progress}" generated)
      math(EXPR _last "${_n} - 1")
      foreach(_i RANGE 1 ${_last})
        string(JSON _g GET "${_module_progress}" generated ${_i})
        if(EXISTS "${_g}")
          get_filename_component(_m "${_g}" NAME)
          set(_lib host_module_bindings_${_t}_${_m})
          add_library(${_lib} OBJECT)
          set_target_properties(${_lib} PROPERTIES ANY360_GUEST_MODULE ON)
          target_include_directories(${_lib} SYSTEM PRIVATE
                                     $<TARGET_PROPERTY:host_module_natives_module,INCLUDE_DIRECTORIES>)
          target_compile_definitions(${_lib} PRIVATE $<TARGET_PROPERTY:host_module_natives_module,COMPILE_DEFINITIONS>)
          target_compile_options(${_lib} PRIVATE -Wall -Wextra)
          any360_bind_xdk_crt(${_lib} "${_g}" MODULE)
          any360_bind_d3d_textures(${_lib} "${_g}" MODULE)
          any360_bind_xapi_fibers(${_lib} "${_g}" MODULE)
          any360_bind_d3d_gpu_wait(${_lib} "${_g}" MODULE)
          file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/${_t}/d3d_layout.json" _module_layout)
          string(JSON _folder ERROR_VARIABLE _no_folder GET "${_module_layout}" folder)
          if(_folder STREQUAL _m)
            any360_d3d_layout(${_lib} ${_t} "${_g}")
            target_sources(${_lib} PRIVATE tests/host_d3d_layout_header.cpp)
            target_compile_definitions(${_lib} PRIVATE "ANY360_TEST_LAYOUT_HEADER=\"d3d_layout.h\""
                                       ANY360_TEST_LAYOUT=${_t}_d3d::kLayout)
          endif()
        endif()
      endforeach()
    endforeach()
    # Any360's keys (hotkeys.h): one each, none of the runtime's, the numbered files they write.
    add_executable(host_hotkeys_tests tests/host_hotkeys_tests.cpp)
    target_include_directories(host_hotkeys_tests PRIVATE include)
    target_compile_options(host_hotkeys_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_hotkeys_tests COMMAND host_hotkeys_tests)
    # The title's window when the runtime opens it with GTK on X11 (title_window.h): the choice among its windows.
    add_executable(host_title_window_tests tests/host_title_window_tests.cpp src/title_window.cpp)
    target_include_directories(host_title_window_tests PRIVATE include ../../gfx/third_party/vulkan-headers/include)
    target_compile_options(host_title_window_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_title_window_tests COMMAND host_title_window_tests)
    # The mouse pointer held while a pad is in use (pointer_lock.h): when, and how often the UI thread is asked.
    add_executable(host_pointer_lock_tests tests/host_pointer_lock_tests.cpp)
    target_include_directories(host_pointer_lock_tests PRIVATE include)
    target_link_libraries(host_pointer_lock_tests PRIVATE any360_sys)
    target_compile_options(host_pointer_lock_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_pointer_lock_tests COMMAND host_pointer_lock_tests)
    # The keyboard player's layout as the runtime's keyboard driver settings (keyboard_binds.h).
    add_executable(host_keyboard_tests tests/host_keyboard_tests.cpp)
    target_include_directories(host_keyboard_tests PRIVATE include)
    target_link_libraries(host_keyboard_tests PRIVATE any360_sys)
    target_compile_options(host_keyboard_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_keyboard_tests COMMAND host_keyboard_tests)
endif()

# The guest fibers' binding off Windows (POSIX ucontext), against the runtime's shared library.
if(NOT WIN32 AND ANY360_REFERENCE_SDK AND EXISTS "${ANY360_REFERENCE_SDK}/lib/librexruntime.so")
    enable_testing()
    add_executable(host_guest_fibers_tests tests/host_guest_fibers_tests.cpp)
    target_link_libraries(host_guest_fibers_tests PRIVATE any360_host_rexglue "${ANY360_REFERENCE_SDK}/lib/librexruntime.so"
                          "${ANY360_REFERENCE_SDK}/lib/libspdlog.a" "${ANY360_REFERENCE_SDK}/lib/libfmt.a")
    set_target_properties(host_guest_fibers_tests PROPERTIES BUILD_RPATH "${ANY360_REFERENCE_SDK}/lib")
    target_compile_options(host_guest_fibers_tests PRIVATE -Wall -Wextra)
    add_test(NAME host_guest_fibers_tests COMMAND host_guest_fibers_tests)
    any360_cpu_tests(host_guest_fibers_tests)
endif()
