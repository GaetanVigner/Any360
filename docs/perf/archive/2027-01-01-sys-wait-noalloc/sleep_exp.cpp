// Processor time of a sleep nobody ends (a 5 ms time-out), by the way the thread sleeps. Nothing of Any360.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <timeapi.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <mutex>
#include <vector>
using Clock = std::chrono::steady_clock;
uint64_t Cyc() { ULONG64 c; QueryThreadCycleTime(GetCurrentThread(), &c); return c; }
int main() {
  timeBeginPeriod(1);
  SetProcessAffinityMask(GetCurrentProcess(), 0xF00);
  double rate = 0;
  for (int r = 0; r < 5; ++r) { auto s = Clock::now(); uint64_t c = Cyc(); while (Clock::now() - s < std::chrono::milliseconds(20)) {} rate = std::max(rate, double(Cyc() - c) / double((Clock::now() - s).count())); }
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  CONDITION_VARIABLE cv = CONDITION_VARIABLE_INIT; SRWLOCK srw = SRWLOCK_INIT;
  std::condition_variable_any any; std::recursive_mutex lock; volatile uint32_t word = 0;
  auto row = [&](const char* name, const std::function<void()>& sleep) {
    constexpr int kSleeps = 600; std::vector<double> each;
    for (int i = 0; i < kSleeps; ++i) { uint64_t c = Cyc(); sleep(); each.push_back(double(Cyc() - c) / rate / 1e3); }
    std::sort(each.begin(), each.end());
    std::printf("%-46s | processor a sleep: median %5.2f us, 10%% %5.2f, 90%% %5.2f\n", name, each[300], each[60], each[540]);
  };
  row("kernel event (WaitForSingleObject)", [&] { WaitForSingleObject(event, 5); });
  row("WaitOnAddress", [&] { uint32_t zero = 0; WaitOnAddress(&word, &zero, 4, 5); });
  row("SleepConditionVariableSRW", [&] { AcquireSRWLockExclusive(&srw); SleepConditionVariableSRW(&cv, &srw, 5, 0); ReleaseSRWLockExclusive(&srw); });
  row("condition_variable_any + recursive_mutex", [&] { std::unique_lock l(lock); any.wait_until(l, Clock::now() + std::chrono::milliseconds(5)); });
}
