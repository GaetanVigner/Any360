// IDirect3DQuery9::GetData of the later runtime (the D3dLayout's query_status known) through its binding
// (D3dState<QueryGetData>, any360_xdk_unchecked on) against the title's own function, its recompiled code made into a
// model by tools/ppc_model.py into the build folder (Fable II's sub_8220BE78; its kick, sub_821E8D20, an external that
// counts). Both run through the binding's signature (PPCContext&, uint8_t* base), the title's on the model's context.
//  check: 20,000 random calls (every type, issued or not, in flight or done, this frame's or not, 0-4 blocks, past 30
//    now and then, unwritten blocks, the flags' bit, float depth on and off, data sizes): the 64-bit r3, the data and
//    the bytes around it, the query, the kicks, the same on both sides (a declined call: the native's side wrote
//    nothing, counted apart).
//  timing: the calls a title's poll loop makes, each a case: an occlusion query in flight (S_FALSE: what the poll
//    spins on), done with 1 and 4 blocks (16 bytes of data), an event query done, an extent query done, and a query
//    not issued. Title, Any360 and the floor (an empty function of the same signature) alternate, 2^20 calls a run;
//    printed: the median (mean, fastest), bytes and allocations a native call made. A case past 60 s of wall clock
//    stops the run with exit code 4; runs are capped at 25.
// Run: host_d3d_query_bench [check | all | <part of a case's name>] [runs]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include <immintrin.h>
#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "any360/host/d3d_cases.h"
#include "any360/sys/alloc_meter.h"

namespace {
bool g_escaped = false;
uint64_t g_title_kicks = 0;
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
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) (++g_title_kicks)
#include "d3d_query_model.h"

#if defined(__clang__) || defined(__GNUC__)
#define NOINLINE __attribute__((noinline))
#else
#define NOINLINE __declspec(noinline)
#endif

namespace {

namespace hx = any360::host::rexglue::xdk;
namespace xs = any360::host::rexglue::xdk::d3d_state;
namespace dt = any360::xdk::detail;
using Ctx = any360::xdk::ppc_model::Ctx;

// The title's runtime's layout (D3dLayout) for the fields GetData reads, and its frame.
any360::xdk::D3dLayout TitleLayout() {
  any360::xdk::D3dLayout l;
  l.query_status = 20, l.query_frame = 24, l.query_blocks = 28, l.query_block_count = 148, l.query_bytes = 152;
  l.gpu_done_frame = 10896, l.resource_fence = 10908, l.query_flags = 10941, l.query_now_mask = 2, l.depth_info = 10376;
  return l;
}
constexpr uint32_t kTitleFrame = 240;

// Guest memory: 4 GB reserved, the regions the calls use committed.
constexpr uint64_t kGuestBytes = 1ull << 32;
constexpr uint32_t kRegion = 0x40000000u, kRegionBytes = 0x00300000u;
constexpr uint32_t kDevice = 0x40010000u, kQuery = 0x40020000u, kDoneWord = 0x40030000u, kData = 0x40040000u;
constexpr uint32_t kStack = 0x40200000u, kOwnFrame = 0x1000;
constexpr uint32_t kPhysical = 0x00100000u, kBlocks = 8;
constexpr uint32_t kView = 0xC0000000u + kPhysical, kViewBytes = 0x1000 * kBlocks;
uint8_t* g_base = nullptr;

bool ReserveGuest() {
  g_base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kGuestBytes, MEM_RESERVE, PAGE_READWRITE));
  return g_base && VirtualAlloc(g_base + kRegion, kRegionBytes, MEM_COMMIT, PAGE_READWRITE) &&
         VirtualAlloc(g_base + kView, kViewBytes, MEM_COMMIT, PAGE_READWRITE);
}
uint8_t* Host(uint32_t a) { return g_base + a; }
void Put(uint32_t a, uint32_t v) { dt::Set32(Host(a), v); }
uint32_t Block(uint32_t k) { return kView + 0x1000 * k; }

