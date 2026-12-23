// SpinPacer: what a thread's zero delay (Sleep(0)) does, yield or a real sleep, so that a title's spin loops do not
// spin a processor while they wait.
//
// A title that waits for its frame time loops on `while (QueryPerformanceCounter() < deadline) Sleep(0);`; a render
// thread waiting for the frame's commands loops on `while (queue empty) Sleep(0);`. On the console Sleep(0) gives the
// hardware thread to its sibling; on the host it yields, and the loop spins a processor for all of the wait (in
// Mirror's Edge at its 62 FPS cap, a few milliseconds a frame for the limiter, ~11 ms a frame for the render thread).
// Sleep(0) says nothing of when the wait ends, but such waits end at a cadence. The pacer watches one thread's zero
// delays:
//
// - A streak is a run of zero delays with less than kStreakGap between the return of one and the next call (the
//   thread does nothing else meanwhile: an empty poll takes a few microseconds). It ends at its last call's return,
//   seen at the next call after a gap.
// - When the last kPeriods streak ends are a steady cadence (each period within kJitter of their median, the median
//   between kMinPeriod and kMaxPeriod), the next streak is predicted to end one period after the last.
// - A zero delay earlier than the predicted end minus a margin sleeps until that point (one sleep a call: the title
//   calls again after its check); in the last margin it yields, so the title still sees its deadline itself. The
//   margin covers the host's sleep overshoot: kMinMargin plus the largest overshoot of the recent sleeps.
// - Safety: if a streak ends at the return of a sleep (no yield after it), the deadline may have passed during the
//   sleep: the margin doubles (up to kMaxMargin; halved again after kCleanEnds safe ends) and the cadence is learnt
//   again before the next sleep. A title that changes cadence to a shorter one (30 to 60 FPS) can have its first
//   wait of the new cadence held past its deadline once (by up to the old period), then the pacer stops. A streak that
//   ends before its prediction, or a period off the cadence, also clears it. Threads that yield without a cadence (a
//   job system, a lock's spin) only ever yield.
//
// Zero-delay pacing (set_zero_delay_pacing; it replaces the idle back-off below while on): a streak that has gone on
// for kSpinAfter and kSpinCalls zero delays sleeps a slice of what it has waited (as the back-off does), whatever the
// thread's waits look like, except:
// - a thread whose streak ends are not yet known (fewer than kPeriods periods) sleeps only past kMaxPeriod;
// - a thread whose waits end roughly at a cadence (each period within kLooseJitter and an eighth of the median) sleeps
//   only until a margin before the earliest end the cadence allows (the last end plus the median, less the periods'
//   spread and two margins), then yields, so an end at its cadence is seen at once and a frame limiter's ends stay
//   exact enough for its cadence to be predicted; once that end has passed (later than the cadence) it sleeps again.
//   Such a thread keeps its cadence through kAperiodicEnds ends in a row outside it, guarded by the widest recent
//   spread: ends within 1 ms of a 16 ms cadence leave the band every few frames, and slices then ran over the next
//   end (36.6% of the frames seen late in simulation, 1.7% with the cadence kept, 0.01% with yields only).
// An end outside those windows is seen at most a slice late. A wait that blocked (RealWait: a non-zero delay, an
// object wait that slept) ends the streak.
//
// The class takes the time from its caller (tests drive it with a simulated clock); Scheduler::Delay gives it the
// steady clock and sleeps what it says.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>

namespace any360::sys {

// A sleep of `d` as precise as the host allows (Windows: a high-resolution waitable timer a thread; elsewhere
// nanosleep). False: no precise sleep on this host (the caller yields instead). precise_sleep.cpp.
bool PreciseSleep(std::chrono::nanoseconds d);

// Waits on this thread that blocked (a non-zero delay, an object wait that slept); the zero-delay pacer's streak ends
// at the next zero delay after one.
inline thread_local uint64_t t_real_waits = 0;
inline void NoteRealWait() { ++t_real_waits; }

class SpinPacer {
 public:
  using Clock = std::chrono::steady_clock;
  using Duration = std::chrono::nanoseconds;
  static constexpr Duration kStreakGap = std::chrono::microseconds(50);
  static constexpr Duration kJitter = std::chrono::microseconds(250);
  static constexpr Duration kMinPeriod = std::chrono::milliseconds(2), kMaxPeriod = std::chrono::milliseconds(100);
  static constexpr Duration kMinMargin = std::chrono::microseconds(500), kMaxMargin = std::chrono::milliseconds(4);
  static constexpr Duration kMinSleep = std::chrono::microseconds(200);  // shorter: yield instead
  static constexpr int kPeriods = 8;
  static constexpr uint32_t kCleanEnds = 64;
  // Idle back-off: a thread whose waits have no cadence (kAperiodicEnds streak ends in a row not even roughly
  // periodic: a thread waiting for work another thread writes into memory at no steady time), in a streak that has gone on for kIdleAfter, sleeps a slice of what it has waited so far, 1/kIdleShare of
  // it within [kMinIdleSleep, kMaxIdleSleep]; a wait shorter than kIdleAfter keeps yielding. The work it waits for is
  // seen at most one slice later. Windows' high-resolution timer sleeps in 0.5 ms steps (sys_abi_bench: 50-200 us
  // asked take ~513 us, 500 us ~1 ms): a slice is 0.5-1 ms there, which kIdleAfter keeps to waits already longer.
  static constexpr Duration kIdleAfter = std::chrono::milliseconds(2);
  static constexpr Duration kMinIdleSleep = std::chrono::microseconds(100), kMaxIdleSleep = std::chrono::microseconds(500);
  static constexpr int kIdleShare = 8;
  static constexpr Duration kLooseJitter = std::chrono::milliseconds(2);
  static constexpr uint32_t kAperiodicEnds = 16;
  static constexpr Duration kSpinAfter = std::chrono::milliseconds(1);
  static constexpr uint32_t kSpinCalls = 64;

