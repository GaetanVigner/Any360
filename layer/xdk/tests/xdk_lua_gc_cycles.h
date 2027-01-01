// Whole collections one after the other on the same heap (xdk_lua_gc_tests <title> cycles). What the step leaves to the
// title does here what Lua 5.1.1 does: markroot from a set of roots, atomic (open upvalues, the weak and gray-again
// lists, finalisers taken apart, weak tables cleared, the white flipped), GCTM, the frees and the resizes. The marking
// inside them is the title's own reallymarkobject and propagatemark, on each side's memory. Between two collections the
// dead objects are allocated again where they were and references are rewritten.
#pragma once

#include <random>
#include <unordered_map>
#include <vector>

#include "xdk_lua_gc_heap.h"

namespace lua_heap {

// Where the stand-ins run the title's functions: below the frames of the step they were called from.
constexpr uint32_t kStandInStack = 0x8000;

struct Cycles {
  uint64_t collections = 0, steps = 0, different = 0, unfinished = 0, freed = 0, weak_cleared = 0, finalised = 0,
           threads_freed = 0, upvalues_closed = 0, string_resizes = 0, stack_resizes = 0;
};

// The objects a heap was built with, their first bytes, and what a collection starts from.
struct Plan {
  struct Open {
    uint32_t upvalue, thread, slot;
  };
  std::vector<Heap::Placed> objects;
  std::unordered_map<uint32_t, uint32_t> sizes;
  std::vector<uint32_t> of[11];
  std::vector<Open> open;
  std::unordered_map<uint32_t, uint32_t> owner;  // an open upvalue's place in `open`
  std::vector<uint32_t> roots;
  std::vector<uint8_t> pristine;
  uint32_t mode_strings = 0, end = 0;

  void Take(Heap& heap, std::mt19937_64& rng) {
    const Memory& m = heap.memory;
    objects = heap.placed, mode_strings = heap.mode_strings, end = heap.end;
    sizes.clear(), open.clear(), owner.clear(), roots.clear();
    for (uint32_t t = 0; t < 11; ++t) of[t] = heap.of[t];
    for (const Heap::Placed& o : objects) sizes[o.at] = o.size;
    for (uint32_t u : of[lua::kUpvalue]) {
      Put(m, u + 8, u + 16);
      if (of[lua::kThread].empty() || rng() % 4) continue;
      const uint32_t thread = of[lua::kThread][rng() % of[lua::kThread].size()];
      const uint32_t used = (Get(m, thread + 8) - Get(m, thread + 32)) / 16;
      owner[u] = uint32_t(open.size());
      open.push_back({u, thread, Get(m, thread + 32) + 16 * uint32_t(rng() % used)});
    }
    pristine.assign(m.Host(kObjects), m.Host(kObjects) + (end - kObjects));
  }
};

// One side's environment: what the step leaves to the title.
struct World {
  const Plan* plan = nullptr;
  const Memory* memory = nullptr;
  const TitleModel* mark = nullptr;       // reallymarkobject(g, o)
  const TitleModel* propagate = nullptr;  // propagatemark(g)
  World** current = nullptr;              // the side whose memory the title's models run on
  std::vector<Outside::Note> notes;
  std::vector<uint32_t> dead;
  Cycles* count = nullptr;

  uint32_t Get32(uint32_t at) const { return Get(*memory, at); }
  void Put32(uint32_t at, uint32_t v) const { Put(*memory, at, v); }
  uint8_t& Byte(uint32_t at) const { return *memory->Host(at); }
  uint32_t Global(uint32_t field) const { return Get32(kGlobalState + field); }
  void SetGlobal(uint32_t field, uint32_t v) const { Put32(kGlobalState + field, v); }

