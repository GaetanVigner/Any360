// sys_xam_win32_bench: the reference runtime's `__imp__<name>` against Any360's adapter for xam_win32.h's calls,
// through the PowerPC ABI on the same registers and guest memory, and the host's own way where it does the same work.
// Prints nanoseconds a call (fastest of the runs) and Any360's host heap a call. The rows of the calls that return a
// handle, and DuplicateHandle's, include closing it; the last lines give the object manager's own cost and the host's.
//
//   sys_xam_win32_bench [repeats]
#include <rex/ppc.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/exports.h"
#include "any360/sys/objects.h"
#include "guest_memory.h"

#if defined(_WIN32)
#undef CreateEvent
#undef CreateMutant
#undef CreateSemaphore
#endif

using Function = void (*)(PPCContext& ctx, uint8_t* base);

#define BENCH_CALLS(X)                                                                                        \
  X(lstrlenA) X(lstrcpyA) X(lstrcpyW) X(lstrcpynA) X(lstrcpynW) X(lstrcatA) X(lstrcatW) X(SetLastError)       \
  X(CreateEventA) X(CreateMutexA) X(CreateWaitableTimerA) X(OpenMutexA) X(SetEvent) X(ResetEvent)             \
  X(ReleaseMutex) X(SetWaitableTimer) X(CancelWaitableTimer) X(DuplicateHandle) X(GetOverlappedResult)        \
  X(GetSystemTime) X(SystemTimeToFileTime) X(FileTimeToSystemTime) X(QueryPerformanceCounter)
#define REFERENCE(name) extern "C" void __imp__##name(PPCContext& ctx, uint8_t* base);
BENCH_CALLS(REFERENCE)

