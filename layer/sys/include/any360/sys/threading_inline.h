// KeTlsGetValue's body in a header: any360::sys::KeTlsGetValue and a binder's inline override both run it. The
// override takes the TLS byte bound from published_tls_bytes, which the scheduler keeps at its tls_bytes().
#pragma once

#include <atomic>
#include <cstdint>

#include "guest.h"

namespace any360::sys {

// published_tls_bytes before the scheduler exists: not a multiple of 4, as every bound is.
constexpr uint32_t kTlsBytesUnpublished = 0xFFFFFFFF;
// Defined once, in scheduler.cpp.
extern std::atomic<uint32_t> published_tls_bytes;

// The KTHREAD of a PCR (its PRCB's current thread) and the TLS slots of a KTHREAD.
constexpr uint32_t kPcrCurrentThread = 0x100, kKthreadTlsSlots = 0x68;

// KeTlsGetValue against the bound `tls_bytes`.
inline uint32_t ReadTlsSlot(Guest g, uint32_t pcr, uint32_t slot, uint32_t tls_bytes) {
  if (slot * 4 > tls_bytes) return 0;
  return g.Load32(g.Load32(g.Load32(pcr + kPcrCurrentThread) + kKthreadTlsSlots) + slot * 4);
}

}  // namespace any360::sys
