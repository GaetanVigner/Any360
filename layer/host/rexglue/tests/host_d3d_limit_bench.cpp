// The D3D runtime's state natives (any360/host/xdk_natives.h, D3dState<Kind>) against a title's own functions and
// against the least a bound call can cost, the 100x-or-limit rule (docs/perf/README.md). Each row of
// d3d_limit_rows.inc runs three ways through the binding's signature (PPCContext&, uint8_t* base), called through a
// function pointer as a hook is reached, its argument registers (r1, r3-r10) put back before each call:
//  - the title's function: its recompiled code (a model made by tools/d3d_reference_models.py into the build folder);
//  - Any360's: the handler a title's binding runs (D3dState<Kind> with the title's code as the fallback, here a stub
//    that counts: a declined call is reported, never timed as the native's);
//  - the floor: an empty function of the same signature in the same loop (the call, the return, the registers);
//  - the work floor, for a register field's row (Field<F>): the field's own work alone, its word read, changed and
//    stored and its dirty bits ORed in (or its value read into r3), through the same signature with none of the
//    handler's checks (the mode, the device's memory, the stage).
// Before timing, every row runs both sides on the same memory for 256 calls of the self-test's inputs
// (any360/host/d3d_cases.h) on a device of random words: every byte of guest memory either leaves (but the callee's
// own frame below r1) and r3 when the function returns it must be the same. A difference fails the run.
// Timing: rounds of up to 64 inputs (their argument registers in one record each, the same array for every side), the
// memory put back after each round off the clock, four sets of inputs, 2^20 calls a run; the three ways' runs alternate,
// 9 runs each;
// printed: the median (the table's Title / Any360 / Floor / Work), the mean and the fastest, the bytes and
// allocations a native call made.
// `check` also runs every row with each word of the layout unread in turn (0xFFFFFFFF): declined with nothing written, or
// the same result; and holds the bytes a call changes against the ranges the native lists (its Writes).
// Each row's RESULT line: title, address, name, calls compared, different, and proven, different, not bound or not
// reached (no call compared, or none that made the calls the row is for).
// A row past 60 s of the process's CPU time (check and timing) stops the run with exit code 4; runs are capped at 25.
// The viewport and scissor call the title's packets function. Checked with the title's own; timed with one stand-in on both
// sides, so those rows leave the packets' own work out (ANY360_BENCH_PACKETS=title: the title's own timed, with the
// registers' copy only the native's side then pays).
// Another title's bench (host_d3d_limit_bench_<title>) runs the rows tools/d3d_reference_models.py moved to the title's
// own functions of the same names, on the title's layout (its binding's: unread fields 0xFFFFFFFF). A row is proven
// when it is bound, some of its calls were taken by the native (not declined) and none differs. The rows of
// d3d_title_rows.json (the setters the title's port binds or is offered) must be proven: `check` fails otherwise.
// The rows of d3d_call_rows.inc are functions that call others (the reference counts, the unlock, the shader setter, the
// draws' group uploads, DrawVerticesUP), run through what a title binds: the title's callees that reach further into its
// runtime are stand-ins that note their registers, and the native must make the same calls. `check` also runs the
// reference counts and the unlock from four threads at once on the same resources, two in the title's code and two in
// the native: no count lost, each resource destroyed once. The title's code runs there without the runtime's global
// lock (mfmsr / mtmsrd: nothing in this program), so its lwarx / stwcx. pair alone keeps the count.
// Its rows with roles (d3d_role_cases.inc: the command buffer's kick, the wait until idle, the resource lock, the window
// scissor's packets, the submit to the ring) have every function theirs calls stood in for, count the paths of the
// title's function their compared calls took, and fail `check` on one never taken. AddCallsToPrimaryBuffer's row is
// "proven but for the ring": the title writes the buffer into the ring and moves its write pointer, the native hands it
// to the command processor and leaves both; what is compared is the buffer, its size and its place in the ring.
// `control` gives each of those natives one field of the layout 8 bytes off and fails unless every row then differs.
// Run: host_d3d_limit_bench <image.bin of the title> [check | control | all | <part of a row's name>] [runs] [device, hex]
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <immintrin.h>
#include "any360/sys/graphics.h"

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "any360/host/d3d_cases.h"
#include "any360/sys/alloc_meter.h"

namespace {
bool g_escaped = false;
inline void Escape() { g_escaped = true; }
}  // namespace
#define ANY360_CPU_TRAP(ctx, base, type) Escape()
#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) Escape()
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) Escape()
#define ANY360_CPU_MM_LOAD8(base, address) (Escape(), uint8_t(0))
#define ANY360_CPU_MM_LOAD16(base, address) (Escape(), uint16_t(0))
#define ANY360_CPU_MM_LOAD32(base, address) (Escape(), uint32_t(0))
#define ANY360_CPU_MM_LOAD64(base, address) (Escape(), uint64_t(0))
#define ANY360_CPU_MM_STORE8(base, address, value) Escape()
#define ANY360_CPU_MM_STORE16(base, address, value) Escape()
#define ANY360_CPU_MM_STORE32(base, address, value) Escape()
#define ANY360_CPU_MM_STORE64(base, address, value) Escape()
#define ANY360_CPU_CHECK_GLOBAL_LOCK() (Escape(), uint64_t(0))
#define ANY360_CPU_ENTER_GLOBAL_LOCK() Escape()
#define ANY360_CPU_LEAVE_GLOBAL_LOCK() Escape()
#define ANY360_CPU_QUERY_TIMEBASE() (Escape(), uint64_t(0))
#include "any360/xdk/ppc_model.h"
// The window scissor's packets function, called by the title's models as by the natives: see ModelScissorPackets.
namespace {
void ModelScissorPackets(any360::xdk::ppc_model::Ctx& ctx, const any360::xdk::Memory& base);
}
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) ModelScissorPackets(ctx, base)
#include "d3d_reference_models.h"
#undef ANY360_PPC_MODEL_EXTERNAL

#if defined(__clang__) || defined(__GNUC__)
#define NOINLINE __attribute__((noinline))
#else
#define NOINLINE __declspec(noinline)
#endif

