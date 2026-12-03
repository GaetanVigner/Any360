// The tests' runtime behind the instructions the translator leaves to the including code: the global lock of
// mfmsr / mtmsrd (ANY360_CPU_CHECK_GLOBAL_LOCK, ANY360_CPU_ENTER_GLOBAL_LOCK, ANY360_CPU_LEAVE_GLOBAL_LOCK, and
// ANY360_CPU_GLOBAL_LOCK_STATE for the sections that hold only a reservation), the time base of mftb
// (ANY360_CPU_QUERY_TIMEBASE), traps (ANY360_CPU_TRAP), calls to imports (ANY360_CPU_CALL_IMPORT), memory-mapped
// I/O (ANY360_CPU_MM_LOADn / ANY360_CPU_MM_STOREn) and the C runtime's setjmp / longjmp (ANY360_CPU_SETJMP,
// ANY360_CPU_LONGJMP: the host's, keyed by the guest buffer's address; a longjmp to a buffer no live setjmp filled
// ends the run with NoJumpTarget, as running out of steps does). Stand-ins that keep
// their state per run (ResetHooks() before each version's run) and fold every call and its arguments into a trace, so
// two versions of a function compare by the hooks they called, in order: the global lock's calls into g_lock_trace,
// the others into g_hook_trace. An import
// call leaves a mark like an indirect call's: r3 from the library, the ordinal and lr, a word stored in the data
// window.
#pragma once

#include <algorithm>
#include <csetjmp>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "any360/xdk/ppc_model.h"
#include "cpu_space.h"

namespace any360::cpu::test {

struct HookCounts {
  uint64_t lock_checks = 0, lock_enters = 0, lock_leaves = 0, lock_states = 0, timebase_reads = 0, traps = 0,
           imports = 0, setjmps = 0, longjmps = 0;
  uint64_t mmio_loads = 0, mmio_stores = 0;
};

inline uint64_t g_hook_trace = 0;
inline uint64_t g_lock_trace = 0;
inline int64_t g_lock_depth = 0;
inline uint64_t g_timebase = 0;
inline HookCounts g_hook_counts;

inline void FoldHook(uint32_t kind, uint64_t a, uint64_t b) {
  g_hook_trace = (g_hook_trace ^ (uint64_t(kind) << 56) ^ a) * 0x100000001B3ull;
  g_hook_trace = (g_hook_trace ^ b) * 0x100000001B3ull + kind;
}

inline void FoldLock(uint32_t kind, uint64_t depth) {
  g_lock_trace = (g_lock_trace ^ (uint64_t(kind) << 56) ^ depth) * 0x100000001B3ull + kind;
}

struct NoJumpTarget {};
struct JumpFrame {
  jmp_buf host;
  size_t live;
  uint64_t serial;
};
inline std::unordered_map<uint32_t, JumpFrame> g_jumps;
inline std::vector<uint64_t> g_frames;
inline uint64_t g_frame_serial = 0;

inline void RecordSetJmp(uint32_t buffer) {
  ++g_hook_counts.setjmps;
  FoldHook(8, buffer, 0);
}
inline void RecordLongJmp(uint32_t buffer, int32_t value) {
  ++g_hook_counts.longjmps;
  FoldHook(9, buffer, uint32_t(value));
}
inline void RecordSetJmpReturn(uint32_t buffer, int value) { FoldHook(10, buffer, uint32_t(value)); }

inline jmp_buf& PrepareSetJmp(uint32_t buffer) {
  RecordSetJmp(buffer);
  JumpFrame& frame = g_jumps[buffer];
  frame.live = g_frames.size();
  frame.serial = g_frames.empty() ? 0 : g_frames.back();
  return frame.host;
}
inline int SetJmpReturned(uint32_t buffer, int value) {
  if (value) {
    RecordSetJmpReturn(buffer, value);
    g_frames.resize(std::min(g_frames.size(), g_jumps[buffer].live));
  }
  return value;
}
template <typename C>
[[noreturn]] void LongJmp(C&, const any360::xdk::Memory&, uint32_t buffer, int32_t value) {
  RecordLongJmp(buffer, value);
  const auto it = g_jumps.find(buffer);
  if (it == g_jumps.end() || it->second.live > g_frames.size() ||
      (it->second.live && g_frames[it->second.live - 1] != it->second.serial)) {
    throw NoJumpTarget{};
  }
  longjmp(it->second.host, value);
}

inline void ResetHooks(uint32_t seed) {
  g_jumps.clear();
  g_hook_trace = 0;
  g_lock_trace = 0;
  g_lock_depth = 0;
  g_timebase = (uint64_t(Hash(seed, 0x7B)) << 24) | 0x123456;
}

inline uint64_t CheckGlobalLock() {
  ++g_hook_counts.lock_checks;
  FoldLock(1, uint64_t(g_lock_depth));
  return g_lock_depth ? 0 : 0x8000;
}

inline uint64_t GlobalLockState() {
  ++g_hook_counts.lock_states;
  FoldLock(7, uint64_t(g_lock_depth));
  return g_lock_depth ? 0 : 0x8000;
}

inline void EnterGlobalLock() {
  ++g_hook_counts.lock_enters;
  FoldLock(2, uint64_t(++g_lock_depth));
}

inline void LeaveGlobalLock() {
  ++g_hook_counts.lock_leaves;
  FoldLock(3, uint64_t(--g_lock_depth));
}

inline uint64_t QueryTimebase() {
  ++g_hook_counts.timebase_reads;
  g_timebase += 0x9E3779B97Full;
  FoldHook(4, g_timebase, 0);
  return g_timebase;
}

template <typename C>
void Trap(C& ctx, const any360::xdk::Memory&, uint32_t type) {
  ++g_hook_counts.traps;
  FoldHook(5, type, ctx.r3.u64);
}

inline uint32_t LibraryId(const char* library) {
  uint32_t h = 2166136261u;
  for (const char* c = library; *c; ++c) h = (h ^ uint8_t(*c)) * 16777619u;
  return h;
}

template <typename C>
void ImportCall(C& ctx, const any360::xdk::Memory& base, const char* library, uint32_t ordinal) {
  ++g_hook_counts.imports;
  const uint32_t id = LibraryId(library) ^ (ordinal * 0x9E3779B9u);
  FoldHook(6, id, ctx.lr);
  ctx.r3.u64 = DataWord(Hash(id, uint32_t(ctx.lr)));
  any360::xdk::ppc_model::Store32(base, kWindow + 0x200 + (id & 0xFC), uint32_t(ctx.lr) ^ ordinal);
}

// A stand-in for the GPU's register window (0x7F000000-0x7FFFFFFF) behind ANY360_CPU_MM_LOADn / ANY360_CPU_MM_STOREn,
// with the runtime's shape: the address tested at run time, the value as a register holds it (not byte-swapped), a
// 64-bit access as two 32-bit ones (the high word first), any other address plain memory.
inline bool IsMmio(uint32_t address) { return address >= 0x7F000000u && address < 0x80000000u; }
inline uint32_t MmRead(uint32_t address) {
  ++g_hook_counts.mmio_loads;
  const uint32_t value = Hash(address, 0x4D4D494Fu);
  FoldHook(7, address, value);
  return value;
}
inline void MmWrite(uint32_t address, uint32_t value) {
  ++g_hook_counts.mmio_stores;
  FoldHook(8, address, value);
}
template <typename T>
T MmLoad(const any360::xdk::Memory& m, uint32_t address) {
  namespace model = any360::xdk::ppc_model;
  if (!IsMmio(address)) {
    if constexpr (sizeof(T) == 1) return model::Load8(m, address);
    if constexpr (sizeof(T) == 2) return model::Load16(m, address);
    if constexpr (sizeof(T) == 4) return model::Load32(m, address);
    if constexpr (sizeof(T) == 8) return model::Load64(m, address);
  }
  if constexpr (sizeof(T) == 8) {
    const uint64_t high = MmRead(address);
    return (high << 32) | MmRead(address + 4);
  } else {
    return T(MmRead(address));
  }
}
template <typename T>
void MmStore(const any360::xdk::Memory& m, uint32_t address, T value) {
  namespace model = any360::xdk::ppc_model;
  if (!IsMmio(address)) {
    if constexpr (sizeof(T) == 1) model::Store8(m, address, value);
    if constexpr (sizeof(T) == 2) model::Store16(m, address, value);
    if constexpr (sizeof(T) == 4) model::Store32(m, address, value);
    if constexpr (sizeof(T) == 8) model::Store64(m, address, value);
    return;
  }
  if constexpr (sizeof(T) == 8) {
    MmWrite(address, uint32_t(uint64_t(value) >> 32));
    MmWrite(address + 4, uint32_t(value));
  } else {
    MmWrite(address, uint32_t(value));
  }
}

}  // namespace any360::cpu::test

