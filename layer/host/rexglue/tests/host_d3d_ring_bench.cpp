// The command buffer's ring natives (d3d_draw.h: ChainSegment, Fence,
// SegmentEnd, SwapPacket; xdk/d3d_buffer.h: D3dReserve, the RingAlloc native)
// against their lower bound, the 100x-or-limit rule (docs/perf/README.md). For
// each: the native's output on fixed inputs (the words it stores, found by
// comparing the memory before and after a call), checked by storing those words
// alone (the memory the native left). The bound: a native called through a
// pointer as the binding calls one, which reads its registers, writes r3 and
// stores the output's bytes in 32-byte stores, nothing computed. No replacement
// can do less, so the bound's time is a lower bound and the title's time over
// it the most speed any rewrite could reach. Each call starts from the same
// registers and inputs (the device's changed words and the lone words put back;
// the output lands where it did); that reset, timed alone, is taken off. Times:
// the median of 9 runs of 2^21 calls each. Run: host_d3d_ring_bench [calls a
// run, 2^21 when absent]
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <immintrin.h>
#include <utility>
#include <vector>

#include "any360/host/d3d_draw.h"
#include "any360/xdk/d3d_buffer.h"

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                       \
  do {                                                                         \
    ++g_checks;                                                                \
    if (!(condition)) {                                                        \
      if (g_failures < 20)                                                     \
        std::printf("FAILED line %d: %s\n", __LINE__, #condition);             \
      ++g_failures;                                                            \
    }                                                                          \
  } while (0)

namespace draw = any360::host::rexglue::d3d_draw;
using draw::detail::At32;
using draw::detail::Set32;

constexpr uint32_t kDevice = 0x00400000u, kScratch = 0x00500000u,
                   kStack = 0x00780000u;
constexpr uint32_t kWatch = 0x00400000u, kWatchBytes = 0x00400000u;
std::vector<uint8_t> g_arena(16u << 20);
any360::xdk::Memory Mem() { return {g_arena.data(), 0}; }
uint8_t *Host(uint32_t a) { return g_arena.data() + a; }
void Put(uint32_t a, uint32_t v) { Set32(Host(a), v); }

inline void Barrier() { asm volatile("" ::: "memory"); }

uint32_t g_calls = 1u << 21;
template <class F> double NsPerCall(F one) {
  std::vector<double> runs;
  for (int r = 0; r < 9; ++r) {
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < g_calls; ++i)
      one();
    runs.push_back(std::chrono::duration<double, std::nano>(
                       std::chrono::steady_clock::now() - start)
                       .count() /
                   g_calls);
  }
  std::sort(runs.begin(), runs.end());
  return runs[runs.size() / 2];
}

// The native's stores: contiguous runs of changed bytes (words compared)
// between two snapshots of the watched range.
struct Run {
  uint32_t address;
  std::vector<uint8_t> bytes;
};
std::vector<Run> Stores(const std::vector<uint8_t> &before) {
  std::vector<Run> runs;
  for (uint32_t at = 0; at < kWatchBytes; at += 4) {
    if (std::memcmp(&before[at], Host(kWatch + at), 4) == 0)
      continue;
    if (!runs.empty() &&
        runs.back().address + runs.back().bytes.size() == kWatch + at)
      runs.back().bytes.insert(runs.back().bytes.end(), Host(kWatch + at),
                               Host(kWatch + at) + 4);
    else
      runs.push_back(
          {kWatch + at,
           std::vector<uint8_t>(Host(kWatch + at), Host(kWatch + at) + 4)});
  }
  return runs;
}
std::vector<uint8_t> Snapshot() {
  return std::vector<uint8_t>(Host(kWatch), Host(kWatch) + kWatchBytes);
}
void Restore(const std::vector<uint8_t> &s) {
  std::memcpy(Host(kWatch), s.data(), s.size());
}

struct Result {
  const char *name;
  double native_ns, bound_ns, floor_ns;
  size_t bytes, runs;
};
std::vector<Result> g_results;

