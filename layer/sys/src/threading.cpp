#include "any360/sys/threading.h"

#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace any360::sys {

namespace {

constexpr uint32_t kPcrIrql = 0x18, kPcrDpcProcessType = 0xC, kPrcbCurrentThread = 0x100,
                   kPrcbDpcActive = 0x100 + 0x50, kPcrStackBase = 0x70, kPcrStackEnd = 0x74;
constexpr uint32_t kThreadTls = 0x68, kThreadProcessType = 0x73, kThreadProcess = 0x84, kThreadApcDisable = 0xB0,
                   kThreadId = 0x14C;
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

std::atomic<bool> g_count_section_waits{false};
struct SectionWaitTable {
  std::mutex mutex;
  std::unordered_map<uint32_t, SectionWaits> sections;
};
SectionWaitTable& WaitTable() {
  static SectionWaitTable& table = *new SectionWaitTable;  // threads may still wait while the process ends
  return table;
}

// The last holder of each section, by address. A holder's record is written and read by threads that hold the section,
// so the section itself orders them; only claiming a slot is shared.
struct SectionHolder {
  std::atomic<uint32_t> section{0};
  uint32_t thread = 0, callers[SectionWaits::kCallers] = {};
};
constexpr uint32_t kHolderSlots = 16384, kHolderProbes = 32;
std::atomic<SectionHolder*> g_section_holders{nullptr};  // made by the first CountSectionWaits(true), then kept

SectionHolder* HolderOf(uint32_t cs, bool claim) {
  SectionHolder* slots = g_section_holders.load(std::memory_order_acquire);
  if (!slots || !cs) return nullptr;
  uint32_t at = (cs * 0x9E3779B1u) >> 18;  // 14 bits: kHolderSlots
  for (uint32_t i = 0; i < kHolderProbes; ++i, at = (at + 1) % kHolderSlots) {
    uint32_t section = slots[at].section.load(std::memory_order_relaxed);
    if (!section && claim && slots[at].section.compare_exchange_strong(section, cs)) return &slots[at];
    if (section == cs) return &slots[at];
    if (!section) return nullptr;
  }
  return nullptr;
}

void RecordSectionWait(uint32_t cs, uint32_t waiter, uint32_t owner, uint64_t yields, uint64_t ns) {
  SectionWaitTable& table = WaitTable();
  std::lock_guard lock(table.mutex);
  const bool room = table.sections.size() < SectionWaits::kSections || table.sections.contains(cs);
  SectionWaits& w = table.sections[room ? cs : 0];
  w.section = room ? cs : 0;
  ++w.waits, w.yields += yields, w.ns += ns;
  w.under_10us += ns < 10'000, w.under_100us += ns < 100'000, w.under_1ms += ns < 1'000'000;
  if (ns < w.longest_ns) return;
  w.longest_ns = ns, w.longest_waiter = waiter, w.longest_owner = owner;
  // The waiter has the section and has not recorded itself yet: the record is still its predecessor's.
  const SectionHolder* holder = HolderOf(cs, false);
  w.last_holder = holder ? holder->thread : 0;
  for (size_t i = 0; i < SectionWaits::kCallers; ++i) w.last_callers[i] = holder ? holder->callers[i] : 0;
}

// The section is held by another thread: yields until it is taken (the scheduler's wait comes later).
[[gnu::noinline]] void WaitForSection(Guest g, std::atomic<int32_t>& count, uint32_t cs, uint32_t thread) {
  const bool counted = g_count_section_waits.load(std::memory_order_relaxed);
  const uint32_t owner = counted ? g.Load32(cs + kCsOwner) : 0;
  const auto began = counted ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
  uint64_t yields = 0;
  int32_t expected;
  do {
    std::this_thread::yield();
    ++yields;
    expected = -1;
  } while (!count.compare_exchange_strong(expected, 0));
  if (!counted) return;
  // With the section held: its holds are a little longer while counting.
  const auto waited = std::chrono::steady_clock::now() - began;
  RecordSectionWait(cs, g.Load32(thread + kThreadId), owner ? g.Load32(owner + kThreadId) : 0, yields,
                    uint64_t(std::chrono::nanoseconds(waited).count()));
}

}  // namespace

