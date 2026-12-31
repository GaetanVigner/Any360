// mtxer as translated for a title with no reader of XER's byte count: XER's three bits, and the count left alone.
#include <cstdint>
#include <cstdio>

#include "cpu_hooks.h"
#include "cpu_indirect.h"
#include "cpu_no_byte_count_cases.h"

namespace cases = any360::cpu::translated::no_byte_count;

int main() {
  uint8_t unused[16]{};
  const any360::xdk::Memory memory{unused};
  for (const uint32_t value : {0u, 0x20000000u, 0x40000000u, 0x80000000u, 0x7Fu, 0xFFFFFFFFu}) {
    any360::xdk::ppc_model::Ctx c{};
    any360::xdk::ppc_status::t_xer_byte_count = 99;
    c.r3.u64 = value;
    cases::mtxer_no_count(c, memory);
    if (c.xer.so != ((value >> 31) & 1) || c.xer.ov != ((value >> 30) & 1) || c.xer.ca != ((value >> 29) & 1) ||
        any360::xdk::ppc_status::t_xer_byte_count != 99) {
      std::fprintf(stderr, "cpu_no_byte_count_tests: mtxer of %08X: so %d ov %d ca %d, count %u\n", value, c.xer.so,
                   c.xer.ov, c.xer.ca, unsigned(any360::xdk::ppc_status::t_xer_byte_count));
      return 1;
    }
  }
  std::puts("cpu_no_byte_count_tests: mtxer sets XER's three bits and keeps no byte count");
  return 0;
}
