// Sleeps and timed waits on the thread's high-resolution waitable timer (Windows), off by default. precise_sleep.cpp.
#pragma once

#include <chrono>
#include <cstdint>

namespace any360::sys {

// Bounded delays and object waits with a time-out sleep on the thread's timer. Off Windows it stays off.
void SetHiresSleep(bool on);
bool HiresSleep();

// The timers made since the start, one for each thread that slept on one (PreciseSleep's too).
uint64_t PreciseTimersCreated();

// Sleeps until `deadline`, never returning before it.
void SleepUntil(std::chrono::steady_clock::time_point deadline);

// The calling thread's wake event, or null where the host has no high-resolution timer. Reset it before the thread can
// be signalled, then wait: WaitEventUntil returns once it is signalled, or at `deadline`, never before both.
void* ThreadWakeEvent();
void ResetWakeEvent(void* event);
void SignalWakeEvent(void* event);
void WaitEventUntil(void* event, std::chrono::steady_clock::time_point deadline);

}  // namespace any360::sys
