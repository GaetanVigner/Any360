#include "any360/sys/processors.h"

#include <algorithm>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sched.h>
#endif

namespace any360::sys {

std::vector<uint32_t> ProcessorsInMask(uint64_t mask) {
  std::vector<uint32_t> processors;
  for (uint32_t i = 0; i < 64; ++i) {
    if (mask & (uint64_t(1) << i)) processors.push_back(i);
  }
  return processors;
}

uint32_t HintedProcessor(uint32_t guest_cpu, const std::vector<uint32_t>& allowed) {
  const uint32_t cpu = std::min(guest_cpu, kGuestHardwareThreads - 1);
  const uint32_t n = uint32_t(allowed.size());
  if (n >= kGuestHardwareThreads) return allowed[cpu];
  const uint32_t pair = cpu / 2;
  return allowed[n >= 3 ? pair : pair * n / 3];
}

uint64_t ProcessAffinityMask() {
#ifdef _WIN32
  DWORD_PTR process = 0, system = 0;
  return GetProcessAffinityMask(GetCurrentProcess(), &process, &system) ? uint64_t(process) : 0;
#else
  cpu_set_t set;
  CPU_ZERO(&set);
  if (sched_getaffinity(0, sizeof set, &set)) return 0;
  uint64_t mask = 0;
  for (int i = 0; i < 64; ++i) {
    if (CPU_ISSET(i, &set)) mask |= uint64_t(1) << i;
  }
  return mask;
#endif
}

bool HintCurrentThreadToProcessor(uint32_t processor) {
#ifdef _WIN32
  return SetThreadIdealProcessor(GetCurrentThread(), DWORD(processor)) != DWORD(-1);
#else
  (void)processor;
  return false;
#endif
}

void ProcessorHints::SetHost(AllowedFn allowed, ApplyFn apply) {
  std::lock_guard lock(mutex_);
  allowed_ = allowed;
  apply_ = apply;
}

void ProcessorHints::SetLog(std::function<void(const std::string&)> log) {
  std::lock_guard lock(mutex_);
  log_ = std::move(log);
}

int32_t ProcessorHints::HintCurrentThread(uint32_t guest_cpu) {
  AllowedFn allowed_fn;
  ApplyFn apply_fn;
  {
    std::lock_guard lock(mutex_);
    allowed_fn = allowed_ ? allowed_ : &ProcessAffinityMask;
    apply_fn = apply_ ? apply_ : &HintCurrentThreadToProcessor;
  }
  const std::vector<uint32_t> allowed = ProcessorsInMask(allowed_fn());
  if (allowed.empty() || allowed.size() >= kGuestHardwareThreads) return -1;
  const uint32_t processor = HintedProcessor(guest_cpu, allowed);
  const bool taken = apply_fn(processor);
  std::function<void(const std::string&)> log;
  {
    std::lock_guard lock(mutex_);
    if (taken) ++hinted_;
    if (!logged_) {
      logged_ = true;
      log = log_;
    }
  }
  if (log) {
    std::string map;
    for (uint32_t cpu = 0; cpu < kGuestHardwareThreads; ++cpu) {
      map += (cpu ? ", " : "") + std::to_string(cpu) + "->" + std::to_string(HintedProcessor(cpu, allowed));
    }
    log(std::to_string(allowed.size()) + " processor(s) for the console's 6 hardware threads (" + map + "): " +
        (taken ? "each guest thread is hinted to its processor, not pinned" : "no hint on this system, it places the threads"));
  }
  return taken ? int32_t(processor) : -1;
}

ProcessorHints& Processors() {
  static ProcessorHints hints;
  return hints;
}

}  // namespace any360::sys
