# The class of the tests a directory registers, set beside add_test (layer/sys/test.ps1 -Part, suite_coverage.ps1):
#   gpu       opens a graphics card. Runs in the part that holds the card's lock.
#   cpu       opens no card, though its program carries the Vulkan (or Direct3D) loader's name. Runs without a lock.
#   parallel  writes no file, port or lock another test uses and checks no time: runs beside the others (ctest -j).
# A test with neither gpu nor cpu is a cpu test, and test.ps1 fails when its program names a graphics loader.
function(any360_gpu_tests)
  set_property(TEST ${ARGN} APPEND PROPERTY LABELS gpu)
endfunction()
function(any360_cpu_tests)
  set_property(TEST ${ARGN} APPEND PROPERTY LABELS cpu)
endfunction()
function(any360_parallel_tests)
  set_property(TEST ${ARGN} APPEND PROPERTY LABELS parallel)
endfunction()
