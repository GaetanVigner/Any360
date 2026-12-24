// What each thread waited for, and when: the last waits of every thread that matters to a frame, in fixed rings (no
// allocation, no lock), so that a slow frame's duration can be split by cause afterwards (gfx/slow_frames.h).
// A thread writes its own lane alone; any thread may read it. Time on a lane outside its waits is the thread running.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>

namespace any360::sys {

enum class WaitCause : uint8_t {
  kRunning,     // no wait: the thread's own work
  kIdle,        // the renderer's thread: no call queued; the command processor: no packet queued
  kFreeBatch,   // the card: every batch in flight
  kReadBack,    // the card: a resolve or an image read by the processor
  kMemExport,   // the card: shader exports read by the processor
  kPipeline,    // a pipeline or shader being made
  kPresent,     // the window's image or its refresh
  kSubmit,      // the submitting thread
  kRegister,    // the command processor on the title's own WAIT_REG_MEM
  kObject,      // the title on a kernel object
  kPacer,       // the title's zero delays, slept by the spin pacer
  kDelay,       // the title's own timed delay
  kCardStep,    // the title in the D3D runtime's GPU wait
  kFile,        // the title reading a file
  kAllocation,  // the title allocating physical memory
  kScreenshot,  // our own picture
  kReport,      // our own log lines
  kLost,        // older than what the ring holds
  kCount
};

inline int64_t WaitClock() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline int64_t WaitClock(std::chrono::steady_clock::time_point at) {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(at.time_since_epoch()).count();
}

class WaitLane {
 public:
  static constexpr uint32_t kSize = 1024;
  static constexpr uint8_t kNoTag = 0xFF;
  // Shorter waits are left in the thread's running time; the idle ones are summed (short_idle).
  static constexpr int64_t kShortest = 5000;

  // The owner thread. A wait inside another is part of the outer one: Begin returns false and End is not called.
  bool Begin(WaitCause cause, int64_t now) {
    if (open_start_.load(std::memory_order_relaxed)) return false;
    open_cause_.store(uint32_t(cause), std::memory_order_relaxed);
    open_start_.store(now, std::memory_order_release);
    return true;
  }
  // `tag`: for an idle command processor, the lane of the thread that ended it; for a wait on the card, how many
  // frames ago the awaited batch was submitted.
  void End(int64_t now, uint8_t tag = kNoTag) {
    Push(WaitCause(open_cause_.load(std::memory_order_relaxed)), open_start_.load(std::memory_order_relaxed), now, tag);
    open_start_.store(0, std::memory_order_release);
  }
  // A wait whose two times the caller already has.
  void Add(WaitCause cause, int64_t start, int64_t end, uint8_t tag = kNoTag) {
    if (!open_start_.load(std::memory_order_relaxed)) Push(cause, start, end, tag);
  }
  int64_t short_idle() const { return short_idle_.load(std::memory_order_relaxed); }

  // Reads the lane backwards in time from any thread: each Visit's interval ends at or before the start of the last.
  class Reader {
   public:
    explicit Reader(const WaitLane& lane)
        : lane_(&lane), open_(lane.open_start_.load(std::memory_order_acquire)),
          open_cause_(WaitCause(lane.open_cause_.load(std::memory_order_relaxed))),
          next_(lane.head_.load(std::memory_order_acquire)) {}

    // Calls `part(start, end, cause, tag)` over [from, to), newest first, with no hole and no overlap.
    template <class Part>
    void Visit(int64_t from, int64_t to, Part&& part) {
      int64_t t = to;
      if (open_ && open_ < t) {
        const int64_t s = std::max(open_, from);
        if (s < t) part(s, t, open_cause_, kNoTag);
        t = s;
      }
      while (next_ > 0 && t > from) {
        const Record& r = lane_->records_[(next_ - 1) % kSize];
        const int64_t start = r.start.load(std::memory_order_relaxed), end = r.end.load(std::memory_order_relaxed);
        const uint32_t info = r.info.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (lane_->head_.load(std::memory_order_relaxed) - (next_ - 1) >= kSize) {  // written over, or about to be
          part(from, t, WaitCause::kLost, kNoTag);
          return;
        }
        if (end <= from) break;
        const int64_t s = std::max(start, from), e = std::min(end, t);
        if (s < e) {
          if (e < t) part(e, t, WaitCause::kRunning, kNoTag);
          part(s, e, WaitCause(info & 0xFF), uint8_t(info >> 8));
          t = s;
        }
        if (start < from) break;  // the rest of it is for the next interval
        --next_;
      }
      if (t > from) part(from, t, WaitCause::kRunning, kNoTag);
    }

