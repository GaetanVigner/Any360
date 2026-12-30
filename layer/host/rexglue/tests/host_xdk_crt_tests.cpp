// The C runtime's handlers (any360/host/xdk_natives.h) as a title calls them: each run on a guest arena through its
// registers, every byte of the arena compared with what the function leaves (the reference model's writes, the
// registers its __savegprlr_N keeps, the return address, its frame's back chain) and the registers it returns. A call
// the native declines, and with any360_xdk_unchecked off every call of a function whose in-game check is pending
// (not _wcsicmp, the character classes or strtol), runs the title's own function (a stand-in here)
// with nothing written. strtol's builds read their arguments from the registers or constants the recognizer gives.
// Run: host_xdk_crt_tests
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <xmmintrin.h>

#include "any360/host/xdk_natives.h"
#include "any360/xdk/crt_math_reference.h"
#include "any360/xdk/crt_reference.h"

namespace {

int g_failures = 0;
long g_checks = 0;
// The case a check belongs to, printed with its failure when set.
const char* g_case = nullptr;
#define CHECK(condition)                                          \
  do {                                                            \
    ++g_checks;                                                   \
    if (!(condition)) {                                           \
      if (g_failures < 20) {                                      \
        std::printf("FAILED line %d%s%s%s: %s\n", __LINE__, g_case ? " (" : "", g_case ? g_case : "", \
                    g_case ? ")" : "", #condition);               \
      }                                                           \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

using namespace any360::host::rexglue::xdk;
namespace ax = any360::xdk;

constexpr uint32_t kArena = 0x40000000u, kSize = 0x10000u;
constexpr uint32_t kLocalePointer = kArena + 0x100, kInfo = kArena + 0x200, kTable = kArena + 0x400;
constexpr uint32_t kMultibytePointer = kArena + 0x104, kMultibyteInfo = kArena + 0x700;
constexpr uint32_t kStrings = kArena + 0x1000, kEnd = kArena + 0x3000, kStack = kArena + 0x8000;
constexpr uint64_t kSentinel = 0xD15EA5EDull;
std::vector<uint8_t> g_arena(kSize);
int g_original_calls = 0;

void Original(PPCContext& ctx, uint8_t*) {
  ++g_original_calls;
  ctx.r3.u64 = kSentinel;
}

uint8_t* At(uint32_t address) { return g_arena.data() + (address - kArena); }
void Put32(std::vector<uint8_t>& m, uint32_t address, uint32_t v) {
  for (int i = 0; i < 4; ++i) m[address - kArena + i] = uint8_t(v >> (24 - 8 * i));
}
void Put64(std::vector<uint8_t>& m, uint32_t address, uint64_t v) {
  for (int i = 0; i < 8; ++i) m[address - kArena + i] = uint8_t(v >> (56 - 8 * i));
}
uint32_t Get32(uint32_t address) {
  const uint8_t* p = At(address);
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
uint64_t Get64(uint32_t address) { return uint64_t(Get32(address)) << 32 | Get32(address + 4); }

uint16_t CClass(int c) {
  uint16_t v = 0;
  if (c >= '0' && c <= '9') v |= 4 | 0x80;
  if (c >= 'A' && c <= 'Z') v |= 1 | 0x100;
  if (c >= 'a' && c <= 'z') v |= 2 | 0x100;
  if ((c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f')) v |= 0x80;
  if (c == ' ' || (c >= 9 && c <= 13)) v |= 8;
  if (c < 32 || c == 127) v |= 0x20;
  if (c > 32 && c < 127 && !(v & 0x107)) v |= 0x10;
  if (c == ' ') v |= 0x40;
  return v;
}

void Locale() {
  std::fill(g_arena.begin(), g_arena.end(), uint8_t(0xA5));
  Put32(g_arena, kLocalePointer, kInfo);
  Put32(g_arena, kInfo + 172, 1);
  Put32(g_arena, kInfo + 200, kTable);
  Put32(g_arena, kMultibytePointer, kMultibyteInfo);
  Put32(g_arena, kMultibyteInfo + 172, 2);
  Put32(g_arena, kMultibyteInfo + 200, kTable);
  for (int c = 0; c < 256; ++c) {
    At(kTable + 2 * c)[0] = uint8_t(CClass(c) >> 8);
    At(kTable + 2 * c)[1] = uint8_t(CClass(c));
  }
}

void SetRegister(PPCContext& ctx, int reg, uint32_t value) {
  switch (reg) {
    case 3: ctx.r3.u64 = value; break;
    case 4: ctx.r4.u64 = value; break;
    case 5: ctx.r5.u64 = value; break;
    case 6: ctx.r6.u64 = value; break;
    case 7: ctx.r7.u64 = value; break;
    default: break;
  }
}

PPCContext Entry(std::mt19937_64& rng) {
  PPCContext ctx{};
  for (uint64_t* r : {&ctx.r3.u64, &ctx.r4.u64, &ctx.r5.u64, &ctx.r6.u64, &ctx.r7.u64, &ctx.r8.u64, &ctx.r22.u64,
                      &ctx.r23.u64, &ctx.r24.u64, &ctx.r25.u64, &ctx.r26.u64, &ctx.r27.u64, &ctx.r28.u64,
                      &ctx.r29.u64, &ctx.r30.u64, &ctx.r31.u64}) {
    *r = rng();
  }
  ctx.r1.u64 = kStack;
  ctx.lr = uint32_t(rng()) | 0x82000000u;
  ctx.fpscr.csr = _mm_getcsr();
  return ctx;
}

// What __savegprlr_<first> and stwu r1,-frame(r1) leave below r1.
void ExpectFrame(std::vector<uint8_t>& m, const PPCContext& ctx, uint32_t first, uint32_t frame) {
  const uint64_t gpr[10] = {ctx.r22.u64, ctx.r23.u64, ctx.r24.u64, ctx.r25.u64, ctx.r26.u64,
                            ctx.r27.u64, ctx.r28.u64, ctx.r29.u64, ctx.r30.u64, ctx.r31.u64};
  for (uint32_t n = first; n < 32; ++n) Put64(m, kStack - 8 * (33 - n), gpr[n - 22]);
  Put32(m, kStack - 8, uint32_t(ctx.lr));
  Put32(m, kStack - frame, kStack);
}

struct ParseCase {
  CrtParseBuild build;
  int string, end, base, flags;  // the registers each argument is in, -1 for the build's constant
};

void Parses() {
  std::mt19937_64 rng(0x5EED);
  const char* fixed[] = {"0", "123", "  -42x", "+7", "0x1F", "0X", "0x", "017", "08", "z", "Zz", "-2147483648",
                         "2147483648", "4294967295", "4294967296", "-1", "\t\n\v 99", "", "9223372036854775807",
                         "9223372036854775808", "18446744073709551615", "18446744073709551616", "-0x8000000000000000",
                         "  +", "--1", "1\xFF", "\xB2"};
  const ParseCase cases[] = {
      {{kLocalePointer, false, 4, 5, 6, 7, 0, 0, 23}, 4, 5, 6, 7},     // the core
      {{kLocalePointer, false, 3, 4, 5, 6, 0, 0, 23}, 3, 4, 5, 6},     // another build's core
      {{kLocalePointer, false, 3, -1, -1, -1, 10, 0, 23}, 3, -1, -1, -1},  // atoi
      {{kLocalePointer, false, 3, 4, 5, -1, 0, 1, 23}, 3, 4, 5, -1},   // strtoul
      {{kLocalePointer, true, 4, 5, 6, 7, 0, 0, 24}, 4, 5, 6, 7},      // _strtoi64's core
      {{kLocalePointer, true, 3, -1, -1, -1, 10, 0, 24}, 3, -1, -1, -1},   // _atoi64
      {{kLocalePointer, true, 3, 4, 5, -1, 0, 1, 24}, 3, 4, 5, -1},    // _strtoui64
      {{kMultibytePointer, false, 3, 4, 5, -1, 0, 0, 23}, 3, 4, 5, -1},  // a multibyte locale: declined
  };
  const uint32_t bases[] = {0, 2, 8, 10, 16, 36, 1, 37};
  int taken = 0, declined = 0;
  for (int round = 0; round < 6000; ++round) {
    for (const ParseCase& pc : cases) {
      Locale();
      std::string text;
      if (round < int(std::size(fixed))) {
        text = fixed[round];
      } else {
        const char alphabet[] = " \t+-0123456789abcxyzABXZ\x80\xFF";
        const int length = int(rng() % 24);
        for (int i = 0; i < length; ++i) text += alphabet[rng() % (sizeof(alphabet) - 1)];
      }
      std::memcpy(At(kStrings), text.c_str(), text.size() + 1);
      PPCContext ctx = Entry(rng);
      const uint32_t base = pc.base < 0 ? pc.build.base : bases[rng() % std::size(bases)];
      const uint32_t flags = pc.flags < 0 ? pc.build.flags : uint32_t(rng() % 3);
      const uint32_t end = pc.end < 0 ? 0 : (rng() % 4 ? kEnd : 0);
      SetRegister(ctx, pc.string, kStrings);
      SetRegister(ctx, pc.end, end);
      SetRegister(ctx, pc.base, base);
      SetRegister(ctx, pc.flags, flags);
      const PPCContext entry = ctx;

      std::vector<uint8_t> expected = g_arena;
      ax::Memory reference_memory{expected.data() - kArena, 0};
      const ax::reference::StrtolResult r =
          pc.build.wide64 ? ax::reference::Strtoi64(reference_memory, pc.build.locale_pointer, kStrings, end, base, flags)
                          : ax::reference::Strtol(reference_memory, pc.build.locale_pointer, kStrings, end, base, flags);
      const bool takes = crt::Takes(pc.build.wide64 ? Function::kStrtoi64 : Function::kStrtol, ctx, &pc.build);

      g_original_calls = 0;
      std::vector<uint8_t> before = g_arena;
      CrtParseNative(ctx, g_memory.base, &Original, &pc.build);
      const bool done = r.path == ax::reference::StrtolResult::kDone && flags <= 1;
      CHECK(takes == done);
      CHECK(g_original_calls == (done ? 0 : 1));
      if (done) {
        ++taken;
        ExpectFrame(expected, entry, pc.build.save_first, 160);
        CHECK(g_arena == expected);
        CHECK(ctx.r3.u64 == r.r3);
        CHECK(ctx.r12.u64 == uint32_t(entry.lr));
        CHECK(ctx.r1.u64 == entry.r1.u64 && ctx.r31.u64 == entry.r31.u64 && ctx.r23.u64 == entry.r23.u64);
      } else {
        ++declined;
        CHECK(g_arena == before);
        CHECK(ctx.r3.u64 == kSentinel);
      }
    }
  }
  std::printf("  parsers: %d taken, %d handed to the original\n", taken, declined);
}

void Switch() {
  std::mt19937_64 rng(7);
  Locale();
  std::memcpy(At(kStrings), "123", 4);
  const CrtParseBuild atoi{kLocalePointer, false, 3, -1, -1, -1, 10, 0, 23};
  const CrtParseBuild atoi64{kLocalePointer, true, 3, -1, -1, -1, 10, 0, 23};
  const ax::CrtCtypeBuild isdigit{kInfo, 4};
  g_unchecked = false;
  for (Mode mode : {Mode::kNative, Mode::kOriginal}) {
    g_mode = mode;
    const bool native = mode == Mode::kNative;
    const std::vector<uint8_t> before = g_arena;
    g_original_calls = 0;
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = kStrings;
    CrtParseNative(ctx, g_memory.base, &Original, &atoi);
    if (native) CHECK(ctx.r3.u64 == 123);
    ctx = Entry(rng);
    ctx.r3.u64 = '5';
    const std::vector<uint8_t> after_checked = g_arena;
    CrtCtypeNative(ctx, g_memory.base, &Original, &isdigit);
    ctx.r3.u64 = kStrings;
    ctx.r4.u64 = 0;
    CrtStrchr(ctx, g_memory.base, &Original);
    ctx.r3.u64 = 0;
    ctx.r4.u64 = kStrings;
    ctx.r5.u64 = 1;
    CrtMbtowc(ctx, g_memory.base, &Original);
    ctx.r3.u64 = kStrings;
    CrtParseNative(ctx, g_memory.base, &Original, &atoi64);
    ctx.f1.f64 = 2.5;
    CrtFloorNative(ctx, g_memory.base, &Original);
    CHECK(g_original_calls == (native ? 2 : 6));
    CHECK(g_arena == after_checked);
    CHECK(ctx.f1.f64 == (native ? 2.0 : 2.5));
    if (!native) CHECK(g_arena == before);
  }
  g_mode = Mode::kNative;
  g_unchecked = true;
}

void Ctypes() {
  std::mt19937_64 rng(11);
  Locale();
  for (uint32_t mask : {4u, 8u, 0x80u, 0x103u, 0x107u, 0x10u, 0x20u, 0x40u}) {
    const ax::CrtCtypeBuild build{kInfo, mask};
    for (uint32_t c = 0; c < 0x1000; ++c) {
      g_original_calls = 0;
      PPCContext ctx = Entry(rng);
      ctx.r3.u64 = (rng() & ~0xFFFFFFFFull) | c;
      const std::vector<uint8_t> before = g_arena;
      CHECK(crt::Takes(Function::kCtype, ctx, &build));
      CrtCtypeNative(ctx, g_memory.base, &Original, &build);
      CHECK(g_original_calls == 0);
      CHECK(ctx.r3.u64 == ax::reference::Ctype(ax::Memory{g_arena.data() - kArena, 0}, kInfo, mask, c));
      CHECK(g_arena == before);
    }
  }
  // A table word in the GPU's register window: the title's own code.
  Put32(g_arena, kInfo + 200, 0x7F000000u);
  const ax::CrtCtypeBuild build{kInfo, 4};
  PPCContext ctx = Entry(rng);
  ctx.r3.u64 = '1';
  g_original_calls = 0;
  CHECK(!crt::Takes(Function::kCtype, ctx, &build));
  CrtCtypeNative(ctx, g_memory.base, &Original, &build);
  CHECK(g_original_calls == 1 && ctx.r3.u64 == kSentinel);
}

void Floats() {
  std::mt19937_64 rng(13);
  Locale();
  const double specials[] = {0.0, -0.0, 0.5, -0.5, 1.5, -1.5, 2.0, 1e300, -1e300, 4503599627370495.5,
                             std::numeric_limits<double>::denorm_min(), -std::numeric_limits<double>::denorm_min(),
                             std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
  for (int i = 0; i < 20000; ++i) {
    const double x = i < int(std::size(specials)) ? specials[i] : std::bit_cast<double>(rng());
    if (std::isnan(x)) continue;
    PPCContext ctx = Entry(rng);
    ctx.f1.f64 = x;
    CrtFloorNative(ctx, g_memory.base, &Original);
    CHECK(ctx.f1.u64 == ax::CrtFloor(std::bit_cast<uint64_t>(x)) && ctx.f1.f64 == std::floor(x));
    ctx.f1.f64 = x;
    CrtCeilNative(ctx, g_memory.base, &Original);
    CHECK(ctx.f1.u64 == ax::CrtCeil(std::bit_cast<uint64_t>(x)) && ctx.f1.f64 == std::ceil(x));
  }
  for (int i = 0; i < 20000; ++i) {
    const uint64_t v = i == 0 ? 0 : i == 1 ? ~0ull : rng() >> (rng() % 64);
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = v;
    std::vector<uint8_t> expected = g_arena;
    CrtUint64ToDoubleNative(ctx, g_memory.base, &Original);
    const uint32_t shift = v ? uint32_t(__builtin_clzll(v)) : 64;
    const uint64_t want = v ? (((v << shift) >> 11) & 0xFFFFFFFFFFFFFull) | uint64_t(1086 - shift) << 52 : 0;
    Put64(expected, kStack - 8, want);
    CHECK(ctx.f1.u64 == want && ctx.r3.u64 == want);
    CHECK(ctx.r5.u64 == (v ? 1086 - shift : 64));
    CHECK(g_arena == expected);
    if (v >> 53 == 0) CHECK(std::bit_cast<double>(want) == double(v));
  }
}

void Copies() {
  std::mt19937_64 rng(17);
  const uint32_t dest = kArena + 0x4000, source = kArena + 0x4100;
  for (int i = 0; i < 4000; ++i) {
    Locale();
    for (uint32_t k = 0; k < 0x300; ++k) At(dest + k)[0] = uint8_t(rng());
    const bool move = i & 1;
    const uint32_t count = uint32_t(rng() % 0x80);
    const uint32_t from = move ? dest + uint32_t(rng() % 0x100) : source;
    const uint32_t size = rng() % 8 ? count + uint32_t(rng() % 4) : count - (count ? 1 : 0);
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = dest;
    ctx.r4.u64 = size;
    ctx.r5.u64 = from;
    ctx.r6.u64 = count;
    const PPCContext entry = ctx;
    const std::vector<uint8_t> before = g_arena;
    std::vector<uint8_t> moved = g_arena;
    std::memmove(moved.data() + (dest - kArena), moved.data() + (from - kArena), count);
    g_original_calls = 0;
    if (move) {
      CrtMemmoveSNative(ctx, g_memory.base, &Original);
    } else {
      CrtMemcpySNative(ctx, g_memory.base, &Original);
    }
    const bool accepted = size >= count;
    CHECK(g_original_calls == (accepted ? 0 : 1));
    if (!accepted) {
      CHECK(g_arena == before);
      continue;
    }
    CHECK(ctx.r3.u64 == 0);
    CHECK(std::memcmp(At(dest), moved.data() + (dest - kArena), 0x300) == 0);
    CHECK(Get32(kStack - 8) == uint32_t(entry.lr) && ctx.r12.u64 == uint32_t(entry.lr));
    if (move) {
      CHECK(Get64(kStack - 16) == entry.r31.u64 && Get32(kStack - 96) == kStack);
    } else {
      CHECK(Get64(kStack - 32) == entry.r29.u64 && Get64(kStack - 24) == entry.r30.u64 &&
            Get64(kStack - 16) == entry.r31.u64 && Get32(kStack - 112) == kStack);
    }
    // Nothing written outside the destination and the frames below r1.
    for (uint32_t a = kArena; a < kArena + kSize; ++a) {
      if ((a >= dest && a < dest + 0x300) || (a >= kStack - 128 && a < kStack)) continue;
      if (g_arena[a - kArena] != before[a - kArena]) {
        CHECK(false);
        break;
      }
    }
  }
  // A null destination with a count: the title's own code (it raises the invalid parameter handler).
  PPCContext ctx = Entry(rng);
  ctx.r3.u64 = 0;
  ctx.r4.u64 = 16;
  ctx.r5.u64 = source;
  ctx.r6.u64 = 4;
  g_original_calls = 0;
  CrtMemcpySNative(ctx, g_memory.base, &Original);
  ctx.r3.u64 = 0;
  CrtMemmoveSNative(ctx, g_memory.base, &Original);
  CHECK(g_original_calls == 2);
}

void Wide() {
  std::mt19937_64 rng(19);
  const uint32_t a = kArena + 0x5000, b = kArena + 0x5800;
  const auto put = [](uint32_t at, const std::u16string& s) {
    for (size_t i = 0; i <= s.size(); ++i) {
      const char16_t c = i < s.size() ? s[i] : 0;
      At(at + 2 * uint32_t(i))[0] = uint8_t(c >> 8);
      At(at + 2 * uint32_t(i))[1] = uint8_t(c);
    }
  };
  const auto fold = [](char16_t c) { return c >= 'A' && c <= 'Z' ? char16_t(c + 32) : c; };
  for (int i = 0; i < 20000; ++i) {
    Locale();
    std::u16string x, y;
    const int length = int(rng() % 8);
    for (int k = 0; k < length; ++k) {
      const char16_t c = u"aAbBzZ@[`{0éÉ"[rng() % 13];
      x += c;
      y += rng() % 4 ? (rng() % 2 && c >= 'a' && c <= 'z' ? char16_t(c - 32) : c) : u"aB["[rng() % 3];
    }
    if (rng() % 4 == 0) y.resize(rng() % (y.size() + 1));
    put(a, x);
    put(b, y);
    int want = 0;
    for (size_t k = 0;; ++k) {
      const int p = k < x.size() ? fold(x[k]) : 0, q = k < y.size() ? fold(y[k]) : 0;
      if (p != q || !p) {
        want = p - q;
        break;
      }
    }
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = a;
    ctx.r4.u64 = b;
    const PPCContext entry = ctx;
    std::vector<uint8_t> expected = g_arena;
    Put32(expected, kStack - 8, uint32_t(entry.lr));
    Put32(expected, kStack - 96, kStack);
    g_original_calls = 0;
    CrtWcsicmpNative(ctx, g_memory.base, &Original);
    CHECK(g_original_calls == 0);
    CHECK((int32_t(ctx.r3.u32) > 0) == (want > 0) && (int32_t(ctx.r3.u32) < 0) == (want < 0));
    CHECK(ctx.r12.u64 == uint32_t(entry.lr));
    CHECK(g_arena == expected);
    // The kind Mirror's Edge's build is bound as (its in-game check pending): the same call.
    PPCContext unchecked = entry;
    CrtWcsicmpUncheckedNative(unchecked, nullptr, &Original);
    CHECK(g_original_calls == 0 && unchecked.r3.u64 == ctx.r3.u64 && unchecked.r12.u64 == ctx.r12.u64);
    CHECK(g_arena == expected);
  }
}


// The verify and bench modes (RunCrtSlow): the two sides on one call. Stand-ins for the title's own strtol core
// and atoi (a tail branch to the core with base 10): what the core does, by the reference model, with the frame it
// leaves; `g_flip` makes the core leave another back chain or another r3, a difference verify must count.
const CrtParseBuild kCore{kLocalePointer, false, 4, 5, 6, 7, 0, 0, 23};
const CrtParseBuild kAtoi{kLocalePointer, false, 3, -1, -1, -1, 10, 0, 23};
int g_flip = 0;
int g_core_runs = 0;

void CoreOriginal(PPCContext& ctx, uint8_t*) {
  ++g_core_runs;
  const uint32_t r1 = ctx.r1.u32;
  const ax::reference::StrtolResult r =
      ax::reference::Strtol(g_memory, kLocalePointer, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  const uint64_t gpr[10] = {ctx.r22.u64, ctx.r23.u64, ctx.r24.u64, ctx.r25.u64, ctx.r26.u64,
                            ctx.r27.u64, ctx.r28.u64, ctx.r29.u64, ctx.r30.u64, ctx.r31.u64};
  for (uint32_t n = 23; n < 32; ++n) Put64(g_arena, r1 - 8 * (33 - n), gpr[n - 22]);
  Put32(g_arena, r1 - 8, uint32_t(ctx.lr));
  Put32(g_arena, r1 - 160, r1 + (g_flip == 1 ? 4 : 0));
  ctx.r12.u64 = uint32_t(ctx.lr);
  ctx.r3.u64 = r.r3 + (g_flip == 2 ? 1 : 0);
}

void AtoiOriginal(PPCContext& ctx, uint8_t* base) {
  PPCContext core = ctx;
  core.r4.u64 = ctx.r3.u32;
  core.r5.u64 = 0;
  core.r6.u64 = 10;
  core.r7.u64 = 0;
  CrtParseNative(core, base, &CoreOriginal, &kCore);
  ctx.r3 = core.r3;
  ctx.r12 = core.r12;
}

void FloorOriginal(PPCContext& ctx, uint8_t*) { ctx.f1.u64 = ax::CrtFloor(ctx.f1.u64) ^ (g_flip ? 1 : 0); }

void VerifyAndBench() {
  std::mt19937_64 rng(23);
  for (Mode mode : {Mode::kVerify, Mode::kBench}) {
    g_mode = mode;
    for (int flip = 0; flip < 3; ++flip) {
      for (const bool nested : {false, true}) {
        if (mode == Mode::kBench && flip) continue;
        Locale();
        std::memcpy(At(kStrings), "  -1234x", 9);
        g_flip = flip;
        PPCContext ctx = Entry(rng);
        if (nested) {
          ctx.r3.u64 = kStrings;
        } else {
          ctx.r4.u64 = kStrings, ctx.r5.u64 = kEnd, ctx.r6.u64 = 10, ctx.r7.u64 = 0;
        }
        const PPCContext entry = ctx;
        std::vector<uint8_t> expected = g_arena;
        if (!nested) Put32(expected, kEnd, kStrings + 7);
        ExpectFrame(expected, entry, 23, 160);
        if (flip == 1) Put32(expected, kStack - 160, kStack + 4);
        const Counters before = GetCounters();
        g_core_runs = 0;
        if (nested) {
          CrtParseNative(ctx, nullptr, &AtoiOriginal, &kAtoi);
        } else {
          CrtParseNative(ctx, nullptr, &CoreOriginal, &kCore);
        }
        const Counters after = GetCounters();
        // The title's own result stands in verify; in bench the side that ran last, the same bytes here.
        CHECK(g_arena == expected);
        CHECK(ctx.r3.u64 == uint64_t(-1234) + (flip == 2 ? 1 : 0));
        CHECK(ctx.r12.u64 == uint32_t(entry.lr));
        CHECK(g_core_runs >= 1);
        if (mode == Mode::kVerify) {
          CHECK(after.verified == before.verified + 1);
          CHECK(after.different == before.different + (flip ? 1 : 0));
        }
      }
    }
    for (int flip = 0; flip < 2; ++flip) {
      g_flip = flip;
      PPCContext ctx = Entry(rng);
      ctx.f1.f64 = -2.5;
      const Counters before = GetCounters();
      CrtFloorNative(ctx, nullptr, &FloorOriginal);
      const Counters after = GetCounters();
      CHECK(ctx.f1.u64 == (ax::CrtFloor(std::bit_cast<uint64_t>(-2.5)) ^ uint64_t(mode == Mode::kVerify && flip)));
      if (mode == Mode::kVerify) CHECK(after.different == before.different + uint64_t(flip));
      if (mode == Mode::kBench) break;
    }
  }
  g_flip = 0;
  g_mode = Mode::kNative;
}

// strlen (words), wcschr, wcsstr, the asin / acos core and exp through their registers against their models; with
// any360_xdk_unchecked off the first three run natively, and the merged asin / acos and the unchecked _wcsicmp run the
// title's own code with nothing written.
void PutDouble(uint32_t address, double v) { Put64(g_arena, address, std::bit_cast<uint64_t>(v)); }
void PutSingle(uint32_t address, float v) { Put32(g_arena, address, std::bit_cast<uint32_t>(v)); }
void Batch2() {
  std::mt19937_64 rng(17);
  const ax::Memory memory{g_arena.data() - kArena, 0};
  constexpr uint32_t kAsinTable = kArena + 0x5000, kExpTable = kArena + 0x5200;
  const ax::CrtAsinBuild asin{kAsinTable};
  const ax::CrtExpBuild exp{kExpTable};
  const float asin_singles[4] = {0.0f, 1.0f, 2.0f, 0.5f};
  for (int i = 0; i < 4; ++i) PutSingle(kAsinTable + 4 * i, asin_singles[i]);
  const double asin_doubles[15] = {0.0, 1.5707963267948966, 1.5707963267948966, 3.141592653589793, 0.0,
                                   0.16666666666666666, -0.3255658186224009, 0.20121253213486293, -0.040055534500679,
                                   0.0, -2.403394911734414, 2.0209457602335057, -0.6882839716054533, 0.07703815055590194, 0.0};
  for (int i = 0; i < 15; ++i) PutDouble(kAsinTable + 16 + 8 * i, asin_doubles[i]);
  const double exp_doubles[13] = {709.782712893385, -708.396418532265, std::numeric_limits<double>::infinity(), 0.0,
                                  1.4426950408896342, 0.693359375, -2.1219444005469057e-4, 0.25, 6.9436000151179e-3,
                                  1.6520330026828e-5, 0.5, 5.5553866696900e-2, 4.9586288490544e-4};
  for (int i = 0; i < 13; ++i) PutDouble(kExpTable + 8 * i, exp_doubles[i]);
  PutSingle(kExpTable + 104, 0.0f);
  PutSingle(kExpTable + 108, 0.5f);
  for (int i = 0; i < 4000; ++i) {
    // Narrow and wide strings of random letters from a small alphabet (so needles are found), each terminated.
    const uint32_t length = uint32_t(rng() % 70), offset = uint32_t(rng() % 8);
    const uint32_t narrow = kStrings + offset, wide = kStrings + 0x400 + 2 * offset, needle = kStrings + 0x800;
    for (uint32_t k = 0; k < length; ++k) {
      At(narrow)[k] = uint8_t('a' + rng() % 3);
      At(wide)[2 * k] = uint8_t(rng() % 2);
      At(wide)[2 * k + 1] = uint8_t('a' + rng() % 3);
    }
    At(narrow)[length] = 0;
    At(wide)[2 * length] = At(wide)[2 * length + 1] = 0;
    const uint32_t needle_length = uint32_t(rng() % 4);
    for (uint32_t k = 0; k < needle_length; ++k) {
      At(needle)[2 * k] = uint8_t(rng() % 2);
      At(needle)[2 * k + 1] = uint8_t('a' + rng() % 3);
    }
    At(needle)[2 * needle_length] = At(needle)[2 * needle_length + 1] = 0;
    const std::vector<uint8_t> before = g_arena;
    g_original_calls = 0;
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = narrow;
    CrtStrlenWordsNative(ctx, g_memory.base, &Original);
    CHECK(ctx.r3.u64 == ax::reference::StrlenWords(memory, narrow) && ctx.r3.u64 == length);
    const uint32_t character = uint32_t(rng() % 3 ? (rng() % 2) << 8 | ('a' + rng() % 3) : 0) | uint32_t(rng() << 16);
    ctx = Entry(rng);
    ctx.r3.u64 = (rng() & ~0xFFFFFFFFull) | wide;
    ctx.r4.u64 = character;
    const uint64_t wide_register = ctx.r3.u64;
    CrtWcschrNative(ctx, g_memory.base, &Original);
    CHECK(ctx.r3.u64 == ax::reference::Wcschr(memory, wide_register, character));
    ctx = Entry(rng);
    ctx.r3.u64 = wide_register;
    ctx.r4.u64 = needle;
    CrtWcsstrNative(ctx, g_memory.base, &Original);
    CHECK(ctx.r3.u64 == ax::reference::Wcsstr(memory, wide_register, needle));
    CHECK(g_original_calls == 0 && g_arena == before);
  }
  for (int i = 0; i < 20000; ++i) {
    const double x = i % 2 ? std::bit_cast<double>(rng()) : (double(rng() % 4000001) - 2000000.0) / 1000000.0;
    for (uint32_t r4 = 0; r4 < 2; ++r4) {
      PPCContext ctx = Entry(rng);
      ctx.f1.f64 = x;
      ctx.r4.u64 = r4;
      const std::vector<uint8_t> before = g_arena;
      g_original_calls = 0;
      CrtAsinAcosNative(ctx, g_memory.base, &Original, &asin);
      if (std::isnan(x)) {
        CHECK(g_original_calls == 1 && ctx.f1.u64 == std::bit_cast<uint64_t>(x));
      } else {
        CHECK(g_original_calls == 0 && ctx.f1.u64 == std::bit_cast<uint64_t>(ax::reference::CrtAsinAcos(memory, asin, x, r4)));
      }
      CHECK(g_arena == before);
    }
    const double e = i % 2 ? std::bit_cast<double>(rng()) : (double(rng() % 3000001) - 1500000.0) / 1000.0;
    PPCContext ctx = Entry(rng);
    ctx.f1.f64 = e;
    g_original_calls = 0;
    std::vector<uint8_t> expected = g_arena;
    CrtExpNative(ctx, g_memory.base, &Original, &exp);
    if (std::isnan(e)) {
      CHECK(g_original_calls == 1 && g_arena == expected);
      continue;
    }
    const ax::Memory model{expected.data() - kArena, 0};
    const double want = ax::reference::CrtExp(model, exp, kStack, e);
    CHECK(g_original_calls == 0 && ctx.f1.u64 == std::bit_cast<uint64_t>(want) && g_arena == expected);
  }
  g_unchecked = false;
  {
    const std::vector<uint8_t> before = g_arena;
    g_original_calls = 0;
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = kStrings;
    CrtStrlenWordsNative(ctx, g_memory.base, &Original);
    CHECK(ctx.r3.u64 == ax::reference::StrlenWords(memory, kStrings));
    ctx = Entry(rng);
    ctx.r3.u64 = kStrings + 0x400;
    ctx.r4.u64 = 'a';
    CrtWcschrNative(ctx, g_memory.base, &Original);
    CHECK(ctx.r3.u64 == ax::reference::Wcschr(memory, kStrings + 0x400, 'a'));
    ctx = Entry(rng);
    ctx.r3.u64 = kStrings + 0x400;
    ctx.r4.u64 = kStrings + 0x800;
    CrtWcsstrNative(ctx, g_memory.base, &Original);
    CHECK(ctx.r3.u64 == ax::reference::Wcsstr(memory, kStrings + 0x400, kStrings + 0x800));
    CHECK(g_original_calls == 0 && g_arena == before);
    ctx = Entry(rng);
    ctx.f1.f64 = 0.25;
    CrtAsinAcosMergedNative(ctx, g_memory.base, &Original, &asin);
    CHECK(ctx.f1.f64 == 0.25 && ctx.r3.u64 == kSentinel && g_original_calls == 1 && g_arena == before);
    ctx.r4.u64 = kStrings;
    CrtWcsicmpUncheckedNative(ctx, g_memory.base, &Original);
    CHECK(ctx.r3.u64 == kSentinel && g_original_calls == 2 && g_arena == before);
  }
  g_unchecked = true;
}

// pow through its registers (CrtPowNative, the binding tools/xdk_crt.py writes) against its model: x in f1, y in f2,
// both left in the caller's parameter words, f1 the result. Entered with the flush-to-zero and denormals-are-zero
// bits set, as a title's vector code leaves them, and left with them clear, as the function's own scalar code leaves
// them; subnormal arguments and results give the model's bits (computed with the bits clear). The declined calls
// (x = 0 with y not 0, an infinite or NaN argument) run the function's own code with nothing written.
void PowHandler() {
  std::mt19937_64 rng(23);
  constexpr uint32_t kPowTable = kArena + 0x5400, kPowPool = kArena + 0x5600;
  const ax::CrtPowBuild pow{kPowTable,     kPowPool,      kPowPool + 8,  kPowPool + 16, kPowPool + 24, kPowPool + 32,
                            kPowPool + 40, kPowPool + 48, kPowPool + 56, kPowPool + 64, kPowPool + 72};
  for (int i = 0; i <= 16; ++i) PutDouble(kPowTable + 8 + 8 * i, std::exp2(-i / 16.0));
  for (int i = 1; i <= 8; ++i) PutDouble(kPowTable + 144 + 8 * i, (i % 3 - 1) * 1.7e-17 * i);
  const double rest[14] = {1.4426950408889634, 0.4426950408889634, 0.0833333333333332, 0.0125000000005, 0.00223214212859,
                           0.000434457756722, 0.6931471805599453, 0.2402265069590954, 0.0555041086640856,
                           0.00961812905951724, 0.00133335413135858, 0.000154002904409898, 1.49288526805956e-05, 40960.0};
  for (int i = 0; i < 14; ++i) PutDouble(kPowTable + 216 + 8 * i, rest[i]);
  PutDouble(kPowTable + 328, -40928.0);
  PutDouble(kPowTable + 336, 128.0);
  const double log[17] = {0.7071067811865476, 0.693359375, -2.121944400546906e-4, 0.4342944819032518, -64.12, 16.38,
                          -0.7896, -769.5, 312.0, -35.67, 769.5, 64.12, 2.12e-4, 35.67, 0.7896, 9007199254740992.0,
                          std::numeric_limits<double>::min()};
  for (int i = 0; i < 17; ++i) PutDouble(kPowTable + 344 + 8 * i, log[i]);
  const double pool[10] = {0.0, 1.0, -1.0, 0.5, 0.0625, 2.0, 16.0, 1e20, std::numeric_limits<double>::infinity(),
                           -std::numeric_limits<double>::quiet_NaN()};
  for (int i = 0; i < 10; ++i) PutDouble(kPowPool + 8 * i, pool[i]);
  constexpr uint32_t kFlush = 0x8040;
  const uint32_t csr = _mm_getcsr();
  for (int i = 0; i < 40000; ++i) {
    double x, y;
    switch (i % 5) {
      case 0: x = std::bit_cast<double>(rng()), y = std::bit_cast<double>(rng()); break;
      case 1: x = (double(rng() % 2000001) - 1000000.0) / 1000.0, y = (double(rng() % 80001) - 40000.0) / 1000.0; break;
      case 2: x = double(int64_t(rng() % 201) - 100), y = double(rng() % 140); break;
      case 3: x = std::bit_cast<double>(rng() & 0x800FFFFFFFFFFFFFull), y = (double(rng() % 4001) - 2000.0) / 1000.0; break;
      default: x = (double(rng() % 2001) + 1.0) / 1000.0, y = (double(rng() % 4001) - 2000.0) * 0.6; break;
    }
    PPCContext ctx = Entry(rng);
    _mm_setcsr(csr | kFlush);
    ctx.fpscr.csr = csr | kFlush;
    ctx.f1.f64 = x;
    ctx.f2.f64 = y;
    g_original_calls = 0;
    std::vector<uint8_t> expected = g_arena;
    CrtPowNative(ctx, nullptr, &Original, &pow);
    const uint32_t left = _mm_getcsr();
    _mm_setcsr(csr);
    CHECK((left & kFlush) == 0);
    if (y != 0.0 && (x == 0.0 || !std::isfinite(x) || !std::isfinite(y))) {
      CHECK(g_original_calls == 1 && g_arena == expected && ctx.r3.u64 == kSentinel);
      continue;
    }
    const ax::Memory model{expected.data() - kArena, 0};
    const double want = ax::reference::CrtPow(model, pow, kStack, x, y);
    CHECK(g_original_calls == 0 && ctx.f1.u64 == std::bit_cast<uint64_t>(want) && g_arena == expected);
  }
}

}  // namespace

// memcpy's verify (any360_xdk_verify) with sides that differ. A copy whose sides still differ after its retries
// (differed live) runs both sides again on a frozen copy of the source: the same there counts apart, never as the
// same and never as different; different there counts as different; a call that cannot run there (no scratch, a
// source overlapping the destination) counts as not settled.
enum class CopySide { kRight, kWrong, kRewritesSource, kUpAndDown };
CopySide g_copy_side = CopySide::kRight;
// What the title's side of the stand-in does before it copies, to the live source only (never to the frozen copy the
// verify gives it): kRewritesSource adds 1 to every byte (a writer that only goes forward); kUpAndDown moves one byte
// by +1, +1, -2 in turn (a count another thread raises and lowers), back where it started after three runs of both
// sides.
uint32_t g_live_source = 0, g_live_size = 0, g_moving_byte = 0;
size_t g_moves = 0;
// As memmove: a destination above the source is copied backwards, which leaves the doubleword below the stack pointer
// alone (memmove's own code calls memcpy only for the other direction).
bool g_stand_in_memmove = false;
void CopyOriginal(PPCContext& ctx, uint8_t*) {
  const uint32_t dest = ctx.r3.u32, source = ctx.r4.u32, size = ctx.r5.u32;
  if (g_copy_side == CopySide::kRewritesSource) {
    for (uint32_t k = 0; k < g_live_size; ++k) ++At(g_live_source + k)[0];
  }
  if (g_copy_side == CopySide::kUpAndDown) {
    At(g_moving_byte)[0] += g_moves % 3 == 2 ? uint8_t(-2) : uint8_t(1);
    ++g_moves;
  }
  std::memmove(At(dest), At(source), size);
  if (g_copy_side == CopySide::kWrong && size) At(dest)[0] ^= 1;
  if (!g_stand_in_memmove || dest <= source) Put64(g_arena, ctx.r1.u32 - 8, ctx.r3.u64);
}

constexpr uint32_t kScratch = kArena + 0xC000, kScratchSize = 0x4000;
bool SameBelowScratch(const std::vector<uint8_t>& expected) {
  return std::memcmp(g_arena.data(), expected.data(), kScratch - kArena) == 0;
}

void SourceRewritten() {
  std::mt19937_64 rng(31);
  const uint32_t dest = kArena + 0x9000, source = kArena + 0xA000, size = 0x3A1;
  g_mode = Mode::kVerify;
  g_live_source = source, g_live_size = size, g_moving_byte = source + 0x15B;
  SetVerifyScratch(kScratch, kScratchSize);
  const auto call = [&](uint32_t to, uint32_t from, uint32_t bytes, PPCContext* entry = nullptr) {
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = to, ctx.r4.u64 = from, ctx.r5.u64 = bytes;
    if (entry) *entry = ctx;
    CrtMemcpy(ctx, g_memory.base, &CopyOriginal);
    return ctx;
  };
  const auto fill = [&] {
    for (uint32_t k = 0; k < size; ++k) At(source + k)[0] = uint8_t(rng());
  };
  // Each side alone, the source as the test sets it: the counts, and the memory and registers the call leaves, which
  // are what the verify left before the frozen run existed: the function's own last live copy in the destination,
  // r3 in the doubleword below the stack pointer, nothing else written but what the stand-in writer moved, every
  // register as it came.
  struct Expect {
    CopySide side;
    uint64_t different, differed_live, frozen_same, not_settled, own_neither, native_neither;
    size_t moves;
  };
  const Expect cases[] = {{CopySide::kRight, 0, 0, 0, 0, 0, 0, 0},
                          {CopySide::kWrong, 1, 1, 0, 0, 1, 0, 0},
                          {CopySide::kRewritesSource, 0, 1, 1, 0, 0, size, 0},
                          {CopySide::kUpAndDown, 0, 1, 1, 0, 0, 1, 4}};
  for (const Expect& e : cases) {
    g_copy_side = e.side;
    g_moves = 0;
    fill();
    const std::vector<uint8_t> start(At(source), At(source) + size);
    std::vector<uint8_t> expected = g_arena;
    for (uint32_t k = 0; k < size; ++k) {
      uint8_t* to = &expected[dest - kArena + k];
      uint8_t* from = &expected[source - kArena + k];
      *to = start[k];
      if (e.side == CopySide::kRewritesSource) *to = uint8_t(start[k] + 3), *from = uint8_t(start[k] + 4);
    }
    if (e.side == CopySide::kWrong) expected[dest - kArena] ^= 1;
    if (e.side == CopySide::kUpAndDown) ++expected[g_moving_byte - kArena];
    Put64(expected, kStack - 8, dest);
    const Counters before = GetCounters();
    PPCContext entry;
    const PPCContext left = call(dest, source, size, &entry);
    const Counters after = GetCounters();
    CHECK(after.verified == before.verified + 1);
    CHECK(after.different == before.different + e.different);
    CHECK(after.differed_live == before.differed_live + e.differed_live);
    CHECK(after.frozen_same == before.frozen_same + e.frozen_same);
    CHECK(after.not_settled == before.not_settled + e.not_settled);
    CHECK(after.own_neither == before.own_neither + e.own_neither);
    CHECK(after.native_neither == before.native_neither + e.native_neither);
    CHECK(g_moves == e.moves);
    CHECK(SameBelowScratch(expected));
    CHECK(std::memcmp(&left, &entry, sizeof(PPCContext)) == 0);
  }
  // No frozen run possible (a scratch too small): not settled, never the same, never different; the memory as the
  // live run left it.
  {
    g_copy_side = CopySide::kUpAndDown;
    g_moves = 0;
    SetVerifyScratch(kScratch, 1);
    fill();
    std::vector<uint8_t> expected = g_arena;
    std::memcpy(&expected[dest - kArena], At(source), size);
    Put64(expected, kStack - 8, dest);
    const Counters before = GetCounters();
    PPCContext entry;
    const PPCContext left = call(dest, source, size, &entry);
    const Counters after = GetCounters();
    CHECK(after.differed_live == before.differed_live + 1);
    CHECK(after.not_settled == before.not_settled + 1);
    CHECK(after.frozen_same == before.frozen_same);
    CHECK(after.different == before.different);
    CHECK(g_moves == 3);
    CHECK(SameBelowScratch(expected));
    CHECK(std::memcmp(&left, &entry, sizeof(PPCContext)) == 0);
    SetVerifyScratch(kScratch, kScratchSize);
  }
  // Overlapping copies, frozen with the whole span: memmove backwards (the destination 16 bytes above the source)
  // and memcpy forwards (16 bytes below). A wrong side is different; a byte moving up and down is the same on the
  // frozen span; the memory as the live run left it, the source's bytes outside the destination untouched.
  const auto overlapping = [&](CopySide side, uint32_t to, bool backwards, const char* name) {
    g_case = name;
    g_stand_in_memmove = backwards;
    g_copy_side = side;
    g_moves = 0;
    fill();
    const std::vector<uint8_t> start(At(source), At(source) + size);
    const Counters before = GetCounters();
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = to, ctx.r4.u64 = source, ctx.r5.u64 = size;
    const PPCContext entry = ctx;
    if (backwards) {
      CrtMemmove(ctx, g_memory.base, &CopyOriginal);
    } else {
      CrtMemcpy(ctx, g_memory.base, &CopyOriginal);
    }
    const Counters after = GetCounters();
    CHECK(after.differed_live == before.differed_live + 1);
    CHECK(after.not_settled == before.not_settled);
    CHECK(after.different == before.different + uint64_t(side == CopySide::kWrong));
    CHECK(after.frozen_same == before.frozen_same + uint64_t(side != CopySide::kWrong));
    CHECK(std::memcmp(&ctx, &entry, sizeof(PPCContext)) == 0);
    if (side == CopySide::kWrong) {
      std::vector<uint8_t> copied = start;
      copied[0] ^= 1;
      CHECK(std::memcmp(At(to), copied.data(), size) == 0);
    }
    g_stand_in_memmove = false;
    g_case = nullptr;
  };
  overlapping(CopySide::kWrong, source + 0x10, true, "overlapping memmove backwards, wrong side");
  overlapping(CopySide::kWrong, source - 0x10, false, "overlapping memcpy forwards, wrong side");
  overlapping(CopySide::kUpAndDown, source + 0x10, true, "overlapping memmove backwards, byte up and down");
  overlapping(CopySide::kUpAndDown, source - 0x10, false, "overlapping memcpy forwards, byte up and down");
  // Second threads writing the source while the calls run, with a right side: one rewriting every byte, then one
  // moving a byte up and down. No call counts as different, and some are the same on a frozen copy.
  std::atomic<bool> stop{false};
  const auto run_until_frozen = [&] {
    const Counters before = GetCounters();
    Counters after = before;
    for (size_t i = 0; i < 200000 && after.frozen_same == before.frozen_same; ++i) {
      call(dest, source, size);
      after = GetCounters();
    }
    CHECK(after.different == before.different);
    CHECK(after.not_settled == before.not_settled);
    CHECK(after.frozen_same > before.frozen_same);
  };
  g_copy_side = CopySide::kRight;
  {
    std::thread writer([&] {
      volatile uint8_t* bytes = At(source);
      for (uint8_t n = 0; !stop.load(std::memory_order_relaxed); ++n) {
        for (uint32_t k = 0; k < size; ++k) bytes[k] = uint8_t(n + k);
      }
    });
    run_until_frozen();
    stop = true;
    writer.join();
  }
  stop = false;
  std::thread writer([&] {
    volatile uint8_t* byte = At(g_moving_byte);
    const uint8_t low = *byte;
    for (size_t n = 0; !stop.load(std::memory_order_relaxed); ++n) *byte = uint8_t(low + (n & 1));
  });
  run_until_frozen();
  // A side that is wrong, while the byte keeps moving: every call counts as different.
  g_copy_side = CopySide::kWrong;
  {
    const Counters before = GetCounters();
    for (size_t i = 0; i < 1000; ++i) call(dest, source, size);
    const Counters after = GetCounters();
    CHECK(after.different == before.different + 1000);
    CHECK(after.differed_live == before.differed_live + 1000);
    CHECK(after.frozen_same == before.frozen_same);
    CHECK(after.own_neither >= before.own_neither + 1000);
  }
  stop = true;
  writer.join();
  g_copy_side = CopySide::kRight;
  SetVerifyScratch(0, 0);
  g_mode = Mode::kNative;
}

// The verify's counts by bound address: two addresses bound to one kind (floor), each with its own title code, one
// called with a planted difference and one not; and two addresses sharing one host function.
size_t g_second_floor_calls = 0;
extern "C" void __imp__sub_82641378(PPCContext& __restrict ctx, uint8_t* base) { FloorOriginal(ctx, base); }
extern "C" void __imp__sub_82641280(PPCContext& __restrict ctx, uint8_t* base) {
  ++g_second_floor_calls;
  FloorOriginal(ctx, base);
}
ANY360_XDK_BIND(82641378, CrtFloorNative)
ANY360_XDK_BIND(82641280, CrtFloorNative)
void SharedOriginal(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
void CeilOriginal(PPCContext& ctx, uint8_t*) { ctx.f1.f64 = std::ceil(ctx.f1.f64); }
void ByKindOnlyOriginal(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 1; }
void NeverCalledOriginal(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 2; }

void ByAddress() {
  std::mt19937_64 rng(41);
  const auto find = [](uint32_t address) {
    for (const BoundCounts& b : GetBoundCounts()) {
      if (std::find(b.addresses.begin(), b.addresses.end(), address) != b.addresses.end()) return b;
    }
    return BoundCounts{};
  };
  const BoundCounts called_before = find(0x82641378), other_before = find(0x82641280);
  CHECK(called_before.addresses == std::vector<uint32_t>{0x82641378u});
  CHECK(other_before.addresses == std::vector<uint32_t>{0x82641280u});
  CHECK(called_before.handler == "CrtFloorNative" && other_before.handler == "CrtFloorNative");
  g_mode = Mode::kVerify;
  for (size_t i = 0; i < 4; ++i) {
    g_flip = i == 0;
    PPCContext ctx = Entry(rng);
    ctx.f1.f64 = -2.5 + double(i);
    sub_82641378(ctx, g_memory.base);
  }
  g_flip = 0;
  g_mode = Mode::kNative;
  const BoundCounts called = find(0x82641378), other = find(0x82641280);
  CHECK(called.compared == called_before.compared + 4);
  CHECK(called.different == called_before.different + 1);
  CHECK(called.kind == "floor");
  CHECK(other.compared == 0 && other.different == 0 && other.not_settled == 0 && other.not_compared == 0);
  CHECK(other.kind.empty());
  CHECK(g_second_floor_calls == 0);
  RegisterBound(0x82000010, &SharedOriginal, "CrtFloorNative");
  RegisterBound(0x82000020, &SharedOriginal, "CrtFloorNative");
  CHECK(find(0x82000010).addresses == (std::vector<uint32_t>{0x82000010u, 0x82000020u}));
  // A handler whose verify counts by kind only is listed as not counted, never as not called.
  RegisterBound(0x82000030, &ByKindOnlyOriginal, "XMemDecompressStream");
  CHECK(!find(0x82000030).counted);
  CHECK(other.counted);
  // A function no binding registered gets its own entry at its first counted call.
  g_mode = Mode::kVerify;
  {
    PPCContext ctx = Entry(rng);
    ctx.f1.f64 = 3.25;
    CrtFloorNative(ctx, g_memory.base, &FloorOriginal);
  }
  g_mode = Mode::kNative;
  size_t unregistered = 0;
  for (const BoundCounts& b : GetBoundCounts()) unregistered += b.addresses.empty() && b.kind == "floor" && b.compared >= 1;
  CHECK(unregistered >= 1);
  // The periodic report names every counted kind's address: floor's on its own line with the address not called, and
  // a kind with one address in the line of those.
  const auto line_with = [](const char* start) {
    for (const std::string& line : VerifyByAddressLines(false)) {
      if (line.starts_with(start)) return line;
    }
    return std::string();
  };
  const std::string floor_line = line_with("floor: "), single_line = line_with("kinds with one address known: ");
  CHECK(floor_line.find("82641378: ") != std::string::npos && floor_line.find("82641280: 0 compared") != std::string::npos);
  RegisterBound(0x82000040, &CeilOriginal, "CrtCeilNative");
  // An address with no call so far is named with its handler (a run stopped by force has only the periodic report).
  RegisterBound(0x82000050, &NeverCalledOriginal, "NeverCalledNative");
  CHECK(line_with("bound, no call so far: ").find("82000050 (NeverCalledNative)") != std::string::npos);
  g_mode = Mode::kVerify;
  {
    PPCContext ctx = Entry(rng);
    ctx.f1.f64 = 3.25;
    CrtCeilNative(ctx, g_memory.base, &CeilOriginal);
  }
  g_mode = Mode::kNative;
  const std::string after = line_with("kinds with one address known: ");
  CHECK(after.find("ceil 82000040: 1 compared, 0 different") != std::string::npos ||
        line_with("ceil: ").find("82000040: ") != std::string::npos);
  CHECK(after.find("floor ") == std::string::npos && single_line.find("floor ") == std::string::npos);
}

// memmove's r3, the whole register, both directions: after a copy from the last byte the size's upper half is added to
// it. A wrong upper half counts as different in the verify.
bool g_wrong_r3 = false;
void MoveOriginal(PPCContext& ctx, uint8_t*) {
  ++g_original_calls;
  ctx.r3.u64 = ax::reference::Memmove(g_memory, ctx.r3.u64, ctx.r4.u32, ctx.r5.u64, ctx.r1.u32) ^ (g_wrong_r3 ? 1ull << 32 : 0);
}
void Moves() {
  std::mt19937_64 rng(37);
  for (Mode mode : {Mode::kNative, Mode::kVerify, Mode::kBench}) {
    g_mode = mode;
    for (int i = 0; i < 2000; ++i) {
      const uint32_t dest = kArena + 0x9000 + uint32_t(rng() % 64), size = uint32_t(rng() % 300);
      const uint32_t source = dest + uint32_t(rng() % 401) - 200;
      PPCContext ctx = Entry(rng);
      ctx.r3.u64 = (rng() << 32) | dest, ctx.r4.u64 = (rng() << 32) | source, ctx.r5.u64 = (rng() << 32) | size;
      const uint64_t r3 = ctx.r3.u64 + (dest > source ? ctx.r5.u64 - size : 0);
      std::vector<uint8_t> expected(At(dest) - 64, At(dest) + size + 64);
      std::memmove(expected.data() + 64, At(source), size);
      g_wrong_r3 = mode == Mode::kVerify && i % 2;
      const Counters before = GetCounters();
      g_original_calls = 0;
      CrtMemmove(ctx, g_memory.base, &MoveOriginal);
      if (mode == Mode::kNative) CHECK(g_original_calls == 0);
      CHECK(ctx.r3.u64 == (r3 ^ (g_wrong_r3 ? 1ull << 32 : 0)));
      if (mode == Mode::kVerify) CHECK(GetCounters().different - before.different == uint64_t(g_wrong_r3));
      CHECK(std::memcmp(expected.data(), At(dest) - 64, expected.size()) == 0);
    }
  }
  g_wrong_r3 = false;
  g_mode = Mode::kNative;
}

// The error line's bytes: where the sides first differ, how many bytes differ, each side's 8 bytes there and the
// source's.
void DifferenceText() {
  std::vector<uint8_t> own(40), replacement(40), source(40);
  for (uint32_t i = 0; i < 40; ++i) own[i] = replacement[i] = source[i] = uint8_t(i);
  CHECK(DescribeBytes(own.data(), replacement.data(), 40, source.data()) == "the same bytes");
  replacement[17] = 0xAA, replacement[18] = 0xBB, source[17] = 0xAA, source[18] = 0xBB;
  CHECK(DescribeBytes(own.data(), replacement.data(), 40, source.data()) ==
        "first different byte at +0x11, 2 bytes different; own code 1112131415161718, replacement AABB131415161718, "
        "source now AABB131415161718");
  CHECK(DescribeBytes(own.data(), replacement.data(), 20, nullptr) ==
        "first different byte at +0x11, 2 bytes different; own code 111213, replacement AABB13");
}

int main() {
  g_memory.base = g_arena.data() - kArena;
  g_memory.physical_offset = 0;
  g_mode = Mode::kNative;
  g_unchecked = true;
  Parses();
  Switch();
  Ctypes();
  Floats();
  Copies();
  Wide();
  Batch2();
  PowHandler();
  VerifyAndBench();
  SourceRewritten();
  ByAddress();
  Moves();
  DifferenceText();
  std::printf("host_xdk_crt_tests: %ld checks, %d failing\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
