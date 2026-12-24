// The xdk scene's title code: the statically linked library functions that 4-7 of the ported titles contain and
// any360::xdk replaces (the CRT's memory, string, wide-string and double functions, XAPI's last error and XMemCpy /
// XMemSet, D3D's resource counts, types, format blocks and texture sizes), called each frame on guest memory the way
// a title's replaced function is. Each group runs twice: the natives on one half of a scratch block (timed as one
// batch under one clock pair), then the reference models (any360::xdk::reference, the titles' code as it reads) on
// the other half, laid out the same; the answers and the two halves' bytes are compared.
#pragma once

#include <cstdint>
#include <string>

#include "any360/sys/guest.h"

namespace any360::bench {

class XdkCalls {
 public:
  enum Group : uint32_t { kMemory, kXMem, kStrings, kWide, kDoubles, kLastError, kRefCounts, kResources, kGroupCount };
  static const char* const kGroupNames[kGroupCount];
  struct Stats {
    uint64_t calls[kGroupCount] = {}, ns[kGroupCount] = {}, bytes[kGroupCount] = {}, allocations[kGroupCount] = {};
    uint64_t frames = 0, checks = 0, wrong = 0, declined = 0, check_ns = 0;
    std::string first_wrong;  // the first check that failed, with the frame, then the other checks that failed
  };

  static constexpr uint32_t kScratchBytes = 0x40000;
  // `scratch`: kScratchBytes of guest memory the title gives. Both halves filled the same.
  bool Setup(sys::Guest g, uint32_t scratch);
  // One frame's calls, natives then reference, each answer and both halves compared.
  void Frame(sys::Guest g, uint32_t frame);

  const Stats& stats() const { return stats_; }

 private:
  void Check(bool ok, const char* what);

  uint32_t s_ = 0;
  uint32_t frame_ = 0;
  Stats stats_;
};

}  // namespace any360::bench