namespace {

namespace hx = any360::host::rexglue::xdk;
namespace d3d = any360::host::rexglue::d3d;
namespace xs = any360::host::rexglue::xdk::d3d_state;
namespace cs = any360::host::rexglue::d3d::state;
using any360::xdk::D3dLayout;
using Model = void (*)(any360::xdk::ppc_model::Ctx&, const any360::xdk::Memory&);
using Hook = void (*)(PPCContext&, uint8_t*);

// ---------------------------------------------------------------------------------------------------------------
// Guest memory: 4 GB reserved, a page committed when first touched: the title's image there, else zero.

constexpr uint64_t kGuestBytes = 1ull << 32;
#ifndef ANY360_D3D_REF_IMAGE_BASE
#define ANY360_D3D_REF_IMAGE_BASE 0x82000000u
#endif
constexpr uint32_t kPage = 4096, kImageBase = ANY360_D3D_REF_IMAGE_BASE;
uint8_t* g_base = nullptr;
// Reserved past guest memory, where a native that reads the device at an unread offset (0xFFFFFFFF) lands: a page there
// is committed when touched, and the call is wrong.
constexpr uint64_t kReservedBytes = 2 * kGuestBytes + (1u << 20);
std::vector<uint8_t*> g_outside;
bool TakeOutside() {
  const bool any = !g_outside.empty();
  for (uint8_t* p : g_outside) VirtualFree(p, 4096, MEM_DECOMMIT);
  g_outside.clear();
  return any;
}
std::vector<uint8_t> g_image;
std::vector<uint32_t> g_touched;
std::vector<uint8_t> g_is_touched(kGuestBytes / kPage);
constexpr size_t kMaxPages = 32768;

void InitialPage(uint32_t page, uint8_t* to) {
  const uint64_t at = uint64_t(page) * kPage;
  std::memset(to, 0, kPage);
  if (at >= kImageBase && at < kImageBase + g_image.size())
    std::memcpy(to, g_image.data() + (at - kImageBase), std::min<uint64_t>(kPage, kImageBase + g_image.size() - at));
}

#ifdef _WIN32
LONG CALLBACK CommitOnTouch(EXCEPTION_POINTERS* e) {
  if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
  const auto at = reinterpret_cast<uint8_t*>(e->ExceptionRecord->ExceptionInformation[1]);
  if (at < g_base || at >= g_base + kReservedBytes) return EXCEPTION_CONTINUE_SEARCH;
  if (at >= g_base + kGuestBytes) {
    uint8_t* p = g_base + (uint64_t(at - g_base) & ~uint64_t(kPage - 1));
    if (g_outside.size() == g_outside.capacity() || !VirtualAlloc(p, kPage, MEM_COMMIT, PAGE_READWRITE))
      return EXCEPTION_CONTINUE_SEARCH;
    g_outside.push_back(p);
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  const uint32_t page = uint32_t((at - g_base) / kPage);
  if (g_touched.size() >= kMaxPages) {
    std::fprintf(stderr, "host_d3d_limit_bench: more than %zu pages touched (at %08X)\n", kMaxPages, page * kPage);
    std::_Exit(3);
  }
  uint8_t* p = g_base + uint64_t(page) * kPage;
  if (!VirtualAlloc(p, kPage, MEM_COMMIT, PAGE_READWRITE)) return EXCEPTION_CONTINUE_SEARCH;
  InitialPage(page, p);
  if (!g_is_touched[page]) g_is_touched[page] = 1, g_touched.push_back(page);
  return EXCEPTION_CONTINUE_EXECUTION;
}
bool ReserveGuest() {
  g_touched.reserve(kMaxPages);
  g_outside.reserve(64);
  g_base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kReservedBytes, MEM_RESERVE, PAGE_READWRITE));
  AddVectoredExceptionHandler(1, &CommitOnTouch);
  return g_base != nullptr;
}
void ForgetPages() {
  for (uint32_t page : g_touched) {
    VirtualFree(g_base + uint64_t(page) * kPage, kPage, MEM_DECOMMIT);
    g_is_touched[page] = 0;
  }
  g_touched.clear();
}
#else
#error host_d3d_limit_bench: Windows only (pages committed on first touch)
#endif

uint8_t* Host(uint32_t a) { return g_base + a; }
void Put(uint32_t a, uint32_t v) {
  for (int i = 0; i < 4; ++i) Host(a)[i] = uint8_t(v >> (24 - 8 * i));
}

// The touched pages' bytes, in the order of g_touched.
struct Pages {
  std::vector<uint32_t> pages;
  std::vector<uint8_t> bytes;
};
Pages TakePages() {
  Pages p;
  p.pages = g_touched;
  p.bytes.resize(p.pages.size() * kPage);
  for (size_t i = 0; i < p.pages.size(); ++i) std::memcpy(p.bytes.data() + i * kPage, Host(p.pages[i] * kPage), kPage);
  return p;
}
// Memory as `p` had it: its pages' bytes, and every page touched since as it was first committed.
void PutPages(const Pages& p) {
  for (size_t i = 0; i < p.pages.size(); ++i) std::memcpy(Host(p.pages[i] * kPage), p.bytes.data() + i * kPage, kPage);
  for (size_t i = p.pages.size(); i < g_touched.size(); ++i) InitialPage(g_touched[i], Host(g_touched[i] * kPage));
}
// The page `page` as `p` holds it (a page it does not hold: as first committed) into `to`.
void PageOf(const Pages& p, uint32_t page, uint8_t* to) {
  for (size_t i = 0; i < p.pages.size(); ++i) {
    if (p.pages[i] == page) {
      std::memcpy(to, p.bytes.data() + i * kPage, kPage);
      return;
    }
  }
  InitialPage(page, to);
}

// ---------------------------------------------------------------------------------------------------------------
// The rows.

uint32_t g_device = 0x40010000u;
constexpr uint32_t kScratch = 0x40100000u, kStack = 0x40200000u, kThread = 0x40400000u;
constexpr uint32_t kOwnFrame = 0x4000;  // below r1: the callee's own frame, not compared

uint64_t g_declined = 0;

// Each row has kRowSeconds of the process's CPU time for its check and its timing; past it the run stops with exit code
// 4, from the row's loops or, for a call that does not return, from a watchdog thread.
constexpr int kRowSeconds = 60;
std::atomic<const char*> g_row_name{""};
std::atomic<int64_t> g_row_deadline{INT64_MAX / 2};
// The process's CPU time, in 100 ns: a suspended process spends none.
constexpr int64_t kSecond = 10000000;
int64_t Now() {
  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  const auto ticks = [](const FILETIME& t) { return int64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime; };
  return ticks(kernel) + ticks(user);
}
[[noreturn]] void RowOverTime(const char* where) {
  std::fprintf(stderr, "host_d3d_limit_bench: %s: over %d s of CPU time (%s), stopped\n", g_row_name.load(), kRowSeconds, where);
  std::printf("\nhost_d3d_limit_bench: %s: over %d s of CPU time (%s), stopped\n", g_row_name.load(), kRowSeconds, where);
  std::_Exit(4);
}
void StartRow(const char* name) {
  g_row_name = name;
  g_row_deadline = Now() + kRowSeconds * kSecond;
}
void WithinRow(const char* where) {
  if (Now() >= g_row_deadline.load()) RowOverTime(where);
}
void StartWatchdog() {
  std::thread([] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      if (Now() - 5 * kSecond >= g_row_deadline.load()) RowOverTime("a call that does not return");
    }
  }).detach();
}
void Declined(PPCContext&, uint8_t*) { ++g_declined; }
// The binding's path; a kind that is not bound (kTitleCode) has its native timed on its own, as the binding ran it.
template <class Kind>
NOINLINE void Bound(PPCContext& ctx, uint8_t* base) {
  if constexpr (hx::RunsTitleCode<Kind>()) {
    if (hx::g_mode == hx::Mode::kNative && Kind::Native(hx::g_memory, ctx)) [[likely]] return;
    Declined(ctx, base);
  } else {
    hx::D3dState<Kind>(ctx, base, &Declined);
  }
}
NOINLINE void Bare(PPCContext&, uint8_t*) { asm volatile(""); }

