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

#include "any360/xdk/host_simd.h"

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

// The copies of the XDK's CRT read their source in naturally aligned pieces: memcpy in whole aligned doublewords
// (words when source and destination differ by 4 mod 8), the forward copy and memmove's backward copy in whole aligned
// words, XMemCpy in aligned 16-byte vectors. MoveAscending and MoveDescending read the source the same way, in one
// direction, each piece loaded once and stored once: bytes, halfwords, words and a doubleword up to the source's
// 16-byte alignment, aligned 16-byte vectors (single accesses on hosts with AVX), then a doubleword, a word, a halfword
// and a byte. A destination aligned as the source gets aligned stores of the same size (two doublewords for a vector
// when the two differ by 8 mod 16). The destination side follows the titles' code too: every aligned destination word
// (doubleword when the two agree mod 8) the copy covers is written by one store that covers it whole; source and
// destination 4 mod 8 apart and 1 to 3 mod 4 apart have their own copies below for it.
template <typename T>
[[gnu::always_inline]] inline T LoadPiece(const uint8_t* p) {
  return *reinterpret_cast<const volatile T*>(p);
}
template <typename T>
[[gnu::always_inline]] inline void StorePiece(uint8_t* p, T v) {
  std::memcpy(p, &v, sizeof(T));
}
template <typename T>
[[gnu::always_inline]] inline void UpPiece(uint8_t*& d, const uint8_t*& s, uint32_t& n) {
  StorePiece<T>(d, LoadPiece<T>(s));
  d += sizeof(T), s += sizeof(T), n -= uint32_t(sizeof(T));
}
template <typename T>
[[gnu::always_inline]] inline void DownPiece(uint8_t*& d, const uint8_t*& s, uint32_t& n) {
  d -= sizeof(T), s -= sizeof(T), n -= uint32_t(sizeof(T));
  StorePiece<T>(d, LoadPiece<T>(s));
}
inline uintptr_t Address(const void* p) { return reinterpret_cast<uintptr_t>(p); }

#if ANY360_XDK_CRT_SSE2
[[gnu::always_inline]] inline __m128i LoadVector(const uint8_t* p) {
  return *reinterpret_cast<const volatile __m128i*>(p);
}
// One vector stored as the destination's alignment against the source allows: whole, two doublewords, or unaligned.
template <uint32_t kApart>
[[gnu::always_inline]] inline void StoreVector(uint8_t* d, __m128i v) {
  if constexpr (kApart == 0) {
    *reinterpret_cast<volatile __m128i*>(d) = v;
  } else if constexpr (kApart == 8) {
    *reinterpret_cast<volatile uint64_t*>(d) = uint64_t(_mm_cvtsi128_si64(v));
    *reinterpret_cast<volatile uint64_t*>(d + 8) = uint64_t(_mm_cvtsi128_si64(_mm_unpackhi_epi64(v, v)));
  } else {
    _mm_storeu_si128(reinterpret_cast<__m128i*>(d), v);
  }
}
template <uint32_t kApart>
inline void VectorsUp(uint8_t*& d, const uint8_t*& s, uint32_t& n) {
  while (n >= 64) {
    const __m128i a = LoadVector(s), b = LoadVector(s + 16), c = LoadVector(s + 32), e = LoadVector(s + 48);
    StoreVector<kApart>(d, a);
    StoreVector<kApart>(d + 16, b);
    StoreVector<kApart>(d + 32, c);
    StoreVector<kApart>(d + 48, e);
    d += 64, s += 64, n -= 64;
  }
  while (n >= 16) {
    StoreVector<kApart>(d, LoadVector(s));
    d += 16, s += 16, n -= 16;
  }
}
template <uint32_t kApart>
inline void VectorsDown(uint8_t*& d, const uint8_t*& s, uint32_t& n) {
  while (n >= 64) {
    d -= 64, s -= 64, n -= 64;
    const __m128i a = LoadVector(s + 48), b = LoadVector(s + 32), c = LoadVector(s + 16), e = LoadVector(s);
    StoreVector<kApart>(d + 48, a);
    StoreVector<kApart>(d + 32, b);
    StoreVector<kApart>(d + 16, c);
    StoreVector<kApart>(d, e);
  }
  while (n >= 16) {
    d -= 16, s -= 16, n -= 16;
    StoreVector<kApart>(d, LoadVector(s));
  }
}
#endif

// Source and destination 4 mod 8 apart, as the CRT's copies write them there: bytes up to the destination's word
// alignment, a word up to its doubleword alignment, then each destination doubleword in one aligned store of the two
// source words it holds (each word one aligned load), a last word and the last bytes. Every aligned word of the
// destination is written by one store that covers it whole, and read by one load that covers it whole.
template <typename T>
[[gnu::always_inline]] inline void StoreWhole(uint8_t* p, T v) {
  *reinterpret_cast<volatile T*>(p) = v;
}
inline void MoveApart4Ascending(uint8_t* d, const uint8_t* s, uint32_t n) {
  while (n && (Address(d) & 3)) *d++ = *s++, --n;
  if (n >= 4 && (Address(d) & 4)) {
    StoreWhole<uint32_t>(d, LoadPiece<uint32_t>(s));
    d += 4, s += 4, n -= 4;
  }
  while (n >= 8) {
    const uint64_t low = LoadPiece<uint32_t>(s), high = LoadPiece<uint32_t>(s + 4);
    StoreWhole<uint64_t>(d, low | high << 32);
    d += 8, s += 8, n -= 8;
  }
  if (n >= 4) {
    StoreWhole<uint32_t>(d, LoadPiece<uint32_t>(s));
    d += 4, s += 4, n -= 4;
  }
  while (n) *d++ = *s++, --n;
}
inline void MoveApart4Descending(uint8_t* d, const uint8_t* s, uint32_t n) {
  d += n, s += n;
  while (n && (Address(d) & 3)) *--d = *--s, --n;
  if (n >= 4 && (Address(d) & 4)) {
    d -= 4, s -= 4, n -= 4;
    StoreWhole<uint32_t>(d, LoadPiece<uint32_t>(s));
  }
  while (n >= 8) {
    d -= 8, s -= 8, n -= 8;
    const uint64_t high = LoadPiece<uint32_t>(s + 4), low = LoadPiece<uint32_t>(s);
    StoreWhole<uint64_t>(d, low | high << 32);
  }
  if (n >= 4) {
    d -= 4, s -= 4, n -= 4;
    StoreWhole<uint32_t>(d, LoadPiece<uint32_t>(s));
  }
  while (n) *--d = *--s, --n;
}

// Source and destination 1, 2 or 3 mod 4 apart: the pieces are aligned on the destination (bytes, a halfword, a
// word and a doubleword up to its 16-byte alignment, aligned 16-byte vectors, then a doubleword, a word, a halfword
// and a byte), each read from the source in one unaligned load. The XDK's memcpy writes whole destination words there
// too (its first word when the destination is 4 mod 8, its 128-byte loop builds each word from four bytes and stores
// it with one stw, a last word of exactly 4 bytes), XMemCpy whole 16-byte vectors; each is covered here by one store.
// The source is read in pieces that are not aligned on it: memcpy reads it in bytes there.
template <typename T>
[[gnu::always_inline]] inline void UpOnDest(uint8_t*& d, const uint8_t*& s, uint32_t& n) {
  T v;
  std::memcpy(&v, s, sizeof(T));
  StoreWhole<T>(d, v);
  d += sizeof(T), s += sizeof(T), n -= uint32_t(sizeof(T));
}
inline void MoveOnDestAscending(uint8_t* d, const uint8_t* s, uint32_t n) {
  if ((Address(d) & 1) && n >= 1) UpOnDest<uint8_t>(d, s, n);
  if ((Address(d) & 2) && n >= 2) UpOnDest<uint16_t>(d, s, n);
  if ((Address(d) & 4) && n >= 4) UpOnDest<uint32_t>(d, s, n);
  if ((Address(d) & 8) && n >= 8) UpOnDest<uint64_t>(d, s, n);
#if ANY360_XDK_CRT_SSE2
  while (n >= 64) {
    const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s)),
                  b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + 16)),
                  c = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + 32)),
                  e = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + 48));
    StoreVector<0>(d, a);
    StoreVector<0>(d + 16, b);
    StoreVector<0>(d + 32, c);
    StoreVector<0>(d + 48, e);
    d += 64, s += 64, n -= 64;
  }
  while (n >= 16) {
    StoreVector<0>(d, _mm_loadu_si128(reinterpret_cast<const __m128i*>(s)));
    d += 16, s += 16, n -= 16;
  }
#else
  while (n >= 8) UpOnDest<uint64_t>(d, s, n);
