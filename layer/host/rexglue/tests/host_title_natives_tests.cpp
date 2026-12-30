// A title's own functions replaced by its port (any360/host/title_natives.h), on a stand-in function that adds r5 to the
// r4 words at r3 and returns their sum: the native path and its declines, the settings, and the verify, which must find
// every way a native can be wrong (a byte, r3, a kept register, a write beside its ranges, a decline that changed
// something, ranges that miss what the function writes), keep the function's own result, and count each address apart.
// Run: host_title_natives_tests [--bench]
#include "any360/host/title_natives.h"

#include <rex/cvar.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"

REXCVAR_DECLARE(bool, any360_xdk_verify);
REXCVAR_DECLARE(bool, any360_xdk_natives);
REXCVAR_DECLARE(std::string, any360_title_skip);

namespace {

namespace title = any360::host::rexglue::title;

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    ++g_checks;                                                                       \
    if (!(condition)) {                                                               \
      if (g_failures < 40) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

constexpr uint32_t kArena = 0x82000000u, kBytes = 0x4000, kWords = kArena + 0x1000, kStack = kArena + 0x3000;
alignas(64) uint8_t g_arena[kBytes];
uint8_t* const g_base = g_arena - kArena;

uint32_t Load(uint32_t at) {
  uint32_t v;
  std::memcpy(&v, g_base + at, 4);
  return __builtin_bswap32(v);
}
void Store(uint32_t at, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(g_base + at, &v, 4);
}

// How the native is wrong (the title's code below never is, but for kOwnBeside).
enum class Wrong { kNo, kByte, kResult, kKept, kVector, kBeside, kDeclineAfterStore, kDeclineAfterRegister, kOwnBeside };
Wrong g_wrong = Wrong::kNo;
int g_own_calls = 0, g_native_calls = 0;
bool g_short_ranges = false;
constexpr uint32_t kMostCovered = 64;

uint32_t AddWords(const PPCContext& ctx) {
  uint32_t sum = 0;
  for (uint32_t i = 0; i < ctx.r4.u32; ++i) {
    const uint32_t v = Load(ctx.r3.u32 + 4 * i) + ctx.r5.u32;
    Store(ctx.r3.u32 + 4 * i, v);
    sum += v;
  }
  return sum;
}
bool AddNative(PPCContext& ctx, uint8_t*) {
  ++g_native_calls;
  if (ctx.r4.u32 > kMostCovered) {
    if (g_wrong == Wrong::kDeclineAfterStore) Store(ctx.r3.u32, 1);
    if (g_wrong == Wrong::kDeclineAfterRegister) ctx.r6.u64 = 77;
    return false;
  }
  const uint32_t at = ctx.r3.u32, end = at + 4 * ctx.r4.u32;
  ctx.r3.u64 = AddWords(ctx);
  if (g_wrong == Wrong::kByte) ++g_base[end - 1];
  if (g_wrong == Wrong::kResult) ++ctx.r3.u64;
  if (g_wrong == Wrong::kKept) ++ctx.r31.u64;
  if (g_wrong == Wrong::kVector) ++ctx.v64.u32[1];
  if (g_wrong == Wrong::kBeside) ++g_base[end + 8];
  return true;
}
void AddWrites(const PPCContext& ctx, uint8_t*, title::Writes& writes) {
  writes.Add(ctx.r3.u32, 4 * ctx.r4.u32 - (g_short_ranges ? 4 : 0));
}

}  // namespace

extern "C" void __imp__sub_82641000(PPCContext& __restrict ctx, uint8_t*) {
  ++g_own_calls;
  const uint32_t end = ctx.r3.u32 + 4 * ctx.r4.u32;
  ctx.r3.u64 = AddWords(ctx);
  ctx.r11.u64 = 0xDEAD;  // a volatile register no caller reads
  if (g_wrong == Wrong::kOwnBeside) ++g_base[end + 8];
}
extern "C" void __imp__sub_82641100(PPCContext& __restrict ctx, uint8_t*) {
  ++g_own_calls;
  AddWords(ctx);
  ctx.r3.u64 = 0xBEEF;  // left over: the function returns nothing
}
ANY360_TITLE_BIND(82641000, AddNative, AddWrites)
ANY360_TITLE_BIND_VOID(82641100, AddNative, AddWrites)

namespace {

title::Bound& g_add = any360_title_bound_82641000;
title::Bound& g_void = any360_title_bound_82641100;

PPCContext Call(uint32_t count) {
  for (uint32_t i = 0; i < kBytes; ++i) g_arena[i] = uint8_t(i * 31 + 7);
  PPCContext ctx{};
  ctx.fpscr.csr = ctx.fpscr.getcsr();
  ctx.r1.u64 = kStack, ctx.r3.u64 = kWords, ctx.r4.u64 = count, ctx.r5.u64 = 5, ctx.r31.u64 = 31;
  return ctx;
}
void Set(bool natives, bool verify, const char* skip) {
  REXCVAR_SET(any360_xdk_natives, natives);
  REXCVAR_SET(any360_xdk_verify, verify);
  REXCVAR_SET(any360_title_skip, std::string(skip));
  for (title::Bound* b : {&g_add, &g_void}) {
    b->mode = title::Mode::kUnresolved;
    b->declined = 0, b->verified = 0, b->different = 0;
  }
  g_own_calls = g_native_calls = 0;
}
// What the call must leave: the words added, their sum, every other byte as it was.
void CheckLeft(const PPCContext& ctx, uint32_t count, bool returns) {
  static uint8_t left[kBytes];
  std::memcpy(left, g_arena, kBytes);
  PPCContext expected = Call(count);
  const uint32_t sum = AddWords(expected);
  CHECK(std::memcmp(left, g_arena, kBytes) == 0);
  if (returns) CHECK(ctx.r3.u64 == sum);
  CHECK(ctx.r31.u64 == 31 && ctx.r1.u64 == kStack);
}

void Modes() {
  Set(true, false, "");
  CHECK(title::Report().find("82641000 (AddNative) no call so far") != std::string::npos);
  PPCContext ctx = Call(9);
  sub_82641000(ctx, g_base);
  CheckLeft(ctx, 9, true);
  CHECK(g_own_calls == 0 && g_native_calls == 1 && g_add.mode == title::Mode::kNative);
  ctx = Call(kMostCovered + 1);
  sub_82641000(ctx, g_base);
  CheckLeft(ctx, kMostCovered + 1, true);
  CHECK(g_own_calls == 1 && g_add.counts().declined == 1);
  const uint64_t before = any360::sys::ThreadAllocations().count;
  ctx = Call(9);
  for (int i = 0; i < 100; ++i) {
    ctx.r3.u64 = kWords;
    sub_82641000(ctx, g_base);
  }
  CHECK(any360::sys::ThreadAllocations().count == before);

  for (const char* skip : {"82641000", " 826410f0, 82641000", "all"}) {
    Set(true, false, skip);
    ctx = Call(9);
    sub_82641000(ctx, g_base);
    CheckLeft(ctx, 9, true);
    CHECK(g_own_calls == 1 && g_native_calls == 0);
    ctx = Call(9);
    sub_82641100(ctx, g_base);
    CHECK(g_native_calls == (std::string(skip) == "all" ? 0 : 1));
  }
  Set(false, true, "");
  ctx = Call(9);
  sub_82641000(ctx, g_base);
  CHECK(g_own_calls == 1 && g_native_calls == 0);
}

void Verified() {
  Set(true, true, "");
  for (uint32_t count = 0; count <= kMostCovered; ++count) {
    PPCContext ctx = Call(count);
    sub_82641000(ctx, g_base);
    CheckLeft(ctx, count, true);
  }
  CHECK(g_add.counts().verified == kMostCovered + 1 && g_add.counts().different == 0 && g_add.counts().declined == 0);
  PPCContext ctx = Call(kMostCovered + 1);
  sub_82641000(ctx, g_base);
  CheckLeft(ctx, kMostCovered + 1, true);
  CHECK(g_add.counts().verified == kMostCovered + 1 && g_add.counts().different == 0 && g_add.counts().declined == 1);
  // r3 the function leaves over is no result; counted by its own address.
  ctx = Call(9);
  sub_82641100(ctx, g_base);
  CheckLeft(ctx, 9, false);
  CHECK(g_void.counts().verified == 1 && g_void.counts().different == 0 && g_add.counts().verified == kMostCovered + 1);
  CHECK(title::Report().find("82641000 (AddNative) 1 left to its own code, 65 compared, 0 different") != std::string::npos);
}

void Wrongs() {
  for (const Wrong wrong : {Wrong::kByte, Wrong::kResult, Wrong::kKept, Wrong::kVector, Wrong::kBeside, Wrong::kOwnBeside}) {
    Set(true, true, "");
    g_wrong = wrong;
    PPCContext ctx = Call(9);
    sub_82641000(ctx, g_base);
    CHECK(g_add.counts().verified == 1 && g_add.counts().different == 1);
    // The function's own result stands; what a side wrote outside the ranges named cannot be put back.
    if (wrong != Wrong::kBeside && wrong != Wrong::kOwnBeside) CheckLeft(ctx, 9, true);
    g_wrong = Wrong::kNo;
  }
  for (const Wrong wrong : {Wrong::kDeclineAfterStore, Wrong::kDeclineAfterRegister}) {
    Set(true, true, "");
    g_wrong = wrong;
    PPCContext ctx = Call(kMostCovered + 1);
    sub_82641000(ctx, g_base);
    CHECK(g_add.counts().different == 1);
    CheckLeft(ctx, kMostCovered + 1, true);
    g_wrong = Wrong::kNo;
  }
  Set(true, true, "");
  g_short_ranges = true;
  PPCContext ctx = Call(9);
  sub_82641000(ctx, g_base);
  CHECK(g_add.counts().different == 1);
  g_short_ranges = false;
}

void Bench() {
  Set(true, false, "");
  PPCContext ctx = Call(0);
  double best[2] = {1e9, 1e9};
  const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
  for (int pass = 0; pass < 14; ++pass) {
    constexpr int kCalls = 20'000'000;
    const auto a = std::chrono::steady_clock::now();
    for (int i = 0; i < kCalls; ++i) {
      ctx.r3.u64 = kWords;
      if (pass & 1) sub_82641000(ctx, g_base);
      else AddNative(ctx, g_base);
      asm volatile("" : : "r"(&ctx) : "memory");
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count() / kCalls;
    best[pass & 1] = std::min(best[pass & 1], ns);
  }
  const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
  std::printf("a native that does nothing: called straight %.2f ns, through its binding %.2f ns; %llu allocations\n",
              best[0], best[1], static_cast<unsigned long long>(spent.count));
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::string(argv[1]) == "--bench") return Bench(), 0;
  Modes();
  Verified();
  Wrongs();
  std::printf("host_title_natives_tests: %ld checks, %d failing\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
