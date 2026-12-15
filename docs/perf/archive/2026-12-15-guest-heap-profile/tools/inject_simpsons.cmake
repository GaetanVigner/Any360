function(heap_probe_add)
  target_sources(simpsons PRIVATE "F:/Crackdown/scratch/fx-kernel/heap/probe/simpsons_probe.cpp")
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL heap_probe_add)
