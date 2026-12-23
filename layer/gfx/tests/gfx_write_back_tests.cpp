// Unit test and timings of the resolve write-back (any360/gfx/vulkan/write_back.h): WriteBackTiled against
// WriteBackTiledReference (its first version) on random rectangles, the four element sizes (2: k_1_5_5_5, its 5-bit
// fields exchanged or not), every byte order, depth
// unorm and float24, with and without stencil bytes, rectangles at any offset and width, one past the end of guest
// memory, and wide rows whose spans pass the end part way, on each vector path the host has (SSSE3, AVX2). Then both
// timed on a 1280x720 colour resolve and a depth one, and depth's two paths against each other.
// Run: gfx_write_back_tests [--bench]
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "any360/gfx/vulkan/textures.h"  // TiledOffset2D
#include "any360/gfx/vulkan/write_back.h"

namespace {

using any360::gfx::vk::WriteBack;
using any360::xdk::HostSimd;
HostSimd g_simd = HostSimd::kSse;  // the path under test
int g_failures = 0;
uint64_t g_checks = 0;
#define CHECK(condition)                                                                     \
  do {                                                                                       \
    ++g_checks;                                                                              \
    if (!(condition) && ++g_failures <= 20) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)

constexpr uint32_t kMemory = 8u << 20;

void Random() {
  std::mt19937 rng(41);
  std::vector<uint8_t> a(kMemory), b(kMemory), src, stencil;
  for (int round = 0; round < 3000; ++round) {
    WriteBack w;
    w.element = rng() % 3 == 0 ? 8 : rng() % 4 == 0 ? 1 : rng() % 3 == 0 ? 2 : 4;
    w.depth = w.element == 4 && rng() % 4 == 0;
    w.exchange_5_bit_fields = w.element == 2 && rng() % 2;
    w.float24 = rng() % 2;
    w.endian = rng() % 6;
    w.pitch = 32 * (1 + rng() % 12) + (rng() % 3 == 0 ? rng() % 32 : 0);
    w.x = rng() % 3 == 0 ? rng() % 70 : 32 * (rng() % 3);
    w.y = rng() % 50;
    w.width = 1 + rng() % std::min<uint32_t>(w.pitch, 200);
    w.height = 1 + rng() % 40;
    w.base = (rng() % 64) << 12;
    if (round % 100 == 0) w.base = kMemory - 4096 * (1 + rng() % 4);  // its last rows past the end
    src.resize(size_t(w.width) * w.height * w.element);
    for (uint8_t& v : src) v = uint8_t(rng());
    if (w.depth && rng() % 2) {  // depth values as a GPU leaves them, now and then
      for (size_t i = 0; i + 4 <= src.size(); i += 4) {
        const float f = float(rng() % 100001) / 100000.0f;
        std::memcpy(&src[i], &f, 4);
      }
    }
    // A depth resolve's stencil bytes (each word's low byte), now and then.
    if (w.depth && rng() % 2) {
      stencil.resize(size_t(w.width) * w.height);
      for (uint8_t& v : stencil) v = uint8_t(rng());
      w.stencil = stencil.data();
    }
    const uint8_t fill = uint8_t(rng());
    std::memset(a.data(), fill, a.size());
    std::memset(b.data(), fill, b.size());
    any360::gfx::vk::WriteBackTiledSimd(a.data(), kMemory, src.data(), w, g_simd);
    any360::gfx::vk::WriteBackTiledReference(b.data(), kMemory, src.data(), w);
    CHECK(a == b);
  }
}

// Wide rows whose spans pass the end of guest memory part way: every base from 1 to 24 pages before the end, for
// each element size and depth, one row and row pairs, so the last span that fits falls at each span of the row.
void MemoryEnd() {
  std::vector<uint8_t> a(kMemory), b(kMemory), src, stencil;
  std::mt19937 rng(43);
  for (uint32_t element : {1u, 2u, 4u, 8u}) {
    for (bool depth : {false, true}) {
      if (depth && element != 4) continue;
      for (uint32_t height : {1u, 2u, 5u, 33u}) {
        for (uint32_t pages = 1; pages <= 24; ++pages) {
          WriteBack w;
          w.element = element, w.depth = depth, w.float24 = pages % 2, w.endian = pages % 6;
          w.exchange_5_bit_fields = element == 2 && pages % 4 < 2;
          w.width = 512, w.pitch = 512, w.height = height, w.x = 32 * (pages % 3), w.y = pages % 4;
          w.base = kMemory - 4096 * pages;
          src.resize(size_t(w.width) * w.height * w.element);
          for (uint8_t& v : src) v = uint8_t(rng());
          if (depth && pages % 4 >= 2) {
            stencil.resize(size_t(w.width) * w.height);
            for (uint8_t& v : stencil) v = uint8_t(rng());
            w.stencil = stencil.data();
          }
          std::memset(a.data(), 0x5A, a.size());
          std::memset(b.data(), 0x5A, b.size());
          any360::gfx::vk::WriteBackTiledSimd(a.data(), kMemory, src.data(), w, g_simd);
          any360::gfx::vk::WriteBackTiledReference(b.data(), kMemory, src.data(), w);
          CHECK(a == b);
        }
      }
    }
  }
}

// Depth values at the edges of the conversions, each in every lane of a group and alone: around the unorm rounding
// points (0.5 / 16777215 scaled is the largest float below 0.5: 0x33000000 and its neighbours), 2^23 / 16777215,
// 1 and above, negatives, zeros, NaNs and infinities, float24's denormal range (below 2^-14) and its clamp.
void DepthEdges() {
  std::vector<uint32_t> bits = {0x00000000u, 0x80000000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x7F800001u,
                                0x3F800000u, 0x3F7FFFFFu, 0x3F800001u, 0x40000000u, 0x38800000u, 0x387FFFFFu, 0x38800001u,
                                0x3FFFFFF8u, 0x3FFFFFF7u, 0x3FFFFFF9u, 0x00000001u, 0x007FFFFFu, 0x00800000u, 0x34000000u,
                                0x3EFFFFFFu, 0x3F000000u, 0x3F000001u, 0xBF800000u, 0x80000001u};
  for (uint32_t b : {0x33000000u, 0x3F000000u}) {
    for (int32_t d = -4; d <= 4; ++d) bits.push_back(uint32_t(int32_t(b) + d));
  }
  for (float f : {0.5f / 16777215.0f, 1.5f / 16777215.0f, 8388607.5f / 16777215.0f, 8388608.0f / 16777215.0f,
                  8388608.5f / 16777215.0f, 16777214.5f / 16777215.0f}) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    for (int32_t d = -2; d <= 2; ++d) bits.push_back(uint32_t(int32_t(b) + d));
  }
  std::vector<uint8_t> a(1 << 20), r(1 << 20);
  for (uint32_t kind = 0; kind < 4; ++kind) {
    const bool float24 = kind & 1, with_stencil = kind & 2;
    for (uint32_t endian = 0; endian < 4; ++endian) {
      WriteBack w;
      w.depth = true, w.float24 = float24, w.endian = endian, w.pitch = 64, w.width = 64;
      w.height = uint32_t(bits.size());  // row i: bits[i] in every element, then the row's values mixed
      std::vector<uint8_t> src(size_t(w.width) * w.height * 4);
      for (size_t i = 0; i < bits.size(); ++i) {
        for (uint32_t x = 0; x < w.width; ++x) {
          const uint32_t v = x % 2 ? bits[i] : bits[(i + x) % bits.size()];
          std::memcpy(&src[(i * w.width + x) * 4], &v, 4);
        }
      }
      std::vector<uint8_t> stencil(size_t(w.width) * w.height);
      for (size_t i = 0; i < stencil.size(); ++i) stencil[i] = uint8_t(i * 37 + 1);
      if (with_stencil) w.stencil = stencil.data();
      std::memset(a.data(), 0x5A, a.size());
      std::memset(r.data(), 0x5A, r.size());
      any360::gfx::vk::WriteBackTiledSimd(a.data(), uint32_t(a.size()), src.data(), w, g_simd);
      any360::gfx::vk::WriteBackTiledReference(r.data(), uint32_t(r.size()), src.data(), w);
      CHECK(a == r);
    }
  }
}

