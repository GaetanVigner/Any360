// Lua's collector step (any360/xdk/lua_gc.h LuaStep) against the title's own luaC_step with everything it calls once an
// object, down to luaH_getstr and strchr (tools/xdk_title_models.py): heaps of every kind of object, collections from
// their start to their end and from the middle of any part, step after step. Compared after each step: every byte of the
// heap and of both states, and the calls left to the title, in order, with their arguments.
// Control: the native given another amount of work for one step.
// With `cycles`, whole collections one after the other on the same heaps (xdk_lua_gc_cycles.h), 4,000 of them, compared
// after each step the same way.
// Run: xdk_lua_gc_tests <title> [cycles]   (77: the title has none here)
#define NOMINMAX
#include <iterator>

#include "any360/xdk/ppc_model.h"

namespace {
void Callee(any360::xdk::ppc_model::Ctx& ctx, uint32_t address);
}
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) Callee(ctx, address)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xdk_lua_gc_heap.h"
#include "xdk_lua_gc_models.h"
#include "xdk_lua_gc_cycles.h"
#include "xdk_test.h"

namespace {

using namespace lua_heap;
using any360::xdk::ppc_model::Ctx;

constexpr uint32_t kHeapBytes = 0x100000;
Heap g_heap;       // the title's
Memory g_native;
Outside g_sides[2];
World* g_world = nullptr;  // under `cycles`, the side whose memory the title's code runs on
void Callee(Ctx& ctx, uint32_t address) {
  if (g_world)
    Leave(*g_world, ctx, address);
  else
    Leave(g_sides[0], ctx, address);
}

struct Count {
  uint64_t heaps = 0, steps = 0, different = 0, calls = 0, ended = 0, weak = 0, states[5] = {};
};

bool Same() {
  const Memory &a = g_heap.memory, &b = g_native;
  return !std::memcmp(a.Host(0x40000000), b.Host(0x40000000), kHash + 4 * kHashSize - 0x40000000) &&
         !std::memcmp(a.Host(kObjects), b.Host(kObjects), g_heap.end - kObjects) && g_sides[0].notes == g_sides[1].notes;
}

// One heap collected step by step; `wrong`: the native's first step has another amount of work.
void Collect(const TitleModel& model, std::mt19937_64& rng, const Shape& shape, Count& count, bool wrong = false) {
  g_heap.Build(rng, shape);
  const Memory& title = g_heap.memory;
  std::memcpy(g_native.Host(0x40000000), title.Host(0x40000000), kHash + 4 * kHashSize - 0x40000000);
  std::memcpy(g_native.Host(kObjects), title.Host(kObjects), g_heap.end - kObjects);
  if (g_heap.end - kObjects > kHeapBytes) std::abort();
  ++count.heaps;
  for (uint32_t step = 0; step < 4000; ++step) {
    ++count.states[std::min<uint32_t>(title.Host(kGlobalState + lua::kGcState)[0], 4)];
    count.weak += Get(title, kGlobalState + lua::kWeak) != 0;
    for (Outside& o : g_sides) o.notes.clear();
    g_sides[0].heap = g_sides[1].heap = &g_heap, g_sides[0].memory = &title, g_sides[1].memory = &g_native;
    Ctx ctx{};
    ctx.r1.u64 = kTop, ctx.r3.u64 = kState;
    model.run(ctx, title);
    const uint32_t work = kGlobalState + lua::kStepMultiplier, own = Get(g_native, work);
    if (wrong) Put(g_native, work, own + 400);
    any360::xdk::LuaStep(g_native, g_sides[1], kState);
    if (wrong) Put(g_native, work, own);
    ++count.steps, count.calls += g_sides[0].notes.size();
    if (!Same() || ctx.r1.u64 != kTop) {
      ++count.different;
      return;
    }
    if (wrong) return;
    if (title.Host(kGlobalState + lua::kGcState)[0] == lua::kPause) {
      ++count.ended;
      return;
    }
  }
}

void Print(const TitleModel& m, const char* name, const Count& c) {
  std::printf("RESULT|%s|%08X|luaC_step, %s|%llu heaps, %llu steps (by the state they begin in: %llu %llu %llu %llu %llu)|%llu calls "
              "left to the title|%llu collections ended|%llu steps with a weak table|%llu different\n",
              m.title, m.address, name, (unsigned long long)c.heaps, (unsigned long long)c.steps, (unsigned long long)c.states[0],
              (unsigned long long)c.states[1], (unsigned long long)c.states[2], (unsigned long long)c.states[3],
              (unsigned long long)c.states[4], (unsigned long long)c.calls, (unsigned long long)c.ended,
              (unsigned long long)c.weak, (unsigned long long)c.different);
}

void Check(const TitleModel& model) {
  std::mt19937_64 rng(0x824BB158);
  Count whole, middle, control;
  for (uint32_t i = 0; i < 1500; ++i) {
    Shape s;
    s.objects = 1 + uint32_t(rng() % 400);
    Collect(model, rng, s, whole);
    s.collecting = true;
    Collect(model, rng, s, middle);
  }
  for (uint32_t i = 0; i < 300; ++i) {
    Shape s;
    s.objects = 300;
    Collect(model, rng, s, control, true);
  }
  Print(model, "whole collections", whole), Print(model, "from the middle", middle), Print(model, "control: more work", control);
  for (const Count* c : {&whole, &middle}) {
    CHECK(!c->different && c->ended == c->heaps && c->calls > 1000 && c->weak);
    for (uint64_t n : c->states) CHECK(n > 0);
  }
  CHECK(control.different > control.heaps / 2);
}

// The objects a collection starts from: how many of each type.
constexpr std::pair<uint32_t, uint32_t> kRoots[] = {{lua::kTable, 5}, {lua::kFunction, 3}, {lua::kThread, 1}};

// `heaps` heaps of `each` collections; `wrong`: the native's first step of each heap has another amount of work.
void Collections(const TitleModel& model, const TitleModel& mark, const TitleModel& propagate, std::mt19937_64& rng,
                 uint32_t heaps, uint32_t each, Cycles& count, bool wrong) {
  const Memory* const memories[2] = {&g_heap.memory, &g_native};
  World sides[2];
  Plan plan;
  for (uint32_t i = 0; i < 2; ++i)
    sides[i].plan = &plan, sides[i].memory = memories[i], sides[i].mark = &mark, sides[i].propagate = &propagate,
    sides[i].current = &g_world, sides[i].count = &count;
  Cycles native_count;
  sides[1].count = &native_count;
  for (uint32_t h = 0; h < heaps; ++h) {
    Shape shape;
    shape.objects = 200 + uint32_t(rng() % 400);
    shape.thread_one_in = 40, shape.thread_values = 32;
    g_heap.Build(rng, shape);
    if (g_heap.end - kObjects > kHeapBytes) std::abort();
    plan.Take(g_heap, rng);
    std::memcpy(g_native.Host(0x40000000), g_heap.memory.Host(0x40000000), kHash + 4 * kHashSize - 0x40000000);
    std::memcpy(g_native.Host(kObjects), g_heap.memory.Host(kObjects), g_heap.end - kObjects);
    for (World& side : sides) side.dead.clear();
    bool broken = false;
    for (uint32_t c = 0; c < each && !broken; ++c) {
      plan.roots.clear();
      for (const auto& [type, n] : kRoots)
        for (uint32_t i = 0; i < n && !plan.of[type].empty(); ++i)
          plan.roots.push_back(plan.of[type][rng() % plan.of[type].size()]);
      const uint64_t seed = rng();
      for (World& side : sides) {
        std::mt19937_64 same(seed);
        Mutate(*side.memory, plan, side.dead, same);
        side.dead.clear();
      }
      uint32_t step = 0;
      for (; step < 100000; ++step) {
        for (World& side : sides) side.notes.clear();
        g_world = &sides[0];
        Ctx ctx{};
        ctx.r1.u64 = kTop, ctx.r3.u64 = kState;
        model.run(ctx, g_heap.memory);
        g_world = &sides[1];
        const uint32_t work = kGlobalState + lua::kStepMultiplier, own = Get(g_native, work);
        if (wrong && !step) Put(g_native, work, own + 400);
        any360::xdk::LuaStep(g_native, sides[1], kState);
        if (wrong && !step) Put(g_native, work, own);
        g_world = nullptr;
        ++count.steps;
        const Memory &a = g_heap.memory, &b = g_native;
        if (std::memcmp(a.Host(0x40000000), b.Host(0x40000000), kHash + 4 * kHashSize - 0x40000000) ||
            std::memcmp(a.Host(kObjects), b.Host(kObjects), g_heap.end - kObjects) || sides[0].notes != sides[1].notes ||
            ctx.r1.u64 != kTop) {
          ++count.different;
          broken = true;
          break;
        }
        if (g_heap.memory.Host(kGlobalState + lua::kGcState)[0] == lua::kPause) {
          ++count.collections;
          break;
        }
      }
      if (step == 100000) ++count.unfinished, broken = true;
    }
  }
}

void CheckCycles(const TitleModel& model) {
  const TitleModel *mark = nullptr, *propagate = nullptr;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if (std::strcmp(m->title, model.title) || std::strcmp(m->module, model.module)) continue;
    if (m->flag == 7) mark = m;
    if (m->flag == 2) propagate = m;
  }
  CHECK(mark && propagate);
  if (!mark || !propagate) return;
  std::mt19937_64 rng(0x824BB158);
  Cycles count, control;
  Collections(model, *mark, *propagate, rng, 40, 100, count, false);
  Collections(model, *mark, *propagate, rng, 40, 1, control, true);
  std::printf(
      "RESULT|%s|%08X|luaC_step, collections in a row|%llu collections, %llu steps|%llu objects freed, %llu weak entries "
      "cleared, %llu finalisers, %llu threads freed, %llu upvalues closed, %llu string resizes, %llu stack resizes|%llu "
      "unfinished|%llu different|control %llu of 40 different\n",
      model.title, model.address, (unsigned long long)count.collections, (unsigned long long)count.steps,
      (unsigned long long)count.freed, (unsigned long long)count.weak_cleared, (unsigned long long)count.finalised,
      (unsigned long long)count.threads_freed, (unsigned long long)count.upvalues_closed,
      (unsigned long long)count.string_resizes, (unsigned long long)count.stack_resizes,
      (unsigned long long)count.unfinished, (unsigned long long)count.different, (unsigned long long)control.different);
  CHECK(!count.different && !count.unfinished && count.collections == 4000);
  CHECK(count.freed && count.weak_cleared && count.finalised && count.threads_freed && count.upvalues_closed);
  CHECK(count.string_resizes && count.stack_resizes);
  CHECK(control.different > 0);
}

}  // namespace

int main(int argc, char** argv) {
  const bool cycles = argc > 2 && !std::strcmp(argv[2], "cycles");
  const char* const title = argc > 1 ? argv[1] : "";
  uint32_t found = 0;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if ((*title && std::strcmp(title, m->title)) || m->flag) continue;
    Heap native;
    if (!found++) {
      if (!g_heap.Reserve(kHeapBytes) || !native.Reserve(kHeapBytes)) return 1;
      g_native = native.memory;
    }
    if (cycles)
      CheckCycles(*m);
    else
      Check(*m);
  }
  if (!found) {
    std::printf("xdk_lua_gc_tests: no function of %s here\n", title);
    return 77;
  }
  return xdk_test::Finish("xdk_lua_gc_tests");
}
