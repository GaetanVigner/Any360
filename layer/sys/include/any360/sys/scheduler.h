// The scheduler: the layer's guest threads. Each is a host thread with its own KTHREAD, PCR, TLS block and stack in
// guest memory (the structures the rest of the layer reads through r13), run through the dispatcher the title
// provides: the layer never executes guest code itself, it hands the start address and the thread's registers to the
// recompiled or decompiled code. A thread is a dispatcher object (type 6) signalled when it ends, so handles to it
// can be waited on. Suspension is cooperative: a thread created suspended waits before its first instruction, a
// running one pauses at its next delay, yield or wait.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "guest.h"
#include "instance.h"
#include "threading.h"
#include "threading_inline.h"

namespace any360::sys {

constexpr uint32_t kStatusThreadIsTerminating = 0xC000004B, kStatusObjectTypeMismatch = 0xC0000024, kStatusUserApc = 0xC0;
constexpr uint32_t kCreateSuspended = 0x1, kCreateHandleIsObject = 0x80;

// Runs guest code at `address` with r1 = `stack_top`, r13 = `pcr`, r3 onwards = the `count` arguments (at most 8, up
// to r10); returns r3.
constexpr uint32_t kMaxDispatchArguments = 8;
using Dispatcher = uint64_t (*)(uint32_t address, uint32_t stack_top, uint32_t pcr, const uint64_t* args, uint32_t count,
                                void* user);

// A guest execution context: a KTHREAD, its PCR, TLS block and stack. Threads run on one each; host-driven callbacks
// (graphics interrupts, the audio clock) run guest code on one through Dispatch.
struct GuestContext {
  uint32_t kthread = 0, pcr = 0, stack_top = 0;
};

// Runs body(arg) as a guest thread of the title's host must be, returning when it does: a binder whose other kernel
// answers calls only on its own threads runs it inside one of those. Unset, body runs on the calling host thread.
using ThreadRunner = void (*)(void (*body)(void*), void* arg, void* user);

// The title is ending (its host shuts the guest memory down): from then on a guest thread entering a system call or
// waking in a wait parks for good instead of touching guest memory again, as the console stops a title's threads.
void BeginShutdown();
// Called by BeginShutdown once the shutdown is set (the host's routing of calls); none by default.
void SetShutdownHook(void (*hook)());
bool ShuttingDown();
// Parks the calling thread for good when the title is ending; returns at once otherwise.
void ParkIfShuttingDown();

class Scheduler {
 public:
  // Publishes the default TLS layout's bound (published_tls_bytes).
  Scheduler();
  void SetDispatcher(Dispatcher dispatcher, void* user);
  // How the host threads that run guest code (the threads, the DPC worker) run it.
  void SetThreadRunner(ThreadRunner runner, void* user);
  void RunAsGuestThread(void (*body)(void*), void* arg) const;
  // The KPROCESS new threads belong to (its type and TLS bitmap); allocated in the kernel heap when none is set.
  void SetProcess(uint32_t kprocess);
  uint32_t process() const { return process_; }
  // Default stack size of a thread created with none: the host sets the title's (its XEX header's default stack
  // size, as the console's kernel takes); 64 KB otherwise. 0 keeps the current one.
  void SetDefaultStackSize(uint32_t size) {
    if (size) default_stack_size_ = size;
  }
  uint32_t default_stack_size() const { return default_stack_size_; }
  // The thread-local storage of threads created from now on, from the title's XEX TLS header: `slots` dynamic slots
  // (KeTlsAlloc's) after `data_size` bytes of static data (the title's thread variables, PCR+0), the first
  // `image_size` of them copied from the guest's `image` and the rest zero. 0 slots: kTlsSlots slots and no static
  // data, as for a XEX with no TLS header.
  void SetTls(uint32_t slots, uint32_t image, uint32_t image_size, uint32_t data_size) {
    tls_slots_ = slots ? slots : kTlsSlots;
    tls_data_size_ = slots ? (data_size + 3) & ~3u : 0;
    tls_image_ = slots ? image : 0;
    tls_image_size_ = slots ? std::min(image_size, tls_data_size_) : 0;
    published_tls_bytes.store(tls_bytes(), std::memory_order_relaxed);
  }
  uint32_t tls_slots() const { return tls_slots_; }
  // The bytes a thread's KeTlsGetValue and KeTlsSetValue may reach from its slots: the whole block, as the console's
  // kernel bounds them.
  uint32_t tls_bytes() const { return tls_data_size_ + tls_slots_ * 4; }
  // The id of the next thread created here (KTHREAD thread id, ExCreateThread's thread id), then counting up; 1 by
  // default and after Reset. A host whose runtime makes threads of its own numbers them apart: titles tell their
  // threads apart by these ids, and two threads with one id each took the other for itself (Mirror's Edge's render
  // thread, id 8 as its main thread, used the D3D device as the main thread did, at once).
  void SetFirstThreadId(uint32_t id) {
    first_thread_id_ = id;
    next_thread_id_ = id;
  }

