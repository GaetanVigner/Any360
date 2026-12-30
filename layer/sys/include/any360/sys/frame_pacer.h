// FramePacer: a title's frame rate limit, one wait a frame. Each frame is due one period after the frame before was; a
// frame that is late waits for nothing. Up to a quarter of a period of lateness is made up on the frames after it, so
// the rate stays exact over sleeps that overshoot; past that the next frame is due one period from now, and a long
// stall is not followed by a run of short frames.
//
// The class takes the time from its caller; WaitForFrame (frame_pacer.cpp) gives it the steady clock and waits.
#pragma once

#include <chrono>
#include <cstdint>

namespace any360::sys {

class FramePacer {
 public:
  using Clock = std::chrono::steady_clock;
  using Duration = std::chrono::nanoseconds;

  // The frame ends at `now`, at most `rate` a second: when the next may start, `now` when it may at once. A rate of 0
  // or less: no limit. A new rate counts from this frame.
  Clock::time_point Due(Clock::time_point now, int32_t rate) {
    if (rate <= 0) {
      rate_ = 0;
      return now;
    }
    const Duration period = Duration(1'000'000'000) / rate;
    if (rate != rate_) {
      rate_ = rate;
      due_ = now;
      return now;
    }
    due_ += period;
    if (due_ > now) return due_;
    if (now - due_ > period / 4) due_ = now;
    return now;
  }

 private:
  Clock::time_point due_{};
  int32_t rate_ = 0;
};

// Waits until the frame that ends now may be followed by the next at `rate` frames a second: slept until shortly before
// (PreciseSleep), then yielded. 0: returns at once. The nanoseconds waited. One title, one rate: the threads that call it
// share the frames.
int64_t WaitForFrame(int32_t rate);

}  // namespace any360::sys
