#include "any360/sys/threading.h"

#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/time_base.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace any360::sys {

namespace {

constexpr uint32_t kPcrIrql = 0x18, kPcrDpcProcessType = 0xC, kPrcbCurrentThread = 0x100,
                   kPrcbDpcActive = 0x100 + 0x50;
constexpr uint32_t kThreadTls = 0x68, kThreadProcessType = 0x73, kThreadProcess = 0x84, kThreadApcDisable = 0xB0;
constexpr uint32_t kProcessType = 0x2F, kProcessTlsBitmap = 0x30;
constexpr uint32_t kCsLockCount = 0x10, kCsRecursion = 0x14, kCsOwner = 0x18;
constexpr uint8_t kIrqlDispatch = 2;

std::atomic<uint32_t>& Word(Guest g, uint32_t address) {
  return *reinterpret_cast<std::atomic<uint32_t>*>(g.host(address));
}

// The lock count of a critical section is kept in host order by the reference runtime's atomics.
std::atomic<int32_t>& LockCount(Guest g, uint32_t cs) {
  return *reinterpret_cast<std::atomic<int32_t>*>(g.host(cs + kCsLockCount));
}

uint32_t CurrentThread(Guest g, uint32_t pcr) { return g.Load32(pcr + kPrcbCurrentThread); }

uint32_t BigEndian(uint32_t v) { return std::byteswap(v); }

void InitializeCriticalSection(Guest g, uint32_t cs, uint8_t spin_count_div_256) {
  g.Store8(cs + 0, 1);  // EventSynchronizationObject (auto reset)
  g.Store8(cs + 1, spin_count_div_256);
  g.Store32(cs + 4, 0);  // signal state
  LockCount(g, cs).store(-1, std::memory_order_release);
  g.Store32(cs + kCsRecursion, 0);
  g.Store32(cs + kCsOwner, 0);
}

void Acquire(Guest g, uint32_t pcr, uint32_t lock) {
  std::atomic<uint32_t>& word = Word(g, lock);
  const uint32_t self = BigEndian(pcr);
  for (;;) {
    uint32_t expected = 0;
    if (word.compare_exchange_strong(expected, self)) return;
    std::this_thread::yield();
  }
}

void CpuPause() {
#if defined(__x86_64__) || defined(_M_X64)
  _mm_pause();
#elif defined(__aarch64__)
  __asm__ __volatile__("yield");
#endif
}

std::atomic<int64_t> g_section_spin_ns{5000};

struct SectionLog {
  static constexpr size_t kSections = 64;
  std::mutex mutex;
  std::function<void(const std::string&)> log;
  std::unordered_set<uint32_t> said;
};
SectionLog& Sections() {
  static SectionLog& sections = *new SectionLog;  // threads may still wait while the process ends
  return sections;
}

void SayOddSection(uint32_t cs, uint8_t type, uint32_t caller) {
  SectionLog& sections = Sections();
  std::lock_guard lock(sections.mutex);
  if (!sections.log || sections.said.size() >= SectionLog::kSections || !sections.said.insert(cs).second) return;
  char line[200];
  std::snprintf(line, sizeof line, "critical section %08X waited for from %08X has a header of type %u, not 1: taken as 1", cs, caller, type);
  sections.log(line);
}

// The section is held: the tries its spin count gives, then a place among its waiters. Returns with the section taken.
[[gnu::noinline]] void EnterHeldSection(Guest g, std::atomic<int32_t>& count, uint32_t cs, uint32_t thread,
                                         const uint64_t* caller) {
  for (uint32_t tries = g.Load8(cs + 1) * 256u; tries; --tries) {
    int32_t expected = -1;
    if (count.load(std::memory_order_relaxed) == -1 && count.compare_exchange_strong(expected, 0)) return;
    CpuPause();
  }
  // The event is one that resets as it lets a waiter in, whatever the header said: before this waiter is counted, so
  // before a Leave can signal it.
  if (const uint8_t type = g.Load8(cs); type != kSynchronizationEvent) {
    g.Store8(cs, kSynchronizationEvent);
    SayOddSection(cs, type, caller ? uint32_t(*caller) : 0);
  }
  Objects().WaitForSection(g, cs, thread, count, std::chrono::nanoseconds(g_section_spin_ns.load(std::memory_order_relaxed)));
}

}  // namespace

