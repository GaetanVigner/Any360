// any360::xdk: native replacements of the functions titles link statically from the XDK's libraries, the C runtime
// first. The same work as the recompiled function, done by the host: portable C++ with no dependency and nothing of
// any one title (a title only binds its address of the function), so each one is unit-tested
// (tests/xdk_crt_tests.cpp, against the reference models of crt_reference.h) and benchmarked
// (tests/xdk_crt_bench.cpp) here, outside the titles. docs/NATIVE_FUNCTIONS.md is the rule they follow.
//
// A replacement handles the common case and declines the rest (returns false): the caller then runs the function's
// own code. Nothing has been written when it declines.
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>

#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
#include <immintrin.h>
#define ANY360_XDK_CRT_SSE2 1
#endif

namespace any360::xdk {

// Guest memory as a recompiled title maps it: guest address 0 at `base`; from 0xE0000000 (the physical view) the
// host address is `physical_offset` further on the hosts whose runtime maps that view at an offset.
struct Memory {
  uint8_t* base = nullptr;
  uint32_t physical_offset = 0;
  uint8_t* Host(uint32_t address) const { return base + address + (address >= 0xE0000000u ? physical_offset : 0u); }
};

// [address, address + size) is plain memory under one host pointer: it does not wrap, does not cross into the
// physical view at 0xE0000000, and holds nothing of the GPU's register window (0x7F000000-0x7FFFFFFF), which plain
// stores would bypass.
inline bool IsPlainMemory(uint32_t address, uint32_t size) {
  const uint64_t end = uint64_t(address) + size;
  return end <= 0x100000000ull && (address >= 0xE0000000u || end <= 0xE0000000ull) &&
         (end <= 0x7F000000ull || address >= 0x80000000u);
}

// A forward copy gives what memmove gives unless the destination starts inside the source, where it repeats the
// bytes it has just copied.
inline bool IsPlainForwardCopy(uint32_t dest, uint32_t source, uint32_t size) {
  return dest <= source || dest - source >= size;
}

namespace detail {

inline uint64_t Load64(const uint8_t* p) {
  uint64_t v;
  std::memcpy(&v, p, 8);
  return v;
}
inline uint32_t Load32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}
inline void Store64(uint8_t* p, uint64_t v) { std::memcpy(p, &v, 8); }
inline void Store32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }

// 32 bytes at once (two 16-byte moves once compiled).
struct Bytes32 {
  uint64_t a, b, c, d;
};
inline Bytes32 Load256(const uint8_t* p) {
  Bytes32 v;
  std::memcpy(&v, p, 32);
  return v;
}
inline void Store256(uint8_t* p, const Bytes32& v) { std::memcpy(p, &v, 32); }

// memmove for the sizes the titles copy most (up to 128 bytes: the two ends of the range, overlapping in the
// middle, every load before any store, so overlap is as memmove's), the host's memmove above. What the benchmark
// kept (xdk_crt_bench, memcpy on the three titles' mixes of sizes): memcpy is 1.2x its first version over the
// three. Most of that is the one test of plain memory (ArePlain: 1.13x with the host's memmove alone behind it);
// these paths add the rest on the title a third of whose copies are 65 to 128 bytes (1.3x against 1.1x) and
// nothing on the two others. On the first title measured alone the part above 64 bytes had been taken out: one
// title's sizes are not the titles' sizes. One path without a branch on the size for 16 to 64 bytes was slower
// and stays out.
inline void Move(uint8_t* d, const uint8_t* s, uint32_t n) {
  if (n <= 32) {
    if (n >= 16) {
      const uint64_t a = Load64(s), b = Load64(s + 8), c = Load64(s + n - 16), e = Load64(s + n - 8);
      Store64(d, a);
      Store64(d + 8, b);
      Store64(d + n - 16, c);
      Store64(d + n - 8, e);
    } else if (n >= 8) {
      const uint64_t a = Load64(s), b = Load64(s + n - 8);
      Store64(d, a);
      Store64(d + n - 8, b);
    } else if (n >= 4) {
      const uint32_t a = Load32(s), b = Load32(s + n - 4);
      Store32(d, a);
      Store32(d + n - 4, b);
    } else if (n) {
      const uint8_t a = s[0], b = s[n >> 1], c = s[n - 1];
      d[0] = a;
      d[n >> 1] = b;
      d[n - 1] = c;
    }
    return;
  }
  if (n <= 64) {
    const Bytes32 a = Load256(s), b = Load256(s + n - 32);
    Store256(d, a);
    Store256(d + n - 32, b);
    return;
  }
  if (n <= 128) {
    const Bytes32 a = Load256(s), b = Load256(s + 32), c = Load256(s + n - 64), e = Load256(s + n - 32);
    Store256(d, a);
    Store256(d + 32, b);
    Store256(d + n - 64, c);
    Store256(d + n - 32, e);
    return;
  }
  std::memmove(d, s, n);
}

// memset, the sizes up to 128 bytes as overlapping stores of the repeated byte (1.35x the plain memset over the
// three titles' mixes of sizes, between 1.2x and 1.5x on each), the host's memset above.
inline void Fill(uint8_t* d, uint8_t value, uint32_t n) {
  const uint64_t pattern = 0x0101010101010101ull * value;
  if (n <= 32) {
    if (n >= 16) {
      Store64(d, pattern);
      Store64(d + 8, pattern);
      Store64(d + n - 16, pattern);
      Store64(d + n - 8, pattern);
    } else if (n >= 8) {
      Store64(d, pattern);
      Store64(d + n - 8, pattern);
    } else if (n >= 4) {
      Store32(d, uint32_t(pattern));
      Store32(d + n - 4, uint32_t(pattern));
    } else if (n) {
      d[0] = value;
      d[n >> 1] = value;
      d[n - 1] = value;
    }
    return;
  }
  if (n <= 128) {
    const Bytes32 block{pattern, pattern, pattern, pattern};
    Store256(d, block);
    Store256(d + n - 32, block);
    if (n > 64) {
      Store256(d + 32, block);
      Store256(d + n - 64, block);
    }
    return;
  }
  std::memset(d, value, n);
}

inline uint64_t ByteSwap64(uint64_t v) {
#if defined(__clang__) || defined(__GNUC__)
  return __builtin_bswap64(v);
#else
  return (v >> 56) | ((v >> 40) & 0xFF00ull) | ((v >> 24) & 0xFF0000ull) | ((v >> 8) & 0xFF000000ull) |
         ((v << 8) & 0xFF00000000ull) | ((v << 24) & 0xFF0000000000ull) | ((v << 40) & 0xFF000000000000ull) | (v << 56);
#endif
}

// Both ranges of a copy are plain memory: one test for the usual case (everything below the GPU's registers).
inline bool ArePlain(uint32_t dest, uint32_t source, uint32_t size) {
  if (((uint64_t(dest > source ? dest : source)) + size) <= 0x7F000000ull) return true;
  return IsPlainMemory(dest, size) && IsPlainMemory(source, size);
}

}  // namespace detail

// The calls each function takes, as one test: what the function declines is exactly what its test refuses, and a
// host that runs both the function and the title's own code (to compare or to time them) asks the same test.
inline bool CrtMemcpyAccepts(uint32_t dest, uint32_t source, uint32_t size) {
  return IsPlainForwardCopy(dest, source, size) && detail::ArePlain(dest, source, size);
}
inline bool CrtMemsetAccepts(uint32_t dest, uint32_t size) { return IsPlainMemory(dest, size); }
inline bool CrtMemmoveAccepts(uint32_t dest, uint32_t source, uint32_t size) {
  if (dest == source) return true;
  if (int32_t(dest) < int32_t(source)) return CrtMemcpyAccepts(dest, source, size);
  // The backward copy is memmove's unless the destination is below an overlapping source, where the signed compare
  // can only send it across 0x80000000 (not plain memory anyway).
  return detail::ArePlain(dest, source, size) && !(dest < source && source - dest < size);
}

// memcpy as the XDK's CRT builds it for long copies: copies `size` bytes forward from `source` to the destination
// and leaves the destination's register, all 64 bits of it as a big-endian value, in the 8 bytes below the stack
// pointer (its own save of r3: std r3,-8(r1)). `dest_register` is that register: its low half is the address, its
// high half whatever the caller's arithmetic left there (not always zero: a title's calls showed it).
// Declines a copy whose destination starts inside its source and ranges that are not plain memory.
inline bool CrtMemcpy(const Memory& memory, uint64_t dest_register, uint32_t source, uint32_t size,
                      uint32_t stack_pointer) {
  const uint32_t dest = uint32_t(dest_register);
  if (!CrtMemcpyAccepts(dest, source, size)) return false;
  detail::Store64(memory.Host(stack_pointer - 8), detail::ByteSwap64(dest_register));
  detail::Move(memory.Host(dest), memory.Host(source), size);
  return true;
}

// The CRT's plain forward copy (bytes to alignment, then words). Declines as CrtMemcpy.
inline bool CrtCopyForward(const Memory& memory, uint32_t dest, uint32_t source, uint32_t size) {
  if (!CrtMemcpyAccepts(dest, source, size)) return false;
  detail::Move(memory.Host(dest), memory.Host(source), size);
  return true;
}

// memset: `size` bytes of the low byte of `value` from `dest`. Declines ranges that are not plain memory.
inline bool CrtMemset(const Memory& memory, uint32_t dest, uint32_t value, uint32_t size) {
  if (!CrtMemsetAccepts(dest, size)) return false;
  detail::Fill(memory.Host(dest), uint8_t(value), size);
  return true;
}