#endif
  if (n & 8) UpOnDest<uint64_t>(d, s, n);
  if (n & 4) UpOnDest<uint32_t>(d, s, n);
  if (n & 2) UpOnDest<uint16_t>(d, s, n);
  if (n & 1) UpOnDest<uint8_t>(d, s, n);
}

template <typename T>
[[gnu::always_inline]] inline void DownOnDest(uint8_t*& d, const uint8_t*& s, uint32_t& n) {
  d -= sizeof(T), s -= sizeof(T), n -= uint32_t(sizeof(T));
  T v;
  std::memcpy(&v, s, sizeof(T));
  StoreWhole<T>(d, v);
}
// memmove's backward copy writes whole destination words at every alignment too: bytes down to the destination's
// word alignment, then words (lwz/stw from a source aligned for them, else each built from four bytes and stored with
// one stw), then the last bytes.
inline void MoveOnDestDescending(uint8_t* d, const uint8_t* s, uint32_t n) {
  d += n, s += n;
  if ((Address(d) & 1) && n >= 1) DownOnDest<uint8_t>(d, s, n);
  if ((Address(d) & 2) && n >= 2) DownOnDest<uint16_t>(d, s, n);
  if ((Address(d) & 4) && n >= 4) DownOnDest<uint32_t>(d, s, n);
  if ((Address(d) & 8) && n >= 8) DownOnDest<uint64_t>(d, s, n);
#if ANY360_XDK_CRT_SSE2
  while (n >= 64) {
    d -= 64, s -= 64, n -= 64;
    const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + 48)),
                  b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + 32)),
                  c = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + 16)),
                  e = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s));
    StoreVector<0>(d + 48, a);
    StoreVector<0>(d + 32, b);
    StoreVector<0>(d + 16, c);
    StoreVector<0>(d, e);
  }
  while (n >= 16) {
    d -= 16, s -= 16, n -= 16;
    StoreVector<0>(d, _mm_loadu_si128(reinterpret_cast<const __m128i*>(s)));
  }
#else
  while (n >= 8) DownOnDest<uint64_t>(d, s, n);
#endif
  if (n & 8) DownOnDest<uint64_t>(d, s, n);
  if (n & 4) DownOnDest<uint32_t>(d, s, n);
  if (n & 2) DownOnDest<uint16_t>(d, s, n);
  if (n & 1) DownOnDest<uint8_t>(d, s, n);
}

// Forward: what memcpy gives for ranges apart and for a destination below its source.
inline void MoveAscending(uint8_t* d, const uint8_t* s, uint32_t n) {
  if (((Address(d) - Address(s)) & 7) == 4) return MoveApart4Ascending(d, s, n);
  if ((Address(d) - Address(s)) & 3) return MoveOnDestAscending(d, s, n);
  if ((Address(s) & 1) && n >= 1) UpPiece<uint8_t>(d, s, n);
  if ((Address(s) & 2) && n >= 2) UpPiece<uint16_t>(d, s, n);
  if ((Address(s) & 4) && n >= 4) UpPiece<uint32_t>(d, s, n);
  if ((Address(s) & 8) && n >= 8) UpPiece<uint64_t>(d, s, n);
#if ANY360_XDK_CRT_SSE2
  if (n >= 16) {
    const uint32_t apart = uint32_t(Address(d) - Address(s)) & 15;
    if (apart == 0) VectorsUp<0>(d, s, n);
    else if (apart == 8) VectorsUp<8>(d, s, n);
    else VectorsUp<1>(d, s, n);
  }
#else
  while (n >= 16) {
    UpPiece<uint64_t>(d, s, n);
    UpPiece<uint64_t>(d, s, n);
  }
#endif
  if (n & 8) UpPiece<uint64_t>(d, s, n);
  if (n & 4) UpPiece<uint32_t>(d, s, n);
  if (n & 2) UpPiece<uint16_t>(d, s, n);
  if (n & 1) UpPiece<uint8_t>(d, s, n);
}

