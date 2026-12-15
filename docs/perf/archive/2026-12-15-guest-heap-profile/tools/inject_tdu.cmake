function(heap_probe_add)
  target_sources(tdu PRIVATE "F:/Crackdown/scratch/fx-kernel/heap/probe/tdu_probe.cpp")
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL heap_probe_add)
