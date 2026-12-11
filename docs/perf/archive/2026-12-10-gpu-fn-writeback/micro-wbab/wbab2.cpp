// Scratch micro-bench: main's WriteBackTiled (vkmain, wb_main.cpp compiled with -Dvk=vkmain) against the branch's
// (vk) and a memcpy of the same bytes, per shape. Shapes from the command line:
//   W x H @ X , Y : pitch : element : kind(c|u|f) : endian     e.g. 64x16@0,0:64:4:c:2
// Each shape: bit-exact check of both against each other, then warm (median of 2001 calls, after 200 warm-up) and cold
// (64 MB flushed before each of 101 calls) timings, in ns, plus cycles at the TSC rate.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include <intrin.h>
#include <tmmintrin.h>
#include <immintrin.h>
#include <xmmintrin.h>
#define _CRT_SECURE_NO_WARNINGS

#include "any360/gfx/vulkan/write_back.h"
#include "any360/gfx/command_processor.h"

namespace any360::gfx {
uint32_t GpuSwap(uint32_t value, Endian endian) {
  switch (endian) {
    case Endian::k8in16: return ((value << 8) & 0xFF00FF00) | ((value >> 8) & 0x00FF00FF);
    case Endian::k8in32: return _byteswap_ulong(value);
    case Endian::k16in32: return (value >> 16) | (value << 16);
    default: return value;
  }
}
}  // namespace any360::gfx

namespace any360::gfx::vk {
int32_t TiledOffset2D(int32_t x, int32_t y, uint32_t pitch, uint32_t bytes_per_block_log2) {
  pitch = (pitch + 31) & ~31u;
  const int32_t macro = ((x >> 5) + (y >> 5) * int32_t(pitch >> 5)) << (bytes_per_block_log2 + 7);
  const int32_t micro = ((x & 7) + ((y & 0xE) << 2)) << bytes_per_block_log2;
  const int32_t offset = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return ((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) +
         (offset & 0x3F);
}
uint32_t FloatTo20e4(float value) {
  uint32_t f32;
  std::memcpy(&f32, &value, 4);
  if (int32_t(f32) <= 0 || f32 > 0x7F800000u) return 0;
  f32 = std::min(f32, 0x3FFFFFF8u);
  if (f32 < 0x38800000u) {
    const uint32_t shift = std::min(113u - (f32 >> 23), 24u);
    f32 = (0x800000u | (f32 & 0x7FFFFFu)) >> shift;
  } else {
    f32 += 0xC8000000u;
  }
  f32 += 3 + ((f32 >> 3) & 1);
  return (f32 >> 3) & 0xFFFFFF;
}
}  // namespace any360::gfx::vk
namespace any360::gfx::vkmain {
struct WriteBack {
  uint32_t base = 0, x = 0, y = 0, width = 0, height = 0, pitch = 0, endian = 0, element = 4;
  bool depth = false, float24 = false;
};
void WriteBackTiled(uint8_t* physical, uint32_t mirror_bytes, const uint8_t* src, const WriteBack& w);
int32_t TiledOffset2D(int32_t x, int32_t y, uint32_t pitch, uint32_t bytes_per_block_log2) {
  return any360::gfx::vk::TiledOffset2D(x, y, pitch, bytes_per_block_log2);
}
uint32_t FloatTo20e4(float value) { return any360::gfx::vk::FloatTo20e4(value); }
}  // namespace any360::gfx::vkmain


namespace ablation {
// Full spans of 4-byte colour only (x = 0, width a multiple of 32, even height): the branch kernel's walk (row pairs,
// a table of the 8 groups of each row), with variants. kind 0: as shipped (load, pshufb, store); 1: no swap
// (load, store); 2: streaming stores; 3: linear destination with the swap (no tiling: the 16-byte floor).
template <int kKind>
__attribute__((target("ssse3"))) void Walk(uint8_t* physical, const uint8_t* src, uint32_t width, uint32_t height,
                                           uint32_t pitch, __m128i mask) {
  const uint32_t span_step = 1u << 12;
  for (uint32_t y = 0; y < height; y += 2) {
    uint32_t t0[8], t1[8];
    for (uint32_t g = 0; g < 8; ++g) {
      t0[g] = uint32_t(any360::gfx::vk::TiledOffset2D(int32_t(g * 4), int32_t(y), pitch, 2));
      t1[g] = uint32_t(any360::gfx::vk::TiledOffset2D(int32_t(g * 4), int32_t(y + 1), pitch, 2));
    }
    const uint8_t* r0 = src + size_t(y) * width * 4;
    const uint8_t* r1 = r0 + size_t(width) * 4;
    for (uint32_t x = 0; x < width; x += 32) {
      uint8_t* to = physical + (x >> 5) * span_step;
      const uint8_t* f0 = r0 + x * 4;
      const uint8_t* f1 = r1 + x * 4;
      if (kKind == 3) {
        uint8_t* lin = physical + (size_t(y) * width + x) * 4;
        for (uint32_t g = 0; g < 8; ++g) {
          _mm_storeu_si128((__m128i*)(lin + 16 * g), _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(f0 + 16 * g)), mask));
          _mm_storeu_si128((__m128i*)(lin + size_t(width) * 4 + 16 * g),
                           _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(f1 + 16 * g)), mask));
        }
        continue;
      }
      // kind 1: the source of the row pair 2 pairs ahead prefetched (its 128 bytes a row); kind 2: that, and the next
      // span's 256 destination bytes prefetched for writing.
      if (kKind == 1 || kKind == 2) {
        const size_t ahead = size_t(width) * 4 * 4;
        if (y + 4 < height) {
          _mm_prefetch((const char*)(f0 + ahead), _MM_HINT_T0), _mm_prefetch((const char*)(f0 + ahead + 64), _MM_HINT_T0);
          _mm_prefetch((const char*)(f1 + ahead), _MM_HINT_T0), _mm_prefetch((const char*)(f1 + ahead + 64), _MM_HINT_T0);
        }
      }
      if (kKind == 2 && x + 32 < width) {
        uint8_t* next = to + span_step;
        for (uint32_t l = 0; l < 4; ++l) _m_prefetchw(next + std::min(t0[0], t1[0]) / 64 * 64 + 64 * l);
      }
      for (uint32_t g = 0; g < 8; ++g) {
        __m128i a = _mm_loadu_si128((const __m128i*)(f0 + 16 * g)), b = _mm_loadu_si128((const __m128i*)(f1 + 16 * g));
        a = _mm_shuffle_epi8(a, mask), b = _mm_shuffle_epi8(b, mask);
        _mm_storeu_si128((__m128i*)(to + t0[g]), a), _mm_storeu_si128((__m128i*)(to + t1[g]), b);
      }
    }
  }
}

