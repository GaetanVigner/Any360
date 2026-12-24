#include "any360/sys/version.h"

#include "any360/sys/version_generated.h"
#include "any360/sys/window_titles.h"

#include <vector>

namespace any360::sys {

const char* Version() { return ANY360_VERSION; }
const char* VersionCommit() { return ANY360_VERSION_COMMIT; }
bool VersionModified() { return ANY360_VERSION_MODIFIED != 0; }

std::string VersionText() {
  std::string text = std::string(Version()) + " (" + VersionCommit();
  if (VersionModified()) text += ", modified";
  return text + ")";
}


namespace {

constexpr std::string_view kRuntimeWord = "rexglue";
constexpr std::string_view kSeparator = " | ";

bool IsSpace(char c) { return c == ' ' || c == '\t'; }

std::string Lower(std::string_view text) {
  std::string lower(text);
  for (char& c : lower) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return lower;
}

bool NamesRuntime(std::string_view text) { return Lower(text).find(kRuntimeWord) != std::string::npos; }

std::string Trim(std::string_view text) {
  while (!text.empty() && IsSpace(text.front())) text.remove_prefix(1);
  while (!text.empty() && IsSpace(text.back())) text.remove_suffix(1);
  return std::string(text);
}

// The words of `text` that do not name the runtime, one space between them.
std::string WordsWithoutRuntime(std::string_view text) {
  std::string words;
  size_t at = 0;
  while (at < text.size()) {
    while (at < text.size() && IsSpace(text[at])) ++at;
    size_t end = at;
    while (end < text.size() && !IsSpace(text[end])) ++end;
    if (end > at) {
      const std::string_view word = text.substr(at, end - at);
      if (!NamesRuntime(word)) {
        if (!words.empty()) words += ' ';
        words += word;
      }
    }
    at = end;
  }
  return words;
}

// The part without bracketed groups naming the runtime and without words naming it; spaces collapsed to one. The
// same words on both sides of a removed group count once: a title polled across the runtime's title and Any360's
// ("mirrorsedge [rexglue-v0.10.0-Release] mirrorsedge") keeps one name.
std::string PartWithoutRuntime(std::string_view part) {
  std::vector<std::string> pieces(1);
  size_t i = 0;
  while (i < part.size()) {
    if (part[i] == '[') {
      const size_t close = part.find(']', i);
      const size_t end = close == std::string_view::npos ? part.size() : close + 1;
      if (NamesRuntime(part.substr(i, end - i))) {
        i = end;
        pieces.emplace_back();
        continue;
      }
    }
    pieces.back() += part[i++];
  }
  std::string words;
  std::string last;
  for (const std::string& piece : pieces) {
    const std::string kept = WordsWithoutRuntime(piece);
    if (kept.empty()) continue;
    if (!last.empty() && Lower(kept) == Lower(last)) continue;
    if (!words.empty()) words += ' ';
    words += kept;
    last = kept;
  }
  return words;
}

}  // namespace

std::string WindowTitleWithoutRuntime(std::string_view title) {
  const size_t tagged = title.find(" | Any360 ");
  if (tagged != std::string_view::npos) title = title.substr(0, tagged);
  constexpr std::string_view kBareTag = "Any360 ";
  if (title.substr(0, kBareTag.size()) == kBareTag && title.size() > kBareTag.size() &&
      title[kBareTag.size()] >= '0' && title[kBareTag.size()] <= '9') {
    title = {};
  }
  std::string result;
  while (true) {
    const size_t cut = title.find(kSeparator);
    const std::string part = PartWithoutRuntime(Trim(title.substr(0, cut)));
    if (!part.empty()) {
      if (!result.empty()) result += kSeparator;
      result += part;
    }
    if (cut == std::string_view::npos) break;
    title.remove_prefix(cut + kSeparator.size());
  }
  return result;
}

std::string TitleWithVersion(std::string_view title) {
  return WindowTitleWithoutRuntime(title) + " | Any360 " + VersionText();
}

bool WindowTitleNamesRuntime(std::string_view title) { return NamesRuntime(title); }

std::string WindowTitleShown(std::string_view title) {
  return NamesRuntime(title) ? WindowTitle(title) : std::string(title);
}

std::string WindowGameName(std::string_view title) {
  const std::string clean = WindowTitleWithoutRuntime(title);
  return clean.substr(0, clean.find(kSeparator));
}

std::string WindowTitle(std::string_view title) {
  const std::string clean = WindowTitleWithoutRuntime(title);
  if (clean.empty()) return "Any360 " + VersionText();
  return clean + std::string(" | Any360 ") + VersionText();
}

std::string WindowDisplayName(std::string_view name) {
  static constexpr std::string_view kSigns[] = {"\xE2\x84\xA2", "\xC2\xAE", "\xC2\xA9"};  // TM, (R), (C)
  std::string kept;
  for (size_t i = 0; i < name.size();) {
    bool sign = false;
    for (std::string_view s : kSigns) {
      if (name.substr(i, s.size()) == s) {
        i += s.size();
        sign = true;
        break;
      }
    }
    if (!sign) kept += name[i++];
  }
  std::string words;
  for (size_t at = 0; at < kept.size();) {
    while (at < kept.size() && IsSpace(kept[at])) ++at;
    size_t end = at;
    while (end < kept.size() && !IsSpace(kept[end])) ++end;
    if (end > at) {
      if (!words.empty()) words += ' ';
      words.append(kept, at, end - at);
    }
    at = end;
  }
  return words;
}

std::string WindowTitle(std::string_view title, std::string_view display_name) {
  return WindowTitle(title, display_name, {});
}

std::string WindowTitle(std::string_view title, std::string_view display_name, std::string_view runtime_name) {
  const std::string name = WindowDisplayName(display_name);
  if (name.empty()) return WindowTitle(title);
  const std::string clean = WindowTitleWithoutRuntime(title);
  // The game's part as the window has it, before any Any360 tag: the runtime's own name carries its build stamp, or
  // is `runtime_name` once Any360 dropped that stamp itself.
  std::string_view untagged = title.substr(0, title.find(" | Any360 "));
  const std::string_view game = untagged.substr(0, untagged.find(kSeparator));
  const std::string runtime_game = WindowTitleWithoutRuntime(runtime_name);
  const bool runtime_named = NamesRuntime(game) || (!runtime_game.empty() && Trim(game) == runtime_game);
  if (!clean.empty() && !runtime_named) return WindowTitle(title);
  // The parts after the game's (a resolution, a frame rate) stay. A game part that was the stamp alone left nothing in
  // `clean`: every part of it is one of those.
  std::string rest = clean;
  if (!PartWithoutRuntime(Trim(game)).empty()) {
    const size_t cut = clean.find(kSeparator);
    rest = cut == std::string::npos ? std::string() : clean.substr(cut + kSeparator.size());
  }
  return WindowTitle(rest.empty() ? name : name + std::string(kSeparator) + rest);
}

}  // namespace any360::sys