uint64_t g_declined = 0, g_native_kicks = 0;
void Declined(PPCContext&, uint8_t*) { ++g_declined; }
void Kick(PPCContext&, uint8_t*) { ++g_native_kicks; }
NOINLINE void Bound(PPCContext& ctx, uint8_t* base) { hx::D3dState<xs::QueryGetData>(ctx, base, &Declined); }
NOINLINE void Bare(PPCContext&, uint8_t*) { asm volatile(""); }
NOINLINE void Title(Ctx& ctx) { any360::xdk::reference::d3d_query::sub_8220BE78(ctx, hx::g_memory); }

// One call's memory: the device's words GetData reads, the query, the blocks, the data.
struct Inputs {
  uint32_t type, status, now, done, stamp, flags, depth, count, size, data;
  uint32_t blocks[30];
  uint32_t words[kBlocks][16];
};
Inputs Random(std::mt19937_64& rng) {
  Inputs in{};
  const uint32_t pick = uint32_t(rng() % 16);
  in.type = pick < 3 ? 8 : pick < 9 ? 9 : pick < 14 ? 10 : uint32_t(rng() % 32);
  in.status = uint8_t(rng() % 8 ? (rng() | 0x40) : rng());
  in.now = rng() % 4 ? uint32_t(rng()) : uint32_t(rng() % 8);
  in.done = rng() % 8 ? in.now - uint32_t(rng() % 4) : uint32_t(rng());
  switch (rng() % 6) {
    case 0: in.stamp = 0; break;
    case 1: in.stamp = in.now; break;
    case 2: in.stamp = in.now - uint32_t(rng() % 4); break;
    default: in.stamp = uint32_t(rng()); break;
  }
  in.flags = uint8_t(rng() % 4 ? rng() & ~2u : rng());
  in.depth = uint8_t(rng());
  in.count = rng() % 12 ? uint32_t(rng() % 5) : 31 + uint32_t(rng() % 4);
  for (uint32_t& b : in.blocks) b = kPhysical + 0x1000 * uint32_t(rng() % kBlocks);
  for (auto& block : in.words) {
    for (uint32_t& w : block) w = uint32_t(rng());
    switch (rng() % 5) {
      case 0: for (uint32_t& w : block) w = dt::kQueryUnwritten; break;
      case 1: block[4] = block[5] = dt::kQueryUnwritten; break;
      case 2: for (uint32_t& w : block) w = uint32_t(rng() % 4096); break;
      default: break;
    }
  }
  in.size = rng() % 3 ? (rng() % 2 ? 16u : 4u) : uint32_t(rng() % 40);
  in.data = kData + 4 * uint32_t(rng() % 64);
  return in;
}
void Lay(const Inputs& in, std::mt19937_64* rng) {
  const any360::xdk::D3dLayout& l = hx::g_d3d_layout;
  if (rng) {
    for (uint32_t a = kRegion; a < kRegion + kRegionBytes; a += 8) dt::Store64(Host(a), (*rng)());
  }
  Put(kQuery + l.query_device, kDevice), Put(kQuery + l.query_type, in.type);
  Host(kQuery + l.query_status)[0] = uint8_t(in.status);
  Put(kQuery + l.query_frame, in.stamp), Put(kQuery + l.query_block_count, in.count);
  for (uint32_t i = 0; i < 30; ++i) Put(kQuery + l.query_blocks + 4 * i, in.blocks[i]);
  Put(kDevice + l.resource_fence, in.now), Put(kDevice + l.gpu_done_frame, kDoneWord), Put(kDoneWord, in.done);
  Host(kDevice + l.query_flags)[0] = uint8_t(in.flags);
  Host(kDevice + l.depth_info + 1)[0] = uint8_t(in.depth);
  for (uint32_t k = 0; k < kBlocks; ++k)
    for (uint32_t w = 0; w < 16; ++w) Put(Block(k) + 4 * w, in.words[k][w]);
}
PPCContext Call(const Inputs& in) {
  PPCContext ctx{};
  ctx.r1.u64 = kStack, ctx.r3.u64 = kQuery, ctx.r4.u64 = in.data, ctx.r5.u64 = in.size;
  ctx.fpscr.csr = 0x1F80;
  return ctx;
}
Ctx ModelContext(const PPCContext& c) {
  Ctx m;
#define ANY360_COPY(n) m.r##n.u64 = c.r##n.u64, m.f##n.u64 = c.f##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_COPY)
#undef ANY360_COPY
  return m;
}

