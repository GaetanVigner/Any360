#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace any360::sys {

// The name `dir` holds for `name` compared without case (ASCII), as the console's file systems compare: `name` itself
// when that entry exists, else the first entry that matches in another case (a disc copied to Linux keeps
// DEFAULT.XEX), else empty.
std::string HostNameIgnoringCase(const std::filesystem::path& dir, std::string_view name);

// The title's entry executable in a game folder: default.xex in any case, as a name in `game_data_root`; empty when
// there is none (or it is not a regular file).
std::string EntryXexName(const std::filesystem::path& game_data_root);

}  // namespace any360::sys
