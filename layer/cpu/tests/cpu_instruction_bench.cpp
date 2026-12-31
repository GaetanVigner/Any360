// The time of one PowerPC instruction in three forms (tools/instruction_bench.py), all built for x86-64-v3 as the
// titles' translated code is: ReXGlue's statements, Any360's translation, the hand-written sequence. Each reads its
// registers from the PPCContext and writes them back. ns an instruction = (t(128) - t(64)) / 64, the call cancelling
// out; the three forms interleaved, the fastest of the runs and their median kept. The operands are ordinary numbers
// (no NaN made): the cases a form handles out of line are not timed.
//
//   cpu_instruction_bench [runs] [processor mask] [mnemonic ...]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define NOMINMAX
#include <windows.h>

#include <immintrin.h>

#include "any360/sys/alloc_meter.h"
#include "any360/xdk/ppc_model.h"
#include "any360/xdk/ppc_status.h"
#include "cpu_instruction_tables.h"

namespace {

using namespace any360::cpu::instructions;
namespace model = any360::xdk::ppc_model;

alignas(64) PPCContext g_ctx;
alignas(64) uint8_t g_memory[0x20000];

void Prepare(const Row& row) {
  static const unsigned csr = _mm_getcsr();  // a row of the FPSCR forms leaves another rounding mode
  _mm_setcsr(csr);
  std::memset(static_cast<void*>(&g_ctx), 0, sizeof g_ctx);
  for (int r = 0; r < 32; ++r) model::GprOf(g_ctx, r).u64 = 0x1000u + uint32_t(r) * 0x11111;
  for (int r = 0; r < 32; ++r) model::FprOf(g_ctx, r).f64 = 1.0 + r / 16.0;
  for (int r = 0; r < 128; ++r)
    for (float& lane : model::VrOf(g_ctx, r).f32) lane = 1.0f + float(r) / 16.0f;
  if ((row.word >> 26) == 31) model::GprOf(g_ctx, (row.word >> 11) & 31).u64 = 5;
  for (const auto& base : row.bases)
    if (base.value) model::GprOf(g_ctx, base.number).u64 = base.value;
  any360::xdk::ppc_status::t_xer_byte_count = 12;
  g_ctx.fpscr.csr = _mm_getcsr();
}

// The base registers are set again before each block: an update form moves its own.
double Sample(const Row& row, Run fn, long calls) {
  const auto t0 = std::chrono::steady_clock::now();
  for (long i = 0; i < calls; ++i) {
    for (const auto& base : row.bases)
      if (base.value) model::GprOf(g_ctx, base.number).u64 = base.value;
    fn(g_ctx, g_memory);
  }
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / double(calls);
}

// As Sample, with frA and frB zero on a pseudo-random half of the calls: a fused multiply-add then sums two zeros.
double SampleZeros(const Row& row, Run fn, long calls) {
  const uint32_t a = (row.word >> 16) & 31, b = (row.word >> 11) & 31;
  const uint64_t x = model::FprOf(g_ctx, a).u64, y = model::FprOf(g_ctx, b).u64;
  uint32_t state = 0x9E3779B9u;
  const auto t0 = std::chrono::steady_clock::now();
  for (long i = 0; i < calls; ++i) {
    state ^= state << 13, state ^= state >> 17, state ^= state << 5;
    const bool zero = state & 1;
    model::FprOf(g_ctx, a).u64 = zero ? 0 : x;
    model::FprOf(g_ctx, b).u64 = zero ? 0 : y;
    fn(g_ctx, g_memory);
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / double(calls);
  model::FprOf(g_ctx, a).u64 = x, model::FprOf(g_ctx, b).u64 = y;
  return ns;
}

double Median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

}  // namespace

int main(int argc, char** argv) {
  const int runs = argc > 1 ? std::max(1, std::atoi(argv[1])) : 15;
  const uint64_t mask = argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 0x100;
  SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(mask & (~mask + 1)));
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  std::printf("cpu_instruction_bench: ns an instruction, registers in the context, x86-64-v3, %d interleaved runs; "
              "median (lowest); speed = ReXGlue / Any360, medians\n", runs);
  std::printf("  %-22s | %16s | %16s | %16s | %7s | %s\n", "instruction", "ReXGlue", "Any360", "hand", "speed",
              "Any360 bytes / allocations a 128 000");
  for (int i = 0; i < kRows; ++i) {
    bool wanted = argc <= 3;
    for (int a = 3; a < argc; ++a) wanted |= std::string(argv[a]) == kTable[i].name;
    // A word no title has, for the test, beside one a title has: only the title's is timed.
    for (int k = 0; k < i; ++k) wanted &= std::strcmp(kTable[k].name, kTable[i].name) != 0;
    // A store conditional alone holds no reservation: cpu_reservation_bench times the pair.
    wanted &= std::string(kTable[i].name) != "stwcx." && std::string(kTable[i].name) != "stdcx.";
    if (!wanted) continue;
    const Form* forms[3] = {&kRexglue[i], &kAny360[i], &kHand[i]};
    double median[3] = {};
    std::vector<double> runs_of[3];  // each run's own difference between a block of 128 and one of 64
    for (int r = 0; r < runs; ++r) {
      for (int k = 0; k < 3; ++k) {
        if (!forms[k]->one) continue;
        Prepare(kTable[i]);
        Sample(kTable[i], forms[k]->blocks[1], 200);
        double block[2] = {1e30, 1e30};
        for (int again = 0; again < 5; ++again)
          for (int b = 0; b < 2; ++b) block[b] = std::min(block[b], Sample(kTable[i], forms[k]->blocks[b], 500));
        runs_of[k].push_back((block[1] - block[0]) / 64);
      }
    }
    char text[3][32];
    for (int k = 0; k < 3; ++k) {
      std::snprintf(text[k], sizeof text[k], "-");
      if (runs_of[k].empty()) continue;
      median[k] = Median(runs_of[k]);
      std::snprintf(text[k], sizeof text[k], "%.3f (%.3f)", median[k], *std::min_element(runs_of[k].begin(), runs_of[k].end()));
    }
    Prepare(kTable[i]);
    const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
    Sample(kTable[i], kAny360[i].blocks[1], 1000);
    const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
    std::printf("  %-22s | %16s | %16s | %16s | %6.2fx | %llu / %llu\n", (std::string(kTable[i].name) + " (one)").c_str(), text[0],
                text[1], text[2], median[1] > 0 ? median[0] / median[1] : 0.0,
                static_cast<unsigned long long>(spent.bytes), static_cast<unsigned long long>(spent.count));
    const std::string name = kTable[i].name;
    if (name == "fmadds" || name == "fmsubs" || name == "fnmadds" || name == "fnmsubs") {
      for (int k = 0; k < 3; ++k) {
        std::snprintf(text[k], sizeof text[k], "-");
        median[k] = 0;
        if (!forms[k]->one) continue;
        std::vector<double> mixed;
        for (int r = 0; r < runs; ++r) {
          Prepare(kTable[i]);
          const double low = SampleZeros(kTable[i], forms[k]->blocks[0], 2000);
          mixed.push_back((SampleZeros(kTable[i], forms[k]->blocks[1], 2000) - low) / 64);
        }
        median[k] = Median(mixed);
        std::snprintf(text[k], sizeof text[k], "%.3f (%.3f)", median[k], *std::min_element(mixed.begin(), mixed.end()));
      }
      std::printf("  %-22s | %16s | %16s | %16s | %6.2fx | - / -\n", (name + " (zeros)").c_str(), text[0], text[1],
                  text[2], median[1] > 0 ? median[0] / median[1] : 0.0);
    }
    std::fflush(stdout);
  }
  return 0;
}
