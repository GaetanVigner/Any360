// Lua 5.1.1's collector as Forza Motorsport 2 links it (lua_Number a double: TValue 16 bytes, Node 32): luaC_step with
// what runs once an object inside it: singlestep, propagatemark and its four traversals, reallymarkobject, sweeplist, and
// luaT_gettm and luaH_getstr for the metatable's __mode.
//
// The gray lists keep the title's order, object by object. What runs once a cycle or frees memory stays the title's,
// through `Calls`; the state is in guest memory before each of them, as a finaliser runs Lua code and may not return.
//   void MarkRoot(uint32_t L); void Atomic(uint32_t L); void Finalise(uint32_t L);       (markroot, atomic, GCTM)
//   void ResizeStrings(uint32_t L, uint32_t size); uint32_t TooBig(uint32_t L);          (luaS_resize, luaM_toobig)
//   uint32_t Realloc(uint32_t L, uint32_t block, uint32_t old_size, uint32_t size);      (luaM_realloc_)
//   void ResizeCalls(uint32_t L, uint32_t size); void ResizeStack(uint32_t L, uint32_t size);
//   void FreeUpvalue / FreePrototype / FreeThread / FreeClosure / FreeTable(uint32_t L, uint32_t object);
//
// The memory is a Memory, or any type with `base`, `Host(at)` and `Host(at, size)`: every access of more than
// lua::kHeader bytes from a pointer's start names its size, so that a copy of the memory can be made as it is reached.
#pragma once

#include <xmmintrin.h>

#include <algorithm>
#include <cstdint>

#include "xapi.h"

namespace any360::xdk {

namespace lua {
constexpr uint32_t kNext = 0, kType = 4, kMarked = 5;  // the common header
constexpr uint32_t kGlobal = 16;                       // lua_State's global_State
enum Type : uint32_t { kString = 4, kTable, kFunction, kUserdata, kThread, kPrototype, kUpvalue, kDeadKey };
constexpr uint32_t kWhites = 3, kBlack = 4, kWeakKey = 8, kWeakValue = 16;
enum State : uint32_t { kPause, kPropagate, kSweepStrings, kSweep, kFinalise };

// global_State's fields.
constexpr uint32_t kHash = 0, kStrings = 4, kHashSize = 8, kCurrentWhite = 20, kGcState = 21, kSweepStringsAt = 24,
                   kRoot = 28, kSweepAt = 32, kGray = 36, kGrayAgain = 40, kWeak = 44, kFinalised = 48, kBuffer = 52,
                   kBufferSize = 60, kThreshold = 64, kTotalBytes = 68, kEstimate = 72, kDebt = 76, kPausePercent = 80,
                   kStepMultiplier = 84, kModeName = 200;
constexpr uint32_t kSweepAll = 0xFFFFFFFD, kSweepStep = 40, kSweepCost = 10, kFinaliseCost = 100, kStepSize = 1024,
                   kLeastBuffer = 32, kLeastHash = 32;
constexpr uint32_t kHeader = 128;  // the bytes Host(at) stands for: every object's header
}  // namespace lua

namespace detail {

template <class Calls, class Mem>
class LuaCollector {
 public:
  LuaCollector(const Mem& memory, Calls& calls, uint32_t state)
      : m_(memory), calls_(calls), l_(state), g_(Get(state + lua::kGlobal)) {}

  void Step() {
    using namespace lua;
    uint32_t limit = Get(g_ + kStepMultiplier) * 10;
    if (!limit) limit = 0x7FFFFFFE;
    Put(g_ + kDebt, Get(g_ + kTotalBytes) - Get(g_ + kThreshold) + Get(g_ + kDebt));
    do {
      limit -= Single();
    } while (Byte(g_ + kGcState) != kPause && int32_t(limit) > 0);
    if (Byte(g_ + kGcState) == kPause) {
      Put(g_ + kThreshold, Get(g_ + kEstimate) / 100 * Get(g_ + kPausePercent));
    } else if (const uint32_t debt = Get(g_ + kDebt); debt < kStepSize) {
      Put(g_ + kThreshold, Get(g_ + kTotalBytes) + kStepSize);
    } else {
      Put(g_ + kDebt, debt - kStepSize);
      Put(g_ + kThreshold, Get(g_ + kTotalBytes));
    }
  }

