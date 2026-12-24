# The project tools/test_vmaddfp_form_build.py builds: one vmaddfp form header (cmake/xaudio_vmaddfp_form.cmake) read
# from GENERATED, a stand-in generated folder, for the title "title9" and the function sub_82000000.
cmake_minimum_required(VERSION 3.20)
project(vmaddfp_form LANGUAGES NONE)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/xaudio_vmaddfp_form.cmake)
any360_xaudio_vmaddfp_form(${CMAKE_BINARY_DIR}/vmaddfp_form.h title9 ${GENERATED} XDK_TEST_MADD 82000000)
add_custom_target(form ALL DEPENDS ${CMAKE_BINARY_DIR}/vmaddfp_form.h)
