// The D3D runtime's GPU wait step in every build the titles link, run the way the titles run it:
// the step's code (transcribed from the recompiled PowerPC of each form, on big-endian guest memory) inside the loop
// of its caller (BlockOnFence: step, look at the fence, step again), with and without the binding D3dGpuWaitStep
// puts around it (the step's own code, then D3dGpuWait::Sleep on the GPU's progress while it returns nonzero).
//
// The forms (docs/perf/archive/2026-12-22-d3d-gpu-wait-all/NOTES.md):
//   stop       Crackdown, Test Drive Unlimited, Forza 2, Sonic, The Simpsons Game, GTA IV: a hang (5000 ms without
//              the read pointer moving) calls the hang handler and returns 0;
//   retry      Burnout Paradise, Fable II, Mirror's Edge, SvR 2009, Black Ops, Split/Second: the handler's 0 restarts
//              the hang count and the wait goes on;
//   word       Far Cry 3: the same, the time-out read from a word of the title;
//   caller     Need for Speed: Most Wanted (2005): no pause in the step (its callers pause), the time at +4, 2000 ms.
// The pause (eight db16cyc, its count in memory, a register or ctr, cctpl / cctpm) does nothing recompiled: one
// transcription a form.
//
// Checked, for each form: every path of the step (the device stopping, the read pointer moved, not moved, the hang
// with the handler's 0 and 1) gives the same bytes and the same r3 with the binding as without; a step that returns 0
// never sleeps; 2,000 waits raced against a GPU thread end the same way on both sides with no wait reaching its
// time-out. With --bench: the waiting thread's processor time and the wake latency (the GPU's write to the caller's
// return), spinning against sleeping.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <time.h>
#endif

#include "any360/xdk/d3d.h"
#include "xdk_test.h"

namespace {

using any360::xdk::D3dGpuWait;
using std::chrono::microseconds;
using std::chrono::milliseconds;
using std::chrono::steady_clock;

struct Form {
  const char* name;
  uint32_t stop_flag, stop_mask;  // the device's byte and bit: stopping
  uint32_t read_pointer;          // the device's word holding the read pointer's address
  uint32_t idle_value, idle_on;   // the device's words compared with the call's result (idle restarts the count)
  uint32_t state_read_pointer, state_time;
  uint32_t timeout_ms;            // 0: read from timeout_word
  uint32_t timeout_word;
  bool retry;
};

constexpr Form kForms[] = {
    {"stop (Crackdown 0x826BBEE0)", 10813, 4, 10768, 10760, 10868, 8, 12, 5000, 0, false},
    {"retry (Black Ops 0x824B3F38)", 10941, 2, 10896, 10888, 11008, 8, 12, 5000, 0, true},
    {"word (Far Cry 3 0x83657888)", 11069, 2, 11024, 11016, 11148, 8, 12, 0, 0x6000, true},
    {"caller (NFS Most Wanted 0x825A5B20)", 10433, 4, 10384, 10376, 10488, 8, 4, 2000, 0, false},
};

// Guest memory: big-endian words.
struct Guest {
  std::vector<uint8_t> bytes = std::vector<uint8_t>(0x10000);
  uint32_t Load(uint32_t at) const {
    return uint32_t(bytes[at]) << 24 | uint32_t(bytes[at + 1]) << 16 | uint32_t(bytes[at + 2]) << 8 | bytes[at + 3];
  }
  void Store(uint32_t at, uint32_t v) {
    for (int b = 0; b < 4; ++b) bytes[at + b] = uint8_t(v >> (8 * (3 - b)));
  }
  uint32_t AtomicLoad(uint32_t at) {
    return __builtin_bswap32(
        std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(&bytes[at])).load(std::memory_order_acquire));
  }
  void AtomicStore(uint32_t at, uint32_t v) {
    std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(&bytes[at])).store(__builtin_bswap32(v),
                                                                              std::memory_order_release);
  }
};

constexpr uint32_t kDevice = 0x1000, kWriteBack = 0x8000, kFence = 0x8010, kState = 0x9000, kThread = 0xA000;

// What the step calls: the thread's time (lwz T,256(r13); lwz U,88(T)), the function whose result the idle words
// are compared with, and the hang handler (r3 the device; the retry forms go on when it returns 0).
struct Calls {
  uint32_t idle_result = 7;
  uint32_t handler_result = 1;
  int handler_calls = 0;
};