// memmove of the XDK's CRT (the same instructions in the three titles read): nothing when the destination is the
// source; when the destination is below the source (a signed compare of the two addresses), memcpy itself, which it
// jumps to (so memcpy's save of the destination's register below the stack pointer is made); otherwise a copy from
// the last byte back to the first, with nothing left on the stack. Declines what memcpy declines on memcpy's side
// and ranges that are not plain memory on the other.
inline bool CrtMemmove(const Memory& memory, uint64_t dest_register, uint32_t source, uint32_t size,
                       uint32_t stack_pointer) {
  const uint32_t dest = uint32_t(dest_register);
  if (!CrtMemmoveAccepts(dest, source, size)) return false;
  if (dest == source) return true;
  if (int32_t(dest) < int32_t(source)) return CrtMemcpy(memory, dest_register, source, size, stack_pointer);
  detail::Move(memory.Host(dest), memory.Host(source), size);
  return true;
}

// memcpy_s and memmove_s (destination, its size, source, count): 0 in r3 for a count of 0; otherwise the copy
// memcpy or memmove makes from the function's frame (112 and 96 bytes below the stack pointer: memcpy leaves the
// destination's register below that) and 0. Decline what those copies decline, a null destination or source and a
// count above the size: the function's own code reports those through _invalid_parameter.
inline bool CrtMemcpyS(const Memory& memory, uint64_t dest_register, uint32_t size, uint32_t source, uint32_t count,
                       uint32_t stack_pointer, uint64_t& r3) {
  if (count) {
    if (!uint32_t(dest_register) || !source || size < count) return false;
    if (!CrtMemcpy(memory, dest_register, source, count, stack_pointer - 112)) return false;
  }
  r3 = 0;
  return true;
}
inline bool CrtMemmoveS(const Memory& memory, uint64_t dest_register, uint32_t size, uint32_t source, uint32_t count,
                        uint32_t stack_pointer, uint64_t& r3) {
  if (count) {
    if (!uint32_t(dest_register) || !source || size < count) return false;
    if (!CrtMemmove(memory, dest_register, source, count, stack_pointer - 96)) return false;
  }
  r3 = 0;
  return true;
}

// The C runtime's string functions (the same instructions in the three titles read). They take guest memory an
// element at a time in their code's own order, so ranges that overlap come out as the code leaves them. Those that
// only read give the value the function leaves in r3, all 64 bits of it, and decline (nothing is written, by
// nature) a string that reaches the GPU's register window.
inline bool IsRegisterWindow(uint32_t address) { return address - 0x7F000000u < 0x01000000u; }
// The bytes from `address` on that are plain memory under one host pointer: up to the register window, to the
// physical view at 0xE0000000 or to the end of the address space; none inside the window. The functions that read
// a string a byte at a time ask once and read that far without a test at every byte (xdk_crt_bench: with the test
// they were 1.2 to 1.3 times slower than their models); a string that has not ended there is left to the
// function's own code.
inline uint32_t PlainSpan(uint32_t address) {
  if (address < 0x7F000000u) return 0x7F000000u - address;
  if (address < 0x80000000u) return 0;
  if (address < 0xE0000000u) return 0xE0000000u - address;
  return uint32_t(0x100000000ull - address);
}

// The functions that read strings look at 16 bytes at a time where they can: a block starting at a byte of the
// string, inside the string's plain span and inside that byte's 4 KB page, so the load reads no page the string does
// not reach and nothing past the span. The block says where the first byte that ends the work is; that byte, and any
// byte a block cannot cover, is taken by the function's byte-at-a-time code, which gives the result.
namespace detail {
inline bool BlockInPage(const uint8_t* p) { return (reinterpret_cast<uintptr_t>(p) & 4095u) <= 4096u - 16u; }
// The first bytes of a string go an element at a time in the function itself; a string that goes on is left to a
// function of its own that reads blocks, so a short string pays neither for the blocks nor for the registers they
// take.
inline constexpr uint32_t kScalarHead = 32, kWideHead = 16;
// The offset from which 64-byte AVX2 blocks take over from 16-byte ones: short strings are done sooner in these.
inline constexpr uint32_t kWideFrom = 256;
// How a scan runs: 16-byte blocks only; 64-byte AVX2 blocks (from `start`); or 16-byte blocks up to kWideFrom, where
// it stops and gives the offset to resume from in AVX2, so short strings never enter the AVX2 code.
inline constexpr int kNarrowMode = 0, kWideMode = 1, kHandOver = 2;
template <int kMode>
inline uint32_t HandOver(uint32_t span) {
  if constexpr (kMode == kHandOver) return span < kWideFrom ? span : kWideFrom;
  else return span;
}
inline uint32_t PageRoom(const uint8_t* p) { return 4096u - uint32_t(reinterpret_cast<uintptr_t>(p) & 4095u); }
#if ANY360_XDK_CRT_SSE2
// From offset i on, the 16-byte blocks that start at a + i and b + i, end at most `span` bytes in and stay inside
// the pages of their first bytes, while `stops(i)` (a bit for each byte of the block at i that ends the work) is 0.
// Gives the offset of the first byte a block flags, or the first offset where no block fits.
template <typename F>
[[gnu::always_inline]] inline uint32_t SkipBlocks(const uint8_t* a, const uint8_t* b, uint32_t i, uint32_t span,
                                                  F&& stops) {
  if (span < 16) return i;
  const uint32_t last = span - 16;
  while (i <= last) {
    const uint32_t room_a = PageRoom(a + i), room_b = PageRoom(b + i);
    const uint32_t room = room_a < room_b ? room_a : room_b;
    if (room < 16) return i;
    const uint32_t end = room - 16 < last - i ? i + (room - 16) : last;
    for (; i <= end; i += 16) {
      if (const uint32_t stop = stops(i)) return i + uint32_t(__builtin_ctz(stop));
    }
  }
  return i;
}
inline __m128i Block(const uint8_t* p) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); }
inline uint32_t Mask(__m128i v) { return uint32_t(_mm_movemask_epi8(v)); }
inline uint32_t ZeroBytes(__m128i v) { return Mask(_mm_cmpeq_epi8(v, _mm_setzero_si128())); }
inline uint32_t ZeroElements(__m128i v) { return Mask(_mm_cmpeq_epi16(v, _mm_setzero_si128())); }
// The upper-case ASCII letters lowered (| 32), every other byte as it is.
inline __m128i LowerAscii(__m128i v) {
  const __m128i shifted = _mm_add_epi8(v, _mm_set1_epi8(char(0x80 - 'A')));
  const __m128i upper = _mm_cmplt_epi8(shifted, _mm_set1_epi8(char(0x80 + 26)));
  return _mm_or_si128(v, _mm_and_si128(upper, _mm_set1_epi8(0x20)));
}
// Whether the host runs AVX2 (CPUID and the OS saving the YMM registers). Tests clear `crt_wide_blocks` to run
// the 16-byte paths on such a host.
inline bool crt_wide_blocks = true;
inline bool HostHasAvx2() {
  static const bool has = [] {
    uint32_t a, b, c, d;
    __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1u), "c"(0u));
    constexpr uint32_t kOsxsaveAvx = (1u << 27) | (1u << 28);
    if ((c & kOsxsaveAvx) != kOsxsaveAvx) return false;
    uint32_t lo, hi;
    __asm__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0u));
    if ((lo & 6u) != 6u) return false;
    __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7u), "c"(0u));
    return ((b >> 5) & 1u) != 0;
  }();
  return has && crt_wide_blocks;
}
// SkipBlocks with 64-byte blocks first where one fits in both pages (`wide(i)`: a bit for each of the 64 bytes at
// i), when kWide and from offset kWideFrom on; 16-byte blocks (`narrow(i)`) before it and where only those fit. Short
// strings are done sooner in 16-byte blocks.
template <bool kWide, uint32_t kFrom = kWideFrom, typename N, typename W>
[[gnu::always_inline]] inline uint32_t SkipWideBlocks(const uint8_t* a, const uint8_t* b, uint32_t i, uint32_t span,
                                                      N&& narrow, W&& wide) {
  if constexpr (kWide && kFrom > 0) {
    if (i < kFrom) return SkipWideBlocks<false, 0>(a, b, i, span < kFrom ? span : kFrom, narrow, wide);
  }
  if (span < 16) return i;
  const uint32_t last = span - 16;
  while (i <= last) {
    const uint32_t room_a = PageRoom(a + i), room_b = PageRoom(b + i);
    const uint32_t room = room_a < room_b ? room_a : room_b;
    if (room < 16) return i;
    if constexpr (kWide) {
      if (room >= 64 && last - i >= 48) {
        const uint32_t end = room - 64 < last - 48 - i ? i + (room - 64) : last - 48;
        for (; i <= end; i += 64) {
          if (const uint64_t stop = wide(i)) return i + uint32_t(__builtin_ctzll(stop));
        }
        continue;
      }
    }
    const uint32_t end = room - 16 < last - i ? i + (room - 16) : last;
    for (; i <= end; i += 16) {
      if (const uint32_t stop = narrow(i)) return i + uint32_t(__builtin_ctz(stop));
    }
  }
  return i;
}
// SkipWideBlocks over one string, its plain memory ending on a page: a first block at i, then blocks aligned on
// their size (64 bytes when kWide, else 16), which never leave their page, so no page is checked. Where the first
// block would leave its page, SkipWideBlocks.
template <bool kWide, typename N, typename W>
[[gnu::always_inline]] inline uint32_t SkipAlignedBlocks(const uint8_t* p, uint32_t i, uint32_t span, N&& narrow,
                                                         W&& wide) {
  if constexpr (kWide) {
    if (i < kWideFrom) return SkipAlignedBlocks<false>(p, i, span < kWideFrom ? span : kWideFrom, narrow, wide);
  }
  constexpr uint32_t kSize = kWide ? 64 : 16;
  if (span - i < kSize || PageRoom(p + i) < kSize) return SkipWideBlocks<kWide, 0>(p, p, i, span, narrow, wide);
  const auto stops = [&](uint32_t at) -> uint64_t {
    if constexpr (kWide) return wide(at);
    else return narrow(at);
  };
  if (const uint64_t stop = stops(i)) return i + uint32_t(__builtin_ctzll(stop));
  for (i += kSize - uint32_t(reinterpret_cast<uintptr_t>(p + i) & (kSize - 1)); i < span; i += kSize) {
    if (const uint64_t stop = stops(i)) return i + uint32_t(__builtin_ctzll(stop));
  }
  return span;
}
[[gnu::target("avx2")]] inline __m256i Block32(const uint8_t* p) {
  return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
}
[[gnu::target("avx2")]] inline uint64_t Mask64(__m256i low, __m256i high) {
  return uint64_t(uint32_t(_mm256_movemask_epi8(low))) | uint64_t(uint32_t(_mm256_movemask_epi8(high))) << 32;
}
[[gnu::target("avx2")]] inline __m256i Zero32(__m256i v) { return _mm256_cmpeq_epi8(v, _mm256_setzero_si256()); }
[[gnu::target("avx2")]] inline __m256i LowerAscii32(__m256i v) {
  const __m256i shifted = _mm256_add_epi8(v, _mm256_set1_epi8(char(0x80 - 'A')));
  const __m256i upper = _mm256_cmpgt_epi8(_mm256_set1_epi8(char(0x80 + 26)), shifted);
  return _mm256_or_si256(v, _mm256_and_si256(upper, _mm256_set1_epi8(0x20)));
}
// The first zero byte of the `size` bytes at p, or null, 64 bytes at a time where they stay in one page.
[[gnu::noinline, gnu::target("avx2")]] inline const uint8_t* FindZeroWide(const uint8_t* p, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) {
    i = SkipWideBlocks<true, 0>(
        p, p, i, size, [&](uint32_t at) { return ZeroBytes(Block(p + at)); },
        [&](uint32_t at) __attribute__((target("avx2"))) -> uint64_t {
          return Mask64(Zero32(Block32(p + at)), Zero32(Block32(p + at + 32)));
        });
    if (i >= size) break;
    if (!p[i]) return p + i;
  }
  return nullptr;
}
#endif
// The first zero byte of the `size` bytes at p, or null: the head a byte at a time, the rest 64 bytes at a time on an AVX2 host,
// else by the host's memchr.
inline const uint8_t* FindZero(const uint8_t* p, size_t size) {
  const size_t head = size < 16 ? size : 16;
  for (size_t i = 0; i < head; ++i) {
    if (!p[i]) return p + i;
  }
  if (head >= size) return nullptr;
#if ANY360_XDK_CRT_SSE2
  constexpr size_t kFirst = kWideFrom - 16;
  if (size - head > kFirst + 64 && size <= 0xFFFFFFFFu && HostHasAvx2()) {
    if (const void* zero = std::memchr(p + head, 0, kFirst)) return static_cast<const uint8_t*>(zero);
    return FindZeroWide(p + head + kFirst, uint32_t(size - head - kFirst));
  }
#endif
  return static_cast<const uint8_t*>(std::memchr(p + head, 0, size - head));
}
// The index of the first zero 16-bit element of the `count` elements at p (count when there is none), all of them
// plain memory, read 16 bytes at a time where a block stays inside its first byte's page.
inline uint32_t ZeroElementIndex(const uint8_t* p, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
#if ANY360_XDK_CRT_SSE2
    if (2 * i >= kWideHead) {
      i = SkipBlocks(p, p, 2 * i, 2 * count, [&](uint32_t at) { return ZeroElements(Block(p + at)); }) / 2;
      if (i >= count) break;
    }
#endif
    if (!(p[2 * i] | p[2 * i + 1])) return i;
  }
  return count;
}
}  // namespace detail

