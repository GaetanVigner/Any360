// A scene's call figures: a clock pair and the calling thread's allocations around a batch of calls, and the tables of
// them a report prints.
#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"

namespace any360::bench {

struct CallFigures {
  std::string name;
  uint64_t count = 0, ns = 0, bytes = 0, allocations = 0;
};

// From its construction to Stop: ns, bytes and allocations of the thread.
class CallMeter {
 public:
  struct Spent {
    uint64_t ns, bytes, allocations;
  };
  Spent Stop() const {
    const auto end = std::chrono::steady_clock::now();
    const sys::AllocCounts spent = sys::ThreadAllocations() - allocations_;
    return {uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(end - start_).count()), spent.bytes, spent.count};
  }

 private:
  sys::AllocCounts allocations_ = sys::ThreadAllocations();
  std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

// A Stats of `kGroups` groups of calls (KernelCalls, LoadCalls, XdkCalls...) as a table.
template <class Stats, class Names>
std::vector<CallFigures> GroupTable(const Stats& stats, const Names& names) {
  std::vector<CallFigures> table;
  for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
    table.push_back({names[i], stats.calls[i], stats.ns[i], stats.bytes[i], stats.allocations[i]});
  }
  return table;
}

}  // namespace any360::bench
