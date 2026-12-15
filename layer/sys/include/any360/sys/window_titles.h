// Window titles without the runtime's name from the first one a window shows: the title Any360 shows in place of one
// that names the runtime, and a watch that puts it there on the host's windows as soon as anything sets such a title,
// before the window is shown.
#pragma once

#include <string>
#include <string_view>

namespace any360::sys {

// Whether `title` names the runtime: its build stamp ("[rexglue-v<version>-<config>]") or a word naming it, any case.
bool WindowTitleNamesRuntime(std::string_view title);
// The title a window shows when something sets `title` on it: WindowTitle(title) ("<app id> | Any360 <version>
// (<commit>)") when `title` names the runtime, `title` itself otherwise. Applying it to its own result gives the same.
std::string WindowTitleShown(std::string_view title);

// Called on the window's thread with the title the runtime set (the one naming it) each time the watch replaces one. A
// plain function: the watch may outlive any object (windows still get messages while the process ends).
using RuntimeWindowTitleSeen = void (*)(const std::string& runtime_title);

// Watches the top-level windows of the calling thread (the UI thread: a process's first thread, where static
// initializers run) from now on: a title naming the runtime is replaced with WindowTitleShown of it as soon as it is
// set, at the window's creation or later, before the window shows it. Windows: a thread message hook (WH_CALLWNDPROCRET
// on WM_CREATE, WM_SETTEXT and WM_SHOWWINDOW), so it holds whichever toolkit makes the window (Win32, SDL). Elsewhere
// nothing (false): the host binding watches its toolkit's windows. One watch per process; true when it is on.
bool WatchWindowTitles(RuntimeWindowTitleSeen seen = nullptr);
// Ends the watch (from any thread); nothing when it is off.
void StopWatchingWindowTitles();
// Whether the watch is on.
bool WatchingWindowTitles();

}  // namespace any360::sys
