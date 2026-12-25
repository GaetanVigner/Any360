// The C runtime's smallest bound natives (the unsigned 64-bit to double helper, a character class, the asin / acos
// core, strchr, mbtowc) the way a title runs them: through the bound function a title calls (ANY360_XDK_BIND's shape, the handler
// in the native mode) against the function's own recompiled code (stand-ins written as ReXGlue writes those builds),
// both called through a pointer, a loop of calls each; then the bench mode's two sides (--any360_xdk_bench) as the
// game's log reports them, its native side as the binding times it and as a std::function over a switch (how it was
// timed up to 0.1.1019); the bound function with any360_xdk_unchecked off. Last, the two uploads of dirty constants as
// bound against the same handlers without the self-test's SawDevice, off as in a title. Every case has an iteration cap and a wall-clock abort. Prints ns a call and the ratio.
// Run: host_xdk_bind_bench [calls]
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <random>
#include <vector>

#include <intrin.h>

#include "../src/xdk_sides.h"

namespace {

using namespace any360::host::rexglue::xdk;
using any360::host::rexglue::GuestFunction;
namespace ax = any360::xdk;

constexpr uint32_t kArena = 0x40000000u, kSize = 0x10000u;
constexpr uint32_t kLocale = kArena + 0x100, kClassTable = kArena + 0x400, kAsinTable = kArena + 0x5000;
constexpr uint32_t kStack = kArena + 0x8000, kStrings = kArena + 0x9000, kStringSlots = 64, kStringStride = 0x100;
constexpr uint32_t kInputs = 4096;
constexpr double kAbortSeconds = 60;
// The bench mode's calls a run: every run's together stay under the 200000 timed calls at which it logs its report.
constexpr uint32_t kBenchCalls = 15000, kStrchrBenchCalls = 2000;
std::vector<uint8_t> g_arena(kSize);
uint8_t* g_base = nullptr;

// The recompiled code's accesses: base + the address, the physical view 4 KB on (REX_RAW_ADDR).
#define OWN_ADDR(a) (base + uint32_t(a) + (uint32_t(a) >= 0xE0000000u ? 0x1000u : 0u))
#define Load32(a) __builtin_bswap32(*reinterpret_cast<const volatile uint32_t*>(OWN_ADDR(a)))
#define Load64(a) __builtin_bswap64(*reinterpret_cast<const volatile uint64_t*>(OWN_ADDR(a)))
#define Load16(a) __builtin_bswap16(*reinterpret_cast<const volatile uint16_t*>(OWN_ADDR(a)))
#define Load8(a) (*reinterpret_cast<const volatile uint8_t*>(OWN_ADDR(a)))
#define Store64(a, v) (*reinterpret_cast<volatile uint64_t*>(OWN_ADDR(a)) = __builtin_bswap64(v))
void Put32(uint32_t a, uint32_t v) { *reinterpret_cast<uint32_t*>(g_base + a) = __builtin_bswap32(v); }
void Put16(uint32_t a, uint16_t v) { *reinterpret_cast<uint16_t*>(g_base + a) = __builtin_bswap16(v); }

// The unsigned 64-bit to double helper, the build of 10 instructions, as ReXGlue writes it.
__attribute__((noinline)) void OwnUint64ToDouble(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.r5.u64 = ctx.r3.u64 == 0 ? 64 : __builtin_clzll(ctx.r3.u64);
  ctx.r3.u64 = ctx.r5.u8 & 0x40 ? 0 : (ctx.r3.u64 << (ctx.r5.u8 & 0x7F));
  ctx.cr0.compare<int64_t>(ctx.r3.s64, 0, ctx.xer);
  if (ctx.cr0.eq) goto loc_store;
  ctx.xer.ca = ctx.r5.u32 <= 1086;
  ctx.r5.u64 = static_cast<uint64_t>(1086) - ctx.r5.u64;
  ctx.r3.u64 = __builtin_rotateleft64(ctx.r3.u64, 53) & 0xFFFFFFFFFFFFF;
  ctx.r3.u64 = (__builtin_rotateleft64(ctx.r5.u64, 52) & 0x7FF0000000000000) | (ctx.r3.u64 & 0x800FFFFFFFFFFFFF);
loc_store:
  Store64(ctx.r1.u32 + -8, ctx.r3.u64);
  ctx.fpscr.disableFlushMode();
  ctx.f1.u64 = Load64(ctx.r1.u32 + -8);
}
// A character class (isalpha's mask 0x103), its locale constant the arena's.
__attribute__((noinline)) void OwnCtype(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.r11.s64 = int32_t(kLocale);
  ctx.r10.u64 = __builtin_rotateleft64(ctx.r3.u32 | (ctx.r3.u64 << 32), 1) & 0xFFFFFFFE;
  ctx.r11.u64 = Load32(ctx.r11.u32 + 200);
  ctx.r11.u64 = Load16(ctx.r10.u32 + ctx.r11.u32);
  ctx.r3.u64 = ctx.r11.u64 & 259;
  ctx.cr0.compare<int32_t>(ctx.r3.s32, 0, ctx.xer);
}
// The asin / acos core (the build of 61 instructions), its table the arena's.
__attribute__((noinline)) void OwnAsinAcos(PPCContext& __restrict ctx, uint8_t* base) {
  PPCRegister temp{};
  ctx.fpscr.disableFlushMode();
  ctx.f13.u64 = ctx.f1.u64 & ~0x8000000000000000;
  ctx.r11.s64 = int32_t(kAsinTable);
  temp.u32 = Load32(ctx.r11.u32 + 12);
  ctx.f0.f64 = double(temp.f32);
  ctx.cr6.compare(ctx.f13.f64, ctx.f0.f64);
  if (!ctx.cr6.gt) goto loc_44;
  temp.u32 = Load32(ctx.r11.u32 + 4);
  ctx.f12.f64 = double(temp.f32);
  ctx.xer.ca = ctx.r4.u32 <= 1;
  ctx.r10.u64 = static_cast<uint64_t>(1) - ctx.r4.u64;
  ctx.f13.f64 = ctx.f12.f64 - ctx.f13.f64;
  temp.u32 = Load32(ctx.r11.u32 + 8);
  ctx.f11.f64 = double(temp.f32);
  ctx.f0.f64 = ctx.f13.f64 * ctx.f0.f64;
  ctx.f13.f64 = sqrt(ctx.f0.f64);
  ctx.f13.f64 = ctx.f13.f64 * ctx.f11.f64;
  ctx.f13.u64 = ctx.f13.u64 ^ 0x8000000000000000;
  goto loc_60;
loc_44:
  ctx.r10.u64 = ctx.r4.u64;
  ctx.fpscr.disableFlushMode();
  ctx.f0.f64 = ctx.f13.f64 * ctx.f13.f64;
  ctx.cr6.compare<int32_t>(ctx.r4.s32, 0, ctx.xer);
  if (!ctx.cr6.eq) goto loc_60;
  temp.u32 = Load32(ctx.r11.u32 + 0);
  ctx.f12.f64 = double(temp.f32);
  ctx.cr6.compare(ctx.f1.f64, ctx.f12.f64);
  if (ctx.cr6.eq) return;
loc_60:
  ctx.fpscr.disableFlushMode();
  ctx.f11.u64 = Load64(ctx.r11.u32 + 120);
  ctx.cr6.compare<int32_t>(ctx.r4.s32, 0, ctx.xer);
  ctx.f10.f64 = ctx.f11.f64 + ctx.f0.f64;
  ctx.f12.u64 = Load64(ctx.r11.u32 + 80);
  ctx.f11.u64 = Load64(ctx.r11.u32 + 72);
  ctx.r10.u64 = __builtin_rotateleft64(ctx.r10.u32 | (ctx.r10.u64 << 32), 3) & 0xFFFFFFF8;
  ctx.f11.f64 = std::fma(ctx.f12.f64, ctx.f0.f64, ctx.f11.f64);
  ctx.f12.u64 = Load64(ctx.r11.u32 + 112);
  ctx.f10.f64 = std::fma(ctx.f10.f64, ctx.f0.f64, ctx.f12.f64);
  ctx.f12.u64 = Load64(ctx.r11.u32 + 64);
  ctx.f11.f64 = std::fma(ctx.f11.f64, ctx.f0.f64, ctx.f12.f64);
  ctx.f12.u64 = Load64(ctx.r11.u32 + 104);
  ctx.f10.f64 = std::fma(ctx.f10.f64, ctx.f0.f64, ctx.f12.f64);
  ctx.f12.u64 = Load64(ctx.r11.u32 + 56);
  ctx.f11.f64 = std::fma(ctx.f11.f64, ctx.f0.f64, ctx.f12.f64);
  ctx.f12.u64 = Load64(ctx.r11.u32 + 96);
  ctx.f10.f64 = std::fma(ctx.f10.f64, ctx.f0.f64, ctx.f12.f64);
  ctx.f12.u64 = Load64(ctx.r11.u32 + 48);
  ctx.f11.f64 = std::fma(ctx.f11.f64, ctx.f0.f64, ctx.f12.f64);
  ctx.f12.u64 = Load64(ctx.r11.u32 + 88);
  ctx.f12.f64 = std::fma(ctx.f10.f64, ctx.f0.f64, ctx.f12.f64);
  ctx.f0.f64 = ctx.f11.f64 * ctx.f0.f64;
  ctx.f0.f64 = ctx.f0.f64 * ctx.f13.f64;
  ctx.f0.f64 = ctx.f0.f64 / ctx.f12.f64;
  ctx.f0.f64 = ctx.f0.f64 + ctx.f13.f64;
  if (!ctx.cr6.eq) goto loc_dc;
  ctx.r11.s64 = ctx.r11.s64 + 16;
  ctx.f13.u64 = Load64(ctx.r10.u32 + ctx.r11.u32);
  ctx.f0.f64 = ctx.f13.f64 + ctx.f0.f64;
  ctx.f13.u64 = ctx.f0.u64 ^ 0x8000000000000000;
  goto loc_f4;
loc_dc:
  ctx.r9.s64 = ctx.r11.s64 + 32;
  ctx.r11.s64 = ctx.r11.s64 + 16;
  ctx.fpscr.disableFlushMode();
  ctx.f13.u64 = Load64(ctx.r10.u32 + ctx.r9.u32);
  ctx.f12.u64 = Load64(ctx.r10.u32 + ctx.r11.u32);
  ctx.f13.f64 = ctx.f13.f64 + ctx.f0.f64;
  ctx.f0.f64 = ctx.f12.f64 - ctx.f0.f64;
loc_f4:
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = ctx.f1.f64 >= 0.0 ? ctx.f0.f64 : ctx.f13.f64;
}

// strchr, the byte loop of Fable II's build, as ReXGlue writes it.
__attribute__((noinline)) void OwnStrchr(PPCContext& __restrict ctx, uint8_t* base) {
  uint32_t ea{};
  ctx.r6.u64 = Load8(ctx.r3.u32);
  ctx.cr0.compare<int32_t>(ctx.r4.s32, 0, ctx.xer);
  if (ctx.cr0.eq) goto loc_zero;
loc_loop:
  ctx.cr1.compare<int32_t>(ctx.r6.s32, 0, ctx.xer);
  ctx.cr0.compare<int32_t>(ctx.r6.s32, ctx.r4.s32, ctx.xer);
  if (ctx.cr1.eq) goto loc_none;
  if (ctx.cr0.eq) return;
  ea = 1 + ctx.r3.u32;
  ctx.r6.u64 = Load8(ea);
  ctx.r3.u32 = ea;
  goto loc_loop;
loc_zero:
  ctx.cr0.compare<int32_t>(ctx.r6.s32, 0, ctx.xer);
  if (ctx.cr0.eq) return;
  ea = 1 + ctx.r3.u32;
  ctx.r6.u64 = Load8(ea);
  ctx.r3.u32 = ea;
  goto loc_zero;
loc_none:
  ctx.r3.s64 = 0;
}
// mbtowc, Fable II's build, as ReXGlue writes it.
__attribute__((noinline)) void OwnMbtowc(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.cr6.compare<uint32_t>(ctx.r4.u32, 0, ctx.xer);
  if (ctx.cr6.eq) goto loc_zero;
  ctx.cr6.compare<uint32_t>(ctx.r5.u32, 0, ctx.xer);
  if (ctx.cr6.eq) goto loc_zero;
  ctx.r11.u64 = Load8(ctx.r4.u32 + 0);
  ctx.cr6.compare<uint32_t>(ctx.r3.u32, 0, ctx.xer);
  ctx.cr0.compare<uint32_t>(ctx.r11.u32, 0, ctx.xer);
  if (!ctx.cr0.eq) goto loc_one;
  if (ctx.cr6.eq) goto loc_zero;
  ctx.r11.s64 = 0;
  *reinterpret_cast<volatile uint16_t*>(OWN_ADDR(ctx.r3.u32)) = __builtin_bswap16(ctx.r11.u16);
loc_zero:
  ctx.r3.s64 = 0;
  return;
loc_one:
  if (ctx.cr6.eq) goto loc_done;
  ctx.r11.u64 = ctx.r11.u32 & 0xFF;
  *reinterpret_cast<volatile uint16_t*>(OWN_ADDR(ctx.r3.u32)) = __builtin_bswap16(ctx.r11.u16);
loc_done:
  ctx.r3.s64 = 1;
}
__attribute__((noinline)) void BoundMbtowc(PPCContext& __restrict ctx, uint8_t* base) { CrtMbtowc(ctx, base, &OwnMbtowc); }
__attribute__((noinline)) void BoundStrchr(PPCContext& __restrict ctx, uint8_t* base) { CrtStrchr(ctx, base, &OwnStrchr); }

const ax::CrtCtypeBuild kCtypeBuild{kLocale, 0x103};
const ax::CrtAsinBuild kAsinBuild{kAsinTable};
// The bound functions as ANY360_XDK_BIND writes them.
__attribute__((noinline)) void BoundUint64ToDouble(PPCContext& __restrict ctx, uint8_t* base) {
  CrtUint64ToDoubleNative(ctx, base, &OwnUint64ToDouble);
}
__attribute__((noinline)) void BoundCtype(PPCContext& __restrict ctx, uint8_t* base) {
  CrtCtypeNative(ctx, base, &OwnCtype, &kCtypeBuild);
}
__attribute__((noinline)) void BoundAsinAcos(PPCContext& __restrict ctx, uint8_t* base) {
  CrtAsinAcosNative(ctx, base, &OwnAsinAcos, &kAsinBuild);
}

struct Kind {
  const char* name;
  Function function;
  GuestFunction own, bound;
  void (*input)(PPCContext&, uint32_t);
  std::vector<uint64_t> values;
};

double TicksPerNs() {
  const auto t0 = std::chrono::steady_clock::now();
  const uint64_t a = __rdtsc();
  while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(50)) {
  }
  const uint64_t b = __rdtsc();
  return double(b - a) / std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
}

