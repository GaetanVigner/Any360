// misc_calls.h's calls against the documented contracts (docs/perf/archive/2026-12-31-sys-lot9/NOTES.md): returned
// values, bytes written and the bytes around them, last errors, refused calls and the host heap.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/memory.h"
#include "any360/sys/misc_calls.h"
#include "any360/sys/time_zone.h"
#include "any360/sys/config.h"
#include "any360/sys/info.h"
#include "any360/sys/xam_messages.h"
#include "any360/sys/xam.h"
#include "any360/sys/objects.h"
#include "any360/sys/pool.h"
#include "any360/sys/win32.h"
#include "guest_memory.h"

#if defined(_WIN32)
#undef CreateMutant
#undef CreateSemaphore
#endif

namespace {

using namespace any360::sys;

int g_failures = 0;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kThread = 0x40001000, kOtherThread = 0x40002000, kA = 0x40010000, kB = 0x40011000,
                   kEnd = 0x40020000, kFmt = 0x40021000, kStr = 0x40022000, kArgs = 0x40023000, kOut = 0x40024000,
                   kHeap = 0x40100000;
constexpr uint8_t kFill = 0xEE;
constexpr uint32_t kSentinel = 0xABCD;

Guest G() { return Guest{any360::test::GuestMemory::Get().base()}; }

void Clear() {
  any360::test::GuestMemory::Get().Fill(kA, kEnd - kA, kFill);
  SetWin32LastError(G(), kThread, kSentinel);
}
uint32_t Error() { return Win32LastError(G(), kThread); }

bool Filled(uint32_t at, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) {
    if (G().Load8(at + i) != kFill) return false;
  }
  return true;
}
void Narrow(uint32_t at, const std::string& text) { std::memcpy(G().host(at), text.c_str(), text.size() + 1); }
void Wide(uint32_t at, const std::u16string& text) {
  for (uint32_t i = 0; i <= text.size(); ++i) G().Store16(at + 2 * i, text.c_str()[i]);
}
bool Bytes(uint32_t at, const std::string& expected) {
  return !std::memcmp(G().host(at), expected.data(), expected.size());
}
bool Units(uint32_t at, const std::u16string& expected) {
  for (uint32_t i = 0; i < expected.size(); ++i) {
    if (G().Load16(at + 2 * i) != expected[i]) return false;
  }
  return true;
}

uint32_t ToWide(uint32_t page, uint32_t flags, uint32_t source, uint32_t size, uint32_t out, uint32_t room) {
  return Win32MultiByteToWideChar(G(), kThread, page, flags, source, size, out, room);
}
uint32_t ToBytes(uint32_t page, uint32_t flags, uint32_t source, uint32_t size, uint32_t out, uint32_t room,
                 uint32_t fallback = 0, uint32_t used = 0) {
  return Win32WideCharToMultiByte(G(), kThread, page, flags, source, size, out, room, fallback, used);
}

