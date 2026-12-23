# The Lionhead engine (layer/engines/lionhead/include/any360/engines/lionhead): its streaming decoder's Huffman block
# image decoders, with their reference model, tests and benchmark.
add_library(any360_engine_lionhead INTERFACE)
target_include_directories(any360_engine_lionhead INTERFACE include)
target_link_libraries(any360_engine_lionhead INTERFACE any360_xdk)

enable_testing()
add_executable(lionhead_huffman_image_tests tests/lionhead_huffman_image_tests.cpp)
target_link_libraries(lionhead_huffman_image_tests PRIVATE any360_engine_lionhead)
target_compile_options(lionhead_huffman_image_tests PRIVATE -Wall -Wextra)
add_test(NAME lionhead_huffman_image_tests COMMAND lionhead_huffman_image_tests)

# Each engine build at hand against a title's own recompiled code (lionhead_huffman_image_builds_tests_<title>,
# built where the title's generated code and image are): title, the colour and alpha decoders' addresses, then the
# build's globals (lionhead::HuffmanImageBuild: the heap's table word, the level tables' guard, the 64-, 256- and
# 16-byte level tables, the three alpha tables, the block kinds, the colour deltas). The model: the two decoders'
# recompiled statements (tools/ppc_model.py), the vectors' growths stubbed (the tests size the vectors).
# `bench` timings: lionhead_huffman_image_builds_tests_<title> <image> bench [runs].
set(LIONHEAD_HUFFMAN_BUILDS
    "fable2 82B8C1C8 82B8D010 0x83491BCC 0x834BEA44 0x83491F10 0x83491E10 0x83491F70 0x834BE188 0x83316898 0x833162E0 82B8FCA8 82B90080 82B90450")
find_package(Python3 QUIET COMPONENTS Interpreter)
foreach(_build ${LIONHEAD_HUFFMAN_BUILDS})
  string(REPLACE " " ";" _build "${_build}")
  list(GET _build 0 _title)
  list(GET _build 1 _dxt1)
  list(GET _build 2 _alpha)
  list(SUBLIST _build 3 8 _globals)
  list(SUBLIST _build 11 -1 _stubs)
  set(_json "")
  foreach(_config pipeline.json progress.json)
    set(_path ${CMAKE_CURRENT_SOURCE_DIR}/../../../titles/${_title}/${_config})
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
  set(_stub_args "")
  foreach(_stub ${_stubs})
    list(APPEND _stub_args --stub ${_stub})
  endforeach()
  file(GLOB _sources CONFIGURE_DEPENDS ${_generated}/*_recomp.*.cpp)
  set(_out ${CMAKE_CURRENT_BINARY_DIR}/lionhead_huffman_${_title})
  add_custom_command(
    OUTPUT ${_out}/lionhead_huffman_${_title}.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_out}
    COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py ${_stub_args} ${_generated}
            lionhead_huffman_${_title} ${_out}/lionhead_huffman_${_title}.h ${_dxt1} ${_alpha}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../../tools/ppc_model.py ${_sources}
    VERBATIM)
  set(_target lionhead_huffman_image_builds_tests_${_title})
  add_executable(${_target} tests/lionhead_huffman_image_builds_tests.cpp ${_out}/lionhead_huffman_${_title}.h)
  target_include_directories(${_target} PRIVATE ${_out} ${CMAKE_CURRENT_SOURCE_DIR}/../../xdk/tests)
  list(GET _globals 0 _g0)
  list(GET _globals 1 _g1)
  list(GET _globals 2 _g2)
  list(GET _globals 3 _g3)
  list(GET _globals 4 _g4)
  list(GET _globals 5 _g5)
  list(GET _globals 6 _g6)
  list(GET _globals 7 _g7)
  target_compile_definitions(${_target} PRIVATE LH_TITLE="${_title}" LH_MODEL_HEADER="lionhead_huffman_${_title}.h"
                             LH_MODEL_NS=lionhead_huffman_${_title} LH_DXT1_FUNCTION=sub_${_dxt1}
                             LH_ALPHA_FUNCTION=sub_${_alpha} LH_DXT1_NAME="${_dxt1}" LH_ALPHA_NAME="${_alpha}"
                             LH_HEAP_TABLE=${_g0}u LH_LEVELS_READY=${_g1}u LH_ALPHA_LEVELS=${_g2}u
                             LH_NIBBLE_LEVELS=${_g3}u LH_SMALL_LEVELS=${_g4}u LH_ALPHA_TABLES=${_g5}u
                             LH_BLOCK_KINDS=${_g6}u LH_COLOUR_DELTAS=${_g7}u)
  target_link_libraries(${_target} PRIVATE any360_engine_lionhead)
  target_compile_options(${_target} PRIVATE -Wall -Wextra -Wno-unused-label -Wno-unused-variable
                         -Wno-unused-but-set-variable -Wno-unused-parameter)
  add_test(NAME ${_target} COMMAND ${_target} ${_image})
endforeach()
