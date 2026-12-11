// What a host's CPU write watch opens and reports at a write fault, page by page (4 KB system pages of guest
// physical memory). Two kinds of arms:
// - a span (the texture cache's: one texture's memory): the first write anywhere in it opens and reports the whole
//   span at once, since the cache takes the texture as changed whatever page was written. A texture the title
//   rewrites is then one fault a rewrite instead of one a page (a 256 KB texture: 1 instead of 64).
// - exact pages (the renderer's: copies kept in video memory, resolve destinations kept on the GPU): a write opens
//   and reports only its page, as these consumers act on the page written (a copy re-made, a resolve superseded).
// A span is opened only up to the nearest page armed exactly, so a page an exact consumer watches is never opened
// without being reported to it. Every page opened is in the range reported: a page unwatched always has a write
// queued for it, as the one-page watch had.
// Not synchronised: the host calls it under the lock that also orders its protection changes.
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>

namespace any360::gfx {

class WatchSpans {
 public:
  static constexpr uint32_t kPageShift = 12, kPage = 1u << kPageShift;

  explicit WatchSpans(uint32_t bytes);

  // Arms [begin, end) (rounded out to whole pages): pages newly armed (watched by neither kind before) are passed to
  // `protect` as runs, [run_begin, run_end) in bytes. Both return how many pages were newly armed.
  template <typename Protect>
  uint32_t ArmSpan(uint32_t begin, uint32_t end, Protect&& protect) { return Arm(begin, end, kSpan, protect); }
  template <typename Protect>
  uint32_t ArmExact(uint32_t begin, uint32_t end, Protect&& protect) { return Arm(begin, end, kExact, protect); }

  struct Opened {
    uint32_t begin = 0, end = 0;  // the pages opened, in bytes: unprotect them, report them to the span consumers
    bool exact = false;           // the written page itself goes to the exact consumers too
    bool watched = false;         // false: the page was not armed (another thread opened it, or a foreign watch)
  };
  // A CPU write to `address`: disarms and returns the range to open, within [limit_begin, limit_end) (a host whose
  // runtime caps what one fault may unwatch). A page armed by neither kind opens alone and goes to every consumer.
  Opened Write(uint32_t address, uint32_t limit_begin = 0, uint64_t limit_end = uint64_t(1) << 32);
  // A write the host reports itself over [begin, end) (a file read into memory): disarmed, every consumer told.
  void Disarm(uint32_t begin, uint32_t end);

  bool armed(uint32_t address) const { return (address >> kPageShift) < pages_ && flags_[address >> kPageShift] != 0; }
  uint32_t pages() const { return pages_; }

 private:
  static constexpr uint8_t kSpan = 1, kExact = 2;
  template <typename Protect>
  uint32_t Arm(uint32_t begin, uint32_t end, uint8_t kind, Protect& protect);

  uint32_t pages_;
  std::unique_ptr<uint8_t[]> flags_;
  std::unique_ptr<uint32_t[]> span_first_, span_end_;  // the span (in pages) that last armed each page
};

template <typename Protect>
uint32_t WatchSpans::Arm(uint32_t begin, uint32_t end, uint8_t kind, Protect& protect) {
  const uint32_t first = begin >> kPageShift;
  const uint32_t last = uint32_t(std::min<uint64_t>(pages_, (uint64_t(end) + kPage - 1) >> kPageShift));
  uint32_t run = UINT32_MAX, armed = 0;
  for (uint32_t p = first; p < last; ++p) {
    const bool fresh = flags_[p] == 0;
    flags_[p] |= kind;
    if (kind == kSpan) span_first_[p] = first, span_end_[p] = last;
    if (fresh) {
      ++armed;
      if (run == UINT32_MAX) run = p;
    } else if (run != UINT32_MAX) {
      protect(run << kPageShift, p << kPageShift);
      run = UINT32_MAX;
    }
  }
  if (run != UINT32_MAX) protect(run << kPageShift, last << kPageShift);
  return armed;
}

}  // namespace any360::gfx
