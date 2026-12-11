// The translation against ReXGlue's statements, bit for bit: each timed floating-point instruction alone
// (tools/scalar_bench.py, <name>_one: f1 = f1 op f2, op f1, f1 * f3 +- f2, f1 >= 0 ? f3 : f2, cr6 = f1 compared with
// f2), over every triple of the operand corpus (cpu_scalar_corpus.h), both built like the titles' recompiled code. The
// whole PPCContext after the instruction (every register, the condition fields, the FPSCR) and the MXCSR (exception
// flags and modes) are compared; the test fails on any difference, but for the instructions where the translation
// follows the ISA and ReXGlue does not (kDeviates: fctid, fctidz at 2^63), whose differences are counted. The
// conversions' results must be the ISA's (IsaConversion: a NaN gives the most negative integer, a value out of range
// saturates); ReXGlue's are counted against it.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <immintrin.h>

#include "any360/xdk/ppc_model.h"
#include "cpu_scalar_corpus.h"
#include "cpu_scalar_tables.h"

namespace {

using namespace any360::cpu::scalar_bench;

struct Outcome {
  PPCContext ctx;
  unsigned mxcsr;
};

PPCContext g_template;

// The block on f1 = a, f2 = c, f3 = b, the condition fields set to a pattern the compare must overwrite.
void Run(const ContextBlock& block, double a, double c, double b, Outcome& out) {
  static uint8_t scratch[64];
  namespace model = any360::xdk::ppc_model;
  std::memcpy(&out.ctx, &g_template, sizeof(PPCContext));
  const double f[4] = {0.0, a, c, b};
  for (int i = 1; i <= 3; ++i) std::memcpy(&model::FprOf(out.ctx, i), &f[i], 8);
  const unsigned saved = _mm_getcsr();
  _mm_setcsr(saved & ~0x3Fu);
  block.run(out.ctx, scratch);
  out.mxcsr = _mm_getcsr();
  _mm_setcsr(saved);
}

// The ISA's integer for fctiw, fctiwz (low word), fctid and fctidz: a NaN gives the most negative integer, a value
// out of range saturates, else the value rounded toward zero (z) or to nearest (the rounding mode the tests run in).
uint64_t IsaConversion(bool word, bool truncate, double x) {
  const double r = truncate ? std::trunc(x) : std::nearbyint(x);
  if (word) {
    if (std::isnan(x) || r < -0x1p31) return 0x80000000u;
    if (r >= 0x1p31) return 0x7FFFFFFFu;
    return uint32_t(int32_t(r));
  }
  if (std::isnan(x) || r < -0x1p63) return 0x8000000000000000ull;
  if (r >= 0x1p63) return 0x7FFFFFFFFFFFFFFFull;
  return uint64_t(int64_t(r));
}

bool Deviates(const std::string& op) {
  for (const char* d : kDeviates)
    if (op == d) return true;
  return false;
}

}  // namespace

int main() {
  const std::vector<double> values = Corpus();
  std::memset(&g_template, 0, sizeof(g_template));
  g_template.cr6.set_raw(0xA);
  int failures = 0;
  long cases = 0;
  Outcome ours, theirs;
  for (int i = 0; i < kBlocks; ++i) {
    const std::string name = kTranslated[i].name;
    if (name.size() < 4 || name.compare(name.size() - 4, 4, "_one") != 0) continue;
    const std::string op = name.substr(0, name.size() - 4);
    const bool conversion = op.rfind("fcti", 0) == 0, word = op[4] == 'w', truncate = op.back() == 'z';
    const bool deviates = Deviates(op);
    long differ = 0, isa = 0, theirs_isa = 0, n = 0;
    for (double a : values)
      for (double c : values)
        for (double b : values) {
          Run(kReference[i], a, c, b, theirs);
          Run(kTranslated[i], a, c, b, ours);
          ++n;
          if (std::memcmp(&ours.ctx, &theirs.ctx, sizeof(PPCContext)) != 0 || ours.mxcsr != theirs.mxcsr) {
            if (differ++ < 3)
              std::printf("cpu_scalar_exact_tests: %s differs for %a %a %a\n", op.c_str(), a, c, b);
          }
          if (conversion) {
            const uint64_t want = IsaConversion(word, truncate, a);
            const auto wrong = [&](uint64_t got) { return word ? uint32_t(got) != uint32_t(want) : got != want; };
            if (wrong(ours.ctx.f1.u64) && isa++ < 3)
              std::printf("cpu_scalar_exact_tests: %s of %a: %016llX, the ISA %016llX\n", op.c_str(), a,
                          (unsigned long long)ours.ctx.f1.u64, (unsigned long long)want);
            theirs_isa += wrong(theirs.ctx.f1.u64);
          }
        }
    cases += n;
    failures += (differ != 0 && !deviates) + (isa != 0);
    std::printf("cpu_scalar_exact_tests: %-8s %ld cases: %ld differ from ReXGlue's statements%s", op.c_str(), n,
                differ, deviates ? " (the ISA's, not ReXGlue's)" : "");
    if (conversion) std::printf("; differ from the ISA's integer: %ld, ReXGlue's %ld", isa, theirs_isa);
    std::printf("\n");
  }
  std::printf("cpu_scalar_exact_tests: %ld cases, %d instructions differ\n", cases, failures);
  return failures ? 1 : 0;
}
