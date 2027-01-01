// The object manager: the handle table and the dispatcher objects (events, semaphores, mutants) with the NT kernel's
// semantics in the guest structures, as a decompiled title relies on them: the signal state lives in the object's
// dispatcher header, the Ke* routines return the previous state, handles start at 0xF8000000 and count by four.
// Objects a title creates through Nt* calls are allocated from the kernel heap the title hands the layer. Waits
// consume a signalled object immediately and otherwise sleep until a signal, a timer, an APC or their time-out,
// looking at their objects now and then for a state written elsewhere; the scheduler proper comes later.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "guest.h"
#include "u32_map.h"
#include "instance.h"

namespace any360::sys {

constexpr uint32_t kHandleBase = 0xF8000000, kInvalidHandle = 0xFFFFFFFF, kCurrentThreadHandle = 0xFFFFFFFE;
constexpr uint32_t kStatusTimeout = 0x102, kStatusObjectNameExists = 0x40000000, kStatusInvalidHandle = 0xC0000008,
                   kStatusInvalidParameter = 0xC000000D, kStatusMutantNotOwned = 0xC0000046,
                   kStatusSemaphoreLimitExceeded = 0xC000012B, kStatusNoMemory = 0xC0000017;

// Dispatcher header types.
enum ObjectType : uint8_t {
  kNotificationEvent = 0, kSynchronizationEvent = 1, kMutant = 2, kSemaphore = 5, kThread = 6,
  kNotificationTimer = 8, kSynchronizationTimer = 9
};

// Field offsets of the guest structures.
constexpr uint32_t kHeaderType = 0, kHeaderSignalState = 4, kHeaderWaitListFlink = 8, kHeaderWaitListBlink = 12;
constexpr uint32_t kEventSize = 16;
constexpr uint32_t kSemaphoreLimit = 16, kSemaphoreSize = 20;
constexpr uint32_t kMutantOwner = 24, kMutantAbandoned = 28, kMutantSize = 32;
constexpr uint32_t kTimerDueTime = 16, kTimerPeriod = 36, kTimerSize = 40;
// The next due time of a periodic timer that was due at `due` and is seen at `now` (no earlier): the first whole number
// of periods after `due` that is later than `now`. All in 100 ns units.
constexpr uint64_t NextTimerDue(uint64_t due, uint64_t period, uint64_t now) {
  return due + ((now - due) / period + 1) * period;
}
constexpr uint32_t kWaitAll = 0, kWaitAny = 1;
constexpr uint32_t kMostWaitObjects = 64;  // the kernel's limit for one wait

// Room for `count` values, in place up to the kernel's limit for one wait.
template <typename T>
class WaitArray {
 public:
  explicit WaitArray(uint32_t count) : more_(count > kMostWaitObjects ? new T[count] : nullptr) {}
  T* data() { return more_ ? more_.get() : fixed_; }
  T& operator[](uint32_t i) { return data()[i]; }

 private:
  T fixed_[kMostWaitObjects];
  std::unique_ptr<T[]> more_;
};

// The guest clock: 100 ns units since 1601-01-01 (FILETIME), from the host clock.
uint64_t SystemTime();

class ObjectManager {
 public:
  // The guest heap the layer allocates kernel objects from (a title gives it a region it will not use).
  void SetKernelHeap(uint32_t begin, uint32_t size);
  void Reset();

