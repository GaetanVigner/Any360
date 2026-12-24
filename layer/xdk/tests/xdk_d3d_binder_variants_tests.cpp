// The D3D binders' natives (d3d_state.h: D3dSetTexture, D3dSetStreamSource, D3dSetSamplerFilter) on each title's layout
// against that title's own functions, end to end through the PowerPC ABI: Crackdown's (the reference build: SetTexture
// sub_826AF038, SetStreamSource sub_826B1D30, the minification and magnification filters sub_826B1180 / sub_826B1308)
// and Mirror's Edge's (sub_828127E0 with its 192-byte frame, sub_82802790 that binds a buffer from its start,
// sub_82801BF0 / sub_82801D98), their recompiled statements made into models by tools/ppc_model.py at build time
// (d3d_binder_originals.h), the release list's block-full call a stand-in that must not run. Both run on two copies of
// a guest arena from the same inputs: the device's words random (the release list's cursor and end, the fence and the
// busy mask chosen so that every release path runs), textures and buffers of random words, the filters' table random.
// Compared: every byte of the arena but the callee's dead frame below the caller's stack pointer, the release record's
// two words there included.
// Run: xdk_d3d_binder_variants_tests [--bench [calls] [label]]: then a call of each title function and of the native
// on its layout, ns (average, median, 10% and 1% lows over batches of 256 calls), the native's host bytes and
// allocations a call. Capped at `calls` a variant a run and 50 s of wall clock in all.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/xdk/d3d_state.h"
#include "any360/xdk/ppc_model.h"

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    ++g_checks;                                                                       \
    if (!(condition)) {                                                               \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

namespace xdk = any360::xdk;
using xdk::ppc_model::Ctx;

[[noreturn]] void BlockFull() {
  std::printf("FAILED: the release list's block-full call ran\n");
  std::exit(2);
}

}  // namespace

#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) BlockFull()
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "d3d_binder_originals.h"