void Bench() {
  std::vector<uint8_t> memory(kMemory * 2), src(1280 * 720 * 4);
  std::mt19937 rng(43);
  for (uint8_t& v : src) v = uint8_t(rng());
  std::vector<uint8_t> stencil(1280 * 720);
  for (uint8_t& v : stencil) v = uint8_t(rng());
  for (int kind = 0; kind < 3; ++kind) {
    const bool depth = kind > 0;
    if (kind == 1) {  // depth as a GPU leaves it: floats in [0, 1]
      for (size_t i = 0; i + 4 <= src.size(); i += 4) {
        const float f = float(rng() % 1000001) / 1000000.0f;
        std::memcpy(&src[i], &f, 4);
      }
    }
    WriteBack w;
    w.width = 1280, w.height = 720, w.pitch = 1280, w.endian = 2, w.element = 4, w.depth = depth, w.float24 = depth;
    if (kind == 2) w.stencil = stencil.data();  // and its stencil bytes
    for (int repeat = 0; repeat < 3; ++repeat) {
      const auto time = [&](auto&& f) {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 20; ++i) f(memory.data(), uint32_t(memory.size()), src.data(), w);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 20;
      };
      const double reference = time(any360::gfx::vk::WriteBackTiledReference);
      const double tiled = time(any360::gfx::vk::WriteBackTiled);
      std::printf("write-back 1280x720 %s: first version %.3f ms, now %.3f ms (%.1fx)\n",
                  kind == 2 ? "depth with stencil" : depth ? "depth" : "colour",
                  reference, tiled, reference / tiled);
      if (!depth || !any360::xdk::HostHasAvx2()) continue;
      for (bool float24 : {false, true}) {
        w.float24 = float24;
        const auto path = [](HostSimd simd) {
          return [simd](uint8_t* m, uint32_t n, const uint8_t* from, const WriteBack& wb) {
            any360::gfx::vk::WriteBackTiledSimd(m, n, from, wb, simd);
          };
        };
        const double sse = time(path(HostSimd::kSse)), avx2 = time(path(HostSimd::kAvx2));
        std::printf("write-back 1280x720 %s %s: SSSE3 %.3f ms, AVX2 %.3f ms (%.2fx)\n",
                    kind == 2 ? "depth with stencil" : "depth", float24 ? "float24" : "unorm24", sse, avx2, sse / avx2);
      }
      w.float24 = true;
    }
  }
}

