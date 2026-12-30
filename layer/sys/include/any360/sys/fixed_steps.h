// FixedSteps: how many steps of a title's fixed simulation rate to run before the next image, so that the game's time
// keeps to real time whatever the frame rate. Above the rate a frame runs no step or one; below it, several. A stall
// longer than `longest` (a load, a host that stops) is not simulated whole: the steps past it are dropped and counted.
//
// Counted from one origin, not summed: the steps never drift from real time. The caller gives the time.
#pragma once

#include <chrono>
#include <cstdint>

namespace any360::sys {

class FixedSteps {
 public:
  using Clock = std::chrono::steady_clock;
  using Duration = std::chrono::nanoseconds;

  struct Totals {
    int64_t frames = 0, steps = 0;
    int64_t caught_up = 0;             // steps run beyond a frame's first
    int64_t stalls = 0, dropped = 0;   // frames over `longest`, and the steps they dropped
    int32_t most = 0;                  // the most steps one frame ran
  };

  // `rate`: simulation steps a second. `longest`: the most real time one frame may simulate, at least one step.
  explicit FixedSteps(int32_t rate, Duration longest = std::chrono::milliseconds(250)) : FixedSteps(rate, 1, longest) {}

  // `steps` in `seconds`, for a rate that is not a whole number a second: 60000 in 1001 for 59.94.
  FixedSteps(int32_t steps, int32_t seconds, Duration longest = std::chrono::milliseconds(250))
      : rate_(steps > 0 ? steps : 1),
        period_((seconds > 0 ? seconds : 1) * kSecond),
        cap_(longest.count() > 0 ? longest.count() / period_ * rate_ + longest.count() % period_ * rate_ / period_ : 0) {
    if (cap_ < 1) cap_ = 1;
  }

  // The steps to run now. The first call after the start or Restart: one.
  int32_t Due(Clock::time_point now) {
    ++totals_.frames;
    dropped_ = 0;
    if (!started_) {
      started_ = true, origin_ = now, done_ = 0;
      return Ran(1);
    }
    const int64_t elapsed = std::chrono::duration_cast<Duration>(now - origin_).count();
    // Whole periods apart, so that the product stays exact over any run.
    const int64_t due = elapsed <= 0 ? 0 : elapsed / period_ * rate_ + elapsed % period_ * rate_ / period_;
    int64_t steps = due - done_;
    if (steps <= 0) return Ran(0);
    if (steps > cap_) {
      dropped_ = steps - cap_;
      done_ += dropped_;
      ++totals_.stalls, totals_.dropped += dropped_;
      steps = cap_;
    }
    done_ += steps;
    return Ran(int32_t(steps));
  }

  // The time until the next call is not the game's: a load, a pause, a video.
  void Restart() { started_ = false; }

  // The real time the last Due dropped (0: none), for the title's log.
  Duration LastDropped() const { return Duration(dropped_ / rate_ * period_ + dropped_ % rate_ * period_ / rate_); }
  const Totals& totals() const { return totals_; }

 private:
  static constexpr int64_t kSecond = 1'000'000'000;

  int32_t Ran(int32_t steps) {
    totals_.steps += steps;
    if (steps > 1) totals_.caught_up += steps - 1;
    if (steps > totals_.most) totals_.most = steps;
    return steps;
  }

  int64_t rate_, period_, cap_, done_ = 0, dropped_ = 0;
  Clock::time_point origin_{};
  bool started_ = false;
  Totals totals_;
};

}  // namespace any360::sys
