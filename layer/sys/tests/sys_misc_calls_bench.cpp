// sys_misc_calls_bench: the reference runtime's `__imp__<name>` against Any360's adapter for misc_calls.h's calls, through
// the PowerPC ABI on the same registers and guest memory. Nanoseconds a call (fastest of the runs) and Any360's host
// heap a call. NtQueryIoCompletion's port holds one packet; LocalAlloc's row frees the block, LocalFree's allocates it.
//
//   sys_misc_calls_bench [repeats]
#include <rex/ppc.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/config.h"
#include "any360/sys/exports.h"
#include "any360/sys/memory.h"
#include "any360/sys/misc_calls.h"
#include "any360/sys/objects.h"
#include "any360/sys/pool.h"
#include "guest_memory.h"

#if defined(_WIN32)
#undef CreateEvent
#undef CreateMutant
#undef CreateSemaphore
#endif

using Function = void (*)(PPCContext& ctx, uint8_t* base);

#define BENCH_CALLS(X)                                                                                         \
  X(MultiByteToWideChar) X(WideCharToMultiByte) X(wsprintfA) X(wsprintfW) X(IsBadReadPtr) X(IsBadWritePtr)     \
  X(LocalAlloc) X(LocalFree) X(FileTimeToLocalFileTime) X(GetLocalTime) X(_scprintf) X(_scwprintf)             \
  X(_vscprintf) X(RtlUniform) X(KeInitializeMutant) X(KeReleaseMutant) X(KeCancelTimer)                        \
  X(XAudioGetDuckerAttackTime) X(XAudioGetDuckerHoldTime) X(XAudioGetDuckerLevel)                              \
  X(XAudioGetDuckerReleaseTime) X(XAudioGetDuckerThreshold)                                                     \
  X(KeStallExecutionProcessor) X(NtQueryTimer) X(NtQueryIoCompletion)
#define REFERENCE(name) extern "C" void __imp__##name(PPCContext& ctx, uint8_t* base);
BENCH_CALLS(REFERENCE)

namespace {

using namespace any360::sys;

constexpr uint32_t kPcr = 0x40000000, kBenchThread = 0x40001000, kStack = 0x40008000, kOut = 0x40010200,
                   kDue = 0x40010300, kTime = 0x40010400, kTextA = 0x40011000, kWide = 0x40012000,
                   kBuffer = 0x40013000, kFmtA = 0x40014000, kFmtW = 0x40014100, kList = 0x40014200,
                   kMutantAt = 0x40014300, kHeap = 0x40100000;
constexpr uint32_t kCharacters = 32;

uint8_t* g_base = nullptr;
uint32_t g_repeats = 9;

struct Row {
  const char* name;
  Function reference;
  uint64_t r[8];
  uint32_t calls;
  void (*prepare)() = nullptr;
  void (*after)(uint32_t result) = nullptr;  // run after each native call
};

struct Measure {
  double ns = 1e30, bytes = 0, allocations = 0;
};

Measure Time(Function f, const Row& row, bool native) {
  Measure m;
  uint64_t bytes = 0, allocations = 0;
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  for (uint32_t r = 0; r < g_repeats; ++r) {
    const AllocCounts before = ThreadAllocations();
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < row.calls; ++i) {
      if (row.prepare) row.prepare();
      PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
      for (int k = 0; k < 8; ++k) regs[k]->u64 = row.r[k];
      ctx.r1.u64 = kStack;
      ctx.r13.u64 = kPcr;
      ctx.lr = 0x82000000;
      f(ctx, g_base);
      if (native && row.after) row.after(ctx.r3.u32);
    }
    const double ns =
        std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / row.calls;
    const AllocCounts spent = ThreadAllocations() - before;
    bytes += spent.bytes, allocations += spent.count;
    m.ns = std::min(m.ns, ns);
  }
  const double calls = double(row.calls) * g_repeats;
  m.bytes = double(bytes) / calls, m.allocations = double(allocations) / calls;
  return m;
}

