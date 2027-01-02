// host_abi_bench: the cost of the guest-to-host call path a title's system call goes through, on a running reference
// runtime (ReXGlue, tool mode) with any360::sys started, timed on one guest thread with the same loop for every row
// (r3..r10, r1, r13 and lr set, then the call):
//   - the loop with an empty function: what any call through the PowerPC ABI costs at the least;
//   - an Any360 adapter called directly (any360_<name>), and the same call through the title's override
//     (`__imp__<name>` of system_exports.inc) with its group on: the override's own cost is the difference;
//   - the runtime's export (ReXGlue's `__imp__<name>`), and the override with the group off (the runtime through it);
//   - KeTlsGetValue: the export reached through DirectCall, and the override that reads the slot itself;
//   - a translated function's import call (any360::cpu::CallImport), against its export called directly.
// Each row prints nanoseconds and core cycles a call (fastest of the runs; cycles from a calibrated chain of dependent
// adds) and the host heap a call (bytes, allocations).
// The guest thread runs on the lowest logical CPU of the process's affinity mask.
//   host_abi_bench [repeats] [calls a run]   (results kept in docs/perf/archive/<date>-<step>/)
//   host_abi_bench --check-pin                (the pin lands inside the process's mask)
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#undef CreateEvent
#endif

#include "any360/cpu/imports.h"
#include "any360/host/system.h"
#include "any360/sys/alloc_meter.h"
#include "any360/sys/objects.h"
#include "any360/sys/threading_inline.h"
#include "any360/host/system_exports.inc"

extern "C" void any360_KeQueryPerformanceFrequency(PPCContext& ctx, uint8_t* base);

