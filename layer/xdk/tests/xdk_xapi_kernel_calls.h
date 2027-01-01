// The natives of any360/xdk/xapi_kernel.h in the order of tools/xapi_kernel.py's NAMES, with the calls both sides make:
// the including program defines `Import(ctx, memory, library, ordinal)` for them.
#pragma once

#include <cstdlib>
#include <iterator>
#include <string_view>

#include "any360/xdk/ppc_model.h"
#include "any360/xdk/xapi_kernel.h"

using Ctx = any360::xdk::ppc_model::Ctx;
using any360::xdk::Memory;
using Guest = void (*)(Ctx&, const Memory&);

enum class Call {
#define XAPI_IMPORTS(X) \
  X(DbgBreakPoint, "xboxkrnl", 1) \
  X(KeDelayExecutionThread, "xboxkrnl", 90) \
  X(MmFreePhysicalMemory, "xboxkrnl", 189) \
  X(NtClearEvent, "xboxkrnl", 206) \
  X(NtClose, "xboxkrnl", 207) \
  X(NtCreateEvent, "xboxkrnl", 209) \
  X(NtPulseEvent, "xboxkrnl", 226) \
  X(NtReleaseMutant, "xboxkrnl", 242) \
  X(NtReleaseSemaphore, "xboxkrnl", 243) \
  X(NtSetEvent, "xboxkrnl", 246) \
  X(NtWaitForSingleObjectEx, "xboxkrnl", 253) \
  X(NtYieldExecution, "xboxkrnl", 257) \
  X(RtlInitAnsiString, "xboxkrnl", 300) \
  X(RtlNtStatusToDosError, "xboxkrnl", 309) \
  X(XMsgCancelIORequest, "xam", 504) \
  X(XamGetSystemVersion, "xam", 642) \
  X(XamUserCheckPrivilege, "xam", 530) \
  X(XamUserGetSigninState, "xam", 528) \
  X(XamUserGetXUID, "xam", 522)
#define X(name, library, ordinal) k##name,
  XAPI_IMPORTS(X)
#undef X
  kUnknown
};
void Import(Ctx& ctx, const Memory& memory, Call call);

inline constexpr Call CallOf(std::string_view library, int ordinal) {
#define X(name, of, number) \
  if (library == of && ordinal == number) return Call::k##name;
  XAPI_IMPORTS(X)
#undef X
  return Call::kUnknown;
}
struct Imports {
#define X(name, library, ordinal) \
  static void name(Ctx& ctx, const Memory& memory) { Import(ctx, memory, Call::k##name); }
  XAPI_IMPORTS(X)
#undef X
};

#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) Import(ctx, base, CallOf(#library, ordinal))
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xdk_xapi_kernel_models.h"

struct Native {
  const char* name;
  Guest run;
};
#define NATIVE(name, function) \
  {name, [](Ctx& ctx, const Memory& memory) __attribute__((noinline)) { any360::xdk::function<Imports>(ctx, memory, memory); }}
#define NATIVE_ALONE(name, function) \
  {name, [](Ctx& ctx, const Memory& memory) __attribute__((noinline)) { any360::xdk::function(ctx, memory); }}
inline constexpr Native kNatives[] = {
    NATIVE("SetEvent", XapiSetEvent),
    NATIVE("ResetEvent", XapiResetEvent),
    NATIVE("PulseEvent", XapiPulseEvent),
    NATIVE("ReleaseSemaphore", XapiReleaseSemaphore),
    NATIVE("ReleaseMutex", XapiReleaseMutex),
    NATIVE("CloseHandle", XapiCloseHandle),
    NATIVE("WaitForSingleObject", XapiWaitForSingleObject),
    NATIVE("WaitForSingleObjectEx", XapiWaitForSingleObjectEx),
    NATIVE("Sleep", XapiSleep),
    NATIVE("SleepEx", XapiSleepEx),
    NATIVE("SwitchToThread", XapiSwitchToThread),
    NATIVE_ALONE("GetCurrentThreadId", XapiGetCurrentThreadId),
    NATIVE_ALONE("XGetOverlappedExtendedError", XapiGetOverlappedExtendedError),
    NATIVE("XPhysicalFree", XapiPhysicalFree),
    NATIVE("XCancelOverlapped", XapiCancelOverlapped),
    NATIVE("SetLastNtError", XapiSetLastNtError),
    NATIVE("CreateEventA", XapiCreateEventA),
    NATIVE("XUserGetXUID", XapiUserGetXuid),
    NATIVE("XUserCheckPrivilege", XapiUserCheckPrivilege),
    NATIVE("DebugBreak", XapiDebugBreak),
};
constexpr int kFunctions = int(std::size(kNatives));