// The bound's kernel: an empty native (r3 and r4 read, r3 written) plus the
// output's bytes in 32-byte stores, each run from its own copy into a staging
// area laid out as the runs are (the stores' cost, not their place, is what
// counts).
struct KernelRun {
  uint8_t *to;
  const uint8_t *from;
  uint32_t bytes;
};
alignas(64) uint8_t g_staging[1u << 16];
std::vector<KernelRun> g_kernel;
using Native = bool (*)(PPCContext &);
__attribute__((noinline)) bool EmptyNative(PPCContext &c) {
  c.r3.u64 = c.r3.u32 + c.r4.u32;
  return true;
}
__attribute__((noinline, target("avx2"))) bool StoresNative(PPCContext &c) {
  for (const KernelRun &r : g_kernel)
    for (uint32_t o = 0; o < r.bytes; o += 32)
      _mm256_storeu_si256(
          reinterpret_cast<__m256i *>(r.to + o),
          _mm256_loadu_si256(reinterpret_cast<const __m256i *>(r.from + o)));
  c.r3.u64 = c.r3.u32 + c.r4.u32;
  return true;
}
Native volatile g_empty = &EmptyNative;
Native volatile g_stores = &StoresNative;

// Times the native (each call from the same memory and registers: the words it
// changed put back) against the bound, both called through a pointer as the
// binding calls a native; the reset, timed alone, is taken off.
void Measure(const char *name, const PPCContext &entry, Native native) {
  const std::vector<uint8_t> before = Snapshot();
  PPCContext c = entry;
  CHECK(native(c));
  const std::vector<Run> runs = Stores(before);
  const std::vector<uint8_t> after = Snapshot();
  Restore(before);
  for (const Run &r : runs)
    std::memcpy(Host(r.address), r.bytes.data(), r.bytes.size());
  CHECK(Snapshot() == after);
  size_t bytes = 0;
  std::vector<std::vector<uint8_t>> padded;
  for (const Run &r : runs) {
    bytes += r.bytes.size();
    padded.emplace_back(r.bytes);
    padded.back().resize((r.bytes.size() + 31) & ~size_t(31));
  }
  g_kernel.clear();
  uint32_t at = 0;
  for (const std::vector<uint8_t> &p : padded) {
    g_kernel.push_back({g_staging + at, p.data(), uint32_t(p.size())});
    at += (uint32_t(p.size()) + 63) & ~63u;
  }
  CHECK(at <= sizeof(g_staging));
  std::vector<std::pair<uint8_t *, uint32_t>> undo;
  for (const Run &r : runs)
    if ((r.address >= kDevice && r.address < kDevice + 0x10000) ||
        r.bytes.size() == 4)
      for (uint32_t o = 0; o < r.bytes.size(); o += 4)
        undo.emplace_back(Host(r.address + o),
                          At32(&before[r.address + o - kWatch]));
  const std::pair<uint8_t *, uint32_t> *const back = undo.data();
  const size_t count = undo.size();
  PPCContext ctx = entry;
  const auto reset = [&] {
    for (size_t i = 0; i < count; ++i)
      Set32(back[i].first, back[i].second);
    ctx.r1 = entry.r1, ctx.r3 = entry.r3, ctx.r4 = entry.r4, ctx.r5 = entry.r5,
    ctx.r6 = entry.r6, ctx.r7 = entry.r7;
    Barrier();
  };
  const auto timed = [&](Native f) {
    return NsPerCall([&] {
      reset();
      f(ctx);
      Barrier();
    });
  };
  const double reset_ns = NsPerCall([&] { reset(); });
  const double native_ns = timed(native) - reset_ns;
  Restore(before);
  const double floor_ns = timed(g_empty) - reset_ns;
  const double bound_ns = timed(g_stores) - reset_ns;
  Restore(before);
  g_results.push_back(
      {name, native_ns, bound_ns, floor_ns, bytes, runs.size()});
}

void ChainSegment() {
  const uint32_t chain = kScratch + 0x9000, header = kScratch + 0x10000,
                 link = kScratch + 0xA000;
  Put(chain + 8, link);
  PPCContext e{};
  e.r3.u64 = chain, e.r4.u64 = header, e.r5.u64 = 0x123, e.r6.u64 = 0x45;
  Measure("Chain segment", e,
          [](PPCContext &c) { return draw::ChainSegment(c, Mem()); });
}

