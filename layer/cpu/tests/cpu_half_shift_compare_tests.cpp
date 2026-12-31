// ppc_half_shift.h's x86 forms against ppc_vector_integer.h's AVX2 forms: every count in every lane with the upper
// count bits clear and set, then registers and counts drawn from a fixed seed.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>

#include "any360/xdk/ppc_half_shift.h"
#include "any360/xdk/ppc_vector_integer.h"

namespace {
namespace header = any360::xdk::half_shift;
namespace vector = any360::xdk::ppc_vector;

struct Form {
  const char* name;
  __m128i (*header)(__m128i, __m128i);
  __m128i (*vector)(__m128i, __m128i);
};
const Form kForms[] = {
    {"vslh", [](__m128i a, __m128i b) { return header::Vslh(a, b); }, [](__m128i a, __m128i b) { return vector::Vslh(a, b); }},
    {"vsrh", [](__m128i a, __m128i b) { return header::Vsrh(a, b); }, [](__m128i a, __m128i b) { return vector::Vsrh(a, b); }},
    {"vsrah", [](__m128i a, __m128i b) { return header::Vsrah(a, b); }, [](__m128i a, __m128i b) { return vector::Vsrah(a, b); }},
    {"vrlh", [](__m128i a, __m128i b) { return header::Vrlh(a, b); }, [](__m128i a, __m128i b) { return vector::Vrlh(a, b); }},
};

bool Same(__m128i a, __m128i b) {
  for (const Form& form : kForms) {
    const __m128i x = form.header(a, b), y = form.vector(a, b);
    if (std::memcmp(&x, &y, sizeof(x)) == 0) continue;
    alignas(16) uint16_t in[8], by[8], got[8], want[8];
    std::memcpy(in, &a, 16), std::memcpy(by, &b, 16), std::memcpy(got, &y, 16), std::memcpy(want, &x, 16);
    for (int i = 0; i < 8; ++i) {
      if (got[i] != want[i])
        std::fprintf(stderr, "%s lane %d: value=%04x count=%04x header=%04x vector=%04x\n", form.name, i, in[i], by[i],
                     want[i], got[i]);
    }
    return false;
  }
  return true;
}
}  // namespace

int main() {
  std::mt19937_64 random(0x360);
  const auto draw = [&] { return _mm_set_epi64x(int64_t(random()), int64_t(random())); };
  for (int upper = 0; upper < 2; ++upper) {
    for (int count = 0; count < 16; ++count) {
      for (int k = 0; k < 4096; ++k) {
        alignas(16) uint16_t by[8];
        for (int i = 0; i < 8; ++i) by[i] = uint16_t(((count + i) & 15) | (upper ? random() & 0xFFF0 : 0));
        if (!Same(draw(), _mm_load_si128(reinterpret_cast<const __m128i*>(by)))) return 1;
      }
    }
  }
  for (int k = 0; k < 1 << 20; ++k) {
    const __m128i a = draw();
    if (!Same(a, draw())) return 1;
  }
  std::puts("vslh vsrh vsrah vrlh: the header's x86 forms and the AVX2 forms give the same results");
  return 0;
}
