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
  const std::string titled = "Game | 1280x720 | Any360 " + VersionText();
  Check(TitleWithVersion("Game | 1280x720") == titled, "TitleWithVersion appends the Any360 tag");
  Check(TitleWithVersion(titled) == titled, "TitleWithVersion keeps one tag on a tagged title");
  Check(TitleWithVersion("Game | 1280x720 | Any360 0.0.1 (0000000)") == titled,
        "TitleWithVersion replaces another build's tag");
  Check(TitleWithVersion("") == " | Any360 " + VersionText(), "TitleWithVersion of an empty title");
  Check(TitleWithVersion("Simpsons [rexglue-v0.8.0-Release] | 1280x720") ==
            "Simpsons | 1280x720 | Any360 " + VersionText(),
        "TitleWithVersion drops the runtime's build stamp");
  const std::string tag = " | Any360 " + VersionText();
  Check(WindowTitle("Simpsons [rexglue-v0.8.0-Release]") == "Simpsons" + tag,
        "WindowTitle drops the runtime's build stamp");
  Check(WindowTitle("Test Drive Unlimited [rexglue-v0.7.5.38-dev.gb27f3f74-Debug]") == "Test Drive Unlimited" + tag,
        "WindowTitle keeps a game name of several words");
  Check(WindowTitle("Crackdown | 1280x720 | 60 FPS") == "Crackdown | 1280x720 | 60 FPS" + tag,
        "WindowTitle keeps the game's own parts");
  Check(WindowTitle("Game [ReXGlue v0.10.0] | 1280x720 | ReXGlue") == "Game | 1280x720" + tag,
        "WindowTitle drops other runtime words and parts, any case");
  Check(WindowTitle("Game [Disc 1] [rexglue-v0.8.0-Release]") == "Game [Disc 1]" + tag,
        "WindowTitle keeps the game's own brackets");
  Check(WindowTitle("Simpsons" + tag) == "Simpsons" + tag, "WindowTitle keeps one tag on a tagged title");
  Check(WindowTitle("Simpsons [rexglue-v0.8.0-Release] | Any360 0.0.1 (0000000)") == "Simpsons" + tag,
        "WindowTitle replaces another build's tag and the stamp before it");
  Check(WindowTitle(WindowTitle("Simpsons [rexglue-v0.8.0-Release]")) == "Simpsons" + tag,
        "WindowTitle is stable when applied twice");
  Check(WindowTitle("") == "Any360 " + VersionText(), "WindowTitle of an empty title");
  Check(WindowTitle("[rexglue-v0.8.0-Release]") == "Any360 " + VersionText(), "WindowTitle of a bare stamp");
  Check(WindowTitle(WindowTitle("")) == "Any360 " + VersionText(), "WindowTitle keeps a bare tag");
  Check(WindowTitle("Any360 Bench") == "Any360 Bench" + tag, "WindowTitle keeps a game named Any360 <word>");
  for (const char* raw : {"Simpsons [rexglue-v0.8.0-Release]", "A [REXGLUE] | rexglue-x | b ReXGlue c", "",
                          "Game | Any360 0.0.1 (0000000)"}) {
    std::string lower = WindowTitle(raw);
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    Check(lower.find("rexglue") == std::string::npos, "WindowTitle names no runtime, any case");
  }
  Check(WindowGameName("Crackdown | 1280x720 | Any360 0.0.1 (0000000)") == "Crackdown", "WindowGameName");
  Check(WindowGameName("Simpsons [rexglue-v0.8.0-Release]") == "Simpsons", "WindowGameName drops the stamp");
  Check(WindowGameName("") == "", "WindowGameName of an empty title");
  std::printf("sys_version_tests: Any360 %s, %s\n", VersionText().c_str(), failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
