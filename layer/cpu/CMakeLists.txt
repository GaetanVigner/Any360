# any360::cpu: the translator of a title's PowerPC code from the XEX's words (tools/ppc_translate.py) and its tests.
# cpu_isa_tests: each instruction case against the ISA. cpu_e2e_tests / cpu_e2e_bench: a title's functions as Any360
# translates them against the reference runtime's, when that title's files are on this machine (docs/CPU.md). Built with
# SSE4.1, as the titles' recompiled code is.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(ANY360_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
file(GLOB CPU_TRANSLATOR CONFIGURE_DEPENDS ${ANY360_ROOT}/tools/ppc/*.py ${ANY360_ROOT}/tools/ppc/xenon_words.json)
set(ANY360_CPU_TRANSLATOR ${ANY360_ROOT}/tools/ppc_translate.py ${CPU_TRANSLATOR} CACHE INTERNAL "")
set(CPU_GENERATED ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${CPU_GENERATED})

add_custom_command(
  OUTPUT ${CPU_GENERATED}/cpu_isa_cases.h
  COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/ppc_translate.py --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
          --namespace any360::cpu::translated::isa --out ${CPU_GENERATED}/cpu_isa_cases.h
  DEPENDS ${ANY360_CPU_TRANSLATOR} ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
  VERBATIM)

set(CPU_TEST_OPTIONS -msse4.1 -Wall -Wextra -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-parameter)

# The halfword shifts in ppc_half_shift.h's form and in ppc_vector_integer.h's: each against one model, and against
# each other.
add_executable(cpu_half_shift_tests tests/cpu_half_shift_tests.cpp)
add_executable(cpu_half_shift_vector_tests tests/cpu_half_shift_tests.cpp)
target_compile_definitions(cpu_half_shift_vector_tests PRIVATE ANY360_TEST_PPC_VECTOR_AVX2)
add_executable(cpu_half_shift_compare_tests tests/cpu_half_shift_compare_tests.cpp)
foreach(test cpu_half_shift_tests cpu_half_shift_vector_tests cpu_half_shift_compare_tests)
  target_link_libraries(${test} PRIVATE any360_xdk)
  target_compile_options(${test} PRIVATE ${CPU_TEST_OPTIONS})
  add_test(NAME ${test} COMMAND ${test})
endforeach()

add_custom_command(
  OUTPUT ${CPU_GENERATED}/cpu_no_byte_count_cases.h
  COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/ppc_translate.py --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/no_byte_count_cases.txt
          --bench-cases --whole-title --namespace any360::cpu::translated::no_byte_count --out ${CPU_GENERATED}/cpu_no_byte_count_cases.h
  DEPENDS ${ANY360_CPU_TRANSLATOR} ${CMAKE_CURRENT_SOURCE_DIR}/tests/no_byte_count_cases.txt
  VERBATIM)
add_executable(cpu_no_byte_count_tests tests/cpu_no_byte_count_tests.cpp ${CPU_GENERATED}/cpu_no_byte_count_cases.h)
target_include_directories(cpu_no_byte_count_tests PRIVATE ${CPU_GENERATED} tests)
target_link_libraries(cpu_no_byte_count_tests PRIVATE any360_xdk)
target_compile_options(cpu_no_byte_count_tests PRIVATE ${CPU_TEST_OPTIONS})
add_test(NAME cpu_no_byte_count_tests COMMAND cpu_no_byte_count_tests)

add_executable(cpu_isa_tests tests/cpu_isa_tests.cpp ${CPU_GENERATED}/cpu_isa_cases.h)
target_include_directories(cpu_isa_tests PRIVATE ${CPU_GENERATED} tests)
target_link_libraries(cpu_isa_tests PRIVATE any360_xdk)
target_compile_options(cpu_isa_tests PRIVATE ${CPU_TEST_OPTIONS})
add_test(NAME cpu_isa_tests COMMAND cpu_isa_tests)
any360_parallel_tests(cpu_isa_tests)
# The same tests with the translated code on the runtime's context (PPCContext, from the reference SDK's headers), as
# a title binds it (tests/cpu_bridge.h): the instruction cases also with volatile memory accesses (the e2e functions
# without, NOTES of docs/perf/archive/2026-12-01-cpu-binding-1).
if(ANY360_REFERENCE_SDK)
  add_executable(cpu_isa_tests_rex tests/cpu_isa_tests.cpp ${CPU_GENERATED}/cpu_isa_cases.h)
  target_include_directories(cpu_isa_tests_rex PRIVATE ${CPU_GENERATED} tests)
  target_include_directories(cpu_isa_tests_rex SYSTEM PRIVATE "${ANY360_REFERENCE_SDK}/include")
  target_compile_definitions(cpu_isa_tests_rex PRIVATE ANY360_CPU_TEST_REX ANY360_CPU_VOLATILE_MEMORY)
  target_link_libraries(cpu_isa_tests_rex PRIVATE any360_xdk)
  target_compile_options(cpu_isa_tests_rex PRIVATE ${CPU_TEST_OPTIONS})
  add_test(NAME cpu_isa_tests_rex COMMAND cpu_isa_tests_rex)
  any360_parallel_tests(cpu_isa_tests_rex)
  # cpu_scalar_bench: each floating-point instruction in blocks, ReXGlue's statements against the translation (built
  # like the titles' code, and for the host's FMA unit) and the host's floor; cpu_scalar_fma_tests: the fused
  # operations' two builds bit for bit; cpu_scalar_exact_tests: the translation against ReXGlue's statements bit
  # for bit. tools/scalar_bench.py writes the blocks and one table a compilation unit, each with its flags, and checks
  # the translation's statements are ReXGlue's.
  set(SCALAR_UNITS reference translated translated_fma floor floor_fma)
  set(SCALAR_OUTPUTS ${CPU_GENERATED}/cpu_scalar_tables.h)
  foreach(unit ${SCALAR_UNITS})
    list(APPEND SCALAR_OUTPUTS ${CPU_GENERATED}/cpu_scalar_table_${unit}.cpp)
  endforeach()
  add_custom_command(
    OUTPUT ${SCALAR_OUTPUTS} ${CPU_GENERATED}/cpu_scalar_reference.h ${CPU_GENERATED}/cpu_scalar_translated.h
           ${CPU_GENERATED}/cpu_scalar_translated_fma.h ${CPU_GENERATED}/cpu_scalar_floor.h
    COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/scalar_bench.py --out ${CPU_GENERATED}
    DEPENDS ${ANY360_ROOT}/tools/scalar_bench.py ${ANY360_CPU_TRANSLATOR}
    VERBATIM)
  add_library(cpu_scalar_tables STATIC ${SCALAR_OUTPUTS})
  target_include_directories(cpu_scalar_tables PUBLIC ${CPU_GENERATED} tests)
  target_include_directories(cpu_scalar_tables SYSTEM PUBLIC "${ANY360_REFERENCE_SDK}/include")
  target_link_libraries(cpu_scalar_tables PUBLIC any360_xdk)
  target_compile_options(cpu_scalar_tables PRIVATE ${CPU_TEST_OPTIONS})
  set_source_files_properties(${CPU_GENERATED}/cpu_scalar_table_translated_fma.cpp
                              ${CPU_GENERATED}/cpu_scalar_table_floor_fma.cpp
                              PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
  add_executable(cpu_scalar_bench tests/cpu_scalar_bench.cpp)
  target_link_libraries(cpu_scalar_bench PRIVATE cpu_scalar_tables)
  target_compile_options(cpu_scalar_bench PRIVATE ${CPU_TEST_OPTIONS})
  add_executable(cpu_scalar_fma_tests tests/cpu_scalar_fma_tests.cpp)
  target_link_libraries(cpu_scalar_fma_tests PRIVATE cpu_scalar_tables)
  target_compile_options(cpu_scalar_fma_tests PRIVATE ${CPU_TEST_OPTIONS} -mxsave)
  add_test(NAME cpu_scalar_fma_tests COMMAND cpu_scalar_fma_tests)
  any360_parallel_tests(cpu_scalar_fma_tests)
  add_executable(cpu_scalar_exact_tests tests/cpu_scalar_exact_tests.cpp)
  target_link_libraries(cpu_scalar_exact_tests PRIVATE cpu_scalar_tables)
  target_compile_options(cpu_scalar_exact_tests PRIVATE ${CPU_TEST_OPTIONS})
  add_test(NAME cpu_scalar_exact_tests COMMAND cpu_scalar_exact_tests)
  any360_parallel_tests(cpu_scalar_exact_tests)
  # The FMA blocks are built target("fma") with internal linkage: no function with VEX code may be one the linker
  # could keep for the baseline units.
  get_filename_component(SCALAR_LLVM "${CMAKE_CXX_COMPILER}" DIRECTORY)
  add_test(NAME cpu_scalar_vex_isolation
           COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/check_vex_isolation.py --llvm ${SCALAR_LLVM}
                   $<TARGET_OBJECTS:cpu_scalar_tables>)
endif()
# vmx_float_reference_tests: the console's VMX floating-point rules (tests/vmx_float_reference.h, docs/VMX_FLOAT.md) on
# hand-computed cases.
add_executable(vmx_float_reference_tests tests/vmx_float_reference_tests.cpp)
target_include_directories(vmx_float_reference_tests PRIVATE tests)
target_compile_options(vmx_float_reference_tests PRIVATE ${CPU_TEST_OPTIONS})
add_test(NAME vmx_float_reference_tests COMMAND vmx_float_reference_tests)
# vrsqrtefp_tests: the four elements at once against one at a time, on all 2^32 inputs.
add_executable(vrsqrtefp_tests tests/vrsqrtefp_tests.cpp)
target_link_libraries(vrsqrtefp_tests PRIVATE any360_xdk)
target_compile_options(vrsqrtefp_tests PRIVATE -O2 -Wall -Wextra)
add_test(NAME vrsqrtefp_tests COMMAND vrsqrtefp_tests)

# cpu_instruction_tests, cpu_instruction_bench: each instruction the titles use as ReXGlue writes it, as Any360
# translates it and by hand (tools/instruction_bench.py), built for x86-64-v3 as the titles' translated code is.
if(ANY360_REFERENCE_SDK AND WIN32)
  set(INSTRUCTION_OUTPUTS ${CPU_GENERATED}/cpu_instruction_tables.h)
  foreach(form rexglue any360 hand)
    list(APPEND INSTRUCTION_OUTPUTS ${CPU_GENERATED}/cpu_instruction_${form}.cpp)
  endforeach()
  add_custom_command(
    OUTPUT ${INSTRUCTION_OUTPUTS}
    COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/instruction_bench.py --out ${CPU_GENERATED}
    DEPENDS ${ANY360_ROOT}/tools/instruction_bench.py ${ANY360_CPU_TRANSLATOR}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/rexglue_statements.json ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_differences.json
    VERBATIM)
  add_library(cpu_instruction_forms OBJECT ${INSTRUCTION_OUTPUTS})
  add_executable(cpu_instruction_tests tests/cpu_instruction_tests.cpp)
  add_executable(cpu_instruction_bench tests/cpu_instruction_bench.cpp)
  foreach(target cpu_instruction_forms cpu_instruction_tests cpu_instruction_bench)
    target_include_directories(${target} PRIVATE ${CPU_GENERATED} tests)
    target_include_directories(${target} SYSTEM PRIVATE "${ANY360_REFERENCE_SDK}/include")
    target_link_libraries(${target} PRIVATE any360_xdk)
    target_compile_options(${target} PRIVATE -march=x86-64-v3 -ffp-contract=off -Wall -Wextra -Wno-unused-parameter
                           -Wno-unused-but-set-variable -Wno-unused-function)
    if(NOT target STREQUAL cpu_instruction_forms)
      add_dependencies(${target} cpu_instruction_forms)
      target_link_libraries(${target} PRIVATE cpu_instruction_forms)
    endif()
  endforeach()
  add_test(NAME cpu_instruction_tests COMMAND cpu_instruction_tests)
  any360_parallel_tests(cpu_instruction_tests)
endif()
add_test(NAME tools_cpu_e2e_tests COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/test_cpu_e2e.py)
any360_parallel_tests(tools_cpu_e2e_tests)
add_test(NAME tools_cpu_e2e_parts_tests COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/test_cpu_e2e_parts.py)
any360_parallel_tests(tools_cpu_e2e_parts_tests)
add_test(NAME tools_cpu_reservation_list_tests COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/test_cpu_reservation_list.py)
any360_parallel_tests(tools_cpu_reservation_list_tests)
add_test(NAME tools_vector_alias_tests COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/test_vector_alias_check.py)
any360_parallel_tests(tools_vector_alias_tests)
add_test(NAME sdk_series_tests COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/test_sdk_series.py)
any360_parallel_tests(sdk_series_tests)
set_tests_properties(sdk_series_tests PROPERTIES ENVIRONMENT "ANY360_CXX=${CMAKE_CXX_COMPILER}")

add_custom_command(
  OUTPUT ${CPU_GENERATED}/cpu_reservation_locked.h
  COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/ppc_translate.py --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
          --keep-global-lock --namespace any360::cpu::translated::isa_locked --out ${CPU_GENERATED}/cpu_reservation_locked.h
  DEPENDS ${ANY360_CPU_TRANSLATOR} ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
  VERBATIM)
add_custom_command(
  OUTPUT ${CPU_GENERATED}/cpu_reservation_unchecked.h
  COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/ppc_translate.py --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
          --rexglue-rules --namespace any360::cpu::translated::isa_unchecked --out ${CPU_GENERATED}/cpu_reservation_unchecked.h
  DEPENDS ${ANY360_CPU_TRANSLATOR} ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
  VERBATIM)
add_executable(cpu_reservation_bench tests/cpu_reservation_bench.cpp ${CPU_GENERATED}/cpu_isa_cases.h
               ${CPU_GENERATED}/cpu_reservation_locked.h ${CPU_GENERATED}/cpu_reservation_unchecked.h)
add_executable(cpu_reservation_tests tests/cpu_reservation_tests.cpp ${CPU_GENERATED}/cpu_isa_cases.h)
target_include_directories(cpu_reservation_tests PRIVATE ${CPU_GENERATED} tests)
target_link_libraries(cpu_reservation_tests PRIVATE any360_xdk)
target_compile_options(cpu_reservation_tests PRIVATE ${CPU_TEST_OPTIONS})
add_test(NAME cpu_reservation_tests COMMAND cpu_reservation_tests)
target_include_directories(cpu_reservation_bench PRIVATE ${CPU_GENERATED} tests)
target_link_libraries(cpu_reservation_bench PRIVATE any360_xdk)
target_compile_options(cpu_reservation_bench PRIVATE ${CPU_TEST_OPTIONS})
add_custom_command(
  OUTPUT ${CPU_GENERATED}/cpu_lock_wait_rexglue.h
  COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/ppc_translate.py --cases ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
          --keep-global-lock --rexglue-rules --namespace any360::cpu::translated::isa_locked
          --out ${CPU_GENERATED}/cpu_lock_wait_rexglue.h
  DEPENDS ${ANY360_CPU_TRANSLATOR} ${CMAKE_CURRENT_SOURCE_DIR}/tests/isa_cases.txt
  VERBATIM)
add_executable(cpu_global_lock_wait_tests tests/cpu_global_lock_wait_tests.cpp ${CPU_GENERATED}/cpu_isa_cases.h
               ${CPU_GENERATED}/cpu_lock_wait_rexglue.h)
target_include_directories(cpu_global_lock_wait_tests PRIVATE ${CPU_GENERATED} tests)
target_link_libraries(cpu_global_lock_wait_tests PRIVATE any360_xdk)
target_compile_options(cpu_global_lock_wait_tests PRIVATE ${CPU_TEST_OPTIONS})
add_test(NAME cpu_global_lock_wait_tests COMMAND cpu_global_lock_wait_tests)
# cpu_dispatch_bench: indirect-call dispatch (bctrl / bctr through ctr) against a table-only, a host-pointer and a direct
# call, on the titles' code layouts.
add_executable(cpu_dispatch_bench tests/cpu_dispatch_bench.cpp)
target_link_libraries(cpu_dispatch_bench PRIVATE any360_xdk)
target_compile_options(cpu_dispatch_bench PRIVATE ${CPU_TEST_OPTIONS})
# Binding (docs/CPU.md, "Binding"): a title's bind list of translated functions run in place of its recompiled ones.
# any360_cpu_bind (the target) gives a title's bind file its headers: any360/cpu/rexglue_bind.h (the runtime hooks on
# the title's runtime) and the import table (tools/cpu_imports.py). any360_cpu_bind(<target> TITLE <title> LIST
# <addresses file> PCH <the title's generated pch header>) (the function) adds that bind file to the title's target.
set(CPU_IMPORTS_TABLE ${CPU_GENERATED}/include/any360_cpu_imports_table.h)
add_custom_command(
  OUTPUT ${CPU_IMPORTS_TABLE}
  COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/cpu_imports.py --out ${CPU_IMPORTS_TABLE}
  DEPENDS ${ANY360_ROOT}/tools/cpu_imports.py ${ANY360_ROOT}/db/system_calls.json ${ANY360_ROOT}/layer/sys/ppc/exports.cpp
          ${ANY360_ROOT}/layer/sys/include/any360/sys/unknown_calls.inc
  VERBATIM)
add_custom_target(any360_cpu_imports_table DEPENDS ${CPU_IMPORTS_TABLE})
add_library(any360_cpu_bind INTERFACE)
target_include_directories(any360_cpu_bind INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CPU_GENERATED}/include
                           ${ANY360_ROOT}/layer/sys/include)
target_link_libraries(any360_cpu_bind INTERFACE any360_xdk)
add_dependencies(any360_cpu_bind any360_cpu_imports_table)
set(ANY360_CPU_TOOLS ${ANY360_ROOT}/tools CACHE INTERNAL "")
set(ANY360_CPU_PYTHON ${Python3_EXECUTABLE} CACHE INTERNAL "")
function(any360_cpu_bind target)
  cmake_parse_arguments(BIND "" "TITLE;LIST;PCH" "" ${ARGN})
  set(dir ${CMAKE_CURRENT_BINARY_DIR}/any360_cpu_bind_${target})
  add_custom_command(
    OUTPUT ${dir}/any360_cpu_bind.cpp ${dir}/any360_cpu_bound.h
    COMMAND ${ANY360_CPU_PYTHON} -I ${ANY360_CPU_TOOLS}/ppc_bind.py --title ${BIND_TITLE} --list ${BIND_LIST}
            --pch ${BIND_PCH} --out ${dir}
    DEPENDS ${BIND_LIST} ${ANY360_CPU_TOOLS}/ppc_bind.py ${ANY360_CPU_TRANSLATOR}
            ${ANY360_ROOT}/titles/${BIND_TITLE}/pipeline.json
    VERBATIM)
  target_sources(${target} PRIVATE ${dir}/any360_cpu_bind.cpp)
  target_include_directories(${target} PRIVATE ${dir})
  target_link_libraries(${target} PRIVATE any360_cpu_bind)
endfunction()


set(ANY360_CPU_E2E_TITLES "mirrorsedge;crackdown;codbo" CACHE STRING
    "The titles whose functions cpu_e2e_tests translates (titles/<title>/pipeline.json); the first one's targets are cpu_e2e_tests and cpu_e2e_bench, the others' cpu_e2e_tests_<title> and cpu_e2e_bench_<title>")
set(CPU_E2E_SHARDS 32)
set(CPU_E2E_PARTS 12)
set(CPU_E2E_PARTS_crackdown 40)

# The entries of one title's end-to-end executable: <name>, its plain states and the aimed ones of the functions that reserve,
# run at every landing (label e2e_landing); <name>_part_<k>, the plain and aimed states in CPU_E2E_PARTS (or CPU_E2E_PARTS_<title>) parts, and
# <name>_parts, that they add up, run when the translator or layer/cpu changes (label e2e_full).
function(any360_cpu_e2e_entries name title reserving)
  if(DEFINED CPU_E2E_PARTS_${title})
    set(CPU_E2E_PARTS ${CPU_E2E_PARTS_${title}})
  endif()
  if(reserving)
    add_test(NAME ${name} COMMAND ${name} 64 list=${reserving})
  else()
    add_test(NAME ${name} COMMAND ${name} 64 plain)
  endif()
  set_property(TEST ${name} APPEND PROPERTY LABELS e2e_landing)
  set(entries ${name})
  set(files "")
  math(EXPR last "${CPU_E2E_PARTS} - 1")
  foreach(k RANGE ${last})
    set(file ${CMAKE_CURRENT_BINARY_DIR}/${name}_part_${k}.txt)
    add_test(NAME ${name}_part_${k} COMMAND ${name} 64 part=${k}/${CPU_E2E_PARTS} counts=${file})
    set_property(TEST ${name}_part_${k} APPEND PROPERTY LABELS e2e_full)
    set_property(TEST ${name}_part_${k} PROPERTY FIXTURES_SETUP ${name}_fixture)
    list(APPEND entries ${name}_part_${k})
    list(APPEND files ${file})
  endforeach()
  add_test(NAME ${name}_parts COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/cpu_e2e_parts.py ${files})
  set_property(TEST ${name}_parts APPEND PROPERTY LABELS e2e_full)
  set_property(TEST ${name}_parts PROPERTY FIXTURES_REQUIRED ${name}_fixture)
  set_tests_properties(${entries} ${name}_parts PROPERTIES TIMEOUT 300)
  any360_parallel_tests(${entries} ${name}_parts)
endfunction()

set(CPU_E2E_FIRST ON)
foreach(title ${ANY360_CPU_E2E_TITLES})
  set(CPU_E2E_PIPELINE ${ANY360_ROOT}/titles/${title}/pipeline.json)
  set(CPU_E2E_FUNCTIONS ${ANY360_ROOT}/docs/data/functions-${title}.json)
  set(CPU_E2E_READY OFF)
  # docs/data is not kept in the repository: a checkout without the title's function table makes it from the
  # recompiled code.
  if(EXISTS ${CPU_E2E_PIPELINE} AND NOT EXISTS ${CPU_E2E_FUNCTIONS})
    file(READ ${CPU_E2E_PIPELINE} CPU_E2E_JSON)
    string(JSON CPU_E2E_SOURCE ERROR_VARIABLE CPU_E2E_NO_SOURCE GET "${CPU_E2E_JSON}" generated)
    if(NOT CPU_E2E_NO_SOURCE AND EXISTS ${CPU_E2E_SOURCE})
      file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/inventory/coverage)
      execute_process(COMMAND ${Python3_EXECUTABLE} -I ${ANY360_ROOT}/tools/inventory.py --name ${title}
                              --generated ${CPU_E2E_SOURCE} --out ${CMAKE_BINARY_DIR}/inventory
                      RESULT_VARIABLE CPU_E2E_INVENTORY)
      if(CPU_E2E_INVENTORY EQUAL 0)
        file(COPY ${CMAKE_BINARY_DIR}/inventory/data/functions-${title}.json DESTINATION ${ANY360_ROOT}/docs/data)
      endif()
    endif()
  endif()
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
    set(CPU_E2E_SHARD_SOURCES "")
    math(EXPR last "${CPU_E2E_SHARDS} - 1")
    foreach(k RANGE ${last})
      file(CONFIGURE OUTPUT ${out}/cpu_e2e_shard_${k}.cpp
           CONTENT "#define ANY360_CPU_E2E_SHARD_INDEX ${k}\n#include \"cpu_e2e_shard.h\"\n")
      list(APPEND CPU_E2E_SHARD_SOURCES ${out}/cpu_e2e_shard_${k}.cpp)
    endforeach()
    set(CPU_E2E_HEADERS ${out}/cpu_e2e_table.h ${out}/cpu_e2e_translated.h ${out}/cpu_e2e_reference.h
        ${out}/cpu_e2e_plain_table.h ${out}/cpu_e2e_plain_translated.h ${out}/cpu_e2e_plain_reference.h
        ${out}/cpu_e2e_blocks.h ${out}/cpu_e2e_bind_table.h ${out}/cpu_e2e_bind_translated.h
        ${out}/cpu_e2e_bind_plain_table.h ${out}/cpu_e2e_bind_plain_translated.h ${out}/cpu_e2e_bind_list.txt)
    add_custom_command(
      OUTPUT ${CPU_E2E_HEADERS}
      COMMAND Python3::Interpreter -I ${ANY360_ROOT}/tools/cpu_e2e.py --title ${title} --count 300 --shards ${CPU_E2E_SHARDS} --out ${out}
      DEPENDS ${ANY360_ROOT}/tools/cpu_e2e.py ${ANY360_CPU_TRANSLATOR} ${ANY360_ROOT}/tools/ppc_model.py
              ${CPU_E2E_PIPELINE} ${CPU_E2E_FUNCTIONS} ${CPU_E2E_IMAGE} ${CPU_E2E_XEX} ${ANY360_ROOT}/db/system_calls.json
      VERBATIM)
    foreach(kind cpu_e2e_tests cpu_e2e_bench)
      add_executable(${kind}${suffix} tests/${kind}.cpp ${CPU_E2E_HEADERS} ${CPU_E2E_SHARD_SOURCES})
      target_compile_definitions(${kind}${suffix} PRIVATE ANY360_CPU_E2E_SHARDS
                                 $<$<STREQUAL:${kind},cpu_e2e_bench>:ANY360_CPU_E2E_SHARD_PLAIN>)
      target_include_directories(${kind}${suffix} PRIVATE ${out} tests)
      target_link_libraries(${kind}${suffix} PRIVATE any360_xdk)
      target_compile_options(${kind}${suffix} PRIVATE ${CPU_TEST_OPTIONS})
    endforeach()
    set(reserving "")
    if(EXISTS ${ANY360_ROOT}/titles/${title}/cpu_reservation.txt)
      set(reserving ${ANY360_ROOT}/titles/${title}/cpu_reservation.txt)
    endif()
    any360_cpu_e2e_entries(cpu_e2e_tests${suffix} ${title} "${reserving}")
    if(NOT CPU_E2E_FIRST AND reserving)
      add_executable(cpu_bind_tests${suffix} tests/cpu_bind_tests.cpp ${CPU_E2E_HEADERS} ${CPU_E2E_SHARD_SOURCES})
      target_compile_definitions(cpu_bind_tests${suffix} PRIVATE ANY360_CPU_E2E_SHARD_BIND ANY360_CPU_E2E_SHARDS)
      target_include_directories(cpu_bind_tests${suffix} PRIVATE ${out} tests)
      target_link_libraries(cpu_bind_tests${suffix} PRIVATE any360_xdk)
      target_compile_options(cpu_bind_tests${suffix} PRIVATE ${CPU_TEST_OPTIONS})
      add_test(NAME cpu_bind_tests${suffix} COMMAND cpu_bind_tests${suffix})
      set_property(TEST cpu_bind_tests${suffix} APPEND PROPERTY LABELS e2e_landing e2e_full)
      set_tests_properties(cpu_bind_tests${suffix} PROPERTIES TIMEOUT 300)
      any360_parallel_tests(cpu_bind_tests${suffix})
    endif()
    if(CPU_E2E_FIRST)
      add_executable(cpu_bind_tests tests/cpu_bind_tests.cpp ${CPU_E2E_HEADERS} ${CPU_E2E_SHARD_SOURCES})
      add_executable(cpu_bind_bench tests/cpu_e2e_bench.cpp ${CPU_E2E_HEADERS} ${CPU_E2E_SHARD_SOURCES})
      target_compile_definitions(cpu_bind_tests PRIVATE ANY360_CPU_E2E_SHARD_BIND)
      target_compile_definitions(cpu_bind_bench PRIVATE ANY360_CPU_E2E_BIND ANY360_CPU_E2E_SHARD_PLAIN)
      foreach(kind cpu_bind_tests cpu_bind_bench)
        target_compile_definitions(${kind} PRIVATE ANY360_CPU_E2E_SHARDS)
        target_include_directories(${kind} PRIVATE ${out} tests)
        target_link_libraries(${kind} PRIVATE any360_xdk)
        target_compile_options(${kind} PRIVATE ${CPU_TEST_OPTIONS})
      endforeach()
      add_test(NAME cpu_bind_tests COMMAND cpu_bind_tests)
      set_property(TEST cpu_bind_tests APPEND PROPERTY LABELS e2e_landing e2e_full)
      set_tests_properties(cpu_bind_tests PROPERTIES TIMEOUT 300)
      any360_parallel_tests(cpu_bind_tests)
    endif()
    if((CPU_E2E_FIRST OR reserving) AND ANY360_REFERENCE_SDK AND EXISTS ${CPU_E2E_SOURCE}/${title}_pch.h)
      # The e2e set's bind list, and the title's functions that reserve (titles/<title>/cpu_reservation.txt), each as a
      # title's bind file compiled against the title's own generated header and the runtime's: the overrides, the
      # translations on PPCContext and every hook on the runtime's macros.
      set(compiled cpu_bind_compile${suffix} ${out}/cpu_e2e_bind_list.txt)
      if(EXISTS ${ANY360_ROOT}/titles/${title}/cpu_reservation.txt)
        list(APPEND compiled cpu_reservation_compile${suffix} ${ANY360_ROOT}/titles/${title}/cpu_reservation.txt)
      endif()
      while(compiled)
        list(POP_FRONT compiled check bind_list)
        add_library(${check} OBJECT)
        target_include_directories(${check} PRIVATE ${CPU_E2E_SOURCE})
        target_include_directories(${check} SYSTEM PRIVATE "${ANY360_REFERENCE_SDK}/include"
                                   "${ANY360_REFERENCE_SDK}/include/dxc")
        target_compile_definitions(${check} PRIVATE NOMINMAX REX_HAS_D3D12=1 SPDLOG_COMPILED_LIB SPDLOG_FMT_EXTERNAL
                                   WIN32_LEAN_AND_MEAN)
        target_compile_options(${check} PRIVATE -march=x86-64-v3)
        any360_cpu_bind(${check} TITLE ${title} LIST ${bind_list} PCH ${title}_pch.h)
      endwhile()
    endif()
    if(CPU_E2E_FIRST AND ANY360_REFERENCE_SDK)
      add_executable(cpu_e2e_tests_rex tests/cpu_e2e_tests.cpp ${CPU_E2E_HEADERS} ${CPU_E2E_SHARD_SOURCES})
      target_include_directories(cpu_e2e_tests_rex PRIVATE ${out} tests)
      target_include_directories(cpu_e2e_tests_rex SYSTEM PRIVATE "${ANY360_REFERENCE_SDK}/include")
      target_compile_definitions(cpu_e2e_tests_rex PRIVATE ANY360_CPU_TEST_REX ANY360_CPU_E2E_SHARDS)
      target_link_libraries(cpu_e2e_tests_rex PRIVATE any360_xdk)
      target_compile_options(cpu_e2e_tests_rex PRIVATE ${CPU_TEST_OPTIONS})
      any360_cpu_e2e_entries(cpu_e2e_tests_rex ${title} "${reserving}")
    endif()
  else()
    message(STATUS "any360 cpu: cpu_e2e_tests${suffix} not run: ${title} needs titles/${title}/pipeline.json's "
                   "image, generated and xex on this machine, and docs/data/functions-${title}.json (made from "
                   "generated; a failure above says why it was not)")
    add_test(NAME cpu_e2e_tests${suffix} COMMAND ${CMAKE_COMMAND} -E echo "no ${title} files on this machine")
    set_tests_properties(cpu_e2e_tests${suffix} PROPERTIES DISABLED TRUE)
    set_property(TEST cpu_e2e_tests${suffix} APPEND PROPERTY LABELS e2e_landing e2e_full)
  endif()
  set(CPU_E2E_FIRST OFF)
endforeach()

if(ANY360_REFERENCE_SDK AND WIN32)
  add_executable(cpu_imports_tests tests/cpu_imports_tests.cpp)
  target_link_libraries(cpu_imports_tests PRIVATE any360_cpu_bind any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                        "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
  target_compile_options(cpu_imports_tests PRIVATE ${CPU_TEST_OPTIONS})
  foreach(dll rexruntimerd.dll TracyClientrd.dll)
    add_custom_command(TARGET cpu_imports_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                       "${ANY360_REFERENCE_SDK}/bin/${dll}" "$<TARGET_FILE_DIR:cpu_imports_tests>")
  endforeach()
  add_test(NAME cpu_imports_tests COMMAND cpu_imports_tests)
endif()

# cpu_flow_bench: the translated branches, traps, mfmsr and mftb (tools/flow_bench.py).
if(ANY360_REFERENCE_SDK AND WIN32)
  add_custom_command(
    OUTPUT ${CPU_GENERATED}/cpu_flow_forms.h
    COMMAND Python3::Interpreter -I -B ${ANY360_ROOT}/tools/flow_bench.py --out ${CPU_GENERATED}
    DEPENDS ${ANY360_ROOT}/tools/flow_bench.py ${ANY360_CPU_TRANSLATOR}
    VERBATIM)
  add_executable(cpu_flow_bench tests/cpu_flow_bench.cpp ${CPU_GENERATED}/cpu_flow_forms.h)
  target_include_directories(cpu_flow_bench PRIVATE ${CPU_GENERATED} ${ANY360_ROOT}/layer/xdk/include)
  target_link_libraries(cpu_flow_bench PRIVATE any360_sys_ppc "${ANY360_REFERENCE_SDK}/lib/rexruntimerd.lib"
                        "${ANY360_REFERENCE_SDK}/lib/spdlogrd.lib" "${ANY360_REFERENCE_SDK}/lib/fmtrd.lib")
  target_compile_options(cpu_flow_bench PRIVATE -march=x86-64-v3 -ffp-contract=off -Wall -Wextra -Wno-unused-parameter
                         -Wno-tautological-compare -Wno-tautological-unsigned-zero-compare)
  foreach(dll rexruntimerd.dll TracyClientrd.dll)
    add_custom_command(TARGET cpu_flow_bench POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
                       "${ANY360_REFERENCE_SDK}/bin/${dll}" "$<TARGET_FILE_DIR:cpu_flow_bench>")
  endforeach()
endif()