template <const any360::xdk::D3dField& F>
NOINLINE void WorkField(PPCContext& ctx, uint8_t* base) {
  using Op = any360::xdk::D3dField::Op;
  namespace dt = any360::xdk::detail;
  const D3dLayout& l = hx::g_d3d_layout;
  uint8_t* d = base + ctx.r3.u32;
  if constexpr (F.op == Op::kSet) {
    uint8_t* w = d + l.*F.field + F.offset;
    dt::Set32(w, (dt::At32(w) & F.keep) | (std::rotl(ctx.r4.u32, int(F.rotate)) & F.take));
    dt::MarkDirty<F.Dirty()>(d, l);
  } else if constexpr (F.op == Op::kSetByte) {
    d[l.*F.field + F.offset] = uint8_t(ctx.r4.u64);
    dt::MarkDirty<F.Dirty()>(d, l);
  } else if constexpr (F.op == Op::kStageSet || F.op == Op::kStageBorder) {
    const uint32_t stage = ctx.r4.u32;
    uint8_t* w = d + l.*F.field + 24 * stage + F.offset;
    if constexpr (F.op == Op::kStageSet)
      dt::Set32(w, (dt::At32(w) & F.keep) | (std::rotl(ctx.r5.u32, int(F.rotate)) & F.take));
    else
      dt::Set32(w, (dt::At32(w) & F.keep) | (ctx.r5.u32 != 0 ? 1u : 0u));
    dt::MarkStageDirty(d, l, stage);
  } else if constexpr (F.op == Op::kGet) {
    ctx.r3.u64 = (dt::At32(d + l.*F.field + F.offset) >> F.rotate) & F.take;
  } else if constexpr (F.op == Op::kStageByte) {
    ctx.r3.u64 = d[l.*F.field + ctx.r4.u32];
  } else {
    const uint32_t w = dt::At32(d + l.*F.field + 24 * ctx.r4.u32 + F.offset);
    if constexpr (F.op == Op::kStageGet) ctx.r3.u64 = (w >> F.rotate) & F.take;
    else ctx.r3.u64 = (w & F.take) ? ~uint64_t(0) : 0;
  }
}
template <class Kind>
struct WorkOf {
  static constexpr Hook kHook = nullptr;
};
template <const any360::xdk::D3dField& F>
struct WorkOf<xs::Field<F>> {
  static constexpr Hook kHook = &WorkField<F>;
};
// An empty function of the models' signature: the title's side's call floor.
NOINLINE void BareModel(any360::xdk::ppc_model::Ctx&, const any360::xdk::Memory&) { asm volatile(""); }

