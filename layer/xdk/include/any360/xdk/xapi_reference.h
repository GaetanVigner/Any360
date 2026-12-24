// What the XAPI functions of xapi.h do, step by step as their code does it: the models the unit tests compare the
// replacements with. Written from the instructions of the three titles' builds of the function (the same steps,
// other registers).
#pragma once

#include <algorithm>
#include <cstdint>

#include "crt_reference.h"
#include "xapi.h"

namespace any360::xdk::reference {

// The XDK's vector fill, store by store as its code makes them. `vector_step` is the title's global added to the
// address after each vector stored apart from the cache lines (16). Cache lines are zeroed (dcbz128) when the code
// zeroes them, the line four ahead included, before they are filled.
inline void XMemSet(const Memory& memory, uint32_t dest, uint32_t value, uint32_t size, uint32_t vector_step = 16) {
  const uint8_t byte = uint8_t(value);
  const auto store = [&](uint32_t at, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) *memory.Host(at + i) = byte;
  };
  const auto zero_line = [&](uint32_t address) {
    const uint32_t line = address & ~127u;
    for (uint32_t i = 0; i < 128; ++i) *memory.Host(line + i) = 0;
  };
  if (size < 16) {
    store(dest, size);  // stb one by one
    return;
  }
  uint32_t at = dest, left = size;
  const uint32_t head = (0u - dest) & 15;
  uint32_t blocks = uint32_t(int32_t(0u - dest) >> 4) & 7;
  if (head) {  // stvlx: up to the next 16 bytes
    store(dest, head);
    left -= head, at = dest + head;
  }
  blocks = std::min(blocks, left >> 4);
  for (uint32_t i = 0; i < blocks; ++i) {  // stvx, the title's step
    store(at & ~15u, 16);
    at += vector_step;
  }
  const uint32_t rest = left - (blocks << 4), lines = rest >> 7;
  if (byte == 0) {
    for (uint32_t i = 0; i < lines; ++i, at += 128) zero_line(at);
  } else {
    for (uint32_t i = 0; i < std::min(lines, 4u); ++i) zero_line(at + 128 * i);
    for (uint32_t i = 0; i < lines; ++i, at += 128) {
      if (i + 4 < lines) zero_line(at + 512);
      for (uint32_t j = 0; j < 128; j += 16) store((at + j) & ~15u, 16);
    }
  }
  uint32_t tail = rest - (lines << 7);
  if (tail >= 16) {
    for (uint32_t n = tail >> 4; n; --n) {
      store(at & ~15u, 16);
      tail -= 16, at += vector_step;
    }
  }
  // stvrx at at + tail: the bytes of that 16-byte block before the address.
  const uint32_t end = at + tail;
  store(end & ~15u, end & 15);
}

// The XDK's vector copy. `byte_step` is the title's global its byte loop subtracts from the count (1).
// Loads and stores are made in the function's order, and the cache lines it zeroes ahead are zeroed when it zeroes
// them: for ranges that overlap this is what the function leaves, which no plain copy gives.
inline void XMemCpy(const Memory& memory, uint32_t dest, uint32_t source, uint32_t size, uint32_t byte_step = 1) {
  // `count` bytes (128 at most) read, then written.
  const auto copy = [&](uint32_t to, uint32_t from, uint32_t count) {
    uint8_t block[128];
    for (uint32_t i = 0; i < count; ++i) block[i] = *memory.Host(from + i);
    for (uint32_t i = 0; i < count; ++i) *memory.Host(to + i) = block[i];
  };
  // dcbz128: the 128-byte cache line holding `address`.
  const auto zero_line = [&](uint32_t address) {
    const uint32_t line = address & ~127u;
    for (uint32_t i = 0; i < 128; ++i) *memory.Host(line + i) = 0;
  };
  uint32_t to = dest, from = source, left = size;
  if (size < 16) {
    // Eight bytes at once from a source aligned for them, then whole words through the CRT's forward copy from a
    // source aligned for words, then the bytes left.
    if (left >= 8 && (from & 7) == 0) {
      copy(to, from, 8);
      to += 8, from += 8, left -= 8;
    }
    if ((from & 3) == 0 && left >= 4) {
      const uint32_t bytes = left & ~3u;
      CopyForward(memory, to, from, bytes);
      to += bytes, from += bytes, left -= bytes;
    }
    while (left) {
      *memory.Host(to++) = *memory.Host(from++);
      left -= byte_step;
    }
    return;
  }
  // Up to the destination's next 16 bytes, then the count of 16-byte blocks from there to its next cache line.
  const uint32_t head = (0u - dest) & 15;
  uint32_t blocks = uint32_t(int32_t(0u - dest) >> 4) & 7;
  if (head) {
    copy(to, from, head);
    to += head, from += head, left -= head;
  }
  blocks = std::min(blocks, left >> 4);
  // The bytes in whole cache lines after those blocks: the first of those lines is zeroed now.
  const uint32_t lines = (left - 16 * blocks) & ~127u;
  if (lines >= 128) zero_line(to + 127);
  for (uint32_t i = 0; i < blocks; ++i) {
    copy(to, from, 16);
    to += 16, from += 16, left -= 16;
  }
  if (from & 15) {
    // A source not aligned to 16 bytes: the whole lines, each read in full before it is written, the next line
    // zeroed first while two lines or more are left.
    for (uint32_t n = lines; n >= 128; n -= 128) {
      if (n >= 256) zero_line(to + 128);
      copy(to, from, 128);
      to += 128, from += 128, left -= 128;
    }
  } else {
    // An aligned source: 128 bytes a turn while that many are left, the next line zeroed first while more than
    // two lines are left; the first 16 bytes are written before the other 112 are read.
    while (left >= 128) {
      if (left > 256) zero_line(to + 128);
      copy(to, from, 16);
      copy(to + 16, from + 16, 112);
      to += 128, from += 128, left -= 128;
    }
  }
  for (; left >= 16; left -= 16) {
    copy(to, from, 16);
    to += 16, from += 16;
  }
  if (left) copy(to, from, left);
}