  // Dispatcher routines on guest objects (Ke*). They return the previous signal state.
  void InitializeEvent(Guest g, uint32_t event, uint32_t type, uint32_t initial_state);
  // SetEvent and PulseEvent release the waits on the event at that moment, whatever its state becomes before their
  // threads run: every one it satisfies for a notification event, the oldest for a synchronization event, which is then
  // left unsignalled. A wait on all its objects is released only if the others are signalled, and takes them. A pulse
  // leaves the event unsignalled; on one already signalled it is only a reset.
  uint32_t SetEvent(Guest g, uint32_t event);
  uint32_t ResetEvent(Guest g, uint32_t event);
  uint32_t PulseEvent(Guest g, uint32_t event);
  void InitializeSemaphore(Guest g, uint32_t semaphore, uint32_t count, uint32_t limit);
  // The previous count, or kStatusSemaphoreLimitExceeded in `status` when the release would pass the limit.
  uint32_t ReleaseSemaphore(Guest g, uint32_t semaphore, uint32_t adjustment, uint32_t& status);
  // Timers: a due time that is negative is relative (100 ns), positive absolute (system time); `period` in ms re-arms:
  // every period from the first due time, however late each expiry is noticed (one passed whole is skipped); from the call
  // when that due time is already past.
  // SetTimer returns whether the timer was already armed; expiry is noticed when the objects are polled (waits, Poll).
  void InitializeTimer(Guest g, uint32_t timer, uint32_t type, uint32_t process_type);
  uint32_t SetTimer(Guest g, uint32_t timer, int64_t due_time, uint32_t period_ms);
  uint32_t CancelTimer(Guest g, uint32_t timer);
  void Poll(Guest g);
  // `call` made once at `at`, under the dispatcher's lock, by whoever polls the objects then: a wait asleep from now on
  // wakes for it, a wait taken without the lock goes to it once due (as for a timer, by the system time). One at a time:
  // the next CallAt replaces it.
  void CallAt(std::chrono::steady_clock::time_point at, void (*call)());
  // The dispatcher's lock for state kept elsewhere that signals objects (XAM's listeners). Inside it no guest memory is
  // written but through this class, and no object is allocated, opened, closed or referenced.
  class Section {
   public:
    explicit Section(ObjectManager& manager);
    ~Section();
    Section(const Section&) = delete;
    Section& operator=(const Section&) = delete;

   private:
    ObjectManager& manager_;
  };
  void InitializeMutant(Guest g, uint32_t mutant, uint32_t owner_thread);
  uint32_t ReleaseMutant(Guest g, uint32_t mutant, uint32_t current_thread, uint32_t& status);

  // Handles (Nt* / Ob*). `thread` is the current KTHREAD (from the PCR), used for mutants.
  uint32_t CreateEvent(Guest g, uint32_t handle_out, uint32_t attributes, uint32_t type, uint32_t initial_state);
  uint32_t CreateSemaphore(Guest g, uint32_t handle_out, uint32_t attributes, uint32_t count, uint32_t limit);
  uint32_t CreateMutant(Guest g, uint32_t handle_out, uint32_t attributes, uint32_t initial_owner, uint32_t thread);
  uint32_t NtSetEvent(Guest g, uint32_t handle, uint32_t previous_out);
  uint32_t NtPulseEvent(Guest g, uint32_t handle, uint32_t previous_out);
  uint32_t NtClearEvent(Guest g, uint32_t handle);
  uint32_t NtQueryEvent(Guest g, uint32_t handle, uint32_t out);
  uint32_t NtReleaseSemaphore(Guest g, uint32_t handle, uint32_t count, uint32_t previous_out);
  uint32_t NtReleaseMutant(Guest g, uint32_t handle, uint32_t thread);
  uint32_t CreateTimer(Guest g, uint32_t handle_out, uint32_t attributes, uint32_t type);
  // With an APC routine, each expiry queues routine(context, system time low, high) on `thread` (the caller), as the
  // reference.
  uint32_t NtSetTimerEx(Guest g, uint32_t handle, uint32_t due_time_ptr, uint32_t routine, uint32_t context, uint32_t thread,
                        uint32_t period_ms, uint32_t previous_out);
  uint32_t NtCancelTimer(Guest g, uint32_t handle, uint32_t current_state_out);
  uint32_t Close(uint32_t handle);
  uint32_t Duplicate(Guest g, uint32_t handle, uint32_t new_handle_out, uint32_t options);
  // Writes the object's guest address; the current-thread pseudo handle resolves to `thread`.
  uint32_t ReferenceObjectByHandle(Guest g, uint32_t handle, uint32_t thread, uint32_t object_out);
  uint32_t DereferenceObject(Guest g, uint32_t object);
  // Named objects (an open handle created with a name): ObOpenObjectByName opens a new handle on the one the
  // OBJECT_ATTRIBUTES name, ObReferenceObjectByName takes an Ob reference on the one an ANSI_STRING names;
  // STATUS_OBJECT_NAME_NOT_FOUND when no object has that name.
  uint32_t OpenObjectByName(Guest g, uint32_t attributes, uint32_t handle_out);
  uint32_t ReferenceObjectByName(Guest g, uint32_t name, uint32_t object_out);
  // ObOpenObjectByPointer: a new handle on an object the manager knows (one with a handle open, or a dispatcher
  // object of its heap); STATUS_UNSUCCESSFUL otherwise, as the reference.
  uint32_t OpenObjectByPointer(Guest g, uint32_t object, uint32_t handle_out);
  // NtSignalAndWaitForSingleObjectEx: signals one object (sets an event, releases a semaphore once or a mutant),
  // then waits on the other; STATUS_OBJECT_TYPE_MISMATCH for an object that cannot be signalled.
  uint32_t SignalAndWait(Guest g, uint32_t signal, uint32_t wait, uint32_t thread, const int64_t* timeout,
                         bool alertable = false);
  void ReferenceObject(uint32_t object);

