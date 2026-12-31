#include "any360/sys/misc_calls.h"

#include "any360/sys/xam_messages.h"

#include "any360/sys/xam.h"

#include "any360/sys/config.h"

#include <chrono>
#include <cstdio>
#include <cstring>

#include "any360/sys/memory.h"
#include "any360/sys/objects.h"
#include "any360/sys/pool.h"
#include "any360/sys/rtl.h"
#include "any360/sys/win32.h"
#include "any360/sys/xam_win32.h"

#if defined(_WIN32)
#undef CreateMutant
#undef CreateSemaphore
#endif

namespace any360::sys {

namespace {

constexpr uint32_t kErrorInvalidHandle = 6, kErrorNotEnoughMemory = 8, kErrorNotSupported = 50, kErrorInvalidFlags = 1004,
                   kErrorNoUnicodeTranslation = 1113;
constexpr uint32_t kMbErrInvalidChars = 8, kWcErrInvalidChars = 0x80, kWcNoBestFitChars = 0x400;
constexpr uint32_t kReplacement = 0xFFFD;

uint32_t Fail(Guest g, uint32_t thread, uint32_t error) {
  SetWin32LastError(g, thread, error);
  return 0;
}

// The code point at source[i] of `size` bytes and the bytes it takes; false for an ill-formed sequence, whose bytes are
// its maximal subpart (the Unicode standard's substitution of U+FFFD).
bool DecodeUtf8(const uint8_t* source, uint32_t size, uint32_t i, uint32_t& code, uint32_t& used) {
  const uint8_t first = source[i];
  code = first, used = 1;
  if (first < 0x80) return true;
  uint32_t length, low = 0x80, high = 0xBF;
  if (first >= 0xC2 && first <= 0xDF) {
    length = 2, code = first & 0x1F;
  } else if (first >= 0xE0 && first <= 0xEF) {
    length = 3, code = first & 0x0F;
    if (first == 0xE0) low = 0xA0;
    if (first == 0xED) high = 0x9F;
  } else if (first >= 0xF0 && first <= 0xF4) {
    length = 4, code = first & 0x07;
    if (first == 0xF0) low = 0x90;
    if (first == 0xF4) high = 0x8F;
  } else {
    return false;
  }
  for (; used < length; ++used) {
    if (i + used >= size) return false;
    const uint8_t next = source[i + used];
    if (next < low || next > high) return false;
    code = code << 6 | (next & 0x3F);
    low = 0x80, high = 0xBF;
  }
  return true;
}

uint32_t EncodeUtf8(uint32_t code, uint8_t* out) {
  if (code < 0x80) {
    out[0] = uint8_t(code);
    return 1;
  }
  if (code < 0x800) {
    out[0] = uint8_t(0xC0 | code >> 6), out[1] = uint8_t(0x80 | (code & 0x3F));
    return 2;
  }
  if (code < 0x10000) {
    out[0] = uint8_t(0xE0 | code >> 12), out[1] = uint8_t(0x80 | (code >> 6 & 0x3F));
    out[2] = uint8_t(0x80 | (code & 0x3F));
    return 3;
  }
  out[0] = uint8_t(0xF0 | code >> 18), out[1] = uint8_t(0x80 | (code >> 12 & 0x3F));
  out[2] = uint8_t(0x80 | (code >> 6 & 0x3F)), out[3] = uint8_t(0x80 | (code & 0x3F));
  return 4;
}

// UTF-16 units from UTF-8, written while `store` is set; false at an ill-formed sequence when `strict`.
bool Utf8ToUnits(Guest g, const uint8_t* source, uint32_t size, uint32_t destination, bool store, bool strict,
                 uint32_t& units) {
  units = 0;
  for (uint32_t i = 0, used = 0; i < size; i += used) {
    uint32_t code;
    if (!DecodeUtf8(source, size, i, code, used)) {
      if (strict) return false;
      code = kReplacement;
    }
    if (code < 0x10000) {
      if (store) g.Store16(destination + 2 * units, uint16_t(code));
      ++units;
    } else {
      if (store) {
        g.Store16(destination + 2 * units, uint16_t(0xD800 + ((code - 0x10000) >> 10)));
        g.Store16(destination + 2 * units + 2, uint16_t(0xDC00 + (code & 0x3FF)));
      }
      units += 2;
    }
  }
  return true;
}

// The code point of the units at `i`; false for a lone surrogate, which takes one unit.
bool DecodeUnits(Guest g, uint32_t source, uint32_t size, uint32_t i, uint32_t& code, uint32_t& used) {
  code = g.Load16(source + 2 * i), used = 1;
  if (code < 0xD800 || code > 0xDFFF) return true;
  if (code < 0xDC00 && i + 1 < size) {
    const uint32_t low = g.Load16(source + 2 * i + 2);
    if (low >= 0xDC00 && low <= 0xDFFF) {
      code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00), used = 2;
      return true;
    }
  }
  return false;
}

// wsprintf's output: up to kWsprintfLimit characters, narrow or big-endian wide.
struct Output {
  Guest g;
  uint32_t buffer;
  bool wide;
  uint32_t count = 0;

