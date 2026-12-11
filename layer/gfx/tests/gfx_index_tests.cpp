// ConvertGuestIndices (any360/gfx/vulkan/guest_indices.h): every width, byte order and reset setting against a
// one-index-at-a-time reference, then its speed against memcpy of the same bytes (the floor of any conversion that
// writes them: the copy's read and write) on draw-sized and large index buffers.
#include "any360/gfx/vulkan/guest_indices.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace any360::gfx;
using namespace any360::gfx::vk;

namespace {

int g_failures = 0;
#define CHECK(x)                                                         \
  do {                                                                   \
    if (!(x)) {                                                          \
      std::printf("%s:%d: check failed: %s\n", __FILE__, __LINE__, #x); \
      ++g_failures;                                                      \
    }                                                                    \
  } while (0)

uint32_t Reference(const uint8_t* src, uint32_t i, bool index_32, Endian endian, bool restart, uint32_t reset) {
  if (index_32) {
    uint32_t v;
    std::memcpy(&v, src + 4 * i, 4);
    switch (endian) {
      case Endian::k8in16: v = (v & 0x00FF00FFu) << 8 | (v & 0xFF00FF00u) >> 8; break;
      case Endian::k8in32: v = v >> 24 | (v >> 8 & 0xFF00u) | (v << 8 & 0xFF0000u) | v << 24; break;
      case Endian::k16in32: v = v << 16 | v >> 16; break;
      default: break;
    }
    return restart && v == reset ? UINT32_MAX : v;
  }
  uint16_t v;
  std::memcpy(&v, src + 2 * i, 2);
  if (endian == Endian::k8in16 || endian == Endian::k8in32) v = uint16_t(v << 8 | v >> 8);
  return restart && v == uint16_t(reset) ? UINT16_MAX : v;
}

// The conversion as RecordJob had it before ConvertGuestIndices (any360 0.1.653): the micro-bench's "before".
void Before(const GuestIndices& in, std::vector<uint16_t>& scratch) {
  const uint8_t* src = in.src;
  uint8_t* dst = in.dst;
  const bool restart = in.restart;
  if (in.index_32) {
    const uint32_t n = in.bytes / 4;
    if (in.endian == Endian::kNone && !restart) {
      std::memcpy(dst, src, size_t(n) * 4);
    } else if (in.endian == Endian::k8in32 && !restart) {
      for (uint32_t i = 0; i < n; ++i) {
        uint32_t v;
        std::memcpy(&v, src + 4 * i, 4);
        v = __builtin_bswap32(v);
        std::memcpy(dst + 4 * i, &v, 4);
      }
    } else {
      for (uint32_t i = 0; i < n; ++i) {
        uint32_t v;
        std::memcpy(&v, src + 4 * i, 4);
        v = GpuSwap(v, in.endian);
        if (restart && v == in.reset_index) v = UINT32_MAX;
        std::memcpy(dst + 4 * i, &v, 4);
      }
    }
    return;
  }
  const uint32_t n = in.bytes / 2;
  const bool swap = in.endian == Endian::k8in16 || in.endian == Endian::k8in32;
  if (!swap && !restart) {
    std::memcpy(dst, src, size_t(n) * 2);
  } else if (!restart) {
    for (uint32_t i = 0; i < n; ++i) {
      uint16_t v;
      std::memcpy(&v, src + 2 * i, 2);
      v = uint16_t(v << 8 | v >> 8);
      std::memcpy(dst + 2 * i, &v, 2);
    }
  } else {
    scratch.resize(n);
    uint16_t* out = scratch.data();
    const uint16_t reset = uint16_t(in.reset_index);
    for (uint32_t i = 0; i < n; ++i) {
      uint16_t v;
      std::memcpy(&v, src + 2 * i, 2);
      if (swap) v = uint16_t(v << 8 | v >> 8);
      out[i] = v == reset ? uint16_t(UINT16_MAX) : v;
    }
    std::memcpy(dst, out, size_t(n) * 2);
  }
}

double Seconds(std::chrono::steady_clock::time_point since) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
}

}  // namespace

