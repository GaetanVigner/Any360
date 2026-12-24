// Any360's version, as the build that linked this layer saw its repository (VERSION + commits, tools/any360_version.py).
#pragma once

#include <string>
#include <string_view>

namespace any360::sys {

const char* Version();        // "0.1.504": MAJOR.MINOR from VERSION, then the number of commits up to the build's HEAD
const char* VersionCommit();  // the short commit of the build's HEAD
bool VersionModified();       // tracked files differed from that commit when it was built
std::string VersionText();    // "0.1.504 (af7ecc0)", ", modified" before the parenthesis closes when it applies

// A window title with this build's version: "<WindowTitleWithoutRuntime(title)> | Any360 <VersionText()>". A title
// that already ends with an Any360 tag gets this build's instead. WindowTitle is the same with no leading " | " when
// nothing of the game's title is left.
std::string TitleWithVersion(std::string_view title);

// The game's part of a window title the runtime set: the title without an Any360 tag, without the runtime's build
// stamp ("[rexglue-v<version>-<config>]") and without any other word naming the runtime. Its " | "-separated parts
// (a resolution, a frame rate) stay. "Simpsons [rexglue-v0.8.0-Release]" -> "Simpsons".
std::string WindowTitleWithoutRuntime(std::string_view title);
// The game's name: the first " | "-separated part of WindowTitleWithoutRuntime(title).
std::string WindowGameName(std::string_view title);
// The window title Any360 shows: "<WindowTitleWithoutRuntime(title)> | Any360 <VersionText()>", or
// "Any360 <VersionText()>" when nothing of the game's title is left.
std::string WindowTitle(std::string_view title);

// A title's display name as a window shows it: without trademark signs (U+2122, U+00AE, U+00A9), spaces collapsed to
// one and trimmed. "The Simpsons™ Game" -> "The Simpsons Game".
std::string WindowDisplayName(std::string_view name);
// The window title Any360 shows for a title whose display name is `display_name` (its executable's, title_name.h):
// WindowTitle(title) with WindowDisplayName(display_name) as the game's part when the window still has the name the
// runtime gave it (its game part carries the runtime's build stamp or a word naming the runtime: the runtime names a
// window after the port's app id, "tdu") or no game part at all. A title that named its window itself keeps its name,
// and an empty display name changes nothing. Applying it to its own result gives the same title.
std::string WindowTitle(std::string_view title, std::string_view display_name);
// The same, with `runtime_name` the name the runtime gave the window (WindowGameName of its first title, the app id):
// a game part equal to it also counts as the runtime's, so a window Any360 already retitled before the display name was
// known ("mirrorsedge | Any360 <version>") still takes it. Empty: as WindowTitle(title, display_name).
std::string WindowTitle(std::string_view title, std::string_view display_name, std::string_view runtime_name);

}  // namespace any360::sys