// wcslen: the 16-bit elements before the first zero one.
namespace detail {
[[gnu::noinline]] inline bool WcslenBlocks(const Memory& memory, uint32_t string, uint32_t from, uint64_t& r3) {
  uint32_t at = string + from;
#if ANY360_XDK_CRT_SSE2
  const uint32_t span = PlainSpan(string);
  const uint8_t* bytes = memory.Host(string);
#endif
  for (;;) {
#if ANY360_XDK_CRT_SSE2
    at = string + SkipBlocks(bytes, bytes, at - string, span, [&](uint32_t i) { return ZeroElements(Block(bytes + i)); });
#endif
    if (IsRegisterWindow(at)) return false;
    const uint8_t* p = memory.Host(at);
    if (!(p[0] | p[1])) break;
    at += 2;
  }
  // Its code counts the bytes to past the zero, halves them as a signed 32-bit value and takes one off.
  r3 = uint64_t(int64_t(int32_t(at + 2 - string) >> 1) - 1);
  return true;
}
}  // namespace detail
[[gnu::always_inline]] inline bool CrtWcslen(const Memory& memory, uint32_t string, uint64_t& r3) {
  if (PlainSpan(string) < detail::kWideHead) return detail::WcslenBlocks(memory, string, 0, r3);
  const uint8_t* p = memory.Host(string);
  for (uint32_t i = 0; i < detail::kWideHead; i += 2) {
    if (!(p[i] | p[i + 1])) {
      r3 = uint64_t(int64_t(int32_t(i + 2) >> 1) - 1);
      return true;
    }
  }
  return detail::WcslenBlocks(memory, string, detail::kWideHead, r3);
}

// strchr: the address of the first byte equal to `character` (the 32 bits of r4, compared with the byte as a whole:
// a value above 255 is never found), of the terminator when `character` is 0, or 0. `string_register` is r3 whole:
// the address found keeps its high half.
namespace detail {
template <int kMode>
[[gnu::always_inline]] inline bool StrchrScan(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3, uint32_t start, uint32_t* resume) {
  constexpr bool kAvx2 = kMode == kWideMode;
  const uint32_t string = uint32_t(string_register), span = PlainSpan(string);
  uint32_t i = start ? start : span < kScalarHead ? span : kScalarHead;
  const uint8_t* bytes = memory.Host(string);
#if ANY360_XDK_CRT_SSE2
  const __m128i wanted = _mm_set1_epi8(char(character));
  const uint32_t can_match = character - 1u < 255u ? 0xFFFFu : 0u;
#endif
  while (i < span) {
#if ANY360_XDK_CRT_SSE2
    if constexpr (kMode == kHandOver) {
      if (i > kWideFrom) {
        *resume = i;
        return false;
      }
    }
#endif
#if ANY360_XDK_CRT_SSE2
    i = SkipAlignedBlocks<kAvx2>(bytes, i, HandOver<kMode>(span), [&](uint32_t at) {
      const __m128i v = Block(bytes + at);
      return ZeroBytes(v) | (Mask(_mm_cmpeq_epi8(v, wanted)) & can_match);
    }, [&](uint32_t at) __attribute__((target("avx2"))) -> uint64_t {
      const __m256i low = Block32(bytes + at), high = Block32(bytes + at + 32);
      const __m256i all = _mm256_set1_epi8(char(character));
      return Mask64(Zero32(low), Zero32(high)) |
             (Mask64(_mm256_cmpeq_epi8(low, all), _mm256_cmpeq_epi8(high, all)) & (can_match ? ~0ull : 0ull));
    });
    if (i >= span) break;
#endif
    const uint8_t byte = bytes[i];
    if (character ? byte == character : byte == 0) {
      r3 = (string_register & 0xFFFFFFFF00000000ull) | (string + i);
      return true;
    }
    if (!byte) {
      r3 = 0;
      return true;
    }
    ++i;
  }
  return false;
}
#if ANY360_XDK_CRT_SSE2
[[gnu::noinline, gnu::target("avx2")]] inline bool StrchrBlocksWide(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3, uint32_t start) {
  return StrchrScan<kWideMode>(memory, string_register, character, r3, start, nullptr);
}
#endif
[[gnu::noinline]] inline bool StrchrBlocks(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3) {
#if ANY360_XDK_CRT_SSE2
  if (HostHasAvx2()) {
    uint32_t resume = 0;
    const bool done = StrchrScan<kHandOver>(memory, string_register, character, r3, 0, &resume);
    return done || !resume ? done : StrchrBlocksWide(memory, string_register, character, r3, resume);
  }
#endif
  return StrchrScan<kNarrowMode>(memory, string_register, character, r3, 0, nullptr);
}
}  // namespace detail
[[gnu::always_inline]] inline bool CrtStrchr(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3) {
  const uint32_t string = uint32_t(string_register), span = PlainSpan(string);
  if (!span) return false;
  const uint8_t* bytes = memory.Host(string);
  const uint32_t head = span < detail::kScalarHead ? span : detail::kScalarHead;
#if ANY360_XDK_CRT_SSE2
  if (head == detail::kScalarHead && detail::PageRoom(bytes) >= detail::kScalarHead) {
    const __m128i wanted = _mm_set1_epi8(char(character));
    const uint32_t can_match = character - 1u < 255u ? 0xFFFFu : 0u;
    for (uint32_t at = 0; at < detail::kScalarHead; at += 16) {
      const __m128i v = detail::Block(bytes + at);
      if (const uint32_t stop = detail::ZeroBytes(v) | (detail::Mask(_mm_cmpeq_epi8(v, wanted)) & can_match)) {
        const uint32_t i = at + uint32_t(__builtin_ctz(stop));
        const uint8_t byte = bytes[i];
        r3 = (character ? byte == character : byte == 0) ? (string_register & 0xFFFFFFFF00000000ull) | (string + i)
                                                         : 0;
        return true;
      }
    }
    return detail::StrchrBlocks(memory, string_register, character, r3);
  }
#endif
  for (uint32_t i = 0; i < head; ++i) {
    const uint8_t byte = bytes[i];
    if (character ? byte == character : byte == 0) {
      r3 = (string_register & 0xFFFFFFFF00000000ull) | (string + i);
      return true;
    }
    if (!byte) {
      r3 = 0;
      return true;
    }
  }
  return detail::StrchrBlocks(memory, string_register, character, r3);
}

