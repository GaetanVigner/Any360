// Lua 5.1.1 heaps as Forza Motorsport 2 lays them out, for the collector's test and bench (any360/xdk/lua_gc.h): every
// kind of object, at random places, each reference to an object of the kind the field holds; and what stands in for the
// functions the collector's step leaves to the title, the same on both sides, each call noted.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "any360/xdk/lua_gc.h"

namespace lua_heap {

using any360::xdk::Memory;
namespace lua = any360::xdk::lua;

constexpr uint32_t kState = 0x40001000, kGlobalState = 0x40002000, kHash = 0x40010000, kHashSize = 256,
                   kObjects = 0x40100000, kStackLow = 0x7F000000, kStackSize = 0x20000, kTop = kStackLow + 0x18000;
constexpr uint32_t kNil = 0x820407A8;  // luaO_nilobject in Forza 2's image, which its luaH_getstr returns at a miss

inline uint32_t Get(const Memory& m, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, m.Host(at), 4);
  return __builtin_bswap32(v);
}
inline void Put(const Memory& m, uint32_t at, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(m.Host(at), &v, 4);
}

struct Shape {
  uint32_t objects = 200, most_nodes = 4, most_array = 12;  // nodes: the log2
  bool collecting = false;  // a collection already under way: any marks, any list
  uint32_t thread_one_in = 200;  // the objects that are threads
  uint32_t thread_values = 1;    // of the values drawn as a thread, one in this many holds one, the others a table
};

struct Heap {
  Memory memory;
  uint32_t end = kObjects;  // the guest bytes used
  std::vector<uint32_t> of[11];  // the objects by type
  struct Placed {
    uint32_t type, at, size;
  };
  std::vector<Placed> placed;  // every object, in the order it was drawn
  uint32_t mode_strings = 0;   // "__mode", which the four modes follow by 32 bytes

