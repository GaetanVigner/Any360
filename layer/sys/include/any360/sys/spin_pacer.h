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
//   between kMinPeriod and kMaxPeriod), the next streak is predicted to end one period after the last. A cadence
//   shorter than kMinPredicted only yields.
// - A zero delay earlier than the predicted end minus a margin sleeps until that point (one sleep a call: the title
//   calls again after its check); in the last margin it yields, so the title still sees its deadline itself. The
//   margin covers the host's sleep overshoot: kMinMargin plus the largest overshoot of the recent sleeps, and
//   kShortMargin more for a cadence shorter than kShortPeriod.
// - The host can interrupt a wait for more than kStreakGap just before its deadline: the streak ends, the wait goes on.
//   - A streak that ends within kResume of the last end is the same wait: its end replaces the last one.
//   - A streak is in doubt when it starts less than kResume after the end that was due.
//   - It is also in doubt when the work before it was under a quarter of the usual, or under kLooseJitter if that is less.
//   - A streak in doubt only yields.
//   - Exception: a thread whose usual work is under 2 * kResume starts every streak in doubt. It sleeps again
//     kLooseJitter after the end that was due, if the work before this streak was at least half its usual.
// - A streak yields for its first kFirstYields, and one whose waits usually last less than kMinMargin always yields.
// - Safety: if a streak ends at the return of a sleep (no yield after it), the deadline may have passed during the
//   sleep: the margin doubles (up to kMaxMargin; halved again after kCleanEnds safe ends) and the cadence is learnt
//   again before the next sleep. A title that changes cadence to a shorter one (30 to 60 FPS) can have its first
//   wait of the new cadence held past its deadline once (by up to the old period), then the pacer stops. A streak that
//   ends before its prediction, or a period off the cadence, also clears it. Threads that yield without a cadence (a
//   job system, a lock's spin) only ever yield.
// - SpinPacers keeps one pacer for each place of the title a thread waits at: the wait for a lock says nothing of when
//   the frame limiter's ends, and is not slept to the limiter's deadline.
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

class SpinPacer {
 public:
  using Clock = std::chrono::steady_clock;
  using Duration = std::chrono::nanoseconds;
  static constexpr Duration kStreakGap = std::chrono::microseconds(50);
  static constexpr Duration kJitter = std::chrono::microseconds(250);
  static constexpr Duration kResume = 2 * kJitter;
  static constexpr Duration kMinPeriod = std::chrono::milliseconds(2), kMaxPeriod = std::chrono::milliseconds(100);
  static constexpr Duration kMinMargin = std::chrono::microseconds(500), kMaxMargin = std::chrono::milliseconds(4);
  static constexpr Duration kMinSleep = std::chrono::microseconds(200);  // shorter: yield instead
  static constexpr Duration kMinPredicted = std::chrono::milliseconds(3);
  static constexpr Duration kShortPeriod = std::chrono::milliseconds(8), kShortMargin = std::chrono::microseconds(250);
  static constexpr Duration kFirstYields = std::chrono::microseconds(50);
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

  struct Stats {
    uint64_t calls = 0, sleeps = 0, slept_ns = 0, unsafe_ends = 0, streaks = 0;
    uint64_t idle_sleeps = 0, idle_slept_ns = 0;  // the back-off's
    Stats& operator+=(const Stats& o) {
      calls += o.calls, sleeps += o.sleeps, slept_ns += o.slept_ns, unsafe_ends += o.unsafe_ends, streaks += o.streaks;
      idle_sleeps += o.idle_sleeps, idle_slept_ns += o.idle_slept_ns;
      return *this;
    }
  };

  // `idle_backoff`: long streaks without a predicted end sleep in slices (off: they yield).
  explicit SpinPacer(bool idle_backoff = false) : idle_backoff_(idle_backoff) {}
  void set_idle_backoff(bool on) { idle_backoff_ = on; }

  // A zero delay starts at `now`: how long to sleep (zero: yield).
  Duration Delay(Clock::time_point now) {
    ++stats_.calls;
    if (has_return_ && now - last_return_ > kStreakGap) EndStreak();
    // A streak (and the back-off's wait) starts again whenever the thread did anything between two zero delays (an
    // empty poll takes a few microseconds): work it found, however short, ends its idleness.
    if (!in_streak_) StartStreak(now);
    sleep_started_ = now;
    if (!predicted_) {
      const Duration waited = now - idle_start_;
      if (!idle_backoff_ || aperiodic_ends_ < kAperiodicEnds || waited < kIdleAfter) return Duration::zero();
      idle_asked_ = std::clamp(waited / kIdleShare, kMinIdleSleep, kMaxIdleSleep);
      return idle_asked_;
    }
    const Duration until = (next_end_ - margin_ - (period_ < kShortPeriod ? kShortMargin : Duration::zero())) - now;
    if (until < kMinSleep || now < yield_until_) return Duration::zero();
    sleep_asked_ = until;
    return until;
  }

