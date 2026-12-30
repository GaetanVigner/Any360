# Off by default (-DANY360_EMBED_TITLE_ICON=ON to switch it on, for a build of your own only): the title image is the
# publisher's artwork, read from your disc, and never goes into a package (tools/release_check.py refuses an exe that
# carries it). Without it the window still shows the game's icon: any360::sys sets it at run time from the title
# bundle the launcher extracted from the disc, or from the XEX (window_titles.h).
#
# The title's own icon in its Windows executable: the XEX title image (tools/title_icon.py) as a multi-size .ico,
# linked in as resource 1 (the icon Explorer, the taskbar and SDL's window class show): tools/title_icon.py writes
# the .rc (`1 ICON "title.ico"`) and the .res a resource compiler makes of it, and the .res is linked.
#
# A title gets it with nothing in its own CMakeLists: layer/sys adds layer/gfx, which includes this file; at the end
# of the title's top-level CMakeLists (cmake_language(DEFER)) every executable of that directory linking
# any360_host_rexglue gets the icon. Where the image comes from is tools/title_icon.py's docstring: the ReXGlue
# manifest's XEX (<target>_manifest.toml, [entrypoint] file_path). The one input
# a title may set: -DANY360_TITLE_XEX=<default.xex> (or -DANY360_TITLE_ICON_PNG=<png>) when its manifest does not
# point at the disc. No image: a warning, and the executable is built without an icon.
#
# A target that already compiles an .rc with an ICON statement keeps its own icon (two icon groups 1, and two sets of
# RT_ICON 1..n, would not link): the helper skips it and says so. Drop the title's ICON line to get the title image.
#
# any360_title_icon(<target> [PNG <png>] [XEX <xex>] [SOURCE_DIR <dir>]) does it for one target by hand (the tests).
# Windows only: Linux executables carry no icon (the window icon is set at run time).

include_guard(GLOBAL)

set(ANY360_TITLE_ICON_TOOLS "${CMAKE_CURRENT_LIST_DIR}/../tools" CACHE INTERNAL "tools/title_icon.py's folder")
option(ANY360_EMBED_TITLE_ICON "Embed the title image from your own disc as the Windows executable's icon (never in a package)" OFF)
set(ANY360_TITLE_XEX "" CACHE FILEPATH "The title's XEX for its icon (default: its *_manifest.toml entrypoint)")
set(ANY360_TITLE_ICON_PNG "" CACHE FILEPATH "A PNG for the title's icon instead of the XEX title image")

# The ICON statement of an .rc source the target already compiles, empty when none.
function(_any360_title_icon_own_icon target out_var)
  set(found "")
  get_target_property(sources ${target} SOURCES)
  get_target_property(source_dir ${target} SOURCE_DIR)
  foreach(src IN LISTS sources)
    if(src MATCHES "^\\$<" OR NOT src MATCHES "\\.rc$")
      continue()
    endif()
    if(NOT IS_ABSOLUTE "${src}")
      set(src "${source_dir}/${src}")
    endif()
    if(EXISTS "${src}")
      file(STRINGS "${src}" lines REGEX "^[ \t]*[A-Za-z0-9_]+[ \t]+ICON[ \t]")
      if(lines)
        set(found "${src}")
        break()
      endif()
    endif()
  endforeach()
  set(${out_var} "${found}" PARENT_SCOPE)
endfunction()

function(any360_title_icon target)
  cmake_parse_arguments(ARG "" "PNG;XEX;SOURCE_DIR" "" ${ARGN})
  if(NOT WIN32)
    return()
  endif()
  _any360_title_icon_own_icon(${target} own)
  if(own)
    message(STATUS "${target}: keeps the icon of ${own} (Any360's title icon skipped; drop that ICON line to get it)")
    return()
  endif()
  if(NOT Python3_EXECUTABLE)
    find_package(Python3 QUIET COMPONENTS Interpreter)
  endif()
  if(NOT Python3_EXECUTABLE)
    message(WARNING "${target}: no Python 3, built without the title icon")
    return()
  endif()
  set(out "${CMAKE_BINARY_DIR}/any360_title_icon/${target}")
  set(cmd "${Python3_EXECUTABLE}" -I "${ANY360_TITLE_ICON_TOOLS}/title_icon.py" --out "${out}" --name ${target})
  if(ARG_PNG)
    list(APPEND cmd --png "${ARG_PNG}")
  elseif(ARG_XEX)
    list(APPEND cmd --xex "${ARG_XEX}")
  endif()
  if(NOT ARG_SOURCE_DIR)
    get_target_property(ARG_SOURCE_DIR ${target} SOURCE_DIR)
  endif()
  list(APPEND cmd --source-dir "${ARG_SOURCE_DIR}")
  execute_process(COMMAND ${cmd} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error
                  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_STRIP_TRAILING_WHITESPACE)
  set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
               "${ANY360_TITLE_ICON_TOOLS}/title_icon.py" "${ANY360_TITLE_ICON_TOOLS}/title_metadata.py")
  if(NOT result EQUAL 0)
    message(WARNING "${target}: built without the title icon: ${output}${error}")
    return()
  endif()
  message(STATUS "${target}: ${output}")
  file(STRINGS "${out}/source.txt" source LIMIT_COUNT 2)
  list(GET source 1 source_path)
  set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source_path}")
  # The .res tools/title_icon.py wrote (what rc makes of its title_icon.rc) links as an object: no RC language needed,
  # which a deferred call could not enable.
  get_target_property(target_dir ${target} SOURCE_DIR)
  set_source_files_properties("${out}/title.res" DIRECTORY "${target_dir}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
  target_sources(${target} PRIVATE "${out}/title.res")
endfunction()

# Deferred to the end of the title's top-level CMakeLists, when its executable links any360_host_rexglue.
function(_any360_title_icon_scan)
  if(NOT ANY360_EMBED_TITLE_ICON)
    return()
  endif()
  get_property(targets DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY BUILDSYSTEM_TARGETS)
  foreach(target IN LISTS targets)
    get_target_property(type ${target} TYPE)
    get_target_property(libs ${target} LINK_LIBRARIES)
    if(type STREQUAL "EXECUTABLE" AND "any360_host_rexglue" IN_LIST libs)
      any360_title_icon(${target} PNG "${ANY360_TITLE_ICON_PNG}" XEX "${ANY360_TITLE_XEX}")
    endif()
  endforeach()
endfunction()

# Any360's own build (layer/sys at the top) has no title: nothing to defer there.
get_filename_component(_any360_sys_dir "${CMAKE_CURRENT_LIST_DIR}/../layer/sys" REALPATH)
get_filename_component(_any360_top_dir "${CMAKE_SOURCE_DIR}" REALPATH)
if(WIN32 AND NOT _any360_top_dir STREQUAL _any360_sys_dir)
  cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _any360_title_icon_scan)
endif()