// The bytes a call may write and the ones around them: the data's 64 words, the query, the device's first page past
// the flags, the blocks.
std::vector<uint8_t> Snapshot() {
  std::vector<uint8_t> s;
  const auto add = [&](uint32_t a, uint32_t n) { s.insert(s.end(), Host(a), Host(a) + n); };
  add(kData - 64, 64 * 4 + 128), add(kQuery, 256), add(kDevice + 10240, 1024), add(kDoneWord, 16), add(kView, kViewBytes);
  add(kStack, 0x1000);
  return s;
}
void Restore(const std::vector<uint8_t>& s) {
  size_t at = 0;
  const auto put = [&](uint32_t a, uint32_t n) { std::memcpy(Host(a), s.data() + at, n), at += n; };
  put(kData - 64, 64 * 4 + 128), put(kQuery, 256), put(kDevice + 10240, 1024), put(kDoneWord, 16), put(kView, kViewBytes);
  put(kStack, 0x1000);
}

int g_failures = 0;

constexpr int kCaseSeconds = 60;
int64_t g_deadline = 0;
int64_t Now() { return std::chrono::steady_clock::now().time_since_epoch().count(); }
void StartCase() {
  g_deadline = Now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::seconds(kCaseSeconds)).count();
}
void WithinCase(const char* name) {
  if (Now() < g_deadline) return;
  std::printf("\nhost_d3d_query_bench: %s: over %d s, stopped\n", name, kCaseSeconds);
  std::_Exit(4);
}

void Check() {
  StartCase();
  std::mt19937_64 rng(0xD3D0DA7Au);
  uint64_t calls = 0, declined = 0, escaped = 0, different = 0, kicks = 0, sfalse = 0, error = 0;
  uint64_t by_type[4] = {};
  any360::sys::AllocCounts spent{};
  for (int i = 0; i < 20000; ++i) {
    WithinCase("check");
    const Inputs in = Random(rng);
    Lay(in, i % 500 == 0 ? &rng : nullptr);
    const std::vector<uint8_t> start = Snapshot();
    const PPCContext call = Call(in);
    Ctx own = ModelContext(call);
    g_escaped = false;
    const uint64_t title_kicks = g_title_kicks;
    _mm_setcsr(0x1F80);
    Title(own);
    const std::vector<uint8_t> own_end = Snapshot();
    const uint64_t own_kicks = g_title_kicks - title_kicks;
    Restore(start);
    if (g_escaped) {
      ++escaped;
      continue;
    }
    PPCContext mine = call;
    const uint64_t was_declined = g_declined, native_kicks = g_native_kicks;
    _mm_setcsr(0x1F80);
    const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
    Bound(mine, g_base);
    const any360::sys::AllocCounts used = any360::sys::ThreadAllocations() - before;
    spent.bytes += used.bytes, spent.count += used.count;
    ++calls;
    std::vector<uint8_t> mine_end = Snapshot();
    Restore(start);
    if (g_declined != was_declined) {
      ++declined;
      std::memcpy(mine_end.data() + mine_end.size() - 0x1000, start.data() + start.size() - 0x1000, 0x1000);
      if (mine_end != start) ++g_failures, std::printf("DIFFERENT: call %d declined after writing\n", i);
      continue;
    }
    // The title's own frame (below r1) is its own: left out.
    std::memcpy(mine_end.data() + mine_end.size() - 0x1000, own_end.data() + own_end.size() - 0x1000, 0x1000);
    const bool same = own.r3.u64 == mine.r3.u64 && own_end == mine_end && own_kicks == g_native_kicks - native_kicks;
    kicks += own_kicks;
    sfalse += own.r3.u64 == 1;
    error += own.r3.u64 == 0xFFFFFFFF8876086Aull;
    ++by_type[in.type == 8 ? 0 : in.type == 9 ? 1 : in.type == 10 ? 2 : 3];
    if (!same) {
      if (different++ < 10)
        std::printf("DIFFERENT: call %d type %u status %02X size %u stamp %08X now %08X flags %02X count %u: r3 %llX/%llX, "
                    "kicks %llu/%llu\n",
                    i, in.type, in.status, in.size, in.stamp, in.now, in.flags, in.count,
                    (unsigned long long)own.r3.u64, (unsigned long long)mine.r3.u64, (unsigned long long)own_kicks,
                    (unsigned long long)(g_native_kicks - native_kicks));
      ++g_failures;
    }
  }
  std::printf("check: %llu calls compared (event %llu, occlusion %llu, extent %llu, other %llu; %llu S_FALSE, %llu not "
              "issued), %llu kicks, %llu declined, %llu past the model, %llu different; %llu B in %llu allocations\n",
              (unsigned long long)calls, (unsigned long long)by_type[0], (unsigned long long)by_type[1],
              (unsigned long long)by_type[2], (unsigned long long)by_type[3], (unsigned long long)sfalse,
              (unsigned long long)error, (unsigned long long)kicks, (unsigned long long)declined,
              (unsigned long long)escaped, (unsigned long long)different, (unsigned long long)spent.bytes,
              (unsigned long long)spent.count);
}

