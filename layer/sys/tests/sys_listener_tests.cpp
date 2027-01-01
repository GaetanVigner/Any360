// Waits on the handle XamNotifyCreateListener returns, with real threads: what a notification releases, what a read
// leaves, the system UI's close with nobody reading, and the loops titles wait in.
// docs/perf/archive/2027-01-01-sys-listener-wake/NOTES.md.
//
//   sys_listener_tests [--timeout-ms N]   N: the time-out of a wait that must be released (the control: no storms)
//   sys_listener_tests --bench [wake]     ns and host heap allocations a call; with wake, blocked round trips too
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
#include "any360/sys/xam.h"

namespace {

using namespace any360::sys;
using Clock = std::chrono::steady_clock;

std::vector<uint8_t> g_memory(0x80000);
const Guest g{g_memory.data()};
constexpr uint32_t kHeap = 0x20000, kId = 0x1100, kParam = 0x1104, kThreads = 0x8000, kThreadStride = 0x200;
constexpr uint32_t kPending = 0xFFFFFFFF, kSuccess = 0;
constexpr uint32_t kStorageChanged = 0x0000000B, kLiveChanged = 0x02000001;
constexpr uint64_t kSystemArea = 1, kLiveArea = 2;
constexpr int64_t kZero = 0;
int64_t g_long = -300'000'000;    // 30 s: how long a wait that must be released may take; --timeout-ms
constexpr int kMostFailures = 3;  // a scenario stops there: each may cost a time-out
std::atomic<int> g_failures{0};

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

using WaitCounts = ObjectManager::WaitCounts;
WaitCounts Counts() { return Objects().wait_counts(); }

uint32_t ThreadAt(uint32_t index) { return kThreads + index * kThreadStride; }

void Fresh() {
  Threads().Shutdown();
  std::memset(g_memory.data(), 0, g_memory.size());
  Objects().SetKernelHeap(kHeap, 0x40000);
  Objects().SetGuest(g);
  Objects().Reset();
  XamState().Reset();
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

void Scenario(const char* name, int rounds, const std::function<void(int)>& round) {
  const int before = g_failures.load();
  const auto start = Clock::now();
  int ran = 0;
  for (; ran < rounds && g_failures.load() - before < kMostFailures; ++ran) {
    Fresh();
    round(ran);
  }
  std::printf("%-58s %5d rounds, %d failure(s), %.1f s\n", name, ran, g_failures.load() - before,
              std::chrono::duration<double>(Clock::now() - start).count());
  std::fflush(stdout);
}

// A listener with nothing queued (one for the system area is made with the sign-in).
uint32_t Listen(uint64_t areas) {
  const uint32_t listener = XamState().NotifyCreateListener(g, areas, 2);
  while (XamState().NotifyGetNext(g, listener, 0, kId, kParam)) {}
  return listener;
}

uint32_t Wait(uint32_t handle, uint32_t thread, int64_t timeout) { return Objects().WaitForHandle(g, handle, thread, &timeout); }

std::function<uint32_t(uint32_t)> WaitOn(uint32_t handle, int64_t timeout = g_long) {
  return [=](uint32_t thread) { return Wait(handle, thread, timeout); };
}

bool Signalled(uint32_t handle) { return Wait(handle, ThreadAt(9), kZero) == kSuccess; }

bool Next(uint32_t listener, uint32_t filter, uint32_t id, uint32_t param) {
  return XamState().NotifyGetNext(g, listener, filter, kId, kParam) == 1 && g.Load32(kId) == id && g.Load32(kParam) == param;
}

void Notification() {
  Waiters waiters(1);
  Scenario("a wait before the notification", 300, [&](int round) {
    const uint32_t listener = Listen(kSystemArea);
    CHECK(!Signalled(listener));
    waiters.Start(0, WaitOn(listener));
    XamState().Notify(kStorageChanged, uint32_t(round));
    CHECK(waiters.Result(0) == kSuccess);
    CHECK(Next(listener, 0, kStorageChanged, uint32_t(round)));
    CHECK(!Signalled(listener));
  });
  Scenario("a wait after the notification", 300, [&](int round) {
    const uint32_t listener = Listen(kSystemArea);
    XamState().Notify(kStorageChanged, uint32_t(round));
    CHECK(Signalled(listener));
    CHECK(Next(listener, 0, kStorageChanged, uint32_t(round)));
    CHECK(!Signalled(listener));
  });
  Scenario("a new listener of the system area holds the sign-in", 10, [&](int) {
    CHECK(Signalled(XamState().NotifyCreateListener(g, kSystemArea, 2)));
    CHECK(!Signalled(XamState().NotifyCreateListener(g, kLiveArea, 2)));
  });
}

void Reads() {
  Scenario("reads: signalled until the last is taken", 10, [&](int) {
    const uint32_t listener = Listen(kSystemArea);
    XamState().Notify(kStorageChanged, 1);
    XamState().Notify(kNotifySystemUi, 2);
    XamState().Notify(kStorageChanged, 3);
    CHECK(Signalled(listener));
    CHECK(Next(listener, 0, kStorageChanged, 1));
    CHECK(Signalled(listener));
    CHECK(Next(listener, kNotifySystemUi, kNotifySystemUi, 2));
    CHECK(Signalled(listener));
    CHECK(Next(listener, 0, kStorageChanged, 3));
    CHECK(!Signalled(listener));
    // Read without a wait.
    XamState().Notify(kStorageChanged, 4);
    CHECK(Next(listener, 0, kStorageChanged, 4));
    CHECK(!Signalled(listener));
  });
  Scenario("a filter that finds nothing does not signal again", 10, [&](int) {
    const uint32_t listener = Listen(kSystemArea);
    XamState().Notify(kStorageChanged, 1);
    CHECK(Signalled(listener));
    CHECK(XamState().NotifyGetNext(g, listener, kNotifySystemUi, kId, kParam) == 0);
    CHECK(!Signalled(listener));
    XamState().Notify(kNotifySystemUi, 0);
    CHECK(Signalled(listener));
    CHECK(Next(listener, kNotifySystemUi, kNotifySystemUi, 0));
    CHECK(Next(listener, 0, kStorageChanged, 1));
  });
}

void TwoListeners() {
  Waiters waiters(2);
  const int64_t brief = -200'000;
  Scenario("two listeners, one area each", 50, [&](int) {
    const uint32_t system = Listen(kSystemArea), live = Listen(kLiveArea);
    waiters.Start(0, WaitOn(system, brief));
    waiters.Start(1, WaitOn(live));
    XamState().Notify(kLiveChanged, 1);
    CHECK(waiters.Result(1) == kSuccess);
    CHECK(waiters.Result(0) == kStatusTimeout);
    CHECK(XamState().NotifyGetNext(g, system, 0, kId, kParam) == 0);
    waiters.Start(0, WaitOn(system));
    XamState().Notify(kStorageChanged, 2);
    CHECK(waiters.Result(0) == kSuccess);
    CHECK(Next(system, 0, kStorageChanged, 2) && Next(live, 0, kLiveChanged, 1));
    CHECK(!Signalled(system) && !Signalled(live));
  });
  Scenario("two listeners of one area: both", 200, [&](int) {
    const uint32_t listeners[] = {Listen(kSystemArea), Listen(kSystemArea | kLiveArea)};
    for (uint32_t i = 0; i < 2; ++i) waiters.Start(i, WaitOn(listeners[i]));
    XamState().Notify(kStorageChanged, 5);
    for (uint32_t i = 0; i < 2; ++i) CHECK(waiters.Result(i) == kSuccess);
    CHECK(Next(listeners[0], 0, kStorageChanged, 5));
    CHECK(Objects().Close(listeners[0]) == 0);
    CHECK(Next(listeners[1], 0, kStorageChanged, 5));
  });
}

// Burnout Paradise 82376230: waits on a listener of the Live area, enumerates its content, waits again. It never reads
// the listener.
void WaitsWithoutReading() {
  Scenario("a loop that never reads: one turn a notification", 5, [&](int) {
    const uint32_t listener = Listen(kLiveArea);
    std::atomic<uint32_t> turns{0};
    std::atomic<bool> stop{false};
    std::thread watcher([&] {
      while (Wait(listener, ThreadAt(0), g_long) == kSuccess && !stop && turns < 1000) {
        ++turns;
        turns.notify_all();
      }
      turns = turns | 0x10000;
      turns.notify_all();
    });
    for (uint32_t posted = 1; posted <= 3; ++posted) {
      XamState().Notify(kLiveChanged, posted);
      turns.wait(posted - 1);
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      CHECK(turns == posted);
    }
    stop = true;
    XamState().Notify(kLiveChanged, 0);
    watcher.join();
  });
}

// The Simpsons Game 827AEFB0: waits without a time-out, reads one notification, waits again. It keeps whether the system
// UI is open, which 827ADD50 waits on.
void ReadsOneAWait() {
  Scenario("a loop that reads one a wait: hears the UI open and close", 200, [&](int) {
    const uint32_t listener = Listen(kSystemArea);
    uint32_t heard = 0, open = 7;
    std::thread storage([&] {
      while (heard < 2 && Wait(listener, ThreadAt(0), g_long) == kSuccess) {
        if (!XamState().NotifyGetNext(g, listener, 0, kId, kParam)) continue;
        ++heard;
        if (g.Load32(kId) == kNotifySystemUi) open = g.Load32(kParam);
      }
    });
    XamState().ShowSigninUI(1, 0);
    storage.join();
    CHECK(heard == 2 && open == 0);
  });
}

// The Simpsons Game 827ADD50 and 8286DAD8: a message box, a listener made after it, then waits without a time-out until
// it reads that the system UI closed.
void UiClose() {
  const auto closed = [](uint32_t listener, uint32_t& turns) {
    while (Wait(listener, ThreadAt(0), g_long) == kSuccess && ++turns < 1000) {
      if (XamState().NotifyGetNext(g, listener, kNotifySystemUi, kId, kParam) && g.Load32(kParam) == 0) return true;
    }
    return false;
  };
  Scenario("the UI's close, a listener made after the message box", 20, [&](int) {
    XamState().SetSystemUiCloseDelay(std::chrono::milliseconds(20));
    const uint64_t looked = Objects().wait_counts().by_looking;
    CHECK(XamState().ShowMessageBoxUI(g, 0, 0) == kErrorSuccess);
    uint32_t turns = 0;
    CHECK(closed(XamState().NotifyCreateListener(g, kSystemArea, 2), turns));
    CHECK(turns <= 2);
    CHECK(Objects().wait_counts().by_looking == looked);
  });
  Waiters waiters(2);
  Scenario("the UI's close, waits asleep before it opens", 20, [&](int) {
    XamState().SetSystemUiCloseDelay(std::chrono::milliseconds(20));
    const uint32_t listener = Listen(kSystemArea), other = Listen(kLiveArea);
    uint32_t turns = 0;
    waiters.Start(1, WaitOn(other, -2'000'000));
    waiters.Start(0, [&](uint32_t) { return closed(listener, turns) ? kSuccess : kStatusTimeout; });
    CHECK(XamState().ShowDeviceSelectorUI(g, 0, 0) == kErrorSuccess);
    CHECK(waiters.Result(0) == kSuccess && turns == 2);
    CHECK(waiters.Result(1) == kStatusTimeout);
  });
  // Nobody reads and only the wait on another area sleeps: it is the one that notices the close.
  Scenario("the UI's close, noticed by a wait on another area", 5, [&](int) {
    XamState().SetSystemUiCloseDelay(std::chrono::milliseconds(20));
    const uint32_t listener = Listen(kSystemArea), other = Listen(kLiveArea);
    waiters.Start(1, WaitOn(other, -2'000'000));
    CHECK(XamState().ShowMessageBoxUI(g, 0, 0) == kErrorSuccess);
    CHECK(waiters.Result(1) == kStatusTimeout);
    const uint32_t object = Objects().Lookup(listener);
    CHECK(g.Load32(object + kHeaderSignalState) == 1);
    CHECK(Next(listener, 0, kNotifySystemUi, 1) && Next(listener, 0, kNotifySystemUi, 0));
  });
  XamState().SetSystemUiCloseDelay(std::chrono::milliseconds(100));
}

void ClosedWhileWaited() {
  Waiters waiters(1);
  Scenario("a listener closed while waited on", 5, [&](int) {
    const uint32_t listener = Listen(kSystemArea), object = Objects().Lookup(listener);
    waiters.Start(0, WaitOn(listener, -3'000'000));
    CHECK(Objects().Close(listener) == 0);
    const uint32_t after = Listen(kSystemArea);
    const bool held = !waiters.Done(0);
    if (held) CHECK(Objects().Lookup(after) != object);
    XamState().Notify(kStorageChanged, 6);
    CHECK(waiters.Result(0) == kStatusTimeout);
    CHECK(Next(after, 0, kStorageChanged, 6));
    if (held) CHECK(Objects().Lookup(XamState().NotifyCreateListener(g, kSystemArea, 2)) == object);
  });
}

// Posted from two threads while a third waits, reads and a fourth makes and closes listeners: every one is read once.
void Storm() {
  Scenario("two posters, a reader, listeners made and closed", 5, [&](int) {
    constexpr uint32_t kEach = 5000;
    const uint32_t listener = Listen(kSystemArea);
    std::atomic<bool> done{false};
    uint64_t sum = 0;
    uint32_t read = 0;
    std::thread reader([&] {
      while (read < 2 * kEach && Wait(listener, ThreadAt(0), g_long) == kSuccess) {
        if (!XamState().NotifyGetNext(g, listener, 0, kId, kParam)) continue;
        ++read;
        sum += g.Load32(kParam);
      }
    });
    std::thread maker([&] {
      while (!done) Objects().Close(XamState().NotifyCreateListener(g, kSystemArea, 2));
    });
    const auto post = [&](uint32_t first) {
      for (uint32_t i = 0; i < kEach; ++i) XamState().Notify(kStorageChanged, first + i);
    };
    std::thread other(post, kEach + 1);
    post(1);
    other.join();
    reader.join();
    done = true;
    maker.join();
    CHECK(read == 2 * kEach && sum == uint64_t(2 * kEach) * (2 * kEach + 1) / 2);
    CHECK(!Signalled(listener));
  });
}

// No handshake between the post and the wait: the post lands before the wait, while it is being listed, or after.
void Racing() {
  Scenario("posts racing waits, no handshake", 5, [&](int) {
    constexpr uint32_t kEach = 20000;
    const uint32_t listener = Listen(kSystemArea);
    std::atomic<uint32_t> read{0};
    const WaitCounts before = Counts();
    std::thread reader([&] {
      for (uint32_t i = 0; i < kEach; ++i) {
        if (Wait(listener, ThreadAt(0), g_long) != kSuccess || !Next(listener, 0, kStorageChanged, i)) break;
        read.store(i + 1);
      }
    });
    for (uint32_t i = 0; i < kEach && g_failures == 0; ++i) {
      XamState().Notify(kStorageChanged, i);
      for (uint32_t spin = i % 97 * 8; spin; --spin) std::atomic_signal_fence(std::memory_order_seq_cst);
      const auto limit = Clock::now() + std::chrono::seconds(30);
      while (read.load() <= i && Clock::now() < limit) std::this_thread::yield();
      CHECK(read.load() > i);
    }
    reader.join();
    CHECK(read == kEach && !Signalled(listener));
    const WaitCounts after = Counts();
    std::printf("  waits: %llu at once, %llu slept\n", (unsigned long long)(after.immediate - before.immediate),
                (unsigned long long)(after.slept - before.slept));
    CHECK(after.slept > before.slept);
    CHECK(after.by_looking == before.by_looking);
  });
}

// Several threads wait on one listener against two posters: each notification read once, none left with a thread asleep.
void ManyWaiters() {
  Scenario("four waiters of one listener, two posters", 5, [&](int) {
    constexpr uint32_t kEach = 5000, kWaiting = 4;
    const uint32_t listener = Listen(kSystemArea);
    std::atomic<uint32_t> read{0};
    std::atomic<uint64_t> sum{0};
    std::atomic<bool> done{false};
    std::vector<std::thread> waiting;
    for (uint32_t w = 0; w < kWaiting; ++w) {
      waiting.emplace_back([&, w] {
        const uint32_t id = kId + 0x100 + 8 * w;
        while (!done && Wait(listener, ThreadAt(w), g_long) == kSuccess) {
          if (done || !XamState().NotifyGetNext(g, listener, 0, id, id + 4)) continue;
          if (g.Load32(id) != kStorageChanged) continue;
          sum += g.Load32(id + 4);
          ++read;
        }
      });
    }
    const auto post = [&](uint32_t first) {
      for (uint32_t i = 0; i < kEach; ++i) XamState().Notify(kStorageChanged, first + i);
    };
    std::thread other(post, kEach + 1);
    post(1);
    other.join();
    const auto limit = Clock::now() + std::chrono::seconds(30);
    while (read < 2 * kEach && Clock::now() < limit) std::this_thread::yield();
    CHECK(read == 2 * kEach && sum == uint64_t(2 * kEach) * (2 * kEach + 1) / 2);
    done = true;
    // One notification ends one wait: posted until every waiter has gone.
    std::atomic<bool> gone{false};
    std::thread releaser([&] {
      while (!gone) {
        XamState().Notify(kNotifySystemUi, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    });
    for (std::thread& t : waiting) t.join();
    gone = true;
    releaser.join();
  });
}

// A title that only polls the handle, without a time-out to sleep in, gets the close on the first poll after it is due.
void PolledClose() {
  Scenario("the UI's close, noticed by a poll of the handle", 5, [&](int) {
    XamState().SetSystemUiCloseDelay(std::chrono::milliseconds(200));
    const uint32_t listener = Listen(kSystemArea);
    CHECK(XamState().ShowMessageBoxUI(g, 0, 0) == kErrorSuccess);
    std::thread poller([&] {
      const auto poll = [&] { return Wait(listener, ThreadAt(0), kZero) == kSuccess; };
      CHECK(poll());  // the open
      CHECK(XamState().NotifyGetNext(g, listener, 0, kId, kParam) == 1 && g.Load32(kParam) == 1);
      CHECK(!poll());
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      CHECK(poll());
    });
    poller.join();
    CHECK(Next(listener, 0, kNotifySystemUi, 0));
  });
  XamState().SetSystemUiCloseDelay(std::chrono::milliseconds(100));
}

// A call made later beside timers: each stays due whatever is done to the other, and a thread whose waits all return at
// once makes it.
std::atomic<int> g_calls{0};

void CallBesideTimers() {
  constexpr uint32_t kSoon = kId + 0x100, kLate = kId + 0x140, kQuiet = kId + 0x20;
  constexpr int64_t kSecond = -10'000'000;
  const auto arm = [] {
    Objects().CreateEvent(g, kQuiet, 0, kNotificationEvent, 0);
    Objects().InitializeTimer(g, kSoon, 0, 0), Objects().InitializeTimer(g, kLate, 0, 0);
    g_calls = 0;
    return g.Load32(kQuiet);
  };
  const auto call = [](int ms) { Objects().CallAt(Clock::now() + std::chrono::milliseconds(ms), [] { ++g_calls; }); };
  // Zero time-out waits only, none of which finds its object signalled.
  const auto waits_until = [](uint32_t quiet, const std::function<bool()>& done) {
    const auto end = Clock::now() + std::chrono::seconds(2);
    while (!done() && Clock::now() < end) CHECK(Wait(quiet, ThreadAt(0), kZero) == kStatusTimeout);
    return done();
  };
  const auto sleep = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
  Scenario("a call to come, a timer armed, cancelled, reinitialised", 5, [&](int) {
    const uint32_t quiet = arm();
    call(100);
    Objects().SetTimer(g, kSoon, kSecond, 0);
    CHECK(Objects().CancelTimer(g, kSoon) == 1);
    Objects().SetTimer(g, kSoon, kSecond, 0);
    Objects().InitializeTimer(g, kSoon, 0, 0);
    Objects().SetTimer(g, kSoon, kSecond / 1000, 0);
    CHECK(waits_until(quiet, [] { return g.Load32(kSoon + kHeaderSignalState) == 1; }));
    CHECK(g_calls == 0);
    CHECK(waits_until(quiet, [] { return g_calls == 1; }));
  });
  Scenario("a call made, a later timer still armed", 5, [&](int) {
    const uint32_t quiet = arm();
    Objects().SetTimer(g, kLate, kSecond * 3 / 10, 0);
    call(20);
    CHECK(waits_until(quiet, [] { return g_calls == 1; }));
    CHECK(g.Load32(kLate + kHeaderSignalState) == 0);
    CHECK(waits_until(quiet, [] { return g.Load32(kLate + kHeaderSignalState) == 1; }));
    CHECK(g_calls == 1);
  });
  Scenario("a call due, one wait that returns at once", 5, [&](int) {
    const uint32_t quiet = arm();
    CHECK(Wait(quiet, ThreadAt(0), kZero) == kStatusTimeout);
    CHECK(Wait(quiet, ThreadAt(0), kZero) == kStatusTimeout);
    call(20);
    sleep(40);
    CHECK(g_calls == 0);
    CHECK(Wait(quiet, ThreadAt(0), kZero) == kStatusTimeout);
    CHECK(g_calls == 1);
  });
  Scenario("a reset drops the call to come", 5, [&](int) {
    arm();
    call(20);
    Fresh();
    const uint32_t quiet = arm();
    sleep(40);
    Objects().Poll(g);
    CHECK(Wait(quiet, ThreadAt(0), kZero) == kStatusTimeout);
    CHECK(g_calls == 0);
  });
}

// A listener among the objects of one wait, and what a blocked wait on a listener costs the host heap.
void SeveralObjects() {
  Waiters waiters(1);
  Scenario("a listener and an event in one wait; no allocation", 50, [&](int) {
    const uint32_t listener = Listen(kSystemArea);
    Objects().CreateEvent(g, kId + 0x20, 0, kSynchronizationEvent, 0);
    const uint32_t event = g.Load32(kId + 0x20);
    const uint32_t objects[] = {Objects().Lookup(event), Objects().Lookup(listener)};
    const auto both = [&](uint32_t thread) { return Objects().WaitForObjects(g, 2, objects, kWaitAny, thread, &g_long); };
    waiters.Start(0, both);
    XamState().Notify(kStorageChanged, 1);
    CHECK(waiters.Result(0) == 1);
    CHECK(Next(listener, 0, kStorageChanged, 1));
    AllocCounts spent{};
    const auto measured = [&](uint32_t thread) {
      const AllocCounts before = ThreadAllocations();
      const uint32_t result = Wait(listener, thread, g_long);
      spent = ThreadAllocations() - before;
      return result;
    };
    waiters.Start(0, measured);
    XamState().Notify(kStorageChanged, 2);
    CHECK(waiters.Result(0) == kSuccess);
    waiters.Start(0, measured);
    XamState().Notify(kStorageChanged, 3);
    CHECK(waiters.Result(0) == kSuccess && spent.count == 0);
  });
}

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
  constexpr uint32_t kCalls = 200000;
  const uint32_t listener = Listen(kSystemArea);
  Time("XNotifyGetNext, nothing queued anywhere", kCalls, [&](uint32_t) { XamState().NotifyGetNext(g, listener, 0, kId, kParam); });
  Time("a notification posted and read", kCalls, [&](uint32_t i) {
    XamState().Notify(kStorageChanged, i);
    XamState().NotifyGetNext(g, listener, 0, kId, kParam);
  });
  XamState().Notify(kStorageChanged, 0);
  Time("XNotifyGetNext, a filter that finds nothing", kCalls, [&](uint32_t) {
    XamState().NotifyGetNext(g, listener, kNotifySystemUi, kId, kParam);
  });
}

// A round trip between two blocked threads, each woken by the other: through two listeners (notification, wait, read),
// and through two synchronization events (set, wait).
void BenchWake() {
  constexpr uint32_t kTrips = 20000;
  for (const bool listeners : {false, true}) {
    Fresh();
    uint32_t there, back;
    if (listeners) {
      there = Listen(kSystemArea), back = Listen(kLiveArea);
    } else {
      Objects().CreateEvent(g, kId + 0x20, 0, kSynchronizationEvent, 0);
      Objects().CreateEvent(g, kId + 0x24, 0, kSynchronizationEvent, 0);
      there = g.Load32(kId + 0x20), back = g.Load32(kId + 0x24);
    }
    const auto post = [&](uint32_t handle, uint32_t id) {
      if (listeners) {
        XamState().Notify(id, 0);
      } else {
        Objects().NtSetEvent(g, handle, 0);
      }
    };
    const auto take = [&](uint32_t listener, uint32_t thread) {
      if (Wait(listener, ThreadAt(thread), g_long) != kSuccess) return false;
      if (listeners) XamState().NotifyGetNext(g, listener, 0, kId + 0x40 + 8 * thread, kId + 0x44 + 8 * thread);
      return true;
    };
    std::thread echo([&] {
      for (uint32_t i = 0; i < kTrips && take(there, 1); ++i) post(back, kLiveChanged);
    });
    const auto start = Clock::now();
    for (uint32_t i = 0; i < kTrips; ++i) {
      post(there, kStorageChanged);
      CHECK(take(back, 0));
    }
    const double ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count() / kTrips;
    echo.join();
    std::printf("%-58s %10.1f ns\n", listeners ? "round trip, two blocked threads, notifications" : "round trip, two blocked threads, events", ns);
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && !std::strcmp(argv[1], "--bench")) {
    Bench();
    if (argc > 2) BenchWake();
    return 0;
  }
  const bool control = argc > 2 && !std::strcmp(argv[1], "--timeout-ms");
  if (control) g_long = -10'000 * int64_t(std::atoi(argv[2]));
  // Looks far apart: a wait ends on its signal, not on a look that happens to find the state.
  Objects().SetWaitLook(std::chrono::milliseconds(500), std::chrono::milliseconds(500));
  Notification();
  Reads();
  TwoListeners();
  WaitsWithoutReading();
  ReadsOneAWait();
  UiClose();
  ClosedWhileWaited();
  PolledClose();
  CallBesideTimers();
  SeveralObjects();
  if (!control) Storm(), Racing(), ManyWaiters();
  Fresh();
  if (g_failures) {
    std::printf("%d failure(s)\n", g_failures.load());
    return 1;
  }
  std::printf("listeners: all passed\n");
  return 0;
}