// Backward, from the last byte: what memmove gives for a destination above its source.
inline void MoveDescending(uint8_t* d, const uint8_t* s, uint32_t n) {
  if (((Address(d) - Address(s)) & 7) == 4) return MoveApart4Descending(d, s, n);
  if ((Address(d) - Address(s)) & 3) return MoveOnDestDescending(d, s, n);
  d += n, s += n;
  if ((Address(s) & 1) && n >= 1) DownPiece<uint8_t>(d, s, n);
  if ((Address(s) & 2) && n >= 2) DownPiece<uint16_t>(d, s, n);
  if ((Address(s) & 4) && n >= 4) DownPiece<uint32_t>(d, s, n);
  if ((Address(s) & 8) && n >= 8) DownPiece<uint64_t>(d, s, n);
#if ANY360_XDK_CRT_SSE2
  if (n >= 16) {
    const uint32_t apart = uint32_t(Address(d) - Address(s)) & 15;
    if (apart == 0) VectorsDown<0>(d, s, n);
    else if (apart == 8) VectorsDown<8>(d, s, n);
    else VectorsDown<1>(d, s, n);
  }
#else
  while (n >= 16) {
    DownPiece<uint64_t>(d, s, n);
    DownPiece<uint64_t>(d, s, n);
  }
#endif
  if (n & 8) DownPiece<uint64_t>(d, s, n);
  if (n & 4) DownPiece<uint32_t>(d, s, n);
  if (n & 2) DownPiece<uint16_t>(d, s, n);
  if (n & 1) DownPiece<uint8_t>(d, s, n);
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

// What a register save that keeps r`first`-r31 (22 to 31) leaves below r1 (the CRT's __savegprlr_<first>): `gpr`
// (r22-r31) from r`first` on as big-endian doublewords from r1 - 8 * (33 - first), `lr` as a word at r1 - 8, each
// `first` from 22 to 31 with its own unrolled stores. The caller has checked that [r1 - 8 * (33 - first), r1) is plain memory.
template <uint32_t kFirst>
inline void StoreGprSaveFrom(uint8_t* frame, const uint64_t (&gpr)[10], uint32_t lr) {
#pragma clang loop unroll(full)
  for (uint32_t n = kFirst; n < 32; ++n) Store64(frame + 8 * (n - kFirst), ByteSwap64(gpr[n - 22]));
  const uint32_t word = __builtin_bswap32(lr);
  std::memcpy(frame + 8 * (32 - kFirst), &word, 4);
}
inline void StoreGprSave(const Memory& memory, uint32_t r1, const uint64_t (&gpr)[10], uint32_t first, uint32_t lr) {
  uint8_t* frame = memory.Host(r1 - 8 * (33 - first));
  switch (first) {
    case 22: return StoreGprSaveFrom<22>(frame, gpr, lr);
    case 23: return StoreGprSaveFrom<23>(frame, gpr, lr);
    case 24: return StoreGprSaveFrom<24>(frame, gpr, lr);
    case 25: return StoreGprSaveFrom<25>(frame, gpr, lr);
    case 26: return StoreGprSaveFrom<26>(frame, gpr, lr);
    case 27: return StoreGprSaveFrom<27>(frame, gpr, lr);
    case 28: return StoreGprSaveFrom<28>(frame, gpr, lr);
    case 29: return StoreGprSaveFrom<29>(frame, gpr, lr);
    case 30: return StoreGprSaveFrom<30>(frame, gpr, lr);
    case 31: return StoreGprSaveFrom<31>(frame, gpr, lr);
    default: break;
  }
  for (uint32_t n = first; n < 32; ++n) Store64(frame + 8 * (n - first), ByteSwap64(gpr[n - 22]));
  const uint32_t word = __builtin_bswap32(lr);
  std::memcpy(frame + 8 * (32 - first), &word, 4);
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
  detail::MoveAscending(memory.Host(dest), memory.Host(source), size);
  return true;
}

// The CRT's plain forward copy (bytes to alignment, then words). Declines as CrtMemcpy.
inline bool CrtCopyForward(const Memory& memory, uint32_t dest, uint32_t source, uint32_t size) {
  if (!CrtMemcpyAccepts(dest, source, size)) return false;
  detail::MoveAscending(memory.Host(dest), memory.Host(source), size);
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
  detail::MoveDescending(memory.Host(dest), memory.Host(source), size);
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
// The first zero byte of the `size` bytes at p, or null: the head a byte at a time, the rest by the host's memchr.
inline const uint8_t* FindZero(const uint8_t* p, size_t size) {
  const size_t head = size < 16 ? size : 16;
  for (size_t i = 0; i < head; ++i) {
    if (!p[i]) return p + i;
  }
  return head < size ? static_cast<const uint8_t*>(std::memchr(p + head, 0, size - head)) : nullptr;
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

// The scans on the guest's aligned blocks. From byte offset `at` of p (its guest address 16-byte aligned) up to
// `span` (from p, ending on a 64-byte guest boundary: the plain spans' ends are): each block holds a byte of the
// string and lies in one cache line, so no block reads a line, a page or a span past the line of the byte that
// stops. The offset of the first byte `stops` flags, or span when none does.
inline const bool kScanAvx2 = HostHasAvx2();
template <class Stops>
[[gnu::always_inline]] inline uint32_t ScanAligned16(const uint8_t* p, uint32_t at, uint32_t span, const Stops& stops) {
  for (; at < span; at += 16) {
    if (const uint32_t stop = stops.Mask16(Block(p + at))) return at + uint32_t(__builtin_ctz(stop));
  }
  return span;
}
// The same with AVX2: one 16-byte block and one 32-byte block up to a line's start, then whole 64-byte lines, two
// loads and one test a line.
template <class Stops>
[[gnu::always_inline, gnu::target("avx2")]] inline uint32_t ScanAligned64(const uint8_t* p, uint32_t guest, uint32_t at,
                                                                         uint32_t span, const Stops& stops) {
  if (at < span && ((guest + at) & 16u)) {
    if (const uint32_t stop = stops.Mask16(Block(p + at))) return at + uint32_t(__builtin_ctz(stop));
    at += 16;
  }
  if (at < span && ((guest + at) & 32u)) {
    const uint32_t stop = uint32_t(_mm256_movemask_epi8(stops.Hits32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + at)))));
    if (stop) return at + uint32_t(__builtin_ctz(stop));
    at += 32;
  }
  for (; at < span; at += 64) {
    const __m256i low = stops.Hits32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + at)));
    const __m256i high = stops.Hits32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + at + 32)));
    const __m256i any = _mm256_or_si256(low, high);
    if (!_mm256_testz_si256(any, any)) {
      const uint32_t stop = uint32_t(_mm256_movemask_epi8(low));
      return stop ? at + uint32_t(__builtin_ctz(stop)) : at + 32 + uint32_t(__builtin_ctz(uint32_t(_mm256_movemask_epi8(high))));
    }
  }
  return span;
}
// What stops each scan: a zero byte (strlen); a zero byte or `match` (strchr: its character, 0 when no byte can
// equal it); a zero 16-bit element or `element` (wcschr, the element as the host loads it).
struct ZeroByteStops {
  uint32_t Mask16(__m128i v) const { return ZeroBytes(v); }
  [[gnu::always_inline, gnu::target("avx2")]] __m256i Hits32(__m256i v) const {
    return _mm256_cmpeq_epi8(v, _mm256_setzero_si256());
  }
};
struct ByteStops {
  uint8_t match;
  uint32_t Mask16(__m128i v) const { return ZeroBytes(v) | Mask(_mm_cmpeq_epi8(v, _mm_set1_epi8(char(match)))); }
  [[gnu::always_inline, gnu::target("avx2")]] __m256i Hits32(__m256i v) const {
    return _mm256_or_si256(_mm256_cmpeq_epi8(v, _mm256_setzero_si256()), _mm256_cmpeq_epi8(v, _mm256_set1_epi8(char(match))));
  }
};
struct ElementStops {
  uint16_t element;
  uint32_t Mask16(__m128i v) const { return ZeroElements(v) | Mask(_mm_cmpeq_epi16(v, _mm_set1_epi16(short(element)))); }
  [[gnu::always_inline, gnu::target("avx2")]] __m256i Hits32(__m256i v) const {
    return _mm256_or_si256(_mm256_cmpeq_epi16(v, _mm256_setzero_si256()),
                           _mm256_cmpeq_epi16(v, _mm256_set1_epi16(short(element))));
  }
};
// Each scan's rest, built once for AVX2 and once for SSE2.
[[gnu::noinline, gnu::target("avx2")]] inline uint32_t ScanZeroBytesAvx2(const uint8_t* p, uint32_t guest, uint32_t at,
                                                                        uint32_t span) {
  return ScanAligned64(p, guest, at, span, ZeroByteStops{});
}
[[gnu::noinline]] inline uint32_t ScanZeroBytesSse(const uint8_t* p, uint32_t at, uint32_t span) {
  return ScanAligned16(p, at, span, ZeroByteStops{});
}
[[gnu::noinline, gnu::target("avx2")]] inline uint32_t ScanBytesAvx2(const uint8_t* p, uint32_t guest, uint32_t at,
                                                                    uint32_t span, ByteStops stops) {
  return ScanAligned64(p, guest, at, span, stops);
}
[[gnu::noinline]] inline uint32_t ScanBytesSse(const uint8_t* p, uint32_t at, uint32_t span, ByteStops stops) {
  return ScanAligned16(p, at, span, stops);
}
[[gnu::noinline, gnu::target("avx2")]] inline uint32_t ScanElementsAvx2(const uint8_t* p, uint32_t guest, uint32_t at,
                                                                       uint32_t span, ElementStops stops) {
  return ScanAligned64(p, guest, at, span, stops);
}
[[gnu::noinline]] inline uint32_t ScanElementsSse(const uint8_t* p, uint32_t at, uint32_t span, ElementStops stops) {
  return ScanAligned16(p, at, span, stops);
}
// From offset `at` (16-byte aligned in the guest) on: the 16-byte blocks up to the end of the 64-byte line after the
// one holding `at` inline, then `rest(offset)`, the noinline AVX2 or SSE2 body, for the remainder.
template <class Stops, class Rest>
[[gnu::always_inline]] inline uint32_t ScanFrom(const uint8_t* p, uint32_t guest, uint32_t at, uint32_t span,
                                               const Stops& stops, Rest&& rest) {
  const uint32_t inline_end = at + ((0u - (guest + at)) & 63u) + 64u, head = inline_end < span ? inline_end : span;
  const uint32_t i = ScanAligned16(p, at, head, stops);
  return i < head || head == span ? i : rest(head);
}
// A string at an odd guest address read in the guest's aligned blocks one byte on (each block's lanes are its
// elements, and each reads the first byte of the block after it): from offset `at` (its block aligned), the offset
// of the start of the last 64-byte line of that block's page, up to which no such block reads into the next page
// (`at` itself when the block is in that line).
inline uint32_t OddPageCut(uint32_t string, uint32_t at) {
  const uint32_t block = string - 1 + at, last_line = (block | 4095u) - 63u;
  return last_line > block ? last_line - (string - 1) : at;
}
// From offset `at` of an odd string: one 16-byte block from `at` up to the next such aligned block (inside the page
// and the span), then those blocks with AVX2 up to the page's last line. The offset of the first element `stops`
// flags, or where they end.
[[gnu::noinline]] inline uint32_t OddLines(const uint8_t* p, uint32_t string, uint32_t at, uint32_t span,
                                           ElementStops stops) {
  if (const uint32_t skew = (string - 1 + at) & 15u) {
    if (PageRoom(p + at) < 16 || at + 16 > span) return at;
    if (const uint32_t stop = stops.Mask16(Block(p + at))) return at + uint32_t(__builtin_ctz(stop));
    at += 16 - skew;
  }
  const uint32_t cut = OddPageCut(string, at);
  return at < cut ? ScanElementsAvx2(p, string - 1, at, cut, stops) : at;
}
#endif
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
#if !ANY360_XDK_CRT_SSE2
namespace detail {
[[gnu::noinline]] inline bool StrchrBlocks(const Memory& memory, uint64_t string_register, uint32_t character,
                                           uint64_t& r3) {
  const uint32_t string = uint32_t(string_register), span = PlainSpan(string);
  uint32_t i = span < kScalarHead ? span : kScalarHead;
  const uint8_t* bytes = memory.Host(string);
  while (i < span) {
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
}  // namespace detail
#endif
[[gnu::always_inline]] inline bool CrtStrchr(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3) {
  const uint32_t string = uint32_t(string_register), span = PlainSpan(string);
  if (!span) return false;
  const uint8_t* bytes = memory.Host(string);
  if (const uint8_t head = bytes[0]; !head || head == character) {
    r3 = head == character ? (string_register & 0xFFFFFFFF00000000ull) | string : 0;
    return true;
  }
#if ANY360_XDK_CRT_SSE2
  // The guest's aligned 16-byte block holding the first byte (its bytes before the string dropped), then the aligned
  // blocks of ScanAligned16 / ScanAligned64: a block reads only the cache line, the page and the plain span of a byte
  // of the string, and no line past the one that stops.
  const detail::ByteStops stops{uint8_t(character - 1u < 255u ? character : 0u)};
  const uint32_t skew = string & 15u;
  const uint32_t first = stops.Mask16(detail::Block(bytes - skew)) >> skew;
  uint32_t i = uint32_t(__builtin_ctz(first | 0x10000u));
  if (!first) {
    i = detail::ScanFrom(bytes, string, 16 - skew, span, stops, [&](uint32_t from) {
      return detail::kScanAvx2 ? detail::ScanBytesAvx2(bytes, string, from, span, stops)
                               : detail::ScanBytesSse(bytes, from, span, stops);
    });
    if (i >= span) return false;
  }
  const uint8_t byte = bytes[i];
  r3 = (character ? byte == character : byte == 0) ? (string_register & 0xFFFFFFFF00000000ull) | (string + i) : 0;
  return true;
#else
  const uint32_t head = span < detail::kScalarHead ? span : detail::kScalarHead;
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
#endif
}

// strncmp: the difference of the first two bytes that differ within `count` bytes (a signed 32-bit count: none
// when it is not positive), 0 when there is none or the strings end together first.
namespace detail {
[[gnu::noinline]] inline bool StrncmpBlocks(const Memory& memory, uint64_t left_right, uint32_t count, uint64_t& r3) {
  const uint32_t left = uint32_t(left_right >> 32), right = uint32_t(left_right);
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* a = memory.Host(left);
  const uint8_t* b = memory.Host(right);
  uint32_t i = span < kScalarHead ? span : kScalarHead;
  while (i < span) {
#if ANY360_XDK_CRT_SSE2
    i = SkipBlocks(a, b, i, span < count - 1 ? span : count - 1, [&](uint32_t at) {
      const __m128i x = Block(a + at), y = Block(b + at);
      return (~Mask(_mm_cmpeq_epi8(x, y)) | ZeroBytes(x)) & 0xFFFFu;
    });
    if (i >= span) break;
#endif
    r3 = uint64_t(int64_t(a[i]) - int64_t(b[i]));
    if (i + 1 == count || !a[i] || a[i] != b[i]) return true;
    ++i;
  }
  return false;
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

// strncpy: the source's bytes up to its terminator, `count` at most, then zeros up to `count` bytes. Ranges that
// overlap go a byte at a time from the first, as its code does. Declines ranges of `count` bytes that are not plain
// memory.
inline bool CrtStrncpyAccepts(uint32_t dest, uint32_t source, uint32_t count) {
  return IsPlainMemory(dest, count) && IsPlainMemory(source, count);
}
inline bool CrtStrncpy(const Memory& memory, uint32_t dest, uint32_t source, uint32_t count) {
  if (!CrtStrncpyAccepts(dest, source, count)) return false;
  uint8_t* to = memory.Host(dest);
  const uint8_t* from = memory.Host(source);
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
[[gnu::noinline]] inline bool StrrchrBlocks(const Memory& memory, uint64_t string_register, uint32_t character,
                                            uint64_t& r3) {
  const uint64_t high = string_register & 0xFFFFFFFF00000000ull;
  const uint32_t string = uint32_t(string_register), span = PlainSpan(string);
  const uint8_t* bytes = memory.Host(string);
  uint32_t i = span < kScalarHead ? span : kScalarHead;
#if ANY360_XDK_CRT_SSE2
  const __m128i wanted = _mm_set1_epi8(char(character));
  const uint32_t can_match = character - 1u < 255u ? 0xFFFFu : 0u;
#endif
  while (i < span) {
#if ANY360_XDK_CRT_SSE2
    i = SkipBlocks(bytes, bytes, i, span, [&](uint32_t at) {
      const __m128i v = Block(bytes + at);
      const uint32_t zero = ZeroBytes(v);
      const uint32_t found =
          Mask(_mm_cmpeq_epi8(v, wanted)) & can_match & (zero ? (zero & (0u - zero)) - 1u : 0xFFFFu);
      if (found) r3 = high | (string + at + 31u - uint32_t(__builtin_clz(found)));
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
#if ANY360_XDK_CRT_SSE2
// The bits of the bytes of the block whose element ends the work: elements that differ once lowered, zeros. The raw
// comparison comes first: a block whose elements are all equal and none zero ends nothing, and one whose first stop
// is a zero both strings share ends there.
inline uint32_t WcsicmpStops(__m128i x, __m128i y) {
  const uint32_t differ = ~Mask(_mm_cmpeq_epi16(x, y)) & 0xFFFFu, zeros = ZeroElements(x);
  const uint32_t raw = differ | zeros;
  if (!raw) return 0;
  const uint32_t first = raw & (0u - raw);
  if (!(first & differ)) return first;
  return (~Mask(_mm_cmpeq_epi16(LowerElements(x), LowerElements(y))) | zeros) & 0xFFFFu;
}
// From offset i on, while i + 64 <= limit: the 64-byte blocks at a + i and b + i whose elements are all equal and
// none zero (an element is equal and nonzero when the smaller of it and its equality mask is not 0), 128 bytes a turn
// while they fit. The offset of the first 64-byte block that is not, or the first that does not fit.
[[gnu::always_inline, gnu::target("avx2")]] inline __m256i EqualNonzero(const uint8_t* a, const uint8_t* b) {
  const __m256i x = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(a));
  return _mm256_min_epu16(x, _mm256_cmpeq_epi16(x, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b))));
}
[[gnu::target("avx2")]] inline uint32_t SkipEqualElements64(const uint8_t* a, const uint8_t* b, uint32_t i,
                                                            uint32_t limit) {
  const __m256i zero = _mm256_setzero_si256();
  for (; i + 128 <= limit; i += 128) {
    const __m256i low = _mm256_min_epu16(EqualNonzero(a + i, b + i), EqualNonzero(a + i + 32, b + i + 32));
    const __m256i high = _mm256_min_epu16(EqualNonzero(a + i + 64, b + i + 64), EqualNonzero(a + i + 96, b + i + 96));
    if (!_mm256_testz_si256(_mm256_cmpeq_epi16(_mm256_min_epu16(low, high), zero), _mm256_set1_epi8(-1))) {
      if (_mm256_testz_si256(_mm256_cmpeq_epi16(low, zero), _mm256_set1_epi8(-1))) i += 64;
      return i;
    }
  }
  if (i + 64 <= limit) {
    const __m256i both = _mm256_min_epu16(EqualNonzero(a + i, b + i), EqualNonzero(a + i + 32, b + i + 32));
    if (_mm256_testz_si256(_mm256_cmpeq_epi16(both, zero), _mm256_set1_epi8(-1))) i += 64;
  }
  return i;
}
// From offset i (i < limit, i even) to limit: 16-byte blocks, then one 16-byte block that ends with the last whole
// element before limit, its elements before i left out. The offset of the element a block flags, or the first offset
// no block covered, in `i`; whether a block flagged one.
[[gnu::always_inline]] inline bool WcsicmpRun(const uint8_t* a, const uint8_t* b, uint32_t& i, uint32_t limit) {
  for (; i + 16 <= limit; i += 16) {
    if (const uint32_t stop = WcsicmpStops(Block(a + i), Block(b + i))) {
      i += uint32_t(__builtin_ctz(stop));
      return true;
    }
  }
  const uint32_t end = i + ((limit - i) & ~1u);
  if (end > i && end >= 16) {
    const uint32_t from = end - 16, skip = i - from;
    const uint32_t stop = WcsicmpStops(Block(a + from), Block(b + from)) >> skip << skip;
    i = stop ? from + uint32_t(__builtin_ctz(stop)) : end;
    return stop != 0;
  }
  return false;
}
// Whether the host runs the AVX2 bodies below (read once).
inline const bool kWcsicmpAvx2 = HostHasAvx2();
#endif
// From offset i on: the bytes both strings have in their current pages (and in their plain spans) go by blocks (64
// bytes on an AVX2 host, then WcsicmpRun's), the element a block flags gives the result; an element no block covers
// goes on its own. One body, built whole for AVX2 or for SSE2.
template <bool kWide>
[[gnu::always_inline]] inline bool WcsicmpLoop(const Memory& memory, uint64_t left_right, uint32_t i, uint64_t& r3) {
  const uint32_t left = uint32_t(left_right >> 32), right = uint32_t(left_right);
#if ANY360_XDK_CRT_SSE2
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* a = memory.Host(left);
  const uint8_t* b = memory.Host(right);
#endif
  for (;;) {
#if ANY360_XDK_CRT_SSE2
    if (i < span) {
      const uint32_t room_a = PageRoom(a + i), room_b = PageRoom(b + i);
      const uint32_t room = room_a < room_b ? room_a : room_b;
      const uint32_t limit = room < span - i ? i + room : span;
      if constexpr (kWide) {
        if (limit - i >= 64) i = SkipEqualElements64(a, b, i, limit);
      }
      WcsicmpRun(a, b, i, limit);
    }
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
#if ANY360_XDK_CRT_SSE2
[[gnu::noinline, gnu::target("avx2")]] inline bool WcsicmpBlocksAvx2(const Memory& memory, uint64_t left_right,
                                                                     uint32_t i, uint64_t& r3) {
  return WcsicmpLoop<true>(memory, left_right, i, r3);
}
#endif
[[gnu::noinline]] inline bool WcsicmpBlocksSse(const Memory& memory, uint64_t left_right, uint32_t i, uint64_t& r3) {
  return WcsicmpLoop<false>(memory, left_right, i, r3);
}
inline bool WcsicmpBlocks(const Memory& memory, uint64_t left_right, uint32_t i, uint64_t& r3) {
#if ANY360_XDK_CRT_SSE2
  if (kWcsicmpAvx2) return WcsicmpBlocksAvx2(memory, left_right, i, r3);
#endif
  return WcsicmpBlocksSse(memory, left_right, i, r3);
}
#if ANY360_XDK_CRT_SSE2
// After the entry's first block (p and q at the strings, limit the bytes both have in their pages and plain spans,
// at least 16): the next three 16-byte blocks, the 64-byte blocks of SkipEqualElements64 (kWide), WcsicmpRun's to
// limit; WcsicmpBlocks from the first byte no block covered.
template <bool kWide>
[[gnu::always_inline]] inline bool WcsicmpAfterFirst(const Memory& memory, uint64_t left_right, const uint8_t* p,
                                                     const uint8_t* q, uint32_t limit, uint64_t& r3) {
  const auto result = [&](uint32_t i) {
    const uint32_t x = LowerElement(uint32_t(p[i]) << 8 | p[i + 1]);
    const uint32_t y = LowerElement(uint32_t(q[i]) << 8 | q[i + 1]);
    r3 = uint64_t(int64_t(x) - int64_t(y));
    return true;
  };
  const auto stops_at = [&](uint32_t at) {
    const uint32_t stop = WcsicmpStops(Block(p + at), Block(q + at));
    return stop ? result(at + uint32_t(__builtin_ctz(stop))) : false;
  };
  uint32_t at = 16;
  if (limit >= 64) {
    if (stops_at(16) || stops_at(32) || stops_at(48)) return true;
    at = 64;
    if constexpr (kWide) {
      if (at + 64 <= limit) at = SkipEqualElements64(p, q, at, limit);
    }
  }
  if (WcsicmpRun(p, q, at, limit)) return result(at);
  return WcsicmpBlocks(memory, left_right, at, r3);
}
[[gnu::noinline, gnu::target("avx2")]] inline bool WcsicmpAfterFirstAvx2(const Memory& memory, uint64_t left_right,
                                                                         const uint8_t* p, const uint8_t* q,
                                                                         uint32_t limit, uint64_t& r3) {
  return WcsicmpAfterFirst<true>(memory, left_right, p, q, limit, r3);
}
[[gnu::noinline]] inline bool WcsicmpAfterFirstSse(const Memory& memory, uint64_t left_right, const uint8_t* p,
                                                   const uint8_t* q, uint32_t limit, uint64_t& r3) {
  return WcsicmpAfterFirst<false>(memory, left_right, p, q, limit, r3);
}
#endif
}  // namespace detail
// The first element alone, the first 16-byte block inline, the rest by WcsicmpAfterFirst (strings in plain memory
// with their first 16 bytes in their pages) or WcsicmpBlocks.
inline bool CrtWcsicmp(const Memory& memory, uint32_t left, uint32_t right, uint64_t& r3) {
  if (!left || !right) return false;
  const uint64_t left_right = uint64_t(left) << 32 | right;
#if ANY360_XDK_CRT_SSE2
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  if (span < 16) return detail::WcsicmpBlocks(memory, left_right, 0, r3);
  const uint8_t* p = memory.Host(left);
  const uint8_t* q = memory.Host(right);
  const uint32_t x0 = detail::LowerElement(uint32_t(p[0]) << 8 | p[1]);
  const uint32_t y0 = detail::LowerElement(uint32_t(q[0]) << 8 | q[1]);
  if (x0 != y0 || !x0) {
    r3 = uint64_t(int64_t(x0) - int64_t(y0));
    return true;
  }
  const uint32_t room_p = detail::PageRoom(p), room_q = detail::PageRoom(q);
  const uint32_t room = room_p < room_q ? room_p : room_q;
  if (room < 16) return detail::WcsicmpBlocks(memory, left_right, 2, r3);
  if (const uint32_t stop = detail::WcsicmpStops(detail::Block(p), detail::Block(q))) {
    const uint32_t i = uint32_t(__builtin_ctz(stop));
    const uint32_t x = detail::LowerElement(uint32_t(p[i]) << 8 | p[i + 1]);
    const uint32_t y = detail::LowerElement(uint32_t(q[i]) << 8 | q[i + 1]);
    r3 = uint64_t(int64_t(x) - int64_t(y));
    return true;
  }
  const uint32_t limit = room < span ? room : span;
  if (detail::kWcsicmpAvx2) return detail::WcsicmpAfterFirstAvx2(memory, left_right, p, q, limit, r3);
  return detail::WcsicmpAfterFirstSse(memory, left_right, p, q, limit, r3);
#else
  return detail::WcsicmpBlocks(memory, left_right, 0, r3);
#endif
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
#if ANY360_XDK_CRT_SSE2
  // As strchr reads: the aligned block holding the first byte, then ScanAligned16 / ScanAligned64.
  const uint32_t skew = string & 15u;
  const uint32_t first = detail::ZeroBytes(detail::Block(bytes - skew)) >> skew;
  uint32_t i = uint32_t(__builtin_ctz(first | 0x10000u));
  if (!first) {
    i = detail::ScanFrom(bytes, string, 16 - skew, span, detail::ZeroByteStops{}, [&](uint32_t from) {
      return detail::kScanAvx2 ? detail::ScanZeroBytesAvx2(bytes, string, from, span)
                               : detail::ScanZeroBytesSse(bytes, from, span);
    });
    if (i >= span) return false;
  }
  r3 = i;
  return true;
#else
  const void* end = std::memchr(bytes, 0, span);
  if (!end) return false;
  r3 = uint32_t(static_cast<const uint8_t*>(end) - bytes);
  return true;
#endif
}
namespace detail {
[[gnu::noinline]] inline bool StrcmpBlocks(const Memory& memory, uint64_t left_right, uint64_t& r3) {
  const uint32_t left = uint32_t(left_right >> 32), right = uint32_t(left_right);
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* a = memory.Host(left);
  const uint8_t* b = memory.Host(right);
  uint32_t i = span < kScalarHead ? span : kScalarHead;
  while (i < span) {
#if ANY360_XDK_CRT_SSE2
    i = SkipBlocks(a, b, i, span, [&](uint32_t at) {
      const __m128i x = Block(a + at), y = Block(b + at);
      return (~Mask(_mm_cmpeq_epi8(x, y)) | ZeroBytes(x)) & 0xFFFFu;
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
[[gnu::noinline]] inline bool StricmpBlocks(const Memory& memory, uint64_t left_right, uint64_t& r3) {
  const uint32_t left = uint32_t(left_right >> 32), right = uint32_t(left_right);
  const uint32_t left_span = PlainSpan(left), right_span = PlainSpan(right);
  const uint32_t span = left_span < right_span ? left_span : right_span;
  const uint8_t* first = memory.Host(left);
  const uint8_t* second = memory.Host(right);
  uint32_t i = span < kScalarHead ? span : kScalarHead;
  while (i < span) {
#if ANY360_XDK_CRT_SSE2
    i = SkipBlocks(first, second, i, span, [&](uint32_t at) {
      const __m128i x = Block(first + at), y = Block(second + at);
      const __m128i same = _mm_cmpeq_epi8(LowerAscii(x), LowerAscii(y));
      return (~Mask(same) | ZeroBytes(y)) & 0xFFFFu;
    });
    if (i >= span) break;
#endif
    if (StricmpStep(first, second, i++, r3)) return true;
  }
  return false;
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
// when `needle` is empty), or 0. Both strings must end in plain memory; the search is the host's.
inline bool CrtStrstr(const Memory& memory, uint64_t string_register, uint32_t needle, uint64_t& r3) {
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
  if (!std::memchr(wanted, 0, needle_span) || !std::memchr(bytes, 0, span)) return false;
  const char* found = std::strstr(reinterpret_cast<const char*>(bytes), reinterpret_cast<const char*>(wanted));
  r3 = found ? string_register + uint64_t(found - reinterpret_cast<const char*>(bytes)) : 0;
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
// The same values by the host's rounding (SSE4.1's roundsd, which the titles' recompiled code is built with): x
// itself for a NaN (roundsd would quiet a signalling one), and for ceil +0 where it gives -0 from a nonzero x.
__attribute__((target("sse4.1"))) inline uint64_t RoundBySse41(uint64_t f1, bool up) {
  const double value = std::bit_cast<double>(f1);
  if (value != value) [[unlikely]] return f1;
  const __m128d x = _mm_set_sd(value);
  if (!up) return uint64_t(_mm_cvtsi128_si64(_mm_castpd_si128(_mm_round_sd(x, x, _MM_FROUND_FLOOR | _MM_FROUND_NO_EXC))));
  const __m128d t = _mm_round_sd(x, x, _MM_FROUND_CEIL | _MM_FROUND_NO_EXC);
  const __m128d zero = _mm_setzero_pd();
  const __m128d positive_zero = _mm_and_pd(_mm_cmpneq_sd(x, zero), _mm_cmpeq_sd(t, zero));
  return uint64_t(_mm_cvtsi128_si64(_mm_castpd_si128(_mm_andnot_pd(positive_zero, t))));
}
}  // namespace detail
inline uint64_t CrtFloor(uint64_t f1) { return detail::RoundBySse41(f1, false); }
inline uint64_t CrtCeil(uint64_t f1) { return detail::RoundBySse41(f1, true); }

// The compiler's unsigned 64-bit to double helper (in the C runtime's range): the value's leading bit becomes the
// implicit one, the next 52 bits are kept and the rest dropped (no rounding); 0 for 0. The double's bits are left at
// r1 - 8 too. Declines a stack that is not plain memory.
// The same, with r5 as the function leaves it: 1086 less the leading zeros, 64 for 0.
inline bool CrtUint64ToDouble(const Memory& memory, uint32_t stack_pointer, uint64_t r3, uint64_t& f1, uint64_t& r5) {
  if (stack_pointer - 8u > 0x7F000000u - 8u && (stack_pointer < 8 || !IsPlainMemory(stack_pointer - 8, 8))) return false;
  uint64_t bits = 0;
  r5 = 64;
  if (r3) {
    const uint32_t shift = uint32_t(__builtin_clzll(r3));
    bits = ((r3 << shift) >> 11 & 0xFFFFFFFFFFFFFull) | uint64_t(1086 - shift) << 52;
    r5 = 1086 - shift;
  }
  detail::StoreBig64(memory.Host(stack_pointer - 8), bits);
  f1 = bits;
  return true;
}
inline bool CrtUint64ToDouble(const Memory& memory, uint32_t stack_pointer, uint64_t r3, uint64_t& f1) {
  uint64_t r5;
  return CrtUint64ToDouble(memory, stack_pointer, r3, f1, r5);
}

// The C runtime's character classes (isdigit, isalpha, isspace, isalnum, isxdigit...): the 16-bit word of the
// locale's class table for c (the table's address at locale + 200, c taken as a 32-bit index, unmasked), and of it
// the bits of `mask`. `locale` is the build's static locale info. Declines a table word that is not plain memory.
struct CrtCtypeBuild {
  uint32_t locale;
  uint32_t mask;
};
namespace detail {
inline uint32_t BigLoad32(const Memory& memory, uint32_t address) { return __builtin_bswap32(Load32(memory.Host(address))); }
inline uint32_t BigLoad16(const Memory& memory, uint32_t address) {
  uint16_t v;
  std::memcpy(&v, memory.Host(address), 2);
  return __builtin_bswap16(v);
}
inline void BigStore32(const Memory& memory, uint32_t address, uint32_t value) {
  Store32(memory.Host(address), __builtin_bswap32(value));
}
}  // namespace detail
inline bool CrtCtype(const Memory& memory, const CrtCtypeBuild& build, uint32_t c, uint64_t& r3) {
  if (!IsPlainMemory(build.locale + 200, 4)) return false;
  const uint32_t at = detail::BigLoad32(memory, build.locale + 200) + (c << 1);
  if (at - 0x80000000u > 0x60000000u - 2u && !IsPlainMemory(at, 2)) return false;
  r3 = detail::BigLoad16(memory, at) & build.mask;
  return true;
}

// strtol and strtoul of the C runtime (the locale-taking core every build has: atoi, atol, strtol, strtoul end
// there): string, end pointer (or 0), base, flags (0 signed, 1 unsigned). The current locale's info is the word at
// `locale_pointer`; its class table (at info + 200) gives the spaces (8), digits (4) and letters (0x103) of each
// byte. Leading spaces, a sign, a 0x / 0X prefix for base 16 (base 0: 16 after 0x, 8 after 0, 10 otherwise), then
// digits below the base. Returns the value, negated for a minus sign, as a 64-bit register: the digits' value
// (below 2^32) or its negation; 0 and the string itself as the end for no digit. The end pointer gets the address
// after the last digit.
// Declines, before writing anything: a null string, a base other than 0 or 2-36, flags other than 0 or 1, a value
// out of range (the function sets errno: ERANGE), a locale whose characters take more than one byte (info + 172
// above 1), a table, string or end pointer that is not plain memory, a string that reaches the 160 bytes below
// `stack_pointer` (the function's frame) and an end pointer that reaches the string or that frame.
namespace detail {
struct ParsedNumber {
  uint64_t value;
  uint32_t end;
};
// The scan of the string: false when the call is declined.
template <typename Value>
inline bool ParseNumber(const Memory& memory, uint32_t locale_pointer, uint32_t string, int32_t base, uint32_t flags,
                        uint32_t& last_read, ParsedNumber& out) {
  if (!string || flags > 1 || (base != 0 && (base < 2 || base > 36))) return false;
  if (!IsPlainMemory(locale_pointer, 4)) return false;
  const uint32_t info = BigLoad32(memory, locale_pointer);
  if (!IsPlainMemory(info + 172, 32)) return false;
  if (int32_t(BigLoad32(memory, info + 172)) > 1) return false;
  const uint32_t table_at = BigLoad32(memory, info + 200);
  if (!IsPlainMemory(table_at, 512)) return false;
  const uint8_t* table = memory.Host(table_at);
  const auto cls = [table](uint32_t c) { return uint32_t(table[2 * c]) << 8 | table[2 * c + 1]; };
  const uint32_t span = PlainSpan(string);
  const uint8_t* s = memory.Host(string);
  uint32_t i = 0;
  const auto next = [&](uint32_t& c) {
    if (i >= span) return false;
    c = s[i++];
    return true;
  };
  uint32_t c;
  if (!next(c)) return false;
  while (cls(c) & 8) {
    if (!next(c)) return false;
  }
  bool minus = false;
  if (c == '-' || c == '+') {
    minus = c == '-';
    if (!next(c)) return false;
  }
  uint32_t b = uint32_t(base);
  const auto x_follows = [&] {
    if (i >= span) return -1;
    return (s[i] == 'x' || s[i] == 'X') ? 1 : 0;
  };
  if (b == 0) {
    if (c != '0') {
      b = 10;
    } else {
      const int x = x_follows();
      if (x < 0) return false;
      b = x ? 16 : 8;
    }
  }
  if (b == 16 && c == '0') {
    const int x = x_follows();
    if (x < 0) return false;
    if (x) {
      i += 1;
      if (!next(c)) return false;
    }
  }
  constexpr Value kHigh = Value(Value(1) << (sizeof(Value) * 8 - 1));
  Value value = 0;
  bool digits = false;
  for (;;) {
    const uint32_t k = cls(c);
    uint32_t v;
    if (k & 4) {
      v = uint32_t(int32_t(int8_t(c)) - 48);
    } else if (k & 0x103) {
      int32_t u = int8_t(c);
      if (u >= 'a' && u <= 'z') u -= 32;
      v = uint32_t(u - 55);
    } else {
      break;
    }
    if (v >= b) break;
    digits = true;
    if (__builtin_mul_overflow(value, Value(b), &value) || __builtin_add_overflow(value, Value(v), &value)) return false;
    if (!next(c)) return false;
  }
  last_read = string + i;
  if (!digits) {
    out = {0, string};
    return true;
  }
  if (!flags && value > (minus ? kHigh : Value(kHigh - 1))) return false;
  out = {minus ? uint64_t(0) - value : uint64_t(value), string + i - 1};
  return true;
}
inline bool Reaches(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size) {
  return uint64_t(a) < uint64_t(b) + b_size && uint64_t(b) < uint64_t(a) + a_size;
}
}  // namespace detail
// Whether the scan takes the call, with nothing written: the value and the end pointer's word it would leave.
template <typename Value>
inline bool CrtParseNumberPlan(const Memory& memory, uint32_t locale_pointer, uint32_t string, uint32_t end_pointer,
                               uint32_t base, uint32_t flags, uint32_t stack_pointer, detail::ParsedNumber& parsed) {
  uint32_t last_read = 0;
  if (stack_pointer < 160 || !IsPlainMemory(stack_pointer - 160, 160)) return false;
  if (!detail::ParseNumber<Value>(memory, locale_pointer, string, int32_t(base), flags, last_read, parsed)) return false;
  if (detail::Reaches(string, last_read - string, stack_pointer - 160, 160)) return false;
  return !end_pointer || (IsPlainMemory(end_pointer, 4) && !detail::Reaches(end_pointer, 4, string, last_read - string) &&
                          !detail::Reaches(end_pointer, 4, stack_pointer - 160, 160));
}
template <typename Value>
inline bool CrtParseNumber(const Memory& memory, uint32_t locale_pointer, uint32_t string, uint32_t end_pointer,
                           uint32_t base, uint32_t flags, uint32_t stack_pointer, uint64_t& r3) {
  detail::ParsedNumber parsed;
  if (!CrtParseNumberPlan<Value>(memory, locale_pointer, string, end_pointer, base, flags, stack_pointer, parsed)) {
    return false;
  }
  if (end_pointer) detail::BigStore32(memory, end_pointer, parsed.end);
  r3 = parsed.value;
  return true;
}
inline bool CrtStrtol(const Memory& memory, uint32_t locale_pointer, uint32_t string, uint32_t end_pointer, uint32_t base,
                      uint32_t flags, uint32_t stack_pointer, uint64_t& r3) {
  return CrtParseNumber<uint32_t>(memory, locale_pointer, string, end_pointer, base, flags, stack_pointer, r3);
}
// _strtoi64 and _strtoui64: the same scan into 64 bits (atoi64 ends there); the value in range of a signed 64-bit
// integer unless unsigned, returned negated for a minus sign.
inline bool CrtStrtoi64(const Memory& memory, uint32_t locale_pointer, uint32_t string, uint32_t end_pointer,
                        uint32_t base, uint32_t flags, uint32_t stack_pointer, uint64_t& r3) {
  return CrtParseNumber<uint64_t>(memory, locale_pointer, string, end_pointer, base, flags, stack_pointer, r3);
}

// wcschr: the first 16-bit element that is zero or the low half of r4; r3 + 2 * its index (a 64-bit add) when it is
// the low half of r4 (the terminator when that is 0), else 0. Declines a string that has not stopped within its plain
// span.
inline bool CrtWcschr(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3) {
  const uint32_t string = uint32_t(string_register), count = PlainSpan(string) / 2;
  if (!count) return false;
  const uint8_t* p = memory.Host(string);
  const uint32_t wanted = character & 0xFFFFu;
  if (const uint32_t head = uint32_t(p[0]) << 8 | p[1]; head == wanted || !head) {
    r3 = head == wanted ? string_register : 0;
    return true;
  }
#if ANY360_XDK_CRT_SSE2
  const detail::ElementStops stops{uint16_t(((wanted & 0xFF) << 8) | (wanted >> 8))};
  if (!(string & 1u)) {
    // An even string: the guest's aligned blocks, whose lanes are its elements, as CrtStrchr reads.
    const uint32_t skew = string & 15u, span = 2 * count;
    const uint32_t first = stops.Mask16(detail::Block(p - skew)) >> skew;
    uint32_t at = uint32_t(__builtin_ctz(first | 0x10000u));
    if (!first) {
      at = detail::ScanFrom(p, string, 16 - skew, span, stops, [&](uint32_t from) {
        return detail::kScanAvx2 ? detail::ScanElementsAvx2(p, string, from, span, stops)
                                 : detail::ScanElementsSse(p, from, span, stops);
      });
      if (at >= span) return false;
    }
    const uint32_t i = at / 2;
    const uint32_t element = uint32_t(p[2 * i]) << 8 | p[2 * i + 1];
    r3 = element == wanted ? string_register + 2 * uint64_t(i) : 0;
    return true;
  }
#endif
  // An odd string: element by element, past the guest's aligned blocks read one byte on (AVX2, up to the last line
  // of each page) and the 16-byte blocks inside a page that hold no stop.
  for (uint32_t i = 0; i < count; ++i) {
#if ANY360_XDK_CRT_SSE2
    if (2 * i >= detail::kWideHead) {
      uint32_t at = 2 * i;
      if (detail::kScanAvx2) at = detail::OddLines(p, string, at, 2 * count, stops);
      i = detail::SkipBlocks(p, p, at, 2 * count, [&](uint32_t b) { return stops.Mask16(detail::Block(p + b)); }) / 2;
      if (i >= count) break;
    }
#endif
    const uint32_t element = uint32_t(p[2 * i]) << 8 | p[2 * i + 1];
    if (element == wanted) {
      r3 = string_register + 2 * uint64_t(i);
      return true;
    }
    if (!element) {
      r3 = 0;
      return true;
    }
  }
  return false;
}

// wcsstr: r3 for an empty needle; else the first place of the string where the needle's 16-bit elements all are,
// r3 + 2 * its index (a 64-bit add), or 0. Declines a search that reaches past a plain span: the string's before it
// ends or the place is found, the needle's before it ends at a place.
// The string is read once, as wcschr reads it: its aligned blocks give the places where it ends or where the needle's
// first element is (and, read from the same block, its second element after it, when the needle's second element is
// in the first one's page); the needle is compared at each such place element by element, as its code compares it.
namespace detail {
inline uint32_t Element(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }
// The string (its elements in its plain span) and the needle (its elements in its plain span).
struct WcsstrSearch {
  const uint8_t* s;
  uint32_t count;
  const uint8_t* needle;
  uint32_t needle_count;
};
// The needle against the string from element `at`, which is the needle's first: the needle's next elements against
// the string's in turn until the needle ends (1, found), one differs (0) or the next element is past a plain span
// (-1, declined).
inline int WcsstrMatch(const WcsstrSearch& w, uint32_t at) {
  for (uint32_t i = 1;; ++i) {
    if (i >= w.needle_count) return -1;
    const uint32_t wanted = Element(w.needle + 2 * i);
    if (!wanted) return 1;
    if (at + i >= w.count) return -1;
    if (Element(w.s + 2 * (at + i)) != wanted) return 0;
  }
}
// Element by element (a string at an odd address), past what `lines(b)` reads from byte offset b (it moves b on
// and gives 2, or ends the search with its result) and the 16-byte blocks inside a page with no zero element and no
// element equal to the needle's first, as wcschr's odd path reads: 1 found at `found`, 0 not found, -1 declined.
template <class Lines>
inline int WcsstrElements(const WcsstrSearch& w, uint32_t& found, Lines&& lines) {
  const uint32_t first = Element(w.needle);
#if ANY360_XDK_CRT_SSE2
  const __m128i f = _mm_set1_epi16(short(first >> 8 | (first & 0xFF) << 8));
#endif
  for (uint32_t at = 0; at < w.count; ++at) {
#if ANY360_XDK_CRT_SSE2
    if (2 * at >= kWideHead) {
      uint32_t b = 2 * at;
      if (const int result = lines(b); result != 2) return result;
      at = SkipBlocks(w.s, w.s, b, 2 * w.count, [&](uint32_t i) {
             const __m128i v = Block(w.s + i);
             return ZeroElements(v) | Mask(_mm_cmpeq_epi16(v, f));
           }) / 2;
      if (at >= w.count) break;
    }
#else
    (void)lines;
#endif
    const uint32_t e = Element(w.s + 2 * at);
    if (!e) return 0;
    if (e == first) {
      if (const int match = WcsstrMatch(w, at)) {
        found = at;
        return match;
      }
    }
  }
  return -1;
}
#if ANY360_XDK_CRT_SSE2
// The stops of a block at byte offset `base` of the string, two bits an element (`zeros` its zero elements): the
// first zero element ends the search (0); each place before it is tried (1 found, -1 declined); 2 when none ends it.
template <typename Bits>
[[gnu::always_inline]] inline int WcsstrStops(const WcsstrSearch& w, Bits stop, Bits zeros, uint32_t base, uint32_t& found) {
  while (stop) {
    const uint32_t bit = uint32_t(std::countr_zero(stop));
    if ((zeros >> bit) & 1u) return 0;
    const uint32_t at = (base + bit) / 2;
    if (const int match = WcsstrMatch(w, at)) {
      found = at;
      return match;
    }
    stop &= ~(Bits(3) << bit);
  }
  return 2;
}
// A 16-byte block's stops: its zero elements, and the elements equal to `first` whose next element is `second` (or
// any next element: `any_second` 0xFFFF, or the block's last element, whose next one is in the next block).
inline uint32_t WcsstrMask16(__m128i v, __m128i first, __m128i second, uint32_t any_second, uint32_t& zeros) {
  zeros = ZeroElements(v);
  const uint32_t one = Mask(_mm_cmpeq_epi16(v, first)), two = Mask(_mm_cmpeq_epi16(v, second)) | any_second;
  return zeros | (one & ((two >> 2) | 0xC000u));
}
// From byte offset `at` (16-byte aligned in the guest) to the end of the string's span: 1 found at `found`, 0 not
// found, -1 declined (no zero element in the span, or a match reaching past one).
[[gnu::noinline]] inline int WcsstrScanSse(const WcsstrSearch& w, uint32_t at, uint16_t first, uint16_t second,
                                           uint32_t any_second, uint32_t& found) {
  const __m128i f = _mm_set1_epi16(short(first)), s = _mm_set1_epi16(short(second));
  for (const uint32_t span = 2 * w.count; at < span; at += 16) {
    uint32_t zeros = 0;
    if (const uint32_t stop = WcsstrMask16(Block(w.s + at), f, s, any_second, zeros)) {
      const int result = WcsstrStops(w, stop, zeros, at, found);
      if (result != 2) return result;
    }
  }
  return -1;
}
// The same with AVX2 up to byte offset `limit` (2 when it is short of the span and nothing ended the search there): a
// 16-byte block and a 32-byte block up to a line's start, then whole 64-byte lines, the next element's match moved
// down one element across the line's two halves.
[[gnu::noinline, gnu::target("avx2")]] inline int WcsstrScanAvx2(const WcsstrSearch& w, uint32_t guest, uint32_t at,
                                                                 uint32_t limit, uint16_t first, uint16_t second,
                                                                 uint32_t any_second, uint32_t& found) {
  const uint32_t span = limit;
  if (at < span && ((guest + at) & 16u)) {
    uint32_t zeros = 0;
    if (const uint32_t stop = WcsstrMask16(Block(w.s + at), _mm_set1_epi16(short(first)), _mm_set1_epi16(short(second)),
                                           any_second, zeros)) {
      const int result = WcsstrStops(w, stop, zeros, at, found);
      if (result != 2) return result;
    }
    at += 16;
  }
  const __m256i zero = _mm256_setzero_si256(), f = _mm256_set1_epi16(short(first)), s = _mm256_set1_epi16(short(second));
  const __m256i any = _mm256_set1_epi32(any_second ? -1 : 0), last = _mm256_set_epi16(-1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  if (at < span && ((guest + at) & 32u)) {
    const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w.s + at));
    const __m256i zeros = _mm256_cmpeq_epi16(v, zero), two = _mm256_or_si256(_mm256_cmpeq_epi16(v, s), any);
    const __m256i next = _mm256_or_si256(_mm256_alignr_epi8(_mm256_permute2x128_si256(two, two, 0x81), two, 2), last);
    const __m256i hits = _mm256_or_si256(zeros, _mm256_and_si256(_mm256_cmpeq_epi16(v, f), next));
    if (const uint32_t stop = uint32_t(_mm256_movemask_epi8(hits))) {
      const int result = WcsstrStops(w, stop, uint32_t(_mm256_movemask_epi8(zeros)), at, found);
      if (result != 2) return result;
    }
    at += 32;
  }
  for (; at < span; at += 64) {
    const __m256i low = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w.s + at));
    const __m256i high = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w.s + at + 32));
    const __m256i zeros_low = _mm256_cmpeq_epi16(low, zero), zeros_high = _mm256_cmpeq_epi16(high, zero);
    const __m256i two_low = _mm256_or_si256(_mm256_cmpeq_epi16(low, s), any);
    const __m256i two_high = _mm256_or_si256(_mm256_cmpeq_epi16(high, s), any);
    const __m256i next_low = _mm256_alignr_epi8(_mm256_permute2x128_si256(two_low, two_high, 0x21), two_low, 2);
    const __m256i next_high =
        _mm256_or_si256(_mm256_alignr_epi8(_mm256_permute2x128_si256(two_high, two_high, 0x81), two_high, 2), last);
    const __m256i hits_low = _mm256_or_si256(zeros_low, _mm256_and_si256(_mm256_cmpeq_epi16(low, f), next_low));
    const __m256i hits_high = _mm256_or_si256(zeros_high, _mm256_and_si256(_mm256_cmpeq_epi16(high, f), next_high));
    const __m256i hits = _mm256_or_si256(hits_low, hits_high);
    if (_mm256_testz_si256(hits, hits)) continue;
    const uint64_t stop = uint64_t(uint32_t(_mm256_movemask_epi8(hits_low))) |
                          uint64_t(uint32_t(_mm256_movemask_epi8(hits_high))) << 32;
    const uint64_t zeros = uint64_t(uint32_t(_mm256_movemask_epi8(zeros_low))) |
                           uint64_t(uint32_t(_mm256_movemask_epi8(zeros_high))) << 32;
    const int result = WcsstrStops(w, stop, zeros, at, found);
    if (result != 2) return result;
  }
  return limit < 2 * w.count ? 2 : -1;
}
#endif
}  // namespace detail
namespace detail {
// The search past the string's first element: 1 found at `found`, 0 not found, -1 declined.
[[gnu::noinline]] inline int WcsstrFind(const WcsstrSearch& w, uint32_t string, uint32_t needle, uint32_t& found) {
#if ANY360_XDK_CRT_SSE2
  const uint32_t first = Element(w.needle);
  const uint32_t second = w.needle_count >= 2 && ((needle + 1) & 0xFFFu) <= 0xFFDu ? Element(w.needle + 2) : 0;
  const uint32_t any_second = second ? 0u : 0xFFFFu;
  const uint16_t f = uint16_t(first >> 8 | (first & 0xFF) << 8), s = uint16_t(second >> 8 | (second & 0xFF) << 8);
  if (string & 1u) {
    // The guest's aligned blocks read one byte on, whose lanes are the string's elements, up to each page's last line.
    return WcsstrElements(w, found, [&](uint32_t& b) {
      if (!kScanAvx2) return 2;
      if (const uint32_t skew = (string - 1 + b) & 15u) {
        if (PageRoom(w.s + b) < 16 || b + 16 > 2 * w.count) return 2;
        uint32_t zeros = 0;
        if (const uint32_t stop = WcsstrMask16(Block(w.s + b), _mm_set1_epi16(short(f)), _mm_set1_epi16(short(s)),
                                               any_second, zeros)) {
          if (const int result = WcsstrStops(w, stop, zeros, b, found); result != 2) return result;
        }
        b += 16 - skew;
      }
      const uint32_t cut = OddPageCut(string, b), limit = cut < 2 * w.count ? cut : 2 * w.count;
      if (b >= limit) return 2;
      const int result = WcsstrScanAvx2(w, string - 1, b, limit, f, s, any_second, found);
      b = limit;
      return result;
    });
  }
  const uint32_t skew = string & 15u;
  uint32_t zeros = 0;
  const uint32_t stop =
      WcsstrMask16(Block(w.s - skew), _mm_set1_epi16(short(f)), _mm_set1_epi16(short(s)), any_second, zeros) >> skew;
  if (stop) {
    if (const int result = WcsstrStops(w, stop, zeros >> skew, 0, found); result != 2) return result;
  }
  return kScanAvx2 ? WcsstrScanAvx2(w, string, 16 - skew, 2 * w.count, f, s, any_second, found)
                   : WcsstrScanSse(w, 16 - skew, f, s, any_second, found);
#else
  (void)string, (void)needle;
  return WcsstrElements(w, found, [](uint32_t&) { return 2; });
#endif
}
}  // namespace detail
inline bool CrtWcsstr(const Memory& memory, uint64_t string_register, uint32_t needle, uint64_t& r3) {
  const uint32_t needle_count = PlainSpan(needle) / 2;
  if (!needle_count) return false;
  const uint8_t* wanted = memory.Host(needle);
  if (!detail::Element(wanted)) {
    r3 = string_register;
    return true;
  }
  const uint32_t string = uint32_t(string_register), count = PlainSpan(string) / 2;
  if (!count) return false;
  const detail::WcsstrSearch w{memory.Host(string), count, wanted, needle_count};
  if (!detail::Element(w.s)) {
    r3 = 0;
    return true;
  }
  uint32_t found = 0;
  const int result = detail::WcsstrFind(w, string, needle, found);
  if (result < 0) return false;
  r3 = result ? string_register + 2 * uint64_t(found) : 0;
  return true;
}

}  // namespace any360::xdk