  void Put(uint32_t unit) {
    if (count >= kWsprintfLimit) return;
    if (wide) g.Store16(buffer + 2 * count, uint16_t(unit));
    else g.Store8(buffer + count, uint8_t(unit > 0xFF ? '?' : unit));
    ++count;
  }
  void Repeat(uint32_t unit, uint32_t times) {
    for (uint32_t i = 0; i < times && count < kWsprintfLimit; ++i) Put(unit);
  }
};

uint32_t Unit(Guest g, uint32_t string, uint32_t i, bool wide) {
  return wide ? g.Load16(string + 2 * i) : g.Load8(string + i);
}

}  // namespace

uint32_t Win32MultiByteToWideChar(Guest g, uint32_t thread, uint32_t code_page, uint32_t flags, uint32_t source,
                                  uint32_t source_bytes, uint32_t destination, uint32_t capacity) {
  const bool utf8 = code_page == kCodePageUtf8;
  if (!utf8 && code_page != kCodePageAnsi) return Fail(g, thread, kErrorInvalidParameter);
  // MB_PRECOMPOSED (1) changes nothing on the byte mapping; composite and glyph forms are not modelled.
  if (flags & ~(utf8 ? kMbErrInvalidChars : kMbErrInvalidChars | 1u)) return Fail(g, thread, kErrorInvalidFlags);
  const int32_t given = int32_t(source_bytes), room = int32_t(capacity);
  if (!source || !given || given < -1 || room < 0 || source == destination) {
    return Fail(g, thread, kErrorInvalidParameter);
  }
  const uint32_t size = given < 0 ? g.StringLength(source) + 1 : uint32_t(given);
  const uint8_t* bytes = g.host(source);
  uint32_t units = size;
  if (utf8 && !Utf8ToUnits(g, bytes, size, 0, false, flags & kMbErrInvalidChars, units)) {
    return Fail(g, thread, kErrorNoUnicodeTranslation);
  }
  if (!room) return units;
  if (!destination || units > uint32_t(room)) return Fail(g, thread, kErrorInsufficientBuffer);
  if (utf8) {
    Utf8ToUnits(g, bytes, size, destination, true, false, units);
  } else {
    for (uint32_t i = 0; i < size; ++i) g.Store16(destination + 2 * i, bytes[i]);
  }
  return units;
}

