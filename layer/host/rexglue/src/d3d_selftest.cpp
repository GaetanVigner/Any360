#include "any360/host/d3d_selftest.h"
#include "any360/sys/alloc_meter.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_M_X64) || defined(__x86_64__)
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "any360/host/d3d_cases.h"
#include "any360/host/d3d_selftest_call.h"
#include "any360/xdk/crt.h"

REXCVAR_DEFINE_BOOL(any360_d3d_selftest, false, "GPU",
                    "Any360: at the first D3D call, run the title's D3D functions against their native replacements "
                    "on generated inputs (compared, then timed), write d3d_selftest.txt and end the process");
REXCVAR_DEFINE_INT32(any360_d3d_selftest_slice_ms, 3, "GPU",
                     "Any360: the D3D self-test's work a frame, in milliseconds (the title keeps running)");
REXCVAR_DEFINE_STRING(any360_d3d_selftest_only, "", "GPU",
                      "Any360: the D3D self-test runs only the cases whose name contains one of these texts, separated by commas "
                      "(empty: all)");
REXCVAR_DEFINE_INT32(any360_d3d_selftest_after, 2000, "GPU",
                     "Any360: the D3D self-test starts at this call of the D3D function that triggers it (the "
                     "title draws by then)");

namespace any360::host::rexglue::d3d {

namespace {

std::vector<Case>& Cases() {
  static std::vector<Case> cases;
  return cases;
}

// What WatchSelfTest reads from its own thread.
enum class Progress { kNothingSeen, kCounting, kRunning };
std::atomic<Progress> g_progress{Progress::kNothingSeen};
std::atomic<size_t> g_registered{0};

uint64_t Ticks() {
#if defined(_M_X64) || defined(__x86_64__)
  return __rdtsc();
#else
  return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

double NsPerTick() {
  static const double rate = [] {
    const auto t0 = std::chrono::steady_clock::now();
    const uint64_t c0 = Ticks();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const uint64_t c1 = Ticks();
    const auto t1 = std::chrono::steady_clock::now();
    return double(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()) / double(std::max<uint64_t>(c1 - c0, 1));
  }();
  return rate;
}

any360::xdk::Memory& g_mem = g_selftest_memory;

// What two reads of the clock in a row cost, in ticks (the median of many).
double ClockTicks() {
  static const double ticks = [] {
    std::vector<uint32_t> v(4001);
    for (uint32_t& t : v) {
      const uint64_t a = Ticks();
      t = uint32_t(Ticks() - a);
    }
    return Median(v);
  }();
  return ticks;
}

// The self-test runs in slices of a few milliseconds, one a frame (at the trigger's calls), so that the title's other
// threads, which keep running, never see the D3D thread stop for seconds.
struct Runner {
  bool started = false;
  uint8_t* base = nullptr;
  uint32_t title_device = 0, device = 0, scratch = 0, physical = 0, physical_address = 0;
  PPCContext seed{};
  std::string report;
  uint64_t last_slice_end = 0;
  // The case under way.
  size_t index = 0;
  bool in_case = false;
  int phase = 0;  // 0 compared, 1 timed
  uint32_t i = 0;
  std::mt19937_64 rng;
  CallSetup s;
  CallMemory memory;
  std::vector<uint8_t> at_start;
  Result r;
  std::vector<uint32_t> own_ticks, mine_ticks;  // a timed call each
  uint32_t ran = 0, not_run = 0, stopped = 0, nothing_compared = 0;  // cases
};
Runner g_run;

// What the thread of WatchSelfTest reads of a self-test whose thread does not come back from a call.
struct Watched {
  std::atomic<uint64_t> call{0};  // the call under way, counted over all the cases; 0: between two
  std::mutex mutex;
  std::string report, name;
  size_t left = 0;
};
Watched g_watched;

void Report(Runner& run, const std::string& text) {
  run.report += text;
  const std::lock_guard lock(g_watched.mutex);
  g_watched.report = run.report;
}

void Randomize(Runner& run) {
  uint8_t* p = g_mem.Host(run.scratch);
  for (uint32_t i = 0; i < kScratchBytes; i += 8) {
    const uint64_t v = run.rng();
    std::memcpy(p + i, &v, 8);
  }
}

// The case ended without its result: its inputs use fields the title's layout lacks.
void RefuseCase(Runner& run) {
  Write(run.memory.restored, run.at_start);
  Report(run, NotRunLine(run.r.name, run.s.missing));
  ++run.not_run;
  run.in_case = false;
  ++run.index;
}
// The case reached the runtime's GPU wait: the next one runs.
void StopCase(Runner& run) {
  Write(run.memory.restored, run.at_start);
  const std::string line = WaitedLine(run.r.name, run.i, run.phase == 1, run.s.waited);
  REXLOG_WARN("Any360 D3D self-test: {}", line.substr(0, line.size() - 1));
  Report(run, line);
  ++run.stopped;
  run.in_case = false;
  ++run.index;
}

// False: the case is not run.
bool StartCase(Runner& run, const Case& c) {
  run.in_case = true, run.phase = 0, run.i = 0;
  run.r = Result{};
  run.r.name = c.name;
  run.own_ticks.clear(), run.mine_ticks.clear();
  run.rng.seed(0x5EED0000u ^ uint32_t(std::hash<std::string>{}(c.name)));
  run.s = CallSetup{};
  run.s.base = run.base, run.s.device = run.device, run.s.scratch = run.scratch, run.s.rng = &run.rng;
  if (c.physical) run.s.physical = run.physical, run.s.physical_address = run.physical_address;
  // The call's stack: in the self-test's own memory past the scratch (seed.r1).
  run.s.stack = (uint32_t(run.seed.r1.u32) - 0x1000u) & ~0xFu;
  run.memory = MemoryOf(c, run.s);
  run.at_start = Read(run.memory.restored);
  REXLOG_INFO("Any360 D3D self-test: {}", c.name);
  {
    const std::lock_guard lock(g_watched.mutex);
    g_watched.name = c.name, g_watched.left = Cases().size() - run.index - 1;
  }
  if (Rehearse(c, run.s, run.seed, run.memory)) return true;
  RefuseCase(run);
  return false;
}

// The calls timed in a row, and the registers a call takes (put back before each).
constexpr int kRepeat = 8;
inline void RestoreArguments(PPCContext& ctx, const PPCContext& call) {
  ctx.r1 = call.r1, ctx.r3 = call.r3, ctx.r4 = call.r4, ctx.r5 = call.r5, ctx.r6 = call.r6;
  ctx.r7 = call.r7, ctx.r8 = call.r8, ctx.r9 = call.r9, ctx.r10 = call.r10;
}
// What putting the registers back kRepeat times costs, with the clock read twice, in ticks (the median of many).
double RepeatTicks(const PPCContext& call) {
  std::vector<uint32_t> v(2001);
  PPCContext ctx = call;
  for (uint32_t& t : v) {
    const uint64_t a = Ticks();
    for (int k = 0; k < kRepeat; ++k) {
      RestoreArguments(ctx, call);
      std::atomic_signal_fence(std::memory_order_seq_cst);
    }
    t = uint32_t(Ticks() - a);
  }
  return Median(v);
}

// One call of the case: compared (phase 0) or timed (phase 1).
void OneCall(Runner& run, const Case& c) {
  uint8_t* base = run.base;
  CallSetup& s = run.s;
  Randomize(run);
  PPCContext call = run.seed;
  s.call = run.i;
  c.setup(s, call);
  if (s.missing.Any()) return;
  call.r1.u64 = s.stack;
  if (run.phase == 0) {
    CompareCall(c, s, base, run.memory, call, run.i, run.r);
    return;
  }
  const std::vector<Region>& restored = run.memory.restored;
  const std::vector<uint8_t> before = Read(restored);
  // Timed, in alternating order (the second side finds the memory in the cache), kRepeat calls in a row on the
  // memory each leaves (the clock's tick is coarse next to a call), the argument registers put back before each;
  // a sample where the replacement declined a call is not kept.
  PPCContext own = call, mine = call;
  uint64_t own_ticks = 0, mine_ticks = 0;
  bool taken = true;
  for (int side = 0; side < 2; ++side) {
    const bool original_now = (side == 0) == bool(run.i & 1);
    PPCContext& ctx = original_now ? own : mine;
    SyncCsr(ctx);
    const WatchedWaits waits;
    const uint64_t a = Ticks();
    for (int k = 0; k < kRepeat; ++k) {
      RestoreArguments(ctx, call);
      if (original_now) c.original(ctx, base);
      else taken = c.native(ctx, base) && taken;
    }
    (original_now ? own_ticks : mine_ticks) = Ticks() - a;
    Write(restored, before);
    if (waits.Reached()) {
      s.waited = original_now ? CallSetup::Waited::kOriginal : CallSetup::Waited::kReplacement;
      return;
    }
  }
  if (taken) run.own_ticks.push_back(uint32_t(own_ticks)), run.mine_ticks.push_back(uint32_t(mine_ticks));
}

void EndCase(Runner& run) {
  Write(run.memory.restored, run.at_start);
  Result& r = run.r;
  // The median sample of each side (an interrupt in a call of 20 ns would weigh on a mean), less what reading the
  // clock and putting the registers back cost, a call.
  if (!run.own_ticks.empty()) {
    const double overhead = RepeatTicks(run.seed);
    r.original_ns = std::max(Median(run.own_ticks) - overhead, 0.0) * NsPerTick() / kRepeat;
    r.native_ns = std::max(Median(run.mine_ticks) - overhead, 0.0) * NsPerTick() / kRepeat;
  }
  Report(run, ReportLine(r));
  ++run.ran;
  run.nothing_compared += r.native_calls == 0;
  run.in_case = false;
  ++run.index;
}

[[noreturn]] void Finish(const std::string& report) {
  for (size_t at = 0; at < report.size();) {
    const size_t end = report.find('\n', at);
    REXLOG_INFO("{}", report.substr(at, end - at));
    at = end + 1;
  }
  if (FILE* f = std::fopen("d3d_selftest.txt", "w")) {
    std::fputs(report.c_str(), f);
    std::fclose(f);
  }
  std::fflush(nullptr);
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
#ifdef _WIN32
  TerminateProcess(GetCurrentProcess(), 0);
#endif
  std::_Exit(0);
}

// The step's `stuck` (d3d_wait_watch.h): the case under way goes back to its wait each time the wait is ended.
void StuckInWait() { Finish(g_run.report + StuckLine(g_run.r.name, true, Cases().size() - g_run.index - 1)); }

bool Start(Runner& run, const PPCContext& ctx, uint8_t* base, uint32_t device) {
  g_mem.base = base;
  g_mem.physical_offset = uint32_t(rex::memory::GuestPtr<uint8_t*>(base, 0xE0000000u) - (base + 0xE0000000u));
  rex::system::KernelState* kernel = rex::system::kernel_state();
  // The self-test's own memory: a copy of the device (the title's other threads keep using the real one, which the
  // cases must not write or put back), the scratch, then 64 KB for the calls' stack.
  const uint32_t own = kernel ? kernel->memory()->SystemHeapAlloc(kDeviceBytes + kScratchBytes + 0x10000, 4096) : 0;
  char head[160];
  std::snprintf(head, sizeof head, "Any360 D3D self-test: %zu cases on a copy of device %08X\n", Cases().size(),
                device);
  run.report = head;
  if (!own) {
    run.report += "no memory for the self-test\n";
    return false;
  }
  std::memcpy(g_mem.Host(own), g_mem.Host(device), kDeviceBytes);
  run.started = true;
  run.base = base;
  run.title_device = device;
  run.device = own;
  run.scratch = own + kDeviceBytes;
  run.seed = ctx;
  run.seed.r1.u64 = run.scratch + kScratchBytes + 0x10000 - 0x100;
  // Physical memory for the cases that read what the GPU writes (a query's blocks), through the view at 0xC0000000
  // as the runtime reads it; none when the heap gives none or its view is past the plain range.
  const uint32_t at = kernel->memory()->SystemHeapAlloc(kPhysicalBytes, 4096, rex::memory::kSystemHeapPhysical);
  const uint32_t physical = at ? kernel->memory()->GetPhysicalAddress(at) : UINT32_MAX;
  if (physical != UINT32_MAX && uint64_t(physical) + kPhysicalBytes <= 0x20000000u) {
    run.physical_address = physical;
    run.physical = 0xC0000000u + physical;
    std::memset(g_mem.Host(run.physical), 0, kPhysicalBytes);
  } else {
    char line[160];
    std::snprintf(line, sizeof line,
                  "no physical memory for the self-test (heap %08X, physical %08X): the cases that need it decline\n", at,
                  physical);
    run.report += line;
  }
  return true;
}

}  // namespace

bool Register(const Case& c) {
  Cases().push_back(c);
  g_registered.fetch_add(1, std::memory_order_relaxed);
  return true;
}

bool SelfTestAsked() { return REXCVAR_GET(any360_d3d_selftest); }

void WatchSelfTest() {
  static std::atomic<bool> watched{false};
  if (!REXCVAR_GET(any360_d3d_selftest) || watched.exchange(true)) return;
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(kSelfTestWait));
    const Progress progress = g_progress.load(std::memory_order_relaxed);
    if (progress != Progress::kRunning) {
      REXLOG_ERROR("{}", WaitingLine(g_registered.load(std::memory_order_relaxed), progress == Progress::kCounting,
                                     REXCVAR_GET(any360_d3d_selftest_after)));
    }
    for (LongCall call; !call.Look(g_watched.call.load(std::memory_order_relaxed));) {
      std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    std::string report;
    {
      const std::lock_guard lock(g_watched.mutex);
      report = g_watched.report + StuckLine(g_watched.name, false, g_watched.left);
    }
    Finish(report);
  }).detach();
}