// The step of `f`, as its recompiled code does it. r3 back.
uint32_t Step(const Form& f, Guest& g, uint32_t state, Calls& c) {
  const uint32_t device = g.Load(state);
  if (g.bytes[device + f.stop_flag] & f.stop_mask) return 0;
  const uint32_t now = g.Load(kThread + 88);
  const uint32_t rp_at = g.Load(device + f.read_pointer);
  if (g.Load(state + f.state_read_pointer) != g.AtomicLoad(rp_at)) {
    const uint32_t rp = g.AtomicLoad(rp_at);
    g.Store(state + f.state_time, now);
    g.Store(state + f.state_read_pointer, rp);
  }
  if (g.Load(device + f.idle_value) == c.idle_result && g.Load(device + f.idle_on) != 0) g.Store(state + f.state_time, now);
  const uint32_t timeout = f.timeout_ms ? f.timeout_ms : g.Load(f.timeout_word);
  if (now - g.Load(state + f.state_time) < timeout) return 1;
  ++c.handler_calls;
  if (!f.retry || c.handler_result) return 0;
  g.Store(state + f.state_time, now);
  return 1;
}

// The GPU side as the binding gives it (GpuProgress / WaitGpuProgress).
struct Gpu {
  std::mutex mutex;
  std::condition_variable cv;
  uint64_t count = 0, slept = 0, timed_out = 0;
  uint64_t Progress() {
    std::lock_guard<std::mutex> lock(mutex);
    return count;
  }
  void WaitProgress(uint64_t seen, microseconds longest) {
    std::unique_lock<std::mutex> lock(mutex);
    if (count != seen) return;
    ++slept;
    if (!cv.wait_for(lock, longest, [&] { return count != seen; })) ++timed_out;
  }
  void Notify() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      ++count;
    }
    cv.notify_all();
  }
};

// D3dGpuWaitStep's work around the step (xdk_natives.h): the step, then the sleep while it returns nonzero.
uint32_t BoundStep(const Form& f, Guest& g, uint32_t state, Calls& c, Gpu& gpu, D3dGpuWait& wait, microseconds longest) {
  const uint32_t r3 = Step(f, g, state, c);
  if (r3) wait.Sleep(gpu, longest);
  return r3;
}

Guest Device(const Form& f) {
  Guest g;
  g.Store(kState, kDevice);
  g.Store(kDevice + f.read_pointer, kWriteBack);
  g.Store(kDevice + f.idle_value, 0);
  g.Store(kDevice + f.idle_on, 1);
  if (!f.timeout_ms) g.Store(f.timeout_word, 5000);
  g.Store(kThread + 88, 100000);
  g.Store(kState + f.state_time, 100000);  // the wait's begin: the time and the read pointer it starts from
  g.Store(kState + f.state_read_pointer, 0);
  return g;
}

// Every path of the step, without and with the binding: the same bytes, the same r3; a 0 never sleeps.
void Paths(const Form& f) {
  struct Path {
    const char* name;
    bool stopping, moved, idle;
    uint32_t elapsed, handler;
  };
  const Path paths[] = {
      {"stopping", true, true, false, 0, 1},   {"moved", false, true, false, 10, 1},
      {"not moved", false, false, false, 10, 1}, {"idle", false, false, true, 9000, 1},
      {"hang, handler 1", false, false, false, 9000, 1}, {"hang, handler 0", false, false, false, 9000, 0},
  };
  for (const Path& p : paths) {
    Guest a = Device(f);
    a.Store(kState + f.state_read_pointer, 0x40);
    a.Store(kState + f.state_time, 100000 - p.elapsed);
    a.Store(kWriteBack, p.moved ? 0x80 : 0x40);
    if (p.stopping) a.bytes[kDevice + f.stop_flag] |= uint8_t(f.stop_mask);
    if (p.idle) a.Store(kDevice + f.idle_value, 7);
    Guest b = a;
    Calls ca, cb;
    ca.handler_result = cb.handler_result = p.handler;
    Gpu gpu;
    gpu.count = 1;  // the GPU moved since the thread's last step: no sleep blocks this check
    D3dGpuWait wait;
    wait.seen = 0;
    const uint32_t ra = Step(f, a, kState, ca);
    const uint32_t rb = BoundStep(f, b, kState, cb, gpu, wait, milliseconds(2));
    CHECK(ra == rb);
    CHECK(a.bytes == b.bytes);
    CHECK(ca.handler_calls == cb.handler_calls);
    CHECK(rb != 0 || wait.seen == 0);  // a step that ends the wait leaves the count alone: no sleep
    if (ra != rb || a.bytes != b.bytes) std::printf("  %s: path %s differs\n", f.name, p.name);
  }
}

