// The hitch tracer's sampling (any360/host/hitch_tracer.h) on a thread that spins in a known function: the report must
// put that thread first (it used the cycles), name the function, and the sampling must not hang the sampled thread
// (nothing allocated while it is suspended). Then the function profiler's (any360/host/profiler.h) on a thread that
// spins under a function named as a title's (sub_8200ABCD) beside an idle one: the title function first, its own time
// most of the stretch, the spin among the host frames. Windows only; elsewhere nothing is captured and the test passes.
// Everywhere: the profiler's caller-to-callee times (AddTitleEdges) on stacks written by hand.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "any360/host/guest_fault.h"
#include "any360/host/hitch_tracer.h"
#include "any360/host/profiler.h"
#include "any360/host/usage.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <timeapi.h>
#include <d3d11.h>
#else
#include <sched.h>
#endif

namespace {

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

std::atomic<uint64_t> g_spins{0};

// The function the tracer must find: busy (and allocating, as a title's code may, to catch a sampler that would
// deadlock on the heap lock) until `stop` is set. Until the sampling ends, not for a fixed time: on a loaded machine
// the sampler's sleeps run long, and a spin of a fixed 120 ms had ended before most of the rounds (the test failed
// now and then under a suite run beside game builds).
__attribute__((noinline)) void SpinInKnownFunction(const std::atomic<bool>& stop) {
  while (!stop.load(std::memory_order_relaxed)) {
    std::string s(64, char('a' + g_spins.load() % 26));
    g_spins += s.size();
  }
}


// A title function that works half a millisecond at each clock tick it wakes on, as an audio thread does: caught running
// by a sampler woken by the same ticks more often than its share of the time.
extern "C" __attribute__((noinline)) void sub_8200BCDE(const std::atomic<bool>& stop) {
  while (!stop.load(std::memory_order_relaxed)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(500);
    while (std::chrono::steady_clock::now() < until) ++g_spins;
  }
}

void TestProfileScale() {
  using Sampler = any360::host::diagnostics::ProfileSampler;
  CHECK(Sampler::Scale(4000, 1000, 16) == 0.25);  // 4 ms used, caught for 16
  CHECK(Sampler::Scale(4000, 1000, 2) == 2);
  CHECK(Sampler::Scale(4000, 1000, 0) == 1 && Sampler::Scale(4000, 0, 16) == 1);
}

void TestTitleEdges() {
  namespace diag = any360::host::diagnostics;
  constexpr uint32_t kA = 0x82000100, kB = 0x82000200, kC = 0x82000300;
  diag::TitleEdges edges;
  const auto own = [&](uint32_t caller, uint32_t callee) { return edges.count({caller, callee}) ? edges[{caller, callee}].own : -1.0; };
  const auto total = [&](uint32_t caller, uint32_t callee) { return edges.count({caller, callee}) ? edges[{caller, callee}].total : -1.0; };
  // No title function: nothing.
  diag::AddTitleEdges({}, false, 1, edges);
  diag::AddTitleEdges({}, true, 1, edges);
  CHECK(edges.empty());
  // C calls B calls A.
  diag::AddTitleEdges({kA, kB, kC}, false, 2, edges);
  CHECK(edges.size() == 3);
  CHECK(own(kB, kA) == 2 && total(kB, kA) == 2);
  CHECK(own(kC, kB) == 0 && total(kC, kB) == 2);
  CHECK(own(diag::kNoTitleCaller, kC) == 0 && total(diag::kNoTitleCaller, kC) == 2);
  // The same callee under another caller, on a stack cut short: its own row, the first one unchanged.
  diag::AddTitleEdges({kA, kC}, true, 4, edges);
  CHECK(own(kC, kA) == 4 && total(kC, kA) == 4 && own(kB, kA) == 2);
  CHECK(total(diag::kCallerPastDepth, kC) == 4 && total(diag::kNoTitleCaller, kC) == 2);
  // A binding and the title's code it calls share an address: one function.
  edges.clear();
  diag::AddTitleEdges({kA, kA, kB, kB}, false, 1, edges);
  CHECK(edges.size() == 2 && own(kB, kA) == 1 && total(kB, kA) == 1 && total(diag::kNoTitleCaller, kB) == 1);
  // A and B that call each other: each edge once a sample.
  edges.clear();
  diag::AddTitleEdges({kA, kB, kA, kB, kA}, false, 1, edges);
  CHECK(edges.size() == 3);
  CHECK(own(kB, kA) == 1 && total(kB, kA) == 1 && own(kA, kB) == 0 && total(kA, kB) == 1);
  CHECK(own(diag::kNoTitleCaller, kA) == 0 && total(diag::kNoTitleCaller, kA) == 1);
}

#if defined(_WIN32)
// GPU work the system counts against this process: a large target cleared again and again on a D3D11 device (the
// hardware one), timed by the device's own timestamps; returns those ns, < 0 without a device. `meter` is read once the
// work is done, while the device still exists (the system's statistics of a process end with its last device there).
int64_t GpuWork(int clears, any360::host::UsageMeter& meter, any360::host::UsageShares& shares) {
  ID3D11Device* device = nullptr;
  ID3D11DeviceContext* context = nullptr;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device,
                               nullptr, &context))) {
    return -1;
  }
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = desc.Height = 4096;
  desc.MipLevels = desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
  desc.SampleDesc.Count = 1;
  desc.BindFlags = D3D11_BIND_RENDER_TARGET;
  ID3D11Texture2D* texture = nullptr;
  ID3D11RenderTargetView* view = nullptr;
  ID3D11Query *disjoint = nullptr, *begin = nullptr, *end = nullptr;
  D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
  D3D11_QUERY_DESC qt{D3D11_QUERY_TIMESTAMP, 0};
  int64_t ns = -1;
  if (SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture)) &&
      SUCCEEDED(device->CreateRenderTargetView(texture, nullptr, &view)) && SUCCEEDED(device->CreateQuery(&qd, &disjoint)) &&
      SUCCEEDED(device->CreateQuery(&qt, &begin)) && SUCCEEDED(device->CreateQuery(&qt, &end))) {
    context->Begin(disjoint);
    context->End(begin);
    for (int i = 0; i < clears; ++i) {
      const float colour[4] = {float(i & 1), 0.5f, 0.25f, 1.0f};
      context->ClearRenderTargetView(view, colour);
    }
    context->End(end);
    context->End(disjoint);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
    while (context->GetData(disjoint, &d, sizeof d, 0) == S_FALSE) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    UINT64 t0 = 0, t1 = 0;
    context->GetData(begin, &t0, sizeof t0, 0);
    context->GetData(end, &t1, sizeof t1, 0);
    if (!d.Disjoint && d.Frequency && t1 > t0) ns = int64_t(double(t1 - t0) * 1e9 / double(d.Frequency));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    shares = meter.Take();
  }
  for (IUnknown* u : {static_cast<IUnknown*>(end), static_cast<IUnknown*>(begin), static_cast<IUnknown*>(disjoint),
                      static_cast<IUnknown*>(view), static_cast<IUnknown*>(texture), static_cast<IUnknown*>(context),
                      static_cast<IUnknown*>(device)}) {
    if (u) u->Release();
  }
  return ns;
}
#endif

