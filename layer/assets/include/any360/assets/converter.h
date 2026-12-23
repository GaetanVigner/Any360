// Makes a title's pack from its own installed files, without the title's code. Every unit is rebuilt from its clean form
// and compared with the original before it is kept.
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "pack.h"

namespace any360::assets {

struct ConvertOptions {
  unsigned threads = 4;
  std::string only;  // archives whose path holds this text (all when empty)
};

struct ConvertReport {
  uint32_t archives = 0, textures = 0;
  // Texture files with no clean form, kept with their original bytes; by reason, and each by name in `messages`.
  std::map<std::string, uint32_t> refused;
  uint32_t others = 0;    // not texture files: left in the title's archives
  uint32_t failed = 0;    // units that could not be read, and archives (not in the pack)
  uint64_t original_bytes = 0, clean_bytes = 0, padding_bytes = 0;  // of the textures
  std::vector<std::string> messages;
};

// Packs the texture files of every .zip under `root` (Forza Motorsport 2's archives) into `pack`, in the archives' path
// order whatever the thread count. False with `error` when the pack could not be written.
bool ConvertZips(const std::filesystem::path& root, const std::filesystem::path& pack, const ConvertOptions& options,
                 ConvertReport& report, std::string& error);

struct VerifyReport {
  uint32_t same = 0, different = 0, stale = 0, unread = 0;
  std::vector<std::string> messages;
};
// Rebuilds every unit of `pack` and compares it with the title's file under `root`.
bool VerifyZips(const std::filesystem::path& pack, const std::filesystem::path& root, VerifyReport& report, std::string& error);

}  // namespace any360::assets