// strncmp: the difference of the first two bytes that differ within `count` bytes (a signed 32-bit count: none
// when it is not positive), 0 when there is none or the strings end together first.
namespace detail {
template <int kMode>
[[gnu::always_inline]] inline bool StrncmpScan(const Memory& memory, uint64_t left_right, uint32_t count, uint64_t& r3, uint32_t start, uint32_t* resume) {
  constexpr bool kAvx2 = kMode == kWideMode;
  const uint32_t left = uint32_t(left_right >> 32), right = uint32_t(left_right);
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* a = memory.Host(left);
  const uint8_t* b = memory.Host(right);
  uint32_t i = start ? start : span < kScalarHead ? span : kScalarHead;
  while (i < span) {
#if ANY360_XDK_CRT_SSE2
    if constexpr (kMode == kHandOver) {
      if (i > kWideFrom) {
        *resume = i;
        return false;
      }
    }
#endif
#if ANY360_XDK_CRT_SSE2
    i = SkipWideBlocks<kAvx2>(a, b, i, HandOver<kMode>(span < count - 1 ? span : count - 1), [&](uint32_t at) {
      const __m128i x = Block(a + at), y = Block(b + at);
      return (~Mask(_mm_cmpeq_epi8(x, y)) | ZeroBytes(x)) & 0xFFFFu;
    }, [&](uint32_t at) __attribute__((target("avx2"))) -> uint64_t {
      const __m256i x0 = Block32(a + at), y0 = Block32(b + at), x1 = Block32(a + at + 32), y1 = Block32(b + at + 32);
      return ~Mask64(_mm256_cmpeq_epi8(x0, y0), _mm256_cmpeq_epi8(x1, y1)) | Mask64(Zero32(x0), Zero32(x1));
    });
    if (i >= span) break;
#endif
    r3 = uint64_t(int64_t(a[i]) - int64_t(b[i]));
    if (i + 1 == count || !a[i] || a[i] != b[i]) return true;
    ++i;
  }
  return false;
}
#if ANY360_XDK_CRT_SSE2
[[gnu::noinline, gnu::target("avx2")]] inline bool StrncmpBlocksWide(const Memory& memory, uint64_t left_right, uint32_t count, uint64_t& r3, uint32_t start) {
  return StrncmpScan<kWideMode>(memory, left_right, count, r3, start, nullptr);
}
#endif
[[gnu::noinline]] inline bool StrncmpBlocks(const Memory& memory, uint64_t left_right, uint32_t count, uint64_t& r3) {
#if ANY360_XDK_CRT_SSE2
  if (HostHasAvx2()) {
    uint32_t resume = 0;
    const bool done = StrncmpScan<kHandOver>(memory, left_right, count, r3, 0, &resume);
    return done || !resume ? done : StrncmpBlocksWide(memory, left_right, count, r3, resume);
  }
#endif
  return StrncmpScan<kNarrowMode>(memory, left_right, count, r3, 0, nullptr);
}
}  // namespace detail
inline bool CrtStrncmp(const Memory& memory, uint32_t left, uint32_t right, uint32_t count, uint64_t& r3) {
  r3 = 0;
  if (int32_t(count) <= 0) return true;
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  if (!span) return false;
  const uint8_t* a = memory.Host(left);
  const uint8_t* b = memory.Host(right);
  const uint32_t head = span < detail::kScalarHead ? span : detail::kScalarHead;
  for (uint32_t i = 0; i < head; ++i) {
    r3 = uint64_t(int64_t(a[i]) - int64_t(b[i]));
    if (i + 1 == count || !a[i] || a[i] != b[i]) return true;
  }
  return detail::StrncmpBlocks(memory, uint64_t(left) << 32 | right, count, r3);
}

namespace detail {
// strncpy and wcsncpy on ranges apart: the source up to its terminator, then zeros, through the host's copies.
[[gnu::noinline]] inline bool StrncpyApart(uint8_t* to, const uint8_t* from, uint32_t count) {
  const uint8_t* zero = FindZero(from, count);
  const uint32_t copied = zero ? uint32_t(zero - from) + 1 : count;
  std::memcpy(to, from, copied);
  std::memset(to + copied, 0, count - copied);
  return true;
}
[[gnu::noinline]] inline bool WcsncpyApart(uint8_t* to, const uint8_t* from, uint32_t count) {
  const uint32_t zero = ZeroElementIndex(from, count);
  const uint32_t copied = zero < count ? zero + 1 : count;
  std::memcpy(to, from, 2 * size_t(copied));
  std::memset(to + 2 * size_t(copied), 0, 2 * size_t(count - copied));
  return true;
}
}  // namespace detail
inline bool AreApart(uint32_t a, uint32_t b, uint32_t size) { return a >= b ? a - b >= size : b - a >= size; }
#if ANY360_XDK_CRT_SSE2
namespace detail {
// strncpy of 16 to 64 bytes on ranges apart, the source's blocks of 16 covering `count` in one page: each written byte
// the source's while before its terminator (that included), else 0, by stores that overlap inside the `count` bytes.
[[gnu::noinline]] inline void StrncpyShort(uint8_t* to, const uint8_t* from, uint32_t count) {
  uint64_t zero = ZeroBytes(Block(from)) | ZeroBytes(Block(from + 16)) << 16;
  if (count > 32) zero |= uint64_t(ZeroBytes(Block(from + 32)) | ZeroBytes(Block(from + 48)) << 16) << 32;
  const __m128i kept = _mm_set1_epi8(char(zero ? __builtin_ctzll(zero) + 1 : 64));
  const __m128i index = _mm_setr_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
  const auto at = [&](uint32_t offset) {
    return _mm_and_si128(Block(from + offset),
                         _mm_cmpgt_epi8(kept, _mm_add_epi8(index, _mm_set1_epi8(char(offset)))));
  };
  if (count >= 16) {
    for (uint32_t offset = 0; offset + 16 < count; offset += 16)
      _mm_storeu_si128(reinterpret_cast<__m128i*>(to + offset), at(offset));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(to + count - 16), at(count - 16));
  } else if (count >= 8) {
    _mm_storel_epi64(reinterpret_cast<__m128i*>(to), at(0));
    _mm_storel_epi64(reinterpret_cast<__m128i*>(to + count - 8), at(count - 8));
  } else {
    const uint32_t first = uint32_t(_mm_cvtsi128_si32(at(0))), last = uint32_t(_mm_cvtsi128_si32(at(count - 4)));
    std::memcpy(to, &first, 4);
    std::memcpy(to + count - 4, &last, 4);
  }
}
}  // namespace detail
#endif

// strncpy: the source's bytes up to its terminator, `count` at most, then zeros up to `count` bytes. Ranges that
// overlap go a byte at a time from the first, as its code does. Declines ranges of `count` bytes that are not plain
// memory.
inline bool CrtStrncpyAccepts(uint32_t dest, uint32_t source, uint32_t count) {
  return IsPlainMemory(dest, count) && IsPlainMemory(source, count);
}
[[gnu::always_inline]] inline bool CrtStrncpy(const Memory& memory, uint32_t dest, uint32_t source, uint32_t count) {
  if (!CrtStrncpyAccepts(dest, source, count)) return false;
  uint8_t* to = memory.Host(dest);
  const uint8_t* from = memory.Host(source);
#if ANY360_XDK_CRT_SSE2
  if (count >= 16 && count <= 64 && detail::PageRoom(from) >= (count > 32 ? 64u : 32u) &&
      AreApart(dest, source, count)) {
    detail::StrncpyShort(to, from, count);
    return true;
  }
#endif
  if (count > 32 && AreApart(dest, source, count)) return detail::StrncpyApart(to, from, count);
  uint32_t i = 0;
  while (i < count) {
    const uint8_t byte = from[i];
    to[i++] = byte;
    if (!byte) break;
  }
  for (; i < count; ++i) to[i] = 0;
  return true;
}

