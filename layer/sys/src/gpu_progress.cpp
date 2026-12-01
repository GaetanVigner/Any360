#include "any360/sys/gpu_progress.h"

#include <algorithm>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#endif

namespace any360::sys {

GpuProgressWord& GpuProgress() {
  static GpuProgressWord word;
  return word;
}

void GpuProgressWord::Wake() {
  wakes_.fetch_add(1, std::memory_order_relaxed);
#if defined(_WIN32)
  WakeByAddressAll(&word_);
#else
  syscall(SYS_futex, reinterpret_cast<uint32_t*>(&word_), FUTEX_WAKE_PRIVATE, 0x7FFFFFFF, nullptr, nullptr, 0);
#endif
}

bool GpuProgressWord::WaitChange(uint32_t seen, std::chrono::nanoseconds timeout) {
  waiters_.fetch_add(1);
  bool moved = word_.load() != seen;
  if (!moved) {
#if defined(_WIN32)
    const auto ms = std::chrono::ceil<std::chrono::milliseconds>(std::max(timeout, std::chrono::nanoseconds(1)));
    WaitOnAddress(&word_, &seen, sizeof(seen), DWORD(std::min<int64_t>(ms.count(), 0x7FFFFFFF)));
#else
    timespec limit{time_t(timeout.count() / 1000000000), long(timeout.count() % 1000000000)};
    syscall(SYS_futex, reinterpret_cast<uint32_t*>(&word_), FUTEX_WAIT_PRIVATE, seen, &limit, nullptr, 0);
#endif
    moved = word_.load() != seen;
  }
  waiters_.fetch_sub(1);
  return moved;
}

}  // namespace any360::sys
