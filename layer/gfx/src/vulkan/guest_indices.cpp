#include "any360/gfx/vulkan/guest_indices.h"

#include <cstring>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#define ANY360_INDICES_SIMD 1
// SSSE3's byte shuffle (every x86-64 CPU this runs on has it; the build targets the baseline).
#if defined(__clang__) || defined(__GNUC__)
#define ANY360_SSSE3 __attribute__((target("ssse3")))
#else
#define ANY360_SSSE3
#endif
#endif

namespace any360::gfx::vk {

namespace {

// The byte order an index is read in: 16-bit indices swap their two bytes for 8-in-16 and 8-in-32 (16-in-32 leaves
// them); 32-bit ones follow the endian as GpuSwap does.
enum class Swap { kNone, kBytesIn16, kBytesIn32, kHalvesIn32 };

Swap SwapOf(bool index_32, Endian endian) {
  if (!index_32) return endian == Endian::k8in16 || endian == Endian::k8in32 ? Swap::kBytesIn16 : Swap::kNone;
  switch (endian) {
    case Endian::k8in16: return Swap::kBytesIn16;
    case Endian::k8in32: return Swap::kBytesIn32;
    case Endian::k16in32: return Swap::kHalvesIn32;
    default: return Swap::kNone;
  }
}

uint32_t SwapOne(uint32_t v, Swap swap) {
  switch (swap) {
    case Swap::kBytesIn16: return (v & 0x00FF00FFu) << 8 | (v & 0xFF00FF00u) >> 8;
    case Swap::kBytesIn32: return v >> 24 | (v >> 8 & 0xFF00u) | (v << 8 & 0xFF0000u) | v << 24;
    case Swap::kHalvesIn32: return v << 16 | v >> 16;
    default: return v;
  }
}

// Indices [first, count) one at a time, into dst.
void ConvertTail(const GuestIndices& in, Swap swap, uint32_t first, uint32_t count, uint8_t* dst) {
  for (uint32_t i = first; i < count; ++i) {
    if (in.index_32) {
      uint32_t v;
      std::memcpy(&v, in.src + 4 * i, 4);
      v = SwapOne(v, swap);
      if (in.restart && v == in.reset_index) v = UINT32_MAX;
      std::memcpy(dst + 4 * i, &v, 4);
    } else {
      uint16_t v;
      std::memcpy(&v, in.src + 2 * i, 2);
      v = uint16_t(SwapOne(v, swap));
      if (in.restart && v == uint16_t(in.reset_index)) v = UINT16_MAX;
      std::memcpy(dst + 2 * i, &v, 2);
    }
  }
}

#ifdef ANY360_INDICES_SIMD
// 16 bytes at a time: a byte shuffle for the order, then with reset on, a compare whose all-ones lanes are the host's
// reset index (OR). Stores whole 16-byte groups in order (write-combined memory takes them without stalls).
template <Swap kSwap, bool kIndex32, bool kRestart>
ANY360_SSSE3 inline void ConvertGroup(const uint8_t* src, uint8_t* dst, __m128i order, __m128i reset_lanes) {
  __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src));
  if constexpr (kSwap != Swap::kNone) v = _mm_shuffle_epi8(v, order);
  if constexpr (kRestart) {
    v = _mm_or_si128(v, kIndex32 ? _mm_cmpeq_epi32(v, reset_lanes) : _mm_cmpeq_epi16(v, reset_lanes));
  }
  _mm_storeu_si128(reinterpret_cast<__m128i*>(dst), v);
}

template <Swap kSwap, bool kIndex32, bool kRestart>
ANY360_SSSE3 uint32_t ConvertGroups(const uint8_t* src, uint8_t* dst, uint32_t bytes, uint32_t reset) {
  const __m128i order = kSwap == Swap::kBytesIn16   ? _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14)
                        : kSwap == Swap::kBytesIn32 ? _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)
                                                    : _mm_setr_epi8(2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13);
  const __m128i reset_lanes = kIndex32 ? _mm_set1_epi32(int(reset)) : _mm_set1_epi16(short(reset));
  uint32_t at = 0;
  for (; at + 64 <= bytes; at += 64) {
    ConvertGroup<kSwap, kIndex32, kRestart>(src + at, dst + at, order, reset_lanes);
    ConvertGroup<kSwap, kIndex32, kRestart>(src + at + 16, dst + at + 16, order, reset_lanes);
    ConvertGroup<kSwap, kIndex32, kRestart>(src + at + 32, dst + at + 32, order, reset_lanes);
    ConvertGroup<kSwap, kIndex32, kRestart>(src + at + 48, dst + at + 48, order, reset_lanes);
  }
  for (; at + 16 <= bytes; at += 16) ConvertGroup<kSwap, kIndex32, kRestart>(src + at, dst + at, order, reset_lanes);
  return at;
}

template <Swap kSwap, bool kIndex32>
uint32_t ConvertGroupsReset(const GuestIndices& in) {
  return in.restart ? ConvertGroups<kSwap, kIndex32, true>(in.src, in.dst, in.bytes, in.reset_index)
                    : ConvertGroups<kSwap, kIndex32, false>(in.src, in.dst, in.bytes, in.reset_index);
}
#endif

}  // namespace

void ConvertGuestIndices(const GuestIndices& in, std::vector<uint16_t>& scratch) {
  const Swap swap = SwapOf(in.index_32, in.endian);
  const uint32_t width = in.index_32 ? 4 : 2, count = in.bytes / width;
  if (swap == Swap::kNone && !in.restart) {
    std::memcpy(in.dst, in.src, size_t(count) * width);
    return;
  }
#ifdef ANY360_INDICES_SIMD
  uint32_t done = 0;
  switch (swap) {
    case Swap::kNone: done = in.index_32 ? ConvertGroupsReset<Swap::kNone, true>(in) : ConvertGroupsReset<Swap::kNone, false>(in); break;
    case Swap::kBytesIn16:
      done = in.index_32 ? ConvertGroupsReset<Swap::kBytesIn16, true>(in) : ConvertGroupsReset<Swap::kBytesIn16, false>(in);
      break;
    case Swap::kBytesIn32: done = ConvertGroupsReset<Swap::kBytesIn32, true>(in); break;
    case Swap::kHalvesIn32: done = ConvertGroupsReset<Swap::kHalvesIn32, true>(in); break;
  }
  ConvertTail(in, swap, done / width, count, in.dst);
  (void)scratch;
#else
  // Converted in ordinary memory, then copied at once: element stores into the write-combined buffer stall.
  scratch.resize((size_t(count) * width + 1) / 2);
  uint8_t* out = reinterpret_cast<uint8_t*>(scratch.data());
  ConvertTail(in, swap, 0, count, out);
  std::memcpy(in.dst, out, size_t(count) * width);
#endif
}

}  // namespace any360::gfx::vk
