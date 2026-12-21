// any360::sys::HostNameIgnoringCase and EntryXexName on a temporary folder: the exact name first, else the entry in
// another case (a disc's DEFAULT.XEX), else nothing; a folder named default.xex is no entry executable.
// Run: sys_host_names_tests
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "any360/sys/host_names.h"

namespace fs = std::filesystem;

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
  fs::remove_all(root, ec);
  std::printf("sys_host_names_tests: %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
