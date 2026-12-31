// sys_rtl_mem_io_bench: the reference runtime's `__imp__<name>` against Any360's adapter through the PowerPC ABI, for
// the counted-string, query, delete, memory and last-error calls. Nanoseconds a call (fastest of the runs) and the
// host heap a call of Any360's side, with the host's memmove and memset beside the memory calls. The calls that
// allocate guest memory are timed with RtlFreeUnicodeString on Any360's side. NtDeleteFile is timed on a name that
// does not exist.
//
//   sys_rtl_mem_io_bench [repeats]
#include <rex/ppc.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/exports.h"
#include "any360/sys/files.h"
#include "any360/sys/memory.h"
#include "any360/sys/objects.h"
#include "guest_memory.h"

#if defined(_WIN32)
#undef CreateMutant
#undef CreateSemaphore
#endif

using Function = void (*)(PPCContext& ctx, uint8_t* base);

#define BENCH_CALLS(X)                                                                                     \
  X(RtlAnsiStringToUnicodeString) X(RtlAppendStringToString) X(RtlAppendUnicodeStringToString)             \
  X(RtlAppendUnicodeToString) X(RtlCompareUnicodeString) X(RtlCreateUnicodeString)                         \
  X(RtlMultiByteToUnicodeSize) X(RtlUnicodeToMultiByteSize) X(RtlSetLastError) X(NtQuerySemaphore)         \
  X(NtQueryMutant) X(NtDeleteFile) X(XMemCpy) X(XMemCpyStreaming) X(XMemSet)
#define REFERENCE(name) extern "C" void __imp__##name(PPCContext& ctx, uint8_t* base);
BENCH_CALLS(REFERENCE)