// The timed cases: a query as a poll loop finds it.
struct Case {
  const char* name;
  uint32_t type, status, count, size, unwritten;
  bool flight;
  uint64_t expect;
};
constexpr Case kCases[] = {
    {"occlusion in flight (S_FALSE, the poll)", 9, 0x40, 1, 16, 0, true, 1},
    {"occlusion done, 1 block, 16 bytes", 9, 0x40, 1, 16, 0, false, 0},
    {"occlusion done, 4 blocks, 16 bytes", 9, 0x40, 4, 16, 0, false, 0},
    {"occlusion unwritten (S_FALSE)", 9, 0x40, 1, 16, 1, false, 1},
    {"event done", 8, 0x40, 1, 4, 0, false, 0},
    {"event in flight (S_FALSE)", 8, 0x40, 1, 4, 0, true, 1},
    {"extent done", 10, 0x40, 1, 24, 0, false, 0},
    {"not issued", 9, 0x00, 1, 16, 0, false, 0xFFFFFFFF8876086Aull},
};
Inputs CaseInputs(const Case& c, std::mt19937_64& rng) {
  Inputs in = Random(rng);
  in.type = c.type, in.status = c.status, in.count = c.count, in.size = c.size, in.data = kData;
  in.flags = 0, in.now = 1000, in.done = c.flight ? 990 : 1000, in.stamp = 995;
  for (uint32_t i = 0; i < 30; ++i) in.blocks[i] = kPhysical + 0x1000 * (i % kBlocks);
  for (auto& block : in.words)
    for (uint32_t& w : block) w = uint32_t(rng() % 4096);
  if (c.unwritten) in.words[0][4] = in.words[0][5] = dt::kQueryUnwritten;
  return in;
}

NOINLINE double RunHook(void (*hook)(PPCContext&, uint8_t*), const PPCContext& call, uint32_t n) {
  PPCContext ctx = call;
  const auto start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < n; ++i) {
    ctx.r1.u64 = call.r1.u64, ctx.r3.u64 = call.r3.u64, ctx.r4.u64 = call.r4.u64, ctx.r5.u64 = call.r5.u64;
    hook(ctx, g_base);
  }
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / n;
}
NOINLINE double RunTitle(const PPCContext& call, uint32_t n) {
  Ctx ctx = ModelContext(call);
  const auto start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < n; ++i) {
    ctx.r1.u64 = call.r1.u64, ctx.r3.u64 = call.r3.u64, ctx.r4.u64 = call.r4.u64, ctx.r5.u64 = call.r5.u64;
    Title(ctx);
  }
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / n;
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

