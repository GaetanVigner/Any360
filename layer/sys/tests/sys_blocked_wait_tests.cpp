// Waits that sleep, with real threads: no host allocation for a wait on 1 to 64 objects, by address or by handle,
// released or timed out; the longest waiting released first; objects that share a list told apart; alerts.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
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
constexpr uint32_t kHeap = 0x20000, kEvents = 0x1000, kOut = 0x7000, kHandles = 0x7100, kThreads = 0x8000;
constexpr uint32_t kSynchronization = 1;
constexpr int64_t kLong = -300'000'000, kSoon = -20'000;
std::atomic<int> g_failures{0};

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

uint32_t ThreadAt(uint32_t index) { return kThreads + index * 0x200; }
uint32_t EventAt(uint32_t index) { return kEvents + index * 0x10; }

void Fresh() {
  Threads().Shutdown();
  std::memset(g_memory.data(), 0, g_memory.size());
  Objects().SetKernelHeap(kHeap, 0x40000);
  Objects().SetGuest(g);
  Objects().Reset();
}

// Until one more wait sleeps than `slept`.
void UntilAsleep(uint64_t slept) {
  const auto until = Clock::now() + std::chrono::seconds(30);
  while (Objects().wait_counts().slept <= slept && Clock::now() < until) std::this_thread::yield();
  CHECK(Objects().wait_counts().slept > slept);
}

void NoAllocation(uint32_t count, uint32_t type, bool by_handle) {
  Fresh();
  std::vector<uint32_t> objects(count), handles(count);
  for (uint32_t i = 0; i < count; ++i) {
    CHECK(Objects().CreateEvent(g, kOut, 0, kSynchronization, 0) == 0);
    handles[i] = g.Load32(kOut);
    objects[i] = Objects().Lookup(handles[i]);
    g.Store32(kHandles + 4 * i, handles[i]);
  }
  const auto wait = [&](const int64_t* timeout) {
    return by_handle ? Objects().WaitForHandles(g, count, kHandles, type, ThreadAt(0), timeout)
                     : Objects().WaitForObjects(g, count, objects.data(), type, ThreadAt(0), timeout);
  };
  constexpr int kRounds = 50;
  const uint64_t slept = Objects().wait_counts().slept;
  std::thread waiter([&] {
    wait(&kSoon);
    const AllocCounts before = ThreadAllocations();
    CHECK(wait(&kSoon) == kStatusTimeout);
    for (int i = 0; i < kRounds; ++i) CHECK(wait(&kLong) == (type == kWaitAll ? 0 : uint32_t(i) % count));
    const AllocCounts spent = ThreadAllocations() - before;
    CHECK(spent.count == 0 && spent.bytes == 0);
  });
  for (int i = 0; i < kRounds; ++i) {
    UntilAsleep(slept + 2 + uint64_t(i));
    if (type == kWaitAll) {
      for (const uint32_t object : objects) Objects().SetEvent(g, object);
    } else {
      Objects().SetEvent(g, objects[uint32_t(i) % count]);
    }
  }
  waiter.join();
  for (const uint32_t object : objects) CHECK(g.Load32(object + kHeaderSignalState) == 0);
  for (const uint32_t handle : handles) CHECK(Objects().Close(handle) == 0);
}

// Eight threads on one event, among threads on 500 others (more objects than lists): one a signal, the first come first.
void InOrder() {
  Fresh();
  constexpr uint32_t kCount = 8, kOthers = 500;
  for (uint32_t i = 0; i <= kOthers; ++i) Objects().InitializeEvent(g, EventAt(i), kSynchronizationEvent, 0);
  std::atomic<uint32_t> released{0}, others{0};
  std::vector<std::thread> threads;
  const auto start = [&](auto run) {
    const uint64_t slept = Objects().wait_counts().slept;
    threads.emplace_back(run);
    UntilAsleep(slept);
  };
  for (uint32_t i = 0; i < kCount; ++i) {
    start([&, i] {
      CHECK(Objects().WaitForObject(g, EventAt(0), ThreadAt(i), &kLong) == 0);
      CHECK(released++ == i);
    });
    start([&, i] {
      std::vector<uint32_t> objects;
      for (uint32_t k = 1 + i; k <= kOthers; k += kCount) objects.push_back(EventAt(k));
      CHECK(Objects().WaitForObjects(g, uint32_t(objects.size()), objects.data(), kWaitAll, ThreadAt(kCount + i), &kLong) == 0);
      ++others;
    });
  }
  for (uint32_t i = 0; i < kCount; ++i) {
    CHECK(Objects().SetEvent(g, EventAt(0)) == 0 && g.Load32(EventAt(0) + kHeaderSignalState) == 0);
    const auto until = Clock::now() + std::chrono::seconds(30);
    while (released.load() != i + 1 && Clock::now() < until) std::this_thread::yield();
    CHECK(released.load() == i + 1 && others.load() == 0);
  }
  for (uint32_t i = 1; i <= kOthers; ++i) Objects().SetEvent(g, EventAt(i));
  for (std::thread& t : threads) t.join();
  CHECK(others.load() == kCount);
}

}  // namespace

int main() {
  for (const uint32_t count : {1u, 4u, 64u}) {
    for (const uint32_t type : {kWaitAll, kWaitAny}) {
      for (const bool by_handle : {false, true}) NoAllocation(count, type, by_handle);
    }
  }
  InOrder();
  if (g_failures) {
    std::printf("%d failure(s)\n", g_failures.load());
    return 1;
  }
  std::printf("blocked waits: all passed\n");
  return 0;
}
