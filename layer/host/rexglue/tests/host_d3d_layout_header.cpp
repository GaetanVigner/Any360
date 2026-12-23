// A title's call of SetD3dLayout with its d3d_layout.h (ANY360_TEST_LAYOUT_HEADER, ANY360_TEST_LAYOUT): an old header
// builds with the warning that names the command, one the tool writes now builds without it.
#include "any360/host/xdk_natives.h"
#include ANY360_TEST_LAYOUT_HEADER

[[maybe_unused]] static const bool g_layout = (::any360::host::rexglue::xdk::SetD3dLayout(ANY360_TEST_LAYOUT), true);
