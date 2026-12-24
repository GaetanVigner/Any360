// XAPI's CreateFiber and ConvertThreadToFiber natives (any360/host/xdk_natives.h) against the titles' own functions,
// end to end through the PowerPC ABI: for each title whose generated code is on this machine (Forza Motorsport 2, Far
// Cry 3), its recompiled CreateFiber and ConvertThreadToFiber (tools/xapi_fiber_models.py: their statements on
// any360/xdk/ppc_model.h's context, the title's own SetLastError and memset taken along) and the natives run on two
// copies of a guest arena from the same registers, with stand-ins for what both call (the allocator and its free,
// which store their frames as the titles' do, so the registers each call receives show in memory;
// MmCreateKernelStack). Compared: every byte of the arena, r3, r12, lr, r1, r13, r27-r31, and every call with its
// arguments and return address. Inputs: stack sizes around every rounding edge and random ones, 0 (the process's
// default, small and large), allocation and kernel stack failures, a thread that already has a fiber. Then the
// handlers: native with any360_xdk_unchecked, the title's own code without, and the verify mode (0 different on the
// title's code, 1 on a wrong one, the second fiber freed with its stack).
// Run: host_xapi_fiber_create_tests [--bench [calls]]: then the time a call of the title's code, the native and the
// bound (the stand-ins' calls alone), best of 5, and the host allocations a call.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "any360/host/xdk_natives.h"
#include "any360/sys/alloc_meter.h"
#include "any360/xdk/ppc_model.h"

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                                  \
  do {                                                                                    \
    ++g_checks;                                                                           \
    if (!(condition)) {                                                                   \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                       \
    }                                                                                     \
  } while (0)

using namespace any360::host::rexglue::xdk;
namespace ax = any360::xdk;
using any360::xdk::ppc_model::Ctx;

constexpr uint32_t kArena = 0x40000000u, kSize = 0x800000u;
constexpr uint32_t kPcr = kArena + 0x100, kThread = kArena + 0x1000, kProcess = kArena + 0x2000;
constexpr uint32_t kStackPointer = kArena + 0x10000, kHeap = kArena + 0x100000, kKernelStacks = kArena + 0x400000;

// One side of a comparison: its arena, what its calls did, and how the stand-ins answer.
struct Side {
  std::vector<uint8_t> arena = std::vector<uint8_t>(kSize);
  ax::Memory memory;
  std::vector<uint32_t> log;
  uint32_t next_fiber = kHeap, next_stack = kKernelStacks;
  bool fail_alloc = false, fail_stack = false, logging = true;
};
Side g_sides[2];
Side* g_side = &g_sides[0];

void Put32(Side& s, uint32_t at, uint32_t v) { ax::detail::StoreBig32(s.memory, at, v); }
uint32_t Get32(Side& s, uint32_t at) { return ax::detail::GuestWord(s.memory, at); }
void Put64(Side& s, uint32_t at, uint64_t v) {
  Put32(s, at, uint32_t(v >> 32));
  Put32(s, at + 4, uint32_t(v));
}

