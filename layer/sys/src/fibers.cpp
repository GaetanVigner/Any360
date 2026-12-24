// Guest fibers on host fibers (fibers.h).
#include "any360/sys/fibers.h"

#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <new>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#if !(defined(__x86_64__) && defined(__ELF__))
#include <ucontext.h>
#endif
#endif

namespace any360::sys {

struct FiberAccess {
  static std::atomic<uint32_t>& guest(GuestFiber& f) { return f.guest_; }
  static std::atomic<uint32_t>& token(GuestFiber& f) { return f.token_; }
  static void*& context(GuestFiber& f) { return f.context_; }
  static void*& host(GuestFiber& f) { return f.host_; }
  static void*& stack(GuestFiber& f) { return f.stack_; }
  static size_t& stack_size(GuestFiber& f) { return f.stack_size_; }
  static const void*& owner(GuestFiber& f) { return f.owner_; }
  static GuestFiber*& prev(GuestFiber& f) { return f.prev_; }
  static GuestFiber*& next(GuestFiber& f) { return f.next_; }
  static GuestFiber*& corpse(GuestFiber& f) { return f.corpse_; }
  static GuestFiber::Entry& entry(GuestFiber& f) { return f.entry_; }
  static std::exception_ptr& pending(GuestFiber& f) { return f.pending_; }
  static uint32_t& slot(GuestFiber& f) { return f.slot_; }
  static bool& converted(GuestFiber& f) { return f.converted_; }
  static bool& adopted(GuestFiber& f) { return f.adopted_; }
};

namespace fibers {
namespace {

using A = FiberAccess;

// Tokens: bit 0 set (never code), bits 1-11 the slot's generation, bits 12-31 the slot.
constexpr uint32_t kChunkBits = 10, kChunkSize = 1u << kChunkBits, kChunks = 1024, kSlots = kChunkSize * kChunks;
constexpr uint32_t kGenerationMask = 0x7FF;
// The host stack a started fiber commits at once; the rest of its reservation is committed as it is used.
constexpr uint32_t kHostStackCommit = 16 * 1024;

struct Chunk {
  std::atomic<GuestFiber*> fibers[kChunkSize]{};
  uint16_t generation[kChunkSize]{};
};

std::atomic<Chunk*> g_chunks[kChunks]{};
std::mutex g_slots_mutex;
std::vector<uint32_t> g_free_slots;
uint32_t g_next_slot = 1;

std::atomic<size_t> g_context_bytes{0}, g_context_align{alignof(std::max_align_t)};
std::atomic<uint32_t> g_host_stack{16u << 20};
std::atomic<uint64_t> g_switches{0}, g_started{0}, g_deleted{0}, g_ended{0}, g_released{0}, g_live{0}, g_reserved{0},
    g_foreign{0};

void DefaultForeign(uint32_t guest_fiber) {
  std::fprintf(stderr, "Any360 fibers: guest fiber %08X switched to from a host thread that does not own it\n",
               guest_fiber);
  std::fflush(stderr);
  std::terminate();
}
std::atomic<ForeignResume> g_foreign_handler{&DefaultForeign};

[[noreturn]] void Fatal(const char* what, uint32_t guest_fiber) {
  std::fprintf(stderr, "Any360 fibers: %s (guest fiber %08X)\n", what, guest_fiber);
  std::fflush(stderr);
  std::terminate();
}

struct ThreadFibers {
  GuestFiber* own = nullptr;
  GuestFiber* current = nullptr;
  GuestFiber* started = nullptr;  // list of the fibers this thread started
  ~ThreadFibers();
};
thread_local ThreadFibers t_fibers;

const void* ThreadId() { return &t_fibers; }

uint32_t TakeSlot(GuestFiber* fiber) {
  std::lock_guard lock(g_slots_mutex);
  uint32_t slot;
  if (!g_free_slots.empty()) {
    slot = g_free_slots.back();
    g_free_slots.pop_back();
  } else {
    if (g_next_slot >= kSlots) Fatal("too many host fibers", A::guest(*fiber).load());
    slot = g_next_slot++;
  }
  Chunk* chunk = g_chunks[slot >> kChunkBits].load(std::memory_order_relaxed);
  if (!chunk) {
    chunk = new Chunk;
    g_chunks[slot >> kChunkBits].store(chunk, std::memory_order_release);
  }
  const uint32_t index = slot & (kChunkSize - 1);
  const uint32_t generation = (chunk->generation[index] + 1u) & kGenerationMask;
  chunk->generation[index] = uint16_t(generation);
  A::token(*fiber).store((slot << 12) | (generation << 1) | 1u, std::memory_order_relaxed);
  chunk->fibers[index].store(fiber, std::memory_order_release);
  return slot;
}

void GiveSlot(uint32_t slot) {
  std::lock_guard lock(g_slots_mutex);
  g_chunks[slot >> kChunkBits].load(std::memory_order_relaxed)->fibers[slot & (kChunkSize - 1)].store(
      nullptr, std::memory_order_release);
  g_free_slots.push_back(slot);
}

GuestFiber* NewFiber(uint32_t guest_fiber) {
  auto* fiber = new GuestFiber;
  A::guest(*fiber).store(guest_fiber, std::memory_order_relaxed);
  const size_t bytes = g_context_bytes.load(), align = g_context_align.load();
  if (bytes) A::context(*fiber) = ::operator new(bytes, std::align_val_t(align));
  A::owner(*fiber) = ThreadId();
  A::slot(*fiber) = TakeSlot(fiber);
  ++g_live;
  return fiber;
}

void FreeRecord(GuestFiber* fiber) {
  GiveSlot(A::slot(*fiber));
  if (A::context(*fiber)) ::operator delete(A::context(*fiber), std::align_val_t(g_context_align.load()));
  delete fiber;
  --g_live;
}

void Trampoline(GuestFiber* self);

#ifdef _WIN32
void WINAPI HostEntry(void* parameter) { Trampoline(static_cast<GuestFiber*>(parameter)); }

bool StartHost(GuestFiber& fiber) {
  const uint32_t reserve = g_host_stack.load();
  A::host(fiber) = CreateFiberEx(kHostStackCommit, reserve, FIBER_FLAG_FLOAT_SWITCH, &HostEntry, &fiber);
  if (!A::host(fiber)) return false;
  A::stack_size(fiber) = reserve;
  return true;
}
bool ConvertHost(GuestFiber& fiber) {
  if (IsThreadAFiber()) {
    A::host(fiber) = GetCurrentFiber();
    A::adopted(fiber) = true;
  } else {
    A::host(fiber) = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
  }
  A::converted(fiber) = true;
  return A::host(fiber) != nullptr;
}
void FreeHost(GuestFiber& fiber) {
  if (A::converted(fiber)) {
    if (!A::adopted(fiber)) ConvertFiberToThread();
  } else if (A::host(fiber)) {
    DeleteFiber(A::host(fiber));
  }
  A::host(fiber) = nullptr;
}
void SwitchHost(GuestFiber&, GuestFiber& to) { SwitchToFiber(A::host(to)); }
#elif defined(__x86_64__) && defined(__ELF__)
}  // namespace
}  // namespace fibers
}  // namespace any360::sys

