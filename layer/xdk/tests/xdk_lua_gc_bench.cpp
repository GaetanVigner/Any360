// Lua's collector step: a whole collection by the title's own code and by the native, on the same heaps, nanoseconds an
// object; and the least a collector does, for the bound: each object's mark and link read and its mark written, in an order
// known beforehand (no list to follow, no field read, nothing marked). `chase` is the sweep's own floor: the root list and
// the string buckets followed in their order, each link known only once the object before is read, its mark written.
// `lines` counts the 64-byte lines a collection cannot leave untouched: each object's header for the sweep, and every
// line of each object that survives (a string's header only) for the marking.
// Run: xdk_lua_gc_bench [title] [runs]
#define NOMINMAX
#include <chrono>
#include <iterator>
#include <unordered_set>

#include "any360/sys/alloc_meter.h"
#include "any360/xdk/ppc_model.h"

namespace {
void Callee(any360::xdk::ppc_model::Ctx& ctx, uint32_t address);
}
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) Callee(ctx, address)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xdk_lua_gc_heap.h"
#include "xdk_lua_gc_models.h"

namespace {

using namespace lua_heap;
using any360::xdk::ppc_model::Ctx;
Heap g_heap;
Outside g_outside;
volatile uint32_t g_sink = 0;
void Callee(Ctx& ctx, uint32_t address) { Leave(g_outside, ctx, address); }

template <class F>
double Nanoseconds(F&& f) {
  const auto start = std::chrono::steady_clock::now();
  f();
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
}

// Every object on the sweep's lists, followed link by link.
uint32_t Chase(const Memory& m, uint32_t link) {
  uint32_t sum = 0;
  while (const uint32_t o = Get(m, link)) {
    uint8_t* const p = m.Host(o);
    if (p[4] == lua::kThread) sum += Chase(m, o + 104);
    sum += p[5];
    p[5] = uint8_t(sum);
    link = o;
  }
  return sum;
}

struct Lines {
  double sweep, mark;  // an object
};
// Of the heap as built, `dead`: the objects one collection frees.
Lines Count(const Heap& heap, const std::unordered_set<uint32_t>& dead) {
  std::unordered_set<uint32_t> sweep, mark;
  for (const Heap::Placed& o : heap.placed) {
    sweep.insert(o.at / 64);
    if (dead.count(o.at)) continue;
    const uint32_t size = o.type == lua::kString ? 16 : o.size;
    for (uint32_t line = o.at / 64; line <= (o.at + size - 1) / 64; ++line) mark.insert(line);
  }
  return {double(sweep.size()) / heap.placed.size(), double(mark.size()) / heap.placed.size()};
}

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "forza2";
  const int runs = argc > 2 ? std::max(1, std::atoi(argv[2])) : 15;
  const TitleModel* model = kTitleModels;
  while (model->title && (std::strcmp(title, model->title) || model->flag)) ++model;
  if (!model->title) {
    std::printf("xdk_lua_gc_bench: no function of %s here\n", title);
    return 77;
  }
  if (!g_heap.Reserve(0x4000000)) return 1;
  const Memory& m = g_heap.memory;
  std::printf("xdk_lua_gc_bench: %s %08X, whole collections, %d runs, ns an object, median\n  %8s %9s | %8s %8s %6s | %8s %8s | %8s | %11s %10s | %s\n",
              model->title, model->address, runs, "objects", "bytes", "title", "native", "x", "least", "bound x", "chase",
              "sweep lines", "mark lines", "allocated");
  for (const uint32_t objects : {1000u, 10000u, 100000u}) {
    std::mt19937_64 rng(objects);
    Shape shape;
    shape.objects = objects;
    g_heap.Build(rng, shape);
    const uint32_t head = kHash + 4 * kHashSize - 0x40000000, bytes = g_heap.end - kObjects;
    const std::vector<uint8_t> states(m.Host(0x40000000), m.Host(0x40000000) + head), heap(m.Host(kObjects), m.Host(kObjects) + bytes);
    g_outside.heap = &g_heap, g_outside.memory = &m, g_outside.noting = false;
    std::vector<uint32_t> all;
    for (const auto& v : g_heap.of) all.insert(all.end(), v.begin(), v.end());
    std::sort(all.begin(), all.end());
    std::vector<double> times[4];
    uint64_t allocated = 0;
    const auto restore = [&] {
      std::memcpy(m.Host(0x40000000), states.data(), head), std::memcpy(m.Host(kObjects), heap.data(), bytes);
    };
    const auto collect = [&](auto&& step) {
      do step();
      while (m.Host(kGlobalState + lua::kGcState)[0] != lua::kPause);
    };
    restore();
    g_outside.notes.clear(), g_outside.noting = true;
    collect([&] { any360::xdk::LuaStep(m, g_outside, kState); });
    std::unordered_set<uint32_t> dead;
    for (const Outside::Note& n : g_outside.notes) {
      if (n.what >= Outside::kFreeUpvalue) dead.insert(n.b);
      if (n.what == Outside::kRealloc && !n.d) dead.insert(n.b);
    }
    g_outside.noting = false;
    const Lines lines = Count(g_heap, dead);
    for (int r = 0; r < runs; ++r) {
      restore();
      times[0].push_back(Nanoseconds([&] {
        collect([&] {
          Ctx ctx;
          ctx.r1.u64 = kTop, ctx.r3.u64 = kState;
          model->run(ctx, m);
        });
      }));
      restore();
      const auto before = any360::sys::ThreadAllocations();
      const double ns = Nanoseconds([&] { collect([&] { any360::xdk::LuaStep(m, g_outside, kState); }); });
      allocated += (any360::sys::ThreadAllocations() - before).bytes;
      times[1].push_back(ns);
      restore();
      times[2].push_back(Nanoseconds([&] {
        uint32_t sum = 0;
        for (uint32_t at : all) {
          uint32_t next;
          std::memcpy(&next, m.base + at, 4), sum += next + m.base[at + 5];
          m.base[at + 5] = uint8_t(sum);
        }
        g_sink = sum;
      }));
      restore();
      times[3].push_back(Nanoseconds([&] {
        uint32_t sum = Chase(m, kGlobalState + lua::kRoot);
        for (uint32_t i = 0; i < kHashSize; ++i) sum += Chase(m, kHash + 4 * i);
        g_sink = sum;
      }));
    }
    double median[4];
    for (int k = 0; k < 4; ++k) std::sort(times[k].begin(), times[k].end()), median[k] = times[k][times[k].size() / 2] / objects;
    std::printf("  %8u %9u | %8.2f %8.2f %6.2f | %8.2f %8.2f | %8.2f | %11.2f %10.2f | %llu B\n", objects, bytes, median[0],
                median[1], median[0] / median[1], median[2], median[0] / median[2], median[3], lines.sweep, lines.mark,
                (unsigned long long)allocated);
  }
  return 0;
}