  // Stack watch. Stacks live in the kernel heap next to other threads' blocks with no guard page, so a thread that
  // runs past the end of its stack silently writes over whatever lies below. Each stack and a red zone of
  // kStackRedZone bytes below it are filled with kStackFill when made; ReportStacks scans the live threads' stacks (at
  // most once per `interval`) and logs, once per thread, the first time one used more than 3/4 of its stack and the
  // first time one wrote into its red zone (it ran past its end). With `log_creation` (verbose) each thread's creation
  // is logged too (its start address and stack), and each new deepest use past half its stack in 4 KB steps. Without
  // a log nothing is scanned.
  static constexpr uint32_t kStackRedZone = 0x1000;
  static constexpr uint8_t kStackFill = 0xBE;
  void SetStackLog(std::function<void(const std::string&)> log, std::chrono::milliseconds interval, bool log_creation);
  void ReportStacks(Guest g);
  // The deepest a live thread's stack has gone so far (bytes from its base to the lowest byte written), 0 when the
  // scheduler does not run that thread; more than the stack's size when it ran into its red zone.
  uint32_t StackDepth(Guest g, uint32_t kthread) const;
  // Joins every thread; call before the guest memory goes away.
  void Shutdown();

  // ExCreateThread: handle (or the KTHREAD itself with kCreateHandleIsObject) and thread id written when asked.
  uint32_t CreateThread(Guest g, uint32_t handle_out, uint32_t stack_size, uint32_t thread_id_out, uint32_t xapi_startup,
                        uint32_t start_address, uint32_t start_context, uint32_t creation_flags);
  // The same, the handle given to the host (always opened, or the KTHREAD with kCreateHandleIsObject).
  uint32_t CreateThreadHandle(Guest g, uint32_t* handle, uint32_t stack_size, uint32_t thread_id_out, uint32_t xapi_startup,
                        uint32_t start_address, uint32_t start_context, uint32_t creation_flags);
  // The calling thread (its PCR) ends with `exit_code`; does not return for a thread the scheduler runs.
  uint32_t TerminateThread(Guest g, uint32_t pcr, uint32_t exit_code);
  // A relative interval (negative, 100 ns) sleeps, zero yields, an absolute one waits until that system time. An
  // alertable delay ends early with STATUS_USER_APC once a user APC is queued on the thread (not delivered here).
  // `place`: where in the title the thread waits (WaitingPlace), for a zero delay's pacing.
  uint32_t Delay(Guest g, uint32_t pcr, int64_t interval, bool alertable = false, uint32_t place = 0);
  // NtYieldExecution: STATUS_SUCCESS when another thread ran, STATUS_NO_YIELD_PERFORMED (0x40000024) when none was
  // ready on this processor (Windows; elsewhere the host does not say, and the answer is STATUS_SUCCESS).
  uint32_t Yield(Guest g, uint32_t pcr, uint32_t place = 0);
  // The place of the title a system call comes from: its return address `lr` and the two saved above it, from the back
  // chain of the frame at `sp` (each function saves its return address 8 bytes under its caller's frame). A chain that
  // leaves the thread's stack stops there.
  static uint32_t WaitingPlace(Guest g, uint32_t pcr, uint32_t sp, uint32_t lr);
  // Spin pacing (spin_pacer.h): a thread's non-alertable zero delays that wait at a steady cadence (a frame limiter's
  // Sleep(0) loop) sleep until shortly before the predicted end of the wait instead of yielding all through it. Off:
  // every zero delay yields. The log gets, every 10 s while any thread paces, the zero delays, sleeps, time slept and
  // waits that ended at a sleep's return (when the margin grew).
  void SetSpinPacing(bool on, std::function<void(const std::string&)> log = nullptr);
  bool spin_pacing() const { return spin_pacing_.load(std::memory_order_relaxed); }
  // With spin pacing on: a thread whose zero delays have no cadence (a thread polling memory for work, such as a
  // render thread waiting for its commands) sleeps in short slices once a wait has gone on for SpinPacer::kIdleAfter
  // (spin_pacer.h); off: it yields.
  void SetIdleBackoff(bool on) { idle_backoff_.store(on, std::memory_order_relaxed); }
  // NtYieldExecution through the same pacer as a zero delay (with spin pacing on): a thread that yields in a loop
  // with no other thread ready sleeps in slices once its wait has gone on (the idle back-off), as Sleep(0) does.
  void SetYieldPacing(bool on) { yield_pacing_.store(on, std::memory_order_relaxed); }

