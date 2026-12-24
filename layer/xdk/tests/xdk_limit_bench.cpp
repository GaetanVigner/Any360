// The render and sampler state fields' lower bound (the 100x-or-limit rule, docs/perf/README.md): each field's native
// timed over many calls under one clock pair, against what no implementation can go under:
//  - the call floor: an empty function called the same way, in the same loop (the binding's call and return);
//  - the field's own work on the core: its loads, stores and operations (shape by shape, below) over the core's
//    load ports, store ports and dispatch width, at the core's measured clock.
// Prints a LIMITS.md table (tools/perf_index.py). Not a test.
// Run: xdk_limit_bench [repeats] [loads a cycle] [stores a cycle] [dispatch width]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "xdk_bench.h"

#include "any360/xdk/d3d.h"
#include "any360/xdk/d3d_buffer.h"
#include "any360/xdk/d3d_reference.h"
#include "any360/xdk/d3d_state.h"
#include "any360/xdk/xaudio.h"

#include <immintrin.h>

namespace {

namespace xdk = any360::xdk;
namespace ref = any360::xdk::reference::fields;

// The setters' plans for the bench's layout, prepared once as the host prepares them.
template <class Needs>
inline const xdk::detail::SetterPlan kPlan = Needs::Plan(xdk::D3dLayout{});
struct Prepared {
  template <class Needs>
  static const xdk::detail::SetterPlan& Of(const xdk::D3dLayout&) { return kPlan<Needs>; }
};
using Call = bool (*)(const xdk::Memory&, const xdk::D3dLayout&, uint64_t, uint64_t, uint64_t, uint64_t&);

template <const xdk::D3dField& F>
bool CallField(const xdk::Memory& m, const xdk::D3dLayout& l, uint64_t r3, uint64_t r4, uint64_t r5, uint64_t& out) {
  if constexpr (F.Reads()) {
    return xdk::D3dGetField<F>(m, l, uint32_t(r3), r4, out);
  } else {
    out = r3;
    return xdk::D3dSetField<F, Prepared>(m, l, uint32_t(r3), r4, r5);
  }
}

NOINLINE bool Empty(const xdk::Memory&, const xdk::D3dLayout&, uint64_t, uint64_t, uint64_t, uint64_t&) {
  asm volatile("");
  return true;
}

struct Row {
  const char* name;
  uint32_t address;
  Call call;
  ref::Code code;
};
const Row kRows[] = {
#include "d3d_field_rows.inc"
};

// The work a shape cannot do without, the call and return aside: guest words loaded and stored, and the operations
// on them (a byte swap each way, the field's rotate and masks, the dirty bits' OR; a stage's offset and bit).
struct Work {
  int loads, stores, ops;
};
Work WorkOf(ref::Shape s) {
  switch (s) {
    case ref::Shape::kInsert: return {2, 2, 7};       // word, dirty; swap, and, rotate, and, or, swap, or
    case ref::Shape::kOrAll: return {2, 2, 5};        // word, dirty; swap, and, or, swap, or
    case ref::Shape::kOrRotated: return {2, 2, 7};    // word, dirty; swap, rotate, and, and, or, swap, or
    case ref::Shape::kStore: return {1, 2, 2};        // dirty; swap, or
    case ref::Shape::kStoreByte: return {1, 2, 1};    // dirty; or
    case ref::Shape::kGet: return {1, 0, 3};          // word; swap, shift, and
    case ref::Shape::kGetWord: return {1, 0, 1};      // word; swap
    case ref::Shape::kStageInsert: return {2, 2, 10}; // word, dirty; offset, swap, and, rotate, and, or, swap, bit, or
    case ref::Shape::kStageBool: return {2, 2, 9};    // word, dirty; offset, swap, and, test, set, or, swap, bit, or
    case ref::Shape::kStageGet: return {1, 0, 4};     // word; offset, swap, shift, and
    case ref::Shape::kStageGetHalf: return {1, 0, 3}; // half; offset, swap, and
    case ref::Shape::kStageGetMask: return {1, 0, 5}; // word; offset, swap, test, set, negate
    case ref::Shape::kStageByte: return {1, 0, 1};    // byte; offset
  }
  return {0, 0, 0};
}
const char* ShapeName(ref::Shape s) {
  static const char* const kNames[] = {"insert", "or all", "or rotated", "store", "store byte", "get", "get word",
                                       "stage insert", "stage bool", "stage get", "stage get half", "stage get mask",
                                       "stage byte"};
  return kNames[size_t(s)];
}

volatile uint64_t g_sink;

// Nanoseconds a call of `call` over `calls` calls (r4, r5 from a small table, as a title's values vary).
double Time(Call call, const xdk::Memory& m, const xdk::D3dLayout& l, uint32_t device, int calls) {
  static const uint64_t kValues[32] = {0, 1, 2, 3, 4, 5, 6, 7, 1, 0, 3, 2, 15, 8, 9, 31,
                                       0, 1, 255, 3, 4, 5, 6, 7, 1, 0, 3, 2, 16, 17, 30, 31};
  uint64_t out = 0, sum = 0;
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < calls; ++i) {
    const uint64_t v = kValues[i & 31];
    call(m, l, device, v, v ^ 1, out);
    sum += out;
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
  g_sink = sum;
  return ns / calls;
}

// EndVertices (any360/xdk/d3d_buffer.h): the version first written (the layout's checks on each call, the tail's
// flag through a reference), the current one (the layout's plan made once), the model; the same call shape as the
// fields. Its work: two loads and a store of the device, the flag's test; the plain-memory check of the device's span.
NOINLINE bool EndVerticesFirst(const xdk::Memory& m, const xdk::D3dLayout& l, uint64_t r3, uint64_t, uint64_t,
                               uint64_t& out) {
  const uint32_t device = uint32_t(r3);
  const uint32_t last = std::max({l.begin_end, l.command_cursor, l.tiling_flags});
  if (l.device_bytes < 4 || last > l.device_bytes - 4 || !xdk::IsPlainMemory(device, l.device_bytes)) return false;
  uint8_t* d = m.Host(device);
  out = !(d[l.tiling_flags] & 0x80);
  xdk::detail::Store32(d + l.command_cursor, xdk::detail::Load32(d + l.begin_end));
  return true;
}
xdk::D3dEndVerticesPlan g_end_vertices;
NOINLINE bool EndVerticesNow(const xdk::Memory& m, const xdk::D3dLayout&, uint64_t r3, uint64_t, uint64_t,
                             uint64_t& out) {
  const int done = xdk::D3dEndVertices(m, g_end_vertices, uint32_t(r3));
  out = uint64_t(done);
  return done != xdk::kEndVerticesDeclined;
}
NOINLINE bool EndVerticesModel(const xdk::Memory& m, const xdk::D3dLayout& l, uint64_t r3, uint64_t, uint64_t,
                               uint64_t& out) {
  out = xdk::reference::buffer::EndVertices(m, l, r3);
  return true;
}

// The core's clock: a chain of dependent adds (one cycle each) timed.
double CoreGhz() {
  double best = 0;
  for (int r = 0; r < 5; ++r) {
    uint64_t x = 0;
    constexpr int kLoops = 20000000;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kLoops; ++i) asm volatile("add $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0" : "+r"(x));
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    g_sink = x;
    best = std::max(best, 4.0 * kLoops / ns);
  }
  return best;
}