  // singlestep: the work done, in the collector's unit.
  uint32_t Single() {
    using namespace lua;
    switch (Byte(g_ + kGcState)) {
      case kPause: return calls_.MarkRoot(l_), 0;
      case kPropagate:
        if (Get(g_ + kGray)) return Propagate();
        return calls_.Atomic(l_), 0;
      case kSweepStrings: {
        const uint32_t at = Get(g_ + kSweepStringsAt), before = Get(g_ + kTotalBytes), hash = Get(g_ + kHash);
        Put(g_ + kSweepStringsAt, at + 1);
        SweepList(hash + 4 * at, kSweepAll);
        if (int32_t(Get(g_ + kSweepStringsAt)) >= int32_t(Get(g_ + kHashSize))) PutByte(g_ + kGcState, kSweep);
        Put(g_ + kEstimate, Get(g_ + kEstimate) - before + Get(g_ + kTotalBytes));
        return kSweepCost;
      }
      case kSweep: {
        const uint32_t before = Get(g_ + kTotalBytes), at = SweepList(Get(g_ + kSweepAt), kSweepStep);
        Put(g_ + kSweepAt, at);
        if (!Get(at)) {
          CheckSizes();
          PutByte(g_ + kGcState, kFinalise);
        }
        Put(g_ + kEstimate, Get(g_ + kEstimate) - before + Get(g_ + kTotalBytes));
        return kSweepStep * kSweepCost;
      }
      case kFinalise:
        if (!Get(g_ + kFinalised)) return PutByte(g_ + kGcState, kPause), Put(g_ + kDebt, 0), 0;
        calls_.Finalise(l_);
        if (const uint32_t estimate = Get(g_ + kEstimate); estimate > kFinaliseCost) Put(g_ + kEstimate, estimate - kFinaliseCost);
        return kFinaliseCost;
      default: return 0;
    }
  }

  // propagatemark: the first gray object turned black and what it holds marked.
  uint32_t Propagate() {
    using namespace lua;
    const uint32_t o = Get(g_ + kGray);
    uint8_t* const p = m_.Host(o);
    p[kMarked] |= kBlack;
    switch (p[kType]) {
      case kTable: {
        Put(g_ + kGray, Load(p + 24));
        if (Table(o, p)) p[kMarked] &= uint8_t(~kBlack);
        return (((1u << (p[7] & 31)) + 1) * 2 + Load(p + 28)) << 4;
      }
      case kFunction: {
        Put(g_ + kGray, Load(p + 8));
        Mark(Load(p + 12));
        const uint32_t count = p[7];
        At(o, 24 + 16 * count);
        if (p[6]) {
          for (uint32_t i = 0; i < count; ++i) MarkValue(p + 24 + 16 * i);
          return 16 * count + 24;
        }
        Mark(Load(p + 16));
        for (uint32_t i = 0; i < count; ++i) Mark(Load(p + 20 + 4 * i));
        return 4 * (count + 5);
      }
      case kThread:
        Put(g_ + kGray, Load(p + 108));
        Store(p + 108, Get(g_ + kGrayAgain));
        Put(g_ + kGrayAgain, o);
        p[kMarked] &= uint8_t(~kBlack);
        Stack(o, p);
        return (Load(p + 48) + 5) * 24 + (Load(p + 44) << 4);
      case kPrototype:
        Put(g_ + kGray, Load(p + 68));
        Prototype(p);
        return 4 * (3 * Load(p + 56) + 4 * Load(p + 40) + Load(p + 52) + Load(p + 48) + Load(p + 44) + Load(p + 36) + 19);
      default: return 0;
    }
  }

  // sweeplist: at most `count` objects from the link at `at`; the link reached.
  uint32_t SweepList(uint32_t at, uint32_t count) {
    using namespace lua;
    const uint32_t other = Byte(g_ + kCurrentWhite) ^ kWhites;
    uint8_t* link = m_.Host(at);
    while (const uint32_t o = Load(link)) {
      if (!count--) break;
      uint8_t* const p = m_.Host(o);
      if (p[kType] == kThread) SweepList(o + 104, kSweepAll);
      if (const uint32_t marked = p[kMarked]; (marked ^ kWhites) & other) {
        p[kMarked] = uint8_t((Byte(g_ + kCurrentWhite) & kWhites) | (marked & 0xF8));
        at = o, link = p;
        continue;
      }
      const uint32_t next = Load(p);
      Store(link, next);
      if (o == Get(g_ + kRoot)) Put(g_ + kRoot, next);
      switch (p[kType]) {
        case kString:
          Put(g_ + kStrings, Get(g_ + kStrings) - 1);
          calls_.Realloc(l_, o, Load(p + 12) + 17, 0);
          break;
        case kTable: calls_.FreeTable(l_, o); break;
        case kFunction: calls_.FreeClosure(l_, o); break;
        case kUserdata: calls_.Realloc(l_, o, Load(p + 16) + 24, 0); break;
        case kThread: calls_.FreeThread(l_, o); break;
        case kPrototype: calls_.FreePrototype(l_, o); break;
        case kUpvalue: calls_.FreeUpvalue(l_, o); break;
      }
    }
    return at;
  }