// GetLastError: r11 = the word at r13 + 336; not zero, 0; otherwise r11 = the word at r13 + 256 and r3 = the word at
// r11 + 352. SetLastError: the same test, then r3 stored at r11 + 352.
inline uint64_t GetLastError(const Memory& memory, uint32_t r13) {
  const auto word = [&](uint32_t at) {
    return uint32_t(*memory.Host(at)) << 24 | uint32_t(*memory.Host(at + 1)) << 16 | uint32_t(*memory.Host(at + 2)) << 8 |
           *memory.Host(at + 3);
  };
  uint32_t r11 = word(r13 + 336);
  if (r11 != 0) return 0;
  r11 = word(r13 + 256);
  return word(r11 + 352);
}
inline void SetLastError(const Memory& memory, uint32_t r13, uint32_t r3) {
  const auto word = [&](uint32_t at) {
    return uint32_t(*memory.Host(at)) << 24 | uint32_t(*memory.Host(at + 1)) << 16 | uint32_t(*memory.Host(at + 2)) << 8 |
           *memory.Host(at + 3);
  };
  uint32_t r11 = word(r13 + 336);
  if (r11 != 0) return;
  r11 = word(r13 + 256);
  for (uint32_t i = 0; i < 4; ++i) *memory.Host(r11 + 352 + i) = uint8_t(r3 >> (24 - 8 * i));
}

// CreateFiber, step by step as its code goes (r3 stack size, r4 start routine, r5 parameter; returns r3): the
// structure from the allocator (2640 bytes, `tag`), 0 and the last error 8 when there is none; the stack size (r3
// rounded up to 4 KB, 0 the process's default at the thread's +132, then +28; 16 KB at least); the kernel stack, and
// when there is none the structure freed, the last error 8 and 0; then the stores in the code's order and the 80
// bytes under the top zeroed by memset. `calls` gives alloc(size, tag), create_stack(size), free(pointer, tag) and
// set_last_error(code).
template <typename Calls>
uint32_t CreateFiber(const Memory& memory, uint32_t r13, uint32_t r3, uint32_t r4, uint32_t r5, uint32_t tag,
                     uint32_t thunk, Calls& calls) {
  const auto word = [&](uint32_t at) {
    return uint32_t(*memory.Host(at)) << 24 | uint32_t(*memory.Host(at + 1)) << 16 | uint32_t(*memory.Host(at + 2)) << 8 |
           *memory.Host(at + 3);
  };
  const auto store = [&](uint32_t at, uint32_t v) {
    for (uint32_t i = 0; i < 4; ++i) *memory.Host(at + i) = uint8_t(v >> (24 - 8 * i));
  };
  const uint32_t r31 = calls.alloc(2640, tag);
  if (r31 == 0) {
    calls.set_last_error(8);
    return 0;
  }
  uint32_t r29;
  if (r3 == 0) {
    r29 = word(word(word(r13 + 256) + 132) + 28);
  } else {
    r29 = (r3 + 4095) & 0xFFFFF000u;
  }
  if (r29 < 16384) r29 = 16384;
  const uint32_t top = calls.create_stack(r29);
  if (top == 0) {
    calls.free(r31, tag);
    calls.set_last_error(8);
    return 0;
  }
  store(r31 + 4, top);
  store(r31 + 8, top);
  store(r31 + 0, r5);
  store(r31 + 12, top - r29);
  for (uint32_t i = 0; i < 80; ++i) *memory.Host(top - 80 + i) = 0;
  store(r31 + 48, 0);
  store(r31 + 52, top - 80);
  store(r31 + 288, 0);
  store(r31 + 292, r4);
  store(r31 + 28, thunk);
  return r31;
}

// ConvertThreadToFiber, step by step (r3 parameter; returns r3): the thread (the word at r13 + 256) already has a
// fiber (+356): the last error 1280 and 0. Otherwise the structure from the allocator, 0 and the last error 8 when
// there is none; its +0 the parameter, +4, +8, +12 the thread's +208, +92, +96, and the thread's +356 the structure.
template <typename Calls>
uint32_t ConvertThreadToFiber(const Memory& memory, uint32_t r13, uint32_t r3, uint32_t tag, Calls& calls) {
  const auto word = [&](uint32_t at) {
    return uint32_t(*memory.Host(at)) << 24 | uint32_t(*memory.Host(at + 1)) << 16 | uint32_t(*memory.Host(at + 2)) << 8 |
           *memory.Host(at + 3);
  };
  const auto store = [&](uint32_t at, uint32_t v) {
    for (uint32_t i = 0; i < 4; ++i) *memory.Host(at + i) = uint8_t(v >> (24 - 8 * i));
  };
  const uint32_t thread = word(r13 + 256);
  if (word(thread + 356) != 0) {
    calls.set_last_error(1280);
    return 0;
  }
  const uint32_t fiber = calls.alloc(2640, tag);
  if (fiber == 0) {
    calls.set_last_error(8);
    return 0;
  }
  store(fiber + 0, r3);
  store(fiber + 4, word(thread + 208));
  store(fiber + 8, word(thread + 92));
  store(fiber + 12, word(thread + 96));
  store(thread + 356, fiber);
  return fiber;
}

}  // namespace any360::xdk::reference
