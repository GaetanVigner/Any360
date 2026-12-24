// The indirect-call table a recompiled module dispatches bctr / bctrl through (Any360's format; the runtime follows it).
//
// One 32-bit entry per 4-byte guest code slot over [code_base, code_base + code_size + thunk_reserve), stored in guest
// memory at image_base + image_size, so a slot's entry is at that table base + (target - code_base). An entry is the
// host function's offset from the module's anchor (a function inside the module's own host image): nonzero and in
// 32-bit range. 0 means no entry the call site can use, either no function or one out of the anchor's reach (another
// module more than 2 GB away): the call site then takes the resolve path, which finds the function in the dispatcher's
// own map and never writes it back into the table.
//
// A module opts in by declaring its anchor before its table is set up; a module that does not keeps the 8-byte table
// (a host pointer per 4-byte slot).
#pragma once

#include <cstdint>

namespace any360::sys::dispatch {

constexpr int32_t kNoEntry = 0;

constexpr uint64_t CompactTableBytes(uint32_t code_size, uint32_t thunk_reserve) {
  return uint64_t(code_size) + thunk_reserve;
}

constexpr uint64_t WideTableBytes(uint32_t code_size, uint32_t thunk_reserve) {
  return (uint64_t(code_size) + thunk_reserve) * 2;
}

inline int32_t Encode(const void* function, const void* anchor) {
  if (!function || !anchor) return kNoEntry;
  const int64_t offset = int64_t(reinterpret_cast<intptr_t>(function)) - int64_t(reinterpret_cast<intptr_t>(anchor));
  if (offset < INT32_MIN || offset > INT32_MAX) return kNoEntry;
  return int32_t(offset);
}

inline const void* Decode(int32_t entry, const void* anchor) {
  if (entry == kNoEntry) return nullptr;
  return reinterpret_cast<const void*>(reinterpret_cast<intptr_t>(anchor) + entry);
}

}  // namespace any360::sys::dispatch
