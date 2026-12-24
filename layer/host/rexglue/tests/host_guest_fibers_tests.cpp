// XAPI's fibers bound on any360::sys's guest fibers (any360/host/guest_fibers.h), on a guest memory of the test's own:
//
//   - Forza Motorsport 2's shape: a coroutine fiber whose CreateFiber left its start address in the lr slot and
//     registers in the save area; resumed and yielding, each side back with its registers and stack pointer, the
//     KTHREAD's current fiber and the thread's stack pointers following the switches;
//   - Far Cry 3's shape: CreateFiber leaves only r1, r31 (the start routine), +0 (the parameter) and the start thunk
//     in the lr slot; the first switch enters the thunk with r31 loaded, its `mr r3,r31` and the dispatcher pass the
//     parameter to the start routine, v64-v127 come from the save area (the SwitchToFiber variant that saves them);
//   - the whole register file (r0-r31 but r1 and r13, f0-f31, v0-v127, lr, ctr, cr, the guest's fpscr bits) intact
//     across switches on both sides, r1 each side's own, r13 untouched;
//   - 1000 fibers switching in a random order, each with a register pattern of its own checked after every resume;
//   - DeleteFiber of a suspended fiber (host fiber and stack freed, counters, the address reused by CreateFiber);
//   - Far Cry 3's self-delete: DeleteFiber of the running fiber (ConvertFiberToThread, then the thread's exit thrown on
//     the fiber's stack) reaching the thread's fiber, the ended host fiber freed;
//   - an exception on a fiber thrown again where the thread's fiber switched; a second host thread whose fiber
//     structure is where the first thread's was;
//   - then the benchmark: a switch against the floor (a bare host fiber switch plus the copy of the registers a switch
//     must keep), host allocations a switch, memory a fiber.
// Run: host_guest_fibers_tests [--bench | --no-bench]
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

#include "any360/host/guest_fibers.h"
#include "any360/host/guest_fpscr.h"
#include "any360/sys/alloc_meter.h"

