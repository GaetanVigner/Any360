// The translated code on the runtime's context: the tests' second build (ANY360_CPU_TEST_REX) compiles the generated
// headers with ANY360_CPU_CONTEXT = PPCContext, ReXGlue's context a title runs on, and runs each translated function
// through Bridged<>: the test's Ctx copied into a PPCContext member by member, the function run on it, every member
// copied back. The hand expectations and the reference stay on Ctx.
#pragma once

#include <cstring>

#include <rex/ppc/context.h>

#include "any360/xdk/ppc_model.h"

namespace any360::cpu::test {

template <typename From, typename To>
void CopyContext(From& from, To& to) {
  namespace model = any360::xdk::ppc_model;
  static_assert(sizeof(model::GprOf(from, 0)) == 8 && sizeof(model::GprOf(to, 0)) == 8);
  static_assert(sizeof(model::VrOf(from, 0)) == 16 && sizeof(model::VrOf(to, 0)) == 16);
  for (int i = 0; i < 32; ++i) {
    std::memcpy(&model::GprOf(to, i), &model::GprOf(from, i), 8);
    std::memcpy(&model::FprOf(to, i), &model::FprOf(from, i), 8);
  }
  for (int i = 0; i < 128; ++i) std::memcpy(&model::VrOf(to, i), &model::VrOf(from, i), 16);
#define ANY360_CPU_COPY_CR(n)                                                                                         \
  to.cr##n.lt = from.cr##n.lt, to.cr##n.gt = from.cr##n.gt, to.cr##n.eq = from.cr##n.eq, to.cr##n.so = from.cr##n.so;
  ANY360_CPU_COPY_CR(0) ANY360_CPU_COPY_CR(1) ANY360_CPU_COPY_CR(2) ANY360_CPU_COPY_CR(3)
  ANY360_CPU_COPY_CR(4) ANY360_CPU_COPY_CR(5) ANY360_CPU_COPY_CR(6) ANY360_CPU_COPY_CR(7)
#undef ANY360_CPU_COPY_CR
  to.xer.so = from.xer.so, to.xer.ov = from.xer.ov, to.xer.ca = from.xer.ca;
  to.lr = from.lr;
  to.ctr.u64 = from.ctr.u64;
  to.reserved.u64 = from.reserved.u64;
  to.msr = from.msr;
  to.fpscr.csr = from.fpscr.csr;
}

// The copy back also runs when the function leaves by an exception (a run the e2e test stops at its bound).
template <void (*F)(PPCContext&, const any360::xdk::Memory&)>
void Bridged(any360::xdk::ppc_model::Ctx& ctx, const any360::xdk::Memory& base) {
  struct CopyBack {
    PPCContext runtime{};
    any360::xdk::ppc_model::Ctx& ctx;
    ~CopyBack() { CopyContext(runtime, ctx); }
  } bridge{.ctx = ctx};
  CopyContext(ctx, bridge.runtime);
  F(bridge.runtime, base);
}

}  // namespace any360::cpu::test

#define ANY360_CPU_CONTEXT PPCContext
#define ANY360_CPU_TRANSLATED(f) (&::any360::cpu::test::Bridged<f>)
