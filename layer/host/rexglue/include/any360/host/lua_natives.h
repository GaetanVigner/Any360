#pragma once

#include <array>
#include <cstdint>
#include <cstring>

#include "any360/xdk/lua_gc.h"
#include "any360/xdk/lua_leaf.h"

namespace any360::host::rexglue::xdk {

// The functions of the title luaC_step calls, in the order of the bind line: markroot, atomic, GCTM, luaS_resize,
// luaM_toobig, luaM_realloc_, luaD_reallocCI, luaD_reallocstack, luaF_freeupval, luaF_freeproto, luaE_freethread,
// luaF_freeclosure, luaH_free.
struct LuaCallees {
  uint32_t mark_root, atomic, finalise, resize_strings, too_big, realloc, resize_calls, resize_stack, free_upvalue,
      free_prototype, free_thread, free_closure, free_table;
};

// The thirteen by their place in LuaCallees, and the arguments each takes from r3 on.
enum LuaCallee : uint32_t {
  kLuaMarkRoot, kLuaAtomic, kLuaFinalise, kLuaResizeStrings, kLuaTooBig, kLuaRealloc, kLuaResizeCalls, kLuaResizeStack,
  kLuaFreeUpvalue, kLuaFreePrototype, kLuaFreeThread, kLuaFreeClosure, kLuaFreeTable, kLuaCalleeCount
};
constexpr uint32_t kLuaCalleeArguments[kLuaCalleeCount] = {1, 1, 1, 2, 1, 4, 2, 2, 2, 2, 2, 2, 2};

// The verify of luaC_step (any360_xdk_verify, lua_verify.cpp): the native runs on a copy of the memory it reaches, the
// title's code on the real heap. Both stop at each call of the thirteen: the arguments and every byte of the pages the
// native reached are compared, the title's function runs, the copy is taken again and both go on. One step in
// any360_lua_gc_verify_step is verified, the others run the title's code; the native never writes the real memory.
// `hooked`: the thirteen are bound too (ANY360_XDK_BIND_LUA_STEP_511_VERIFIABLE); without it nothing is compared.
void RunLuaVerifySlow(PPCContext& ctx, uint8_t* base, GuestFunction original, bool hooked);
// A bound one of the thirteen (`what`: a LuaCallee) was called.
void RunLuaCalleeSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t what);
struct LuaVerifyCounts {
  uint64_t steps = 0, compared = 0, different = 0, calls = 0, unverified = 0;
};
LuaVerifyCounts LuaVerifyTotals();

struct LuaRuntimeLookup {
  static GuestFunction Function(uint32_t address) { return rex::runtime::ResolveIndirectFunction(address); }
};

// What the step leaves to the title, called as the title's code calls it: the arguments in r3..r6, ctr the target.
template <class Lookup>
struct LuaTitleCalls {
  PPCContext& ctx;
  uint8_t* base;
  const LuaCallees& callees;

  uint32_t Call(uint32_t target, uint32_t a, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0) {
    ctx.r3.u64 = a, ctx.r4.u64 = b, ctx.r5.u64 = c, ctx.r6.u64 = d, ctx.ctr.u64 = target;
    ctx.last_indirect_target = target;
    Lookup::Function(target)(ctx, base);
    return ctx.r3.u32;
  }
  void MarkRoot(uint32_t l) { Call(callees.mark_root, l); }
  void Atomic(uint32_t l) { Call(callees.atomic, l); }
  void Finalise(uint32_t l) { Call(callees.finalise, l); }
  void ResizeStrings(uint32_t l, uint32_t size) { Call(callees.resize_strings, l, size); }
  uint32_t TooBig(uint32_t l) { return Call(callees.too_big, l); }
  uint32_t Realloc(uint32_t l, uint32_t block, uint32_t from, uint32_t to) {
    return Call(callees.realloc, l, block, from, to);
  }
  void ResizeCalls(uint32_t l, uint32_t size) { Call(callees.resize_calls, l, size); }
  void ResizeStack(uint32_t l, uint32_t size) { Call(callees.resize_stack, l, size); }
  void FreeUpvalue(uint32_t l, uint32_t o) { Call(callees.free_upvalue, l, o); }
  void FreePrototype(uint32_t l, uint32_t o) { Call(callees.free_prototype, l, o); }
  void FreeThread(uint32_t l, uint32_t o) { Call(callees.free_thread, l, o); }
  void FreeClosure(uint32_t l, uint32_t o) { Call(callees.free_closure, l, o); }
  void FreeTable(uint32_t l, uint32_t o) { Call(callees.free_table, l, o); }
};