namespace {

using namespace any360::sys;

constexpr uint32_t kPcr = 0x40000000, kBenchThread = 0x40001000, kStack = 0x40008000, kName = 0x40010000,
                   kOut = 0x40010200, kDue = 0x40010300, kTime = 0x40010400, kSystemTime = 0x40010500,
                   kOverlapped = 0x40010600, kTextA = 0x40011000, kWide = 0x40012000, kBuffer = 0x40013000,
                   kHeap = 0x40100000;
constexpr uint32_t kCharacters = 32;

uint8_t* g_base = nullptr;
uint32_t g_repeats = 9;

Function Native(const char* name) {
  for (unsigned i = 0; i < kExportCount; ++i) {
    if (!std::strcmp(kExports[i].name, name)) return kExports[i].function;
  }
  std::printf("sys_xam_win32_bench: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

struct Row {
  const char* name;
  Function reference;
  uint32_t r[7];
  uint32_t calls;
  void (*prepare)() = nullptr;
  bool closes = false;  // the call returns a handle, closed after each native call
};

struct Measure {
  double ns = 1e30, bytes = 0, allocations = 0;
};

Measure Time(Function f, const Row& row, bool close) {
  Measure m;
  uint64_t bytes = 0, allocations = 0;
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  for (uint32_t r = 0; r < g_repeats; ++r) {
    const AllocCounts before = ThreadAllocations();
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < row.calls; ++i) {
      if (row.prepare) row.prepare();
      PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9};
      for (int k = 0; k < 7; ++k) regs[k]->u64 = row.r[k];
      ctx.r1.u64 = kStack;
      ctx.r13.u64 = kPcr;
      ctx.lr = 0x82000000;
      f(ctx, g_base);
      if (close) Objects().Close(ctx.r3.u32);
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

template <class Work>
double HostTime(Work work) {
  double best = 1e30;
  for (uint32_t r = 0; r < g_repeats; ++r) {
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < 100000; ++i) {
      work();
      asm volatile("" ::: "memory");
    }
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / 100000);
  }
  return best;
}

uint32_t g_named_handle = 0;

uint32_t Invoke(const char* name, uint32_t r3, uint32_t r4, uint32_t r5, uint32_t r6, uint32_t r7, uint32_t r8, uint32_t r9) {
  PPCContext ctx{};
  ctx.r1.u64 = kStack, ctx.r13.u64 = kPcr;
  ctx.r3.u64 = r3, ctx.r4.u64 = r4, ctx.r5.u64 = r5, ctx.r6.u64 = r6, ctx.r7.u64 = r7, ctx.r8.u64 = r8, ctx.r9.u64 = r9;
  Native(name)(ctx, g_base);
  return ctx.r3.u32;
}

// The adapters take each argument from its own register: distinct values, junk in the registers a call ignores.
bool AdaptersReadTheirRegisters() {
  const Guest g{g_base};
  constexpr uint32_t kJunk = 0x5A5A5A5A;
  bool ok = true;
  auto check = [&](bool condition, const char* what) {
    if (!condition) std::printf("FAIL adapter: %s\n", what), ok = false;
  };
  const uint32_t event = Invoke("CreateEventA", kJunk, 0, 1, 0, kJunk, kJunk, kJunk);
  const uint32_t object = Objects().Lookup(event);
  check(object && g.Load8(object) == kSynchronizationEvent && g.Load32(object + 4) == 1, "CreateEventA r4 r5 r6");
  const uint32_t mutex = Invoke("CreateMutexA", kJunk, 0, kName, kJunk, kJunk, kJunk, kJunk);
  const uint32_t opened = Invoke("OpenMutexA", kJunk, kJunk, kName, kJunk, kJunk, kJunk, kJunk);
  check(opened && Objects().Lookup(opened) == Objects().Lookup(mutex), "OpenMutexA r5");
  check(Invoke("DuplicateHandle", kJunk, event, 0xFFFFFFFF, kOut, kJunk, kJunk, 1) == 1 &&
            Objects().Lookup(g.Load32(kOut)) == object && !Objects().Lookup(event),
        "DuplicateHandle r4 r5 r6 r9");
  const uint32_t timer = Invoke("CreateWaitableTimerA", kJunk, 1, 0, kJunk, kJunk, kJunk, kJunk);
  check(Invoke("SetWaitableTimer", timer, kDue, 0, 0, 0, 1, kJunk) == 1 &&
            Invoke("GetLastError", 0, 0, 0, 0, 0, 0, 0) == 50,
        "SetWaitableTimer r3 r4 r8");
  check(Invoke("lstrcpynA", kBuffer, kTextA, 4, kJunk, kJunk, kJunk, kJunk) == kBuffer && !g.Load8(kBuffer + 3),
        "lstrcpynA r3 r4 r5");
  Invoke("SetLastError", 1234, kJunk, kJunk, kJunk, kJunk, kJunk, kJunk);
  check(Invoke("GetLastError", 0, 0, 0, 0, 0, 0, 0) == 1234, "SetLastError r3");
  for (const uint32_t handle : {g.Load32(kOut), mutex, opened, timer}) check(Objects().Close(handle) == 0, "close");
  return ok;
}

void Terminated() { g_base[kBuffer] = g_base[kBuffer + 1] = 0; }

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) g_repeats = std::max(1, std::atoi(argv[1]));
  g_base = any360::test::GuestMemory::Get().base();
  const Guest g{g_base};
  Objects().SetKernelHeap(kHeap, 0x100000);
  Objects().SetGuest(g);
  Objects().Reset();
  g.Store32(kPcr + 0x100, kBenchThread);
  for (uint32_t i = 0; i < kCharacters; ++i) {
    g.Store8(kTextA + i, uint8_t('a' + i % 26));
    g.Store16(kWide + 2 * i, uint16_t('a' + i % 26));
  }
  g.Store8(kTextA + kCharacters, 0);
  g.Store16(kWide + 2 * kCharacters, 0);
  std::memcpy(g.host(kName), "bench_named_mutex", 18);
  g.Store64(kDue, uint64_t(-600'000'000ll));
  g.Store64(kTime, 133000000000000000ull);
  const uint16_t fields[8] = {2024, 6, 0, 15, 12, 30, 30, 500};
  for (uint32_t i = 0; i < 8; ++i) g.Store16(kSystemTime + 2 * i, fields[i]);
  g.Store32(kOverlapped, 0);
  g.Store32(kOverlapped + 4, 4096);