void RecordSectionHolder(Guest g, uint32_t pcr, uint32_t cs, uint32_t lr, uint32_t sp) {
  if (!g_count_section_waits.load(std::memory_order_relaxed)) return;
  const uint32_t thread = CurrentThread(g, pcr);
  if (g.Load32(cs + kCsOwner) != thread || g.Load32(cs + kCsRecursion) != 1) return;
  SectionHolder* holder = HolderOf(cs, true);
  if (!holder) return;
  holder->thread = g.Load32(thread + kThreadId);
  holder->callers[0] = lr;
  // Outwards, inside the thread's own stack only.
  const uint32_t base = g.Load32(pcr + kPcrStackBase), end = g.Load32(pcr + kPcrStackEnd);
  const auto inside = [&](uint32_t frame) { return frame % 4 == 0 && frame >= end && frame < base && base - frame >= 4; };
  for (size_t i = 1; i < SectionWaits::kCallers; ++i) {
    const uint32_t outer = inside(sp) ? g.Load32(sp) : 0;
    const bool frame = outer > sp && outer - sp >= 16 && outer <= base && outer % 4 == 0;
    holder->callers[i] = frame ? g.Load32(outer - 8) : 0;
    sp = frame ? outer : 0;
  }
}

void CountSectionWaits(bool on) {
  SectionWaitTable& table = WaitTable();
  std::lock_guard lock(table.mutex);
  table.sections.clear();
  if (on && !g_section_holders.load()) g_section_holders.store(new SectionHolder[kHolderSlots], std::memory_order_release);
  g_count_section_waits.store(on, std::memory_order_relaxed);
}

std::vector<SectionWaits> TakeSectionWaits() {
  std::unordered_map<uint32_t, SectionWaits> sections;
  {
    SectionWaitTable& table = WaitTable();
    std::lock_guard lock(table.mutex);
    sections.swap(table.sections);
  }
  std::vector<SectionWaits> all;
  all.reserve(sections.size());
  for (const auto& [address, waits] : sections) all.push_back(waits);
  std::sort(all.begin(), all.end(), [](const SectionWaits& a, const SectionWaits& b) { return a.ns > b.ns; });
  return all;
}

std::vector<std::string> TakeSectionWaitReport(double seconds) {
  if (!g_count_section_waits.load(std::memory_order_relaxed)) return {};
  const std::vector<SectionWaits> sections = TakeSectionWaits();
  uint64_t waits = 0, yields = 0, ns = 0;
  for (const SectionWaits& w : sections) waits += w.waits, yields += w.yields, ns += w.ns;
  std::vector<std::string> lines;
  char line[400];
  std::snprintf(line, sizeof(line), "critical sections over %.1f s: %llu waits on %zu sections, %.1f ms waited (%.2f%% of "
                "a thread), %llu yields", seconds, (unsigned long long)waits, sections.size(), double(ns) / 1e6,
                seconds > 0 ? double(ns) / seconds / 1e7 : 0.0, (unsigned long long)yields);
  lines.push_back(line);
  for (size_t i = 0; i < std::min<size_t>(sections.size(), 8); ++i) {
    const SectionWaits& w = sections[i];
    std::snprintf(line, sizeof(line), "critical section %08X: %llu waits, %.3f ms in all, longest %.3f ms (thread %08X, "
                  "held by %08X as it began, last by %08X from %08X < %08X < %08X); %.1f yields a wait; %llu under 10 us, %llu under 100 us, %llu under 1 ms",
                  w.section, (unsigned long long)w.waits, double(w.ns) / 1e6, double(w.longest_ns) / 1e6,
                  w.longest_waiter, w.longest_owner, w.last_holder, w.last_callers[0], w.last_callers[1],
                  w.last_callers[2], double(w.yields) / double(w.waits),
                  (unsigned long long)w.under_10us, (unsigned long long)w.under_100us, (unsigned long long)w.under_1ms);
    lines.push_back(line);
  }
  return lines;
}

void RtlInitializeCriticalSection(Guest g, uint32_t cs) { InitializeCriticalSection(g, cs, 0); }

uint32_t RtlInitializeCriticalSectionAndSpinCount(Guest g, uint32_t cs, uint32_t spin_count) {
  // Rounded up to 256-spin intervals, at most 255 of them.
  uint32_t div = (spin_count + 255) >> 8;
  if (div > 255) div = 255;
  InitializeCriticalSection(g, cs, uint8_t(div));
  return 0;
}

void RtlEnterCriticalSection(Guest g, uint32_t pcr, uint32_t cs) {
  const uint32_t thread = CurrentThread(g, pcr);
  std::atomic<int32_t>& count = LockCount(g, cs);
  if (g.Load32(cs + kCsOwner) == thread) {
    count.fetch_add(1);
    g.Store32(cs + kCsRecursion, g.Load32(cs + kCsRecursion) + 1);
    return;
  }
  int32_t expected = -1;
  if (!count.compare_exchange_strong(expected, 0)) [[unlikely]] WaitForSection(g, count, cs, thread);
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
  count.fetch_sub(1);  // a waiter, if any, is woken by the scheduler later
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

uint32_t KeQueryPerformanceFrequency() { return 50'000'000; }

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