constexpr uint32_t kThreadNumber = 0x1234;  // the current thread's, at the thread block's +332
#include "d3d_call_cases.inc"
#include "d3d_role_cases.inc"
#undef ANY360_CPU_CHECK_GLOBAL_LOCK
#undef ANY360_CPU_ENTER_GLOBAL_LOCK
#undef ANY360_CPU_LEAVE_GLOBAL_LOCK
#define ANY360_CPU_CHECK_GLOBAL_LOCK() uint64_t(0)
#define ANY360_CPU_ENTER_GLOBAL_LOCK() (void)0
#define ANY360_CPU_LEAVE_GLOBAL_LOCK() (void)0
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) CallStandIn(ctx)
}  // namespace
#include "d3d_call_models.h"
#undef ANY360_PPC_MODEL_EXTERNAL
#undef ANY360_CPU_MM_STORE32
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) RoleStandIn(ctx, RoleOf(address))
#define ANY360_CPU_MM_STORE32(base, address, value) RingKick(address, value)
#include "d3d_role_models.h"
namespace {

struct Row {
  const char* name;
  uint32_t address;
  Hook hook;
  void (*setup)(d3d::CallSetup&, PPCContext&);
  bool keeps_r3;
  Model model;
  Hook work;
  bool bound;
  hx::D3dStateWrites writes;
  bool must_call = false;
  StandIn stand_in = StandIn::kRoom;
  void (*normalize)(d3d::CallSetup&, PPCContext&) = nullptr;
  // A row with roles': its paths' names, what its proof leaves out, the field the control run moves.
  const char* const* paths = nullptr;
  uint32_t path_count = 0;
  const char* but = nullptr;
  uint32_t D3dLayout::* moved = nullptr;
};
#define ANY360_STRIP(...) __VA_ARGS__
#define ROW(name, address, kind, inputs)                                                                           \
  Row{name, 0x##address##u, &Bound<ANY360_STRIP kind>, &d3d::State<ANY360_STRIP kind, ANY360_STRIP inputs>::Setup, \
      hx::KeepsR3<ANY360_STRIP kind>(), &ANY360_D3D_REF(address), WorkOf<ANY360_STRIP kind>::kHook,  \
      !hx::RunsTitleCode<ANY360_STRIP kind>(), &ANY360_STRIP kind::Writes},
#define CALL_ROW(name, address, kind, calls)                                                                       \
  Row{name, 0x##address##u, &ANY360_STRIP kind::Hook, &ANY360_STRIP kind::Setup, ANY360_STRIP kind::kKeepsR3,      \
      &ANY360_D3D_CALL_REF(address), nullptr, true, ANY360_STRIP kind::kWrites,                                      \
      ANY360_STRIP kind::kMustCall, ANY360_STRIP kind::kStandIn, ANY360_STRIP kind::kNormalize},
#define ROLE_ROW(name, address, kind, space)                                                                       \
  Row{name, 0x##address##u, &ANY360_STRIP kind::Hook, &ANY360_STRIP kind::Setup, ANY360_STRIP kind::kKeepsR3,      \
      &any360::xdk::reference::space::sub_##address, nullptr, true, ANY360_STRIP kind::kWrites,                      \
      ANY360_STRIP kind::kMustCall, StandIn::kRoom, nullptr, ANY360_STRIP kind::kPaths,                              \
      uint32_t(std::size(ANY360_STRIP kind::kPaths)), ANY360_STRIP kind::kBut, ANY360_STRIP kind::kMoved},
const Row kRows[] = {
#ifdef ANY360_D3D_REF_ROWS
#include ANY360_D3D_REF_ROWS
#else
#include "d3d_limit_rows.inc"
#endif
#include ANY360_D3D_CALL_ROWS
#include ANY360_D3D_ROLE_ROWS
};
#undef ROW

// The words of the title's layout the last call's inputs used and the layout lacks.
d3d::MissingFields g_missing;
// A call's start: the device (random words, an eighth 0, a quarter small, none pointing into it), the scratch and
// the stack random, the thread block at r13, then the self-test's inputs.
PPCContext Build(const Row& row, std::mt19937_64& rng) {
  ForgetPages();
  const uint32_t device_bytes = std::max<uint32_t>(hx::g_d3d_layout.device_bytes, d3d::kDeviceBytes);
  for (uint32_t a = g_device; a < g_device + device_bytes; a += 4) {
    uint32_t v = uint32_t(rng());
    if (v >= g_device && v < g_device + device_bytes + 0x100000u) v ^= 0x80000000u;
    const uint32_t kind = uint32_t(rng() % 8);
    Put(a, kind == 0 ? 0 : kind < 3 ? uint32_t(rng() % 256) : v);
  }
  for (uint32_t a = kScratch; a < kScratch + d3d::kScratchBytes; a += 4) Put(a, uint32_t(rng()));
  for (uint32_t a = kStack - kOwnFrame; a < kStack + 0x1000; a += 4) Put(a, uint32_t(rng()));
  Put(kThread + 256, kThread + 0x400), Put(kThread + 0x400 + 332, kThreadNumber);
  PPCContext ctx{};
  ctx.r1.u64 = kStack, ctx.r13.u64 = kThread;
  ctx.fpscr.csr = 0x1F80;
  d3d::CallSetup s;
  s.base = g_base, s.device = g_device, s.scratch = kScratch, s.stack = kStack, s.rng = &rng;
  row.setup(s, ctx);
  g_missing = s.missing;
  ctx.r1.u64 = kStack;
  return ctx;
}

any360::xdk::ppc_model::Ctx ModelContext(const PPCContext& c) {
  any360::xdk::ppc_model::Ctx m;
#define ANY360_COPY(n) m.r##n.u64 = c.r##n.u64, m.f##n.u64 = c.f##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_COPY)
#undef ANY360_COPY
  return m;
}

int g_failures = 0;

// The functions whose rows must be proven.
bool MustBeProven([[maybe_unused]] uint32_t address) {
#ifdef ANY360_D3D_REF_PROVE
  for (uint32_t a : {ANY360_D3D_REF_PROVE})
    if (a == address) return true;
#endif
  return false;
}

// The functions whose bind runs the title's code (d3d_title_rows.json's title_code).
bool MustRunTitleCode([[maybe_unused]] uint32_t address) {
#ifdef ANY360_D3D_REF_TITLE_CODE
  for (uint32_t a : {ANY360_D3D_REF_TITLE_CODE})
    if (a == address) return true;
#endif
  return false;
}

struct Checked {
  uint32_t calls = 0, declined = 0, escaped = 0, different = 0, quieted = 0;
  uint32_t notes = 0;  // the calls into stand-ins both sides made alike
  uint64_t alloc_bytes = 0, alloc_count = 0;
  std::array<uint32_t, 32> paths{};  // the compared calls that took each path of a row with roles
  std::string missing;  // the fields the inputs use and the title's layout lacks: the row is not run
};

uint32_t g_packets_r1 = kStack - kOwnFrame;
// The packets function under the viewport and scissor, the title's code's and the native's. Checked: the title's own on
// both sides; its frame is below the r1 it gets (g_packets_r1). Its model takes the models' context, so the native's side
// has its registers copied into one, which the title's side does not. Timed: the same stand-in on both sides, which
// leaves the volatile registers as garbage and costs no copy; ANY360_BENCH_PACKETS=title times the title's own instead.
bool g_packets_stand_in = false;
template <class Context>
void PacketsStandIn(Context& ctx) {
  for (auto* r : {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12})
    r->u64 = 0xBAD0BAD0BAD0BAD0ull;
}
NOINLINE void ModelScissorPackets(any360::xdk::ppc_model::Ctx& ctx, [[maybe_unused]] const any360::xdk::Memory& base) {
  if (g_packets_stand_in) return PacketsStandIn(ctx);
#ifdef ANY360_D3D_REF_SCISSOR_PACKETS
  ANY360_D3D_REF_SCISSOR_PACKETS(ctx, base);
#endif
}
#ifdef ANY360_D3D_REF_SCISSOR_PACKETS
NOINLINE void NativeScissorPackets(PPCContext& ctx, uint8_t*) {
  if (g_packets_stand_in) return PacketsStandIn(ctx);
  g_packets_r1 = ctx.r1.u32;
  any360::xdk::ppc_model::Ctx own = ModelContext(ctx);
  ANY360_D3D_REF_SCISSOR_PACKETS(own, hx::g_memory);
}
#endif
// That copy alone, timed.
NOINLINE void CopyRegisters(PPCContext& ctx, uint8_t*) {
  any360::xdk::ppc_model::Ctx own = ModelContext(ctx);
  asm volatile("" : : "r"(&own) : "memory");
}

// A register holding a signaling NaN, as a single (its low word) or a double. The models (their registers in memory)
// quiet one their code passes through a float register; the title's code keeps it, as lfs and stfs do.
bool SignalingNan(const PPCContext& c) {
  for (uint64_t v : {c.r4.u64, c.r5.u64, c.r6.u64, c.r7.u64, c.r8.u64, c.r9.u64, c.r10.u64}) {
    const uint32_t s = uint32_t(v);
    if ((s & 0x7FC00000u) == 0x7F800000u && (s & 0x003FFFFFu)) return true;
    if ((v & 0x7FF8000000000000ull) == 0x7FF0000000000000ull && (v & 0x0007FFFFFFFFFFFFull)) return true;
  }
  return false;
}

// Both sides from the same memory on 256 calls: every byte but the callee's own frame, and r3 if returned. A
// difference on a call with a signaling NaN in its registers is counted apart (SignalingNan), not as a failure.
Checked Check(const Row& row, bool control = false) {
  Checked c;
  const D3dLayout known = hx::g_d3d_layout;
  D3dLayout moved = known;
  if (control) moved.*row.moved += 8;
  g_stand_in = row.stand_in;
  g_noting = true;
  d3d::CallSetup s;
  s.base = g_base, s.device = g_device, s.scratch = kScratch, s.stack = kStack;
  std::mt19937_64 rng(0xD3D00000u ^ row.address);
  for (uint32_t i = 0; i < 256; ++i) {
    WithinRow("check");
    const PPCContext call = Build(row, rng);
    if (g_missing.Any()) {
      c = {};
      c.missing = g_missing.Names();
      break;
    }
    const uint32_t paths = g_paths;
    const Pages start = TakePages();
    any360::xdk::ppc_model::Ctx own = ModelContext(call);
    g_escaped = false;
    _mm_setcsr(call.fpscr.csr);
    g_notes.clear();
    row.model(own, hx::g_memory);
    const std::vector<CallNote> own_notes = g_notes;
    if (row.normalize) {
      PPCContext left{};
      row.normalize(s, left);
    }
    const Pages own_end = TakePages();
    PutPages(start);
    if (g_escaped) {
      ++c.escaped;
      continue;
    }
    PPCContext mine = call;
    const uint64_t declined = g_declined;
    _mm_setcsr(call.fpscr.csr);
    g_notes.clear();
    g_notes.reserve(64);
    if (control) hx::UseD3dLayout(moved);
    const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
    row.hook(mine, g_base);
    const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
    if (control) hx::UseD3dLayout(known);
    ++c.calls;
    if (g_declined != declined) {
      ++c.declined;
      PutPages(start);
      continue;
    }
    c.alloc_bytes += spent.bytes, c.alloc_count += spent.count;
    if (row.normalize) row.normalize(s, mine);
    const Pages mine_end = TakePages();
    PutPages(start);
    bool same = (!row.keeps_r3 || own.r3.u64 == mine.r3.u64) && own_notes == g_notes && mine.r1.u64 == call.r1.u64;
    c.notes += uint32_t(g_notes.size());
    for (uint32_t k = 0; k < row.path_count; ++k) c.paths[k] += paths >> k & 1;
    uint32_t where = 0;
    static uint8_t a[kPage], b[kPage];
    for (uint32_t page : g_touched) {
      PageOf(own_end, page, a), PageOf(mine_end, page, b);
      for (uint32_t k = 0; same && k < kPage; ++k) {
        const uint32_t at = page * kPage + k;
        if (at >= kStack - kOwnFrame && at < kStack) continue;
        if (a[k] != b[k]) same = false, where = at;
      }
      if (!same) break;
    }
    if (!same && SignalingNan(call)) {
      ++c.quieted;
    } else if (!same && control) {
      ++c.different;
    } else if (!same) {
      if (c.different++ == 0)
        std::printf("DIFFERENT: %s call %u at %08X (r3 %llX/%llX; r4 %llX r5 %llX)\n", row.name, i, where,
                    (unsigned long long)own.r3.u64, (unsigned long long)mine.r3.u64,
                    (unsigned long long)call.r4.u64, (unsigned long long)call.r5.u64);
      ++g_failures;
    }
  }
  g_noting = false;
  return c;
}

// What a call left: its memory, r3 and whether the native took it.
struct Left {
  Pages pages;
  uint64_t r3 = 0;
  bool declined = false;
};
Left RunLeft(const Row& row, const PPCContext& call, const Pages& start) {
  PPCContext mine = call;
  const uint64_t declined = g_declined;
  _mm_setcsr(call.fpscr.csr);
  row.hook(mine, g_base);
  Left left{TakePages(), mine.r3.u64, g_declined != declined};
  PutPages(start);
  return left;
}
bool SamePages(const Pages& x, const Pages& y) {
  static uint8_t a[kPage], b[kPage];
  for (uint32_t page : g_touched) {
    PageOf(x, page, a), PageOf(y, page, b);
    if (std::memcmp(a, b, kPage)) return false;
  }
  return true;
}

// The layout's unread fields: each word of the layout made unread (0xFFFFFFFF) in turn, the native declines with no
// byte written, or never needed it and leaves what it leaves with the word read; the same with the title's layout as
// a d3d_layout.h made before the dirty groups gives it (TakeD3dLayout). And the ranges the native says it
// writes (Writes, what the verify mode puts back) hold every byte it changed.
struct Unread {
  uint32_t calls = 0, needed = 0, wrong = 0, unlisted = 0;
};
Unread CheckUnread(const Row& row) {
  Unread u;
  if (!row.bound) return u;
  std::mt19937_64 rng(0x0F1E0000u ^ row.address);
  const D3dLayout known = hx::g_d3d_layout;
  constexpr size_t kWords = sizeof(D3dLayout) / 4;
  std::vector<uint8_t> needed(kWords), reported(kWords);
  for (int tries = 0; tries < 64 && u.calls < 12; ++tries) {
    WithinRow("unread fields");
    const PPCContext call = Build(row, rng);
    const Pages start = TakePages();
    std::vector<any360::xdk::Range> ranges;
    PPCContext listed = call;
    const bool lists = row.writes && row.writes(listed, ranges);
    PutPages(start);
    g_packets_r1 = kStack - kOwnFrame;
    const Left whole = RunLeft(row, call, start);
    if (whole.declined) continue;
    ++u.calls;
    if (lists) {
      static uint8_t a[kPage], b[kPage];
      for (uint32_t page : g_touched) {
        PageOf(start, page, a), PageOf(whole.pages, page, b);
        for (uint32_t k = 0; k < kPage; ++k) {
          if (a[k] == b[k]) continue;
          const uint32_t at = page * kPage + k;
          bool in = false;
          for (const auto& r : ranges) in |= at - r.at < r.size;
          in |= at >= kStack - kOwnFrame && at < g_packets_r1;  // the title's packets function's own frame
          if (in) continue;
          if (u.unlisted++ == 0) std::printf("NOT LISTED: %s writes %08X (device + %d)\n", row.name, at, int(at - g_device));
          break;
        }
      }
    }
    constexpr size_t kVariant = offsetof(D3dLayout, variant) / 4, kGroups = offsetof(D3dLayout, dirty_word) / 4;
    for (size_t w = 0; w < kWords; ++w) {
      if (w == kVariant) continue;
      D3dLayout one = known;
      uint32_t value;
      std::memcpy(&value, reinterpret_cast<uint8_t*>(&one) + 4 * w, 4);
      if (value == any360::xdk::kD3dUnread) continue;
      value = any360::xdk::kD3dUnread;
      std::memcpy(reinterpret_cast<uint8_t*>(&one) + 4 * w, &value, 4);
      one.variant |= any360::xdk::kD3dVariantFields;
      const bool dirty_word = one.state_dirty == any360::xdk::kD3dUnread || one.fetch_dirty == any360::xdk::kD3dUnread ||
                              one.constant_dirty == any360::xdk::kD3dUnread;
      if (w - kGroups < 2 * any360::xdk::kD3dDirtyGroupCount || dirty_word) one.variant |= any360::xdk::kD3dVariantDirty;
      for (const auto bits : any360::xdk::kD3dFlagBits)
        if (one.*bits == any360::xdk::kD3dUnread)
          one.variant |= any360::xdk::kD3dVariantBits | any360::xdk::kD3dVariantBitsMoved;
      hx::UseD3dLayout(one);
      const Left left = RunLeft(row, call, start);
      hx::UseD3dLayout(known);
      const bool outside = TakeOutside();
      needed[w] |= left.declined;
      const bool right = !outside && (left.declined ? SamePages(left.pages, start)
                                                    : SamePages(left.pages, whole.pages) &&
                                                          (!row.keeps_r3 || left.r3 == whole.r3));
      if (!right && !std::exchange(reported[w], uint8_t(1))) {
        d3d::MissingFields field;
        field.words.set(w);
        std::printf("UNREAD FIELD: %s with the layout's %s unread: %s\n", row.name, field.Names().c_str(),
                    outside         ? "guest memory left at device + 0xFFFFFFFF"
                    : left.declined ? "declined after a write"
                                    : "taken, with another result");
      }
      u.wrong += !right;
    }
    D3dLayout old = known;
    const D3dLayout reference;
    old.variant = 0;
    std::copy(std::begin(reference.dirty_word), std::end(reference.dirty_word), std::begin(old.dirty_word));
    std::copy(std::begin(reference.dirty_top), std::end(reference.dirty_top), std::begin(old.dirty_top));
    if (!std::memcmp(&old, &reference, sizeof old)) continue;
    hx::TakeD3dLayout(old);
    const Left left = RunLeft(row, call, start);
    hx::TakeD3dLayout(known);
    const bool right = left.declined ? SamePages(left.pages, start)
                                     : SamePages(left.pages, whole.pages) && (!row.keeps_r3 || left.r3 == whole.r3);
    if (!right && u.wrong++ < 3) std::printf("OLD LAYOUT: %s neither declines nor gives the same result\n", row.name);
  }
  for (uint8_t n : needed) u.needed += n;
  g_failures += (u.wrong != 0) + (u.unlisted != 0);
  return u;
}

// Four threads on the same resources, two in the title's code and two in the native, started together: every count as
// many times changed as it was asked, and each resource whose count they bring to 0 destroyed once.
constexpr int kThreads = 4;
template <class Call>
void OnThreads(const Row& row, Call&& call) {
  std::atomic<int> ready{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      ready.fetch_add(1);
      while (ready.load() < kThreads) _mm_pause();
      PPCContext mine{};
      mine.r13.u64 = kThread;
      any360::xdk::ppc_model::Ctx own = ModelContext(mine);
      call([&](uint32_t resource) {
        const uint32_t r1 = kStack - 0x800 * uint32_t(t);
        if (t & 1) {
          mine.r1.u64 = r1, mine.r3.u64 = resource;
          row.hook(mine, g_base);
        } else {
          own.r1.u64 = r1, own.r3.u64 = resource;
          row.model(own, hx::g_memory);
        }
      });
    });
  }
  for (std::thread& t : threads) t.join();
}
bool CheckThreads(const Row& row) {
  const bool add = row.hook == &RefCounts<false>::Hook, release = row.hook == &RefCounts<true>::Hook;
  const bool unlock = row.hook == &Unlock::Hook || row.hook == &ResourceUnlock::Hook;
  if (!add && !release && !unlock) return true;
  std::mt19937_64 rng(0x7EAD0000u ^ row.address);
  Build(row, rng);
  const auto word = [](uint32_t a) {
    const uint8_t* p = Host(a);
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  };
  g_in_threads = true;
  bool right = true;
  // Eight resources, each called 25,000 times a thread.
  constexpr uint32_t kFew = 8, kTimes = 25000, kStart = 1u << 20;
  for (uint32_t i = 0; i < kFew; ++i) {
    const uint32_t r = kScratch + kSharedBytes * i;
    Put(r, unlock ? 0x00200F01u : 1), Put(r + 4, kStart), Put(r + 20, 0x00010003u), Put(r + 24, kScratch + 0x10000);
  }
  OnThreads(row, [&](auto&& one) {
    for (uint32_t n = 0; n < kFew * kTimes; ++n) one(kScratch + kSharedBytes * (n % kFew));
  });
  for (uint32_t i = 0; i < kFew; ++i) {
    const uint32_t r = kScratch + kSharedBytes * i, done = kThreads * kTimes;
    if (unlock) right &= word(r) == 0x00200F01u - 0x100u * done && word(r + 20) == 0xFFFF0000u;
    else right &= word(r) == 1 && word(r + 4) == (add ? kStart + done : kStart - done);
  }
  if (release) {
    for (uint32_t i = 0; i < kSharedResources; ++i) {
      Put(kScratch + kSharedBytes * i, 1), Put(kScratch + kSharedBytes * i + 4, kThreads);
      g_destroyed[i] = 0;
    }
    OnThreads(row, [&](auto&& one) {
      for (uint32_t i = 0; i < kSharedResources; ++i) one(kScratch + kSharedBytes * i);
    });
    for (uint32_t i = 0; i < kSharedResources; ++i)
      right &= g_destroyed[i] == 1 && word(kScratch + kSharedBytes * i + 4) == 0;
  }
  g_in_threads = false;
  g_failures += !right;
  std::printf("%-44s          %d threads, the title's code and the native on the same resources: %s\n", "", kThreads,
              right ? "every count right" : "WRONG COUNT");
  return right;
}