void CodePages() {
  const Guest g = G();
  // "A", U+00E9, U+20AC, U+1F600 and the NUL.
  const std::string utf8 = "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80";
  const std::u16string utf16 = u"A\u00E9\u20AC\xD83D\xDE00";
  Clear();
  Narrow(kStr, utf8);
  CHECK(ToWide(kCodePageUtf8, 0, kStr, uint32_t(-1), 0, 0) == 6 && Error() == kSentinel);
  CHECK(ToWide(kCodePageUtf8, 8, kStr, uint32_t(-1), kA, 6) == 6 && Units(kA, utf16) && g.Load16(kA + 10) == 0);
  CHECK(Filled(kA + 12, 8));
  Clear();
  Narrow(kStr, utf8);
  CHECK(ToWide(kCodePageUtf8, 0, kStr, 3, kA, 100) == 2 && Units(kA, u"A\u00E9") && Filled(kA + 4, 8));
  CHECK(!ToWide(kCodePageUtf8, 0, kStr, uint32_t(-1), kB, 5) && Error() == 122 && Filled(kB, 16));
  // Ill-formed: one U+FFFD a maximal subpart; refused with MB_ERR_INVALID_CHARS.
  Narrow(kStr, "\xE2\x82(\x80\xC0");
  CHECK(ToWide(kCodePageUtf8, 0, kStr, 5, kA, 100) == 4 && Units(kA, u"\uFFFD(\uFFFD\uFFFD"));
  CHECK(!ToWide(kCodePageUtf8, 8, kStr, 5, kA, 100) && Error() == 1113);
  Narrow(kStr, "a\xE9");
  CHECK(ToWide(kCodePageAnsi, 1, kStr, 2, kA, 2) == 2 && Units(kA, u"a\u00E9"));
  CHECK(!ToWide(kCodePageUtf8, 1, kStr, 2, kA, 2) && Error() == 1004);
  CHECK(!ToWide(kCodePageAnsi, 2, kStr, 2, kA, 2) && Error() == 1004);
  CHECK(!ToWide(1200, 0, kStr, 2, kA, 2) && Error() == 87);
  CHECK(!ToWide(kCodePageAnsi, 0, kStr, 0, kA, 2) && Error() == 87);
  CHECK(!ToWide(kCodePageAnsi, 0, 0, 2, kA, 2) && Error() == 87);
  CHECK(!ToWide(kCodePageAnsi, 0, kStr, 2, 0, 2) && Error() == 122);
  CHECK(!ToWide(kCodePageAnsi, 0, kStr, 2, kStr, 2) && Error() == 87);

  Clear();
  Wide(kStr, utf16);
  CHECK(ToBytes(kCodePageUtf8, 0, kStr, uint32_t(-1), 0, 0) == 11 && Error() == kSentinel);
  CHECK(ToBytes(kCodePageUtf8, 0x80, kStr, uint32_t(-1), kA, 11) == 11 && Bytes(kA, utf8) && !g.Load8(kA + 10) &&
        Filled(kA + 11, 8));
  Clear();
  Wide(kStr, utf16);
  CHECK(!ToBytes(kCodePageUtf8, 0, kStr, 5, kB, 5) && Error() == 122 && Bytes(kB, "A\xC3\xA9") && Filled(kB + 3, 8));
  Wide(kStr, u"\xD800x");
  CHECK(ToBytes(kCodePageUtf8, 0, kStr, 2, kA, 16) == 4 && Bytes(kA, "\xEF\xBF\xBDx"));
  CHECK(!ToBytes(kCodePageUtf8, 0x80, kStr, 2, kA, 16) && Error() == 1113);
  Clear();
  Wide(kStr, u"a\u20AC\u00E9");
  CHECK(ToBytes(kCodePageAnsi, 0, kStr, 3, kA, 3, 0, kOut) == 3 && Bytes(kA, "a?\xE9") && g.Load32(kOut) == 1);
  Narrow(kB, "*");
  CHECK(ToBytes(kCodePageAnsi, 0x400, kStr, 3, kA, 3, kB) == 3 && Bytes(kA, "a*\xE9"));
  CHECK(ToBytes(kCodePageAnsi, 0, kStr, 3, 0, 0, 0, kOut) == 3 && g.Load32(kOut) == 1);
  CHECK(ToBytes(kCodePageAnsi, 0, kStr, 1, kA, 8, 0, kOut) == 1 && g.Load32(kOut) == 0);
  CHECK(!ToBytes(kCodePageAnsi, 0, kStr, 3, kA, 2) && Error() == 122);
  CHECK(!ToBytes(kCodePageUtf8, 0, kStr, 3, kA, 16, kB) && Error() == 87);
  CHECK(!ToBytes(kCodePageUtf8, 0, kStr, 3, kA, 16, 0, kOut) && Error() == 87);
  CHECK(!ToBytes(kCodePageUtf8, 1, kStr, 3, kA, 16) && Error() == 1004);
  CHECK(!ToBytes(437, 0, kStr, 3, kA, 16) && Error() == 87);
  CHECK(!ToBytes(kCodePageAnsi, 0, kStr, 0, kA, 16) && Error() == 87);
}

struct List : ArgumentSource {
  std::vector<uint64_t> values;
  size_t next = 0;
  explicit List(std::vector<uint64_t> v) : values(std::move(v)) {}
  uint64_t Next64() override { return next < values.size() ? values[next++] : 0; }
};

std::string Print(const std::string& format, std::vector<uint64_t> values) {
  Clear();
  Narrow(kFmt, format);
  List args(std::move(values));
  const uint32_t n = Win32Wsprintf(G(), kA, kFmt, args, false);
  CHECK(!G().Load8(kA + n) && Filled(kA + n + 1, 8));
  return std::string(reinterpret_cast<const char*>(G().host(kA)), n);
}

