// NtQuerySemaphore and NtQueryMutant over the object manager's dispatcher objects: (handle, information out), as the
// Xbox kernel declares them. STATUS_INVALID_HANDLE for no open handle, STATUS_OBJECT_TYPE_MISMATCH for another
// object; nothing is written then.
#pragma once

#include <cstdint>

#include "guest.h"

namespace any360::sys {

// SEMAPHORE_BASIC_INFORMATION: current count, maximum count (32 bits each).
uint32_t NtQuerySemaphore(Guest g, uint32_t handle, uint32_t information);
// MUTANT_BASIC_INFORMATION: current count (32 bits), owned by the calling thread, abandoned (a byte each).
// `thread` is the current KTHREAD.
uint32_t NtQueryMutant(Guest g, uint32_t handle, uint32_t information, uint32_t thread);

}  // namespace any360::sys