   private:
    const WaitLane* lane_;
    int64_t open_;
    WaitCause open_cause_;
    uint64_t next_;
  };

 private:
  struct Record {
    std::atomic<int64_t> start{0}, end{0};
    std::atomic<uint32_t> info{0};
  };
  void Push(WaitCause cause, int64_t start, int64_t end, uint8_t tag) {
    if (end - start < kShortest) {
      if (cause == WaitCause::kIdle && end > start) {
        short_idle_.store(short_idle_.load(std::memory_order_relaxed) + (end - start), std::memory_order_relaxed);
      }
      return;
    }
    const uint64_t head = head_.load(std::memory_order_relaxed);
    Record& r = records_[head % kSize];
    std::atomic_thread_fence(std::memory_order_release);
    r.start.store(start, std::memory_order_relaxed);
    r.end.store(end, std::memory_order_relaxed);
    r.info.store(uint32_t(cause) | uint32_t(tag) << 8, std::memory_order_relaxed);
    head_.store(head + 1, std::memory_order_release);
  }

  alignas(64) std::atomic<uint64_t> head_{0};
  std::atomic<int64_t> open_start_{0}, short_idle_{0};
  std::atomic<uint32_t> open_cause_{0};
  std::array<Record, kSize> records_{};
};

// The process's lanes: a thread takes one at its first wait and gives it back when it ends. None left: not recorded.
class WaitLanes {
 public:
  static constexpr uint32_t kLanes = 64;
  static constexpr uint8_t kNone = WaitLane::kNoTag;

  void SetOn(bool on) { on_.store(on, std::memory_order_relaxed); }
  bool on() const { return on_.load(std::memory_order_relaxed); }
  WaitLane& at(uint8_t index) { return lanes_[index]; }
  const WaitLane& at(uint8_t index) const { return lanes_[index]; }

  uint8_t Take() {
    for (uint32_t i = 0; i < kLanes; ++i) {
      bool taken = false;
      if (taken_[i].compare_exchange_strong(taken, true)) return uint8_t(i);
    }
    return kNone;
  }
  void Give(uint8_t index) {
    if (index != kNone) taken_[index].store(false);
  }

  // The thread that last gave the command processor something to do, and the command processor's own.
  void SetKicker(uint8_t index) { kicker_.store(index, std::memory_order_relaxed); }
  uint8_t kicker() const { return kicker_.load(std::memory_order_relaxed); }
  void SetProcessor(uint8_t index) { processor_.store(index, std::memory_order_relaxed); }
  uint8_t processor() const { return processor_.load(std::memory_order_relaxed); }

 private:
  std::atomic<bool> on_{false};
  std::atomic<uint8_t> kicker_{kNone}, processor_{kNone};
  std::array<std::atomic<bool>, kLanes> taken_{};
  std::array<WaitLane, kLanes> lanes_{};
};

inline constinit WaitLanes g_wait_lanes;

// The calling thread's lane in g_wait_lanes, WaitLanes::kNone when none was left.
inline uint8_t MyWaitLane() {
  struct Lease {
    uint8_t index = g_wait_lanes.Take();
    ~Lease() { g_wait_lanes.Give(index); }
  };
  static thread_local Lease lease;
  return lease.index;
}
// Null while nothing is recorded.
inline WaitLane* MyWaits() {
  if (!g_wait_lanes.on()) return nullptr;
  const uint8_t index = MyWaitLane();
  return index == WaitLanes::kNone ? nullptr : &g_wait_lanes.at(index);
}
inline void NoteKick() {
  if (g_wait_lanes.on()) g_wait_lanes.SetKicker(MyWaitLane());
}

// The calling thread waits for `cause` until the end of the scope.
class WaitScope {
 public:
  explicit WaitScope(WaitCause cause) : lane_(MyWaits()) {
    if (lane_ && !lane_->Begin(cause, WaitClock())) lane_ = nullptr;
  }
  WaitScope(WaitCause cause, uint8_t tag) : WaitScope(cause) { tag_ = tag; }
  ~WaitScope() {
    if (lane_) lane_->End(WaitClock(), tag_);
  }
  WaitScope(const WaitScope&) = delete;
  WaitScope& operator=(const WaitScope&) = delete;

 private:
  WaitLane* lane_;
  uint8_t tag_ = WaitLane::kNoTag;
};

}  // namespace any360::sys