// strrchr: the address of the last byte equal to `character` before the terminator (of the terminator when
// `character` is 0), or 0; the 32 bits of r4 compared with the byte as a whole, the register's high half kept, as
// strchr.
namespace detail {
template <int kMode>
[[gnu::always_inline]] inline bool StrrchrScan(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3, uint32_t start, uint32_t* resume) {
  constexpr bool kAvx2 = kMode == kWideMode;
  const uint64_t high = string_register & 0xFFFFFFFF00000000ull;
  const uint32_t string = uint32_t(string_register), span = PlainSpan(string);
  const uint8_t* bytes = memory.Host(string);
  uint32_t i = start ? start : span < kScalarHead ? span : kScalarHead;
#if ANY360_XDK_CRT_SSE2
  const __m128i wanted = _mm_set1_epi8(char(character));
  const uint32_t can_match = character - 1u < 255u ? 0xFFFFu : 0u;
#endif
  while (i < span) {
#if ANY360_XDK_CRT_SSE2
    if constexpr (kMode == kHandOver) {
      if (i > kWideFrom) {
        *resume = i;
        return false;
      }
    }
#endif
#if ANY360_XDK_CRT_SSE2
    i = SkipAlignedBlocks<kAvx2>(bytes, i, HandOver<kMode>(span), [&](uint32_t at) {
      const __m128i v = Block(bytes + at);
      const uint32_t zero = ZeroBytes(v);
      const uint32_t found =
          Mask(_mm_cmpeq_epi8(v, wanted)) & can_match & (zero ? (zero & (0u - zero)) - 1u : 0xFFFFu);
      if (found) r3 = high | (string + at + 31u - uint32_t(__builtin_clz(found)));
      return zero;
    }, [&](uint32_t at) __attribute__((target("avx2"))) -> uint64_t {
      const __m256i low = Block32(bytes + at), top = Block32(bytes + at + 32);
      const __m256i all = _mm256_set1_epi8(char(character));
      const uint64_t zero = Mask64(Zero32(low), Zero32(top));
      const uint64_t found = Mask64(_mm256_cmpeq_epi8(low, all), _mm256_cmpeq_epi8(top, all)) &
                             (can_match ? ~0ull : 0ull) & (zero ? (zero & (0ull - zero)) - 1u : ~0ull);
      if (found) r3 = high | (string + at + 63u - uint32_t(__builtin_clzll(found)));
      return zero;
    });
    if (i >= span) break;
#endif
    const uint8_t byte = bytes[i];
    if (character ? byte == character : byte == 0) r3 = high | (string + i);
    if (!byte) return true;
    ++i;
  }
  return false;
}
#if ANY360_XDK_CRT_SSE2
[[gnu::noinline, gnu::target("avx2")]] inline bool StrrchrBlocksWide(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3, uint32_t start) {
  return StrrchrScan<kWideMode>(memory, string_register, character, r3, start, nullptr);
}
#endif
[[gnu::noinline]] inline bool StrrchrBlocks(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3) {
#if ANY360_XDK_CRT_SSE2
  if (HostHasAvx2()) {
    uint32_t resume = 0;
    const bool done = StrrchrScan<kHandOver>(memory, string_register, character, r3, 0, &resume);
    return done || !resume ? done : StrrchrBlocksWide(memory, string_register, character, r3, resume);
  }
#endif
  return StrrchrScan<kNarrowMode>(memory, string_register, character, r3, 0, nullptr);
}
}  // namespace detail
[[gnu::always_inline]] inline bool CrtStrrchr(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3) {
  const uint64_t high = string_register & 0xFFFFFFFF00000000ull;
  const uint32_t string = uint32_t(string_register), span = PlainSpan(string);
  if (!span) return false;
  const uint8_t* bytes = memory.Host(string);
  r3 = 0;
  const uint32_t head = span < detail::kScalarHead ? span : detail::kScalarHead;
#if ANY360_XDK_CRT_SSE2
  if (head == detail::kScalarHead && detail::PageRoom(bytes) >= detail::kScalarHead) {
    const __m128i wanted = _mm_set1_epi8(char(character));
    const uint32_t can_match = character - 1u < 255u ? 0xFFFFu : 0u;
    for (uint32_t at = 0; at < detail::kScalarHead; at += 16) {
      const __m128i v = detail::Block(bytes + at);
      const uint32_t zero = detail::ZeroBytes(v);
      const uint32_t found =
          detail::Mask(_mm_cmpeq_epi8(v, wanted)) & can_match & (zero ? (zero & (0u - zero)) - 1u : 0xFFFFu);
      if (found) r3 = high | (string + at + 31u - uint32_t(__builtin_clz(found)));
      if (zero) {
        if (!character) r3 = high | (string + at + uint32_t(__builtin_ctz(zero)));
        return true;
      }
    }
    return detail::StrrchrBlocks(memory, string_register, character, r3);
  }
#endif
  for (uint32_t i = 0; i < head; ++i) {
    const uint8_t byte = bytes[i];
    if (character ? byte == character : byte == 0) r3 = high | (string + i);
    if (!byte) return true;
  }
  return detail::StrrchrBlocks(memory, string_register, character, r3);
}

// tolower and toupper of the "C" locale, on the whole register: 32 added to (taken from) r3 when its low half is
// an upper-case (lower-case) ASCII letter.
inline uint64_t CrtTolower(uint64_t r3) { return uint32_t(r3) - 65u <= 25u ? r3 + 32 : r3; }
inline uint64_t CrtToupper(uint64_t r3) { return uint32_t(r3) - 97u <= 25u ? r3 - 32 : r3; }

// The bytes a function is about to write, known before it writes (a host that compares the function with the
// title's own code keeps them).
struct Range {
  uint32_t at = 0, size = 0;
};

// wcsncpy: strncpy on 16-bit elements (`count` of them). Declines ranges that are not plain memory.
inline bool CrtWcsncpyPlan(uint32_t dest, uint32_t source, uint32_t count, Range& write) {
  if (count > 0x00800000u) return false;
  write = {dest, 2 * count};
  return IsPlainMemory(dest, write.size) && IsPlainMemory(source, write.size);
}
inline bool CrtWcsncpy(const Memory& memory, uint32_t dest, uint32_t source, uint32_t count) {
  Range write;
  if (!CrtWcsncpyPlan(dest, source, count, write)) return false;
  uint8_t* to = memory.Host(dest);
  const uint8_t* from = memory.Host(source);
  if (count > 16 && AreApart(dest, source, write.size)) return detail::WcsncpyApart(to, from, count);
  uint32_t i = 0;
  while (i < count) {
    const uint8_t high = from[2 * i], low = from[2 * i + 1];
    to[2 * i] = high;
    to[2 * i + 1] = low;
    ++i;
    if (!(high | low)) break;
  }
  for (; i < count; ++i) to[2 * i] = to[2 * i + 1] = 0;
  return true;
}

// wcscpy: the source's 16-bit elements up to and with its zero one. Declines a source that reaches the register
// window or runs past 16 MB, a destination that overlaps it (its code would copy what it has just written) and
// ranges that are not plain memory.
inline bool CrtWcscpyPlan(const Memory& memory, uint32_t dest, uint32_t source, Range& write) {
  uint64_t length = 0;
  if (!CrtWcslen(memory, source, length) || length >= 0x00800000u) return false;
  write = {dest, uint32_t(2 * (length + 1))};
  return AreApart(dest, source, write.size) && detail::ArePlain(dest, source, write.size);
}
inline bool CrtWcscpy(const Memory& memory, uint32_t dest, uint32_t source) {
  Range write;
  if (!CrtWcscpyPlan(memory, dest, source, write)) return false;
  std::memcpy(memory.Host(dest), memory.Host(source), write.size);
  return true;
}

namespace detail {
[[gnu::noinline]] inline bool StrncatPlanBlocks(const Memory& memory, uint64_t dest_source, uint32_t count,
                                                Range& write) {
  const uint32_t dest = uint32_t(dest_source >> 32), source = uint32_t(dest_source);
  uint32_t end = dest;
  const uint32_t dest_span = PlainSpan(dest);
  if (const uint8_t* zero = dest_span ? FindZero(memory.Host(dest), dest_span) : nullptr) {
    end = dest + uint32_t(zero - memory.Host(dest));
    if (end - dest >= 0x01000000u) return false;
  } else {
    for (; *memory.Host(end); ++end) {
      if (IsRegisterWindow(end) || end - dest >= 0x01000000u) return false;
    }
  }
  const uint32_t limit = count < 0x01000000u ? count : 0x01000000u, source_span = PlainSpan(source);
  uint32_t length = 0;
  const uint8_t* zero = FindZero(memory.Host(source), limit < source_span ? limit : source_span);
  if (zero) {
    length = uint32_t(zero - memory.Host(source));
  } else if (limit <= source_span) {
    length = limit;
  } else {
    for (length = source_span; length < limit; ++length) {
      if (IsRegisterWindow(source + length)) return false;
      if (!*memory.Host(source + length)) break;
    }
  }
  if (length >= 0x01000000u) return false;
  write = {end, length + 1};
  return AreApart(end, source, write.size) && ArePlain(end, source, write.size);
}
}  // namespace detail
// strncat: after the destination's terminator, the source's bytes up to its terminator, `count` at most, then a
// terminator. Declines strings that reach the register window, a destination string of 16 MB or more, a written
// range that overlaps the source and ranges that are not plain memory.
[[gnu::always_inline]] inline bool CrtStrncatPlan(const Memory& memory, uint32_t dest, uint32_t source, uint32_t count, Range& write) {
  uint32_t end = dest;
  for (; *memory.Host(end); ++end) {
    if (IsRegisterWindow(end)) return false;
    if (end - dest == detail::kScalarHead) {
      return detail::StrncatPlanBlocks(memory, uint64_t(dest) << 32 | source, count, write);
    }
  }
  uint32_t length = 0;
  for (; length < count; ++length) {
    if (IsRegisterWindow(source + length)) return false;
    if (!*memory.Host(source + length)) break;
    if (length == detail::kScalarHead) {
      return detail::StrncatPlanBlocks(memory, uint64_t(dest) << 32 | source, count, write);
    }
  }
  write = {end, length + 1};
  return AreApart(end, source, write.size) && detail::ArePlain(end, source, write.size);
}
inline bool CrtStrncat(const Memory& memory, uint32_t dest, uint32_t source, uint32_t count) {
  Range write;
  if (!CrtStrncatPlan(memory, dest, source, count, write)) return false;
  uint8_t* to = memory.Host(write.at);
  std::memcpy(to, memory.Host(source), write.size - 1);
  to[write.size - 1] = 0;
  return true;
}