void FirstDevice(const PPCContext& ctx, uint8_t* base, uint32_t device) {
  // Several of the title's threads make D3D calls: one at a time works on the self-test, the others go on.
  static std::mutex one_thread;
  const SelfTestTurn turn(one_thread);
  if (!turn) return;
  Runner& run = g_run;
  if (!run.started) {
    if (!REXCVAR_GET(any360_d3d_selftest)) {
      g_device_calls_left = -1;  // off: never called again
      return;
    }
    // The first call only counts the calls to wait for.
    static bool counted = false;
    if (!counted) {
      counted = true;
      g_progress.store(Progress::kCounting, std::memory_order_relaxed);
      const int32_t after = REXCVAR_GET(any360_d3d_selftest_after);
      if (after > 1) {
        g_device_calls_left = after - 1;
        return;
      }
    }
    g_progress.store(Progress::kRunning, std::memory_order_relaxed);
    if (!Start(run, ctx, base, device)) Finish(run.report);
    // From here every call is a slice (g_device_calls_left stays 0).
  }
  RunOnThread(run.seed, ctx);
  // A slice of at most any360_d3d_selftest_slice_ms, then the frame's time for the title.
  const double ns = NsPerTick();
  const uint64_t now = Ticks();
  if (run.last_slice_end && double(now - run.last_slice_end) * ns < 16e6) return;
  const uint64_t budget = uint64_t(double(std::max(REXCVAR_GET(any360_d3d_selftest_slice_ms), 1)) * 1e6 / ns);
  // The title's thread gets its MXCSR back as it was (its context's cache of the flush bits stays true).
  const uint32_t title_csr = _mm_getcsr();
  xdk::D3dWatchedWaits().stuck = &StuckInWait;
  static uint64_t calls = 0;
  while (Ticks() - now < budget) {
    const std::string only = REXCVAR_GET(any360_d3d_selftest_only);
    const auto wanted = [&](const std::string& name) {
      // Several texts, separated by commas: a case runs when its name contains one.
      for (size_t at = 0; at <= only.size();) {
        const size_t comma = std::min(only.find(',', at), only.size());
        if (comma > at && name.find(only.substr(at, comma - at)) != std::string::npos) return true;
        at = comma + 1;
      }
      return false;
    };
    while (run.index < Cases().size() && !run.in_case && !only.empty() && !wanted(Cases()[run.index].name)) ++run.index;
    if (run.index >= Cases().size()) {
      char line[120];
      std::snprintf(line, sizeof line, "%u cases run (%u with nothing compared), %u not run, %u stopped at a GPU wait\n",
                    run.ran, run.nothing_compared, run.not_run, run.stopped);
      Finish(run.report + line);
    }
    const Case& c = Cases()[run.index];
    if (!run.in_case && !StartCase(run, c)) continue;
    g_watched.call.store(++calls, std::memory_order_relaxed);
    OneCall(run, c);
    g_watched.call.store(0, std::memory_order_relaxed);
    if (run.s.missing.Any()) {
      RefuseCase(run);
      continue;
    }
    if (run.s.waited != CallSetup::Waited::kNo) {
      StopCase(run);
      continue;
    }
    if (++run.i >= c.calls) {
      run.i = 0;
      if (++run.phase == 2) EndCase(run);
    }
  }
  _mm_setcsr(title_csr);
  run.last_slice_end = Ticks();
}

}  // namespace any360::host::rexglue::d3d