// The bound: a write-back moves its bytes once from the readback buffer (the GPU's copy, not in the CPU's caches)
// into guest memory; no tiling or swap can beat a plain memcpy of those bytes under the same cache state. Timed with
// the caches flushed before each pass (as in the renderer, where the GPU wrote the buffer) and warm, for the resolve
// sizes the bench's scenes write back (gpu: 512x128 colour, once a frame) and a 720p colour and depth one.
void Bound() {
  std::vector<uint8_t> memory(kMemory * 2), flush(64u << 20);
  std::mt19937 rng(47);
  struct Case {
    const char* name;
    uint32_t width, height;
    bool depth;
  };
  for (const Case& c : {Case{"512x128 colour", 512, 128, false}, Case{"1280x720 colour", 1280, 720, false},
                        Case{"1280x720 depth", 1280, 720, true}}) {
    std::vector<uint8_t> src(size_t(c.width) * c.height * 4), linear(src.size());
    for (size_t i = 0; i + 4 <= src.size(); i += 4) {
      const float f = float(rng() % 1000001) / 1000000.0f;
      if (c.depth) {
        std::memcpy(&src[i], &f, 4);
      } else {
        const uint32_t v = rng();
        std::memcpy(&src[i], &v, 4);
      }
    }
    WriteBack w;
    w.width = c.width, w.height = c.height, w.pitch = c.width, w.endian = 2, w.element = 4, w.depth = c.depth, w.float24 = c.depth;
    volatile uint8_t sink = 0;
    const auto time = [&](bool cold, auto&& f) {
      double total = 0;
      constexpr int kRuns = 40;
      for (int i = 0; i < kRuns; ++i) {
        if (cold) {
          for (size_t j = 0; j < flush.size(); j += 64) flush[j] = uint8_t(flush[j] + 1);
          sink = flush[size_t(i) * 4096 % flush.size()];
        }
        const auto start = std::chrono::steady_clock::now();
        f();
        total += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
      }
      return total / kRuns;
    };
    for (bool cold : {true, false}) {
      const double tiled = time(cold, [&] { any360::gfx::vk::WriteBackTiled(memory.data(), uint32_t(memory.size()), src.data(), w); });
      const double copy = time(cold, [&] { std::memcpy(memory.data(), src.data(), src.size()); });
      std::printf("write-back bound, %s %s (%zu KB): WriteBackTiled %.1f us, memcpy of its bytes %.1f us (%.2fx the bound, "
                  "%.1f GB/s against %.1f)\n",
                  c.name, cold ? "cold" : "warm", src.size() >> 10, tiled, copy, tiled / copy, src.size() / tiled / 1e3,
                  src.size() / copy / 1e3);
    }
    (void)sink;
  }
}

}  // namespace