// wcscmp: -1, 0 or 1 in the whole register, as the first 16-bit elements that differ compare (unsigned), 0 when the
// strings end together.
namespace detail {
[[gnu::noinline]] inline bool WcscmpBlocks(const Memory& memory, uint64_t left_right, uint32_t i, uint64_t& r3) {
  const uint32_t left = uint32_t(left_right >> 32), right = uint32_t(left_right);
#if ANY360_XDK_CRT_SSE2
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* a = memory.Host(left);
  const uint8_t* b = memory.Host(right);
#endif
  for (;;) {
#if ANY360_XDK_CRT_SSE2
    i = SkipBlocks(a, b, i, span, [&](uint32_t at) {
      const __m128i x = Block(a + at), y = Block(b + at);
      return (~Mask(_mm_cmpeq_epi16(x, y)) | ZeroElements(x)) & 0xFFFFu;
    });
#endif
    if (IsRegisterWindow(left + i) || IsRegisterWindow(right + i)) return false;
    const uint8_t* p = memory.Host(left + i);
    const uint8_t* q = memory.Host(right + i);
    const uint32_t x = uint32_t(p[0]) << 8 | p[1], y = uint32_t(q[0]) << 8 | q[1];
    if (x != y) {
      r3 = x < y ? ~0ull : 1;
      return true;
    }
    if (!x) {
      r3 = 0;
      return true;
    }
    i += 2;
  }
}
}  // namespace detail
[[gnu::always_inline]] inline bool CrtWcscmp(const Memory& memory, uint32_t left, uint32_t right, uint64_t& r3) {
  const uint64_t left_right = uint64_t(left) << 32 | right;
  if (PlainSpan(left) < detail::kWideHead || PlainSpan(right) < detail::kWideHead)
    return detail::WcscmpBlocks(memory, left_right, 0, r3);
  const uint8_t* p = memory.Host(left);
  const uint8_t* q = memory.Host(right);
  for (uint32_t i = 0; i < detail::kWideHead; i += 2) {
    const uint32_t x = uint32_t(p[i]) << 8 | p[i + 1], y = uint32_t(q[i]) << 8 | q[i + 1];
    if (x != y) {
      r3 = x < y ? ~0ull : 1;
      return true;
    }
    if (!x) {
      r3 = 0;
      return true;
    }
  }
  return detail::WcscmpBlocks(memory, left_right, detail::kWideHead, r3);
}

// _wcsicmp: the difference, in the whole register, of the first two 16-bit elements that differ once A-Z are lowered
// (+32; no other element changes), 0 when the strings end together. Declines a null string (the function reports it
// through _invalid_parameter) and a string that reaches the register window.
namespace detail {
inline uint32_t LowerElement(uint32_t c) { return c - 65u <= 25u ? c + 32 : c; }
#if ANY360_XDK_CRT_SSE2
inline __m128i LowerElements(__m128i v) {
  const __m128i swapped = _mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8));
  const __m128i from_a = _mm_xor_si128(_mm_sub_epi16(swapped, _mm_set1_epi16(65)), _mm_set1_epi16(int16_t(0x8000)));
  const __m128i upper = _mm_cmplt_epi16(from_a, _mm_set1_epi16(int16_t(0x8000 + 26)));
  return _mm_add_epi16(swapped, _mm_and_si128(upper, _mm_set1_epi16(32)));
}
#endif
[[gnu::noinline]] inline bool WcsicmpBlocks(const Memory& memory, uint64_t left_right, uint32_t i, uint64_t& r3) {
  const uint32_t left = uint32_t(left_right >> 32), right = uint32_t(left_right);
#if ANY360_XDK_CRT_SSE2
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* a = memory.Host(left);
  const uint8_t* b = memory.Host(right);
#endif
  for (;;) {
#if ANY360_XDK_CRT_SSE2
    i = SkipBlocks(a, b, i, span, [&](uint32_t at) {
      const __m128i x = Block(a + at), y = Block(b + at);
      return (~Mask(_mm_cmpeq_epi16(LowerElements(x), LowerElements(y))) | ZeroElements(x)) & 0xFFFFu;
    });
#endif
    if (IsRegisterWindow(left + i) || IsRegisterWindow(right + i)) return false;
    const uint8_t* p = memory.Host(left + i);
    const uint8_t* q = memory.Host(right + i);
    const uint32_t x = LowerElement(uint32_t(p[0]) << 8 | p[1]), y = LowerElement(uint32_t(q[0]) << 8 | q[1]);
    if (x != y || !x) {
      r3 = uint64_t(int64_t(x) - int64_t(y));
      return true;
    }
    i += 2;
  }
}
}  // namespace detail
inline bool CrtWcsicmp(const Memory& memory, uint32_t left, uint32_t right, uint64_t& r3) {
  if (!left || !right) return false;
  const uint64_t left_right = uint64_t(left) << 32 | right;
  if (PlainSpan(left) < detail::kWideHead || PlainSpan(right) < detail::kWideHead)
    return detail::WcsicmpBlocks(memory, left_right, 0, r3);
  const uint8_t* p = memory.Host(left);
  const uint8_t* q = memory.Host(right);
  for (uint32_t i = 0; i < detail::kWideHead; i += 2) {
    const uint32_t x = detail::LowerElement(uint32_t(p[i]) << 8 | p[i + 1]);
    const uint32_t y = detail::LowerElement(uint32_t(q[i]) << 8 | q[i + 1]);
    if (x != y || !x) {
      r3 = uint64_t(int64_t(x) - int64_t(y));
      return true;
    }
  }
  return detail::WcsicmpBlocks(memory, left_right, detail::kWideHead, r3);
}

// strlen and strcmp as loops of bytes. The three titles carry these two inside Havok's code (in Test Drive
// Unlimited's map; at the head of Havok in Crackdown's): middleware, kept as it is, so no title binds them. They
// are here, with their models and tests, for what they do: the C runtime's own strlen and strcmp are not the same
// instructions in the three titles and will each need its build read, and this is the value they must give.
// strlen: the bytes before the terminator, in the register's low half. strcmp: the difference of the first two
// bytes that differ, in the whole register, 0 when the strings end together.
inline bool CrtStrlen(const Memory& memory, uint32_t string, uint64_t& r3) {
  const uint32_t span = PlainSpan(string);
  if (!span) return false;
  const uint8_t* bytes = memory.Host(string);
  // The host's search for the terminator: it looks at no byte past the first zero's own aligned block.
  const void* end = std::memchr(bytes, 0, span);
  if (!end) return false;
  r3 = uint32_t(static_cast<const uint8_t*>(end) - bytes);
  return true;
}
namespace detail {
template <int kMode>
[[gnu::always_inline]] inline bool StrcmpScan(const Memory& memory, uint64_t left_right, uint64_t& r3, uint32_t start, uint32_t* resume) {
  constexpr bool kAvx2 = kMode == kWideMode;
  const uint32_t left = uint32_t(left_right >> 32), right = uint32_t(left_right);
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* a = memory.Host(left);
  const uint8_t* b = memory.Host(right);
  uint32_t i = start ? start : span < kScalarHead ? span : kScalarHead;
  while (i < span) {
#if ANY360_XDK_CRT_SSE2
    if constexpr (kMode == kHandOver) {
      if (i > kWideFrom) {
        *resume = i;
        return false;
      }
    }
#endif
#if ANY360_XDK_CRT_SSE2
    i = SkipWideBlocks<kAvx2>(a, b, i, HandOver<kMode>(span), [&](uint32_t at) {
      const __m128i x = Block(a + at), y = Block(b + at);
      return (~Mask(_mm_cmpeq_epi8(x, y)) | ZeroBytes(x)) & 0xFFFFu;
    }, [&](uint32_t at) __attribute__((target("avx2"))) -> uint64_t {
      const __m256i x0 = Block32(a + at), y0 = Block32(b + at), x1 = Block32(a + at + 32), y1 = Block32(b + at + 32);
      return ~Mask64(_mm256_cmpeq_epi8(x0, y0), _mm256_cmpeq_epi8(x1, y1)) | Mask64(Zero32(x0), Zero32(x1));
    });
    if (i >= span) break;
#endif
    if (a[i] != b[i] || !a[i]) {
      r3 = uint64_t(int64_t(a[i]) - int64_t(b[i]));
      return true;
    }
    ++i;
  }
  return false;
}
#if ANY360_XDK_CRT_SSE2
[[gnu::noinline, gnu::target("avx2")]] inline bool StrcmpBlocksWide(const Memory& memory, uint64_t left_right, uint64_t& r3, uint32_t start) {
  return StrcmpScan<kWideMode>(memory, left_right, r3, start, nullptr);
}
#endif
[[gnu::noinline]] inline bool StrcmpBlocks(const Memory& memory, uint64_t left_right, uint64_t& r3) {
#if ANY360_XDK_CRT_SSE2
  if (HostHasAvx2()) {
    uint32_t resume = 0;
    const bool done = StrcmpScan<kHandOver>(memory, left_right, r3, 0, &resume);
    return done || !resume ? done : StrcmpBlocksWide(memory, left_right, r3, resume);
  }
#endif
  return StrcmpScan<kNarrowMode>(memory, left_right, r3, 0, nullptr);
}
}  // namespace detail
[[gnu::always_inline]] inline bool CrtStrcmp(const Memory& memory, uint32_t left, uint32_t right, uint64_t& r3) {
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* a = memory.Host(left);
  const uint8_t* b = memory.Host(right);
  const uint32_t head = span < detail::kScalarHead ? span : detail::kScalarHead;
#if ANY360_XDK_CRT_SSE2
  if (head == detail::kScalarHead && detail::PageRoom(a) >= detail::kScalarHead &&
      detail::PageRoom(b) >= detail::kScalarHead) {
    for (uint32_t at = 0; at < detail::kScalarHead; at += 16) {
      const __m128i x = detail::Block(a + at), y = detail::Block(b + at);
      if (const uint32_t stop = (~detail::Mask(_mm_cmpeq_epi8(x, y)) | detail::ZeroBytes(x)) & 0xFFFFu) {
        const uint32_t i = at + uint32_t(__builtin_ctz(stop));
        r3 = uint64_t(int64_t(a[i]) - int64_t(b[i]));
        return true;
      }
    }
    return detail::StrcmpBlocks(memory, uint64_t(left) << 32 | right, r3);
  }
#endif
  for (uint32_t i = 0; i < head; ++i) {
    if (a[i] != b[i] || !a[i]) {
      r3 = uint64_t(int64_t(a[i]) - int64_t(b[i]));
      return true;
    }
  }
  return detail::StrcmpBlocks(memory, uint64_t(left) << 32 | right, r3);
}

