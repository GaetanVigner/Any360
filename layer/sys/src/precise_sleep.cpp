// PreciseSleep (spin_pacer.h), apart from the scheduler so that windows.h's macros stay out of it.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#include "any360/sys/precise_wait.h"
#include "any360/sys/spin_pacer.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

namespace any360::sys {

namespace {

using Clock = std::chrono::steady_clock;

std::atomic<uint64_t> g_timers{0};

#if defined(_WIN32)
std::atomic<bool> g_hires{false};

// A high-resolution waitable timer, one a thread (Windows 10 1803 and later; a plain Sleep rounds to the timer
// period, up to 15.6 ms).
HANDLE ThreadTimer() {
  struct Timer {
    HANDLE handle = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    Timer() {
      if (handle) g_timers.fetch_add(1, std::memory_order_relaxed);
    }
    ~Timer() {
      if (handle) CloseHandle(handle);
    }
  };
  static thread_local Timer timer;
  return timer.handle;
}

// Starts the timer over, unsignalled, to expire in `units` of 100 ns.
bool Arm(HANDLE timer, int64_t units) {
  LARGE_INTEGER due;
  due.QuadPart = -std::max<int64_t>(1, units);  // relative
  return SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0);
}

int64_t UnitsUp(std::chrono::nanoseconds d) { return d.count() / 100 + (d.count() % 100 != 0); }
#endif

}  // namespace

bool PreciseSleep(std::chrono::nanoseconds d) {
#if defined(_WIN32)
  const HANDLE timer = ThreadTimer();
  if (!timer || !Arm(timer, d.count() / 100)) return false;
  return WaitForSingleObject(timer, INFINITE) == WAIT_OBJECT_0;
#else
  std::this_thread::sleep_for(d);  // nanosleep: precise to tens of microseconds
  return true;
#endif
}

void SetHiresSleep([[maybe_unused]] bool on) {
#if defined(_WIN32)
  g_hires.store(on, std::memory_order_relaxed);
#endif
}

bool HiresSleep() {
#if defined(_WIN32)
  return g_hires.load(std::memory_order_relaxed);
#else
  return false;
#endif
}

uint64_t PreciseTimersCreated() { return g_timers.load(std::memory_order_relaxed); }

void SleepUntil(Clock::time_point deadline) {
  for (auto now = Clock::now(); now < deadline; now = Clock::now()) {
#if defined(_WIN32)
    const HANDLE timer = ThreadTimer();
    if (timer && Arm(timer, UnitsUp(deadline - now)) && WaitForSingleObject(timer, INFINITE) == WAIT_OBJECT_0) continue;
#endif
    std::this_thread::sleep_until(deadline);
  }
}

void* ThreadWakeEvent() {
#if defined(_WIN32)
  struct Event {
    HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~Event() {
      if (handle) CloseHandle(handle);
    }
  };
  if (!ThreadTimer()) return nullptr;
  static thread_local Event event;
  return event.handle;
#else
  return nullptr;
#endif
}

void ResetWakeEvent([[maybe_unused]] void* event) {
#if defined(_WIN32)
  ResetEvent(event);
#endif
}

void SignalWakeEvent([[maybe_unused]] void* event) {
#if defined(_WIN32)
  SetEvent(event);
#endif
}

void WaitEventUntil([[maybe_unused]] void* event, [[maybe_unused]] Clock::time_point deadline) {
#if defined(_WIN32)
  const HANDLE handles[2] = {event, ThreadTimer()};
  for (auto now = Clock::now(); now < deadline; now = Clock::now()) {
    if (Arm(handles[1], UnitsUp(deadline - now))) {
      if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) return;
    } else if (WaitForSingleObject(event, 1) == WAIT_OBJECT_0) {
      return;
    }
  }
#endif
}

}  // namespace any360::sys
