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

namespace {

std::atomic<uint64_t> g_epochs{0};

struct LastHint {
  uint64_t epoch = 0;
  uint32_t processor = 0;
};
thread_local LastHint t_last;

}  // namespace

ProcessorHints::ProcessorHints() : epoch_(g_epochs.fetch_add(1) + 1) {}

void ProcessorHints::SetHost(AllowedFn allowed, ApplyFn apply) {
  std::lock_guard lock(mutex_);
  allowed_.store(allowed);
  apply_.store(apply);
  map_.store(0);
  epoch_.store(g_epochs.fetch_add(1) + 1);
}

uint64_t ProcessorHints::Map() {
  std::lock_guard lock(mutex_);
  if (const uint64_t map = map_.load(std::memory_order_acquire)) return map;
  const AllowedFn allowed_fn = allowed_.load();
  const std::vector<uint32_t> allowed = ProcessorsInMask(allowed_fn ? allowed_fn() : ProcessAffinityMask());
  uint64_t map = kMapped | (uint64_t(std::min<size_t>(allowed.size(), 255)) << 48);
  if (!allowed.empty()) {
    for (uint32_t cpu = 0; cpu < kGuestHardwareThreads; ++cpu) map |= uint64_t(HintedProcessor(cpu, allowed)) << (8 * cpu);
  }
  map_.store(map, std::memory_order_release);
  return map;
}

void ProcessorHints::SetLog(std::function<void(const std::string&)> log) {
  std::lock_guard lock(mutex_);
  log_ = std::move(log);
}

int32_t ProcessorHints::HintCurrentThread(uint32_t guest_cpu) {
  uint64_t map = map_.load(std::memory_order_acquire);
  if (!map) map = Map();
  const uint32_t count = uint32_t(map >> 48) & 0xFF;
  if (!count || count >= kGuestHardwareThreads) return -1;
  const uint32_t processor = uint32_t(map >> (8 * std::min(guest_cpu, kGuestHardwareThreads - 1))) & 0xFF;
  const uint64_t epoch = epoch_.load(std::memory_order_relaxed);
  if (t_last.epoch == epoch && t_last.processor == processor) return int32_t(processor);
  const ApplyFn apply_fn = apply_.load();
  const bool taken = (apply_fn ? apply_fn : &HintCurrentThreadToProcessor)(processor);
  if (taken) {
    t_last = {epoch, processor};
    hinted_.fetch_add(1);
  }
  if (!logged_.exchange(true)) {
    std::function<void(const std::string&)> log;
    {
      std::lock_guard lock(mutex_);
      log = log_;
    }
    if (log) {
      std::string line;
      for (uint32_t cpu = 0; cpu < kGuestHardwareThreads; ++cpu) {
        line += (cpu ? ", " : "") + std::to_string(cpu) + "->" + std::to_string(uint32_t(map >> (8 * cpu)) & 0xFF);
      }
      log(std::to_string(count) + " processor(s) for the console's 6 hardware threads (" + line + "): " +
          (taken ? "each guest thread is hinted to its processor, not pinned" : "no hint on this system, it places the threads"));
    }
  }
  return taken ? int32_t(processor) : -1;
}

ProcessorHints& Processors() {
  static ProcessorHints hints;
  return hints;
}

}  // namespace any360::sys