uint32_t Win32WideCharToMultiByte(Guest g, uint32_t thread, uint32_t code_page, uint32_t flags, uint32_t source,
                                  uint32_t source_units, uint32_t destination, uint32_t capacity,
                                  uint32_t default_char, uint32_t used_default) {
  const bool utf8 = code_page == kCodePageUtf8;
  if (!utf8 && code_page != kCodePageAnsi) return Fail(g, thread, kErrorInvalidParameter);
  if (flags & ~(utf8 ? kWcErrInvalidChars : kWcNoBestFitChars)) return Fail(g, thread, kErrorInvalidFlags);
  const int32_t given = int32_t(source_units), room = int32_t(capacity);
  if (!source || !given || given < -1 || room < 0 || source == destination || (utf8 && (default_char || used_default))) {
    return Fail(g, thread, kErrorInvalidParameter);
  }
  const uint32_t size = given < 0 ? g.WideLength(source) + 1 : uint32_t(given);
  const uint8_t fallback = default_char ? g.Load8(default_char) : uint8_t('?');
  uint32_t total = 0;
  bool defaulted = false;
  if (utf8) {
    for (uint32_t i = 0, used = 0; i < size; i += used) {
      uint32_t code;
      uint8_t encoded[4];
      if (!DecodeUnits(g, source, size, i, code, used)) {
        if (flags & kWcErrInvalidChars) return Fail(g, thread, kErrorNoUnicodeTranslation);
        code = kReplacement;
      }
      total += EncodeUtf8(code, encoded);
    }
  } else {
    total = size;
  }
  if (!room) {
    if (used_default) {
      for (uint32_t i = 0; i < size; ++i) defaulted |= g.Load16(source + 2 * i) > 0xFF;
      g.Store32(used_default, defaulted);
    }
    return total;
  }
  if (!destination) return Fail(g, thread, kErrorInsufficientBuffer);
  uint32_t written = 0;
  if (utf8) {
    for (uint32_t i = 0, used = 0; i < size; i += used) {
      uint32_t code;
      uint8_t encoded[4];
      if (!DecodeUnits(g, source, size, i, code, used)) code = kReplacement;
      const uint32_t n = EncodeUtf8(code, encoded);
      if (written + n > uint32_t(room)) break;
      std::memcpy(g.host(destination + written), encoded, n);
      written += n;
    }
  } else {
    for (; written < size && written < uint32_t(room); ++written) {
      const uint16_t unit = g.Load16(source + 2 * written);
      defaulted |= unit > 0xFF;
      g.Store8(destination + written, unit > 0xFF ? fallback : uint8_t(unit));
    }
    if (used_default) g.Store32(used_default, defaulted);
  }
  return written < total ? Fail(g, thread, kErrorInsufficientBuffer) : written;
}

