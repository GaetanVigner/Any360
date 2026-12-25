// XAPI's fibers on any360::sys's guest fibers (guest_fibers.h).
#include "any360/host/guest_fibers.h"

#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>

#include <atomic>
#include <exception>
#include <stdexcept>

#include "any360/host/guest_fpscr.h"
#include "any360/host/system.h"

extern "C" void any360_KeSetCurrentStackPointers(PPCContext& ctx, uint8_t* base);

namespace any360::host::rexglue::xdk {
namespace {

using any360::sys::FiberLayout;
using any360::sys::Guest;
using any360::sys::GuestFiber;
namespace fibers = any360::sys::fibers;

constexpr uint32_t kPcrThread = 256;

GuestFunction DefaultLookup(uint32_t address) {
  auto* kernel = REX_KERNEL_STATE();
  if (!kernel || !kernel->emulator()) return nullptr;
  return kernel->emulator()->function_dispatcher()->GetFunction(address);
}

void DefaultStackPointers(PPCContext& ctx, uint8_t* base) {
  static const GuestFunction reference = ReferenceExport("__imp__KeSetCurrentStackPointers");
  CallSystemExport(SysGroup::kThreads, "KeSetCurrentStackPointers", &any360_KeSetCurrentStackPointers, reference, ctx,
                   base);
}

std::atomic<FiberLookup> g_lookup{&DefaultLookup};
std::atomic<GuestFunction> g_stack_pointers{&DefaultStackPointers};

struct Configured {
  Configured() { fibers::Configure(sizeof(PPCContext), alignof(PPCContext)); }
};
const Configured g_configured;

void SetStackPointers(PPCContext& ctx, uint8_t* base, Guest g, uint32_t thread, uint32_t fiber, uint32_t sp,
                      const FiberLayout& l) {
  ctx.r3.u64 = sp;
  ctx.r4.u64 = thread;
  ctx.r5.u64 = g.Load32(fiber + l.alloc_base);
  ctx.r6.u64 = g.Load32(fiber + l.stack_base);
  ctx.r7.u64 = g.Load32(fiber + l.stack_limit);
  g_stack_pointers.load(std::memory_order_relaxed)(ctx, base);
}

// A fiber's first run: the registers the guest structure holds, the rounding mode of its fpscr doubleword (low two bits;
// the host's flush-to-zero off, as the title's own switch leaves it), then the guest code at its lr slot.
void RunGuest(GuestFiber& self) {
  PPCContext& ctx = *static_cast<PPCContext*>(self.start[0]);
  uint8_t* base = static_cast<uint8_t*>(self.start[1]);
  const FiberLayout& l = *static_cast<const FiberLayout*>(self.start[2]);
  const Guest g{base};
  const uint32_t f = self.guest();
  for (uint32_t i = 0; i < 18; ++i) (&ctx.r14)[i].u64 = g.Load64(f + l.gprs + 8 * i);
  for (uint32_t i = 0; i < 18; ++i) (&ctx.f14)[i].u64 = g.Load64(f + l.fprs + 8 * i);
  const uint32_t cr = g.Load32(f + l.cr);
  auto* fields = &ctx.cr0;
  for (uint32_t i = 0; i < 8; ++i) fields[i].set_raw((cr >> (28 - 4 * i)) & 0xF);
  for (uint32_t n = l.vmx_first; n < l.vmx_first + l.vmx_count; ++n) {
    const uint8_t* src = g.host(f + l.vmx + 16 * n);
    for (uint32_t i = 0; i < 16; ++i) (&ctx.v0)[n].u8[15 - i] = src[i];
  }
  ctx.lr = g.Load32(f + l.lr);
  RestoreGuestFpscr(ctx.fpscr, ctx.fpscr.csr);
  ctx.fpscr.disableFlushMode();
  ctx.fpscr.storeFromGuest(g.Load32(f + l.fpscr + 4));
  const GuestFunction entry = g_lookup.load()(uint32_t(ctx.lr));
  if (!entry) throw std::runtime_error("guest fiber start address has no function");
  entry(ctx, base);
}

}  // namespace

void SetFiberLookup(FiberLookup lookup) { g_lookup.store(lookup ? lookup : &DefaultLookup); }
void SetFiberStackPointers(GuestFunction set_stack_pointers) {
  g_stack_pointers.store(set_stack_pointers ? set_stack_pointers : &DefaultStackPointers);
}

void XapiSwitchToFiber(PPCContext& ctx, uint8_t* base, GuestFunction original, const FiberLayout* layout) {
  const FiberLayout& l = *layout;
  const Guest g{base};
  const uint32_t thread = g.Load32(ctx.r13.u32 + kPcrThread);
  const uint32_t from_guest = thread ? g.Load32(thread + l.kthread_fiber) : 0;
  const uint32_t to_guest = ctx.r3.u32;
  if (!thread || !from_guest || !to_guest) {
    original(ctx, base);
    return;
  }
  g.Store64(from_guest + l.fpscr, ctx.fpscr.loadFromHost());
  if (from_guest == to_guest) return;

  GuestFiber& from = fibers::Current(from_guest);
  GuestFiber* to = fibers::Find(g, to_guest, l);
  if (!to) to = &fibers::Start(to_guest, &RunGuest, &ctx, base, const_cast<FiberLayout*>(&l));

  PPCContext& saved = *static_cast<PPCContext*>(from.context());
  saved = ctx;
  g.Store64(from_guest + l.r1, ctx.r1.u64);
  g.Store32(thread + l.kthread_fiber, to_guest);
  SetStackPointers(ctx, base, g, thread, to_guest, uint32_t(g.Load64(to_guest + l.r1)), l);

  fibers::Switch(g, from, *to, l);

  if (std::exception_ptr error = fibers::TakePending(from)) {
    if (g.Load32(thread + l.kthread_fiber)) g.Store32(thread + l.kthread_fiber, from_guest);
    SetStackPointers(ctx, base, g, thread, from_guest, saved.r1.u32, l);
    ctx = saved;
    RestoreGuestFpscr(ctx.fpscr, ctx.fpscr.csr);
    std::rethrow_exception(error);
  }
  ctx = saved;
  RestoreGuestFpscr(ctx.fpscr, ctx.fpscr.csr);
}

void XapiDeleteFiber(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (ctx.r3.u32) fibers::Delete(Guest{base}, ctx.r3.u32, any360::sys::kXapiFiber);
  original(ctx, base);
}

void XapiConvertFiberToThread(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  original(ctx, base);
  const Guest g{base};
  const uint32_t thread = g.Load32(ctx.r13.u32 + kPcrThread);
  if (thread && !g.Load32(thread + any360::sys::kXapiFiber.kthread_fiber)) fibers::Detach();
}

}  // namespace any360::host::rexglue::xdk
