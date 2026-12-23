// Unit test and timings of the colour resolve on the CPU (any360/gfx/vulkan/resolve_cpu.h): CpuResolveToGuest against
// CpuResolveToGuestReference (the renderer's code as of Any360 0.1.1116), byte for byte over the whole of guest
// memory, on random resolves: every host and destination format pair the CPU path has, 1, 2 and 4 samples (one
// taken, two or four averaged) at scale 1 and 2, exponent biases, red/blue swaps, all 8 byte orders, rectangles of any
// size at any multiple of 8, pitches narrower than the rectangle, destinations past the end of memory; every byte
// value of each component through k_8 / k_1_5_5_5 / k_2_10_10_10 / k_16_16_16_16 at every bias; half floats at their
// edges (zeros, denormals, infinities, NaNs). The tiling's split (a tile's base plus the place in it) checked against
// TiledOffset2D for every element size, and WriteTiledSmall (k_8, k_1_5_5_5) against an element-by-element model.
// The GPU path's k_1_5_5_5 (its compute pass transcribed, then the renderer's write-back) against CpuResolveToGuest.
// Then: no allocation a call once the caller's scratch is grown.
// Run: gfx_resolve_cpu_tests [--bench]  (--bench: ns, bytes and allocations a call of both, on Fable II-like resolves)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "any360/gfx/vulkan/resolve_cpu.h"
#include "any360/gfx/vulkan/textures.h"  // TiledOffset2D
#include "any360/gfx/vulkan/write_back.h"
#include "any360/sys/alloc_meter.h"

