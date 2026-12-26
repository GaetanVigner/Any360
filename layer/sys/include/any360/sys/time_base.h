// The guest's time base: the 64-bit counter `mftb` reads, from one clock for the whole title.
// mftb, QueryPerformanceCounter and KeQueryPerformanceFrequency are its count and its rate. KeQueryInterruptTime,
// GetTickCount and KeTimeStampBundle's two counts (variables.h) come from the host's clock, or from the time base where
// it reads the processor's counter.
//
// Two ways, chosen before the first read (UseProcessorTimeBase; the first without it):
//   - the host's clock at every read, scaled: the values and the origin of the runtime's guest clock once it is given
//     (AdoptGuestClock);
//   - the processor's counter, from an origin of its own (0 when the layer starts).
//
// For the second TimeBaseClock reads the counter and scales it with one multiplication (the high half of a 64 x 64-bit
// product). The counter's own rate is measured against the host's clock, and measured again as the title runs: the
// clock is a chain of segments of at most a second, each a start (cycles, ticks) and a scale. The first read past a
// segment's end starts the next one, at or after the last value the old one could give, with the scale that meets the
// host's clock at its own end. So:
//   - the count never goes back, on one thread or from one to another;
//   - it stays with the host's clock, for hours as for seconds;
//   - a counter that restarted or leapt (a computer that slept) falls outside the segment, and the next one starts
//     from the host's clock, at most a millisecond after it.
// Where the processor's counter cannot be trusted (Steady() below, asked once) every read takes the host's clock.
// `processor` false: the count never comes from it.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#endif

namespace any360::sys {

// The time base's rate, in hertz: the default, and the one some titles' own code divides a difference of mftb by.
inline constexpr uint64_t kTimeBaseHz = 50'000'000;
inline constexpr uint64_t kTimeBaseHzInTitles = 49'875'000;

namespace time_base {

inline uint64_t MultiplyHigh(uint64_t a, uint64_t b) { return uint64_t(static_cast<unsigned __int128>(a) * b >> 64); }

// n / d as a 64-bit binary fraction, rounded down; n < d < 2^63.
constexpr uint64_t Fraction(uint64_t n, uint64_t d) {
  uint64_t q = 0;
  for (int i = 0; i < 64; ++i) {
    n <<= 1, q <<= 1;
    if (n >= d) n -= d, q |= 1;
  }
  return q;
}

// `count` units of a clock of `hz`, in ticks of one of `rate`, rounded down.
constexpr uint64_t ToTicks(uint64_t count, uint64_t hz, uint64_t rate) {
  return count / hz * rate + count % hz * rate / hz;
}

// `count` units of a clock of `hz`, in 100-ns units, rounded down.
constexpr uint64_t HundredNanoseconds(uint64_t count, uint64_t hz) {
  return hz == 10'000'000 ? count : ToTicks(count, hz, 10'000'000);
}

// The host's two clocks.
struct HostSource {
  // The processor's counter, read after every load before it.
  static uint64_t Cycles() {
#if defined(__x86_64__) || defined(_M_X64)
    unsigned processor;
    return __rdtscp(&processor);
#else
    return 0;
#endif
  }
  // The host's monotonic clock (QueryPerformanceCounter, CLOCK_MONOTONIC) and its rate.
  static uint64_t Host();
  static uint64_t HostHz();
  // Whether the processor's counter runs at one rate, the same on every core, and the host uses it itself.
  static bool Steady();
};

}  // namespace time_base

// `Source`: Cycles, Host, HostHz, Steady, as time_base::HostSource.
template <typename Source>
class TimeBaseClock {
 public:
  static constexpr uint64_t kCoreSkew = 100'000;  // cycles two cores' counters may be read apart

  explicit TimeBaseClock(Source source = {}, uint64_t rate = kTimeBaseHz, bool processor = true)
      : source_(source), hz_(rate), processor_(processor) {
    current_.store(&ring_[0], std::memory_order_relaxed);
    boot_ = last_ = Take();
  }
  TimeBaseClock(const TimeBaseClock&) = delete;
  TimeBaseClock& operator=(const TimeBaseClock&) = delete;

  uint64_t Read() {
    const Segment* const s = current_.load(std::memory_order_acquire);
    if (!s) return ReadHost();
    const uint64_t past = source_.Cycles() - s->cycles.load(std::memory_order_relaxed);
    if (past < s->span.load(std::memory_order_relaxed)) [[likely]] return At(*s, past);
    return ReadSlow();
  }

  // The rate of the clock, before its first read; false after it.
  bool SetRate(uint64_t rate) {
    std::lock_guard lock(mutex_);
    if (mode_.load(std::memory_order_relaxed) != Mode::kUnknown) return rate == hz_;
    hz_ = rate;
    return true;
  }
  // Whether the processor's counter may be used, before the first read; false after it.
  bool SetProcessor(bool processor) {
    std::lock_guard lock(mutex_);
    if (mode_.load(std::memory_order_relaxed) != Mode::kUnknown) return processor == processor_;
    processor_ = processor;
    return true;
  }