// The frame under which the title's functions run: below the caller's r1, its back chain stored.
constexpr uint32_t kLuaStepFrame = 128;

// Lua 5.1.1's luaC_step, lua_Number a double (any360/xdk/lua_gc.h): r3 the lua_State. Bound while its in-game check is
// pending: the native runs with any360_xdk_unchecked; any360_xdk_verify verifies it (above).
template <class Lookup>
void LuaStepWith(PPCContext& ctx, uint8_t* base, GuestFunction original, const LuaCallees& callees, bool hooked = false) {
  static constinit XapiCount count{"LuaStep"};
  if (g_mode == Mode::kUnresolved) [[unlikely]] ResolveMode(base);
  if (g_mode == Mode::kVerify) [[unlikely]] {
    count.calls.fetch_add(1, std::memory_order_relaxed);
    RunLuaVerifySlow(ctx, base, original, hooked);
    return;
  }
  const uint32_t r1 = ctx.r1.u32;
  if (g_mode == Mode::kOriginal || !g_unchecked || r1 < kLuaStepFrame ||
      !any360::xdk::IsPlainMemory(r1 - kLuaStepFrame, kLuaStepFrame)) [[unlikely]] {
    original(ctx, base);
    return;
  }
  const uint64_t before = count.calls.load(std::memory_order_relaxed);
  count.calls.store(before + 1, std::memory_order_relaxed);
  if (!before) [[unlikely]] XapiFirstCall(count);
  const uint64_t caller_r1 = ctx.r1.u64;
  const uint32_t state = ctx.r3.u32, back_chain = __builtin_bswap32(r1);
  std::memcpy(g_memory.Host(r1 - kLuaStepFrame), &back_chain, 4);
  ctx.r1.u64 = r1 - kLuaStepFrame;
  LuaTitleCalls<Lookup> calls{ctx, base, callees};
  any360::xdk::LuaStep(g_memory, calls, state);
  ctx.r1.u64 = caller_r1;
}

inline void LuaStepNative(PPCContext& ctx, uint8_t* base, GuestFunction original, const LuaCallees& callees,
                          bool hooked = false) {
  LuaStepWith<LuaRuntimeLookup>(ctx, base, original, callees, hooked);
}

// Lua 5.1.1's small functions (any360/xdk/lua_leaf.h). `nil_object` is the title's luaO_nilobject, `mark` its
// reallymarkobject. A declined call runs the function's own code. As luaC_step, they are bound while their in-game
// check is pending: the native runs with any360_xdk_unchecked.
inline bool LuaRuns(uint8_t* base, XapiCount& count) {
  if (g_mode == Mode::kUnresolved) [[unlikely]] ResolveMode(base);
  return g_unchecked && LeafRuns(base, count);
}

inline void LuaIndex2Adr(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t nil_object) {
  static constinit XapiCount count{"LuaIndex2Adr"};
  uint64_t r3;
  if (LuaRuns(base, count) && any360::xdk::LuaIndex2Adr(g_memory, ctx.r3.u64, ctx.r4.u32, nil_object, r3)) [[likely]] {
    ctx.r3.u64 = r3;
    return;
  }
  original(ctx, base);
}

inline void LuaHGetStr(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t nil_object) {
  static constinit XapiCount count{"LuaHGetStr"};
  uint64_t r3;
  if (LuaRuns(base, count) && any360::xdk::LuaHGetStr(g_memory, ctx.r3.u32, ctx.r4.u32, nil_object, r3)) [[likely]] {
    ctx.r3.u64 = r3;
    return;
  }
  original(ctx, base);
}

inline void LuaTGetTm(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t nil_object) {
  static constinit XapiCount count{"LuaTGetTm"};
  uint64_t r3;
  if (LuaRuns(base, count) &&
      any360::xdk::LuaTGetTm(g_memory, ctx.r1.u32, uint32_t(ctx.lr), ctx.r30.u64, ctx.r31.u64, ctx.r3.u32,
                             ctx.r4.u32, ctx.r5.u32, nil_object, r3)) [[likely]] {
    ctx.r12.u64 = uint32_t(ctx.lr);
    ctx.r3.u64 = r3;
    return;
  }
  original(ctx, base);
}

template <class Lookup>
uint64_t LuaMark(PPCContext& ctx, uint8_t* base, uint32_t mark, uint64_t g, uint64_t object) {
  ctx.r3.u64 = g, ctx.r4.u64 = object;
  Lookup::Function(mark)(ctx, base);
  return ctx.r3.u64;
}

