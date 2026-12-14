#include "any360/sys/version.h"

#include "any360/sys/version_generated.h"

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

// The part without bracketed groups naming the runtime and without words naming it; spaces collapsed to one.
std::string PartWithoutRuntime(std::string_view part) {
  std::string kept;
  size_t i = 0;
  while (i < part.size()) {
    if (part[i] == '[') {
      const size_t close = part.find(']', i);
      const size_t end = close == std::string_view::npos ? part.size() : close + 1;
      if (NamesRuntime(part.substr(i, end - i))) {
        i = end;
        continue;
      }
    }
    kept += part[i++];
  }
  std::string words;
  size_t at = 0;
  while (at < kept.size()) {
    while (at < kept.size() && IsSpace(kept[at])) ++at;
    size_t end = at;
    while (end < kept.size() && !IsSpace(kept[end])) ++end;
    if (end > at) {
      const std::string_view word(kept.data() + at, end - at);
      if (!NamesRuntime(word)) {
        if (!words.empty()) words += ' ';
        words += word;
      }
    }
    at = end;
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

std::string WindowGameName(std::string_view title) {
  const std::string clean = WindowTitleWithoutRuntime(title);
  return clean.substr(0, clean.find(kSeparator));
}

std::string WindowTitle(std::string_view title) {
  const std::string clean = WindowTitleWithoutRuntime(title);
  if (clean.empty()) return "Any360 " + VersionText();
  return clean + std::string(" | Any360 ") + VersionText();
}

}  // namespace any360::sys