uint32_t Win32Wsprintf(Guest g, uint32_t buffer, uint32_t format, ArgumentSource& args, bool wide) {
  if (!buffer || !format) return 0;
  Output out{g, buffer, wide};
  for (uint32_t at = 0;;) {
    uint32_t c = Unit(g, format, at++, wide);
    if (!c) break;
    if (c != '%') {
      out.Put(c);
      continue;
    }
    bool left = false, alternate = false, zero = false, precise = false, is_long = false, is_short = false,
         wide_integer = false;
    uint32_t width = 0, precision = 0;
    c = Unit(g, format, at++, wide);
    for (; c == '-' || c == '#'; c = Unit(g, format, at++, wide)) (c == '-' ? left : alternate) = true;
    for (; c == '0'; c = Unit(g, format, at++, wide)) zero = true;
    for (; c >= '0' && c <= '9'; c = Unit(g, format, at++, wide)) width = width * 10 + (c - '0');
    if (c == '.') {
      precise = true;
      for (c = Unit(g, format, at++, wide); c >= '0' && c <= '9'; c = Unit(g, format, at++, wide)) {
        precision = precision * 10 + (c - '0');
      }
    }
    width = width > kWsprintfLimit ? kWsprintfLimit : width;
    precision = precision > kWsprintfLimit ? kWsprintfLimit : precision;
    if (c == 'l' || c == 'w') {
      is_long = true, c = Unit(g, format, at++, wide);
    } else if (c == 'h') {
      is_short = true, c = Unit(g, format, at++, wide);
    } else if (c == 'I') {
      // I64, I32 (the default size here), or a lone I: the console's pointer size, 32 bits.
      c = Unit(g, format, at++, wide);
      if (c == '6' && Unit(g, format, at, wide) == '4') {
        wide_integer = true, ++at, c = Unit(g, format, at++, wide);
      } else if (c == '3' && Unit(g, format, at, wide) == '2') {
        ++at, c = Unit(g, format, at++, wide);
      }
    }
    if (!c) break;
    if (c == 'c' || c == 'C') {
      const bool wide_argument = is_long || (!is_short && (c == 'C') != wide);
      const uint32_t value = args.Next32() & (wide_argument ? 0xFFFF : 0xFF);
      // An hc or lc of value zero is ignored.
      if (!value && (is_long || is_short)) continue;
      if (!left) out.Repeat(' ', width > 1 ? width - 1 : 0);
      out.Put(value);
      if (left) out.Repeat(' ', width > 1 ? width - 1 : 0);
    } else if (c == 's' || c == 'S') {
      const bool wide_argument = is_long || (!is_short && (c == 'S') != wide);
      const uint32_t string = args.Next32();
      static constexpr char kNull[] = "(null)";
      const uint32_t limit = precise ? precision : kWsprintfLimit;
      uint32_t length = 0;
      while (length < limit && (string ? Unit(g, string, length, wide_argument) : uint32_t(kNull[length]))) ++length;
      const uint32_t pad = width > length ? width - length : 0;
      if (!left) out.Repeat(' ', pad);
      for (uint32_t i = 0; i < length; ++i) out.Put(string ? Unit(g, string, i, wide_argument) : uint32_t(kNull[i]));
      if (left) out.Repeat(' ', pad);
    } else if (c == 'd' || c == 'i' || c == 'u' || c == 'x' || c == 'X' || c == 'p') {
      uint64_t value = args.Next64();
      const bool sign = c == 'd' || c == 'i';
      if (!wide_integer) {
        if (is_short) value = sign ? uint64_t(int64_t(int16_t(value))) : uint16_t(value);
        else value = sign ? uint64_t(int64_t(int32_t(value))) : uint32_t(value);
      }
      const bool negative = sign && int64_t(value) < 0;
      if (negative) value = 0 - value;
      if (c == 'p') precision = 8, precise = true, c = 'X';
      const uint32_t radix = c == 'x' || c == 'X' ? 16 : 10;
      const char* const table = c == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
      char digits[20];
      uint32_t n = 0;
      do digits[n++] = table[value % radix];
      while (value /= radix);
      // A precision of 0 or none is 1.
      const uint32_t wanted = precision > n ? precision : n;
      const uint32_t prefix = (negative ? 1 : 0) + (alternate && radix == 16 ? 2 : 0);
      uint32_t zeros = wanted - n;
      if (zero && !left && !precise && width > prefix + wanted) zeros += width - prefix - wanted;
      const uint32_t pad = width > prefix + n + zeros ? width - prefix - n - zeros : 0;
      if (!left) out.Repeat(' ', pad);
      if (negative) out.Put('-');
      if (alternate && radix == 16) out.Put('0'), out.Put(c == 'X' ? 'X' : 'x');
      out.Repeat('0', zeros);
      while (n) out.Put(uint8_t(digits[--n]));
      if (left) out.Repeat(' ', pad);
    } else {
      out.Put(c);
    }
  }
  if (wide) g.Store16(buffer + 2 * out.count, 0);
  else g.Store8(buffer + out.count, 0);
  return out.count;
}

