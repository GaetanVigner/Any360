#include "any360/sys/rtl_strings.h"

#include <algorithm>
#include <cstring>

#include "any360/sys/memory.h"
#include "any360/sys/rtl.h"

namespace any360::sys {

namespace {

constexpr uint32_t kStringsOk = 0, kStringsOverflow = 0x80000005, kStringsNoMemory = 0xC0000017,
                   kStringsTooSmall = 0xC0000023, kStringsInvalidParameter2 = 0xC00000F0;
constexpr uint32_t kLongestUnicodeBytes = 0xFFFE;

// `bytes` from `source` after the destination's characters; false, nothing written, when they do not fit.
bool Append(Guest g, uint32_t destination, uint32_t source, uint32_t bytes) {
  const uint32_t length = g.Load16(destination + kStringLengthOffset);
  if (length + bytes > g.Load16(destination + kStringMaximumLengthOffset)) return false;
  if (bytes) std::memmove(g.host(g.Load32(destination + kStringPointerOffset) + length), g.host(source), bytes);
  g.Store16(destination + kStringLengthOffset, uint16_t(length + bytes));
  return true;
}

void Terminate(Guest g, uint32_t destination) {
  const uint32_t length = g.Load16(destination + kStringLengthOffset);
  if (length + 2 <= g.Load16(destination + kStringMaximumLengthOffset)) {
    g.Store16(g.Load32(destination + kStringPointerOffset) + length, 0);
  }
}

}  // namespace

uint32_t RtlAnsiStringToUnicodeString(Guest g, uint32_t destination, uint32_t source, uint32_t allocate) {
  const uint32_t characters = g.Load16(source + kStringLengthOffset);
  const uint32_t length = 2 * characters;
  if (length + 2 > kLongestUnicodeBytes) return kStringsInvalidParameter2;
  uint32_t buffer;
  if (uint8_t(allocate)) {
    buffer = Memory().AllocatePages(g, length + 2);
    if (!buffer) return kStringsNoMemory;
    g.Store16(destination + kStringLengthOffset, uint16_t(length));
    g.Store16(destination + kStringMaximumLengthOffset, uint16_t(length + 2));
    g.Store32(destination + kStringPointerOffset, buffer);
  } else {
    g.Store16(destination + kStringLengthOffset, uint16_t(length));
    if (length + 2 > g.Load16(destination + kStringMaximumLengthOffset)) return kStringsOverflow;
    buffer = g.Load32(destination + kStringPointerOffset);
  }
  RtlMultiByteToUnicodeN(g, buffer, length, 0, g.Load32(source + kStringPointerOffset), characters);
  g.Store16(buffer + length, 0);
  return kStringsOk;
}

uint32_t RtlAppendStringToString(Guest g, uint32_t destination, uint32_t source) {
  const uint32_t bytes = g.Load16(source + kStringLengthOffset);
  if (!bytes) return kStringsOk;
  return Append(g, destination, g.Load32(source + kStringPointerOffset), bytes) ? kStringsOk : kStringsTooSmall;
}

uint32_t RtlAppendUnicodeStringToString(Guest g, uint32_t destination, uint32_t source) {
  const uint32_t bytes = g.Load16(source + kStringLengthOffset);
  if (!bytes) return kStringsOk;
  if (!Append(g, destination, g.Load32(source + kStringPointerOffset), bytes)) return kStringsTooSmall;
  Terminate(g, destination);
  return kStringsOk;
}

uint32_t RtlAppendUnicodeToString(Guest g, uint32_t destination, uint32_t source) {
  if (!source) return kStringsOk;
  const uint32_t characters = g.WideLength(source);
  if (characters > kLongestUnicodeBytes / 2 || !Append(g, destination, source, 2 * characters)) return kStringsTooSmall;
  Terminate(g, destination);
  return kStringsOk;
}

uint32_t RtlCompareUnicodeString(Guest g, uint32_t string1, uint32_t string2, uint32_t case_insensitive) {
  const uint32_t length1 = g.Load16(string1 + kStringLengthOffset) / 2;
  const uint32_t length2 = g.Load16(string2 + kStringLengthOffset) / 2;
  const uint32_t a = g.Load32(string1 + kStringPointerOffset), b = g.Load32(string2 + kStringPointerOffset);
  const uint32_t shortest = std::min(length1, length2);
  for (uint32_t i = 0; i < shortest; ++i) {
    uint32_t x = g.Load16(a + 2 * i), y = g.Load16(b + 2 * i);
    if (x == y) continue;
    if (uint8_t(case_insensitive)) x = RtlUpcaseUnicodeChar(x), y = RtlUpcaseUnicodeChar(y);
    if (x != y) return uint32_t(int32_t(x) - int32_t(y));
  }
  return uint32_t(int32_t(length1) - int32_t(length2));
}

uint32_t RtlCreateUnicodeString(Guest g, uint32_t destination, uint32_t source) {
  const uint32_t characters = g.WideLength(source);
  if (characters >= kLongestUnicodeBytes / 2) return 0;
  const uint32_t bytes = 2 * (characters + 1);
  const uint32_t buffer = Memory().AllocatePages(g, bytes);
  if (!buffer) return 0;
  std::memcpy(g.host(buffer), g.host(source), bytes);
  g.Store16(destination + kStringLengthOffset, uint16_t(bytes - 2));
  g.Store16(destination + kStringMaximumLengthOffset, uint16_t(bytes));
  g.Store32(destination + kStringPointerOffset, buffer);
  return 1;
}

uint32_t RtlMultiByteToUnicodeSize(Guest g, uint32_t size_out, uint32_t, uint32_t source_length) {
  g.Store32(size_out, source_length * 2);
  return kStringsOk;
}

uint32_t RtlUnicodeToMultiByteSize(Guest g, uint32_t size_out, uint32_t, uint32_t source_length) {
  g.Store32(size_out, source_length / 2);
  return kStringsOk;
}

}  // namespace any360::sys
