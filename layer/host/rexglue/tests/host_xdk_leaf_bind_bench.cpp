// The library natives measured below the title's own code before 0.1.1050 (GetLastError, SetLastError, _finite,
// _add_exp, wcscpy, strncat, memmove's backward copy, the byte-loop strlen, EndVertices) the way a title runs them:
// the bound function a title calls (ANY360_XDK_BIND's shape, the handler in the native mode) against the function's
// own recompiled code (its ReXGlue output pasted, the memory reached as REX_RAW_ADDR reaches it), both called through
// a pointer, compiled as the titles compile their code.
// Before timing, each case's inputs run on both sides from the same memory and are compared: the registers the
// function returns, and every byte of the arena. Then passes of calls alternate between the two sides (own then
// bound on even rounds, bound then own on odd ones); each side's passes give its average, median, 10% low and 1% low
// (ns a call), its process CPU% over its passes, and its host heap bytes and allocations a call.
// Every case has an iteration cap (passes x calls) and a 60-second abort (exit 3).
// Run: host_xdk_leaf_bind_bench [passes] [part of a case's name]
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <intrin.h>

#include "../src/xdk_sides.h"
#include "any360/sys/alloc_meter.h"

namespace {

using namespace any360::host::rexglue::xdk;
using any360::host::rexglue::GuestFunction;
namespace ax = any360::xdk;

constexpr uint32_t kArena = 0x40000000u, kSize = 0x00800000u;
constexpr uint32_t kStack = kArena + 0x8000, kPcrs = kArena + 0x10000, kThreads = kArena + 0x12000;
constexpr uint32_t kDevices = kArena + 0x20000, kDeviceStride = 0x4000, kStrings = kArena + 0x40000;
constexpr uint32_t kStringSlots = 64, kStringStride = 0x400, kDests = kStrings + kStringSlots * kStringStride;
constexpr uint32_t kMove = kArena + 0x100000;
constexpr uint32_t kInputs = 4096;
constexpr double kAbortSeconds = 60;
constexpr uint64_t kCallCap = 400000000ull;

std::vector<uint8_t> g_arena(kSize);
uint8_t* g_base = nullptr;

// The recompiled code's accesses (REX_LOAD_* / REX_STORE_*): base + the address, the physical view 4 KB on.
#define OWN_ADDR(a) (base + uint32_t(a) + (uint32_t(a) >= 0xE0000000u ? 0x1000u : 0u))
#define REX_LOAD_U8(a) (*reinterpret_cast<const volatile uint8_t*>(OWN_ADDR(a)))
#define REX_LOAD_U16(a) __builtin_bswap16(*reinterpret_cast<const volatile uint16_t*>(OWN_ADDR(a)))
#define REX_LOAD_U32(a) __builtin_bswap32(*reinterpret_cast<const volatile uint32_t*>(OWN_ADDR(a)))
#define REX_LOAD_U64(a) __builtin_bswap64(*reinterpret_cast<const volatile uint64_t*>(OWN_ADDR(a)))
#define REX_STORE_U8(a, v) (*reinterpret_cast<volatile uint8_t*>(OWN_ADDR(a)) = uint8_t(v))
#define REX_STORE_U16(a, v) (*reinterpret_cast<volatile uint16_t*>(OWN_ADDR(a)) = __builtin_bswap16(v))
#define REX_STORE_U32(a, v) (*reinterpret_cast<volatile uint32_t*>(OWN_ADDR(a)) = __builtin_bswap32(v))
#define REX_STORE_U64(a, v) (*reinterpret_cast<volatile uint64_t*>(OWN_ADDR(a)) = __builtin_bswap64(v))
#define OWN __attribute__((noinline)) void

// GetLastError, Crackdown's sub_82746048.
OWN OwnGetLastError(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.r11.u64 = REX_LOAD_U32(ctx.r13.u32 + 336);
  ctx.cr6.compare<uint32_t>(ctx.r11.u32, 0, ctx.xer);
  if (!ctx.cr6.eq) goto loc_82746060;
  ctx.r11.u64 = REX_LOAD_U32(ctx.r13.u32 + 256);
  ctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 352);
  return;
loc_82746060:
  ctx.r3.s64 = 0;
}
// SetLastError, Crackdown's sub_82745FF8.
OWN OwnSetLastError(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.r11.u64 = REX_LOAD_U32(ctx.r13.u32 + 336);
  ctx.cr6.compare<uint32_t>(ctx.r11.u32, 0, ctx.xer);
  if (!ctx.cr6.eq) return;
  ctx.r11.u64 = REX_LOAD_U32(ctx.r13.u32 + 256);
  REX_STORE_U32(ctx.r11.u32 + 352, ctx.r3.u32);
}
// _finite, Crackdown's sub_82AB9C18.
OWN OwnFinite(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.fpscr.disableFlushMode();
  REX_STORE_U64(ctx.r1.u32 + 16, ctx.f1.u64);
  ctx.r11.u64 = REX_LOAD_U16(ctx.r1.u32 + 16);
  ctx.r11.u64 = __builtin_rotateleft64(ctx.r11.u32 | (ctx.r11.u64 << 32), 0) & 0x7FF0;
  ctx.r11.s64 = ctx.r11.s64 + -32752;
  ctx.r11.u64 = ctx.r11.u32 == 0 ? 32 : __builtin_clz(ctx.r11.u32);
  ctx.r11.u64 = __builtin_rotateleft64(ctx.r11.u32 | (ctx.r11.u64 << 32), 27) & 0x1;
  ctx.r3.u64 = ctx.r11.u64 ^ 1;
}
// _add_exp, Crackdown's sub_82AC4470.
OWN OwnAddExp(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.fpscr.disableFlushMode();
  REX_STORE_U64(ctx.r1.u32 + -8, ctx.f1.u64);
  REX_STORE_U64(ctx.r1.u32 + 16, ctx.f1.u64);
  ctx.r10.u64 = REX_LOAD_U16(ctx.r1.u32 + -8);
  ctx.r11.u64 = REX_LOAD_U16(ctx.r1.u32 + 16);
  REX_STORE_U64(ctx.r1.u32 + -16, ctx.f1.u64);
  ctx.r11.u64 = __builtin_rotateleft64(ctx.r11.u32 | (ctx.r11.u64 << 32), 28) & 0x7FF;
  ctx.r11.u64 = ctx.r11.u64 + ctx.r4.u64;
  ctx.r11.u64 = __builtin_rotateleft64(ctx.r11.u32 | (ctx.r11.u64 << 32), 4) & 0xFFFFFFF0;
  ctx.r10.u64 = ctx.r10.u64 & 32783;
  ctx.cr0.compare<int32_t>(ctx.r10.s32, 0, ctx.xer);
  ctx.r11.u64 = ctx.r11.u64 | ctx.r10.u64;
  REX_STORE_U16(ctx.r1.u32 + -16, ctx.r11.u16);
  ctx.f1.u64 = REX_LOAD_U64(ctx.r1.u32 + -16);
}
// wcscpy, Crackdown's sub_82ABBCE8.
OWN OwnWcscpy(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.r11.u64 = ctx.r3.u64;
loc_82ABBCEC:
  ctx.r10.u64 = REX_LOAD_U16(ctx.r4.u32 + 0);
  ctx.r4.s64 = ctx.r4.s64 + 2;
  ctx.cr0.compare<uint32_t>(ctx.r10.u32, 0, ctx.xer);
  REX_STORE_U16(ctx.r11.u32 + 0, ctx.r10.u16);
  ctx.r11.s64 = ctx.r11.s64 + 2;
  if (!ctx.cr0.eq) goto loc_82ABBCEC;
}
// strncat, Crackdown's sub_82AB97F8.
OWN OwnStrncat(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.r11.u64 = ctx.r3.u64;
loc_82AB97FC:
  ctx.r10.u64 = REX_LOAD_U8(ctx.r11.u32 + 0);
  ctx.r11.s64 = ctx.r11.s64 + 1;
  ctx.cr6.compare<uint32_t>(ctx.r10.u32, 0, ctx.xer);
  if (!ctx.cr6.eq) goto loc_82AB97FC;
  ctx.r11.s64 = ctx.r11.s64 + -1;
  goto loc_82AB9830;
loc_82AB9814:
  ctx.r10.u64 = REX_LOAD_U8(ctx.r4.u32 + 0);
  ctx.r5.s64 = ctx.r5.s64 + -1;
  ctx.r4.s64 = ctx.r4.s64 + 1;
  ctx.cr0.compare<uint32_t>(ctx.r10.u32, 0, ctx.xer);
  REX_STORE_U8(ctx.r11.u32 + 0, ctx.r10.u8);
  ctx.r11.s64 = ctx.r11.s64 + 1;
  if (ctx.cr0.eq) return;
loc_82AB9830:
  ctx.cr6.compare<uint32_t>(ctx.r5.u32, 0, ctx.xer);
  if (!ctx.cr6.eq) goto loc_82AB9814;
  ctx.r10.s64 = 0;
  REX_STORE_U8(ctx.r11.u32 + 0, ctx.r10.u8);
}
// The byte-loop strlen, Havok's in Crackdown (sub_8294DFF8).
OWN OwnStrlenBytes(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.r11.u64 = ctx.r3.u64;
loc_8294DFFC:
  ctx.r10.u64 = REX_LOAD_U8(ctx.r3.u32 + 0);
  ctx.r3.s64 = ctx.r3.s64 + 1;
  ctx.cr6.compare<uint32_t>(ctx.r10.u32, 0, ctx.xer);
  if (!ctx.cr6.eq) goto loc_8294DFFC;
  ctx.r11.u64 = ctx.r3.u64 - ctx.r11.u64;
  ctx.r11.s64 = ctx.r11.s64 + -1;
  ctx.r3.u64 = __builtin_rotateleft32(ctx.r11.u32, 0);
}
// memmove, Mirror's Edge's sub_829E67A0: the backward copy (a destination above the source). Below the source it
// calls the title's memcpy, which the cases here never reach.
OWN OwnMemcpyUnreached(PPCContext&, uint8_t*) { std::abort(); }
OWN OwnMemmove(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.cr0.compare<int32_t>(ctx.r3.s32, ctx.r4.s32, ctx.xer);
  if (ctx.cr0.eq) return;
  if (!ctx.cr0.lt) goto loc_829E67B0;
  OwnMemcpyUnreached(ctx, base);
  return;
loc_829E67B0:
  ctx.r0.s64 = ctx.r5.s64 + 1;
  ctx.r3.u64 = ctx.r3.u64 + ctx.r5.u64;
  ctx.r4.u64 = ctx.r4.u64 + ctx.r5.u64;
  ctx.ctr.u64 = ctx.r0.u64;
  goto loc_829E67D8;
loc_829E67C4:
  ctx.r5.s64 = ctx.r5.s64 + -1;
  ctx.r0.u64 = REX_LOAD_U8(ctx.r4.u32 + -1);
  ctx.r4.s64 = ctx.r4.s64 + -1;
  REX_STORE_U8(ctx.r3.u32 + -1, ctx.r0.u8);
  ctx.r3.s64 = ctx.r3.s64 + -1;
loc_829E67D8:
  ctx.r0.u64 = ctx.r3.u64 & 3;
  ctx.cr0.compare<int32_t>(ctx.r0.s32, 0, ctx.xer);
  --ctx.ctr.u64;
  if (ctx.ctr.u32 != 0 && !ctx.cr0.eq) goto loc_829E67C4;
  ctx.r0.u64 = __builtin_rotateleft64(ctx.r5.u32 | (ctx.r5.u64 << 32), 30) & 0x3FFFFFFF;
  ctx.cr0.compare<int32_t>(ctx.r0.s32, 0, ctx.xer);
  if (ctx.cr0.eq) goto loc_829E6808;
  ctx.ctr.u64 = ctx.r0.u64;
  ctx.r0.u64 = ctx.r4.u64 & 3;
  ctx.cr0.compare<int32_t>(ctx.r0.s32, 0, ctx.xer);
  if (!ctx.cr0.eq) goto loc_829E682C;
loc_829E67F4:
  ctx.r7.u64 = REX_LOAD_U32(ctx.r4.u32 + -4);
  ctx.r4.s64 = ctx.r4.s64 + -4;
  REX_STORE_U32(ctx.r3.u32 + -4, ctx.r7.u32);
  ctx.r3.s64 = ctx.r3.s64 + -4;
  --ctx.ctr.u64;
  if (ctx.ctr.u32 != 0) goto loc_829E67F4;
loc_829E6808:
  ctx.r0.u64 = ctx.r5.u64 & 3;
  ctx.cr0.compare<int32_t>(ctx.r0.s32, 0, ctx.xer);
  ctx.ctr.u64 = ctx.r0.u64;
  if (ctx.cr0.eq) return;
loc_829E6814:
  ctx.r0.u64 = REX_LOAD_U8(ctx.r4.u32 + -1);
  ctx.r4.s64 = ctx.r4.s64 + -1;
  REX_STORE_U8(ctx.r3.u32 + -1, ctx.r0.u8);
  ctx.r3.s64 = ctx.r3.s64 + -1;
  --ctx.ctr.u64;
  if (ctx.ctr.u32 != 0) goto loc_829E6814;
  return;
loc_829E682C:
  ctx.r7.u64 = REX_LOAD_U8(ctx.r4.u32 + -1);
  ctx.r3.s64 = ctx.r3.s64 + -4;
  ctx.r8.u64 = REX_LOAD_U8(ctx.r4.u32 + -2);
  ctx.r7.u64 = (__builtin_rotateleft64(ctx.r8.u32 | (ctx.r8.u64 << 32), 8) & 0xFF00) | (ctx.r7.u64 & 0xFFFFFFFFFFFF00FF);
  ctx.r9.u64 = REX_LOAD_U8(ctx.r4.u32 + -3);
  ctx.r7.u64 = (__builtin_rotateleft64(ctx.r9.u32 | (ctx.r9.u64 << 32), 16) & 0xFF0000) | (ctx.r7.u64 & 0xFFFFFFFFFF00FFFF);
  ctx.r10.u64 = REX_LOAD_U8(ctx.r4.u32 + -4);
  ctx.r7.u64 = (__builtin_rotateleft64(ctx.r10.u32 | (ctx.r10.u64 << 32), 24) & 0xFF000000) | (ctx.r7.u64 & 0xFFFFFFFF00FFFFFF);
  ctx.r4.s64 = ctx.r4.s64 + -4;
  REX_STORE_U32(ctx.r3.u32 + 0, ctx.r7.u32);
  --ctx.ctr.u64;
  if (ctx.ctr.u32 != 0) goto loc_829E682C;
  goto loc_829E6808;
}
// EndVertices, The Simpsons Game's sub_8244CEA0; its tail (the title's end-of-vertices function) a counter.
uint64_t g_tails = 0;
OWN OwnEndVerticesTail(PPCContext&, uint8_t*) { g_tails = g_tails + 1; }
OWN OwnEndVertices(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.r10.u64 = REX_LOAD_U8(ctx.r3.u32 + 10940);
  ctx.r11.u64 = REX_LOAD_U32(ctx.r3.u32 + 13428);
  REX_STORE_U32(ctx.r3.u32 + 48, ctx.r11.u32);
  ctx.r10.u64 = __builtin_rotateleft64(ctx.r10.u32 | (ctx.r10.u64 << 32), 0) & 0xFFFFFF80;
  ctx.cr0.compare<int32_t>(ctx.r10.s32, 0, ctx.xer);
  if (!ctx.cr0.eq) return;
  OwnEndVerticesTail(ctx, base);
}