#define ANY360_CPU_CHECK_GLOBAL_LOCK() ::any360::cpu::test::CheckGlobalLock()
#define ANY360_CPU_ENTER_GLOBAL_LOCK() ::any360::cpu::test::EnterGlobalLock()
#define ANY360_CPU_LEAVE_GLOBAL_LOCK() ::any360::cpu::test::LeaveGlobalLock()
#define ANY360_CPU_GLOBAL_LOCK_STATE() ::any360::cpu::test::GlobalLockState()
#define ANY360_CPU_SETJMP(buffer)   ::any360::cpu::test::SetJmpReturned(buffer, setjmp(::any360::cpu::test::PrepareSetJmp(buffer)))
#define ANY360_CPU_LONGJMP(ctx, base, buffer, value) ::any360::cpu::test::LongJmp(ctx, base, buffer, value)
#define ANY360_CPU_QUERY_TIMEBASE() ::any360::cpu::test::QueryTimebase()
#define ANY360_CPU_TRAP(ctx, base, type) ::any360::cpu::test::Trap(ctx, base, type)
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) \
  ::any360::cpu::test::ImportCall(ctx, base, #library, ordinal)
#define ANY360_CPU_MM_LOAD8(base, address) ::any360::cpu::test::MmLoad<uint8_t>(base, address)
#define ANY360_CPU_MM_LOAD16(base, address) ::any360::cpu::test::MmLoad<uint16_t>(base, address)
#define ANY360_CPU_MM_LOAD32(base, address) ::any360::cpu::test::MmLoad<uint32_t>(base, address)
#define ANY360_CPU_MM_LOAD64(base, address) ::any360::cpu::test::MmLoad<uint64_t>(base, address)
#define ANY360_CPU_MM_STORE8(base, address, value) ::any360::cpu::test::MmStore<uint8_t>(base, address, value)
#define ANY360_CPU_MM_STORE16(base, address, value) ::any360::cpu::test::MmStore<uint16_t>(base, address, value)
#define ANY360_CPU_MM_STORE32(base, address, value) ::any360::cpu::test::MmStore<uint32_t>(base, address, value)
#define ANY360_CPU_MM_STORE64(base, address, value) ::any360::cpu::test::MmStore<uint64_t>(base, address, value)