void Wsprintf() {
  const Guest g = G();
  Narrow(kStr, "text");
  Wide(kStr + 0x100, u"w\u00E9\u20AC");
  CHECK(Print("plain %% %q", {}) == "plain % q");
  CHECK(Print("%d %i %u", {0xFFFFFFFF, 7, 0xFFFFFFFF}) == "-1 7 4294967295");
  CHECK(Print("[%5d][%-5d][%05d]", {uint32_t(-42), uint32_t(-42), uint32_t(-42)}) == "[  -42][-42  ][-0042]");
  CHECK(Print("%x %X %#x %#X %#06x", {255, 255, 255, 255, 255}) == "ff FF 0xff 0XFF 0x00ff");
  CHECK(Print("[%.3d][%.0d][%8.3u]", {7, 0, 7}) == "[007][0][     007]");
  CHECK(Print("%hd %hu %ld %lx", {0x1FFFF, 0x1FFFF, 5, 0xAB}) == "-1 65535 5 ab");
  CHECK(Print("%I64x %I64d %Ix", {0x123456789ABCDEF0ull, uint64_t(-5), 0x1234}) == "123456789abcdef0 -5 1234");
  CHECK(Print("%I32d %I32x %Id", {uint64_t(-7), 0x1FFFFFFFFull, uint64_t(-2)}) == "-7 ffffffff -2");
  CHECK(Print("%p", {0x82001234}) == "82001234");
  CHECK(Print("%c%C[%3c]", {'a', 'b', 'c'}) == "ab[  c]");
  CHECK(Print("a%hcb%lcc", {0, 0}) == "abc");
  CHECK(Print("%s|%.2s|%6s|%-6s|", {kStr, kStr, kStr, kStr}) == "text|te|  text|text  |");
  CHECK(Print("%S %ls %hs", {kStr + 0x100, kStr + 0x100, kStr}) == "w\xE9? w\xE9? text");
  CHECK(Print("%s", {0}) == "(null)");
  CHECK(Print("x%", {}) == "x");
  Narrow(kStr, std::string(2000, 'z'));
  CHECK(Print("%s", {kStr}) == std::string(kWsprintfLimit, 'z'));
  CHECK(Print("%2000d", {1}).size() == kWsprintfLimit);

  Clear();
  Wide(kFmt, u"%s=%d %S %c");
  Wide(kStr, u"k\u20AC");
  Narrow(kStr + 0x100, "n");
  List args({kStr, 12, kStr + 0x100, 0x20AC});
  CHECK(Win32Wsprintf(g, kA, kFmt, args, true) == 9 && Units(kA, u"k\u20AC=12 n \u20AC") && !g.Load16(kA + 18) &&
        Filled(kA + 20, 8));
  Clear();
  List none({});
  CHECK(!Win32Wsprintf(g, 0, kFmt, none, false) && !Win32Wsprintf(g, kA, 0, none, false) && Filled(kA, 8));
}

void Counting() {
  const Guest g = G();
  Clear();
  Narrow(kFmt, "%d-%s");
  Narrow(kStr, "abc");
  List args({123, kStr});
  CHECK(Scprintf(g, kFmt, args, false) == 7);
  Wide(kFmt, u"%5.1f|");
  const double value = 2.25;
  uint64_t bits;
  std::memcpy(&bits, &value, 8);
  List number({bits});
  CHECK(Scprintf(g, kFmt, number, true) == 6);
  CHECK(Scprintf(g, 0, args, false) == -1 && Scprintf(g, 0, args, true) == -1);
  Narrow(kFmt, "%d%d");
  g.Store64(kArgs, 10);
  g.Store64(kArgs + 8, 2000);
  ArrayArguments list(g, kArgs);
  CHECK(Scprintf(g, kFmt, list, false) == 6);
}

