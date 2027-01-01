// Delays and timed object waits with the high-resolution sleep off and on: never before their time, a signal ahead of
// the time-out, a signal that meets the time-out kept, APCs delivered, no host allocation, one timer a thread.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/objects.h"
#include "any360/sys/precise_wait.h"
#include "any360/sys/scheduler.h"

namespace {

using namespace any360::sys;
using Clock = std::chrono::steady_clock;
using std::chrono::microseconds;
using std::chrono::milliseconds;

std::vector<uint8_t> g_memory(0x80000);
const Guest g{g_memory.data()};
constexpr uint32_t kHeap = 0x20000, kEvents = 0x1000, kPcr = 0x4000, kThreads = 0x8000;
constexpr uint32_t kCurrentThread = 0x100;  // in the PCR
constexpr uint32_t kSynchronization = kSynchronizationEvent;
std::atomic<int> g_failures{0};

#define CHECK(condition)                                                                   \
  do {                                                                                     \
    if (!(condition)) {                                                                    \
      std::printf("%s:%d: %s (hires %d)\n", __FILE__, __LINE__, #condition, HiresSleep()); \
      ++g_failures;                                                                        \
    }                                                                                      \
  } while (0)

uint32_t ThreadAt(uint32_t index) { return kThreads + index * 0x200; }
uint32_t PcrAt(uint32_t index) { return kPcr + index * 0x200; }
uint32_t EventAt(uint32_t index) { return kEvents + index * 0x10; }
int64_t Relative(microseconds d) { return -int64_t(d.count()) * 10; }

void Fresh() {
  Threads().Shutdown();
  std::memset(g_memory.data(), 0, g_memory.size());
  Objects().SetKernelHeap(kHeap, 0x40000);
  Objects().SetGuest(g);
  Objects().Reset();
  Objects().SetWaitLook(std::chrono::seconds(2), std::chrono::seconds(2));  // a wake that is lost shows as 2 s
  for (uint32_t i = 0; i < 16; ++i) g.Store32(PcrAt(i) + kCurrentThread, ThreadAt(i));
}

uint32_t Delay(uint32_t thread, microseconds d, bool alertable = false) {
  return Threads().Delay(g, PcrAt(thread), Relative(d), alertable, 0);
}
uint32_t Wait(uint32_t event, uint32_t thread, microseconds d, bool alertable = false) {
  const int64_t timeout = Relative(d);
  return Objects().WaitForObject(g, EventAt(event), ThreadAt(thread), &timeout, alertable);
}

template <class Call>
void NeverEarly(microseconds d, uint32_t expected, Call call) {
  const auto start = Clock::now();
  const uint32_t status = call();
  CHECK(Clock::now() - start >= d);
  CHECK(status == expected);
}

void TimeOuts() {
  Fresh();
  Objects().InitializeEvent(g, EventAt(0), kSynchronization, 0);
  Objects().InitializeEvent(g, EventAt(1), kSynchronization, 0);
  const uint32_t both[2] = {EventAt(0), EventAt(1)};
  for (const microseconds d : {microseconds(100), microseconds(1000), microseconds(1300), microseconds(2000), microseconds(5000),
                               microseconds(16000)}) {
    for (int i = 0; i < 20; ++i) {
      NeverEarly(d, 0, [&] { return Delay(0, d); });
      NeverEarly(d, 0, [&] { return Delay(0, d, true); });
      NeverEarly(d, kStatusTimeout, [&] { return Wait(0, 0, d); });
      NeverEarly(d, kStatusTimeout, [&] {
        const int64_t timeout = Relative(d);
        return Objects().WaitForObjects(g, 2, both, kWaitAny, ThreadAt(0), &timeout);
      });
    }
  }
}

// A wait ended by its signal leaves the thread's timer armed: the delay that follows still takes its whole time.
void SignalBeforeTimeOut() {
  Fresh();
  Objects().InitializeEvent(g, EventAt(0), kSynchronization, 0);
  for (int i = 0; i < 20; ++i) {
    const uint64_t slept = Objects().wait_counts().slept;
    std::thread signaller([slept] {
      while (Objects().wait_counts().slept == slept) std::this_thread::yield();
      Objects().SetEvent(g, EventAt(0));
    });
    const auto start = Clock::now();
    CHECK(Wait(0, 0, milliseconds(5000)) == 0);
    CHECK(Clock::now() - start < milliseconds(1000));
    CHECK(g.Load32(EventAt(0) + kHeaderSignalState) == 0);
    NeverEarly(milliseconds(8), 0, [&] { return Delay(0, milliseconds(8)); });
    signaller.join();
  }
}

// A signal sent around the time-out ends the wait or stays in the event: never neither, never both.
void SignalMeetsTimeOut() {
  Fresh();
  Objects().InitializeEvent(g, EventAt(0), kSynchronization, 0);
  std::atomic<int> round{-1}, sent{-1};
  constexpr int kRounds = 600;
  std::thread signaller([&] {
    std::mt19937 random(7);
    std::uniform_int_distribution<int> after(0, 3000);
    for (int i = 0; i < kRounds; ++i) {
      while (round.load() < i) std::this_thread::yield();
      for (const auto until = Clock::now() + microseconds(after(random)); Clock::now() < until;) std::this_thread::yield();
      Objects().SetEvent(g, EventAt(0));
      sent.store(i);
    }
  });
  int taken = 0, kept = 0;
  for (int i = 0; i < kRounds; ++i) {
    round.store(i);
    const uint32_t status = Wait(0, 0, microseconds(1500));
    while (sent.load() < i) std::this_thread::yield();
    const uint32_t state = g.Load32(EventAt(0) + kHeaderSignalState);
    CHECK((status == 0 && state == 0) || (status == kStatusTimeout && state == 1));
    ++(status == 0 ? taken : kept);
    g.Store32(EventAt(0) + kHeaderSignalState, 0);
  }
  signaller.join();
  CHECK(taken > 0 && kept > 0);
  std::printf("signal meets time-out, hires %d: %d taken, %d kept for the next wait\n", HiresSleep(), taken, kept);
}

void Apcs() {
  for (uint32_t i = 0; i < 20; ++i) {
    for (const bool object : {false, true}) {
      const uint32_t thread = i % 16;
      Fresh();
      Objects().InitializeEvent(g, EventAt(0), kSynchronization, 0);
      CHECK(Threads().PendingApcs(ThreadAt(thread)) == 0);
      const uint64_t slept = Objects().wait_counts().slept;
      std::thread queue([thread, object, slept] {
        while (object && Objects().wait_counts().slept == slept) std::this_thread::yield();
        std::this_thread::sleep_for(milliseconds(3));
        Threads().QueueIoApc(ThreadAt(thread), 0x82000000, 0, 0, 0);
      });
      const auto start = Clock::now();
      const uint32_t status =
          object ? Wait(0, thread, milliseconds(5000), true) : Delay(thread, milliseconds(5000), true);
      CHECK(status == kStatusUserApc);
      CHECK(Clock::now() - start < milliseconds(1000));
      queue.join();
    }
  }
}

// An APC queued around the start of the delay is not lost.
void ApcMeetsDelay() {
  Fresh();
  std::mt19937 random(11);
  std::uniform_int_distribution<int> after(0, 2000);
  constexpr int kRounds = 200;
  std::atomic<int> round{-1}, sent{-1};
  std::thread queue([&] {
    for (int i = 0; i < kRounds; ++i) {
      while (round.load() < i) std::this_thread::yield();
      for (const auto until = Clock::now() + microseconds(after(random)); Clock::now() < until;) std::this_thread::yield();
      Threads().QueueIoApc(ThreadAt(0), 0x82000000, 0, 0, 0);
      sent.store(i);
    }
  });
  for (int i = 0; i < kRounds; ++i) {
    round.store(i);
    const auto start = Clock::now();
    CHECK(Delay(0, milliseconds(5000), true) == kStatusUserApc);
    CHECK(Clock::now() - start < milliseconds(1000));
    while (sent.load() < i) std::this_thread::yield();
    CHECK(Threads().DeliverApcs(g, PcrAt(0), 0x7F000) == 1);
  }
  queue.join();
}

// A user-mode KAPC ends an alertable delay; an alert with nothing pending does not.
void KapcAndBareAlert() {
  constexpr uint32_t kApc = 0x2000;
  for (const bool apc : {true, false}) {
    Fresh();
    g.Store8(ThreadAt(0) + 0x8B, 1);  // may queue APCs
    Threads().KeInitializeApc(g, kApc, ThreadAt(0), 0, 0, 0x82000000, 1, 0);
    std::thread other([apc] {
      std::this_thread::sleep_for(milliseconds(5));
      if (apc) {
        CHECK(Threads().KeInsertQueueApc(g, kApc, 0, 0) == 1);
      } else {
        Objects().AlertThread(ThreadAt(0));
      }
    });
    const auto start = Clock::now();
    const uint32_t status = Delay(0, milliseconds(apc ? 5000 : 50), true);
    const auto elapsed = Clock::now() - start;
    other.join();
    if (apc) {
      // With the option off the KAPC is seen between two slices.
      CHECK(status == kStatusUserApc && elapsed < milliseconds(1000));
      CHECK(Threads().DeliverApcs(g, PcrAt(0), 0x7F000) == 1);
    } else {
      CHECK(status == 0 && elapsed >= milliseconds(50));
    }
  }
}

// With the option on, a user-mode KAPC ends an alertable wait with a time-out before its next look.
void KapcEndsWait() {
  if (!HiresSleep()) return;
  constexpr uint32_t kApc = 0x2000;
  Fresh();
  Objects().InitializeEvent(g, EventAt(0), kSynchronization, 0);
  g.Store8(ThreadAt(0) + 0x8B, 1);  // may queue APCs
  Threads().KeInitializeApc(g, kApc, ThreadAt(0), 0, 0, 0x82000000, 1, 0);
  const uint64_t slept = Objects().wait_counts().slept;
  std::thread other([slept] {
    while (Objects().wait_counts().slept == slept) std::this_thread::yield();
    CHECK(Threads().KeInsertQueueApc(g, kApc, 0, 0) == 1);
  });
  const auto start = Clock::now();
  CHECK(Wait(0, 0, milliseconds(5000), true) == kStatusUserApc);
  CHECK(Clock::now() - start < milliseconds(1000));
  other.join();
  CHECK(Threads().DeliverApcs(g, PcrAt(0), 0x7F000) == 1);
}

// A guest timer's APC due during a delay ends it, no other thread looking at the timers.
void TimerApcEndsDelay() {
  constexpr uint32_t kHandle = 0x3000, kDue = 0x3010;
  for (const bool set_before : {true, false}) {
    Fresh();
    CHECK(Objects().CreateTimer(g, kHandle, 0, 0) == 0);
    const uint32_t handle = g.Load32(kHandle);
    g.Store64(kDue, uint64_t(Relative(milliseconds(20))));
    const auto set = [handle] {
      CHECK(Objects().NtSetTimerEx(g, handle, kDue, 0x82000000, 0, ThreadAt(0), 0, 0) == 0);
    };
    if (set_before) set();
    std::thread setter([set_before, set] {
      if (set_before) return;
      std::this_thread::sleep_for(milliseconds(5));
      set();
    });
    const auto start = Clock::now();
    CHECK(Delay(0, milliseconds(5000), true) == kStatusUserApc);
    CHECK(Clock::now() - start < milliseconds(1000));
    setter.join();
    CHECK(Threads().DeliverApcs(g, PcrAt(0), 0x7F000) == 1);
  }
}

void NoAllocation() {
  Fresh();
  Objects().InitializeEvent(g, EventAt(0), kSynchronization, 0);
  std::thread([] {
    const auto all = [] {
      Delay(0, milliseconds(1));
      Delay(0, milliseconds(1), true);
      Delay(0, milliseconds(3), true);
      CHECK(Wait(0, 0, milliseconds(1)) == kStatusTimeout);
    };
    all();
    const AllocCounts before = ThreadAllocations();
    for (int i = 0; i < 50; ++i) all();
    const AllocCounts spent = ThreadAllocations() - before;
    CHECK(spent.count == 0 && spent.bytes == 0);
  }).join();
}

// One timer for each thread that sleeps, whatever it sleeps in and however often; none while off.
void OneTimerAThread() {
  Fresh();
  constexpr uint32_t kCount = 8;
  for (uint32_t i = 0; i < kCount; ++i) Objects().InitializeEvent(g, EventAt(i), kSynchronization, 0);
  const uint64_t before = PreciseTimersCreated();
  std::vector<std::thread> threads;
  for (uint32_t i = 0; i < kCount; ++i) {
    threads.emplace_back([i] {
      for (int k = 0; k < 20; ++k) {
        Delay(i, milliseconds(1));
        Delay(i, milliseconds(1), true);
        Wait(i, i, milliseconds(1));
      }
    });
  }
  for (std::thread& t : threads) t.join();
  CHECK(PreciseTimersCreated() - before == (HiresSleep() ? kCount : 0));
}

}  // namespace

int main() {
  CHECK(!HiresSleep());
  for (const bool on : {false, true}) {
    SetHiresSleep(on);
#if defined(_WIN32)
    CHECK(HiresSleep() == on);
#else
    CHECK(!HiresSleep());
#endif
    OneTimerAThread();
    TimeOuts();
    SignalBeforeTimeOut();
    SignalMeetsTimeOut();
    Apcs();
    ApcMeetsDelay();
    KapcAndBareAlert();
    KapcEndsWait();
    TimerApcEndsDelay();
    NoAllocation();
  }
  Threads().Shutdown();
  if (g_failures) {
    std::printf("sys_hires_sleep_tests: %d failure(s)\n", g_failures.load());
    return 1;
  }
  std::printf("sys_hires_sleep_tests: all passed\n");
  return 0;
}
