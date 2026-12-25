# any360_d3d_layout(<target> <title> <generated folder>): the title's d3d_layout.h (`<title>_d3d::kLayout`, for
# SetD3dLayout), written at build time from Any360's titles/<title>/d3d_layout.json (tools/d3d_layout_header.py) into a
# folder of the build <target> includes. <target> is the executable or the guest DLL module that holds the title's D3D
# runtime, <generated folder> that one's. The build stops when the functions the layout was read from are not the ones
# in the folder. How DrawVerticesUP ends is read from the folder's code into the header too (tools/d3d_draw_up.py), and
# checked against the target's binding (any360_check_binds). A title Any360 has no layout of gets a header with every field unread and a warning: its own code runs
# in place of the natives that read the device. A d3d_layout.h left in the title's src/ stops the configuration: an
# include beside it would take it before the build's.
get_filename_component(_any360_root "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
set(ANY360_D3D_LAYOUT_ROOT "${_any360_root}" CACHE INTERNAL "Any360's checkout")
set(ANY360_D3D_LAYOUT_TITLES "${_any360_root}/titles" CACHE INTERNAL "titles/<title>/d3d_layout.json")
function(any360_d3d_layout target title generated)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  file(GLOB_RECURSE _own CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d_layout.h")
  if(_own)
    message(FATAL_ERROR "any360_d3d_layout(${target}): the build makes d3d_layout.h now and would not use it: remove ${_own}")
  endif()
  set(_json "${ANY360_D3D_LAYOUT_TITLES}/${title}/d3d_layout.json")
  file(GLOB _layout CONFIGURE_DEPENDS "${_json}")
  if(NOT _layout)
    message(WARNING "any360_d3d_layout(${target}): Any360 has no ${_json}: the D3D natives that read the device are off, "
                    "the title's own code runs (correct, slower). In the Any360 checkout: "
                    "python -I tools/d3d_layout_map.py ${title} --out titles/${title}/d3d_layout.json")
  endif()
  set(_dir "${CMAKE_CURRENT_BINARY_DIR}/any360_d3d_layout/${target}")
  set(_out "${_dir}/d3d_layout.h")
  file(GLOB _sources CONFIGURE_DEPENDS "${generated}/*recomp*.cpp")
  set(_tools)
  foreach(_tool d3d_layout_header d3d_layout_code d3d_layout_map d3d_dirty d3d_flag_bits d3d_draw_up xaudio_bindings ppc_model inventory
                shared_functions)
    list(APPEND _tools "${ANY360_D3D_LAYOUT_ROOT}/tools/${_tool}.py")
  endforeach()
  add_custom_command(OUTPUT "${_out}"
    COMMAND Python3::Interpreter -I "${ANY360_D3D_LAYOUT_ROOT}/tools/d3d_layout_header.py" "${title}"
            --titles "${ANY360_D3D_LAYOUT_TITLES}" --generated "${generated}" --out "${_out}"
    DEPENDS ${_tools} "${ANY360_D3D_LAYOUT_ROOT}/layer/xdk/include/any360/xdk/d3d_state.h" ${_layout} ${_sources}
    COMMENT "D3D layout of ${title} for ${target} (tools/d3d_layout_header.py)" VERBATIM)
  target_sources(${target} PRIVATE "${_out}")
  target_include_directories(${target} BEFORE PRIVATE "${_dir}")
  if(COMMAND any360_check_binds)
    any360_check_binds(${target} "${generated}")
  endif()
endfunction()
