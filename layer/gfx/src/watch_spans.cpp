#include "any360/gfx/watch_spans.h"

namespace any360::gfx {

WatchSpans::WatchSpans(uint32_t bytes)
    : pages_(uint32_t((uint64_t(bytes) + kPage - 1) >> kPageShift)),
      flags_(new uint8_t[pages_]()),
      span_first_(new uint32_t[pages_]()),
      span_end_(new uint32_t[pages_]()) {}

WatchSpans::Opened WatchSpans::Write(uint32_t address, uint32_t limit_begin, uint64_t limit_end) {
  const uint32_t p = address >> kPageShift;
  Opened o;
  o.begin = p << kPageShift, o.end = o.begin + kPage, o.exact = true;
  if (p >= pages_ || flags_[p] == 0) return o;
  o.watched = true;
  const uint8_t f = flags_[p];
  o.exact = (f & kExact) != 0;
  flags_[p] = 0;
  if (!(f & kSpan)) return o;
  // The span that armed the page, within the limits, and only up to the nearest pages armed exactly.
  const uint32_t first = std::max(span_first_[p], limit_begin >> kPageShift);
  const uint32_t end = uint32_t(std::min<uint64_t>({span_end_[p], (limit_end + kPage - 1) >> kPageShift, pages_}));
  uint32_t lo = p, hi = p + 1;
  while (lo > first && !(flags_[lo - 1] & kExact)) flags_[--lo] = 0;
  while (hi < end && !(flags_[hi] & kExact)) flags_[hi++] = 0;
  o.begin = lo << kPageShift, o.end = hi << kPageShift;
  return o;
}

void WatchSpans::Disarm(uint32_t begin, uint32_t end) {
  const uint32_t last = uint32_t(std::min<uint64_t>(pages_, (uint64_t(end) + kPage - 1) >> kPageShift));
  for (uint32_t p = begin >> kPageShift; p < last; ++p) flags_[p] = 0;
}

}  // namespace any360::gfx
