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
  // An I3DL2 process and its reverb's frame, both bound in the module, the process verified with stand-in kernel
  // imports (RunI3dl2ProcessWithImportsSlow); the frame's own code counted; the process's own code hands the frame
  // another state when `process_wrong` is set.
  any360::host::rexglue::GuestFunction i3dl2_process;
  const uint64_t* reverb_runs;
  bool* process_wrong;
  // TakeD3dLayout in the module with a layout as an old d3d_layout.h gives it.
  void (*old_layout)();
  // The module's own mftb (what its recompiled code calls), and the frequency KeQueryPerformanceFrequency tells it.
  uint64_t (*mftb)();
  uint32_t (*frequency)();
  any360::host::rexglue::GuestFunction inflate_fast;
};

inline constexpr uint32_t kTestArena = 0x40000000u, kTestArenaSize = 0x20000u;
inline constexpr uint32_t kTestByteStep = kTestArena + 0x40;  // XMemCpy's step global (ANY360_XDK_BIND_WITH's value)
// The I3DL2 process's effect (its first word the table, the table's +4 the state's offset), the frame's input and
// output pointers, the XAudio lock, the processor region (its IRQL at +0x18), what the frame's own code returns.
inline constexpr uint32_t kTestEffect = kTestArena + 0x18000, kTestEffectTable = kTestArena + 0x18800;
inline constexpr uint32_t kTestStateOffset = 0x400, kTestState = kTestEffect + kTestStateOffset;
inline constexpr uint32_t kTestFramePointers = kTestArena + 0x19000, kTestLock = kTestArena + 0x19800;
inline constexpr uint32_t kTestPcr = kTestArena + 0x6000, kTestReverbResult = 0x5EB0;
