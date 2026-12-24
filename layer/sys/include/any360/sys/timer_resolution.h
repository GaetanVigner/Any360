#pragma once

#include <string>

namespace any360::sys {

// Keeps the process's 1 ms timer resolution while its windows are minimized or hidden: on Windows, opts out of the
// power-throttling rule that drops it then (PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION) and requests 1 ms
// (timeBeginPeriod), for the process's life. Elsewhere it does nothing. Returns what it did, for the log.
std::string KeepTimerResolution();

}  // namespace any360::sys
