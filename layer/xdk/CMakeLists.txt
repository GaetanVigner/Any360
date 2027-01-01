# any360::xdk: native replacements of the functions titles link statically from the XDK's libraries (the C runtime
# first). Header-only portable C++ (include/any360/xdk), so a title's binding inlines them; unit tests and a
# benchmark for every function (docs/NATIVE_FUNCTIONS.md). Built with layer/sys.
add_library(any360_xdk INTERFACE)
target_include_directories(any360_xdk INTERFACE include)
target_link_libraries(any360_xdk INTERFACE any360_alloc_meter)  # allocations per call in the benches

enable_testing()
add_executable(xdk_crt_tests tests/xdk_crt_tests.cpp)
target_link_libraries(xdk_crt_tests PRIVATE any360_xdk)
target_compile_options(xdk_crt_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_crt_tests COMMAND xdk_crt_tests)
any360_parallel_tests(xdk_crt_tests)
add_test(NAME xdk_crt_tests_sse COMMAND xdk_crt_tests)
any360_parallel_tests(xdk_crt_tests_sse)
set_tests_properties(xdk_crt_tests_sse PROPERTIES ENVIRONMENT ANY360_HOST_SIMD=sse)

add_executable(xdk_xapi_tests tests/xdk_xapi_tests.cpp)
target_link_libraries(xdk_xapi_tests PRIVATE any360_xdk)
target_compile_options(xdk_xapi_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_xapi_tests COMMAND xdk_xapi_tests)
any360_parallel_tests(xdk_xapi_tests)

add_executable(xdk_xaudio_tests tests/xdk_xaudio_tests.cpp)
target_link_libraries(xdk_xaudio_tests PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_xaudio_tests COMMAND xdk_xaudio_tests)
any360_parallel_tests(xdk_xaudio_tests)

add_executable(xdk_xaudio_mix_tests tests/xdk_xaudio_mix_tests.cpp)
target_link_libraries(xdk_xaudio_mix_tests PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_mix_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_xaudio_mix_tests COMMAND xdk_xaudio_mix_tests)
any360_parallel_tests(xdk_xaudio_mix_tests)

add_executable(xdk_crt_math_tests tests/xdk_crt_math_tests.cpp)
target_link_libraries(xdk_crt_math_tests PRIVATE any360_xdk)
target_compile_options(xdk_crt_math_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_crt_math_tests COMMAND xdk_crt_math_tests)
any360_parallel_tests(xdk_crt_math_tests)

# The reverb's model and native leaf are recompiled statements: labels and temporaries they do not all use.
add_executable(xdk_xaudio_reverb_tests tests/xdk_xaudio_reverb_tests.cpp)
target_link_libraries(xdk_xaudio_reverb_tests PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_reverb_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter)
add_test(NAME xdk_xaudio_reverb_tests COMMAND xdk_xaudio_reverb_tests)
any360_parallel_tests(xdk_xaudio_reverb_tests)

# XAudio's I3DL2 reverb as C++ against Fable II's recompiled code (its model: recompiled statements).
add_executable(xdk_xaudio_i3dl2_tests tests/xdk_xaudio_i3dl2_tests.cpp)
target_link_libraries(xdk_xaudio_i3dl2_tests PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_i3dl2_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter)
add_test(NAME xdk_xaudio_i3dl2_tests COMMAND xdk_xaudio_i3dl2_tests)
any360_parallel_tests(xdk_xaudio_i3dl2_tests)
add_executable(xdk_xaudio_i3dl2_bench tests/xdk_xaudio_i3dl2_bench.cpp)
add_executable(xdk_xaudio_i3dl2_stages_bench tests/xdk_xaudio_i3dl2_stages_bench.cpp)
target_link_libraries(xdk_xaudio_i3dl2_stages_bench PRIVATE any360_xdk)
target_link_libraries(xdk_xaudio_i3dl2_bench PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_i3dl2_bench PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter)

add_executable(xdk_libpng_tests tests/xdk_libpng_tests.cpp)
target_link_libraries(xdk_libpng_tests PRIVATE any360_xdk)
target_compile_options(xdk_libpng_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_libpng_tests COMMAND xdk_libpng_tests)
any360_parallel_tests(xdk_libpng_tests)

add_executable(xdk_zlib_tests tests/xdk_zlib_tests.cpp)
target_link_libraries(xdk_zlib_tests PRIVATE any360_xdk)
target_compile_options(xdk_zlib_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_zlib_tests COMMAND xdk_zlib_tests)
any360_parallel_tests(xdk_zlib_tests)
add_executable(xdk_zlib_123_tests tests/xdk_zlib_123_tests.cpp)
target_link_libraries(xdk_zlib_123_tests PRIVATE any360_xdk)
target_compile_options(xdk_zlib_123_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_zlib_123_tests COMMAND xdk_zlib_123_tests)

add_executable(xdk_d3d_tests tests/xdk_d3d_tests.cpp)
target_link_libraries(xdk_d3d_tests PRIVATE any360_xdk)
target_compile_options(xdk_d3d_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_d3d_tests COMMAND xdk_d3d_tests)

# The D3D GPU wait step of every XDK build the titles link, in its caller's loop, with and without the
# binding's sleep; --bench: processor time and wake latency, spinning against sleeping.
add_executable(xdk_d3d_wait_forms_tests tests/xdk_d3d_wait_forms_tests.cpp)
target_link_libraries(xdk_d3d_wait_forms_tests PRIVATE any360_xdk)
target_compile_options(xdk_d3d_wait_forms_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_d3d_wait_forms_tests COMMAND xdk_d3d_wait_forms_tests)

add_executable(xdk_d3d_state_tests tests/xdk_d3d_state_tests.cpp)
target_link_libraries(xdk_d3d_state_tests PRIVATE any360_xdk)
target_compile_options(xdk_d3d_state_tests PRIVATE -Wall -Wextra)
# The state tests in independent parts, each a test: the titles' layouts in four, the rest.
add_test(NAME xdk_d3d_state_tests COMMAND xdk_d3d_state_tests rest)
any360_parallel_tests(xdk_d3d_state_tests)
foreach(_part RANGE 3)
  add_test(NAME xdk_d3d_state_tests_titles_${_part} COMMAND xdk_d3d_state_tests titles ${_part})
  any360_parallel_tests(xdk_d3d_state_tests_titles_${_part})
endforeach()