// The bound functions as ANY360_XDK_BIND writes them.
OWN BoundGetLastError(PPCContext& __restrict ctx, uint8_t* base) { XapiGetLastError(ctx, base, &OwnGetLastError); }
OWN BoundSetLastError(PPCContext& __restrict ctx, uint8_t* base) { XapiSetLastError(ctx, base, &OwnSetLastError); }
OWN BoundFinite(PPCContext& __restrict ctx, uint8_t* base) { CrtFinite(ctx, base, &OwnFinite); }
OWN BoundAddExp(PPCContext& __restrict ctx, uint8_t* base) { CrtAddExp(ctx, base, &OwnAddExp); }
OWN BoundWcscpy(PPCContext& __restrict ctx, uint8_t* base) { CrtWcscpy(ctx, base, &OwnWcscpy); }
OWN BoundStrncat(PPCContext& __restrict ctx, uint8_t* base) { CrtStrncat(ctx, base, &OwnStrncat); }
OWN BoundStrlenBytes(PPCContext& __restrict ctx, uint8_t* base) { CrtStrlen(ctx, base, &OwnStrlenBytes); }
OWN BoundMemmove(PPCContext& __restrict ctx, uint8_t* base) { CrtMemmove(ctx, base, &OwnMemmove); }
OWN BoundEndVertices(PPCContext& __restrict ctx, uint8_t* base) {
  D3dEndVertices(ctx, base, &OwnEndVertices, &OwnEndVerticesTail);
}