// kind 4 (separate): the same stores in the destination's order: for each band of 32 rows, each 32x32 tile (4 KB
// contiguous), its row pairs.
__attribute__((target("ssse3"))) void WalkTiles(uint8_t* physical, const uint8_t* src, uint32_t width, uint32_t height,
                                                uint32_t pitch, __m128i mask) {
  const uint32_t span_step = 1u << 12, macro_row = ((pitch + 31) / 32) << 12;
  uint32_t t[32][8];
  for (uint32_t y = 0; y < 32; ++y)
    for (uint32_t g = 0; g < 8; ++g) t[y][g] = uint32_t(any360::gfx::vk::TiledOffset2D(int32_t(g * 4), int32_t(y), 32, 2));
  for (uint32_t band = 0; band < height; band += 32) {
    const uint32_t rows = std::min(32u, height - band);
    for (uint32_t x = 0; x < width; x += 32) {
      uint8_t* to = physical + (band >> 5) * macro_row + (x >> 5) * span_step;
      for (uint32_t r = 0; r < rows; r += 2) {
        const uint8_t* f0 = src + (size_t(band + r) * width + x) * 4;
        const uint8_t* f1 = f0 + size_t(width) * 4;
        for (uint32_t g = 0; g < 8; ++g) {
          _mm_storeu_si128((__m128i*)(to + t[r][g]), _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(f0 + 16 * g)), mask));
          _mm_storeu_si128((__m128i*)(to + t[r + 1][g]), _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(f1 + 16 * g)), mask));
        }
      }
    }
  }
}
}  // namespace ablation

namespace {
double Median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}
}  // namespace