  // Before the first read, on the host's clock: goes on from `clock`, a guest clock that is the host's times
  // `numerator` / `denominator` from an origin of its own. A whole ratio at this clock's rate: its values computed here
  // from now on; else `clock` itself is read.
  enum class Adopted { kTooLate, kComputed, kCalled };
  Adopted Adopt(uint64_t (*clock)(), uint64_t numerator, uint64_t denominator) {
    std::lock_guard lock(mutex_);
    if (mode_.load(std::memory_order_relaxed) != Mode::kUnknown || processor_) return Adopted::kTooLate;
    BeginHost();
    Pair first, second;
    if (denominator == 1 && numerator == times_ && times_ && At(clock, first) && At(clock, second) &&
        second.value - first.value == (second.host - first.host) * times_) {
      host_boot_ = first.host, origin_ = first.value;
    } else {
      times_ = 0, outside_ = clock;
    }
    Publish();
    return outside_ ? Adopted::kCalled : Adopted::kComputed;
  }

  // Whether the processor's counter is used (known after the first read).
  bool FromProcessor() const { return mode_.load(std::memory_order_acquire) == Mode::kProcessor; }
  // Segments started, and those started because the counter had jumped.
  uint64_t segments() const { return segments_.load(std::memory_order_relaxed); }
  uint64_t jumps() const { return jumps_.load(std::memory_order_relaxed); }
  // The time base as the host's clock has it now, at the same origin.
  uint64_t HostTicks() { return Ticks(source_.Host()); }

  Source& source() { return source_; }
  uint64_t rate() const { return hz_; }

