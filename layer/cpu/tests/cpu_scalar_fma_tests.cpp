// The fused operations' translation built for the host's FMA unit (target("fma"), -ffp-contract=off) against the same
// translation built like the titles' recompiled code (-msse4.1, the C runtime's fma, as ReXGlue's statements run):
// each fused instruction alone (fmadd, fmsub, fnmadd, fnmsub and their single forms; tools/scalar_bench.py,
// <name>_one: f1 = f1 * f2 +- f3), over every triple of a set of operands (zeros, denormals, the extremes, infinities,
// quiet and signaling NaNs with payloads, values whose product cancels the addend exactly), the result's bits and the
// MXCSR exception flags compared (the test fails on any difference); the NaN results, where the two builds may
// differ in sign and payload, counted against the ISA's NaN (IsaNan). Skipped (exit 0, a note) on a host without FMA.
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include <immintrin.h>
#ifdef _WIN32
#include <intrin.h>
#else
#include <cpuid.h>
#endif

#include "any360/xdk/ppc_model.h"
#include "cpu_scalar_tables.h"

namespace {

using namespace any360::cpu::scalar_bench;

bool HostHasFma() {
  int r[4] = {};
#ifdef _WIN32
  __cpuid(r, 1);
#else
  __cpuid(1, r[0], r[1], r[2], r[3]);
#endif
  const bool fma = r[2] & (1 << 12), osxsave = r[2] & (1 << 27), avx = r[2] & (1 << 28);
  return fma && osxsave && avx && (_xgetbv(0) & 6) == 6;
}

double Bits(uint64_t v) {
  double d;
  std::memcpy(&d, &v, 8);
  return d;
}
uint64_t Raw(double d) {
  uint64_t v;
  std::memcpy(&v, &d, 8);
  return v;
}

std::vector<double> Operands() {
  return {0.0, -0.0, 1.0, -1.0, 0.5, 3.0, 1.0 / 3.0, -2.0 / 3.0, 1.0 + DBL_EPSILON, 1.0 - DBL_EPSILON / 2,
          Bits(1), Bits(0x800000000000000Bull), DBL_MIN, -DBL_MIN, DBL_MAX, -DBL_MAX, 0x1p-1000, 0x1p+1000,
          FLT_MAX, double(FLT_MIN), 0x1p-149, 0x1.000001p+0, std::numeric_limits<double>::infinity(),
          -std::numeric_limits<double>::infinity(), Bits(0x7FF8000000000001ull), Bits(0xFFF8000000000ABCull),
          Bits(0x7FF0000000000DEFull), Bits(0x7FF4000000000123ull)};
}

struct Outcome {
  uint64_t bits[11];
  unsigned flags;
  bool operator==(const Outcome& o) const { return std::memcmp(bits, o.bits, sizeof(bits)) == 0 && flags == o.flags; }
};

// A block on a = frA (f1, or f1-f8 for the independent blocks), c = frC (f2 or f9), b = frB (f3 or f10): every
// register f1-f10 after it, and the MXCSR flags it raised.
Outcome Run(const ContextBlock& block, bool independent, double a, double c, double b) {
  static PPCContext ctx;
  static uint8_t scratch[64];
  namespace model = any360::xdk::ppc_model;
  double f[11] = {};
  for (int i = 1; i <= 8; ++i) f[i] = independent ? a : 0.0;
  f[1] = a;
  f[independent ? 9 : 2] = c;
  f[independent ? 10 : 3] = b;
  for (int i = 1; i <= 10; ++i) std::memcpy(&model::FprOf(ctx, i), &f[i], 8);
  _mm_setcsr(_mm_getcsr() & ~0x3Fu);
  block.run(ctx, scratch);
  Outcome out{};
  out.flags = _mm_getcsr() & 0x3F;
  for (int i = 1; i <= 10; ++i) std::memcpy(&out.bits[i], &model::FprOf(ctx, i), 8);
  return out;
}

// The ISA's result when one is a NaN (PowerPC, the fused multiply-add instructions): frA if a NaN, else frB, else frC,
// a signaling NaN made quiet; an invalid operation (infinity times zero, infinities of opposite signs added) gives the
// default quiet NaN 7FF8000000000000; the negated forms do not change a NaN's sign. The single forms round that to
// single precision. Returns false when the result is a number.
bool IsaNan(const std::string& name, double a, double c, double b, uint64_t& out) {
  const auto quiet = [](double v) { return Raw(v) | 0x0008000000000000ull; };
  const bool subtract = name.find("msub") != std::string::npos;
  if (std::isnan(a)) out = quiet(a);
  else if (std::isnan(b)) out = quiet(b);
  else if (std::isnan(c)) out = quiet(c);
  else if ((std::isinf(a) && c == 0) || (std::isinf(c) && a == 0) ||
           ((std::isinf(a) || std::isinf(c)) && std::isinf(b) &&
            (std::signbit(a) != std::signbit(c)) != (std::signbit(b) != subtract)))
    out = 0x7FF8000000000000ull;
  else
    return false;
  if (name.size() > 5 && name[name.size() - 5] == 's') out = Raw(double(float(Bits(out))));
  return true;
}

}  // namespace

