# The vmaddfp form (kFused or kSplit) of a title's functions, read from its generated code at build time by
# tools/xaudio_bindings.py --vmaddfp-form: a header defining `macro`, rewritten whenever a generated file changes (a
# port's regeneration takes effect at the next build, with no reconfigure; a file added or removed reconfigures through
# the CONFIGURE_DEPENDS glob). The build stops, naming the title, when a function has no vmaddfp, one of neither form or
# both forms, or the functions differ.
#   any360_xaudio_vmaddfp_form(<out.h> <title> <generated folder> <macro> <address>...)
set(ANY360_XAUDIO_BINDINGS ${CMAKE_CURRENT_LIST_DIR}/../../../tools/xaudio_bindings.py)
function(any360_xaudio_vmaddfp_form out title generated macro)
  file(GLOB _sources CONFIGURE_DEPENDS ${generated}/*_recomp.*.cpp)
  get_filename_component(_tools ${ANY360_XAUDIO_BINDINGS} DIRECTORY)
  add_custom_command(
    OUTPUT ${out}
    COMMAND Python3::Interpreter -I ${ANY360_XAUDIO_BINDINGS} --vmaddfp-form ${title} ${generated} ${macro} ${out}
            ${ARGN}
    DEPENDS ${ANY360_XAUDIO_BINDINGS} ${_tools}/ppc_model.py ${_sources}
    VERBATIM)
endfunction()