void Pointers() {
  const Guest g = G();
  Memory().Reset({{0x48000000, 0x100000, 0x1000, false}, {0x49000000, 0x400000, 0x10000, false}});
  g.Store32(kOut, 0);
  g.Store32(kOut + 4, 0x3000);
  CHECK(Memory().AllocateVirtual(g, kOut, kOut + 4, kMemReserve | kMemCommit, kPageReadWrite, 0) == 0);
  const uint32_t rw = g.Load32(kOut);
  const uint32_t size = g.Load32(kOut + 4);
  CHECK(Win32IsBadPtr(g, rw, 0x3000, false) == 0u && Win32IsBadPtr(g, rw, 0x3000, true) == 0u && Win32IsBadPtr(g, rw + 1, 0x2FFF, true) == 0u);
  CHECK(size >= 0x3000 && Win32IsBadPtr(g, rw, size + 1, false) == 1 && Win32IsBadPtr(g, rw + size, 1, true) == 1);
  CHECK(Win32IsBadPtr(g, 0, 0, true) == 0u && Win32IsBadPtr(g, 0, 1, false) == 1);
  CHECK(Win32IsBadPtr(g, 0xFFFFFFF0u, 0x20, false) == 1);
  Memory().SetProtect(rw + 0x1000, 0x1000, kPageReadOnly);
  CHECK(Win32IsBadPtr(g, rw, 0x3000, false) == 0u && Win32IsBadPtr(g, rw, 0x3000, true) == 1 && Win32IsBadPtr(g, rw, 0x1000, true) == 0u);
  Memory().SetProtect(rw + 0x2000, 0x1000, kPageNoAccess);
  CHECK(Win32IsBadPtr(g, rw + 0x2000, 4, false) == 1 && Win32IsBadPtr(g, rw, 0x3000, false) == 1);
  g.Store32(kOut, 0);
  g.Store32(kOut + 4, 0x30000);
  CHECK(Memory().AllocateVirtual(g, kOut, kOut + 4, kMemReserve | kMemCommit | kMemLargePages, kPageReadWrite, 0) == 0);
  const uint32_t large = g.Load32(kOut);
  CHECK(Win32IsBadPtr(g, large + 0x8000, 0x28000, true) == 0u && Win32IsBadPtr(g, large + 0x8000, 0x28001, true) == 1);

  // The title's image: all of it readable, its writable sections writable. Elsewhere unmanaged: no answer, one line.
  constexpr uint32_t kHeader = 0x1000, kImage = 0x20000;
  const auto little32 = [&](uint32_t at, uint32_t value) { g.Store32(at, __builtin_bswap32(value)); };
  const uint32_t header = XamState().title().xex_header;
  XamState().title().xex_header = kHeader;
  g.Store32(kHeader + 0x10, 0x100);
  g.Store32(kHeader + 0x100 + 4, 0x4000), g.Store32(kHeader + 0x100 + 0x110, kImage);
  std::memset(g.host(kImage), 0, 0x4000);
  little32(kImage + 0x3C, 0x80);
  little32(kImage + 0x80, 0x00004550);
  g.Store16(kImage + 0x86, __builtin_bswap16(2));
  g.Store16(kImage + 0x94, __builtin_bswap16(0xE0));
  const uint32_t sections = kImage + 0x80 + 24 + 0xE0;
  little32(sections + 8, 0x1000), little32(sections + 12, 0x1000), little32(sections + 36, 0x60000020);
  little32(sections + 48, 0x1000), little32(sections + 52, 0x2000), little32(sections + 76, 0xC0000040);
  CHECK(Win32IsBadPtr(g, kImage, 0x4000, false) == 0u && Win32IsBadPtr(g, kImage + 0x2000, 0x1000, true) == 0u);
  CHECK(Win32IsBadPtr(g, kImage + 0x1000, 4, true) == 1 && Win32IsBadPtr(g, kImage + 0x2FFF, 2, true) == 1);
  CHECK(!Win32IsBadPtr(g, kImage + 0x4000, 4, false).has_value());
  little32(kImage + 0x80, 0);
  CHECK(!Win32IsBadPtr(g, kImage, 4, true).has_value() && Win32IsBadPtr(g, kImage, 4, false) == 0u);
  XamState().title().xex_header = 0;
  CHECK(!Win32IsBadPtr(g, 0x82000000, 4, false).has_value());
  XamState().title().xex_header = header;
  std::vector<std::string> lines;
  xmsg::SetLog([&](const std::string& line) { lines.push_back(line); });
  for (int i = 0; i < 2; ++i) CHECK(!Win32IsBadPtr(g, 0x70000000, 4, false).has_value());
  CHECK(lines.size() == 1);
  xmsg::SetLog(nullptr);
}

