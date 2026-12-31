// XAPI's GetProcessHeap: the process heap's handle, loaded from a global of the title (`global`), returned in r3.
// HeapAlloc and HeapFree are the title's whole heap allocator and have no replacement here.
#pragma once

#include <cstdint>

#include "xapi.h"

namespace any360::xdk {

inline bool XapiGetProcessHeap(const Memory& memory, uint32_t global, uint64_t& r3) {
  if (!IsPlainMemory(global, 4)) return false;
  r3 = detail::LoadBig32(memory.Host(global));
  return true;
}

}  // namespace any360::xdk