extern "C" void any360_fiber_swap(void** save, void* load);
extern "C" void any360_fiber_entry();

// any360_fiber_swap: pushes the callee-saved registers, MXCSR and the x87 control word on the current stack, stores
// the stack pointer at *save, loads `load` as the stack pointer and pops the same frame from it.
// any360_fiber_entry: a started fiber's first return address; calls r12 with rbx.
asm(R"(
  .text
  .p2align 4
  .globl any360_fiber_swap
  .hidden any360_fiber_swap
  .type any360_fiber_swap, @function
any360_fiber_swap:
  pushq %rbp
  pushq %rbx
  pushq %r12
  pushq %r13
  pushq %r14
  pushq %r15
  subq $8, %rsp
  stmxcsr (%rsp)
  fnstcw 4(%rsp)
  movq %rsp, (%rdi)
  movq %rsi, %rsp
  ldmxcsr (%rsp)
  fldcw 4(%rsp)
  addq $8, %rsp
  popq %r15
  popq %r14
  popq %r13
  popq %r12
  popq %rbx
  popq %rbp
  ret
  .size any360_fiber_swap, .-any360_fiber_swap

  .p2align 4
  .globl any360_fiber_entry
  .hidden any360_fiber_entry
  .type any360_fiber_entry, @function
any360_fiber_entry:
  movq %rbx, %rdi
  callq *%r12
  ud2
  .size any360_fiber_entry, .-any360_fiber_entry
)");