template <class Lookup>
void LuaBarrierFWith(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t mark) {
  static constinit XapiCount count{"LuaBarrierF"};
  uint64_t r3;
  if (LuaRuns(base, count) &&
      any360::xdk::LuaBarrierF(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u64, r3, [&](uint64_t g, uint64_t object) {
        return LuaMark<Lookup>(ctx, base, mark, g, object);
      })) [[likely]] {
    ctx.r3.u64 = r3;
    return;
  }
  original(ctx, base);
}
inline void LuaBarrierF(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t mark) {
  LuaBarrierFWith<GuestLookup>(ctx, base, original, mark);
}

template <class Lookup>
void LuaLinkUpvalueWith(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t mark) {
  static constinit XapiCount count{"LuaLinkUpvalue"};
  uint64_t r3 = ctx.r3.u64;
  if (LuaRuns(base, count) &&
      any360::xdk::LuaLinkUpvalue(g_memory, r3, ctx.r4.u32, [&](uint64_t g, uint64_t object) {
        return LuaMark<Lookup>(ctx, base, mark, g, object);
      })) [[likely]] {
    ctx.r3.u64 = r3;
    return;
  }
  original(ctx, base);
}
inline void LuaLinkUpvalue(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t mark) {
  LuaLinkUpvalueWith<GuestLookup>(ctx, base, original, mark);
}

}  // namespace any360::host::rexglue::xdk

// A title's luaC_step (Lua 5.1.1, lua_Number a double) bound to Any360's, with the thirteen functions it keeps.
#define ANY360_XDK_BIND_LUA_STEP_511(address, ...)                                                          \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                          \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                                \
    static constexpr ::any360::host::rexglue::xdk::LuaCallees callees{__VA_ARGS__};                         \
    ::any360::host::rexglue::xdk::LuaStepNative(ctx, base, &__imp__sub_##address, callees);                 \
  }

#define ANY360_XDK_LUA_CALLEE_HOOK(address, what)                                                             \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                            \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                                  \
    ::any360::host::rexglue::xdk::RunLuaCalleeSlow(ctx, base, &__imp__sub_##address,                           \
                                                  ::any360::host::rexglue::xdk::what);                        \
  }

// The same binding with the thirteen bound too, which the verify needs; their addresses written as `address` is.
#define ANY360_XDK_BIND_LUA_STEP_511_VERIFIABLE(address, mark_root, atomic, finalise, resize_strings, too_big, \
                                                realloc, resize_calls, resize_stack, free_upvalue,             \
                                                free_prototype, free_thread, free_closure, free_table)         \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                            \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                                  \
    static constexpr ::any360::host::rexglue::xdk::LuaCallees callees{                                        \
        0x##mark_root,    0x##atomic,       0x##finalise,     0x##resize_strings, 0x##too_big,                \
        0x##realloc,      0x##resize_calls, 0x##resize_stack, 0x##free_upvalue,   0x##free_prototype,         \
        0x##free_thread,  0x##free_closure, 0x##free_table};                                                  \
    ::any360::host::rexglue::xdk::LuaStepNative(ctx, base, &__imp__sub_##address, callees, true);             \
  }                                                                                                           \
  ANY360_XDK_LUA_CALLEE_HOOK(mark_root, kLuaMarkRoot)                                                         \
  ANY360_XDK_LUA_CALLEE_HOOK(atomic, kLuaAtomic)                                                              \
  ANY360_XDK_LUA_CALLEE_HOOK(finalise, kLuaFinalise)                                                          \
  ANY360_XDK_LUA_CALLEE_HOOK(resize_strings, kLuaResizeStrings)                                               \
  ANY360_XDK_LUA_CALLEE_HOOK(too_big, kLuaTooBig)                                                             \
  ANY360_XDK_LUA_CALLEE_HOOK(realloc, kLuaRealloc)                                                            \
  ANY360_XDK_LUA_CALLEE_HOOK(resize_calls, kLuaResizeCalls)                                                   \
  ANY360_XDK_LUA_CALLEE_HOOK(resize_stack, kLuaResizeStack)                                                   \
  ANY360_XDK_LUA_CALLEE_HOOK(free_upvalue, kLuaFreeUpvalue)                                                   \
  ANY360_XDK_LUA_CALLEE_HOOK(free_prototype, kLuaFreePrototype)                                               \
  ANY360_XDK_LUA_CALLEE_HOOK(free_thread, kLuaFreeThread)                                                     \
  ANY360_XDK_LUA_CALLEE_HOOK(free_closure, kLuaFreeClosure)                                                   \
  ANY360_XDK_LUA_CALLEE_HOOK(free_table, kLuaFreeTable)