void Fence(bool records) {
  Put(kDevice + 10772, 0x00123450u);
  Host(kDevice + 10815)[0] = 0;
  PPCContext e{};
  e.r3.u64 = kDevice, e.r4.u64 = kScratch + 0x10000, e.r5.u64 = 0x5,
  e.r6.u64 = 0x1111, e.r7.u64 = 0x2222;
  Measure(
      records ? "Fence (records)" : "Fence (PM4)", e,
      records
          ? Native([](PPCContext &c) { return draw::Fence(c, Mem(), true); })
          : Native([](PPCContext &c) { return draw::Fence(c, Mem(), false); }));
}

const any360::xdk::D3dLayout g_layout{};
uint32_t g_extent = 0;
void SegmentEnd() {
  const any360::xdk::D3dLayout l{};
  g_extent = any360::xdk::D3dRingExtent(l);
  CHECK(g_extent != 0);
  if (!g_extent)
    return;
  const uint32_t at = kScratch + 0x10000;
  Put(kDevice + l.gpu_done_frame, kScratch + 0x8000);
  Put(kDevice + l.capture_interface, 0);
  Host(kDevice + l.query_flags)[0] = 0;
  Put(kDevice + l.segment_word, 0x77u);
  Put(kDevice + l.command_cursor, at);
  Put(kDevice + l.segment_counter, 9);
  PPCContext e{};
  e.r3.u64 = kDevice, e.r4.u64 = at;
  Measure("Segment end (PM4)", e, [](PPCContext &c) {
    return draw::SegmentEnd(c, Mem(), g_layout, g_extent);
  });
}

void MakeRoomStandIn(PPCContext &c, uint8_t *base) {
  c.r3.u64 = At32(base + c.r3.u32 + 48);
}

void SwapPacket(bool records) {
  draw::g_runtime.make_room = &MakeRoomStandIn;
  draw::g_runtime.swap_word = 0x00654320u;
  const uint32_t cursor = kScratch + 0x10000;
  Put(kDevice + 48, cursor), Put(kDevice + 52, kScratch + 0x30000),
      Put(kDevice + 56, kScratch + 0x2F000);
  Put(kDevice + 10772, 0x00123450u), Put(kDevice + 11572, 0x12345678u),
      Put(kDevice + 13220, 0);
  Put(kDevice + 21272, 0);
  Host(kDevice + 10813)[0] = 0, Host(kDevice + 10815)[0] = 0;
  PPCContext e{};
  e.r1.u64 = kStack, e.r3.u64 = kDevice, e.r4.u64 = 0;
  Measure(records ? "Swap packet (records)" : "Swap packet (PM4)", e,
          records ? Native([](PPCContext &c) {
            return draw::SwapPacket(c, g_arena.data(), Mem(), true);
          })
                  : Native([](PPCContext &c) {
                      return draw::SwapPacket(c, g_arena.data(), Mem(), false);
                    }));
}

// RingAlloc stores nothing: its bound is the call floor (its two loads and the
// compare left out).
void RingAlloc() {
  const any360::xdk::D3dLayout l{};
  Put(kDevice + l.command_cursor, kScratch + 0x10000),
      Put(kDevice + l.command_limit, kScratch + 0x30000);
  PPCContext e{};
  e.r3.u64 = kDevice, e.r4.u64 = 16;
  Measure("RingAlloc", e, [](PPCContext &c) {
    uint32_t cursor;
    if (!any360::xdk::D3dReserve(Mem(), g_layout, c.r3.u32,
                                 c.r4.u32, cursor))
      return false;
    c.r3.u64 = cursor;
    return true;
  });
}

// The resource lock (ResourceLock, the D3D runtime's LockCpu) on a resource with
// no fence: from another thread than the device's owner its range merged into
// the device's pending one, from the owner a 44-byte flush packet at the cursor
// (room left, no kick); the lock count raised by one CAS either way.
// D3DVertexBuffer_Lock: the same lock behind its register shuffle.
constexpr uint32_t kSlot = 0x00700100u, kThreadBlock = 0x00700200u,
                   kResource = 0x00700800u;