  bool Reserve(uint32_t bytes) {
    memory.base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100000000ull, MEM_RESERVE, PAGE_NOACCESS));
    const uint32_t ranges[][2] = {{0x40000000, kObjects - 0x40000000}, {kObjects, bytes}, {kStackLow, kStackSize}, {kNil & ~0xFFFu, 0x1000}};
    for (const auto& r : ranges)
      if (!memory.base || !VirtualAlloc(memory.Host(r[0]), r[1], MEM_COMMIT, PAGE_READWRITE)) return false;
    return true;
  }

  // A heap in memory from `rng`: the state at the start of a collection, or in any part of one.
  void Build(std::mt19937_64& rng, const Shape& shape) {
    const Memory& m = memory;
    const auto random = [&](uint32_t n) { return uint32_t(rng() % n); };
    std::memset(m.Host(0x40000000), 0, kHash + 4 * kHashSize - 0x40000000);
    std::memset(m.Host(kObjects), 0, end - kObjects);
    end = kObjects;
    for (auto& v : of) v.clear();
    // Types and sizes first, then the places in a random order, then the fields.
    struct Object {
      uint32_t type, at, size, a, b, c, d;
    };
    static constexpr uint8_t kMix[] = {4, 4, 4, 4, 5, 5, 5, 5, 5, 6, 6, 6, 10, 10, 7, 9};
    std::vector<Object> objects(shape.objects);
    for (Object& o : objects) {
      o = {kMix[random(16)], 0, 0, random(5), random(5), random(5), random(4)};
      if (random(shape.thread_one_in) == 0) o.type = lua::kThread;
      switch (o.type) {
        case lua::kString: o.size = 17 + (o.a = random(40)); break;
        case lua::kTable: o.a = random(3) ? 0 : random(shape.most_array), o.b = random(shape.most_nodes + 1), o.size = 32 + 16 * o.a + (32u << o.b); break;
        case lua::kFunction: o.b = random(2), o.size = 24 + 16 * o.a; break;
        case lua::kUserdata: o.size = 24 + o.a * 4; break;
        case lua::kPrototype: o.size = 76 + 16 * o.a + 4 * o.b + 4 * o.c + 12 * o.d; break;
        case lua::kUpvalue: o.size = 32; break;
        case lua::kThread: o.a = 40 + random(200), o.b = random(3) ? 8 : 40, o.size = 120 + 16 * o.a + 24 * o.b; break;
      }
    }
    std::vector<uint32_t> order(objects.size());
    for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
    std::shuffle(order.begin(), order.end(), rng);
    for (uint32_t i : order) objects[i].at = end, end += (objects[i].size + 15) & ~15u;
    for (const Object& o : objects) of[o.type].push_back(o.at);
    const auto pick = [&](uint32_t type) {
      return of[type].empty() ? 0 : of[type][random(uint32_t(of[type].size()))];
    };
    const auto value = [&](uint32_t at) {
      uint32_t type = random(4) ? random(10) : lua::kTable;
      if (type == lua::kThread && shape.thread_values > 1 && random(shape.thread_values)) type = lua::kTable;
      const bool object = type >= lua::kString && type <= lua::kThread;
      const uint32_t o = object ? pick(type) : 0;
      Put(m, at, object ? o : uint32_t(rng())), Put(m, at + 4, uint32_t(rng())), Put(m, at + 8, object && !o ? 0 : type > 8 ? 1 : type);
    };
    const uint32_t white = 1 + random(2);
    // __mode's name and three modes, never collected here.
    const uint32_t mode_name = end, modes[] = {end + 32, end + 64, end + 96, end + 128};
    end += 160;
    static constexpr const char* kModes[] = {"k", "v", "vk", "none"};
    mode_strings = mode_name;
    placed.clear();
    for (const Object& o : objects) placed.push_back({o.type, o.at, o.size});
    for (uint32_t i = 0; i < 5; ++i) {
      m.Host(mode_name + 32 * i)[4] = lua::kString, m.Host(mode_name + 32 * i)[5] = 0x20;
      std::strcpy(reinterpret_cast<char*>(m.Host(mode_name + 32 * i + 16)), i ? kModes[i - 1] : "__mode");
    }
    Put(m, mode_name + 8, 0x5A5A5A5A);
    for (const Object& o : objects) {
      uint8_t* const p = m.Host(o.at);
      p[4] = uint8_t(o.type);
      p[5] = uint8_t(shape.collecting ? random(8) ? 1 + random(2) : random(4) ? 4 : 0 : white);
      switch (o.type) {
        case lua::kString:
          Put(m, o.at + 8, uint32_t(rng())), Put(m, o.at + 12, o.a);
          break;
        case lua::kTable: {
          p[7] = uint8_t(o.b);
          if (random(6) == 0) Put(m, o.at + 8, pick(lua::kTable));
          Put(m, o.at + 12, o.at + 32), Put(m, o.at + 28, o.a), Put(m, o.at + 16, o.at + 32 + 16 * o.a);
          for (uint32_t i = 0; i < o.a; ++i) value(o.at + 32 + 16 * i);
          const uint32_t nodes = o.at + 32 + 16 * o.a, count = 1u << o.b, main = 0x5A5A5A5A & (count - 1);
          for (uint32_t i = 0; i < count; ++i) {
            value(nodes + 32 * i), value(nodes + 32 * i + 16);
            if (random(4) == 0) Put(m, nodes + 32 * i + 8, 0);
            if (i && i != main && random(2) == 0) Put(m, nodes + 32 * i + 28, nodes + 32 * (i - 1));  // chains end
          }
          if (count > 1 && main) Put(m, nodes + 32 * main + 28, nodes);
          if (random(3) == 0) {
            const uint32_t n = nodes + 32 * (random(2) ? main : 0), kind = random(5);
            Put(m, n + 16, mode_name), Put(m, n + 24, lua::kString);
            Put(m, n, kind < 4 ? modes[kind] : 0), Put(m, n + 8, kind < 4 ? lua::kString : random(2));
          }
          p[6] = uint8_t(random(4) ? 0 : 8);
          break;
        }
        case lua::kFunction: {
          p[6] = uint8_t(o.b), p[7] = uint8_t(o.a);
          uint32_t env = pick(lua::kTable), proto = pick(lua::kPrototype);
          if (!env) env = o.at;
          if (!proto) proto = o.at;
          Put(m, o.at + 12, env);
          if (o.b) {
            for (uint32_t i = 0; i < o.a; ++i) value(o.at + 24 + 16 * i);
          } else {
            Put(m, o.at + 16, proto);
            for (uint32_t i = 0; i < o.a; ++i) {
              const uint32_t u = pick(lua::kUpvalue);
              Put(m, o.at + 20 + 4 * i, u ? u : o.at);
            }
          }
          break;
        }
        case lua::kUserdata: {
          if (random(2)) Put(m, o.at + 8, pick(lua::kTable));
          const uint32_t env = pick(lua::kTable);
          Put(m, o.at + 12, env ? env : o.at), Put(m, o.at + 16, 4 * o.a);
          break;
        }
        case lua::kPrototype: {
          uint32_t at = o.at + 76;
          Put(m, o.at + 32, random(4) ? pick(lua::kString) : 0);
          Put(m, o.at + 8, at), Put(m, o.at + 40, o.a);
          for (uint32_t i = 0; i < o.a; ++i, at += 16) value(at);
          Put(m, o.at + 28, at), Put(m, o.at + 36, o.b);
          for (uint32_t i = 0; i < o.b; ++i, at += 4) Put(m, at, random(4) ? pick(lua::kString) : 0);
          Put(m, o.at + 16, at), Put(m, o.at + 52, o.c);
          for (uint32_t i = 0; i < o.c; ++i, at += 4) Put(m, at, random(4) ? pick(lua::kPrototype) : 0);
          Put(m, o.at + 24, at), Put(m, o.at + 56, o.d);
          for (uint32_t i = 0; i < o.d; ++i, at += 12) Put(m, at, random(4) ? pick(lua::kString) : 0);
          Put(m, o.at + 44, random(500)), Put(m, o.at + 48, random(500));
          break;
        }
        case lua::kUpvalue:
          value(o.at + 16);
          Put(m, o.at + 8, o.at + 16);
          break;
        case lua::kThread: {
          const uint32_t stack = o.at + 120, calls = stack + 16 * o.a, used = random(o.a / 2) + 1, deep = random(o.b / 2);
          Put(m, o.at + 8, stack + 16 * used), Put(m, o.at + 32, stack), Put(m, o.at + 44, random(3) ? o.a : 131 + random(4000));
          Put(m, o.at + 40, calls), Put(m, o.at + 20, calls + 24 * deep), Put(m, o.at + 48, random(16) ? o.b : 20001);
          for (uint32_t i = 0; i < o.a; ++i) value(stack + 16 * i);
          for (uint32_t i = 0; i <= deep; ++i) Put(m, calls + 24 * i + 8, stack + 16 * (used + random(o.a - used)));
          value(o.at + 72);
          break;
        }
      }
    }
    if (!of[lua::kTable].empty())
      for (uint32_t u : of[lua::kUpvalue])  // open: the value is elsewhere, in a table whose fields are written
        if (random(3) == 0) Put(m, u + 8, Get(m, pick(lua::kTable) + 16));
    // The list of all objects, the strings in their table, some upvalues in a thread's own list.
    uint32_t links[3] = {kGlobalState + lua::kRoot, 0, 0};
    std::vector<uint32_t> buckets(kHashSize);
    for (uint32_t i = 0; i < kHashSize; ++i) buckets[i] = kHash + 4 * i;
    uint32_t open = of[lua::kThread].empty() ? 0 : of[lua::kThread][0] + 104, strings = 0;
    for (uint32_t i = uint32_t(objects.size()); i-- > 0;) {
      const Object& o = objects[order[(i * 7919ull + 13) % order.size()]];
      if (Get(m, o.at) || o.at == links[0] || o.at == open) continue;
      if (o.type == lua::kString) {
        uint32_t& link = buckets[random(kHashSize)];
        Put(m, link, o.at), link = o.at, ++strings;
      } else if (o.type == lua::kUpvalue && open && random(4) == 0) {
        Put(m, open, o.at), open = o.at;
      } else {
        Put(m, links[0], o.at), links[0] = o.at;
      }
    }
    Put(m, kState + lua::kGlobal, kGlobalState);
    const uint32_t g = kGlobalState;
    Put(m, g + lua::kHash, kHash), Put(m, g + lua::kHashSize, kHashSize), Put(m, g + lua::kStrings, random(2) ? strings : random(100));
    m.Host(g + lua::kCurrentWhite)[0] = uint8_t(white);
    Put(m, g + lua::kBuffer, end), Put(m, g + lua::kBufferSize, random(200));
    Put(m, g + lua::kTotalBytes, end - kObjects), Put(m, g + lua::kThreshold, end - kObjects - random(5000));
    Put(m, g + lua::kEstimate, end - kObjects), Put(m, g + lua::kPausePercent, 200), Put(m, g + lua::kModeName, mode_name);
    Put(m, g + lua::kStepMultiplier, 200), Put(m, g + lua::kDebt, random(3000));
    Put(m, g + lua::kSweepAt, g + lua::kRoot);
    if (!shape.collecting) return;
    m.Host(g + lua::kGcState)[0] = uint8_t(random(5));
    if (random(8) == 0) Put(m, g + lua::kSweepStringsAt, random(kHashSize));
    Put(m, g + lua::kStepMultiplier, random(16) ? 1 + random(400) : 0);
    Put(m, g + lua::kFinalised, random(3));
    for (uint32_t i = 0; i < 6; ++i) Gray(m, random(1u << 30));
  }

  // One object, by a number, gray and first on the list when it is white.
  void Gray(const Memory& m, uint32_t number) const {
    static constexpr uint32_t kGrayTypes[][2] = {{lua::kTable, 24}, {lua::kFunction, 8}, {lua::kPrototype, 68}, {lua::kThread, 108}};
    const auto& [type, link] = kGrayTypes[number & 3];
    if (of[type].empty()) return;
    const uint32_t o = of[type][(number >> 2) % of[type].size()];
    uint8_t& marked = m.Host(o)[5];
    if (!(marked & 3)) return;
    marked &= 0xFC;
    Put(m, o + link, Get(m, kGlobalState + lua::kGray)), Put(m, kGlobalState + lua::kGray, o);
  }
};