void Put32(uint32_t a, uint32_t v) { *reinterpret_cast<uint32_t*>(g_base + a) = __builtin_bswap32(v); }

struct Case {
  std::string name, measure;
  GuestFunction own, bound;
  uint32_t calls_a_pass;
  // Sets call i's registers (and resets what a call needs reset, the same on both sides).
  void (*prepare)(PPCContext&, uint32_t);
  uint32_t size = 0;  // the case's length (bytes or elements)
};
uint32_t g_size = 0;
std::vector<uint64_t> g_values;

PPCContext Entry() {
  PPCContext ctx{};
  ctx.r1.u64 = kStack;
  ctx.fpscr.csr = _mm_getcsr();
  return ctx;
}

double ProcessCpuNs() {
  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  const auto ns = [](FILETIME t) { return double((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 100.0; };
  return ns(kernel) + ns(user);
}

struct Side {
  std::vector<double> ns;
  double cpu_ns = 0, wall_ns = 0;
  uint64_t calls = 0, bytes = 0, allocs = 0;
  double Percentile(double p) const {
    std::vector<double> s = ns;
    std::sort(s.begin(), s.end());
    return s.empty() ? 0.0 : s[std::min(s.size() - 1, size_t(p * double(s.size() - 1) + 0.5))];
  }
  double Average() const {
    double sum = 0;
    for (double v : ns) sum += v;
    return ns.empty() ? 0.0 : sum / double(ns.size());
  }
};

void Pass(const Case& c, GuestFunction volatile f, Side& side) {
  PPCContext ctx = Entry();
  const double cpu0 = ProcessCpuNs();
  const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
  const auto t0 = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < c.calls_a_pass; ++i) {
    c.prepare(ctx, i);
    f(ctx, g_base);
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
  const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
  side.cpu_ns += ProcessCpuNs() - cpu0, side.wall_ns += ns;
  side.ns.push_back(ns / c.calls_a_pass);
  side.calls += c.calls_a_pass, side.bytes += spent.bytes, side.allocs += spent.count;
}

// Both sides from the same arena on each of the first inputs: r3, f1 and every byte of the arena compared.
bool Check(const Case& c) {
  std::vector<uint8_t> start(g_arena), own_end;
  const uint32_t n = std::min<uint32_t>(c.calls_a_pass, 64);
  for (uint32_t i = 0; i < n; ++i) {
    std::memcpy(g_arena.data(), start.data(), kSize);
    PPCContext a = Entry();
    c.prepare(a, i);
    PPCContext b = a;
    const uint64_t tails0 = g_tails;
    c.own(a, g_base);
    const uint64_t own_tails = g_tails - tails0;
    own_end = g_arena;
    std::memcpy(g_arena.data(), start.data(), kSize);
    const uint64_t tails1 = g_tails;
    c.bound(b, g_base);
    if (a.r3.u64 != b.r3.u64 || a.f1.u64 != b.f1.u64 || own_end != g_arena || own_tails != g_tails - tails1) {
      std::printf("  different on input %u: r3 %llx / %llx, f1 %llx / %llx, memory %s\n", i,
                  (unsigned long long)a.r3.u64, (unsigned long long)b.r3.u64, (unsigned long long)a.f1.u64,
                  (unsigned long long)b.f1.u64, own_end == g_arena ? "same" : "different");
      return false;
    }
  }
  std::memcpy(g_arena.data(), start.data(), kSize);
  return true;
}

void Print(const char* label, const Side& s) {
  std::printf("  %-5s avg %8.2f  median %8.2f  10%% low %8.2f  1%% low %8.2f ns  cpu %5.1f%%  %.2f B  %.4f allocs a call\n",
              label, s.Average(), s.Percentile(0.5), s.Percentile(0.9), s.Percentile(0.99),
              s.wall_ns > 0 ? 100.0 * s.cpu_ns / s.wall_ns : 0.0, s.calls ? double(s.bytes) / double(s.calls) : 0.0,
              s.calls ? double(s.allocs) / double(s.calls) : 0.0);
}

uint32_t Slot(uint32_t i) { return i % kStringSlots; }
uint32_t StringAt(uint32_t i) { return kStrings + Slot(i) * kStringStride + (Slot(i) * 2) % 16; }
uint32_t DestAt(uint32_t i) { return kDests + Slot(i) * kStringStride + (Slot(i) * 6) % 16; }

}  // namespace

int main(int argc, char** argv) {
  const uint32_t passes = argc > 1 ? uint32_t(std::strtoul(argv[1], nullptr, 10)) : 200u;
  const std::string only = argc > 2 ? argv[2] : "";
  if (passes == 0 || passes > 100000u) return 2;
  g_base = g_arena.data() - kArena;
  g_memory.base = g_base;
  g_memory.physical_offset = 0;
  g_mode = Mode::kNative;

  std::mt19937_64 rng(11);
  g_values.resize(kInputs);
  for (uint64_t& v : g_values) v = rng();
  // Four processors' control regions, each naming its thread; no DPC running (+336 zero).
  for (uint32_t p = 0; p < 4; ++p) {
    Put32(kPcrs + p * 0x400 + 256, kThreads + p * 0x400);
    Put32(kPcrs + p * 0x400 + 336, 0);
    Put32(kThreads + p * 0x400 + 352, 0x80070000u + p);
  }
  // The Simpsons Game's device layout: EndVertices' three fields.
  any360::xdk::D3dLayout layout{};
  layout.begin_end = 13428, layout.command_cursor = 48, layout.tiling_flags = 10940, layout.device_bytes = 16384;
  SetD3dLayout(layout);
  for (uint32_t d = 0; d < 4; ++d) {
    Put32(kDevices + d * kDeviceStride + 13428, 0x1000u * (d + 1));
    g_base[kDevices + d * kDeviceStride + 10940] = d == 3 ? 0x00 : 0x80;
  }

  std::vector<Case> cases;
  cases.push_back({"GetLastError", "a call", &OwnGetLastError, &BoundGetLastError, 16384,
                   [](PPCContext& c, uint32_t i) { c.r13.u64 = kPcrs + (i & 3) * 0x400; }});
  cases.push_back({"SetLastError", "a call", &OwnSetLastError, &BoundSetLastError, 16384, [](PPCContext& c, uint32_t i) {
                     c.r13.u64 = kPcrs + (i & 3) * 0x400;
                     c.r3.u64 = uint32_t(g_values[i % kInputs]);
                   }});
  cases.push_back({"_finite", "a call", &OwnFinite, &BoundFinite, 16384, [](PPCContext& c, uint32_t i) {
                     const uint64_t v = g_values[i % kInputs];
                     c.f1.u64 = (v & 0xF) == 0 ? (v | 0x7FF0000000000000ull) : v;
                     c.r1.u64 = kStack;
                   }});
  cases.push_back({"_add_exp", "a call", &OwnAddExp, &BoundAddExp, 16384, [](PPCContext& c, uint32_t i) {
                     const uint64_t v = g_values[i % kInputs];
                     c.f1.u64 = (v & 0x800FFFFFFFFFFFFFull) | (uint64_t(1023 + int(v >> 52 & 63) - 32) << 52);
                     c.r4.u64 = uint64_t(int64_t(int32_t(v >> 40 & 31) - 15));
                     c.r1.u64 = kStack;
                   }});
  for (const uint32_t length : {0u, 1u, 4u, 16u, 64u}) {
    Case k{"wcscpy", std::to_string(length) + " elements", &OwnWcscpy, &BoundWcscpy, 8192,
           [](PPCContext& c, uint32_t i) {
             c.r3.u64 = DestAt(i);
             c.r4.u64 = StringAt(i);
           },
           length};
    cases.push_back(k);
  }
  for (const uint32_t length : {0u, 1u, 4u, 16u, 64u}) {
    cases.push_back({"strncat (onto an empty string)", std::to_string(length) + " bytes", &OwnStrncat, &BoundStrncat,
                     8192,
                     [](PPCContext& c, uint32_t i) {
                       g_base[DestAt(i)] = 0;
                       c.r3.u64 = DestAt(i);
                       c.r4.u64 = StringAt(i);
                       c.r5.u64 = g_size;
                     },
                     length});
  }
  for (const uint32_t length : {0u, 1u, 4u, 16u}) {
    cases.push_back({"strlen (loop of bytes)", std::to_string(length) + " bytes", &OwnStrlenBytes, &BoundStrlenBytes, 8192,
                     [](PPCContext& c, uint32_t i) { c.r3.u64 = StringAt(i); }, length});
  }
  cases.push_back({"memmove (Mirror's Edge)", "destination = source", &OwnMemmove, &BoundMemmove, 16384, [](PPCContext& c, uint32_t i) {
                     c.r3.u64 = c.r4.u64 = kMove + (i & 63) * 16;
                     c.r5.u64 = 64;
                   }});
  for (const uint32_t length : {0u, 1u, 16u, 256u, 4096u, 16384u, 65536u, 1048576u}) {
    cases.push_back({"memmove (Mirror's Edge)", "backward, " + std::to_string(length) + " bytes", &OwnMemmove, &BoundMemmove,
                     length >= 65536 ? 16u : length >= 4096 ? 256u : 8192u,
                     [](PPCContext& c, uint32_t i) {
                       c.r4.u64 = kMove + (i & 7) * 4;
                       c.r3.u64 = c.r4.u64 + (g_size > 64 ? g_size / 2 + 3 : 64 + 1);
                       c.r5.u64 = g_size;
                     },
                     length});
  }
  cases.push_back({"EndVertices", "a call", &OwnEndVertices, &BoundEndVertices, 16384,
                   [](PPCContext& c, uint32_t i) { c.r3.u64 = kDevices + (i & 3) * kDeviceStride; }});

  std::printf("host_xdk_leaf_bind_bench: %u passes a side, own and bound alternating; ns a call\n", passes);
  for (const Case& c : cases) {
    if (!only.empty() && (c.name + " " + c.measure).find(only) == std::string::npos) continue;
    g_size = c.size;
    for (uint32_t s = 0; s < kStringSlots; ++s) {
      for (uint32_t i = 0; i < c.size; ++i) {
        g_base[StringAt(s) + 2 * i] = uint8_t('a' + (i + s) % 26);
        g_base[StringAt(s) + 2 * i + 1] = uint8_t('a' + (i + s + 1) % 26);
      }
      g_base[StringAt(s) + 2 * c.size] = g_base[StringAt(s) + 2 * c.size + 1] = 0;
      if (c.name.rfind("strncat", 0) == 0 || c.name.rfind("strlen", 0) == 0) g_base[StringAt(s) + c.size] = 0;
    }
    std::printf("[case] %s, %s\n", c.name.c_str(), c.measure.c_str());
    std::fflush(stdout);
    if (!Check(c)) return 1;
    const uint64_t cap = kCallCap / (uint64_t(c.size) / 64 + 1);
    const uint32_t rounds = uint32_t(std::min<uint64_t>(passes, std::max<uint64_t>(5, cap / (2ull * c.calls_a_pass))));
    Side own, bound;
    for (int warm = 0; warm < 3; ++warm) Pass(c, c.own, own), Pass(c, c.bound, bound);
    own = {}, bound = {};
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t r = 0; r < rounds; ++r) {
      if (r & 1) Pass(c, c.bound, bound), Pass(c, c.own, own);
      else Pass(c, c.own, own), Pass(c, c.bound, bound);
      if (std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() > kAbortSeconds) {
        std::printf("aborted: over %.0f s\n", kAbortSeconds);
        return 3;
      }
    }
    Print("own", own);
    Print("bound", bound);
    std::printf("  speed (own / bound): median %.2fx, avg %.2fx, 1%% low %.2fx over %u passes of %u calls a side\n",
                own.Percentile(0.5) / bound.Percentile(0.5), own.Average() / bound.Average(),
                own.Percentile(0.99) / bound.Percentile(0.99), rounds, c.calls_a_pass);
    std::printf("  row | %s | %s, through the binding | %.3f | %.3f | %.2f | %.4f\n", c.name.c_str(), c.measure.c_str(),
                own.Percentile(0.5), bound.Percentile(0.5), bound.calls ? double(bound.bytes) / double(bound.calls) : 0.0,
                bound.calls ? double(bound.allocs) / double(bound.calls) : 0.0);
    std::fflush(stdout);
  }
  return 0;
}