namespace {

using namespace any360::host::rexglue;
using Function = void (*)(PPCContext& ctx, uint8_t* base);

constexpr uint32_t kEntry = 0x82000000;
std::atomic<bool> g_done{false};
std::atomic<int> g_status{0};
rex::Runtime* g_runtime = nullptr;
uint32_t g_repeats = 15, g_calls = 1000000;
double g_ns_per_cycle = 0;

#if defined(_WIN32)
DWORD_PTR LowestProcessCpu() {
  DWORD_PTR process = 0, system = 0;
  if (!GetProcessAffinityMask(GetCurrentProcess(), &process, &system) || !process) return 1;
  return process & (~process + 1);
}

int CheckPin() {
  DWORD_PTR process = 0, system = 0;
  GetProcessAffinityMask(GetCurrentProcess(), &process, &system);
  const DWORD_PTR pin = LowestProcessCpu();
  const DWORD_PTR previous = SetThreadAffinityMask(GetCurrentThread(), pin);
  const bool one = pin && !(pin & (pin - 1)), inside = (pin & process) == pin, lowest = !((pin - 1) & process);
  std::printf("host_abi_bench --check-pin: process mask %llx, pinned %llx: %s\n", (unsigned long long)process,
              (unsigned long long)pin, one && inside && lowest && previous ? "inside, lowest" : "FAILED");
  return one && inside && lowest && previous ? 0 : 1;
}
#endif

[[gnu::noinline]] void Empty(PPCContext&, uint8_t*) { asm volatile(""); }

Function g_reference_frequency = nullptr;

// The shape of an ANY360_REXGLUE_BIND_SYSTEM override with its group on: DirectCall, then the export.
[[gnu::noinline]] void ExportedTlsGet(PPCContext& ctx, uint8_t* base) {
  if (DirectCall(SysGroup::kThreads)) [[likely]] return any360_KeTlsGetValue(ctx, base);
  std::abort();
}

// A `bl` to an import thunk as each side's translated code makes it: the link register set, then the call. The
// recompilation calls the thunk's function, which calls the runtime's export through the import table; Any360's
// translated code calls the export's adapter directly (CallImport).
[[gnu::noinline]] void RecompiledThunk(PPCContext& ctx, uint8_t* base) { g_reference_frequency(ctx, base); }
[[gnu::noinline]] void RecompiledImportCall(PPCContext& ctx, uint8_t* base) {
  ctx.lr = 0x82001004;
  RecompiledThunk(ctx, base);
}
[[gnu::noinline]] void TranslatedImportCall(PPCContext& ctx, uint8_t* base) {
  ctx.lr = 0x82001004;
  any360::cpu::CallImport<any360::cpu::ImportIndex("xboxkrnl", 131)>(ctx, base);
}

void ImportFrequency(PPCContext& ctx, uint8_t* base) {
  constexpr int index = any360::cpu::ImportIndex("xboxkrnl", 131);
  any360::cpu::CallImport<index>(ctx, base);
}

double CalibrateNsPerCycle() {
  constexpr uint64_t kAdds = 200000000;
  double best = 1e30;
  for (int r = 0; r < 5; ++r) {
    uint64_t x = 0;
    const auto start = std::chrono::steady_clock::now();
    for (uint64_t i = 0; i < kAdds / 10; ++i) {
      asm volatile("add $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\t"
                   "add $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0"
                   : "+r"(x));
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    best = std::min(best, ns / double(kAdds));
    if (x != kAdds) std::abort();
  }
  return best;
}

struct Measure {
  double ns = 1e30, bytes = 0, allocations = 0;
};

uint8_t* g_base = nullptr;

Measure Time(Function f, const PPCContext& start, const uint64_t (&args)[8]) {
  Measure m;
  uint64_t calls = 0, bytes = 0, allocs = 0;
  PPCContext ctx = start;
  for (uint32_t r = 0; r < g_repeats; ++r) {
    const auto before = any360::sys::ThreadAllocations();
    const auto t0 = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < g_calls; ++i) {
      PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
      for (int k = 0; k < 8; ++k) regs[k]->u64 = args[k];
      ctx.r1.u64 = start.r1.u64;
      ctx.r13.u64 = start.r13.u64;
      ctx.lr = 0x82000000;
      f(ctx, g_base);
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / g_calls;
    const auto spent = any360::sys::ThreadAllocations() - before;
    calls += g_calls, bytes += spent.bytes, allocs += spent.count;
    m.ns = std::min(m.ns, ns);
  }
  m.bytes = double(bytes) / double(calls), m.allocations = double(allocs) / double(calls);
  return m;
}

void Print(const char* name, const Measure& m, const Measure* floor = nullptr) {
  std::printf("  %-58s | %8.2f | %6.1f | %6.1f %6.3f", name, m.ns, m.ns / g_ns_per_cycle, m.bytes, m.allocations);
  if (floor) std::printf(" | %+7.2f", m.ns - floor->ns);
  std::printf("\n");
}

uint32_t Load32(const uint8_t* base, uint32_t address) {
  uint32_t v;
  std::memcpy(&v, base + address, 4);
  return __builtin_bswap32(v);
}

void Entry(PPCContext& ctx, uint8_t* base) {
#if defined(_WIN32)
  SetThreadAffinityMask(GetCurrentThread(), LowestProcessCpu());
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
  g_base = base;
  std::string error;
  SystemOptions options;
  options.kernel_heap_size = 16 << 20;
  if (!StartSystem(options, error)) {
    std::printf("host_abi_bench: StartSystem: %s\n", error.c_str());
    g_status = 2, g_done = true;
    return;
  }
  EnableSystemGroup(SysGroup::kThreads, true);
  EnableSystemGroup(SysGroup::kObjects, true);
  const uint32_t out = g_runtime->memory()->SystemHeapAlloc(16);
  any360::sys::Objects().CreateEvent(any360::sys::Guest{base}, out, 0, 0, 0);
  const uint32_t event = Load32(base, out);

  g_ns_per_cycle = CalibrateNsPerCycle();
  std::printf("host_abi_bench: %u runs of %u calls, %.3f ns a core cycle (%.2f GHz)\n", g_repeats, g_calls,
              g_ns_per_cycle, 1.0 / g_ns_per_cycle);
  std::printf("  %-58s | %8s | %6s | %6s %6s | %7s\n", "row", "ns", "cycles", "bytes", "allocs", "-floor");
  const uint64_t none[8] = {};
  const uint64_t set_event[8] = {event, 0};
  const Function reference_type = ReferenceExport("__imp__KeGetCurrentProcessType");
  const Function reference_stub = ReferenceExport("__imp__XamAvatarSetMocks");
  const Measure floor = Time(&Empty, ctx, none);
  Print("loop + empty function (the ABI call floor)", floor);
  Print("any360_KeGetCurrentProcessType, direct", Time(&any360_KeGetCurrentProcessType, ctx, none), &floor);
  Print("__imp__KeGetCurrentProcessType, override, group on", Time(&__imp__KeGetCurrentProcessType, ctx, none), &floor);
  Print("any360_NtSetEvent (Any360 event), direct", Time(&any360_NtSetEvent, ctx, set_event), &floor);
  Print("__imp__NtSetEvent (Any360 event), override", Time(&__imp__NtSetEvent, ctx, set_event), &floor);
  Print("any360_KeQueryPerformanceFrequency, direct", Time(&any360_KeQueryPerformanceFrequency, ctx, none), &floor);
  Print("CallImport<xboxkrnl 131> (translated code's import call)", Time(&ImportFrequency, ctx, none), &floor);
  if (reference_type) Print("ReXGlue __imp__KeGetCurrentProcessType", Time(reference_type, ctx, none), &floor);
  g_reference_frequency = ReferenceExport("__imp__KeQueryPerformanceFrequency");
  if (g_reference_frequency) {
    Print("ReXGlue __imp__KeQueryPerformanceFrequency", Time(g_reference_frequency, ctx, none), &floor);
    Print("bl import, recompiled: lr, thunk, runtime's export", Time(&RecompiledImportCall, ctx, none), &floor);
    Print("bl import, Any360 translated: lr, CallImport", Time(&TranslatedImportCall, ctx, none), &floor);
    PPCContext a = ctx, b = ctx;
    RecompiledImportCall(a, g_base);
    TranslatedImportCall(b, g_base);
    if (a.r3.u64 != b.r3.u64 || a.lr != b.lr) {
      std::printf("host_abi_bench: the two import calls differ: r3 %llx / %llx\n", (unsigned long long)a.r3.u64,
                  (unsigned long long)b.r3.u64);
      g_status = 1;
    }
  } else {
    std::printf("host_abi_bench: the runtime has no __imp__KeQueryPerformanceFrequency\n");
  }
  const uint64_t tls_slot[8] = {5};
  if (any360::sys::published_tls_bytes.load() == any360::sys::kTlsBytesUnpublished) {
    std::printf("host_abi_bench: the TLS bound is not published\n");
    g_status = 1;
  }
  PPCContext exported = ctx, overridden = ctx;
  exported.r3.u64 = overridden.r3.u64 = tls_slot[0];
  any360_KeTlsGetValue(exported, g_base);
  __imp__KeTlsGetValue(overridden, g_base);
  if (exported.r3.u64 != overridden.r3.u64) {
    std::printf("host_abi_bench: the two KeTlsGetValue paths differ: r3 %llx / %llx\n",
                (unsigned long long)exported.r3.u64, (unsigned long long)overridden.r3.u64);
    g_status = 1;
  }
  Print("KeTlsGetValue, DirectCall then any360_ (export)", Time(&ExportedTlsGet, ctx, tls_slot), &floor);
  Print("__imp__KeTlsGetValue, override, inline read", Time(&__imp__KeTlsGetValue, ctx, tls_slot), &floor);
  if (const Function reference_tls = ReferenceExport("__imp__KeTlsGetValue")) {
    Print("ReXGlue __imp__KeTlsGetValue", Time(reference_tls, ctx, tls_slot), &floor);
  }
  if (reference_stub) Print("ReXGlue __imp__XamAvatarSetMocks (a stub)", Time(reference_stub, ctx, none), &floor);
  EnableSystemGroup(SysGroup::kThreads, false);
  Print("__imp__KeGetCurrentProcessType, override, group off", Time(&__imp__KeGetCurrentProcessType, ctx, none), &floor);
  EnableSystemGroup(SysGroup::kThreads, true);
  g_done = true;
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
  if (argc > 1 && std::strcmp(argv[1], "--check-pin") == 0) return CheckPin();
#endif
  if (argc > 1) g_repeats = uint32_t(std::max(1, std::atoi(argv[1])));
  if (argc > 2) g_calls = uint32_t(std::max(1000, std::atoi(argv[2])));
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360-host-abi-bench";
  std::filesystem::create_directories(root);
  rex::Runtime runtime(root);
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != 0) {
    std::printf("host_abi_bench: the reference runtime did not set up\n");
    return 2;
  }
  g_runtime = &runtime;
  auto* dispatcher = runtime.function_dispatcher();
  if (!dispatcher->InitializeFunctionTable(kEntry, 0x10000, kEntry, 0x20000, true) || !dispatcher->SetFunction(kEntry, &Entry)) {
    std::printf("host_abi_bench: cannot register the guest function\n");
    return 2;
  }
  auto thread = rex::system::make_object<rex::system::XThread>(runtime.kernel_state(), 256 * 1024, 0, kEntry, 0, 0, true, true);
  if (thread->Create() != 0) {
    std::printf("host_abi_bench: cannot create the guest thread\n");
    return 2;
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(10);
  while (!g_done && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  std::fflush(stdout);
  std::_Exit(g_done ? g_status.load() : 3);
}
