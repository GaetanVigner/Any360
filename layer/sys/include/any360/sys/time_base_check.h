// The time base from the processor's counter compared with the same one from the host's clock, while a title runs.
#pragma once

#include <atomic>
#include <cstdint>

#include "any360/sys/time_base.h"

namespace any360::sys {

struct TimeBaseChecked {
  uint64_t compared = 0;           // reads
  uint64_t ahead = 0, behind = 0;  // the counter's clock past the host's, before it: the most, in ticks
  uint64_t step = 0;               // ticks between two values of the host's clock
  uint64_t back = 0;               // of the counter's clock, below a value a read had given before it began
  uint64_t title_back = 0;         // the same of what the title was given
};

// A sample reads the host's clock, the counter's clock and the host's clock again, all from one origin: a count between
// the two is 0 ticks apart, so the time the reads take is not counted.
template <typename Source>
class TimeBaseCheck {
 public:
  explicit TimeBaseCheck(TimeBaseClock<Source>& counter) : counter_(counter) {}

  // The counter's rate measured; false where it is not used.
  bool Start() { return counter_.Read(), counter_.FromProcessor(); }

  // One comparison; the counter's value.
  uint64_t Sample() {
    const uint64_t seen = newest_.load(std::memory_order_acquire);
    const uint64_t before = counter_.HostTicks(), value = counter_.Read(), after = counter_.HostTicks();
    if (value > after) Raise(ahead_, value - after);
    if (value < before) Raise(behind_, before - value);
    if (value < seen) back_.fetch_add(1, std::memory_order_relaxed);
    Raise(newest_, value);
    compared_.fetch_add(1, std::memory_order_relaxed);
    return value;
  }
  // The title's own read.
  template <typename Read>
  uint64_t Title(Read&& read) {
    const uint64_t seen = title_newest_.load(std::memory_order_acquire), value = read();
    if (value < seen) title_back_.fetch_add(1, std::memory_order_relaxed);
    Raise(title_newest_, value);
    return value;
  }

  TimeBaseChecked Result() {
    const uint64_t hz = counter_.source().HostHz();
    const bool own = title_newest_.load() != 0;
    return {compared_.load(), ahead_.load(), behind_.load(), (counter_.rate() + hz - 1) / hz, back_.load(),
            own ? title_back_.load() : back_.load()};
  }

 private:
  static void Raise(std::atomic<uint64_t>& most, uint64_t value) {
    uint64_t old = most.load(std::memory_order_relaxed);
    while (old < value && !most.compare_exchange_weak(old, value, std::memory_order_acq_rel)) {
    }
  }

  TimeBaseClock<Source>& counter_;
  std::atomic<uint64_t> newest_{0}, title_newest_{0};
  std::atomic<uint64_t> compared_{0}, ahead_{0}, behind_{0}, back_{0}, title_back_{0};
};

// The title's: one read of kTimeBaseCheckEvery on each thread is compared.
inline constexpr uint32_t kTimeBaseCheckEvery = 16;
bool StartTimeBaseCheck();
uint64_t CheckedTimeBase();  // TimeBase(), compared now and then
TimeBaseChecked TimeBaseCheckResult();

}  // namespace any360::sys
