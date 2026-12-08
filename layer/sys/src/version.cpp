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

std::string TitleWithVersion(std::string_view title) {
  constexpr std::string_view kTag = " | Any360 ";
  const size_t tagged = title.rfind(kTag);
  if (tagged != std::string_view::npos) title = title.substr(0, tagged);
  return std::string(title) + std::string(kTag) + VersionText();
}

}  // namespace any360::sys