# Not tests: they print timings (xdk_crt_bench [repeats], xdk_xapi_bench [repeats]).
add_executable(xdk_crt_bench tests/xdk_crt_bench.cpp)
target_link_libraries(xdk_crt_bench PRIVATE any360_xdk)
target_compile_options(xdk_crt_bench PRIVATE -Wall -Wextra)
# xdk_crt_limit_bench <image.bin> [repeats]: the C runtime's natives against a title's recompiled functions (models
# made by tools/crt_reference_models.py into the build folder) and against the host's call and bandwidth floors.
# Crackdown's (xdk_crt_limit_bench) has most of them; another title's (xdk_crt_limit_bench_<title>) has the builds
# Crackdown does not have, or the title's own copies of the functions it is to bind.
find_package(Python3 QUIET COMPONENTS Interpreter)
foreach(XDK_CRT_REF_TITLE crackdown mirrorsedge simpsons codbo fable2 forza2 svr2009 gta4 farcry3 splitsecond
        burnoutparadise sonic06 nfsmw tdu)
  set(XDK_CRT_REF_PIPELINE ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${XDK_CRT_REF_TITLE}/pipeline.json)
  if(NOT EXISTS ${XDK_CRT_REF_PIPELINE})
    set(XDK_CRT_REF_PIPELINE ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${XDK_CRT_REF_TITLE}/progress.json)
  endif()
  if(NOT Python3_Interpreter_FOUND OR NOT EXISTS ${XDK_CRT_REF_PIPELINE})
    continue()
  endif()
  file(READ ${XDK_CRT_REF_PIPELINE} XDK_CRT_REF_JSON)
  string(JSON XDK_CRT_REF_SOURCE_TYPE ERROR_VARIABLE XDK_CRT_REF_NO_SOURCE TYPE "${XDK_CRT_REF_JSON}" generated)
  if(XDK_CRT_REF_SOURCE_TYPE STREQUAL "ARRAY")
    string(JSON XDK_CRT_REF_SOURCE ERROR_VARIABLE XDK_CRT_REF_NO_SOURCE GET "${XDK_CRT_REF_JSON}" generated 0)
  else()
    string(JSON XDK_CRT_REF_SOURCE ERROR_VARIABLE XDK_CRT_REF_NO_SOURCE GET "${XDK_CRT_REF_JSON}" generated)
  endif()
  if(XDK_CRT_REF_NO_SOURCE OR NOT EXISTS ${XDK_CRT_REF_SOURCE})
    continue()
  endif()
  file(GLOB XDK_CRT_REF_SOURCES CONFIGURE_DEPENDS ${XDK_CRT_REF_SOURCE}/*_recomp.*.cpp)
  if(XDK_CRT_REF_TITLE STREQUAL "crackdown")
    set(XDK_CRT_REF_TARGET xdk_crt_limit_bench)
  else()
    set(XDK_CRT_REF_TARGET xdk_crt_limit_bench_${XDK_CRT_REF_TITLE})
  endif()
  set(XDK_CRT_REF_OUT ${CMAKE_CURRENT_BINARY_DIR}/crt_reference_${XDK_CRT_REF_TITLE})
  add_custom_command(
    OUTPUT ${XDK_CRT_REF_OUT}/crt_reference_models.h
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/crt_reference_models.py ${XDK_CRT_REF_TITLE} ${XDK_CRT_REF_OUT}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/crt_reference_models.py ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py
            ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/xdk_crt.py ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/xdk_crt_signatures.json
            ${CMAKE_CURRENT_SOURCE_DIR}/../../db/xdk.json ${XDK_CRT_REF_PIPELINE}
            ${XDK_CRT_REF_SOURCES}
    VERBATIM)
  add_executable(${XDK_CRT_REF_TARGET} tests/xdk_crt_limit_bench.cpp ${XDK_CRT_REF_OUT}/crt_reference_models.h)
  target_include_directories(${XDK_CRT_REF_TARGET} PRIVATE ${XDK_CRT_REF_OUT})
  target_link_libraries(${XDK_CRT_REF_TARGET} PRIVATE any360_xdk)
  target_compile_options(${XDK_CRT_REF_TARGET} PRIVATE -msse4.1 -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-function)
  # The same calls through the PowerPC ABI on the title's own functions and on the natives, every byte and
  # register compared (end to end, the title's image needed).
  string(JSON XDK_CRT_REF_IMAGE ERROR_VARIABLE XDK_CRT_REF_NO_IMAGE GET "${XDK_CRT_REF_JSON}" image)
  if(NOT XDK_CRT_REF_NO_IMAGE AND EXISTS ${XDK_CRT_REF_IMAGE})
    add_test(NAME ${XDK_CRT_REF_TARGET}_check COMMAND ${XDK_CRT_REF_TARGET} ${XDK_CRT_REF_IMAGE} 1 check)
    any360_parallel_tests(${XDK_CRT_REF_TARGET}_check)
  endif()
  # The six copies racing a writer of their source and a reader of their destination, the title's function beside
  # ours (xdk_copy_race_tests_<title>): wherever the title's shows no torn or half-written piece, ours shows none.
  if(XDK_CRT_REF_TITLE STREQUAL "crackdown" OR XDK_CRT_REF_TITLE STREQUAL "svr2009")
    set(XDK_COPY_RACE xdk_copy_race_tests_${XDK_CRT_REF_TITLE})
    add_executable(${XDK_COPY_RACE} tests/xdk_copy_race_tests.cpp ${XDK_CRT_REF_OUT}/crt_reference_models.h)
    target_include_directories(${XDK_COPY_RACE} PRIVATE ${XDK_CRT_REF_OUT})
    target_link_libraries(${XDK_COPY_RACE} PRIVATE any360_xdk)
    target_compile_options(${XDK_COPY_RACE} PRIVATE -msse4.1 -Wno-unused-label -Wno-unused-variable
                           -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-function)
    if(NOT XDK_CRT_REF_NO_IMAGE AND EXISTS ${XDK_CRT_REF_IMAGE})
      add_test(NAME ${XDK_COPY_RACE} COMMAND ${XDK_COPY_RACE} ${XDK_CRT_REF_IMAGE})
    endif()
  endif()
  # XAudio's mix as the title's code does it (sub_82A4B7C8 and its callees, tools/ppc_model.py): the end-to-end
  # test of the native and the original side of its benchmark.
  if(XDK_CRT_REF_TITLE STREQUAL "crackdown")
    set(XDK_MIX_ORIGINAL_OUT ${CMAKE_CURRENT_BINARY_DIR}/xaudio_mix_original)
    add_custom_command(
      OUTPUT ${XDK_MIX_ORIGINAL_OUT}/xaudio_mix_original.h
      COMMAND ${CMAKE_COMMAND} -E make_directory ${XDK_MIX_ORIGINAL_OUT}
      COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${XDK_CRT_REF_SOURCE}
              xaudio_mix_original ${XDK_MIX_ORIGINAL_OUT}/xaudio_mix_original.h 82A4B7C8
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${XDK_CRT_REF_PIPELINE} ${XDK_CRT_REF_SOURCES}
      VERBATIM)
    foreach(_mix xdk_xaudio_mix_original_tests xdk_xaudio_mix_bench)
      add_executable(${_mix} tests/${_mix}.cpp ${XDK_MIX_ORIGINAL_OUT}/xaudio_mix_original.h)
      target_include_directories(${_mix} PRIVATE ${XDK_MIX_ORIGINAL_OUT})
      target_link_libraries(${_mix} PRIVATE any360_xdk)
      target_compile_options(${_mix} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                             -Wno-unused-but-set-variable -Wno-unused-parameter)
    endforeach()
    add_test(NAME xdk_xaudio_mix_original_tests COMMAND xdk_xaudio_mix_original_tests)
    any360_parallel_tests(xdk_xaudio_mix_original_tests)
  endif()
endforeach()
# Small functions compared with a title's own code, modelled by tools/ppc_model.py.
function(any360_xdk_leaf_test name title namespace header)
  cmake_parse_arguments(_leaf "" "" "OPTIONS;ADDRESSES" ${ARGN})
  set(_json "")
  foreach(_config pipeline.json progress.json)
    set(_path ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${title}/${_config})
    if(_json STREQUAL "" AND EXISTS ${_path})
      file(READ ${_path} _json)
    endif()
  endforeach()
  if(NOT Python3_Interpreter_FOUND OR _json STREQUAL "")
    return()
  endif()
  string(JSON _generated ERROR_VARIABLE _none GET "${_json}" generated)
  if(_none OR NOT EXISTS ${_generated})
    return()
  endif()
  file(GLOB _sources CONFIGURE_DEPENDS ${_generated}/*_recomp.*.cpp)
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/${name}_models)
  add_custom_command(OUTPUT ${_out}/${header}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_out}
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_leaf_OPTIONS}
            ${_generated} ${namespace} ${_out}/${header} ${_leaf_ADDRESSES}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_sources}
    VERBATIM)
  add_executable(${name} tests/${name}.cpp ${_out}/${header})
  target_include_directories(${name} PRIVATE ${_out})
  target_link_libraries(${name} PRIVATE any360_xdk)
  target_compile_options(${name} PRIVATE -msse4.1 -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter)
  add_test(NAME ${name} COMMAND ${name})
  any360_parallel_tests(${name})
endfunction()
any360_xdk_leaf_test(xdk_crt_vector_iterator_tests nfsmw nfsmw_vector_iterator xdk_vector_iterator_models.h
                     ADDRESSES 820E62E8 820EA730)
any360_xdk_leaf_test(xdk_xaudio_fill_counts_tests nfsmw nfsmw_xaudio_fill xdk_xaudio_fill_counts_models.h
                     ADDRESSES 828613B8 828612E8)
any360_xdk_leaf_test(xdk_xapi_heap_tests forza2 forza2_heap xdk_xapi_heap_models.h ADDRESSES 824117B8)
any360_xdk_leaf_test(xdk_lua_leaf_tests forza2 forza2_lua_leaf xdk_lua_leaf_models.h
                     OPTIONS --external 824B9F00 ADDRESSES 824B6518 824BEAE0 824BC6B8 824BB2C8 824BB348)
# Not a test: prints timings (xdk_leaf_bench [repeats]).
if(TARGET xdk_lua_leaf_tests AND TARGET xdk_crt_vector_iterator_tests AND TARGET xdk_xapi_heap_tests
   AND TARGET xdk_xaudio_fill_counts_tests)
  add_executable(xdk_leaf_bench tests/xdk_leaf_bench.cpp)
  foreach(_part lua_leaf:lua_leaf crt_vector_iterator:vector_iterator xapi_heap:xapi_heap
                xaudio_fill_counts:xaudio_fill_counts)
    string(REPLACE ":" ";" _part ${_part})
    list(GET _part 0 _test)
    list(GET _part 1 _header)
    set(_models ${CMAKE_CURRENT_BINARY_DIR}/xdk_${_test}_tests_models)
    target_sources(xdk_leaf_bench PRIVATE ${_models}/xdk_${_header}_models.h)
    target_include_directories(xdk_leaf_bench PRIVATE ${_models})
    add_dependencies(xdk_leaf_bench xdk_${_test}_tests)
  endforeach()
  target_link_libraries(xdk_leaf_bench PRIVATE any360_xdk any360_sys)
  target_compile_options(xdk_leaf_bench PRIVATE -msse4.1 -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter)
endif()

# A native against the function of every title that has it (xdk_<name>_tests <title>): the functions are found by their
# instructions and modelled by tools/xdk_title_models.py into the build folder, for the titles whose generated code is on
# this machine; a title without skips. Further arguments: `bench` for xdk_<name>_bench, which times the title's code
# beside the native.
function(any360_xdk_title_tests name)
  if(NOT Python3_Interpreter_FOUND)
    message(STATUS "xdk_${name}_tests: skipped, no Python")
    return()
  endif()
  set(_tools ${CMAKE_CURRENT_SOURCE_DIR}/../../tools)
  file(GLOB _configs CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/*/pipeline.json
       ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/*/progress.json)
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/${name}_models)
  set(_titles burnoutparadise codbo crackdown fable2 farcry3 forza2 gta4 mirrorsedge nfsmw simpsons sonic06 splitsecond
      svr2009 tdu)
  set(_parts)
  foreach(_title ${_titles})
    set(_part ${_out}/xdk_${name}_part_${_title}.json)
    add_custom_command(OUTPUT ${_part}
      COMMAND Python3::Interpreter -I ${_tools}/xdk_title_models.py ${name} ${_out} ${_title}
      DEPENDS ${_tools}/xdk_title_models.py ${_tools}/xdk_crt.py ${_tools}/xdk_crt_signatures.json ${_tools}/ppc_model.py
              ${_tools}/d3d_texture_models.py ${_tools}/xapi_kernel.py ${_tools}/xapi_text.py ${_configs}
      COMMENT "${_title}'s ${name} model (tools/xdk_title_models.py)" VERBATIM)
    list(APPEND _parts ${_part})
  endforeach()
  add_custom_command(OUTPUT ${_out}/xdk_${name}_models.h
    COMMAND Python3::Interpreter -I ${_tools}/xdk_title_models.py --join ${name} ${_out} ${_titles}
    DEPENDS ${_parts} VERBATIM)
  foreach(_kind tests ${ARGN})
    add_executable(xdk_${name}_${_kind} tests/xdk_${name}_${_kind}.cpp ${_out}/xdk_${name}_models.h)
    target_include_directories(xdk_${name}_${_kind} PRIVATE ${_out})
    target_link_libraries(xdk_${name}_${_kind} PRIVATE any360_xdk any360_sys)
    target_compile_options(xdk_${name}_${_kind} PRIVATE -msse4.1 -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                           -Wno-unused-but-set-variable -Wno-unused-parameter)
  endforeach()
  foreach(_title ${_titles})
    add_test(NAME xdk_${name}_tests_${_title} COMMAND xdk_${name}_tests ${_title})
    set_tests_properties(xdk_${name}_tests_${_title} PROPERTIES SKIP_RETURN_CODE 77)
  endforeach()
endfunction()
any360_xdk_title_tests(xapi_clock)
any360_xdk_title_tests(crt_qsort bench)
any360_xdk_title_tests(xapi_kernel bench)
any360_xdk_title_tests(xapi_text bench)
any360_xdk_title_tests(lzma_decode bench)
any360_xdk_title_tests(lua_gc bench)
if(TARGET xdk_lua_gc_tests)
  add_test(NAME xdk_lua_gc_cycles_tests_forza2 COMMAND xdk_lua_gc_tests forza2 cycles)
  set_tests_properties(xdk_lua_gc_cycles_tests_forza2 PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
endif()

# Every C runtime, XAPI and XAudio fill address a title binds against the title's own recompiled function
# (xdk_own_code_tests_<title>): the rows and the models are tools/own_code_checks.py's, from what tools/xdk_crt.py
# recognises, the port's bind lines and titles/<title>/own_code.json. <title>_control runs changed natives, which must
# be reported.
foreach(_title crackdown mirrorsedge simpsons codbo fable2 forza2 svr2009 gta4 farcry3 splitsecond burnoutparadise
        sonic06 nfsmw tdu)
  set(_json "")
  set(_config "")
  foreach(_name pipeline.json progress.json)
    set(_path ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${_title}/${_name})
    if(_json STREQUAL "" AND EXISTS ${_path})
      file(READ ${_path} _json)
      set(_config ${_path})
    endif()
  endforeach()
  if(NOT Python3_Interpreter_FOUND OR _json STREQUAL "")
    message(STATUS "xdk_own_code_tests_${_title}: skipped, no Python or no configuration of the title")
    continue()
  endif()
  set(_folders "")
  string(JSON _type ERROR_VARIABLE _none TYPE "${_json}" generated)
  if(_type STREQUAL "ARRAY")
    string(JSON _count LENGTH "${_json}" generated)
    math(EXPR _last "${_count} - 1")
    foreach(_index RANGE ${_last})
      string(JSON _folder GET "${_json}" generated ${_index})
      list(APPEND _folders ${_folder})
    endforeach()
  elseif(_type STREQUAL "STRING")
    string(JSON _folders GET "${_json}" generated)
  endif()
  set(_sources "")
  foreach(_folder ${_folders})
    file(GLOB _more CONFIGURE_DEPENDS ${_folder}/*_recomp.*.cpp)
    list(APPEND _sources ${_more})
  endforeach()
  if(NOT _sources)
    message(STATUS "xdk_own_code_tests_${_title}: skipped, no generated code on this machine")
    continue()
  endif()
  list(GET _folders 0 _first)
  string(JSON _image ERROR_VARIABLE _none GET "${_json}" image)
  if(_none)
    set(_image ${_first}/../../out/image/default_image.bin)
  endif()
  if(NOT EXISTS ${_image})
    message(STATUS "xdk_own_code_tests_${_title}: skipped, no image on this machine")
    continue()
  endif()
  set(_port "")
  string(JSON _type ERROR_VARIABLE _none TYPE "${_json}" port_src)
  if(_type STREQUAL "ARRAY")
    string(JSON _count LENGTH "${_json}" port_src)
    math(EXPR _last "${_count} - 1")
    foreach(_index RANGE ${_last})
      string(JSON _folder GET "${_json}" port_src ${_index})
      file(GLOB_RECURSE _more CONFIGURE_DEPENDS ${_folder}/*.cpp ${_folder}/*.cc ${_folder}/*.h ${_folder}/*.hpp ${_folder}/*.inc)
      list(APPEND _port ${_more})
    endforeach()
  endif()
  file(GLOB _lists CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${_title}/own_code.json
       ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${_title}/crt_names.json)
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/own_code_${_title})
  set(_target xdk_own_code_tests_${_title})
  add_custom_command(
    OUTPUT ${_out}/own_code_models.h ${_out}/own_code_rows.h
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/own_code_checks.py ${_title} ${_out}
    DEPENDS ${CMAKE_CURRENT_LIST_FILE} ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/own_code_checks.py
            ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/own_code_unreached.json
            ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/r3_reading.py
            ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/crt_reference_models.py
            ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/xdk_crt.py
            ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/xdk_crt_signatures.json ${CMAKE_CURRENT_SOURCE_DIR}/../../db/xdk.json
            ${_config} ${_lists} ${_port} ${_sources} ${_image}
    VERBATIM)
  add_executable(${_target} tests/xdk_own_code_tests.cpp ${_out}/own_code_models.h ${_out}/own_code_rows.h)
  target_include_directories(${_target} PRIVATE ${_out})
  target_link_libraries(${_target} PRIVATE any360_xdk)
  target_compile_options(${_target} PRIVATE -msse4.1 -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-function)
  add_test(NAME ${_target} COMMAND ${_target})
  any360_parallel_tests(${_target})
  add_test(NAME ${_target}_control COMMAND ${_target} control)
  any360_parallel_tests(${_target}_control)
endforeach()
# memcpy's build with the 4-byte head and the 12-byte tail against the native, through the ABI on the title's own
# recompiled function (xdk_memcpy_builds_tests_<title>, built where the title's generated code is): title, address.
# The same instructions are in Fable II, GTA IV, Far Cry 3, Mirror's Edge, Burnout Paradise and Split/Second.
set(XDK_MEMCPY_BUILDS "codbo 825F8A40" "svr2009 8257B820")
foreach(_build ${XDK_MEMCPY_BUILDS})
  string(REPLACE " " ";" _build "${_build}")
  list(GET _build 0 _title)
  list(GET _build 1 _address)
  set(_json "")
  foreach(_config pipeline.json progress.json)
    set(_path ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${_title}/${_config})
    if(_json STREQUAL "" AND EXISTS ${_path})
      file(READ ${_path} _json)
    endif()
  endforeach()
  if(NOT Python3_Interpreter_FOUND OR _json STREQUAL "")
    continue()
  endif()
  string(JSON _generated ERROR_VARIABLE _no_generated GET "${_json}" generated)
  if(_no_generated OR NOT EXISTS ${_generated})
    continue()
  endif()
  file(GLOB _sources CONFIGURE_DEPENDS ${_generated}/*_recomp.*.cpp)
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/memcpy_${_title})
  add_custom_command(
    OUTPUT ${_out}/memcpy_${_title}.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_out}
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_generated}
            memcpy_${_title} ${_out}/memcpy_${_title}.h ${_address}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_sources}
    VERBATIM)
  set(_target xdk_memcpy_builds_tests_${_title})
  add_executable(${_target} tests/xdk_memcpy_builds_tests.cpp ${_out}/memcpy_${_title}.h)
  target_include_directories(${_target} PRIVATE ${_out})
  target_compile_definitions(${_target} PRIVATE XDK_MEMCPY_TITLE="${_title}" XDK_MEMCPY_ADDRESS="${_address}"
                             XDK_MEMCPY_HEADER="memcpy_${_title}.h"
                             XDK_MEMCPY_FUNCTION=any360::xdk::reference::memcpy_${_title}::sub_${_address})
  target_link_libraries(${_target} PRIVATE any360_xdk)
  target_compile_options(${_target} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter)
  add_test(NAME ${_target} COMMAND ${_target})
  any360_parallel_tests(${_target})
  # The same build racing a writer of its source (xdk_memcpy_race_tests_<title>): no torn doubleword from the title's
  # code or crt.h's copies.
  set(_race xdk_memcpy_race_tests_${_title})
  add_executable(${_race} tests/xdk_memcpy_race_tests.cpp ${_out}/memcpy_${_title}.h)
  target_include_directories(${_race} PRIVATE ${_out} ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  target_compile_definitions(${_race} PRIVATE XDK_MEMCPY_TITLE="${_title}" XDK_MEMCPY_ADDRESS="${_address}"
                             XDK_MEMCPY_HEADER="memcpy_${_title}.h"
                             XDK_MEMCPY_FUNCTION=any360::xdk::reference::memcpy_${_title}::sub_${_address})
  target_link_libraries(${_race} PRIVATE any360_xdk)
  target_compile_options(${_race} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter)
  add_test(NAME ${_race} COMMAND ${_race})
  # The same build timed against crt.h's memcpy before and now (xdk_memcpy_word_order_bench_<title> [repeats]).
  set(_bench xdk_memcpy_word_order_bench_${_title})
  add_executable(${_bench} tests/xdk_memcpy_word_order_bench.cpp ${_out}/memcpy_${_title}.h)
  target_include_directories(${_bench} PRIVATE ${_out} ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  target_compile_definitions(${_bench} PRIVATE XDK_MEMCPY_TITLE="${_title}" XDK_MEMCPY_ADDRESS="${_address}"
                             XDK_MEMCPY_HEADER="memcpy_${_title}.h"
                             XDK_MEMCPY_FUNCTION=any360::xdk::reference::memcpy_${_title}::sub_${_address})
  target_link_libraries(${_bench} PRIVATE any360_xdk)
  target_compile_options(${_bench} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter)
endforeach()
# XAudio's mix and I3DL2 reverb of every build at hand against the title's own recompiled code
# (xdk_xaudio_mix_builds_tests_<title>, xdk_xaudio_i3dl2_builds_tests_<title>, built where the title's generated code
# and image are): title, the function's address, the mix's lock or the reverb's build (and the mix ramp the mix calls,
# kA or kB where its form is one of the native ramp's, XAudioMixRampForm, else "own"), as tools/xaudio_bindings.py finds
# them (tools_xaudio_bindings_tests checks the two agree). Each title's vmaddfp form is read from its generated code at
# build time (cmake/xaudio_vmaddfp_form.cmake: the mix's and its ramp's, the reverb's).
include(cmake/xaudio_vmaddfp_form.cmake)
set(XDK_I3DL2_BUILDS
    "fable2 82CD6010 kA"
    "svr2009 8275DD78 kA"
    "crackdown 82A4DCF0 kB"
    "forza2 823EFE68 kB"
    "simpsons 82C50660 kC"
    "tdu 826B2260 kD"
    "sonic06 82562E70 kD"
    "mirrorsedge 82826620 kE"
    "gta4 8216EC60 kE")
set(XDK_MIX_BUILDS
    "crackdown 82A4B7C8 0x82D2AF58 82A4B6A0 kA"
    "forza2 823F29A8 0x829F102C 823F2880 kA"
    "sonic06 82565760 0x82D3B048 82565638 kA"
    "tdu 826B5240 0x82C20700 826B50B8 kA"
    "simpsons 82C3DC08 0x82E2D980 82C3DA80 own"
    "fable2 82CD8F58 0x83337070 82CD8E38 kB"
    "svr2009 82760980 0x82CDB0D0 82760860 kB"
    "mirrorsedge 82824990 0x8310CAC0 82824D10 own"
    "gta4 8216D7E0 0x8314749C 8216DBB0 own")
foreach(_build ${XDK_MIX_BUILDS} ${XDK_I3DL2_BUILDS})
  string(REPLACE " " ";" _build "${_build}")
  list(GET _build 0 _title)
  list(GET _build 1 _address)
  list(GET _build 2 _third)
  if(_third MATCHES "^0x")
    set(_what mix)
    set(_defines XDK_MIX_TITLE="${_title}" XDK_MIX_HEADER="xaudio_mix_${_title}.h"
                 XDK_MIX_FUNCTION=any360::xdk::reference::xaudio_mix_${_title}::sub_${_address}
                 XDK_MIX_LOCK=${_third})
    list(GET _build 3 _ramp)
    set(_madd_macro XDK_MIX_MADD)
    set(_madd_of ${_address} ${_ramp})
    list(APPEND _defines XDK_MIX_RAMP=any360::xdk::reference::xaudio_mix_${_title}::sub_${_ramp})
    list(GET _build 4 _ramp_form)
    if(NOT _ramp_form STREQUAL "own")
      list(APPEND _defines XDK_MIX_RAMP_BOUND=1 XDK_MIX_RAMP_FORM=${_ramp_form})
    endif()
  else()
    set(_what i3dl2)
    set(_defines XDK_I3DL2_TITLE="${_title}" XDK_I3DL2_HEADER="xaudio_i3dl2_${_title}.h"
                 XDK_I3DL2_FUNCTION=any360::xdk::reference::xaudio_i3dl2_${_title}::sub_${_address}
                 XDK_I3DL2_BUILD=${_third})
    set(_madd_macro XDK_I3DL2_MADD)
    set(_madd_of ${_address})
  endif()
  set(_json "")
  foreach(_config pipeline.json progress.json)
    set(_path ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${_title}/${_config})
    if(_json STREQUAL "" AND EXISTS ${_path})
      file(READ ${_path} _json)
    endif()
  endforeach()
  if(NOT Python3_Interpreter_FOUND OR _json STREQUAL "")
    continue()
  endif()
  string(JSON _generated ERROR_VARIABLE _no_generated GET "${_json}" generated)
  string(JSON _image ERROR_VARIABLE _no_image GET "${_json}" image)
  if(_no_image)
    set(_image ${_generated}/../../out/image/default_image.bin)
  endif()
  if(_no_generated OR NOT EXISTS ${_generated} OR NOT EXISTS ${_image})
    continue()
  endif()
  file(GLOB _sources CONFIGURE_DEPENDS ${_generated}/*_recomp.*.cpp)
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/xaudio_${_what}_${_title})
  add_custom_command(
    OUTPUT ${_out}/xaudio_${_what}_${_title}.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_out}
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_generated}
            xaudio_${_what}_${_title} ${_out}/xaudio_${_what}_${_title}.h ${_address}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_sources}
    VERBATIM)
  any360_xaudio_vmaddfp_form(${_out}/vmaddfp_form.h ${_title} ${_generated} ${_madd_macro} ${_madd_of})
  set(_target xdk_xaudio_${_what}_builds_tests_${_title})
  add_executable(${_target} tests/xdk_xaudio_${_what}_builds_tests.cpp ${_out}/xaudio_${_what}_${_title}.h
                 ${_out}/vmaddfp_form.h)
  target_include_directories(${_target} PRIVATE ${_out})
  target_compile_definitions(${_target} PRIVATE ${_defines})
  target_link_libraries(${_target} PRIVATE any360_xdk)
  target_compile_options(${_target} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter)
  add_test(NAME ${_target} COMMAND ${_target} ${_image})
  any360_parallel_tests(${_target})
endforeach()
# XAudio's submit of its XMA contexts (xdk_xaudio_xma_builds_tests_<title>_<address>) and its process of an I3DL2
# effect (xdk_xaudio_effect_builds_tests_<title>) against each title's own recompiled code, modelled by
# tools/ppc_model.py at build time, built where the title's generated code is (and its image, for the effect: the
# reverb's constants). XMA submit: title, address, the stack slots its build keeps (XAudioXmaSubmitStack), the index
# of the title's generated folder holding it. Effect process: title, address, the build's lock, the reverb's frame it
# calls and the reverb's build (its vmaddfp read from the generated code at build time).
set(XDK_XMA_BUILDS
    "fable2 82CD42B8 kNone 0"
    "svr2009 8275A458 kNone 0"
    "mirrorsedge 8282C598 kNone 0"
    "gta4 8216C968 kNone 0"
    "burnoutparadise 825E2290 kNone 0"
    "burnoutparadise 886B0530 kNone 1"
    "crackdown 82A52850 kNone 0"
    "forza2 823E9AC8 kNone 0"
    "codbo 8253C0B0 kNone 0"
    "splitsecond 88DBEA70 kNone 2"
    "simpsons 82C4B4C8 kFlushLocals 0"
    "tdu 826A88F8 kSpills 0"
    "sonic06 8255CF10 kSpills 0")
set(XDK_EFFECT_BUILDS
    "fable2 82CD7788 0x83337070 82CD6010 kA"
    "svr2009 8275F548 0x82CDB0D0 8275DD78 kA"
    "crackdown 82A4F410 0x82D2AF58 82A4DCF0 kB"
    "forza2 823F1588 0x829F102C 823EFE68 kB"
    "simpsons 82C51D90 0x82E2D980 82C50660 kC"
    "tdu 826B39C0 0x82C20700 826B2260 kD"
    "sonic06 82564590 0x82D3B048 82562E70 kD"
    "mirrorsedge 82825B98 0x8310CAC0 82826620 kE"
    "gta4 8216E1B0 0x8314749C 8216EC60 kE")
function(any360_xaudio_title_paths title generated_var image_var index)
  set(_json "")
  foreach(_config pipeline.json progress.json)
    set(_path ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${title}/${_config})
    if(_json STREQUAL "" AND EXISTS ${_path})
      file(READ ${_path} _json)
    endif()
  endforeach()
  set(${generated_var} "" PARENT_SCOPE)
  set(${image_var} "" PARENT_SCOPE)
  if(_json STREQUAL "")
    return()
  endif()
  string(JSON _type ERROR_VARIABLE _no_generated TYPE "${_json}" generated)
  if(_no_generated)
    return()
  endif()
  if(_type STREQUAL "ARRAY")
    string(JSON _generated ERROR_VARIABLE _none GET "${_json}" generated ${index})
  else()
    string(JSON _generated GET "${_json}" generated)
  endif()
  string(JSON _image ERROR_VARIABLE _no_image GET "${_json}" image)
  if(_no_image)
    set(_image ${_generated}/../../out/image/default_image.bin)
  endif()
  set(${generated_var} "${_generated}" PARENT_SCOPE)
  set(${image_var} "${_image}" PARENT_SCOPE)
endfunction()
foreach(_build ${XDK_XMA_BUILDS} ${XDK_EFFECT_BUILDS})
  string(REPLACE " " ";" _build "${_build}")
  list(GET _build 0 _title)
  list(GET _build 1 _address)
  list(GET _build 2 _third)
  list(LENGTH _build _fields)
  if(_fields EQUAL 4)
    set(_what xma)
    list(GET _build 3 _index)
    set(_name xaudio_xma_${_title}_${_address})
    set(_defines XDK_XMA_TITLE="${_title}" XDK_XMA_HEADER="${_name}.h"
                 XDK_XMA_FUNCTION=any360::xdk::reference::${_name}::sub_${_address} XDK_XMA_STACK=${_third})
    set(_target xdk_xaudio_xma_builds_tests_${_title}_${_address})
    set(_model_args ${_address})
  else()
    set(_what effect)
    set(_index 0)
    list(GET _build 3 _reverb)
    list(GET _build 4 _reverb_build)
    set(_name xaudio_effect_${_title})
    set(_defines XDK_EFFECT_TITLE="${_title}" XDK_EFFECT_HEADER="${_name}.h"
                 XDK_EFFECT_ALONE_HEADER="${_name}_alone.h"
                 XDK_EFFECT_FUNCTION=any360::xdk::reference::${_name}::sub_${_address}
                 XDK_EFFECT_ALONE_FUNCTION=any360::xdk::reference::${_name}_alone::sub_${_address}
                 XDK_EFFECT_LOCK=${_third} XDK_EFFECT_REVERB=0x${_reverb}
                 XDK_EFFECT_REVERB_BUILD=${_reverb_build})
    set(_target xdk_xaudio_effect_builds_tests_${_title})
  endif()
  if(NOT Python3_Interpreter_FOUND)
    continue()
  endif()
  any360_xaudio_title_paths(${_title} _generated _image ${_index})
  if(_generated STREQUAL "" OR NOT EXISTS "${_generated}")
    continue()
  endif()
  if(_what STREQUAL "effect" AND NOT EXISTS "${_image}")
    continue()
  endif()
  file(GLOB _sources CONFIGURE_DEPENDS ${_generated}/*_recomp.*.cpp)
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/${_name})
  set(_headers ${_out}/${_name}.h)
  add_custom_command(
    OUTPUT ${_out}/${_name}.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_out}
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_generated}
            ${_name} ${_out}/${_name}.h ${_address}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_sources}
    VERBATIM)
  if(_what STREQUAL "effect")
    # The process alone: the reverb's frame an external call (the wrapper's own time in the bench).
    add_custom_command(
      OUTPUT ${_out}/${_name}_alone.h
      COMMAND ${CMAKE_COMMAND} -E make_directory ${_out}
      COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py --external ${_reverb}
              ${_generated} ${_name}_alone ${_out}/${_name}_alone.h ${_address}
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_sources}
      VERBATIM)
    list(APPEND _headers ${_out}/${_name}_alone.h)
    any360_xaudio_vmaddfp_form(${_out}/vmaddfp_form.h ${_title} ${_generated} XDK_EFFECT_MADD ${_reverb})
    list(APPEND _headers ${_out}/vmaddfp_form.h)
  endif()
  add_executable(${_target} tests/xdk_xaudio_${_what}_builds_tests.cpp ${_headers})
  target_include_directories(${_target} PRIVATE ${_out})
  target_compile_definitions(${_target} PRIVATE ${_defines})
  target_link_libraries(${_target} PRIVATE any360_xdk)
  target_compile_options(${_target} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-function)
  if(_what STREQUAL "effect")
    add_test(NAME ${_target} COMMAND ${_target} ${_image})
    any360_parallel_tests(${_target})
  else()
    add_test(NAME ${_target} COMMAND ${_target})
    any360_parallel_tests(${_target})
  endif()
endforeach()
# The XDK's XMemDecompressStream against each title's own code (xdk_xmem_stream_builds_tests_<title>, built where the
# title's generated code and image are): title, XMemDecompressStream, the context's init (in place), its reset and the
# context's size, modelled by tools/ppc_model.py at build time; the native is any360::sys::XMemStream.
set(XDK_XMEM_BUILDS
    "gta4 829A4418 829B0130 829A43F0 829B0D98")
foreach(_build ${XDK_XMEM_BUILDS})
  string(REPLACE " " ";" _build "${_build}")
  list(GET _build 0 _title)
  list(GET _build 1 _decompress)
  list(GET _build 2 _init)
  list(GET _build 3 _reset)
  list(GET _build 4 _size)
  if(NOT Python3_Interpreter_FOUND OR NOT WIN32 OR NOT TARGET any360_sys)
    continue()
  endif()
  any360_xaudio_title_paths(${_title} _generated _image 0)
  if(_generated STREQUAL "" OR NOT EXISTS "${_generated}" OR NOT EXISTS "${_image}")
    continue()
  endif()
  file(GLOB _sources CONFIGURE_DEPENDS ${_generated}/*_recomp.*.cpp)
  set(_name xmem_stream_${_title})
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/${_name})
  add_custom_command(
    OUTPUT ${_out}/${_name}.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_out}
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_generated}
            ${_name} ${_out}/${_name}.h ${_decompress} ${_init} ${_reset} ${_size}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_sources}
    VERBATIM)
  set(_ns any360::xdk::reference::${_name})
  set(_target xdk_xmem_stream_builds_tests_${_title})
  add_executable(${_target} tests/xdk_xmem_stream_builds_tests.cpp ${_out}/${_name}.h)
  target_include_directories(${_target} PRIVATE ${_out} ${CMAKE_CURRENT_SOURCE_DIR}/../sys/tests)
  target_compile_definitions(${_target} PRIVATE XDK_XMEM_TITLE="${_title}" XDK_XMEM_HEADER="${_name}.h"
                             XDK_XMEM_DECOMPRESS=${_ns}::sub_${_decompress} XDK_XMEM_INIT=${_ns}::sub_${_init}
                             XDK_XMEM_RESET=${_ns}::sub_${_reset} XDK_XMEM_SIZE=${_ns}::sub_${_size})
  target_link_libraries(${_target} PRIVATE any360_xdk any360_sys cabinet)
  target_compile_options(${_target} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-function
                         -Wno-deprecated-declarations)
  add_test(NAME ${_target} COMMAND ${_target} ${_image})
  any360_parallel_tests(${_target})
endforeach()
# The one-shot XMemDecompress against each title's own code, built as the stream's: title, XMemDecompress and the
# context's init (in place); the natives are any360::sys::XMemDecompressedSize and XMemDecompressWhole.
set(XDK_XMEM_WHOLE_BUILDS
    "fable2 82CBD490 82CC8A90")
foreach(_build ${XDK_XMEM_WHOLE_BUILDS})
  string(REPLACE " " ";" _build "${_build}")
  list(GET _build 0 _title)
  list(GET _build 1 _decompress)
  list(GET _build 2 _init)
  if(NOT Python3_Interpreter_FOUND OR NOT WIN32 OR NOT TARGET any360_sys)
    continue()
  endif()
  any360_xaudio_title_paths(${_title} _generated _image 0)
  if(_generated STREQUAL "" OR NOT EXISTS "${_generated}" OR NOT EXISTS "${_image}")
    continue()
  endif()
  file(GLOB _sources CONFIGURE_DEPENDS ${_generated}/*_recomp.*.cpp)
  set(_name xmem_whole_${_title})
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/${_name})
  add_custom_command(
    OUTPUT ${_out}/${_name}.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_out}
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_generated}
            ${_name} ${_out}/${_name}.h ${_decompress} ${_init}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_sources}
    VERBATIM)
  set(_ns any360::xdk::reference::${_name})
  set(_target xdk_xmem_whole_builds_tests_${_title})
  add_executable(${_target} tests/xdk_xmem_whole_builds_tests.cpp ${_out}/${_name}.h)
  target_include_directories(${_target} PRIVATE ${_out} ${CMAKE_CURRENT_SOURCE_DIR}/../sys/tests)
  target_compile_definitions(${_target} PRIVATE XDK_XMEM_TITLE="${_title}" XDK_XMEM_HEADER="${_name}.h"
                             XDK_XMEM_DECOMPRESS=${_ns}::sub_${_decompress} XDK_XMEM_INIT=${_ns}::sub_${_init})
  target_link_libraries(${_target} PRIVATE any360_xdk any360_sys cabinet)
  target_compile_options(${_target} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-function
                         -Wno-deprecated-declarations)
  add_test(NAME ${_target} COMMAND ${_target} ${_image})
  any360_parallel_tests(${_target})
endforeach()
# D3D_TextureLevelBytes and its format block function of every module on this machine against the natives
# (xdk_d3d_level_builds_tests), the form of each read from its code (tools/d3d_level_bytes.py).
if(Python3_Interpreter_FOUND)
  set(_level_inputs)
  file(GLOB _level_titles LIST_DIRECTORIES true ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/*)
  foreach(_t_dir ${_level_titles})
    get_filename_component(_t ${_t_dir} NAME)
    foreach(_index RANGE 7)
      any360_xaudio_title_paths(${_t} _generated _image ${_index})
      if(_generated STREQUAL "" OR NOT EXISTS "${_generated}")
        break()
      endif()
      file(GLOB _sources CONFIGURE_DEPENDS ${_generated}/*_recomp.*.cpp)
      list(APPEND _level_inputs ${_sources})
    endforeach()
    foreach(_config pipeline.json progress.json)
      if(EXISTS ${_t_dir}/${_config})
        list(APPEND _level_inputs ${_t_dir}/${_config})
      endif()
    endforeach()
  endforeach()
  list(REMOVE_DUPLICATES _level_inputs)
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/d3d_level_models)
  set(_tools ${CMAKE_CURRENT_SOURCE_DIR}/../../tools)
  add_custom_command(
    OUTPUT ${_out}/d3d_level_models.h
    COMMAND Python3::Interpreter -I ${_tools}/d3d_level_bytes.py --models ${_out}
    DEPENDS ${_tools}/d3d_level_bytes.py ${_tools}/d3d_texture_models.py ${_tools}/d3d_textures.py
            ${_tools}/xaudio_bindings.py ${_tools}/ppc_model.py ${_level_inputs}
    COMMENT "The titles' D3D_TextureLevelBytes models (tools/d3d_level_bytes.py)" VERBATIM)
  add_executable(xdk_d3d_level_builds_tests tests/xdk_d3d_level_builds_tests.cpp ${_out}/d3d_level_models.h)
  target_include_directories(xdk_d3d_level_builds_tests PRIVATE ${_out})
  target_link_libraries(xdk_d3d_level_builds_tests PRIVATE any360_xdk)
  target_compile_options(xdk_d3d_level_builds_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-function)
  add_test(NAME xdk_d3d_level_builds_tests COMMAND xdk_d3d_level_builds_tests)
  any360_parallel_tests(xdk_d3d_level_builds_tests)
  add_test(NAME tools_d3d_level_bytes_tests
           COMMAND Python3::Interpreter -I ${_tools}/test_d3d_level_bytes.py)
  any360_parallel_tests(tools_d3d_level_bytes_tests)
endif()
# zlib 1.2.3's inflate_fast (any360/xdk/zlib_123.h) against each title's own, alone and inside the title's own inflate()
# (xdk_zlib_123_builds_tests_<title>_<address>; with `bench`, their times), where the title's generated code and image
# are. A row: title, inflate_fast, inflate, inflateInit2_, the image's base, the index of the title's generated folder,
# then InflateFast123Build's values.
set(XDK_ZLIB_123_BUILDS
    "crackdown 826AB8D0 826A9C38 826A9A18 0x82000000 0 0x820E85FC,0x820E85E4,0x820E85C8,16,27,false,true,false"
    "fable2 82B59D28 82B53A40 82B537C0 0x82000000 0 0x820F9D10,0x820F9CF8,0x820F9CDC,16,27,false,false,false"
    "farcry3 8368ABE8 83686EC0 83686C60 0x82000000 0 0x82177C70,0x8216E168,0x8216E14C,17,27,false,true,false"
    "farcry3 83C391B8 83C34700 83C343E8 0x82000000 0 0x83E6861C,0x83E6863C,0x83E68654,16,29,false,true,true"
    "forza2 82802458 827FEE40 827FEBD8 0x82000000 0 0x8215C2FC,0x8202DEC0,0x8202DEA4,17,27,false,true,false"
    "gta4 828087F0 82803DC0 82803B38 0x82000000 0 0x8207AAB4,0x8207AA9C,0x8207AA80,16,27,true,true,false"
    "mirrorsedge 827FDF40 827F0788 827F0570 0x82000000 0 0x821CC41C,0x821CC404,0x821CC3E8,16,27,false,true,false"
    "sonic06 826DD850 826DC180 826DBF18 0x82000000 0 0x82054D24,0x82054D0C,0x82054CF0,17,27,false,true,false"
    "splitsecond 8888A498 88885630 88885360 0x88000000 2 0x88E9BAE4,0x88E9BB04,0x88E9BB1C,16,27,false,true,false"
    "splitsecond 88D9F778 88D7FFE0 88D7FD48 0x88000000 2 0x881B15B8,0x881498D0,0x881498B4,16,27,false,true,false"
    "tdu 8260C7A0 82608478 826081D8 0x82000000 0 0x82BA1860,0x82BA1880,0x82BA1898,17,27,false,true,false"
    "svr2009 8246EE60 82455618 82455380 0x82000000 0 0x8205BCF0,0x8205BCD8,0x8205BCBC,16,27,false,true,false")
foreach(_build ${XDK_ZLIB_123_BUILDS})
  string(REPLACE " " ";" _build "${_build}")
  list(GET _build 0 _title)
  list(GET _build 1 _fast)
  list(GET _build 2 _inflate)
  list(GET _build 3 _init)
  list(GET _build 4 _base)
  list(GET _build 5 _index)
  list(GET _build 6 _values)
  if(NOT Python3_Interpreter_FOUND)
    continue()
  endif()
  any360_xaudio_title_paths(${_title} _generated _image ${_index})
  if(_generated STREQUAL "" OR NOT EXISTS "${_generated}" OR NOT EXISTS "${_image}")
    continue()
  endif()
  file(GLOB _sources CONFIGURE_DEPENDS ${_generated}/*_recomp.*.cpp)
  set(_name zlib_inflate_${_title}_${_fast})
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/${_name})
  foreach(_model ${_name} ${_name}_bound)
    set(_external "")
    if(_model STREQUAL "${_name}_bound")
      set(_external --external ${_fast})
    endif()
    add_custom_command(
      OUTPUT ${_out}/${_model}.h
      COMMAND ${CMAKE_COMMAND} -E make_directory ${_out}
      COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_external} ${_generated}
              ${_model} ${_out}/${_model}.h ${_inflate} ${_init}
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_sources}
      VERBATIM)
  endforeach()
  set(_target xdk_zlib_123_builds_tests_${_title}_${_fast})
  add_executable(${_target} tests/xdk_zlib_123_builds_tests.cpp ${_out}/${_name}.h ${_out}/${_name}_bound.h)
  target_include_directories(${_target} PRIVATE ${_out})
  target_compile_definitions(${_target} PRIVATE XDK_ZLIB_TITLE="${_title}" XDK_ZLIB_HEADER="${_name}.h"
                             XDK_ZLIB_BOUND_HEADER="${_name}_bound.h" XDK_ZLIB_WHOLE=any360::xdk::reference::${_name}
                             XDK_ZLIB_BOUND=any360::xdk::reference::${_name}_bound XDK_ZLIB_INFLATE=sub_${_inflate}
                             XDK_ZLIB_INIT=sub_${_init} XDK_ZLIB_FAST=sub_${_fast} XDK_ZLIB_IMAGE_BASE=${_base}
                             "XDK_ZLIB_BUILD={${_values}}")
  target_link_libraries(${_target} PRIVATE any360_xdk)
  target_compile_options(${_target} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter -Wno-unused-function)
  add_test(NAME ${_target} COMMAND ${_target} ${_image})
endforeach()
if(Python3_Interpreter_FOUND)
  add_test(NAME tools_xaudio_bindings_tests
           COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_xaudio_bindings.py --titles)
  any360_parallel_tests(tools_xaudio_bindings_tests)
  # The vmaddfp form header built for real on copies of two titles' generated ramps: a regeneration taken at the next
  # build, a body of both forms or none stopping the build with the title's name.
  add_test(NAME tools_vmaddfp_form_build_tests
           COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_vmaddfp_form_build.py
                   ${CMAKE_COMMAND} ${CMAKE_MAKE_PROGRAM} ${CMAKE_CURRENT_BINARY_DIR}/vmaddfp_form_build)
  any360_parallel_tests(tools_vmaddfp_form_build_tests)
  set_tests_properties(tools_vmaddfp_form_build_tests PROPERTIES PROCESSORS 2)
  set_tests_properties(tools_vmaddfp_form_build_tests PROPERTIES SKIP_RETURN_CODE 77)
  # A title's XAudio bindings checked against its generated code's vmaddfp in its build (any360_check_xaudio_binds).
  add_test(NAME tools_xaudio_check_build_tests
           COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/test_xaudio_check_build.py
                   ${CMAKE_COMMAND} ${CMAKE_MAKE_PROGRAM} ${CMAKE_CURRENT_BINARY_DIR}/xaudio_check_build)
  any360_parallel_tests(tools_xaudio_check_build_tests)
  set_tests_properties(tools_xaudio_check_build_tests PROPERTIES PROCESSORS 2)
endif()
# The D3D binders' natives on Crackdown's and Mirror's Edge's layouts against those titles' own functions (their
# recompiled statements made into models by tools/ppc_model.py into the build folder): the end-to-end test of the
# binder variants (Mirror's Edge's SetTexture frame and SetStreamSource without its offset) and the original side of
# their benchmark (xdk_d3d_binder_variants_tests --bench).
set(XDK_BINDER_OUT ${CMAKE_CURRENT_BINARY_DIR}/d3d_binder_originals)
set(XDK_BINDER_HEADERS)
set(XDK_BINDER_INCLUDES)
foreach(_binder "crackdown|826C3440|826AF038 826B1D30 826B1180 826B1308"
                "mirrorsedge|828030F8|828127E0 82802790 82801BF0 82801D98")
  string(REPLACE "|" ";" _binder "${_binder}")
  list(GET _binder 0 _title)
  list(GET _binder 1 _full)
  list(GET _binder 2 _roots)
  separate_arguments(_roots)
  set(_pipeline ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${_title}/pipeline.json)
  if(NOT Python3_Interpreter_FOUND OR NOT EXISTS ${_pipeline})
    continue()
  endif()
  file(READ ${_pipeline} _json)
  string(JSON _generated ERROR_VARIABLE _no_generated GET "${_json}" generated)
  if(_no_generated OR NOT EXISTS ${_generated})
    continue()
  endif()
  file(GLOB _sources CONFIGURE_DEPENDS ${_generated}/*_recomp.*.cpp)
  add_custom_command(
    OUTPUT ${XDK_BINDER_OUT}/d3d_binders_${_title}.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${XDK_BINDER_OUT}
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py --external ${_full} ${_generated}
            d3d_binders_${_title} ${XDK_BINDER_OUT}/d3d_binders_${_title}.h ${_roots}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${_pipeline} ${_sources}
    VERBATIM)
  list(APPEND XDK_BINDER_HEADERS ${XDK_BINDER_OUT}/d3d_binders_${_title}.h)
  string(APPEND XDK_BINDER_INCLUDES "#include \"d3d_binders_${_title}.h\"\n")
endforeach()
list(LENGTH XDK_BINDER_HEADERS _binder_count)
if(_binder_count EQUAL 2)
  file(WRITE ${XDK_BINDER_OUT}/d3d_binder_originals.h.in "#pragma once\n${XDK_BINDER_INCLUDES}")
  configure_file(${XDK_BINDER_OUT}/d3d_binder_originals.h.in ${XDK_BINDER_OUT}/d3d_binder_originals.h COPYONLY)
  add_executable(xdk_d3d_binder_variants_tests tests/xdk_d3d_binder_variants_tests.cpp ${XDK_BINDER_HEADERS})
  target_include_directories(xdk_d3d_binder_variants_tests PRIVATE ${XDK_BINDER_OUT})
  target_link_libraries(xdk_d3d_binder_variants_tests PRIVATE any360_xdk)
  target_compile_options(xdk_d3d_binder_variants_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter)
  add_test(NAME xdk_d3d_binder_variants_tests COMMAND xdk_d3d_binder_variants_tests)
endif()
add_executable(xdk_xapi_bench tests/xdk_xapi_bench.cpp)
target_link_libraries(xdk_xapi_bench PRIVATE any360_xdk)
target_compile_options(xdk_xapi_bench PRIVATE -Wall -Wextra)
add_executable(xdk_d3d_bench tests/xdk_d3d_bench.cpp)
target_link_libraries(xdk_d3d_bench PRIVATE any360_xdk)
target_compile_options(xdk_d3d_bench PRIVATE -Wall -Wextra)
add_executable(xdk_limit_bench tests/xdk_limit_bench.cpp)
target_link_libraries(xdk_limit_bench PRIVATE any360_xdk)
target_compile_options(xdk_limit_bench PRIVATE -Wall -Wextra)
add_executable(xdk_crt_math_bench tests/xdk_crt_math_bench.cpp)
target_link_libraries(xdk_crt_math_bench PRIVATE any360_xdk)
target_compile_options(xdk_crt_math_bench PRIVATE -Wall -Wextra)
add_executable(xdk_xaudio_reverb_bench tests/xdk_xaudio_reverb_bench.cpp)
target_link_libraries(xdk_xaudio_reverb_bench PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_reverb_bench PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter)

add_executable(xdk_libpng_bench tests/xdk_libpng_bench.cpp)
target_link_libraries(xdk_libpng_bench PRIVATE any360_xdk)
target_compile_options(xdk_libpng_bench PRIVATE -Wall -Wextra)

add_executable(xdk_zlib_bench tests/xdk_zlib_bench.cpp)
target_link_libraries(xdk_zlib_bench PRIVATE any360_xdk)
target_compile_options(xdk_zlib_bench PRIVATE -Wall -Wextra)

add_executable(xdk_xaudio_bench tests/xdk_xaudio_bench.cpp)
target_link_libraries(xdk_xaudio_bench PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_bench PRIVATE -Wall -Wextra)
