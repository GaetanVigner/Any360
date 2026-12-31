#include "any360/sys/objects.h"
#include "any360/sys/activity.h"
#include "any360/sys/wait_lanes.h"
#include "any360/sys/guest_writes.h"
#include "any360/sys/scheduler.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace any360::sys {

namespace {

constexpr uint32_t kStatusSuccess = 0;

void CpuPause() {
#if defined(__x86_64__) || defined(_M_X64)
  _mm_pause();
#elif defined(__aarch64__)
  __asm__ __volatile__("yield");
#endif
}

// Object header stores made while dispatcher_mutex_ is held: written through Guest::unwatched, the ranges written past
// a watch told to the host (TellGuestWritten) when the thread's outermost HeaderScope ends, after the lock.
struct HeaderWrite {
  uint32_t address, length;
};
thread_local std::vector<HeaderWrite> t_header_writes;
thread_local int t_header_scopes = 0;

class HeaderScope {
 public:
  HeaderScope() { ++t_header_scopes; }
  ~HeaderScope() {
    if (--t_header_scopes || t_header_writes.empty()) return;
    for (const HeaderWrite& w : t_header_writes) TellGuestWritten(w.address, w.length);
    t_header_writes.clear();
  }
  HeaderScope(const HeaderScope&) = delete;
  HeaderScope& operator=(const HeaderScope&) = delete;
};

template <typename T>
void StoreHeader(Guest g, uint32_t address, T value) {
  uint8_t* at = g.unwatched(address);
  if constexpr (sizeof(T) > 1) value = std::byteswap(value);
  std::memcpy(at, &value, sizeof(T));
  if (at == g.host(address)) return;
  for (const HeaderWrite& w : t_header_writes) {
    if (w.address == address && w.length >= sizeof(T)) return;
  }
  t_header_writes.push_back({address, uint32_t(sizeof(T))});
}

void InitializeHeader(Guest g, uint32_t object, uint8_t type, uint32_t signal_state) {
  g.Store8(object + kHeaderType, type);
  g.Store8(object + 1, 0);
  g.Store8(object + 2, 0);
  g.Store8(object + 3, 0);
  g.Store32(object + kHeaderSignalState, signal_state);
  // An empty wait list: the list head points at itself.
  g.Store32(object + kHeaderWaitListFlink, object + kHeaderWaitListFlink);
  g.Store32(object + kHeaderWaitListBlink, object + kHeaderWaitListFlink);
}

// How long a wait may last: for ever without a timeout, a relative timeout's length (negative, 100 ns units), or the
// time left until an absolute one (a system time; zero once it has passed). Past half of what nanoseconds hold (146
// years; INT64_MIN, Sleep(INFINITE)'s interval, among them): for ever, so that no deadline after now overflows.
std::chrono::nanoseconds WaitLimit(const int64_t* timeout) {
  constexpr auto kForever = std::chrono::nanoseconds::max();
  constexpr uint64_t kMaxUnits = uint64_t(kForever.count() / 2 / 100);
  if (!timeout) return kForever;
  if (*timeout <= 0) {
    const uint64_t units = uint64_t(0) - uint64_t(*timeout);
    return units > kMaxUnits ? kForever : std::chrono::nanoseconds(int64_t(units) * 100);
  }
  const uint64_t now = SystemTime(), due = uint64_t(*timeout);
  if (due <= now) return std::chrono::nanoseconds(0);
  return due - now > kMaxUnits ? kForever : std::chrono::nanoseconds((due - now) * 100);
}

}  // namespace

uint64_t SystemTime() {
  // 1601-01-01 to 1970-01-01 in 100 ns units.
  const auto since_epoch = std::chrono::system_clock::now().time_since_epoch();
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(since_epoch).count() / 100) + 116444736000000000ull;
}


void ObjectManager::SetKernelHeap(uint32_t begin, uint32_t size) {
  heap_begin_ = heap_next_ = begin;
  heap_end_ = begin + size;
}

void ObjectManager::Reset() {
  std::lock_guard lock(lifetime_mutex_);
  std::lock_guard dispatcher(dispatcher_mutex_);
  const char* verify = std::getenv("ANY360_VERIFY_OBJECT_HINTS");
  verify_hints_ = verify && *verify && *verify != '0';
  for (size_t i = 0; i < entries_.size(); ++i) SetSlot(i, 0);
  entries_.clear();
  first_free_ = 0;
  open_handles_.Clear();
  references_.Clear();
  timers_.clear();
  timer_apcs_.clear();
  free_blocks_.clear();
  free_blocks_.reserve(64);
  freeable_.Clear();
  {
    std::lock_guard lock(ports_mutex_);
    ports_.clear();
  }
  heap_next_ = heap_begin_;
}

uint32_t ObjectManager::Allocate(uint32_t size, bool freed_on_close, uint32_t hint) {
  const uint32_t aligned = (size + 15) & ~15u;
  std::lock_guard lock(lifetime_mutex_);
  uint32_t at = 0;
  // First fit among the freed blocks (lowest address first), then the untouched rest of the heap. What is left of
  // the block stays in its place in the order.
  for (auto it = free_blocks_.begin(); it != free_blocks_.end(); ++it) {
    if (it->second < aligned) continue;
    at = it->first;
    const uint32_t left = it->second - aligned;
    if (left) {
      *it = {at + aligned, left};
    } else {
      free_blocks_.erase(it);
    }
    break;
  }
  if (!at) {
    if (heap_next_ + aligned > heap_end_) return 0;
    at = heap_next_;
    heap_next_ += aligned;
  }
  if (freed_on_close) freeable_[at] = aligned | hint;
  return at;
}

uint32_t ObjectManager::AllocateObject(uint32_t size, bool freed_on_close) { return Allocate(size, freed_on_close); }

uint32_t ObjectManager::AllocatePlainObject(uint32_t size, int close_hook) {
  const bool hinted = close_hook >= kNoCloseHook && close_hook < 7;
  return Allocate(size, true, hinted ? kHintPlain | uint32_t(close_hook + 1) << 1 : 0);
}

bool ObjectManager::ClearHint(uint32_t object) {
  std::lock_guard lock(lifetime_mutex_);
  uint32_t* owned = freeable_.Find(object);
  if (owned) *owned &= ~kHintMask;
  return owned != nullptr;
}

void ObjectManager::HintBroken(uint32_t object, const char* what) {
  std::fprintf(stderr, "any360::sys: object %08X was allocated plain, but %s held state for it\n", object, what);
  std::fflush(stderr);
  std::abort();
}

void ObjectManager::ReferenceObject(uint32_t object) {
  std::lock_guard lock(lifetime_mutex_);
  ++references_[object];
}

void ObjectManager::HandleClosed(uint32_t handle, Entry& e) {
  e.open = false;
  SetSlot((handle - handle_base_) / 4, 0);
  first_free_ = std::min<size_t>(first_free_, (handle - handle_base_) / 4);
  if (uint32_t* count = open_handles_.Find(e.object); count && --*count == 0) open_handles_.Erase(e.object);
}