// ---------------------------------------------------------------------------------------------------------------
// Timing.

// The timed calls come in rounds: up to 64 inputs called one after the other, then, off the clock, every byte the round
// changed put back. So each round is the same calls on the same memory, for both sides: nothing fills (the release list,
// the command buffer) or runs down (a reference count) over the 2^20 calls of a run. A run goes through kStarts rounds of
// different inputs, each on its own device state, for an equal share of its calls.
constexpr uint32_t kInputs = 64, kStarts = 4, kCalls = 1u << 20;
// A call's argument registers (r1, r3-r10), put back before each timed call: the same bytes for both sides; f1-f6 too
// for a row that takes them.
struct Arguments {
  uint64_t r1, r3, r4, r5, r6, r7, r8, r9, r10;
  double f1, f2, f3, f4, f5, f6;
};
Arguments ArgumentsOf(const PPCContext& c) {
  return {c.r1.u64, c.r3.u64, c.r4.u64, c.r5.u64, c.r6.u64, c.r7.u64, c.r8.u64, c.r9.u64, c.r10.u64,
          c.f1.f64, c.f2.f64, c.f3.f64, c.f4.f64, c.f5.f64, c.f6.f64};
}
struct Changed {
  uint32_t at;
  std::vector<uint8_t> bytes;  // as the round finds them
};
struct Round {
  Pages start;
  std::vector<PPCContext> calls;
  std::vector<Arguments> arguments;
  std::vector<Changed> changed;
};
template <bool kFloats, class Context, class Call>
NOINLINE void RunCalls(Context& ctx, const std::vector<Arguments>& calls, Call&& call) {
  for (const Arguments& a : calls) {
    ctx.r1.u64 = a.r1, ctx.r3.u64 = a.r3, ctx.r4.u64 = a.r4, ctx.r5.u64 = a.r5, ctx.r6.u64 = a.r6;
    ctx.r7.u64 = a.r7, ctx.r8.u64 = a.r8, ctx.r9.u64 = a.r9, ctx.r10.u64 = a.r10;
    if constexpr (kFloats) {
      ctx.f1.f64 = a.f1, ctx.f2.f64 = a.f2, ctx.f3.f64 = a.f3;
      ctx.f4.f64 = a.f4, ctx.f5.f64 = a.f5, ctx.f6.f64 = a.f6;
    }
    call(ctx);
  }
}
double g_tick_ns = 0;
uint64_t Tick() {
  _mm_lfence();
  const uint64_t t = __rdtsc();
  _mm_lfence();
  return t;
}
void MeasureTick() {
  const auto start = std::chrono::steady_clock::now();
  const uint64_t from = Tick();
  while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(100)) _mm_pause();
  const uint64_t ticks = Tick() - from;
  g_tick_ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / double(ticks);
}
// A run of kCalls calls: the mean time of one, in ns. `context` makes a side's registers from a round's first call.
template <class MakeContext, class Call>
double RunRounds(const std::vector<Round>& rounds, bool floats, MakeContext&& context, Call&& call) {
  double ns = 0;
  for (const Round& round : rounds) {
    PutPages(round.start);
    auto ctx = context(round.calls[0]);
    const uint32_t times = uint32_t(kCalls / rounds.size() / round.calls.size()) + 1;
    uint64_t ticks = 0;
    for (uint32_t i = 0; i < times; ++i) {
      for (const Changed& c : round.changed) std::memcpy(Host(c.at), c.bytes.data(), c.bytes.size());
      const uint64_t from = Tick();
      if (floats) RunCalls<true>(ctx, round.arguments, call);
      else RunCalls<false>(ctx, round.arguments, call);
      ticks += Tick() - from;
    }
    ns += double(ticks) * g_tick_ns / double(times) / double(round.calls.size());
  }
  return ns / double(rounds.size());
}
double RunHook(Hook hook, const std::vector<Round>& rounds, bool floats) {
  return RunRounds(rounds, floats, [](const PPCContext& c) { return c; }, [hook](PPCContext& ctx) { hook(ctx, g_base); });
}
double RunModel(Model model, const std::vector<Round>& rounds, bool floats) {
  return RunRounds(rounds, floats, &ModelContext,
                   [model](any360::xdk::ppc_model::Ctx& ctx) { model(ctx, hx::g_memory); });
}

