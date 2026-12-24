// The console's six hardware threads on the host's processors: where a guest thread's host thread is hinted to run.
//
// The console runs a thread on the hardware thread its affinity names (three cores, two hardware threads each). With
// fewer than six processors allowed, each guest thread's host thread is hinted, not pinned, to the processor its
// hardware thread maps to (Windows' ideal processor): the system still moves it when that processor is busy. The pairs
// stay together: hardware threads 0-1, 2-3 and 4-5 map to the first three allowed processors; on two processors to the
// first and second as 2-1; on one to it. Linux has no such hint: there the mapping is logged and the system places the
// threads. With six or more allowed nothing is hinted.
//
// The allowed processors are read once (again after SetHost), and a thread already hinted to a processor is not
// hinted to it again: a repeated affinity costs no system call.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace any360::sys {

constexpr uint32_t kGuestHardwareThreads = 6;

// The processors in a mask, lowest first (at most 64).
std::vector<uint32_t> ProcessorsInMask(uint64_t mask);

// The processor guest hardware thread `guest_cpu` (0-5, others as 5) maps to among `allowed` (lowest first, not empty):
// with six or more, the guest_cpu-th; with fewer, as the header says.
uint32_t HintedProcessor(uint32_t guest_cpu, const std::vector<uint32_t>& allowed);

class ProcessorHints {
 public:
  ProcessorHints();
  // The processors the process may run on, as a mask, and the call that hints the calling thread to one (true when the
  // system took it). Defaults: the process's affinity, and the system's hint (none on Linux). The allowed processors
  // are read again at the next hint, and every thread is hinted again.
  using AllowedFn = uint64_t (*)();
  using ApplyFn = bool (*)(uint32_t processor);
  void SetHost(AllowedFn allowed, ApplyFn apply);
  // Gets one line, the first time a thread is hinted (or found unhintable) with fewer than six processors allowed.
  void SetLog(std::function<void(const std::string&)> log);

  // The calling thread runs guest hardware thread `guest_cpu`: with fewer than six processors allowed it is hinted to
  // its processor; returns that processor, or -1 when nothing was hinted (six or more allowed, or no hint taken). A
  // thread already hinted to that processor is not hinted again.
  int32_t HintCurrentThread(uint32_t guest_cpu);

  uint64_t hinted() const { return hinted_.load(); }  // hints the system took so far
  bool logged() const { return logged_.load(); }

 private:
  // The mapping, packed: the processor of hardware thread i in byte i, the count of allowed processors (at most 255)
  // in byte 6, kMapped in bit 63; 0 until read.
  static constexpr uint64_t kMapped = uint64_t(1) << 63;
  uint64_t Map();

  std::mutex mutex_;
  std::atomic<AllowedFn> allowed_{nullptr};
  std::atomic<ApplyFn> apply_{nullptr};
  std::function<void(const std::string&)> log_;
  std::atomic<uint64_t> map_{0};
  std::atomic<uint64_t> epoch_{0};  // a thread's last hint holds for this epoch of this instance only
  std::atomic<uint64_t> hinted_{0};
  std::atomic<bool> logged_{false};
};

ProcessorHints& Processors();

// The process's affinity mask (0 when unknown), and the system's hint for the calling thread (false on Linux).
uint64_t ProcessAffinityMask();
bool HintCurrentThreadToProcessor(uint32_t processor);

}  // namespace any360::sys
