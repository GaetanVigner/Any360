// XAPI's fibers for a recompiled title, on any360::sys's guest fibers (any360/sys/fibers.h): the binding of the
// title's SwitchToFiber, DeleteFiber and ConvertFiberToThread.
//
//   - SwitchToFiber (r3: the fiber to run) saves the caller's guest registers (the whole register file: r0-r31,
//     f0-f31, v0-v127, cr, lr, ctr, xer, fpscr) in its host fiber's context block, stores its r1 and fpscr in the guest
//     structure, sets the KTHREAD's current fiber and the thread's stack pointers (KeSetCurrentStackPointers, through
//     whichever kernel the threads group uses) as the function's own code does, and switches host fibers. A fiber that
//     never ran starts on a new host fiber from the registers CreateFiber left in the guest structure (r14-r31,
//     f14-f31, cr, the VMX registers of the title's variant, r1 as set by the switch) and the rounding mode of the
//     fpscr there (0, to nearest, in a structure CreateFiber has just made), and calls the guest code at its lr slot
//     (XAPI's start thunk, whose `mr r3,r31` passes the fiber's start routine on). The resumed side comes back with its
//     registers as they were. An exception that ends a fiber's guest code (a thread's exit on a fiber stack) is thrown
//     again on the thread's own fiber, with the KTHREAD's current fiber and stack pointers its own again.
//   - DeleteFiber frees the host fiber of a fiber that is not running, then runs the function's own code (the guest
//     stack and structure). ConvertFiberToThread runs the function's own code, then detaches the running host fiber.
//
// Bindings come from tools/xapi_fibers.py (any360_bind_xapi_fibers in CMake), which finds the functions in a title's
// generated code and picks the layout of its SwitchToFiber's variant:
//
//   ANY360_XDK_BIND_WITH(8363CE50, XapiSwitchToFiber, &::any360::sys::kXapiFiberVmx64)
//   ANY360_XDK_BIND(8362B2A0, XapiDeleteFiber)
//   ANY360_XDK_BIND(8362B170, XapiConvertFiberToThread)
//
// The function's own SwitchToFiber is not a fallback: it cannot switch in a recompiled title.
#pragma once

#include <cstdint>

#include "any360/host/image_local.h"
#include "any360/host/rexglue.h"
#include "any360/sys/fibers.h"

ANY360_IMAGE_LOCAL_BEGIN
namespace any360::host::rexglue::xdk {

// The recompiled function at a guest address, null when none. The default asks the runtime's function dispatcher.
using FiberLookup = GuestFunction (*)(uint32_t address);
void SetFiberLookup(FiberLookup lookup);

// KeSetCurrentStackPointers (r3 stack pointer, r4 KTHREAD, r5 allocation base, r6 base, r7 limit). The default is the
// threads group's: Any360's or the title's import.
void SetFiberStackPointers(GuestFunction set_stack_pointers);

void XapiSwitchToFiber(PPCContext& ctx, uint8_t* base, GuestFunction original, const any360::sys::FiberLayout* layout);
inline void XapiSwitchToFiber(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  XapiSwitchToFiber(ctx, base, original, &any360::sys::kXapiFiber);
}
void XapiDeleteFiber(PPCContext& ctx, uint8_t* base, GuestFunction original);
void XapiConvertFiberToThread(PPCContext& ctx, uint8_t* base, GuestFunction original);

inline any360::sys::FiberCounters GetFiberCounters() { return any360::sys::fibers::Counters(); }
inline void SetFiberHostStackSize(uint32_t bytes) { any360::sys::fibers::SetHostStackSize(bytes); }

}  // namespace any360::host::rexglue::xdk
ANY360_IMAGE_LOCAL_END