  void Model(const TitleModel& model, uint32_t r3, uint32_t r4) {
    World* const before = *current;
    *current = this;
    any360::xdk::ppc_model::Ctx ctx{};
    ctx.r1.u64 = kTop - kStandInStack, ctx.r3.u64 = r3, ctx.r4.u64 = r4;
    model.run(ctx, *memory);
    *current = before;
  }
  bool White(uint32_t o) const { return Byte(o + 5) & lua::kWhites; }
  uint8_t NewWhite(uint32_t o) const {
    return uint8_t((Byte(o + 5) & ~(lua::kWhites | lua::kBlack)) | (Byte(kGlobalState + lua::kCurrentWhite) & lua::kWhites));
  }
  void Mark(uint32_t o) {
    if (White(o)) Model(*mark, kGlobalState, o);
  }
  void MarkValue(uint32_t value) {
    if (int32_t(Get32(value + 8)) >= int32_t(lua::kString)) Mark(Get32(value));
  }
  void PropagateAll() {
    while (Global(lua::kGray)) Model(*propagate, kGlobalState, 0);
  }
  bool Finalisable(uint32_t o) const { return Get32(o + 8) && (o >> 4 & 1); }
  bool Cleared(uint32_t value, bool key) {
    const uint32_t type = Get32(value + 8);
    if (int32_t(type) < int32_t(lua::kString) || type == lua::kDeadKey) return false;
    const uint32_t o = Get32(value);
    if (type == lua::kString) return Byte(o + 5) &= uint8_t(~lua::kWhites), false;
    return White(o) || (type == lua::kUserdata && !key && (Byte(o + 5) & 8));
  }

  void MarkRoot(uint32_t l) {
    Note(Outside::kMarkRoot, l);
    for (uint32_t field : {lua::kGray, lua::kGrayAgain, lua::kWeak}) SetGlobal(field, 0);
    for (uint32_t root : plan->roots) Mark(root);
    Byte(kGlobalState + lua::kGcState) = lua::kPropagate;
  }
  void Atomic(uint32_t l) {
    Note(Outside::kAtomic, l);
    for (const Plan::Open& o : plan->open)
      if (!White(o.upvalue) && Get32(o.upvalue + 8) == o.slot) MarkValue(o.slot);
    PropagateAll();
    for (uint32_t list : {lua::kWeak, lua::kGrayAgain}) {
      SetGlobal(lua::kGray, Global(list)), SetGlobal(list, 0);
      PropagateAll();
    }
    for (uint32_t link = kGlobalState + lua::kRoot; const uint32_t o = Get32(link);) {
      if (Byte(o + 4) != lua::kUserdata || !White(o) || (Byte(o + 5) & 8) || !Finalisable(o)) {
        link = o;
        continue;
      }
      Byte(o + 5) |= 8;
      Put32(link, Get32(o));
      if (const uint32_t last = Global(lua::kFinalised)) {
        Put32(o, Get32(last)), Put32(last, o);
      } else {
        Put32(o, o);
      }
      SetGlobal(lua::kFinalised, o);
    }
    if (const uint32_t last = Global(lua::kFinalised)) {
      uint32_t o = last;
      do {
        o = Get32(o);
        Byte(o + 5) = NewWhite(o);
        Mark(o);
      } while (o != last);
      PropagateAll();
    }
    for (uint32_t t = Global(lua::kWeak); t; t = Get32(t + 24)) {
      for (uint32_t i = 0, v = Get32(t + 12); i < Get32(t + 28); ++i, v += 16)
        if (Cleared(v, false)) Put32(v + 8, 0), ++count->weak_cleared;
      for (uint32_t i = 0, n = Get32(t + 16); i < 1u << Byte(t + 7); ++i, n += 32) {
        if (!Get32(n + 8) || !(Cleared(n + 16, true) || Cleared(n, false))) continue;
        Put32(n + 8, 0), ++count->weak_cleared;
        if (int32_t(Get32(n + 24)) >= int32_t(lua::kString)) Put32(n + 24, lua::kDeadKey);
      }
    }
    Byte(kGlobalState + lua::kCurrentWhite) ^= uint8_t(lua::kWhites);
    SetGlobal(lua::kSweepStringsAt, 0), SetGlobal(lua::kSweepAt, kGlobalState + lua::kRoot);
    SetGlobal(lua::kEstimate, Global(lua::kTotalBytes));
    Byte(kGlobalState + lua::kGcState) = lua::kSweepStrings;
  }
  void Finalise(uint32_t l) {
    Note(Outside::kFinalise, l);
    const uint32_t last = Global(lua::kFinalised), o = Get32(last);
    if (o == last)
      SetGlobal(lua::kFinalised, 0);
    else
      Put32(last, Get32(o));
    Put32(o, Global(lua::kRoot)), SetGlobal(lua::kRoot, o);
    Byte(o + 5) = NewWhite(o);
    ++count->finalised;
  }
  void ResizeStrings(uint32_t l, uint32_t size) {
    Note(Outside::kResizeStrings, l, size);
    const uint32_t old = Global(lua::kHashSize);
    for (uint32_t i = size; i < old; ++i) {
      for (uint32_t o = Get32(kHash + 4 * i), next; o; o = next) {
        next = Get32(o);
        const uint32_t bucket = kHash + 4 * (i % size);
        Put32(o, Get32(bucket)), Put32(bucket, o);
      }
      Put32(kHash + 4 * i, 0);
    }
    SetGlobal(lua::kHashSize, size);
    ++count->string_resizes;
  }
  uint32_t TooBig(uint32_t l) { return Note(Outside::kTooBig, l), 0; }
  void Free(uint32_t o, uint32_t bytes) {
    SetGlobal(lua::kTotalBytes, Global(lua::kTotalBytes) - bytes);
    Put32(o + 8, 0xDDDDDDDD);
    dead.push_back(o);
    ++count->freed;
  }
  uint32_t Realloc(uint32_t l, uint32_t block, uint32_t from, uint32_t to) {
    Note(Outside::kRealloc, l, block, from, to);
    if (to)
      SetGlobal(lua::kTotalBytes, Global(lua::kTotalBytes) - (from - to));
    else
      Free(block, from);
    return block;
  }
  void ResizeCalls(uint32_t l, uint32_t size) {
    Note(Outside::kResizeCalls, l, size);
    Put32(l + 48, size);
    ++count->stack_resizes;
  }
  void ResizeStack(uint32_t l, uint32_t size) {
    Note(Outside::kResizeStack, l, size);
    Put32(l + 44, size + 6);
    ++count->stack_resizes;
  }
  void Dead(Outside::What what, uint32_t l, uint32_t o) {
    Note(what, l, o);
    Free(o, plan->sizes.at(o));
  }
  void FreeUpvalue(uint32_t l, uint32_t o) { Dead(Outside::kFreeUpvalue, l, o); }
  void FreePrototype(uint32_t l, uint32_t o) { Dead(Outside::kFreePrototype, l, o); }
  void FreeClosure(uint32_t l, uint32_t o) { Dead(Outside::kFreeClosure, l, o); }
  void FreeTable(uint32_t l, uint32_t o) { Dead(Outside::kFreeTable, l, o); }
  void FreeThread(uint32_t l, uint32_t thread) {
    for (uint32_t u = Get32(thread + 104), next; u; u = next) {
      next = Get32(u);
      const uint32_t v = Get32(u + 8);
      for (uint32_t i = 0; i < 16; i += 4) Put32(u + 16 + i, Get32(v + i));
      Put32(u + 8, u + 16);
      Put32(u, Global(lua::kRoot)), SetGlobal(lua::kRoot, u);
      ++count->upvalues_closed;
    }
    ++count->threads_freed;
    Dead(Outside::kFreeThread, l, thread);
  }