namespace {

int g_failures = 0;
#define CHECK(condition)                                         \
  do {                                                           \
    if (!(condition)) {                                          \
      std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                              \
    }                                                            \
  } while (0)

using namespace any360::host::rexglue::xdk;
using any360::host::rexglue::GuestFunction;
using any360::sys::FiberLayout;
using any360::sys::kXapiFiber;
using any360::sys::kXapiFiberVmx14;
using any360::sys::kXapiFiberVmx64;

constexpr uint32_t kPcr = 0x100, kThread = 0x400, kMainFiber = 0x1000, kCoFiber = 0x2000, kResult = 0x3000;
constexpr uint32_t kStartA = 0x8000, kStartB = 0x8100, kThunk = 0x8200, kJob = 0x8300, kManyStart = 0x8400,
                   kSelfDelete = 0x8500, kJob14 = 0x8600, kCsrProbe = 0x8700;
constexpr uint32_t kMainStack = 0x7000, kCoStack = 0x9000;
constexpr uint32_t kFiberArea = 0x100000, kFiberStride = 0xA60, kStackArea = 0x200000;
std::vector<uint8_t> g_memory(0x400000);
uint8_t* Base() { return g_memory.data(); }
any360::sys::Guest G() { return any360::sys::Guest{Base()}; }

struct StackCall {
  uint32_t sp, thread, alloc_base, base, limit;
};
std::vector<StackCall> g_stack_calls;
bool g_record_stack_calls = true;
void StackPointers(PPCContext& ctx, uint8_t*) {
  if (g_record_stack_calls) g_stack_calls.push_back({ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32});
  ctx.r1.u64 = ctx.r3.u32;
}

void Unused(PPCContext&, uint8_t*) { CHECK(!"the function's own code ran"); }

// The registers a switch must keep, from a seed: r0-r31 but r1, r3 and r13, f0-f31, v0-v127, lr, ctr, cr, fpscr's guest bits.
uint64_t Mix(uint64_t seed, uint64_t i) {
  uint64_t x = seed * 0x9E3779B97F4A7C15ull + i * 0xBF58476D1CE4E5B9ull + 0x94D049BB133111EBull;
  x ^= x >> 31;
  x *= 0xD6E8FEB86659FD93ull;
  return x ^ (x >> 29);
}
PPCRegister* Gprs(PPCContext& c) { return &c.r3; }  // r3, r0, r1, r2, r4 ... r31: 32 in a row
// r3 carries SwitchToFiber's argument; r1 is each side's own stack; r13 is the thread's.
bool KeptGpr(const PPCContext& c, const PPCRegister* r) { return r != &c.r3 && r != &c.r1 && r != &c.r13; }

void Fill(PPCContext& c, uint64_t seed) {
  PPCRegister* g = Gprs(c);
  for (uint32_t i = 0; i < 32; ++i)
    if (KeptGpr(c, &g[i])) g[i].u64 = Mix(seed, i);
  for (uint32_t i = 0; i < 32; ++i) (&c.f0)[i].u64 = Mix(seed, 100 + i);
  for (uint32_t i = 0; i < 128; ++i) {
    (&c.v0)[i].u64[0] = Mix(seed, 200 + 2 * i);
    (&c.v0)[i].u64[1] = Mix(seed, 201 + 2 * i);
  }
  c.lr = Mix(seed, 500);
  c.ctr.u64 = Mix(seed, 501);
  const uint64_t cr = Mix(seed, 502);
  for (uint32_t i = 0; i < 8; ++i) (&c.cr0)[i].set_raw(uint32_t(cr >> (4 * i)) & 0xF);
  c.fpscr.storeFromGuest(uint32_t(seed & 3));
}

int g_reported = 0;
uint32_t Report(const char* what, uint32_t index) {
  if (g_reported++ < 8) std::printf("register difference: %s %u\n", what, index);
  return 1;
}

uint32_t Differences(PPCContext& c, uint64_t seed) {
  uint32_t bad = 0;
  PPCRegister* g = Gprs(c);
  for (uint32_t i = 0; i < 32; ++i)
    if (KeptGpr(c, &g[i]) && g[i].u64 != Mix(seed, i)) bad += Report("gpr slot", i);
  for (uint32_t i = 0; i < 32; ++i)
    if ((&c.f0)[i].u64 != Mix(seed, 100 + i)) bad += Report("f", i);
  for (uint32_t i = 0; i < 128; ++i)
    if ((&c.v0)[i].u64[0] != Mix(seed, 200 + 2 * i) || (&c.v0)[i].u64[1] != Mix(seed, 201 + 2 * i)) bad += Report("v", i);
  if (c.lr != Mix(seed, 500)) bad += Report("lr", 0);
  if (c.ctr.u64 != Mix(seed, 501)) bad += Report("ctr", 0);
  const uint64_t cr = Mix(seed, 502);
  for (uint32_t i = 0; i < 8; ++i) {
    PPCCRRegister expected{};
    expected.set_raw(uint32_t(cr >> (4 * i)) & 0xF);
    if (std::memcmp(&(&c.cr0)[i], &expected, sizeof(expected)) != 0) bad += Report("cr", i);
  }
  if (c.fpscr.loadFromHost() != uint32_t(seed & 3)) bad += Report("fpscr rounding", c.fpscr.loadFromHost());
  return bad;
}

void Switch(PPCContext& ctx, uint32_t to, const FiberLayout& layout = kXapiFiber) {
  ctx.r3.u64 = to;
  XapiSwitchToFiber(ctx, Base(), &Unused, &layout);
}

// --- Forza Motorsport 2's shape -------------------------------------------------------------------------------------

struct CoroutineExit {
  int code;
};
int g_throw_after = -1;
uint32_t g_seen_r31 = 0, g_bad_resumes = 0, g_bad_registers = 0;
bool g_check_registers = false;

void CoroutineA(PPCContext& ctx, uint8_t*) {
  g_seen_r31 = ctx.r31.u32;
  const uint64_t r31 = ctx.r31.u64, r1 = ctx.r1.u64;
  for (uint32_t i = 1;; ++i) {
    G().Store32(kResult, i);
    if (int(i) == g_throw_after) throw CoroutineExit{int(i)};
    const uint64_t seed = 0xC0000 + i;
    const bool filled = g_check_registers;
    if (filled) Fill(ctx, seed);
    Switch(ctx, kMainFiber);
    if (filled) {
      g_bad_registers += Differences(ctx, seed);
      ctx.r31.u64 = r31;
    }
    if (ctx.r31.u64 != r31 || ctx.r1.u64 != r1) ++g_bad_resumes;
  }
}

void CoroutineB(PPCContext& ctx, uint8_t*) {
  for (;;) {
    G().Store32(kResult, 0xB0 + ctx.r30.u32);
    Switch(ctx, kMainFiber);
  }
}

// --- Far Cry 3's shape ----------------------------------------------------------------------------------------------

uint32_t g_thunk_r31 = 0, g_job_param = 0, g_job_vmx_bad = 0, g_job_runs = 0;

uint8_t VmxByte(uint32_t n, uint32_t i) { return uint8_t(n * 7 + i * 13 + 1); }

// The start thunk: mr r3,r31; bl dispatcher; li r3,14; bl KeBugCheck.
void Dispatcher(PPCContext& ctx, uint8_t* base);
void Thunk(PPCContext& ctx, uint8_t* base) {
  g_thunk_r31 = ctx.r31.u32;
  ctx.r3.u64 = ctx.r31.u64;
  Dispatcher(ctx, base);
  throw std::runtime_error("KeBugCheck(14)");
}

void Job(PPCContext& ctx, uint8_t*) {
  g_job_param = ctx.r3.u32;
  for (uint32_t n = 64; n < 128; ++n)
    for (uint32_t i = 0; i < 16; ++i) g_job_vmx_bad += (&ctx.v0)[n].u8[15 - i] != VmxByte(n, i);
  for (;;) {
    ++g_job_runs;
    Switch(ctx, kMainFiber, kXapiFiberVmx64);
  }
}

// A start routine of Forza Motorsport 2's variant: v14-v31 from the save area, the rest of the VMX file as the
// switching side left it.
uint32_t g_job14_runs = 0, g_job14_loaded_bad = 0, g_job14_kept_bad = 0;
void Job14(PPCContext& ctx, uint8_t*) {
  for (uint32_t n = 0; n < 128; ++n) {
    const bool loaded = n >= 14 && n < 32;
    for (uint32_t i = 0; i < 16; ++i) {
      if (loaded) g_job14_loaded_bad += (&ctx.v0)[n].u8[15 - i] != VmxByte(n, i);
    }
    if (!loaded) g_job14_kept_bad += (&ctx.v0)[n].u64[0] != 0x1111111111111111ull * (n & 7);
  }
  for (;;) {
    ++g_job14_runs;
    Switch(ctx, kMainFiber, kXapiFiberVmx14);
  }
}

// A start routine that reads the host's floating-point control bits the guest owns against the context's.
uint32_t g_csr_host = 0, g_csr_context = 0, g_csr_runs = 0;
void CsrProbe(PPCContext& ctx, uint8_t*) {
  constexpr uint32_t mask = decltype(ctx.fpscr)::GuestMask;
  for (;;) {
    g_csr_host = ctx.fpscr.getcsr() & mask;
    g_csr_context = ctx.fpscr.csr & mask;
    ++g_csr_runs;
    Switch(ctx, kMainFiber);
  }
}

void ManyEntry(PPCContext& ctx, uint8_t*);
void SelfDelete(PPCContext& ctx, uint8_t*);

GuestFunction Lookup(uint32_t address) {
  switch (address) {
    case kStartA: return &CoroutineA;
    case kStartB: return &CoroutineB;
    case kThunk: return &Thunk;
    case kJob: return &Job;
    case kManyStart: return &ManyEntry;
    case kSelfDelete: return &SelfDelete;
    case kJob14: return &Job14;
    case kCsrProbe: return &CsrProbe;
    default: return nullptr;
  }
}

// The dispatcher: ctr = r3 (the start routine), r3 = the current fiber's +0 (the parameter), bctrl; then KeBugCheck(0).
void Dispatcher(PPCContext& ctx, uint8_t* base) {
  const uint32_t start = ctx.r3.u32;
  const uint32_t fiber = G().Load32(G().Load32(ctx.r13.u32 + 256) + 356);
  ctx.r3.u64 = G().Load32(fiber + 0);
  Lookup(start)(ctx, base);
  throw std::runtime_error("KeBugCheck(0)");
}

// What XAPI's CreateFiber leaves (the rest of the 2640 bytes is the heap's): +0 the parameter, the stack fields, r1
// 80 bytes under the stack's top, r31 the start routine, the lr slot the start thunk.
void CreateFiberXapi(uint32_t fiber, uint32_t stack_top, uint32_t thunk, uint32_t r31, uint32_t param) {
  std::memset(Base() + fiber, 0xCD, 2640);
  G().Store32(fiber + 0, param);
  G().Store32(fiber + 4, stack_top);
  G().Store32(fiber + 8, stack_top);
  G().Store32(fiber + 12, stack_top - 0x4000);
  G().Store64(fiber + 48, stack_top - 80);
  G().Store64(fiber + 152 + 8 * 17, r31);
  G().Store32(fiber + 28, thunk);
}

// Forza Motorsport 2's test coroutine: its start in the lr slot, r30 and r31 in the save area.
void CreateFiberCoroutine(uint32_t fiber, uint32_t start, uint64_t r30, uint64_t r31) {
  std::memset(Base() + fiber, 0, 2640);
  G().Store32(fiber + 4, kCoStack - 0x800);
  G().Store32(fiber + 8, kCoStack);
  G().Store32(fiber + 12, kCoStack - 0x800);
  G().Store32(fiber + 28, start);
  G().Store64(fiber + 48, kCoStack - 0x60);
  G().Store64(fiber + 152 + 8 * 16, r30);
  G().Store64(fiber + 152 + 8 * 17, r31);
  G().Store32(fiber + 296, 0x20000000);
}

bool Resume(PPCContext& ctx) {
  Switch(ctx, kCoFiber);
  return ctx.r31.u64 == 0xAAAA && ctx.r1.u64 == kMainStack && ctx.r30.u64 == 0x3030;
}

// DeleteFiber's and ConvertFiberToThread's own code, as Far Cry 3's: the running fiber -> ConvertFiberToThread and
// the thread's exit; another -> its stack and structure freed (here: nothing).
struct ThreadExit {
  int code;
};
uint32_t g_deleted_structures = 0;
void ConvertFiberToThreadOwn(PPCContext& ctx, uint8_t*) {
  G().Store32(G().Load32(ctx.r13.u32 + 256) + 356, 0);
  ctx.r3.u64 = 1;
}
void DeleteFiberOwn(PPCContext& ctx, uint8_t* base) {
  if (G().Load32(G().Load32(ctx.r13.u32 + 256) + 356) == ctx.r3.u32) {
    XapiConvertFiberToThread(ctx, base, &ConvertFiberToThreadOwn);
    throw ThreadExit{1};
  }
  ++g_deleted_structures;
}

void SelfDelete(PPCContext& ctx, uint8_t* base) {
  Switch(ctx, kMainFiber);
  ctx.r3.u64 = G().Load32(G().Load32(ctx.r13.u32 + 256) + 356);
  XapiDeleteFiber(ctx, base, &DeleteFiberOwn);
}

// --- 1000 fibers --------------------------------------------------------------------------------------------------

constexpr uint32_t kMany = 1000;
std::mt19937 g_random(99);
uint64_t g_many_left = 0, g_many_bad = 0, g_many_runs = 0;
uint32_t ManyFiber(uint32_t i) { return kFiberArea + i * kFiberStride; }
uint32_t ManyStack(uint32_t i) { return kStackArea + (i + 1) * 0x200; }
uint32_t PickTarget() {
  const uint32_t pick = g_random() % (kMany + 1);
  return pick == kMany || !g_many_left ? kMainFiber : ManyFiber(pick);
}

void ManyEntry(PPCContext& ctx, uint8_t*) {
  const uint32_t index = ctx.r31.u32;
  const uint32_t r1 = ctx.r1.u32;
  if (r1 != ManyStack(index) - 80) ++g_many_bad;
  for (uint64_t round = 0;; ++round) {
    ++g_many_runs;
    if (g_many_left) --g_many_left;
    uint32_t to = PickTarget();
    if (to == ManyFiber(index)) to = kMainFiber;
    const uint64_t seed = (uint64_t(index) << 32) | round;
    Fill(ctx, seed);
    Switch(ctx, to);
    g_many_bad += Differences(ctx, seed);
    if (ctx.r1.u32 != r1) ++g_many_bad;
  }
}

void ManyTest(PPCContext& ctx) {
  const auto before = GetFiberCounters();
  SetFiberHostStackSize(256 * 1024);
  g_record_stack_calls = false;
  for (uint32_t i = 0; i < kMany; ++i) CreateFiberXapi(ManyFiber(i), ManyStack(i), kManyStart, 0, 0);
  for (uint32_t i = 0; i < kMany; ++i) G().Store64(ManyFiber(i) + 152 + 8 * 17, i);
  g_many_left = 100000;
  uint64_t round = 0;
  while (g_many_left) {
    const uint64_t seed = 0xFFFF00000000ull | round++;
    Fill(ctx, seed);
    Switch(ctx, ManyFiber(g_random() % kMany));
    g_many_bad += Differences(ctx, seed);
    if (ctx.r1.u32 != kMainStack) ++g_many_bad;
  }
  CHECK(g_many_runs >= 100000);
  CHECK(g_many_bad == 0);
  CHECK(GetFiberCounters().live - before.live == kMany);
  for (uint32_t i = 0; i < kMany; ++i) {
    ctx.r3.u64 = ManyFiber(i);
    XapiDeleteFiber(ctx, Base(), &DeleteFiberOwn);
  }
  const auto after = GetFiberCounters();
  CHECK(after.live == before.live);
  CHECK(after.reserved == before.reserved);
  CHECK(after.deleted - before.deleted == kMany);
  g_record_stack_calls = true;
  SetFiberHostStackSize(1u << 20);
  std::printf("1000 fibers: %llu runs, %llu register or stack differences\n", (unsigned long long)g_many_runs,
              (unsigned long long)g_many_bad);
}

// --- Benchmark ------------------------------------------------------------------------------------------------------

#ifdef _WIN32
uint64_t PrivateBytes() {
  PROCESS_MEMORY_COUNTERS_EX pmc{};
  K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
  return pmc.PrivateUsage;
}
#endif

// The floor: two host fibers switching back and forth; each switch copies `bytes` of registers out and `bytes` in.
struct FloorState {
  void* main = nullptr;
  void* other = nullptr;
  alignas(64) PPCContext live{};
  alignas(64) PPCContext saved[2]{};
  int mode = 0;  // 0 nothing, 1 the whole register file, 2 the non-volatile set (PPCContext::SaveNonVolatiles)
};
FloorState g_floor;
void FloorSave(int side) {
  if (g_floor.mode == 1) std::memcpy(&g_floor.saved[side], &g_floor.live, sizeof(PPCContext));
  if (g_floor.mode == 2) g_floor.live.SaveNonVolatiles(reinterpret_cast<uint8_t*>(&g_floor.saved[side]));
}
void FloorLoad(int side) {
  if (g_floor.mode == 1) std::memcpy(&g_floor.live, &g_floor.saved[side], sizeof(PPCContext));
  if (g_floor.mode == 2) g_floor.live.RestoreNonVolatiles(reinterpret_cast<const uint8_t*>(&g_floor.saved[side]));
}
#ifdef _WIN32
void WINAPI FloorEntry(void*) {
  for (;;) {
    FloorSave(1);
    SwitchToFiber(g_floor.main);
    FloorLoad(1);
  }
}
void FloorStart() {
  g_floor.main = GetCurrentFiber();
  g_floor.other = CreateFiberEx(64 * 1024, 1u << 20, FIBER_FLAG_FLOAT_SWITCH, &FloorEntry, nullptr);
}
void FloorSwitch() { SwitchToFiber(g_floor.other); }
void FloorEnd() { DeleteFiber(g_floor.other); }
#else
// Off Windows the bare switch is any360::sys's own (fibers::Switch between two host fibers).
using any360::sys::GuestFiber;
constexpr uint32_t kFloorFiber = 0x3800;
void FloorEntry(GuestFiber& self) {
  for (;;) {
    FloorSave(1);
    any360::sys::fibers::Switch(G(), self, *static_cast<GuestFiber*>(g_floor.main), kXapiFiber);
    FloorLoad(1);
  }
}
void FloorStart() {
  g_floor.main = &any360::sys::fibers::Current(kMainFiber);
  g_floor.other = &any360::sys::fibers::Start(kFloorFiber, &FloorEntry, nullptr, nullptr, nullptr);
}
void FloorSwitch() {
  any360::sys::fibers::Switch(G(), *static_cast<GuestFiber*>(g_floor.main), *static_cast<GuestFiber*>(g_floor.other),
                              kXapiFiber);
}
void FloorEnd() { CHECK(any360::sys::fibers::Delete(G(), kFloorFiber, kXapiFiber)); }
#endif
double FloorNs(int mode, int trips) {
  g_floor.mode = mode;
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < trips; ++i) {
    FloorSave(0);
    FloorSwitch();
    FloorLoad(0);
  }
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / (2.0 * trips);
}

