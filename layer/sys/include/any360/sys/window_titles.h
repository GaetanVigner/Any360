// Window titles without the runtime's name from the first one a window shows: the title Any360 shows in place of one
// that names the runtime, and a watch that puts it there on the host's windows as soon as anything sets such a title,
// before the window is shown.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "any360/sys/png.h"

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

// The title's icon on its window from the window's creation: the watch gives it to the window whose runtime title it
// replaces (the title's), as it replaces the title and again as the window is about to be shown. `png` is a PNG file
// (the title image of the executable's SPA, title_name.h); empty or not decodable: no icon, the window keeps its
// default. True when an icon is set.
bool SetWatchedWindowIcon(std::span<const uint8_t> png);
// The icon SetWatchedWindowIcon set, for the host's toolkit hooks (SDL, GTK); null when none.
std::shared_ptr<const RgbaImage> WatchedWindowIcon();
// Windows: gives `native_window` (an HWND) `image` as its big and small icon now, on any thread. False elsewhere, for
// an empty image or on failure.
bool SetNativeWindowIcon(void* native_window, const RgbaImage& image);

// Where the title image of `executable` is kept between runs (the image is in the executable's SPA, read only once the
// runtime loaded it, seconds after the window opened; the next run has it from the window's creation):
// %LOCALAPPDATA%\Any360\window_icons on Windows, $XDG_CACHE_HOME/any360/window_icons (~/.cache) elsewhere, one file per
// executable path ("<name>-<hash of the path>.png"). Empty when there is no such folder.
std::filesystem::path WindowIconCachePath(const std::filesystem::path& executable);
// The title image the launcher extracted from the player's disc into the title bundle (docs/TITLE_BUNDLE.md), for the
// window from its creation on the first run: the PNG ANY360_WINDOW_ICON names when that file exists, else
// <bundle>/icons/title.png of the nearest folder holding `executable` (it or up to four folders above it) that has an
// any360.game.json and that PNG. Empty when there is none.
std::filesystem::path TitleBundleIconPath(const std::filesystem::path& executable);
// This process's executable (its full path); empty when the system does not say.
std::filesystem::path CurrentExecutablePath();

}  // namespace any360::sys