namespace any360::sys {
namespace fibers {
namespace {

void HostEntry(GuestFiber* self) { Trampoline(self); }

// A started fiber's first frame, as any360_fiber_swap pops it: MXCSR and the x87 control word, r15-r12, rbx, rbp,
// then the return address; any360_fiber_entry starts with the stack 16-byte aligned.
bool StartHost(GuestFiber& fiber) {
  const size_t size = g_host_stack.load();
  void* stack = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (stack == MAP_FAILED) return false;
  auto* frame = reinterpret_cast<uint64_t*>(static_cast<uint8_t*>(stack) + size - 80);
  uint32_t mxcsr;
  uint16_t control;
  __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
  __asm__ volatile("fnstcw %0" : "=m"(control));
  frame[0] = uint64_t(mxcsr) | (uint64_t(control) << 32);
  frame[1] = frame[2] = frame[3] = 0;
  frame[4] = reinterpret_cast<uint64_t>(&HostEntry);
  frame[5] = reinterpret_cast<uint64_t>(&fiber);
  frame[6] = 0;
  frame[7] = reinterpret_cast<uint64_t>(&any360_fiber_entry);
  frame[8] = frame[9] = 0;
  A::host(fiber) = frame;
  A::stack(fiber) = stack;
  A::stack_size(fiber) = size;
  return true;
}
bool ConvertHost(GuestFiber& fiber) {
  A::host(fiber) = nullptr;
  A::converted(fiber) = true;
  return true;
}
void FreeHost(GuestFiber& fiber) {
  A::host(fiber) = nullptr;
  if (A::stack(fiber)) munmap(A::stack(fiber), A::stack_size(fiber));
  A::stack(fiber) = nullptr;
}
void SwitchHost(GuestFiber& from, GuestFiber& to) {
  if (&from == &to) return;
  any360_fiber_swap(&A::host(from), A::host(to));
}
#else
void HostEntry(unsigned int high, unsigned int low) {
  Trampoline(reinterpret_cast<GuestFiber*>((uintptr_t(high) << 32) | uintptr_t(low)));
}

bool StartHost(GuestFiber& fiber) {
  const size_t size = g_host_stack.load();
  void* stack = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (stack == MAP_FAILED) return false;
  auto* context = new ucontext_t{};
  getcontext(context);
  context->uc_stack.ss_sp = stack;
  context->uc_stack.ss_size = size;
  context->uc_link = nullptr;
  const uintptr_t p = reinterpret_cast<uintptr_t>(&fiber);
  makecontext(context, reinterpret_cast<void (*)()>(&HostEntry), 2, unsigned(p >> 32), unsigned(p & 0xFFFFFFFFu));
  A::host(fiber) = context;
  A::stack(fiber) = stack;
  A::stack_size(fiber) = size;
  return true;
}
bool ConvertHost(GuestFiber& fiber) {
  A::host(fiber) = new ucontext_t{};
  A::converted(fiber) = true;
  return true;
}
void FreeHost(GuestFiber& fiber) {
  delete static_cast<ucontext_t*>(A::host(fiber));
  A::host(fiber) = nullptr;
  if (A::stack(fiber)) munmap(A::stack(fiber), A::stack_size(fiber));
  A::stack(fiber) = nullptr;
}
void SwitchHost(GuestFiber& from, GuestFiber& to) {
  swapcontext(static_cast<ucontext_t*>(A::host(from)), static_cast<ucontext_t*>(A::host(to)));
}
#endif

void Unlink(ThreadFibers& t, GuestFiber& fiber) {
  if (A::prev(fiber)) A::next(*A::prev(fiber)) = A::next(fiber);
  else t.started = A::next(fiber);
  if (A::next(fiber)) A::prev(*A::next(fiber)) = A::prev(fiber);
  A::prev(fiber) = A::next(fiber) = nullptr;
}

void FreeStarted(ThreadFibers& t, GuestFiber* fiber) {
  Unlink(t, *fiber);
  g_reserved -= A::stack_size(*fiber);
  FreeHost(*fiber);
  FreeRecord(fiber);
}

void FreeCorpse(ThreadFibers& t, GuestFiber& resumed) {
  if (GuestFiber* corpse = A::corpse(resumed)) {
    A::corpse(resumed) = nullptr;
    FreeStarted(t, corpse);
  }
}

void Trampoline(GuestFiber* self) {
  std::exception_ptr error;
  try {
    A::entry(*self)(*self);
    throw std::runtime_error("guest fiber returned from its start");
  } catch (...) {
    error = std::current_exception();
  }
  ThreadFibers& t = t_fibers;
  GuestFiber* home = t.own;
  A::pending(*home) = std::move(error);
  A::corpse(*home) = self;
  A::guest(*self).store(0, std::memory_order_relaxed);
  A::token(*self).store(0, std::memory_order_relaxed);
  ++g_ended;
  t.current = home;
  SwitchHost(*self, *home);
  std::terminate();
}

ThreadFibers::~ThreadFibers() {
  while (started) {
    ++g_released;
    FreeStarted(*this, started);
  }
  if (own) {
    FreeHost(*own);
    FreeRecord(own);
    own = nullptr;
  }
  current = nullptr;
}

}  // namespace

void Configure(size_t context_bytes, size_t context_align) {
  g_context_align.store(context_align < alignof(std::max_align_t) ? alignof(std::max_align_t) : context_align);
  g_context_bytes.store(context_bytes);
}

void SetHostStackSize(uint32_t bytes) { g_host_stack.store(bytes ? bytes : (16u << 20)); }

GuestFiber& Current(uint32_t guest_fiber) {
  ThreadFibers& t = t_fibers;
  GuestFiber* fiber = t.current;
  if (!fiber) {
    if (!t.own) {
      t.own = NewFiber(guest_fiber);
      if (!ConvertHost(*t.own)) Fatal("the host thread could not become a fiber", guest_fiber);
    }
    fiber = t.current = t.own;
  }
  if (A::guest(*fiber).load(std::memory_order_relaxed) != guest_fiber)
    A::guest(*fiber).store(guest_fiber, std::memory_order_relaxed);
  return *fiber;
}

GuestFiber* Find(Guest g, uint32_t guest_fiber, const FiberLayout& layout) {
  const uint32_t token = g.Load32(guest_fiber + layout.lr);
  if (!(token & 1u)) return nullptr;
  const uint32_t slot = token >> 12;
  const Chunk* chunk = g_chunks[slot >> kChunkBits].load(std::memory_order_acquire);
  if (!chunk) return nullptr;
  GuestFiber* fiber = chunk->fibers[slot & (kChunkSize - 1)].load(std::memory_order_acquire);
  if (!fiber || A::token(*fiber).load(std::memory_order_relaxed) != token ||
      A::guest(*fiber).load(std::memory_order_relaxed) != guest_fiber)
    return nullptr;
  if (A::owner(*fiber) != ThreadId()) {
    ++g_foreign;
    g_foreign_handler.load()(guest_fiber);
    return nullptr;
  }
  return fiber;
}

GuestFiber& Start(uint32_t guest_fiber, GuestFiber::Entry entry, void* a, void* b, void* c) {
  ThreadFibers& t = t_fibers;
  GuestFiber* fiber = NewFiber(guest_fiber);
  A::entry(*fiber) = entry;
  fiber->start[0] = a;
  fiber->start[1] = b;
  fiber->start[2] = c;
  if (!StartHost(*fiber)) {
    FreeRecord(fiber);
    Fatal("no host fiber could be made", guest_fiber);
  }
  A::next(*fiber) = t.started;
  if (t.started) A::prev(*t.started) = fiber;
  t.started = fiber;
  g_reserved += A::stack_size(*fiber);
  ++g_started;
  return *fiber;
}

void Switch(Guest g, GuestFiber& from, GuestFiber& to, const FiberLayout& layout) {
  g.Store32(A::guest(from).load(std::memory_order_relaxed) + layout.lr, A::token(from).load(std::memory_order_relaxed));
  g_switches.fetch_add(1, std::memory_order_relaxed);
  ThreadFibers& t = t_fibers;
  t.current = &to;
  SwitchHost(from, to);
  ThreadFibers& back = t_fibers;
  back.current = &from;
  if (A::corpse(from)) FreeCorpse(back, from);
}

std::exception_ptr TakePending(GuestFiber& fiber) {
  if (!A::pending(fiber)) return nullptr;
  std::exception_ptr error = std::move(A::pending(fiber));
  A::pending(fiber) = nullptr;
  return error;
}

bool Delete(Guest g, uint32_t guest_fiber, const FiberLayout& layout) {
  ThreadFibers& t = t_fibers;
  GuestFiber* fiber = Find(g, guest_fiber, layout);
  if (!fiber || fiber == t.current) return false;
  if (fiber == t.own) {
    A::guest(*fiber).store(0, std::memory_order_relaxed);
    return false;
  }
  ++g_deleted;
  FreeStarted(t, fiber);
  return true;
}

void Detach() {
  ThreadFibers& t = t_fibers;
  if (t.current) A::guest(*t.current).store(0, std::memory_order_relaxed);
}

void ReleaseThread() {
  ThreadFibers& t = t_fibers;
  if (t.current && t.current != t.own) Fatal("ReleaseThread off the thread's own fiber", t.current->guest());
  while (t.started) {
    ++g_released;
    FreeStarted(t, t.started);
  }
  if (t.own) {
    FreeHost(*t.own);
    FreeRecord(t.own);
    t.own = nullptr;
  }
  t.current = nullptr;
}

FiberCounters Counters() {
  FiberCounters c;
  c.switches = g_switches.load();
  c.started = g_started.load();
  c.deleted = g_deleted.load();
  c.ended = g_ended.load();
  c.released = g_released.load();
  c.live = g_live.load();
  c.reserved = g_reserved.load();
  c.foreign = g_foreign.load();
  return c;
}

void SetForeignResumeHandler(ForeignResume handler) { g_foreign_handler.store(handler ? handler : &DefaultForeign); }

}  // namespace fibers
}  // namespace any360::sys