void Bench(PPCContext& ctx, bool long_run) {
  const int trips = long_run ? 2000000 : 200000;
  const int repeats = 5;
  g_record_stack_calls = false;
  std::printf("\nbenchmark: %d round trips (2 switches each), best of %d\n", trips, repeats);
  std::printf("sizeof(PPCContext) %zu B, non-volatile set %zu B (r14-r31, f14-f31, v14-v31, v64-v127, cr2-cr4, fpscr)\n",
              sizeof(PPCContext), PPCContext::kNonVolatileSaveSize);
  FloorStart();
  double floor[3] = {1e9, 1e9, 1e9};
  for (int r = 0; r < repeats; ++r)
    for (int mode = 0; mode < 3; ++mode) floor[mode] = std::min(floor[mode], FloorNs(mode, trips));
  FloorEnd();
  std::printf("floor, bare host fiber switch:                          %7.1f ns a switch\n", floor[0]);
  std::printf("floor, + the whole register file copied out and in:     %7.1f ns a switch\n", floor[1]);
  std::printf("floor, + the non-volatile set copied out and in:        %7.1f ns a switch\n", floor[2]);
  CreateFiberCoroutine(kCoFiber, kStartB, 7, 0);
  Resume(ctx);
  double ours = 1e9;
  any360::sys::AllocCounts spent{};
  for (int r = 0; r < repeats; ++r) {
    const auto alloc0 = any360::sys::ThreadAllocations();
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < trips; ++i) Resume(ctx);
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
    spent = any360::sys::ThreadAllocations() - alloc0;
    ours = std::min(ours, ns / (2.0 * trips));
  }
  std::printf("Any360 XapiSwitchToFiber (stack pointer call stubbed):   %7.1f ns a switch\n", ours);
  std::printf("host allocations: %.3f a switch, %.3f B a switch\n", double(spent.count) / (2.0 * trips),
              double(spent.bytes) / (2.0 * trips));
  std::printf("ratio to the floor with the whole register file: %.2fx; to the bare switch: %.2fx\n", ours / floor[1],
              ours / floor[0]);
  CHECK(spent.count == 0);
  ctx.r3.u64 = kCoFiber;
  XapiDeleteFiber(ctx, Base(), &DeleteFiberOwn);

  // Memory a fiber: 1000 fibers started and run once, then deleted.
  SetFiberHostStackSize(16u << 20);
  const auto c0 = GetFiberCounters();
  const auto a0 = any360::sys::ThreadAllocations();