// What the step leaves to the title, on one side.
struct Outside {
  enum What : uint32_t { kMarkRoot, kAtomic, kFinalise, kResizeStrings, kTooBig, kRealloc, kResizeCalls, kResizeStack,
                         kFreeUpvalue, kFreePrototype, kFreeThread, kFreeClosure, kFreeTable };
  struct Note {
    uint32_t what, a, b, c, d;
    friend bool operator==(const Note&, const Note&) = default;
  };
  const Heap* heap = nullptr;
  const Memory* memory = nullptr;
  std::vector<Note> notes;
  bool noting = true;

  uint32_t Call(What what, uint32_t a, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0) {
    const Memory& m = *memory;
    const uint32_t g = kGlobalState;
    if (noting) notes.push_back({what, a, b, c, d});
    const auto bytes = [&](uint32_t n) { Put(m, g + lua::kTotalBytes, Get(m, g + lua::kTotalBytes) - n); };
    switch (what) {
      case kMarkRoot:
        for (uint32_t k : {lua::kGray, lua::kGrayAgain, lua::kWeak}) Put(m, g + k, 0);
        for (uint32_t i = 0; i < 12; ++i) heap->Gray(m, i * 0x9E3779B9u);
        m.Host(g + lua::kGcState)[0] = lua::kPropagate;
        return 0;
      case kAtomic:
        Put(m, g + lua::kWeak, 0), Put(m, g + lua::kSweepStringsAt, 0), Put(m, g + lua::kSweepAt, g + lua::kRoot);
        Put(m, g + lua::kEstimate, Get(m, g + lua::kTotalBytes));
        m.Host(g + lua::kCurrentWhite)[0] ^= 3, m.Host(g + lua::kGcState)[0] = lua::kSweepStrings;
        return 0;
      case kFinalise: Put(m, g + lua::kFinalised, Get(m, g + lua::kFinalised) - 1); return 0;
      case kResizeStrings: Put(m, g + lua::kHashSize, b); return 0;
      case kTooBig: return 0;
      case kRealloc:
        bytes(c - d);
        if (!d) Put(m, b + 8, 0xDDDDDDDD);
        return b;
      case kResizeCalls: Put(m, a + 48, b); return 0;
      case kResizeStack: Put(m, a + 44, b + 6); return 0;
      default:
        bytes(32), Put(m, b + 8, 0xDDDDDDDD);
        return 0;
    }
  }
  void MarkRoot(uint32_t l) { Call(kMarkRoot, l); }
  void Atomic(uint32_t l) { Call(kAtomic, l); }
  void Finalise(uint32_t l) { Call(kFinalise, l); }
  void ResizeStrings(uint32_t l, uint32_t size) { Call(kResizeStrings, l, size); }
  uint32_t TooBig(uint32_t l) { return Call(kTooBig, l); }
  uint32_t Realloc(uint32_t l, uint32_t block, uint32_t from, uint32_t to) { return Call(kRealloc, l, block, from, to); }
  void ResizeCalls(uint32_t l, uint32_t size) { Call(kResizeCalls, l, size); }
  void ResizeStack(uint32_t l, uint32_t size) { Call(kResizeStack, l, size); }
  void FreeUpvalue(uint32_t l, uint32_t o) { Call(kFreeUpvalue, l, o); }
  void FreePrototype(uint32_t l, uint32_t o) { Call(kFreePrototype, l, o); }
  void FreeThread(uint32_t l, uint32_t o) { Call(kFreeThread, l, o); }
  void FreeClosure(uint32_t l, uint32_t o) { Call(kFreeClosure, l, o); }
  void FreeTable(uint32_t l, uint32_t o) { Call(kFreeTable, l, o); }
};

