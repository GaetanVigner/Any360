// The console's reservation (lwarx, ldarx, stwcx., stdcx.; PEM chapter 8): what tools/ppc_translate.py's statements
// call. A load and reserve keeps the address, a store conditional stores only when that address is its own and clears it
// whatever happens. That the memory still holds the value loaded (a compare and swap) stands for "no other processor
// has stored there": a store of the same value back, or one by the reserving thread itself, is not seen as the console
// sees it (layer/cpu/tests/isa_differences.json).
//
// The address is the host thread's, not the context's: a guest thread runs on one host thread, and a context switch
// loses the reservation on the console too. A title must have both instructions of a pair translated.
#pragma once

#include <cstdint>

namespace any360::xdk::ppc_reservation {

inline thread_local uint64_t t_reserved = 0;  // the address, and the size in bytes above it; 0: none

template <typename T>
inline T Reserve(const void* host, uint32_t address) {
  t_reserved = uint64_t(sizeof(T)) << 32 | address;
  return __atomic_load_n(static_cast<const T*>(host), __ATOMIC_RELAXED);
}

template <typename T>
inline bool StoreConditional(void* host, uint32_t address, T reserved, T value) {
  const bool held = t_reserved == (uint64_t(sizeof(T)) << 32 | address);
  t_reserved = 0;
  return held && __sync_bool_compare_and_swap(static_cast<T*>(host), reserved, value);
}

}  // namespace any360::xdk::ppc_reservation