  // Waits. A null timeout waits for ever; a relative timeout (negative, 100 ns units) polls that long, an absolute one
  // (a system time) until then; zero, or an absolute time already past, does not wait. Returns STATUS_SUCCESS when the object was (or became) signalled and consumed, STATUS_TIMEOUT otherwise. An
  // alertable wait ends with STATUS_USER_APC once a user APC is queued on the thread (the caller delivers it).
  uint32_t WaitForObject(Guest g, uint32_t object, uint32_t thread, const int64_t* timeout, bool alertable = false);
  // A critical section's waiter: counted in `lock_count` and listed on the section's event `cs` in one step, so a
  // SetEvent made for a counted waiter always finds one to give the section to. Returns with the section: it was free
  // (the count was -1), or a signal gave it. The first waiter looks for that signal for `spin` before it sleeps.
  void WaitForSection(Guest g, uint32_t cs, uint32_t thread, std::atomic<int32_t>& lock_count, std::chrono::nanoseconds spin);
  uint32_t WaitForHandle(Guest g, uint32_t handle, uint32_t thread, const int64_t* timeout, bool alertable = false);
  // Several objects: wait-any returns the index of the object taken, wait-all 0; STATUS_TIMEOUT otherwise.
  uint32_t WaitForObjects(Guest g, uint32_t count, const uint32_t* objects, uint32_t wait_type, uint32_t thread,
                          const int64_t* timeout, bool alertable = false);
  // The handles are read from guest memory; an unknown one is STATUS_INVALID_PARAMETER.
  uint32_t WaitForHandles(Guest g, uint32_t count, uint32_t handles, uint32_t wait_type, uint32_t thread,
                          const int64_t* timeout, bool alertable = false);

  // I/O completion ports: objects of type 4 (the kernel's queue) holding packets of key, APC context, status and count,
  // removed oldest first. Remove waits as the waits do (a null timeout for ever, relative or absolute ones); it holds
  // the port while it waits. A port that is not one is STATUS_OBJECT_TYPE_MISMATCH.
  uint32_t CreateIoCompletion(Guest g, uint32_t handle_out);
  uint32_t QueryIoCompletion(Guest g, uint32_t handle, uint32_t out);
  uint32_t SetIoCompletion(Guest g, uint32_t handle, uint32_t key, uint32_t apc_context, uint32_t status, uint32_t bytes);
  uint32_t RemoveIoCompletion(Guest g, uint32_t handle, uint32_t key_out, uint32_t apc_out, uint32_t io_status, const int64_t* timeout);
  // A packet on a port object (a file associated with it finished a transfer).
  void QueueCompletion(uint32_t port, uint32_t key, uint32_t apc_context, uint32_t status, uint32_t bytes);
  bool IsCompletionPort(Guest g, uint32_t object) const;

