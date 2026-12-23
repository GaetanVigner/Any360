// What host_module_natives_tests' stand-in guest DLL module gives its executable: the functions it bound (their
// `sub_<address>`), its image's D3D layout and state.
#pragma once

#include <cstdint>

#include "any360/host/rexglue.h"
#include "any360/xdk/d3d_state.h"

struct ModuleNativesTest {
  any360::host::rexglue::GuestFunction memset, copy_forward, xmemcpy, blend_enable, add_ref, xma_submit, wait_step,
      set_last_error, create_fiber;
  // The module's own code runs, by the function that stands in for each.
  const uint64_t* original_calls;
  // The module's own copies (their addresses differ from the executable's).
  const any360::xdk::D3dLayout* layout;
  const void* mode;
  uint32_t (*mode_value)();
};

inline constexpr uint32_t kTestArena = 0x40000000u, kTestArenaSize = 0x20000u;
inline constexpr uint32_t kTestByteStep = kTestArena + 0x40;  // XMemCpy's step global (ANY360_XDK_BIND_WITH's value)