// The usage meter (any360/host/usage.h): the shares from a period's figures and their text; then the process's own
// figures: one thread spinning reads as about one core, the allowed processors as the affinity says, and the GPU's
// time the system counts against the process as about what the device's timestamps measured.
void TestUsage() {
  using any360::host::ComputeUsage;
  using any360::host::FormatUsage;
  using any360::host::UsageMeter;
  const auto s = ComputeUsage(1000000000, 2450000000, 8, 620000000, 600000000);
  CHECK(s.cpu_core_pct > 244.9 && s.cpu_core_pct < 245.1);
  CHECK(s.cpu_allowed_pct > 30.6 && s.cpu_allowed_pct < 30.7);
  CHECK(s.gpu_pct > 61.9 && s.gpu_pct < 62.1);
  CHECK(s.gpu_own_pct > 59.9 && s.gpu_own_pct < 60.1);
  CHECK(FormatUsage(s) == "CPU 245% of a core, 31% of the 8 allowed; GPU 62% (system), 60% (batches)");
  const auto unknown = ComputeUsage(1000000000, 500000000, 0, -1, -1);
  CHECK(unknown.cpu_allowed_pct < 0 && unknown.gpu_pct < 0 && unknown.gpu_own_pct < 0);
  CHECK(FormatUsage(unknown) == "CPU 50% of a core");
  CHECK(FormatUsage(ComputeUsage(1000000000, 0, 2, -1, 250000000)) == "CPU 0% of a core, 0% of the 2 allowed; GPU 25% (batches)");
  CHECK(ComputeUsage(0, 5, 1, 5, 5).cpu_core_pct < 0);  // no time passed: nothing known
  auto masked = ComputeUsage(1000000000, 1000000000, 2, -1, -1);
  masked.mask = 0x3;
  CHECK(FormatUsage(masked) == "CPU 100% of a core, 50% of the 2 allowed (mask 0x3)");
  masked.mask_resets = 1;
  CHECK(FormatUsage(masked) == "CPU 100% of a core, 50% of the 2 allowed (mask 0x3, set again 1 time)");
  masked.mask_resets = 2;
  CHECK(FormatUsage(masked) == "CPU 100% of a core, 50% of the 2 allowed (mask 0x3, set again 2 times)");

  using any360::host::ParseAffinityMask;
  CHECK(ParseAffinityMask("0xFF") == 0xFF && ParseAffinityMask("0x3") == 0x3 && ParseAffinityMask(" 0Xff00 ") == 0xFF00);
  CHECK(ParseAffinityMask("255") == 0xFF && ParseAffinityMask("3") == 0x3);
  CHECK(ParseAffinityMask("0-7") == 0xFF && ParseAffinityMask("0,1") == 0x3 && ParseAffinityMask("8-15") == 0xFF00);
  CHECK(ParseAffinityMask("0-1,4,6-7") == 0xD3 && ParseAffinityMask("63") == 63 && ParseAffinityMask("63-63") == (1ull << 63));
  CHECK(ParseAffinityMask("") == 0 && ParseAffinityMask("0x") == 0 && ParseAffinityMask("zz") == 0);
  CHECK(ParseAffinityMask("7-0") == 0 && ParseAffinityMask("0-64") == 0 && ParseAffinityMask("1,,2") == 0);
  CHECK(ParseAffinityMask("0x1FFFFFFFFFFFFFFFF") == 0 && ParseAffinityMask("0") == 0);

  const auto meter_start = std::chrono::steady_clock::now();
  UsageMeter meter;
  std::atomic<bool> stop{false};
  std::thread spinner([&] {
    while (!stop.load(std::memory_order_relaxed)) g_spins.fetch_add(1, std::memory_order_relaxed);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  stop = true;
  double spinner_core_pct = 100.0;  // what the spinner got of a core; all of it where the system cannot say
#if defined(_WIN32)
  {
    FILETIME created, exited, kernel, user;
    if (GetThreadTimes(static_cast<HANDLE>(spinner.native_handle()), &created, &exited, &kernel, &user)) {
      const auto ticks = [](const FILETIME& f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
      const double ms = (ticks(kernel) + ticks(user)) / 1e4;
      spinner_core_pct = 100.0 * ms / std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - meter_start).count();
    }
  }
#endif
  spinner.join();
  const auto spun = meter.Take();
  // About the core the spinner got: on a loaded machine (a suite run beside game builds) it got 39% of one, so the
  // reading is checked against the thread's own processor time, not against a whole core.
  CHECK(spun.cpu_core_pct > 0.7 * spinner_core_pct && spun.cpu_core_pct < 1.3 * spinner_core_pct + 20);
  CHECK(spinner_core_pct > 5);  // it ran
  CHECK(spun.cores >= 1 && spun.cores == UsageMeter::AllowedProcessors());
  std::printf("host_diagnostics_tests: one thread spinning 400 ms reads as %s\n", FormatUsage(spun).c_str());
#if defined(_WIN32)
  DWORD_PTR process = 0, system = 0;
  GetProcessAffinityMask(GetCurrentProcess(), &process, &system);
  uint32_t allowed = 0;
  for (DWORD_PTR m = process; m; m &= m - 1) ++allowed;
  CHECK(UsageMeter::AllowedProcessors() == allowed);
  CHECK(!meter.GpuEngineNs().empty());
  // A kept mask holds: set, changed behind its back (as a runtime's own processor setup does), set again by Take.
  {
    using any360::host::KeepProcessAffinity;
    using any360::host::KeptProcessAffinity;
    using any360::host::ProcessAffinity;
    using any360::host::SetProcessAffinity;
    const uint64_t original = ProcessAffinity();
    const uint64_t first = original & (~original + 1);  // its lowest processor
    CHECK(original != 0 && uint64_t(process) == original);
    CHECK(KeepProcessAffinity(first) && KeptProcessAffinity() == first && ProcessAffinity() == first);
    CHECK(UsageMeter::AllowedProcessors() == 1);
    CHECK(SetProcessAffinity(original) && ProcessAffinity() == original);
    const auto held = meter.Take();
    CHECK(held.mask == first && held.mask_resets == 1 && ProcessAffinity() == first);
    const auto still = meter.Take();
    CHECK(still.mask == first && still.mask_resets == 0);
    CHECK(KeepProcessAffinity(0) && KeptProcessAffinity() == 0 && ProcessAffinity() == first);  // none kept: left as is
    CHECK(SetProcessAffinity(original) && ProcessAffinity() == original);
    CHECK(meter.Take().mask_resets == 0 && ProcessAffinity() == original);
    CHECK(!SetProcessAffinity(0));
    std::printf("host_diagnostics_tests: mask 0x%llX kept against a reset to 0x%llX: %s\n", (unsigned long long)first,
                (unsigned long long)original, FormatUsage(held).c_str());
  }
  // Counted at least half of what the device timed, on one of three tries. The device's timestamps span the work
  // plus whatever other processes ran on the GPU in between (268 ms timed, 128 ms counted on a suite beside another
  // title's tests): a meter that counts the process wrongly fails all three. No tighter upper bound than the period
  // itself (gpu_pct <= 101): with other processes on the GPU, the system counted this process 3x the device's
  // timestamps (590 ms for 189 ms) on a suite run beside game launches.
  bool counted_enough = false;
  for (int attempt = 1; attempt <= 3 && !counted_enough; ++attempt) {
    meter.Take();
    const auto wall0 = std::chrono::steady_clock::now();
    any360::host::UsageShares worked;
    const int64_t timed = GpuWork(3000, meter, worked);
    const double wall_ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - wall0).count();
    const double counted_ns = worked.gpu_pct / 100.0 * wall_ns;
    CHECK(timed > 20000000);  // the work took the GPU 20 ms or more
    CHECK(worked.gpu_pct >= 0 && worked.gpu_pct <= 101);
    counted_enough = counted_ns > 0.5 * double(timed);
    std::printf("host_diagnostics_tests: GPU work the device timed at %.1f ms, the system counted %.1f ms (%s), try %d\n",
                double(timed) / 1e6, counted_ns / 1e6, FormatUsage(worked).c_str(), attempt);
  }
  CHECK(counted_enough);
#endif
}

}  // namespace