namespace {

// The title's loaded image, from the security information of its XEX2 header (load address and size; Xenia's
// xex2_security_info layout); size 0 without a title.
struct ImageRange {
  uint32_t base = 0, size = 0;
};
ImageRange TitleImageRange(Guest g) {
  const uint32_t header = XamState().title().xex_header;
  if (!header) return {};
  const uint32_t security = header + g.Load32(header + 0x10);
  return {g.Load32(security + 0x110), g.Load32(security + 4)};
}

uint32_t Little32(Guest g, uint32_t at) { return __builtin_bswap32(g.Load32(at)); }
uint32_t Little16(Guest g, uint32_t at) { return __builtin_bswap16(g.Load16(at)); }

// The end of the writable PE section of the image holding `at`: 0 when `at` is in no writable one, no value when the
// image has no PE headers to say.
std::optional<uint64_t> WritableUntil(Guest g, const ImageRange& image, uint32_t at) {
  const uint32_t pe = image.base + Little32(g, image.base + 0x3C);
  if (pe - image.base > image.size - 24 || Little32(g, pe) != 0x00004550) return std::nullopt;
  const uint32_t count = Little16(g, pe + 6), sections = pe + 24 + Little16(g, pe + 20);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t section = sections + 40 * i;
    const uint32_t start = image.base + Little32(g, section + 12), size = Little32(g, section + 8);
    if (at >= start && at - start < size) return Little32(g, section + 36) & 0x80000000u ? uint64_t(start) + size : 0;
  }
  return 0;
}

std::optional<uint32_t> Unknown() {
  xmsg::LogLineOnce("xam: IsBadReadPtr / IsBadWritePtr of memory the layer does not know: r3 left as it was");
  return std::nullopt;
}

}  // namespace

std::optional<uint32_t> Win32IsBadPtr(Guest g, uint32_t address, uint32_t bytes, bool write) {
  if (!bytes) return 0;
  // PAGE_READONLY, READWRITE, WRITECOPY and the EXECUTE_READ ones; PAGE_GUARD (0x100) is no access.
  const uint32_t access = write ? 0x04 | 0x08 | 0x40 | 0x80 : 0x02 | 0x04 | 0x08 | 0x20 | 0x40 | 0x80;
  const uint64_t end = uint64_t(address) + bytes;
  if (end > 0x100000000ull || address < 0x10000) return 1;
  const ImageRange image = TitleImageRange(g);
  for (uint64_t at = address; at < end;) {
    if (at >= image.base && at - image.base < image.size) {
      if (!write) {
        at = uint64_t(image.base) + image.size;
        continue;
      }
      const std::optional<uint64_t> until = WritableUntil(g, image, uint32_t(at));
      if (!until) return Unknown();
      if (!*until) return 1;
      at = *until;
      continue;
    }
    // Without a title the image range is not known: its pages are not "bad" for that.
    if (!image.size && at >= 0x80000000u && at < 0xA0000000u) return Unknown();
    RegionInfo info;
    if (!Memory().QueryRegion(uint32_t(at), info)) return Unknown();
    if (info.state != kMemCommit || !(info.protect & access) || (info.protect & 0x100)) return 1;
    // region_size counts whole pages from the one holding `at` (4 KB or 64 KB): a step that never passes its end.
    at = info.region_size >= 0x10000 ? (at & ~0xFFFFull) + info.region_size : (at | 0xFFF) + 1;
  }
  return 0;
}

uint32_t Win32LocalAlloc(Guest g, uint32_t thread, uint32_t flags, uint32_t bytes) {
  if (flags & 0x0002) return Fail(g, thread, kErrorNotSupported);
  const uint32_t block = Pool().Allocate(g, bytes, kLocalTag);
  return block ? block : Fail(g, thread, kErrorNotEnoughMemory);
}

uint32_t Win32LocalFree(Guest g, uint32_t thread, uint32_t block) {
  if (!block) return 0;
  RegionInfo info;
  const bool ours = Pool().SlotBytes(block)
                        ? !(block & 15) && g.Load8(block - 5) && g.Load32(block - 4) == kLocalTag
                        : !(block & 0xFFF) && Memory().QueryRegion(block, info) && info.state != kMemFree &&
                              info.allocation_base == block;
  if (!ours) {
    SetWin32LastError(g, thread, kErrorInvalidHandle);
    return block;
  }
  Pool().Free(g, block);
  return 0;
}

