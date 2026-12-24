#include "any360/sys/host_names.h"

#include <system_error>

namespace any360::sys {

namespace {

bool SameIgnoringCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const char x = a[i] >= 'A' && a[i] <= 'Z' ? char(a[i] + 32) : a[i];
    const char y = b[i] >= 'A' && b[i] <= 'Z' ? char(b[i] + 32) : b[i];
    if (x != y) return false;
  }
  return true;
}

}  // namespace

std::string HostNameIgnoringCase(const std::filesystem::path& dir, std::string_view name) {
  std::error_code ec;
  if (std::filesystem::exists(dir / std::filesystem::path(std::string(name)), ec)) return std::string(name);
  for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string entry = it->path().filename().string();
    if (SameIgnoringCase(entry, name)) return entry;
  }
  return {};
}

std::string EntryXexName(const std::filesystem::path& game_data_root) {
  const std::string name = HostNameIgnoringCase(game_data_root, "default.xex");
  std::error_code ec;
  if (name.empty() || !std::filesystem::is_regular_file(game_data_root / name, ec)) return {};
  return name;
}

}  // namespace any360::sys