// The title's functions the step calls, by their address in Forza Motorsport 2.
template <class Side, class Ctx>
void Leave(Side& outside, Ctx& ctx, uint32_t address) {
  using O = Outside;
  static constexpr struct {
    uint32_t address;
    O::What what;
    int arguments;
  } kFunctions[] = {{0x824BAD00, O::kMarkRoot, 1},    {0x824BADD8, O::kAtomic, 1},        {0x824BAB50, O::kFinalise, 1},
                    {0x824BF370, O::kResizeStrings, 2}, {0x824C0298, O::kTooBig, 1},      {0x824C02C8, O::kRealloc, 4},
                    {0x824B89E8, O::kResizeCalls, 2}, {0x824B88A8, O::kResizeStack, 2},   {0x824BF8D8, O::kFreeUpvalue, 2},
                    {0x824BFA88, O::kFreePrototype, 2}, {0x824B9C08, O::kFreeThread, 2},  {0x824BFB60, O::kFreeClosure, 2},
                    {0x824BE988, O::kFreeTable, 2}};
  for (const auto& f : kFunctions) {
    if (f.address != address) continue;
    const uint32_t r = outside.Call(f.what, ctx.r3.u32, f.arguments > 1 ? ctx.r4.u32 : 0, f.arguments > 2 ? ctx.r5.u32 : 0,
                                    f.arguments > 3 ? ctx.r6.u32 : 0);
    for (auto* v : {&ctx.r0, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12}) v->u64 = 0xDEAD00000BADull;
    ctx.r3.u64 = r;
    return;
  }
  std::printf("a call of %08X, which this program does not know\n", address);
  std::abort();
}

}  // namespace lua_heap
