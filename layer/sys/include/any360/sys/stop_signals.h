// SIGTERM and SIGINT (Ctrl+C) as an orderly stop with a hard deadline.
//
// A title's process must end when the system asks it to (timeout, kill, a session closing). Left to the libraries a
// title links, the signal can be lost: SDL, started for audio or input, turns SIGTERM and SIGINT into a quit event that
// only an SDL event loop reads, and a title drawing in another window never does. Installed here, the signal instead
// calls on_stop once (the host closes the title's window, its normal exit path); if the process still runs after the
// deadline, it ends with 128 + the signal number. A second signal ends it at once.
//
// SDL installs its own handler only where the signal's handler is still the default, so installing this before or
// after SDL starts both keep it.
#pragma once

#include <chrono>
#include <functional>
#include <string>

namespace any360::sys {

struct StopSignalOptions {
  std::function<void(int signal)> on_stop;                  // once, on Any360's watcher thread (not in the handler)
  std::chrono::milliseconds deadline{15000};                // after on_stop, then the process ends
  std::function<void(const std::string&)> log;              // optional
  void (*exit_process)(int code) = nullptr;                 // tests: replaces std::_Exit; may be called from the handler
};

// Installs the handlers once per process (later calls return false and change nothing).
bool InstallStopSignals(StopSignalOptions options);

// The exit code a signal ends the process with: 128 + its number (143 for SIGTERM, 130 for SIGINT on POSIX).
int StopSignalExitCode(int signal);

}  // namespace any360::sys