PPCContext Entry() {
  PPCContext ctx{};
  ctx.r1.u64 = kStack;
  ctx.fpscr.csr = _mm_getcsr();
  return ctx;
}

// One function called `calls` times through `volatile` pointer `f`, the inputs in turn: ns a call, the best of 5.
double Loop(const Kind& k, GuestFunction f, uint32_t calls, bool& aborted) {
  GuestFunction volatile target = f;
  double best = 1e30;
  const auto start = std::chrono::steady_clock::now();
  for (int round = 0; round < 5; ++round) {
    PPCContext ctx = Entry();
    const auto t0 = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < calls; ++i) {
      k.input(ctx, uint32_t(k.values[i % kInputs]));
      ctx.r3.u64 = k.function == Function::kUint64ToDouble ? k.values[i % kInputs] : ctx.r3.u64;
      target(ctx, g_base);
    }
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / calls);
    if (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() > kAbortSeconds) {
      aborted = true;
      break;
    }
  }
  return best;
}

// The uploads of dirty constants as bound, and as they were without d3d::SawDevice.
constexpr uint32_t kUploadDevice = kArena + 0xD000, kUploadSource = kArena + 0xD100, kUploadBuffer = kArena + 0xE000;
constexpr uint32_t kUploadEnd = kArena + 0xFF00, kUploadCursor = 48;
__attribute__((noinline)) void OwnUpload(PPCContext&, uint8_t*) {}
template <bool kWords>
__attribute__((noinline)) void UploadWith(PPCContext& __restrict ctx, uint8_t* base) {
  if constexpr (kWords) D3dDirtyWords(ctx, base, &OwnUpload, kUploadCursor);
  else D3dDirtyConstants(ctx, base, &OwnUpload, kUploadCursor);
}
template <bool kWords>
__attribute__((noinline)) void UploadWithout(PPCContext& __restrict ctx, uint8_t* base) {
  namespace draw = any360::host::rexglue::d3d_draw;
  const auto native = [&](uint64_t& index, uint64_t& cursor) {
    const uint32_t device = ctx.r3.u32, source = ctx.r6.u32;
    if constexpr (kWords) {
      return (draw::DrawRecords() && ax::D3dDirtyWordsRecords(g_memory, device, kUploadCursor, ctx.r4.u64, index, source, cursor)) ||
             ax::D3dDirtyWords(g_memory, device, kUploadCursor, ctx.r4.u64, index, source, cursor);
    } else {
      return (draw::DrawRecords() && ax::D3dDirtyConstantsRecords(g_memory, device, kUploadCursor, ctx.r4.u64, index, source, cursor)) ||
             ax::D3dDirtyConstants(g_memory, device, kUploadCursor, ctx.r4.u64, index, source, cursor);
    }
  };
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t index = ctx.r5.u64, cursor = 0;
    if (native(index, cursor)) [[likely]] {
      ctx.r4.u64 = cursor;
      ctx.r5.u64 = index;
      return;
    }
    OwnUpload(ctx, base);
    return;
  }
  RunConstantsSlow(ctx, base, &OwnUpload, kUploadCursor, kWords);
}
// False: the two leave different registers or memory, or one declined.
template <bool kWords>
bool Uploads(uint32_t calls, bool& aborted) {
  const GuestFunction sides[2] = {&UploadWithout<kWords>, &UploadWith<kWords>};
  any360::host::rexglue::d3d::g_device_calls_left = -1;
  g_mode = Mode::kNative;
  for (uint32_t i = 0; i < 1024; ++i) g_base[kUploadSource + i] = uint8_t(i * 7 + 1);
  Put32(kUploadDevice + kUploadCursor + 4, kUploadEnd);
  for (const uint64_t mask : {0x8000000000000000ull, 0xF000000000000000ull, 0xFFFF000000000000ull, 0x5555000000000000ull}) {
    const auto call = [&](GuestFunction f, PPCContext& ctx) {
      Put32(kUploadDevice + kUploadCursor, kUploadBuffer);
      ctx.r3.u64 = kUploadDevice, ctx.r4.u64 = mask, ctx.r5.u64 = 0, ctx.r6.u64 = kUploadSource;
      f(ctx, g_base);
    };
    std::vector<uint8_t> left[2];
    uint64_t registers[2][2];
    for (int side = 0; side < 2; ++side) {
      std::memset(g_base + kUploadBuffer, 0, kUploadEnd - kUploadBuffer);
      PPCContext ctx = Entry();
      call(sides[side], ctx);
      registers[side][0] = ctx.r4.u64, registers[side][1] = ctx.r5.u64;
      left[side].assign(g_base + kUploadDevice, g_base + kUploadEnd);
    }
    if (left[0] != left[1] || registers[0][0] != registers[1][0] || registers[0][1] != registers[1][1] ||
        registers[0][0] == mask) {
      return false;
    }
    double best[2] = {1e30, 1e30};
    const auto start = std::chrono::steady_clock::now();
    for (int round = 0; round < 10 && !aborted; ++round) {
      for (int turn = 0; turn < 2; ++turn) {
        const int side = turn ^ (round & 1);
        GuestFunction volatile f = sides[side];
        PPCContext ctx = Entry();
        const auto t0 = std::chrono::steady_clock::now();
        for (uint32_t i = 0; i < calls; ++i) call(f, ctx);
        best[side] = std::min(best[side], std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / calls);
      }
      if (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() > kAbortSeconds) aborted = true;
    }
    std::printf("  %s, mask %016llX: without SawDevice %.2f ns, with %.2f ns (%+.2f ns)\n",
                kWords ? "D3dDirtyWords" : "D3dDirtyConstants", static_cast<unsigned long long>(mask), best[0], best[1],
                best[1] - best[0]);
    std::fflush(stdout);
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  const uint32_t calls = argc > 1 ? uint32_t(std::strtoul(argv[1], nullptr, 10)) : 2000000u;
  if (calls == 0 || calls > 100000000u) return 2;
  g_base = g_arena.data() - kArena;
  g_memory.base = g_base;
  g_memory.physical_offset = 0;
  g_unchecked = true;
  Put32(kLocale + 200, kClassTable);
  for (uint32_t c = 0; c < 256; ++c) Put16(kClassTable + 2 * c, uint16_t((c * 0x9E37u) & 0x1FF));
  const float singles[4] = {0.0f, 1.0f, 2.0f, 0.5f};
  for (int i = 0; i < 4; ++i) Put32(kAsinTable + 4 * i, std::bit_cast<uint32_t>(singles[i]));
  const double doubles[15] = {0.0, 1.5707963267948966, 1.5707963267948966, 3.141592653589793, 0.0,
                              0.16666666666666666, -0.3255658186224009, 0.20121253213486293, -0.040055534500679,
                              0.0, -2.403394911734414, 2.0209457602335057, -0.6882839716054533, 0.07703815055590194, 0.0};
  for (int i = 0; i < 15; ++i) {
    uint8_t* const base = g_base;
    Store64(kAsinTable + 16 + 8 * i, std::bit_cast<uint64_t>(doubles[i]));
  }

  std::mt19937_64 rng(7);
  std::vector<Kind> kinds = {
      {"unsigned 64-bit to double", Function::kUint64ToDouble, &OwnUint64ToDouble, &BoundUint64ToDouble,
       [](PPCContext&, uint32_t) {}, {}},
      {"character class", Function::kCtype, &OwnCtype, &BoundCtype,
       [](PPCContext& c, uint32_t v) { c.r3.u64 = v; }, {}},
      {"asin / acos, |x| to 0.5", Function::kAsinAcos, &OwnAsinAcos, &BoundAsinAcos,
       [](PPCContext& c, uint32_t v) {
         c.f1.f64 = double(int32_t(v) % 5001) / 10000.0;
         c.r4.u64 = (v >> 20) & 1;
       },
       {}},
      {"asin / acos, |x| from 0.5 to 1", Function::kAsinAcos, &OwnAsinAcos, &BoundAsinAcos,
       [](PPCContext& c, uint32_t v) {
         c.f1.f64 = (v & 1 ? -1.0 : 1.0) * (0.5 + double((v >> 1) % 5000 + 1) / 10000.0);
         c.r4.u64 = (v >> 20) & 1;
       },
       {}},
      {"asin of 0", Function::kAsinAcos, &OwnAsinAcos, &BoundAsinAcos,
       [](PPCContext& c, uint32_t) {
         c.f1.f64 = 0.0;
         c.r4.u64 = 0;
       },
       {}},
  };
  for (Kind& k : kinds) {
    for (uint32_t i = 0; i < kInputs; ++i) {
      const uint64_t r = rng();
      k.values.push_back(k.function == Function::kUint64ToDouble ? r >> (r % 64) : k.function == Function::kCtype ? r % 256 : r);
    }
  }
  const double ticks_a_ns = TicksPerNs();
  uint64_t least = UINT64_MAX;
  for (int i = 0; i < 20000; ++i) {
    const uint64_t a = __rdtsc(), b = __rdtsc();
    least = std::min(least, b - a);
  }
  const double clock_ticks = double(least);
  std::printf("host_xdk_bind_bench: %u calls a case, the best of 5 loops; bench mode in TSC ticks (%.3f a ns)\n", calls,
              ticks_a_ns);
  bool aborted = false;
  for (const Kind& k : kinds) {
    std::printf("[case] %s\n", k.name);
    std::fflush(stdout);
    for (uint32_t i = 0; i < kInputs; ++i) {
      PPCContext own = Entry(), bound = Entry();
      k.input(own, uint32_t(k.values[i])), k.input(bound, uint32_t(k.values[i]));
      if (k.function == Function::kUint64ToDouble) own.r3.u64 = bound.r3.u64 = k.values[i];
      g_mode = Mode::kNative;
      k.own(own, g_base);
      k.bound(bound, g_base);
      if (own.r3.u64 != bound.r3.u64 || own.f1.u64 != bound.f1.u64) {
        std::printf("  different on input %u\n", i);
        return 1;
      }
    }
    g_mode = Mode::kNative;
    const double own_ns = Loop(k, k.own, calls, aborted);
    const double bound_ns = Loop(k, k.bound, calls, aborted);
    std::printf("  through the ABI: own code %.2f ns, bound native %.2f ns (%.2fx)\n", own_ns, bound_ns, own_ns / bound_ns);
    if (k.function != Function::kCtype) {
      g_unchecked = false;
      const double gated_ns = Loop(k, k.bound, calls, aborted);
      g_unchecked = true;
      std::printf("  bound with any360_xdk_unchecked off (its own code behind the binding): %.2f ns (%.2fx)\n", gated_ns,
                  own_ns / gated_ns);
    }

    // The bench mode: the binding's own path (its native side called directly), then the same two sides with the
    // native side as a std::function over a switch of the kinds.
    const uint32_t bench_calls = calls / 4 < kBenchCalls ? calls / 4 : kBenchCalls;
    uint64_t c0, o0, n0, c1, o1, n1;
    BenchTotals(uint32_t(k.function), c0, o0, n0);
    g_mode = Mode::kBench;
    const auto start = std::chrono::steady_clock::now();
    PPCContext ctx = Entry();
    for (uint32_t i = 0; i < bench_calls && !aborted; ++i) {
      k.input(ctx, uint32_t(k.values[i % kInputs]));
      if (k.function == Function::kUint64ToDouble) ctx.r3.u64 = k.values[i % kInputs];
      ctx.r1.u64 = kStack;
      k.bound(ctx, g_base);
      if ((i & 4095) == 0 && std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() > kAbortSeconds) aborted = true;
    }
    BenchTotals(uint32_t(k.function), c1, o1, n1);
    const double own_bench = (double(o1 - o0) / double(c1 - c0) - clock_ticks) / ticks_a_ns;
    const double native_bench = (double(n1 - n0) / double(c1 - c0) - clock_ticks) / ticks_a_ns;
    Sides s;
    s.f = uint32_t(k.function);
    s.work = 1;
    if (k.function == Function::kUint64ToDouble) s.writes.push_back({kStack - 8, 8});
    const Function which = k.function;
    const GuestFunction own_code = k.own;
    s.native = [which, own_code](PPCContext& c) {
      const auto step = [which](PPCContext& x) {
        switch (which) {
          case Function::kUint64ToDouble: return crt::Uint64ToDouble(x);
          case Function::kCtype: return crt::Ctype(x, kCtypeBuild);
          case Function::kAsinAcos: return crt::AsinAcos(x, kAsinBuild);
          default: return false;
        }
      };
      if (!step(c)) own_code(c, g_base);
    };
    s.differs = [](const PPCContext&, const PPCContext&) -> const char* { return nullptr; };
    BenchTotals(uint32_t(k.function), c0, o0, n0);
    for (uint32_t i = 0; i < bench_calls && !aborted; ++i) {
      k.input(ctx, uint32_t(k.values[i % kInputs]));
      if (k.function == Function::kUint64ToDouble) ctx.r3.u64 = k.values[i % kInputs];
      ctx.r1.u64 = kStack;
      RunSides(Mode::kBench, s, ctx, g_base, k.own);
    }
    BenchTotals(uint32_t(k.function), c1, o1, n1);
    const double own_old = (double(o1 - o0) / double(c1 - c0) - clock_ticks) / ticks_a_ns;
    const double native_old = (double(n1 - n0) / double(c1 - c0) - clock_ticks) / ticks_a_ns;
    std::printf("  bench mode (the clock's own cost taken off, as in game), the native side called directly: own %.2f ns, native "
                "%.2f ns (%.2fx)\n", own_bench, native_bench, own_bench / native_bench);
    std::printf("  bench mode, the native side a std::function over a switch: own %.2f ns, native %.2f ns (%.2fx)\n",
                own_old, native_old, own_old / native_old);
    std::fflush(stdout);
    if (aborted) {
      std::printf("aborted: over %.0f s\n", kAbortSeconds);
      return 3;
    }
  }
  // strchr on strings of `length` bytes holding no '!', each at its own place (its 64-byte line and the next flushed
  // before each call when `cold`): the bound function and its own code, then the bench mode's two sides.
  for (const bool cold : {false, true}) {
    for (const uint32_t length : {0u, 1u, 10u, 40u, 200u}) {
      std::printf("[case] strchr (not found, %u bytes%s)\n", length, cold ? ", cold" : "");
      std::fflush(stdout);
      for (uint32_t s = 0; s < kStringSlots; ++s) {
        const uint32_t at = kStrings + s * kStringStride + (s * 7) % 16;
        for (uint32_t i = 0; i < length; ++i) g_base[at + i] = uint8_t('a' + (i + s) % 26);
        g_base[at + length] = 0;
      }
      const auto call = [&](GuestFunction f, uint32_t i) {
        const uint32_t at = kStrings + (i % kStringSlots) * kStringStride + ((i % kStringSlots) * 7) % 16;
        if (cold) {
          _mm_clflush(g_base + at);
          _mm_clflush(g_base + at + 64);
          _mm_mfence();
        }
        PPCContext ctx = Entry();
        ctx.r3.u64 = at, ctx.r4.u64 = '!';
        f(ctx, g_base);
        return ctx.r3.u64;
      };
      for (uint32_t i = 0; i < kStringSlots; ++i) {
        g_mode = Mode::kNative;
        if (call(&OwnStrchr, i) != call(&BoundStrchr, i)) {
          std::printf("  different\n");
          return 1;
        }
      }
      const uint32_t n = calls / 10;
      double best[2] = {1e30, 1e30};
      const auto start = std::chrono::steady_clock::now();
      for (int round = 0; round < 5 && !aborted; ++round) {
        for (int side = 0; side < 2; ++side) {
          GuestFunction volatile f = side ? &BoundStrchr : &OwnStrchr;
          const auto t0 = std::chrono::steady_clock::now();
          for (uint32_t i = 0; i < n; ++i) call(f, i);
          best[side] = std::min(best[side], std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / n);
        }
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() > kAbortSeconds) aborted = true;
      }
      std::printf("  through the ABI%s: own code %.2f ns, bound native %.2f ns (%.2fx)\n",
                  cold ? " (each call's flush included)" : "", best[0], best[1], best[0] / best[1]);
      uint64_t c0, o0, n0, c1, o1, n1;
      BenchTotals(uint32_t(Function::kStrchr), c0, o0, n0);
      g_mode = Mode::kBench;
      for (uint32_t i = 0; i < kStrchrBenchCalls && !aborted; ++i) call(&BoundStrchr, i);
      g_mode = Mode::kNative;
      BenchTotals(uint32_t(Function::kStrchr), c1, o1, n1);
      if (c1 > c0) {
        std::printf("  bench mode: own %.2f ns, native %.2f ns (%.2fx)\n",
                    (double(o1 - o0) / double(c1 - c0) - clock_ticks) / ticks_a_ns,
                    (double(n1 - n0) / double(c1 - c0) - clock_ticks) / ticks_a_ns, double(o1 - o0) / double(n1 - n0));
      }
      std::fflush(stdout);
      if (aborted) {
        std::printf("aborted: over %.0f s\n", kAbortSeconds);
        return 3;
      }
    }
  }
  // mbtowc on a byte (0 or a letter) of its own place, into a wide character of its own (both lines flushed before
  // each call when `cold`).
  for (const bool cold : {false, true}) {
    std::printf("[case] mbtowc%s\n", cold ? " (cold)" : "");
    std::fflush(stdout);
    const auto call = [&](GuestFunction f, uint32_t i) {
      const uint32_t at = kStrings + (i % kStringSlots) * kStringStride, dest = at + 128;
      if (cold) {
        _mm_clflush(g_base + at);
        _mm_clflush(g_base + dest);
        _mm_mfence();
      }
      PPCContext ctx = Entry();
      ctx.r3.u64 = dest, ctx.r4.u64 = at, ctx.r5.u64 = 4;
      f(ctx, g_base);
      return ctx.r3.u64;
    };
    for (uint32_t s = 0; s < kStringSlots; ++s) g_base[kStrings + s * kStringStride] = uint8_t(s % 3 ? 'a' + s % 26 : 0);
    for (uint32_t i = 0; i < kStringSlots; ++i) {
      g_mode = Mode::kNative;
      const uint64_t own = call(&OwnMbtowc, i);
      const uint32_t dest = kStrings + (i % kStringSlots) * kStringStride + 128;
      const uint16_t own_word = *reinterpret_cast<uint16_t*>(g_base + dest);
      *reinterpret_cast<uint16_t*>(g_base + dest) = 0xA5A5;
      if (own != call(&BoundMbtowc, i) || own_word != *reinterpret_cast<uint16_t*>(g_base + dest)) {
        std::printf("  different\n");
        return 1;
      }
    }
    const uint32_t n = calls / 10;
    double best[2] = {1e30, 1e30};
    const auto start = std::chrono::steady_clock::now();
    for (int round = 0; round < 5 && !aborted; ++round) {
      for (int side = 0; side < 2; ++side) {
        GuestFunction volatile f = side ? &BoundMbtowc : &OwnMbtowc;
        const auto t0 = std::chrono::steady_clock::now();
        for (uint32_t i = 0; i < n; ++i) call(f, i);
        best[side] = std::min(best[side], std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / n);
      }
      if (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() > kAbortSeconds) aborted = true;
    }
    std::printf("  through the ABI%s: own code %.2f ns, bound native %.2f ns (%.2fx)\n",
                cold ? " (each call's flush included)" : "", best[0], best[1], best[0] / best[1]);
    uint64_t c0, o0, n0, c1, o1, n1;
    BenchTotals(uint32_t(Function::kMbtowc), c0, o0, n0);
    g_mode = Mode::kBench;
    for (uint32_t i = 0; i < kStrchrBenchCalls && !aborted; ++i) call(&BoundMbtowc, i);
    g_mode = Mode::kNative;
    BenchTotals(uint32_t(Function::kMbtowc), c1, o1, n1);
    if (c1 > c0) {
      std::printf("  bench mode: own %.2f ns, native %.2f ns (%.2fx)\n",
                  (double(o1 - o0) / double(c1 - c0) - clock_ticks) / ticks_a_ns,
                  (double(n1 - n0) / double(c1 - c0) - clock_ticks) / ticks_a_ns, double(o1 - o0) / double(n1 - n0));
    }
    std::fflush(stdout);
    if (aborted) {
      std::printf("aborted: over %.0f s\n", kAbortSeconds);
      return 3;
    }
  }
  std::printf("[case] uploads of dirty constants, with and without the self-test's SawDevice\n");
  if (!Uploads<false>(calls, aborted) || !Uploads<true>(calls, aborted)) {
    std::printf("  different\n");
    return 1;
  }
  if (aborted) {
    std::printf("aborted: over %.0f s\n", kAbortSeconds);
    return 3;
  }
  return 0;
}
