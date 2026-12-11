// A hash over a key's bytes, for the renderer's maps of fixed-size keys without padding compared with memcmp
// (pipelines, surfaces). The key's 64-bit words are mixed a pair at a time, each pair on its own (the products do not
// wait on each other): a 120-byte key costs about as much as one multiply chain of four, where a word-by-word chain
// waits on 30 multiplies (docs/perf/gpu-functions.md row #11).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace any360::gfx {

// The high and low halves of a * b folded together: every bit of each input reaches the result.
inline uint64_t HashMix(uint64_t a, uint64_t b) {
  const unsigned __int128 p = static_cast<unsigned __int128>(a) * b;
  return uint64_t(p) ^ uint64_t(p >> 64);
}

// The hash of `bytes` bytes (a multiple of 4) at `data`.
inline uint64_t HashBytes(const void* data, size_t bytes) {
  constexpr uint64_t kA = 0xA0761D6478BD642Full, kB = 0xE7037ED1A0B428DBull, kC = 0x8EBC6AF09C88C6E3ull;
  const auto* p = static_cast<const unsigned char*>(data);
  uint64_t h = kC ^ bytes;
  size_t i = 0;
  // Each pair with its position, so that swapped pairs hash apart.
  for (uint64_t lane = 0; i + 16 <= bytes; i += 16, lane += kC) {
    uint64_t a, b;
    std::memcpy(&a, p + i, 8);
    std::memcpy(&b, p + i + 8, 8);
    h ^= HashMix(a ^ kA ^ lane, b ^ kB);
  }
  uint64_t a = 0, b = 0;
  if (i + 8 <= bytes) std::memcpy(&a, p + i, 8), i += 8;
  if (i + 4 <= bytes) {
    uint32_t w;
    std::memcpy(&w, p + i, 4);
    b = w;
  }
  return HashMix(h ^ a ^ kB, b ^ kA ^ h);
}

struct BytesHash {
  template <typename T>
  size_t operator()(const T& key) const {
    static_assert(sizeof(T) % 4 == 0);
    return size_t(HashBytes(&key, sizeof(T)));
  }
};

}  // namespace any360::gfx