  void Note(Outside::What what, uint32_t a, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0) {
    notes.push_back({what, a, b, c, d});
  }
  // The title's code leaves a call here (Leave).
  uint32_t Call(Outside::What what, uint32_t a, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0) {
    switch (what) {
      case Outside::kMarkRoot: MarkRoot(a); return 0;
      case Outside::kAtomic: Atomic(a); return 0;
      case Outside::kFinalise: Finalise(a); return 0;
      case Outside::kResizeStrings: ResizeStrings(a, b); return 0;
      case Outside::kTooBig: return TooBig(a);
      case Outside::kRealloc: return Realloc(a, b, c, d);
      case Outside::kResizeCalls: ResizeCalls(a, b); return 0;
      case Outside::kResizeStack: ResizeStack(a, b); return 0;
      case Outside::kFreeUpvalue: FreeUpvalue(a, b); return 0;
      case Outside::kFreePrototype: FreePrototype(a, b); return 0;
      case Outside::kFreeThread: FreeThread(a, b); return 0;
      case Outside::kFreeClosure: FreeClosure(a, b); return 0;
      case Outside::kFreeTable: FreeTable(a, b); return 0;
    }
    return 0;
  }
};

// Between two collections, on one memory: the dead allocated again, references rewritten, every list made again.
inline void Mutate(const Memory& m, const Plan& plan, const std::vector<uint32_t>& dead, std::mt19937_64& rng) {
  const auto random = [&](uint32_t n) { return uint32_t(rng() % n); };
  const auto pick = [&](uint32_t type, uint32_t otherwise) {
    return plan.of[type].empty() ? otherwise : plan.of[type][random(uint32_t(plan.of[type].size()))];
  };
  const auto value = [&](uint32_t at) {
    uint32_t type = random(4) ? random(9) : lua::kTable;
    if (type == lua::kThread && random(32)) type = lua::kTable;
    if (type >= lua::kString) {
      if (const uint32_t o = pick(type, 0)) return Put(m, at, o), Put(m, at + 8, type);
    }
    Put(m, at, uint32_t(rng())), Put(m, at + 8, type < lua::kString ? type : 0);
  };
  const auto restore = [&](uint32_t at) {
    std::memcpy(m.Host(at), plan.pristine.data() + (at - kObjects), plan.sizes.at(at));
  };
  for (uint32_t o : dead) restore(o);
  for (uint32_t t : plan.of[lua::kThread]) restore(t);
  const uint32_t mode_name = plan.mode_strings;
  for (const Heap::Placed& o : plan.objects) {
    if (random(4)) continue;
    switch (o.type) {
      case lua::kTable: {
        const uint32_t array = Get(m, o.at + 28), nodes = Get(m, o.at + 16);
        m.Host(o.at)[6] = 0;
        Put(m, o.at + 8, random(6) ? 0 : pick(lua::kTable, 0));
        for (uint32_t i = 0; i < array; ++i) value(Get(m, o.at + 12) + 16 * i);
        for (uint32_t i = 0; i < 1u << m.Host(o.at)[7]; ++i) {
          const uint32_t n = nodes + 32 * i;
          if (Get(m, n + 16) == mode_name) continue;
          value(n), value(n + 16);
        }
        break;
      }
      case lua::kFunction:
        Put(m, o.at + 12, pick(lua::kTable, o.at));
        if (m.Host(o.at)[6]) {
          for (uint32_t i = 0; i < m.Host(o.at)[7]; ++i) value(o.at + 24 + 16 * i);
        } else {
          for (uint32_t i = 0; i < m.Host(o.at)[7]; ++i) Put(m, o.at + 20 + 4 * i, pick(lua::kUpvalue, o.at));
        }
        break;
      case lua::kUserdata:
        Put(m, o.at + 8, random(2) ? pick(lua::kTable, 0) : 0);
        Put(m, o.at + 12, pick(lua::kTable, o.at));
        break;
      case lua::kUpvalue: value(o.at + 16); break;
      case lua::kThread:
        for (uint32_t at = Get(m, o.at + 32); at < Get(m, o.at + 40); at += 16) value(at);
        break;
    }
  }
  const uint32_t white = m.Host(kGlobalState + lua::kCurrentWhite)[0];
  uint32_t root = kGlobalState + lua::kRoot, strings = 0;
  std::memset(m.Host(kHash), 0, 4 * kHashSize);
  for (uint32_t t : plan.of[lua::kThread]) Put(m, t + 104, 0);
  for (const Heap::Placed& o : plan.objects) {
    m.Host(o.at)[5] = uint8_t((m.Host(o.at)[5] & 8) | (white & lua::kWhites));
    if (o.type == lua::kString) {
      const uint32_t bucket = kHash + 4 * random(kHashSize);
      Put(m, o.at, Get(m, bucket)), Put(m, bucket, o.at), ++strings;
    } else if (const auto open = plan.owner.find(o.at); open != plan.owner.end()) {
      const Plan::Open& u = plan.open[open->second];
      Put(m, u.upvalue + 8, u.slot);
      Put(m, u.upvalue, Get(m, u.thread + 104)), Put(m, u.thread + 104, u.upvalue);
    } else {
      Put(m, root, o.at), root = o.at;
    }
  }
  Put(m, root, 0);
  // A finaliser runs once in an object's life: one that survived may be allocated anew.
  for (uint32_t u : plan.of[lua::kUserdata])
    if (!random(4)) m.Host(u)[5] &= uint8_t(~8);
  const uint32_t g = kGlobalState, bytes = plan.end - kObjects;
  Put(m, g + lua::kHashSize, kHashSize), Put(m, g + lua::kStrings, random(2) ? strings : random(100));
  Put(m, g + lua::kBufferSize, random(200));
  Put(m, g + lua::kTotalBytes, bytes), Put(m, g + lua::kThreshold, bytes - random(5000));
  Put(m, g + lua::kEstimate, bytes), Put(m, g + lua::kPausePercent, 100 + random(200));
  Put(m, g + lua::kStepMultiplier, random(64) ? 50 + random(400) : 0), Put(m, g + lua::kDebt, random(3000));
  Put(m, g + lua::kGray, 0), Put(m, g + lua::kGrayAgain, 0), Put(m, g + lua::kWeak, 0), Put(m, g + lua::kFinalised, 0);
}

}  // namespace lua_heap