#ifdef _WIN32
  const uint64_t p0 = PrivateBytes();
#endif
  for (uint32_t i = 0; i < kMany; ++i) {
    CreateFiberCoroutine(ManyFiber(i), kStartB, 1, 0);
    Switch(ctx, ManyFiber(i));
  }
  const auto a1 = any360::sys::ThreadAllocations() - a0;
  const auto c1 = GetFiberCounters();
#ifdef _WIN32
  const uint64_t p1 = PrivateBytes();
  std::printf("memory a fiber: %.1f KB private (committed stack + records), %.0f B host heap in %.1f allocations, "
              "%.1f MB stack reserved\n",
              double(p1 - p0) / 1024.0 / kMany, double(a1.bytes) / kMany, double(a1.count) / kMany,
              double(c1.reserved - c0.reserved) / kMany / (1 << 20));
#endif
  for (uint32_t i = 0; i < kMany; ++i) {
    ctx.r3.u64 = ManyFiber(i);
    XapiDeleteFiber(ctx, Base(), &DeleteFiberOwn);
  }
  CHECK(GetFiberCounters().live == c0.live);
  SetFiberHostStackSize(1u << 20);
  g_record_stack_calls = true;
}

}  // namespace

using Fpscr = decltype(PPCContext::fpscr);