struct Stats {
  double median, mean, fastest;
};
Stats Of(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  double sum = 0;
  for (double x : v) sum += x;
  return {v.size() % 2 ? v[v.size() / 2] : (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2, sum / v.size(), v.front()};
}

struct Timed {
  bool ok = false;
  Stats title{}, native{}, floor{}, work{}, model_floor{};
  uint64_t declined = 0, calls = 0;
  uint32_t inputs = 0;
  bool escaped = false, moved = false;  // the title's side past its modelled code; memory a round's end did not put back
  any360::sys::AllocCounts spent{};
};

bool Escapes(const Row& row, any360::xdk::ppc_model::Ctx& own) {
  g_escaped = false;
  row.model(own, hx::g_memory);
  return std::exchange(g_escaped, false);
}
bool Declines(const Row& row, PPCContext& mine) {
  const uint64_t declined = g_declined;
  row.hook(mine, g_base);
  return g_declined != declined;
}
// The bytes that differ from `start` now, into `changed` (at start's bytes; ones 32 bytes apart or less as one).
void AddChanged(const Pages& start, std::vector<uint8_t>& mark) {
  mark.resize(start.bytes.size());
  for (size_t i = 0; i < start.pages.size(); ++i) {
    const uint8_t* now = Host(start.pages[i] * kPage);
    const uint8_t* then = start.bytes.data() + i * kPage;
    if (!std::memcmp(now, then, kPage)) continue;
    for (uint32_t b = 0; b < kPage; ++b) mark[i * kPage + b] |= now[b] != then[b];
  }
}
std::vector<Changed> ChangedOf(const Pages& start, const std::vector<uint8_t>& mark) {
  std::vector<Changed> out;
  for (size_t i = 0; i < start.pages.size(); ++i) {
    const uint32_t page = start.pages[i] * kPage;
    const uint8_t* then = start.bytes.data() + i * kPage;
    const uint8_t* m = mark.data() + i * kPage;
    for (uint32_t b = 0; b < kPage; ++b) {
      if (!m[b]) continue;
      uint32_t end = b + 1;
      for (uint32_t e = end; e < kPage && e <= end + 32; ++e)
        if (m[e]) end = e + 1;
      out.push_back({page + b, {then + b, then + end}});
      b = end;
    }
  }
  return out;
}

// A round on the memory `base`: inputs set up one after the other, those either side would not run whole left out, then
// the ones that do not hold when the round's calls follow each other left out too. The native first: where the title's
// code would leave what is modelled, or not return, it declines.
bool MakeRound(const Row& row, const Pages& base, std::mt19937_64& rng, Round& round) {
  d3d::CallSetup s;
  s.base = g_base, s.device = g_device, s.scratch = kScratch, s.stack = kStack, s.rng = &rng;
  PutPages(base);
  for (int tries = 0; tries < 512 && round.calls.size() < kInputs; ++tries) {
    WithinRow("inputs");
    const Pages before = TakePages();
    PPCContext call{};
    call.r13.u64 = kThread;
    call.fpscr.csr = 0x1F80;
    row.setup(s, call);
    call.r1.u64 = kStack;
    const Pages ready = TakePages();
    PPCContext mine = call;
    bool taken = !Declines(row, mine);
    if (taken) {
      PutPages(ready);
      any360::xdk::ppc_model::Ctx own = ModelContext(call);
      taken = !Escapes(row, own);
    }
    PutPages(taken ? ready : before);
    if (taken) round.calls.push_back(call);
  }
  Pages start = TakePages();
  const auto arguments = [&](size_t i, auto& ctx) {
    std::vector<Arguments> one{ArgumentsOf(round.calls[i])};
    RunCalls<true>(ctx, one, [](auto&) {});
  };
  for (;;) {
    WithinRow("inputs");
    if (round.calls.empty()) return false;
    size_t bad = round.calls.size();
    PutPages(start);
    PPCContext mine = round.calls[0];
    for (size_t i = 0; i < bad; ++i) {
      arguments(i, mine);
      if (Declines(row, mine)) bad = i;
    }
    PutPages(start);
    any360::xdk::ppc_model::Ctx own = ModelContext(round.calls[0]);
    for (size_t i = 0; i < bad; ++i) {
      arguments(i, own);
      if (Escapes(row, own)) bad = i;
    }
    if (bad == round.calls.size()) break;
    round.calls.erase(round.calls.begin() + std::ptrdiff_t(bad));
  }
  for (const PPCContext& c : round.calls) round.arguments.push_back(ArgumentsOf(c));
  PutPages(start);
  round.start = TakePages();
  std::vector<uint8_t> mark;
  PPCContext mine = round.calls[0];
  any360::xdk::ppc_model::Ctx own = ModelContext(round.calls[0]);
  for (int pass = 0; pass < 2; ++pass) {
    PutPages(round.start);
    RunCalls<true>(mine, round.arguments, [&](PPCContext& ctx) { row.hook(ctx, g_base); });
    AddChanged(round.start, mark);
    PutPages(round.start);
    RunCalls<true>(own, round.arguments, [&](any360::xdk::ppc_model::Ctx& ctx) { row.model(ctx, hx::g_memory); });
    AddChanged(round.start, mark);
  }
  round.changed = ChangedOf(round.start, mark);
  return true;
}
// Whether a round leaves anything its restore does not put back (the callee's own frame apart).
bool Moves(const Round& round, size_t touched) {
  if (g_touched.size() != touched) return true;
  for (const Changed& c : round.changed) std::memcpy(Host(c.at), c.bytes.data(), c.bytes.size());
  for (size_t i = 0; i < round.start.pages.size(); ++i) {
    const uint32_t page = round.start.pages[i] * kPage;
    if (page >= kStack - kOwnFrame && page < kStack) continue;
    if (std::memcmp(Host(page), round.start.bytes.data() + i * kPage, kPage)) return true;
  }
  return false;
}

Timed Time(const Row& row, int runs) {
  Timed t;
  g_stand_in = row.stand_in;
  std::mt19937_64 rng(0x71AE0000u ^ row.address);
  Build(row, rng);
  const Pages base = TakePages();
  std::vector<Round> rounds;
  for (uint32_t k = 0; k < kStarts; ++k) {
    Round round;
    if (MakeRound(row, base, rng, round)) t.inputs += uint32_t(round.calls.size()), rounds.push_back(std::move(round));
  }
  if (rounds.empty()) return t;
  bool floats = false;
  for (const Round& r : rounds)
    for (const Arguments& a : r.arguments) floats |= std::memcmp(&a.f1, std::array<double, 6>{}.data(), 48) != 0;
  std::vector<double> title, native, floor, work, model_floor;
  const uint64_t declined = g_declined;
  const size_t touched = g_touched.size();
  g_escaped = false;
  for (int r = 0; r < runs; ++r) {
    WithinRow("timing");
    title.push_back(RunModel(row.model, rounds, floats));
    t.moved |= Moves(rounds.back(), touched);
    const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
    native.push_back(RunHook(row.hook, rounds, floats));
    const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
    t.spent.bytes += spent.bytes, t.spent.count += spent.count;
    t.moved |= Moves(rounds.back(), touched);
    floor.push_back(RunHook(&Bare, rounds, floats));
    model_floor.push_back(RunModel(&BareModel, rounds, floats));
    if (row.work) work.push_back(RunHook(row.work, rounds, floats));
  }
  t.calls = uint64_t(runs) * kCalls;
  t.declined = g_declined - declined;
  t.escaped = g_escaped;
  t.title = Of(title), t.native = Of(native), t.floor = Of(floor), t.model_floor = Of(model_floor);
  if (!work.empty()) t.work = Of(work);
  t.ok = true;
  return t;
}
// The registers' copy of NativeScissorPackets alone, over the call's floor.
// BlockUntilIdle with the segments left pending by the fence's stand-in: each side returns only once another thread has
// cleared the word, one segment at a time.
bool CheckUntilIdle(const Row& row) {
  if (row.hook != &UntilIdle::Hook) return true;
  std::mt19937_64 rng(0x1D1E0000u ^ row.address);
  bool waits[2] = {true, true};
  for (int i = 0; i < 16; ++i) {
    const bool native = i & 1;
    PPCContext call = Build(row, rng);
    any360::xdk::ppc_model::Ctx own = ModelContext(call);
    Put(g_plan.pending_at, 3);
    g_segments_stay = true, g_fence_waited = false;
    const uint64_t declined = g_declined;
    std::atomic<bool> cleared = false;
    std::thread gpu([&] {
      while (!g_fence_waited) _mm_pause();
      for (uint32_t left = 3; left-- > 0;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (left == 0) cleared = true;
        std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(Host(g_plan.pending_at)))
            .store(std::byteswap(left), std::memory_order_release);
      }
    });
    if (native) row.hook(call, g_base);
    else row.model(own, hx::g_memory);
    waits[native] = waits[native] && cleared && g_declined == declined;
    g_fence_waited = true;
    gpu.join();
    g_segments_stay = false;
    TakePages();
  }
  std::printf("%-44s          segments that end one by one: the title's code %s, the native %s\n", "",
              waits[0] ? "waits for the last" : "DOES NOT WAIT", waits[1] ? "waits for the last" : "DOES NOT WAIT");
  g_failures += !waits[0] + !waits[1];
  return waits[0] && waits[1];
}

