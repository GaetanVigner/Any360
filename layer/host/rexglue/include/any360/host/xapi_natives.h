// XAPI's functions over one kernel or xam call (any360/xdk/xapi_kernel.h) as handlers a title binds with
// ANY360_XDK_BIND(<address>, <name>): the title's own imports are called, so the same runtime answers, once. The
// verify mode compares nothing: the native runs as in the plain mode (their proof is the own-code test,
// layer/xdk/tests/xdk_xapi_kernel_tests.cpp). any360_xdk_natives off: the function's own code. Each handler counts
// its calls (a race between threads may lose a count) and logs the first, and the counts at exit.
#pragma once

#include <atomic>
#include <cstdint>

#include "any360/xdk/xapi_heap.h"
#include "any360/xdk/xapi_kernel.h"
#include "any360/xdk/xapi_text.h"
#include "image_local.h"
#include "xdk_natives.h"

extern "C" void __imp__DbgBreakPoint(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__KeDelayExecutionThread(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__NtClearEvent(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__NtClose(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__NtCreateEvent(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__NtPulseEvent(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__NtReleaseMutant(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__NtReleaseSemaphore(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__NtSetEvent(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__NtWaitForSingleObjectEx(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__NtYieldExecution(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__RtlInitAnsiString(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__RtlMultiByteToUnicodeN(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__RtlNtStatusToDosError(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__XMsgCancelIORequest(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__XamGetSystemVersion(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__XamUserCheckPrivilege(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__XamUserGetSigninState(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__XamUserGetXUID(PPCContext& ctx, uint8_t* base);

ANY360_IMAGE_LOCAL_BEGIN
namespace any360::host::rexglue::xdk {

struct XapiImports {
  static void DbgBreakPoint(PPCContext& ctx, uint8_t* base) { __imp__DbgBreakPoint(ctx, base); }
  static void KeDelayExecutionThread(PPCContext& ctx, uint8_t* base) { __imp__KeDelayExecutionThread(ctx, base); }
  static void NtClearEvent(PPCContext& ctx, uint8_t* base) { __imp__NtClearEvent(ctx, base); }
  static void NtClose(PPCContext& ctx, uint8_t* base) { __imp__NtClose(ctx, base); }
  static void NtCreateEvent(PPCContext& ctx, uint8_t* base) { __imp__NtCreateEvent(ctx, base); }
  static void NtPulseEvent(PPCContext& ctx, uint8_t* base) { __imp__NtPulseEvent(ctx, base); }
  static void NtReleaseMutant(PPCContext& ctx, uint8_t* base) { __imp__NtReleaseMutant(ctx, base); }
  static void NtReleaseSemaphore(PPCContext& ctx, uint8_t* base) { __imp__NtReleaseSemaphore(ctx, base); }
  static void NtSetEvent(PPCContext& ctx, uint8_t* base) { __imp__NtSetEvent(ctx, base); }
  static void NtWaitForSingleObjectEx(PPCContext& ctx, uint8_t* base) { __imp__NtWaitForSingleObjectEx(ctx, base); }
  static void NtYieldExecution(PPCContext& ctx, uint8_t* base) { __imp__NtYieldExecution(ctx, base); }
  static void RtlInitAnsiString(PPCContext& ctx, uint8_t* base) { __imp__RtlInitAnsiString(ctx, base); }
  static void RtlMultiByteToUnicodeN(PPCContext& ctx, uint8_t* base) { __imp__RtlMultiByteToUnicodeN(ctx, base); }
  static void RtlNtStatusToDosError(PPCContext& ctx, uint8_t* base) { __imp__RtlNtStatusToDosError(ctx, base); }
  static void XMsgCancelIORequest(PPCContext& ctx, uint8_t* base) { __imp__XMsgCancelIORequest(ctx, base); }
  static void XamGetSystemVersion(PPCContext& ctx, uint8_t* base) { __imp__XamGetSystemVersion(ctx, base); }
  static void XamUserCheckPrivilege(PPCContext& ctx, uint8_t* base) { __imp__XamUserCheckPrivilege(ctx, base); }
  static void XamUserGetSigninState(PPCContext& ctx, uint8_t* base) { __imp__XamUserGetSigninState(ctx, base); }
  static void XamUserGetXUID(PPCContext& ctx, uint8_t* base) { __imp__XamUserGetXUID(ctx, base); }
};

struct XapiCount {
  const char* name;
  std::atomic<uint64_t> calls{0};
  XapiCount* next = nullptr;
};
// A handler's first call: logs it, and keeps the count for the lines at exit.
void XapiFirstCall(XapiCount& count);
// The calls counted so far by the handler of this name, over every build of it.
uint64_t XapiCalls(const char* name);

// Counts the call. False: the function's own code ran it.
inline bool XapiRuns(PPCContext& ctx, uint8_t* base, GuestFunction original, XapiCount& count) {
  if (g_mode == Mode::kUnresolved) [[unlikely]] ResolveMode(base);
  if (g_mode == Mode::kOriginal) [[unlikely]] {
    original(ctx, base);
    return false;
  }
  const uint64_t before = count.calls.load(std::memory_order_relaxed);
  count.calls.store(before + 1, std::memory_order_relaxed);
  if (!before) [[unlikely]] XapiFirstCall(count);
  return true;
}

#define ANY360_XAPI_HANDLER(name)                                                      \
  template <class K>                                                                   \
  void name##With(PPCContext& ctx, uint8_t* base, GuestFunction original) {            \
    static constinit XapiCount count{#name};                                           \
    if (XapiRuns(ctx, base, original, count)) any360::xdk::name<K>(ctx, g_memory, base); \
  }                                                                                    \
  inline void name(PPCContext& ctx, uint8_t* base, GuestFunction original) {           \
    name##With<XapiImports>(ctx, base, original);                                      \
  }
ANY360_XAPI_HANDLER(XapiSetEvent)
ANY360_XAPI_HANDLER(XapiResetEvent)
ANY360_XAPI_HANDLER(XapiPulseEvent)
ANY360_XAPI_HANDLER(XapiReleaseSemaphore)
ANY360_XAPI_HANDLER(XapiReleaseMutex)
ANY360_XAPI_HANDLER(XapiCloseHandle)
ANY360_XAPI_HANDLER(XapiWaitForSingleObject)
ANY360_XAPI_HANDLER(XapiWaitForSingleObjectEx)
ANY360_XAPI_HANDLER(XapiSleep)
ANY360_XAPI_HANDLER(XapiSleepEx)
ANY360_XAPI_HANDLER(XapiSwitchToThread)
ANY360_XAPI_HANDLER(XapiCancelOverlapped)
ANY360_XAPI_HANDLER(XapiSetLastNtError)
ANY360_XAPI_HANDLER(XapiCreateEventA)
ANY360_XAPI_HANDLER(XapiUserGetXuid)
ANY360_XAPI_HANDLER(XapiUserCheckPrivilege)
ANY360_XAPI_HANDLER(XapiDebugBreak)
#undef ANY360_XAPI_HANDLER

// MultiByteToWideChar (any360/xdk/xapi_text.h): `utf8_table` its converter's table in the title (tools/xapi_text.py).
template <class K>
void XapiMultiByteToWideCharWith(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t utf8_table) {
  static constinit XapiCount count{"XapiMultiByteToWideChar"};
  if (XapiRuns(ctx, base, original, count)) any360::xdk::XapiMultiByteToWideChar<K>(ctx, g_memory, base, utf8_table);
}
inline void XapiMultiByteToWideChar(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t utf8_table) {
  XapiMultiByteToWideCharWith<XapiImports>(ctx, base, original, utf8_table);
}

// The handlers below have no verify and no measure mode: the native runs under every mode but the original's.
struct GuestLookup {
  static GuestFunction Function(uint32_t address) { return rex::runtime::ResolveIndirectFunction(address); }
};

// Counts the call. False: the natives are off.
inline bool LeafRuns(uint8_t* base, XapiCount& count) {
  if (g_mode == Mode::kUnresolved) [[unlikely]] ResolveMode(base);
  if (g_mode == Mode::kOriginal) [[unlikely]] return false;
  const uint64_t before = count.calls.load(std::memory_order_relaxed);
  count.calls.store(before + 1, std::memory_order_relaxed);
  if (!before) [[unlikely]] XapiFirstCall(count);
  return true;
}

// The C runtime's array construction and destruction helpers (any360/xdk/crt_vector_iterator.h): `address` the
// helper's own in the title. The function in r6 is looked up again only when it changes.
template <class Lookup, bool Backwards>
void CrtVectorIteratorWith(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t address) {
  static constinit XapiCount count{Backwards ? "CrtVectorDestructorIterator" : "CrtVectorConstructorIterator"};
  if (LeafRuns(base, count)) [[likely]] {
    GuestFunction function = nullptr;
    uint32_t found = 0;
    const auto call = [&](uint32_t target) {
      if (!function || target != found) [[unlikely]] function = Lookup::Function(found = target);
      ctx.last_indirect_target = target;
      function(ctx, base);
    };
    if (Backwards ? any360::xdk::CrtVectorDestructorIterator(g_memory, ctx, address, call)
                  : any360::xdk::CrtVectorConstructorIterator(g_memory, ctx, address, call))
      return;
  }
  original(ctx, base);
}
inline void CrtVectorConstructorIterator(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t address) {
  CrtVectorIteratorWith<GuestLookup, false>(ctx, base, original, address);
}
inline void CrtVectorDestructorIterator(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t address) {
  CrtVectorIteratorWith<GuestLookup, true>(ctx, base, original, address);
}

// XAPI's GetProcessHeap (any360/xdk/xapi_heap.h): `global` the title's word that holds the process heap.
inline void XapiGetProcessHeap(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t global) {
  static constinit XapiCount count{"XapiGetProcessHeap"};
  uint64_t r3;
  if (LeafRuns(base, count) && any360::xdk::XapiGetProcessHeap(g_memory, global, r3)) [[likely]] {
    ctx.r3.u64 = r3;
    return;
  }
  original(ctx, base);
}

}  // namespace any360::host::rexglue::xdk
ANY360_IMAGE_LOCAL_END
