// The C runtime's qsort, as the XDK's libraries build it: a quicksort of ranges on a stack, the smaller first, the
// median of three as pivot, a selection sort for 8 elements and fewer. The order of equal elements and the comparator's
// calls, their arguments, their number and the array as each of them sees it, are the title's.
#pragma once

#include <cstdint>
#include <cstring>

#include "crt.h"

namespace any360::xdk {

namespace detail {

template <typename Chunk>
inline void SwapChunk(uint8_t* a, uint8_t* b) {
  Chunk x, y;
  std::memcpy(&x, a, sizeof(Chunk));
  std::memcpy(&y, b, sizeof(Chunk));
  std::memcpy(a, &y, sizeof(Chunk));
  std::memcpy(b, &x, sizeof(Chunk));
}
struct Chunk16 {
  uint64_t v[2];
};
// Two elements apart from each other.
inline void SwapElements(uint8_t* a, uint8_t* b, uint32_t width) {
  while (width >= 16) SwapChunk<Chunk16>(a, b), a += 16, b += 16, width -= 16;
  if (width & 8) SwapChunk<uint64_t>(a, b), a += 8, b += 8;
  if (width & 4) SwapChunk<uint32_t>(a, b), a += 4, b += 4;
  if (width & 2) SwapChunk<uint16_t>(a, b), a += 2, b += 2;
  if (width & 1) SwapChunk<uint8_t>(a, b);
}

}  // namespace detail

// The function's own stack frame: its comparator runs with r1 this much lower, the caller's r1 stored there.
inline constexpr uint32_t kCrtQsortFrame = 416;

// The calls CrtQsort takes: not those the function refuses with EINVAL, and an array in plain memory whose end, and an
// element past it, do not wrap.
inline bool CrtQsortAccepts(uint32_t array, uint32_t count, uint32_t width, uint32_t compare) {
  if (!array || !width || !compare) return false;
  const uint64_t size = uint64_t(count) * width;
  return size <= 0xFFFFFFFFull && uint64_t(array) + size + width <= 0xFFFFFFFFull && array >= width &&
         IsPlainMemory(array, uint32_t(size));
}

// Sorts what CrtQsortAccepts takes. `compare(a, b)`: the comparator's r3 for two guest addresses.
template <typename Compare>
void CrtQsort(const Memory& memory, uint32_t array, uint32_t count, uint32_t width, Compare&& compare) {
  if (count < 2) return;
  const auto swap = [host = memory.Host(array), array, width](uint32_t a, uint32_t b) {
    if (a != b) detail::SwapElements(host + (a - array), host + (b - array), width);
  };
  uint32_t low_of[32], high_of[32];
  int depth = 0;
  uint32_t lo = array, hi = array + (count - 1) * width;
  for (;;) {
    const uint32_t size = (hi - lo) / width + 1;
    if (size <= 8) {
      for (; hi > lo; hi -= width) {
        uint32_t largest = lo;
        for (uint32_t p = lo + width; p <= hi; p += width) {
          if (compare(p, largest) > 0) largest = p;
        }
        swap(largest, hi);
      }
    } else {
      uint32_t mid = lo + (size >> 1) * width;
      if (compare(lo, mid) > 0) swap(lo, mid);
      if (compare(lo, hi) > 0) swap(lo, hi);
      if (compare(mid, hi) > 0) swap(mid, hi);
      uint32_t left = lo, right = hi;
      for (;;) {
        bool found = false;
        if (mid > left) {
          do {
            left += width;
          } while (left < mid && !(found = compare(left, mid) > 0));
        }
        if (!found) {
          do {
            left += width;
          } while (left <= hi && compare(left, mid) <= 0);
        }
        do {
          right -= width;
        } while (right > mid && compare(right, mid) > 0);
        if (left > right) break;
        swap(left, right);
        if (mid == right) mid = left;
      }
      right += width;
      bool differs = false;
      if (mid < right) {
        do {
          right -= width;
        } while (right > mid && !(differs = compare(right, mid) != 0));
      }
      if (!differs) {
        do {
          right -= width;
        } while (right > lo && compare(right, mid) == 0);
      }
      if (int32_t(right - lo) < int32_t(hi - left)) {
        if (left < hi) low_of[depth] = left, high_of[depth++] = hi;
        if (lo < right) {
          hi = right;
          continue;
        }
      } else {
        if (lo < right) low_of[depth] = lo, high_of[depth++] = right;
        if (left < hi) {
          lo = left;
          continue;
        }
      }
    }
    if (--depth < 0) return;
    lo = low_of[depth], hi = high_of[depth];
  }
}

}  // namespace any360::xdk