namespace {

using namespace any360::sys;

constexpr uint32_t kPcr = 0x40000000, kBenchThread = 0x40001000, kA = 0x40010000, kB = 0x40010100, kOut = 0x40010200,
                   kAttributes = 0x40010300, kAnsi = 0x40010500, kTextA = 0x40011000, kTextB = 0x40012000,
                   kBuffer = 0x40013000, kSource = 0x40020000, kDestination = 0x40040000, kHeap = 0x40100000;
constexpr uint32_t kCharacters = 32;

uint8_t* g_base = nullptr;
uint32_t g_repeats = 9;

Function Native(const char* name) {
  for (unsigned i = 0; i < kExportCount; ++i) {
    if (!std::strcmp(kExports[i].name, name)) return kExports[i].function;
  }
  std::printf("sys_rtl_mem_io_bench: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

struct Measure {
  double ns = 1e30, bytes = 0, allocations = 0;
};

// `prepare` puts the guest inputs back before each call; `after` gives back what a call allocated.
struct Row {
  const char* name;
  Function reference;
  uint64_t r3, r4, r5;
  uint32_t calls;
  void (*prepare)() = nullptr;
  Function after = nullptr;
};

Measure Time(Function f, const Row& row, Function after) {
  Measure m;
  uint64_t bytes = 0, allocations = 0;
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  for (uint32_t r = 0; r < g_repeats; ++r) {
    const AllocCounts before = ThreadAllocations();
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < row.calls; ++i) {
      if (row.prepare) row.prepare();
      ctx.r3.u64 = row.r3, ctx.r4.u64 = row.r4, ctx.r5.u64 = row.r5;
      ctx.r13.u64 = kPcr;
      ctx.lr = 0x82000000;
      f(ctx, g_base);
      if (after) {
        ctx.r3.u64 = row.r3;
        after(ctx, g_base);
      }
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

void Counted(uint32_t at, uint16_t length, uint16_t maximum, uint32_t buffer) {
  const Guest g{g_base};
  g.Store16(at, length);
  g.Store16(at + 2, maximum);
  g.Store32(at + 4, buffer);
}

void EmptyDestination() { Counted(kB, 0, 512, kBuffer); }

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) g_repeats = std::max(1, std::atoi(argv[1]));
  g_base = any360::test::GuestMemory::Get().base();
  const Guest g{g_base};
  Memory().Reset();
  Objects().SetKernelHeap(kHeap, 0x100000);
  Objects().SetGuest(g);
  Objects().Reset();
  Files().Reset();
  Files().Mount("\\Device\\BenchDelete", std::filesystem::temp_directory_path(), false);

  g.Store32(kPcr + 0x100, kBenchThread);
  for (uint32_t i = 0; i < kCharacters; ++i) {
    g.Store16(kTextA + 2 * i, uint16_t('a' + i % 26));
    g.Store16(kTextB + 2 * i, uint16_t('A' + i % 26));
    g.Store8(kAnsi + i, uint8_t('a' + i % 26));
  }
  g.Store16(kTextA + 2 * kCharacters, 0);
  Counted(kA, 2 * kCharacters, 2 * kCharacters + 2, kTextA);
  Counted(kA + 8, 2 * kCharacters, 2 * kCharacters, kTextB);
  Counted(kA + 16, kCharacters, kCharacters, kAnsi);
  const char path[] = "\\Device\\BenchDelete\\any360_sys_rtl_mem_io_bench_none";
  g.Store32(kAttributes, 0);
  g.Store32(kAttributes + 4, kAttributes + 16);
  g.Store32(kAttributes + 8, 0x40);
  Counted(kAttributes + 16, sizeof path - 1, sizeof path - 1, kAttributes + 32);
  std::memcpy(g.host(kAttributes + 32), path, sizeof path - 1);
  std::memset(g.host(kSource), 0x5A, 0x10000);
  Objects().CreateSemaphore(g, kOut, 0, 1, 4);
  const uint32_t semaphore = g.Load32(kOut);
  Objects().CreateMutant(g, kOut, 0, 0, kBenchThread);
  const uint32_t mutant = g.Load32(kOut);
  const Function release = Native("RtlFreeUnicodeString");

#define CALL(name) #name, &__imp__##name
  const Row rows[] = {
      {CALL(RtlAnsiStringToUnicodeString), kB, kA + 16, 0, 100000, &EmptyDestination},
      {CALL(RtlAnsiStringToUnicodeString), kB, kA + 16, 1, 2000, nullptr, release},
      {CALL(RtlAppendStringToString), kB, kA, 0, 100000, &EmptyDestination},
      {CALL(RtlAppendUnicodeStringToString), kB, kA, 0, 100000, &EmptyDestination},
      {CALL(RtlAppendUnicodeToString), kB, kTextA, 0, 100000, &EmptyDestination},
      {CALL(RtlCompareUnicodeString), kA, kA + 8, 1, 100000},
      {CALL(RtlCreateUnicodeString), kB, kTextA, 0, 2000, nullptr, release},
      {CALL(RtlMultiByteToUnicodeSize), kOut, kAnsi, kCharacters, 100000},
      {CALL(RtlUnicodeToMultiByteSize), kOut, kTextA, 2 * kCharacters, 100000},
      {CALL(RtlSetLastError), 87, 0, 0, 100000},
      {CALL(NtQuerySemaphore), semaphore, kOut, 0, 100000},
      {CALL(NtQueryMutant), mutant, kOut, 0, 100000},
      {CALL(NtDeleteFile), kAttributes, 0, 0, 2000},
      {CALL(XMemCpy), kDestination, kSource, 64, 100000},
      {CALL(XMemCpy), kDestination, kSource, 0x10000, 2000},
      {CALL(XMemCpyStreaming), kDestination, kSource, 0x10000, 2000},
      {CALL(XMemSet), kDestination, 0, 64, 100000},
      {CALL(XMemSet), kDestination, 0, 0x10000, 2000},
  };

  std::printf("  %-28s | %10s | %10s %9s %7s | %9s\n", "call", "original", "Any360", "B/call", "allocs", "speed");
  for (const Row& row : rows) {
    const Measure original = Time(row.reference, row, nullptr);
    const Measure native = Time(Native(row.name), row, row.after);
    char name[64];
    std::snprintf(name, sizeof name, "%s, r5 %llu", row.name, static_cast<unsigned long long>(row.r5));
    std::printf("  %-28s | %10.1f | %10.1f %9.1f %7.2f | %8.2fx\n", name, original.ns, native.ns, native.bytes,
                native.allocations, original.ns / native.ns);
  }

  for (const uint32_t size : {64u, 0x10000u}) {
    const uint32_t calls = size > 64 ? 2000 : 100000;
    double copy = 1e30, set = 1e30;
    for (uint32_t r = 0; r < g_repeats; ++r) {
      auto start = std::chrono::steady_clock::now();
      for (uint32_t i = 0; i < calls; ++i) {
        std::memmove(g.host(kDestination), g.host(kSource), size);
        asm volatile("" ::: "memory");
      }
      copy = std::min(copy, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / calls);
      start = std::chrono::steady_clock::now();
      for (uint32_t i = 0; i < calls; ++i) {
        std::memset(g.host(kDestination), 0, size);
        asm volatile("" ::: "memory");
      }
      set = std::min(set, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / calls);
    }
    std::printf("host %u bytes: memmove %.1f ns, memset %.1f ns\n", size, copy, set);
  }
  return 0;
}
