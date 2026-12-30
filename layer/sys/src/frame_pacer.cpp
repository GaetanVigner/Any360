#include "any360/sys/frame_pacer.h"

#include <atomic>
#include <mutex>
#include <thread>

#include "any360/sys/spin_pacer.h"
#include "any360/sys/wait_lanes.h"

namespace any360::sys {
namespace {
// The end of the wait is yielded: PreciseSleep comes back up to about a millisecond late.
constexpr std::chrono::nanoseconds kYielded = std::chrono::microseconds(1000);
constexpr std::chrono::nanoseconds kShortestSleep = std::chrono::microseconds(200);

std::mutex g_mutex;
FramePacer g_pacer;
std::atomic<bool> g_limited{false};
}  // namespace

int64_t WaitForFrame(int32_t rate) {
  if (rate <= 0 && !g_limited.load(std::memory_order_relaxed)) return 0;
  const auto start = FramePacer::Clock::now();
  FramePacer::Clock::time_point due;
  {
    std::lock_guard lock(g_mutex);
    due = g_pacer.Due(start, rate);
    g_limited.store(rate > 0, std::memory_order_relaxed);
  }
  if (due <= start) return 0;
  const WaitScope waits(WaitCause::kDelay);
  const std::chrono::nanoseconds sleep = due - start - kYielded;
  if (sleep >= kShortestSleep) PreciseSleep(sleep);
  auto now = FramePacer::Clock::now();
  while (now < due) {
    std::this_thread::yield();
    now = FramePacer::Clock::now();
  }
  return std::chrono::duration_cast<std::chrono::nanoseconds>(now - start).count();
}

}  // namespace any360::sys