  Objects().CreateEvent(g, kOut, 0, 0, 0);
  const uint32_t event = g.Load32(kOut);
  Objects().CreateMutant(g, kOut, 0, 0, kBenchThread);
  const uint32_t mutex = g.Load32(kOut);
  Objects().CreateTimer(g, kOut, 0, 0);
  const uint32_t timer = g.Load32(kOut);
  const uint32_t mutex_object = Objects().Lookup(mutex);
  static uint32_t owned_mutex;
  owned_mutex = mutex_object;
  static Guest guest{g_base};
  guest = g;
  if (!AdaptersReadTheirRegisters()) return 1;
  g_named_handle = Invoke("CreateMutexA", 0, 0, kName, 0, 0, 0, 0);

#define CALL(name) #name, &__imp__##name
  const Row rows[] = {
      {CALL(lstrlenA), {kTextA}, 100000},
      {CALL(lstrcpyA), {kBuffer, kTextA}, 100000},
      {CALL(lstrcpyW), {kBuffer, kWide}, 100000},
      {CALL(lstrcpynA), {kBuffer, kTextA, 64}, 100000},
      {CALL(lstrcpynW), {kBuffer, kWide, 64}, 100000},
      {CALL(lstrcatA), {kBuffer, kTextA}, 100000, &Terminated},
      {CALL(lstrcatW), {kBuffer, kWide}, 100000, &Terminated},
      {CALL(SetLastError), {87}, 100000},
      {CALL(CreateEventA), {0, 1, 0, 0}, 20000, nullptr, true},
      {CALL(CreateMutexA), {0, 0, 0}, 20000, nullptr, true},
      {CALL(CreateWaitableTimerA), {0, 1, 0}, 20000, nullptr, true},
      {CALL(CreateMutexA), {0, 0, kName}, 20000, nullptr, true},
      {CALL(OpenMutexA), {0, 0, kName}, 20000, nullptr, true},
      {CALL(SetEvent), {event}, 100000},
      {CALL(ResetEvent), {event}, 100000},
      {CALL(ReleaseMutex), {mutex}, 100000,
       [] { guest.Store32(owned_mutex + 4, 0), guest.Store32(owned_mutex + kMutantOwner, kBenchThread); }},
      {CALL(SetWaitableTimer), {timer, kDue, 0, 0, 0, 0}, 100000},
      {CALL(CancelWaitableTimer), {timer}, 100000},
      {CALL(DuplicateHandle), {0xFFFFFFFF, event, 0xFFFFFFFF, 0, 0, 0, 1}, 20000},
      {CALL(GetOverlappedResult), {0, kOverlapped, kOut, 0}, 100000},
      {CALL(GetSystemTime), {kBuffer}, 100000},
      {CALL(SystemTimeToFileTime), {kSystemTime, kOut}, 100000},
      {CALL(FileTimeToSystemTime), {kTime, kBuffer}, 100000},
      {CALL(QueryPerformanceCounter), {kOut}, 100000},
  };

  std::printf("  %-28s | %10s | %10s %9s %7s | %9s\n", "call", "original", "Any360", "B/call", "allocs", "speed");
  for (const Row& row : rows) {
    Row native_row = row;
    // DuplicateHandle: the copy goes to guest memory and is closed in the same call by its own handle.
    const bool duplicate = !std::strcmp(row.name, "DuplicateHandle");
    if (duplicate) native_row.r[3] = kOut;
    const Measure original = Time(row.reference, row, false);
    Measure native;
    if (duplicate) {
      const Function f = Native(row.name);
      PPCContext ctx{};
      native.ns = HostTime([&] {
        ctx.r13.u64 = kPcr, ctx.r3.u64 = 0xFFFFFFFF, ctx.r4.u64 = event, ctx.r5.u64 = 0xFFFFFFFF, ctx.r6.u64 = kOut;
        ctx.r9.u64 = 0;
        f(ctx, g_base);
        Objects().Close(g.Load32(kOut));
      });
      const AllocCounts before = ThreadAllocations();
      f(ctx, g_base);
      Objects().Close(g.Load32(kOut));
      const AllocCounts spent = ThreadAllocations() - before;
      native.bytes = double(spent.bytes), native.allocations = double(spent.count);
    } else {
      native = Time(Native(row.name), native_row, row.closes);
    }
    char name[64];
    std::snprintf(name, sizeof name, "%s%s", row.name, row.r[2] == kName && row.closes ? ", named" : "");
    std::printf("  %-28s | %10.1f | %10.1f %9.1f %7.2f | %8.2fx\n", name, original.ns, native.ns, native.bytes,
                native.allocations, original.ns / native.ns);
  }

  const double close = HostTime([&] {
    Objects().CreateEvent(g, kOut, 0, 0, 0);
    Objects().Close(g.Load32(kOut));
  });
  std::printf("object manager alone: create and close an event %.1f ns\n", close);
  char* const to = reinterpret_cast<char*>(g.host(kBuffer));
  const char* const from = reinterpret_cast<const char*>(g.host(kTextA));
  std::printf("host %u bytes: memcpy %.1f ns\n", kCharacters, HostTime([&] { std::memcpy(to, from, kCharacters + 1); }));
  Objects().Close(g_named_handle);
  return 0;
}
