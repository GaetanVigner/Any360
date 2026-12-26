// The GPU waits of a D3D self-test's calls (d3d_selftest_call.h): the self-test's device is a copy no GPU works for, so a
// wait on it would never end. While a thread watches, the bound wait step (D3dGpuWaitStep, xdk_natives.h) says its wait
// is over; the call then returns, and the self-test counts nothing of it.
#pragma once

#include <cstdint>

#include "image_local.h"

ANY360_IMAGE_LOCAL_BEGIN
namespace any360::host::rexglue::xdk {

struct D3dWaitWatch {
  bool on = false;
  uint32_t steps = 0;         // ended since `on` was set
  void (*stuck)() = nullptr;  // called at each step past kD3dWaitSteps: the call goes back to its wait each time
};
inline constexpr uint32_t kD3dWaitSteps = 4096;
// This thread's, in the executable (D3dEndsWait, xdk_natives.h, reads it for a module's step too).
D3dWaitWatch& D3dWatchedWaits();

}  // namespace any360::host::rexglue::xdk
ANY360_IMAGE_LOCAL_END
