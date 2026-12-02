# any360::cpu: the translator of a title's PowerPC code from the XEX's words (tools/ppc_translate.py) and its tests.
# cpu_isa_tests: each instruction case against the ISA. cpu_e2e_tests / cpu_e2e_bench: a title's functions as Any360
# translates them against the reference runtime's, when that title's files are on this machine (docs/CPU.md). Built with
# SSE4.1, as the titles' recompiled code is.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(ANY360_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(CPU_GENERATED ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${CPU_GENERATED})

add_custom_command(
  OUTPUT ${CPU_GENERATED}/cpu_isa_cases.h
  COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/ppc_translate.py --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
          --namespace any360::cpu::translated::isa --out ${CPU_GENERATED}/cpu_isa_cases.h
  DEPENDS ${ANY360_ROOT}/tools/ppc_translate.py ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
  VERBATIM)

set(CPU_TEST_OPTIONS -msse4.1 -Wall -Wextra -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter)

add_executable(cpu_isa_tests tests/cpu_isa_tests.cpp ${CPU_GENERATED}/cpu_isa_cases.h)
target_include_directories(cpu_isa_tests PRIVATE ${CPU_GENERATED} tests)
target_link_libraries(cpu_isa_tests PRIVATE any360_xdk)
target_compile_options(cpu_isa_tests PRIVATE ${CPU_TEST_OPTIONS})
add_test(NAME cpu_isa_tests COMMAND cpu_isa_tests)
add_test(NAME tools_cpu_e2e_tests COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/test_cpu_e2e.py)

add_custom_command(
  OUTPUT ${CPU_GENERATED}/cpu_reservation_locked.h
  COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/ppc_translate.py --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
          --keep-global-lock --namespace any360::cpu::translated::isa_locked --out ${CPU_GENERATED}/cpu_reservation_locked.h
  DEPENDS ${ANY360_ROOT}/tools/ppc_translate.py ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
  VERBATIM)
add_executable(cpu_reservation_bench tests/cpu_reservation_bench.cpp ${CPU_GENERATED}/cpu_isa_cases.h
               ${CPU_GENERATED}/cpu_reservation_locked.h)
target_include_directories(cpu_reservation_bench PRIVATE ${CPU_GENERATED} tests)
target_link_libraries(cpu_reservation_bench PRIVATE any360_xdk)
target_compile_options(cpu_reservation_bench PRIVATE ${CPU_TEST_OPTIONS})

set(ANY360_CPU_E2E_TITLES "mirrorsedge;crackdown" CACHE STRING
    "The titles whose functions cpu_e2e_tests translates (titles/<title>/pipeline.json); the first one's targets are cpu_e2e_tests and cpu_e2e_bench, the others' cpu_e2e_tests_<title> and cpu_e2e_bench_<title>")
set(CPU_E2E_FIRST ON)
foreach(title ${ANY360_CPU_E2E_TITLES})
  set(CPU_E2E_PIPELINE ${ANY360_ROOT}/titles/${title}/pipeline.json)
  set(CPU_E2E_FUNCTIONS ${ANY360_ROOT}/docs/data/functions-${title}.json)
  set(CPU_E2E_READY OFF)
  if(EXISTS ${CPU_E2E_PIPELINE} AND EXISTS ${CPU_E2E_FUNCTIONS})
    file(READ ${CPU_E2E_PIPELINE} CPU_E2E_JSON)
    string(JSON CPU_E2E_IMAGE ERROR_VARIABLE CPU_E2E_NO_IMAGE GET "${CPU_E2E_JSON}" image)
    string(JSON CPU_E2E_SOURCE ERROR_VARIABLE CPU_E2E_NO_SOURCE GET "${CPU_E2E_JSON}" generated)
    string(JSON CPU_E2E_XEX ERROR_VARIABLE CPU_E2E_NO_XEX GET "${CPU_E2E_JSON}" xex)
    if(NOT CPU_E2E_NO_IMAGE AND NOT CPU_E2E_NO_SOURCE AND NOT CPU_E2E_NO_XEX AND EXISTS ${CPU_E2E_IMAGE}
       AND EXISTS ${CPU_E2E_SOURCE} AND EXISTS ${CPU_E2E_XEX})
      set(CPU_E2E_READY ON)
    endif()
  endif()
  if(CPU_E2E_FIRST)
    set(suffix "")
    set(out ${CPU_GENERATED})
  else()
    set(suffix "_${title}")
    set(out ${CPU_GENERATED}/${title})
  endif()
  if(CPU_E2E_READY)
    file(MAKE_DIRECTORY ${out})
    set(CPU_E2E_HEADERS ${out}/cpu_e2e_table.h ${out}/cpu_e2e_translated.h ${out}/cpu_e2e_reference.h
        ${out}/cpu_e2e_plain_table.h ${out}/cpu_e2e_plain_translated.h ${out}/cpu_e2e_plain_reference.h
        ${out}/cpu_e2e_blocks.h)
    add_custom_command(
      OUTPUT ${CPU_E2E_HEADERS}
      COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/cpu_e2e.py --title ${title} --count 300 --out ${out}
      DEPENDS ${ANY360_ROOT}/tools/cpu_e2e.py ${ANY360_ROOT}/tools/ppc_translate.py ${ANY360_ROOT}/tools/ppc_model.py
              ${CPU_E2E_PIPELINE} ${CPU_E2E_FUNCTIONS} ${CPU_E2E_IMAGE} ${CPU_E2E_XEX} ${ANY360_ROOT}/db/system_calls.json
      VERBATIM)
    foreach(kind cpu_e2e_tests cpu_e2e_bench)
      add_executable(${kind}${suffix} tests/${kind}.cpp ${CPU_E2E_HEADERS})
      target_include_directories(${kind}${suffix} PRIVATE ${out} tests)
      target_link_libraries(${kind}${suffix} PRIVATE any360_xdk)
      target_compile_options(${kind}${suffix} PRIVATE ${CPU_TEST_OPTIONS})
    endforeach()
    add_test(NAME cpu_e2e_tests${suffix} COMMAND cpu_e2e_tests${suffix})
    set_tests_properties(cpu_e2e_tests${suffix} PROPERTIES TIMEOUT 300)
  else()
    message(STATUS "any360 cpu: no ${title} files on this machine, cpu_e2e_tests${suffix} not built")
  endif()
  set(CPU_E2E_FIRST OFF)
endforeach()