// The allocator: a frame as __savegprlr_27 and stwu leave it (r27-r31, the return address, the back chain), then a
// structure from the heap or 0.
template <typename C>
[[gnu::noinline]] void Alloc(C& ctx) {
  Side& s = *g_side;
  const uint32_t r1 = ctx.r1.u32;
  const uint64_t saved[5] = {ctx.r27.u64, ctx.r28.u64, ctx.r29.u64, ctx.r30.u64, ctx.r31.u64};
  for (int i = 0; i < 5; ++i) Put64(s, r1 - 48 + 8 * i, saved[i]);
  Put32(s, r1 - 8, uint32_t(ctx.lr));
  Put32(s, r1 - 128, r1);
  if (s.logging) s.log.insert(s.log.end(), {1, ctx.r3.u32, ctx.r4.u32, uint32_t(ctx.lr)});
  if (s.fail_alloc) {
    ctx.r3.u64 = 0;
    return;
  }
  ctx.r3.u64 = s.next_fiber;
  s.next_fiber += 0xA60;
}
// The allocator's free: r30, r31 and the return address saved, the back chain.
template <typename C>
[[gnu::noinline]] void Free(C& ctx) {
  Side& s = *g_side;
  const uint32_t r1 = ctx.r1.u32;
  Put32(s, r1 - 8, uint32_t(ctx.lr));
  Put64(s, r1 - 24, ctx.r30.u64);
  Put64(s, r1 - 16, ctx.r31.u64);
  Put32(s, r1 - 112, r1);
  if (s.logging) s.log.insert(s.log.end(), {3, ctx.r3.u32, ctx.r4.u32, uint32_t(ctx.lr)});
}
// MmCreateKernelStack and MmDeleteKernelStack: the host's, no guest frame. The stand-ins are calls of their own on
// both sides (never inlined), as the titles' functions are.
template <typename C>
[[gnu::noinline]] void CreateStack(C& ctx) {
  Side& s = *g_side;
  if (s.logging) s.log.insert(s.log.end(), {2, ctx.r3.u32, ctx.r4.u32, uint32_t(ctx.lr)});
  if (s.fail_stack) {
    ctx.r3.u64 = 0;
    return;
  }
  s.next_stack += ctx.r3.u32;
  ctx.r3.u64 = s.next_stack;
}
template <typename C>
[[gnu::noinline]] void DeleteStack(C& ctx) {
  Side& s = *g_side;
  if (s.logging) s.log.insert(s.log.end(), {5, ctx.r3.u32, ctx.r4.u32});
}

uint32_t g_alloc = 0, g_free = 0;
void External(Ctx& ctx, uint32_t address) {
  if (address == g_alloc) return Alloc(ctx);
  if (address == g_free) return Free(ctx);
  std::abort();
}
void Import(Ctx& ctx, int ordinal) {
  if (ordinal == 187) return CreateStack(ctx);
  if (ordinal == 188) return DeleteStack(ctx);
  std::abort();
}

}  // namespace

#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) External(ctx, address)
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) Import(ctx, ordinal)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xapi_fiber_models.h"