double CopyNs() {
  Round round;
  round.calls.resize(kInputs);
  round.arguments.resize(kInputs);
  round.start = TakePages();
  const std::vector<Round> rounds{round};
  std::vector<double> copy, floor;
  for (int r = 0; r < 9; ++r)
    copy.push_back(RunHook(&CopyRegisters, rounds, false)), floor.push_back(RunHook(&Bare, rounds, false));
  return Of(copy).median - Of(floor).median;
}

// The rows with roles, each native given one field of the layout 8 bytes off: every one must differ.
int Control() {
  int seen = 0, missed = 0;
  for (const Row& row : kRows) {
    if (!row.moved) continue;
    StartRow(row.name);
    const Checked c = Check(row, true);
    if (!c.missing.empty()) continue;
    ++seen;
    missed += c.different == 0;
    std::printf("control %-44s %08X %u compared, %u different: %s\n", row.name, row.address, c.calls - c.declined, c.different,
                c.different ? "seen" : "NOT SEEN");
  }
  std::printf("host_d3d_limit_bench: %d wrong natives, %d not seen\n", seen, missed);
  return missed || !seen ? 1 : 0;
}

double CoreGhz() {
  double best = 0;
  for (int r = 0; r < 5; ++r) {
    uint64_t x = 0;
    constexpr int kLoops = 20000000;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kLoops; ++i) asm volatile("add $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0" : "+r"(x));
    best = std::max(best, 4.0 * kLoops / std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count());
  }
  return best;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: host_d3d_limit_bench <image.bin> [check | all | <part of a row's name>] [runs] "
                         "[device address, hex]\n");
    return 2;
  }
  {
    std::ifstream f(argv[1], std::ios::binary | std::ios::ate);
    if (!f) {
      std::fprintf(stderr, "host_d3d_limit_bench: cannot read %s\n", argv[1]);
      return 2;
    }
    g_image.resize(size_t(f.tellg()));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(g_image.data()), std::streamsize(g_image.size()));
  }
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string filter = argc > 2 && std::string(argv[2]) != "all" ? argv[2] : "";
  const bool check_only = filter == "check", control = filter == "control";
  const int runs = argc > 3 ? std::clamp(std::atoi(argv[3]), 1, 25) : 9;
  if (argc > 4) g_device = uint32_t(std::strtoul(argv[4], nullptr, 16)) & ~0xFFFu;
  if (!ReserveGuest()) return 2;
  StartWatchdog();
  hx::g_memory.base = g_base;
  hx::g_memory.physical_offset = 0;
  d3d::g_selftest_memory = hx::g_memory;
  hx::g_mode = hx::Mode::kNative;
  draw::g_runtime.destroy_resource = &NativeCall;
  xs::g_begin_vertices = &NativeCall, xs::g_vertex_copy = &NativeCall;
  SetRoles();
