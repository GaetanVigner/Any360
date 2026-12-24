# any360_check_xaudio_binds(<title target> <title's generated folder>): stops the build when an XAudio binding of the
# target's sources (ANY360_XDK_BIND_XAUDIO_MIX, _MIX_RAMP, _I3DL2) names another vmaddfp form (kFused, kSplit) than its
# function's in the generated code, with the line to use (tools/xaudio_bindings.py --check-binds). Checked again when a
# source or a generated file changes. The any360_bind_<library> functions that take the generated folder call it; a
# second call on a target does nothing.
set(ANY360_XAUDIO_BINDINGS_TOOL "${CMAKE_CURRENT_LIST_DIR}/../../../../tools/xaudio_bindings.py" CACHE INTERNAL
    "tools/xaudio_bindings.py")
function(any360_check_xaudio_binds target generated)
  get_target_property(_checked ${target} ANY360_XAUDIO_BINDS_CHECKED)
  if(_checked)
    return()
  endif()
  set_target_properties(${target} PROPERTIES ANY360_XAUDIO_BINDS_CHECKED ON)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  get_filename_component(_tools "${ANY360_XAUDIO_BINDINGS_TOOL}" DIRECTORY)
  file(GLOB _generated CONFIGURE_DEPENDS "${generated}/*_recomp.*.cpp")
  # The target's own sources, without the generated code and the bindings written at build time.
  set(_own "$<FILTER:$<FILTER:$<TARGET_PROPERTY:${target},SOURCES>,INCLUDE,\\.(c|cc|cpp|cxx|h|hpp|inc|inl)$>,EXCLUDE,(_xdk_crt|_xapi_fibers|_d3d_textures|_d3d_gpu_wait|_recomp\\.[0-9]+)\\.cpp$>")
  set(_list "${CMAKE_CURRENT_BINARY_DIR}/${target}_xaudio_vmaddfp_sources.txt")
  set(_stamp "${CMAKE_CURRENT_BINARY_DIR}/${target}_xaudio_vmaddfp.stamp")
  file(GENERATE OUTPUT "${_list}" CONTENT "$<JOIN:${_own},\n>\n")
  add_custom_command(OUTPUT "${_stamp}"
    COMMAND Python3::Interpreter -I "${ANY360_XAUDIO_BINDINGS_TOOL}" --check-binds ${target} "${generated}" "${_list}"
            "${CMAKE_CURRENT_SOURCE_DIR}" "${_stamp}"
    DEPENDS "${ANY360_XAUDIO_BINDINGS_TOOL}" "${_tools}/ppc_model.py" ${_generated} "${_list}" "${_own}"
    COMMENT "XAudio bindings' vmaddfp forms of ${target} (tools/xaudio_bindings.py)" VERBATIM)
  target_sources(${target} PRIVATE "${_stamp}")
endfunction()
