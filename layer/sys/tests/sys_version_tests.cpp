// Any360's version as a build reports it (include/any360/sys/version.h): MAJOR.MINOR.N, a commit, the text form.
#include <cctype>
#include <cstdio>
#include <string>

#include "any360/sys/version.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

bool IsVersion(const std::string& text) {
  int dots = 0;
  bool digit = false;
  for (char c : text) {
    if (c == '.') {
      if (!digit) return false;
      ++dots;
      digit = false;
    } else if (std::isdigit(static_cast<unsigned char>(c))) {
      digit = true;
    } else {
      return false;
    }
  }
  return dots == 2 && digit;
}

}  // namespace

int main() {
  using namespace any360::sys;
  const std::string version = Version();
  Check(IsVersion(version), "Version() is MAJOR.MINOR.N");
  Check(version.substr(version.rfind('.') + 1) != "0", "the commit count was read from the repository");
  const std::string commit = VersionCommit();
  Check(!commit.empty() && commit != "unknown", "VersionCommit() names the build's commit");
  std::string expected = version + " (" + commit + (VersionModified() ? ", modified" : "") + ")";
  Check(VersionText() == expected, "VersionText() is \"<version> (<commit>[, modified])\"");
  std::printf("sys_version_tests: Any360 %s, %s\n", VersionText().c_str(), failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
