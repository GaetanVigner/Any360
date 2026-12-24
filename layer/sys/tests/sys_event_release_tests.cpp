// The waits an event's signal releases, with real threads: KeSetEvent, KePulseEvent and their Nt forms release the
// threads waiting at that moment (all of them on a notification event, the longest waiting on a synchronization event),
// whatever the event's state is by the time those threads run. docs/perf/archive/2026-12-24-pulse-event/NOTES.md.
//
//   sys_event_release_tests [--timeout-ms N]   the scenarios (N: the time-out of a wait that must be released)
//   sys_event_release_tests --bench            ns and host heap allocations a call (a timing pass)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"

namespace {

using namespace any360::sys;
using Clock = std::chrono::steady_clock;

std::vector<uint8_t> g_memory(0x80000);
const Guest g{g_memory.data()};
constexpr uint32_t kHeap = 0x20000, kEvent = 0x1000, kSemaphoreA = 0x1040, kSemaphoreB = 0x1080, kOut = 0x1100;
constexpr uint32_t kPcr = 0x2000, kStackTop = 0x7000, kThreads = 0x8000, kThreadStride = 0x200, kSuspendCount = 0xBC;
constexpr uint32_t kNotification = 0, kSynchronization = 1, kPending = 0xFFFFFFFF;
constexpr uint32_t kStatusSuccess = 0;
constexpr int64_t kZero = 0;
int64_t g_long = -300'000'000;    // 30 s: how long a wait that must be released may take; --timeout-ms
constexpr int kMostFailures = 3;  // a scenario stops there: each may cost a time-out
int g_failures = 0;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

uint32_t ThreadAt(uint32_t index) { return kThreads + index * kThreadStride; }

void Fresh() {
  Threads().Shutdown();
  std::memset(g_memory.data(), 0, g_memory.size());
  Objects().SetKernelHeap(kHeap, 0x40000);
  Objects().SetGuest(g);
  Objects().Reset();
}

// Threads that each run one wait a round, started in order: Start returns once that wait is on its objects' lists.
class Waiters {
 public:
  explicit Waiters(uint32_t count) : slots_(new Slot[count]), count_(count) {
    for (uint32_t i = 0; i < count; ++i) {
      slots_[i].host = std::thread([this, i] {
        Slot& s = slots_[i];
        for (uint32_t seen = 0;;) {
          s.go.wait(seen);
          seen = s.go.load();
          if (stop_) return;
          s.result.store(s.wait(ThreadAt(i)));
          s.result.notify_all();
        }
      });
    }
  }
  ~Waiters() {
    stop_ = true;
    for (uint32_t i = 0; i < count_; ++i) {
      slots_[i].go.fetch_add(1);
      slots_[i].go.notify_all();
      slots_[i].host.join();
    }
  }
  void Start(uint32_t i, std::function<uint32_t(uint32_t thread)> wait) {
    Slot& s = slots_[i];
    s.wait = std::move(wait);
    s.result = kPending;
    const uint64_t slept = Objects().wait_counts().slept;
    s.go.fetch_add(1);
    s.go.notify_all();
    while (Objects().wait_counts().slept == slept && s.result == kPending) std::this_thread::yield();
  }
  uint32_t Result(uint32_t i) {
    slots_[i].result.wait(kPending);
    return slots_[i].result;
  }
  bool Done(uint32_t i) const { return slots_[i].result != kPending; }