namespace {

constexpr uint32_t kArena = 0x82000000u, kSize = 0x400000u;
constexpr uint32_t kDevice = 0x82300000u, kStack = 0x82380000u, kResources = 0x82200000u, kList = 0x82340000u;

struct Title {
  const char* name;
  xdk::D3dLayout layout;
  void (*set_texture)(Ctx&, const xdk::Memory&);
  void (*set_stream_source)(Ctx&, const xdk::Memory&);
  void (*min_filter)(Ctx&, const xdk::Memory&);
  void (*mag_filter)(Ctx&, const xdk::Memory&);
};

const xdk::D3dLayout kMirrorsEdge = [] {
  xdk::D3dLayout l;
  for (const auto& [name, layout] : std::initializer_list<std::pair<const char*, xdk::D3dLayout>>{
#include "d3d_title_binding_layouts.inc"
       }) {
    if (std::string(name) == "mirrorsedge") l = layout;
  }
  return l;
}();

const Title kTitles[] = {
    {"crackdown", xdk::D3dLayout{}, &any360::xdk::reference::d3d_binders_crackdown::sub_826AF038,
     &any360::xdk::reference::d3d_binders_crackdown::sub_826B1D30,
     &any360::xdk::reference::d3d_binders_crackdown::sub_826B1180,
     &any360::xdk::reference::d3d_binders_crackdown::sub_826B1308},
    {"mirrorsedge", kMirrorsEdge, &any360::xdk::reference::d3d_binders_mirrorsedge::sub_828127E0,
     &any360::xdk::reference::d3d_binders_mirrorsedge::sub_82802790,
     &any360::xdk::reference::d3d_binders_mirrorsedge::sub_82801BF0,
     &any360::xdk::reference::d3d_binders_mirrorsedge::sub_82801D98},
};

std::vector<uint8_t> g_a(kSize), g_b(kSize);
xdk::Memory Mem(std::vector<uint8_t>& v) { return {v.data() - kArena, 0}; }

void Put32(std::vector<uint8_t>& v, uint32_t at, uint32_t x) { xdk::detail::Set32(Mem(v).Host(at), x); }

// The arena from a seed: the device, the resources, the list, the stack and the filters' table random; the device's
// release words chosen (`release`: 0 a pending fence, 1 a busy resource with room in the list, 2 an idle one).
void Setup(const xdk::D3dLayout& l, std::mt19937_64& rng, int release, uint32_t old) {
  const auto fill = [&](uint32_t at, uint32_t size) {
    for (uint32_t i = 0; i < size; i += 8) {
      const uint64_t v = rng();
      std::memcpy(&g_a[at - kArena + i], &v, 8);
    }
  };
  fill(kDevice, 0x6000);
  fill(kResources, 0x4000);
  fill(kList, 0x1000);
  fill(kStack - 0x1000, 0x2000);
  fill(l.sampler_filter_table & ~7u, 0x408);
  Put32(g_a, kDevice + l.resource_fence, release == 0 ? uint32_t(rng()) | 1 : 0);
  Put32(g_a, kDevice + l.resource_busy_mask, release == 2 ? 0 : 0xFFFFFFFFu);
  const uint32_t cursor = kList + 8 * uint32_t(rng() % 64);
  Put32(g_a, kDevice + l.release_cursor, cursor);
  Put32(g_a, kDevice + l.release_end, cursor + 8 + 8 * uint32_t(rng() % 8));
  (void)old;
  std::memcpy(g_b.data(), g_a.data(), kSize);
}

Ctx Entry(std::mt19937_64& rng) {
  Ctx c;
#define ANY360_RANDOM(n) c.r##n.u64 = rng();
  ANY360_PPC_MODEL_REGS(ANY360_RANDOM)
#undef ANY360_RANDOM
  c.r1.u64 = kStack;
  c.lr = 0x82100000u + (rng() & 0xFFFC);
  return c;
}

// The arena outside [r1 - 4096, r1), then the record's two words.
bool Same(uint32_t record) {
  const uint32_t dead = kStack - 0x1000 - kArena;
  if (std::memcmp(g_a.data(), g_b.data(), dead) || std::memcmp(g_a.data() + dead + 0x1000, g_b.data() + dead + 0x1000,
                                                                  kSize - dead - 0x1000))
    return false;
  return std::memcmp(&g_a[record - kArena], &g_b[record - kArena], 8) == 0;
}

int g_shown = 0;
void Report(const Title& t, const char* what, const Ctx& c) {
  if (g_shown++ >= 8) return;
  std::printf("  %s %s: r4 %08X r5 %08X r6 %08X r7 %08X\n", t.name, what, c.r4.u32, c.r5.u32, c.r6.u32, c.r7.u32);
  for (uint32_t i = 0, n = 0; i < kSize && n < 6; i += 4) {
    if (std::memcmp(&g_a[i], &g_b[i], 4)) {
      std::printf("    %08X: native %08X own %08X\n", kArena + i, xdk::detail::At32(Mem(g_a).Host(kArena + i)),
                  xdk::detail::At32(Mem(g_b).Host(kArena + i)));
      ++n;
    }
  }
}

uint32_t Resource(std::mt19937_64& rng) { return kResources + 64 * uint32_t(rng() % 200); }

void Compare(const Title& t) {
  const xdk::D3dLayout& l = t.layout;
  std::mt19937_64 rng(std::hash<std::string>{}(t.name));
  int taken[4] = {}, declined[4] = {};
  for (int round = 0; round < 6000; ++round) {
    const int release = round % 3;
    Setup(l, rng, release, 0);
    Ctx c = Entry(rng);
    c.r3.u64 = kDevice;
    const int which = round % 4;
    if (which == 0) {
      const uint32_t stage = uint32_t(rng() % 32), texture = rng() % 4 ? Resource(rng) : 0;
      const uint32_t old = rng() % 4 ? Resource(rng) : 0;
      Put32(g_a, kDevice + l.texture_bound + 4 * stage, old);
      Put32(g_b, kDevice + l.texture_bound + 4 * stage, old);
      c.r4.u64 = stage, c.r5.u64 = texture, c.r6.u64 = rng();
      if (!xdk::D3dSetTexture(Mem(g_a), l, kDevice, stage, texture, c.r6.u64, kStack)) {
        ++declined[0];
        continue;
      }
      ++taken[0];
      t.set_texture(c, Mem(g_b));
      const bool same = Same(kStack - l.texture_record);
      CHECK(same);
      if (!same) Report(t, "SetTexture", c);
    } else if (which == 1) {
      const uint32_t stream = uint32_t(rng() % 16), buffer = rng() % 4 ? Resource(rng) : 0;
      const uint32_t old = rng() % 4 ? Resource(rng) : 0;
      Put32(g_a, kDevice + l.stream_bound + 4 * stream, old);
      Put32(g_b, kDevice + l.stream_bound + 4 * stream, old);
      c.r4.u64 = stream, c.r5.u64 = buffer, c.r6.u64 = uint32_t(rng() % 3 ? rng() % 4096 : rng());
      c.r7.u64 = uint32_t(rng() % 4 ? 4 * (rng() % 64) : rng()), c.r8.u64 = rng();
      if (!xdk::D3dSetStreamSource(Mem(g_a), l, kDevice, stream, buffer, c.r6.u32, c.r7.u32, c.r8.u64, kStack)) {
        ++declined[1];
        continue;
      }
      ++taken[1];
      t.set_stream_source(c, Mem(g_b));
      const bool same = Same(kStack - l.stream_record);
      CHECK(same);
      if (!same) Report(t, "SetStreamSource", c);
    } else {
      const bool mag = which == 3;
      const uint32_t stage = uint32_t(rng() % 32);
      c.r4.u64 = stage, c.r5.u64 = rng() % 2 ? rng() % 4 : rng();
      if (!xdk::D3dSetSamplerFilter(Mem(g_a), l, kDevice, stage, c.r5.u32, mag)) {
        ++declined[which];
        continue;
      }
      ++taken[which];
      (mag ? t.mag_filter : t.min_filter)(c, Mem(g_b));
      const bool same = Same(kStack);
      CHECK(same);
      if (!same) Report(t, mag ? "MagFilter" : "MinFilter", c);
    }
  }
  std::printf("  %s: SetTexture %d (%d declined), SetStreamSource %d (%d), MinFilter %d (%d), MagFilter %d (%d) the "
              "same as its own code\n", t.name, taken[0], declined[0], taken[1], declined[1], taken[2], declined[2],
              taken[3], declined[3]);
  CHECK(taken[0] > 1000 && taken[1] > 1000 && taken[2] > 1000 && taken[3] > 1000);
}

struct Stats {
  double average, median, low10, low1;
};
Stats StatsOf(std::vector<double>& v) {
  std::sort(v.begin(), v.end());
  double sum = 0;
  for (double x : v) sum += x;
  const size_t n = v.size();
  return {sum / n, v[n / 2], v[std::min(n - 1, n * 90 / 100)], v[std::min(n - 1, n * 99 / 100)]};
}
std::chrono::steady_clock::time_point g_start;
bool g_aborted = false;
template <typename F>
void Batches(int calls, std::vector<double>& out, F&& f) {
  out.clear();
  for (int done = 0; done < calls && !g_aborted; done += 256) {
    const auto a = std::chrono::steady_clock::now();
    for (int i = 0; i < 256; ++i) f();
    const auto z = std::chrono::steady_clock::now();
    out.push_back(std::chrono::duration<double, std::nano>(z - a).count() / 256);
    if (z - g_start > std::chrono::seconds(50)) g_aborted = true;
  }
}

// Each binder on a bound slot replaced (SetTexture: a texture over another, an idle one: no record; SetStreamSource
// the same; the filters on stage 3), the same inputs each call.
void Bench(const Title& t, int calls) {
  const xdk::D3dLayout& l = t.layout;
  std::mt19937_64 rng(11);
  Setup(l, rng, 2, 0);
  Put32(g_a, kDevice + l.texture_bound + 12, kResources + 64);
  Put32(g_a, kDevice + l.stream_bound + 12, kResources + 128);
  const xdk::Memory m = Mem(g_a);
  Ctx c = Entry(rng);
  volatile uint32_t sink = 0;
  struct Case {
    const char* name;
    void (*own)(Ctx&, const xdk::Memory&);
    int kind;
  } cases[] = {{"SetTexture", t.set_texture, 0}, {"SetStreamSource", t.set_stream_source, 1},
               {"MinFilter", t.min_filter, 2}, {"MagFilter", t.mag_filter, 3}};
  for (const Case& k : cases) {
    const auto own = [&] {
      c.r1.u64 = kStack, c.r3.u64 = kDevice, c.r4.u64 = 3;
      c.r5.u64 = k.kind == 0 ? kResources + 64 : k.kind == 1 ? kResources + 128 : 2;
      c.r6.u64 = 16, c.r7.u64 = 32, c.r8.u64 = 1;
      k.own(c, m);
      sink = c.r3.u32;
    };
    const auto native = [&] {
      switch (k.kind) {
        case 0: sink = xdk::D3dSetTexture(m, l, kDevice, 3, kResources + 64, 16, kStack); break;
        case 1: sink = xdk::D3dSetStreamSource(m, l, kDevice, 3, kResources + 128, 16, 32, 1, kStack); break;
        default: sink = xdk::D3dSetSamplerFilter(m, l, kDevice, 3, 2, k.kind == 3);
      }
    };
    std::vector<double> o, n;
    o.reserve(calls / 256 + 1), n.reserve(calls / 256 + 1);
    Batches(calls, o, own);
    const auto before = any360::sys::ThreadAllocations();
    Batches(calls, n, native);
    const auto spent = any360::sys::ThreadAllocations() - before;
    if (o.empty() || n.empty()) return;
    const Stats so = StatsOf(o), sn = StatsOf(n);
    const double done = double(n.size()) * 256;
    std::printf("    %-12s %-16s | original %7.2f %7.2f %7.2f %7.2f | Any360 %7.2f %7.2f %7.2f %7.2f | %6.3f B %6.4f "
                "allocs | %6.2fx (median)\n", t.name, k.name, so.average, so.median, so.low10, so.low1, sn.average,
                sn.median, sn.low10, sn.low1, double(spent.bytes) / done, double(spent.count) / done,
                so.median / sn.median);
    const std::string name = std::string(k.name) + " (" + t.name + ")";
    std::printf("  %-40s | %10.2f | %10.2f %9.3f %7.4f | %9.2fx\n", name.c_str(), so.median, sn.median,
                double(spent.bytes) / done, double(spent.count) / done, so.median / sn.median);
  }
  (void)sink;
}

}  // namespace

int main(int argc, char** argv) {
  const bool bench = argc > 1 && std::string(argv[1]) == "--bench";
  const int calls = std::min(argc > 2 ? std::atoi(argv[2]) : 1000000, 8000000);
  if (bench) {
    g_start = std::chrono::steady_clock::now();
    std::printf("xdk_d3d_binder_variants_tests --bench%s%s: ns a call (average, median, 10%% low, 1%% low over batches "
                "of 256), %d calls a variant; original = the title's recompiled function through the ABI\n",
                argc > 3 ? " " : "", argc > 3 ? argv[3] : "", calls);
  }
  for (const Title& t : kTitles) {
    if (bench) {
      Bench(t, calls);
    } else {
      Compare(t);
    }
  }
  if (g_aborted) std::printf("xdk_d3d_binder_variants_tests: stopped at 50 s of wall clock\n");
  std::printf("xdk_d3d_binder_variants_tests: %ld checks, %d failing\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
