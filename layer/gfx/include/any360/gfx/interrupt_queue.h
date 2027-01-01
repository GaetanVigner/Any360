// Interrupt callbacks raised on any thread and run on one, in the order raised.
#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>

namespace any360::gfx {

// Set on a thread while it runs a signal the renderer gives back (WhenDone, WhenCopied).
inline thread_local bool in_renderer_signal = false;

struct RendererSignalScope {
  const bool before = in_renderer_signal;
  RendererSignalScope() { in_renderer_signal = true; }
  ~RendererSignalScope() { in_renderer_signal = before; }
};

template <typename Request>
class InterruptQueue {
 public:
  explicit InterruptQueue(size_t most) : most_(most) {}

  // A posted request returns once queued. While `most` are queued its raiser waits for room, except in a renderer
  // signal: the batches behind it are not held back. Another request returns once it has been served. `full(waits)` is
  // called for a posted request that finds `most` queued, before any wait.
  template <typename Full>
  void Raise(const Request& request, bool posted, Full full) {
    std::unique_lock lock(mutex_);
    if (posted && !stopping_ && requests_.size() >= most_) {
      const bool waits = !in_renderer_signal;
      full(waits);
      if (waits) done_.wait(lock, [&] { return stopping_ || requests_.size() < most_; });
    }
    if (stopping_) return;
    const uint64_t ticket = ++queued_;
    requests_.push_back(request);
    wake_.notify_all();
    if (!posted) done_.wait(lock, [&] { return stopping_ || served_ >= ticket; });
  }

  // The runner's: the next request, waited for; false once stopped. Served() after each.
  bool Take(Request& request) {
    std::unique_lock lock(mutex_);
    wake_.wait(lock, [this] { return stopping_ || !requests_.empty(); });
    if (stopping_) return false;
    request = requests_.front();
    requests_.pop_front();
    return true;
  }
  void Served() {
    std::lock_guard lock(mutex_);
    ++served_;
    done_.notify_all();
  }
  void Stop() {
    std::lock_guard lock(mutex_);
    stopping_ = true;
    wake_.notify_all();
    done_.notify_all();
  }
  size_t queued() {
    std::lock_guard lock(mutex_);
    return requests_.size();
  }

 private:
  const size_t most_;
  std::mutex mutex_;
  std::condition_variable wake_, done_;
  std::deque<Request> requests_;
  uint64_t queued_ = 0, served_ = 0;
  bool stopping_ = false;
};

}  // namespace any360::gfx
