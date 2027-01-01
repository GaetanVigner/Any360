// XAPI's handlers over one kernel call (any360/host/xapi_natives.h) with stand-in imports: in the plain, verify and
// bench modes the native runs and each import is called as the native alone calls it, the function's own code never;
// with the natives off the own code runs and no import is called; each handler counts its calls.
// Run: host_xdk_xapi_tests [--bench]
//
// --bench: the handler against its native called directly, over imports that do nothing, best of 25 (ns a call).
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "any360/host/xdk_natives.h"

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    ++g_checks;                                                                       \
    if (!(condition)) {                                                               \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

using any360::host::rexglue::GuestFunction;
using namespace any360::host::rexglue::xdk;
namespace ax = any360::xdk;

constexpr uint32_t kArena = 0x10000, kPcr = 0x1000, kThread = 0x2000, kStack = 0xF000, kObject = 0x8000;
std::vector<uint8_t> g_arena(kArena);
std::vector<uint64_t> g_log;
uint32_t g_status = 0, g_original_calls = 0;

void Import(PPCContext& ctx, int call) {
  g_log.insert(g_log.end(), {uint64_t(call), ctx.r1.u64, ctx.r3.u64, ctx.r4.u64});
  ctx.r3.u64 = g_status;
}
struct TestImports {
  static void DbgBreakPoint(PPCContext& ctx, uint8_t*) { Import(ctx, 17); }
  static void RtlMultiByteToUnicodeN(PPCContext& ctx, uint8_t*) { Import(ctx, 18); }
  static void KeDelayExecutionThread(PPCContext& ctx, uint8_t*) { Import(ctx, 0); }
  static void NtClearEvent(PPCContext& ctx, uint8_t*) { Import(ctx, 1); }
  static void NtClose(PPCContext& ctx, uint8_t*) { Import(ctx, 2); }
  static void NtCreateEvent(PPCContext& ctx, uint8_t*) { Import(ctx, 3); }
  static void NtPulseEvent(PPCContext& ctx, uint8_t*) { Import(ctx, 4); }
  static void NtReleaseMutant(PPCContext& ctx, uint8_t*) { Import(ctx, 5); }
  static void NtReleaseSemaphore(PPCContext& ctx, uint8_t*) { Import(ctx, 6); }
  static void NtSetEvent(PPCContext& ctx, uint8_t*) { Import(ctx, 7); }
  static void NtWaitForSingleObjectEx(PPCContext& ctx, uint8_t*) { Import(ctx, 8); }
  static void NtYieldExecution(PPCContext& ctx, uint8_t*) { Import(ctx, 9); }
  static void RtlInitAnsiString(PPCContext& ctx, uint8_t*) { Import(ctx, 10); }
  static void RtlNtStatusToDosError(PPCContext& ctx, uint8_t*) { Import(ctx, 11); }
  static void XMsgCancelIORequest(PPCContext& ctx, uint8_t*) { Import(ctx, 12); }
  static void XamGetSystemVersion(PPCContext& ctx, uint8_t*) { Import(ctx, 13); }
  static void XamUserCheckPrivilege(PPCContext& ctx, uint8_t*) { Import(ctx, 14); }
  static void XamUserGetSigninState(PPCContext& ctx, uint8_t*) { Import(ctx, 15); }
  static void XamUserGetXUID(PPCContext& ctx, uint8_t*) { Import(ctx, 16); }
};

void Original(PPCContext&, uint8_t*) { ++g_original_calls; }

struct NullImports {
  [[gnu::noinline]] static void DbgBreakPoint(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void KeDelayExecutionThread(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void NtClearEvent(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void NtClose(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void NtCreateEvent(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void NtPulseEvent(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void NtReleaseMutant(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void NtReleaseSemaphore(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void NtSetEvent(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void NtWaitForSingleObjectEx(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void NtYieldExecution(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void RtlInitAnsiString(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void RtlNtStatusToDosError(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void XMsgCancelIORequest(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void XamGetSystemVersion(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void XamUserCheckPrivilege(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void XamUserGetSigninState(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
  [[gnu::noinline]] static void XamUserGetXUID(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
};

struct Handler {
  const char* name;
  void (*bound)(PPCContext&, uint8_t*, GuestFunction);
  void (*tested)(PPCContext&, uint8_t*, GuestFunction);
  void (*alone)(PPCContext&, const ax::Memory&, uint8_t*&);
  void (*timed)(PPCContext&, uint8_t*, GuestFunction);
  void (*direct)(PPCContext&, uint8_t*, GuestFunction);
};
#define HANDLER(name) \
  {#name, &name, &name##With<TestImports>, [](PPCContext& ctx, const ax::Memory& m, uint8_t*& base) { ax::name<TestImports>(ctx, m, base); }, \
   &name##With<NullImports>, \
   [](PPCContext& ctx, uint8_t* base, GuestFunction) { ax::name<NullImports>(ctx, g_memory, base); }}
constexpr Handler kHandlers[] = {
    HANDLER(XapiSetEvent),
    HANDLER(XapiResetEvent),
    HANDLER(XapiPulseEvent),
    HANDLER(XapiReleaseSemaphore),
    HANDLER(XapiReleaseMutex),
    HANDLER(XapiCloseHandle),
    HANDLER(XapiWaitForSingleObject),
    HANDLER(XapiWaitForSingleObjectEx),
    HANDLER(XapiSleep),
    HANDLER(XapiSleepEx),
    HANDLER(XapiSwitchToThread),
    HANDLER(XapiCancelOverlapped),
    HANDLER(XapiSetLastNtError),
    HANDLER(XapiCreateEventA),
    HANDLER(XapiUserGetXuid),
    HANDLER(XapiUserCheckPrivilege),
    HANDLER(XapiDebugBreak),
};

PPCContext Registers() {
  PPCContext ctx{};
  ctx.r1.u64 = kStack, ctx.r13.u64 = kPcr, ctx.r3.u64 = kObject, ctx.r4.u64 = 3, ctx.r5.u64 = kObject + 0x100;
  return ctx;
}
void Memory() {
  std::memset(g_arena.data(), 0, g_arena.size());
  ax::detail::StoreBig32(g_memory, kPcr + 256, kThread);
}

double Time(void (*volatile run)(PPCContext&, uint8_t*, GuestFunction)) {
  constexpr int kCalls = 100000;
  PPCContext ctx = Registers();
  uint8_t* base = g_arena.data();
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < kCalls; ++i) {
    ctx.r3.u64 = kObject, ctx.r4.u64 = 3, ctx.r5.u64 = kObject + 0x100;
    run(ctx, base, &Original);
  }
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kCalls;
}

void Bench() {
  g_mode = Mode::kNative;
  Memory();
  for (const Handler& handler : kHandlers) {
    double handled = 1e30, direct = 1e30;
    for (int r = 0; r < 25; ++r) {
      handled = std::min(handled, Time(handler.timed));
      direct = std::min(direct, Time(handler.direct));
    }
    std::printf("bench %s handler %.2f direct %.2f\n", handler.name, handled, direct);
  }
}

}  // namespace

int main(int argc, char** argv) {
  g_memory.base = g_arena.data();
  g_memory.physical_offset = 0;
  for (const Handler& handler : kHandlers) {
    CHECK(handler.bound != nullptr);  // the real imports link
    uint64_t counted = 0;
    for (const uint32_t status : {0u, 0xC0000008u}) {
      g_status = status;
      Memory();
      PPCContext expected = Registers();
      uint8_t* base = g_arena.data();
      g_log.clear();
      handler.alone(expected, g_memory, base);
      const std::vector<uint64_t> calls = g_log;
      const std::vector<uint8_t> after = g_arena;
      CHECK(!calls.empty());
      for (const Mode mode : {Mode::kNative, Mode::kVerify, Mode::kBench}) {
        g_mode = mode;
        Memory();
        PPCContext ctx = Registers();
        g_log.clear();
        handler.tested(ctx, g_arena.data(), &Original);
        ++counted;
        CHECK(g_log == calls);
        CHECK(ctx.r3.u64 == expected.r3.u64 && ctx.r1.u64 == kStack);
        CHECK(g_arena == after);
        CHECK(g_original_calls == 0);
      }
      g_mode = Mode::kOriginal;
      PPCContext ctx = Registers();
      g_log.clear();
      handler.tested(ctx, g_arena.data(), &Original);
      CHECK(g_original_calls == 1 && g_log.empty());
      g_original_calls = 0;
    }
    CHECK(XapiCalls(handler.name) == counted);
  }
  // MultiByteToWideChar, by the code page of the kernel: the call made once and counted, the title's code when the
  // natives are off.
  const auto convert = [](Mode mode) {
    g_mode = mode;
    Memory();
    g_log.clear();
    PPCContext ctx = Registers();
    ctx.r3.u64 = 0, ctx.r5.u64 = kObject, ctx.r6.u64 = 4, ctx.r7.u64 = kObject + 0x100, ctx.r8.u64 = 8;
    XapiMultiByteToWideCharWith<TestImports>(ctx, g_arena.data(), &Original, 0);
    return ctx.r3.u64;
  };
  g_status = 0;
  CHECK(convert(Mode::kNative) == 4 && g_log.size() == 4 && g_log[0] == 18 && g_original_calls == 0);
  convert(Mode::kOriginal);
  CHECK(g_log.empty() && g_original_calls == 1 && XapiCalls("XapiMultiByteToWideChar") == 1);
  g_original_calls = 0;
  if (argc > 1 && !std::strcmp(argv[1], "--bench")) Bench();
  std::printf("host_xdk_xapi_tests: %ld checks, %d failed\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