namespace {

using any360::gfx::vk::CpuResolve;
using any360::gfx::vk::ResolveHost;
int g_failures = 0;
uint64_t g_checks = 0;
#define CHECK(condition)                                                                                  \
  do {                                                                                                    \
    ++g_checks;                                                                                           \
    if (!(condition) && ++g_failures <= 20) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)

constexpr uint32_t kMemory = 2u << 20;
constexpr uint32_t kBenchMemory = 16u << 20;

struct Pair {
  ResolveHost host;
  uint32_t dest_format;
};
// Every pair the CPU path converts.
constexpr Pair kPairs[] = {
    {ResolveHost::kRgba8, 2},        {ResolveHost::kRgba8, 3},        {ResolveHost::kRgba8, 7},
    {ResolveHost::kRgba8, 26},       {ResolveHost::kRgba8, 6},        {ResolveHost::kRgba16Float, 2},
    {ResolveHost::kRgba16Float, 3},  {ResolveHost::kRgba16Float, 7},  {ResolveHost::kRgba16Float, 26},
    {ResolveHost::kRgba16Float, 6},  {ResolveHost::kRgba16Float, 32}, {ResolveHost::kRgba16Snorm, 26},
    {ResolveHost::kRgba16Snorm, 32}, {ResolveHost::kRgba16Snorm, 6},  {ResolveHost::kRgb10A2, 6},
};

const char* HostName(ResolveHost h) {
  return h == ResolveHost::kRgba8 ? "rgba8" : h == ResolveHost::kRgb10A2 ? "rgb10a2" : h == ResolveHost::kRgba16Float ? "half4" : "snorm16x4";
}

std::string Describe(const CpuResolve& r) {
  char text[256];
  std::snprintf(text, sizeof(text), "%s -> %u, %ux%u at (%u,%u) pitch %u base %X, host %ux%u scale %u, samples %u from %u, bias %d%s, endian %u",
                HostName(r.host), r.dest_format, r.width, r.height, r.x0, r.y0, r.dest_pitch, r.dest_base, r.host_x, r.host_y,
                r.scale, r.sample_count, r.first_sample, r.dest_bias, r.dest_swap ? ", swap" : "", r.dest_endian);
  return text;
}

// Both versions on the same memory; false (and the case printed) when a byte differs.
bool Same(const CpuResolve& r, std::vector<uint8_t>& a, std::vector<uint8_t>& b, std::vector<uint8_t>& scratch, uint8_t fill) {
  std::memset(a.data(), fill, a.size());
  std::memset(b.data(), fill, b.size());
  any360::gfx::vk::CpuResolveToGuest(a.data(), kMemory, r, scratch);
  any360::gfx::vk::CpuResolveToGuestReference(b.data(), kMemory, r, 1);
  if (a == b) return true;
  const size_t at = size_t(std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin());
  if (g_failures < 20) std::printf("  differs at %zX (%02X, reference %02X): %s\n", at, a[at], b[at], Describe(r).c_str());
  return false;
}

// The sample layouts: (host_x, host_y) per sample count and scale, and the sample choices Copy makes valid.
void PickSamples(std::mt19937& rng, CpuResolve& r) {
  const uint32_t msaa = rng() % 3, scale = rng() % 4 == 0 ? 2 : 1;
  const uint32_t sample_x = msaa == 2 ? 2 : 1, sample_y = msaa ? 2 : 1;
  r.scale = scale, r.host_x = sample_x * scale, r.host_y = sample_y * scale;
  if (msaa == 2) {
    const uint32_t select = rng() % 7;  // 0-3 one, 4 samples 0 and 1, 5 samples 2 and 3, 6 all four
    r.first_sample = select < 4 ? select : select == 5 ? 2 : 0;
    r.sample_count = select < 4 ? 1 : select == 6 ? 4 : 2;
  } else if (msaa == 1) {
    const uint32_t select = rng() % 3;  // 0-1 one, 4 both
    r.first_sample = select < 2 ? select : 0;
    r.sample_count = select < 2 ? 1 : 2;
  } else {
    r.first_sample = 0, r.sample_count = 1;
  }
}

uint32_t SourceBytes(ResolveHost h) { return h == ResolveHost::kRgba8 || h == ResolveHost::kRgb10A2 ? 4 : 8; }

// Half floats at their edges, now and then in place of random bits.
constexpr uint16_t kHalfEdges[] = {0x0000, 0x8000, 0x0001, 0x03FF, 0x0400, 0x3BFF, 0x3C00, 0x3C01, 0x7BFF, 0x7C00,
                                   0xFC00, 0x7E00, 0xFE00, 0x7C01, 0xBC00, 0x3800, 0x37FF, 0x3555, 0x4000, 0xC000};

void FillSamples(std::mt19937& rng, const CpuResolve& r, std::vector<uint8_t>& samples) {
  const uint32_t bytes = SourceBytes(r.host);
  samples.resize(size_t(r.width) * r.host_x * r.height * r.host_y * bytes);
  for (uint8_t& v : samples) v = uint8_t(rng());
  if (r.host == ResolveHost::kRgba16Float && rng() % 2) {
    for (size_t i = 0; i + 2 <= samples.size(); i += 2) {
      uint16_t h = uint16_t(rng() % 3 == 0 ? kHalfEdges[rng() % std::size(kHalfEdges)] : rng() % 0x3C01);  // mostly 0...1
      std::memcpy(&samples[i], &h, 2);
    }
  }
}

void Random() {
  std::mt19937 rng(73);
  std::vector<uint8_t> a(kMemory), b(kMemory), samples, scratch;
  int failed = 0;
  for (int round = 0; round < 2500; ++round) {
    CpuResolve r;
    const Pair pair = kPairs[rng() % std::size(kPairs)];
    r.host = pair.host, r.dest_format = pair.dest_format;
    PickSamples(rng, r);
    r.dest_bias = rng() % 3 == 0 ? int32_t(rng() % 13) - 6 : 0;
    r.dest_swap = rng() % 3 == 0;
    r.dest_endian = rng() % 8;
    r.x0 = 8 * (rng() % 12), r.y0 = 8 * (rng() % 8);
    r.width = rng() % 4 == 0 ? 8 * (1 + rng() % 40) : 1 + rng() % 300;
    r.height = 1 + rng() % 70;
    r.dest_pitch = rng() % 6 == 0 ? 32 * (1 + rng() % 4) : r.x0 + r.width + rng() % 64;  // narrower than the rectangle now and then
    r.dest_base = (rng() % 128) << 12;
    if (round % 50 == 0) r.dest_base = kMemory - 4096 * (1 + rng() % 16);  // its last rows past the end
    FillSamples(rng, r, samples);
    r.samples = samples.data();
    if (!Same(r, a, b, scratch, uint8_t(rng()))) ++failed;
  }
  CHECK(failed == 0);
  std::printf("random resolves: 2500, %d differ\n", failed);
}

// Every byte value of each component (texel x holds x in all four, then rotated per row) through the unorm formats,
// one sample and two, at every bias and with and without the swap, in every byte order.
void EveryByte() {
  std::vector<uint8_t> a(kMemory), b(kMemory), samples, scratch;
  int failed = 0;
  for (uint32_t dest_format : {2u, 3u, 7u, 26u}) {
    for (int32_t bias = -32; bias <= 31; ++bias) {
      for (uint32_t two = 0; two < 2; ++two) {
        CpuResolve r;
        r.host = ResolveHost::kRgba8, r.dest_format = dest_format, r.dest_bias = bias;
        r.dest_swap = bias & 1, r.dest_endian = uint32_t(bias + 32) % 8;
        r.width = 256, r.height = 4, r.dest_pitch = 256, r.x0 = 0, r.y0 = 8, r.dest_base = 0x10000;
        r.host_x = 1, r.host_y = two ? 2 : 1, r.sample_count = two ? 2 : 1;
        samples.resize(size_t(r.width) * r.host_y * r.height * 4);
        for (uint32_t y = 0; y < r.height * r.host_y; ++y) {
          for (uint32_t x = 0; x < r.width; ++x) {
            for (uint32_t c = 0; c < 4; ++c) samples[(size_t(y) * r.width + x) * 4 + c] = uint8_t(x + 64 * ((c + y) % 4) + 3 * y);
          }
        }
        r.samples = samples.data();
        if (!Same(r, a, b, scratch, 0xA5)) ++failed;
      }
    }
  }
  CHECK(failed == 0);
}

// T(x, y) = T(x - x mod 32, y) - T(0, y mod 32) + T(x mod 32, y mod 32) (pitch 32 on the right), for each element
// size, and every offset of a rectangle below the bound CpuResolveToGuest checks against memory.
void TileSplit() {
  using any360::gfx::vk::TiledOffset2D;
  uint64_t bad = 0, beyond = 0;
  for (uint32_t b = 0; b < 4; ++b) {
    for (uint32_t pitch : {32u, 40u, 64u, 100u, 160u, 256u, 640u, 1120u, 1280u, 2048u}) {
      const uint32_t aligned = (pitch + 31) & ~31u;
      for (uint32_t y = 0; y < 160; ++y) {
        const uint64_t extent = (uint64_t(aligned) * ((y + 1 + 31) & ~31u) << b) + (b < 2 ? 4096 : 0);
        for (uint32_t x = 0; x < aligned; ++x) {
          const int64_t t = TiledOffset2D(int32_t(x), int32_t(y), pitch, b);
          const int64_t split = int64_t(TiledOffset2D(int32_t(x & ~31u), int32_t(y), pitch, b)) - TiledOffset2D(0, int32_t(y & 31), 32, b) +
                                TiledOffset2D(int32_t(x & 31), int32_t(y & 31), 32, b);
          bad += t != split;
          beyond += uint64_t(t) + (1u << b) > extent;
        }
      }
    }
  }
  CHECK(bad == 0);
  CHECK(beyond == 0);
}

// WriteTiledSmall against one TiledOffset2D an element.
void Small() {
  std::mt19937 rng(79);
  std::vector<uint8_t> a(kMemory), b(kMemory), src;
  int failed = 0;
  for (int round = 0; round < 1500; ++round) {
    any360::gfx::vk::WriteBack w;
    w.element = rng() % 2 ? 2 : 1;
    w.pitch = 32 * (1 + rng() % 12) + (rng() % 3 == 0 ? rng() % 32 : 0);
    w.x = rng() % 3 == 0 ? rng() % 70 : 8 * (rng() % 9);
    w.y = rng() % 50;
    w.width = 1 + rng() % std::min<uint32_t>(w.pitch, 200);
    w.height = 1 + rng() % 40;
    w.base = (rng() % 64) << 12;
    if (round % 100 == 0) w.base = kMemory - 4096 * (1 + rng() % 4);
    src.resize(size_t(w.width) * w.height * w.element);
    for (uint8_t& v : src) v = uint8_t(rng());
    const uint8_t fill = uint8_t(rng());
    std::memset(a.data(), fill, a.size());
    std::memset(b.data(), fill, b.size());
    any360::gfx::vk::WriteTiledSmall(a.data(), kMemory, src.data(), w);
    for (uint32_t y = 0; y < w.height; ++y) {
      for (uint32_t x = 0; x < w.width; ++x) {
        const uint32_t address =
            w.base + uint32_t(any360::gfx::vk::TiledOffset2D(int32_t(w.x + x), int32_t(w.y + y), w.pitch, w.element == 2 ? 1 : 0));
        if (uint64_t(address) + w.element <= kMemory) {
          std::memcpy(b.data() + address, src.data() + (size_t(y) * w.width + x) * w.element, w.element);
        }
      }
    }
    if (a != b) ++failed;
  }
  CHECK(failed == 0);
}

// The GPU path's k_1_5_5_5 resolve as C++: the word its compute pass writes for a texel (fixed16_shader.cpp, modes 5
// and 6: an A1R5G5B5 word, red in the high field), in the pass's order of operations.
uint16_t Pass1555(const CpuResolve& r, uint32_t x, uint32_t y) {
  const uint32_t samples_wide = r.width * r.host_x;
  float sum[4] = {};
  for (uint32_t k = 0; k < r.sample_count; ++k) {
    const uint32_t s = r.first_sample + k;
    const uint8_t* texel =
        r.samples + (size_t(y * r.host_y + (s & 1) * r.scale) * samples_wide + x * r.host_x + (s >> 1) * r.scale) * 4;
    for (uint32_t c = 0; c < 4; ++c) sum[c] = sum[c] + float(texel[c]) * (1.0f / 255.0f);
  }
  const float factor = std::ldexp(1.0f, r.dest_bias) / float(r.sample_count);
  float value[4];
  for (uint32_t c = 0; c < 4; ++c) value[c] = std::clamp(sum[c] * factor, 0.0f, 1.0f);
  if (r.dest_swap) std::swap(value[0], value[2]);
  uint32_t q[4];
  for (uint32_t c = 0; c < 4; ++c) q[c] = uint32_t(std::floor(value[c] * (c == 3 ? 1.0f : 31.0f) + 0.5f));
  return uint16_t(q[2] | q[1] << 5 | q[0] << 10 | q[3] << 15);
}

// The pass's words written back as the renderer writes them (WriteBackTiled, 2-byte elements, the 5-bit fields
// exchanged, the destination's byte order) against CpuResolveToGuest, byte for byte over guest memory.
bool SameAsGpuPath(const CpuResolve& r, std::vector<uint8_t>& a, std::vector<uint8_t>& b, std::vector<uint8_t>& scratch,
                   std::vector<uint16_t>& words, uint8_t fill) {
  std::memset(a.data(), fill, a.size());
  std::memset(b.data(), fill, b.size());
  any360::gfx::vk::CpuResolveToGuest(a.data(), kMemory, r, scratch);
  words.resize(size_t(r.width) * r.height);
  for (uint32_t y = 0; y < r.height; ++y) {
    for (uint32_t x = 0; x < r.width; ++x) words[size_t(y) * r.width + x] = Pass1555(r, x, y);
  }
  any360::gfx::vk::WriteBack w;
  w.base = r.dest_base, w.x = r.x0, w.y = r.y0, w.width = r.width, w.height = r.height;
  w.pitch = (r.dest_pitch + 31) & ~31u, w.endian = r.dest_endian, w.element = 2, w.exchange_5_bit_fields = true;
  any360::gfx::vk::WriteBackTiled(b.data(), kMemory, reinterpret_cast<const uint8_t*>(words.data()), w);
  if (a == b) return true;
  const size_t at = size_t(std::mismatch(a.begin(), a.end(), b.begin()).first - a.begin());
  if (g_failures < 20) std::printf("  GPU path differs at %zX (%02X, CPU path %02X): %s\n", at, b[at], a[at], Describe(r).c_str());
  return false;
}

// k_1_5_5_5 from k_8_8_8_8 on the GPU path against the CPU path: every pair of bytes in each component through two
// averaged samples (the sums of 255 land on the rounding's half), at biases -1, 0 and 1, both swaps, every byte order;
// then random resolves of 1, 2 and 4 samples (one taken or averaged), scale 1 and 2, biases, swaps, byte orders,
// rectangles of any width at any multiple of 8 within pitches as wide or wider, destinations past the end of memory.
void GpuPath1555() {
  std::vector<uint8_t> a(kMemory), b(kMemory), samples, scratch;
  std::vector<uint16_t> words;
  int failed = 0, cases = 0;
  for (int32_t bias = -1; bias <= 1; ++bias) {
    for (uint32_t endian = 0; endian < 8; ++endian) {
      CpuResolve r;
      r.host = ResolveHost::kRgba8, r.dest_format = 3, r.dest_bias = bias, r.dest_swap = (endian + uint32_t(bias)) & 1;
      r.dest_endian = endian;
      r.width = 256, r.height = 256, r.dest_pitch = 256, r.dest_base = 0x40000;
      r.host_x = 1, r.host_y = 2, r.sample_count = 2;
      samples.resize(size_t(r.width) * r.height * 2 * 4);
      for (uint32_t y = 0; y < r.height; ++y) {
        for (uint32_t x = 0; x < r.width; ++x) {
          for (uint32_t c = 0; c < 4; ++c) {
            samples[((size_t(2 * y) * r.width) + x) * 4 + c] = uint8_t(x + 37 * c);
            samples[((size_t(2 * y + 1) * r.width) + x) * 4 + c] = uint8_t(y + 101 * c);
          }
        }
      }
      r.samples = samples.data();
      ++cases;
      if (!SameAsGpuPath(r, a, b, scratch, words, 0x3C)) ++failed;
    }
  }
  std::mt19937 rng(97);
  for (int round = 0; round < 1500; ++round) {
    CpuResolve r;
    r.host = ResolveHost::kRgba8, r.dest_format = 3;
    PickSamples(rng, r);
    r.dest_bias = rng() % 3 == 0 ? int32_t(rng() % 13) - 6 : 0;
    r.dest_swap = rng() % 2;
    r.dest_endian = rng() % 8;
    r.x0 = 8 * (rng() % 12), r.y0 = 8 * (rng() % 8);
    r.width = rng() % 4 == 0 ? 8 * (1 + rng() % 40) : 1 + rng() % 300;
    r.height = 1 + rng() % 70;
    r.dest_pitch = r.x0 + r.width + (rng() % 2 ? rng() % 64 : 0);
    r.dest_base = (rng() % 128) << 12;
    if (round % 50 == 0) r.dest_base = kMemory - 4096 * (1 + rng() % 16);
    FillSamples(rng, r, samples);
    r.samples = samples.data();
    ++cases;
    if (!SameAsGpuPath(r, a, b, scratch, words, uint8_t(rng()))) ++failed;
  }
  CHECK(failed == 0);
  std::printf("k_1_5_5_5 GPU path model against the CPU path: %d resolves, %d differ\n", cases, failed);
}

struct Case {
  const char* name;
  ResolveHost host;
  uint32_t dest_format, width, height, msaa, endian;
  int32_t bias;
  bool swap;
  uint32_t sample_count;
};
// Fable II's CPU resolves (0.1.1116: 8_8_8_8 to k_8 at 1120x720 a frame, to k_1_5_5_5 swapped at 256..32), then the
// other paths at 720p.
constexpr Case kCases[] = {
    {"8888->k_8 1120x720 (Fable II)", ResolveHost::kRgba8, 2, 1120, 720, 0, 0, 0, false, 1},
    {"8888->k_8 8x8 (Fable II)", ResolveHost::kRgba8, 2, 8, 8, 0, 0, 0, false, 1},
    {"8888->k_8 16x16 (Fable II)", ResolveHost::kRgba8, 2, 16, 16, 0, 0, 0, false, 1},
    {"8888->k_8 64x64 (Fable II)", ResolveHost::kRgba8, 2, 64, 64, 0, 0, 0, false, 1},
    {"8888->k_1_5_5_5 swap 256x256", ResolveHost::kRgba8, 3, 256, 256, 0, 1, 0, true, 1},
    {"8888->k_1_5_5_5 swap 128x128", ResolveHost::kRgba8, 3, 128, 128, 0, 1, 0, true, 1},
    {"8888->k_1_5_5_5 swap 64x64", ResolveHost::kRgba8, 3, 64, 64, 0, 1, 0, true, 1},
    {"8888->k_1_5_5_5 swap 32x32", ResolveHost::kRgba8, 3, 32, 32, 0, 1, 0, true, 1},
    {"8888->k_8_8_8_8 1280x720", ResolveHost::kRgba8, 6, 1280, 720, 0, 2, 0, false, 1},
    {"8888->k_8_8_8_8 swap 1280x720", ResolveHost::kRgba8, 6, 1280, 720, 0, 2, 0, true, 1},
    {"8888->k_8_8_8_8 2x avg 1120x720", ResolveHost::kRgba8, 6, 1120, 720, 1, 2, 0, false, 2},
    {"8888->k_8 2x avg 1120x720", ResolveHost::kRgba8, 2, 1120, 720, 1, 0, 0, false, 2},
    {"8888->k_2_10_10_10 1280x720", ResolveHost::kRgba8, 7, 1280, 720, 0, 2, 0, false, 1},
    {"half->k_16_16_16_16_F bias 1280x720", ResolveHost::kRgba16Float, 32, 1280, 720, 0, 2, -3, false, 1},
    {"half->k_8_8_8_8 1280x720", ResolveHost::kRgba16Float, 6, 1280, 720, 0, 2, 0, true, 1},
    {"1010102->k_8_8_8_8 1280x720", ResolveHost::kRgb10A2, 6, 1280, 720, 0, 2, 0, false, 1},
    {"snorm16->k_16_16_16_16 1280x720", ResolveHost::kRgba16Snorm, 26, 1280, 720, 0, 2, 2, false, 1},
};

CpuResolve Make(const Case& c, std::vector<uint8_t>& samples) {
  CpuResolve r;
  r.host = c.host, r.dest_format = c.dest_format, r.width = c.width, r.height = c.height, r.dest_endian = c.endian;
  r.dest_bias = c.bias, r.dest_swap = c.swap, r.dest_pitch = c.width, r.dest_base = 0x100000;
  r.host_x = c.msaa == 2 ? 2 : 1, r.host_y = c.msaa ? 2 : 1, r.sample_count = c.sample_count;
  std::mt19937 rng(c.width * 31 + c.dest_format);
  samples.resize(size_t(r.width) * r.host_x * r.height * r.host_y * SourceBytes(r.host));
  for (uint8_t& v : samples) v = uint8_t(rng());
  if (r.host == ResolveHost::kRgba16Float) {
    for (size_t i = 0; i + 2 <= samples.size(); i += 2) {
      const uint16_t h = uint16_t(rng() % 0x3C01);
      std::memcpy(&samples[i], &h, 2);
    }
  }
  r.samples = samples.data();
  return r;
}

// No allocation a call once the scratch is grown (the shapes Copy sees).
void NoAllocations() {
  std::vector<uint8_t> memory(kBenchMemory), samples, scratch;
  size_t widest = 0;
  for (const Case& c : kCases) {
    const CpuResolve r = Make(c, samples);
    widest = std::max<size_t>(widest, c.width);
    any360::gfx::vk::CpuResolveToGuest(memory.data(), kBenchMemory, r, scratch);
    CHECK(scratch.size() <= 2 * widest * 8);  // two destination rows at most
    const auto before = any360::sys::ThreadAllocations();
    any360::gfx::vk::CpuResolveToGuest(memory.data(), kBenchMemory, r, scratch);
    const auto spent = any360::sys::ThreadAllocations() - before;
    CHECK(spent.count == 0);
    if (spent.count) std::printf("  %s: %llu allocations\n", c.name, (unsigned long long)spent.count);
  }
}

double NowNs() {
  return double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void Bench() {
  std::vector<uint8_t> memory(kBenchMemory), samples, scratch;
  std::printf("%-38s %12s %12s %7s %14s %14s\n", "case", "reference us", "new us", "x", "ref alloc/B", "new alloc/B");
  for (const Case& c : kCases) {
    const CpuResolve r = Make(c, samples);
    const int calls = c.width * c.height >= 500000 ? 20 : c.width * c.height <= 4096 ? 20000 : 400;
    double best[2] = {1e30, 1e30};
    any360::sys::AllocCounts spent[2];
    for (int rep = 0; rep < 5; ++rep) {
      for (int version = 0; version < 2; ++version) {  // alternated, the best of 5 runs
        const int v = (rep & 1) ? 1 - version : version;
        const auto before = any360::sys::ThreadAllocations();
        const double start = NowNs();
        for (int i = 0; i < calls; ++i) {
          if (v == 0) {
            any360::gfx::vk::CpuResolveToGuestReference(memory.data(), kBenchMemory, r);
          } else {
            any360::gfx::vk::CpuResolveToGuest(memory.data(), kBenchMemory, r, scratch);
          }
        }
        best[v] = std::min(best[v], (NowNs() - start) / calls);
        spent[v] = any360::sys::ThreadAllocations() - before;
      }
    }
    std::printf("%-38s %12.1f %12.1f %7.2f %6.1f/%-7.0f %6.1f/%-7.0f\n", c.name, best[0] / 1000, best[1] / 1000, best[0] / best[1],
                double(spent[0].count) / calls, double(spent[0].bytes) / calls, double(spent[1].count) / calls,
                double(spent[1].bytes) / calls);
  }
  // TiledOffset2D a call (the reference's per-texel cost) against WriteTiledSmall's per-byte cost on a 1120x720 k_8.
  {
    volatile uint32_t sink = 0;
    const double start = NowNs();
    uint32_t acc = 0;
    for (int32_t y = 0; y < 720; ++y) {
      for (int32_t x = 0; x < 1120; ++x) acc += uint32_t(any360::gfx::vk::TiledOffset2D(x, y, 1120, 0));
    }
    sink = acc;
    (void)sink;
    std::printf("TiledOffset2D: %.2f ns a call (1120x720 k_8 offsets)\n", (NowNs() - start) / (1120.0 * 720.0));
    std::vector<uint8_t> bytes(1120 * 720, 7);
    any360::gfx::vk::WriteBack w;
    w.element = 1, w.width = 1120, w.height = 720, w.pitch = 1120, w.base = 0x100000;
    double small = 1e30, reference = 1e30;
    for (int rep = 0; rep < 10; ++rep) {
      double t = NowNs();
      any360::gfx::vk::WriteTiledSmall(memory.data(), kBenchMemory, bytes.data(), w);
      small = std::min(small, NowNs() - t);
      t = NowNs();
      any360::gfx::vk::WriteBackTiledReference(memory.data(), kBenchMemory, bytes.data(), w);
      reference = std::min(reference, NowNs() - t);
    }
    std::printf("k_8 1120x720 write-back: WriteTiledSmall %.1f us, one offset a byte %.1f us\n", small / 1000, reference / 1000);
  }
  std::printf("(waits are not in these figures: a resolve on the CPU path also does Flush + WaitIdle and the copy's own submit-and-wait)\n");
}

}  // namespace

int main(int argc, char** argv) {
  const bool bench = argc > 1 && std::strcmp(argv[1], "--bench") == 0;
  TileSplit();
  Small();
  EveryByte();
  Random();
  GpuPath1555();
  NoAllocations();
  std::printf("gfx_resolve_cpu_tests: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  if (bench) Bench();
  return g_failures ? 1 : 0;
}
