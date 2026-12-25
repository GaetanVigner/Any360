#include "any360/gfx/slow_frames.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <optional>

namespace any360::gfx {

using sys::WaitCause;
using sys::WaitLane;
using sys::WaitLanes;

namespace {

constexpr std::array<const char*, kFrameParts> kNames = {
    "renderer's work", "loading textures", "creating images", "creating staging buffers",
    "waiting for the card (no free batch)", "waiting for the card (read back)", "waiting for the card (memexport)",
    "making pipelines", "presenting", "waiting for the submitter", "gaps between calls",
    "command processor's work", "title's WAIT_REG_MEM",
    "title's code", "title waiting on an object", "title slept by the spin pacer", "title's own delay",
    "title waiting for the card", "title reading files", "title allocating memory",
    "our screenshot", "our report", "unknown"};
static_assert(kNames[kFrameParts - 1] != nullptr);

constexpr std::array<const char*, kCardKinds> kKindNames = {
    "other", "draws", "resolves", "sample resolves", "depth resolves", "texture copies", "write-backs", "layer copies",
    "memexports"};

// A wait of the renderer's thread or of the title's submitting one.
FramePart PartOf(WaitCause cause) {
  switch (cause) {
    case WaitCause::kFreeBatch: return FramePart::kFreeBatch;
    case WaitCause::kReadBack: return FramePart::kReadBack;
    case WaitCause::kMemExport: return FramePart::kMemExport;
    case WaitCause::kPipeline: return FramePart::kPipeline;
    case WaitCause::kPresent: return FramePart::kPresent;
    case WaitCause::kSubmit: return FramePart::kSubmit;
    case WaitCause::kRegister: return FramePart::kRegister;
    case WaitCause::kObject: return FramePart::kObject;
    case WaitCause::kPacer: return FramePart::kPacer;
    case WaitCause::kDelay: return FramePart::kDelay;
    case WaitCause::kCardStep: return FramePart::kCardStep;
    case WaitCause::kFile: return FramePart::kFile;
    case WaitCause::kAllocation: return FramePart::kAllocation;
    case WaitCause::kScreenshot: return FramePart::kScreenshot;
    case WaitCause::kReport: return FramePart::kReport;
    default: return FramePart::kUnknown;
  }
}

bool OnCard(WaitCause cause) {
  return cause == WaitCause::kFreeBatch || cause == WaitCause::kReadBack || cause == WaitCause::kMemExport;
}

struct Text {
  char* out;
  size_t size, length = 0;
  [[gnu::format(printf, 2, 3)]] void Add(const char* format, ...) {
    if (length + 1 >= size) return;
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(out + length, size - length, format, args);
    va_end(args);
    if (n > 0) length = std::min(length + size_t(n), size - 1);
  }
};

double Ms(int64_t ns) { return double(ns) / 1e6; }

}  // namespace

const char* Name(FramePart part) { return kNames[size_t(part)]; }

void SplitFrame(const WaitLanes& lanes, uint8_t renderer, int64_t from, int64_t to, int64_t short_idle, int64_t textures,
                int64_t images, int64_t staging, FrameCost& cost) {
  cost.ns = to - from;
  cost.end = to;
  cost.part = {};
  cost.awaited_ago = WaitLane::kNoTag;
  const auto add = [&](FramePart part, int64_t ns) { cost.part[size_t(part)] += ns; };
  if (renderer == WaitLanes::kNone) return add(FramePart::kUnknown, cost.ns);

  std::array<std::optional<WaitLane::Reader>, WaitLanes::kLanes> readers;
  const auto read = [&](uint8_t lane) -> WaitLane::Reader& {
    if (!readers[lane]) readers[lane].emplace(lanes.at(lane));
    return *readers[lane];
  };
  const uint8_t processor = lanes.processor();
  // The title's thread that ended the command processor's idle time: what it did meanwhile.
  const auto title = [&](int64_t start, int64_t end, uint8_t lane) {
    if (lane == WaitLanes::kNone || lane == processor || lane == renderer) return add(FramePart::kUnknown, end - start);
    read(lane).Visit(start, end, [&](int64_t s, int64_t e, WaitCause cause, uint8_t) {
      add(cause == WaitCause::kRunning ? FramePart::kTitle : PartOf(cause), e - s);
    });
  };
  int64_t running = 0, longest = 0;
  read(renderer).Visit(from, to, [&](int64_t start, int64_t end, WaitCause cause, uint8_t tag) {
    if (cause == WaitCause::kRunning) {
      running += end - start;
    } else if (cause != WaitCause::kIdle) {
      add(PartOf(cause), end - start);
      if (OnCard(cause) && end - start > longest) longest = end - start, cost.awaited_ago = tag;
    } else if (processor == renderer) {
      title(start, end, tag);
    } else if (processor == WaitLanes::kNone) {
      add(FramePart::kUnknown, end - start);
    } else {
      read(processor).Visit(start, end, [&](int64_t s, int64_t e, WaitCause what, uint8_t kicker) {
        if (what == WaitCause::kRunning) add(FramePart::kProcessor, e - s);
        else if (what == WaitCause::kIdle) title(s, e, kicker);
        else add(PartOf(what), e - s);
      });
    }
  });
  const auto take = [&](FramePart part, int64_t ns) {
    ns = std::clamp<int64_t>(ns, 0, running);
    add(part, ns), running -= ns;
  };
  take(FramePart::kGaps, short_idle);
  take(FramePart::kTextures, textures);
  take(FramePart::kImages, images);
  take(FramePart::kStaging, staging);
  add(FramePart::kRenderer, running);
}

void FrameRecorder::Close(int64_t now, CardFrames& card, const Work& work, FrameCost counts, SlowFrames& slow) {
  const uint8_t lane = sys::MyWaitLane();
  const int64_t short_idle = lane == WaitLanes::kNone ? 0 : sys::g_wait_lanes.at(lane).short_idle();
  counts.number = card.Close();
  if (last_) {
    SplitFrame(sys::g_wait_lanes, lane, last_, now, short_idle - last_short_idle_, work.textures, work.images,
               work.staging, counts);
    counts.picture = picture_ || after_picture_;
    slow.Add(counts, card);
  }
  last_ = now, last_short_idle_ = short_idle;
  after_picture_ = picture_, picture_ = false;
}

uint64_t CardFrames::Close() {
  const uint64_t closed = current_++;
  Frame& next = frames_[current_ % kFrames];
  next.number.store(0, std::memory_order_release);
  next.submitted.store(0, std::memory_order_relaxed);
  next.finished.store(0, std::memory_order_relaxed);
  next.untimed.store(0, std::memory_order_relaxed);
  next.total.store(0, std::memory_order_relaxed);
  next.upload.store(0, std::memory_order_relaxed);
  for (auto& kind : next.kind) kind.store(0, std::memory_order_relaxed);
  next.number.store(current_, std::memory_order_release);
  return closed;
}

void CardFrames::Finished(uint64_t frame, const Times* times) {
  Frame& f = frames_[frame % kFrames];
  if (f.number.load(std::memory_order_acquire) != frame) return;
  if (times) {
    f.total.fetch_add(times->total, std::memory_order_relaxed);
    f.upload.fetch_add(times->upload, std::memory_order_relaxed);
    for (size_t k = 0; k < kCardKinds; ++k) {
      if (times->kind[k]) f.kind[k].fetch_add(times->kind[k], std::memory_order_relaxed);
    }
  } else {
    f.untimed.fetch_add(1, std::memory_order_relaxed);
  }
  f.finished.fetch_add(1, std::memory_order_release);
}

CardFrames::State CardFrames::Read(uint64_t frame, Times& out) const {
  if (frame >= current_) return State::kPending;
  const Frame& f = frames_[frame % kFrames];
  if (f.number.load(std::memory_order_acquire) != frame) return State::kGone;
  if (f.finished.load(std::memory_order_acquire) != f.submitted.load(std::memory_order_relaxed)) return State::kPending;
  if (f.untimed.load(std::memory_order_relaxed)) return State::kUntimed;
  out.total = f.total.load(std::memory_order_relaxed);
  out.upload = f.upload.load(std::memory_order_relaxed);
  for (size_t k = 0; k < kCardKinds; ++k) out.kind[k] = f.kind[k].load(std::memory_order_relaxed);
  return State::kKnown;
}

void SlowFrames::Settle(const CardFrames& card) {
  // The frames before the period and those the card's ring no longer holds are passed over.
  settle_ = std::max(settle_, first_);
  if (card.current() > CardFrames::kFrames) settle_ = std::max(settle_, card.current() - CardFrames::kFrames + 1);
  for (; settle_ <= last_; ++settle_) {
    CardFrames::Times times;
    const CardFrames::State state = card.Read(settle_, times);
    if (state == CardFrames::State::kPending) return;
    if (state != CardFrames::State::kKnown) continue;
    ++card_frames_;
    card_total_ns_ += times.total;
    for (uint32_t i = 0; i < kept_; ++i) {
      FrameCost& c = costs_[i];
      if (c.number != settle_) continue;
      c.card_known = true;
      c.card_ns = times.total, c.card_upload_ns = times.upload, c.card = times.kind;
      if (c.awaited_ago != WaitLane::kNoTag && c.awaited_ago < c.number &&
          card.Read(c.number - c.awaited_ago, times) == CardFrames::State::kKnown) {
        c.awaited_card_ns = times.total;
      }
    }
  }
}

void SlowFrames::Add(const FrameCost& cost, const CardFrames& card) {
  if (!first_) first_ = cost.number;
  last_ = cost.number;
  if (cost.picture) {
    ++pictures_;
    slowest_picture_ns_ = std::max(slowest_picture_ns_, cost.ns);
  } else {
    ++frames_;
    total_ns_ += cost.ns;
    for (size_t p = 0; p < kFrameParts; ++p) totals_[p] += cost.part[p];
    if (kept_ < kKept) {
      costs_[kept_] = cost;
      order_[kept_] = uint8_t(kept_);
      Sort(kept_++);
    } else if (cost.ns > costs_[order_[kKept - 1]].ns) {
      costs_[order_[kKept - 1]] = cost;
      Sort(kKept - 1);
    }
  }
  Settle(card);
}

// The entry at `from` moved up to its rank.
void SlowFrames::Sort(uint32_t from) {
  for (; from > 0 && costs_[order_[from]].ns > costs_[order_[from - 1]].ns; --from) std::swap(order_[from], order_[from - 1]);
}

void SlowFrames::Reset() {
  frames_ = kept_ = pictures_ = 0;
  slowest_picture_ns_ = total_ns_ = 0;
  totals_ = {};
  card_frames_ = 0, card_total_ns_ = 0;
  first_ = last_ + 1;
}

SlowFrames::Verdict SlowFrames::Explain(const FrameCost& cost) const {
  Verdict v;
  if (frames_ < 2) return v;
  const int64_t others = frames_ - 1;
  v.usual_ns = (total_ns_ - cost.ns) / others;
  v.excess_ns = cost.ns - v.usual_ns;
  if (v.excess_ns * 10 < v.usual_ns) {
    v.usual = true;
    return v;
  }
  for (size_t p = 0; p < kFrameParts; ++p) {
    const int64_t excess = cost.part[p] - (totals_[p] - cost.part[p]) / others;
    if (excess > v.explained_ns) v.explained_ns = excess, v.part = FramePart(p);
  }
  // Under half of the excess: no part explains the frame alone.
  if (v.part == FramePart::kUnknown || v.explained_ns * 2 < v.excess_ns) v.part = FramePart::kUnknown, v.explained_ns = 0;
  return v;
}

size_t SlowFrames::FormatFrame(uint32_t rank, char* out, size_t size) const {
  if (!size) return 0;
  out[0] = 0;
  if (rank >= kept_) return 0;
  const FrameCost& c = Slowest(rank);
  const Verdict v = Explain(c);
  Text t{out, size};
  t.Add("Any360: slow frame %u: %.2f ms, the others %.2f ms on average; cause: ", rank + 1, Ms(c.ns), Ms(v.usual_ns));
  if (v.usual) {
    t.Add("none, as long as the others");
  } else if (v.part == FramePart::kUnknown) {
    t.Add("unknown");
  } else {
    t.Add("%s (%.2f of the %.2f ms more)", Name(v.part), Ms(v.explained_ns), Ms(v.excess_ns));
  }
  t.Add("; split:");
  std::array<uint8_t, kFrameParts> by_time;
  for (size_t p = 0; p < kFrameParts; ++p) by_time[p] = uint8_t(p);
  std::sort(by_time.begin(), by_time.end(), [&](uint8_t a, uint8_t b) {
    return c.part[a] != c.part[b] ? c.part[a] > c.part[b] : a < b;
  });
  // Parts of 10 us or more; the others together, the unknown always.
  int64_t small = 0;
  for (const uint8_t p : by_time) {
    if (FramePart(p) == FramePart::kUnknown) continue;
    if (c.part[p] >= 10000) t.Add(" %s %.2f,", kNames[p], Ms(c.part[p]));
    else small += c.part[p];
  }
  if (small) t.Add(" the rest %.2f,", Ms(small));
  t.Add(" unknown %.2f ms", Ms(c.part[size_t(FramePart::kUnknown)]));
  if (c.awaited_ago != WaitLane::kNoTag) {
    t.Add("; awaited a batch of %u frame(s) before", c.awaited_ago);
    if (c.awaited_card_ns >= 0) t.Add(" (%.2f ms on the card)", Ms(c.awaited_card_ns));
  }
  if (c.card_known) {
    t.Add("; card %.2f ms, on average %.2f:", Ms(c.card_ns), card_frames_ ? Ms(card_total_ns_ / card_frames_) : 0.0);
    for (size_t k = 0; k < kCardKinds; ++k) {
      if (c.card[k] >= 10000) t.Add(" %s %.2f,", kKindNames[k], Ms(c.card[k]));
    }
    t.Add(" uploads %.2f", Ms(c.card_upload_ns));
  } else {
    t.Add("; card: not known");
  }
  t.Add("; %u textures loaded, %u images created, %u staging buffers (%.1f MB), %u pipelines, %llu allocations, %llu file reads",
        c.uploads, c.images, c.staging, double(c.staging_bytes) / 1048576.0, c.pipelines,
        static_cast<unsigned long long>(c.allocations), static_cast<unsigned long long>(c.file_reads));
  return t.length;
}

size_t SlowFrames::FormatPeriod(char* out, size_t size) const {
  if (!size) return 0;
  out[0] = 0;
  Text t{out, size};
  const uint32_t slow = std::min(kept_, (frames_ + 99) / 100);
  if (slow) {
    std::array<uint32_t, kFrameParts> causes{};
    uint32_t usual = 0;
    for (uint32_t i = 0; i < slow; ++i) {
      const Verdict v = Explain(Slowest(i));
      if (v.usual) ++usual;
      else ++causes[size_t(v.part)];
    }
    t.Add("Any360: the slowest %u of %u frames, from %.2f ms, by cause:", slow, frames_, Ms(Slowest(slow - 1).ns));
    for (size_t p = 0; p < kFrameParts; ++p) {
      if (causes[p]) t.Add(" %s %u;", kNames[p], causes[p]);
    }
    if (usual) t.Add(" as long as the others %u;", usual);
  } else {
    t.Add("Any360: no slow frame;");
  }
  t.Add(" %u frame(s) with our screenshot, or just after one, left out", pictures_);
  if (pictures_) t.Add(", the slowest %.2f ms", Ms(slowest_picture_ns_));
  return t.length;
}

size_t SlowFrames::FormatEnds(int64_t midnight, char* out, size_t size) const {
  if (!size) return 0;
  out[0] = 0;
  std::array<uint8_t, kKept> by_end;
  uint32_t count = 0;
  while (count < kept_ && Slowest(count).ns > 2 * (total_ns_ / frames_)) by_end[count] = order_[count], ++count;
  if (!count) return 0;
  std::sort(by_end.begin(), by_end.begin() + count, [&](uint8_t a, uint8_t b) { return costs_[a].end < costs_[b].end; });
  Text t{out, size};
  t.Add("Any360: %u%s frame(s) over twice the average of %.2f ms, ended at:", count, count == kKept ? " or more" : "",
        Ms(total_ns_ / frames_));
  constexpr int64_t kDay = int64_t(86400) * 1000000000;
  for (uint32_t i = 0; i < count; ++i) {
    const FrameCost& c = costs_[by_end[i]];
    const int64_t tenths = (((c.end - midnight) % kDay + kDay) % kDay) / 100000;
    t.Add("%s %02d:%02d:%02d.%04d (%.1f ms)", i ? "," : "", int(tenths / 36000000), int(tenths / 600000 % 60),
          int(tenths / 10000 % 60), int(tenths % 10000), Ms(c.ns));
  }
  return t.length;
}

}  // namespace any360::gfx