// mbtowc of the "C" locale: a byte is a character. With no source or a count of 0, nothing and 0; otherwise the
// source's first byte as a 16-bit element at `dest` (when there is one) and 1, or 0 for the terminator. Declines a
// source in the register window and a destination that is not plain memory. The plan says what is written.
inline bool CrtMbtowcPlan(uint32_t dest, uint32_t source, uint32_t count, Range& write) {
  write = {dest, 0};
  if (!source || !count) return true;
  if (IsRegisterWindow(source)) return false;
  if (!dest) return true;
  write.size = 2;
  return IsPlainMemory(dest, 2);
}
inline bool CrtMbtowc(const Memory& memory, uint32_t dest, uint32_t source, uint32_t count, uint64_t& r3) {
  Range write;
  if (!CrtMbtowcPlan(dest, source, count, write)) return false;
  r3 = 0;
  if (!source || !count) return true;
  const uint8_t byte = *memory.Host(source);
  if (dest) {
    uint8_t* to = memory.Host(dest);
    to[0] = 0;
    to[1] = byte;
  }
  r3 = byte ? 1 : 0;
  return true;
}

// _stricmp: the difference of the first two bytes that differ once the upper-case ASCII letters of both are
// lowered, in the whole register, 0 when the strings end together. Its code leaves at the second string's end
// before it lowers anything: the value is then the first string's byte as it is ("B" against "" gives 66).
namespace detail {
// One step of _stricmp at byte i: false while the strings go on alike.
[[gnu::always_inline]] inline bool StricmpStep(const uint8_t* first, const uint8_t* second, uint32_t i, uint64_t& r3) {
  uint32_t a = first[i], b = second[i];
  if (!b) {
    r3 = a;
    return true;
  }
  if (a == b) return false;
  if (b - 65u <= 25u) b |= 32;
  if (a - 65u <= 25u) a |= 32;
  if (a == b) return false;
  r3 = uint64_t(int64_t(a) - int64_t(b));
  return true;
}
template <int kMode>
[[gnu::always_inline]] inline bool StricmpScan(const Memory& memory, uint64_t left_right, uint64_t& r3, uint32_t start, uint32_t* resume) {
  constexpr bool kAvx2 = kMode == kWideMode;
  const uint32_t left = uint32_t(left_right >> 32), right = uint32_t(left_right);
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* first = memory.Host(left);
  const uint8_t* second = memory.Host(right);
  uint32_t i = start ? start : span < kScalarHead ? span : kScalarHead;
  while (i < span) {
#if ANY360_XDK_CRT_SSE2
    if constexpr (kMode == kHandOver) {
      if (i > kWideFrom) {
        *resume = i;
        return false;
      }
    }
#endif
#if ANY360_XDK_CRT_SSE2
    i = SkipWideBlocks<kAvx2>(first, second, i, HandOver<kMode>(span), [&](uint32_t at) {
      const __m128i x = Block(first + at), y = Block(second + at);
      const __m128i same = _mm_cmpeq_epi8(LowerAscii(x), LowerAscii(y));
      return (~Mask(same) | ZeroBytes(y)) & 0xFFFFu;
    }, [&](uint32_t at) __attribute__((target("avx2"))) -> uint64_t {
      const __m256i x0 = Block32(first + at), y0 = Block32(second + at);
      const __m256i x1 = Block32(first + at + 32), y1 = Block32(second + at + 32);
      const __m256i same0 = _mm256_cmpeq_epi8(LowerAscii32(x0), LowerAscii32(y0));
      const __m256i same1 = _mm256_cmpeq_epi8(LowerAscii32(x1), LowerAscii32(y1));
      return ~Mask64(same0, same1) | Mask64(Zero32(y0), Zero32(y1));
    });
    if (i >= span) break;
#endif
    if (StricmpStep(first, second, i++, r3)) return true;
  }
  return false;
}
#if ANY360_XDK_CRT_SSE2
[[gnu::noinline, gnu::target("avx2")]] inline bool StricmpBlocksWide(const Memory& memory, uint64_t left_right, uint64_t& r3, uint32_t start) {
  return StricmpScan<kWideMode>(memory, left_right, r3, start, nullptr);
}
#endif
[[gnu::noinline]] inline bool StricmpBlocks(const Memory& memory, uint64_t left_right, uint64_t& r3) {
#if ANY360_XDK_CRT_SSE2
  if (HostHasAvx2()) {
    uint32_t resume = 0;
    const bool done = StricmpScan<kHandOver>(memory, left_right, r3, 0, &resume);
    return done || !resume ? done : StricmpBlocksWide(memory, left_right, r3, resume);
  }
#endif
  return StricmpScan<kNarrowMode>(memory, left_right, r3, 0, nullptr);
}
}  // namespace detail
inline bool CrtStricmp(const Memory& memory, uint32_t left, uint32_t right, uint64_t& r3) {
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* first = memory.Host(left);
  const uint8_t* second = memory.Host(right);
  const uint32_t head = span < detail::kScalarHead ? span : detail::kScalarHead;
  for (uint32_t i = 0; i < head; ++i) {
    if (detail::StricmpStep(first, second, i, r3)) return true;
  }
  return detail::StricmpBlocks(memory, uint64_t(left) << 32 | right, r3);
}

// strstr: the address of the first place in the string where `needle` is, in the whole register (r3 as it came
// when `needle` is empty), or 0. Both strings must end in plain memory. A string of 65 to 1023 bytes is searched by
// the host's strstr, any other by the scan below.
namespace detail {
inline constexpr uint32_t kStrstrHostFrom = 64, kStrstrHostTo = 1024;
// One pass over the string: places tested 16 (or 32) at a time by the needle's first and last bytes, the block of
// last bytes also finding the string's end; the bytes between are compared for a candidate. A block of last bytes is
// read where it stays in its page, so every byte read is in the string or in a page of it.
inline constexpr uint32_t kNoPlace = ~0u, kOutOfSpan = ~0u - 1, kGoWide = ~0u - 2;
inline uint32_t NeedleAt(const uint8_t* h, const uint8_t* w, uint32_t m, uint32_t from, uint32_t mask) {
  for (; mask; mask &= mask - 1) {
    const uint32_t at = from + uint32_t(__builtin_ctz(mask));
    if (m <= 2 || !std::memcmp(h + at + 1, w + 1, m - 2)) return at;
  }
  return ~0u;
}
// kAvx2: from place i (the bytes before i + m - 1 known not to end the string). Else from place 0, giving kGoWide at
// kWideFrom places when `go_wide`.
template <bool kAvx2>
[[gnu::always_inline]] inline uint32_t StrstrScan(const uint8_t* h, uint32_t span, const uint8_t* w, uint32_t m,
                                                  uint32_t& i, bool go_wide) {
  if constexpr (!kAvx2) {
    for (uint32_t k = 0; k + 1 < m; ++k) {
      if (k >= span) return kOutOfSpan;
      if (!h[k]) return kNoPlace;
    }
    i = 0;
  }
  uint32_t tail = i + m - 1;
#if ANY360_XDK_CRT_SSE2
  if constexpr (kAvx2) {
    const uint32_t found = [&]() __attribute__((target("avx2"))) -> uint32_t {
      const __m256i first = _mm256_set1_epi8(char(w[0])), last = _mm256_set1_epi8(char(w[m - 1]));
      while (span - tail >= 32 && PageRoom(h + tail) >= 32) {
        const __m256i ends = Block32(h + tail);
        const uint32_t zero = uint32_t(_mm256_movemask_epi8(Zero32(ends)));
        uint32_t places = uint32_t(_mm256_movemask_epi8(
            _mm256_and_si256(_mm256_cmpeq_epi8(Block32(h + i), first), _mm256_cmpeq_epi8(ends, last))));
        if (zero) places &= (1u << __builtin_ctz(zero)) - 1u;
        if (places) {
          if (const uint32_t at = NeedleAt(h, w, m, i, places); at != ~0u) return at;
        }
        if (zero) return kNoPlace;
        i += 32, tail += 32;
      }
      return kOutOfSpan;
    }();
    if (found != kOutOfSpan) return found;
  }
  const __m128i first = _mm_set1_epi8(char(w[0])), last = _mm_set1_epi8(char(w[m - 1]));
#endif
  for (;;) {
#if ANY360_XDK_CRT_SSE2
    if (!kAvx2 && go_wide && i >= kWideFrom) return kGoWide;
    while (span - tail >= 16 && PageRoom(h + tail) >= 16) {
      const __m128i ends = Block(h + tail);
      const uint32_t zero = ZeroBytes(ends);
      uint32_t places = Mask(_mm_and_si128(_mm_cmpeq_epi8(Block(h + i), first), _mm_cmpeq_epi8(ends, last)));
      if (zero) places &= (1u << __builtin_ctz(zero)) - 1u;
      if (places) {
        if (const uint32_t at = NeedleAt(h, w, m, i, places); at != ~0u) return at;
      }
      if (zero) return kNoPlace;
      i += 16, tail += 16;
      if (!kAvx2 && go_wide && i >= kWideFrom) return kGoWide;
    }
#endif
    if (tail >= span) return kOutOfSpan;
    if (!h[tail]) return kNoPlace;
    if (h[i] == w[0] && h[tail] == w[m - 1] && (m <= 2 || !std::memcmp(h + i + 1, w + 1, m - 2))) return i;
    ++i, ++tail;
  }
}
#if ANY360_XDK_CRT_SSE2
[[gnu::noinline, gnu::target("avx2")]] inline uint32_t StrstrScanWide(const uint8_t* h, uint32_t span,
                                                                      const uint8_t* w, uint32_t m, uint32_t i) {
  return StrstrScan<true>(h, span, w, m, i, false);
}
#endif
}  // namespace detail
[[gnu::always_inline]] inline bool CrtStrstr(const Memory& memory, uint64_t string_register, uint32_t needle, uint64_t& r3) {
  const uint32_t needle_span = PlainSpan(needle);
  if (!needle_span) return false;
  const uint8_t* wanted = memory.Host(needle);
  if (!wanted[0]) {
    r3 = string_register;
    return true;
  }
  const uint32_t string = uint32_t(string_register), span = PlainSpan(string);
  if (!span) return false;
  const uint8_t* bytes = memory.Host(string);
  if (!bytes[0]) {
    r3 = 0;
    return true;
  }
  const uint8_t* wanted_end = detail::FindZero(wanted, needle_span);
  if (!wanted_end) return false;
  const uint8_t* bytes_end = detail::FindZero(bytes, span);
  if (!bytes_end) return false;
  const uint32_t length = uint32_t(bytes_end - bytes);
  if (length > detail::kStrstrHostFrom && length < detail::kStrstrHostTo) {
    const char* found = std::strstr(reinterpret_cast<const char*>(bytes), reinterpret_cast<const char*>(wanted));
    r3 = found ? string_register + uint64_t(found - reinterpret_cast<const char*>(bytes)) : 0;
    return true;
  }
  const uint32_t m = uint32_t(wanted_end - wanted);
  uint32_t i = 0;
#if ANY360_XDK_CRT_SSE2
  uint32_t at = detail::StrstrScan<false>(bytes, span, wanted, m, i, detail::HostHasAvx2());
  if (at == detail::kGoWide) at = detail::StrstrScanWide(bytes, span, wanted, m, i);
#else
  const uint32_t at = detail::StrstrScan<false>(bytes, span, wanted, m, i, false);
#endif
  if (at == detail::kOutOfSpan) return false;
  r3 = at == detail::kNoPlace ? 0 : string_register + at;
  return true;
}

