// The runtime side of Any360's translated functions in a title built on the ReXGlue runtime: included by a title's
// bind file (tools/ppc_bind.py writes it; CMake's any360_cpu_bind adds it to the title), after the title's generated
// precompiled header, which defines the runtime's macros these expand to. The translated code runs on the title's own
// context (PPCContext) and memory, and every runtime hook goes where the recompiled code's goes:
// - an indirect call through the title's function table (REX_CALL_INDIRECT_FUNC, with its fallback lookup);
// - a call to a function outside the bind list to the title's own symbol, sub_<address>, so that a native or a
//   binding already in place for it still runs;
// - an import to any360::sys's export of that (library, ordinal) (any360/cpu/imports.h);
// - memory-mapped I/O, the global lock, the time base, traps and setjmp / longjmp to the runtime's (REX_MM_*,
//   REX_*_GLOBAL_LOCK, REX_QUERY_TIMEBASE, ppc_trap, ppc_setjmp, ppc_longjmp); the lock's state a reservation section
//   reads without taking the lock is the runtime's lock count (0x8000 when nobody holds the lock).
#pragma once

#include <cstdint>

#include "any360/cpu/imports.h"
#include "any360/xdk/crt.h"

#define ANY360_CPU_CONTEXT PPCContext
#define ANY360_CPU_VOLATILE_MEMORY 1

namespace any360::cpu {

// The guest memory of a title's base pointer, with the runtime's offset of the physical view at 0xE0000000.
inline any360::xdk::Memory TitleMemory(uint8_t* base) {
  return any360::xdk::Memory{base, uint32_t(REX_PHYS_HOST_OFFSET(0xE0000000u))};
}

}  // namespace any360::cpu

#define ANY360_CPU_CALL_INDIRECT(ctx, base, target)                                                                   \
  do {                                                                                                                \
    const uint32_t any360_target_ = uint32_t(target);                                                                 \
    [&](uint8_t* base) { REX_CALL_INDIRECT_FUNC(any360_target_); }((base).base);                                      \
  } while (0)
#define ANY360_CPU_CALL_EXTERNAL(ctx, base, address) ::sub_##address(ctx, (base).base)
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal)                                                           \
  ::any360::cpu::CallImport<::any360::cpu::ImportIndex(#library, ordinal)>(ctx, (base).base)
#define ANY360_CPU_MM_LOAD8(base, address) [&](uint8_t* base) { return REX_MM_LOAD_U8(address); }((base).base)
#define ANY360_CPU_MM_LOAD16(base, address) [&](uint8_t* base) { return REX_MM_LOAD_U16(address); }((base).base)
#define ANY360_CPU_MM_LOAD32(base, address) [&](uint8_t* base) { return REX_MM_LOAD_U32(address); }((base).base)
#define ANY360_CPU_MM_LOAD64(base, address) [&](uint8_t* base) { return REX_MM_LOAD_U64(address); }((base).base)
#define ANY360_CPU_MM_STORE8(base, address, value) [&](uint8_t* base) { REX_MM_STORE_U8(address, value); }((base).base)
#define ANY360_CPU_MM_STORE16(base, address, value) [&](uint8_t* base) { REX_MM_STORE_U16(address, value); }((base).base)
#define ANY360_CPU_MM_STORE32(base, address, value) [&](uint8_t* base) { REX_MM_STORE_U32(address, value); }((base).base)
#define ANY360_CPU_MM_STORE64(base, address, value) [&](uint8_t* base) { REX_MM_STORE_U64(address, value); }((base).base)
#define ANY360_CPU_CHECK_GLOBAL_LOCK() REX_CHECK_GLOBAL_LOCK()
#define ANY360_CPU_ENTER_GLOBAL_LOCK() REX_ENTER_GLOBAL_LOCK()
#define ANY360_CPU_LEAVE_GLOBAL_LOCK() REX_LEAVE_GLOBAL_LOCK()
#define ANY360_CPU_GLOBAL_LOCK_STATE() uint64_t(::ppc_global_lock_count_().load() ? 0 : 0x8000)
#define ANY360_CPU_SETJMP(buffer) ppc_setjmp(buffer)
#define ANY360_CPU_LONGJMP(ctx, base, buffer, value) ppc_longjmp(buffer, value)
#define ANY360_CPU_QUERY_TIMEBASE() REX_QUERY_TIMEBASE()
#define ANY360_CPU_TRAP(ctx, base, type) ppc_trap(ctx, (base).base, type)