#ifdef ANY360_D3D_REF_SCISSOR_PACKETS
  xs::g_scissor_packets = &NativeScissorPackets;
#endif
#ifdef ANY360_D3D_REF_LAYOUT
  hx::SetD3dLayout(ANY360_D3D_REF_LAYOUT);
#else
  hx::TakeD3dLayout(D3dLayout{});
#endif

  if (control) return Control();
  std::printf("host_d3d_limit_bench: %s's D3D state natives through the binding (D3dState<Kind>) against its recompiled "
              "code (%s), %zu rows, device at %08X; core %.2f GHz (dependent adds); median of %d alternating runs "
              "of 2^20 calls, in rounds of up to 64\n",
              ANY360_D3D_REF_TITLE, ANY360_D3D_REF_TITLE, std::size(kRows), g_device, check_only ? 0.0 : CoreGhz(),
              runs);
  const char* packets = std::getenv("ANY360_BENCH_PACKETS");
  const bool title_packets = packets && std::string(packets) == "title";
  if (!check_only) {
    MeasureTick();
    std::printf("The viewport and scissor rows' packets function: %s; copying the registers for it takes %.3f ns\n\n",
                title_packets ? "the title's own, the registers copied for the native's side only" : "one stand-in on both sides",
                CopyNs());
  }
  if (!check_only)
    std::printf("| Case | Title (ns) | Any360 (ns) | Any360 allocated | Floor (ns) | Title mean / fastest | Any360 mean / "
                "fastest | Floor mean / fastest | Work (ns) | Work mean / fastest | Speed | Any360 / floor | Checked | Declined | "
                "Escaped | Different | Model floor (ns) | Bound |\n"
                "|---|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|\n");
  int proven = 0, unproven = 0;
  for (const Row& row : kRows) {
    if (!check_only && !filter.empty() && std::string(row.name).find(filter) == std::string::npos) continue;
    const auto row_start = std::chrono::steady_clock::now();
    StartRow(row.name);
    std::fprintf(stderr, "%s\n", row.name);
    const Checked c = Check(row);
    const bool threads_right = !check_only || CheckThreads(row);
    // The calls whose results were compared; none, or a function that never made the calls its row is for: not reached.
    const uint32_t compared = c.calls - c.declined - c.quieted;
    const bool reached = compared > 0 && (!row.must_call || c.notes > 0);
    const bool row_proven = row.bound && reached && c.different == 0 && threads_right;
    (row_proven ? proven : unproven) += 1;
    if (check_only && !row_proven && !c.different && MustBeProven(row.address)) ++g_failures;
    if (check_only && MustRunTitleCode(row.address) && (row.bound || !reached)) ++g_failures;
    const std::string said = std::string("proven") + (row.but ? " " : "") + (row.but ? row.but : "");
    if (check_only) {
      std::printf("%-44s %08X %3u calls, %3u declined, %3u past the model, %u different, %u with a signaling NaN the "
                  "model quieted, %llu B in %llu allocations: %s\n",
                  row.name, row.address, c.calls, c.declined, c.escaped, c.different, c.quieted,
                  (unsigned long long)c.alloc_bytes, (unsigned long long)c.alloc_count,
                  row_proven ? said.c_str() : !row.bound ? "not bound (the title's code runs)"
                             : c.different ? "DIFFERENT" : !threads_right ? "WRONG COUNT"
                             : c.missing.empty() ? "not reached" : ("not run, the title's layout lacks " + c.missing).c_str());
      std::printf("RESULT|%s|%08X|%s|%u|%u|%s\n", ANY360_D3D_REF_TITLE, row.address, row.name, compared, c.different,
                  row_proven ? said.c_str() : !row.bound ? "not bound" : c.different || !threads_right ? "different" : "not reached");
      if (!c.missing.empty()) continue;
      for (uint32_t k = 0; k < row.path_count; ++k) {
        std::printf("%-44s          path %-44s %3u calls%s\n", "", row.paths[k], c.paths[k], c.paths[k] ? "" : ": NEVER TAKEN");
        g_failures += c.paths[k] == 0;
      }
      CheckUntilIdle(row);
      const Unread u = CheckUnread(row);
      if (row.bound)
        std::printf("%-44s          unread fields: %u calls, %u words it declines without, %u wrong; writes not listed: %u\n",
                    "", u.calls, u.needed, u.wrong, u.unlisted);
      continue;
    }
    if (!c.missing.empty()) {
      std::printf("%s: not run, the title's layout lacks %s\n", row.name, c.missing.c_str());
      continue;
    }
    g_packets_stand_in = !title_packets;
    const Timed t = Time(row, runs);
    g_packets_stand_in = false;
    if (!t.ok || t.declined || t.escaped || t.moved) {
      std::printf("| %s | - | - | - | - | - | - | - | - | - | - | - | %u | %u%s | %u | %u |\n", row.name, c.calls,
                  c.declined,
                  !t.ok        ? " (no input both sides take: not timed)"
                  : t.declined ? " (timed calls declined: not timed)"
                  : t.escaped  ? " (timed calls past the modelled code: not timed)"
                               : " (a timed round left memory changed: not timed)",
                  c.escaped, c.different);
      continue;
    }
    char work[64] = "- | -";
    if (row.work) std::snprintf(work, sizeof work, "%.3f | %.3f / %.3f", t.work.median, t.work.mean, t.work.fastest);
    std::printf("| %s | %.3f | %.3f | %.2f B / %.4f | %.3f | %.3f / %.3f | %.3f / %.3f | %.3f / %.3f | %s | %.2fx | "
                "%.2f | %u | %u%s | %u | %u%s | %.3f | %s |\n",
                row.name, t.title.median, t.native.median, double(t.spent.bytes) / double(t.calls),
                double(t.spent.count) / double(t.calls), t.floor.median, t.title.mean, t.title.fastest, t.native.mean,
                t.native.fastest, t.floor.mean, t.floor.fastest, work, t.title.median / t.native.median,
                t.native.median / t.floor.median, c.calls, c.declined,
                t.inputs < kInputs * kStarts ? (" (" + std::to_string(t.inputs) + " inputs timed)").c_str() : "",
                c.escaped, c.different, c.quieted ? (" (+" + std::to_string(c.quieted) + " signaling NaN quieted by the model)").c_str() : "",
                t.model_floor.median, row.bound ? "yes" : "no (the title's code runs)");
    std::fprintf(stderr, "  %.1f s\n",
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - row_start).count());
  }
  std::printf("\nhost_d3d_limit_bench: %d rows proven (native calls taken, 0 different), %d not, %d failures\n", proven,
              unproven, g_failures);
  return g_failures ? 1 : 0;
}