// A depth write-back with stencil bytes: each word in memory is the depth << 8 | its stencil byte, in the
// destination's byte order, on every path (elements alone, groups, whole spans, row pairs).
void Stencil() {
  std::vector<uint8_t> memory(1 << 20);
  std::mt19937 rng(53);
  for (uint32_t endian = 0; endian < 4; ++endian) {
    WriteBack w;
    w.depth = true, w.endian = endian, w.pitch = 128, w.x = 3, w.y = 1, w.width = 101, w.height = 37;
    std::vector<uint8_t> src(size_t(w.width) * w.height * 4), stencil(size_t(w.width) * w.height);
    for (size_t i = 0; i < stencil.size(); ++i) {
      const float f = 0.5f;
      std::memcpy(&src[i * 4], &f, 4);
      stencil[i] = uint8_t(rng());
    }
    w.stencil = stencil.data();
    std::memset(memory.data(), 0, memory.size());
    any360::gfx::vk::WriteBackTiledSimd(memory.data(), uint32_t(memory.size()), src.data(), w, g_simd);
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < w.height; ++y) {
      for (uint32_t x = 0; x < w.width; ++x) {
        uint32_t v;
        std::memcpy(&v, memory.data() + any360::gfx::vk::TiledOffset2D(int32_t(w.x + x), int32_t(w.y + y), w.pitch, 2), 4);
        if (endian == 1) v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);  // 8 in 16
        if (endian == 2) v = (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);  // 8 in 32
        if (endian == 3) v = (v >> 16) | (v << 16);  // 16 in 32
        wrong += v != (0x800000u << 8 | stencil[size_t(y) * w.width + x]);
      }
    }
    std::printf("gfx_write_back_tests: depth with stencil, endian %u: %u of %u words wrong\n", endian, wrong,
                w.width * w.height);
    CHECK(wrong == 0);
  }
}

int main(int argc, char** argv) {
  for (HostSimd simd : {HostSimd::kSse, HostSimd::kAvx2}) {
    if (simd == HostSimd::kAvx2 && !any360::xdk::HostHasAvx2()) continue;
    g_simd = simd;
    Random();
    Stencil();
    MemoryEnd();
    DepthEdges();
  }
  if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) Bench(), Bound();
  std::printf("gfx_write_back_tests: %llu checks, %d failing\n", static_cast<unsigned long long>(g_checks), g_failures);
  return g_failures ? 1 : 0;
}