void Local() {
  const Guest g = G();
  Memory().Reset({{0x48000000, 0x1000000, 0x1000, false}});
  Pool().Reset();
  SetWin32LastError(g, kThread, kSentinel);
  for (const uint32_t size : {0u, 1u, 100u, 2000u, 5000u, 70000u}) {
    const uint32_t block = Win32LocalAlloc(g, kThread, 0x40, size);
    CHECK(block && !(block & 15));
    for (uint32_t i = 0; i < size; ++i) CHECK(!g.Load8(block + i));
    if (size) std::memset(g.host(block), 0x5A, size);
    CHECK(Win32LocalFree(g, kThread, block) == 0);
  }
  CHECK(Error() == kSentinel);
  const PoolAllocator::Stats before = Pool().stats();
  CHECK(before.small_in_use == 0 && before.double_frees == 0);
  CHECK(!Win32LocalAlloc(g, kThread, 0x42, 16) && Error() == 50);
  CHECK(!Win32LocalAlloc(g, kThread, 0, 0x7FFF0000) && Error() == 8);
  CHECK(Win32LocalFree(g, kThread, 0) == 0);
  const uint32_t block = Win32LocalAlloc(g, kThread, 0, 32);
  CHECK(Win32LocalFree(g, kThread, block + 16) == block + 16 && Error() == 6);
  CHECK(Win32LocalFree(g, kThread, block) == 0);
  CHECK(Win32LocalFree(g, kThread, block) == block && Error() == 6);
  const uint32_t pool = Pool().Allocate(g, 32);
  CHECK(Win32LocalFree(g, kThread, pool) == pool);
  Pool().Free(g, pool);
  CHECK(Win32LocalFree(g, kThread, 0x12345) == 0x12345);
  const uint32_t large = Win32LocalAlloc(g, kThread, 0, 0x3000);
  CHECK(Win32LocalFree(g, kThread, large + 0x1000) == large + 0x1000 && Error() == 6);
  CHECK(Win32LocalFree(g, kThread, large) == 0);
  CHECK(Pool().stats().small_in_use == 0);
}

void LocalTime() {
  const Guest g = G();
  Clear();
  CHECK(LocalTimeOffset(SystemTime()) == 0);  // the console's settings as they start: UTC
  Console().time_zone[0] = 300, Console().time_zone[5] = uint32_t(-30);
  const int64_t offset = LocalTimeOffset(SystemTime());
  CHECK(offset == -300 * 600'000'000ll);  // no dates: the bias alone
  g.Store64(kA, 133000000000000000ull);
  CHECK(Win32FileTimeToLocalFileTime(g, kThread, kA, kB) == 1 && g.Load64(kB) == 133000000000000000ull + offset &&
        Filled(kB + 8, 8) && Error() == kSentinel);
  CHECK(!Win32FileTimeToLocalFileTime(g, kThread, 0, kB) && Error() == 87);
  CHECK(!Win32FileTimeToLocalFileTime(g, kThread, kA, 0));
  g.Store64(kA, 0x8000000000000000ull);
  CHECK(!Win32FileTimeToLocalFileTime(g, kThread, kA, kB) && Error() == 87);
  Clear();
  const uint64_t before = SystemTime() + offset;
  Win32GetLocalTime(g, kA);
  Win32GetLocalTime(g, 0);
  const std::chrono::sys_time<std::chrono::milliseconds> expected{
      std::chrono::milliseconds((int64_t(before) - 116444736000000000ll) / 10000)};
  const auto day = std::chrono::floor<std::chrono::days>(expected);
  const std::chrono::year_month_day date{day};
  const std::chrono::hh_mm_ss time{expected - day};
  CHECK(g.Load16(kA) == int(date.year()) && g.Load16(kA + 2) == unsigned(date.month()) &&
        g.Load16(kA + 6) == unsigned(date.day()) && g.Load16(kA + 8) == time.hours().count() &&
        g.Load16(kA + 10) == time.minutes().count() && g.Load16(kA + 14) < 1000 && Filled(kA + 16, 8));
  Console().time_zone[0] = Console().time_zone[5] = 0;
}

