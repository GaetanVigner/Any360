// The texture cache's data path without a GPU (a default Device: no Vulkan): every level TextureCache loads (untiling,
// endian swap, format conversion) byte for byte against the frozen oracle (texture_load_oracle.h, LoadLevel as of
// 0.1.625) over every handled format, the four byte orders, tiled and linear, 2D, stacked, cube and 3D, mip levels and
// packed tails, odd sizes and textures running past the mirrored memory; the tiled-offset decomposition the fast
// paths rely on, exhaustively; the content hash (equal bytes equal hash, every single-byte change seen).
// `--bench`: ns, GB/s and host allocations a call for the loads, the hash and their floors (memcpy and a plain read of
// the same bytes), with the source either hot in this core's cache or just written by another thread (as a guest
// thread streams a texture before the renderer reads it).
#include <algorithm>
#include <bit>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "any360/gfx/vulkan/textures.h"
#include "any360/sys/alloc_meter.h"
#include "texture_load_oracle.h"

namespace {

using namespace any360::gfx;

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

uint64_t g_rng = 0x9E3779B97F4A7C15ull;
uint32_t Rand() {
  g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17;
  return uint32_t(g_rng >> 16);
}
uint32_t Pick(uint32_t n) { return Rand() % n; }

constexpr uint32_t kFormats[] = {2,  3,  4,  5,  6,  7,  8,  10, 11, 12, 15, 16, 17, 18, 19, 20, 22, 23, 24, 25, 26,
                                 27, 28, 29, 30, 31, 32, 36, 37, 38, 49, 50, 51, 52, 53, 54, 55, 56, 58, 59, 60, 61};

struct Shape {
  uint32_t format = 6, endian = 0, tiled = 1, dimension = 1, width = 64, height = 64, depth = 1, pitch = 0;
  uint32_t base = 0x10000, mip_address = 0, mip_min = 0, mip_max = 0, packed = 0, stacked = 0;
};

void MakeFetch(const Shape& s, uint32_t (&d)[6]) {
  const uint32_t pitch = s.pitch ? s.pitch : (s.width + 31) & ~31u;
  d[0] = 2u | (std::min(pitch / 32, 0x1FFu)) << 22 | s.tiled << 31;
  d[1] = s.format | s.endian << 6 | s.stacked << 10 | s.base;
  if (s.dimension == 2) {
    d[2] = (s.width - 1) | (s.height - 1) << 11 | (s.depth - 1) << 22;
  } else {
    d[2] = (s.width - 1) | (s.height - 1) << 13 | (s.depth - 1) << 26;
  }
  d[3] = (0u | 1u << 3 | 2u << 6 | 3u << 9) << 1;
  d[4] = s.mip_min << 2 | s.mip_max << 6;
  d[5] = s.mip_address | s.dimension << 9 | s.packed << 11;
}

std::string Describe(const Shape& s, uint32_t level) {
  char b[200];
  std::snprintf(b, sizeof(b), "fmt %u endian %u tiled %u dim %u %ux%ux%u pitch %u base 0x%X mips 0x%X %u-%u packed %u level %u",
                s.format, s.endian, s.tiled, s.dimension, s.width, s.height, s.depth, s.pitch, s.base, s.mip_address,
                s.mip_min, s.mip_max, s.packed, level);
  return b;
}

// Every level the fetch names, loaded by the cache and by the oracle: the same bytes (and the same answer).
uint32_t g_compared = 0, g_compared_bytes = 0;
void Compare(const uint8_t* memory, uint32_t mirror, const Shape& s) {
  vk::Device device;
  vk::TextureCache cache(device, memory, mirror);
  uint32_t d[6];
  MakeFetch(s, d);
  const vk::TextureFetch t = vk::TextureFetch::Parse(d);
  const vk::TextureFormatInfo* info = vk::GuestTextureFormat(t.format);
  if (!info) return;
  uint32_t first, last;
  t.Levels(first, last);
  for (uint32_t level = first; level <= last; ++level) {
    std::vector<uint8_t> got(7, 0xEE), want(5, 0xDD);  // stale content: both must size and fill every byte
    std::string got_error, want_error;
    const bool got_ok = cache.LoadLevelBlocks(d, level, got, got_error);
    const bool want_ok = oracle::LoadLevel(memory, mirror, t, *info, level, want, want_error);
    ++g_compared, g_compared_bytes += uint32_t(want.size());
    if (info->convert == vk::TextureFormatInfo::kNone && want_ok) {
      // Straight into staging-like memory: the same bytes, every one written.
      std::vector<uint8_t> into(want.size() + 16, 0xA5);
      std::string into_error;
      if (!cache.LoadLevelInto(d, level, into.data(), want.size(), into_error) ||
          std::memcmp(into.data(), want.data(), want.size()) != 0 || into[want.size()] != 0xA5) {
        std::printf("into mismatch: %s: %s\n", Describe(s, level).c_str(), into_error.c_str());
        ++g_failures;
      }
      std::vector<uint8_t> other(want.size(), 0x5A);
      if (cache.LoadLevelInto(d, level, other.data(), want.size(), into_error) && other != want) {
        std::printf("into leaves bytes unwritten: %s\n", Describe(s, level).c_str());
        ++g_failures;
      }
    }
    if (got_ok != want_ok || got != want || got_error != want_error) {
      size_t at = 0;
      while (at < std::min(got.size(), want.size()) && got[at] == want[at]) ++at;
      std::printf("mismatch: %s: ok %d/%d, %zu/%zu bytes, first difference at %zu\n", Describe(s, level).c_str(), got_ok,
                  want_ok, got.size(), want.size(), at);
      ++g_failures;
      if (g_failures > 20) std::exit(1);
    }
  }
}

Shape RandomShape(uint32_t memory_bytes) {
  Shape s;
  s.format = kFormats[Pick(sizeof(kFormats) / sizeof(kFormats[0]))];
  s.endian = Pick(4);
  s.tiled = Pick(4) != 0;
  const uint32_t dims[] = {1, 1, 1, 1, 2, 3};
  s.dimension = dims[Pick(6)];
  const uint32_t sizes[] = {1, 2, 3, 4, 5, 7, 8, 12, 16, 17, 24, 31, 32, 33, 48, 63, 64, 65, 96, 100, 127, 128, 160, 200, 256, 257, 320};
  s.width = sizes[Pick(sizeof(sizes) / 4)];
  s.height = sizes[Pick(sizeof(sizes) / 4)];
  if (s.dimension == 3) s.height = s.width, s.depth = 6;
  if (s.dimension == 2) s.depth = 1 + Pick(9), s.width = std::min(s.width, 128u), s.height = std::min(s.height, 128u);
  if (s.dimension == 1 && Pick(3) == 0) s.stacked = 1, s.depth = 1 + Pick(4);
  // Pitch: the width rounded to 32, sometimes wider.
  s.pitch = ((s.width + 31) & ~31u) + (Pick(4) == 0 ? 32 * Pick(4) : 0);
  s.base = (0x1000 + Pick(memory_bytes / 2 / 0x1000) * 0x1000) & 0xFFFFF000;
  if (Pick(2)) {
    s.mip_address = (memory_bytes / 2 + Pick(memory_bytes / 4 / 0x1000) * 0x1000) & 0xFFFFF000;
    s.mip_min = Pick(3), s.mip_max = s.mip_min + Pick(12);
    s.packed = Pick(2);
  }
  return s;
}

void TestLoads() {
  constexpr uint32_t kMemory = 32u << 20;
  std::vector<uint8_t> memory(kMemory);
  for (uint32_t i = 0; i < kMemory; i += 4) {
    const uint32_t v = Rand();
    std::memcpy(&memory[i], &v, 4);
  }
  // Every format, byte order, layout and dimension on a few fixed sizes.
  for (uint32_t format : kFormats) {
    for (uint32_t endian = 0; endian < 4; ++endian) {
      for (uint32_t tiled = 0; tiled < 2; ++tiled) {
        for (uint32_t dimension : {1u, 2u, 3u}) {
          for (uint32_t size : {4u, 37u, 64u, 256u}) {
            Shape s;
            s.format = format, s.endian = endian, s.tiled = tiled, s.dimension = dimension;
            s.width = s.height = size;
            s.depth = dimension == 3 ? 6 : dimension == 2 ? 5 : 1;
            if (dimension == 2) s.width = s.height = std::min(size, 64u);
            s.base = 0x40000;
            s.mip_address = 0x1000000, s.mip_min = 0, s.mip_max = 15, s.packed = size != 37;
            Compare(memory.data(), kMemory, s);
            s.mip_address = 0, s.mip_max = 0;
            Compare(memory.data(), kMemory, s);
          }
        }
      }
    }
  }
  // Random shapes.
  for (int i = 0; i < 6000; ++i) Compare(memory.data(), kMemory, RandomShape(kMemory));
  // Textures running past the mirrored memory: the blocks there read as zeros.
  for (int i = 0; i < 1500; ++i) {
    Shape s = RandomShape(kMemory);
    s.mip_address = 0, s.mip_max = 0;
    const uint32_t mirror = s.base + 4 * Pick(s.width * s.height + 64) + Pick(64);
    Compare(memory.data(), mirror, s);
  }
  std::printf("texture loads: %u levels (%.1f MB) the same as the oracle\n", g_compared, g_compared_bytes / 1048576.0);
}

// A tiled 2D offset splits into its 32x32 macro tile's part and the block's place within the tile:
// T(32 mx + xi, y) = T(32 mx, y) - T(0, y & 31) + T(xi, y & 31) (the parts' bits never overlap).
void TestTiledDecomposition() {
  uint32_t checked = 0;
  for (uint32_t bpb_log2 = 0; bpb_log2 <= 4; ++bpb_log2) {
    for (uint32_t pitch : {1u, 31u, 32u, 33u, 64u, 96u, 160u, 2048u, 8192u}) {
      for (int32_t y = 0; y < 256; ++y) {
        for (int32_t x = 0; x < 320; ++x) {
          const int32_t whole = vk::TiledOffset2D(x, y, pitch, bpb_log2);
          const int32_t split = vk::TiledOffset2D(x & ~31, y, pitch, bpb_log2) - vk::TiledOffset2D(0, y & 31, pitch, bpb_log2) +
                                vk::TiledOffset2D(x & 31, y & 31, pitch, bpb_log2);
          if (whole != split) {
            std::printf("tiled offset (%d, %d) pitch %u bpb_log2 %u: %d, split %d\n", x, y, pitch, bpb_log2, whole, split);
            ++g_failures;
            return;
          }
          ++checked;
        }
      }
    }
  }
  std::printf("tiled offsets: %u decompositions exact\n", checked);
}

void TestHash() {
  std::vector<uint8_t> a(70000);
  for (auto& b : a) b = uint8_t(Rand());
  std::vector<uint8_t> b = a;
  for (size_t size : {size_t(0), size_t(1), size_t(7), size_t(31), size_t(32), size_t(33), size_t(255), size_t(4096),
                      size_t(65536), size_t(70000)}) {
    CHECK(vk::TextureMemoryHash(a.data(), size) == vk::TextureMemoryHash(b.data(), size));
  }
  // The SSE2 and AVX2 forms agree.
  for (size_t size = 0; size < 1200; ++size) {
    CHECK(vk::TextureMemoryHash(a.data() + (size & 7), size, 0) == vk::TextureMemoryHash(a.data() + (size & 7), size, 1));
  }
  CHECK(vk::TextureMemoryHash(a.data(), 65536, 0) == vk::TextureMemoryHash(a.data(), 65536, 1));
  // Every single-byte change seen, over a page and at sizes off the step.
  uint32_t flips = 0;
  for (size_t size : {size_t(4096), size_t(4099), size_t(65536 + 17)}) {
    const uint64_t base = vk::TextureMemoryHash(a.data(), size);
    for (size_t i = 0; i < size; i += (size > 8192 ? 7 : 1)) {
      for (uint8_t bit : {uint8_t(1), uint8_t(0x80)}) {
        a[i] ^= bit;
        CHECK(vk::TextureMemoryHash(a.data(), size) != base);
        a[i] ^= bit;
        ++flips;
      }
    }
  }
  // Lengths differ, contents zero: different hashes.
  std::vector<uint8_t> zero(4200, 0);
  std::vector<uint64_t> seen;
  for (size_t size = 0; size < 4200; ++size) seen.push_back(vk::TextureMemoryHash(zero.data(), size));
  std::sort(seen.begin(), seen.end());
  CHECK(std::adjacent_find(seen.begin(), seen.end()) == seen.end());
  std::printf("content hash: %u single-bit changes seen, 4200 zero lengths apart\n", flips);
}

// ---- Benchmarks ----

// The floor of reading the bytes: two 32-byte loads a step, nothing else.
#if defined(__clang__) || defined(__GNUC__)
__attribute__((target("avx2")))
#endif
uint64_t ReadAll(const uint8_t* p, size_t n) {
  __m256i acc = _mm256_setzero_si256(), acc2 = _mm256_setzero_si256();
  size_t i = 0;
  for (; i + 64 <= n; i += 64) {
    acc = _mm256_xor_si256(acc, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i)));
    acc2 = _mm256_xor_si256(acc2, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i + 32)));
  }
  acc = _mm256_xor_si256(acc, acc2);
  return uint64_t(_mm256_extract_epi64(acc, 0) ^ _mm256_extract_epi64(acc, 3));
}

