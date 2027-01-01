// Waits on one object that return at once (already signalled, or a zero time-out), with real threads: the results of
// every type of object, one winner a signal and no signal lost among threads that take, wait, wait on all, set, reset
// and release, a handle closed and its block asked for again in the middle of a call, a wait on all that loses an
// object half way, due timers, the wait counts and their log, host allocations.
// docs/perf/archive/2027-01-01-sys-wait-fastpath/NOTES.md.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef CreateEvent
#undef CreateSemaphore
#undef CreateMutant
#else
#include <signal.h>
#include <sys/mman.h>
#endif

namespace {

using namespace any360::sys;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr size_t kPage = 0x1000, kSize = 0x80000;
constexpr uint32_t kHeap = 0x20000, kHeapSize = 0x40000, kOut = 0x1100, kThreads = 0x8000;
constexpr uint32_t kNotification = 0, kSynchronization = 1;
constexpr uint32_t kPageA = 0x4000, kPageB = 0x5000;
constexpr int64_t kZero = 0;
constexpr int kEveryRoute = 200;  // waits enough for a thread to go by every route a wait at once has

uint8_t* g_memory = nullptr;
Guest g{nullptr};
std::atomic<int> g_failures{0};

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

// --- guest memory with pages made read-only: a write runs `g_on_fault` once, on the writing thread, then goes on ---

std::function<void()> g_on_fault;
std::atomic<bool> g_armed{false};

void Protect(uint32_t page, bool writable) {
#ifdef _WIN32
  DWORD before = 0;
  VirtualProtect(g_memory + page, kPage, writable ? PAGE_READWRITE : PAGE_READONLY, &before);
#else
  mprotect(g_memory + page, kPage, writable ? PROT_READ | PROT_WRITE : PROT_READ);
#endif
}

bool Faulted(uint8_t* at) {
  if (at < g_memory || at >= g_memory + kSize) return false;
  if (g_armed.exchange(false)) g_on_fault();
  Protect(uint32_t(at - g_memory) & ~uint32_t(kPage - 1), true);
  return true;
}

#ifdef _WIN32
LONG CALLBACK OnFault(EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD* record = info->ExceptionRecord;
  if (record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || record->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
  return Faulted(reinterpret_cast<uint8_t*>(record->ExceptionInformation[1])) ? EXCEPTION_CONTINUE_EXECUTION
                                                                            : EXCEPTION_CONTINUE_SEARCH;
}
void MapMemory() {
  g_memory = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  AddVectoredExceptionHandler(1, &OnFault);
}
#else
void OnFault(int, siginfo_t* info, void*) {
  if (!Faulted(static_cast<uint8_t*>(info->si_addr))) signal(SIGSEGV, SIG_DFL);
}
void MapMemory() {
  g_memory = static_cast<uint8_t*>(mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
  struct sigaction action {};
  action.sa_sigaction = &OnFault;
  action.sa_flags = SA_SIGINFO;
  sigaction(SIGSEGV, &action, nullptr);
}
#endif

uint32_t ThreadAt(uint32_t index) { return kThreads + index * 0x200; }
uint32_t State(uint32_t object) { return g.Load32(object + kHeaderSignalState); }
uint32_t Take(uint32_t object, uint32_t thread = ThreadAt(0)) { return Objects().WaitForObject(g, object, thread, &kZero); }

void Fresh() {
  Threads().Shutdown();
  std::memset(g_memory, 0, kSize);
  Objects().SetKernelHeap(kHeap, kHeapSize);
  Objects().SetGuest(g);
  Objects().Reset();
  Objects().SetWaitLook(milliseconds(500), milliseconds(500));
}

void Section(const char* name, const std::function<void()>& run) {
  const int before = g_failures;
  const auto start = Clock::now();
  Fresh();
  run();
  std::printf("%-52s %d failure(s), %.1f s\n", name, g_failures - before,
              std::chrono::duration<double>(Clock::now() - start).count());
  std::fflush(stdout);
}

uint32_t NewEvent(uint32_t type, uint32_t state) {
  CHECK(Objects().CreateEvent(g, kOut, 0, type, state) == 0);
  return g.Load32(kOut);
}

// --- what each type of object answers ---

void EveryType() {
  const uint32_t me = ThreadAt(0), other = ThreadAt(1);
  const uint32_t event = kPageA, semaphore = kPageA + 0x40, timer = kPageA + 0x80, mutant = kPageA + 0xC0, thread = kPageA + 0x100;
  const auto counts = Objects().wait_counts();
  uint64_t taken = 0;
  Objects().WaitForObject(g, event, me, &kZero);  // the first uses: the thread's own state, the list of timers
  Objects().InitializeTimer(g, timer, 1, 0);
  Objects().SetTimer(g, timer, -10'000'000, 0);
  Objects().CancelTimer(g, timer);
  const AllocCounts before = ThreadAllocations();
  for (int i = 0; i < kEveryRoute; ++i) {
    Objects().InitializeEvent(g, event, kNotificationEvent, 0);
    CHECK(Take(event) == kStatusTimeout);
    CHECK(Objects().SetEvent(g, event) == 0 && Objects().SetEvent(g, event) == 1);
    CHECK(Take(event) == 0 && Objects().WaitForObject(g, event, me, nullptr) == 0 && State(event) == 1);
    CHECK(Objects().ResetEvent(g, event) == 1 && Objects().ResetEvent(g, event) == 0 && Take(event) == kStatusTimeout);
    Objects().InitializeEvent(g, event, kSynchronizationEvent, 1);
    CHECK(Take(event) == 0 && State(event) == 0 && Take(event) == kStatusTimeout);
    CHECK(Objects().SetEvent(g, event) == 0 && Objects().PulseEvent(g, event) == 1 && Objects().PulseEvent(g, event) == 0);
    CHECK(Take(event) == kStatusTimeout);
    uint32_t status = 1;
    Objects().InitializeSemaphore(g, semaphore, 1, 3);
    CHECK(Take(semaphore) == 0 && Take(semaphore) == kStatusTimeout);
    CHECK(Objects().ReleaseSemaphore(g, semaphore, 3, status) == 0 && status == 0);
    CHECK(Objects().ReleaseSemaphore(g, semaphore, 1, status) == 3 && status == kStatusSemaphoreLimitExceeded);
    CHECK(Take(semaphore) == 0 && State(semaphore) == 2);
    Objects().InitializeMutant(g, mutant, 0);
    CHECK(Take(mutant) == 0 && Take(mutant) == 0 && State(mutant) == 0xFFFFFFFF && g.Load32(mutant + kMutantOwner) == me);
    CHECK(Take(mutant, other) == kStatusTimeout);
    Objects().InitializeTimer(g, timer, 1, 0);
    CHECK(Take(timer) == kStatusTimeout);
    Objects().SetTimer(g, timer, 1, 0);  // due long ago
    CHECK(Take(timer) == 0 && State(timer) == 0 && g.Load8(timer + 3) == 0 && Take(timer) == kStatusTimeout);
    g.Store8(thread, kThread);
    g.Store32(thread + kHeaderSignalState, i & 1);
    CHECK(Take(thread) == (i & 1 ? 0 : kStatusTimeout) && State(thread) == uint32_t(i & 1));
    taken += 8 + (i & 1);
  }
  const AllocCounts spent = ThreadAllocations() - before;
  CHECK(spent.count == 0 && spent.bytes == 0);
  CHECK(Objects().wait_counts().immediate - counts.immediate == taken);
  CHECK(Objects().wait_counts().slept == counts.slept);
}

void Handles() {
  const uint32_t event = NewEvent(kSynchronization, 1);
  for (int i = 0; i < kEveryRoute; ++i) {
    CHECK(Objects().WaitForHandle(g, event, ThreadAt(0), &kZero) == 0);
    CHECK(Objects().WaitForHandle(g, event, ThreadAt(0), &kZero) == kStatusTimeout);
    CHECK(Objects().NtSetEvent(g, event, 0) == 0);
    CHECK(Objects().WaitForHandle(g, event + 1, ThreadAt(0), &kZero) == kStatusInvalidHandle);
    CHECK(Objects().WaitForHandle(g, event + 0x400, ThreadAt(0), &kZero) == kStatusInvalidHandle);
  }
  CHECK(Objects().Close(event) == 0);
  for (int i = 0; i < kEveryRoute; ++i) CHECK(Objects().WaitForHandle(g, event, ThreadAt(0), &kZero) == kStatusInvalidHandle);
}

// --- signals counted: what was signalled is what was taken, cleared or is left ---

struct Totals {
  std::atomic<uint64_t> given{0}, taken{0}, cleared{0};
};

void RunFor(milliseconds length, const std::vector<std::function<void(uint32_t thread, uint32_t round)>>& actors) {
  std::atomic<bool> stop{false};
  std::vector<std::thread> threads;
  for (uint32_t i = 0; i < actors.size(); ++i) {
    threads.emplace_back([&, i] {
      for (uint32_t round = 0; !stop.load(std::memory_order_relaxed); ++round) actors[i](ThreadAt(i), round);
    });
  }
  std::this_thread::sleep_for(length);
  stop = true;
  for (std::thread& t : threads) t.join();
}

void Balance(const char* name, const Totals& t, uint32_t left) {
  if (t.given != t.taken + t.cleared + left || !t.taken) {
    std::printf("%s: %llu signals, %llu taken, %llu cleared, %u left\n", name, (unsigned long long)t.given.load(),
                (unsigned long long)t.taken.load(), (unsigned long long)t.cleared.load(), left);
    ++g_failures;
  }
}

void OneWinnerEvent(bool blocked) {
  const uint32_t event = kPageA;
  Objects().InitializeEvent(g, event, kSynchronizationEvent, 0);
  Totals t;
  const auto set = [&](uint32_t, uint32_t) { t.given += Objects().SetEvent(g, event) == 0; };
  const auto take = [&](uint32_t thread, uint32_t) { t.taken += Take(event, thread) == 0; };
  const auto clear = [&](uint32_t, uint32_t round) {
    t.cleared += round % 2 ? Objects().ResetEvent(g, event) : Objects().PulseEvent(g, event);
    if (round % 16 == 0) std::this_thread::yield();
  };
  const auto wait = [&](uint32_t thread, uint32_t) {
    const int64_t soon = -20'000;
    t.taken += Objects().WaitForObject(g, event, thread, &soon) == 0;
  };
  if (blocked) {
    // No pulse here: one that a blocked wait takes returns the same as one nobody took.
    RunFor(milliseconds(1500), {set, set, take, take, wait, wait});
  } else {
    RunFor(milliseconds(1500), {set, set, take, take, take, clear});
  }
  Balance("event", t, State(event));
}

void OneWinnerSemaphore() {
  const uint32_t semaphore = kPageA;
  constexpr uint32_t kLimit = 5;
  Objects().InitializeSemaphore(g, semaphore, 0, kLimit);
  Totals t;
  const auto release = [&](uint32_t, uint32_t round) {
    uint32_t status;
    const uint32_t n = 1 + round % 3, previous = Objects().ReleaseSemaphore(g, semaphore, n, status);
    CHECK(previous <= kLimit && (status == 0 ? previous + n <= kLimit : previous + n > kLimit));
    if (status == 0) t.given += n;
  };
  const auto take = [&](uint32_t thread, uint32_t) { t.taken += Take(semaphore, thread) == 0; };
  const auto wait = [&](uint32_t thread, uint32_t) {
    const int64_t soon = -20'000;
    t.taken += Objects().WaitForObject(g, semaphore, thread, &soon) == 0;
  };
  RunFor(milliseconds(1500), {release, release, take, take, wait, wait});
  Balance("semaphore", t, State(semaphore));
}

void WithWaitsOnAll() {
  const uint32_t first = kPageA, second = kPageA + 0x40, event = kPageA + 0x80;
  Objects().InitializeSemaphore(g, first, 0, 3);
  Objects().InitializeSemaphore(g, second, 0, 3);
  Objects().InitializeEvent(g, event, kSynchronizationEvent, 0);
  Totals a, b, e;
  const auto give = [&](uint32_t, uint32_t) {
    uint32_t status;
    Objects().ReleaseSemaphore(g, first, 1, status);
    a.given += status == 0;
    Objects().ReleaseSemaphore(g, second, 1, status);
    b.given += status == 0;
    e.given += Objects().SetEvent(g, event) == 0;
  };
  const auto take = [&](uint32_t thread, uint32_t round) {
    if (round % 3 == 0) a.taken += Take(first, thread) == 0;
    if (round % 3 == 1) b.taken += Take(second, thread) == 0;
    if (round % 3 == 2) e.taken += Take(event, thread) == 0;
  };
  const auto all = [&](uint32_t thread, uint32_t) {
    const uint32_t objects[] = {first, event, second};
    if (Objects().WaitForObjects(g, 3, objects, kWaitAll, thread, &kZero) == 0) ++a.taken, ++b.taken, ++e.taken;
  };
  const auto sleeping = [&](uint32_t thread, uint32_t) {
    const uint32_t objects[] = {second, first};
    const int64_t soon = -20'000;
    if (Objects().WaitForObjects(g, 2, objects, kWaitAll, thread, &soon) == 0) ++a.taken, ++b.taken;
  };
  RunFor(milliseconds(2000), {give, give, take, take, all, sleeping});
  Balance("first semaphore of a wait on all", a, State(first));
  Balance("second semaphore of a wait on all", b, State(second));
  Balance("event of a wait on all", e, State(event));
}

// A signal given to a waiting thread is not there for one that runs.
void NotFromAWaiter() {
  const uint32_t event = kPageA;
  Objects().InitializeEvent(g, event, kSynchronizationEvent, 0);
  constexpr int kRounds = 2000;
  std::atomic<int> released{0};
  uint64_t slept = Objects().wait_counts().slept;
  std::thread waiter([&] {
    const int64_t hang = -300'000'000;
    for (int i = 0; i < kRounds; ++i) {
      if (Objects().WaitForObject(g, event, ThreadAt(1), &hang) != 0) break;
      released = i + 1;
    }
  });
  for (int i = 0; i < kRounds && !g_failures; ++i) {
    while (Objects().wait_counts().slept == slept) std::this_thread::yield();
    ++slept;
    CHECK(Objects().SetEvent(g, event) == 0);
    CHECK(Take(event) == kStatusTimeout);
    const auto until = Clock::now() + std::chrono::seconds(30);
    while (released.load() != i + 1 && Clock::now() < until) std::this_thread::yield();
    CHECK(released.load() == i + 1);
  }
  waiter.join();
  CHECK(released.load() == kRounds);
}

// --- a handle closed in the middle of the call that takes its object ---

void ClosedDuringTheCall() {
  // Between the look at the state and its change, another thread closes the handle and creates a signalled event.
  for (int round = 0; round < 8; ++round) {
    Fresh();
    const uint32_t handle = NewEvent(kSynchronization, 1), object = Objects().Lookup(handle);
    uint32_t next = 0, next_object = 0;
    std::atomic<int> step{0};
    std::thread closer([&] {
      step.wait(0);
      CHECK(Objects().Close(handle) == 0);
      Protect(kHeap, true);
      next = NewEvent(kSynchronization, 1);
      next_object = Objects().Lookup(next);
      step = 2;
      step.notify_all();
    });
    g_on_fault = [&] {
      step = 1;
      step.notify_all();
      step.wait(1);
    };
    Protect(kHeap, false);
    g_armed = true;
    CHECK(Objects().WaitForHandle(g, handle, ThreadAt(0), &kZero) == 0);
    closer.join();
    CHECK(!g_armed && next_object != object && State(next_object) == 1);
    CHECK(Objects().WaitForHandle(g, next, ThreadAt(0), &kZero) == 0);
    // The first object's block is free again.
    CHECK(Objects().Close(next) == 0);
    CHECK(Objects().AllocateObject(kEventSize) == object);
  }
}

void ClosedAnyTime() {
  // `handle` names in turn a signalled event and an event never signalled; the freed block goes to an event that has
  // another handle, and whose signal is nobody's to take.
  const uint32_t never = NewEvent(kNotification, 0), never_object = Objects().Lookup(never);
  std::atomic<uint32_t> handle{never};
  std::atomic<uint64_t> taken{0};
  const auto wait = [&](uint32_t thread, uint32_t) {
    const uint32_t status = Objects().WaitForHandle(g, handle.load(std::memory_order_relaxed), thread, &kZero);
    CHECK(status == 0 || status == kStatusTimeout || status == kStatusInvalidHandle);
    taken += status == 0;
  };
  uint64_t stolen = 0, reused = 0;
  const auto change = [&](uint32_t, uint32_t) {
    const uint32_t mine = NewEvent(kSynchronization, 1), block = Objects().Lookup(mine);
    handle = mine;
    for (int spin = 0; spin < 50; ++spin) std::atomic_signal_fence(std::memory_order_seq_cst);
    Objects().Close(mine);
    const uint32_t filler = Objects().OpenHandle(never_object);
    const uint32_t other = NewEvent(kSynchronization, 1), object = Objects().Lookup(other);
    if (filler == mine && other != mine) {
      reused += object == block;
      for (int spin = 0; spin < 50; ++spin) std::atomic_signal_fence(std::memory_order_seq_cst);
      stolen += State(object) != 1;
    }
    Objects().Close(filler);
    Objects().Close(other);
  };
  RunFor(milliseconds(2000), {change, wait, wait, wait});
  CHECK(stolen == 0 && reused > 0 && taken > 0);
}

// --- a wait on all that loses its second object after it took the first ---

void HalfTaken() {
  const uint32_t first = kPageA, second = kPageB, objects[] = {first, second};
  for (int round = 0; round < 8; ++round) {
    Fresh();
    Objects().InitializeSemaphore(g, first, 2, 4);
    Objects().InitializeSemaphore(g, second, 1, 4);
    uint32_t looked = kStatusTimeout;
    std::atomic<bool> go{false};
    std::thread looker([&] {
      go.wait(false);
      looked = Take(first, ThreadAt(1));
    });
    g_on_fault = [&] {
      Protect(kPageB, true);
      g.Store32(second + kHeaderSignalState, 0);  // the title's own code takes it
      CHECK(State(first) == 1);
      g.Store32(first + kHeaderSignalState, 0);  // and what was left of the first
      go = true;
      go.notify_all();
      std::this_thread::sleep_for(milliseconds(20));
    };
    Protect(kPageB, false);
    g_armed = true;
    CHECK(Objects().WaitForObjects(g, 2, objects, kWaitAll, ThreadAt(0), &kZero) == kStatusTimeout);
    looker.join();
    // The first was never without a signal for who looks at it: its last one was given back.
    CHECK(!g_armed && looked == 0 && State(first) == 0 && State(second) == 0);
  }
  // An object listed twice is taken once if it has one signal.
  Fresh();
  const uint32_t twice[] = {first, second, first};
  Objects().InitializeEvent(g, first, kSynchronizationEvent, 1);
  Objects().InitializeSemaphore(g, second, 2, 4);
  CHECK(Objects().WaitForObjects(g, 3, twice, kWaitAll, ThreadAt(0), &kZero) == 0 && State(first) == 0 && State(second) == 1);
  CHECK(Objects().WaitForObjects(g, 3, twice, kWaitAll, ThreadAt(0), &kZero) == kStatusTimeout && State(second) == 1);
}

// --- timers ---

void Timers() {
  const uint32_t event = kPageA, timer = kPageA + 0x40, periodic = kPageA + 0x80;
  Objects().InitializeEvent(g, event, kNotificationEvent, 0);
  Objects().InitializeTimer(g, timer, 0, 0);
  Objects().InitializeTimer(g, periodic, 1, 0);
  // A wait on anything makes a due timer fire.
  for (int i = 0; i < 20; ++i) {
    Objects().SetTimer(g, timer, -20'000, 0);  // 2 ms
    const auto start = Clock::now();
    CHECK(Take(event) == kStatusTimeout);
    std::this_thread::sleep_for(milliseconds(3));
    CHECK(Take(event) == kStatusTimeout && State(timer) == 1 && g.Load8(timer + 3) == 0);
    CHECK(Take(timer) == 0 && Clock::now() - start >= milliseconds(2));
  }
  // The later of two, then the earlier cancelled.
  Objects().SetTimer(g, timer, -10'000'000, 0);
  Objects().SetTimer(g, periodic, -10'000, 1);
  int fired = 0;
  for (const auto until = Clock::now() + milliseconds(50); Clock::now() < until;) fired += Take(periodic) == 0;
  CHECK(fired >= 1 && fired <= 60 && State(timer) == 0);
  CHECK(Objects().CancelTimer(g, periodic) == 1);
  std::this_thread::sleep_for(milliseconds(3));
  while (Take(periodic) == 0) {
  }
  CHECK(Take(periodic) == kStatusTimeout && State(timer) == 0 && Objects().CancelTimer(g, timer) == 1);
  // An expiry's APC is queued by whichever wait finds the timer due.
  CHECK(Objects().CreateTimer(g, kOut, 0, 0) == 0);
  const uint32_t handle = g.Load32(kOut);
  g.Store64(kOut + 8, uint64_t(int64_t(-10'000)));
  CHECK(Objects().NtSetTimerEx(g, handle, kOut + 8, 0x82000000, 1, ThreadAt(3), 0, 0) == 0);
  std::this_thread::sleep_for(milliseconds(3));
  CHECK(Threads().PendingApcs(ThreadAt(3)) == 0 && Take(event) == kStatusTimeout && Threads().PendingApcs(ThreadAt(3)) == 1);
  CHECK(Objects().Close(handle) == 0);
}

// --- many threads, the counts ---

void ManyThreads() {
  const uint32_t semaphore = kPageA;
  constexpr uint32_t kCount = 300, kEach = 100;
  Objects().InitializeSemaphore(g, semaphore, 2 * kCount * kEach, 2 * kCount * kEach);
  const auto counts = Objects().wait_counts();
  std::atomic<uint32_t> ready{0}, taken{0};
  std::vector<std::thread> threads;
  for (uint32_t i = 0; i < kCount; ++i) {
    threads.emplace_back([&] {
      const AllocCounts before = ThreadAllocations();
      for (uint32_t k = 0; k < kEach / 2; ++k) taken += Take(semaphore) == 0;
      ++ready;
      while (ready.load() < kCount) std::this_thread::yield();  // all alive at once
      for (uint32_t k = 0; k < kEach / 2; ++k) taken += Take(semaphore) == 0;
      CHECK((ThreadAllocations() - before).count == 0);
    });
  }
  for (std::thread& t : threads) t.join();
  for (uint32_t i = 0; i < kCount; ++i) {  // one after the other
    std::thread([&] {
      for (uint32_t k = 0; k < kEach; ++k) taken += Take(semaphore) == 0;
    }).join();
  }
  CHECK(taken == 2 * kCount * kEach && State(semaphore) == 0 && Take(semaphore) == kStatusTimeout);
  CHECK(Objects().wait_counts().immediate - counts.immediate == 2 * kCount * kEach);
}

}  // namespace

int main() {
  MapMemory();
  g = Guest{g_memory};
  std::mutex log_mutex;
  std::vector<std::string> log;
  Fresh();
  const auto logging = Clock::now();
  const auto counts = Objects().wait_counts();
  Objects().SetWaitLog([&](const std::string& line) {
    std::lock_guard lock(log_mutex);
    log.push_back(line);
  });
  Section("every type of object", EveryType);
  Section("handles", Handles);
  Section("one winner a signal: event, set, reset, pulse", [] { OneWinnerEvent(false); });
  Section("one winner a signal: event, blocked waits", [] { OneWinnerEvent(true); });
  Section("one winner a signal: semaphore, blocked waits", OneWinnerSemaphore);
  Section("with waits on all", WithWaitsOnAll);
  Section("a waiting thread's signal", NotFromAWaiter);
  Section("a handle closed in the middle of the call", ClosedDuringTheCall);
  Section("handles closed at any time", ClosedAnyTime);
  Section("a wait on all that loses an object half way", HalfTaken);
  Section("timers", Timers);
  Section("300 threads", ManyThreads);
  // The counts' line, every ten seconds, from waits that return at once alone.
  Section("the log of the waits", [&] {
    Objects().InitializeEvent(g, kPageA, kNotificationEvent, 1);
    std::this_thread::sleep_until(logging + milliseconds(10'050));
    for (int i = 0; i < kEveryRoute; ++i) CHECK(Take(kPageA) == 0);
    std::lock_guard lock(log_mutex);
    uint64_t said = 0;
    for (const std::string& line : log) {
      if (const size_t at = line.find(" s: "); at != std::string::npos) said += std::strtoull(line.c_str() + at + 4, nullptr, 10);
    }
    const uint64_t made = Objects().wait_counts().immediate - counts.immediate;
    CHECK(!log.empty() && said > 0 && said <= made);
  });
  Objects().SetWaitLog(nullptr);
  if (g_failures) {
    std::printf("%d failure(s)\n", g_failures.load());
    return 1;
  }
  std::printf("waits at once: all passed\n");
  return 0;
}
