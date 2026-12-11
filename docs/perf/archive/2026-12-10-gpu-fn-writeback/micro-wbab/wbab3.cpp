// Interleaved: the shipped WriteBackTiled against its core loop alone (same walk, same tables), 256x256 and 512x128
// colour, warm; medians of 4001 alternating calls each, cycles a 64-byte line. Machine noise hits both alike.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include <intrin.h>
#include <tmmintrin.h>

#include "any360/gfx/command_processor.h"
#include "any360/gfx/vulkan/write_back.h"

namespace any360::gfx {
uint32_t GpuSwap(uint32_t value, Endian) { return value; }
}  // namespace any360::gfx
namespace any360::gfx::vk {
uint32_t FloatTo20e4(float) { return 0; }
int32_t TiledOffset2D(int32_t x, int32_t y, uint32_t pitch, uint32_t bytes_per_block_log2) {
  pitch = (pitch + 31) & ~31u;
  const int32_t macro = ((x >> 5) + (y >> 5) * int32_t(pitch >> 5)) << (bytes_per_block_log2 + 7);
  const int32_t micro = ((x & 7) + ((y & 0xE) << 2)) << bytes_per_block_log2;
  const int32_t offset = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return ((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) +
         (offset & 0x3F);
}
}  // namespace any360::gfx::vk

__attribute__((target("ssse3"), noinline)) void Core(uint8_t* physical, const uint8_t* src, uint32_t width,
                                                       uint32_t height, uint32_t pitch, __m128i mask) {
  for (uint32_t y = 0; y < height; y += 2) {
    uint32_t t0[8], t1[8];
    for (uint32_t g = 0; g < 8; ++g) {
      t0[g] = uint32_t(any360::gfx::vk::TiledOffset2D(int32_t(g * 4), int32_t(y), pitch, 2));
      t1[g] = uint32_t(any360::gfx::vk::TiledOffset2D(int32_t(g * 4), int32_t(y + 1), pitch, 2));
    }
    const uint8_t* r0 = src + size_t(y) * width * 4;
    const uint8_t* r1 = r0 + size_t(width) * 4;
    for (uint32_t x = 0; x < width; x += 32) {
      uint8_t* to = physical + (x >> 5) * 4096u;
      for (uint32_t g = 0; g < 8; ++g) {
        _mm_storeu_si128((__m128i*)(to + t0[g]), _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(r0 + x * 4 + 16 * g)), mask));
        _mm_storeu_si128((__m128i*)(to + t1[g]), _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(r1 + x * 4 + 16 * g)), mask));
      }
    }
  }
}

int main() {
  constexpr uint32_t kMemory = 32u << 20;
  std::vector<uint8_t> mem(kMemory), mem2(kMemory);
  std::mt19937 rng(3);
  const __m128i mask = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  for (auto [W, H] : {std::pair{256u, 256u}, std::pair{512u, 128u}, std::pair{4096u, 2u}, std::pair{32u, 2048u}, std::pair{1024u, 64u}}) {
    std::vector<uint8_t> src(size_t(W) * H * 4);
    for (auto& b : src) b = uint8_t(rng());
    any360::gfx::vk::WriteBack w;
    w.base = 0x100000, w.width = W, w.height = H, w.pitch = W, w.endian = 2, w.element = 4;
    // Same bytes both ways?
    any360::gfx::vk::WriteBackTiled(mem.data(), kMemory, src.data(), w);
    Core(mem2.data() + 0x100000, src.data(), W, H, W, mask);
    const bool same = std::memcmp(mem.data(), mem2.data(), kMemory) == 0;
    std::vector<double> a, b;
    for (int i = 0; i < 4201; ++i) {
      if (i & 1) {
        uint64_t s = __rdtsc();
        any360::gfx::vk::WriteBackTiled(mem.data(), kMemory, src.data(), w);
        uint64_t m = __rdtsc();
        Core(mem.data() + 0x100000, src.data(), W, H, W, mask);
        uint64_t e = __rdtsc();
        if (i >= 200) a.push_back(double(m - s)), b.push_back(double(e - m));
      } else {
        uint64_t s = __rdtsc();
        Core(mem.data() + 0x100000, src.data(), W, H, W, mask);
        uint64_t m = __rdtsc();
        any360::gfx::vk::WriteBackTiled(mem.data(), kMemory, src.data(), w);
        uint64_t e = __rdtsc();
        if (i >= 200) b.push_back(double(m - s)), a.push_back(double(e - m));
      }
    }
    std::sort(a.begin(), a.end()), std::sort(b.begin(), b.end());
    const double lines = double(src.size()) / 64;
    std::printf("%ux%u: shipped %.2f, core loop %.2f cycles a line (same bytes: %s)\n", W, H, a[a.size() / 2] / lines,
                b[b.size() / 2] / lines, same ? "yes" : "NO");
  }
}