int main(int argc, char** argv) {
  constexpr uint32_t kMemory = 32u << 20;
  std::vector<uint8_t> a(kMemory), b(kMemory), flush(64u << 20), scratch(16u << 20);
  std::mt19937 rng(5);
  // TSC rate.
  const auto t0 = std::chrono::steady_clock::now();
  const uint64_t c0 = __rdtsc();
  while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(200)) {
  }
  const double ghz = double(__rdtsc() - c0) / 200e6;
  std::printf("TSC %.3f GHz\n", ghz);
  int failures = 0;
  for (int i = 1; i < argc; ++i) {
    uint32_t W, H, X, Y, P, E, endian;
    char kind;
    if (std::sscanf(argv[i], "%ux%u@%u,%u:%u:%u:%c:%u", &W, &H, &X, &Y, &P, &E, &kind, &endian) != 8) {
      std::printf("bad shape %s\n", argv[i]);
      return 2;
    }
    any360::gfx::vk::WriteBack w;
    w.base = 0x100000, w.x = X, w.y = Y, w.width = W, w.height = H, w.pitch = P, w.element = E, w.endian = endian;
    w.depth = kind != 'c', w.float24 = kind == 'f';
    any360::gfx::vkmain::WriteBack m;
    m.base = w.base, m.x = X, m.y = Y, m.width = W, m.height = H, m.pitch = P, m.element = E, m.endian = endian;
    m.depth = w.depth, m.float24 = w.float24;
    std::vector<uint8_t> src(size_t(W) * H * E);
    for (size_t j = 0; j + 4 <= src.size(); j += 4) {
      uint32_t v = rng();
      if (w.depth) {
        const float f = float(rng() % 1000001) / 1000000.0f;
        std::memcpy(&v, &f, 4);
      }
      std::memcpy(&src[j], &v, 4);
    }
    std::fill(a.begin(), a.end(), 0), std::fill(b.begin(), b.end(), 0);
    any360::gfx::vk::WriteBackTiled(a.data(), kMemory, src.data(), w);
    any360::gfx::vkmain::WriteBackTiled(b.data(), kMemory, src.data(), m);
    if (a != b) ++failures, std::printf("%s: branch and main differ\n", argv[i]);
    volatile uint8_t sink = 0;
    const auto run = [&](int which) {
      if (which == 0) any360::gfx::vkmain::WriteBackTiled(a.data(), kMemory, src.data(), m);
      if (which == 1) any360::gfx::vk::WriteBackTiled(a.data(), kMemory, src.data(), w);
      if (which == 2) std::memcpy(scratch.data(), src.data(), src.size());
      const __m128i mask = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
      if (which == 3) ablation::Walk<0>(a.data() + w.base, src.data(), W, H, P, mask);
      if (which == 4) ablation::Walk<1>(a.data() + w.base, src.data(), W, H, P, mask);
      if (which == 5) ablation::Walk<2>(a.data() + w.base, src.data(), W, H, P, mask);
      if (which == 6) ablation::Walk<3>(scratch.data(), src.data(), W, H, P, mask);
      if (which == 7) ablation::WalkTiles(a.data() + w.base, src.data(), W, H, P, mask);
    };
    const bool ablate = kind == 'c' && E == 4 && X == 0 && Y == 0 && W % 32 == 0 && H % 2 == 0 && endian == 2;
    double warm[8] = {}, cold[8] = {};
    for (int which = 0; which < (ablate ? 8 : 3); ++which) {
      std::vector<double> t;
      for (int k = 0; k < 2201; ++k) {
        const uint64_t s = __rdtsc();
        run(which);
        const uint64_t e = __rdtsc();
        if (k >= 200) t.push_back(double(e - s) / ghz);
      }
      warm[which] = Median(t);
      t.clear();
      for (int k = 0; k < 101; ++k) {
        for (size_t j = 0; j < flush.size(); j += 64) flush[j] = uint8_t(flush[j] + 1);
        sink = flush[size_t(k) * 4096 % flush.size()];
        const uint64_t s = __rdtsc();
        run(which);
        const uint64_t e = __rdtsc();
        t.push_back(double(e - s) / ghz);
      }
      cold[which] = Median(t);
    }
    (void)sink;
    const double lines = double(src.size()) / 64.0;
    std::printf("%-28s %7zu bytes | warm ns: main %8.0f branch %8.0f memcpy %7.0f (branch/main %.2f, branch/memcpy %.2f, "
                "branch %.2f cycles a 64-byte line) | cold ns: main %8.0f branch %8.0f memcpy %7.0f (branch/main %.2f, "
                "branch/memcpy %.2f)\n",
                argv[i], src.size(), warm[0], warm[1], warm[2], warm[1] / warm[0], warm[1] / warm[2],
                warm[1] * ghz / lines, cold[0], cold[1], cold[2], cold[1] / cold[0], cold[1] / cold[2]);
    if (ablate)
      std::printf("  ablation (cycles a 64-byte line, warm / cold): walk as shipped %.2f / %.2f, prefetch source %.2f / %.2f, "
                  "prefetch source+dest %.2f / %.2f, linear with the swap %.2f / %.2f, tile order %.2f / %.2f, memcpy %.2f / %.2f\n",
                  warm[3] * ghz / lines, cold[3] * ghz / lines, warm[4] * ghz / lines, cold[4] * ghz / lines,
                  warm[5] * ghz / lines, cold[5] * ghz / lines, warm[6] * ghz / lines, cold[6] * ghz / lines, warm[7] * ghz / lines, cold[7] * ghz / lines,
                  warm[2] * ghz / lines, cold[2] * ghz / lines);
  }
  std::printf("wbab: %d failing\n", failures);
  return failures ? 1 : 0;
}