 private:
  static uint32_t Load(const uint8_t* p) {
    uint32_t v;
    __builtin_memcpy(&v, p, 4);
    return __builtin_bswap32(v);
  }
  static void Store(uint8_t* p, uint32_t v) {
    v = __builtin_bswap32(v);
    __builtin_memcpy(p, &v, 4);
  }
  uint32_t Get(uint32_t at) const { return Load(m_.Host(at)); }
  void Put(uint32_t at, uint32_t v) const { Store(m_.Host(at), v); }
  uint8_t* At(uint32_t at, uint32_t size) const {
    if constexpr (requires { m_.Host(at, size); })
      return m_.Host(at, size);
    else
      return m_.Host(at);
  }
  uint32_t Byte(uint32_t at) const { return *m_.Host(at); }
  void PutByte(uint32_t at, uint32_t v) const { *m_.Host(at) = uint8_t(v); }

  void Mark(uint32_t o) {
    uint8_t* const p = m_.Host(o);
    if (p[lua::kMarked] & lua::kWhites) ReallyMark(o, p);
  }
  void MarkValue(const uint8_t* value) {
    if (int32_t(Load(value + 8)) >= int32_t(lua::kString)) Mark(Load(value));
  }
  void Unwhite(uint32_t string) const { m_.Host(string)[lua::kMarked] &= uint8_t(~lua::kWhites); }

  // reallymarkobject: a white object made gray and put on the gray list, or done with when it holds little.
  void ReallyMark(uint32_t o, uint8_t* p) {
    using namespace lua;
    for (;;) {
      p[kMarked] &= uint8_t(~kWhites);
      uint32_t link;
      switch (p[kType]) {
        case kTable: link = 24; break;
        case kFunction: link = 8; break;
        case kThread: link = 108; break;
        case kPrototype: link = 68; break;
        case kUserdata:
          p[kMarked] |= kBlack;
          if (const uint32_t meta = Load(p + 8)) Mark(meta);
          o = Load(p + 12), p = m_.Host(o);
          if (!(p[kMarked] & kWhites)) return;
          continue;
        case kUpvalue: {
          MarkValue(m_.Host(Load(p + 8)));
          if (Load(p + 8) == o + 16) p[kMarked] |= kBlack;
          return;
        }
        default: return;
      }
      Store(p + link, Get(g_ + kGray));
      Put(g_ + kGray, o);
      return;
    }
  }

  // The metatable's __mode, a string: whether it holds k and v. luaT_gettm notes in the table that there is none.
  uint32_t Mode(uint32_t meta) const {
    using namespace lua;
    uint8_t* const p = m_.Host(meta);
    if (p[6] & 8) return 0;
    const uint32_t name = Get(g_ + kModeName);
    uint32_t node = Load(p + 16) + 32 * (((1u << (p[7] & 31)) - 1) & Get(name + 8));
    const uint8_t* n;
    for (;;) {
      n = m_.Host(node);
      if (Load(n + 24) == kString && Load(n + 16) == name) break;
      if (!(node = Load(n + 28))) break;
    }
    const uint32_t type = node ? Load(n + 8) : 0;
    if (!type) return p[6] |= 8, 0;
    if (type != kString) return 0;
    uint32_t mode = 0;
    const uint32_t string = Load(n);
    for (const uint8_t* s = At(string, 17 + Load(m_.Host(string) + 12)) + 16; *s; ++s) mode |= *s == 'k' ? kWeakKey : *s == 'v' ? kWeakValue : 0;
    return mode;
  }

