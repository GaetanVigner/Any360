// any360::sys::HostNameIgnoringCase and EntryXexName on a temporary folder: the exact name first, else the entry in
// another case (a disc's DEFAULT.XEX), else nothing; a folder named default.xex is no entry executable. Then a
// case-sensitive folder (Windows' per-folder flag, any folder on Linux): the entry executable and guest paths in
// another case resolve through FileSystem to the files as the disc names them.
// Run: sys_host_names_tests
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "any360/sys/files.h"
#include "any360/sys/host_names.h"

#if defined(_WIN32)
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

bool MakeCaseSensitive(const fs::path& folder) {
#if defined(_WIN32)
  const HANDLE h = CreateFileW(folder.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  FILE_CASE_SENSITIVE_INFO info{FILE_CS_FLAG_CASE_SENSITIVE_DIR};
  const bool ok = SetFileInformationByHandle(h, FileCaseSensitiveInfo, &info, sizeof(info)) != 0;
  CloseHandle(h);
  return ok;
#else
  return true;
#endif
}

}  // namespace

int main() {
  int failures = 0;
  auto check = [&](bool ok, const char* what) {
    if (!ok) {
      std::printf("FAILED: %s\n", what);
      ++failures;
    }
  };
  const fs::path root = fs::temp_directory_path() / "any360_sys_host_names_tests";
  std::error_code ec;
  fs::remove_all(root, ec);
  const fs::path upper = root / "upper", lower = root / "lower", none = root / "none", dir = root / "dir";
  fs::create_directories(upper);
  fs::create_directories(lower);
  fs::create_directories(none);
  fs::create_directories(dir / "default.xex");
  std::ofstream(upper / "DEFAULT.XEX") << "XEX2";
  std::ofstream(upper / "BURNOUTUPDATE.XEX") << "XEX2";
  std::ofstream(lower / "default.xex") << "XEX2";
  std::ofstream(none / "other.xex") << "XEX2";

  const std::string upper_name = any360::sys::EntryXexName(upper);
  check(upper_name == "DEFAULT.XEX" || upper_name == "default.xex", "upper-case DEFAULT.XEX found");
  check(fs::is_regular_file(upper / upper_name), "the name found opens");
  check(any360::sys::EntryXexName(lower) == "default.xex", "lower-case default.xex found as itself");
  check(any360::sys::EntryXexName(none).empty(), "no entry executable: empty");
  check(any360::sys::EntryXexName(dir).empty(), "a folder named default.xex: empty");
  check(any360::sys::EntryXexName(root / "missing").empty(), "a missing folder: empty");
  const std::string update = any360::sys::HostNameIgnoringCase(upper, "BurnoutUpdate.xex");
  check(update == "BURNOUTUPDATE.XEX" || update == "BurnoutUpdate.xex", "another file in another case");
  check(any360::sys::HostNameIgnoringCase(upper, "default.xe").empty(), "a shorter name matches nothing");
  std::printf("sys_host_names_tests: DEFAULT.XEX folder gives \"%s\"\n", upper_name.c_str());

  const fs::path disc = root / "disc";
  fs::create_directories(disc);
  if (MakeCaseSensitive(disc)) {
    fs::create_directories(disc / "Media");
    if (MakeCaseSensitive(disc / "Media")) {
      std::ofstream(disc / "DEFAULT.XEX") << "XEX2";
      std::ofstream(disc / "Media" / "Track.BIN") << "data";
      check(!fs::exists(disc / "default.xex"), "the disc folder is case-sensitive");
      check(any360::sys::EntryXexName(disc) == "DEFAULT.XEX", "case-sensitive folder: DEFAULT.XEX as named");
      any360::sys::FileSystem files;
      files.Mount("\\Device\\Cdrom0", disc, true);
      files.Link("game:", "\\Device\\Cdrom0");
      check(files.Resolve("game:\\default.xex") == disc / "DEFAULT.XEX", "game:\\default.xex resolves to DEFAULT.XEX");
      check(files.Resolve("game:\\MEDIA\\track.bin") == disc / "Media" / "Track.BIN", "every part in another case");
      any360::sys::FileSystem::HostEntry entry;
      files.Resolve("game:\\media\\missing.bin", nullptr, &entry);
      check(!entry.exists, "a missing file in a folder found in another case does not exist");
      check(files.Resolve("game:\\nowhere\\track.bin").empty(), "a missing folder resolves to nothing");
    } else {
      check(false, "the Media folder is made case-sensitive");
    }
  } else {
    std::printf("sys_host_names_tests: no case-sensitive folder on this volume, guest path case checks skipped\n");
  }
  fs::remove_all(root, ec);
  std::printf("sys_host_names_tests: %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