Function Native(const char* name) {
  for (unsigned i = 0; i < kExportCount; ++i) {
    if (!std::strcmp(kExports[i].name, name)) return kExports[i].function;
  }
  std::printf("sys_misc_calls_bench: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

uint32_t g_timer_object = 0;

uint32_t Invoke(const char* name, std::initializer_list<uint64_t> values) {
  PPCContext ctx{};
  ctx.r1.u64 = kStack, ctx.r13.u64 = kPcr;
  PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  unsigned k = 0;
  for (const uint64_t value : values) regs[k++]->u64 = value;
  for (; k < 8; ++k) regs[k]->u64 = 0x5A5A5A5A;
  Native(name)(ctx, g_base);
  return ctx.r3.u32;
}

// The adapters take each argument from its own register, with junk in the registers a call ignores.
bool AdaptersReadTheirRegisters(Guest g, uint32_t pages, uint32_t timer, uint32_t port) {
  bool ok = true;
  auto check = [&](bool condition, const char* what) {
    if (!condition) std::printf("FAIL adapter: %s\n", what), ok = false;
  };
  check(Invoke("MultiByteToWideChar", {65001, 0, kTextA, 3, kBuffer, 8}) == 3 && g.Load16(kBuffer + 4) == 'c',
        "MultiByteToWideChar");
  check(Invoke("WideCharToMultiByte", {0, 0, kWide, 3, kBuffer, 8, 0, kOut}) == 3 && g.Load8(kBuffer + 2) == 'c' &&
            !g.Load32(kOut),
        "WideCharToMultiByte");
  check(Invoke("wsprintfA", {kBuffer, kFmtA, kTextA, 7}) == kCharacters + 2 &&
            g.Load8(kBuffer + kCharacters + 1) == '7',
        "wsprintfA");
  check(Invoke("wsprintfW", {kBuffer, kFmtW, kWide, 7}) == kCharacters + 2, "wsprintfW");
  check(!Invoke("IsBadReadPtr", {pages, 16}) && Invoke("IsBadWritePtr", {0, 16}) == 1, "IsBadReadPtr / WritePtr");
  const uint32_t block = Invoke("LocalAlloc", {0x40, 32});
  check(block && !Invoke("LocalFree", {block}), "LocalAlloc / LocalFree");
  check(Invoke("FileTimeToLocalFileTime", {kTime, kOut}) == 1 && g.Load64(kOut), "FileTimeToLocalFileTime");
  Invoke("GetLocalTime", {kBuffer});
  check(g.Load16(kBuffer) >= 2024, "GetLocalTime");
  check(Invoke("_scprintf", {kFmtA, kTextA, 7}) == kCharacters + 2, "_scprintf");
  check(Invoke("_scwprintf", {kFmtW, kWide, 7}) == kCharacters + 2, "_scwprintf");
  check(Invoke("_vscprintf", {kFmtA, kList}) == kCharacters + 6, "_vscprintf");
  g.Store32(kOut, 0);
  check(Invoke("RtlUniform", {kOut}) == 2147483587u, "RtlUniform");
  Invoke("KeInitializeMutant", {kMutantAt, 1});
  check(g.Load32(kMutantAt + kMutantOwner) == kBenchThread, "KeInitializeMutant");
  check(!Invoke("KeReleaseMutant", {kMutantAt, 1, 0, 0}) && g.Load32(kMutantAt + 4) == 1 &&
            !g.Load8(kMutantAt + kMutantAbandoned),
        "KeReleaseMutant");
  check(!Invoke("NtQueryTimer", {timer, kBuffer}) && g.Load64(kBuffer) && !g.Load8(kBuffer + 8), "NtQueryTimer");
  check(Invoke("KeCancelTimer", {g_timer_object}) == 1, "KeCancelTimer");
  Objects().SetTimer(g, g_timer_object, -600'000'000'000ll, 0);
  check(!Invoke("NtQueryIoCompletion", {port, kOut}) && g.Load32(kOut) == 1, "NtQueryIoCompletion");
  return ok;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) g_repeats = std::max(1, std::atoi(argv[1]));
  g_base = any360::test::GuestMemory::Get().base();
  static Guest guest{nullptr};
  guest.base = g_base;
  const Guest g = guest;
  Objects().SetKernelHeap(kHeap, 0x100000);
  Objects().SetGuest(g);
  Objects().Reset();
  Memory().Reset({{0x48000000, 0x1000000, 0x1000, false}});
  Pool().Reset();
  g.Store32(kPcr + 0x100, kBenchThread);
  for (uint32_t i = 0; i < kCharacters; ++i) {
    g.Store8(kTextA + i, uint8_t('a' + i % 26));
    g.Store16(kWide + 2 * i, uint16_t('a' + i % 26));
  }
  g.Store8(kTextA + kCharacters, 0);
  g.Store16(kWide + 2 * kCharacters, 0);
  std::memcpy(g.host(kFmtA), "%s=%d", 6);
  for (uint32_t i = 0; i < 6; ++i) g.Store16(kFmtW + 2 * i, uint16_t("%s=%d"[i]));
  g.Store64(kList, kTextA);
  g.Store64(kList + 8, 12345);
  g.Store64(kTime, 133000000000000000ull);

  Objects().CreateTimer(g, kOut, 0, 0);
  const uint32_t timer = g.Load32(kOut);
  g_timer_object = Objects().Lookup(timer);
  Objects().SetTimer(g, g_timer_object, -600'000'000'000ll, 0);
  Objects().CreateIoCompletion(g, kOut);
  const uint32_t port = g.Load32(kOut);
  Objects().SetIoCompletion(g, port, 1, 2, 0, 3);
  g.Store32(kOut, 0);
  g.Store32(kOut + 4, 0x10000);
  Memory().AllocateVirtual(g, kOut, kOut + 4, kMemReserve | kMemCommit, kPageReadWrite, 0);
  const uint32_t pages = g.Load32(kOut);
  // A held block keeps the LocalAlloc rows' slab from being released and made again.
  Pool().Allocate(g, 64, kLocalTag);

  if (!AdaptersReadTheirRegisters(g, pages, timer, port)) return 1;
  // The local-time rows are measured in a zone with daylight saving (Central Europe), their longest path.
  const uint32_t zone[7] = {uint32_t(-60), 0x43455400, 0x43455354, 0x0A050003, 0x03050002, 0, uint32_t(-60)};
  std::memcpy(Console().time_zone, zone, sizeof zone);
#define CALL(name) #name, &__imp__##name
  Row rows[] = {
      {CALL(MultiByteToWideChar), {65001, 0, kTextA, kCharacters, kBuffer, 64}, 100000},
      {CALL(WideCharToMultiByte), {65001, 0, kWide, kCharacters, kBuffer, 64, 0, 0}, 100000},
      {CALL(wsprintfA), {kBuffer, kFmtA, kTextA, 12345}, 100000},
      {CALL(wsprintfW), {kBuffer, kFmtW, kWide, 12345}, 100000},
      {CALL(IsBadReadPtr), {pages, 4096}, 100000},
      {CALL(IsBadWritePtr), {pages, 4096}, 100000},
      {CALL(LocalAlloc), {0x40, 64}, 100000, nullptr, [](uint32_t block) { Pool().Free(guest, block); }},
      {CALL(LocalFree), {0}, 100000},
      {CALL(FileTimeToLocalFileTime), {kTime, kOut}, 100000},
      {CALL(GetLocalTime), {kBuffer}, 100000},
      {CALL(_scprintf), {kFmtA, kTextA, 12345}, 100000},
      {CALL(_scwprintf), {kFmtW, kWide, 12345}, 100000},
      {CALL(_vscprintf), {kFmtA, kList}, 100000},
      {CALL(RtlUniform), {kOut}, 100000},
      {CALL(XAudioGetDuckerAttackTime), {}, 100000},
      {CALL(XAudioGetDuckerHoldTime), {}, 100000},
      {CALL(XAudioGetDuckerLevel), {}, 100000},
      {CALL(XAudioGetDuckerReleaseTime), {}, 100000},
      {CALL(XAudioGetDuckerThreshold), {}, 100000},
      {CALL(KeInitializeMutant), {kMutantAt, 0}, 100000},
      {CALL(KeReleaseMutant), {kMutantAt, 1, 0, 0}, 100000,
       [] { guest.Store32(kMutantAt + 4, 0), guest.Store32(kMutantAt + kMutantOwner, kBenchThread); }},
      {CALL(NtQueryTimer), {timer, kBuffer}, 100000},
      // The row arms the timer before each cancel, on both sides.
      {CALL(KeCancelTimer), {g_timer_object}, 100000,
       [] { Objects().SetTimer(guest, g_timer_object, -600'000'000'000ll, 0); }},
      {CALL(KeStallExecutionProcessor), {1}, 2000},
      {CALL(NtQueryIoCompletion), {port, kOut}, 100000},
  };

  std::printf("  %-28s | %10s | %10s %9s %7s | %9s\n", "call", "original ns", "Any360 ns", "bytes", "allocs", "speed");
  for (Row& row : rows) {
    const bool free_row = !std::strcmp(row.name, "LocalFree");
    const Measure original = Time(row.reference, row, false);
    Measure native;
    if (free_row) {
      // The block LocalFree takes comes from LocalAlloc's own allocator each call.
      static Function release;
      release = Native(row.name);
      PPCContext ctx{};
      double best = 1e30;
      AllocCounts spent{};
      for (uint32_t r = 0; r < g_repeats; ++r) {
        const AllocCounts before = ThreadAllocations();
        const auto start = std::chrono::steady_clock::now();
        for (uint32_t i = 0; i < row.calls; ++i) {
          ctx.r13.u64 = kPcr, ctx.r3.u64 = Pool().Allocate(g, 64, kLocalTag);
          release(ctx, g_base);
        }
        best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() /
                                  row.calls);
        spent = ThreadAllocations() - before;
      }
      native.ns = best;
      native.bytes = double(spent.bytes) / row.calls, native.allocations = double(spent.count) / row.calls;
    } else {
      native = Time(Native(row.name), row, true);
    }
    std::printf("  %-28s | %10.1f | %10.1f %9.1f %7.2f | %8.2fx\n", row.name, original.ns, native.ns, native.bytes,
                native.allocations, original.ns / native.ns);
  }
  return 0;
}