void SetSectionSpin(std::chrono::nanoseconds spin) { g_section_spin_ns.store(spin.count(), std::memory_order_relaxed); }

void SetSectionLog(std::function<void(const std::string&)> log) {
  SectionLog& sections = Sections();
  std::lock_guard lock(sections.mutex);
  sections.log = std::move(log);
  sections.said.clear();
}

void RtlInitializeCriticalSection(Guest g, uint32_t cs) { InitializeCriticalSection(g, cs, 0); }

uint32_t RtlInitializeCriticalSectionAndSpinCount(Guest g, uint32_t cs, uint32_t spin_count) {
  // Rounded up to 256-spin intervals, at most 255 of them.
  uint32_t div = (spin_count + 255) >> 8;
  if (div > 255) div = 255;
  InitializeCriticalSection(g, cs, uint8_t(div));
  return 0;
}

void RtlEnterCriticalSection(Guest g, uint32_t pcr, uint32_t cs, const uint64_t* caller) {
  const uint32_t thread = CurrentThread(g, pcr);
  std::atomic<int32_t>& count = LockCount(g, cs);
  if (g.Load32(cs + kCsOwner) == thread) {
    count.fetch_add(1);
    g.Store32(cs + kCsRecursion, g.Load32(cs + kCsRecursion) + 1);
    return;
  }
  int32_t expected = -1;
  if (!count.compare_exchange_strong(expected, 0)) [[unlikely]] EnterHeldSection(g, count, cs, thread, caller);
  g.Store32(cs + kCsOwner, thread);
  g.Store32(cs + kCsRecursion, 1);
}

uint32_t RtlTryEnterCriticalSection(Guest g, uint32_t pcr, uint32_t cs) {
  const uint32_t thread = CurrentThread(g, pcr);
  std::atomic<int32_t>& count = LockCount(g, cs);
  int32_t expected = -1;
  if (count.compare_exchange_strong(expected, 0)) {
    g.Store32(cs + kCsOwner, thread);
    g.Store32(cs + kCsRecursion, 1);
    return 1;
  }
  if (g.Load32(cs + kCsOwner) == thread) {
    count.fetch_add(1);
    g.Store32(cs + kCsRecursion, g.Load32(cs + kCsRecursion) + 1);
    return 1;
  }
  return 0;
}

void RtlLeaveCriticalSection(Guest g, uint32_t, uint32_t cs) {
  std::atomic<int32_t>& count = LockCount(g, cs);
  const uint32_t recursion = g.Load32(cs + kCsRecursion) - 1;
  g.Store32(cs + kCsRecursion, recursion);
  if (recursion != 0) {
    count.fetch_sub(1);
    return;
  }
  g.Store32(cs + kCsOwner, 0);
  if (count.fetch_sub(1) != 0) [[unlikely]] Objects().SetEvent(g, cs);  // the section goes to a waiter
}

uint32_t KeGetCurrentProcessType(Guest g, uint32_t pcr) {
  if (g.Load32(pcr + kPrcbDpcActive) != 0) return g.Load8(pcr + kPcrDpcProcessType);
  return g.Load8(CurrentThread(g, pcr) + kThreadProcessType);
}

void KeSetCurrentProcessType(Guest g, uint32_t pcr, uint32_t type) {
  // The process of the current thread takes the type; during a DPC the PCR's own copy does too.
  const uint32_t process = g.Load32(CurrentThread(g, pcr) + kThreadProcess);
  if (process) g.Store8(process + kProcessType, uint8_t(type));
  if (g.Load32(pcr + kPrcbDpcActive) != 0) g.Store8(pcr + kPcrDpcProcessType, uint8_t(type));
}