 private:
  // In ticks:
  uint64_t Window() const { return hz_; }           // the longest segment: 1 s
  uint64_t First() const { return hz_ / 500; }      // the least the first rate is measured over: 2 ms
  uint64_t Jump() const { return hz_ / 10'000; }    // a counter off its rate by 0.1% and 100 us has jumped
  uint64_t Late() const { return hz_ / 1000; }      // the most a value was ever ahead of the host's clock: 1 ms

  enum class Mode : uint32_t { kUnknown, kProcessor, kHost };
  struct Segment {
    std::atomic<uint64_t> cycles{0}, span{0}, ticks{0}, scale{0};
  };
  struct Sample {
    uint64_t cycles = 0, host = 0;
  };
  struct Pair {
    uint64_t host = 0, value = 0;
  };
  // A reader keeps a segment for the time of a multiplication: 256 segments are at least seconds of reads.
  static constexpr size_t kRing = 256;

  static uint64_t At(const Segment& s, uint64_t past) {
    return s.ticks.load(std::memory_order_relaxed) +
           time_base::MultiplyHigh(past, s.scale.load(std::memory_order_relaxed));
  }

  // Both clocks at one moment: the closest pair of counter reads around a read of the host's clock.
  Sample Take() {
    Sample best;
    uint64_t gap = ~uint64_t(0);
    for (int i = 0; i < 5; ++i) {
      const uint64_t before = source_.Cycles(), host = source_.Host(), after = source_.Cycles();
      if (after - before < gap) gap = after - before, best = {before + gap / 2, host};
    }
    return best;
  }

  // `clock`'s value at a count of the host's clock: a read of it between two equal ones of the host's.
  bool At(uint64_t (*clock)(), Pair& out) {
    for (int i = 0; i < 10'000; ++i) {
      const uint64_t before = source_.Host(), value = clock();
      if (source_.Host() == before) return out = {before, value}, true;
    }
    return false;
  }

  // Under the mutex: the host's clock from here on, from the clock's own origin.
  void BeginHost() {
    host_boot_ = boot_.host, origin_ = 0;
    times_ = hz_ % source_.HostHz() == 0 ? hz_ / source_.HostHz() : 0;
  }
  void Publish() {
    current_.store(nullptr, std::memory_order_release);
    mode_.store(Mode::kHost, std::memory_order_release);
  }
  uint64_t ReadHost() {
    if (outside_) return outside_();
    const uint64_t host = source_.Host(), past = host > host_boot_ ? host - host_boot_ : 0;
    return origin_ + (times_ ? past * times_ : time_base::ToTicks(past, source_.HostHz(), hz_));
  }

  uint64_t Ticks(uint64_t host) const {
    return host > boot_.host ? time_base::ToTicks(host - boot_.host, source_.HostHz(), hz_) : 0;
  }

  [[gnu::noinline, gnu::cold]] uint64_t ReadSlow() {
    if (mode_.load(std::memory_order_acquire) == Mode::kHost) return ReadHost();
    std::lock_guard lock(mutex_);
    if (mode_.load(std::memory_order_relaxed) == Mode::kUnknown) {
      if (!processor_ || !source_.Steady() || !Measure()) {
        BeginHost(), Publish();
        return ReadHost();
      }
      mode_.store(Mode::kProcessor, std::memory_order_release);
      return Start(0, 0);
    }
    if (mode_.load(std::memory_order_relaxed) == Mode::kHost) return ReadHost();
    const Segment& s = *current_.load(std::memory_order_relaxed);
    const uint64_t begin = s.cycles.load(std::memory_order_relaxed), span = s.span.load(std::memory_order_relaxed);
    const uint64_t now = source_.Cycles();
    if (now - begin < span) return At(s, now - begin);
    if (begin - now < kCoreSkew) return s.ticks.load(std::memory_order_relaxed);
    const uint64_t end = At(s, span);
    return Start(end, end - s.ticks.load(std::memory_order_relaxed));
  }

  // The counter's rate from the start of the clock to now; false for one that no rate fits.
  bool Measure() {
    Sample now = Take();
    while (Ticks(now.host) < First()) now = Take();
    const uint64_t cycles = now.cycles - boot_.cycles, ticks = Ticks(now.host);
    if (cycles >> 62 || ticks >= cycles) return false;
    anchor_ = boot_;
    rate_ = time_base::Fraction(ticks, cycles);
    return rate_ != 0;
  }

  // The next segment, from `least`, the end of the one before (`before` ticks long; 0: none), or the host's clock,
  // whichever is later. A counter that jumped by more than that segment gave no value in it since: what it gave is no
  // later than the host's clock and Late().
  uint64_t Start(uint64_t least, uint64_t before) {
    const Sample now = Take();
    const uint64_t host = Ticks(now.host), cycles = now.cycles - last_.cycles, ticks = host - Ticks(last_.host);
    const uint64_t expected = time_base::MultiplyHigh(cycles, rate_);
    const uint64_t off = expected > ticks ? expected - ticks : ticks - expected;
    if (before && off > Jump() && off > ticks / 1000) {
      jumps_.fetch_add(1, std::memory_order_relaxed);
      anchor_ = now;
      if (off >= before && least > host + Late()) least = host + Late();
    } else if (const uint64_t all = now.cycles - anchor_.cycles, passed = host - Ticks(anchor_.host);
               passed >= First() && passed < all && !(all >> 62)) {
      rate_ = time_base::Fraction(passed, all);
    }
    last_ = now;
    const uint64_t from = host > least ? host : least;
    const uint64_t length = host < First() ? First() : host < Window() ? host : Window();
    const uint64_t span = uint64_t(double(length) * 0x1p64 / double(rate_));
    const uint64_t most = rate_ + (rate_ >> 10), fewest = rate_ - (rate_ >> 10);
    const uint64_t ahead = from - host;
    uint64_t scale = ahead < length ? time_base::Fraction(length - ahead, span) : fewest;
    scale = scale > most ? most : scale < fewest ? fewest : scale;
    Segment& next = ring_[(segments_.fetch_add(1, std::memory_order_relaxed) + 1) % kRing];
    next.cycles.store(now.cycles, std::memory_order_relaxed);
    next.span.store(span, std::memory_order_relaxed);
    next.ticks.store(from, std::memory_order_relaxed);
    next.scale.store(scale, std::memory_order_relaxed);
    current_.store(&next, std::memory_order_release);
    return from;
  }

  Source source_;
  uint64_t hz_;
  std::atomic<const Segment*> current_{nullptr};  // null: the host's clock
  // The host's clock: the count at `host_boot_` and the ticks a unit (0: not whole), or the clock called instead.
  uint64_t host_boot_ = 0, origin_ = 0, times_ = 0;
  uint64_t (*outside_)() = nullptr;
  bool processor_;
  std::atomic<Mode> mode_{Mode::kUnknown};
  std::atomic<uint64_t> segments_{0}, jumps_{0};
  std::mutex mutex_;
  Sample boot_, last_, anchor_;
  uint64_t rate_ = 0;  // ticks a cycle, a 64-bit fraction
  Segment ring_[kRing];
};

// The title's time base now.
uint64_t TimeBase();
// Its rate, KeQueryPerformanceFrequency's answer.
uint64_t TimeBaseHz();
// The processor's counter for the title's clocks, set at the start: false once a clock of the title has been read.
bool UseProcessorTimeBase();
namespace time_base {
extern constinit bool g_processor_asked;
}
inline bool ProcessorTimeBaseAsked() { return time_base::g_processor_asked; }
// Without it, at the start: the time base goes on as `clock` counts (see TimeBaseClock::Adopt).
TimeBaseClock<time_base::HostSource>::Adopted AdoptGuestClock(uint64_t (*clock)(), uint64_t numerator, uint64_t denominator);
// The rate, one of the two above, set at the start: false for another, or once a clock of the title has been read.
bool SetTimeBaseHz(uint64_t rate);
// Whether it comes from the processor's counter; the host's clock otherwise.
bool TimeBaseFromProcessor();

}  // namespace any360::sys
