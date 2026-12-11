// The scalar instructions' benchmark: each floating-point instruction of tools/scalar_bench.py in blocks of N and of
// 2N instructions, as ReXGlue's recompiler writes it (original), as Any360 translates it (built like the titles'
// recompiled code, -msse4.1: the fused operations call the C runtime's fma), the same translation built for the
// host's FMA unit (target("fma"), -ffp-contract=off), and the host's floor (the block's operations on host registers,
// built like the titles' code; with the FMA unit for the fused operations). ns an instruction = (t(2N) - t(N)) / N,
// the call and its setup cancelling out: a dependency chain (latency) and eight independent chains (throughput). Each
// sample is about 10 ms of calls, N and 2N interleaved, the fastest of the runs kept. The thread runs on one logical
// processor (the lowest of the mask given, 0x100 by default), its SMT sibling left idle.
//
//   cpu_scalar_bench [runs] [processor mask]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

#include "any360/sys/alloc_meter.h"
#include "any360/xdk/ppc_model.h"
#include "cpu_scalar_tables.h"

namespace {

using namespace any360::cpu::scalar_bench;

unsigned g_runs = 7;
constexpr double kSampleNs = 10e6;
uint8_t g_scratch[64];

enum class Kind { kAdd, kMultiply, kFused };

Kind KindOf(const std::string& name) {
  if (name.find("madd") != std::string::npos || name.find("msub") != std::string::npos) return Kind::kFused;
  if (name.rfind("fmul", 0) == 0 || name.rfind("fdiv", 0) == 0) return Kind::kMultiply;
  return Kind::kAdd;
}

// Operands that keep every value normal over a sample: a sum creeping by 1e-6, a product (or a quotient) by 1.0000001,
// the fused
// operations converging (x * 0.5 +- 0.25). The blocks' other operands (tools/scalar_bench.py): f2 (chain) or f9
// (independent) for an add's frB or a multiply's frC; for a fused operation frC = f2 or f9 and frB = f3 or f10.
void Operands(Kind kind, double* f) {
  for (int i = 1; i <= 8; ++i) f[i] = 1.0 + i / 16.0;
  const double other = kind == Kind::kAdd ? 1e-6 : kind == Kind::kMultiply ? 1.0000001 : 0.5;
  f[2] = f[9] = other;
  f[3] = f[10] = kind == Kind::kFused ? 0.25 : 0.0;
}
bool Kept(const std::string& name) {
  for (const char* k : kKept)
    if (name == k) return true;
  return false;
}

// The rows not timed: fmr (a register move the compiler removes or renames: its limit is the asm, NOTES.md), a compare
// in a chain (it has none: no floating-point result), a conversion in a chain (its integer read back as a double runs
// into zero, a denormal on the way).
bool Timed(const std::string& name, bool independent) {
  if (name == "fmr") return false;
  if (!independent && (name == "fcmpu" || name == "fctiwz" || name == "fctidz")) return false;
  return true;
}

void Load(PPCContext& ctx, const double* f) {
  for (int i = 1; i <= 10; ++i) std::memcpy(&any360::xdk::ppc_model::FprOf(ctx, i), &f[i], 8);
}

struct Measure {
  double ns = 0, bytes = 0, allocs = 0;
};

// The fastest ns a call of each of the two runners (N and 2N), interleaved; reset() before each sample.
template <typename R, typename Reset>
Measure PerInstruction(R n, R twice, Reset reset) {
  reset();
  const auto start = std::chrono::steady_clock::now();
  long calls = 0;
  while (std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() < 1e6) {
    for (int i = 0; i < 100; ++i) twice();
    calls += 100;
  }
  const long per_sample = std::max(1000L, long(calls * kSampleNs / 1e6));
  const auto sample = [&](R& run) {
    reset();
    const auto t0 = std::chrono::steady_clock::now();
    for (long i = 0; i < per_sample; ++i) run();
    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / per_sample;
  };
  double best_n = 1e30, best_2n = 1e30;
  const auto before = any360::sys::ThreadAllocations();
  for (unsigned r = 0; r < g_runs; ++r) {
    best_n = std::min(best_n, sample(n));
    best_2n = std::min(best_2n, sample(twice));
  }
  const auto spent = any360::sys::ThreadAllocations() - before;
  const double instructions = double(g_runs) * per_sample * 3.0 * kCount;
  return {(best_2n - best_n) / kCount, double(spent.bytes) / instructions, double(spent.count) / instructions};
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) g_runs = std::max(1, std::atoi(argv[1]));
  const uint64_t mask = argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 0x100;
#ifdef _WIN32
  const uint64_t one = mask & (~mask + 1);
  SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(one));
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  std::printf("cpu_scalar_bench: thread on processor mask %#llx\n", static_cast<unsigned long long>(one));
#endif
  static PPCContext ctx;
  std::printf("cpu_scalar_bench: ns an instruction, (t(%d) - t(%d)) / %d, fastest of %u interleaved samples of ~10 ms; "
              "original = ReXGlue's statements, Any360 = the translation, both -msse4.1 on PPCContext; speed = "
              "original / Any360; FMA3 = the translation built target(\"fma\") -ffp-contract=off; ceiling = "
              "original / floor; kept = each result kept by an empty asm (no instruction; the block would fold), in "
              "all three builds\n",
              2 * kCount, kCount, kCount, g_runs);
  std::printf("  %-28s | %9s | %9s %7s %7s | %8s | %9s %8s | %9s %8s\n", "call", "original", "Any360", "B/call",
              "allocs", "speed", "FMA3", "speed", "floor", "ceiling");
  for (int i = 0; i < kBlocks; i += 5) {
    const std::string name = kReference[i].name;
    const std::string base = name.substr(0, name.size() - 4);
    const Kind kind = KindOf(base);
    for (int form = 0; form < 2; ++form) {
      if (!Timed(base, form == 1)) continue;
      const int n = i + 1 + 2 * form, twice = n + 1;
      double f[11];
      Operands(kind, f);
      const auto reset_ctx = [&] { Load(ctx, f); };
      const auto run = [](const ContextBlock* table, int k) {
        return [table, k] { table[k].run(ctx, g_scratch); };
      };
      const Measure original = PerInstruction(run(kReference, n), run(kReference, twice), reset_ctx);
      const Measure ours = PerInstruction(run(kTranslated, n), run(kTranslated, twice), reset_ctx);
      const Measure fma = PerInstruction(run(kTranslatedFma, n), run(kTranslatedFma, twice), reset_ctx);
      const FloorBlock* floor_table = kind == Kind::kFused ? kFloorFma : kFloor;
      static double g[11];
      static uint32_t cr[8];
      const auto reset_floor = [&] { Operands(kind, g); };
      const auto floor_run = [](const FloorBlock* table, int k) { return [table, k] { table[k].run(g, cr); }; };
      const Measure floor = PerInstruction(floor_run(floor_table, n), floor_run(floor_table, twice), reset_floor);
      char label[64];
      std::snprintf(label, sizeof(label), "%s (%s%s)", base.c_str(), form ? "independent" : "chain",
                    Kept(base) ? ", kept" : "");
      std::printf("  %-28s | %9.3f | %9.3f %7.1f %7.2f | %7.2fx | %9.3f %7.2fx | %9.3f %7.2fx\n", label, original.ns,
                  ours.ns, ours.bytes, ours.allocs, original.ns / ours.ns, fma.ns, original.ns / fma.ns, floor.ns,
                  original.ns / floor.ns);
    }
  }
  return 0;
}