// The tiled level's 16-byte groups copied with every address computed beforehand: in the destination's order (loads
// scattered over the tiles) and in the source's (stores scattered over the rows); the shuffle of each kept.
#if defined(__clang__) || defined(__GNUC__)
__attribute__((target("ssse3")))
#endif
void Gather(const uint8_t* src, const uint32_t* from, const uint32_t* to, size_t n, uint8_t* dst) {
  const __m128i mask = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  for (size_t i = 0; i < n; ++i) {
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + to[i]),
                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + from[i])), mask));
  }
}

// The source either hot in this core's cache, or rewritten by another thread before each call.
struct Writer {
  std::atomic<uint32_t> want{0}, done{0};
  std::atomic<bool> stop{false};
  uint8_t* data = nullptr;
  size_t bytes = 0;
  std::thread thread;
  void Start(uint8_t* d, size_t n) {
    data = d, bytes = n;
    thread = std::thread([this] {
      uint32_t seen = 0;
      while (!stop.load(std::memory_order_acquire)) {
        const uint32_t w = want.load(std::memory_order_acquire);
        if (w == seen) {
          _mm_pause();
          continue;
        }
        seen = w;
        for (size_t i = 0; i < bytes; i += 64) data[i] = uint8_t(data[i] + 1);  // every line dirty in its cache
        done.store(w, std::memory_order_release);
      }
    });
  }
  void Rewrite() {
    const uint32_t w = want.load() + 1;
    want.store(w, std::memory_order_release);
    while (done.load(std::memory_order_acquire) != w) _mm_pause();
  }
  void Stop() {
    stop = true;
    thread.join();
  }
};

