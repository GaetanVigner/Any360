// sys_wait_bench: the system calls a title waits in, through the PowerPC ABI, with real guest threads made by the
// reference runtime (tool mode, as sys_kernel_bench): the reference's `__imp__<name>` and Any360's adapter.
//
//   fast     calls that return at once, with the logs a title's host sets and without, and what they cannot do without
//   threads  the same from 1 to 4 threads at once, on an event each and on one event
//   timeout  a 1 ms time-out that expires
//   sleep    delays and expiring waits of 1 to 16 ms from 1, 4 and 16 threads at once, HiresSleep off and on
//   wake     a sleeping waiter released by another thread's NtSetEvent or NtPulseEvent, 1 to 8 pairs of threads
//   alert    the alertable delays of `sleep` alone
//   jitter   `alert` with 0 to 1 ms of spinning, not timed, before each delay: delays that do not start on the tick the
//            previous one ended on
//   apc      an alertable delay ended by an APC another thread queues, HiresSleep off and on
//   prim     host primitives alone: a signalled thread's wake on a condition variable, on an event, and on an event
//            beside a waitable timer, 1 and 2 pairs of threads, and 1 pair beside a spinning thread
//   pair1    1 pair of `wake`, off and on in turn 8 times, each turn beside the host primitives of `prim`: the condition
//            variable (off), the event beside the armed timer (on) and the event alone
//   idle     waiters on events nobody signals
//   section  2, 4 and 8 threads on one critical section: held long enough that a waiter sleeps (latency from the owner's
//            call to RtlLeaveCriticalSection to the waiter's RtlEnterCriticalSection returning), and held briefly;
//            processor time inside the two calls, and Any360's host allocations inside them
//   limiter  a zero-delay loop to a 16.1 ms deadline after 5 ms of work
//   poll     a zero-delay loop on a flag another thread sets 0.1-12 ms after it was consumed, with nothing or 0.5 ms of
//            work between two waits
//
// Processor time is QueryThreadCycleTime over the thread's cycles a nanosecond of a spin measured at start. "asleep" is
// 1 - processor time / time inside the waits (time ready and not running counts as asleep).
//
//   sys_wait_bench [sections] [affinity mask, hexadecimal] [critical section spin before sleeping, ns]
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/exports.h"
#include "any360/sys/guest.h"
#include "any360/sys/objects.h"
#include "any360/sys/precise_wait.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/spin_pacer.h"
#include "any360/sys/threading.h"
#include "any360/sys/timer_resolution.h"

#include <windows.h>

#define WAIT_CALLS(X)                                                                                          \
  X(NtCreateEvent) X(NtSetEvent) X(NtPulseEvent) X(NtWaitForSingleObjectEx) X(KeWaitForMultipleObjects)        \
  X(ObReferenceObjectByHandle) X(KeDelayExecutionThread) X(NtYieldExecution) X(KeWaitForSingleObject)          \
  X(NtCreateSemaphore) X(NtReleaseSemaphore) X(NtClose) X(NtQueueApcThread)                                    \
  X(RtlInitializeCriticalSection) X(RtlEnterCriticalSection) X(RtlLeaveCriticalSection)

#define REFERENCE(name) extern "C" void __imp__##name(PPCContext& ctx, uint8_t* base);
WAIT_CALLS(REFERENCE)