void ObjectManager::Release(uint32_t object) {
  std::lock_guard lock(lifetime_mutex_);
  const uint32_t* owned = freeable_.Find(object);
  if (!owned || references_.Contains(object) || HasOpenHandle(object)) return;
  const bool plain = *owned & kHintPlain;
  uint32_t at = object, size = *owned & ~kHintMask;
  if (plain && !verify_hints_) {
    freeable_.Erase(object);
  } else {
    bool timer, freed = false, port;
    {
      std::lock_guard dispatcher(dispatcher_mutex_);
      const size_t armed = timers_.size();
      timers_.erase(std::remove(timers_.begin(), timers_.end(), object), timers_.end());
      timer = timers_.size() != armed;
      timer |= timer_apcs_.erase(object) != 0;
    }
    freeable_.Erase(object);
    for (auto hook : free_hooks_) freed |= hook(object);
    {
      std::lock_guard lock(ports_mutex_);
      port = ports_.erase(object) != 0;
    }
    if (plain && (timer || freed || port)) HintBroken(object, timer ? "a timer" : freed ? "a free hook" : "a port");
  }
  // Merged with the free blocks on either side; one that reaches the untouched rest of the heap joins it.
  auto next = std::lower_bound(free_blocks_.begin(), free_blocks_.end(), std::pair<uint32_t, uint32_t>{at, 0});
  if (next != free_blocks_.end() && next->first == at + size) {
    size += next->second;
    next = free_blocks_.erase(next);
  }
  if (next != free_blocks_.begin()) {
    auto previous = std::prev(next);
    if (previous->first + previous->second == at) {
      at = previous->first;
      size += previous->second;
      next = free_blocks_.erase(previous);
    }
  }
  if (at + size == heap_next_) {
    heap_next_ = at;
  } else {
    free_blocks_.insert(next, {at, size});
  }
}

uint32_t ObjectManager::AddHandle(uint32_t object, const std::string& name) {
  std::lock_guard lock(lifetime_mutex_);
  ++open_handles_[object];
  for (size_t i = first_free_; i < entries_.size(); ++i) {
    if (!entries_[i].open) {
      entries_[i].object = object;
      entries_[i].open = true;
      entries_[i].name = name;
      SetSlot(i, object);
      first_free_ = i + 1;
      return handle_base_ + uint32_t(i) * 4;
    }
  }
  entries_.push_back({object, true, name});
  SetSlot(entries_.size() - 1, object);
  first_free_ = entries_.size();
  return handle_base_ + uint32_t(entries_.size() - 1) * 4;
}

ObjectManager::Entry* ObjectManager::Find(uint32_t handle) {
  if (handle < handle_base_ || (handle & 3)) return nullptr;
  std::lock_guard lock(lifetime_mutex_);
  const uint32_t index = (handle - handle_base_) / 4;
  if (index >= entries_.size() || !entries_[index].open) return nullptr;
  return &entries_[index];
}

ObjectManager::Entry* ObjectManager::FindByName(const std::string& name) {
  if (name.empty()) return nullptr;
  std::lock_guard lock(lifetime_mutex_);
  for (Entry& e : entries_) {
    if (e.open && e.name == name) return &e;
  }
  return nullptr;
}

// OBJECT_ATTRIBUTES: root directory, a pointer to an ANSI_STRING name, attributes.
std::string ObjectManager::NameOf(Guest g, uint32_t attributes) const {
  if (!attributes) return {};
  const uint32_t string = g.Load32(attributes + 4);
  if (!string) return {};
  const uint16_t length = g.Load16(string);
  const uint32_t pointer = g.Load32(string + 4);
  if (!pointer || !length) return {};
  return std::string(reinterpret_cast<const char*>(g.host(pointer)), length);
}

void ObjectManager::SetSlot(size_t index, uint32_t object) {
  const size_t chunk = index / kSlotChunk;
  std::atomic<uint32_t>* slots = slot_chunks_[chunk].load(std::memory_order_relaxed);
  if (!slots) {
    if (!object) return;
    slot_storage_[chunk] = std::make_unique<std::atomic<uint32_t>[]>(kSlotChunk);
    slots = slot_storage_[chunk].get();
    slot_chunks_[chunk].store(slots, std::memory_order_release);
  }
  slots[index % kSlotChunk].store(object, std::memory_order_release);
}

uint32_t ObjectManager::Lookup(uint32_t handle) {
  const uint32_t offset = handle - handle_base_;
  if (offset >= kHandleRange || (offset & 3)) return 0;
  const uint32_t index = offset / 4;
  const std::atomic<uint32_t>* slots = slot_chunks_[index / kSlotChunk].load(std::memory_order_acquire);
  return slots ? slots[index % kSlotChunk].load(std::memory_order_acquire) : 0;
}

// --- dispatcher routines ---------------------------------------------------------------------------------------

void ObjectManager::InitializeEvent(Guest g, uint32_t event, uint32_t type, uint32_t initial_state) {
  InitializeHeader(g, event, uint8_t(type), initial_state ? 1 : 0);
}

uint32_t ObjectManager::SetEvent(Guest g, uint32_t event) {
  const HeaderScope headers;
  std::lock_guard lock(dispatcher_mutex_);
  const uint32_t previous = g.Load32(event + kHeaderSignalState);
  StoreHeader<uint32_t>(g, event + kHeaderSignalState, SignalEvent(g, event) ? 0 : 1);
  return previous;
}

uint32_t ObjectManager::ResetEvent(Guest g, uint32_t event) {
  const HeaderScope headers;
  std::lock_guard lock(dispatcher_mutex_);
  const uint32_t previous = g.Load32(event + kHeaderSignalState);
  StoreHeader<uint32_t>(g, event + kHeaderSignalState, 0);
  return previous;
}

uint32_t ObjectManager::PulseEvent(Guest g, uint32_t event) {
  const HeaderScope headers;
  std::lock_guard lock(dispatcher_mutex_);
  const uint32_t previous = g.Load32(event + kHeaderSignalState);
  if (previous) {
    TakeStates(g, event);
  } else {
    SignalEvent(g, event);
  }
  StoreHeader<uint32_t>(g, event + kHeaderSignalState, 0);
  return previous;
}

void ObjectManager::InitializeSemaphore(Guest g, uint32_t semaphore, uint32_t count, uint32_t limit) {
  InitializeHeader(g, semaphore, kSemaphore, count);
  g.Store32(semaphore + kSemaphoreLimit, limit);
}

uint32_t ObjectManager::ReleaseSemaphore(Guest g, uint32_t semaphore, uint32_t adjustment, uint32_t& status) {
  const HeaderScope headers;
  std::lock_guard lock(dispatcher_mutex_);
  const uint32_t previous = g.Load32(semaphore + kHeaderSignalState);
  const uint32_t limit = g.Load32(semaphore + kSemaphoreLimit);
  if (adjustment > limit || previous > limit - adjustment) {
    status = kStatusSemaphoreLimitExceeded;
    return previous;
  }
  StoreHeader<uint32_t>(g, semaphore + kHeaderSignalState, previous + adjustment);
  Wake(semaphore);
  status = kStatusSuccess;
  return previous;
}