// The daylight saving FileTimeToLocalFileTime applies is today's; XamFormatTimeString's, that of the time shown.
void LocalTimeSeason() {
  const Guest g = G();
  Clear();
  const uint32_t zone[7] = {uint32_t(-60), 0, 0, 0x0A050003, 0x03050002, 0, uint32_t(-60)};
  std::memcpy(Console().time_zone, zone, sizeof zone);
  const uint64_t noon[2] = {134129520000000000ull, 134285904000000000ull};  // 15 January and 15 July 2026, 12:00 UTC
  uint64_t added[2];
  uint16_t hours[2];
  for (int i = 0; i < 2; ++i) {
    g.Store64(kA, noon[i]);
    CHECK(Win32FileTimeToLocalFileTime(g, kThread, kA, kB) == 1);
    added[i] = g.Load64(kB) - noon[i];
    XamFormatTimeString(g, noon[i], kB, 16);
    hours[i] = uint16_t((g.Load16(kB) - '0') * 10 + (g.Load16(kB + 2) - '0'));
  }
  CHECK(added[0] == added[1] && added[0] == uint64_t(LocalTimeOffset(SystemTime())));
  CHECK(hours[0] == 13 && hours[1] == 14);
  std::memset(Console().time_zone, 0, sizeof zone);
}

void Uniform() {
  const Guest g = G();
  Clear();
  for (const uint32_t seed : {0u, 1u, 12345u, 0x7FFFFFFFu, 0xFFFFFFFFu}) {
    g.Store32(kA, seed);
    const uint32_t expected = uint32_t((uint64_t(seed) * 2147483629u + 2147483587u) % 2147483647u);
    CHECK(RtlUniform(g, kA) == expected && g.Load32(kA) == expected && Filled(kA + 4, 8));
  }
  // Wine's ntdll test vectors (dlls/ntdll/tests/rtl.c, test_RtlUniform).
  for (const auto& [seed, expected] : {std::pair<uint32_t, uint32_t>{0, 0x7FFFFFC3}, {0x80000000u, 0x7FFFFFB1},
                                       {0x7FFFFFFF, 0x7FFFFFC3}}) {
    g.Store32(kA, seed);
    CHECK(RtlUniform(g, kA) == expected && g.Load32(kA) == expected);
  }
}

void Mutants() {
  const Guest g = G();
  Clear();
  KeInitializeMutant(g, kA, 0, kThread);
  CHECK(g.Load8(kA) == kMutant && g.Load32(kA + 4) == 1 && !g.Load32(kA + kMutantOwner) && !g.Load8(kA + 28) &&
        Filled(kA + kMutantSize, 8));
  KeInitializeMutant(g, kA, 1, kThread);
  CHECK(g.Load32(kA + 4) == 0 && g.Load32(kA + kMutantOwner) == kThread);
  CHECK(KeReleaseMutant(g, kA, 0, kOtherThread) == 0 && g.Load32(kA + 4) == 0 &&
        g.Load32(kA + kMutantOwner) == kThread);
  g.Store32(kA + 4, uint32_t(-1));
  CHECK(KeReleaseMutant(g, kA, 0, kThread) == uint32_t(-1) && g.Load32(kA + 4) == 0 &&
        g.Load32(kA + kMutantOwner) == kThread);
  CHECK(KeReleaseMutant(g, kA, 0, kThread) == 0 && g.Load32(kA + 4) == 1 && !g.Load32(kA + kMutantOwner));
  KeInitializeMutant(g, kA, 1, kThread);
  g.Store32(kA + 4, uint32_t(-2));
  CHECK(KeReleaseMutant(g, kA, 1, kOtherThread) == uint32_t(-2) && g.Load32(kA + 4) == 1 &&
        !g.Load32(kA + kMutantOwner) && g.Load8(kA + kMutantAbandoned) == 1);
}

