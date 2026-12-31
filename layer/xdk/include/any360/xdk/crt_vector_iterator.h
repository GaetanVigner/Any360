// The C runtime's array construction and destruction helpers (candidate names: MSVC's `vector constructor iterator'
// and `vector destructor iterator'): r3 the array, r4 an element's bytes, r5 the count (signed), r6 the function
// called once an element with r3 the element, first to last (constructor) or last to first (destructor).
//
// Both keep r28-r31 and the return address below r1 and open a 128-byte frame. `call(target)` makes one guest call
// with `context` as it stands. `function_address` is the helper's own address in the title: the return address the
// callee sees is inside it. Declined before the first write: a frame that is not plain memory, a null function with
// elements to visit.
#pragma once

#include <cstdint>

#include "xapi.h"

namespace any360::xdk {

inline constexpr uint32_t kCrtVectorIteratorFrame = 128;
inline constexpr uint32_t kCrtVectorConstructorReturn = 0x30, kCrtVectorDestructorReturn = 0x38;

inline bool CrtVectorIteratorAccepts(uint32_t r1, uint32_t count, uint32_t function) {
  return r1 >= kCrtVectorIteratorFrame &&
         IsPlainMemory(r1 - kCrtVectorIteratorFrame, kCrtVectorIteratorFrame) &&
         (int32_t(count - 1) < 0 || function != 0);
}

namespace detail {

template <bool Backwards, class Context, class Call>
bool VectorIterator(const Memory& memory, Context& context, uint32_t function_address, Call&& call) {
  const uint32_t r1 = context.r1.u32;
  if (!CrtVectorIteratorAccepts(r1, context.r5.u32, context.r6.u32)) return false;

  context.r12.u64 = context.lr;
  StoreBig64(memory.Host(r1 - 40), context.r28.u64);
  StoreBig64(memory.Host(r1 - 32), context.r29.u64);
  StoreBig64(memory.Host(r1 - 24), context.r30.u64);
  StoreBig64(memory.Host(r1 - 16), context.r31.u64);
  StoreBig32(memory, r1 - 8, context.r12.u32);
  StoreBig32(memory, r1 - kCrtVectorIteratorFrame, r1);
  context.r1.u32 = r1 - kCrtVectorIteratorFrame;

  context.r29.u64 = context.r4.u64;
  context.r31.s64 = int64_t(uint64_t(context.r5.s64) - 1);
  context.r28.u64 = context.r6.u64;
  if constexpr (Backwards) {
    context.r11.s64 = int64_t(context.r29.s32) * int64_t(context.r5.s32);
    context.r30.u64 = context.r11.u64 + context.r3.u64;
  } else {
    context.r30.u64 = context.r3.u64;
  }
  context.cr6.template compare<int32_t>(context.r31.s32, 0, context.xer);

  while (context.r31.s32 >= 0) {
    if constexpr (Backwards) context.r30.u64 -= context.r29.u64;
    context.r3.u64 = context.r30.u64;
    context.ctr.u64 = context.r28.u64;
    context.lr = function_address + (Backwards ? kCrtVectorDestructorReturn : kCrtVectorConstructorReturn);
    call(context.ctr.u32);
    context.r31.s64 = int64_t(context.r31.u64 - 1);
    if constexpr (!Backwards) context.r30.u64 += context.r29.u64;
    context.cr6.template compare<int32_t>(context.r31.s32, 0, context.xer);
  }

  context.r1.s64 += kCrtVectorIteratorFrame;
  const uint32_t top = context.r1.u32;
  const auto load64 = [&](uint32_t at) {
    return uint64_t(LoadBig32(memory.Host(at))) << 32 | LoadBig32(memory.Host(at + 4));
  };
  context.r28.u64 = load64(top - 40);
  context.r29.u64 = load64(top - 32);
  context.r30.u64 = load64(top - 24);
  context.r31.u64 = load64(top - 16);
  context.r12.u64 = LoadBig32(memory.Host(top - 8));
  context.lr = context.r12.u64;
  return true;
}

}  // namespace detail

template <class Context, class Call>
bool CrtVectorConstructorIterator(const Memory& memory, Context& context, uint32_t function_address, Call&& call) {
  return detail::VectorIterator<false>(memory, context, function_address, call);
}
template <class Context, class Call>
bool CrtVectorDestructorIterator(const Memory& memory, Context& context, uint32_t function_address, Call&& call) {
  return detail::VectorIterator<true>(memory, context, function_address, call);
}

}  // namespace any360::xdk
