// What the three forms of tools/instruction_bench.py's instructions are written with: ReXGlue's guest memory accesses
// (the macros of a title's generated header: volatile, and the Windows offset of the physical addresses at 0xE0000000
// and up), the names Any360's translation uses, and the blocks.
#pragma once

#define ANY360_BARRIER __asm__ volatile("" : : : "memory")
#define ANY360_REPEAT_8(x) x x x x x x x x
#define ANY360_REPEAT_64(x)                                                                                    \
  ANY360_REPEAT_8(x) ANY360_REPEAT_8(x) ANY360_REPEAT_8(x) ANY360_REPEAT_8(x) ANY360_REPEAT_8(x) ANY360_REPEAT_8(x) \
      ANY360_REPEAT_8(x) ANY360_REPEAT_8(x)
#define ANY360_REPEAT_128(x) ANY360_REPEAT_64(x) ANY360_REPEAT_64(x)

#define REX_PHYS_HOST_OFFSET(addr) ((uint32_t(addr) >= 0xE0000000u) ? 0x1000u : 0u)
#define REX_RAW_ADDR(x) (static_cast<uint8_t*>(base) + uint32_t(x) + REX_PHYS_HOST_OFFSET(x))
// `base` is both forms' name for the guest memory: a pointer in ReXGlue's statements, a Memory in the translation's.
struct GuestBase {
  uint8_t* pointer;
  operator uint8_t*() const { return pointer; }
  operator any360::xdk::Memory() const { return any360::xdk::Memory{pointer, REX_PHYS_HOST_OFFSET(0xE0000000u)}; }
};
#define ANY360_BASE GuestBase
#define ANY360_MEMORY(memory) GuestBase{memory}

#define REX_LOAD_U8(x) (*(volatile uint8_t*)REX_RAW_ADDR(x))
#define REX_LOAD_U16(x) __builtin_bswap16(*(volatile uint16_t*)REX_RAW_ADDR(x))
#define REX_LOAD_U32(x) __builtin_bswap32(*(volatile uint32_t*)REX_RAW_ADDR(x))
#define REX_LOAD_U64(x) __builtin_bswap64(*(volatile uint64_t*)REX_RAW_ADDR(x))
#define REX_STORE_U8(x, y) (*(volatile uint8_t*)REX_RAW_ADDR(x) = (y))
#define REX_STORE_U16(x, y) (*(volatile uint16_t*)REX_RAW_ADDR(x) = __builtin_bswap16(y))
#define REX_STORE_U32(x, y) (*(volatile uint32_t*)REX_RAW_ADDR(x) = __builtin_bswap32(y))
#define REX_STORE_U64(x, y) (*(volatile uint64_t*)REX_RAW_ADDR(x) = __builtin_bswap64(y))

namespace any360::cpu::instructions {
namespace {
namespace console = any360::xdk::ppc_console;
namespace integer = any360::xdk::ppc_vector;
namespace guest_reservation = any360::xdk::ppc_reservation;
using namespace any360::xdk::ppc_model;
}  // namespace
}  // namespace any360::cpu::instructions

// The helpers a title's generated header defines for its own statements, as any360/xdk/ppc_model.h has them (the
// same code: docs/SDK.md, the series).
namespace rex::ppc {
inline __m128 simde_mm_vmaddfp(__m128 a, __m128 b, __m128 c) { return any360::xdk::ppc_model::Vmaddfp(a, b, c); }
inline __m128 simde_mm_vnmsubfp(__m128 a, __m128 b, __m128 c) { return any360::xdk::ppc_model::Vnmsubfp(a, b, c); }
inline __m128 simde_mm_vmsum3fp(__m128 a, __m128 b) { return any360::xdk::ppc_model::Vmsum3fp(a, b); }
inline __m128 simde_mm_vmsum4fp(__m128 a, __m128 b) { return any360::xdk::ppc_model::Vmsum4fp(a, b); }
inline __m128 simde_mm_vrsqrtefp(__m128 a) { return any360::xdk::ppc_model::Vrsqrtefp(a); }
}  // namespace rex::ppc