  // KeSetCurrentStackPointers: the thread's stack allocation base, base and limit, and the PCR's stack base and end,
  // replaced (a title switching stacks); the caller sets r1.
  void SetCurrentStackPointers(Guest g, uint32_t pcr, uint32_t kthread, uint32_t alloc_base, uint32_t base, uint32_t limit);

  // On a KTHREAD. Resume and Suspend return STATUS_SUCCESS and the previous suspend count.
  uint32_t Resume(Guest g, uint32_t kthread, uint32_t* previous_count);
  uint32_t Suspend(Guest g, uint32_t kthread, uint32_t* previous_count);
  uint32_t SetAffinity(Guest g, uint32_t kthread, uint32_t affinity, uint32_t previous_out);
  // The base priority as a signed increment over the process's (8): 0 for a new thread. A set returns the previous one,
  // keeps 16 and over or -16 and under as 16 and -16, and puts the sum, in 1 to 15, in the KTHREAD's priority byte.
  uint32_t QueryBasePriority(uint32_t kthread);
  uint32_t SetBasePriority(Guest g, uint32_t kthread, uint32_t increment);
  // KeSetPriorityThread: the KTHREAD's priority byte set (a negative value as 0), the previous one returned; 0 for no
  // thread, and a KTHREAD the scheduler does not run is read but left as it is (as Xenia).
  uint32_t SetPriority(Guest g, uint32_t kthread, uint32_t priority);
  uint32_t SetDisableBoost(Guest g, uint32_t kthread, uint32_t disabled);

  // Handle-based forms.
  uint32_t NtResumeThread(Guest g, uint32_t handle, uint32_t count_out);
  uint32_t NtSuspendThread(Guest g, uint32_t handle, uint32_t count_out);

  // A context of its own for host-driven guest callbacks; not a scheduler thread (its handle is never opened). A
  // reclaimable one (a thread's) has its blocks freed with its KTHREAD.
  uint32_t CreateContext(Guest g, uint32_t stack_size, GuestContext& context, uint32_t creation_flags = 0,
                         bool reclaimable = false);
  // Runs guest code at `address` on `context` through the dispatcher; returns r3 (0 without a dispatcher).
  uint64_t Dispatch(uint32_t address, const GuestContext& context, std::initializer_list<uint64_t> args);

  // NtQueueApcThread: a user APC (routine, context, two arguments) queued on a thread by handle (the current-thread
  // pseudo handle is `current`). The thread runs it at its next alertable wait or delay.
  uint32_t QueueApc(Guest g, uint32_t handle, uint32_t current, uint32_t routine, uint32_t context, uint32_t arg1, uint32_t arg2);
  // The same on a KTHREAD, from the kernel itself (timer expiry, I/O completion).
  void QueueApcTo(uint32_t kthread, uint32_t routine, uint32_t context, uint32_t arg1, uint32_t arg2);
  // An I/O call's completion APC: routine(context, I/O status block, 0) queued on the caller when a routine is given
  // and the call returned STATUS_PENDING (whatever the transfer's final status) or a status that is not an error, as
  // NT's I/O completion does; the context may be 0. The routine's low bit (no completion port) is dropped.
  void QueueIoApc(uint32_t kthread, uint32_t routine, uint32_t context, uint32_t io_status, uint32_t returned);
  // User-mode APCs queued on a thread (the ones an alertable wait runs).
  size_t PendingApcs(uint32_t kthread) const;
  // Whether a KTHREAD's suspend count is not 0. Takes no lock.
  static bool Suspended(Guest g, uint32_t kthread);

  // KAPC (40 bytes): type 18, mode (0 kernel, 1 user), enqueued flag, thread, list entry, kernel, rundown and normal
  // routines, normal context, two arguments. Initialize lays it out as the reference (no normal routine: kernel mode,
  // no context). Insert records the arguments and queues it on its thread (0 with no thread, a thread that may not
  // queue APCs, or one already queued); Remove takes a queued one back (1) or answers 0.
  void KeInitializeApc(Guest g, uint32_t apc, uint32_t kthread, uint32_t kernel_routine, uint32_t rundown_routine,
                       uint32_t normal_routine, uint32_t mode, uint32_t normal_context);
  uint32_t KeInsertQueueApc(Guest g, uint32_t apc, uint32_t arg1, uint32_t arg2);
  uint32_t KeRemoveQueueApc(Guest g, uint32_t apc);

