// The kernel scene's title code: the system calls the titles import and the city never makes, made each frame in
// groups the way a game's engine makes them (IRQL and spin locks, the Xam heap, object references, Rtl strings and
// memory, formatting, time, events / mutants / timers, memory queries, controller input). Each call's answer is
// checked against what the kernel must return (known answers and round trips), and each group is timed as a batch
// under one clock pair, so a cheap call's time is not its two clock reads.
#pragma once

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>

#include "any360/sys/guest.h"

namespace any360::bench {

class KernelCalls {
 public:
  enum Import : uint32_t {
    kKeRaiseIrqlToDpcLevel, kKfLowerIrql, kKfAcquireSpinLock, kKfReleaseSpinLock, kXamAlloc, kXamFree,
    kObReferenceObjectByHandle, kObDereferenceObject, kNtDuplicateObject, kNtClose, kRtlInitAnsiString,
    kRtlFillMemoryUlong, kRtlCompareMemoryUlong, kRtlMultiByteToUnicodeN, kRtlUnicodeToMultiByteN, kSprintf, kVsnprintf,
    kKeQuerySystemTime, kRtlTimeToTimeFields, kRtlTimeFieldsToTime, kKeQueryPerformanceFrequency, kKeGetCurrentProcessType,
    kNtCreateEvent, kNtSetEvent, kNtClearEvent, kKeResetEvent, kNtWaitForSingleObjectEx, kNtCreateMutant, kNtReleaseMutant,
    kNtCreateTimer, kNtSetTimerEx, kNtCancelTimer, kKeEnterCriticalRegion, kKeLeaveCriticalRegion, kKeTlsAlloc, kKeTlsFree,
    kNtQueryVirtualMemory, kMmQueryAddressProtect, kMmAllocatePhysicalMemoryEx, kMmFreePhysicalMemory, kXamInputGetState,
    kXamInputGetCapabilities, kXamInputSetState, kImportCount
  };
  static const char* const kImportNames[kImportCount];
  using Call = std::function<uint32_t(Import, std::initializer_list<uint32_t>)>;

  enum Group : uint32_t { kIrql, kSpin, kXamHeap, kObjects, kStrings, kFormat, kTime, kSync, kMemory, kInput, kGroupCount };
  static const char* const kGroupNames[kGroupCount];
  struct Stats {
    uint64_t calls[kGroupCount] = {}, ns[kGroupCount] = {}, bytes[kGroupCount] = {}, allocations[kGroupCount] = {};
    uint64_t frames = 0, checks = 0, wrong = 0;
    std::string first_wrong;  // the first check that failed, with the frame, then the other checks that failed
  };

  // The event, mutant and timer created, a TLS slot taken; `scratch`: 64 KB of guest memory the title gives.
  bool Setup(sys::Guest g, const Call& call, uint32_t scratch);
  // One frame's calls, each answer checked.
  void Frame(sys::Guest g, const Call& call, uint32_t frame);
  // The handles closed, the TLS slot freed.
  void Release(sys::Guest g, const Call& call);

  const Stats& stats() const { return stats_; }

 private:
  void Check(bool ok, const char* what);

  uint32_t s_ = 0;  // the scratch block
  uint32_t event_ = 0, mutant_ = 0, timer_ = 0, tls_ = 0, input_status_ = 0;
  uint32_t frame_ = 0;
  Stats stats_;
};

}  // namespace any360::bench
