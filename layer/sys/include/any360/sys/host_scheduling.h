// How the host schedules the process's threads.
#pragma once

namespace any360::sys {

// Turns the host's priority boost of threads woken from a wait on (true) or off (false) for every thread of the
// process, those made later included. Windows only (SetProcessPriorityBoost); elsewhere the scheduler has no such
// boost and this does nothing. Says whether the setting holds.
bool SetHostPriorityBoost(bool on);
bool HostPriorityBoost();

}  // namespace any360::sys
