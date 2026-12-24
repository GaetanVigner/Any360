#include "any360/sys/user_data_copy.h"

#include <fstream>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#endif

namespace any360::sys {

namespace fs = std::filesystem;

LegacyUserDataCopy CopyLegacyUserData(const fs::path& legacy, const fs::path& current) {
  LegacyUserDataCopy result;
  std::error_code ec;
  if (fs::exists(current / kLegacyUserDataMarker, ec)) {
    result.already_done = true;
    return result;
  }
  if (!fs::is_directory(legacy, ec)) {
    result.no_legacy = true;
    return result;
  }
  fs::recursive_directory_iterator it(legacy, fs::directory_options::skip_permission_denied, ec), end;
  if (ec) {
    result.failed.push_back(".: " + ec.message());
    return result;
  }
  for (; it != end; it.increment(ec)) {
    if (ec) {
      result.failed.push_back(".: " + ec.message());
      break;
    }
    std::error_code type_ec;
    if (!it->is_regular_file(type_ec)) continue;
    const fs::path relative = fs::relative(it->path(), legacy, type_ec);
    const std::string name = relative.generic_string();
    if (type_ec) {
      result.failed.push_back(name + ": " + type_ec.message());
      continue;
    }
    const fs::path target = current / relative;
    std::error_code target_ec;
    if (fs::exists(target, target_ec)) {
      result.kept.push_back(name);
      continue;
    }
    fs::create_directories(target.parent_path(), target_ec);
    if (!target_ec) fs::copy_file(it->path(), target, fs::copy_options::none, target_ec);
    if (target_ec) {
      result.failed.push_back(name + ": " + target_ec.message());
      continue;
    }
    result.copied.push_back(name);
    result.bytes += fs::file_size(target, target_ec);
  }
  if (result.failed.empty()) {
    std::error_code mark_ec;
    fs::create_directories(current, mark_ec);
    std::ofstream(current / kLegacyUserDataMarker) << "legacy user data copied from " << legacy.string() << "\n";
  }
  return result;
}

#if defined(_WIN32)
static fs::path KnownFolder(REFKNOWNFOLDERID id) {
  fs::path result;
  PWSTR path = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path))) result = path;
  CoTaskMemFree(path);
  return result;
}
#endif

std::optional<fs::path> LegacyUserDataFolder(const fs::path& user_data_root) {
#if defined(_WIN32)
  const fs::path documents = KnownFolder(FOLDERID_Documents), local = KnownFolder(FOLDERID_LocalAppData);
  if (documents.empty() || local.empty() || user_data_root.empty()) return std::nullopt;
  std::error_code ec;
  const fs::path root = fs::weakly_canonical(fs::absolute(user_data_root), ec);
  const fs::path base = fs::weakly_canonical(documents, ec);
  const fs::path relative = root.lexically_relative(base);
  if (relative.empty() || relative == "." || *relative.begin() == "..") return std::nullopt;
  return local / relative;
#else
  (void)user_data_root;
  return std::nullopt;
#endif
}

}  // namespace any360::sys