// A title function as the recompiled code names them, spinning through the known function.
// (A frame of its own: work after the call keeps it from being a tail jump.)
extern "C" __attribute__((noinline)) void sub_8200ABCD(const std::atomic<bool>& stop) {
  SpinInKnownFunction(stop);
  g_spins.fetch_add(1);
}

// The processors of --any360_cpu_affinity read from a command line in its forms; then the process confined to two of
// its processors: a later call opening it to all of them does not widen it, and a thread made afterwards runs on the
// two alone. Last: it narrows this test's own process for good.
void TestEntryAffinity() {
  using namespace any360::host;
  CHECK(AffinityFromArguments("game.exe --any360_cpu_affinity=0xFF --x") == 0xFF);
  CHECK(AffinityFromArguments("\"C:\\a b\\game.exe\" --any360_cpu_affinity 0-3") == 0xF);
  CHECK(AffinityFromArguments("game.exe \"--any360_cpu_affinity=0x3F00\"") == 0x3F00);
  CHECK(AffinityFromArguments("game.exe --any360_cpu_affinityx=0xFF") == 0 && AffinityFromArguments("game.exe") == 0);
  CHECK(AffinityFromArguments("game.exe --any360_cpu_affinity=nope") == 0);
  const uint64_t all = ProcessAffinity();
  uint64_t two = 0;
  for (int i = 0, n = 0; i < 64 && n < 2; ++i) {
    if (all >> i & 1) two |= uint64_t(1) << i, ++n;
  }
  if (two == all) {
    std::printf("host_diagnostics_tests: entry affinity: one processor allowed, the confinement left untested\n");
    return;
  }
  CHECK(ConfineProcessAffinity(two) && ConfinedProcessAffinity() == two && ProcessAffinity() == two);
  SetProcessAffinity(all);
  CHECK(ProcessAffinity() == two);
  uint64_t thread_mask = 0;
  std::thread later([&] {
#if defined(_WIN32)
    GROUP_AFFINITY affinity{};
    if (GetThreadGroupAffinity(GetCurrentThread(), &affinity)) thread_mask = affinity.Mask;
#else
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) == 0) {
      for (int i = 0; i < 64; ++i) {
        if (CPU_ISSET(i, &set)) thread_mask |= uint64_t(1) << i;
      }
    }
#endif
  });
  later.join();
  CHECK(thread_mask == two);
  std::printf("host_diagnostics_tests: entry affinity: confined to 0x%llX of 0x%llX, a call for all kept 0x%llX, a new "
              "thread on 0x%llX\n",
              (unsigned long long)two, (unsigned long long)all, (unsigned long long)ProcessAffinity(),
              (unsigned long long)thread_mask);
}