  // Runs the APCs queued on the thread of `pcr` on that thread, its stack continuing below `stack_pointer` (the
  // caller's r1): kernel-mode ones always (those without a normal routine first), user-mode ones when `user_mode`,
  // oldest first. A KAPC's kernel routine runs first as kernel(apc, &normal, &context, &arg1, &arg2) and may change
  // or clear what follows; the normal routine then runs as normal(context, arg1, arg2). Returns how many user-mode
  // APCs ran.
  size_t DeliverApcs(Guest g, uint32_t pcr, uint32_t stack_pointer, bool user_mode = true);
  // ObLookupThreadByThreadId: the KTHREAD of a thread id, referenced; STATUS_NOT_FOUND when no thread has it.
  uint32_t LookupThreadById(Guest g, uint32_t thread_id, uint32_t object_out) const;

  // The current KTHREAD of a PCR, 0 when the scheduler does not run that thread.
  uint32_t ThreadOf(Guest g, uint32_t pcr) const;

  // The scheduler thread running on the calling host thread (a fault report's subject): its id, start routine,
  // context, XAPI startup, stack and who created it (creator id 0: a thread of the host runtime). Reads no lock, so
  // a fault handler may call it. False on a host thread the scheduler does not run.
  struct ThreadInfo {
    uint32_t id = 0, kthread = 0, start = 0, context = 0, xapi = 0, stack_limit = 0, stack_base = 0;
    uint32_t creator_id = 0, creator_start = 0;
  };
  bool CurrentThreadInfo(Guest g, ThreadInfo& info) const;
  // CurrentThreadInfo as one line of text, or "not an any360::sys thread".
  std::string DescribeCurrentThread(Guest g) const;

 private:
  struct Thread;
  static thread_local const Thread* current_;  // the scheduler thread this host thread runs, if any
  Thread* Find(uint32_t kthread) const;
  uint32_t EnsureProcess(Guest g);
  void Run(Thread* thread);
  // The free hook: a KTHREAD going back to the heap takes its PCR, TLS block, stack and host thread with it.
  bool OnFree(uint32_t kthread);  // whether the block was a thread's
  void PauseWhileSuspended(Guest g, Thread* thread);

  Dispatcher dispatcher_ = nullptr;
  ThreadRunner runner_ = nullptr;
  void* runner_user_ = nullptr;
  void* dispatcher_user_ = nullptr;
  uint32_t process_ = 0;
  uint32_t default_stack_size_ = 0x10000;
  uint32_t tls_slots_ = kTlsSlots, tls_data_size_ = 0, tls_image_ = 0, tls_image_size_ = 0;
  std::function<void(const std::string&)> stack_log_;
  std::chrono::milliseconds stack_interval_{0};
  bool log_creation_ = false;
  std::atomic<int64_t> next_stack_report_{0};  // steady-clock milliseconds
  std::atomic<bool> spin_pacing_{false}, idle_backoff_{false}, yield_pacing_{false};
  std::atomic<uint64_t> spin_idle_sleeps_{0}, spin_idle_ns_{0};
  std::function<void(const std::string&)> spin_log_;
  // Totals over every thread since the last report (each thread adds its own once a second).
  std::atomic<uint64_t> spin_calls_{0}, spin_sleeps_{0}, spin_slept_ns_{0}, spin_unsafe_{0};
  std::atomic<int64_t> next_spin_report_{0};  // steady-clock milliseconds
  // True when another thread ran meanwhile (a sleep, or a yield the host says gave the processor away).
  bool ZeroDelay(Guest g, uint32_t kthread, uint32_t place);
  uint32_t first_thread_id_ = 1, next_thread_id_ = 1;
  uint8_t next_cpu_ = 0;  // the hardware thread a new thread without a processor mask gets (round-robin)
  struct Apc {
    uint32_t kthread, routine, context, arg1, arg2;
    uint32_t kapc = 0;  // the guest KAPC, 0 for NtQueueApcThread and the kernel's own APCs
    bool user = true;
  };
  mutable std::mutex apc_mutex_;
  std::vector<Apc> apcs_;
  std::atomic<size_t> apc_count_{0};  // apcs_.size(), set under apc_mutex_: a wait with none queued takes no lock
  struct Blocks {
    uint32_t pcr, tls, stack;
  };
  mutable std::mutex threads_mutex_;  // threads_, by_kthread_ and blocks_
  std::vector<Thread*> threads_;
  struct KthreadHash {  // KTHREADs are aligned heap addresses: the product's high bits spread them
    size_t operator()(uint32_t kthread) const { return (kthread * 0x9E3779B1u) >> 16; }
  };
  std::unordered_map<uint32_t, Thread*, KthreadHash> by_kthread_;  // the same threads, for Find
  std::unordered_map<uint32_t, Blocks> blocks_;  // reclaimable KTHREAD -> its other blocks
};

inline Scheduler& Threads() { return Instance<Scheduler>::Get(); }

}  // namespace any360::sys
