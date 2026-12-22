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
add_test(NAME xdk_crt_tests_sse COMMAND xdk_crt_tests)
set_tests_properties(xdk_crt_tests_sse PROPERTIES ENVIRONMENT ANY360_HOST_SIMD=sse)

add_executable(xdk_xapi_tests tests/xdk_xapi_tests.cpp)
target_link_libraries(xdk_xapi_tests PRIVATE any360_xdk)
target_compile_options(xdk_xapi_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_xapi_tests COMMAND xdk_xapi_tests)

add_executable(xdk_xaudio_tests tests/xdk_xaudio_tests.cpp)
target_link_libraries(xdk_xaudio_tests PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_xaudio_tests COMMAND xdk_xaudio_tests)

add_executable(xdk_xaudio_mix_tests tests/xdk_xaudio_mix_tests.cpp)
target_link_libraries(xdk_xaudio_mix_tests PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_mix_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_xaudio_mix_tests COMMAND xdk_xaudio_mix_tests)

add_executable(xdk_crt_math_tests tests/xdk_crt_math_tests.cpp)
target_link_libraries(xdk_crt_math_tests PRIVATE any360_xdk)
target_compile_options(xdk_crt_math_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_crt_math_tests COMMAND xdk_crt_math_tests)

# The reverb's model and native leaf are recompiled statements: labels and temporaries they do not all use.
add_executable(xdk_xaudio_reverb_tests tests/xdk_xaudio_reverb_tests.cpp)
target_link_libraries(xdk_xaudio_reverb_tests PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_reverb_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter)
add_test(NAME xdk_xaudio_reverb_tests COMMAND xdk_xaudio_reverb_tests)

# XAudio's I3DL2 reverb as C++ against Fable II's recompiled code (its model: recompiled statements).
add_executable(xdk_xaudio_i3dl2_tests tests/xdk_xaudio_i3dl2_tests.cpp)
target_link_libraries(xdk_xaudio_i3dl2_tests PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_i3dl2_tests PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter)
add_test(NAME xdk_xaudio_i3dl2_tests COMMAND xdk_xaudio_i3dl2_tests)
add_executable(xdk_xaudio_i3dl2_bench tests/xdk_xaudio_i3dl2_bench.cpp)
target_link_libraries(xdk_xaudio_i3dl2_bench PRIVATE any360_xdk)
target_compile_options(xdk_xaudio_i3dl2_bench PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter)

add_executable(xdk_libpng_tests tests/xdk_libpng_tests.cpp)
target_link_libraries(xdk_libpng_tests PRIVATE any360_xdk)
target_compile_options(xdk_libpng_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_libpng_tests COMMAND xdk_libpng_tests)

add_executable(xdk_zlib_tests tests/xdk_zlib_tests.cpp)
target_link_libraries(xdk_zlib_tests PRIVATE any360_xdk)
target_compile_options(xdk_zlib_tests PRIVATE -Wall -Wextra)
add_test(NAME xdk_zlib_tests COMMAND xdk_zlib_tests)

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
add_test(NAME xdk_d3d_state_tests COMMAND xdk_d3d_state_tests)

# Not tests: they print timings (xdk_crt_bench [repeats], xdk_xapi_bench [repeats]).
add_executable(xdk_crt_bench tests/xdk_crt_bench.cpp)
target_link_libraries(xdk_crt_bench PRIVATE any360_xdk)
target_compile_options(xdk_crt_bench PRIVATE -Wall -Wextra)
# xdk_crt_limit_bench <image.bin> [repeats]: the C runtime's natives against a title's recompiled functions (models
# made by tools/crt_reference_models.py into the build folder) and against the host's call and bandwidth floors.
# Crackdown's (xdk_crt_limit_bench) has most of them; another title's (xdk_crt_limit_bench_<title>) has the builds
# Crackdown does not have.
find_package(Python3 QUIET COMPONENTS Interpreter)
foreach(XDK_CRT_REF_TITLE crackdown mirrorsedge simpsons codbo)
  set(XDK_CRT_REF_PIPELINE ${CMAKE_CURRENT_SOURCE_DIR}/../../titles/${XDK_CRT_REF_TITLE}/pipeline.json)
  if(NOT Python3_Interpreter_FOUND OR NOT EXISTS ${XDK_CRT_REF_PIPELINE})
    continue()
  endif()
  file(READ ${XDK_CRT_REF_PIPELINE} XDK_CRT_REF_JSON)
  string(JSON XDK_CRT_REF_SOURCE ERROR_VARIABLE XDK_CRT_REF_NO_SOURCE GET "${XDK_CRT_REF_JSON}" generated)
  if(XDK_CRT_REF_NO_SOURCE OR NOT EXISTS ${XDK_CRT_REF_SOURCE})
    continue()
  endif()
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
            ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/xdk_crt.py ${CMAKE_CURRENT_SOURCE_DIR}/../../db/xdk.json ${XDK_CRT_REF_PIPELINE}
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
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/ppc_model.py ${XDK_CRT_REF_PIPELINE}
      VERBATIM)
    foreach(_mix xdk_xaudio_mix_original_tests xdk_xaudio_mix_bench)
      add_executable(${_mix} tests/${_mix}.cpp ${XDK_MIX_ORIGINAL_OUT}/xaudio_mix_original.h)
      target_include_directories(${_mix} PRIVATE ${XDK_MIX_ORIGINAL_OUT})
      target_link_libraries(${_mix} PRIVATE any360_xdk)
      target_compile_options(${_mix} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                             -Wno-unused-but-set-variable -Wno-unused-parameter)
    endforeach()
    add_test(NAME xdk_xaudio_mix_original_tests COMMAND xdk_xaudio_mix_original_tests)
  endif()
endforeach()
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