 private:
  struct Slot {
    std::thread host;
    std::function<uint32_t(uint32_t)> wait;
    std::atomic<uint32_t> go{0}, result{kPending};
  };
  std::unique_ptr<Slot[]> slots_;
  uint32_t count_;
  std::atomic<bool> stop_{false};
};

uint32_t State(uint32_t object) { return g.Load32(object + kHeaderSignalState); }

std::function<uint32_t(uint32_t)> WaitOn(uint32_t object, int64_t timeout = g_long, bool alertable = false) {
  return [=](uint32_t thread) { return Objects().WaitForObject(g, object, thread, &timeout, alertable); };
}

std::function<uint32_t(uint32_t)> WaitOnMany(std::vector<uint32_t> objects, uint32_t type, int64_t timeout = g_long) {
  return [=](uint32_t thread) {
    return Objects().WaitForObjects(g, uint32_t(objects.size()), objects.data(), type, thread, &timeout);
  };
}

void Scenario(const char* name, int rounds, const std::function<void(int)>& round) {
  const int before = g_failures;
  const auto start = Clock::now();
  int ran = 0;
  for (; ran < rounds && g_failures - before < kMostFailures; ++ran) round(ran);
  std::printf("%-58s %5d rounds, %d failure(s), %.1f s\n", name, ran, g_failures - before,
              std::chrono::duration<double>(Clock::now() - start).count());
  std::fflush(stdout);
}

void PulseReleasesAll() {
  Fresh();
  Waiters waiters(4);
  Objects().CreateEvent(g, kOut, 0, kNotification, 0);
  const uint32_t handle = g.Load32(kOut), object = Objects().Lookup(handle);
  Scenario("pulse, notification event: every waiter", 500, [&](int round) {
    for (uint32_t i = 0; i < 4; ++i) {
      if (round & 1) {
        waiters.Start(i, [=](uint32_t thread) { return Objects().WaitForHandle(g, handle, thread, &g_long); });
      } else {
        waiters.Start(i, WaitOn(object));
      }
    }
    if (round & 2) {
      g.Store32(kOut + 4, 9);
      CHECK(Objects().NtPulseEvent(g, handle, kOut + 4) == 0 && g.Load32(kOut + 4) == 0);
    } else {
      CHECK(Objects().PulseEvent(g, object) == 0);
    }
    CHECK(State(object) == 0);
    uint32_t released = 0;
    for (uint32_t i = 0; i < 4; ++i) released += waiters.Result(i) == kStatusSuccess;
    CHECK(released == 4);
  });
}

void PulseReleasesOne() {
  Fresh();
  Waiters waiters(4);
  Objects().InitializeEvent(g, kEvent, kSynchronization, 0);
  Scenario("pulse, synchronization event: one waiter, the oldest", 500, [&](int) {
    for (uint32_t i = 0; i < 4; ++i) waiters.Start(i, WaitOn(kEvent));
    for (uint32_t i = 0; i < 4; ++i) {
      CHECK(Objects().PulseEvent(g, kEvent) == 0 && State(kEvent) == 0);
      CHECK(waiters.Result(i) == kStatusSuccess);
      for (uint32_t later = i + 1; later < 4; ++later) CHECK(!waiters.Done(later));
    }
  });
}

void PulseWithNoWaiter() {
  Fresh();
  Waiters waiters(1);
  Scenario("pulse with no waiter: a reset, nothing for a later wait", 100, [&](int round) {
    const uint32_t type = round & 1;
    Objects().InitializeEvent(g, kEvent, type, 1);
    CHECK(Objects().PulseEvent(g, kEvent) == 1 && State(kEvent) == 0);
    CHECK(Objects().WaitForObject(g, kEvent, ThreadAt(0), &kZero) == kStatusTimeout);
    CHECK(Objects().PulseEvent(g, kEvent) == 0 && State(kEvent) == 0);
    waiters.Start(0, WaitOn(kEvent, -20'000));
    CHECK(waiters.Result(0) == kStatusTimeout);
  });
}

void PulseAndWaitAll() {
  Fresh();
  Waiters waiters(1);
  Objects().InitializeSemaphore(g, kSemaphoreA, 0, 10);
  Objects().InitializeSemaphore(g, kSemaphoreB, 0, 10);
  Scenario("pulse and a wait on all: only with the others signalled", 500, [&](int round) {
    uint32_t status = 0;
    Objects().InitializeEvent(g, kEvent, round & 1, 0);
    waiters.Start(0, WaitOnMany({kSemaphoreA, kEvent, kSemaphoreB}, kWaitAll));
    Objects().ReleaseSemaphore(g, kSemaphoreA, 1, status);
    CHECK(Objects().PulseEvent(g, kEvent) == 0 && State(kEvent) == 0);
    CHECK(State(kSemaphoreA) == 1);
    CHECK(!waiters.Done(0));
    Objects().ReleaseSemaphore(g, kSemaphoreB, 2, status);
    CHECK(!waiters.Done(0));
    CHECK(Objects().PulseEvent(g, kEvent) == 0 && State(kEvent) == 0);
    CHECK(waiters.Result(0) == 0);
    CHECK(State(kSemaphoreA) == 0 && State(kSemaphoreB) == 1);
    g.Store32(kSemaphoreA + kHeaderSignalState, 0);
    g.Store32(kSemaphoreB + kHeaderSignalState, 0);
  });
}

void PulseAndWaitAny() {
  Fresh();
  Waiters waiters(2);
  Objects().InitializeSemaphore(g, kSemaphoreA, 0, 10);
  Objects().InitializeSemaphore(g, kSemaphoreB, 0, 10);
  Scenario("pulse and a wait on any: the event's index", 500, [&](int round) {
    Objects().InitializeEvent(g, kEvent, round & 1, 0);
    const uint32_t index = uint32_t(round) % 3;
    std::vector<uint32_t> objects{kSemaphoreA, kSemaphoreB};
    objects.insert(objects.begin() + index, kEvent);
    waiters.Start(0, WaitOnMany(objects, kWaitAny));
    CHECK(Objects().PulseEvent(g, kEvent) == 0 && State(kEvent) == 0);
    CHECK(waiters.Result(0) == index);
  });
  Scenario("a wait another object ended does not take the pulse", 500, [&](int) {
    uint32_t status = 0;
    Objects().InitializeEvent(g, kEvent, kSynchronization, 0);
    waiters.Start(0, WaitOnMany({kEvent, kSemaphoreA}, kWaitAny));
    waiters.Start(1, WaitOn(kEvent));
    Objects().ReleaseSemaphore(g, kSemaphoreA, 1, status);
    CHECK(Objects().PulseEvent(g, kEvent) == 0 && State(kEvent) == 0);
    CHECK(waiters.Result(0) == 1);
    CHECK(waiters.Result(1) == kStatusSuccess);
    CHECK(State(kSemaphoreA) == 0);
  });
}

void SameEventTwice() {
  Fresh();
  Waiters waiters(2);
  Objects().InitializeSemaphore(g, kSemaphoreA, 0, 10);
  const std::function<uint32_t(uint32_t)> signals[] = {
      [](uint32_t event) { return Objects().PulseEvent(g, event); },
      [](uint32_t event) { return Objects().SetEvent(g, event); },
  };
  Scenario("one event twice in a wait: one signal, one release", 600, [&](int round) {
    const auto& signal = signals[round & 1];
    const bool all = round % 3 == 2;
    const uint32_t index = all ? 0 : uint32_t(round) % 3;
    std::vector<uint32_t> objects{kEvent, kEvent};
    if (index) objects.insert(objects.begin(), kSemaphoreA);
    Objects().InitializeEvent(g, kEvent, kSynchronization, 0);
    waiters.Start(0, WaitOnMany(objects, all ? kWaitAll : kWaitAny));
    waiters.Start(1, WaitOn(kEvent));
    CHECK(signal(kEvent) == 0 && State(kEvent) == 0);
    CHECK(waiters.Result(0) == index);
    CHECK(!waiters.Done(1));
    CHECK(signal(kEvent) == 0 && State(kEvent) == 0);
    CHECK(waiters.Result(1) == kStatusSuccess);
    Objects().InitializeEvent(g, kEvent, kNotification, 0);
    waiters.Start(0, WaitOnMany(objects, all ? kWaitAll : kWaitAny));
    waiters.Start(1, WaitOn(kEvent));
    CHECK(signal(kEvent) == 0);
    CHECK(waiters.Result(0) == index && waiters.Result(1) == kStatusSuccess);
    // Nothing is left on the event's list: a set stays in the state.
    Objects().InitializeEvent(g, kEvent, kSynchronization, 0);
    CHECK(Objects().SetEvent(g, kEvent) == 0 && State(kEvent) == 1);
  });
}

void PulseAndTimeOut() {
  Fresh();
  Waiters waiters(2);
  Objects().InitializeEvent(g, kEvent, kSynchronization, 0);
  uint32_t in_time = 0, late = 0;
  Scenario("pulse around a time-out: one wait released, never none", 300, [&](int round) {
    waiters.Start(0, WaitOn(kEvent, -10'000));
    waiters.Start(1, WaitOn(kEvent));
    const auto until = Clock::now() + std::chrono::microseconds((round * 137) % 20000);
    while (Clock::now() < until) {
    }
    CHECK(Objects().PulseEvent(g, kEvent) == 0 && State(kEvent) == 0);
    if (waiters.Result(0) == kStatusSuccess) {
      ++in_time;
      CHECK(!waiters.Done(1));
      Objects().PulseEvent(g, kEvent);
    } else {
      ++late;
      CHECK(waiters.Result(0) == kStatusTimeout);
    }
    CHECK(waiters.Result(1) == kStatusSuccess);
  });
  std::printf("  the short wait was released %u times and timed out %u times\n", in_time, late);
}

void PulseAndApcs() {
  Fresh();
  Waiters waiters(2);
  Objects().InitializeEvent(g, kEvent, kSynchronization, 0);
  g.Store32(kPcr + 0x100, ThreadAt(0));
  Scenario("pulse and alertable waits: an APC first ends its wait", 500, [&](int round) {
    waiters.Start(0, WaitOn(kEvent, g_long, true));
    if (round & 1) {
      CHECK(Objects().PulseEvent(g, kEvent) == 0);
      CHECK(waiters.Result(0) == kStatusSuccess);
      return;
    }
    waiters.Start(1, WaitOn(kEvent, g_long, true));
    Threads().QueueApcTo(ThreadAt(0), 0x5000, 0, 0, 0);
    CHECK(Objects().PulseEvent(g, kEvent) == 0 && State(kEvent) == 0);
    CHECK(waiters.Result(0) == kStatusUserApc);
    CHECK(waiters.Result(1) == kStatusSuccess);
    Threads().DeliverApcs(g, kPcr, kStackTop);
    CHECK(Threads().PendingApcs(ThreadAt(0)) == 0);
  });
  Scenario("pulse, then an APC: the wait still succeeds", 500, [&](int) {
    waiters.Start(0, WaitOn(kEvent, g_long, true));
    CHECK(Objects().PulseEvent(g, kEvent) == 0);
    Threads().QueueApcTo(ThreadAt(0), 0x5000, 0, 0, 0);
    CHECK(waiters.Result(0) == kStatusSuccess);
    Threads().DeliverApcs(g, kPcr, kStackTop);
  });
}

void SuspendedThreads() {
  Fresh();
  Waiters waiters(2);
  Objects().InitializeEvent(g, kEvent, kSynchronization, 0);
  Scenario("a suspended thread is not waiting: the pulse is another's", 500, [&](int) {
    waiters.Start(0, WaitOn(kEvent));
    waiters.Start(1, WaitOn(kEvent));
    g.Store8(ThreadAt(0) + kSuspendCount, 1);
    CHECK(Objects().PulseEvent(g, kEvent) == 0 && State(kEvent) == 0);
    CHECK(waiters.Result(1) == kStatusSuccess);
    CHECK(!waiters.Done(0));
    g.Store8(ThreadAt(0) + kSuspendCount, 0);
    CHECK(Objects().PulseEvent(g, kEvent) == 0);
    CHECK(waiters.Result(0) == kStatusSuccess);
  });
}

void SetThenReset() {
  Fresh();
  Waiters waiters(4);
  Objects().CreateEvent(g, kOut, 0, kNotification, 0);
  const uint32_t handle = g.Load32(kOut), object = Objects().Lookup(handle);
  Scenario("set then reset, notification event: every waiter", 1000, [&](int round) {
    for (uint32_t i = 0; i < 4; ++i) waiters.Start(i, WaitOn(object));
    uint32_t before, set;
    if (round & 1) {
      Objects().NtSetEvent(g, handle, kOut + 4);
      Objects().NtClearEvent(g, handle);
      before = g.Load32(kOut + 4), set = 1;
    } else {
      before = Objects().SetEvent(g, object);
      set = Objects().ResetEvent(g, object);
    }
    CHECK(before == 0 && set == 1 && State(object) == 0);
    uint32_t released = 0;
    for (uint32_t i = 0; i < 4; ++i) released += waiters.Result(i) == kStatusSuccess;
    CHECK(released == 4);
  });
}

void SetTwice() {
  Fresh();
  Waiters waiters(2);
  Objects().InitializeEvent(g, kEvent, kSynchronization, 0);
  Scenario("set twice, synchronization event: two waiters", 1000, [&](int) {
    waiters.Start(0, WaitOn(kEvent));
    waiters.Start(1, WaitOn(kEvent));
    CHECK(Objects().SetEvent(g, kEvent) == 0);
    CHECK(Objects().SetEvent(g, kEvent) == 0);
    CHECK(State(kEvent) == 0);
    CHECK(waiters.Result(0) == kStatusSuccess && waiters.Result(1) == kStatusSuccess);
    CHECK(Objects().SetEvent(g, kEvent) == 0 && State(kEvent) == 1);
    CHECK(Objects().ResetEvent(g, kEvent) == 1);
  });
}

// Threads that come and go with short time-outs against pulses and sets: a synchronization event never releases more
// waits than it had signals, and every set is taken by a wait or left in the state.
void Storm(bool pulse) {
  Fresh();
  constexpr uint32_t kSignals = 20000;
  Objects().InitializeEvent(g, kEvent, kSynchronization, 0);
  std::atomic<bool> stop{false};
  std::atomic<uint32_t> taken{0};
  std::vector<std::thread> threads;
  for (uint32_t t = 0; t < 4; ++t) {
    threads.emplace_back([&, t] {
      const int64_t timeout = -10'000;
      while (!stop) taken += Objects().WaitForObject(g, kEvent, ThreadAt(t), &timeout) == kStatusSuccess;
    });
  }
  uint32_t onto_set = 0, signals = 0;
  Scenario(pulse ? "storm of pulses" : "storm of sets", 1, [&](int) {
    const auto limit = Clock::now() + std::chrono::nanoseconds(-g_long * 100);
    for (; signals < kSignals || (!taken && Clock::now() < limit); ++signals) {
      onto_set += (pulse ? Objects().PulseEvent(g, kEvent) : Objects().SetEvent(g, kEvent)) != 0;
      if ((signals & 7) == 0) std::this_thread::yield();
    }
    stop = true;
    for (std::thread& t : threads) t.join();
    CHECK(taken > 0 && taken <= signals);
    if (!pulse) CHECK(taken + State(kEvent) + onto_set == signals);
  });
  std::printf("  %u waits released by %u signals\n", taken.load(), signals);
}

// What the scenarios must catch: a pulse that only clears the state (ObjectManager::PulseEvent before this) leaves
// every wait to its time-out.
void Control() {
  Fresh();
  Waiters waiters(1);
  Objects().InitializeEvent(g, kEvent, kNotification, 0);
  Scenario("control: a pulse that only clears releases no wait", 5, [&](int) {
    waiters.Start(0, WaitOn(kEvent, -300'000));
    Objects().ResetEvent(g, kEvent);
    CHECK(waiters.Result(0) == kStatusTimeout);
  });
}

// --- --bench ----------------------------------------------------------------------------------------------------

template <typename Body>
void Time(const char* name, uint32_t calls, const Body& body) {
  double best = 1e30;
  AllocCounts spent{};
  for (int pass = 0; pass < 15; ++pass) {
    const AllocCounts before = ThreadAllocations();
    const auto start = Clock::now();
    for (uint32_t i = 0; i < calls; ++i) body(i);
    best = std::min(best, std::chrono::duration<double, std::nano>(Clock::now() - start).count() / calls);
    spent = ThreadAllocations() - before;
  }
  std::printf("%-58s %10.1f ns %8.2f allocations %8.1f bytes\n", name, best, double(spent.count) / calls, double(spent.bytes) / calls);
}

void Bench() {
  Fresh();
  Objects().SetWaitLook(std::chrono::milliseconds(500), std::chrono::milliseconds(500));
  constexpr uint32_t kCalls = 200000;
  const uint32_t thread = ThreadAt(8);
  Objects().InitializeEvent(g, kEvent, kNotification, 0);
  Time("SetEvent + ResetEvent, no waiter", kCalls, [&](uint32_t) {
    Objects().SetEvent(g, kEvent);
    Objects().ResetEvent(g, kEvent);
  });
  Time("PulseEvent, no waiter", kCalls, [&](uint32_t) { Objects().PulseEvent(g, kEvent); });
  Time("wait that times out at once", kCalls, [&](uint32_t) { Objects().WaitForObject(g, kEvent, thread, &kZero); });
  Objects().InitializeEvent(g, kEvent, kSynchronization, 0);
  Time("SetEvent + wait taken at once", kCalls, [&](uint32_t) {
    Objects().SetEvent(g, kEvent);
    Objects().WaitForObject(g, kEvent, thread, nullptr);
  });
  {
    Waiters waiters(4);
    Objects().InitializeEvent(g, kEvent, kNotification, 0);
    Objects().InitializeSemaphore(g, kSemaphoreA, 0, 10);
    const int64_t bench_long = -600'000'000;
    for (uint32_t i = 0; i < 4; ++i) waiters.Start(i, WaitOnMany({kEvent, kSemaphoreA}, kWaitAll, bench_long));
    Time("SetEvent + ResetEvent, 4 waits it does not satisfy", 20000, [&](uint32_t) {
      Objects().SetEvent(g, kEvent);
      Objects().ResetEvent(g, kEvent);
    });
    uint32_t status = 0;
    Objects().SetEvent(g, kEvent);
    Objects().ReleaseSemaphore(g, kSemaphoreA, 4, status);
    for (uint32_t i = 0; i < 4; ++i) waiters.Result(i);
  }
  constexpr uint32_t kPing = kEvent, kPong = kEvent + 0x20;
  Objects().InitializeEvent(g, kPing, kSynchronization, 0);
  Objects().InitializeEvent(g, kPong, kSynchronization, 0);
  constexpr uint32_t kTrips = 5000;
  std::thread other([&] {
    for (uint32_t i = 0; i < kTrips * 15; ++i) {
      Objects().WaitForObject(g, kPing, ThreadAt(9), nullptr);
      Objects().SetEvent(g, kPong);
    }
  });
  Time("round trip between two threads, a wait and a set each", kTrips, [&](uint32_t) {
    Objects().SetEvent(g, kPing);
    Objects().WaitForObject(g, kPong, thread, nullptr);
  });
  other.join();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && !std::strcmp(argv[1], "--bench")) {
    Bench();
    return 0;
  }
  if (argc > 2 && !std::strcmp(argv[1], "--timeout-ms")) g_long = -10'000 * int64_t(std::atoi(argv[2]));
  // Looks far apart: a wait ends on its signal, not on a look that happens to find the state.
  Objects().SetWaitLook(std::chrono::milliseconds(500), std::chrono::milliseconds(500));
  Control();
  PulseReleasesAll();
  PulseReleasesOne();
  PulseWithNoWaiter();
  PulseAndWaitAll();
  PulseAndWaitAny();
  SameEventTwice();
  PulseAndTimeOut();
  PulseAndApcs();
  SuspendedThreads();
  SetThenReset();
  SetTwice();
  Storm(true);
  Storm(false);
  Fresh();
  if (g_failures) {
    std::printf("%d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("event releases: all passed\n");
  return 0;
}