uint32_t KfRaiseIrql(Guest g, uint32_t pcr, uint32_t new_irql) {
  const uint8_t old = g.Load8(pcr + kPcrIrql);
  g.Store8(pcr + kPcrIrql, uint8_t(new_irql));
  return old;
}

uint32_t KeRaiseIrqlToDpcLevel(Guest g, uint32_t pcr) { return KfRaiseIrql(g, pcr, kIrqlDispatch); }

void KfLowerIrql(Guest g, uint32_t pcr, uint32_t new_irql) { g.Store8(pcr + kPcrIrql, uint8_t(new_irql)); }

uint32_t KfAcquireSpinLock(Guest g, uint32_t pcr, uint32_t lock) {
  const uint32_t old_irql = KfRaiseIrql(g, pcr, kIrqlDispatch);
  Acquire(g, pcr, lock);
  return old_irql;
}

void KfReleaseSpinLock(Guest g, uint32_t pcr, uint32_t lock, uint32_t old_irql) {
  Word(g, lock).store(0, std::memory_order_release);
  if (old_irql < kIrqlDispatch) KfLowerIrql(g, pcr, old_irql);
}

void KeAcquireSpinLockAtRaisedIrql(Guest g, uint32_t pcr, uint32_t lock) { Acquire(g, pcr, lock); }

uint32_t KeTryToAcquireSpinLockAtRaisedIrql(Guest g, uint32_t pcr, uint32_t lock) {
  uint32_t expected = 0;
  return Word(g, lock).compare_exchange_strong(expected, BigEndian(pcr)) ? 1 : 0;
}

void KeReleaseSpinLockFromRaisedIrql(Guest g, uint32_t lock) { Word(g, lock).store(0, std::memory_order_release); }

void KeEnterCriticalRegion(Guest g, uint32_t pcr) {
  std::atomic<int32_t>& count = *reinterpret_cast<std::atomic<int32_t>*>(g.host(CurrentThread(g, pcr) + kThreadApcDisable));
  count.fetch_sub(1);
}

void KeLeaveCriticalRegion(Guest g, uint32_t pcr) {
  std::atomic<int32_t>& count = *reinterpret_cast<std::atomic<int32_t>*>(g.host(CurrentThread(g, pcr) + kThreadApcDisable));
  count.fetch_add(1);
}

uint32_t KeTlsAlloc(Guest g, uint32_t pcr) {
  const uint32_t process = g.Load32(CurrentThread(g, pcr) + kThreadProcess);
  if (!process) return 0xFFFFFFFF;
  for (uint32_t index = 0; index < 8; ++index) {
    std::atomic<uint32_t>& word = Word(g, process + kProcessTlsBitmap + 4 * index);
    uint32_t stored = word.load();
    for (;;) {
      const uint32_t bits = BigEndian(stored);
      if (!bits) break;
      const uint32_t leading = uint32_t(std::countl_zero(bits));
      const uint32_t slot = index * 32 + leading;
      if (slot >= Threads().tls_slots()) return 0xFFFFFFFF;
      if (!word.compare_exchange_weak(stored, BigEndian(bits & ~(1u << (31 - leading))))) continue;
      KeTlsSetValue(g, pcr, slot, 0);
      return slot;
    }
  }
  return 0xFFFFFFFF;
}

uint32_t KeTlsFree(Guest g, uint32_t pcr, uint32_t slot) {
  if (slot == 0xFFFFFFFF) return 0;
  if (slot < 256) {
    if (const uint32_t process = g.Load32(CurrentThread(g, pcr) + kThreadProcess)) {
      Word(g, process + kProcessTlsBitmap + 4 * (slot / 32)).fetch_or(BigEndian(1u << (31 - slot % 32)));
    }
  }
  return 1;
}

uint32_t KeTlsGetValue(Guest g, uint32_t pcr, uint32_t slot) {
  if (slot * 4 > Threads().tls_bytes()) return 0;
  return g.Load32(g.Load32(CurrentThread(g, pcr) + kThreadTls) + slot * 4);
}