  // The object a handle names (0 when none), for tests and binders.
  uint32_t Lookup(uint32_t handle);
  // Where this manager's handles start (kHandleBase by default): another range when it shares a title with another
  // kernel (the reference runtime's handles start at kHandleBase), so a handle names its owner. Before any handle.
  void SetHandleBase(uint32_t base) { handle_base_ = base; }
  uint32_t handle_base() const { return handle_base_; }
  static constexpr uint32_t handle_range() { return kHandleRange; }
  // Whether a handle is in this manager's range (made here, open or not).
  bool OwnsHandle(uint32_t handle) const { return handle >= handle_base_ && handle - handle_base_ < kHandleRange; }
  // The other kernel's handles, for the calls that take an object made there (a file read's event while the files are
  // here and the objects there): whether one names an event, and setting it (an NTSTATUS). Unset, a handle outside this
  // range names nothing here.
  struct ForeignHandles {
    std::function<bool(uint32_t handle)> is_event;
    std::function<uint32_t(uint32_t handle)> set_event;
  };
  void SetForeignHandles(ForeignHandles foreign) { foreign_ = std::move(foreign); }
  // An object's signal state changed outside these routines (a thread ended): its waits look again.
  void SignalChanged(uint32_t object);
  // An APC was queued to a thread: its wait, if it sleeps in one, looks again (an alertable wait ends on it).
  void AlertThread(uint32_t kthread);
  // An alertable delay on the thread's wake event and timer (HiresSleep): kStatusUserApc once a user APC is pending
  // (AlertThread ends the sleep), else kStatusSuccess at `deadline`.
  uint32_t DelayAlertable(Guest g, uint32_t thread, std::chrono::steady_clock::time_point deadline);
  // The longest a sleeping wait goes without looking at its objects again. A wait is woken by what the layer knows
  // of (a signal through these routines, a timer coming due, an APC, its time-out); a signal state written straight
  // into guest memory is only found by looking. A wait first looks after `first`, then twice as long each time
  // nothing woke it, up to `longest`. One millisecond for both is a look every millisecond, as the layer first
  // did: a thousand wake-ups a second for every thread that waits.
  void SetWaitLook(std::chrono::microseconds longest, std::chrono::microseconds first = std::chrono::microseconds(1000));
  // What the waits did since the start: taken at once or after sleeping, and of those that slept how each ended
  // (`by_looking`: the state was found changed with nothing having woken the wait; by dispatcher type in
  // `looked_types`), and how many times sleeping waits woke to look (`looks`).
  struct WaitCounts {
    uint64_t immediate = 0, slept = 0, on_signal = 0, by_looking = 0, timed_out = 0, apcs = 0, looks = 0;
    uint64_t looked_types[16] = {};
  };
  WaitCounts wait_counts();
  // Where the counts are written every ten seconds while waits are made (a line of what happened since the last).
  void SetWaitLog(std::function<void(const std::string&)> log);
  // Whether a handle given as an event names an object here, or (outside this range) an event in the other kernel.
  bool EventHandleValid(uint32_t handle);
  // For the other managers: a guest region from the kernel heap (0 when exhausted), a handle on an existing object,
  // the guest memory the heap lives in. With `freed_on_close` the region goes back to the heap once its last handle is
  // closed and its last Ob reference dropped (after the close hook), as the Nt-created objects do.
  uint32_t AllocateObject(uint32_t size, bool freed_on_close = false);
  // A freed-on-close object whose state only one close hook keeps (`close_hook`, the index AddCloseHook returned), or
  // none (kNoCloseHook): no timer, port, thread or file state. Its last close runs that hook alone and its release
  // skips the timer and port tables and the free hooks. Setting a timer on it clears the hint (back to the full
  // path). With ANY360_VERIFY_OBJECT_HINTS set (the suite sets it), every hook and table still runs, and one that held
  // state for such an object stops the process.
  static constexpr int kNoCloseHook = -1;
  uint32_t AllocatePlainObject(uint32_t size, int close_hook);
  // Drops a plain object's hint: another keeper holds state for it, so its release runs every hook. False when the
  // address is no freed-on-close object here: no release, so no free hook, will ever come for it.
  bool ClearHint(uint32_t object);
  uint32_t OpenHandle(uint32_t object) { return AddHandle(object, {}); }
  Guest guest() const { return guest_; }
  void SetGuest(Guest g) { guest_ = g; }
  // Called with the object when its last handle closes (the file system frees an open file there, XAM its listeners
  // and enumerators); a hook added twice is called once. A hook returns whether it held state for the object. Returns
  // the hook's index (for AllocatePlainObject).
  int AddCloseHook(bool (*hook)(uint32_t object));
  // Called with a freed-on-close object just before its memory returns to the heap (the scheduler frees a thread's
  // other blocks there); returns whether it held state for the object.
  void AddFreeHook(bool (*hook)(uint32_t object));
  // Returns a freed-on-close block no handle or reference keeps to the heap at once.
  void FreeObject(uint32_t object) { Release(object); }

