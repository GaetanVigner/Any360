// The operands of the scalar floating-point tests (cpu_scalar_fma_tests, cpu_scalar_exact_tests): zeros, ones
// and thirds, values one ulp from 1, denormals, the extremes of double and single, infinities, quiet and signaling
// NaNs with payloads (one negative), the integer conversions' boundaries (2^31 - 1, 2^31, -2^31 - 1, +-2^63, one
// ulp either side of +-2^63 and +-2^31, halves at the 32-bit edges) and doubles whose bits read as integers probe
// fcfid (2^53 + 1, the largest and smallest 64-bit integers).
#pragma once

#include <cfloat>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace any360::cpu::scalar_bench {

inline double Bits(uint64_t v) {
  double d;
  std::memcpy(&d, &v, 8);
  return d;
}

inline uint64_t Raw(double d) {
  uint64_t v;
  std::memcpy(&v, &d, 8);
  return v;
}

inline std::vector<double> Corpus() {
  return {0.0, -0.0, 1.0, -1.0, 0.5, 3.0, 1.0 / 3.0, -2.0 / 3.0, 1.0 + DBL_EPSILON, 1.0 - DBL_EPSILON / 2,
          Bits(1), Bits(0x800000000000000Bull), DBL_MIN, -DBL_MIN, DBL_MAX, -DBL_MAX, 0x1p-1000, 0x1p+1000,
          FLT_MAX, double(FLT_MIN), 0x1p-149, 0x1.000001p+0, std::numeric_limits<double>::infinity(),
          -std::numeric_limits<double>::infinity(), Bits(0x7FF8000000000001ull), Bits(0xFFF8000000000ABCull),
          Bits(0x7FF0000000000DEFull), Bits(0x7FF4000000000123ull), 2147483647.0, 2147483648.0, -2147483649.0,
          0x1p63, -0x1p63, Bits(0x0020000000000001ull), Bits(0x7FFFFFFFFFFFFFFFull), Bits(0x8000000000000000ull + 1),
          0x1.fffffffffffffp62, 0x1.0000000000001p63, -0x1.fffffffffffffp62, -0x1.0000000000001p63,
          0x1.fffffffffffffp30, 0x1.0000000000001p31, -0x1p31, -0x1.0000000000001p31, 2147483647.5, -2147483648.5};
}

}  // namespace any360::cpu::scalar_bench