uint32_t KeTlsSetValue(Guest g, uint32_t pcr, uint32_t slot, uint32_t value) {
  if (slot * 4 >= Threads().tls_bytes()) return 0;
  g.Store32(g.Load32(CurrentThread(g, pcr) + kThreadTls) + slot * 4, value);
  return 1;
}

namespace {
constexpr uint32_t kDpcListEntry = 4, kDpcRoutine = 0xC, kDpcContext = 0x10, kDpcArg1 = 0x14, kDpcArg2 = 0x18;
std::mutex dpc_mutex;
std::condition_variable dpc_ready;
std::vector<uint32_t> dpc_queue;
std::thread dpc_thread;
bool dpc_stop = false;

void RunDpcs(Guest g, GuestContext context) {
  std::unique_lock lock(dpc_mutex);
  for (;;) {
    dpc_ready.wait(lock, [] { return dpc_stop || !dpc_queue.empty(); });
    if (dpc_stop) return;
    // Off the queue before it runs, so the routine may queue it again.
    const uint32_t dpc = dpc_queue.front();
    dpc_queue.erase(dpc_queue.begin());
    const uint32_t routine = g.Load32(dpc + kDpcRoutine), argument = g.Load32(dpc + kDpcContext);
    const uint32_t arg1 = g.Load32(dpc + kDpcArg1), arg2 = g.Load32(dpc + kDpcArg2);
    lock.unlock();
    g.Store8(context.pcr + kPcrIrql, kIrqlDispatch);
    g.Store32(context.pcr + kPrcbDpcActive, 1);
    Threads().Dispatch(routine, context, {dpc, argument, arg1, arg2});
    g.Store32(context.pcr + kPrcbDpcActive, 0);
    g.Store8(context.pcr + kPcrIrql, 0);
    lock.lock();
  }
}
}  // namespace

void KeInitializeDpc(Guest g, uint32_t dpc, uint32_t routine, uint32_t context) {
  g.Store16(dpc, 19);
  g.Store8(dpc + 2, 0);
  g.Store8(dpc + 3, 0);
  g.Store32(dpc + kDpcListEntry, 0);
  g.Store32(dpc + kDpcListEntry + 4, 0);
  g.Store32(dpc + kDpcRoutine, routine);
  g.Store32(dpc + kDpcContext, context);
  g.Store32(dpc + kDpcArg1, 0);
  g.Store32(dpc + kDpcArg2, 0);
}

uint32_t KeInsertQueueDpc(Guest g, uint32_t dpc, uint32_t arg1, uint32_t arg2) {
  std::lock_guard lock(dpc_mutex);
  if (std::find(dpc_queue.begin(), dpc_queue.end(), dpc) != dpc_queue.end()) return 0;
  g.Store32(dpc + kDpcArg1, arg1);
  g.Store32(dpc + kDpcArg2, arg2);
  dpc_queue.push_back(dpc);
  if (!dpc_thread.joinable()) {
    GuestContext context;
    if (Threads().CreateContext(g, 0x4000, context) == 0) {
      dpc_stop = false;
      dpc_thread = std::thread([context] {
        GuestContext c = context;
        Threads().RunAsGuestThread([](void* p) { RunDpcs(Objects().guest(), *static_cast<GuestContext*>(p)); }, &c);
      });
    }
  }
  dpc_ready.notify_one();
  return 1;
}

uint32_t KeRemoveQueueDpc(Guest, uint32_t dpc) {
  std::lock_guard lock(dpc_mutex);
  const auto it = std::find(dpc_queue.begin(), dpc_queue.end(), dpc);
  if (it == dpc_queue.end()) return 0;
  dpc_queue.erase(it);
  return 1;
}

void ResetDpcs() {
  {
    std::lock_guard lock(dpc_mutex);
    dpc_stop = true;
    dpc_queue.clear();
  }
  dpc_ready.notify_all();
  if (dpc_thread.joinable()) dpc_thread.join();
}

