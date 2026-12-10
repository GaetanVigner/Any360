// TextureCache::View's per-draw path on a real device (skipped without one): N textures viewed once (uploaded), then
// 2500 views a frame in a random order, as a draw binding a different texture each time asks for them: ns a call
// under a write watch (as the titles and the bench run) and without one, beside TextureFetch::Parse. Then a texture
// rewritten and viewed again a frame (the watched write's whole path: hash, load, staging, the copy submitted and
// waited for). Uses the public API only, so the same source measures any version.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#include "any360/gfx/vulkan/textures.h"

namespace {

using namespace any360::gfx;

constexpr uint32_t kMemory = 0x2000000, kSize = 64;

void Fetch(uint32_t base, uint32_t (&d)[6]) {
  d[0] = 2u | (kSize / 32) << 22 | 1u << 31;  // tiled
  d[1] = base | 6u | 2u << 6;                 // k_8_8_8_8, 8-in-32
  d[2] = (kSize - 1) | (kSize - 1) << 13;
  d[3] = (0u | 1u << 3 | 2u << 6 | 3u << 9) << 1;
  d[4] = 0;
  d[5] = 1u << 9;
}

uint64_t g_rng = 0x2545F4914F6CDD1Dull;
uint32_t Pick(uint32_t n) {
  g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17;
  return uint32_t(g_rng >> 20) % n;
}

}  // namespace

int main(int argc, char** argv) {
  vk::DeviceOptions options;
  if (argc > 1) options.prefer = argv[1];
  vk::Device device;
  if (!device.Create(options)) {
    std::printf("gfx_texture_view_bench: skipped (%s)\n", device.error().c_str());
    return 0;
  }
  auto* memory = static_cast<uint8_t*>(::operator new(kMemory, std::align_val_t(65536)));
  for (uint32_t i = 0; i < kMemory; ++i) memory[i] = uint8_t(i * 2654435761u >> 24);
  for (bool watched : {true, false}) {
    for (uint32_t textures : {16u, 64u}) {
      vk::TextureCache cache(device, memory, kMemory);
      if (watched) cache.SetMemoryWatch([](uint32_t, uint32_t) {});
      std::vector<std::array<uint32_t, 6>> fetches(textures);
      std::string error;
      for (uint32_t i = 0; i < textures; ++i) {
        uint32_t d[6];
        Fetch(0x100000 + i * 0x10000, d);
        std::copy(d, d + 6, fetches[i].begin());
        if (!cache.View(d, vk::TextureCache::ViewType::k2DArray, error)) {
          std::printf("view: %s\n", error.c_str());
          return 1;
        }
      }
      std::vector<uint32_t> order(2500);
      for (auto& o : order) o = Pick(textures);
      double best_view = 1e30, best_parse = 1e30;
      uint64_t sink = 0;
      for (int round = 0; round < 400; ++round) {
        if (!watched) cache.NewFrame();
        auto t0 = std::chrono::steady_clock::now();
        for (uint32_t o : order) sink += uint64_t(cache.View(fetches[o].data(), vk::TextureCache::ViewType::k2DArray, error));
        auto t1 = std::chrono::steady_clock::now();
        best_view = std::min(best_view, double(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
        t0 = std::chrono::steady_clock::now();
        for (uint32_t o : order) sink += vk::TextureFetch::Parse(fetches[o].data()).width;
        t1 = std::chrono::steady_clock::now();
        best_parse = std::min(best_parse, double(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
      }
      std::printf("View, %s, %u textures: %.2f ns a call (first frame view included: %u uploads); Parse %.2f ns (%llu)\n",
                  watched ? "watched" : "unwatched (hashed once a frame)", textures, best_view / order.size(),
                  cache.uploads(), best_parse / order.size(), (unsigned long long)(sink & 1));
    }
  }
  // A 256x256 texture rewritten and viewed again, as the city streams one a frame: View's whole path, the copy
  // submitted and waited for (no recorder), split by the cache's own counters.
  {
    vk::TextureCache cache(device, memory, kMemory);
    cache.SetMemoryWatch([](uint32_t, uint32_t) {});
    uint32_t d[6];
    Fetch(0x400000, d);
    d[0] = 2u | (256 / 32) << 22 | 1u << 31;
    d[2] = 255 | 255u << 13;
    std::string error;
    cache.View(d, vk::TextureCache::ViewType::k2DArray, error);
    const int frames = 300;
    double total = 0;
    const uint64_t hash0 = cache.ns_hash(), load0 = cache.ns_load(), copy0 = cache.ns_upload_copy();
    for (int f = 0; f < frames; ++f) {
      for (uint32_t i = 0; i < 256 * 256 * 4; i += 64) memory[0x400000 + i] = uint8_t(memory[0x400000 + i] + 1);
      cache.MemoryChanged(0x400000, 0x400000 + 256 * 256 * 4);
      const auto t0 = std::chrono::steady_clock::now();
      cache.View(d, vk::TextureCache::ViewType::k2DArray, error);
      total += double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    }
    std::printf("256x256 k_8_8_8_8 rewritten a frame: View %.1f us (hash %.1f, load %.1f, staging %.1f; the rest the copy "
                "submitted and waited for), %u uploads\n",
                total / frames / 1000, double(cache.ns_hash() - hash0) / frames / 1000, double(cache.ns_load() - load0) / frames / 1000,
                double(cache.ns_upload_copy() - copy0) / frames / 1000, cache.uploads());
  }
  ::operator delete(memory, std::align_val_t(65536));
  return 0;
}