template <typename F>
void Time(const char* name, size_t bytes, bool written, Writer& writer, F&& f) {
  double best = 1e30, total = 0;
  const int runs = written ? 300 : 1000;
  f();  // warm
  const auto allocs0 = any360::sys::ThreadAllocations();
  for (int i = 0; i < runs; ++i) {
    if (written) writer.Rewrite();
    const auto t0 = std::chrono::steady_clock::now();
    f();
    const double ns = double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    best = std::min(best, ns), total += ns;
  }
  const auto spent = any360::sys::ThreadAllocations() - allocs0;
  const double allocs = double(spent.count) / runs;
  const double mean = total / runs;
  std::printf("  %-44s %8.0f bytes  mean %9.2f us  best %9.2f us  %6.2f GB/s  %.2f allocs\n", name, double(bytes), mean / 1000,
              best / 1000, double(bytes) / mean, allocs);
}

// Staging memory as the drivers map it (host-visible, coherent, not cached: write-combined).
uint8_t* g_staging = nullptr;

void Bench() {
#if defined(_WIN32)
  g_staging = static_cast<uint8_t*>(VirtualAlloc(nullptr, 32u << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE | PAGE_WRITECOMBINE));
#endif
  if (!g_staging) g_staging = new uint8_t[32u << 20];
  constexpr uint32_t kMemory = 64u << 20;
  std::vector<uint8_t> memory(kMemory);
  for (uint32_t i = 0; i < kMemory; i += 4) {
    const uint32_t v = Rand();
    std::memcpy(&memory[i], &v, 4);
  }
  struct Case {
    const char* name;
    Shape s;
  };
  auto shape = [](uint32_t format, uint32_t endian, uint32_t tiled, uint32_t size) {
    Shape s;
    s.format = format, s.endian = endian, s.tiled = tiled, s.width = s.height = size, s.base = 0x100000;
    return s;
  };
  const Case cases[] = {
      {"city k_8_8_8_8 256x256 tiled 8in32", shape(6, 2, 1, 256)},
      {"city DXT1 256x256 tiled 8in16", shape(18, 1, 1, 256)},
      {"city DXT5 256x256 tiled 8in16", shape(20, 1, 1, 256)},
      {"k_8_8_8_8 1024x1024 tiled 8in32", shape(6, 2, 1, 1024)},
      {"k_8_8_8_8 512x512 linear 8in32", shape(6, 2, 0, 512)},
      {"k_8 256x256 tiled 8in32", shape(2, 2, 1, 256)},
      {"k_5_6_5 256x256 tiled 8in16", shape(4, 1, 1, 256)},
      {"k_16_16_16_16_FLOAT 256x256 tiled 8in16", shape(32, 1, 1, 256)},
      {"DXN 512x512 tiled 8in16", shape(49, 1, 1, 512)},
  };
  vk::Device device;
  vk::TextureCache cache(device, memory.data(), kMemory);
  std::vector<uint8_t> blocks, copy(32u << 20);
  for (bool written : {false, true}) {
    std::printf("%s:\n", written ? "source just written by another thread" : "source hot in this core's cache");
    for (const Case& c : cases) {
      uint32_t d[6];
      MakeFetch(c.s, d);
      std::string error;
      cache.LoadLevelBlocks(d, 0, blocks, error);
      const size_t out = blocks.size();
      const vk::TextureFetch t = vk::TextureFetch::Parse(d);
      const vk::TextureFormatInfo* info = vk::GuestTextureFormat(t.format);
      const uint32_t bw = (t.width + info->block_size - 1) / info->block_size;
      const uint32_t bh = (t.height + info->block_size - 1) / info->block_size;
      const size_t span = size_t((bw + 31) & ~31u) * ((bh + 31) & ~31u) * info->block_bytes;  // the level's memory
      Writer writer;
      if (written) writer.Start(memory.data() + c.s.base, span);
      std::printf(" %s\n", c.name);
      Time("LoadLevel (untile + swap)", out, written, writer, [&] { cache.LoadLevelBlocks(d, 0, blocks, error); });
      if (info->convert == vk::TextureFormatInfo::kNone) {
        Time("old upload: LoadLevel, memcpy into WC staging", out, written, writer, [&] {
          cache.LoadLevelBlocks(d, 0, blocks, error);
          std::memcpy(g_staging, blocks.data(), blocks.size());
        });
        Time("new upload: untiled straight into WC staging", out, written, writer,
             [&] { cache.LoadLevelInto(d, 0, g_staging, out, error); });
        Time("floor: memcpy of the level into WC staging", out, written, writer,
             [&] { std::memcpy(g_staging, memory.data() + c.s.base, out); });
      }
      Time("content hash", span, written, writer,
           [&] { volatile uint64_t h = vk::TextureMemoryHash(memory.data() + c.s.base, span); (void)h; });
      Time("floor: memcpy of the level", span, written, writer,
           [&] { std::memcpy(copy.data(), memory.data() + c.s.base, span); });
      Time("floor: read of the level (AVX2)", span, written, writer,
           [&] { volatile uint64_t h = ReadAll(memory.data() + c.s.base, span); (void)h; });
      if (c.s.tiled && info->block_bytes >= 4) {
        // Group addresses: (source offset, destination offset), in destination order and sorted by source.
        const uint32_t group = 16 / info->block_bytes, log2 = uint32_t(std::countr_zero(info->block_bytes));
        std::vector<std::pair<uint32_t, uint32_t>> pairs;
        for (uint32_t y = 0; y < bh; ++y) {
          for (uint32_t x = 0; x + group <= bw; x += group) {
            pairs.emplace_back(uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), (t.pitch + 31) & ~31u, log2)),
                               (y * bw + x) * info->block_bytes);
          }
        }
        std::vector<uint32_t> from_d, to_d, from_s, to_s;
        for (auto& [f, o] : pairs) from_d.push_back(f), to_d.push_back(o);
        std::sort(pairs.begin(), pairs.end());
        for (auto& [f, o] : pairs) from_s.push_back(f), to_s.push_back(o);
        Time("floor: gather, addresses known (dest order)", out, written, writer,
             [&] { Gather(memory.data() + c.s.base, from_d.data(), to_d.data(), from_d.size(), copy.data()); });
        Time("floor: scatter, addresses known (src order)", out, written, writer,
             [&] { Gather(memory.data() + c.s.base, from_s.data(), to_s.data(), from_s.size(), copy.data()); });
      }
      if (written) writer.Stop();
    }
  }
}

