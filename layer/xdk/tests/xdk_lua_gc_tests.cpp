// Lua's collector step (any360/xdk/lua_gc.h LuaStep) against the title's own luaC_step with everything it calls once an
// object, down to luaH_getstr and strchr (tools/xdk_title_models.py): heaps of every kind of object, collections from
// their start to their end and from the middle of any part, step after step. Compared after each step: every byte of the
// heap and of both states, and the calls left to the title, in order, with their arguments.
// Control: the native given another amount of work for one step.
// Run: xdk_lua_gc_tests <title>   (77: the title has none here)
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
#include "xdk_test.h"

namespace {

using namespace lua_heap;
using any360::xdk::ppc_model::Ctx;

constexpr uint32_t kHeapBytes = 0x100000;
Heap g_heap;       // the title's
Memory g_native;
Outside g_sides[2];
void Callee(Ctx& ctx, uint32_t address) { Leave(g_sides[0], ctx, address); }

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

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "";
  uint32_t found = 0;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if ((*title && std::strcmp(title, m->title)) || m->flag) continue;
    Heap native;
    if (!found++) {
      if (!g_heap.Reserve(kHeapBytes) || !native.Reserve(kHeapBytes)) return 1;
      g_native = native.memory;
    }
    Check(*m);
  }
  if (!found) {
    std::printf("xdk_lua_gc_tests: no function of %s here\n", title);
    return 77;
  }
  return xdk_test::Finish("xdk_lua_gc_tests");
}