namespace {
std::atomic<void (*)(uint32_t)> g_frequency_asked{nullptr};
}

void OnFrequencyAsked(void (*report)(uint32_t rate)) { g_frequency_asked.store(report); }

uint32_t KeQueryPerformanceFrequency() {
  const uint32_t rate = uint32_t(TimeBaseHz());
  if (g_frequency_asked.load(std::memory_order_relaxed)) [[unlikely]] {
    if (void (*const report)(uint32_t) = g_frequency_asked.exchange(nullptr)) report(rate);
  }
  return rate;
}

// --- read/write locks ---

namespace {

constexpr uint32_t kRwCount = 0, kRwWritersWaiting = 4, kRwReadersWaiting = 8, kRwReadersIn = 0xC, kRwWriterEvent = 0x10,
                   kRwReaderSemaphore = 0x20, kRwSpinLock = 0x34;

int32_t RwCount(Guest g, uint32_t lock) { return int32_t(g.Load32(lock + kRwCount)); }
void Add(Guest g, uint32_t at, int32_t delta) { g.Store32(at, g.Load32(at) + uint32_t(delta)); }

}  // namespace

void ExInitializeReadWriteLock(Guest g, uint32_t lock) {
  g.Store32(lock + kRwCount, 0xFFFFFFFF);
  g.Store32(lock + kRwWritersWaiting, 0);
  g.Store32(lock + kRwReadersWaiting, 0);
  g.Store32(lock + kRwReadersIn, 0);
  Objects().InitializeEvent(g, lock + kRwWriterEvent, kSynchronizationEvent, 0);
  Objects().InitializeSemaphore(g, lock + kRwReaderSemaphore, 0, 0x7FFFFFFF);
  g.Store32(lock + kRwSpinLock, 0);
}

void ExAcquireReadWriteLockExclusive(Guest g, uint32_t pcr, uint32_t lock) {
  const uint32_t irql = KfAcquireSpinLock(g, pcr, lock + kRwSpinLock);
  Add(g, lock + kRwCount, 1);
  if (RwCount(g, lock) == 0) {
    KfReleaseSpinLock(g, pcr, lock + kRwSpinLock, irql);
    return;
  }
  Add(g, lock + kRwWritersWaiting, 1);
  KfReleaseSpinLock(g, pcr, lock + kRwSpinLock, irql);
  Objects().WaitForObject(g, lock + kRwWriterEvent, g.Load32(pcr + kPrcbCurrentThread), nullptr);
}

uint32_t ExTryToAcquireReadWriteLockExclusive(Guest g, uint32_t pcr, uint32_t lock) {
  const uint32_t irql = KfAcquireSpinLock(g, pcr, lock + kRwSpinLock);
  const bool free = RwCount(g, lock) < 0;
  if (free) g.Store32(lock + kRwCount, 0);
  KfReleaseSpinLock(g, pcr, lock + kRwSpinLock, irql);
  return free ? 1 : 0;
}

void ExAcquireReadWriteLockShared(Guest g, uint32_t pcr, uint32_t lock) {
  const uint32_t irql = KfAcquireSpinLock(g, pcr, lock + kRwSpinLock);
  Add(g, lock + kRwCount, 1);
  // Free, or held by readers with no writer waiting: in at once.
  if (RwCount(g, lock) == 0 || (g.Load32(lock + kRwReadersIn) && !g.Load32(lock + kRwWritersWaiting))) {
    Add(g, lock + kRwReadersIn, 1);
    KfReleaseSpinLock(g, pcr, lock + kRwSpinLock, irql);
    return;
  }
  Add(g, lock + kRwReadersWaiting, 1);
  KfReleaseSpinLock(g, pcr, lock + kRwSpinLock, irql);
  Objects().WaitForObject(g, lock + kRwReaderSemaphore, g.Load32(pcr + kPrcbCurrentThread), nullptr);
}

