// The GPU's progress as the CPU can see it: a word the command processor moves at every write a title may poll (a
// fence, the read pointer written back, an interrupt). A thread can wait for it to move with a time-out. Moving it is
// one atomic increment; the waiting threads are woken only when some are counted waiting (no system call otherwise).
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace any360::sys {

class GpuProgressWord {
 public:
  uint32_t value() const { return word_.load(std::memory_order_acquire); }
  void Bump() {
    word_.fetch_add(1);
    if (waiters_.load()) Wake();
  }
  // Until the word is no longer `seen`, at most `timeout` (rounded up to the host's wait unit): whether it moved.
  bool WaitChange(uint32_t seen, std::chrono::nanoseconds timeout);
  uint64_t wakes() const { return wakes_.load(std::memory_order_relaxed); }  // times waiters were woken

 private:
  void Wake();
  std::atomic<uint32_t> word_{0}, waiters_{0};
  std::atomic<uint64_t> wakes_{0};
};

GpuProgressWord& GpuProgress();

}  // namespace any360::sys
