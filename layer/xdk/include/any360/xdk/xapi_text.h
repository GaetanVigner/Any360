// any360::xdk: XAPI's MultiByteToWideChar as the titles' own code does it. Code page 65001 is the UTF-8 converter the
// function carries (the Unicode consortium's ConvertUTF, whose tables are the title's data), any other code page is
// the kernel's RtlMultiByteToUnicodeN (`K`, as xapi_kernel.h). Rule: docs/NATIVE_FUNCTIONS.md.
#pragma once

#include <cstdint>

#include "xapi_kernel.h"

namespace any360::xdk {

constexpr uint32_t kCodePageUtf8 = 65001;
constexpr uint32_t kErrorInsufficientBuffer = 122;

namespace detail {
// The converter's data, from the address of its table of trailing bytes by lead byte (a signed byte each).
constexpr int32_t kUtf8Offsets = -24, kUtf8LastBmp = -52, kUtf8Replacement = -56, kUtf8Last = -48, kUtf8HalfBase = -40,
                  kUtf8HalfShift = -44, kUtf8HighStart = -32, kUtf8HalfMask = -36, kUtf8LowStart = -28;

inline void StoreWide(const Memory& m, uint32_t at, uint32_t unit) {
  uint8_t* const to = m.Host(at);
  to[0] = uint8_t(unit >> 8), to[1] = uint8_t(unit);
}
inline uint32_t StringBytes(const Memory& m, uint32_t string) {
  uint32_t end = string;
  while (*m.Host(end)) ++end;
  return end - string + 1;
}

// The UTF-8 path: the units given, 0 and the last error 122 when `room` (not 0) holds fewer.
inline int32_t Utf8ToWide(const Memory& m, uint32_t pcr, uint32_t table, uint32_t string, int32_t bytes, uint32_t wide,
                          int32_t room) {
  uint32_t count = 0, consumed = 0, at = string;
  if (bytes == -1) bytes = int32_t(StringBytes(m, string));
  while (bytes > 0) {
    const uint32_t extra = uint16_t(int16_t(int8_t(*m.Host(table + *m.Host(at)))));
    if (int32_t(extra - string + at) > bytes) break;
    uint32_t value = 0;
    const auto take = [&] { value += *m.Host(at), ++at, ++consumed; };
    const auto shift = [&] { take(), value <<= 6; };
    switch (extra) {
      case 5:
        value = uint32_t(*m.Host(at)) << 6, ++at, ++consumed;
        [[fallthrough]];
      case 4: shift(); [[fallthrough]];
      case 3: shift(); [[fallthrough]];
      case 2: shift(); [[fallthrough]];
      case 1: shift(); [[fallthrough]];
      case 0: take(); break;
      default: break;
    }
    const uint32_t code = value - GuestWord(m, table + kUtf8Offsets + (extra << 2));
    const auto put = [&](uint32_t unit) {
      if (int32_t(++count) > room) return;
      StoreWide(m, wide, unit);
      wide += 2;
    };
    if (code <= GuestWord(m, table + kUtf8LastBmp)) {
      put(code);
    } else if (code > GuestWord(m, table + kUtf8Last)) {
      put(GuestWord(m, table + kUtf8Replacement));
    } else {
      const uint32_t rest = code - GuestWord(m, table + kUtf8HalfBase);
      const uint32_t places = GuestWord(m, table + kUtf8HalfShift) & 63;
      put((places > 31 ? 0 : rest >> places) + GuestWord(m, table + kUtf8HighStart));
      put((rest & GuestWord(m, table + kUtf8HalfMask)) + GuestWord(m, table + kUtf8LowStart));
    }
    if (!(int32_t(consumed) < bytes)) break;
  }
  if (room != 0 && room < int32_t(count)) {
    PutLastError(m, pcr, kErrorInsufficientBuffer);
    return 0;
  }
  return int32_t(count);
}
}  // namespace detail

// r3 code page, r4 flags (not read), r5 string, r6 its bytes (-1: up to its 0, counted), r7 wide string, r8 its room in
// units (0: the count alone). `utf8_table`: the converter's table of trailing bytes in the title.
template <class K, class C, class B>
inline void XapiMultiByteToWideChar(C& ctx, const Memory& m, B&& base, uint32_t utf8_table) {
  const uint64_t string = ctx.r5.u64, bytes = ctx.r6.u64, wide = ctx.r7.u64, room = ctx.r8.u64;
  const uint32_t page = ctx.r3.u32;
  detail::Frame<C> frame(ctx, m, 96);
  if (page == kCodePageUtf8) {
    ctx.r3.s64 = detail::Utf8ToWide(m, ctx.r13.u32, utf8_table, uint32_t(string), int32_t(uint32_t(bytes)),
                                    uint32_t(wide), int32_t(uint32_t(room)));
    return;
  }
  const uint64_t count =
      int32_t(uint32_t(bytes)) == -1 ? uint64_t(detail::StringBytes(m, uint32_t(string))) : bytes;
  if (int32_t(uint32_t(room)) == 0) {
    ctx.r3.u64 = count;
    return;
  }
  if (int32_t(uint32_t(count)) >= 0 && int32_t(uint32_t(room)) >= int32_t(uint32_t(count))) {
    ctx.r3.u64 = wide, ctx.r4.u64 = uint32_t(uint32_t(room) << 1), ctx.r5.u64 = 0, ctx.r6.u64 = string, ctx.r7.u64 = count;
    K::RtlMultiByteToUnicodeN(ctx, base);
    if (ctx.r3.s32 >= 0) {
      ctx.r3.u64 = count;
      return;
    }
    K::RtlNtStatusToDosError(ctx, base);
    detail::PutLastError(m, ctx.r13.u32, ctx.r3.u32);
  } else {
    detail::PutLastError(m, ctx.r13.u32, kErrorInsufficientBuffer);
  }
  ctx.r3.u64 = 0;
}

}  // namespace any360::xdk
