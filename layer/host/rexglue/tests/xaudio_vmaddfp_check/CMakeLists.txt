# The project tools/test_xaudio_check_build.py builds: a stand-in title (no compiler) whose sources in TITLE are checked
# by any360_check_xaudio_binds: the executable's against TITLE/generated/default, a module's against
# TITLE/generated/module, and a target whose generated folder does not exist.
cmake_minimum_required(VERSION 3.20)
project(xaudio_vmaddfp_check LANGUAGES NONE)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/xaudio_vmaddfp_check.cmake)
add_custom_target(title9 ALL SOURCES ${TITLE}/natives.cpp)
add_custom_target(title9_module ALL SOURCES ${TITLE}/module_natives.cpp)
add_custom_target(title9_absent ALL SOURCES ${TITLE}/natives.cpp)
any360_check_xaudio_binds(title9 ${TITLE}/generated/default)
any360_check_xaudio_binds(title9 ${TITLE}/generated/default)
any360_check_xaudio_binds(title9_module ${TITLE}/generated/module)
any360_check_xaudio_binds(title9_absent ${TITLE}/generated/absent)