#if defined(_WIN32)
// The thread's cycles (QueryThreadCycleTime: exact, where GetThreadTimes moves by clock ticks), as nanoseconds at the
// rate measured over 50 ms of this thread spinning.
double CyclesPerNs() {
  static const double rate = [] {
    ULONG64 c0 = 0, c1 = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c0);
    const auto t0 = steady_clock::now();
    while (steady_clock::now() - t0 < milliseconds(50)) {
    }
    QueryThreadCycleTime(GetCurrentThread(), &c1);
    return double(c1 - c0) / double(std::chrono::duration_cast<std::chrono::nanoseconds>(steady_clock::now() - t0).count());
  }();
  return rate;
}
#endif

uint64_t ThreadCpuNs() {
#if defined(_WIN32)
  ULONG64 cycles = 0;
  QueryThreadCycleTime(GetCurrentThread(), &cycles);
  return uint64_t(double(cycles) / CyclesPerNs());
#else
  timespec t;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
#endif
}

struct Run {
  uint32_t ended_by_zero = 0;
  uint64_t steps = 0, cpu_ns = 0, slept = 0, timed_out = 0;
  std::vector<double> latency_us;
  uint32_t last_read_pointer = 0;
};

// `waits` BlockOnFence waits: the caller asks for fence i, the GPU thread writes the read pointer and then the fence
// after `delay` (random when zero), and the caller loops: look at the fence, step (0: the wait ends). A sleep lasts
// `longest` at most; `parked`: the GPU thread sleeps until the caller asks, else it yields until then.
Run Waits(const Form& f, bool bound, uint32_t waits, microseconds delay, microseconds longest, bool parked) {
  Guest g = Device(f);
  Gpu gpu;
  Calls calls;
  std::atomic<uint32_t> asked{0};
  std::vector<steady_clock::time_point> written(waits + 1);
  std::thread writer([&] {
    std::mt19937 rng(11);
    for (uint32_t i = 1; i <= waits; ++i) {
      for (uint32_t at; (at = asked.load(std::memory_order_acquire)) < i;) {
        if (parked)
          asked.wait(at, std::memory_order_acquire);
        else
          std::this_thread::yield();
      }
      if (delay.count()) {
        const auto until = steady_clock::now() + delay;
        while (steady_clock::now() < until) std::this_thread::yield();
      } else {
        for (uint32_t spin = rng() % 2000; spin; --spin) (void)asked.load(std::memory_order_relaxed);
      }
      written[i] = steady_clock::now();
      g.AtomicStore(kWriteBack, i * 0x20);
      g.AtomicStore(kFence, i);
      gpu.Notify();
    }
  });
  Run run;
  D3dGpuWait wait;
  const uint64_t cpu = ThreadCpuNs();
  for (uint32_t i = 1; i <= waits; ++i) {
    asked.store(i, std::memory_order_release);
    asked.notify_one();
    while (g.AtomicLoad(kFence) < i) {
      ++run.steps;
      const uint32_t r3 = bound ? BoundStep(f, g, kState, calls, gpu, wait, longest) : Step(f, g, kState, calls);
      if (!r3) {
        ++run.ended_by_zero;
        break;
      }
    }
    run.latency_us.push_back(std::chrono::duration<double, std::micro>(steady_clock::now() - written[i]).count());
  }
  run.cpu_ns = ThreadCpuNs() - cpu;
  writer.join();
  run.slept = gpu.slept;
  run.timed_out = gpu.timed_out;
  run.last_read_pointer = g.Load(kState + f.state_read_pointer);
  return run;
}