// The C runtime's helpers that take a double apart by its bits, no arithmetic: _finite, _isnan, _sptype (which
// infinity or NaN), _get_exp, _set_exp and _add_exp (the names of the C runtime's own sources). `f1` is the bits of
// the double in f1. Each first stores it in the caller's home area at r1 + 16 (stfd f1,16(r1)), which is what a
// caller could see of it; those that make a double build it in the 16 bytes below the stack pointer, which are
// theirs alone, and return its bits for f1. They decline a stack that is not plain memory.
namespace detail {
inline void StoreBig64(uint8_t* p, uint64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = uint8_t(v >> (56 - 8 * i));
}
}  // namespace detail
inline bool CrtDoublePlan(uint32_t stack_pointer, Range& write) {
  write = {stack_pointer + 16, 8};
  return stack_pointer >= 16 && IsPlainMemory(stack_pointer - 16, 40);
}
// _finite: 1 unless the exponent is all ones.
inline bool CrtFinite(const Memory& memory, uint32_t stack_pointer, uint64_t f1, uint64_t& r3) {
  Range write;
  if (!CrtDoublePlan(stack_pointer, write)) return false;
  detail::StoreBig64(memory.Host(write.at), f1);
  r3 = (f1 >> 48 & 0x7FF0) != 0x7FF0;
  return true;
}
// _isnan: 1 for an exponent of all ones with any bit below it set.
inline bool CrtIsnan(const Memory& memory, uint32_t stack_pointer, uint64_t f1, uint64_t& r3) {
  Range write;
  if (!CrtDoublePlan(stack_pointer, write)) return false;
  detail::StoreBig64(memory.Host(write.at), f1);
  const uint32_t top = uint32_t(f1 >> 48) & 0x7FF8;
  r3 = top == 0x7FF8 || (top == 0x7FF0 && (f1 & 0x0007FFFFFFFFFFFFull) != 0);
  return true;
}
// _sptype: 1 for plus infinity, 2 for minus infinity, 3 for a quiet NaN, 4 for a signalling one, 0 otherwise.
inline bool CrtSptype(const Memory& memory, uint32_t stack_pointer, uint64_t f1, uint64_t& r3) {
  Range write;
  if (!CrtDoublePlan(stack_pointer, write)) return false;
  detail::StoreBig64(memory.Host(write.at), f1);
  const uint32_t top = uint32_t(f1 >> 48) & 0x7FF8;
  if (f1 == 0x7FF0000000000000ull) r3 = 1;
  else if (f1 == 0xFFF0000000000000ull) r3 = 2;
  else if (top == 0x7FF8) r3 = 3;
  else if (top == 0x7FF0 && (f1 & 0x0007FFFFFFFFFFFFull) != 0) r3 = 4;
  else r3 = 0;
  return true;
}
// _get_exp: the exponent field less 1022 (the exponent of the value as a fraction between 0.5 and 1), sign-extended.
inline bool CrtGetExp(const Memory& memory, uint32_t stack_pointer, uint64_t f1, uint64_t& r3) {
  Range write;
  if (!CrtDoublePlan(stack_pointer, write)) return false;
  detail::StoreBig64(memory.Host(write.at), f1);
  r3 = uint64_t(int64_t(int16_t(uint16_t((f1 >> 52 & 0x7FF) - 1022))));
  return true;
}
// _set_exp: the double with its exponent field made r4 + 1022; _add_exp: with r4 added to it. The field is
// shifted into the top 16 bits and stored as 16 bits over them, the sign and the 4 top bits of the fraction kept:
// a value too large for the field's 11 bits runs into the sign, as its code lets it.
inline uint64_t WithExponentField(uint64_t f1, uint32_t field) {
  const uint16_t top = uint16_t(uint16_t(field << 4) | (uint16_t(f1 >> 48) & 0x800F));
  return (f1 & 0x0000FFFFFFFFFFFFull) | uint64_t(top) << 48;
}
inline bool CrtSetExp(const Memory& memory, uint32_t stack_pointer, uint64_t f1, uint32_t r4, uint64_t& f1_out) {
  Range write;
  if (!CrtDoublePlan(stack_pointer, write)) return false;
  detail::StoreBig64(memory.Host(write.at), f1);
  f1_out = WithExponentField(f1, r4 + 1022);
  detail::StoreBig64(memory.Host(stack_pointer - 16), f1_out);
  return true;
}
inline bool CrtAddExp(const Memory& memory, uint32_t stack_pointer, uint64_t f1, uint32_t r4, uint64_t& f1_out) {
  Range write;
  if (!CrtDoublePlan(stack_pointer, write)) return false;
  detail::StoreBig64(memory.Host(stack_pointer - 8), f1);
  detail::StoreBig64(memory.Host(write.at), f1);
  f1_out = WithExponentField(f1, uint32_t(f1 >> 52 & 0x7FF) + r4);
  detail::StoreBig64(memory.Host(stack_pointer - 16), f1_out);
  return true;
}

// floor and ceil of the C runtime, no memory: x toward 0 through a 64-bit integer (fctidz, fcfid), then 1 taken off
// (floor) or added (ceil) where that moved x the wrong way; x itself for zeros, NaNs and |x| above 1e18 (fsel). A
// ceil in (-1, 0) is +0, as the function gives it. f1's bits in, f1's bits out.
namespace detail {
inline double ThroughInteger(double x) {
  int64_t i;
  if (x != x || x < -9223372036854775808.0) {
    i = INT64_MIN;
  } else if (x >= 9223372036854775808.0) {
    i = INT64_MAX;
  } else {
    i = int64_t(x);
  }
  return double(i);
}
inline double Fsel(double a, double b, double c) { return a >= 0.0 ? b : c; }
inline uint64_t RoundThroughInteger(uint64_t f1, bool up) {
  const double x = std::bit_cast<double>(f1), t = ThroughInteger(x);
  const double magnitude = std::bit_cast<double>(f1 & ~(1ull << 63));
  const double moved = up ? Fsel(t - x, t, t + 1.0) : Fsel(x - t, t, t - 1.0);
  return std::bit_cast<uint64_t>(Fsel(-magnitude, x, Fsel(1e18 - magnitude, moved, x)));
}
}  // namespace detail
inline uint64_t CrtFloor(uint64_t f1) { return detail::RoundThroughInteger(f1, false); }
inline uint64_t CrtCeil(uint64_t f1) { return detail::RoundThroughInteger(f1, true); }

// The compiler's unsigned 64-bit to double helper (in the C runtime's range): the value's leading bit becomes the
// implicit one, the next 52 bits are kept and the rest dropped (no rounding); 0 for 0. The double's bits are left at
// r1 - 8 too. Declines a stack that is not plain memory.
inline bool CrtUint64ToDouble(const Memory& memory, uint32_t stack_pointer, uint64_t r3, uint64_t& f1) {
  if (stack_pointer < 8 || !IsPlainMemory(stack_pointer - 8, 8)) return false;
  uint64_t bits = 0;
  if (r3) {
    const uint32_t shift = uint32_t(__builtin_clzll(r3));
    bits = ((r3 << shift) >> 11 & 0xFFFFFFFFFFFFFull) | uint64_t(1086 - shift) << 52;
  }
  detail::StoreBig64(memory.Host(stack_pointer - 8), bits);
  f1 = bits;
  return true;
}

}  // namespace any360::xdk
