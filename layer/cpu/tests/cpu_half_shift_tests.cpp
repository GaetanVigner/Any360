// All 65536 halfwords and 16 effective counts in every lane, with and without upper count bits.
#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(ANY360_TEST_PPC_VECTOR_AVX2)
#include "any360/xdk/ppc_vector_integer.h"
#else
#include "any360/xdk/ppc_half_shift.h"
#endif

namespace {
#if defined(ANY360_TEST_PPC_VECTOR_AVX2)
using Vector = __m128i;
using namespace any360::xdk::ppc_vector;
#else
using namespace any360::xdk::half_shift;
#endif
using Lanes = uint16_t[8];
static_assert(sizeof(Vector) == sizeof(Lanes));

Vector Load(const Lanes& lanes) {
  Vector result;
  std::memcpy(&result, lanes, sizeof(result));
  return result;
}

bool Check(const char* name, Vector result, const Lanes& values, const Lanes& counts, const Lanes& expected) {
  Lanes actual;
  std::memcpy(actual, &result, sizeof(actual));
  for (unsigned i = 0; i < 8; ++i) {
    if (actual[i] != expected[i]) {
      std::fprintf(stderr, "%s lane %u: value=%04x count=%04x expected=%04x actual=%04x\n",
                   name, i, unsigned(values[i]), unsigned(counts[i]), unsigned(expected[i]), unsigned(actual[i]));
      return false;
    }
  }
  return true;
}

bool Run() {
  for (unsigned pass = 0; pass < 2; ++pass) {
    for (unsigned count = 0; count < 16; ++count) {
      for (uint32_t x = 0; x < 65536; ++x) {
        Lanes values, counts, left, right, arithmetic, rotate;
        for (unsigned i = 0; i < 8; ++i) {
          const uint32_t v = values[i] = uint16_t(x * (2 * i + 1) + i * 0x9E37u);
          const unsigned n = (count + 5 * i) % 16;
          counts[i] = uint16_t(n | (pass ? (0xFFF0u - ((x * 17 + i * 31) & 0xFFE0u)) : 0));
          const uint32_t scale = 1u << n;
          left[i] = uint16_t(v * scale);
          right[i] = uint16_t(v / scale);
          arithmetic[i] = uint16_t(v < 32768 ? v / scale : 65535 - (65535 - v) / scale);
          rotate[i] = uint16_t(v * scale + v / (65536u / scale));
        }
        const Vector a = Load(values), b = Load(counts);
        if (!Check("vslh", Vslh(a, b), values, counts, left) ||
            !Check("vsrh", Vsrh(a, b), values, counts, right) ||
            !Check("vsrah", Vsrah(a, b), values, counts, arithmetic) ||
            !Check("vrlh", Vrlh(a, b), values, counts, rotate)) return false;
      }
    }
  }
  return true;
}
}  // namespace

int main() {
  if (!Run()) return 1;
  std::puts("vslh vsrh vsrah vrlh: all halfwords x 16 counts x 8 lanes x 2 count patterns passed");
  return 0;
}
