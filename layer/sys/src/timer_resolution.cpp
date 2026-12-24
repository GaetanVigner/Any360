#include "any360/sys/timer_resolution.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <timeapi.h>
#endif

namespace any360::sys {

std::string KeepTimerResolution() {
#if defined(_WIN32)
  PROCESS_POWER_THROTTLING_STATE state{};
  state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
  state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
  state.StateMask = 0;
  const bool kept = SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
  const bool period = timeBeginPeriod(1) == TIMERR_NOERROR;
  return std::string("timer resolution 1 ms ") + (period ? "requested" : "refused") + ", " +
         (kept ? "kept while minimized" : "dropped while minimized (the system refused the opt-out)");
#else
  return "timer resolution: the host's own";
#endif
}

}  // namespace any360::sys