// The host's store bandwidth into a block that stays in the cache: the fastest of the C library's memset and plain
// 16- and 32-byte store loops, in bytes a nanosecond.
__attribute__((target("avx2"))) NOINLINE void Store32Loop(uint8_t* to, size_t bytes, uint32_t v) {
  const __m256i x = _mm256_set1_epi32(int(v));
  for (size_t i = 0; i < bytes; i += 32) _mm256_storeu_si256(reinterpret_cast<__m256i*>(to + i), x);
}
NOINLINE void Store16Loop(uint8_t* to, size_t bytes, uint32_t v) {
  const __m128i x = _mm_set1_epi32(int(v));
  for (size_t i = 0; i < bytes; i += 16) _mm_storeu_si128(reinterpret_cast<__m128i*>(to + i), x);
}
template <class F>
double BestNs(int repeats, int calls, F&& f) {
  double best = 1e30;
  for (int r = 0; r < repeats; ++r) {
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < calls; ++i) f(i);
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / calls);
  }
  return best;
}

// XAudio's fill (xaudio.h): 128 to 16384 floats of a block's value. Bound: its bytes over the host's measured store
// bandwidth, or the call floor.
void FillRows(int repeats, xdk::Memory& memory, double floor) {
  constexpr uint32_t kBlock = 0x40000;
  for (uint32_t floats : {128u, 256u, 512u, 1024u, 2048u, 4096u, 16384u}) {
    const uint32_t bytes = 8 + 4 * floats;
    const int calls = int((64u << 20) / bytes);
    uint32_t bits = 0;
    uint8_t* host = memory.Host(kBlock);
    const double native = BestNs(repeats, calls, [&](int i) {
      std::memcpy(host + 4, &i, 4);
      xdk::XAudioFill(memory, kBlock, floats, bits);
    });
    g_sink = bits;
    const double set = BestNs(repeats, calls, [&](int i) { std::memset(host, i, bytes); asm volatile("" ::: "memory"); });
    const double s16 = BestNs(repeats, calls, [&](int i) { Store16Loop(host, bytes & ~15u, uint32_t(i)); });
    const double s32 = BestNs(repeats, calls, [&](int i) { Store32Loop(host, bytes & ~31u, uint32_t(i)); });
    const double best = std::min({set, s16, s32});
    const double bandwidth = bytes / best;
    const double bound = std::max(floor, bytes / bandwidth);
    std::printf("| XAudio fill %u | D3D native against the title | %.3f | %.3f | %u bytes stored at the host's %.1f B/ns "
                "(fastest of memset %.2f ns, 16-byte stores %.2f ns, 32-byte stores %.2f ns, in the cache) |\n",
                floats, native, bound, bytes, bandwidth, set, s16, s32);
  }
}

}  // namespace

