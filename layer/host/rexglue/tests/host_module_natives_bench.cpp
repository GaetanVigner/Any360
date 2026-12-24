// The bindings host_module_natives_tests times, built into the executable and into its stand-in module from this one
// file. The functions' own code is in another file, as in a title.
#include "any360/host/xdk_natives.h"

#if defined(ANY360_GUEST_MODULE)
ANY360_XDK_BIND(88000100, CrtMemset)
ANY360_XDK_BIND(88000400, D3dState<::any360::host::rexglue::xdk::d3d_state::BlendEnable>)
#else
ANY360_XDK_BIND(82000100, CrtMemset)
ANY360_XDK_BIND(82000400, D3dState<::any360::host::rexglue::xdk::d3d_state::BlendEnable>)
#endif