  struct Stats {
    uint64_t calls = 0, sleeps = 0, slept_ns = 0, unsafe_ends = 0, streaks = 0;
    uint64_t idle_sleeps = 0, idle_slept_ns = 0;  // the back-off's
  };

  // `idle_backoff`: long streaks without a predicted end sleep in slices (off: they yield).
  explicit SpinPacer(bool idle_backoff = false) : idle_backoff_(idle_backoff) {}
  void set_idle_backoff(bool on) { idle_backoff_ = on; }
  void set_zero_delay_pacing(bool on) { zero_delay_pacing_ = on; }
  // Zero-delay pacing's slices only after a yield that found no other thread ready (Returned's `others_ran` false):
  // each slice is preceded by such a yield, and a thread whose yields run others keeps yielding.
  void set_slice_only_idle(bool on) { slice_only_idle_ = on; }

  // A zero delay starts at `now`: how long to sleep (zero: yield).
  Duration Delay(Clock::time_point now) {
    ++stats_.calls;
    if (has_return_ && now - last_return_ > kStreakGap) EndStreak();
    // A streak (and the back-off's wait) starts again whenever the thread did anything between two zero delays (an
    // empty poll takes a few microseconds): work it found, however short, ends its idleness.
    if (!in_streak_) idle_start_ = now, streak_calls_ = 0;
    in_streak_ = true;
    ++streak_calls_;
    sleep_started_ = now;
    if (!predicted_) {
      const Duration waited = now - idle_start_;
      if (zero_delay_pacing_) {
        idle_asked_ = SpinSlice(now, waited);
        return idle_asked_;
      }
      if (!idle_backoff_ || aperiodic_ends_ < kAperiodicEnds || waited < kIdleAfter) return Duration::zero();
      idle_asked_ = std::clamp(waited / kIdleShare, kMinIdleSleep, kMaxIdleSleep);
      return idle_asked_;
    }
    const Duration until = (next_end_ - margin_) - now;
    if (until < kMinSleep) return Duration::zero();
    sleep_asked_ = until;
    return until;
  }

  // The zero delay that started with Delay returns at `now` (after the sleep or the yield).
  // `others_ran`: the yield ran another thread (ignored after a sleep).
  void Returned(Clock::time_point now, bool others_ran = false) {
    host_idle_ = idle_asked_ == Duration::zero() && sleep_asked_ == Duration::zero() && !others_ran;
    if (idle_asked_ > Duration::zero()) {
      // A back-off slice: counted apart (its end is not a predicted one: no margin or safety from it).
      ++stats_.idle_sleeps;
      stats_.idle_slept_ns += uint64_t(std::max<int64_t>(0, (now - sleep_started_).count()));
      idle_asked_ = Duration::zero();
      last_was_sleep_ = false;
    } else if (sleep_asked_ > Duration::zero()) {
      ++stats_.sleeps;
      const Duration slept = now - sleep_started_;
      stats_.slept_ns += uint64_t(std::max<int64_t>(0, slept.count()));
      const Duration over = slept - sleep_asked_;
      overshoots_[overshoot_next_++ % overshoots_.size()] = std::max(Duration::zero(), over);
      Duration worst = Duration::zero();
      for (Duration o : overshoots_) worst = std::max(worst, o);
      margin_ = std::clamp(std::max(margin_floor_, kMinMargin + worst), kMinMargin, kMaxMargin);
      last_was_sleep_ = true;
    } else {
      last_was_sleep_ = false;
    }
    sleep_asked_ = Duration::zero();
    last_return_ = now;
    has_return_ = true;
  }

  // A wait that blocked since the last zero delay: the streak ends there.
  void RealWait() {
    EndStreak();
    has_return_ = false;
  }

  Duration margin() const { return margin_; }
  bool predicting() const { return predicted_; }
  bool backing_off() const { return idle_backoff_ && !predicted_ && aperiodic_ends_ >= kAperiodicEnds; }
  Duration period() const { return period_; }
  const Stats& stats() const { return stats_; }
  bool roughly_periodic() const { return loose_; }