int main() {
  if (!HostHasFma()) {
    std::printf("cpu_scalar_fma_tests: this host has no FMA unit (or the OS does not save AVX state): skipped\n");
    return 0;
  }
  const std::vector<double> values = Operands();
  int failures = 0, cases = 0;
  for (int i = 0; i < kBlocks; ++i) {
    const std::string name = kTranslated[i].name;
    if (name.size() < 4 || name.compare(name.size() - 4, 4, "_one") != 0) continue;
    if (name.find("madd") == std::string::npos && name.find("msub") == std::string::npos) continue;
    const std::string op = name.substr(0, name.size() - 4);
    int numbers = 0, blocks = 0, flags = 0, nans = 0, nan_differ = 0, crt_isa = 0, fma_isa = 0;
    for (double a : values)
      for (double c : values)
        for (double b : values) {
          const Outcome base = Run(kTranslated[i], false, a, c, b), fma = Run(kTranslatedFma[i], false, a, c, b);
          ++cases;
          uint64_t isa = 0;
          if (base.flags != fma.flags) ++flags;
          if (IsaNan(name, a, c, b, isa)) {
            ++nans;
            nan_differ += base.bits[1] != fma.bits[1], crt_isa += base.bits[1] == isa, fma_isa += fma.bits[1] == isa;
          } else if (base.bits[1] != fma.bits[1] && ++numbers <= 4) {
            std::printf("cpu_scalar_fma_tests: %s a=%016llX c=%016llX b=%016llX: C runtime %016llX, FMA unit %016llX\n",
                        op.c_str(), (unsigned long long)Raw(a), (unsigned long long)Raw(c), (unsigned long long)Raw(b),
                        (unsigned long long)base.bits[1], (unsigned long long)fma.bits[1]);
          }
          // The blocks of 64: the compiler folds the negations along a chain (vfnmadd / vfnmsub); every register
          // after the block, when no NaN is in play.
          if (std::isnan(a) || std::isnan(b) || std::isnan(c)) continue;
          for (int k = 1; k <= 3; k += 2) {
            const bool independent = k == 3;
            const Outcome whole = Run(kTranslated[i + k], independent, a, c, b);
            const Outcome whole_fma = Run(kTranslatedFma[i + k], independent, a, c, b);
            bool nan_out = false;
            for (int r = 1; r <= 10; ++r) nan_out |= std::isnan(Bits(whole.bits[r]));
            ++cases;
            if (nan_out || whole == whole_fma) continue;
            if (++blocks <= 4)
              std::printf("cpu_scalar_fma_tests: %s a=%016llX c=%016llX b=%016llX: f1 after the block of 64: C "
                          "runtime %016llX, FMA unit %016llX\n",
                          kTranslated[i + k].name, (unsigned long long)Raw(a), (unsigned long long)Raw(c),
                          (unsigned long long)Raw(b), (unsigned long long)whole.bits[1],
                          (unsigned long long)whole_fma.bits[1]);
          }
        }
    std::printf("cpu_scalar_fma_tests: %-8s %zu cases: %d numbers differ, %d blocks of 64 differ, %d flags differ; "
                "%d NaN results, %d differ, the ISA's NaN: C runtime %d, FMA unit %d\n",
                op.c_str(), values.size() * values.size() * values.size(), numbers, blocks, flags, nans, nan_differ,
                crt_isa, fma_isa);
    failures += numbers + blocks + flags;
  }
  std::printf("cpu_scalar_fma_tests: %d cases, %d differ in a number or the flags\n", cases, failures);
  return failures ? 1 : 0;
}
