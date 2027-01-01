// any360::xdk: XAPI's functions over one kernel or xam call (SetEvent, WaitForSingleObject, Sleep, CreateEventA...), as
// the titles' own code does them: the arguments it passes, the frame its call reads, the result and the last error.
// `K` makes the calls, one static function an import (`K::NtSetEvent(ctx, base)`), each with the title's registers: a
// binding gives the title's own imports, so the same runtime answers. `C` is the registers (PPCContext, or
// any360/xdk/ppc_model.h's), `B` what K takes as the guest's memory. Nothing declines: memory is read and written only
// where the title's code does. The volatile registers it leaves are not kept. Rule: docs/NATIVE_FUNCTIONS.md.
#pragma once

#include <cstdint>

#include "xapi.h"

namespace any360::xdk {

// The kernel's statuses these functions compare with, and the Win32 errors they give.
constexpr int32_t kStatusAlerted = 257, kStatusUserApc = 192;
constexpr uint32_t kStatusObjectNameExists = 0x40000000, kStatusNoYieldPerformed = 0x40000024;
constexpr uint32_t kErrorAlreadyExists = 183, kErrorIoIncomplete = 996, kErrorIoPending = 997,
                   kErrorNotLoggedOn = 1245, kErrorFunctionFailed = 1627;
constexpr uint32_t kXapiThreadId = 332;
constexpr uint32_t kXapiPrivilegeSystemVersion = 8201u << 16 | 27392;  // from it on, xam alone answers a privilege

namespace detail {
// The last error, stored as SetLastError does: nowhere while the processor runs a DPC.
inline void PutLastError(const Memory& m, uint32_t pcr, uint32_t error) {
  if (!GuestWord(m, pcr + 336)) StoreBig32(m, GuestWord(m, pcr + 256) + 352, error);
}
// XAPI's timeout: milliseconds as a relative kernel interval of 100 ns units.
inline uint64_t KernelInterval(uint32_t milliseconds) { return uint64_t(int64_t(milliseconds) * -10000); }
// The title's frame around its calls: r1 lowered for them, the caller's kept at its foot.
template <class C>
struct Frame {
  C& ctx;
  const uint32_t caller, at;
  Frame(C& c, const Memory& m, uint32_t size) : ctx(c), caller(c.r1.u32), at(caller - size) {
    StoreBig32(m, at, caller);
    ctx.r1.u32 = at;
  }
  ~Frame() { ctx.r1.u32 = caller; }
};
}  // namespace detail

// The status in r3 as the thread's last error, left in r3.
template <class K, class C, class B>
inline void XapiSetLastNtError(C& ctx, const Memory& m, B&& base) {
  detail::Frame<C> frame(ctx, m, 96);
  K::RtlNtStatusToDosError(ctx, base);
  detail::PutLastError(m, ctx.r13.u32, ctx.r3.u32);
}
// TRUE, or FALSE and the last error for a failure status.
template <class K, class C, class B>
inline void XapiStatusToBool(C& ctx, const Memory& m, B&& base) {
  if (ctx.r3.s32 >= 0) [[likely]] {
    ctx.r3.u64 = 1;
    return;
  }
  XapiSetLastNtError<K>(ctx, m, base);
  ctx.r3.u64 = 0;
}

template <class K, class C, class B>
inline void XapiSetEvent(C& ctx, const Memory& m, B&& base) {
  detail::Frame<C> frame(ctx, m, 96);
  ctx.r4.u64 = 0;
  K::NtSetEvent(ctx, base);
  XapiStatusToBool<K>(ctx, m, base);
}
template <class K, class C, class B>
inline void XapiResetEvent(C& ctx, const Memory& m, B&& base) {
  detail::Frame<C> frame(ctx, m, 96);
  K::NtClearEvent(ctx, base);
  XapiStatusToBool<K>(ctx, m, base);
}
template <class K, class C, class B>
inline void XapiPulseEvent(C& ctx, const Memory& m, B&& base) {
  detail::Frame<C> frame(ctx, m, 96);
  ctx.r4.u64 = 0;
  K::NtPulseEvent(ctx, base);
  XapiStatusToBool<K>(ctx, m, base);
}
template <class K, class C, class B>
inline void XapiReleaseSemaphore(C& ctx, const Memory& m, B&& base) {
  detail::Frame<C> frame(ctx, m, 96);
  K::NtReleaseSemaphore(ctx, base);
  XapiStatusToBool<K>(ctx, m, base);
}
template <class K, class C, class B>
inline void XapiReleaseMutex(C& ctx, const Memory& m, B&& base) {
  detail::Frame<C> frame(ctx, m, 96);
  ctx.r4.u64 = 0;
  K::NtReleaseMutant(ctx, base);
  XapiStatusToBool<K>(ctx, m, base);
}
// The build that calls NtClose itself (the other calls through a table of the title's).
template <class K, class C, class B>
inline void XapiCloseHandle(C& ctx, const Memory& m, B&& base) {
  detail::Frame<C> frame(ctx, m, 96);
  K::NtClose(ctx, base);
  XapiStatusToBool<K>(ctx, m, base);
}

// r3 handle, r4 milliseconds (-1: no timeout), r5 alertable: the status, waited again while an alertable wait is
// alerted; -1 and the last error for a failure.
template <class K, class C, class B>
inline void XapiWaitForSingleObjectEx(C& ctx, const Memory& m, B&& base) {
  const uint64_t handle = ctx.r3.u64;
  const uint32_t milliseconds = ctx.r4.u32, alertable = ctx.r5.u32;
  detail::Frame<C> frame(ctx, m, 128);
  uint32_t interval = 0;
  if (milliseconds != 0xFFFFFFFFu) {
    interval = frame.at + 80;
    detail::StoreBig64(m.Host(interval), detail::KernelInterval(milliseconds));
  }
  do {
    ctx.r3.u64 = handle, ctx.r4.u64 = 1, ctx.r5.u64 = alertable & 0xFF, ctx.r6.u64 = interval;
    K::NtWaitForSingleObjectEx(ctx, base);
  } while (alertable && ctx.r3.s32 == kStatusAlerted);
  if (ctx.r3.s32 >= 0) [[likely]] return;
  XapiSetLastNtError<K>(ctx, m, base);
  ctx.r3.s64 = -1;
}
template <class K, class C, class B>
inline void XapiWaitForSingleObject(C& ctx, const Memory& m, B&& base) {
  ctx.r5.u64 = 0;
  XapiWaitForSingleObjectEx<K>(ctx, m, base);
}

// r3 milliseconds (-1: the furthest relative time), r4 alertable: 192 when an APC ended it, else 0.
template <class K, class C, class B>
inline void XapiSleepEx(C& ctx, const Memory& m, B&& base) {
  const uint32_t milliseconds = ctx.r3.u32;
  const uint64_t alertable = ctx.r4.u64;
  detail::Frame<C> frame(ctx, m, 112);
  detail::StoreBig64(m.Host(frame.at + 80),
                     milliseconds == 0xFFFFFFFFu ? uint64_t(1) << 63 : detail::KernelInterval(milliseconds));
  do {
    ctx.r3.u64 = 1, ctx.r4.u64 = alertable, ctx.r5.u64 = frame.at + 80;
    K::KeDelayExecutionThread(ctx, base);
  } while (uint8_t(alertable) && ctx.r3.s32 == kStatusAlerted);
  ctx.r3.u64 = ctx.r3.s32 == kStatusUserApc ? kStatusUserApc : 0;
}
template <class K, class C, class B>
inline void XapiSleep(C& ctx, const Memory& m, B&& base) {
  ctx.r4.u64 = 0;
  XapiSleepEx<K>(ctx, m, base);
}
template <class K, class C, class B>
inline void XapiSwitchToThread(C& ctx, const Memory& m, B&& base) {
  detail::Frame<C> frame(ctx, m, 96);
  K::NtYieldExecution(ctx, base);
  ctx.r3.u64 = ctx.r3.u32 != kStatusNoYieldPerformed;
}

// A branch to the kernel's DbgBreakPoint.
template <class K, class C, class B>
inline void XapiDebugBreak(C& ctx, const Memory&, B&& base) {
  K::DbgBreakPoint(ctx, base);
}

template <class C>
inline void XapiGetCurrentThreadId(C& ctx, const Memory& m) {
  ctx.r3.u64 = detail::GuestWord(m, detail::GuestWord(m, ctx.r13.u32 + 256) + kXapiThreadId);
}
// r3 an XOVERLAPPED: its extended error, 996 while it is pending; none: the last error.
template <class C>
inline void XapiGetOverlappedExtendedError(C& ctx, const Memory& m) {
  const uint32_t overlapped = ctx.r3.u32;
  if (overlapped) {
    ctx.r3.u64 = detail::GuestWord(m, overlapped) == kErrorIoPending ? kErrorIoIncomplete
                                                                    : detail::GuestWord(m, overlapped + 24);
    return;
  }
  const uint32_t pcr = ctx.r13.u32;
  ctx.r3.u64 = detail::GuestWord(m, pcr + 336) ? 0 : detail::GuestWord(m, detail::GuestWord(m, pcr + 256) + 352);
}

template <class K, class C, class B>
inline void XapiPhysicalFree(C& ctx, const Memory&, B&& base) {
  ctx.r4.u64 = ctx.r3.u64, ctx.r3.u64 = 0;
  K::MmFreePhysicalMemory(ctx, base);
}
template <class K, class C, class B>
inline void XapiCancelOverlapped(C& ctx, const Memory& m, B&& base) {
  detail::Frame<C> frame(ctx, m, 96);
  ctx.r4.u64 = 1;
  K::XMsgCancelIORequest(ctx, base);
  ctx.r3.u64 = 0;
}

// r3 attributes (not read), r4 manual reset, r5 signalled, r6 a name or 0: the handle, the last error 0 or 183 when the
// name had an event; 0 and the last error for a failure.
template <class K, class C, class B>
inline void XapiCreateEventA(C& ctx, const Memory& m, B&& base) {
  const uint32_t manual = ctx.r4.u32, signalled = ctx.r5.u32;
  const uint64_t name = ctx.r6.u64;
  detail::Frame<C> frame(ctx, m, 144);
  const uint32_t handle = frame.at + 80, string = frame.at + 88, attributes = frame.at + 96;
  if (uint32_t(name)) {
    ctx.r3.u64 = string, ctx.r4.u64 = name;
    {
      detail::Frame<C> wrapper(ctx, m, 112);
      K::RtlInitAnsiString(ctx, base);
    }
    detail::StoreBig32(m, attributes, 0xFFFFFFFCu);
    detail::StoreBig32(m, attributes + 4, string);
    detail::StoreBig32(m, attributes + 8, 128);
  }
  ctx.r3.u64 = handle, ctx.r4.u64 = uint32_t(name) ? attributes : 0, ctx.r5.u64 = !manual, ctx.r6.u64 = signalled & 0xFF;
  K::NtCreateEvent(ctx, base);
  if (ctx.r3.s32 < 0) {
    XapiSetLastNtError<K>(ctx, m, base);
    ctx.r3.u64 = 0;
    return;
  }
  detail::PutLastError(m, ctx.r13.u32, ctx.r3.u32 == kStatusObjectNameExists ? kErrorAlreadyExists : 0);
  ctx.r3.u64 = detail::GuestWord(m, handle);
}

// r3 user, r4 where the id goes: 0, the Win32 error an HRESULT of facility 7 holds, or 1627.
template <class K, class C, class B>
inline void XapiUserGetXuid(C& ctx, const Memory& m, B&& base) {
  detail::Frame<C> frame(ctx, m, 96);
  ctx.r5.u64 = ctx.r4.u64, ctx.r4.u64 = 7;
  K::XamUserGetXUID(ctx, base);
  const uint32_t result = ctx.r3.u32;
  ctx.r3.u64 = int32_t(result) >= 0                     ? 0
               : (result & 0x1FFF0000u) == 0x00070000u ? result & 0xFFFF
                                                       : kErrorFunctionFailed;
}
// r3 user (255: any), r4 privilege, r5 the answer: before system version kXapiPrivilegeSystemVersion a user signed in to the profile only
// (state 1) has none (1245).
template <class K, class C, class B>
inline void XapiUserCheckPrivilege(C& ctx, const Memory& m, B&& base) {
  const uint64_t user = ctx.r3.u64, privilege = ctx.r4.u64, answer = ctx.r5.u64;
  detail::Frame<C> frame(ctx, m, 128);
  K::XamGetSystemVersion(ctx, base);
  if (ctx.r3.u32 < kXapiPrivilegeSystemVersion) {
    const auto local = [&](uint64_t of) {
      ctx.r3.u64 = of;
      K::XamUserGetSigninState(ctx, base);
      return ctx.r3.u32 == 1;
    };
    bool none = false;
    if (uint32_t(user) != 255) none = local(user);
    else
      for (uint32_t i = 0; i < 4 && !none; ++i) none = local(i);
    if (none) {
      detail::StoreBig32(m, uint32_t(answer), 0);
      ctx.r3.u64 = kErrorNotLoggedOn;
      return;
    }
  }
  ctx.r3.u64 = user, ctx.r4.u64 = privilege, ctx.r5.u64 = answer;
  K::XamUserCheckPrivilege(ctx, base);
}

}  // namespace any360::xdk
