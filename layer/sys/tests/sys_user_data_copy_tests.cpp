// any360::sys::CopyLegacyUserData on a temporary tree: files only in the legacy folder are copied with their bytes
// and folders; a file already in the new folder keeps its bytes; the legacy folder is unchanged; the marker is
// written; a second run, after a copied save was deleted, copies nothing back; no legacy folder writes no marker.
// LegacyUserDataFolder maps a root under Documents to the same path under local application data (Windows).
// Run: sys_user_data_copy_tests
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "any360/sys/user_data_copy.h"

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

namespace fs = std::filesystem;
namespace sys = any360::sys;

namespace {

int failures = 0;

void Check(bool ok, const std::string& what) {
  if (!ok) {
    std::printf("FAILED: %s\n", what.c_str());
    ++failures;
  }
}

void Write(const fs::path& p, const std::string& bytes) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << bytes;
}

std::string Read(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

bool Has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

}  // namespace

int main() {
  const fs::path root = fs::temp_directory_path() / "any360_sys_user_data_copy_tests";
  std::error_code ec;
  fs::remove_all(root, ec);
  const fs::path legacy = root / "LocalAppData" / "title", current = root / "Documents" / "title";
  const std::string save(70000, '\x5A');
  Write(legacy / "E000000000000001" / "4D5307D5" / "00000001" / "save0", save);
  Write(legacy / "4D5307D5" / "profile" / "Player" / "settings.bin", "legacy settings");
  Write(legacy / "config.toml", "legacy config");
  Write(current / "config.toml", "current config");

  sys::LegacyUserDataCopy first = sys::CopyLegacyUserData(legacy, current);
  Check(first.copied.size() == 2 && Has(first.copied, "E000000000000001/4D5307D5/00000001/save0") &&
            Has(first.copied, "4D5307D5/profile/Player/settings.bin"),
        "the two files missing from the new folder are copied");
  Check(first.kept.size() == 1 && first.kept[0] == "config.toml", "the file already there is kept");
  Check(first.failed.empty() && !first.already_done && !first.no_legacy, "no failure on the first run");
  Check(first.bytes == save.size() + std::string("legacy settings").size(), "bytes copied");
  Check(Read(current / "E000000000000001" / "4D5307D5" / "00000001" / "save0") == save, "save bytes copied");
  Check(Read(current / "4D5307D5" / "profile" / "Player" / "settings.bin") == "legacy settings", "settings copied");
  Check(Read(current / "config.toml") == "current config", "existing file not overwritten");
  Check(Read(legacy / "config.toml") == "legacy config" &&
            Read(legacy / "E000000000000001" / "4D5307D5" / "00000001" / "save0") == save,
        "legacy folder unchanged");
  Check(fs::exists(current / sys::kLegacyUserDataMarker), "marker written");

  fs::remove(current / "E000000000000001" / "4D5307D5" / "00000001" / "save0");
  sys::LegacyUserDataCopy second = sys::CopyLegacyUserData(legacy, current);
  Check(second.already_done && second.copied.empty(), "second run copies nothing");
  Check(!fs::exists(current / "E000000000000001" / "4D5307D5" / "00000001" / "save0"), "a deleted save stays deleted");

  const fs::path fresh = root / "Documents" / "other";
  sys::LegacyUserDataCopy none = sys::CopyLegacyUserData(root / "LocalAppData" / "missing", fresh);
  Check(none.no_legacy && none.copied.empty() && !fs::exists(fresh / sys::kLegacyUserDataMarker),
        "no legacy folder: nothing copied, no marker");

#if defined(_WIN32)
  Check(!sys::LegacyUserDataFolder(root / "Documents" / "title"), "a root outside Documents maps to nothing");
  PWSTR documents = nullptr, local = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &documents)) &&
      SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local))) {
    const auto mapped = sys::LegacyUserDataFolder(fs::path(documents) / "Some Title");
    Check(mapped && *mapped == fs::path(local) / "Some Title", "Documents\\Some Title maps to LocalAppData\\Some Title");
    Check(!sys::LegacyUserDataFolder(fs::path(documents)), "Documents itself maps to nothing");
  } else {
    Check(false, "known folders");
  }
  CoTaskMemFree(documents);
  CoTaskMemFree(local);
#else
  Check(!sys::LegacyUserDataFolder(current), "no legacy folder off Windows");
#endif
  fs::remove_all(root, ec);
  std::printf("sys_user_data_copy_tests: %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