// 1D textures (linear, one row a level): the base at its address, each mip level at the mip address after the ones
// before it, each level one row aligned to 256 bytes and to 4 KB (no 32-row tile height), as the reference lays them.
void TestOneD() {
  constexpr uint32_t kMemory = 4u << 20;
  std::vector<uint8_t> memory(kMemory);
  for (uint32_t i = 0; i < kMemory; i += 4) {
    const uint32_t v = Rand();
    std::memcpy(&memory[i], &v, 4);
  }
  vk::Device device;
  vk::TextureCache cache(device, memory.data(), kMemory);
  uint32_t checked = 0;
  for (uint32_t width : {1u, 5u, 64u, 300u, 1000u, 4096u}) {
    for (uint32_t extra_pitch : {0u, 64u}) {
      Shape s;
      s.format = 6, s.endian = 0, s.tiled = 0, s.dimension = 0, s.width = width, s.height = 1;
      s.pitch = ((width + 31) & ~31u) + extra_pitch;
      s.base = 0x20000, s.mip_address = 0x200000, s.mip_min = 0, s.mip_max = 15;
      uint32_t d[6];
      MakeFetch(s, d);
      const vk::TextureFetch t = vk::TextureFetch::Parse(d);
      CHECK(t.dimension == 0 && t.width == width && t.height == 1 && t.depth == 1);
      uint32_t first, last;
      t.Levels(first, last);
      CHECK(first == 0 && last == uint32_t(std::bit_width(width) - 1));
      const uint32_t pow2 = std::bit_ceil(width);
      uint32_t mip_offset = 0;
      for (uint32_t level = first; level <= last; ++level) {
        const uint32_t texels = std::max(width >> level, 1u);
        const uint32_t address = level == 0 ? s.base : s.mip_address + mip_offset;
        if (level) mip_offset += (((std::max(pow2 >> level, 1u) * 4 + 255) & ~255u) + 4095) & ~4095u;
        std::vector<uint8_t> got;
        std::string error;
        CHECK(cache.LoadLevelBlocks(d, level, got, error));
        CHECK(got.size() == size_t(texels) * 4);
        if (got.size() == size_t(texels) * 4 && std::memcmp(got.data(), &memory[address], got.size()) != 0) {
          std::printf("1D level differs: %s\n", Describe(s, level).c_str());
          ++g_failures;
        }
        ++checked;
      }
    }
  }
  std::printf("1D textures: %u levels at the reference's addresses\n", checked);
}