  // traversetable: whether the table is weak.
  bool Table(uint32_t o, uint8_t* p) {
    using namespace lua;
    uint32_t mode = 0;
    if (const uint32_t meta = Load(p + 8)) {
      Mark(meta);
      mode = Mode(meta);
      if (mode) {
        p[kMarked] = uint8_t((p[kMarked] & ~(kWeakKey | kWeakValue)) | mode);
        Store(p + 24, Get(g_ + kWeak));
        Put(g_ + kWeak, o);
        if (mode == (kWeakKey | kWeakValue)) return true;
      }
    }
    if (const uint32_t count = Load(p + 28); count && !(mode & kWeakValue)) {
      const uint8_t* const first = At(Load(p + 12), 16 * count);
      for (const uint8_t* v = first + 16 * size_t(count); v != first;) {
        v -= 16;
        if (v - first >= 16 * kAhead) Fetch(v - 16 * kAhead);
        MarkValue(v);
      }
    }
    uint8_t* const first = At(Load(p + 16), 32u << (p[7] & 31));
    for (uint8_t* n = first + (size_t(32) << (p[7] & 31)); n != first;) {
      n -= 32;
      if (n - first >= 32 * kAhead) Fetch(n - 32 * kAhead), Fetch(n - 32 * kAhead + 16);
      if (!Load(n + 8)) {
        if (int32_t(Load(n + 24)) >= int32_t(kString)) Store(n + 24, kDeadKey);
        continue;
      }
      if (!(mode & kWeakKey)) MarkValue(n + 16);
      if (!(mode & kWeakValue)) MarkValue(n);
    }
    return mode != 0;
  }
  // The object a value may point to, brought near before its mark is read; any address will do.
  static constexpr ptrdiff_t kAhead = 6;
  void Fetch(const uint8_t* value) const { _mm_prefetch(reinterpret_cast<const char*>(m_.base + Load(value)), _MM_HINT_T0); }

  void Prototype(const uint8_t* p) {
    if (const uint32_t source = Load(p + 32)) Unwhite(source);
    const auto count = [&](uint32_t at) { return std::max(int32_t(Load(p + at)), 0); };
    if (const int32_t n = count(40))
      for (const uint8_t *v = At(Load(p + 8), 16 * n), *end = v + 16 * size_t(n); v != end; v += 16) MarkValue(v);
    if (const int32_t n = count(36))
      for (const uint8_t *v = At(Load(p + 28), 4 * n), *end = v + 4 * size_t(n); v != end; v += 4)
        if (const uint32_t name = Load(v)) Unwhite(name);
    if (const int32_t n = count(52))
      for (const uint8_t *v = At(Load(p + 16), 4 * n), *end = v + 4 * size_t(n); v != end; v += 4)
        if (const uint32_t inner = Load(v)) Mark(inner);
    if (const int32_t n = count(56))
      for (const uint8_t *v = At(Load(p + 24), 12 * n), *end = v + 12 * size_t(n); v != end; v += 12)
        if (const uint32_t name = Load(v)) Unwhite(name);
  }

  // traversestack, with checkstacksizes.
  void Stack(uint32_t o, uint8_t* p) {
    MarkValue(p + 72);
    const uint32_t top = Load(p + 8), last = Load(p + 20);
    uint32_t limit = top;
    for (uint32_t call = Load(p + 40); call <= last; call += 24) limit = std::max(limit, Get(call + 8));
    uint32_t value = Load(p + 32);
    for (; value < top; value += 16) MarkValue(m_.Host(value));
    for (; value <= limit; value += 16) Put(value + 8, 0);
    const int32_t used = int32_t(limit - Load(p + 32)) >> 4, calls = int32_t(Load(p + 48));
    if (calls > 20000) return;
    const int32_t deep = int32_t(Load(p + 20) - Load(p + 40)) / 24;
    if (int32_t(uint32_t(deep) * 4) < calls && calls > 16) calls_.ResizeCalls(o, uint32_t(calls / 2));
    const int32_t size = int32_t(Load(p + 44));
    if (int32_t(uint32_t(used) * 4) < size && size > 130) calls_.ResizeStack(o, uint32_t(size / 2));
  }

  // checkSizes: the string table and the buffer halved when they are too large.
  void CheckSizes() {
    using namespace lua;
    const int32_t size = int32_t(Get(g_ + kHashSize));
    if (Get(g_ + kStrings) < uint32_t(size / 4) && size > int32_t(2 * kLeastHash)) calls_.ResizeStrings(l_, uint32_t(size / 2));
    const uint32_t buffer = Get(g_ + kBufferSize);
    if (buffer <= 2 * kLeastBuffer) return;
    Put(g_ + kBuffer, buffer / 2 + 1 <= 0xFFFFFFFD ? calls_.Realloc(l_, Get(g_ + kBuffer), buffer, buffer / 2) : calls_.TooBig(l_));
    Put(g_ + kBufferSize, buffer / 2);
  }

  const Mem& m_;
  Calls& calls_;
  const uint32_t l_, g_;
};

}  // namespace detail

// luaC_step(L).
template <class Calls, class Mem = Memory>
void LuaStep(const Mem& memory, Calls& calls, uint32_t state) {
  detail::LuaCollector<Calls, Mem>(memory, calls, state).Step();
}

}  // namespace any360::xdk