 private:
  Duration SpinSlice(Clock::time_point now, Duration waited) const {
    if (streak_calls_ < kSpinCalls || waited < kSpinAfter) return Duration::zero();
    if (slice_only_idle_ && !host_idle_) return Duration::zero();
    const Duration slice = std::clamp(waited / kIdleShare, kMinIdleSleep, kMaxIdleSleep);
    if (count_ < kPeriods) return waited >= kMaxPeriod ? slice : Duration::zero();
    if (loose_) {
      const Clock::time_point expected = last_end_ + loose_median_;
      const bool past = now > expected + loose_spread_;
      if (!past && now + slice + margin_ > expected - loose_spread_ - margin_) return Duration::zero();
    }
    return slice;
  }

  void EndStreak() {
    if (!in_streak_) return;
    in_streak_ = false;
    loose_ = false;
    ++stats_.streaks;
    const Clock::time_point end = last_return_;
    if (last_was_sleep_) {
      // Ended at a sleep's return: the deadline may have passed while it slept. More margin, the cadence again.
      ++stats_.unsafe_ends;
      clean_ends_ = 0;
      margin_floor_ = std::min(kMaxMargin, std::max(margin_, margin_floor_) * 2);
      margin_ = std::max(margin_, margin_floor_);
      count_ = 0;
      predicted_ = false;
      has_end_ = true;
      last_end_ = end;
      return;
    }
    // A safe end (its last zero delay yielded): after kCleanEnds of them in a row the extra margin halves again (a
    // busy moment of the host passes).
    if (++clean_ends_ >= kCleanEnds) {
      clean_ends_ = 0;
      margin_floor_ = std::max(kMinMargin, margin_floor_ / 2);
    }
    if (has_end_) {
      const Duration p = end - last_end_;
      periods_[count_ % kPeriods] = p;
      ++count_;
    }
    has_end_ = true;
    last_end_ = end;
    predicted_ = false;
    if (count_ < kPeriods) return;
    std::array<Duration, kPeriods> sorted = periods_;
    std::nth_element(sorted.begin(), sorted.begin() + kPeriods / 2, sorted.end());
    const Duration median = sorted[kPeriods / 2];
    // Roughly periodic (each period within kLooseJitter and an eighth of the median: random gaps of a few
    // milliseconds fall within a couple of milliseconds of their median now and then by chance, never within an
    // eighth of it eight times in a row): left to yield, so that the back-off's slices do not blur a cadence being
    // learnt; none for kAperiodicEnds ends in a row: a thread waiting for work at no cadence, for the back-off.
    // Predicted only within kJitter. A wider prediction (sleeping to the margin plus the periods' spread) was tried
    // for a render thread whose waits for the frame's commands end within ~1 ms of their cadence: 0.18 of a core
    // less in Mirror's Edge, but the 1% low fell from 55.9 to 33.8 FPS (its commands seen a frame late now and then;
    // docs/perf/archive/2026-11-24-idle-backoff/): a wait whose end strays is not slept.
    Duration spread{0};
    for (Duration p : periods_) spread = std::max(spread, p > median ? p - median : median - p);
    const bool in_range = median >= kMinPeriod && median <= kMaxPeriod;
    const bool loose = in_range && spread <= kLooseJitter && spread * 8 <= median;
    aperiodic_ends_ = loose ? 0 : std::min<uint32_t>(aperiodic_ends_ + 1, kAperiodicEnds);
    if (loose) loose_hold_ = kAperiodicEnds;
    else if (loose_hold_) --loose_hold_;
    loose_ = loose_hold_ > 0;
    loose_median_ = median;
    loose_spread_ = loose_ ? std::max(spread, loose_spread_ - loose_spread_ / 32) : spread;
    if (!in_range || spread > kJitter) return;
    period_ = median;
    next_end_ = end + median;
    predicted_ = true;
  }

  Stats stats_{};
  bool has_return_ = false, in_streak_ = false, last_was_sleep_ = false, has_end_ = false, predicted_ = false;
  Clock::time_point last_return_{}, last_end_{}, next_end_{}, sleep_started_{}, idle_start_{};
  Duration sleep_asked_{0}, idle_asked_{0}, period_{0}, margin_{kMinMargin}, margin_floor_{kMinMargin};
  bool idle_backoff_ = false, zero_delay_pacing_ = false, loose_ = false;
  bool slice_only_idle_ = false, host_idle_ = false;
  Duration loose_median_{0}, loose_spread_{0};
  uint32_t streak_calls_ = 0, loose_hold_ = 0;
  std::array<Duration, kPeriods> periods_{};
  std::array<Duration, 16> overshoots_{};
  uint32_t count_ = 0, overshoot_next_ = 0, clean_ends_ = 0, aperiodic_ends_ = 0;
};

}  // namespace any360::sys
