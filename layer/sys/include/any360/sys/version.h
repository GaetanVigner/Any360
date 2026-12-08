// Any360's version, as the build that linked this layer saw its repository (VERSION + commits, tools/any360_version.py).
#pragma once

#include <string>
#include <string_view>

namespace any360::sys {

const char* Version();        // "0.1.504": MAJOR.MINOR from VERSION, then the number of commits up to the build's HEAD
const char* VersionCommit();  // the short commit of the build's HEAD
bool VersionModified();       // tracked files differed from that commit when it was built
std::string VersionText();    // "0.1.504 (af7ecc0)", ", modified" before the parenthesis closes when it applies

// A window title with this build's version: "<title> | Any360 <VersionText()>". A title that already ends with an
// Any360 tag gets this build's instead. Titles that set their own window title pass it through this.
std::string TitleWithVersion(std::string_view title);

}  // namespace any360::sys