uint32_t ExTryToAcquireReadWriteLockShared(Guest g, uint32_t pcr, uint32_t lock) {
  const uint32_t irql = KfAcquireSpinLock(g, pcr, lock + kRwSpinLock);
  const bool in = RwCount(g, lock) < 0 || (g.Load32(lock + kRwReadersIn) && !g.Load32(lock + kRwWritersWaiting));
  if (in) {
    Add(g, lock + kRwCount, 1);
    Add(g, lock + kRwReadersIn, 1);
  }
  KfReleaseSpinLock(g, pcr, lock + kRwSpinLock, irql);
  return in ? 1 : 0;
}

void ExReleaseReadWriteLock(Guest g, uint32_t pcr, uint32_t lock) {
  const uint32_t irql = KfAcquireSpinLock(g, pcr, lock + kRwSpinLock);
  Add(g, lock + kRwCount, -1);
  if (RwCount(g, lock) < 0) {
    g.Store32(lock + kRwReadersIn, 0);
    KfReleaseSpinLock(g, pcr, lock + kRwSpinLock, irql);
    return;
  }
  // A writer leaving with readers waiting lets them all in.
  if (!g.Load32(lock + kRwReadersIn)) {
    if (const uint32_t waiting = g.Load32(lock + kRwReadersWaiting)) {
      g.Store32(lock + kRwReadersWaiting, 0);
      g.Store32(lock + kRwReadersIn, waiting);
      KfReleaseSpinLock(g, pcr, lock + kRwSpinLock, irql);
      uint32_t status = 0;
      Objects().ReleaseSemaphore(g, lock + kRwReaderSemaphore, waiting, status);
      return;
    }
  }
  Add(g, lock + kRwReadersIn, -1);
  if (g.Load32(lock + kRwReadersIn)) {
    KfReleaseSpinLock(g, pcr, lock + kRwSpinLock, irql);
    return;
  }
  // The last reader (or a writer with no reader waiting) hands the lock to one writer.
  Add(g, lock + kRwWritersWaiting, -1);
  KfReleaseSpinLock(g, pcr, lock + kRwSpinLock, irql);
  Objects().SetEvent(g, lock + kRwWriterEvent);
}

// --- interlocked singly linked lists ---

namespace {

struct SListHeader {
  uint32_t next;
  uint16_t depth, sequence;
};

SListHeader Decode(uint64_t raw) {
  const uint64_t v = std::byteswap(raw);
  return {uint32_t(v >> 32), uint16_t(v >> 16), uint16_t(v)};
}

uint64_t Encode(SListHeader h) { return std::byteswap(uint64_t(h.next) << 32 | uint32_t(h.depth) << 16 | h.sequence); }

std::atomic_ref<uint64_t> HeaderWord(Guest g, uint32_t header) {
  return std::atomic_ref<uint64_t>(*reinterpret_cast<uint64_t*>(g.host(header)));
}

}  // namespace

uint32_t InterlockedPushEntrySList(Guest g, uint32_t header, uint32_t entry) {
  auto word = HeaderWord(g, header);
  uint64_t old = word.load(std::memory_order_relaxed);
  SListHeader h;
  do {
    h = Decode(old);
    g.Store32(entry, h.next);
  } while (!word.compare_exchange_weak(old, Encode({entry, uint16_t(h.depth + 1), uint16_t(h.sequence + 1)}),
                                       std::memory_order_release, std::memory_order_relaxed));
  return h.next;
}

uint32_t InterlockedPopEntrySList(Guest g, uint32_t header) {
  auto word = HeaderWord(g, header);
  uint64_t old = word.load(std::memory_order_acquire);
  SListHeader h;
  do {
    h = Decode(old);
    if (!h.next) return 0;
  } while (!word.compare_exchange_weak(old, Encode({g.Load32(h.next), uint16_t(h.depth - 1), h.sequence}),
                                       std::memory_order_acquire, std::memory_order_acquire));
  return h.next;
}

uint32_t InterlockedFlushSList(Guest g, uint32_t header) {
  return Decode(HeaderWord(g, header).exchange(0)).next;
}

}  // namespace any360::sys