void TimersAndPorts() {
  const Guest g = G();
  Clear();
  CHECK(Objects().CreateTimer(g, kOut, 0, 0) == 0);
  const uint32_t handle = g.Load32(kOut), timer = Objects().Lookup(handle);
  CHECK(KeCancelTimer(g, timer) == 0);
  Objects().SetTimer(g, timer, -600'000'000ll, 0);
  CHECK(NtQueryTimer(g, handle, kA) == 0);
  const int64_t left = int64_t(g.Load64(kA));
  CHECK(left > 500'000'000 && left <= 600'000'000 && g.Load8(kA + 8) == 0 && Filled(kA + 9, 7));
  CHECK(KeCancelTimer(g, timer) == 1 && KeCancelTimer(g, timer) == 0);
  Objects().SetTimer(g, timer, -1, 0);
  KeStallExecutionProcessor(2000);
  CHECK(NtQueryTimer(g, handle, kA) == 0 && int64_t(g.Load64(kA)) <= 0 && g.Load8(kA + 8) == 1);
  CHECK(NtQueryTimer(g, 0x1234, kA) == kStatusInvalidHandle && NtQueryTimer(g, handle, 0) == 0xC0000005);

  CHECK(Objects().CreateIoCompletion(g, kOut) == 0);
  const uint32_t port = g.Load32(kOut);
  CHECK(NtQueryTimer(g, port, kA) == 0xC0000024);
  Clear();
  CHECK(Objects().QueryIoCompletion(g, port, kA) == 0 && g.Load32(kA) == 0 && Filled(kA + 4, 8));
  CHECK(Objects().SetIoCompletion(g, port, 1, 2, 0, 4) == 0 && Objects().SetIoCompletion(g, port, 5, 6, 0, 8) == 0);
  CHECK(Objects().QueryIoCompletion(g, port, kA) == 0 && g.Load32(kA) == 2);
  CHECK(Objects().QueryIoCompletion(g, handle, kA) == 0xC0000024);
  CHECK(Objects().QueryIoCompletion(g, 0x1234, kA) == kStatusInvalidHandle);
  CHECK(Objects().QueryIoCompletion(g, port, 0) == 0xC0000005);
  CHECK(Objects().Close(port) == 0 && Objects().Close(handle) == 0);
}

void Stalls() {
  const auto start = std::chrono::steady_clock::now();
  KeStallExecutionProcessor(0);
  KeStallExecutionProcessor(3000);
  CHECK(std::chrono::steady_clock::now() - start >= std::chrono::microseconds(3000));
}

// The calls that do not format through format.h take no host heap once warm.
void Allocations() {
  const Guest g = G();
  Memory().Reset({{0x48000000, 0x1000000, 0x1000, false}});
  Pool().Reset();
  Clear();
  Narrow(kStr, "hello");
  Narrow(kFmt, "%s %d");
  Wide(kStr + 0x100, u"hello");
  g.Store32(kOut, 1);
  KeInitializeMutant(g, kB, 1, kThread);
  Win32LocalFree(g, kThread, Win32LocalAlloc(g, kThread, 0, 32));
  LocalTimeOffset(SystemTime());
  List args({kStr, 5});
  const AllocCounts before = ThreadAllocations();
  for (int i = 0; i < 100; ++i) {
    ToWide(kCodePageUtf8, 0, kStr, uint32_t(-1), kA, 64);
    ToBytes(kCodePageUtf8, 0, kStr + 0x100, uint32_t(-1), kA, 64);
    args.next = 0;
    Win32Wsprintf(g, kA, kFmt, args, false);
    Win32LocalFree(g, kThread, Win32LocalAlloc(g, kThread, 0, 32));
    g.Store64(kA, 133000000000000000ull);
    Win32FileTimeToLocalFileTime(g, kThread, kA, kB + 0x100);
    Win32GetLocalTime(g, kA);
    RtlUniform(g, kOut);
    KeInitializeMutant(g, kB, 1, kThread);
    KeReleaseMutant(g, kB, 0, kThread);
    KeStallExecutionProcessor(1);
  }
  const AllocCounts spent = ThreadAllocations() - before;
  CHECK(spent.count == 0);
}

}  // namespace

int main() {
  const Guest g = G();
  Objects().SetKernelHeap(kHeap, 0x100000);
  Objects().SetGuest(g);
  Objects().Reset();
  CodePages();
  Wsprintf();
  Counting();
  Pointers();
  Local();
  LocalTime();
  LocalTimeSeason();
  Uniform();
  Mutants();
  TimersAndPorts();
  Stalls();
  Allocations();
  std::printf("sys_misc_calls_tests: %d failure(s)\n", g_failures);
  return g_failures ? 1 : 0;
}