// Every 20e4 depth and 7e3 component against the formats' definition: 1.m x 2^(e - bias), 0.m x 2^(1 - bias) at e = 0.
void TestSmallFloats() {
  uint32_t wrong = 0;
  for (uint32_t v = 0; v < 1u << 24; ++v) {
    const uint32_t m = v & 0xFFFFF, e = v >> 20;
    const float expected = e ? std::ldexp(1.0f + float(m) / float(1u << 20), int(e) - 15) : std::ldexp(float(m) / float(1u << 20), -14);
    wrong += std::bit_cast<uint32_t>(vk::Float20e4ToFloat(v)) != std::bit_cast<uint32_t>(expected);
  }
  for (uint32_t v = 0; v < 1u << 10; ++v) {
    const uint32_t m = v & 0x7F, e = v >> 7;
    const float expected = e ? std::ldexp(1.0f + float(m) / 128.0f, int(e) - 3) : std::ldexp(float(m) / 128.0f, -2);
    wrong += std::bit_cast<uint32_t>(vk::Float7e3ToFloat(v)) != std::bit_cast<uint32_t>(expected);
  }
  CHECK(wrong == 0);
}

void BenchSmallFloats() {
  std::vector<uint32_t> in(1024 * 1024), out(in.size());
  for (size_t i = 0; i < in.size(); ++i) in[i] = uint32_t(i * 2654435761u) >> 8;
  double best[2] = {1e30, 1e30};
  for (int round = 0; round < 11; ++round) {
    for (int side = 0; side < 2; ++side) {
      const auto start = std::chrono::steady_clock::now();
      for (size_t i = 0; i < in.size(); ++i) {
        const uint32_t v = in[i], m = v & 0xFFFFF, e = v >> 20;
        const float f = side ? vk::Float20e4ToFloat(v)
                        : e  ? std::ldexp(1.0f + float(m) / float(1u << 20), int(e) - 15)
                             : std::ldexp(float(m) / float(1u << 20), -14);
        out[i] = std::bit_cast<uint32_t>(f);
      }
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      best[side] = std::min(best[side], ms);
    }
  }
  uint32_t sum = 0;
  for (const uint32_t v : out) sum += v;
  std::printf("20e4 depths to floats, 1024x1024: ldexp %.3f ms, bits %.3f ms (%.1fx), 0 allocations (sum %08X)\n", best[0],
              best[1], best[0] / best[1], sum);
}

}  // namespace

int main(int argc, char** argv) {
  const bool bench = argc > 1 && std::strcmp(argv[1], "--bench") == 0;
  if (bench) {
    Bench();
    BenchSmallFloats();
    return 0;
  }
  TestTiledDecomposition();
  TestHash();
  TestLoads();
  TestOneD();
  TestSmallFloats();
  if (g_failures) {
    std::printf("gfx_texture_load_tests: %d failures\n", g_failures);
    return 1;
  }
  std::printf("gfx_texture_load_tests: all passed\n");
  return 0;
}