// The guest fault report: every line it gives for a fault with and without the dispatch's registers, the first
// fault only taken (from any thread), and the host address placed in this program.
void GuestFaultTests() {
  namespace diag = any360::host::diagnostics;
  CHECK(diag::CurrentGuestFaultNotes() == nullptr);
  diag::SetGuestFaultNotes([] { return std::vector<std::string>{"note"}; });
  CHECK(diag::CurrentGuestFaultNotes() && diag::CurrentGuestFaultNotes()().at(0) == "note");
  diag::SetGuestFaultNotes(nullptr);
  diag::GuestFault fault;
  fault.address = 0;
  fault.host_where = "crackdown+0x1234";
  fault.thread = "any360::sys thread 4097 (KTHREAD 70010000): start 82001000";
  fault.outcome = "the process ends here";
  std::vector<std::string> lines = diag::GuestFaultLines(fault);
  CHECK(lines.size() == 3);
  if (lines.size() == 3) {
    CHECK(lines[0] == "Any360 guest fault: read of guest 00000000 at host crackdown+0x1234, on any360::sys thread 4097 "
                      "(KTHREAD 70010000): start 82001000");
    CHECK(lines[1] == "Any360 guest fault: outside any guest function the any360::sys dispatcher entered: registers unknown");
    CHECK(lines[2] == "Any360 guest fault: the process ends here");
  }
  fault.write = true;
  fault.address = 0x18;
  fault.registers = true;
  fault.entry = 0x82001000;
  fault.lr = 0x82001044;
  fault.ctr = 0x82002000;
  for (int r = 0; r < 32; ++r) fault.gpr[r] = 0x100000000ull + 0x10u * r;
  fault.outcome.clear();
  lines = diag::GuestFaultLines(fault);
  CHECK(lines.size() == 6);
  if (lines.size() == 6) {
    CHECK(lines[0].rfind("Any360 guest fault: write of guest 00000018 at host crackdown+0x1234, on ", 0) == 0);
    CHECK(lines[1] == "Any360 guest fault: in guest code entered at 82001000: lr 82001044 ctr 82002000 r1 00000010 r2 00000020 "
                      "r13 000000D0");
    CHECK(lines[2] == "Any360 guest fault: r0 00000000 r1 00000010 r2 00000020 r3 00000030 r4 00000040 r5 00000050 r6 00000060 "
                      "r7 00000070");
    CHECK(lines[5] == "Any360 guest fault: r24 00000180 r25 00000190 r26 000001A0 r27 000001B0 r28 000001C0 r29 000001D0 "
                      "r30 000001E0 r31 000001F0");
  }
  fault.entry = 0;
  lines = diag::GuestFaultLines(fault);
  CHECK(lines.size() == 6 && lines[1].rfind("Any360 guest fault: in a runtime thread's guest code: lr 82001044", 0) == 0);
  std::atomic<int> taken{0};
  std::vector<std::thread> racers;
  for (int i = 0; i < 8; ++i) racers.emplace_back([&] { taken += diag::TakeFirstGuestFault() ? 1 : 0; });
  for (std::thread& t : racers) t.join();
  CHECK(taken == 1 && !diag::TakeFirstGuestFault());
  const std::string here = diag::HostWhere(reinterpret_cast<uintptr_t>(&GuestFaultTests));
  CHECK(here.find("host_diagnostics_tests") != std::string::npos && here.find("+0x") != std::string::npos);
  CHECK(diag::HostWhere(0x10).find("+0x") == std::string::npos);
}

