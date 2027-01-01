// A renderer on a thread of its own: the command processor's calls (draws, resolves, swaps, fences...) queued in
// order with the registers they read, and run by a worker thread on the target renderer. The command processor
// reads the stream while the renderer turns the previous draws into GPU work.
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "any360/gfx/command_processor.h"

namespace any360::gfx {

class AsyncRenderer : public Renderer {
 public:
  // `target` runs on the worker thread from now on (only there). `queue_bytes`: room for the calls in flight.
  AsyncRenderer(CommandProcessor& cp, Renderer& target, size_t queue_bytes = size_t(64) << 20);
  ~AsyncRenderer() override;  // runs what is queued, then stops the worker

  // Returns once the worker has run every call queued so far.
  void Drain();
  // Time the worker spent running calls (nanoseconds, summed): the renderer's thread's load.
  uint64_t busy_ns() const { return busy_ns_.load(std::memory_order_relaxed); }
  std::thread::native_handle_type worker_handle() { return worker_.native_handle(); }
  // Whether the worker spins a moment before sleeping when nothing is queued (on: the next call usually follows soon;
  // off: the core is left to other threads at once).
  void SetSpin(bool on) { spin_.store(on, std::memory_order_relaxed); }
  uint64_t queued_bytes() const { return published_.load(std::memory_order_relaxed); }  // all calls so far

  void ShaderLoaded(const Shader& shader) override;
  void Draw(const DrawCall& draw) override;
  void Copy(const uint32_t* registers) override;
  void Swap(uint32_t frontbuffer, uint32_t width, uint32_t height, const uint32_t* registers) override;
  void Flush() override;
  void WhenDone(std::function<void()> action) override;
  void WaitUntilSeen(uint32_t value) override;
  void SignalSeen(Signal signal, bool after_draws) override;
  void WhenCopied(std::function<void()> action, bool after_draws) override;
  void SignalGiven(Signal signal, bool held) override;
  void Note(const std::string& line) override { target_.Note(line); }
  void Invalidate(uint32_t base, uint32_t size) override;
  uint64_t CpuWriteMark() const override { return target_.CpuWriteMark(); }
  void CpuWritesVisible(uint64_t mark) override;
  void GammaRamp(const uint32_t* table, const uint32_t* pwl) override;
  bool CountsSamples() const override { return target_.CountsSamples(); }  // set when the target starts
  void OcclusionQuery(bool end, uint32_t address) override;
  void SetProgressListener(std::function<void()> listener) override { target_.SetProgressListener(std::move(listener)); }
  // Once what is queued has run (the worker idle), the target's.
  std::vector<uint8_t> SaveState(std::string& summary) override {
    Drain();
    return target_.SaveState(summary);
  }
  bool RestoreState(const std::vector<uint8_t>& state, std::string& summary) override {
    Drain();
    return target_.RestoreState(state, summary);
  }

 private:
  enum class Op : uint32_t { kWrap, kRegisters, kShaderLoaded, kDraw, kCopy, kSwap, kFlush, kWhenDone, kWaitUntilSeen, kSignalSeen, kWhenCopied, kSignal, kInvalidate, kGammaRamp, kQuery, kCpuWritesVisible };
  struct Header {
    Op op;
    uint32_t bytes;  // the payload's, after the header
  };
  // Room for a command of `bytes` (header included, 8-byte aligned) at the producer's position; the caller fills it
  // and calls Publish.
  uint8_t* Reserve(uint32_t bytes);
  void Publish(uint8_t* at, Op op, uint32_t payload_bytes);
  // Makes everything queued so far visible to the worker (and wakes it when it sleeps).
  void Announce();
  // Until the worker is done with `target` bytes: a short spin, then asleep until the worker frees room.
  void WaitConsumed(size_t target);
  void WakeProducer();
  // The register blocks written since the last call that reads them: CollectRuns takes them as runs (the payload's
  // bytes, 0 when none), WriteRuns writes those runs at `out` (returns their end), SendRegisters queues them alone.
  uint32_t CollectRuns();
  uint8_t* WriteRuns(uint8_t* out) const;
  void SendRegisters();
  void ApplyRuns(const uint8_t* payload, uint32_t bytes);  // the worker's: runs into its register file
  const Shader* Stable(const Shader* shader);  // a copy that stays while the worker may use it
  // Stable, first against the shader of the last draw in that stage.
  struct LastShader {
    uint64_t hash = 0;
    uint32_t type = 0;
    const Shader* stable = nullptr;
  };
  const Shader* StableLast(const Shader* shader, LastShader& last);
  LastShader last_shaders_[2];
  void Run();
  void Execute(Op op, const uint8_t* payload, uint32_t bytes);

  CommandProcessor& cp_;
  Renderer& target_;
  std::vector<uint8_t> queue_;
  size_t write_ = 0;                  // producer position (bytes)
  // A cache line each for what one thread writes and the other reads.
  alignas(64) std::atomic<size_t> published_{0};  // bytes published (monotonic)
  alignas(64) std::atomic<size_t> consumed_{0};   // bytes the worker is done with (monotonic)
  alignas(64) std::atomic<bool> worker_waiting_{false};
  alignas(64) std::atomic<size_t> room_wanted_{0};  // while the producer sleeps on room_: the consumed_ it waits for
  alignas(64) size_t produced_ = 0;  // bytes queued so far, the producer's
  size_t announced_ = 0;             // produced_ as last stored into published_ (Announce)
  static constexpr size_t kAnnounceBytes = 2048;
  size_t consumed_seen_ = 0;         // consumed_ as the producer last read it (room is checked against it first)
  std::atomic<bool> stopping_{false};
  uint64_t cpu_mark_sent_ = 0;  // the last CpuWritesVisible mark queued (the producer's)
  std::atomic<bool> spin_{true};
  std::atomic<uint64_t> busy_ns_{0};
  std::mutex mutex_;
  std::condition_variable work_, room_;
  std::thread worker_;
  std::vector<uint32_t> shadow_;  // the worker's register file
  std::unordered_map<uint64_t, std::unique_ptr<Shader>, WordHash> shaders_;  // by type and hash (the producer's)
  // The shaders Stable returned last, by their key's hash: most draws find theirs here.
  struct RecentShader {
    uint64_t key = 0;
    const Shader* shader = nullptr;
  };
  static constexpr uint32_t kRecentShadersLog2 = 5;
  std::array<RecentShader, 1u << kRecentShadersLog2> recent_shaders_{};
  // SendRegisters' runs of written blocks (first block, blocks), the most a register file can have.
  uint32_t runs_[CommandProcessor::kDirtyWords * 64][2];
  uint32_t run_count_ = 0;
};

}  // namespace any360::gfx