namespace {

const XapiFiberModel* g_model = nullptr;

void AllocNative(PPCContext& ctx, uint8_t*) { Alloc(ctx); }
void FreeNative(PPCContext& ctx, uint8_t*) { Free(ctx); }
void CreateStackNative(PPCContext& ctx, uint8_t*) { CreateStack(ctx); }
void DeleteStackNative(PPCContext& ctx, uint8_t*) { DeleteStack(ctx); }
void SetLastErrorNative(PPCContext& ctx, uint8_t*) { ax::XapiSetLastError(g_side->memory, ctx.r13.u32, ctx.r3.u32); }

XapiFiberBuild BuildOf(const XapiFiberModel& m) {
  return {&AllocNative, &FreeNative, &SetLastErrorNative, &CreateStackNative, &DeleteStackNative,
          m.tag, m.start_thunk, m.create_fiber, m.convert_thread};
}

void ToCtx(const PPCContext& p, Ctx& c) {
#define ANY360_COPY(n) c.r##n.u64 = p.r##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_COPY)
#undef ANY360_COPY
  c.lr = p.lr;
}
void FromCtx(const Ctx& c, PPCContext& p) {
#define ANY360_COPY(n) p.r##n.u64 = c.r##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_COPY)
#undef ANY360_COPY
  p.lr = c.lr;
}

// The title's own function through the ABI, on the current side's memory.
bool g_spoil = false;
void CreateOriginal(PPCContext& p, uint8_t*) {
  Ctx c;
  ToCtx(p, c);
  g_model->create(c, g_side->memory);
  FromCtx(c, p);
  if (g_spoil && p.r3.u32) Put32(*g_side, p.r3.u32 + 28, 0);
}
void ConvertOriginal(PPCContext& p, uint8_t*) {
  Ctx c;
  ToCtx(p, c);
  g_model->convert(c, g_side->memory);
  FromCtx(c, p);
}
int g_unused_calls = 0;
void Unused(PPCContext& ctx, uint8_t*) {
  ++g_unused_calls;
  ctx.r3.u64 = 0xD15EA5ED;
}

PPCContext Entry(std::mt19937_64& rng) {
  PPCContext ctx{};
#define ANY360_RANDOM(n) ctx.r##n.u64 = rng();
  ANY360_PPC_MODEL_REGS(ANY360_RANDOM)
#undef ANY360_RANDOM
  ctx.r1.u64 = kStackPointer;
  ctx.r13.u64 = kPcr;
  ctx.lr = 0x82100000u + (rng() & 0xFFFC);
  return ctx;
}

// Both arenas from the same seed: random bytes, the control region, the thread, its process.
void Setup(uint64_t seed, uint32_t default_stack, uint32_t thread_fiber) {
  std::mt19937_64 fill(seed);
  for (Side& s : g_sides) {
    s.memory.base = s.arena.data() - kArena;
    s.log.clear();
    s.next_fiber = kHeap, s.next_stack = kKernelStacks;
  }
  for (uint32_t i = 0; i < 0x20000; i += 8) {
    const uint64_t v = fill();
    std::memcpy(&g_sides[0].arena[i], &v, 8);
  }
  for (uint32_t at : {kHeap, kKernelStacks}) {
    for (uint32_t i = 0; i < 0x40000; i += 8) {
      const uint64_t v = fill();
      std::memcpy(&g_sides[0].arena[at - kArena + i], &v, 8);
    }
  }
  Side& a = g_sides[0];
  Put32(a, kPcr + 256, kThread);
  Put32(a, kPcr + 336, 0);
  Put32(a, kThread + 132, kProcess);
  Put32(a, kThread + 356, thread_fiber);
  Put32(a, kProcess + 28, default_stack);
  std::memcpy(g_sides[1].arena.data(), a.arena.data(), kSize);
}

void CompareRegisters(const PPCContext& native, const PPCContext& own, const PPCContext& entry) {
  CHECK(native.r3.u64 == own.r3.u64);
  CHECK(native.r12.u64 == own.r12.u64 && native.r12.u64 == uint32_t(entry.lr));
  CHECK(native.lr == own.lr);
  CHECK(native.r1.u64 == entry.r1.u64 && own.r1.u64 == entry.r1.u64);
  CHECK(native.r13.u64 == entry.r13.u64);
  CHECK(native.r27.u64 == own.r27.u64 && native.r28.u64 == own.r28.u64 && native.r29.u64 == own.r29.u64);
  CHECK(native.r30.u64 == own.r30.u64 && native.r31.u64 == own.r31.u64 && native.r31.u64 == entry.r31.u64);
}

// One call on both sides: side 0 the native, side 1 the title's own function. Returns the r3 both gave.
uint32_t Both(bool create, PPCContext ctx, const XapiFiberBuild& b) {
  const PPCContext entry = ctx;
  g_side = &g_sides[0];
  g_memory = g_sides[0].memory;
  PPCContext native = entry;
  CHECK(create ? fiber::CreateFiber(native, nullptr, b) : fiber::ConvertThreadToFiber(native, nullptr, b));
  g_side = &g_sides[1];
  Ctx c;
  ToCtx(entry, c);
  (create ? g_model->create : g_model->convert)(c, g_sides[1].memory);
  PPCContext own = entry;
  FromCtx(c, own);
  g_side = &g_sides[0];
  CompareRegisters(native, own, entry);
  CHECK(g_sides[0].log == g_sides[1].log);
  CHECK(g_sides[0].arena == g_sides[1].arena);
  return native.r3.u32;
}

void Compare(const XapiFiberModel& m) {
  g_model = &m;
  g_alloc = m.alloc, g_free = m.free;
  const XapiFiberBuild b = BuildOf(m);
  std::mt19937_64 rng(m.create_fiber);
  const uint32_t edges[] = {0, 1, 4095, 4096, 4097, 12288, 16383, 16384, 16385, 65536, 0x7FFFF, 0xFFFFF000u,
                            0xFFFFF001u, 0xFFFFFFFFu};
  int made = 0, failed = 0, already = 0;
  for (int round = 0; round < 400; ++round) {
    const uint32_t default_stack = round % 3 == 0 ? uint32_t(rng() % 0x8000) : 0x10000;
    const uint32_t thread_fiber = round % 5 == 0 ? kHeap - 0xA60 : 0;
    Setup(rng(), default_stack, thread_fiber);
    for (Side& s : g_sides) s.fail_alloc = round % 7 == 3, s.fail_stack = round % 9 == 4;
    PPCContext ctx = Entry(rng);
    const uint32_t asked = round < int(std::size(edges)) ? edges[round] : (round % 4 == 0 ? 0 : uint32_t(rng() % 0x30000));
    ctx.r3.u64 = (rng() & 0xFFFFFFFF00000000ull) | asked;
    const uint32_t fiber = Both(true, ctx, b);
    if (fiber) {
      ++made;
      CHECK(Get32(g_sides[0], fiber + 28) == m.start_thunk);
    } else {
      ++failed;
    }
    ctx = Entry(rng);
    if (Both(false, ctx, b) == 0) ++already;
  }
  std::printf("  %s: 400 CreateFiber (%d made, %d refused) and 400 ConvertThreadToFiber (%d refused) the same\n",
              m.title, made, failed, already);
}

void Handlers(const XapiFiberModel& m) {
  g_model = &m;
  g_alloc = m.alloc, g_free = m.free;
  const XapiFiberBuild b = BuildOf(m);
  std::mt19937_64 rng(7);
  for (Side& s : g_sides) s.fail_alloc = s.fail_stack = false;
  // Native with any360_xdk_unchecked; the title's own code without.
  for (const bool unchecked : {true, false}) {
    Setup(1, 0x10000, 0);
    g_side = &g_sides[0];
    g_memory = g_sides[0].memory;
    g_mode = Mode::kNative;
    g_unchecked = unchecked;
    g_unused_calls = 0;
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = 0x8000;
    XapiCreateFiber(ctx, nullptr, &Unused, &b);
    PPCContext convert = Entry(rng);
    XapiConvertThreadToFiber(convert, nullptr, &Unused, &b);
    CHECK(g_unused_calls == (unchecked ? 0 : 2));
    if (unchecked) {
      CHECK(ctx.r3.u32 == kHeap && convert.r3.u32 == kHeap + 0xA60);
      CHECK(Get32(g_sides[0], kThread + 356) == kHeap + 0xA60);
    }
  }
  // Verify: the title's own result stands, the native's structure and stack freed; a wrong own result is counted.
  g_mode = Mode::kVerify;
  for (const bool spoil : {false, true}) {
    Setup(2, 0x10000, 0);
    g_side = &g_sides[0];
    g_memory = g_sides[0].memory;
    g_spoil = spoil;
    const Counters before = GetCounters();
    PPCContext ctx = Entry(rng);
    ctx.r3.u64 = 0;
    XapiCreateFiber(ctx, nullptr, &CreateOriginal, &b);
    const Counters after = GetCounters();
    CHECK(after.verified == before.verified + 1 && after.different == before.different + (spoil ? 1 : 0));
    CHECK(ctx.r3.u32 == kHeap);
    const std::vector<uint32_t>& log = g_sides[0].log;
    // own: alloc, stack; native: alloc, stack; released: delete stack, free of the second structure.
    CHECK(log.size() >= 4 * 4 + 3 + 4 && log[log.size() - 4] == 3 && log[log.size() - 3] == kHeap + 0xA60);
    CHECK(log[log.size() - 7] == 5 && log[log.size() - 6] == kKernelStacks + 2 * 0x10000 &&
          log[log.size() - 5] == kKernelStacks + 0x10000);
    g_spoil = false;
    PPCContext convert = Entry(rng);
    const Counters before2 = GetCounters();
    XapiConvertThreadToFiber(convert, nullptr, &ConvertOriginal, &b);
    const Counters after2 = GetCounters();
    CHECK(after2.verified == before2.verified + 1 && after2.different == before2.different);
    CHECK(convert.r3.u32 == kHeap + 2 * 0xA60 && Get32(g_sides[0], kThread + 356) == kHeap + 2 * 0xA60);
    CHECK(log[log.size() - 4] == 3 && log[log.size() - 3] == kHeap + 3 * 0xA60);
    // A thread that has a fiber: both refuse, nothing to free.
    PPCContext again = Entry(rng);
    const Counters before3 = GetCounters();
    XapiConvertThreadToFiber(again, nullptr, &ConvertOriginal, &b);
    CHECK(GetCounters().different == before3.different && again.r3.u64 == 0);
  }
  g_mode = Mode::kNative;
  g_unchecked = true;
}

// The time a call, best of 5 runs of `calls` each, the three alternating run by run: the title's function (its
// recompiled statements, through the ABI), the native, and the bound: what any implementation does, with no check of
// its inputs: the calls the function cannot do without (the allocator and the kernel stack for CreateFiber, the
// allocator for ConvertThreadToFiber, through the same function pointers to the same stand-ins), the loads it needs
// and every guest byte it writes (its frame, the structure, the thread's fiber word). Each call starts from the same state (the heap, the kernel stacks, the
// thread's fiber word reset) and the same inputs (r1, r3-r5, r13 and lr set in a context kept from call to call).
// The native's host allocations are counted over its runs.
template <typename F>
double Time(int calls, F&& f) {
  const auto a = std::chrono::steady_clock::now();
  for (int i = 0; i < calls; ++i) f();
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count() / calls;
}

void Bench(const XapiFiberModel& m, int calls) {
  g_model = &m;
  g_alloc = m.alloc, g_free = m.free;
  const XapiFiberBuild b = BuildOf(m);
  Setup(3, 0x10000, 0);
  Side& s = g_sides[0];
  g_side = &s;
  g_memory = s.memory;
  s.logging = false;
  s.fail_alloc = s.fail_stack = false;
  std::mt19937_64 rng(5);
  const PPCContext entry = [&] {
    PPCContext e = Entry(rng);
    e.r3.u64 = 0x8000;
    return e;
  }();
  Ctx entry_ctx;
  ToCtx(entry, entry_ctx);
  const auto reset = [&] {
    s.next_fiber = kHeap, s.next_stack = kKernelStacks;
    ax::detail::StoreBig32(s.memory, kThread + 356, 0);
  };
  volatile uint32_t sink = 0;
  for (const bool create : {true, false}) {
    Ctx own_ctx = entry_ctx;
    PPCContext native_ctx = entry, bound_ctx = entry;
    const auto inputs = [&](auto& c) {
      c.r1.u64 = entry.r1.u64, c.r3.u64 = entry.r3.u64, c.r4.u64 = entry.r4.u64, c.r5.u64 = entry.r5.u64;
      c.r13.u64 = entry.r13.u64, c.lr = entry.lr;
    };
    const auto own_call = [&] {
      reset();
      Ctx& c = own_ctx;
      inputs(c);
      (create ? m.create : m.convert)(c, s.memory);
      sink = c.r3.u32;
    };
    const auto native_call = [&] {
      reset();
      PPCContext& c = native_ctx;
      inputs(c);
      create ? fiber::CreateFiber(c, nullptr, b) : fiber::ConvertThreadToFiber(c, nullptr, b);
      sink = c.r3.u32;
    };
    const auto bound_call = [&] {
      reset();
      PPCContext& c = bound_ctx;
      inputs(c);
      const uint32_t r1 = c.r1.u32, pcr = c.r13.u32, asked = c.r3.u32, start = c.r4.u32, parameter = c.r5.u32;
      if (create) {
        SaveGprLr(c, 27);
        ax::detail::StoreBig32(g_memory, r1 - fiber::kCreateFrame, r1);
        c.r1.u32 = r1 - fiber::kCreateFrame;
        c.r3.u64 = ax::kXapiFiberSize, c.r4.u64 = m.tag;
        b.alloc(c, nullptr);
        const uint32_t made = c.r3.u32, size = ax::XapiFiberStackSize(g_memory, pcr, asked);
        c.r3.u64 = size, c.r4.u64 = 0;
        b.create_stack(c, nullptr);
        ax::XapiCreateFiberFill(g_memory, made, c.r3.u32, size, parameter, start, b.start_thunk);
        c.r3.u64 = made;
      } else {
        ax::detail::StoreBig32(g_memory, r1 - 8, uint32_t(c.lr));
        ax::detail::Store64(g_memory.Host(r1 - 24), ax::detail::ByteSwap64(c.r30.u64));
        ax::detail::Store64(g_memory.Host(r1 - 16), ax::detail::ByteSwap64(c.r31.u64));
        ax::detail::StoreBig32(g_memory, r1 - fiber::kConvertFrame, r1);
        c.r1.u32 = r1 - fiber::kConvertFrame;
        const uint32_t thread = ax::detail::GuestWord(g_memory, pcr + 256);
        if (!ax::detail::GuestWord(g_memory, thread + ax::kXapiThreadFiber)) {
          c.r3.u64 = ax::kXapiFiberSize, c.r4.u64 = m.tag;
          b.alloc(c, nullptr);
          ax::XapiThreadFiberFill(g_memory, thread, c.r3.u32, asked);
        }
      }
      c.r1.u32 = r1;
      sink = c.r3.u32;
    };
    double own = 1e30, native = 1e30, bound = 1e30;
    any360::sys::AllocCounts spent;
    for (int run = 0; run < 5; ++run) {
      own = std::min(own, Time(calls, own_call));
      const auto before = any360::sys::ThreadAllocations();
      native = std::min(native, Time(calls, native_call));
      const auto used = any360::sys::ThreadAllocations() - before;
      spent.bytes += used.bytes, spent.count += used.count;
      bound = std::min(bound, Time(calls, bound_call));
    }
    const double total = 5.0 * calls;
    const std::string name = std::string(create ? "CreateFiber" : "ConvertThreadToFiber") + " (" + m.title + ")";
    std::printf("  %-34s | %10.2f | %10.2f %9.3f %7.4f | %9.2fx\n", name.c_str(), own, native,
                double(spent.bytes) / total, double(spent.count) / total, own / native);
    std::printf("  %-34s   bound %.2f ns (native at %.2fx the bound)\n", name.c_str(),
                bound, native / bound);
  }
  (void)sink;
  s.logging = true;
}

}  // namespace

int main(int argc, char** argv) {
  const bool bench = argc > 1 && std::string(argv[1]) == "--bench";
  const int calls = argc > 2 ? std::atoi(argv[2]) : 2000000;
  g_mode = Mode::kNative;
  g_unchecked = true;
  int titles = 0;
  if (bench) {
    std::printf("host_xapi_fiber_create_tests --bench: ns a call, best of 5 runs of %d calls; original = the title's "
                "recompiled function through the ABI; speed = original / Any360\n", calls);
    std::printf("  %-34s | %10s | %10s %9s %7s | %10s\n", "call", "original", "Any360", "B/call", "allocs", "speed");
  }
  for (const XapiFiberModel* m = kXapiFiberModels; m->title; ++m, ++titles) {
    if (bench) {
      Bench(*m, calls);
      continue;
    }
    Compare(*m);
    Handlers(*m);
  }
  if (!titles) std::printf("host_xapi_fiber_create_tests: no title's generated code on this machine\n");
  std::printf("host_xapi_fiber_create_tests: %d titles, %ld checks, %d failing\n", titles, g_checks, g_failures);
  return g_failures ? 1 : 0;
}