int main(int argc, char** argv) {
  const int repeats = argc > 1 ? std::atoi(argv[1]) : 7;
  const double loads_a_cycle = argc > 2 ? std::atof(argv[2]) : 3;   // Zen 4: three load pipes
  const double stores_a_cycle = argc > 3 ? std::atof(argv[3]) : 2;  // Zen 4: two store pipes
  const double width = argc > 4 ? std::atof(argv[4]) : 6;           // Zen 4: six macro-ops dispatched a cycle
  std::vector<uint8_t> arena(1u << 20);
  for (size_t i = 0; i < arena.size(); ++i) arena[i] = uint8_t(i * 131 + 7);
  xdk::Memory memory;
  memory.base = arena.data();
  const xdk::D3dLayout layout;
  constexpr uint32_t kDevice = 0x20000;
  constexpr int kCalls = 1 << 21;
  const double ghz = CoreGhz();
  std::vector<double> native(std::size(kRows), 1e30);
  double floor = 1e30;
  for (int r = 0; r < repeats; ++r) {
    floor = std::min(floor, Time(&Empty, memory, layout, kDevice, kCalls));
    for (size_t i = 0; i < std::size(kRows); ++i)
      native[i] = std::min(native[i], Time(kRows[i].call, memory, layout, kDevice, kCalls));
    floor = std::min(floor, Time(&Empty, memory, layout, kDevice, kCalls));
  }
  const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
  for (const Row& row : kRows) Time(row.call, memory, layout, kDevice, 1 << 12);
  const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
  std::printf("xdk_limit_bench: core %.3f GHz (dependent adds), call floor %.3f ns (%.2f cycles), %d calls a "
              "run, best of %d; widths: %.0f loads, %.0f stores, %.0f ops a cycle; allocated %llu B in %llu over %zu "
              "calls\n\n",
              ghz, floor, floor * ghz, kCalls, repeats, loads_a_cycle, stores_a_cycle, width,
              static_cast<unsigned long long>(spent.bytes), static_cast<unsigned long long>(spent.count),
              std::size(kRows) * (1u << 12));
  std::printf("| Function | Measure | Any360 (ns) | Bound (ns) | Basis |\n|---|---|---:|---:|---|\n");
  for (size_t i = 0; i < std::size(kRows); ++i) {
    const Row& row = kRows[i];
    const Work w = WorkOf(row.code.shape);
    const double uops = w.loads + w.stores + w.ops + 2;  // and the call and return
    const double core = std::max({w.loads / loads_a_cycle, w.stores / stores_a_cycle, uops / width}) / ghz;
    const double bound = std::max(floor, core);
    std::printf("| Field_%s | D3D native against the title | %.3f | %.3f | %s: call floor %.3f ns measured; work %d loads, "
                "%d stores, %.0f ops = %.3f ns at %.2f GHz |\n",
                row.name, native[i], bound, ShapeName(row.code.shape), floor, w.loads, w.stores, uops, core, ghz);
  }
  FillRows(repeats, memory, floor);
  // EndVertices: best of the repeats, each side.
  g_end_vertices = xdk::EndVerticesPlan(layout);
  double first = 1e30, now = 1e30, model = 1e30;
  for (int r = 0; r < repeats; ++r) {
    first = std::min(first, Time(&EndVerticesFirst, memory, layout, kDevice, kCalls));
    now = std::min(now, Time(&EndVerticesNow, memory, layout, kDevice, kCalls));
    model = std::min(model, Time(&EndVerticesModel, memory, layout, kDevice, kCalls));
  }
  // Work: 2 loads, 1 store, ops: the span check (2 compares), the host address, the flag's test, the result; and
  // the call and return.
  const double ev_uops = 2 + 1 + 6 + 2;
  const double ev_core = std::max({2 / loads_a_cycle, 1 / stores_a_cycle, ev_uops / width}) / ghz;
  std::printf("\nEndVertices: first version %.3f ns, now %.3f ns, model %.3f ns, call floor %.3f ns, work %.3f ns\n",
              first, now, model, floor, ev_core);
  std::printf("| EndVertices | D3D native against the title | %.3f | %.3f | call floor %.3f ns measured; work 2 loads, "
              "1 store, %.0f ops = %.3f ns at %.2f GHz |\n",
              now, std::max(floor, ev_core), floor, ev_uops, ev_core, ghz);
  return 0;
}