 private:
  // One handle: a slot of the table, free again once closed. Ob* references are counted per object apart from
  // handles; an object created freed-on-close returns to the kernel heap when neither is left.
  struct Entry {
    uint32_t object = 0;  // guest address of the dispatcher structure
    bool open = false;
    std::string name;
  };
  uint32_t Allocate(uint32_t size, bool freed_on_close = false, uint32_t hint = 0);
  // Frees a freed-on-close object no handle or reference keeps (an armed timer is cancelled first).
  void Release(uint32_t object);
  uint32_t AddHandle(uint32_t object, const std::string& name);
  void HandleClosed(uint32_t handle, Entry& e);  // marks a handle's slot closed (under lifetime_mutex_)
  bool HasOpenHandle(uint32_t object) const { return open_handles_.Contains(object); }
  Entry* Find(uint32_t handle);
  Entry* FindByName(const std::string& name);
  std::string NameOf(Guest g, uint32_t attributes) const;
  bool TrySatisfy(Guest g, uint32_t object, uint32_t thread);
  bool IsSatisfiable(Guest g, uint32_t object, uint32_t thread) const;

  std::deque<Entry> entries_;  // a deque: an Entry* stays valid while others are added (under lifetime_mutex_)
  size_t first_free_ = 0;      // no closed slot below this index (AddHandle reuses the lowest)
  // Each handle's object (0 when closed), read by Lookup with no lock and written under lifetime_mutex_. In chunks of
  // kSlotChunk handles made on first use and kept until the manager goes, so a reader never sees one freed.
  static constexpr uint32_t kSlotChunk = 1024;
  std::atomic<std::atomic<uint32_t>*> slot_chunks_[0x100000 / 4 / kSlotChunk] = {};
  std::unique_ptr<std::atomic<uint32_t>[]> slot_storage_[0x100000 / 4 / kSlotChunk];
  void SetSlot(size_t index, uint32_t object);
  const std::atomic<uint32_t>* SlotOf(uint32_t handle) const;  // a handle's slot, null when it never had one
  // The bookkeeping of every object, in flat tables that allocate only when they grow (a title's create / close
  // cycle touches no host heap once they reach their working size; under lifetime_mutex_).
  U32Map open_handles_{256};  // object -> its open handles (Release and Closed look here, not through the table)
  U32Map references_{64};     // object -> Ob references
  std::vector<uint32_t> timers_;  // armed timers (guest addresses)
  // The earliest due time in `timers_` and of CallAt's call (system time; kNoneDue: neither), read without the lock:
  // QuickWait leaves them to the lock when one is due, and Poll takes the lock only when there is one.
  static constexpr uint64_t kNoneDue = ~0ull;
  std::atomic<uint64_t> next_due_{kNoneDue};
  void FindNextDue(Guest g);  // under dispatcher_mutex_, after a change of `timers_` or of a due time
  // CallAt's call and when it is due, by the steady clock and by the system time (kNoneDue: none). Under dispatcher_mutex_.
  std::chrono::steady_clock::time_point call_at_{};
  uint64_t call_due_ = kNoneDue;
  void (*call_)() = nullptr;
  bool CallDue() const;
  bool TimerDue() const;
  struct TimerApc {
    uint32_t thread, routine, context;
  };
  std::unordered_map<uint32_t, TimerApc> timer_apcs_;  // timer -> the APC its expiries queue
  uint32_t heap_begin_ = 0, heap_end_ = 0, heap_next_ = 0;
  static constexpr uint32_t kHandleRange = 0x100000;  // 256K handles
  uint32_t handle_base_ = kHandleBase;
  ForeignHandles foreign_;
  // The heap's freed blocks, (address, size) sorted by address and coalesced, in a vector kept at its capacity.
  std::vector<std::pair<uint32_t, uint32_t>> free_blocks_;
  void FreeBlock(uint32_t at, uint32_t size);
  // Freed blocks a thread in QuickWait still looks at: free once it has gone (under lifetime_mutex_).
  std::vector<std::pair<uint32_t, uint32_t>> held_blocks_;
  bool BeingTaken(uint32_t object) const;
  void FreeHeldBlocks();
  U32Map freeable_{256};  // freed-on-close object -> its size (16-aligned), its low 4 bits the close-path hint
  // The hint: bit 0 a plain object (AllocatePlainObject), bits 1-3 its close hook's index + 1 (0: none).
  static constexpr uint32_t kHintMask = 15, kHintPlain = 1;
  bool verify_hints_ = false;
  [[noreturn]] void HintBroken(uint32_t object, const char* what);
  std::recursive_mutex lifetime_mutex_;              // allocation, references, release, the handle table
  // The dispatcher's lock, as the kernel's: signal states, timers and their APCs change under it, and a wait takes or
  // tests its objects under it, so a release and a wait on two threads never lose a count. A wait sleeps on its
  // thread's condition, listed in `wait_lists_` under each object it waits on: a signal wakes only the waits on that
  // object (waking every wait made the title's threads queue on the lock, a fifth of Crackdown's frame rate), and each
  // looks again now and then for states written elsewhere (the title's inline code, the other kernel): SetWaitLook.
  // One wait on one object, already signalled or with a zero time-out, does without the lock (QuickWait): the states
  // it may take change in one read-modify-write, under the lock or not.
  // Taken after lifetime_mutex_, never before.
  std::recursive_mutex dispatcher_mutex_;
  struct Waiter;
  // A wait's place on the list of one object, kept by the wait itself (WaitRegistration) while it sleeps.
  struct WaitNode {
    uint32_t object;
    Waiter* waiter;
    WaitNode *next, *previous;
  };
  // The waits on the objects that share a list, oldest first; `count` is read without the lock (0: none sleeps on them).
  struct WaitList {
    WaitNode *first = nullptr, *last = nullptr;
    std::atomic<uint32_t> count{0};
  };
  static constexpr uint32_t kWaitLists = 256;
  WaitList wait_lists_[kWaitLists];
  WaitList& ListOf(uint32_t object) { return wait_lists_[(object * 0x9E3779B1u) >> 24]; }
  // The next wait on `object` from `node` on, or null.
  static WaitNode* On(uint32_t object, WaitNode* node) {
    while (node && node->object != object) node = node->next;
    return node;
  }
  struct Waiter {
    std::condition_variable_any ready;
    void* event = nullptr;  // set while it sleeps on its thread's event and timer instead of `ready`
    bool woken = false;  // a signal or an APC came while it slept (under dispatcher_mutex_)
    // The wait its thread sleeps in: an event's signal ends it from the signalling thread.
    bool alertable = false;
    const uint32_t* objects = nullptr;
    uint32_t count = 0, wait_type = 0, thread = 0;
    std::atomic<int32_t> released{-1};  // the index the wait ended with; read without the lock by a waiter that spins
    uint64_t order = 0;     // smaller: waiting for longer
    void Notify();          // under dispatcher_mutex_: ends its sleep
  };
  void Wake(uint32_t object);                           // under dispatcher_mutex_
  // Odd while a wait takes several objects one after the other under the lock: a state read as 0 meanwhile may be one
  // it gives back.
  std::atomic<uint32_t> taking_{0};
  // A wait on one object without the lock: STATUS_SUCCESS with its signal taken, STATUS_TIMEOUT when it has none and
  // the time-out is zero, kNotQuick (objects.cpp) when the wait has to go through the lock. `handle`: the slot the
  // object came from, or null; a handle closed meanwhile goes through the lock.
  uint32_t QuickWait(Guest g, uint32_t object, const std::atomic<uint32_t>* handle, const int64_t* timeout);
  uint32_t WaitWithLock(Guest g, uint32_t object, uint32_t thread, const int64_t* timeout, bool alertable);
  uint64_t next_wait_ = 0;                              // the next wait's order
  // The rest under dispatcher_mutex_ too. Whether the kernel would have this wait on its objects' lists: not released
  // yet, its thread not suspended, no user APC there to end it.
  bool Waiting(Guest g, const Waiter& waiter) const;
  // What the wait would end with were `signalled` signalled besides what the states say (0: the states alone), or -1.
  int32_t Satisfied(Guest g, const Waiter& waiter, uint32_t signalled) const;
  // Takes every object of a wait on all but `signalled`, or none.
  bool TakeAll(Guest g, uint32_t count, const uint32_t* objects, uint32_t thread, uint32_t signalled);
  bool TakeRaced(Guest g, uint32_t count, const uint32_t* objects, uint32_t from, uint32_t signalled);
  // Ends the wait if it is satisfied, taking its objects but `signalled`, whose state its signaller writes. True when
  // `object` is one of those it ended on.
  bool Release(Guest g, Waiter& waiter, uint32_t signalled, uint32_t object);
  // Ends the waits on `object` that the states satisfy already and whose threads have not looked yet. True when one
  // took a signal of `object`.
  bool TakeStates(Guest g, uint32_t object);
  // Ends the waits an event's signal satisfies. True when one took a synchronization event's signal; `taken`: one took
  // the signal the event already had.
  bool SignalEvent(Guest g, uint32_t event, bool& taken);
  class WaitRegistration;
  WaitRegistration* thread_waits_ = nullptr;  // the waits that threads sleep in, newest first
  // One sleep of a wait: until a signal or an APC wakes it, a timer comes due, `deadline` or the next look. Says
  // whether it was woken, and makes the next look later when it was not.
  bool SleepInWait(Guest g, std::unique_lock<std::recursive_mutex>& lock, const WaitRegistration& registration,
                   std::chrono::microseconds& look, const std::chrono::steady_clock::time_point* deadline);
  void CountWait(Guest g, bool woken, uint32_t object);
  void ReportWaits();
  WaitCounts CountedWaits() const;  // wait_counts_ and the waits taken without the lock
  std::chrono::microseconds longest_look_{1000}, first_look_{1000};
  WaitCounts wait_counts_, reported_counts_;
  std::chrono::steady_clock::time_point reported_at_{};
  std::function<void(const std::string&)> wait_log_;
  struct Packet {
    uint32_t key, apc_context, status, bytes;
  };
  std::mutex ports_mutex_;
  std::condition_variable ports_ready_;
  std::unordered_map<uint32_t, std::deque<Packet>> ports_;  // port object -> its packets
  Guest guest_{nullptr};
  std::vector<bool (*)(uint32_t)> close_hooks_, free_hooks_;
};

inline ObjectManager& Objects() { return Instance<ObjectManager>::Get(); }

// Step 12, tenth batch: ObCreateObject (object type, OBJECT_ATTRIBUTES, object size, object out), as Xenia's
// xboxkrnl_ob.cc builds an object of a title's own type: the type's allocate procedure (X_OBJECT_TYPE +0x00, its pool
// tag at +0x18) is called as allocate(size, pool tag, pool) in guest code (`call`), and the allocation starts with an
// OBJECT_HEADER (pointer count 1, handle count 0, the type, the flags) with the object after it. The pool and the
// title-object flag (0x10): from the attributes (0x1000: title pool and flag; 0x2000: system pool), else from the
// calling thread's process type (`process_type`: 1, a title's, gives the title pool and the flag). A named object
// (the attributes' ANSI_STRING) holds an OBJECT_HEADER_NAME_INFO first (no directory, its name pointing at the
// copy of the path's last component after the object, which is 4-byte aligned) and the named flag (1); Xenia stops
// on a name (its name splitting is not written), so the layout is its structures' and the split is NT's: components
// between backslashes, a leading one allowed, an empty one (a doubled or trailing backslash, or no name) is
// STATUS_OBJECT_NAME_INVALID. No object directory is entered. The object (0 on failure) is written;
// STATUS_INSUFFICIENT_RESOURCES when the allocation fails.
using GuestCall3 = uint32_t (*)(uint32_t function, uint32_t a, uint32_t b, uint32_t c, void* user);
uint32_t ObCreateObject(Guest g, uint32_t type, uint32_t attributes, uint32_t size, uint32_t object_out,
                        uint32_t process_type, GuestCall3 call, void* user);

}  // namespace any360::sys
