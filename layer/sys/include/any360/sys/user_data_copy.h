#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace any360::sys {

// What CopyLegacyUserData did.
struct LegacyUserDataCopy {
  std::vector<std::string> copied;   // paths relative to the folders, '/'-separated, in copy order
  std::vector<std::string> kept;     // already in the new folder: left as they were
  std::vector<std::string> failed;   // "<path>: <reason>"
  uint64_t bytes = 0;                // copied
  bool already_done = false;         // the marker was there: nothing looked at
  bool no_legacy = false;            // no legacy folder: nothing to do, no marker written
};

// The name of the marker CopyLegacyUserData leaves in the new folder once a copy has run without a failure.
inline constexpr const char* kLegacyUserDataMarker = ".any360-legacy-copy-done";

// Copies once every file of `legacy` that `current` does not have, into the same relative place under `current`
// (folders created as needed). Never overwrites or deletes: a file already in `current` is kept, `legacy` is left as
// it was. After a run without a failure it writes kLegacyUserDataMarker into `current`, so a later run (a save the
// player deleted since, say) copies nothing.
LegacyUserDataCopy CopyLegacyUserData(const std::filesystem::path& legacy, const std::filesystem::path& current);

// The folder a title's user data had before it moved to Documents: on Windows, for a `user_data_root` under the
// Documents known folder, the same relative path under the local application data folder (ReXGlue v0.8 ports kept
// their saves there). Nothing elsewhere, or for a root outside Documents.
std::optional<std::filesystem::path> LegacyUserDataFolder(const std::filesystem::path& user_data_root);

}  // namespace any360::sys