void ObjectManager::InitializeTimer(Guest g, uint32_t timer, uint32_t type, uint32_t process_type) {
  // The other fields carry through calls; the header, due time and period are reset. An armed timer initialised
  // again is no longer armed.
  if (g.Load8(timer + 3)) {
    std::lock_guard lock(dispatcher_mutex_);
    if (const auto it = std::find(timers_.begin(), timers_.end(), timer); it != timers_.end()) timers_.erase(it);
  }
  g.Store8(timer + kHeaderType, uint8_t(kNotificationTimer + (type & 1)));
  g.Store8(timer + 2, uint8_t(process_type));
  g.Store8(timer + 3, 0);  // inserted
  g.Store32(timer + kHeaderSignalState, 0);
  g.Store32(timer + kHeaderWaitListFlink, timer + kHeaderWaitListFlink);
  g.Store32(timer + kHeaderWaitListBlink, timer + kHeaderWaitListFlink);
  g.Store64(timer + kTimerDueTime, 0);
  g.Store32(timer + kTimerPeriod, 0);
}

uint32_t ObjectManager::SetTimer(Guest g, uint32_t timer, int64_t due_time, uint32_t period_ms) {
  const HeaderScope headers;
  std::lock_guard lock(dispatcher_mutex_);
  const bool was_armed = std::find(timers_.begin(), timers_.end(), timer) != timers_.end();
  const uint64_t now = SystemTime(), ahead = uint64_t(0) - uint64_t(due_time);
  uint64_t due = due_time >= 0 ? uint64_t(due_time) : ahead > ~now ? ~0ull : now + ahead;
  if (period_ms) due = std::max(due, now);
  StoreHeader<uint64_t>(g, timer + kTimerDueTime, due);
  StoreHeader<uint32_t>(g, timer + kTimerPeriod, period_ms);
  StoreHeader<uint32_t>(g, timer + kHeaderSignalState, 0);
  StoreHeader<uint8_t>(g, timer + 3, 1);
  if (!was_armed) timers_.push_back(timer);
  // The waits that sleep on it, and the wait of the thread its APC goes to, went to sleep before this due time
  // was known: they wake to sleep again until it, not until their next look.
  Wake(timer);
  if (const auto apc = timer_apcs_.find(timer); apc != timer_apcs_.end()) AlertThread(apc->second.thread);
  return was_armed ? 1 : 0;
}

uint32_t ObjectManager::CancelTimer(Guest g, uint32_t timer) {
  if (!g.Load8(timer + 3)) return 0;
  const HeaderScope headers;
  std::lock_guard lock(dispatcher_mutex_);
  auto it = std::find(timers_.begin(), timers_.end(), timer);
  if (it == timers_.end()) return 0;
  timers_.erase(it);
  StoreHeader<uint8_t>(g, timer + 3, 0);
  return 1;
}