int main() {
  std::mt19937 rng(360);
  std::vector<uint16_t> scratch;
  // Correctness: sizes across vector widths and tails, every combination; a reset index planted often.
  uint32_t combinations = 0, indices_checked = 0;
  for (bool index_32 : {false, true}) {
    for (Endian endian : {Endian::kNone, Endian::k8in16, Endian::k8in32, Endian::k16in32}) {
      for (bool restart : {false, true}) {
        for (uint32_t count : {0u, 1u, 3u, 7u, 8u, 15u, 16u, 17u, 63u, 64u, 65u, 1000u, 4099u}) {
          const uint32_t width = index_32 ? 4 : 2, bytes = count * width;
          std::vector<uint8_t> src(bytes + 1), dst(bytes + 8, 0xAB);
          for (auto& b : src) b = uint8_t(rng());
          const uint32_t reset = index_32 ? rng() : rng() & 0xFFFF;
          // The reset value as the guest wrote it, every fifth index.
          for (uint32_t i = 0; i < count; i += 5) {
            uint32_t guest = reset;
            if (index_32) {
              switch (endian) {
                case Endian::k8in16: guest = (guest & 0x00FF00FFu) << 8 | (guest & 0xFF00FF00u) >> 8; break;
                case Endian::k8in32: guest = guest >> 24 | (guest >> 8 & 0xFF00u) | (guest << 8 & 0xFF0000u) | guest << 24; break;
                case Endian::k16in32: guest = guest << 16 | guest >> 16; break;
                default: break;
              }
              std::memcpy(src.data() + 4 * i, &guest, 4);
            } else {
              uint16_t g = uint16_t(guest);
              if (endian == Endian::k8in16 || endian == Endian::k8in32) g = uint16_t(g << 8 | g >> 8);
              std::memcpy(src.data() + 2 * i, &g, 2);
            }
          }
          ConvertGuestIndices({src.data(), dst.data(), bytes, index_32, endian, restart, reset}, scratch);
          uint32_t wrong = 0;
          for (uint32_t i = 0; i < count; ++i) {
            uint32_t got = 0;
            std::memcpy(&got, dst.data() + width * i, width);
            if (got != Reference(src.data(), i, index_32, endian, restart, reset)) ++wrong;
          }
          bool tail_kept = true;
          for (uint32_t at = bytes; at < dst.size(); ++at) tail_kept = tail_kept && dst[at] == 0xAB;
          CHECK(wrong == 0);
          CHECK(tail_kept);
          ++combinations;
          indices_checked += count;
        }
      }
    }
  }
  std::printf("gfx_index_tests: %u combinations, %u indices against the reference\n", combinations, indices_checked);

  // Speed: each path against memcpy of the same bytes, on a draw's indices (in cache) and a large buffer (memory).
  struct Path {
    const char* name;
    bool index_32;
    Endian endian;
    bool restart;
  };
  const Path paths[] = {{"16-bit copy", false, Endian::kNone, false},    {"16-bit swap", false, Endian::k8in16, false},
                        {"16-bit swap + reset", false, Endian::k8in16, true}, {"32-bit copy", true, Endian::kNone, false},
                        {"32-bit swap", true, Endian::k8in32, false},       {"32-bit swap + reset", true, Endian::k8in32, true},
                        {"32-bit 8in16", true, Endian::k8in16, false}, {"32-bit 16in32 + reset", true, Endian::k16in32, true}};
  for (uint32_t bytes : {6u * 1024, 4u << 20}) {
    std::vector<uint8_t> src(bytes), dst(bytes);
    for (auto& b : src) b = uint8_t(rng());
    const uint32_t rounds = std::max(8u, (256u << 20) / bytes);
    auto per_byte = [&](auto&& body) {
      body();
      double best = 1e30;  // the best of five: the machine's other work only slows a trial down
      for (int trial = 0; trial < 5; ++trial) {
        const auto t = std::chrono::steady_clock::now();
        for (uint32_t r = 0; r < rounds; ++r) body();
        best = std::min(best, Seconds(t) * 1e9 / (double(rounds) * bytes));
      }
      return best;
    };
    const double copy_ns = per_byte([&] {
      std::memcpy(dst.data(), src.data(), bytes);
      asm volatile("" : : "r"(dst.data()) : "memory");
    });
    std::printf("gfx_index_tests: %u bytes: memcpy %.3f ns a KB (%.1f GB/s)\n", bytes, copy_ns * 1024, 1.0 / copy_ns);
    for (const Path& p : paths) {
      const GuestIndices in{src.data(), dst.data(), bytes, p.index_32, p.endian, p.restart, 0x1234};
      const double was = per_byte([&] {
        Before(in, scratch);
        asm volatile("" : : "r"(dst.data()) : "memory");
      });
      const double ns = per_byte([&] {
        ConvertGuestIndices(in, scratch);
        asm volatile("" : : "r"(dst.data()) : "memory");
      });
      std::printf("gfx_index_tests: %u bytes: %-20s %.3f ns a KB (%.1f GB/s), %.2fx memcpy; before %.3f ns a KB "
                  "(%.2fx memcpy), %.1fx faster\n",
                  bytes, p.name, ns * 1024, 1.0 / ns, ns / copy_ns, was * 1024, was / copy_ns, was / ns);
    }
  }
  std::printf("gfx_index_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