  // The zero delay that started with Delay returns at `now` (after the sleep or the yield).
  void Returned(Clock::time_point now) {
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

  Duration margin() const { return margin_; }
  bool predicting() const { return predicted_; }
  bool backing_off() const { return idle_backoff_ && !predicted_ && aperiodic_ends_ >= kAperiodicEnds; }
  Duration period() const { return period_; }
  const Stats& stats() const { return stats_; }

 private:
  using Durations = std::array<Duration, 8>;
  static_assert(kPeriods == 8);
  static Duration Median(Durations values) {
    std::nth_element(values.begin(), values.begin() + kPeriods / 2, values.end());
    return values[kPeriods / 2];
  }

  void StartStreak(Clock::time_point now) {
    in_streak_ = true;
    idle_start_ = now;
    work_ = has_end_ ? now - last_end_ : Duration::zero();
    if (!predicted_) return;
    yield_until_ = now + kFirstYields;
    if (usual_wait_ < kMinMargin) {
      yield_until_ = Clock::time_point::max();
    } else if (now < due_ + kResume || work_ < std::min(usual_work_ / 4, kLooseJitter)) {
      const bool works_little = usual_work_ < 2 * kResume && work_ >= usual_work_ / 2;
      yield_until_ = works_little ? std::max(yield_until_, due_ + kLooseJitter) : Clock::time_point::max();
    }
  }

  void EndStreak() {
    if (!in_streak_) return;
    in_streak_ = false;
    ++stats_.streaks;
    const Clock::time_point end = last_return_;
    if (last_was_sleep_) {
      // Ended at a sleep's return: the deadline may have passed while it slept. More margin, the cadence again.
      ++stats_.unsafe_ends;
      clean_ends_ = 0;
      margin_floor_ = std::min(kMaxMargin, std::max(margin_, margin_floor_) * 2);
      margin_ = std::max(margin_, margin_floor_);
      count_ = 0;
      predicted_ = cadence_ = false;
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
      if (cadence_ && p <= kResume) {
        periods_[(count_ - 1) % kPeriods] += p;
      } else {
        periods_[count_ % kPeriods] = p;
        works_[count_ % kPeriods] = work_;
        waits_[count_ % kPeriods] = end - idle_start_;
        ++count_;
        due_from_ = last_end_;
      }
    }
    has_end_ = true;
    last_end_ = end;
    predicted_ = false;
    if (count_ < kPeriods) return;
    const Duration median = Median(periods_);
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
    cadence_ = loose;
    aperiodic_ends_ = loose ? 0 : std::min<uint32_t>(aperiodic_ends_ + 1, kAperiodicEnds);
    if (!in_range || median < kMinPredicted || spread > kJitter) return;
    period_ = median;
    next_end_ = end + median;
    due_ = due_from_ + median;
    usual_work_ = Median(works_);
    usual_wait_ = Median(waits_);
    predicted_ = true;
  }

  Stats stats_{};
  bool has_return_ = false, in_streak_ = false, last_was_sleep_ = false, has_end_ = false, predicted_ = false;
  bool cadence_ = false;  // the last kPeriods ends roughly periodic
  Clock::time_point last_return_{}, last_end_{}, next_end_{}, sleep_started_{}, idle_start_{};
  Clock::time_point due_from_{}, due_{};  // the end before the last wait's, the end that was due for the last wait
  Clock::time_point yield_until_{};       // this streak does not sleep before
  Duration work_{0}, usual_work_{0}, usual_wait_{0};  // before this streak; the medians of the last kPeriods waits
  Duration sleep_asked_{0}, idle_asked_{0}, period_{0}, margin_{kMinMargin}, margin_floor_{kMinMargin};
  bool idle_backoff_ = false;
  Durations periods_{}, works_{}, waits_{};
  std::array<Duration, 16> overshoots_{};
  uint32_t count_ = 0, overshoot_next_ = 0, clean_ends_ = 0, aperiodic_ends_ = 0;
};

// One thread's pacers, one a waiting place (0: a place of its own). A new place past kPlaces takes the pacer whose last
// zero delay is the oldest, with what it had learnt dropped.
class SpinPacers {
 public:
  using Clock = SpinPacer::Clock;
  using Duration = SpinPacer::Duration;
  static constexpr size_t kPlaces = 8;

  explicit SpinPacers(bool idle_backoff = false) : idle_backoff_(idle_backoff) {}
  void set_idle_backoff(bool on) { idle_backoff_ = on; }

  Duration Delay(Clock::time_point now, uint32_t place) {
    if (!current_ || current_->place != place) current_ = &Find(place);
    current_->last = now;
    current_->pacer.set_idle_backoff(idle_backoff_);
    return current_->pacer.Delay(now);
  }
  void Returned(Clock::time_point now) { current_->pacer.Returned(now); }

  // Places it has a pacer for.
  uint32_t places() const { return uint32_t(std::ranges::count(entries_, true, &Entry::used)); }
  // Over every place, the dropped ones included.
  SpinPacer::Stats stats() const {
    SpinPacer::Stats total = dropped_;
    for (const Entry& e : entries_) total += e.pacer.stats();
    return total;
  }
  const SpinPacer* at(uint32_t place) const {
    for (const Entry& e : entries_)
      if (e.used && e.place == place) return &e.pacer;
    return nullptr;
  }

 private:
  struct Entry {
    bool used = false;
    uint32_t place = 0;
    Clock::time_point last{};
    SpinPacer pacer{};
  };

  Entry& Find(uint32_t place) {
    Entry* oldest = &entries_[0];
    for (Entry& e : entries_) {
      if (e.used && e.place == place) return e;
      if (oldest->used && (!e.used || e.last < oldest->last)) oldest = &e;
    }
    dropped_ += oldest->pacer.stats();
    *oldest = Entry{true, place, {}, SpinPacer(idle_backoff_)};
    return *oldest;
  }

  bool idle_backoff_ = false;
  std::array<Entry, kPlaces> entries_{};
  Entry* current_ = nullptr;
  SpinPacer::Stats dropped_{};
};

}  // namespace any360::sys
