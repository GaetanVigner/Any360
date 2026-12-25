// Where the slowest frames of a report's period went: each frame's duration split by cause from the threads' waits
// (sys/wait_lanes.h), the card's time for the batches that frame submitted, and the one cause that explains its excess
// over the period's other frames, or "unknown". Fixed storage, no allocation, no Vulkan; gfx_slow_frames_tests.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "any360/sys/wait_lanes.h"

namespace any360::gfx {

// The parts of a frame, as the renderer's thread lived it. They add up to its duration.
enum class FramePart : uint8_t {
  kRenderer, kTextures, kImages, kStaging,                 // the renderer's thread at work
  kFreeBatch, kReadBack, kMemExport,                       // it waits for the card
  kPipeline, kPresent, kSubmit, kGaps,                     // its other waits; idle gaps under WaitLane::kShortest
  kProcessor, kRegister,                                   // it is idle: the command processor works, or waits
  kTitle, kObject, kPacer, kDelay, kCardStep, kFile, kAllocation,  // both are idle: the title's submitting thread
  kScreenshot, kReport,                                    // our own tests and log
  kUnknown,
  kCount
};
constexpr size_t kFrameParts = size_t(FramePart::kCount);
const char* Name(FramePart part);

constexpr size_t kCardKinds = 9;  // vk::GpuKind

struct FrameCost {
  uint64_t number = 0;  // the card's frame (CardFrames)
  int64_t ns = 0;
  int64_t end = 0;  // sys::WaitClock
  std::array<int64_t, kFrameParts> part{};
  bool picture = false;  // a screenshot or a burst frame was taken in it or in the frame before (the card then drained)
  uint32_t uploads = 0, images = 0, staging = 0, pipelines = 0;
  uint64_t staging_bytes = 0, allocations = 0, file_reads = 0;
  // The longest wait on the card: for a batch submitted this many frames before (WaitLane::kNoTag: none, or untold).
  uint8_t awaited_ago = sys::WaitLane::kNoTag;
  bool card_known = false;
  int64_t card_ns = 0, card_upload_ns = 0, awaited_card_ns = -1;
  std::array<int64_t, kCardKinds> card{};
};

// Splits [from, to) as the thread of lane `renderer` lived it into `cost`. `short_idle`: its idle gaps too short to be
// recorded, over the interval; textures, images, staging: work of its own already timed.
void SplitFrame(const sys::WaitLanes& lanes, uint8_t renderer, int64_t from, int64_t to, int64_t short_idle,
                int64_t textures, int64_t images, int64_t staging, FrameCost& cost);

// The card's time by frame. A batch counts in the frame that submitted it, however late it ends.
class CardFrames {
 public:
  static constexpr uint32_t kFrames = 64;
  struct Times {
    int64_t total = 0, upload = 0;
    std::array<int64_t, kCardKinds> kind{};
  };
  CardFrames() { frames_[current_ % kFrames].number.store(current_, std::memory_order_relaxed); }

  // The renderer's thread: the frame being made; a batch submitted in it (before the card can end it); its end.
  uint64_t current() const { return current_; }
  uint64_t Submitted() {
    frames_[current_ % kFrames].submitted.fetch_add(1, std::memory_order_relaxed);
    return current_;
  }
  uint64_t Close();
  // The completion thread: a batch of `frame` has run; null: not timed.
  void Finished(uint64_t frame, const Times* times);

  enum class State { kPending, kKnown, kUntimed, kGone };
  State Read(uint64_t frame, Times& out) const;

 private:
  struct Frame {
    std::atomic<uint64_t> number{0};
    std::atomic<uint32_t> submitted{0}, finished{0}, untimed{0};
    std::atomic<int64_t> total{0}, upload{0};
    std::array<std::atomic<int64_t>, kCardKinds> kind{};
  };
  uint64_t current_ = 1;
  std::array<Frame, kFrames> frames_{};
};

// A period's frames: their averages, and the slowest kept whole. One thread.
class SlowFrames {
 public:
  static constexpr uint32_t kKept = 32;

  // A frame that has just ended; the card's times of the frames before are taken as they come in.
  void Add(const FrameCost& cost, const CardFrames& card);
  // The next period.
  void Reset();

  uint32_t frames() const { return frames_; }
  uint32_t pictures() const { return pictures_; }
  // Frames kept, and the one at `rank` (0: the slowest). Screenshot frames are counted apart, never kept.
  uint32_t kept() const { return kept_; }
  const FrameCost& Slowest(uint32_t rank) const { return costs_[order_[rank]]; }

  struct Verdict {
    FramePart part = FramePart::kUnknown;
    bool usual = false;        // no longer than the others: nothing to explain
    int64_t usual_ns = 0;      // the average of the period's other frames
    int64_t excess_ns = 0;     // over it
    int64_t explained_ns = 0;  // by `part`
  };
  Verdict Explain(const FrameCost& cost) const;

  // The text for the frame at `rank`, and for the slowest 1% together. Written into `out`, cut to `size`; its length.
  size_t FormatFrame(uint32_t rank, char* out, size_t size) const;
  size_t FormatPeriod(char* out, size_t size) const;
  // The kept frames over twice the period's average, in the order they ended, each with the time of day it ended at.
  // `midnight`: the day's start on sys::WaitClock. Empty when there is none.
  size_t FormatEnds(int64_t midnight, char* out, size_t size) const;

 private:
  void Settle(const CardFrames& card);
  void Sort(uint32_t from);

  uint32_t frames_ = 0, kept_ = 0, pictures_ = 0;
  int64_t slowest_picture_ns_ = 0, total_ns_ = 0;
  std::array<int64_t, kFrameParts> totals_{};
  uint32_t card_frames_ = 0;
  int64_t card_total_ns_ = 0;
  uint64_t first_ = 0, last_ = 0, settle_ = 1;  // frame numbers: the period's, the next whose card times are awaited
  std::array<FrameCost, kKept> costs_{};
  std::array<uint8_t, kKept> order_{};
};

// Splits each frame into `slow` as it ends, on the renderer's thread, which calls it once a frame.
class FrameRecorder {
 public:
  // The renderer's own work since the last frame, already timed.
  struct Work {
    int64_t textures = 0, images = 0, staging = 0;
  };
  // A screenshot is taken in the frame being made: it and the next are counted apart.
  void Picture() { picture_ = true; }
  // The frame ends at `now` (sys::WaitClock). `counts`: its counters. The first call only starts the next frame.
  void Close(int64_t now, CardFrames& card, const Work& work, FrameCost counts, SlowFrames& slow);

 private:
  int64_t last_ = 0, last_short_idle_ = 0;
  bool picture_ = false, after_picture_ = false;
};

}  // namespace any360::gfx