// An FPSCR register as ReXGlue 0.8 has it (no restoreGuestBits), on a control word of its own.
struct FpscrWithoutRestore {
  uint32_t csr = 0;
  static constexpr size_t RoundMaskVal = Fpscr::RoundMaskVal;
  static constexpr size_t FlushMask = Fpscr::FlushMask;
  static inline uint32_t host = 0;
  uint32_t getcsr() noexcept { return host; }
  void setcsr(uint32_t value) noexcept { host = value; }
};

// RestoreGuestFpscr without restoreGuestBits gives the same control word as the runtime's restoreGuestBits.
int RestoreFallbackDifferences() {
  int bad = 0;
  Fpscr real{};
  const uint32_t original = real.getcsr();
  const uint32_t mask = uint32_t(Fpscr::GuestMask);
  for (const uint32_t host : {original, original | mask, original & ~mask}) {
    for (const uint32_t saved : {0u, 0xFFFFFFFFu, mask, uint32_t(Fpscr::RoundMaskVal),
                                 uint32_t(Fpscr::FlushMask)}) {
      real.setcsr(host);
      real.restoreGuestBits(saved);
      const uint32_t expected = real.getcsr();
      FpscrWithoutRestore old;
      FpscrWithoutRestore::host = host;
      any360::host::rexglue::RestoreGuestFpscr(old, saved);
      if (FpscrWithoutRestore::host != expected || old.csr != expected) {
        std::printf("FAILED: fpscr fallback host %08X saved %08X: %08X, expected %08X\n", host, saved,
                    FpscrWithoutRestore::host, expected);
        ++bad;
      }
    }
  }
  real.setcsr(original);
  return bad;
}

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const bool long_bench = argc > 1 && std::strcmp(argv[1], "--bench") == 0;
  const bool no_bench = argc > 1 && std::strcmp(argv[1], "--no-bench") == 0;
  SetFiberLookup(&Lookup);
  SetFiberStackPointers(&StackPointers);
  SetFiberHostStackSize(1u << 20);
  G().Store32(kPcr + 256, kThread);
  G().Store32(kThread + 356, kMainFiber);

  CHECK(RestoreFallbackDifferences() == 0);

  alignas(64) PPCContext ctx{};
  ctx.r13.u64 = kPcr;
  ctx.r1.u64 = kMainStack;
  ctx.r30.u64 = 0x3030;
  ctx.r31.u64 = 0xAAAA;

  // Forza Motorsport 2's shape: resume, yield, three times over.
  CreateFiberCoroutine(kCoFiber, kStartA, 0, 0x5151);
  for (uint32_t i = 1; i <= 3; ++i) {
    CHECK(Resume(ctx));
    CHECK(G().Load32(kResult) == i);
    CHECK(G().Load32(kThread + 356) == kMainFiber);
  }
  CHECK(g_seen_r31 == 0x5151);
  CHECK(g_bad_resumes == 0);
  CHECK(g_stack_calls.size() == 6);
  CHECK(g_stack_calls[0].sp == kCoStack - 0x60 && g_stack_calls[0].thread == kThread &&
        g_stack_calls[0].base == kCoStack && g_stack_calls[0].limit == kCoStack - 0x800);
  CHECK(g_stack_calls[1].sp == kMainStack);
  CHECK(g_stack_calls[2].sp == g_stack_calls[0].sp);
  auto c = GetFiberCounters();
  CHECK(c.switches == 6 && c.started == 1 && c.live == 2);

  // The whole register file, both sides, across switches.
  g_check_registers = true;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint64_t seed = 0xA0000 + i;
    Fill(ctx, seed);
    Switch(ctx, kCoFiber);
    CHECK(Differences(ctx, seed) == 0);
    CHECK(ctx.r1.u64 == kMainStack && ctx.r13.u64 == kPcr);
  }
  CHECK(g_bad_registers == 0);
  g_check_registers = false;
  ctx.r30.u64 = 0x3030;
  ctx.r31.u64 = 0xAAAA;
  ctx.fpscr.storeFromGuest(0);

  // An exception on the coroutine is thrown again where the thread's fiber switched.
  g_throw_after = int(G().Load32(kResult)) + 2;
  CHECK(Resume(ctx));
  bool caught = false;
  try {
    Resume(ctx);
  } catch (const CoroutineExit& e) {
    caught = e.code == g_throw_after;
  }
  CHECK(caught);
  CHECK(ctx.r31.u64 == 0xAAAA && ctx.r1.u64 == kMainStack);
  CHECK(G().Load32(kThread + 356) == kMainFiber);
  CHECK(g_stack_calls.back().sp == kMainStack);
  c = GetFiberCounters();
  CHECK(c.ended == 1 && c.live == 1);

  // The structure written again by CreateFiber: a new host fiber at the new start address.
  CreateFiberCoroutine(kCoFiber, kStartB, 7, 0);
  CHECK(Resume(ctx));
  CHECK(G().Load32(kResult) == 0xB7);
  c = GetFiberCounters();
  CHECK(c.started == 2 && c.live == 2);

  // A switch to the current fiber does nothing.
  Switch(ctx, kMainFiber);
  CHECK(ctx.r31.u64 == 0xAAAA && G().Load32(kThread + 356) == kMainFiber);

  // DeleteFiber of the suspended coroutine: its host fiber freed, then the function's own code; the address reused.
  const uint32_t structures = g_deleted_structures;
  ctx.r3.u64 = kCoFiber;
  XapiDeleteFiber(ctx, Base(), &DeleteFiberOwn);
  CHECK(g_deleted_structures == structures + 1);
  c = GetFiberCounters();
  CHECK(c.deleted == 1 && c.live == 1 && c.reserved == 0);
  CreateFiberCoroutine(kCoFiber, kStartB, 8, 0);
  CHECK(Resume(ctx));
  CHECK(G().Load32(kResult) == 0xB8);

  // Far Cry 3's shape: the start thunk with r31 loaded, the parameter to the start routine, v64-v127 loaded.
  constexpr uint32_t kJobFiber = 0x5000, kJobParam = 0x12345678;
  CreateFiberXapi(kJobFiber, 0xC000, kThunk, kJob, kJobParam);
  for (uint32_t n = 64; n < 128; ++n)
    for (uint32_t i = 0; i < 16; ++i) G().Store8(kJobFiber + 592 + 16 * n + i, VmxByte(n, i));
  Switch(ctx, kJobFiber, kXapiFiberVmx64);
  CHECK(g_thunk_r31 == kJob);
  CHECK(g_job_param == kJobParam);
  CHECK(g_job_vmx_bad == 0);
  CHECK(g_job_runs == 1);
  CHECK(g_stack_calls[g_stack_calls.size() - 2].sp == 0xC000 - 80);
  CHECK(ctx.r31.u64 == 0xAAAA && ctx.r1.u64 == kMainStack && G().Load32(kThread + 356) == kMainFiber);
  Switch(ctx, kJobFiber, kXapiFiberVmx64);
  CHECK(g_job_runs == 2);
  ctx.r3.u64 = kJobFiber;
  XapiDeleteFiber(ctx, Base(), &DeleteFiberOwn);

  // A started fiber's host floating-point control: the rounding and flush bits the context holds (flush on, round
  // toward zero), not the host's default.
  {
    constexpr uint32_t kCsrFiber = 0x4400;
    ctx.fpscr.enableFlushModeUnconditional();
    ctx.fpscr.storeFromGuest(1);
    const uint32_t want = ctx.fpscr.csr & decltype(ctx.fpscr)::GuestMask;
    CreateFiberCoroutine(kCsrFiber, kCsrProbe, 0, 0);
    Switch(ctx, kCsrFiber);
    CHECK(g_csr_runs == 1);
    CHECK(g_csr_context == want);
    CHECK(g_csr_host == want);
    Switch(ctx, kCsrFiber);
    CHECK(g_csr_runs == 2 && g_csr_host == want);
    CHECK((ctx.fpscr.getcsr() & decltype(ctx.fpscr)::GuestMask) == want);
    ctx.fpscr.disableFlushModeUnconditional();
    ctx.fpscr.storeFromGuest(0);
    ctx.r3.u64 = kCsrFiber;
    XapiDeleteFiber(ctx, Base(), &DeleteFiberOwn);
  }

  // Forza Motorsport 2's variant loads v14-v31 at a fiber's start and nothing else of the VMX file.
  {
    constexpr uint32_t kVmxFiber = 0x5A00;
    CreateFiberXapi(kVmxFiber, 0xD000, kJob14, 0, 0);
    for (uint32_t n = 0; n < 128; ++n)
      for (uint32_t i = 0; i < 16; ++i) G().Store8(kVmxFiber + 592 + 16 * n + i, VmxByte(n, i));
    for (uint32_t n = 0; n < 128; ++n) (&ctx.v0)[n].u64[0] = (&ctx.v0)[n].u64[1] = 0x1111111111111111ull * (n & 7);
    Switch(ctx, kVmxFiber, kXapiFiberVmx14);
    CHECK(g_job14_runs == 1);
    CHECK(g_job14_loaded_bad == 0);
    CHECK(g_job14_kept_bad == 0);
    ctx.r3.u64 = kVmxFiber;
    XapiDeleteFiber(ctx, Base(), &DeleteFiberOwn);
  }

  // Far Cry 3's self-delete: DeleteFiber of the running fiber -> ConvertFiberToThread, then the thread's exit.
  {
    const auto before = GetFiberCounters();
    constexpr uint32_t kSelfFiber = 0x6000;
    CreateFiberXapi(kSelfFiber, 0xE000, kSelfDelete, 0, 0);
    Switch(ctx, kSelfFiber);
    bool exited = false;
    try {
      Switch(ctx, kSelfFiber);
    } catch (const ThreadExit& e) {
      exited = e.code == 1;
    }
    CHECK(exited);
    CHECK(G().Load32(kThread + 356) == 0);
    CHECK(ctx.r31.u64 == 0xAAAA && ctx.r1.u64 == kMainStack);
    const auto after = GetFiberCounters();
    CHECK(after.ended - before.ended == 1);
    CHECK(after.live == before.live);
    G().Store32(kThread + 356, kMainFiber);
  }

  // A second thread whose fiber structure is at the address the first thread's had.
  bool second_ok = false;
  std::thread second([&] {
    constexpr uint32_t kPcr2 = 0x200, kThread2 = 0x600, kCoFiber2 = 0x2800;
    G().Store32(kPcr2 + 256, kThread2);
    G().Store32(kThread2 + 356, kMainFiber);
    CreateFiberCoroutine(kCoFiber2, kStartB, 9, 0);
    alignas(64) PPCContext ctx2{};
    ctx2.r13.u64 = kPcr2;
    ctx2.r1.u64 = kMainStack;
    ctx2.r31.u64 = 0x2222;
    Switch(ctx2, kCoFiber2);
    second_ok = G().Load32(kResult) == 0xB9 && ctx2.r31.u64 == 0x2222 && ctx2.r1.u64 == kMainStack &&
                G().Load32(kThread2 + 356) == kMainFiber;
  });
  second.join();
  CHECK(second_ok);
  CHECK(GetFiberCounters().released == 1);
  CHECK(Resume(ctx));
  CHECK(G().Load32(kResult) == 0xB8);

  ManyTest(ctx);
  ctx.r3.u64 = kCoFiber;
  XapiDeleteFiber(ctx, Base(), &DeleteFiberOwn);
  if (!no_bench) Bench(ctx, long_bench);

  if (g_failures) {
    std::printf("%d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("host_guest_fibers_tests: all passed\n");
  return 0;
}
