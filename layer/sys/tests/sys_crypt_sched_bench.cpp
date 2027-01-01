// sys_crypt_sched_bench: the reference runtime's `__imp__<name>` against Any360's adapter for crypt_sched.h's calls,
// through the PowerPC ABI on the same registers and guest memory, and the host's own way where it does the same work.
// Prints nanoseconds a call (fastest of the runs) and Any360's host heap a call.
//
//   sys_crypt_sched_bench [repeats]
#include <rex/ppc.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/crypt.h"
#include "any360/sys/crypt_sched.h"
#include "any360/sys/exports.h"
#include "guest_memory.h"

using Function = void (*)(PPCContext& ctx, uint8_t* base);

#define CALLS(X)                                                                            \
  X(XeCryptAesCreateKeySchedule) X(XeCryptAesEncryptOne) X(XeCryptAesDecryptOne)                      \
  X(XeCryptAesCbcEncrypt) X(XeCryptAesCbcDecrypt) X(XeCryptParveEcb) X(XeCryptParveCbcMac) X(XeCryptAesKey)
#define REFERENCE(name) extern "C" void __imp__##name(PPCContext& ctx, uint8_t* base);
CALLS(REFERENCE)

namespace {

constexpr uint32_t kState = 0x40030000, kIn = 0x40010000, kOut = 0x40020000, kKey = 0x40031000, kStack = 0x40100000,
                   kPcr = 0x40000000;
constexpr uint32_t kCalls = 20000;

uint8_t* g_base = nullptr;
uint32_t g_repeats = 9;

Function Native(const char* name) {
  for (unsigned i = 0; i < any360::sys::kExportCount; ++i) {
    if (!std::strcmp(any360::sys::kExports[i].name, name)) return any360::sys::kExports[i].function;
  }
  std::printf("sys_crypt_sched_bench: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

template <class Work>
double Time(Work work) {
  double best = 1e30;
  for (uint32_t r = 0; r < g_repeats; ++r) {
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < kCalls; ++i) work();
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kCalls);
  }
  return best;
}

struct Row {
  const char* name;
  Function reference;
  uint32_t r[8];
};

void Call(PPCContext& ctx, Function f, const uint32_t (&r)[8]) {
  PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (int k = 0; k < 8; ++k) regs[k]->u64 = r[k];
  ctx.r1.u64 = kStack;
  ctx.r13.u64 = kPcr;
  ctx.lr = 0x82000000;
  f(ctx, g_base);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) g_repeats = uint32_t(std::max(1, std::atoi(argv[1])));
  g_base = any360::test::GuestMemory::Get().base();
  for (uint32_t i = 0; i < 0x400; ++i) g_base[kIn + i] = g_base[kKey + i] = uint8_t(i * 7 + 3);
  std::memset(g_base + kState, 0, 0x100);
  std::memset(g_base + kOut, 0, 0x400);

#define ROW(name, ...) {#name, __imp__##name, {__VA_ARGS__}},
  const Row rows[] = {
      ROW(XeCryptAesCreateKeySchedule, kKey, 16, kState)
      ROW(XeCryptAesEncryptOne, kState, kIn, kOut)
      ROW(XeCryptAesDecryptOne, kState, kIn, kOut)
      ROW(XeCryptAesCbcEncrypt, kState, kIn, 256, kOut, kKey)
      ROW(XeCryptAesCbcDecrypt, kState, kIn, 256, kOut, kKey)
      ROW(XeCryptParveEcb, kKey, kIn, kIn, kOut)
      ROW(XeCryptParveCbcMac, kKey, kIn, kKey, kIn, 256, kOut)
      ROW(XeCryptAesKey, kState + 0x400, kKey)
  };
  any360::sys::XeCryptAesCreateKeySchedule({g_base}, kKey, 16, kState);
  std::printf("sys_crypt_sched_bench: ns a call (fastest of %u runs), 256-byte inputs and arrays; original = the "
              "reference runtime's __imp__ (it stubs these: returns at once); speed = original / Any360\n",
              g_repeats);
  std::printf("  %-28s | %10s | %10s %9s %7s | %9s\n", "call", "original", "Any360", "B/call", "allocs", "speed");
  for (const Row& row : rows) {
    const Function native = Native(row.name);
    PPCContext ctx{};
    ctx.fpscr.InitHost();
    const double original = Time([&] { Call(ctx, row.reference, row.r); });
    const auto before = any360::sys::ThreadAllocations();
    const double ours = Time([&] { Call(ctx, native, row.r); });
    const auto spent = any360::sys::ThreadAllocations() - before;
    const double calls = double(kCalls) * g_repeats;
    std::printf("  %-28s | %10.1f | %10.1f %9.1f %7.2f | %8.2fx\n", row.name, original, ours, double(spent.bytes) / calls,
                double(spent.count) / calls, original / ours);
  }
  // The same work by the calls Any360 already had: XeCryptAesKey and XeCryptAesCbc (128-bit).
  const any360::sys::Guest g{g_base};
  constexpr uint32_t kOld = kState + 0x400;
  const double key = Time([&] { any360::sys::XeCryptAesKey(g, kOld, kKey); });
  const double encrypt = Time([&] { any360::sys::XeCryptAesCbc(g, kOld, kIn, 256, kOut, kKey, 1); });
  const double decrypt = Time([&] { any360::sys::XeCryptAesCbc(g, kOld, kIn, 256, kOut, kKey, 0); });
  std::printf("  XeCryptAesKey %.1f ns, XeCryptAesCbc encrypt %.1f ns, decrypt %.1f ns (256 bytes)\n", key, encrypt, decrypt);
  any360::sys::SetAesAccelerated(false);
  const auto before = any360::sys::ThreadAllocations();
  const double portable = Time([&] { any360::sys::XeCryptAesKey(g, kOld, kKey); });
  const auto spent = any360::sys::ThreadAllocations() - before;
  const double calls = double(kCalls) * g_repeats;
  std::printf("  XeCryptAesKey without the AES instructions %.1f ns, %.1f B and %.2f allocations a call\n", portable,
              double(spent.bytes) / calls, double(spent.count) / calls);
  return 0;
}
