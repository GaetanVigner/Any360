// One sleeping thread released by another, by the way it sleeps and by where the wake is sent. Nothing of Any360.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <timeapi.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <random>
#include <thread>
#include <vector>
using Clock = std::chrono::steady_clock;
double g_rate = 0;
uint64_t Cyc() { ULONG64 c; QueryThreadCycleTime(GetCurrentThread(), &c); return c; }
int64_t Now() { return Clock::now().time_since_epoch().count(); }
void Rest(int64_t us) {
  static thread_local HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  LARGE_INTEGER d; d.QuadPart = -us * 10;
  SetWaitableTimer(t, &d, 0, nullptr, nullptr, FALSE);
  WaitForSingleObject(t, INFINITE);
}
struct Pair {
  std::condition_variable_any any;
  std::condition_variable plain;
  std::atomic<uint32_t> word{0};
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  bool set = false;
  std::atomic<int> ready{0};
  std::atomic<int64_t> at{0};
  std::vector<double> late;
  uint64_t wait_cycles = 0, signal_cycles = 0;
};
std::recursive_mutex g_lock;
std::mutex g_plain;
enum { kAnyUnder, kAnyAfter, kPlainUnder, kWordUnder, kWordAfter, kEventUnder, kEventAfter, kEventAlone, kKinds };
const char* kNames[] = {"condition_variable_any + recursive_mutex, woken under the lock (as is)", "  the same, woken after the lock",
  "condition_variable + mutex, woken under the lock", "word (WaitOnAddress), woken under the lock, lock taken on waking",
  "  the same, woken after the lock", "kernel event, set under the lock, lock taken on waking", "  the same, set after the lock",
  "kernel event alone, no lock on waking (the reference's way)"};
void Wait(Pair& p, int kind) {
  const auto until = Clock::now() + std::chrono::milliseconds(16);
  if (kind == kAnyUnder || kind == kAnyAfter) {
    std::unique_lock l(g_lock);
    while (!p.set) p.any.wait_until(l, until + std::chrono::seconds(1));
    p.set = false;
  } else if (kind == kPlainUnder) {
    std::unique_lock l(g_plain);
    while (!p.set) p.plain.wait_until(l, until + std::chrono::seconds(1));
    p.set = false;
  } else if (kind == kEventAlone) {
    WaitForSingleObject(p.event, 1016);
  } else {
    std::unique_lock l(g_lock);
    while (!p.set) {
      l.unlock();
      if (kind == kWordUnder || kind == kWordAfter) { uint32_t zero = 0; if (!p.word.load()) WaitOnAddress(&p.word, &zero, 4, 1016); }
      else WaitForSingleObject(p.event, 1016);
      l.lock();
    }
    p.set = false; p.word = 0;
  }
}
void Signal(Pair& p, int kind) {
  if (kind == kPlainUnder) { std::lock_guard l(g_plain); p.set = true; p.plain.notify_one(); return; }
  if (kind == kEventAlone) { SetEvent(p.event); return; }
  {
    std::lock_guard l(g_lock);
    p.set = true; p.word = 1;
    if (kind == kAnyUnder) p.any.notify_one();
    if (kind == kWordUnder) WakeByAddressSingle(&p.word);
    if (kind == kEventUnder) SetEvent(p.event);
  }
  if (kind == kAnyAfter) p.any.notify_one();
  if (kind == kWordAfter) WakeByAddressSingle(&p.word);
  if (kind == kEventAfter) SetEvent(p.event);
}
int main() {
  timeBeginPeriod(1);
  SetProcessAffinityMask(GetCurrentProcess(), 0xF00);
  for (int r = 0; r < 5; ++r) { auto s = Clock::now(); uint64_t c = Cyc(); while (Clock::now() - s < std::chrono::milliseconds(20)) {} g_rate = std::max(g_rate, double(Cyc() - c) / double((Clock::now() - s).count())); }
  constexpr int kWakes = 800;
  for (int pairs : {1, 2, 4, 8}) for (int kind = 0; kind < kKinds; ++kind) {
    std::vector<Pair*> ps; std::vector<std::thread> ts;
    for (int i = 0; i < pairs; ++i) {
      Pair* p = new Pair; ps.push_back(p); p->late.reserve(kWakes);
      ts.emplace_back([=] { for (int k = 0; k < kWakes; ++k) { p->ready = k + 1; uint64_t c = Cyc(); Wait(*p, kind); int64_t n = Now(); p->wait_cycles += Cyc() - c; p->late.push_back(double(n - p->at.load()) / 1e3); } });
      ts.emplace_back([=] { std::mt19937 r(1234 + i); std::uniform_int_distribution<int> gap(1500, 2500);
        for (int k = 0; k < kWakes; ++k) { while (p->ready.load() < k + 1) Rest(200); Rest(gap(r)); p->at = Now(); uint64_t c = Cyc(); Signal(*p, kind); p->signal_cycles += Cyc() - c; } });
    }
    for (auto& t : ts) t.join();
    std::vector<double> all; double w = 0, s = 0;
    for (Pair* p : ps) { all.insert(all.end(), p->late.begin(), p->late.end()); w += p->wait_cycles; s += p->signal_cycles; }
    std::sort(all.begin(), all.end());
    std::printf("%d pairs | %-72s | median %5.1f us | p99 %5.1f us | waiter %4.1f us of processor a wait | signal %4.1f us\n", pairs, kNames[kind],
                all[all.size() / 2], all[all.size() * 99 / 100], w / g_rate / 1e3 / all.size(), s / g_rate / 1e3 / all.size());
    std::fflush(stdout);
  }
}
