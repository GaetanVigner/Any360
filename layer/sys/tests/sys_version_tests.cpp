// Any360's version as a build reports it (include/any360/sys/version.h): MAJOR.MINOR.N, a commit, the text form.
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "any360/sys/png.h"
#include "any360/sys/title_name.h"
#include "mini_png.h"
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

void Put16(std::vector<uint8_t>& out, uint16_t v) { out.insert(out.end(), {uint8_t(v >> 8), uint8_t(v)}); }
void Put32(std::vector<uint8_t>& out, uint32_t v) {
  out.insert(out.end(), {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)});
}
void Put64(std::vector<uint8_t>& out, uint64_t v) { Put32(out, uint32_t(v >> 32)), Put32(out, uint32_t(v)); }

std::vector<uint8_t> Xstc(uint32_t language) {
  std::vector<uint8_t> out{'X', 'S', 'T', 'C'};
  Put32(out, 1), Put32(out, 4), Put32(out, language);
  return out;
}

std::vector<uint8_t> Xstr(std::initializer_list<std::pair<uint16_t, std::string>> strings) {
  std::vector<uint8_t> body;
  Put16(body, uint16_t(strings.size()));
  for (const auto& [id, text] : strings) {
    Put16(body, id), Put16(body, uint16_t(text.size()));
    body.insert(body.end(), text.begin(), text.end());
  }
  std::vector<uint8_t> out{'X', 'S', 'T', 'R'};
  Put32(out, 1), Put32(out, uint32_t(body.size()));
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

struct XdbfEntry {
  uint16_t section;
  uint64_t id;
  std::vector<uint8_t> data;
};

// An XDBF database as tools/test_title_metadata.py builds one: header, entries, one free slot, then the data.
std::vector<uint8_t> Xdbf(std::initializer_list<XdbfEntry> entries) {
  std::vector<uint8_t> out{'X', 'D', 'B', 'F'}, data;
  Put32(out, 0x10000), Put32(out, uint32_t(entries.size())), Put32(out, uint32_t(entries.size())), Put32(out, 1),
      Put32(out, 1);
  for (const XdbfEntry& entry : entries) {
    Put16(out, entry.section), Put64(out, entry.id), Put32(out, uint32_t(data.size())), Put32(out, uint32_t(entry.data.size()));
    data.insert(data.end(), entry.data.begin(), entry.data.end());
  }
  Put32(out, uint32_t(data.size())), Put32(out, 0);
  out.insert(out.end(), data.begin(), data.end());
  return out;
}

}  // namespace

