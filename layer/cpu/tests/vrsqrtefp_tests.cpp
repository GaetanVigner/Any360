// vrsqrtefp_tests: any360/xdk/ppc_console_vmx.h's four elements at once against the estimate one element at a time
// (any360/xdk/ppc_model.h), on every one of the 2^32 inputs, neighbouring elements different.
//   vrsqrtefp_tests [stride]   (default 1: every input; ctest uses 1)
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "any360/xdk/ppc_console_vmx.h"
#include "any360/xdk/ppc_model.h"

__attribute__((target("avx2"))) int main(int argc, char** argv) {
  namespace model = any360::xdk::ppc_model;
  const uint64_t stride = argc > 1 ? std::strtoull(argv[1], nullptr, 0) : 1;
  const uint32_t* table = model::detail::VrsqrteTable();
  uint64_t inputs = 0, different = 0;
  for (uint64_t i = 0; i < (1ull << 30); i += stride) {
    // The four quarters of the inputs side by side: numbers, infinities and negative ones in one vector.
    alignas(16) const uint32_t in[4] = {uint32_t(i), uint32_t(i) | 1u << 30, uint32_t(i) | 2u << 30, uint32_t(i) | 3u << 30};
    alignas(16) uint32_t out[4];
    _mm_store_ps(reinterpret_cast<float*>(out),
                 any360::xdk::ppc_console::Vrsqrtefp(_mm_load_ps(reinterpret_cast<const float*>(in))));
    for (int k = 0; k < 4; ++k) {
      const uint32_t expected = model::detail::VrsqrtefpBits(in[k], table);
      if (out[k] != expected && ++different <= 10)
        std::printf("vrsqrtefp %08X: %08X, one element at a time %08X\n", in[k], out[k], expected);
    }
    inputs += 4;
  }
  std::printf("vrsqrtefp_tests: %llu inputs, %llu different\n", (unsigned long long)inputs, (unsigned long long)different);
  return different != 0;
}