// When the hitch tracer traces: by a run of fast frames, or from a time on. Then the tracer itself on frames of 20 ms
// (over half its 30 ms) and one of 200 ms: a report only when armed by time.
void HitchArmingTests() {
  namespace diag = any360::host::diagnostics;
  CHECK(!diag::HitchArmed(299, 0, 1000, 1000));
  CHECK(diag::HitchArmed(300, 0, 0, 0));
  CHECK(!diag::HitchArmed(300, 70, 69.9, 1000));
  CHECK(diag::HitchArmed(0, 70, 70, 2));
  CHECK(!diag::HitchArmed(0, 70, 80, 1.9));
#if defined(_WIN32)
  for (const double after : {0.0, 0.1}) {
    const std::filesystem::path folder = after > 0 ? "hitch_test_by_time" : "hitch_test_by_streak";
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::atomic<int> logged{0};
    {
      diag::HitchTracer tracer(30, folder.string(), 1, [&](const std::string&) { ++logged; }, after);
      for (int i = 0; i < 20; ++i) {
        tracer.Frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      tracer.Frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      tracer.Frame();
      for (int i = 0; after > 0 && !logged && i < 2000; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(logged == (after > 0 ? 1 : 0));
    CHECK(std::filesystem::exists(folder / "hitch_1.txt", ec) == (after > 0));
    std::filesystem::remove_all(folder, ec);
  }
#endif
}

int main() {
  GuestFaultTests();
  HitchArmingTests();
#if defined(_WIN32)
  namespace diag = any360::host::diagnostics;
  timeBeginPeriod(1);  // sleeps of 2 ms, not the default 15.6
  std::atomic<bool> go{false}, stop{false};
  std::thread spinner([&] {
    SetThreadDescription(GetCurrentThread(), L"spinner");
    while (!go) std::this_thread::yield();
    SpinInKnownFunction(stop);
  });
  go = true;
  // Sampled once it spins in the known function: on a loaded machine a fixed 10 ms was not always enough for it to
  // get there, and every sample caught it on its way in.
  while (g_spins.load() < 64 * 1000) std::this_thread::yield();
  diag::HitchSampler sampler;
  const auto start = std::chrono::steady_clock::now();
  sampler.Refresh();
  sampler.Begin();
  for (int i = 0; i < 30; ++i) {
    sampler.Sample();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  const std::string report = sampler.End(60.0);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  stop = true;
  spinner.join();
  // The busiest thread is the spinner, and its samples are in the known function.
  const size_t first = report.find("\nThread "), second = report.find("\nThread ", first + 1);
  const std::string busiest = report.substr(first, second == std::string::npos ? std::string::npos : second - first);
  CHECK(first != std::string::npos);
  CHECK(busiest.find("\"spinner\"") != std::string::npos);
  CHECK(busiest.find("SpinInKnownFunction") != std::string::npos);
  // The spinner ran on and the sampling did not stall. A sampler that deadlocked on the suspended spinner never
  // returns; a loaded machine (a suite run beside game builds) only stretches the rounds' sleeps, past 3 s at times.
  CHECK(g_spins.load() > 0 && ms < 20000);
  std::printf("host_diagnostics_tests: sampled 30 rounds in %.0f ms; the busiest thread %s\n", ms,
              busiest.find("SpinInKnownFunction") != std::string::npos ? "found in SpinInKnownFunction" : "NOT found");
  if (g_failures) std::printf("%s\n", report.c_str());

  // The profiler: 100 rounds 2 ms apart over a thread spinning under sub_8200ABCD and one asleep.
  std::atomic<bool> go2{false}, stop2{false};
  std::thread title([&] {
    while (!go2) std::this_thread::yield();
    sub_8200ABCD(stop2);
  });
  std::atomic<uint32_t> burst_id{0};
  std::thread burst([&] {
    burst_id = GetCurrentThreadId();
    while (!go2) std::this_thread::yield();
    sub_8200BCDE(stop2);
  });
  std::thread sleeper([&] {
    while (!stop2) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  });
  go2 = true;
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  const double cycles_per_ms = diag::MeasureCyclesPerMs();
  diag::ProfileSampler profile;
  const auto pstart = std::chrono::steady_clock::now();
  profile.Refresh();
  const diag::ThreadHandle burst_thread(burst_id.load());
  const uint64_t burst_before = burst_thread.Cycles();
  auto round = pstart;
  for (int i = 0; i < 100; ++i) {
    const auto now = std::chrono::steady_clock::now();
    profile.Sample(uint64_t(cycles_per_ms / 10), std::chrono::duration<double, std::milli>(now - round).count());
    round = now;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  const double sampled_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - pstart).count();
  const double burst_ms = double(burst_thread.Cycles() - burst_before) / cycles_per_ms;
  stop2 = true;
  title.join();
  burst.join();
  sleeper.join();
  timeEndPeriod(1);
  std::string text, csv;
  profile.Report(sampled_s, cycles_per_ms, text, csv);
  // The title function first, its own time most of what was sampled; the spin among the host frames.
  const auto own_of = [&](size_t at) {
    if (at == std::string::npos) return 0.0;
    return std::atof(csv.c_str() + csv.find(',', csv.find(',', csv.find(',', at) + 1) + 1) + 1);
  };
  const size_t row = csv.find("title,8200ABCD,");
  const double own_ms = own_of(row);
  // The burst's time is what its thread used, however often it was caught.
  const double burst_own = own_of(csv.find("title,8200BCDE,"));
  CHECK(burst_own > 0 && burst_own < 1.1 * burst_ms + 1);
  std::printf("host_diagnostics_tests: a thread in short bursts used %.1f ms, reported %.1f ms\n", burst_ms, burst_own);
  CHECK(cycles_per_ms > 1e5);
  CHECK(profile.samples() > 30);
  CHECK(row != std::string::npos && row == csv.find("title,"));
  CHECK(text.find("SpinInKnownFunction") != std::string::npos);
  CHECK(text.find("under 8200ABCD") != std::string::npos);  // the host function it calls, under it
  CHECK(csv.find("edge,8200ABCD,none,") != std::string::npos);  // no title function calls it
  // It ran the whole stretch: its own time is processor time, which a loaded machine shares out (a quarter at
  // least on a suite run beside game builds), and never more than the stretch.
  CHECK(own_ms > 0.25 * sampled_s * 1000 && own_ms < 1.2 * sampled_s * 1000);
  std::printf("host_diagnostics_tests: profiled %llu samples in %.0f ms (%.0f cycles a ms); sub_8200ABCD's own time "
              "%.0f ms\n",
              static_cast<unsigned long long>(profile.samples()), sampled_s * 1000, cycles_per_ms, own_ms);
  if (g_failures) std::printf("%s\n%s\n", text.c_str(), csv.c_str());
#endif
  TestTitleEdges();
  TestProfileScale();
  TestUsage();
  TestEntryAffinity();
  std::printf("host_diagnostics_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
