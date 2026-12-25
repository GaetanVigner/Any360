// Critical sections between real threads: a Leave with a thread waiting hands the section to it, with the lock count,
// recursion, owner and signal state of the kernel's protocol at each step.
//
//   sys_section_tests                      the scenarios
//   sys_section_tests --pair [times]       the pair of PollWithSectionHeldTests with nothing asked of the lock count
//   sys_section_tests --bench [ms] [free]  waits by threads, hold time and processors for each way to wait, and the
//                                          time and heap allocations of a free section (free: only those)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/threading.h"

#ifdef _WIN32
extern "C" __declspec(dllimport) void* __stdcall GetCurrentThread();
extern "C" __declspec(dllimport) unsigned long __stdcall SuspendThread(void* thread);
extern "C" __declspec(dllimport) unsigned long __stdcall ResumeThread(void* thread);
extern "C" __declspec(dllimport) uintptr_t __stdcall SetThreadAffinityMask(void* thread, uintptr_t mask);
#else
#include <csignal>
#include <pthread.h>
#include <sched.h>
#endif

namespace {

using namespace any360::sys;
using namespace std::chrono;
using Clock = steady_clock;

std::vector<uint8_t> g_memory(0x80000);
const Guest g{g_memory.data()};
constexpr uint32_t kHeap = 0x20000, kSection = 0x1000, kOwnerWord = 0x1100, kPcrs = 0x4000, kThreads = 0x8000;
constexpr uint32_t kSignal = 4, kLockCount = 0x10, kRecursion = 0x14, kOwner = 0x18;
constexpr auto kPatience = seconds(5);
int g_failures = 0;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

uint32_t Pcr(uint32_t i) { return kPcrs + i * 0x300; }
uint32_t ThreadAt(uint32_t i) { return kThreads + i * 0x200; }

void Fresh(uint32_t spin_count = 0) {
  Threads().Shutdown();
  std::memset(g_memory.data(), 0, g_memory.size());
  Objects().SetKernelHeap(kHeap, 0x40000);
  Objects().SetGuest(g);
  Objects().Reset();
  for (uint32_t i = 0; i < 8; ++i) g.Store32(Pcr(i) + 0x100, ThreadAt(i));
  RtlInitializeCriticalSectionAndSpinCount(g, kSection, spin_count);
}

void Enter(uint32_t i) { RtlEnterCriticalSection(g, Pcr(i), kSection); }
void Leave(uint32_t i) { RtlLeaveCriticalSection(g, Pcr(i), kSection); }
uint32_t TryEnter(uint32_t i) { return RtlTryEnterCriticalSection(g, Pcr(i), kSection); }

int32_t Count() { return reinterpret_cast<std::atomic<int32_t>*>(g.host(kSection + kLockCount))->load(); }
uint32_t Word(uint32_t at) {
  return __builtin_bswap32(reinterpret_cast<std::atomic<uint32_t>*>(g.host(at))->load());
}
void StoreWord(uint32_t at, uint32_t v) {
  reinterpret_cast<std::atomic<uint32_t>*>(g.host(at))->store(__builtin_bswap32(v));
}

bool Until(const std::function<bool()>& what) {
  const auto end = Clock::now() + kPatience;
  while (!what()) {
    if (Clock::now() > end) return false;
    std::this_thread::yield();
  }
  return true;
}

// The five fields after each call, written out.
void ValuesTests() {
  Fresh(1000);  // 1000 tries: four times 256
  const auto is = [](int32_t count, uint32_t recursion, uint32_t owner, uint32_t signal) {
    return g.Load8(kSection) == 1 && g.Load8(kSection + 1) == 4 && Count() == count &&
           Word(kSection + kRecursion) == recursion && Word(kSection + kOwner) == owner && Word(kSection + kSignal) == signal;
  };
  CHECK(is(-1, 0, 0, 0));
  Enter(0);
  CHECK(is(0, 1, 0x8000, 0));
  Enter(0);
  CHECK(is(1, 2, 0x8000, 0));
  CHECK(TryEnter(0) == 1 && is(2, 3, 0x8000, 0));
  CHECK(TryEnter(1) == 0 && is(2, 3, 0x8000, 0));
  Leave(0);
  CHECK(is(1, 2, 0x8000, 0));
  Leave(0);
  CHECK(is(0, 1, 0x8000, 0));
  Leave(0);
  CHECK(is(-1, 0, 0, 0));
  CHECK(TryEnter(1) == 1 && is(0, 1, 0x8200, 0));
  // A waiter counted that does not sleep yet: the last Leave leaves the event set for it, and nobody else gets in.
  reinterpret_cast<std::atomic<int32_t>*>(g.host(kSection + kLockCount))->store(1);
  Leave(1);
  CHECK(is(0, 0, 0, 1));
  CHECK(TryEnter(0) == 0 && is(0, 0, 0, 1));
}

// One owner, entered three times, then three waiters: every state on the way.
void StatesTests(uint32_t spin_count) {
  Fresh(spin_count);
  Enter(0), Enter(0);
  CHECK(TryEnter(0) == 1);
  CHECK(Count() == 2 && Word(kSection + kRecursion) == 3 && Word(kSection + kOwner) == ThreadAt(0));
  std::atomic<uint32_t> held{0}, go{0};  // thread i holds it: bit i; may leave: go >= i
  std::vector<std::thread> waiters;
  for (uint32_t i = 1; i <= 3; ++i) {
    waiters.emplace_back([&, i] {
      Enter(i);
      held |= 1u << i;
      Until([&] { return go >= i; });
      Leave(i);
    });
    CHECK(Until([&] { return Count() == int32_t(2 + i); }));
    // The waiters take it in the order they came to sleep on it.
    std::this_thread::sleep_for(milliseconds(20));
  }
  CHECK(TryEnter(4) == 0 && Count() == 5);
  Leave(0), Leave(0);
  CHECK(Count() == 3 && Word(kSection + kRecursion) == 1 && Word(kSection + kOwner) == ThreadAt(0));
  CHECK(Word(kSection + kSignal) == 0 && held == 0);
  Leave(0);
  for (uint32_t i = 1; i <= 3; ++i) {
    CHECK(Until([&] { return held == (2u << i) - 2; }));
    CHECK(Count() == int32_t(3 - i) && Word(kSection + kRecursion) == 1 && Word(kSection + kOwner) == ThreadAt(i));
    CHECK(Word(kSection + kSignal) == 0);
    CHECK(TryEnter(0) == 0);
    go = i;
  }
  for (std::thread& t : waiters) t.join();
  CHECK(Count() == -1 && Word(kSection + kRecursion) == 0 && Word(kSection + kOwner) == 0 && Word(kSection + kSignal) == 0);
}

void Pin(uint32_t processors) {
#ifdef _WIN32
  SetThreadAffinityMask(GetCurrentThread(), (uintptr_t(1) << processors) - 1);
#else
  cpu_set_t set;
  CPU_ZERO(&set);
  for (uint32_t i = 0; i < processors; ++i) CPU_SET(i, &set);
  pthread_setaffinity_np(pthread_self(), sizeof set, &set);
#endif
}

#ifdef _WIN32
// Stops a thread wherever it is, until Thaw.
struct Frozen {
  void* thread;
  explicit Frozen(std::thread& t) : thread(t.native_handle()) { SuspendThread(thread); }
  void Thaw() { ResumeThread(thread); }
};
#else
std::atomic<bool> g_frozen{false}, g_thaw{false};
struct Frozen {
  explicit Frozen(std::thread& t) {
    g_frozen = g_thaw = false;
    std::signal(SIGUSR1, [](int) {
      g_frozen = true;
      while (!g_thaw) {
      }
    });
    pthread_kill(t.native_handle(), SIGUSR1);
    while (!g_frozen) std::this_thread::yield();
  }
  void Thaw() { g_thaw = true; }
};
#endif

// A waiter counted and still looking for its turn, stopped right there: the section left goes to it all the same, not
// to the thread that leaves and enters again.
void StoppedWaiterTests() {
  Fresh();
  SetSectionSpin(seconds(10));
  Enter(0);
  std::atomic<bool> first{false}, again{false}, leave{false};
  std::thread waiter([&] {
    Enter(1);
    first = true;
    Until([&] { return leave.load(); });
    Leave(1);
  });
  const bool counted = Until([] { return Count() == 1; });
  CHECK(counted);
  if (!counted) {
    Leave(0);
    leave = true;
    waiter.join();
    return SetSectionSpin(microseconds(5));
  }
  std::this_thread::sleep_for(milliseconds(50));
  Frozen frozen(waiter);
  Leave(0);
  CHECK(Count() == 0 && Word(kSection + kSignal) == 0);  // given, not left for whoever comes
  CHECK(TryEnter(0) == 0);
  std::thread leaver([&] {
    Enter(0);
    again = true;
    Leave(0);
  });
  std::this_thread::sleep_for(milliseconds(100));
  CHECK(!again);
  frozen.Thaw();
  CHECK(Until([&] { return first.load(); }));
  leave = true;
  waiter.join(), leaver.join();
  CHECK(again && Count() == -1 && Word(kSection + kSignal) == 0);
  SetSectionSpin(microseconds(5));
}

// A thread that waits for another to give up ownership, and keeps the section but for a moment each time round (leave,
// enter, look, yield with the section held). The other has to enter the section twice to give it up.
bool PollWithSectionHeld(uint32_t processors) {
  Fresh();
  StoreWord(kOwnerWord, ThreadAt(1));
  Enter(0);
  std::atomic<uint32_t> takes{0};
  std::thread releaser([&] {
    Pin(processors);
    Enter(1);
    ++takes;
    Leave(1);
    Enter(1);
    StoreWord(kOwnerWord, 0xFFFFFFFF);
    ++takes;
    Leave(1);
  });
  uint32_t rounds = 0, handed = 0, passed_over = 0;  // rounds left with the releaser waiting
  while (Word(kOwnerWord) != 0xFFFFFFFF) {
    if (takes < 2 && !Until([&] { return Count() >= 1 || takes == 2; })) {
      CHECK(!"the releaser is counted among the section's waiters");
      break;
    }
    const uint32_t before = takes;
    const bool waited_for = Count() >= 1;
    Leave(0);
    if (!waited_for || before != takes || !TryEnter(0)) Enter(0);
    rounds += waited_for;
    if (waited_for) (takes > before ? handed : passed_over) += 1;
    std::this_thread::yield();
  }
  Leave(0);
  releaser.join();
  // Its two takes may fall in one round: it enters again before the poller asks.
  const bool right = takes == 2 && rounds >= 1 && handed == rounds;
  if (!right) std::printf("%u takes, %u rounds waited for, %u handed over, passed over %u\n", takes.load(), rounds, handed, passed_over);
  return right;
}

void PollWithSectionHeldTests() {
  for (const uint32_t processors : {2u, 4u, 16u}) {
    for (const auto& [spin, times] : {std::pair{5000, 2000}, std::pair{0, 500}, std::pair{100000, 500}}) {
      SetSectionSpin(nanoseconds(spin));
      int right = 0;
      std::thread([&, times = times] {
        Pin(processors);
        while (right < times && PollWithSectionHeld(processors)) ++right;
      }).join();
      CHECK(right == times);
      if (right != times) return SetSectionSpin(microseconds(5));
    }
  }
  SetSectionSpin(microseconds(5));
}

// The same pair with nothing asked of the lock count, so any section will do: the rounds the poller goes through and
// the time until the other thread has given up ownership; 2 s at most each.
void PairRuns(int times) {
  for (const uint32_t processors : {2u, 4u, 16u}) {
    std::vector<uint32_t> rounds, spent;
    int never = 0;
    for (int n = 0; n < times && never < 20; ++n) {
      Fresh();
      StoreWord(kOwnerWord, ThreadAt(1));
      uint32_t round = 0;
      std::atomic<bool> polling{false};
      const auto start = Clock::now();
      std::thread poller([&] {
        Pin(processors);
        Enter(0);
        polling = true;
        while (Word(kOwnerWord) != 0xFFFFFFFF && Clock::now() - start < seconds(2)) {
          std::this_thread::yield();
          Leave(0);
          Enter(0);
          ++round;
        }
        never += Word(kOwnerWord) != 0xFFFFFFFF;
        Leave(0);
      });
      std::thread releaser([&] {
        Pin(processors);
        while (!polling) std::this_thread::yield();
        Enter(1), Leave(1);
        Enter(1);
        StoreWord(kOwnerWord, 0xFFFFFFFF);
        Leave(1);
      });
      poller.join(), releaser.join();
      rounds.push_back(round);
      spent.push_back(uint32_t(duration_cast<microseconds>(Clock::now() - start).count()));
    }
    const auto at = [](std::vector<uint32_t>& v, double p) {
      std::sort(v.begin(), v.end());
      return v[size_t(p * double(v.size() - 1))];
    };
    std::printf("%2u processors, %zu pairs, %d not done in 2 s | rounds median %u 99%% %u worst %u | time median %u 99%% %u worst %u us\n",
                processors, rounds.size(), never, at(rounds, .5), at(rounds, .99), at(rounds, 1), at(spent, .5), at(spent, .99),
                at(spent, 1));
  }
}

// A waiter counted by the section and then left alone: `held` says when its Enter came back.
struct Waiting {
  std::atomic<bool> held{false};
  std::thread thread;
  explicit Waiting(uint32_t i) : thread([this, i] {
    const uint64_t caller = 0x82001234;
    RtlEnterCriticalSection(g, Pcr(i), kSection, &caller);
    held = true;
    Leave(i);
  }) {}
};

// The wait is not alertable: an APC queued to the waiter stays queued, and Enter comes back only with the section.
void ApcTests() {
  Fresh();
  Enter(0);
  Waiting waiter(1);
  CHECK(Until([] { return Count() == 1; }));
  for (int i = 0; i < 20; ++i) {
    Threads().QueueApcTo(ThreadAt(1), 0x5000, 0, 0, 0);
    std::this_thread::sleep_for(milliseconds(2));
    CHECK(!waiter.held && Count() == 1 && Word(kSection + kOwner) == ThreadAt(0));
  }
  CHECK(Threads().PendingApcs(ThreadAt(1)) == 20);
  Leave(0);
  CHECK(Until([&] { return waiter.held.load(); }));
  waiter.thread.join();
  CHECK(Count() == -1 && Threads().PendingApcs(ThreadAt(1)) == 20);
}

// A section a title sets up in memory by itself: the lock count at -1, the event's header with nothing but its type.
// Whatever the type, it lets one waiter in at a time, time after time.
void HandMadeSectionTests() {
  for (const uint8_t type : {uint8_t(1), uint8_t(0), uint8_t(2), uint8_t(5)}) {
    Fresh();
    std::memset(g.host(kSection), 0, 28);
    g.Store8(kSection, type);
    StoreWord(kSection + kLockCount, 0xFFFFFFFF);
    std::vector<std::string> lines;
    SetSectionLog([&](const std::string& line) { lines.push_back(line); });
    Enter(0), Leave(0);
    CHECK(lines.empty());  // nobody waited
    for (int round = 0; round < 3; ++round) {
      Enter(0);
      Waiting waiter(1);
      CHECK(Until([] { return Count() == 1; }));
      std::this_thread::sleep_for(milliseconds(5));
      CHECK(!waiter.held);
      Leave(0);
      CHECK(Until([&] { return waiter.held.load(); }));
      waiter.thread.join();
      CHECK(Count() == -1 && Word(kSection + kSignal) == 0 && g.Load8(kSection) == 1);
    }
    g.Store8(kSection, type);  // as the title made it, for six threads at once
    int inside = 0, most = 0, takes = 0;
    std::vector<std::thread> threads;
    for (uint32_t i = 0; i < 6; ++i) {
      threads.emplace_back([&, i] {
        for (int n = 0; n < 2000; ++n) {
          Enter(i);
          most = std::max(most, ++inside), ++takes;
          if (n % 50 == 0) std::this_thread::yield();
          --inside;
          Leave(i);
        }
      });
    }
    for (std::thread& t : threads) t.join();
    CHECK(most == 1 && inside == 0 && takes == 12000);
    CHECK(Count() == -1 && Word(kSection + kSignal) == 0);
    SetSectionLog(nullptr);
    CHECK(lines.size() == (type == 1 ? 0u : 1u));
    if (type != 1 && !lines.empty()) {
      CHECK(lines[0].find("00001000 waited for from 82001234") != std::string::npos);
    }
  }
}

// The title ends while a thread waits: the wait never comes back, whatever happens to the section. Last: nothing waits
// for anything after it in this process.
void ShutdownTests() {
  Fresh();
  Enter(0);
  static std::atomic<bool> held{false};
  std::thread([] {
    Enter(1);
    held = true;
  }).detach();
  CHECK(Until([] { return Count() == 1; }));
  std::this_thread::sleep_for(milliseconds(20));
  BeginShutdown();
  std::this_thread::sleep_for(milliseconds(50));
  Leave(0);
  std::this_thread::sleep_for(milliseconds(50));
  CHECK(!held);
}

// Many threads, a counter only the section guards.
void ExclusionTests() {
  for (const int64_t spin : {0, 5000, 100000}) {
    Fresh(spin ? 256 : 0);
    SetSectionSpin(nanoseconds(spin));
    uint64_t counter = 0;
    std::vector<std::thread> threads;
    for (uint32_t i = 0; i < 6; ++i) {
      threads.emplace_back([&, i] {
        for (int n = 0; n < 5000; ++n) {
          if (n % 7 != 0) {
            Enter(i);
          } else if (!TryEnter(i)) {
            continue;
          }
          if (n % 5 == 0) Enter(i), Leave(i);
          ++counter;
          Leave(i);
        }
      });
    }
    for (std::thread& t : threads) t.join();
    CHECK(counter >= 6 * 4285 && counter <= 6 * 5000);
    CHECK(Count() == -1 && Word(kSection + kOwner) == 0 && Word(kSection + kSignal) == 0);
  }
  SetSectionSpin(microseconds(5));
}

// --- bench ---

// The wait the layer had before: a try each yield, nothing counted, nothing handed over.
void YieldEnter(uint32_t i) {
  auto& count = *reinterpret_cast<std::atomic<int32_t>*>(g.host(kSection + kLockCount));
  for (int32_t expected = -1; !count.compare_exchange_strong(expected, 0); expected = -1) std::this_thread::yield();
  g.Store32(kSection + kOwner, ThreadAt(i));
  g.Store32(kSection + kRecursion, 1);
}

struct Way {
  const char* name;
  void (*enter)(uint32_t);
  int64_t spin_ns;
};
constexpr Way kWays[] = {{"yield loop", YieldEnter, 0}, {"hand over", Enter, 0},           {"2 us, hand over", Enter, 2000},
                         {"5 us, hand over", Enter, 5000}, {"20 us, hand over", Enter, 20000}};

void Work(nanoseconds length) {
  const auto end = Clock::now() + length;
  while (Clock::now() < end) {
  }
}

double At(std::vector<uint32_t>& v, double p) {
  if (v.empty()) return 0;
  const auto at = v.begin() + ptrdiff_t(p * double(v.size() - 1));
  std::nth_element(v.begin(), at, v.end());
  return *at / 1e3;
}

void Convoy(const Way& way, uint32_t threads, uint32_t processors, nanoseconds hold, nanoseconds between, milliseconds length) {
  Fresh();
  SetSectionSpin(nanoseconds(way.spin_ns));
  std::vector<std::vector<uint32_t>> waits(threads);
  std::atomic<bool> go{false}, stop{false};
  std::vector<std::thread> workers;
  for (uint32_t i = 0; i < threads; ++i) {
    waits[i].reserve(1 << 20);
    workers.emplace_back([&, i] {
      Pin(processors);
      std::minstd_rand draw(i + 1);
      while (!go) std::this_thread::yield();
      while (!stop) {
        const auto start = Clock::now();
        way.enter(i);
        if (waits[i].size() < waits[i].capacity()) waits[i].push_back(uint32_t(duration_cast<nanoseconds>(Clock::now() - start).count()));
        Work(hold);
        Leave(i);
        Work(between / 2 + nanoseconds(draw() % uint32_t(between.count())));
      }
    });
  }
  go = true;
  std::this_thread::sleep_for(length);
  stop = true;
  for (std::thread& t : workers) t.join();
  std::vector<uint32_t> all;
  size_t least = ~size_t(0), most = 0;
  for (const auto& w : waits) {
    all.insert(all.end(), w.begin(), w.end());
    least = std::min(least, w.size()), most = std::max(most, w.size());
  }
  const double takes = double(all.size()) / duration<double>(length).count();
  const double median = At(all, .5), p99 = At(all, .99), worst = At(all, 1);
  std::printf("%2u processors, %u threads, held %5.1f us, %5.1f us between | %-16s | wait median %8.2f  99%% %8.2f  worst "
              "%9.2f us | %8.0f takes/s, least served %3.0f%% of the most\n",
              processors, threads, hold.count() / 1e3, between.count() / 1e3, way.name, median, p99, worst, takes,
              most ? 100.0 * double(least) / double(most) : 0.0);
}

// The time the releaser of PollWithSectionHeldTests needs, `held` the time the poller keeps the section each round.
void PollBench(const Way& way, uint32_t processors, nanoseconds held) {
  Fresh();
  SetSectionSpin(nanoseconds(way.spin_ns));
  std::vector<uint32_t> times;
  for (int n = 0; n < 200; ++n) {
    StoreWord(kOwnerWord, ThreadAt(1));
    std::atomic<bool> polling{false};
    std::thread releaser([&] {
      Pin(processors);
      while (!polling) std::this_thread::yield();
      const auto start = Clock::now();
      way.enter(1), Leave(1);
      way.enter(1);
      StoreWord(kOwnerWord, 0xFFFFFFFF);
      Leave(1);
      times.push_back(uint32_t(std::min<int64_t>(duration_cast<nanoseconds>(Clock::now() - start).count(), 0xFFFFFFFF)));
    });
    std::thread poller([&] {
      Pin(processors);
      way.enter(0);
      polling = true;
      while (Word(kOwnerWord) != 0xFFFFFFFF) {
        if (held < microseconds(200)) Work(held);
        else std::this_thread::sleep_for(held);
        Leave(0);
        way.enter(0);
      }
      Leave(0);
    });
    releaser.join(), poller.join();
  }
  const double median = At(times, .5), p99 = At(times, .99), worst = At(times, 1);
  std::printf("%2u processors, polled with the section held %6.1f us a round | %-16s | to give up ownership: median %9.2f  "
              "99%% %9.2f  worst %9.2f us\n", processors, held.count() / 1e3, way.name, median, p99, worst);
}

void FreeBench() {
  Fresh();
  const auto row = [](const char* name, auto&& call) {
    double best = 1e9;
    const auto before = ThreadAllocations();
    for (int repeat = 0; repeat < 15; ++repeat) {
      const auto start = Clock::now();
      for (int n = 0; n < 1'000'000; ++n) call();
      best = std::min(best, duration<double, std::nano>(Clock::now() - start).count() / 1e6);
    }
    const auto spent = ThreadAllocations() - before;
    std::printf("%-44s %7.2f ns, %llu bytes, %llu allocations\n", name, best,
                (unsigned long long)spent.bytes, (unsigned long long)spent.count);
  };
  row("free section: Enter + Leave", [] { Enter(0), Leave(0); });
  row("free section, the yield loop's: Enter + Leave", [] { YieldEnter(0), Leave(0); });
  row("free section: TryEnter + Leave", [] { TryEnter(0), Leave(0); });
  Enter(0);
  row("section of one's own: Enter + Leave", [] { Enter(0), Leave(0); });
  row("section of another: TryEnter", [] { TryEnter(1); });
  Leave(0);
}

void Bench(milliseconds length) {
  const uint32_t all = std::min(16u, std::max(1u, std::thread::hardware_concurrency()));
  for (const uint32_t processors : {4u, all})
    for (const uint32_t threads : {2u, 4u, 6u})
      for (const auto& [hold, between] : {std::pair{nanoseconds(300), nanoseconds(3000)}, std::pair{nanoseconds(300), nanoseconds(300)},
                                          std::pair{nanoseconds(50000), nanoseconds(100000)}, std::pair{nanoseconds(1000000), nanoseconds(1000000)}})
        for (const Way& way : kWays) Convoy(way, threads, processors, hold, between, length);
  for (const uint32_t processors : {4u, all})
    for (const nanoseconds held : {nanoseconds(500), nanoseconds(1000000)})
      for (const Way& way : kWays) PollBench(way, processors, held);
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc > 1 && !std::strcmp(argv[1], "--bench")) {
    FreeBench();
    if (argc > 3) return 0;
    Bench(milliseconds(argc > 2 ? std::atoi(argv[2]) : 500));
    return 0;
  }
  if (argc > 1 && !std::strcmp(argv[1], "--pair")) {
    PairRuns(argc > 2 ? std::atoi(argv[2]) : 2000);
    return 0;
  }
  ValuesTests();
  StoppedWaiterTests();
  StatesTests(0);
  StatesTests(65280);
  PollWithSectionHeldTests();
  ExclusionTests();
  ApcTests();
  HandMadeSectionTests();
  ShutdownTests();
  std::printf("sys_section_tests: %d failing\n", g_failures);
  std::_Exit(g_failures ? 1 : 0);  // a thread of ShutdownTests is parked for good
}
