# The checks of a title's own bindings against its generated code: a native with several forms bound as the one its
# function has. Each runs in the title's build and again when a source or a generated file changes, and stops the build
# with what to do. any360_check_binds(<title target> <title's generated folder>) runs them all; the
# any360_bind_<library> functions that take the generated folder and any360_d3d_layout call it. A second call on a
# target does nothing.
#   any360_check_xaudio_binds: the vmaddfp form (kFused, kSplit) of ANY360_XDK_BIND_XAUDIO_MIX, _MIX_RAMP and _I3DL2
#   (tools/xaudio_bindings.py --check-binds).
#   any360_check_d3d_level_binds: TextureLevelBytes or TextureLevelBytes32 for D3D_TextureLevelBytes
#   (tools/d3d_level_bytes.py --check-binds).
#   any360_check_d3d_draw_up_binds: how DrawVerticesUP ends, in the d3d_layout.h the target is built with
#   (tools/d3d_draw_up.py --check-binds).
#   any360_check_d3d_unread_binds: a warning, never an error, for a D3D native bound although that d3d_layout.h leaves a
#   field it needs unread: the title's own code runs in its place (tools/d3d_unread_binds.py --check-binds).
get_filename_component(_any360_tools "${CMAKE_CURRENT_LIST_DIR}/../../../../tools" ABSOLUTE)
set(ANY360_BINDS_TOOLS "${_any360_tools}" CACHE INTERNAL "tools")
# _any360_check_binds(<target> <generated> <what> <comment> <tool> [<module it imports>...])
function(_any360_check_binds target generated what comment tool)
  get_target_property(_checked ${target} ANY360_BINDS_CHECKED_${what})
  if(_checked)
    return()
  endif()
  set_target_properties(${target} PROPERTIES ANY360_BINDS_CHECKED_${what} ON)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  list(TRANSFORM ARGN PREPEND "${ANY360_BINDS_TOOLS}/" OUTPUT_VARIABLE _imports)
  file(GLOB _generated CONFIGURE_DEPENDS "${generated}/*_recomp.*.cpp")
  # The target's own sources, without the generated code and the bindings written at build time.
  set(_own "$<FILTER:$<FILTER:$<TARGET_PROPERTY:${target},SOURCES>,INCLUDE,\\.(c|cc|cpp|cxx|h|hpp|inc|inl)$>,EXCLUDE,(_xdk_crt|_xapi_fibers|_d3d_textures|_d3d_gpu_wait|_recomp\\.[0-9]+)\\.cpp$>")
  set(_list "${CMAKE_CURRENT_BINARY_DIR}/${target}_${what}_sources.txt")
  set(_stamp "${CMAKE_CURRENT_BINARY_DIR}/${target}_${what}.stamp")
  file(GENERATE OUTPUT "${_list}" CONTENT "$<JOIN:${_own},\n>\n")
  add_custom_command(OUTPUT "${_stamp}"
    COMMAND Python3::Interpreter -I "${ANY360_BINDS_TOOLS}/${tool}" --check-binds ${target} "${generated}" "${_list}"
            "${CMAKE_CURRENT_SOURCE_DIR}" "${_stamp}"
    DEPENDS "${ANY360_BINDS_TOOLS}/${tool}" ${_imports} ${_generated} "${_list}" "${_own}"
    COMMENT "${comment} of ${target} (tools/${tool})" VERBATIM)
  target_sources(${target} PRIVATE "${_stamp}")
endfunction()
function(any360_check_xaudio_binds target generated)
  _any360_check_binds(${target} "${generated}" xaudio_vmaddfp "XAudio bindings' vmaddfp forms" xaudio_bindings.py
                      ppc_model.py)
endfunction()
function(any360_check_d3d_level_binds target generated)
  _any360_check_binds(${target} "${generated}" d3d_level "D3D_TextureLevelBytes' form" d3d_level_bytes.py
                      d3d_textures.py d3d_texture_models.py xaudio_bindings.py ppc_model.py)
endfunction()
function(any360_check_d3d_draw_up_binds target generated)
  _any360_check_binds(${target} "${generated}" d3d_draw_up "DrawVerticesUP's end" d3d_draw_up.py xaudio_bindings.py
                      ppc_model.py)
endfunction()
function(any360_check_d3d_unread_binds target generated)
  _any360_check_binds(${target} "${generated}" d3d_unread "D3D bindings on unread layout fields" d3d_unread_binds.py
                      d3d_draw_up.py d3d_dirty.py xaudio_bindings.py ppc_model.py
                      ../layer/xdk/include/any360/xdk/d3d.h ../layer/xdk/include/any360/xdk/d3d_state.h
                      ../layer/xdk/include/any360/xdk/d3d_buffer.h
                      ../layer/host/rexglue/include/any360/host/xdk_natives.h
                      ../layer/host/rexglue/include/any360/host/d3d_draw.h)
endfunction()
function(any360_check_binds target generated)
  any360_check_xaudio_binds(${target} "${generated}")
  any360_check_d3d_level_binds(${target} "${generated}")
  any360_check_d3d_draw_up_binds(${target} "${generated}")
  any360_check_d3d_unread_binds(${target} "${generated}")
endfunction()