namespace {

namespace sys = any360::sys;
using any360::sys::AllocCounts;
using any360::sys::Guest;
using any360::sys::ThreadAllocations;
using Function = void (*)(PPCContext&, uint8_t*);
using Clock = std::chrono::steady_clock;
using std::chrono::microseconds;
using std::chrono::milliseconds;
using std::chrono::nanoseconds;

constexpr uint32_t kEntry = 0x82000000, kWorker = 0x82000004, kApcRoutine = 0x82000008, kPlace = 0x82001234;
constexpr uint32_t kUserApcStatus = 0xC0;
constexpr uint32_t kTimeoutStatus = 0x102;

struct Calls {
  const char* name;
  bool any360;
#define FIELD(name) Function name;
  WAIT_CALLS(FIELD)
#undef FIELD
};

Function Native(const char* name) {
  for (unsigned i = 0; i < sys::kExportCount; ++i) {
    if (!std::strcmp(sys::kExports[i].name, name)) return sys::kExports[i].function;
  }
  std::printf("sys_wait_bench: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

Calls g_reference, g_native;
const char* g_sections = nullptr;
DWORD_PTR g_affinity = 0;
double g_cycles_per_ns = 0;
std::atomic<bool> g_done{false};

bool Wanted(const char* section) { return !g_sections || std::strstr(g_sections, section) || !std::strcmp(g_sections, "all"); }

uint64_t Cycles() {
  ULONG64 c = 0;
  QueryThreadCycleTime(GetCurrentThread(), &c);
  return c;
}
double CpuNs(uint64_t cycles) { return double(cycles) / g_cycles_per_ns; }
double Ns(Clock::duration d) { return std::chrono::duration<double, std::nano>(d).count(); }
int64_t Now() { return std::chrono::duration_cast<nanoseconds>(Clock::now().time_since_epoch()).count(); }

uint32_t Call(Function f, PPCContext& ctx, uint8_t* base, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0,
              uint32_t e = 0, uint32_t f6 = 0, uint32_t g = 0, uint32_t h = 0) {
  ctx.r3.u64 = a, ctx.r4.u64 = b, ctx.r5.u64 = c, ctx.r6.u64 = d;
  ctx.r7.u64 = e, ctx.r8.u64 = f6, ctx.r9.u64 = g, ctx.r10.u64 = h;
  f(ctx, base);
  return ctx.r3.u32;
}

struct Spread {
  std::vector<double> values;
  double At(double share) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    return values[std::min(values.size() - 1, size_t(double(values.size()) * share))];
  }
};

struct Job {
  std::function<void(PPCContext&, uint8_t*)> run;
  std::atomic<bool> finished{false};
};
std::vector<std::unique_ptr<Job>> g_jobs;
std::vector<rex::system::object_ref<rex::system::XThread>> g_threads;

void Worker(PPCContext& ctx, uint8_t* base) {
  Job& job = *g_jobs[ctx.r3.u32];
  job.run(ctx, base);
  job.finished = true;
}

Job* Start(std::function<void(PPCContext&, uint8_t*)> run) {
  const uint32_t index = uint32_t(g_jobs.size());
  g_jobs.push_back(std::make_unique<Job>());
  g_jobs.back()->run = std::move(run);
  auto thread = rex::system::make_object<rex::system::XThread>(rex::Runtime::instance()->kernel_state(), 256 * 1024, 0,
                                                              kWorker, index, 0, true, true);
  if (thread->Create() != 0) {
    std::printf("sys_wait_bench: cannot create a guest thread\n");
    std::_Exit(2);
  }
  g_threads.push_back(std::move(thread));
  return g_jobs.back().get();
}

void Join(const std::vector<Job*>& jobs) {
  for (Job* job : jobs) {
    while (!job->finished) std::this_thread::sleep_for(milliseconds(5));
  }
}

uint32_t Block(uint32_t size = 0x1000) {
  auto* memory = rex::Runtime::instance()->memory();
  const uint32_t at = memory->SystemHeapAlloc(size, 0x1000);
  std::memset(memory->virtual_membase() + at, 0, size);
  return at;
}

struct Events {
  uint32_t block = 0, handles[4] = {}, objects = 0, timeout = 0, wait_blocks = 0;
};

Events MakeEvents(const Calls& calls, PPCContext& ctx, uint8_t* base, uint32_t type, uint32_t initial, int64_t timeout) {
  const Guest g{base};
  Events e;
  e.block = Block();
  e.objects = e.block + 0x40, e.timeout = e.block + 0x60, e.wait_blocks = e.block + 0x100;
  for (uint32_t i = 0; i < 4; ++i) {
    Call(calls.NtCreateEvent, ctx, base, e.block + 4 * i, 0, type, initial);
    e.handles[i] = g.Load32(e.block + 4 * i);
    const uint32_t status = Call(calls.ObReferenceObjectByHandle, ctx, base, e.handles[i], 0, e.objects + 4 * i);
    if (status) std::printf("sys_wait_bench: %s: no object for a handle (%08X)\n", calls.name, status);
  }
  g.Store64(e.timeout, uint64_t(timeout));
  return e;
}

uint32_t WaitOne(const Calls& calls, PPCContext& ctx, uint8_t* base, const Events& e, uint32_t timeout) {
  return Call(calls.NtWaitForSingleObjectEx, ctx, base, e.handles[0], 1, 0, timeout);
}
uint32_t WaitFour(const Calls& calls, PPCContext& ctx, uint8_t* base, const Events& e, uint32_t timeout) {
  return Call(calls.KeWaitForMultipleObjects, ctx, base, 4, e.objects, 1, 3, 1, 0, timeout, e.wait_blocks);
}

// --- fast paths ---

void FastRow(const char* name, const Calls& calls, const std::function<uint32_t()>& call) {
  constexpr uint32_t kCalls = 20000, kRuns = 9;
  double best = 1e30;
  uint32_t status = 0;
  AllocCounts spent{};
  for (uint32_t r = 0; r < kRuns; ++r) {
    const AllocCounts before = ThreadAllocations();
    const auto start = Clock::now();
    for (uint32_t i = 0; i < kCalls; ++i) status = call();
    best = std::min(best, Ns(Clock::now() - start) / kCalls);
    spent = ThreadAllocations() - before;
  }
  std::printf("fast    | %-46s | %-9s | %8.1f ns a call | r3 %08X", name, calls.name, best, status);
  if (calls.any360) std::printf(" | %.1f B, %.2f allocations", double(spent.bytes) / kCalls, double(spent.count) / kCalls);
  std::printf("\n");
}

// The least a wait on a handle does: the adapter's call, the handle's object, one atomic exchange on its state.
[[gnu::noinline]] void Nothing(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
[[gnu::noinline]] void LookupAndExchange(PPCContext& ctx, uint8_t* base) {
  const uint32_t object = sys::Objects().Lookup(ctx.r3.u32);
  ctx.r3.u64 = object ? std::atomic_ref(*reinterpret_cast<uint32_t*>(base + object + 4)).exchange(0) : 1;
}

void Floors(PPCContext& ctx, uint8_t* base) {
  const Events e = MakeEvents(g_native, ctx, base, 1, 0, 0);
  FastRow("floor: a call that does nothing", g_native, [&] { return Call(&Nothing, ctx, base, e.handles[0], 1, 0, e.timeout); });
  FastRow("floor: call, handle, one exchange", g_native,
          [&] { return Call(&LookupAndExchange, ctx, base, e.handles[0], 1, 0, e.timeout); });
}

void Fast(PPCContext& ctx, uint8_t* base) {
  Floors(ctx, base);
  for (const Calls* calls : {&g_reference, &g_native}) {
    const Guest g{base};
    const Events one = MakeEvents(*calls, ctx, base, 0, 1, 0);
    const Events reset = MakeEvents(*calls, ctx, base, 1, 0, 0);
    const uint32_t many = Block();
    Call(calls->NtCreateSemaphore, ctx, base, many, 0, 0x7FFFFFFF, 0x7FFFFFFF);
    const uint32_t semaphore = g.Load32(many);
    FastRow("NtWaitForSingleObjectEx, signalled", *calls, [&] { return WaitOne(*calls, ctx, base, one, 0); });
    FastRow("NtWaitForSingleObjectEx, semaphore", *calls,
            [&] { return Call(calls->NtWaitForSingleObjectEx, ctx, base, semaphore, 1, 0, 0); });
    FastRow("NtSetEvent + NtWaitForSingleObjectEx, auto", *calls, [&] {
      Call(calls->NtSetEvent, ctx, base, reset.handles[0], 0);
      return WaitOne(*calls, ctx, base, reset, reset.timeout);
    });
    FastRow("NtSetEvent, auto, already set", *calls, [&] { return Call(calls->NtSetEvent, ctx, base, reset.handles[1], 0); });
    const uint32_t object = g.Load32(one.objects);
    FastRow("KeWaitForSingleObject, signalled", *calls,
            [&] { return Call(calls->KeWaitForSingleObject, ctx, base, object, 3, 1, 0, 0); });
    FastRow("NtCreateEvent + NtClose", *calls, [&] {
      Call(calls->NtCreateEvent, ctx, base, many + 16, 0, 1, 0);
      return Call(calls->NtClose, ctx, base, g.Load32(many + 16));
    });
    if (calls->any360) {
      sys::Objects().SetWaitLog([](const std::string&) {});
      sys::Threads().SetStackLog([](const std::string&) {}, milliseconds(2000), false);
      FastRow("NtWaitForSingleObjectEx, signalled, logs on", *calls, [&] { return WaitOne(*calls, ctx, base, one, 0); });
      sys::Objects().SetWaitLog(nullptr);
      sys::Threads().SetStackLog(nullptr, milliseconds(2000), false);
    }
    const Events clear = MakeEvents(*calls, ctx, base, 0, 0, 0);
    const Events set = MakeEvents(*calls, ctx, base, 0, 1, 0);
    FastRow("NtWaitForSingleObjectEx, unsignalled, 0 time-out", *calls,
            [&] { return WaitOne(*calls, ctx, base, clear, clear.timeout); });
    FastRow("KeWaitForMultipleObjects, 4, signalled", *calls,
            [&] { return WaitFour(*calls, ctx, base, set, set.timeout); });
    FastRow("KeWaitForMultipleObjects, 4, unsignalled, 0", *calls,
            [&] { return WaitFour(*calls, ctx, base, clear, clear.timeout); });
  }
}

// Several threads calling at once for half a second: an event each (or one for all), signalled for ever or never.
void Together(const Calls& calls, PPCContext& main, uint8_t* base, int count, bool shared, bool signalled) {
  constexpr auto kLength = milliseconds(500);
  std::vector<Events> events;
  for (int i = 0; i < count; ++i) events.push_back(MakeEvents(calls, main, base, 0, signalled, 0));
  std::vector<double> ns(count);
  std::atomic<int> ready{0};
  std::vector<Job*> jobs;
  for (int i = 0; i < count; ++i) {
    const Events e = events[shared ? 0 : i];
    double* a_call = &ns[i];
    jobs.push_back(Start([=, &calls, &ready](PPCContext& ctx, uint8_t* memory) {
      ++ready;
      while (ready.load() < count) {
      }
      uint64_t made = 0;
      const auto start = Clock::now();
      const uint64_t c = Cycles();
      while (Clock::now() - start < kLength) {
        for (int k = 0; k < 256; ++k) WaitOne(calls, ctx, memory, e, e.timeout);
        made += 256;
      }
      *a_call = CpuNs(Cycles() - c) / double(made);
    }));
  }
  Join(jobs);
  double sum = 0;
  for (const double n : ns) sum += n;
  std::printf("threads | NtWaitForSingleObjectEx, %-11s | %-9s | %d threads, %-13s | %8.1f ns of processor a call\n",
              signalled ? "signalled" : "unsignalled", calls.name, count, shared ? "one event" : "an event each", sum / count);
}

// --- a time-out that expires ---

void Timeouts() {
  constexpr int kCalls = 1000;
  for (const Calls* calls : {&g_reference, &g_native}) {
    for (int which = 0; which < 3; ++which) {
      const char* name = which == 0   ? "NtWaitForSingleObjectEx"
                         : which == 1 ? "KeWaitForMultipleObjects, 4"
                                      : "KeDelayExecutionThread";
      Join({Start([=](PPCContext& ctx, uint8_t* base) {
        const Events e = MakeEvents(*calls, ctx, base, 0, 0, -10000);
        Spread achieved;
        achieved.values.reserve(kCalls);
        uint64_t cycles = 0;
        double wall = 0;
        uint32_t status = 0;
        const AllocCounts before = ThreadAllocations();
        for (int i = 0; i < kCalls; ++i) {
          const auto start = Clock::now();
          const uint64_t c = Cycles();
          if (which == 0) {
            status = WaitOne(*calls, ctx, base, e, e.timeout);
          } else if (which == 1) {
            status = WaitFour(*calls, ctx, base, e, e.timeout);
          } else {
            status = Call(calls->KeDelayExecutionThread, ctx, base, 1, 0, e.timeout);
          }
          cycles += Cycles() - c;
          const double ns = Ns(Clock::now() - start);
          wall += ns;
          achieved.values.push_back(ns / 1e6);
        }
        const AllocCounts spent = ThreadAllocations() - before;
        std::printf("timeout | %-28s | %-9s | 1 thread | achieved median %.3f ms, p99 %.3f ms (late %.3f / %.3f) | "
                    "%.1f us of processor a call, %.2f ms/s | asleep %.1f%% | r3 %08X",
                    name, calls->name, achieved.At(0.5), achieved.At(0.99), achieved.At(0.5) - 1, achieved.At(0.99) - 1,
                    CpuNs(cycles) / kCalls / 1e3, CpuNs(cycles) / wall * 1e3, 100 * (1 - CpuNs(cycles) / wall), status);
        if (calls->any360) std::printf(" | %.2f allocations", double(spent.count) / kCalls);
        std::printf("\n");
      })});
    }
  }
}

// --- sleeps of 1 to 16 ms, HiresSleep off and on ---

void Sleep(const Calls& calls, PPCContext& main, uint8_t* base, const char* side, int which, int ms, int count,
           bool jitter) {
  constexpr int kSamples = 400;
  struct Sleeper {
    Events e;
    Spread achieved;
    uint64_t cycles = 0, allocations = 0;
    int early = 0, other = 0;
  };
  std::vector<std::unique_ptr<Sleeper>> sleepers;
  std::vector<Job*> jobs;
  std::atomic<int> ready{0};
  for (int t = 0; t < count; ++t) {
    sleepers.push_back(std::make_unique<Sleeper>());
    sleepers.back()->e = MakeEvents(calls, main, base, 0, 0, -10000ll * ms);
    sleepers.back()->achieved.values.reserve(kSamples);
  }
  const uint64_t timers = sys::PreciseTimersCreated();
  for (int t = 0; t < count; ++t) {
    Sleeper* s = sleepers[t].get();
    jobs.push_back(Start([=, &calls, &ready](PPCContext& ctx, uint8_t* memory) {
      ++ready;
      while (ready.load() < count) std::this_thread::yield();
      std::mt19937 random(5u + t);
      std::uniform_int_distribution<int> apart(0, 1000);
      AllocCounts before{};
      for (int i = -4; i < kSamples; ++i) {
        if (i == 0) before = ThreadAllocations();
        if (jitter) {
          for (const auto until = Clock::now() + microseconds(apart(random)); Clock::now() < until;) {
          }
        }
        const auto start = Clock::now();
        const uint64_t c = Cycles();
        const uint32_t status = which == 2 ? WaitOne(calls, ctx, memory, s->e, s->e.timeout)
                                           : Call(calls.KeDelayExecutionThread, ctx, memory, 1, which, s->e.timeout);
        const uint64_t used = Cycles() - c;
        const auto elapsed = Clock::now() - start;
        if (i < 0) continue;
        s->cycles += used;
        s->early += elapsed < milliseconds(ms);
        s->other += status != (which == 2 ? kTimeoutStatus : 0u);
        s->achieved.values.push_back(Ns(elapsed) / 1e6);
      }
      s->allocations = (ThreadAllocations() - before).count;
    }));
  }
  Join(jobs);
  Spread all;
  uint64_t cycles = 0, allocations = 0;
  int early = 0, other = 0;
  for (const auto& s : sleepers) {
    all.values.insert(all.values.end(), s->achieved.values.begin(), s->achieved.values.end());
    cycles += s->cycles, allocations += s->allocations, early += s->early, other += s->other;
  }
  const double sleeps = double(kSamples) * count;
  const char* name = which == 0   ? "KeDelayExecutionThread"
                     : which == 1 ? "KeDelayExecutionThread, alertable"
                                  : "NtWaitForSingleObjectEx, time-out";
  std::printf("sleep   | %-33s | %-10s | %2d ms | %2d threads | median %7.3f ms | p99 %7.3f ms | min %7.3f ms | early %d | "
              "%6.1f us of processor a sleep | timers made %llu",
              name, side, ms, count, all.At(0.5), all.At(0.99), all.At(0.0), early, CpuNs(cycles) / sleeps / 1e3,
              (unsigned long long)(sys::PreciseTimersCreated() - timers));
  if (calls.any360) std::printf(" | %.4f allocations", double(allocations) / sleeps);
  std::printf(" | other status %d\n", other);
}

void Sleeps(PPCContext& main, uint8_t* base, std::initializer_list<int> kinds, bool jitter = false) {
  for (const int which : kinds) {
    for (const int ms : {1, 2, 5, 16}) {
      for (const int count : {1, 4, 16}) {
        Sleep(g_reference, main, base, "original", which, ms, count, jitter);
        for (const bool on : {false, true}) {
          sys::SetHiresSleep(on);
          Sleep(g_native, main, base, on ? "Any360 on" : "Any360 off", which, ms, count, jitter);
        }
        sys::SetHiresSleep(false);
      }
    }
  }
}

// --- a sleeping waiter released by another thread ---

struct Pair {
  Events e;
  std::atomic<int> ready{0};
  std::atomic<int64_t> signalled{0};
  Spread latency;
  uint64_t waiter_cycles = 0, signal_cycles = 0;
  double waiting_ns = 0;
  int expired = 0;
  AllocCounts waiter_allocations{}, signal_allocations{};
};

void Wake(const Calls& calls, PPCContext& main, uint8_t* base, bool four, bool pulse, int count) {
  constexpr int kWakes = 800;
  std::vector<std::unique_ptr<Pair>> pairs;
  std::vector<Job*> jobs;
  for (int p = 0; p < count; ++p) {
    pairs.push_back(std::make_unique<Pair>());
    pairs.back()->e = MakeEvents(calls, main, base, 1, 0, -1'000'000);
    pairs.back()->latency.values.reserve(kWakes);
  }
  const auto counts = sys::Objects().wait_counts();
  for (int p = 0; p < count; ++p) {
    Pair* pair = pairs[p].get();
    jobs.push_back(Start([=, &calls](PPCContext& ctx, uint8_t* memory) {
      const AllocCounts before = ThreadAllocations();
      for (int i = 0; i < kWakes; ++i) {
        pair->ready.store(i + 1);
        const auto start = Clock::now();
        const uint64_t c = Cycles();
        const uint32_t status = four ? WaitFour(calls, ctx, memory, pair->e, pair->e.timeout)
                                     : WaitOne(calls, ctx, memory, pair->e, pair->e.timeout);
        pair->waiter_cycles += Cycles() - c;
        const int64_t back = Now();
        pair->waiting_ns += Ns(Clock::now() - start);
        if (status == kTimeoutStatus) {
          ++pair->expired;
        } else {
          pair->latency.values.push_back(double(back - pair->signalled.load()) / 1e3);
        }
      }
      pair->waiter_allocations = ThreadAllocations() - before;
    }));
    jobs.push_back(Start([=, &calls](PPCContext& ctx, uint8_t* memory) {
      std::mt19937 random(1234u + p);
      std::uniform_int_distribution<int> gap(1500, 2500);
      for (int i = 0; i < kWakes; ++i) {
        while (pair->ready.load() < i + 1) sys::PreciseSleep(microseconds(200));
        sys::PreciseSleep(microseconds(gap(random)));
        const uint32_t handle = pair->e.handles[four ? i % 4 : 0];
        const AllocCounts before = ThreadAllocations();
        pair->signalled.store(Now());
        const uint64_t c = Cycles();
        Call(pulse ? calls.NtPulseEvent : calls.NtSetEvent, ctx, memory, handle, 0);
        pair->signal_cycles += Cycles() - c;
        const AllocCounts spent = ThreadAllocations() - before;
        pair->signal_allocations.bytes += spent.bytes, pair->signal_allocations.count += spent.count;
      }
    }));
  }
  Join(jobs);
  const auto after = sys::Objects().wait_counts();
  Spread all;
  uint64_t waiter = 0, signal = 0, waiter_allocations = 0, signal_allocations = 0;
  double waiting = 0;
  int expired = 0;
  for (const auto& pair : pairs) {
    all.values.insert(all.values.end(), pair->latency.values.begin(), pair->latency.values.end());
    waiter += pair->waiter_cycles, signal += pair->signal_cycles, waiting += pair->waiting_ns, expired += pair->expired;
    waiter_allocations += pair->waiter_allocations.count, signal_allocations += pair->signal_allocations.count;
  }
  const double wakes = double(kWakes) * count;
  std::printf("wake    | %-24s %-12s | %-9s | %d pairs, %2d threads | latency median %6.1f us, p99 %7.1f us | waiter "
              "%5.1f us of processor a wait, %6.2f ms/s waiting, asleep %.1f%% | signal %5.1f us | expired %d",
              four ? "KeWaitForMultiple(4)" : "NtWaitForSingle", pulse ? "NtPulseEvent" : "NtSetEvent", calls.name, count,
              2 * count, all.At(0.5), all.At(0.99), CpuNs(waiter) / wakes / 1e3, CpuNs(waiter) / waiting * 1e3,
              100 * (1 - CpuNs(waiter) / waiting), CpuNs(signal) / wakes / 1e3, expired);
  if (calls.any360) {
    std::printf(" | allocations a wait %.2f, a signal %.2f | slept %llu of %.0f, released by the signal %llu",
                double(waiter_allocations) / wakes, double(signal_allocations) / wakes,
                (unsigned long long)(after.slept - counts.slept), wakes,
                (unsigned long long)(after.on_signal - counts.on_signal));
  }
  std::printf("\n");
}

// --- an alertable delay ended by an APC ---

void ApcRoutine(PPCContext&, uint8_t*) {}

void Apc(const Calls& calls, const char* side, int ms) {
  constexpr int kRounds = 300;
  std::atomic<int> ready{0};
  std::atomic<int64_t> queued{0};
  std::atomic<uint32_t> kthread{0};
  Spread latency;
  latency.values.reserve(kRounds);
  uint64_t cycles = 0, allocations = 0;
  int other = 0;
  Job* sleeper = Start([&](PPCContext& ctx, uint8_t* memory) {
    const uint32_t interval = Block();
    Guest{memory}.Store64(interval, uint64_t(-10000ll * ms));
    kthread = Guest{memory}.Load32(ctx.r13.u32 + 0x100);
    AllocCounts before{};
    for (int i = -4; i < kRounds; ++i) {
      if (i == 0) before = ThreadAllocations(), cycles = 0;
      ready.store(i + 5);
      const uint64_t c = Cycles();
      const uint32_t status = Call(calls.KeDelayExecutionThread, ctx, memory, 1, 1, interval);
      const int64_t back = Now();
      cycles += Cycles() - c;
      if (status != kUserApcStatus) {
        ++other;
      } else if (i >= 0) {
        latency.values.push_back(double(back - queued.load()) / 1e3);
      }
    }
    allocations = (ThreadAllocations() - before).count;
  });
  const uint32_t handle = g_threads.back()->handle();
  Job* queuer = Start([&](PPCContext& ctx, uint8_t* memory) {
    std::mt19937 random(99);
    std::uniform_int_distribution<int> after(200, ms * 800);
    for (int i = 0; i < kRounds + 4; ++i) {
      while (ready.load() < i + 1) sys::PreciseSleep(microseconds(100));
      for (const auto at = Clock::now() + microseconds(after(random)); Clock::now() < at;) {
      }
      queued.store(Now());
      if (calls.any360) {
        sys::Threads().QueueApcTo(kthread.load(), kApcRoutine, 0, 0, 0);
      } else {
        Call(calls.NtQueueApcThread, ctx, memory, handle, kApcRoutine);
      }
      while (ready.load() < i + 2 && i + 1 < kRounds + 4) sys::PreciseSleep(microseconds(100));
    }
  });
  Join({sleeper, queuer});
  std::printf("apc     | %-9s | %2d ms delay | latency median %7.1f us, p99 %7.1f us, max %7.1f us | %6.1f us of "
              "processor a delay | other status %d",
              side, ms, latency.At(0.5), latency.At(0.99), latency.At(1.0), CpuNs(cycles) / kRounds / 1e3, other);
  if (calls.any360) std::printf(" | %.4f allocations", double(allocations) / kRounds);
  std::printf("\n");
}

void Apcs() {
  for (const int ms : {2, 5, 16}) {
    Apc(g_reference, "original", ms);
    for (const bool on : {false, true}) {
      sys::SetHiresSleep(on);
      Apc(g_native, on ? "Any360 on" : "Any360 off", ms);
    }
    sys::SetHiresSleep(false);
  }
}

// --- host primitives: what a signalled thread's wake costs ---

enum class Sleeper { kCondition, kEvent, kEventOrTimer, kArmedEventOrTimer, kArmedEvent };
constexpr const char* kSleepers[] = {"condition variable", "event", "event or idle timer", "event or armed timer",
                                     "event, timer armed"};

struct PrimPair {
  std::condition_variable_any condition;
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* high resolution */, TIMER_ALL_ACCESS);
  std::atomic<int> ready{0};
  std::atomic<int64_t> signalled{0};
  bool woken = false;
  Spread latency;
  uint64_t cycles = 0;
  ~PrimPair() {
    CloseHandle(event);
    CloseHandle(timer);
  }
};

void Prim(Sleeper sleeper, bool held, int count, bool spinner) {
  constexpr int kWakes = 800;
  std::recursive_mutex mutex;
  std::vector<std::unique_ptr<PrimPair>> pairs;
  std::vector<std::thread> threads;
  std::atomic<bool> stop{false};
  std::thread spin;
  if (spinner) {
    spin = std::thread([&] {
      while (!stop.load(std::memory_order_relaxed)) {
      }
    });
  }
  for (int p = 0; p < count; ++p) {
    pairs.push_back(std::make_unique<PrimPair>());
    PrimPair* pair = pairs.back().get();
    pair->latency.values.reserve(kWakes);
    threads.emplace_back([=, &mutex] {
      for (int i = 0; i < kWakes; ++i) {
        std::unique_lock lock(mutex);
        pair->woken = false;
        const uint64_t c = Cycles();
        if (sleeper == Sleeper::kCondition) {
          pair->ready.store(i + 1);
          while (!pair->woken) pair->condition.wait_until(lock, Clock::now() + milliseconds(100));
        } else {
          ResetEvent(pair->event);
          pair->ready.store(i + 1);
          lock.unlock();
          if (sleeper == Sleeper::kArmedEventOrTimer || sleeper == Sleeper::kArmedEvent) {
            LARGE_INTEGER due;
            due.QuadPart = -1'000'000;
            SetWaitableTimerEx(pair->timer, &due, 0, nullptr, nullptr, nullptr, 0);
          }
          if (sleeper == Sleeper::kEventOrTimer || sleeper == Sleeper::kArmedEventOrTimer) {
            const HANDLE handles[2] = {pair->event, pair->timer};
            WaitForMultipleObjects(2, handles, FALSE, INFINITE);
          } else {
            WaitForSingleObject(pair->event, INFINITE);
          }
          lock.lock();
        }
        const int64_t back = Now();
        pair->cycles += Cycles() - c;
        pair->latency.values.push_back(double(back - pair->signalled.load()) / 1e3);
      }
    });
    threads.emplace_back([=, &mutex] {
      std::mt19937 random(1234u + p);
      std::uniform_int_distribution<int> gap(1500, 2500);
      for (int i = 0; i < kWakes; ++i) {
        while (pair->ready.load() < i + 1) sys::PreciseSleep(microseconds(200));
        sys::PreciseSleep(microseconds(gap(random)));
        std::unique_lock lock(mutex);
        pair->signalled.store(Now());
        pair->woken = true;
        if (!held) lock.unlock();
        if (sleeper == Sleeper::kCondition) {
          pair->condition.notify_one();
        } else {
          SetEvent(pair->event);
        }
      }
    });
  }
  for (std::thread& t : threads) t.join();
  stop = true;
  if (spin.joinable()) spin.join();
  Spread all;
  uint64_t cycles = 0;
  for (const auto& pair : pairs) {
    all.values.insert(all.values.end(), pair->latency.values.begin(), pair->latency.values.end());
    cycles += pair->cycles;
  }
  std::printf("prim    | %-20s | signal %-14s | %d pairs%-10s | latency median %6.1f us, p99 %7.1f us | waiter %5.1f us of "
              "processor a wait\n",
              kSleepers[int(sleeper)], held ? "under the lock" : "after unlock", count, spinner ? " + spinner" : "",
              all.At(0.5), all.At(0.99), CpuNs(cycles) / double(kWakes) / count / 1e3);
}

void Primitives() {
  struct Load {
    int pairs;
    bool spinner;
  };
  for (const Load load : {Load{1, false}, Load{2, false}, Load{1, true}}) {
    for (const bool held : {true, false}) {
      for (int sleeper = 0; sleeper < 5; ++sleeper) Prim(Sleeper(sleeper), held, load.pairs, load.spinner);
    }
  }
}

// --- a critical section between threads ---

void Busy(nanoseconds length) {
  const auto end = Clock::now() + length;
  while (Clock::now() < end) {
  }
}

struct Taker {
  Spread latency, enter;
  uint64_t takes = 0, waited = 0, enter_cycles = 0, leave_cycles = 0;
  AllocCounts allocations{};
};

void Section(const Calls& calls, PPCContext& main, uint8_t* base, int count, nanoseconds held, nanoseconds between) {
  constexpr auto kLength = milliseconds(1000);
  const uint32_t section = Block();
  Call(calls.RtlInitializeCriticalSection, main, base, section);
  std::vector<std::unique_ptr<Taker>> takers;
  std::vector<Job*> jobs;
  std::atomic<int64_t> released{0};
  std::atomic<int> ready{0};
  for (int i = 0; i < count; ++i) {
    takers.push_back(std::make_unique<Taker>());
    takers.back()->latency.values.reserve(1 << 20);
    takers.back()->enter.values.reserve(1 << 20);
  }
  for (int i = 0; i < count; ++i) {
    Taker* taker = takers[i].get();
    jobs.push_back(Start([=, &calls, &released, &ready](PPCContext& ctx, uint8_t* memory) {
      std::minstd_rand draw(i + 1);
      ++ready;
      while (ready.load() < count) {
      }
      const auto end = Clock::now() + kLength;
      while (Clock::now() < end) {
        const AllocCounts before = ThreadAllocations();
        const int64_t asked = Now();
        uint64_t c = Cycles();
        Call(calls.RtlEnterCriticalSection, ctx, memory, section);
        taker->enter_cycles += Cycles() - c;
        const int64_t taken = Now();
        const int64_t left = released.load();
        AllocCounts spent = ThreadAllocations() - before;
        ++taker->takes;
        if (left > asked) {
          ++taker->waited;
          if (taker->latency.values.size() < taker->latency.values.capacity()) {
            taker->latency.values.push_back(double(taken - left) / 1e3);
          }
        }
        if (taker->enter.values.size() < taker->enter.values.capacity()) taker->enter.values.push_back(double(taken - asked) / 1e3);
        Busy(held);
        const AllocCounts before_leave = ThreadAllocations();
        released.store(Now());
        c = Cycles();
        Call(calls.RtlLeaveCriticalSection, ctx, memory, section);
        taker->leave_cycles += Cycles() - c;
        const AllocCounts leaving = ThreadAllocations() - before_leave;
        taker->allocations.count += spent.count + leaving.count, taker->allocations.bytes += spent.bytes + leaving.bytes;
        Busy(between / 2 + nanoseconds(draw() % uint32_t(between.count())));
      }
    }));
  }
  Join(jobs);
  Spread latency, enter;
  uint64_t takes = 0, waited = 0, enter_cycles = 0, leave_cycles = 0, allocations = 0, bytes = 0, least = ~0ull, most = 0;
  for (const auto& t : takers) {
    latency.values.insert(latency.values.end(), t->latency.values.begin(), t->latency.values.end());
    enter.values.insert(enter.values.end(), t->enter.values.begin(), t->enter.values.end());
    takes += t->takes, waited += t->waited, enter_cycles += t->enter_cycles, leave_cycles += t->leave_cycles;
    allocations += t->allocations.count, bytes += t->allocations.bytes;
    least = std::min(least, t->takes), most = std::max(most, t->takes);
  }
  std::printf("section | held %6.1f us, %5.1f us between | %-9s | %d threads | wake latency median %7.1f us, p99 %8.1f us | "
              "Enter median %8.1f us | processor a take: Enter %6.2f us, Leave %5.2f us | %7.0f takes/s, %3.0f%% waited, "
              "least served %3.0f%% of the most",
              held.count() / 1e3, between.count() / 1e3, calls.name, count, latency.At(0.5), latency.At(0.99), enter.At(0.5),
              CpuNs(enter_cycles) / double(takes) / 1e3, CpuNs(leave_cycles) / double(takes) / 1e3,
              double(takes) / std::chrono::duration<double>(kLength).count(), 100.0 * double(waited) / double(takes),
              most ? 100.0 * double(least) / double(most) : 0.0);
  if (calls.any360) std::printf(" | %.2f allocations, %.1f B a take", double(allocations) / double(takes), double(bytes) / double(takes));
  std::printf("\n");
}

void Sections(PPCContext& ctx, uint8_t* base) {
  uint64_t floor = ~0ull;
  for (int i = 0; i < 1000; ++i) {
    const uint64_t c = Cycles();
    floor = std::min(floor, Cycles() - c);
  }
  std::printf("section | two cycle counts back to back: %.0f ns, inside every processor time below\n", CpuNs(floor));
  for (const auto& [held, between] : {std::pair{nanoseconds(200000), nanoseconds(50000)},
                                      std::pair{nanoseconds(20000), nanoseconds(20000)},
                                      std::pair{nanoseconds(300), nanoseconds(3000)}}) {
    for (const int count : {2, 4, 8}) {
      for (const Calls* calls : {&g_reference, &g_native}) Section(*calls, ctx, base, count, held, between);
    }
  }
}

// --- waiters nothing wakes ---

void Idle(const Calls& calls, PPCContext& main, uint8_t* base, int count, int look_ms) {
  if (calls.any360) sys::Objects().SetWaitLook(milliseconds(look_ms), milliseconds(look_ms));
  std::vector<Events> events;
  std::vector<uint64_t> cycles(count);
  std::vector<double> waited(count);
  std::vector<Job*> jobs;
  for (int i = 0; i < count; ++i) events.push_back(MakeEvents(calls, main, base, 0, 0, 0));
  const auto counts = sys::Objects().wait_counts();
  for (int i = 0; i < count; ++i) {
    const Events e = events[i];
    uint64_t* used = &cycles[i];
    double* wall = &waited[i];
    jobs.push_back(Start([=, &calls](PPCContext& ctx, uint8_t* memory) {
      const auto start = Clock::now();
      const uint64_t c = Cycles();
      WaitOne(calls, ctx, memory, e, 0);
      *used = Cycles() - c;
      *wall = Ns(Clock::now() - start);
    }));
  }
  std::this_thread::sleep_for(milliseconds(4000));
  for (const Events& e : events) Call(calls.NtSetEvent, main, base, e.handles[0], 0);
  Join(jobs);
  const auto after = sys::Objects().wait_counts();
  double cpu = 0, wall = 0;
  for (int i = 0; i < count; ++i) cpu += CpuNs(cycles[i]), wall += waited[i];
  char look[32] = "";
  if (calls.any360) std::snprintf(look, sizeof look, "look every %d ms", look_ms);
  std::printf("idle    | NtWaitForSingleObjectEx, no time-out | %-9s | %d threads | %-17s | %.3f ms/s of processor a "
              "waiter, asleep %.3f%%",
              calls.name, count, look, cpu / wall * 1e3, 100 * (1 - cpu / wall));
  if (calls.any360) {
    const double looks = double(after.looks - counts.looks);
    std::printf(" | %.0f looks a second a waiter", looks / (wall / 1e9));
  }
  std::printf("\n");
  if (calls.any360) sys::Objects().SetWaitLook(milliseconds(16), milliseconds(16));
}

// --- zero-delay loops ---

struct Pacing {
  const char* name;
  bool spin, backoff;
};
constexpr Pacing kPacings[] = {{"pacer, back-off on", true, true}, {"pacer, back-off off", true, false},
                               {"no pacing", false, false}};

struct Loop {
  uint64_t cycles = 0, calls = 0, slept_calls = 0;
  double waiting_ns = 0, slept_ns = 0, wall_ns = 0;
  Spread latency;
  AllocCounts allocations{};
};

void Report(const char* section, const char* call, const Calls& calls, const char* pacing, int threads, Loop& loop,
            const char* unit, size_t units) {
  const size_t over = std::ranges::count_if(loop.latency.values, [](double us) { return us > 200; });
  std::printf("%-9s | %-22s | %-9s | %-19s | %d threads | late median %7.1f us, p99 %7.1f us, over 200 us %4.1f%% | %6.1f ms/s of processor, "
              "%5.2f us a call, %6.0f calls a %s | asleep %.1f%% of the wait (in calls over 200 us: %.1f%%)",
              section, call, calls.name, pacing, threads, loop.latency.At(0.5), loop.latency.At(0.99),
              100.0 * double(over) / double(loop.latency.values.size()), CpuNs(loop.cycles) / loop.wall_ns * 1e3, CpuNs(loop.cycles) / double(loop.calls) / 1e3,
              double(loop.calls) / double(units), unit, 100 * (1 - CpuNs(loop.cycles) / loop.waiting_ns),
              100 * loop.slept_ns / loop.waiting_ns);
  if (calls.any360) std::printf(" | %.4f allocations a call", double(loop.allocations.count) / double(loop.calls));
  std::printf("\n");
}

struct ZeroCall {
  const Calls& calls;
  bool yield;
  uint32_t interval;
  uint32_t operator()(PPCContext& ctx, uint8_t* base) const {
    ctx.lr = kPlace;
    return yield ? Call(calls.NtYieldExecution, ctx, base) : Call(calls.KeDelayExecutionThread, ctx, base, 1, 0, interval);
  }
};

template <class Done>
void Spin(const ZeroCall& call, PPCContext& ctx, uint8_t* base, Loop& loop, Done done) {
  const uint64_t c = Cycles();
  auto now = Clock::now();
  const auto start = now;
  while (!done(now)) {
    const auto before = now;
    call(ctx, base);
    now = Clock::now();
    ++loop.calls;
    if (now - before > microseconds(200)) ++loop.slept_calls, loop.slept_ns += Ns(now - before);
  }
  loop.cycles += Cycles() - c;
  loop.waiting_ns += Ns(now - start);
}

void Limiter(const Calls& calls, bool yield, const char* pacing) {
  constexpr int kWarm = 90, kFrames = 400;
  Loop loop;
  Join({Start([&](PPCContext& ctx, uint8_t* base) {
    const ZeroCall call{calls, yield, Block()};
    constexpr auto kFrame = microseconds(16100);
    loop.latency.values.reserve(kFrames);
    auto deadline = Clock::now() + kFrame;
    Clock::time_point measured{};
    AllocCounts before{};
    for (int frame = 0; frame < kWarm + kFrames; ++frame) {
      if (frame == kWarm) {
        loop.cycles = loop.calls = loop.slept_calls = 0, loop.waiting_ns = loop.slept_ns = 0;
        measured = Clock::now();
        before = ThreadAllocations();
      }
      for (const auto work = Clock::now() + milliseconds(5); Clock::now() < work;) {
      }
      Spin(call, ctx, base, loop, [&](Clock::time_point now) { return now >= deadline; });
      if (frame >= kWarm) loop.latency.values.push_back(Ns(Clock::now() - deadline) / 1e3);
      deadline = std::max(deadline + kFrame, Clock::now() + milliseconds(6));
    }
    loop.wall_ns = Ns(Clock::now() - measured);
    loop.allocations = ThreadAllocations() - before;
  })});
  Report("limiter", yield ? "NtYieldExecution" : "KeDelayExecutionThread", calls, pacing, 1, loop, "frame", kFrames);
}

template <int kWorkUs>
void Poll(const Calls& calls, bool yield, const char* pacing) {
  constexpr int kWarm = 100, kItems = 1200;
  std::atomic<int> flag{0}, consumed{0};
  std::atomic<int64_t> set_at{0}, consumed_at{Now()};
  std::thread producer([&] {
    std::mt19937 random(4321);
    std::uniform_int_distribution<int64_t> gap(100'000, 12'000'000);
    for (int i = 0; i < kWarm + kItems; ++i) {
      while (consumed.load() < i) sys::PreciseSleep(microseconds(100));
      const int64_t due = consumed_at.load() + gap(random);
      if (due - Now() > 1'500'000) sys::PreciseSleep(nanoseconds(due - Now() - 1'500'000));
      while (Now() < due) {
      }
      set_at.store(Now());
      flag.store(i + 1);
    }
  });
  Loop loop;
  Join({Start([&](PPCContext& ctx, uint8_t* base) {
    const ZeroCall call{calls, yield, Block()};
    loop.latency.values.reserve(kItems);
    Clock::time_point measured{};
    AllocCounts before{};
    for (int i = 0; i < kWarm + kItems; ++i) {
      if (i == kWarm) {
        loop.cycles = loop.calls = loop.slept_calls = 0, loop.waiting_ns = loop.slept_ns = 0;
        measured = Clock::now();
        before = ThreadAllocations();
      }
      Spin(call, ctx, base, loop, [&](Clock::time_point) { return flag.load() > i; });
      const int64_t seen = Now();
      if (i >= kWarm) loop.latency.values.push_back(double(seen - set_at.load()) / 1e3);
      for (const auto work = Clock::now() + microseconds(kWorkUs); Clock::now() < work;) {
      }
      consumed_at.store(Now());
      consumed.store(i + 1);
    }
    loop.wall_ns = Ns(Clock::now() - measured);
    loop.allocations = ThreadAllocations() - before;
  })});
  producer.join();
  Report(kWorkUs ? "poll+work" : "poll", yield ? "NtYieldExecution" : "KeDelayExecutionThread", calls, pacing, 2, loop, "item", kItems);
}

void Loops(void (*run)(const Calls&, bool, const char*)) {
  for (const bool yield : {false, true}) {
    run(g_reference, yield, "-");
    for (const Pacing& p : kPacings) {
      sys::Threads().SetSpinPacing(p.spin);
      sys::Threads().SetIdleBackoff(p.backoff);
      sys::Threads().SetYieldPacing(true);
      run(g_native, yield, p.name);
    }
  }
}

void Calibrate() {
  for (int r = 0; r < 5; ++r) {
    const auto start = Clock::now();
    const uint64_t c = Cycles();
    while (Clock::now() - start < milliseconds(100)) {
    }
    g_cycles_per_ns = std::max(g_cycles_per_ns, double(Cycles() - c) / Ns(Clock::now() - start));
  }
}

void Entry(PPCContext& ctx, uint8_t* base) {
  auto* runtime = rex::Runtime::instance();
  sys::Objects().SetGuest(Guest{base});
  sys::Objects().SetKernelHeap(runtime->memory()->SystemHeapAlloc(0x100000, 0x1000), 0x100000);
  sys::Objects().SetWaitLook(milliseconds(16), milliseconds(16));
  if (g_affinity) SetProcessAffinityMask(GetCurrentProcess(), g_affinity);
  std::printf("sys_wait_bench: %s\n", sys::KeepTimerResolution().c_str());
  ULONG coarsest = 0, finest = 0, current = 0;
  using Query = LONG(NTAPI*)(PULONG, PULONG, PULONG);
  if (const auto query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryTimerResolution"))) {
    query(&coarsest, &finest, &current);
  }
  DWORD_PTR process = 0, system = 0;
  GetProcessAffinityMask(GetCurrentProcess(), &process, &system);
  Calibrate();
  std::printf("timer resolution %.3f ms; processors allowed 0x%llX (%d of %d); thread cycles %.3f a ns\n", current / 1e4,
              (unsigned long long)process, __builtin_popcountll(process), __builtin_popcountll(system), g_cycles_per_ns);
  std::printf("any360: wait looks 16 ms; reference: the runtime's __imp__\n");

  if (Wanted("fast")) Fast(ctx, base);
  if (Wanted("threads")) {
    for (const Calls* calls : {&g_reference, &g_native}) {
      for (const bool signalled : {true, false}) {
        for (const int count : {1, 2, 4}) Together(*calls, ctx, base, count, false, signalled);
        for (const int count : {2, 4}) Together(*calls, ctx, base, count, true, signalled);
      }
    }
  }
  if (Wanted("timeout")) Timeouts();
  if (Wanted("sleep")) Sleeps(ctx, base, {0, 1, 2});
  if (Wanted("alert")) Sleeps(ctx, base, {1});
  if (Wanted("jitter")) Sleeps(ctx, base, {1}, true);
  if (Wanted("apc")) Apcs();
  if (Wanted("prim")) Primitives();
  if (Wanted("pair1")) {
    Calls on = g_native;
    on.name = "Any360 on";
    for (int turn = 0; turn < 8; ++turn) {
      Prim(Sleeper::kCondition, true, 1, false);
      Prim(Sleeper::kEvent, true, 1, false);
      Wake(g_native, ctx, base, false, false, 1);
      Prim(Sleeper::kArmedEventOrTimer, true, 1, false);
      sys::SetHiresSleep(true);
      Wake(on, ctx, base, false, false, 1);
      sys::SetHiresSleep(false);
    }
  }
  if (Wanted("wake")) {
    for (const int pairs : {1, 2, 4, 8}) {
      for (const Calls* calls : {&g_reference, &g_native}) {
        Wake(*calls, ctx, base, false, false, pairs);
        Wake(*calls, ctx, base, true, false, pairs);
        Wake(*calls, ctx, base, false, true, pairs);
      }
      Calls on = g_native;
      on.name = "Any360 on";
      sys::SetHiresSleep(true);
      Wake(on, ctx, base, false, false, pairs);
      Wake(on, ctx, base, true, false, pairs);
      Wake(on, ctx, base, false, true, pairs);
      sys::SetHiresSleep(false);
    }
  }
  if (Wanted("section")) Sections(ctx, base);
  if (Wanted("idle")) {
    for (const int count : {1, 8}) {
      Idle(g_reference, ctx, base, count, 0);
      Idle(g_native, ctx, base, count, 16);
      Idle(g_native, ctx, base, count, 1);
    }
  }
  if (Wanted("limiter")) Loops(&Limiter);
  if (Wanted("poll")) {
    Loops(&Poll<0>);
    Loops(&Poll<500>);
  }
  std::printf("sys_wait_bench: done\n");
  g_done = true;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc > 1) g_sections = argv[1];
  if (argc > 2) g_affinity = DWORD_PTR(std::strtoull(argv[2], nullptr, 16));
  if (argc > 3) sys::SetSectionSpin(nanoseconds(std::strtoull(argv[3], nullptr, 10)));
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360-sys-wait-bench";
  std::filesystem::create_directories(root);
  rex::Runtime runtime(root);
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != 0) {
    std::printf("sys_wait_bench: the reference runtime did not set up\n");
    return 2;
  }
  g_reference = {"original", false,
#define TAKE(name) &__imp__##name,
                 WAIT_CALLS(TAKE)
#undef TAKE
  };
  g_native = {"Any360", true,
#define TAKE(name) Native(#name),
              WAIT_CALLS(TAKE)
#undef TAKE
  };
  auto* dispatcher = runtime.function_dispatcher();
  if (!dispatcher->InitializeFunctionTable(kEntry, 0x10000, kEntry, 0x20000, true) ||
      !dispatcher->SetFunction(kEntry, &Entry) || !dispatcher->SetFunction(kWorker, &Worker) ||
      !dispatcher->SetFunction(kApcRoutine, &ApcRoutine)) {
    std::printf("sys_wait_bench: cannot register the entry functions\n");
    return 2;
  }
  g_jobs.reserve(1024);
  auto thread = rex::system::make_object<rex::system::XThread>(runtime.kernel_state(), 256 * 1024, 0, kEntry, 0, 0, true, true);
  if (thread->Create() != 0) {
    std::printf("sys_wait_bench: cannot create the guest thread\n");
    return 2;
  }
  const auto deadline = Clock::now() + std::chrono::minutes(9);
  while (!g_done && Clock::now() < deadline) std::this_thread::sleep_for(milliseconds(50));
  std::fflush(stdout);
  std::_Exit(g_done ? 0 : 3);
}
