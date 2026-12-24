// Guest fibers on host fibers: the host side of XAPI's fibers for a recompiled title. In recompiled code a guest
// function returns to its host caller, so a guest SwitchToFiber cannot jump into another fiber's code by loading its
// registers: each guest fiber runs on a host fiber of its own (Windows fibers, POSIX ucontext) and a switch is a host
// fiber switch.
//
//   - Current(): the calling host thread's running fiber; the first call makes the thread's own execution a host fiber
//     (the thread's fiber, ConvertThreadToFiber's), kept per host thread, labelled with the guest fiber it runs as.
//   - Find(): the host fiber a guest fiber structure left through Switch(), from the token Switch() wrote in its lr
//     slot (an odd value, never code): no lock, no search. A structure whose lr slot holds anything else (a code
//     address: CreateFiber's start, or a fiber that never ran here) has none.
//   - Start(): a new host fiber that runs `entry` (the binding loads the registers CreateFiber left and calls the guest
//     code at the lr slot). Switch(): the host switch; it returns when `from` is switched to again.
//   - An exception that leaves a started fiber's entry (a thread's exit on a fiber stack) ends that fiber: the thread's
//     own fiber resumes, TakePending() hands it the exception, and the ended host fiber is freed there.
//   - Delete(): DeleteFiber of a fiber that is not running frees its host fiber and stack. Detach(): ConvertFiberToThread.
//     A host thread's end frees every host fiber it started and gives its own fiber back.
//
// A guest fiber belongs to the host thread that started it: XAPI's fibers belong to one thread, and a host fiber
// holds that thread's frames. A switch to a fiber of another host thread calls the foreign-resume handler (by
// default: a message and std::terminate).
//
// The guest structure is XAPI's fiber (FiberLayout). Nothing here knows a runtime: the binding keeps the guest
// registers in each fiber's context block (Configure's size) and does the guest side of a switch.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>

#include "guest.h"

namespace any360::sys {

// XAPI's fiber structure (CreateFiber, ConvertThreadToFiber: 2640 bytes) and the KTHREAD field that names the running
// one. vmx_first / vmx_count: the VMX registers the title's own SwitchToFiber saves and loads (v_n at vmx + 16 n).
struct FiberLayout {
  uint32_t kthread_fiber = 356;
  uint32_t param = 0, alloc_base = 4, stack_base = 8, stack_limit = 12;
  uint32_t lr = 28, r1 = 48, gprs = 152, cr = 296, fpscr = 304, fprs = 424, vmx = 592;
  uint32_t vmx_first = 0, vmx_count = 0;
  uint32_t size = 2640;
};
// SwitchToFiber with no VMX save, with v14-v31 (XDK builds of 2007: Forza Motorsport 2) and with v64-v127 (XDK builds
// of 2012: Far Cry 3).
inline constexpr FiberLayout kXapiFiber{};
inline constexpr FiberLayout kXapiFiberVmx14{.vmx_first = 14, .vmx_count = 18};
inline constexpr FiberLayout kXapiFiberVmx64{.vmx_first = 64, .vmx_count = 64};

class GuestFiber {
 public:
  using Entry = void (*)(GuestFiber& self);

  uint32_t guest() const { return guest_.load(std::memory_order_relaxed); }
  // The binding's block of Configure's size: the guest registers of a fiber that left.
  void* context() const { return context_; }
  // What Start() was given, for the entry.
  void* start[3]{};

 private:
  friend struct FiberAccess;
  std::atomic<uint32_t> guest_{0};
  std::atomic<uint32_t> token_{0};
  void* context_ = nullptr;
  void* host_ = nullptr;
  void* stack_ = nullptr;
  size_t stack_size_ = 0;
  const void* owner_ = nullptr;
  GuestFiber* prev_ = nullptr;
  GuestFiber* next_ = nullptr;
  GuestFiber* corpse_ = nullptr;
  Entry entry_ = nullptr;
  std::exception_ptr pending_;
  uint32_t slot_ = 0;
  bool converted_ = false;
  bool adopted_ = false;
};

struct FiberCounters {
  uint64_t switches = 0;       // Switch() calls
  uint64_t started = 0;        // host fibers started (Start)
  uint64_t deleted = 0;        // host fibers freed by Delete
  uint64_t ended = 0;          // started fibers ended by an exception (freed on the thread's fiber)
  uint64_t released = 0;       // host fibers freed when their host thread ended
  uint64_t live = 0;           // host fibers now, the threads' own included
  uint64_t reserved = 0;       // bytes of host stack reserved by the started host fibers now
  uint64_t foreign = 0;        // switches to a fiber of another host thread
};

namespace fibers {

// The size and alignment of each fiber's context block (the binding's registers). Fibers made earlier keep theirs.
void Configure(size_t context_bytes, size_t context_align);
// The stack each started host fiber reserves (committed as used); 16 MB by default.
void SetHostStackSize(uint32_t bytes);

// The calling host thread's running fiber, labelled `guest_fiber`.
GuestFiber& Current(uint32_t guest_fiber);
// The host fiber of `guest_fiber`, from the token in its lr slot; null when it has none.
GuestFiber* Find(Guest g, uint32_t guest_fiber, const FiberLayout& layout);
// A new host fiber for `guest_fiber` on the calling thread; `entry` runs on it at its first switch.
GuestFiber& Start(uint32_t guest_fiber, GuestFiber::Entry entry, void* a, void* b, void* c);
// Writes `from`'s token in its lr slot and runs `to`; returns when `from` runs again.
void Switch(Guest g, GuestFiber& from, GuestFiber& to, const FiberLayout& layout);
// The exception that ended a fiber `fiber` was switched back from, once.
std::exception_ptr TakePending(GuestFiber& fiber);
// DeleteFiber of `guest_fiber`: frees its host fiber unless it is running (then false) or has none.
bool Delete(Guest g, uint32_t guest_fiber, const FiberLayout& layout);
// ConvertFiberToThread: the running fiber stops being a guest fiber (no label, no token).
void Detach();
// Frees the calling thread's host fibers (a host thread's end does it): only from the thread's own fiber.
void ReleaseThread();

FiberCounters Counters();

using ForeignResume = void (*)(uint32_t guest_fiber);
void SetForeignResumeHandler(ForeignResume handler);

}  // namespace fibers
}  // namespace any360::sys
