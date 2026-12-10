#include "any360/sys/rtl.h"

#include <atomic>

#include "any360/sys/memory.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace any360::sys {

namespace {

// Days since 1970-01-01 -> civil date (Howard Hinnant's algorithm), and back.
void CivilFromDays(int64_t z, int& year, unsigned& month, unsigned& day) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = unsigned(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t y = int64_t(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  day = doy - (153 * mp + 2) / 5 + 1;
  month = mp < 10 ? mp + 3 : mp - 9;
  year = int(y + (month <= 2));
}

int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = unsigned(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + int64_t(doe) - 719468;
}

bool IsLeap(int64_t y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }

unsigned DaysInMonth(int64_t y, unsigned m) {
  static const unsigned kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return m == 2 && IsLeap(y) ? 29 : kDays[m - 1];
}

constexpr int64_t kFileTimeEpochToUnixSeconds = 11644473600ll;  // 1601-01-01 -> 1970-01-01
constexpr int64_t kTicksPerSecond = 10'000'000;
constexpr int64_t kTicksPerDay = kTicksPerSecond * 86400;

int Lower(unsigned char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

// strcmp / strncmp as the C runtime returns them (-1, 0, 1); the case-insensitive forms return the difference of the
// first lowered characters that differ, as _stricmp / _strnicmp do.
int CompareBytes(const char* a, const char* b, size_t n, bool case_insensitive) {
  for (size_t i = 0; i < n; ++i) {
    const unsigned char x = static_cast<unsigned char>(a[i]), y = static_cast<unsigned char>(b[i]);
    if (case_insensitive) {
      const int d = Lower(x) - Lower(y);
      if (d) return d;
      if (!x) return 0;
    } else {
      if (x != y) return x < y ? -1 : 1;
      if (!x) return 0;
    }
  }
  return 0;
}

uint32_t Crc32Table(unsigned index) {
  uint32_t c = index;
  for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
  return c;
}

}  // namespace

TimeFields LoadTimeFields(Guest g, uint32_t a) {
  return {g.Load16(a), g.Load16(a + 2), g.Load16(a + 4), g.Load16(a + 6), g.Load16(a + 8), g.Load16(a + 10), g.Load16(a + 12), g.Load16(a + 14)};
}

void StoreTimeFields(Guest g, uint32_t a, const TimeFields& f) {
  const uint16_t values[] = {f.year, f.month, f.day, f.hour, f.minute, f.second, f.milliseconds, f.weekday};
  for (uint32_t i = 0; i < 8; ++i) g.Store16(a + 2 * i, values[i]);
}

TimeFields TimeToTimeFields(uint64_t time) {
  const int64_t ticks = int64_t(time);
  int64_t days = ticks / kTicksPerDay, rest = ticks % kTicksPerDay;
  if (rest < 0) {
    rest += kTicksPerDay;
    --days;
  }
  const int64_t unix_days = days - kFileTimeEpochToUnixSeconds / 86400;
  int year;
  unsigned month, day;
  CivilFromDays(unix_days, year, month, day);
  TimeFields f{};
  f.year = uint16_t(year);
  f.month = uint16_t(month);
  f.day = uint16_t(day);
  // 1970-01-01 was a Thursday (4); weekday counts from Sunday.
  f.weekday = uint16_t(((unix_days % 7) + 7 + 4) % 7);
  const int64_t ms = rest / 10'000;
  f.hour = uint16_t(ms / 3'600'000);
  f.minute = uint16_t(ms / 60'000 % 60);
  f.second = uint16_t(ms / 1'000 % 60);
  f.milliseconds = uint16_t(ms % 1'000);
  return f;
}

bool TimeFieldsToTime(const TimeFields& f, uint64_t& time) {
  if (f.year < 1601 || f.month < 1 || f.month > 12 || f.day < 1 || f.day > 31 || f.hour > 23 || f.minute > 59 ||
      f.second > 59 || f.milliseconds > 999) {
    return false;
  }
  if (f.day > DaysInMonth(f.year, f.month)) return false;
  const int64_t unix_days = DaysFromCivil(f.year, f.month, f.day);
  const int64_t seconds = (unix_days + kFileTimeEpochToUnixSeconds / 86400) * 86400 + f.hour * 3600 + f.minute * 60 + f.second;
  time = uint64_t(seconds * kTicksPerSecond + int64_t(f.milliseconds) * 10'000);
  return true;
}

// The bytes of the leading words equal to the pattern, up to the first that differs; a length that is no multiple of
// four is cut to one.
uint32_t RtlCompareMemoryUlong(Guest g, uint32_t source, uint32_t length, uint32_t pattern) {
  const uint8_t* p = g.host(source);
  const uint32_t want = __builtin_bswap32(pattern), words = length / 4;
  const uint64_t want2 = uint64_t(want) * 0x100000001ull;
  uint32_t i = 0;
  for (; i + 8 <= words; i += 8) {
    uint64_t w[4];
    std::memcpy(w, p + 4 * i, 32);
    if (((w[0] ^ want2) | (w[1] ^ want2) | (w[2] ^ want2) | (w[3] ^ want2)) != 0) break;
  }
  for (; i < words; ++i) {
    uint32_t w;
    std::memcpy(&w, p + 4 * i, 4);
    if (w != want) break;
  }
  return 4 * i;
}

void RtlFillMemoryUlong(Guest g, uint32_t destination, uint32_t length, uint32_t pattern) {
  for (uint32_t i = 0; i < length >> 2; ++i) g.Store32(destination + 4 * i, pattern);
}

// The kernel works on a signed char: bytes above 0x7F come back sign-extended.
uint32_t RtlUpperChar(uint32_t in) {
  const char c = char(in & 0xFF);
  return uint32_t(int32_t(c >= 'a' && c <= 'z' ? char(c ^ 0x20) : c));
}

uint32_t RtlLowerChar(uint32_t in) {
  const char c = char(in & 0xFF);
  return uint32_t(int32_t(c >= 'A' && c <= 'Z' ? char(c ^ 0x20) : c));
}

uint32_t RtlCompareString(Guest g, uint32_t string1, uint32_t string2, uint32_t case_insensitive) {
  const char* a = reinterpret_cast<const char*>(g.host(string1));
  const char* b = reinterpret_cast<const char*>(g.host(string2));
  return uint32_t(int32_t(CompareBytes(a, b, SIZE_MAX, case_insensitive != 0)));
}

uint32_t RtlCompareStringN(Guest g, uint32_t string1, uint32_t length1, uint32_t string2, uint32_t length2,
                           uint32_t case_insensitive) {
  const char* a = reinterpret_cast<const char*>(g.host(string1));
  const char* b = reinterpret_cast<const char*>(g.host(string2));
  const uint32_t len1 = length1 == 0xFFFF ? uint32_t(std::strlen(a)) : length1;
  const uint32_t len2 = length2 == 0xFFFF ? uint32_t(std::strlen(b)) : length2;
  const uint32_t len = std::min(len1, len2);
  int ret = CompareBytes(a, b, len, case_insensitive != 0);
  if (ret == 0) ret = int(len1) - int(len2);
  return uint32_t(int32_t(ret));
}

void RtlInitAnsiString(Guest g, uint32_t destination, uint32_t source) {
  if (source) {
    const uint16_t length = uint16_t(g.StringLength(source));
    g.Store16(destination + kStringLengthOffset, length);
    g.Store16(destination + kStringMaximumLengthOffset, uint16_t(length + 1));
  } else {
    g.Store16(destination + kStringLengthOffset, 0);
    g.Store16(destination + kStringMaximumLengthOffset, 0);
  }
  g.Store32(destination + kStringPointerOffset, source);
}

void RtlInitUnicodeString(Guest g, uint32_t destination, uint32_t source) {
  if (source) {
    const uint32_t n = g.WideLength(source);
    g.Store16(destination + kStringLengthOffset, uint16_t(n * 2));
    g.Store16(destination + kStringMaximumLengthOffset, uint16_t((n + 1) * 2));
    g.Store32(destination + kStringPointerOffset, source);
  } else {
    g.Store16(destination + kStringLengthOffset, 0);
    g.Store16(destination + kStringMaximumLengthOffset, 0);
    g.Store32(destination + kStringPointerOffset, 0);
  }
}

uint32_t RtlMultiByteToUnicodeN(Guest g, uint32_t destination, uint32_t destination_length, uint32_t written,
                                uint32_t source, uint32_t source_length) {
  const uint32_t n = std::min(destination_length >> 1, source_length);
  for (uint32_t i = 0; i < n; ++i) g.Store16(destination + 2 * i, g.Load8(source + i));
  if (written) g.Store32(written, n << 1);
  return 0;
}

uint32_t RtlUnicodeToMultiByteN(Guest g, uint32_t destination, uint32_t destination_length, uint32_t written,
                                uint32_t source, uint32_t source_length) {
  const uint32_t n = std::min(source_length >> 1, destination_length);
  for (uint32_t i = 0; i < n; ++i) {
    const uint16_t c = g.Load16(source + 2 * i);
    g.Store8(destination + i, c < 256 ? uint8_t(c) : '?');
  }
  if (written) g.Store32(written, n);
  return 0;
}

void RtlTimeToTimeFields(Guest g, uint32_t time, uint32_t time_fields) {
  StoreTimeFields(g, time_fields, TimeToTimeFields(g.Load64(time)));
}

uint32_t RtlTimeFieldsToTime(Guest g, uint32_t time_fields, uint32_t time) {
  uint64_t value;
  if (!TimeFieldsToTime(LoadTimeFields(g, time_fields), value)) return 0;
  g.Store64(time, value);
  return 1;
}

uint32_t RtlComputeCrc32(Guest g, uint32_t seed, uint32_t buffer, uint32_t length) {
  if (!length) return seed;
  static uint32_t table[256];
  static bool ready = false;
  if (!ready) {
    for (unsigned i = 0; i < 256; ++i) table[i] = Crc32Table(i);
    ready = true;
  }
  uint32_t hash = ~seed;
  for (uint32_t i = 0; i < length; ++i) hash = table[g.Load8(buffer + i) ^ (hash & 0xFF)] ^ (hash >> 8);
  return ~hash;
}

uint32_t RtlCompareMemory(Guest g, uint32_t source1, uint32_t source2, uint32_t length) {
  uint32_t n = 0;
  for (uint32_t i = 0; i < length; ++i) {
    if (g.Load8(source1 + i) == g.Load8(source2 + i)) ++n;
  }
  return n;
}

uint32_t RtlUnicodeStringToAnsiString(Guest g, uint32_t destination, uint32_t source, uint32_t allocate) {
  const uint32_t chars = source ? g.Load16(source) / 2 : 0, from = source ? g.Load32(source + 4) : 0;
  if (chars > 0xFFFE) return 0xC00000F0;  // STATUS_INVALID_PARAMETER_2
  uint32_t buffer, capacity;
  if (allocate) {
    buffer = Memory().AllocatePages(g, chars + 1);
    if (!buffer) return 0xC0000017;  // STATUS_NO_MEMORY
    capacity = chars + 1;
    g.Store16(destination + 2, uint16_t(capacity));
    g.Store32(destination + 4, buffer);
  } else {
    capacity = g.Load16(destination + 2);
    buffer = g.Load32(destination + 4);
  }
  const uint32_t n = std::min(chars, capacity ? capacity - 1 : 0);
  for (uint32_t i = 0; i < n; ++i) {
    const uint16_t c = g.Load16(from + 2 * i);
    g.Store8(buffer + i, c < 0x100 ? uint8_t(c) : '?');
  }
  if (capacity) g.Store8(buffer + n, 0);
  g.Store16(destination, uint16_t(n));
  return n < chars ? 0x80000005 : 0;  // STATUS_BUFFER_OVERFLOW
}

void RtlFreeAnsiString(Guest g, uint32_t string) {
  if (const uint32_t buffer = g.Load32(string + 4)) Memory().FreePages(buffer);
  g.Store32(string, 0);
  g.Store32(string + 4, 0);
}

uint32_t RtlUpcaseUnicodeChar(uint32_t c) {
  c &= 0xFFFF;
  if (c >= 'a' && c <= 'z') return c - 0x20;
  if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 0x20;
  if (c == 0xFF) return 0x178;
  if (c == 0xB5) return 0x39C;
  return c;
}

uint32_t RtlDowncaseUnicodeChar(uint32_t c) {
  c &= 0xFFFF;
  if (c >= 'A' && c <= 'Z') return c + 0x20;
  if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 0x20;
  if (c == 0x178) return 0xFF;
  if (c == 0x39C) return 0xB5;
  return c;
}

namespace {

// XAM's table (Xenia's XamRtlRandomTable), shared by the process as the console's is; each entry exchanged whole.
std::atomic<int32_t> g_random_table[128] = {
    1284227242, 1275210071, 573735546,  790525478,  2139871995, 1547161642, 179605362,  789336058,  688789844,  1801674531,
    1563985344, 1957994488, 1364589140, 1645522239, 287218729,  606747145,  1972579041, 1085031214, 1425521274, 1482476501,
    1844823847, 57989841,   1897051121, 1935655697, 1078145449, 1960408961, 1682526488, 842925246,  1500820517, 1214440339,
    1647877149, 682003330,  261478967,  2052111302, 162531612,  583907252,  1336601894, 1715567821, 413027322,  484763869,
    1383384898, 1004336348, 764733703,  854245398,  651377827,  1614895754, 838170752,  1757981266, 602609370,  1644491937,
    926492609,  220523388,  115176313,  725345543,  261903793,  746137067,  920026266,  1123561945, 1580818891, 1708537768,
    616249376,  1292428093, 562591055,  343818398,  1788223648, 1659004503, 2077806209, 299502267,  1604221776, 602162358,
    630328440,  1606980848, 1580436667, 1078081533, 492894223,  839522115,  1979792683, 117609710,  1767777339, 1454471165,
    1965331169, 1844237615, 308236825,  329068152,  412668190,  796845957,  1303643608, 436374069,  1677128483, 527237240,
    813497703,  1060284298, 1770027372, 1177238915, 884357618,  1409082233, 1958367476, 448539723,  1592454029, 861567501,
    963894560,  73586283,   362288127,  507921405,  113007714,  823518204,  152049171,  1202660629, 1326574676, 2025429265,
    1035525444, 515967899,  1532298954, 2000478354, 1450960922, 1417001333, 2049760794, 1229272821, 879983540,  1993962763,
    706699826,  776561741,  2111687655, 1343024091, 1637723038, 1220945662, 484061587,  1390067357};

uint32_t NextRandom(uint32_t seed) { return (0x7FFFFFEDu * seed + 0x7FFFFFC3u) % 0x7FFFFFFFu; }

uint32_t Le32(Guest g, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, g.host(at), 4);
  if constexpr (std::endian::native == std::endian::big) v = std::byteswap(v);
  return v;
}

uint32_t Le16(Guest g, uint32_t at) {
  uint16_t v;
  std::memcpy(&v, g.host(at), 2);
  if constexpr (std::endian::native == std::endian::big) v = std::byteswap(v);
  return v;
}

}  // namespace

uint32_t RtlRandom(Guest g, uint32_t seed_ptr) {
  const uint32_t table_seed = NextRandom(g.Load32(seed_ptr));
  const uint32_t seed = NextRandom(table_seed);
  g.Store32(seed_ptr, seed);
  return uint32_t(g_random_table[seed & 0x7F].exchange(int32_t(table_seed)));
}

void RtlGetStackLimits(Guest g, uint32_t pcr, uint32_t end_out, uint32_t base_out) {
  const bool alternate = g.Load32(pcr + 0x6C) != 0;
  g.Store32(base_out, g.Load32(pcr + (alternate ? 0x78 : 0x70)));
  g.Store32(end_out, g.Load32(pcr + (alternate ? 0x7C : 0x74)));
}

uint32_t RtlImageDirectoryEntryToData(Guest g, uint32_t base, uint32_t mapped_as_image, uint32_t entry, uint32_t size_out) {
  bool mapped = uint8_t(mapped_as_image) != 0;
  if (base & 1) base &= ~1u, mapped = false;
  const uint32_t nt = RtlImageNtHeader(g, base);
  if (!nt) return 0;
  // IMAGE_NT_HEADERS32 (little-endian fields): the optional header at +24, PE32's magic 0x10B.
  const uint32_t optional = nt + 24;
  if (Le16(g, optional) != 0x10B) return 0;
  entry &= 0xFFFF;
  if (entry >= Le32(g, optional + 92)) return 0;  // NumberOfRvaAndSizes
  const uint32_t address = Le32(g, optional + 96 + 8 * entry);
  if (!address) return 0;
  g.Store32(size_out, Le32(g, optional + 100 + 8 * entry));
  if (mapped || address < Le32(g, optional + 60)) return base + address;  // SizeOfHeaders
  // In a file: the section that holds the address (VirtualAddress, SizeOfRawData), its file offset as Xenia gives it.
  const uint32_t sections = Le16(g, nt + 6), section0 = optional + Le16(g, nt + 20);
  for (uint32_t i = 0; i < sections; ++i) {
    const uint32_t section = section0 + 40 * i, virtual_address = Le32(g, section + 12);
    if (address >= virtual_address && address < virtual_address + Le32(g, section + 16)) return base + address - virtual_address;
  }
  return 0;
}

void RtlCaptureContext() {}
void RtlUnwind() {}
void __C_specific_handler() {}

void RtlCopyString(Guest g, uint32_t destination, uint32_t source) {
  if (!source) {
    g.Store16(destination, 0);
    return;
  }
  const uint16_t length = std::min(g.Load16(destination + 2), g.Load16(source));
  if (length) std::memmove(g.host(g.Load32(destination + 4)), g.host(g.Load32(source + 4)), length);
  g.Store16(destination, length);
}

void RtlCopyUnicodeString(Guest g, uint32_t destination, uint32_t source) {
  if (!source) {
    g.Store16(destination, 0);
    return;
  }
  // As the reference: the lengths are taken as character counts and twice as many bytes copied.
  const uint16_t length = std::min(g.Load16(destination + 2), g.Load16(source));
  if (length) std::memmove(g.host(g.Load32(destination + 4)), g.host(g.Load32(source + 4)), size_t(length) * 2);
  g.Store16(destination, length);
}

void RtlFreeUnicodeString(Guest g, uint32_t string) {
  if (const uint32_t buffer = g.Load32(string + 4)) Memory().FreePages(buffer);
  g.Store16(string, 0);
  g.Store16(string + 2, 0);
  g.Store32(string + 4, 0);
}

uint32_t RtlImageNtHeader(Guest g, uint32_t module) {
  if (!module) return 0;
  if (g.Load8(module) != 'M' || g.Load8(module + 1) != 'Z') return 0;
  int32_t lfanew;
  std::memcpy(&lfanew, g.host(module + 0x3C), 4);  // little-endian on the console too: a PE field
  if constexpr (std::endian::native == std::endian::big) lfanew = int32_t(std::byteswap(uint32_t(lfanew)));
  const uint32_t header = module + uint32_t(lfanew);
  const uint8_t pe[4] = {'P', 'E', 0, 0};
  return std::memcmp(g.host(header), pe, 4) == 0 ? header : 0;
}

}  // namespace any360::sys