void NoCall(PPCContext &, uint8_t *) {}
void LockSetup(bool owner) {
  const any360::xdk::D3dLayout l{};
  any360::host::rexglue::xdk::g_d3d_layout = l;
  draw::g_runtime.block_on_fence = &NoCall;
  draw::g_runtime.make_room = &MakeRoomStandIn;
  draw::g_runtime.device_slot = kSlot;
  Put(kSlot, kSlot + 16), Put(kSlot + 16, kDevice);
  Put(kThreadBlock + 256, kThreadBlock + 64), Put(kThreadBlock + 64 + 332, 7);
  Put(kDevice + l.owner_thread, owner ? 7 : 3);
  Put(kDevice + l.pending_range, 0x00100000u),
      Put(kDevice + l.pending_range + 4, 0x00200000u);
  Put(kDevice + l.command_cursor, kScratch + 0x10000),
      Put(kDevice + l.command_limit, kScratch + 0x30000);
  Put(kResource, 0x00000003u), Put(kResource + 8, 0), Put(kResource + 12, 0),
      Put(kResource + 20, 0xFFFF0000u), Put(kResource + 24, 0x40010000u),
      Put(kResource + 28, 0x8000u);
  Put(kStack + 84, 0x03000000u);
}
void ResourceLock(bool owner) {
  LockSetup(owner);
  PPCContext e{};
  e.r1.u64 = kStack, e.r13.u64 = kThreadBlock, e.r3.u64 = kResource,
  e.r4.u64 = 10, e.r6.u64 = 0x40010000u, e.r8.u64 = 0x40010100u,
  e.r9.u64 = 0x4000u, e.r10.u64 = 0;
  Measure(owner ? "Resource lock (packet)" : "Resource lock (merge)", e,
          [](PPCContext &c) {
            return draw::ResourceLock(c, g_arena.data(), Mem(), false);
          });
}
void VertexBufferLock() {
  LockSetup(false);
  PPCContext e{};
  e.r1.u64 = kStack, e.r13.u64 = kThreadBlock, e.r3.u64 = kResource,
  e.r5.u64 = 0x55, e.r6.u64 = 0;
  Measure("VertexBuffer lock (merge)", e, [](PPCContext &c) {
    return draw::VertexBufferLock(c, g_arena.data(), Mem(), false);
  });
}

// BlockOnFence on a fence the GPU has passed: two loads and a compare, no call.
void BlockOnFenceDone() {
  const any360::xdk::D3dLayout l{};
  g_extent = any360::xdk::D3dRingExtent(l);
  draw::g_runtime.make_room = &MakeRoomStandIn;
  draw::g_runtime.wait_begin = &NoCall, draw::g_runtime.wait_step = &NoCall,
  draw::g_runtime.wait_end = &NoCall;
  Put(kDevice + l.gpu_done_frame, kScratch + 0x8000);
  Put(kScratch + 0x8000, 10), Put(kDevice + l.segment_counter, 10);
  PPCContext e{};
  e.r1.u64 = kStack, e.r3.u64 = kDevice, e.r4.u64 = 5, e.r5.u64 = 0;
  Measure("BlockOnFence (passed)", e, [](PPCContext &c) {
    return draw::BlockOnFence(c, g_arena.data(), Mem(),
                              g_layout, g_extent);
  });
}

} // namespace

int main(int argc, char **argv) {
  if (argc > 1)
    g_calls = uint32_t(std::strtoul(argv[1], nullptr, 0));
  ChainSegment();
  Fence(false);
  Fence(true);
  SegmentEnd();
  SwapPacket(false);
  SwapPacket(true);
  RingAlloc();
  ResourceLock(false);
  ResourceLock(true);
  VertexBufferLock();
  BlockOnFenceDone();
  std::printf("%-24s %10s %10s %10s %7s %5s\n", "function", "native ns",
              "bound ns", "floor ns", "bytes", "runs");
  for (const Result &r : g_results)
    std::printf("%-24s %10.2f %10.2f %10.2f %7zu %5zu\n", r.name, r.native_ns,
                r.bound_ns, r.floor_ns, r.bytes, r.runs);
  std::printf("host_d3d_ring_bench: %ld checks, %d failed\n", g_checks,
              g_failures);
  return g_failures ? 1 : 0;
}