void Raced(const Form& f) {
  constexpr uint32_t kWaits = 2000;
  // A sleep far longer than any time the GPU thread waits for a processor: one that times out lost its wake.
  constexpr microseconds kLongest = milliseconds(5000);
  const Run spin = Waits(f, false, kWaits, microseconds(0), kLongest, true);
  const Run sleep = Waits(f, true, kWaits, microseconds(0), kLongest, true);
  CHECK(spin.ended_by_zero == 0 && sleep.ended_by_zero == 0);
  CHECK(sleep.timed_out == 0);  // no wake lost: every sleep ended on the GPU's write
  // The state's read pointer: the last one a step saw, a value the GPU wrote.
  CHECK(spin.last_read_pointer % 0x20 == 0 && sleep.last_read_pointer % 0x20 == 0);
  CHECK(sleep.last_read_pointer <= kWaits * 0x20 && spin.last_read_pointer <= kWaits * 0x20);
}

double Percentile(std::vector<double> v, double p) {
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, size_t(p * double(v.size())))];
}

// The bound under the sleeping side's wake latency: a thread blocked on a condition variable woken by another (the
// GPU side's notify), with nothing else in the way.
std::vector<double> BareWakes(uint32_t wakes, double& cpu_us) {
  std::mutex mutex;
  std::condition_variable cv;
  uint32_t posted = 0;
  std::atomic<uint32_t> asked{0};
  std::vector<steady_clock::time_point> at(wakes + 1);
  std::vector<double> latency;
  std::thread poster([&] {
    for (uint32_t i = 1; i <= wakes; ++i) {
      while (asked.load(std::memory_order_acquire) < i) std::this_thread::yield();
      std::this_thread::sleep_for(microseconds(200));
      {
        std::lock_guard<std::mutex> lock(mutex);
        at[i] = steady_clock::now();
        posted = i;
      }
      cv.notify_all();
    }
  });
  const uint64_t cpu = ThreadCpuNs();
  for (uint32_t i = 1; i <= wakes; ++i) {
    std::unique_lock<std::mutex> lock(mutex);
    asked.store(i, std::memory_order_release);
    cv.wait(lock, [&] { return posted == i; });
    latency.push_back(std::chrono::duration<double, std::micro>(steady_clock::now() - at[i]).count());
  }
  cpu_us = double(ThreadCpuNs() - cpu) / 1e3 / wakes;
  poster.join();
  return latency;
}

// One line a form, GPU delay and side: `row <form> <delay us> <spin|native> <cpu us a wait> <steps a wait>
// <wake median us> <wake p99 us> <sleeps> <time-outs>`. `native_first` runs the native side first.
void Bench(bool native_first) {
  const auto row = [](const Form& f, int delay_us, const char* side, const Run& r, uint32_t waits) {
    std::printf("row %.*s %d %s %.2f %.1f %.2f %.2f %llu %llu\n", int(std::strcspn(f.name, " ")), f.name, delay_us, side, r.cpu_ns / 1e3 / waits,
                double(r.steps) / waits, Percentile(r.latency_us, 0.5), Percentile(r.latency_us, 0.99),
                (unsigned long long)r.slept, (unsigned long long)r.timed_out);
  };
  for (const Form& f : kForms) {
    for (int delay_us : {100, 1000, 5000}) {
      const uint32_t waits = delay_us >= 5000 ? 100 : 400;
      for (int k = 0; k < 2; ++k) {
        const bool native = (k == 0) == native_first;
        const Run r = Waits(f, native, waits, microseconds(delay_us), milliseconds(2), false);
        row(f, delay_us, native ? "native" : "spin", r, waits);
      }
    }
  }
  double bare_cpu_us = 0;
  const std::vector<double> bare = BareWakes(400, bare_cpu_us);
  std::printf("bare-wake median %.2f p99 %.2f cpu %.2f\n", Percentile(bare, 0.5), Percentile(bare, 0.99), bare_cpu_us);
}

}  // namespace

int main(int argc, char** argv) {
  for (const Form& f : kForms) {
    Paths(f);
    Raced(f);
  }
  if (argc > 1 && !std::strcmp(argv[1], "--bench")) Bench(argc > 2 && !std::strcmp(argv[2], "--native-first"));
  return xdk_test::Finish("xdk_d3d_wait_forms_tests");
}