void Time(const Case& c, int runs) {
  StartCase();
  std::mt19937_64 rng(0x71AE0000u ^ c.type ^ (c.count << 8));
  const Inputs in = CaseInputs(c, rng);
  Lay(in, nullptr);
  const PPCContext call = Call(in);
  Ctx own = ModelContext(call);
  Title(own);
  PPCContext mine = call;
  const uint64_t declined = g_declined;
  Bound(mine, g_base);
  if (g_declined != declined || own.r3.u64 != c.expect || mine.r3.u64 != c.expect) {
    std::printf("| %s | - | - | - | - | - | - | - | - | (r3 %llX / %llX, declined %llu: not timed) |\n", c.name,
                (unsigned long long)own.r3.u64, (unsigned long long)mine.r3.u64,
                (unsigned long long)(g_declined - declined));
    ++g_failures;
    return;
  }
  constexpr uint32_t kCalls = 1u << 20;
  std::vector<double> title, native, floor;
  any360::sys::AllocCounts spent{};
  for (int r = 0; r < runs; ++r) {
    WithinCase(c.name);
    title.push_back(RunTitle(call, kCalls));
    const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
    native.push_back(RunHook(&Bound, call, kCalls));
    const any360::sys::AllocCounts used = any360::sys::ThreadAllocations() - before;
    spent.bytes += used.bytes, spent.count += used.count;
    floor.push_back(RunHook(&Bare, call, kCalls));
  }
  const double n = double(runs) * kCalls;
  const Stats t = Of(title), a = Of(native), f = Of(floor);
  std::printf("| D3DQuery_GetData (%s): %s | %.3f | %.3f | %.2f B / %.4f | %.3f | %.3f / %.3f | %.3f / %.3f | %.3f / %.3f | %.2fx |\n", ANY360_D3D_QUERY_TITLE, c.name,
              t.median, a.median, double(spent.bytes) / n, double(spent.count) / n, f.median, t.mean, t.fastest, a.mean,
              a.fastest, f.mean, f.fastest, t.median / a.median);
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string filter = argc > 1 && std::string(argv[1]) != "all" ? argv[1] : "";
  const bool check_only = filter == "check";
  const int runs = argc > 2 ? std::clamp(std::atoi(argv[2]), 1, 25) : 9;
  if (!ReserveGuest()) return 2;
  hx::g_memory.base = g_base;
  hx::g_memory.physical_offset = 0;
  hx::g_mode = hx::Mode::kNative;
  hx::g_unchecked = true;
  xs::g_make_room = &Kick;
  xs::g_get_data_frame = kTitleFrame;
  hx::SetD3dLayout(TitleLayout());
  std::printf("host_d3d_query_bench: the later runtime's GetData through its binding (D3dState<QueryGetData>, "
              "any360_xdk_unchecked) against %s's recompiled sub_8220BE78; core %.2f GHz (dependent adds)\n\n",
              ANY360_D3D_QUERY_TITLE, check_only ? 0.0 : CoreGhz());
  Check();
  {
    std::mt19937_64 rng(1);
    Lay(Random(rng), nullptr);
    PPCContext call = Call(Random(rng));
    Host(kQuery + hx::g_d3d_layout.query_status)[0] = 0x40;
    Put(kQuery + hx::g_d3d_layout.query_type, 9);
    hx::g_unchecked = false;
    const uint64_t declined = g_declined;
    Bound(call, g_base);
    const bool gated = g_declined == declined + 1;
    hx::g_unchecked = true;
    std::printf("any360_xdk_unchecked off: %s\n", gated ? "the title's own code runs" : "THE NATIVE RAN");
    if (!gated) ++g_failures;
  }
  if (!check_only) {
    std::printf("\n| Case | Title (ns) | Any360 (ns) | Any360 allocated | Floor (ns) | Title mean / fastest | Any360 mean / "
                "fastest | Floor mean / fastest | Speed |\n|---|---:|---:|---|---:|---:|---:|---:|---:|\n");
    for (const Case& c : kCases) {
      if (!filter.empty() && std::string(c.name).find(filter) == std::string::npos) continue;
      Time(c, runs);
    }
  }
  std::printf("\nhost_d3d_query_bench: %d failures\n", g_failures);
  return g_failures ? 1 : 0;
}