// UTC to the console's local time, from the zone the settings hold (config.h): the bias and the standard
// bias in minutes, local = UTC - bias. No daylight saving (no transition dates are set).
int64_t LocalTimeOffset() {
  return -int64_t(int32_t(Console().time_zone[0] + Console().time_zone[5])) * 600'000'000;
}

uint32_t Win32FileTimeToLocalFileTime(Guest g, uint32_t thread, uint32_t file_time, uint32_t local_file_time) {
  if (!file_time || !local_file_time) return Fail(g, thread, kErrorInvalidParameter);
  const uint64_t time = g.Load64(file_time);
  const uint64_t local = time + uint64_t(LocalTimeOffset());
  if ((time >> 63) || (local >> 63)) return Fail(g, thread, kErrorInvalidParameter);
  g.Store64(local_file_time, local);
  return 1;
}

void Win32GetLocalTime(Guest g, uint32_t system_time) {
  if (!system_time) return;
  // The destination holds the file time while it is turned into the SYSTEMTIME.
  g.Store64(system_time, SystemTime() + uint64_t(LocalTimeOffset()));
  Win32FileTimeToSystemTime(g, 0, system_time, system_time);
}

int32_t Scprintf(Guest g, uint32_t format, ArgumentSource& args, bool wide) {
  return format ? Format(g, format, args, wide).count : -1;
}

// The multiplier, increment and modulus are those ReactOS's RtlUniform uses (sdk/lib/rtl/random.c, GPL-2.0).
uint32_t RtlUniform(Guest g, uint32_t seed) {
  const uint32_t next = uint32_t((uint64_t(g.Load32(seed)) * 0x7FFFFFEDu + 0x7FFFFFC3u) % 0x7FFFFFFFu);
  g.Store32(seed, next);
  return next;
}

void KeInitializeMutant(Guest g, uint32_t mutant, uint32_t initial_owner, uint32_t thread) {
  Objects().InitializeMutant(g, mutant, initial_owner & 0xFF ? thread : 0);
}

uint32_t KeReleaseMutant(Guest g, uint32_t mutant, uint32_t abandoned, uint32_t thread) {
  const uint32_t previous = g.Load32(mutant + kHeaderSignalState);
  uint32_t status;
  if (abandoned & 0xFF) {
    // One level of ownership left to the caller, released to signalled.
    g.Store32(mutant + kHeaderSignalState, 0);
    g.Store32(mutant + kMutantOwner, thread);
    g.Store8(mutant + kMutantAbandoned, 1);
    Objects().ReleaseMutant(g, mutant, thread, status);
    return previous;
  }
  Objects().ReleaseMutant(g, mutant, thread, status);
  if (status != 0) std::fprintf(stderr, "any360::sys: KeReleaseMutant of a mutant the thread does not own, ignored\n");
  return previous;
}

uint32_t KeCancelTimer(Guest g, uint32_t timer) { return Objects().CancelTimer(g, timer); }

void KeStallExecutionProcessor(uint32_t microseconds) {
  if (!microseconds) return;
  const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(microseconds);
  while (std::chrono::steady_clock::now() < end) {
  }
}

uint32_t NtQueryTimer(Guest g, uint32_t handle, uint32_t information) {
  const uint32_t timer = Objects().Lookup(handle);
  if (!timer) return kStatusInvalidHandle;
  const uint8_t type = g.Load8(timer + kHeaderType);
  if (type != kNotificationTimer && type != kSynchronizationTimer) return 0xC0000024;  // STATUS_OBJECT_TYPE_MISMATCH
  if (!information) return 0xC0000005;                                               // STATUS_ACCESS_VIOLATION
  Objects().Poll(g);
  g.Store64(information, g.Load64(timer + kTimerDueTime) - SystemTime());
  g.Store8(information + 8, g.Load32(timer + kHeaderSignalState) ? 1 : 0);
  return 0;
}

}  // namespace any360::sys
