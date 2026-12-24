# Writes any360/sys/version_generated.h (OUT) with Any360's version, as tools/any360_version.py computes it:
# MAJOR.MINOR from VERSION, then the number of commits up to HEAD; the short commit and whether tracked files differ.
# Run at every build (cmake -DROOT=<repo> -DOUT=<header> -P any360_version.cmake); the header is rewritten only when
# its text changes, so an unchanged version rebuilds nothing. Without git history (a `git archive` snapshot), the
# number and the commit come from version_archive.txt, which git archive fills (export-subst in .gitattributes) with
# the commit and its refs: the release tag vMAJOR.MINOR.N gives N.
file(READ "${ROOT}/VERSION" base)
string(STRIP "${base}" base)
set(count "0")
set(commit "unknown")
set(dirty 0)
find_package(Git QUIET)
if(GIT_FOUND)
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${ROOT}" rev-list --count HEAD OUTPUT_VARIABLE out
                  RESULT_VARIABLE failed OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(NOT failed)
    set(count "${out}")
  endif()
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${ROOT}" rev-parse --short HEAD OUTPUT_VARIABLE out
                  RESULT_VARIABLE failed OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(NOT failed)
    set(commit "${out}")
  endif()
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${ROOT}" status --porcelain --untracked-files=no
                  OUTPUT_VARIABLE out RESULT_VARIABLE failed OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(NOT failed AND NOT out STREQUAL "")
    set(dirty 1)
  endif()
endif()
if(count STREQUAL "0" AND EXISTS "${ROOT}/layer/sys/cmake/version_archive.txt")
  file(READ "${ROOT}/layer/sys/cmake/version_archive.txt" archive)
  string(STRIP "${archive}" archive)
  if(NOT archive MATCHES "Format:" AND archive MATCHES "^([0-9a-f]+)\\|")
    set(commit "${CMAKE_MATCH_1}")
    string(REPLACE "." "\\." base_pattern "${base}")
    if(archive MATCHES "tag: v${base_pattern}\\.([0-9]+)")
      set(count "${CMAKE_MATCH_1}")
    endif()
  endif()
endif()
set(text "#pragma once\n#define ANY360_VERSION \"${base}.${count}\"\n#define ANY360_VERSION_COMMIT \"${commit}\"\n#define ANY360_VERSION_MODIFIED ${dirty}\n")
if(EXISTS "${OUT}")
  file(READ "${OUT}" old)
endif()
if(NOT old STREQUAL text)
  file(WRITE "${OUT}" "${text}")
endif()
