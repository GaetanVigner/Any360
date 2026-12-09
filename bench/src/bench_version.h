// The bench's versions: each a fixed set of scenes, so a score names the set it comes from. v1 is the bench as it
// was when versions began (city, msaa, xma, stream, jobs, hdr, records), and runs as it did; v2 adds scenes on top of
// v1's, which stay as they are.
#pragma once

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace any360::bench {

constexpr std::array<std::string_view, 7> kV1Scenes = {"city", "msaa", "xma", "stream", "jobs", "hdr", "records"};
constexpr std::array<std::string_view, 6> kV2Scenes = {"exports", "exports-stream", "kernel", "xdk", "gpu", "load"};  // besides v1's

// The scenes of bench version `version` (1 or 2), as "a, b, c".
inline std::string BenchScenes(int version) {
  std::string out;
  auto add = [&](std::string_view s) { out += (out.empty() ? "" : ", ") + std::string(s); };
  for (std::string_view s : kV1Scenes) add(s);
  if (version >= 2) {
    for (std::string_view s : kV2Scenes) add(s);
  }
  return out;
}

// Whether bench version `version` has `scene`.
inline bool BenchHasScene(int version, std::string_view scene) {
  if (std::find(kV1Scenes.begin(), kV1Scenes.end(), scene) != kV1Scenes.end()) return true;
  return version >= 2 && std::find(kV2Scenes.begin(), kV2Scenes.end(), scene) != kV2Scenes.end();
}

}  // namespace any360::bench