void ObjectManager::Poll(Guest g) {
  const HeaderScope headers;
  std::lock_guard lock(dispatcher_mutex_);
  const uint64_t now = SystemTime();
  for (size_t i = 0; i < timers_.size();) {
    const uint32_t timer = timers_[i];
    if (g.Load64(timer + kTimerDueTime) > now) {
      ++i;
      continue;
    }
    StoreHeader<uint32_t>(g, timer + kHeaderSignalState, 1);
    Wake(timer);
    if (const auto apc = timer_apcs_.find(timer); apc != timer_apcs_.end()) {
      const TimerApc& a = apc->second;
      Threads().QueueApcTo(a.thread, a.routine, a.context, uint32_t(now), uint32_t(now >> 32));
    }
    const uint32_t period = g.Load32(timer + kTimerPeriod);
    if (period) {
      StoreHeader<uint64_t>(g, timer + kTimerDueTime,
                            NextTimerDue(g.Load64(timer + kTimerDueTime), uint64_t(period) * 10'000, now));
      ++i;
    } else {
      StoreHeader<uint8_t>(g, timer + 3, 0);
      timers_.erase(timers_.begin() + long(i));
    }
  }
}

void ObjectManager::InitializeMutant(Guest g, uint32_t mutant, uint32_t owner_thread) {
  InitializeHeader(g, mutant, kMutant, owner_thread ? 0 : 1);
  g.Store32(mutant + 16, mutant + 16);  // mutant list entry, unlinked
  g.Store32(mutant + 20, mutant + 16);
  g.Store32(mutant + kMutantOwner, owner_thread);
  g.Store8(mutant + kMutantAbandoned, 0);
  g.Store8(mutant + kMutantAbandoned + 1, 0);
}

uint32_t ObjectManager::ReleaseMutant(Guest g, uint32_t mutant, uint32_t current_thread, uint32_t& status) {
  const HeaderScope headers;
  std::lock_guard lock(dispatcher_mutex_);
  const uint32_t previous = g.Load32(mutant + kHeaderSignalState);
  if (g.Load32(mutant + kMutantOwner) != current_thread) {
    status = kStatusMutantNotOwned;
    return previous;
  }
  const uint32_t state = previous + 1;
  StoreHeader<uint32_t>(g, mutant + kHeaderSignalState, state);
  if (state == 1) StoreHeader<uint32_t>(g, mutant + kMutantOwner, 0);
  Wake(mutant);
  status = kStatusSuccess;
  return previous;
}

// --- handles ---------------------------------------------------------------------------------------------------

uint32_t ObjectManager::CreateEvent(Guest g, uint32_t handle_out, uint32_t attributes, uint32_t type, uint32_t initial_state) {
  const std::string name = NameOf(g, attributes);
  if (Entry* existing = FindByName(name)) {
    const uint8_t t = g.Load8(existing->object + kHeaderType);
    if (t != kNotificationEvent && t != kSynchronizationEvent) return kStatusInvalidHandle;
    if (handle_out) g.Store32(handle_out, AddHandle(existing->object, existing->name));
    return kStatusObjectNameExists;
  }
  const uint32_t object = Allocate(kEventSize, true);
  if (!object) return kStatusNoMemory;
  InitializeEvent(g, object, type ? kSynchronizationEvent : kNotificationEvent, initial_state);
  const uint32_t handle = AddHandle(object, name);
  if (handle_out) g.Store32(handle_out, handle);
  return kStatusSuccess;
}

uint32_t ObjectManager::CreateSemaphore(Guest g, uint32_t handle_out, uint32_t attributes, uint32_t count, uint32_t limit) {
  const std::string name = NameOf(g, attributes);
  if (Entry* existing = FindByName(name)) {
    if (g.Load8(existing->object + kHeaderType) != kSemaphore) return kStatusInvalidHandle;
    if (handle_out) g.Store32(handle_out, AddHandle(existing->object, existing->name));
    return kStatusObjectNameExists;
  }
  if (count > limit) return kStatusInvalidParameter;
  const uint32_t object = Allocate(kSemaphoreSize, true);
  if (!object) return kStatusNoMemory;
  InitializeSemaphore(g, object, count, limit);
  const uint32_t handle = AddHandle(object, name);
  if (handle_out) g.Store32(handle_out, handle);
  return kStatusSuccess;
}

uint32_t ObjectManager::CreateMutant(Guest g, uint32_t handle_out, uint32_t attributes, uint32_t initial_owner, uint32_t thread) {
  const std::string name = NameOf(g, attributes);
  if (Entry* existing = FindByName(name)) {
    if (g.Load8(existing->object + kHeaderType) != kMutant) return kStatusInvalidHandle;
    if (handle_out) g.Store32(handle_out, AddHandle(existing->object, existing->name));
    return kStatusObjectNameExists;
  }
  const uint32_t object = Allocate(kMutantSize, true);
  if (!object) return kStatusNoMemory;
  InitializeMutant(g, object, initial_owner ? thread : 0);
  const uint32_t handle = AddHandle(object, name);
  if (handle_out) g.Store32(handle_out, handle);
  return kStatusSuccess;
}

bool ObjectManager::EventHandleValid(uint32_t handle) {
  if (!OwnsHandle(handle) && foreign_.is_event) return foreign_.is_event(handle);
  return Lookup(handle) != 0;
}

uint32_t ObjectManager::NtSetEvent(Guest g, uint32_t handle, uint32_t previous_out) {
  if (!OwnsHandle(handle) && foreign_.set_event) {
    if (previous_out) g.Store32(previous_out, 0);
    return foreign_.set_event(handle);
  }
  const uint32_t object = Lookup(handle);
  if (!object) return kStatusInvalidHandle;
  const uint32_t previous = SetEvent(g, object);
  if (previous_out) g.Store32(previous_out, previous);
  return kStatusSuccess;
}

uint32_t ObjectManager::NtPulseEvent(Guest g, uint32_t handle, uint32_t previous_out) {
  const uint32_t object = Lookup(handle);
  if (!object) return kStatusInvalidHandle;
  const uint32_t previous = PulseEvent(g, object);
  if (previous_out) g.Store32(previous_out, previous);
  return kStatusSuccess;
}

uint32_t ObjectManager::NtClearEvent(Guest g, uint32_t handle) {
  const uint32_t object = Lookup(handle);
  if (!object) return kStatusInvalidHandle;
  ResetEvent(g, object);
  return kStatusSuccess;
}

uint32_t ObjectManager::NtQueryEvent(Guest g, uint32_t handle, uint32_t out) {
  const uint32_t object = Lookup(handle);
  if (!object) return kStatusInvalidHandle;
  g.Store32(out, g.Load8(object + kHeaderType));
  g.Store32(out + 4, g.Load32(object + kHeaderSignalState));
  return kStatusSuccess;
}

uint32_t ObjectManager::NtReleaseSemaphore(Guest g, uint32_t handle, uint32_t count, uint32_t previous_out) {
  const uint32_t object = Lookup(handle);
  if (!object) return kStatusInvalidHandle;
  uint32_t status;
  const uint32_t previous = ReleaseSemaphore(g, object, count, status);
  if (previous_out) g.Store32(previous_out, previous);
  return status;
}

uint32_t ObjectManager::NtReleaseMutant(Guest g, uint32_t handle, uint32_t thread) {
  const uint32_t object = Lookup(handle);
  if (!object) return kStatusInvalidHandle;
  uint32_t status;
  ReleaseMutant(g, object, thread, status);
  return status;
}

uint32_t ObjectManager::CreateTimer(Guest g, uint32_t handle_out, uint32_t attributes, uint32_t type) {
  const std::string name = NameOf(g, attributes);
  if (Entry* existing = FindByName(name)) {
    const uint8_t t = g.Load8(existing->object + kHeaderType);
    if (t != kNotificationTimer && t != kSynchronizationTimer) return kStatusInvalidHandle;
    if (handle_out) g.Store32(handle_out, AddHandle(existing->object, existing->name));
    return kStatusObjectNameExists;
  }
  const uint32_t object = Allocate(kTimerSize, true);
  if (!object) return kStatusNoMemory;
  InitializeTimer(g, object, type, 0);
  const uint32_t handle = AddHandle(object, name);
  if (handle_out) g.Store32(handle_out, handle);
  return kStatusSuccess;
}

uint32_t ObjectManager::NtSetTimerEx(Guest g, uint32_t handle, uint32_t due_time_ptr, uint32_t routine, uint32_t context,
                                    uint32_t thread, uint32_t period_ms, uint32_t previous_out) {
  const uint32_t object = Lookup(handle);
  if (!object) return kStatusInvalidHandle;
  if (!due_time_ptr) return kStatusInvalidParameter;
  ClearHint(object);  // a timer's state: the full close path (taken before the dispatcher lock, in lock order)
  {
    std::lock_guard lock(dispatcher_mutex_);
    if (routine) {
      timer_apcs_[object] = {thread, routine, context};
    } else {
      timer_apcs_.erase(object);
    }
  }
  const uint32_t previous = SetTimer(g, object, int64_t(g.Load64(due_time_ptr)), period_ms);
  if (previous_out) g.Store32(previous_out, previous);
  return kStatusSuccess;
}

uint32_t ObjectManager::NtCancelTimer(Guest g, uint32_t handle, uint32_t current_state_out) {
  const uint32_t object = Lookup(handle);
  if (!object) return kStatusInvalidHandle;
  const uint8_t type = g.Load8(object + kHeaderType);
  if (type != kNotificationTimer && type != kSynchronizationTimer) return kStatusObjectTypeMismatch;
  CancelTimer(g, object);
  if (current_state_out) g.Store8(current_state_out, g.Load32(object + kHeaderSignalState) != 0);
  return kStatusSuccess;
}

int ObjectManager::AddCloseHook(bool (*hook)(uint32_t object)) {
  auto it = std::find(close_hooks_.begin(), close_hooks_.end(), hook);
  if (it != close_hooks_.end()) return int(it - close_hooks_.begin());
  close_hooks_.push_back(hook);
  return int(close_hooks_.size() - 1);
}

void ObjectManager::AddFreeHook(bool (*hook)(uint32_t object)) {
  std::lock_guard lock(lifetime_mutex_);  // Release walks the hooks under it
  if (std::find(free_hooks_.begin(), free_hooks_.end(), hook) == free_hooks_.end()) free_hooks_.push_back(hook);
}

uint32_t ObjectManager::Close(uint32_t handle) {
  if (handle < handle_base_ || (handle & 3)) return kStatusInvalidHandle;
  uint32_t object, hint = 0;
  bool last;
  {
    // One section: the handle found and closed, and whether it was the object's last (one of two threads closing a
    // handle closes it).
    std::lock_guard lock(lifetime_mutex_);
    const uint32_t index = (handle - handle_base_) / 4;
    if (index >= entries_.size() || !entries_[index].open) return kStatusInvalidHandle;
    Entry& e = entries_[index];
    object = e.object;
    HandleClosed(handle, e);
    last = !HasOpenHandle(object);
    if (const uint32_t* owned = freeable_.Find(object)) hint = *owned & kHintMask;
  }
  // The close hooks outside the lock (they take their own), and before Release: once the block is freed another
  // thread may reuse its address, and a hook run then would strip the new object's state. A plain object's own hook
  // alone (the hint read under the lock).
  if (last) {
    const int owner = int(hint >> 1) - 1;
    if ((hint & kHintPlain) && !verify_hints_) {
      if (owner >= 0 && size_t(owner) < close_hooks_.size()) close_hooks_[owner](object);
    } else {
      for (size_t i = 0; i < close_hooks_.size(); ++i) {
        if (close_hooks_[i](object) && (hint & kHintPlain) && int(i) != owner) {
          static const char* const kHooks[] = {"close hook 0", "close hook 1", "close hook 2", "close hook 3", "a close hook"};
          HintBroken(object, kHooks[std::min<size_t>(i, 4)]);
        }
      }
    }
  }
  Release(object);
  return kStatusSuccess;
}

uint32_t ObjectManager::Duplicate(Guest g, uint32_t handle, uint32_t new_handle_out, uint32_t options) {
  std::lock_guard lock(lifetime_mutex_);
  Entry* e = Find(handle);
  if (!e) return kStatusInvalidHandle;
  const uint32_t duplicate = AddHandle(e->object, e->name);
  if (new_handle_out) g.Store32(new_handle_out, duplicate);
  if (options == 1) HandleClosed(handle, *e);  // DUPLICATE_CLOSE_SOURCE (the duplicate keeps the object open)
  return kStatusSuccess;
}

uint32_t ObjectManager::ReferenceObjectByHandle(Guest g, uint32_t handle, uint32_t thread, uint32_t object_out) {
  // The current-thread pseudo handle references the thread as any handle does: the title's ObDereferenceObject that
  // follows must not take the thread's own reference, which keeps its object until it ends.
  if (handle == kCurrentThreadHandle) {
    if (thread) ReferenceObject(thread);
    if (object_out) g.Store32(object_out, thread);
    return kStatusSuccess;
  }
  uint32_t object;
  {
    std::lock_guard lock(lifetime_mutex_);
    object = Lookup(handle);
    if (!object) return kStatusInvalidHandle;
    ReferenceObject(object);
  }
  if (object_out) g.Store32(object_out, object);
  return kStatusSuccess;
}

uint32_t ObjectManager::OpenObjectByName(Guest g, uint32_t attributes, uint32_t handle_out) {
  constexpr uint32_t kStatusObjectNameNotFound = 0xC0000034;
  if (!attributes) return kStatusInvalidParameter;
  const Entry* e = FindByName(NameOf(g, attributes));
  if (!e) return kStatusObjectNameNotFound;
  const uint32_t object = e->object;
  const std::string name = e->name;
  const uint32_t handle = AddHandle(object, name);
  if (handle_out) g.Store32(handle_out, handle);
  return kStatusSuccess;
}

uint32_t ObjectManager::ReferenceObjectByName(Guest g, uint32_t name, uint32_t object_out) {
  constexpr uint32_t kStatusObjectNameNotFound = 0xC0000034;
  if (!name) return kStatusInvalidParameter;
  const uint16_t length = g.Load16(name);
  const uint32_t pointer = g.Load32(name + 4);
  const Entry* e = pointer && length ? FindByName(std::string(reinterpret_cast<const char*>(g.host(pointer)), length)) : nullptr;
  if (!e) return kStatusObjectNameNotFound;
  ReferenceObject(e->object);
  if (object_out) g.Store32(object_out, e->object);
  return kStatusSuccess;
}

uint32_t ObjectManager::OpenObjectByPointer(Guest g, uint32_t object, uint32_t handle_out) {
  constexpr uint32_t kStatusUnsuccessful = 0xC0000001;
  std::string name;
  bool known = false;
  std::lock_guard lock(lifetime_mutex_);
  for (const Entry& e : entries_) {
    if (e.open && e.object == object) {
      known = true;
      name = e.name;
      break;
    }
  }
  if (!known && !(object >= heap_begin_ && object < heap_next_)) return kStatusUnsuccessful;
  if (!object) return kStatusUnsuccessful;
  const uint32_t handle = AddHandle(object, name);
  if (handle_out) g.Store32(handle_out, handle);
  return kStatusSuccess;
}

uint32_t ObjectManager::SignalAndWait(Guest g, uint32_t signal, uint32_t wait, uint32_t thread, const int64_t* timeout,
                                     bool alertable) {
  constexpr uint32_t kStatusObjectTypeMismatch = 0xC0000024;
  const uint32_t object = Lookup(signal);
  if (!object || !Lookup(wait)) return kStatusInvalidHandle;
  uint32_t status;
  switch (g.Load8(object + kHeaderType)) {
    case kNotificationEvent:
    case kSynchronizationEvent: status = NtSetEvent(g, signal, 0); break;
    case kSemaphore: status = NtReleaseSemaphore(g, signal, 1, 0); break;
    case kMutant: status = NtReleaseMutant(g, signal, thread); break;
    default: return kStatusObjectTypeMismatch;
  }
  if (status != kStatusSuccess) return status;
  return WaitForHandle(g, wait, thread, timeout, alertable);
}

uint32_t ObjectManager::DereferenceObject(Guest, uint32_t object) {
  std::lock_guard lock(lifetime_mutex_);
  if (uint32_t* count = references_.Find(object); count && --*count == 0) {
    references_.Erase(object);
    Release(object);
  }
  return kStatusSuccess;
}

// --- waits -----------------------------------------------------------------------------------------------------

bool ObjectManager::TrySatisfy(Guest g, uint32_t object, uint32_t thread) {
  const uint8_t type = g.Load8(object + kHeaderType);
  const uint32_t state = g.Load32(object + kHeaderSignalState);
  switch (type) {
    case kNotificationEvent:
      return state != 0;
    case kSynchronizationEvent:
      if (!state) return false;
      StoreHeader<uint32_t>(g, object + kHeaderSignalState, 0);
      return true;
    case kSemaphore:
      if (!state) return false;
      StoreHeader<uint32_t>(g, object + kHeaderSignalState, state - 1);
      return true;
    case kMutant: {
      const uint32_t owner = g.Load32(object + kMutantOwner);
      if (int32_t(state) <= 0 && owner != thread) return false;
      StoreHeader<uint32_t>(g, object + kHeaderSignalState, state - 1);  // recursive acquisition goes negative
      StoreHeader<uint32_t>(g, object + kMutantOwner, thread);
      return true;
    }
    case kSynchronizationTimer:
      if (!state) return false;
      StoreHeader<uint32_t>(g, object + kHeaderSignalState, 0);
      return true;
    default:
      return state != 0;
  }
}

bool ObjectManager::IsSatisfiable(Guest g, uint32_t object, uint32_t thread) const {
  const uint8_t type = g.Load8(object + kHeaderType);
  const uint32_t state = g.Load32(object + kHeaderSignalState);
  if (type == kMutant) return int32_t(state) > 0 || g.Load32(object + kMutantOwner) == thread;
  return state != 0;
}

// A wait's place on its objects' lists while it sleeps (under dispatcher_mutex_): the thread's own condition.
class ObjectManager::WaitRegistration {
 public:
  WaitRegistration(ObjectManager& manager, const uint32_t* objects, uint32_t count, uint32_t wait_type, uint32_t thread,
                   bool alertable)
      : manager_(manager), objects_(objects), count_(count), thread_(thread) {
    waiter_.alertable = alertable;
    waiter_.objects = objects;
    waiter_.count = count;
    waiter_.wait_type = wait_type;
    waiter_.thread = thread;
    waiter_.released.store(-1, std::memory_order_relaxed);
    waiter_.order = manager.next_wait_++;
    for (uint32_t i = 0; i < count; ++i) manager.waiters_.emplace(objects[i], &waiter_);
    if (thread) manager.thread_waits_[thread] = &waiter_;
  }
  ~WaitRegistration() {
    if (thread_) {
      const auto mine = manager_.thread_waits_.find(thread_);
      if (mine != manager_.thread_waits_.end() && mine->second == &waiter_) manager_.thread_waits_.erase(mine);
    }
    for (uint32_t i = 0; i < count_; ++i) {
      auto [first, last] = manager_.waiters_.equal_range(objects_[i]);
      for (auto it = first; it != last; ++it) {
        if (it->second == &waiter_) {
          manager_.waiters_.erase(it);
          break;
        }
      }
    }
  }
  // Until a signal on one of the objects or an APC to the thread wakes it, or `until`. True when woken.
  bool Sleep(std::unique_lock<std::recursive_mutex>& lock, std::chrono::steady_clock::time_point until) const {
    waiter_.woken = false;
    waiter_.ready.wait_until(lock, until);
    if (ShuttingDown()) {  // the title is ending: the wait never comes back to its objects
      lock.unlock();
      ParkIfShuttingDown();
    }
    return waiter_.woken;
  }
  // Whether a signal came since the sleep began (a timer the wait's own look found due is one).
  bool woken() const { return waiter_.woken; }
  // The index of the object an event's signal ended the wait with (0 for a wait on all), its objects already taken;
  // -1 while none has.
  int32_t released() const { return waiter_.released.load(std::memory_order_acquire); }

 private:
  ObjectManager& manager_;
  const uint32_t* objects_;
  uint32_t count_, thread_;
  static thread_local Waiter waiter_;
};

thread_local ObjectManager::Waiter ObjectManager::WaitRegistration::waiter_;

void ObjectManager::Wake(uint32_t object) {
  auto [first, last] = waiters_.equal_range(object);
  for (auto it = first; it != last; ++it) {
    it->second->woken = true;
    it->second->ready.notify_one();
  }
}

bool ObjectManager::Waiting(Guest g, const Waiter& waiter) const {
  if (waiter.released >= 0) return false;
  if (!waiter.thread) return true;
  return !Threads().Suspended(g, waiter.thread) && !(waiter.alertable && Threads().PendingApcs(waiter.thread));
}

int32_t ObjectManager::Satisfied(Guest g, const Waiter& waiter, uint32_t signalled) const {
  const bool any = waiter.wait_type == kWaitAny;
  for (uint32_t i = 0; i < waiter.count; ++i) {
    const uint32_t object = waiter.objects[i];
    if ((object == signalled || IsSatisfiable(g, object, waiter.thread)) == any) return any ? int32_t(i) : -1;
  }
  return any ? -1 : 0;
}

bool ObjectManager::Release(Guest g, Waiter& waiter, uint32_t signalled) {
  const int32_t index = Satisfied(g, waiter, signalled);
  if (index < 0) return false;
  const bool any = waiter.wait_type == kWaitAny;
  const uint32_t first = any ? uint32_t(index) : 0, last = any ? first + 1 : waiter.count;
  for (uint32_t i = first; i < last; ++i) {
    if (waiter.objects[i] != signalled) TrySatisfy(g, waiter.objects[i], waiter.thread);
  }
  waiter.released.store(index, std::memory_order_release);
  waiter.woken = true;
  waiter.ready.notify_one();
  return true;
}

void ObjectManager::TakeStates(Guest g, uint32_t object) {
  auto [first, last] = waiters_.equal_range(object);
  for (auto it = first; it != last; ++it) {
    if (Waiting(g, *it->second)) Release(g, *it->second, 0);
  }
}

bool ObjectManager::SignalEvent(Guest g, uint32_t event) {
  auto [first, last] = waiters_.equal_range(event);
  if (first == last) return false;
  TakeStates(g, event);
  const bool every = g.Load8(event + kHeaderType) == kNotificationEvent;
  Waiter* oldest = nullptr;
  for (auto it = first; it != last; ++it) {
    Waiter& waiter = *it->second;
    if (waiter.released >= 0) continue;
    if (!Waiting(g, waiter)) {
      waiter.woken = true;
      waiter.ready.notify_one();
    } else if (every) {
      Release(g, waiter, event);
    } else if ((!oldest || waiter.order < oldest->order) && Satisfied(g, waiter, event) >= 0) {
      oldest = &waiter;
    }
  }
  return oldest && Release(g, *oldest, event);
}

void ObjectManager::AlertThread(uint32_t kthread) {
  std::lock_guard lock(dispatcher_mutex_);
  if (const auto it = thread_waits_.find(kthread); it != thread_waits_.end()) {
    it->second->woken = true;
    it->second->ready.notify_one();
  }
}

void ObjectManager::SetWaitLook(std::chrono::microseconds longest, std::chrono::microseconds first) {
  std::lock_guard lock(dispatcher_mutex_);
  longest_look_ = std::max(longest, std::chrono::microseconds(1000));
  first_look_ = std::clamp(first, std::chrono::microseconds(1000), longest_look_);
}

ObjectManager::WaitCounts ObjectManager::wait_counts() {
  std::lock_guard lock(dispatcher_mutex_);
  return wait_counts_;
}

void ObjectManager::SetWaitLog(std::function<void(const std::string&)> log) {
  std::lock_guard lock(dispatcher_mutex_);
  wait_log_ = std::move(log);
  reported_at_ = std::chrono::steady_clock::now();
}

bool ObjectManager::SleepInWait(Guest g, std::unique_lock<std::recursive_mutex>& lock, const WaitRegistration& registration,
                                std::chrono::microseconds& look, const std::chrono::steady_clock::time_point* deadline) {
  const auto now = std::chrono::steady_clock::now();
  auto until = now + look;
  if (deadline && *deadline < until) until = *deadline;
  if (!timers_.empty()) {
    // The earliest timer: whoever sleeps wakes for it and makes it fire (Poll), for its waits and its APC.
    uint64_t due = ~0ull;
    for (const uint32_t timer : timers_) due = std::min(due, g.Load64(timer + kTimerDueTime));
    const uint64_t system = SystemTime();
    const uint64_t ahead = due > system ? std::min<uint64_t>(due - system, 36'000'000'000ull) : 0;  // an hour at most
    const auto at = now + std::chrono::nanoseconds(ahead * 100);
    if (at < until) until = at;
  }
  const bool woken = registration.Sleep(lock, until);
  ++wait_counts_.looks;
  look = woken ? first_look_ : std::min(look * 2, longest_look_);
  return woken;
}

void ObjectManager::CountWait(Guest g, bool woken, uint32_t object) {
  if (woken) {
    ++wait_counts_.on_signal;
  } else {
    ++wait_counts_.by_looking;
    ++wait_counts_.looked_types[g.Load8(object + kHeaderType) & 15];
  }
}

void ObjectManager::ReportWaits() {
  if (!wait_log_) return;
  const auto now = std::chrono::steady_clock::now();
  if (now - reported_at_ < std::chrono::seconds(10)) return;
  const double seconds = std::chrono::duration<double>(now - reported_at_).count();
  const WaitCounts& c = wait_counts_;
  const WaitCounts& r = reported_counts_;
  std::string types;
  for (int type = 0; type < 16; ++type) {
    if (const uint64_t n = c.looked_types[type] - r.looked_types[type]) {
      types += (types.empty() ? " (type " : ", type ") + std::to_string(type) + " x" + std::to_string(n);
    }
  }
  if (!types.empty()) types += ")";
  wait_log_("waits in " + std::to_string(int(seconds)) + " s: " + std::to_string(c.immediate - r.immediate) +
            " taken at once, " + std::to_string(c.slept - r.slept) + " slept: " + std::to_string(c.on_signal - r.on_signal) +
            " ended on a signal, " + std::to_string(c.by_looking - r.by_looking) + " by looking" + types + ", " +
            std::to_string(c.timed_out - r.timed_out) + " timed out, " + std::to_string(c.apcs - r.apcs) + " on an APC; " +
            std::to_string(uint64_t(double(c.looks - r.looks) / seconds)) + " wake-ups a second to look (looks from " +
            std::to_string(first_look_.count() / 1000) + " to " + std::to_string(longest_look_.count() / 1000) + " ms apart)");
  reported_counts_ = wait_counts_;
  reported_at_ = now;
}

void ObjectManager::SignalChanged(uint32_t object) {
  std::lock_guard lock(dispatcher_mutex_);
  Wake(object);
}

uint32_t ObjectManager::WaitForObjects(Guest g, uint32_t count, const uint32_t* objects, uint32_t wait_type, uint32_t thread,
                                       const int64_t* timeout, bool alertable) {
  auto attempt = [&]() -> int32_t {
    if (wait_type == kWaitAny) {
      for (uint32_t i = 0; i < count; ++i) {
        if (TrySatisfy(g, objects[i], thread)) return int32_t(i);
      }
      return -1;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (!IsSatisfiable(g, objects[i], thread)) return -1;
    }
    for (uint32_t i = 0; i < count; ++i) TrySatisfy(g, objects[i], thread);
    return 0;
  };
  Threads().ReportStacks(g);
  const HeaderScope headers;
  std::unique_lock lock(dispatcher_mutex_);
  ReportWaits();
  Poll(g);
  int32_t taken = attempt();
  if (taken >= 0) {
    ++wait_counts_.immediate;
    return uint32_t(taken);
  }
  const auto limit = WaitLimit(timeout);
  if (limit.count() == 0) return kStatusTimeout;
  const auto start = std::chrono::steady_clock::now();
  const bool bounded = limit != std::chrono::nanoseconds::max();
  const auto deadline = bounded ? start + limit : std::chrono::steady_clock::time_point::max();
  ++wait_counts_.slept;
  SysActivity().waits_slept.fetch_add(1, std::memory_order_relaxed);
  const WaitScope waits(WaitCause::kObject);
  const WaitRegistration registration(*this, objects, count, wait_type, thread, alertable);
  auto look = first_look_;
  for (;;) {
    SleepInWait(g, lock, registration, look, bounded ? &deadline : nullptr);
    Poll(g);
    if (registration.released() >= 0) {
      ++wait_counts_.on_signal;
      return uint32_t(registration.released());
    }
    taken = attempt();
    if (taken >= 0) {
      CountWait(g, registration.woken(), objects[wait_type == kWaitAny ? uint32_t(taken) : 0]);
      return uint32_t(taken);
    }
    if (alertable && Threads().PendingApcs(thread)) {
      ++wait_counts_.apcs;
      return kStatusUserApc;
    }
    if (timeout && std::chrono::steady_clock::now() - start >= limit) {
      ++wait_counts_.timed_out;
      return kStatusTimeout;
    }
  }
}

uint32_t ObjectManager::WaitForHandles(Guest g, uint32_t count, uint32_t handles, uint32_t wait_type, uint32_t thread,
                                       const int64_t* timeout, bool alertable) {
  std::vector<uint32_t> objects(count);
  for (uint32_t i = 0; i < count; ++i) {
    objects[i] = Lookup(g.Load32(handles + 4 * i));
    if (!objects[i]) return kStatusInvalidParameter;
  }
  for (const uint32_t object : objects) ReferenceObject(object);
  const uint32_t status = WaitForObjects(g, count, objects.data(), wait_type, thread, timeout, alertable);
  for (const uint32_t object : objects) DereferenceObject(g, object);
  return status;
}

uint32_t ObjectManager::WaitForObject(Guest g, uint32_t object, uint32_t thread, const int64_t* timeout, bool alertable) {
  Threads().ReportStacks(g);
  const HeaderScope headers;
  std::unique_lock lock(dispatcher_mutex_);
  ReportWaits();
  Poll(g);
  if (TrySatisfy(g, object, thread)) {
    ++wait_counts_.immediate;
    return kStatusSuccess;
  }
  const auto limit = WaitLimit(timeout);
  if (limit.count() == 0) return kStatusTimeout;
  const auto start = std::chrono::steady_clock::now();
  const bool bounded = limit != std::chrono::nanoseconds::max();
  const auto deadline = bounded ? start + limit : std::chrono::steady_clock::time_point::max();
  ++wait_counts_.slept;
  SysActivity().waits_slept.fetch_add(1, std::memory_order_relaxed);
  const WaitScope waits(WaitCause::kObject);
  const WaitRegistration registration(*this, &object, 1, kWaitAny, thread, alertable);
  auto look = first_look_;
  for (;;) {
    SleepInWait(g, lock, registration, look, bounded ? &deadline : nullptr);
    Poll(g);
    if (registration.released() >= 0) {
      ++wait_counts_.on_signal;
      return kStatusSuccess;
    }
    if (TrySatisfy(g, object, thread)) {
      CountWait(g, registration.woken(), object);
      return kStatusSuccess;
    }
    if (alertable && Threads().PendingApcs(thread)) {
      ++wait_counts_.apcs;
      return kStatusUserApc;
    }
    if (timeout && std::chrono::steady_clock::now() - start >= limit) {
      ++wait_counts_.timed_out;
      return kStatusTimeout;
    }
  }
}

void ObjectManager::WaitForSection(Guest g, uint32_t cs, uint32_t thread, std::atomic<int32_t>& lock_count,
                                   std::chrono::nanoseconds spin) {
  Threads().ReportStacks(g);
  const HeaderScope headers;
  std::unique_lock lock(dispatcher_mutex_);
  ReportWaits();
  Poll(g);
  const WaitRegistration registration(*this, &cs, 1, kWaitAny, thread, false);
  const int32_t before = lock_count.fetch_add(1);
  if (before == -1 || TrySatisfy(g, cs, thread)) {
    ++wait_counts_.immediate;
    return;
  }
  ++wait_counts_.slept;
  SysActivity().waits_slept.fetch_add(1, std::memory_order_relaxed);
  const WaitScope waits(WaitCause::kObject);
  if (before == 0 && spin.count() > 0) {
    lock.unlock();
    const auto until = std::chrono::steady_clock::now() + spin;
    while (registration.released() < 0 && std::chrono::steady_clock::now() < until) CpuPause();
    lock.lock();
  }
  auto look = first_look_;
  while (registration.released() < 0) {
    SleepInWait(g, lock, registration, look, nullptr);
    Poll(g);
    if (registration.released() < 0 && TrySatisfy(g, cs, thread)) {
      CountWait(g, registration.woken(), cs);
      return;
    }
  }
  ++wait_counts_.on_signal;
}

uint32_t ObjectManager::WaitForHandle(Guest g, uint32_t handle, uint32_t thread, const int64_t* timeout, bool alertable) {
  const uint32_t object = Lookup(handle);
  if (!object) return kStatusInvalidHandle;
  // The wait keeps the object alive should its handle be closed meanwhile, as the kernel's wait does.
  ReferenceObject(object);
  const uint32_t status = WaitForObject(g, object, thread, timeout, alertable);
  DereferenceObject(g, object);
  return status;
}

// --- I/O completion ports ---

namespace {
constexpr uint8_t kQueue = 4;
constexpr uint32_t kQueueSize = 0x28;
}  // namespace

bool ObjectManager::IsCompletionPort(Guest g, uint32_t object) const { return object && g.Load8(object) == kQueue; }

uint32_t ObjectManager::CreateIoCompletion(Guest g, uint32_t handle_out) {
  const uint32_t object = Allocate(kQueueSize, true);
  if (!object) return 0xC0000017;  // STATUS_NO_MEMORY
  std::memset(g.host(object), 0, kQueueSize);
  InitializeHeader(g, object, kQueue, 0);
  {
    std::lock_guard lock(ports_mutex_);
    ports_[object].clear();
  }
  const uint32_t handle = AddHandle(object, {});
  if (handle_out) g.Store32(handle_out, handle);
  return kStatusSuccess;
}

void ObjectManager::QueueCompletion(uint32_t port, uint32_t key, uint32_t apc_context, uint32_t status, uint32_t bytes) {
  {
    std::lock_guard lock(ports_mutex_);
    const auto it = ports_.find(port);
    if (it == ports_.end()) return;
    it->second.push_back({key, apc_context, status, bytes});
  }
  ports_ready_.notify_all();
}

// IO_COMPLETION_BASIC_INFORMATION: the number of packets waiting.
uint32_t ObjectManager::QueryIoCompletion(Guest g, uint32_t handle, uint32_t out) {
  const uint32_t port = Lookup(handle);
  if (!port) return kStatusInvalidHandle;
  if (!IsCompletionPort(g, port)) return 0xC0000024;  // STATUS_OBJECT_TYPE_MISMATCH
  if (!out) return 0xC0000005;                        // STATUS_ACCESS_VIOLATION
  std::lock_guard lock(ports_mutex_);
  const auto it = ports_.find(port);
  g.Store32(out, it == ports_.end() ? 0 : uint32_t(it->second.size()));
  return kStatusSuccess;
}

uint32_t ObjectManager::SetIoCompletion(Guest g, uint32_t handle, uint32_t key, uint32_t apc_context, uint32_t status, uint32_t bytes) {
  const uint32_t port = Lookup(handle);
  if (!port) return kStatusInvalidHandle;
  if (!IsCompletionPort(g, port)) return 0xC0000024;  // STATUS_OBJECT_TYPE_MISMATCH
  QueueCompletion(port, key, apc_context, status, bytes);
  return kStatusSuccess;
}

uint32_t ObjectManager::RemoveIoCompletion(Guest g, uint32_t handle, uint32_t key_out, uint32_t apc_out, uint32_t io_status,
                                           const int64_t* timeout) {
  const uint32_t port = Lookup(handle);
  if (!port) return kStatusInvalidHandle;
  if (!IsCompletionPort(g, port)) return 0xC0000024;
  ReferenceObject(port);
  Packet packet{};
  bool taken = false;
  {
    std::unique_lock lock(ports_mutex_);
    auto ready = [&] {
      const auto it = ports_.find(port);
      return it != ports_.end() && !it->second.empty();
    };
    const auto limit = WaitLimit(timeout);
    if (limit == std::chrono::nanoseconds::max()) {
      ports_ready_.wait(lock, ready);
      taken = true;
    } else {
      taken = ports_ready_.wait_for(lock, limit, ready);
    }
    if (taken) {
      auto& packets = ports_[port];
      packet = packets.front();
      packets.pop_front();
    }
  }
  DereferenceObject(g, port);
  if (!taken) return kStatusTimeout;
  if (key_out) g.Store32(key_out, packet.key);
  if (apc_out) g.Store32(apc_out, packet.apc_context);
  if (io_status) {
    g.Store32(io_status, packet.status);
    g.Store32(io_status + 4, packet.bytes);
  }
  return kStatusSuccess;
}

uint32_t ObCreateObject(Guest g, uint32_t type, uint32_t attributes, uint32_t size, uint32_t object_out,
                        uint32_t process_type, GuestCall3 call, void* user) {
  constexpr uint32_t kHeaderSize = 0x10, kNameInfoSize = 0x10, kFlagNamed = 1, kFlagTitleObject = 0x10;
  constexpr uint32_t kStatusObjectNameInvalid = 0xC0000033, kStatusInsufficientResources = 0xC000009A;
  constexpr uint32_t kProcessTitle = 1;
  if (object_out) g.Store32(object_out, 0);
  uint32_t flags = 0, pool = 0;
  const uint32_t attribute_bits = attributes ? g.Load32(attributes + 8) : 0;
  if (attributes && (attribute_bits & 0x1000)) {
    pool = 1, flags = kFlagTitleObject;
  } else if (attributes && (attribute_bits & 0x2000)) {
    pool = 2;
  } else if (process_type == kProcessTitle) {
    pool = 1, flags = kFlagTitleObject;
  } else {
    pool = 2;
  }
  const uint32_t allocate = g.Load32(type), pool_tag = g.Load32(type + 0x18);
  auto header = [&](uint32_t at, uint32_t header_flags) {
    g.Store32(at, 1);      // pointer count
    g.Store32(at + 4, 0);  // handle count
    g.Store32(at + 8, type);
    g.Store16(at + 12, uint16_t(header_flags));
  };
  const uint32_t name = attributes ? g.Load32(attributes + 4) : 0;
  if (!name) {
    const uint32_t at = call(allocate, size + kHeaderSize, pool_tag, pool, user);
    if (!at) return kStatusInsufficientResources;
    header(at, flags);
    if (object_out) g.Store32(object_out, at + kHeaderSize);
    return kStatusSuccess;
  }
  // The path's last component: components between backslashes, a leading backslash allowed, none empty.
  const uint32_t length = g.Load16(name), text = g.Load32(name + 4);
  const char* chars = reinterpret_cast<const char*>(g.host(text));
  uint32_t start = length && chars[0] == '\\' ? 1 : 0, last = start;
  for (uint32_t i = start; i < length; ++i) {
    if (chars[i] != '\\') continue;
    if (i == last) return kStatusObjectNameInvalid;  // an empty component
    last = i + 1;
  }
  if (last >= length) return kStatusObjectNameInvalid;  // no name, or a trailing backslash
  const uint32_t name_length = length - last, aligned = (size + 3) & ~3u;
  const uint32_t at = call(allocate, name_length + aligned + kNameInfoSize + kHeaderSize, pool_tag, pool, user);
  if (!at) return kStatusInsufficientResources;
  const uint32_t object = at + kNameInfoSize + kHeaderSize, copy = object + aligned;
  g.Store32(at, 0);      // next in directory
  g.Store32(at + 4, 0);  // object directory
  g.Store16(at + 8, uint16_t(name_length));
  g.Store16(at + 10, uint16_t(name_length));
  g.Store32(at + 12, copy);
  std::memmove(g.host(copy), g.host(text + last), name_length);
  header(at + kNameInfoSize, (flags & 0xFFFE) | kFlagNamed);
  if (object_out) g.Store32(object_out, object);
  return kStatusSuccess;
}

}  // namespace any360::sys