int main(int argc, char** argv) {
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

  // The display name: it takes the place of the name the runtime gave the window (the app id and its build stamp).
  Check(WindowDisplayName("The Simpsons\xE2\x84\xA2 Game") == "The Simpsons Game", "WindowDisplayName drops TM");
  Check(WindowDisplayName(" Mirror's Edge\xE2\x84\xA2 ") == "Mirror's Edge", "WindowDisplayName trims");
  Check(WindowDisplayName("A\xC2\xAE  B\xC2\xA9") == "A B", "WindowDisplayName drops (R), (C), collapses spaces");
  Check(WindowDisplayName("D\xC3\xA9mo") == "D\xC3\xA9mo", "WindowDisplayName keeps other UTF-8");
  Check(WindowTitle("tdu [rexglue-v0.8.0-Release]", "Test Drive Unlimited") == "Test Drive Unlimited" + tag,
        "WindowTitle(title, name): the display name replaces the runtime's name");
  Check(WindowTitle("simpsons [rexglue-v0.8.0-Release]", "The Simpsons\xE2\x84\xA2 Game") == "The Simpsons Game" + tag,
        "WindowTitle(title, name) shows the display name without its trademark sign");
  Check(WindowTitle("tdu [rexglue-v0.8.0-Release] | 1280x720", "Test Drive Unlimited") ==
            "Test Drive Unlimited | 1280x720" + tag,
        "WindowTitle(title, name) keeps the parts after the game's");
  Check(WindowTitle("[rexglue-v0.8.0-Release] | 1280x720", "Test Drive Unlimited") ==
            "Test Drive Unlimited | 1280x720" + tag,
        "WindowTitle(title, name) of a bare stamp and a resolution");
  Check(WindowTitle("tdu [rexglue-v0.8.0-Release]", "") == "tdu" + tag,
        "WindowTitle(title, name): an empty display name leaves the app id");
  Check(WindowTitle("tdu [rexglue-v0.8.0-Release]", " \xE2\x84\xA2 ") == "tdu" + tag,
        "WindowTitle(title, name): a name of signs and spaces is empty");
  Check(WindowTitle("", "Test Drive Unlimited") == "Test Drive Unlimited" + tag,
        "WindowTitle(title, name) of an empty title");
  Check(WindowTitle("Any360 0.0.1 (0000000)", "Test Drive Unlimited") == "Test Drive Unlimited" + tag,
        "WindowTitle(title, name) of a bare tag");
  Check(WindowTitle("Crackdown Recompiled | 1280x720", "Crackdown") == "Crackdown Recompiled | 1280x720" + tag,
        "WindowTitle(title, name): a title that named its window keeps its name");
  Check(WindowTitle("Crackdown Recompiled | 1280x720" + tag, "Crackdown") == "Crackdown Recompiled | 1280x720" + tag,
        "WindowTitle(title, name) keeps a tagged title's own name");
  {
    const std::string once = WindowTitle("tdu [rexglue-v0.8.0-Release] | 1280x720", "Test Drive Unlimited");
    Check(WindowTitle(once, "Test Drive Unlimited") == once, "WindowTitle(title, name) is stable when applied twice");
    Check(WindowTitle(once) == once, "WindowTitle keeps a display-named title");
    Check(WindowTitle("tdu [rexglue-v0.8.0-Release] | Any360 0.0.1 (0000000)", "Test Drive Unlimited") ==
              "Test Drive Unlimited" + tag,
          "WindowTitle(title, name) replaces another build's tag");
    std::string lower = WindowTitle("x [REXGLUE-v1] | ReXGlue", "Game");
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    Check(lower == "game" + std::string(" | any360 ") + [&] {
            std::string t = VersionText();
            for (char& c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return t;
          }(),
          "WindowTitle(title, name) names no runtime");
  }

  // ReXGlue v0.10.0 (Mirror's Edge): the runtime's title, then Any360's, as a release check printed both polled titles.
  {
    const std::string seen = "mirrorsedge [rexglue-v0.10.0-Release] mirrorsedge | Any360 0.1.824 (781573ef)";
    Check(WindowTitle(seen) == "mirrorsedge" + tag, "WindowTitle: v0.10.0 stamp between two app ids, tagged");
    Check(WindowTitle(seen, "Mirror's Edge\xE2\x84\xA2") == "Mirror's Edge" + tag,
          "WindowTitle(title, name): v0.10.0 stamp between two app ids, tagged");
    Check(WindowTitle("mirrorsedge [rexglue-v0.10.0-Release]") == "mirrorsedge" + tag, "WindowTitle: v0.10.0 stamp");
    Check(WindowTitle("mirrorsedge [rexglue-v0.10.0-Release]", "Mirror's Edge") == "Mirror's Edge" + tag,
          "WindowTitle(title, name): v0.10.0 stamp");
    Check(WindowTitle("mirrorsedge [rexglue-v0.10.0-Release] mirrorsedge") == "mirrorsedge" + tag,
          "WindowTitle: the same name on both sides of the stamp counts once");
    Check(WindowTitle("mirrorsedge [rexglue-v0.10.0-Debug] | Any360 0.1.824 (781573ef)", "Mirror's Edge") ==
              "Mirror's Edge" + tag,
          "WindowTitle(title, name): v0.10.0 Debug stamp, another build's tag");
    Check(WindowTitle("mirrorsedge [rexglue-v0.10.0-Release]" + tag) == "mirrorsedge" + tag,
          "WindowTitle: v0.10.0 stamp before this build's tag");
    Check(WindowTitle("Game [rexglue-v0.10.0-Release] Two") == "Game Two" + tag,
          "WindowTitle keeps different words on both sides of the stamp");
    Check(WindowTitle("Game Game [rexglue-v0.10.0-Release]") == "Game Game" + tag,
          "WindowTitle keeps a name that repeats a word itself");
    // Any360 retitled the window before the display name was known (the window title watch, window_titles.h): the app
    // id the runtime gave it still takes the display name, once.
    const std::string early = WindowTitle("mirrorsedge [rexglue-v0.10.0-Release]");
    Check(WindowTitle(early, "Mirror's Edge") == early, "WindowTitle(title, name) keeps a name it cannot tell the runtime's");
    const std::string named = WindowTitle(early, "Mirror's Edge", "mirrorsedge [rexglue-v0.10.0-Release]");
    Check(named == "Mirror's Edge" + tag, "WindowTitle(title, name, runtime name) replaces the retitled app id");
    Check(WindowTitle(named, "Mirror's Edge", "mirrorsedge") == named, "WindowTitle(title, name, runtime name) is stable");
    Check(WindowTitle("mirrorsedge | Any360 0.1.824 (781573ef) ", "Mirror's Edge", "mirrorsedge") == "Mirror's Edge" + tag,
          "WindowTitle(title, name, runtime name) replaces another build's tag");
    Check(WindowTitle("mirrorsedge | 1280x720" + tag, "Mirror's Edge", "mirrorsedge") ==
              "Mirror's Edge | 1280x720" + tag,
          "WindowTitle(title, name, runtime name) keeps the parts after the game's");
    Check(WindowTitle("Crackdown Recompiled | 1280x720" + tag, "Crackdown", "crackdown") ==
              "Crackdown Recompiled | 1280x720" + tag,
          "WindowTitle(title, name, runtime name): a title that named its window keeps its name");
    Check(WindowTitle(early, "", "mirrorsedge") == early, "WindowTitle(title, name, runtime name): no display name");
  }

  // The display name from the executable's SPA (XDBF): string 0x8000 in the XSTC default language.
  {
    const std::vector<uint8_t> spa = Xdbf({
        {1, 0x58535443, Xstc(4)},
        {3, 1, Xstr({{0x8000, "Demo\xE2\x84\xA2"}, {10, "First"}})},
        {3, 4, Xstr({{10, "Premier"}, {0x8000, "D\xC3\xA9mo"}})},
    });
    Check(XdbfTitleName(spa.data(), spa.size()) == "D\xC3\xA9mo", "XdbfTitleName reads the default language's title");
    const std::vector<uint8_t> english = Xdbf({{3, 1, Xstr({{10, "First"}, {0x8000, "Demo"}})}});
    Check(XdbfTitleName(english.data(), english.size()) == "Demo", "XdbfTitleName: English without XSTC");
    const std::vector<uint8_t> none = Xdbf({{3, 1, Xstr({{10, "First"}})}});
    Check(XdbfTitleName(none.data(), none.size()).empty(), "XdbfTitleName: no title string");
    Check(XdbfTitleName(spa.data(), 20).empty(), "XdbfTitleName: shorter than a header");
    Check(XdbfTitleName(spa.data(), spa.size() - 3).empty(), "XdbfTitleName: a table cut short");
    std::vector<uint8_t> bad = spa;
    bad[0] = 'Y';
    Check(XdbfTitleName(bad.data(), bad.size()).empty(), "XdbfTitleName: not XDBF");
    Check(XdbfTitleName(nullptr, 0).empty(), "XdbfTitleName of nothing");

    // An XEX2 header in guest memory with a resource list: one other resource, then the SPA under the title id.
    std::vector<uint8_t> memory(0x4000);
    const Guest g{memory.data()};
    const uint32_t header = 0x100, info = 0x400, spa_at = 0x1000;
    g.Store32(header + 0x14, 2);
    g.Store32(header + 0x18, 0x00010001), g.Store32(header + 0x1C, 0);
    g.Store32(header + 0x20, 0x000002FF), g.Store32(header + 0x24, info - header);
    g.Store32(info, 4 + 2 * 16);
    std::memcpy(g.host(info + 4), "media\0\0\0", 8);
    g.Store32(info + 12, 0x2000), g.Store32(info + 16, 4);
    std::memcpy(g.host(info + 20), "4d5307dc", 8);
    g.Store32(info + 28, spa_at), g.Store32(info + 32, uint32_t(spa.size()));
    std::memcpy(g.host(spa_at), spa.data(), spa.size());
    Check(XexTitleName(g, header, 0x4D5307DC) == "D\xC3\xA9mo", "XexTitleName finds the SPA under the title id");
    Check(XexTitleName(g, header, 0x12345678).empty(), "XexTitleName: no resource for another title id");
    Check(XexTitleName(g, 0, 0x4D5307DC).empty(), "XexTitleName: no header");
    g.Store32(header + 0x20, 0x00020104);
    Check(XexTitleName(g, header, 0x4D5307DC).empty(), "XexTitleName: no resource list");
  }

  // The title image (the icon): image 0x8000 of the SPA, a PNG file.
  {
    const std::vector<uint8_t> png = test::MiniPng(2, 2, {0xFF0000FFu, 0xFF00FF00u, 0xFFFF0000u, 0x80FFFFFFu});
    const std::vector<uint8_t> spa = Xdbf({
        {2, 0x10, test::MiniPng(1, 1, {0xFF000000u})},
        {2, 0x8000, png},
        {3, 1, Xstr({{0x8000, "Demo"}})},
    });
    Check(XdbfTitleImage(spa.data(), spa.size()) == png, "XdbfTitleImage reads image 0x8000");
    RgbaImage decoded;
    Check(DecodePng(XdbfTitleImage(spa.data(), spa.size()), decoded) && decoded.width == 2 && decoded.height == 2 &&
              decoded.at(1, 1) == 0x80FFFFFFu,
          "the title image decodes");
    const std::vector<uint8_t> no_image = Xdbf({{2, 0x10, png}, {3, 1, Xstr({{0x8000, "Demo"}})}});
    Check(XdbfTitleImage(no_image.data(), no_image.size()).empty(), "XdbfTitleImage: no image 0x8000 (default icon)");
    const std::vector<uint8_t> not_png = Xdbf({{2, 0x8000, {1, 2, 3, 4, 5, 6, 7, 8, 9}}});
    Check(XdbfTitleImage(not_png.data(), not_png.size()).empty(), "XdbfTitleImage: not a PNG file");
    const std::vector<uint8_t> image_last = Xdbf({{3, 1, Xstr({{0x8000, "Demo"}})}, {2, 0x8000, png}});
    Check(XdbfTitleImage(image_last.data(), image_last.size()) == png, "XdbfTitleImage: the image last");
    Check(XdbfTitleImage(image_last.data(), image_last.size() - 5).empty(), "XdbfTitleImage: an image cut short");
    Check(XdbfTitleImage(nullptr, 0).empty(), "XdbfTitleImage of nothing");

    std::vector<uint8_t> memory(0x8000);
    const Guest g{memory.data()};
    const uint32_t header = 0x100, info = 0x400, spa_at = 0x1000;
    g.Store32(header + 0x14, 1);
    g.Store32(header + 0x18, 0x000002FF), g.Store32(header + 0x1C, info - header);
    g.Store32(info, 4 + 16);
    std::memcpy(g.host(info + 4), "4D5307DC", 8);
    g.Store32(info + 12, spa_at), g.Store32(info + 16, uint32_t(spa.size()));
    std::memcpy(g.host(spa_at), spa.data(), spa.size());
    Check(XexTitleImage(g, header, 0x4D5307DC) == png, "XexTitleImage finds the SPA's image under the title id");
    Check(XexTitleName(g, header, 0x4D5307DC) == "Demo", "XexTitleName from the same SPA");
    Check(XexTitleImage(g, header, 0x12345678).empty(), "XexTitleImage: another title id");
    Check(XexTitleImage(g, 0, 0x4D5307DC).empty(), "XexTitleImage: no header");
  }

  // sys_version_tests <spa file>...: the display name each SPA (tools/title_metadata.py's spa()) gives a window.
  for (int i = 1; i < argc; ++i) {
    std::ifstream file(argv[i], std::ios::binary);
    const std::vector<uint8_t> blob((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const std::string name = XdbfTitleName(blob.data(), blob.size());
    std::printf("%s: \"%s\" -> \"%s\"\n", argv[i], name.c_str(), WindowDisplayName(name).c_str());
    Check(!WindowDisplayName(name).empty(), "the SPA file has a display name");
  }
  std::printf("sys_version_tests: Any360 %s, %s\n", VersionText().c_str(), failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
