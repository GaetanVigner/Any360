#include "any360/sys/host_scheduling.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace any360::sys {

bool SetHostPriorityBoost(bool on) {
#ifdef _WIN32
  return SetProcessPriorityBoost(GetCurrentProcess(), on ? FALSE : TRUE) != 0;
#else
  return !on;
#endif
}

bool HostPriorityBoost() {
#ifdef _WIN32
  BOOL disabled = FALSE;
  return GetProcessPriorityBoost(GetCurrentProcess(), &disabled) && !disabled;
#else
  return false;
#endif
}

}  // namespace any360::sys
