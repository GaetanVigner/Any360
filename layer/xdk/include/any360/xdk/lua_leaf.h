// Lua 5.1.1's small functions as Forza Motorsport 2 links them (lua_Number a double: TValue 16 bytes, Node 32):
// index2adr, luaH_getstr, luaT_gettm, luaC_barrierf, luaC_linkupval. `nil_object` is the title's luaO_nilobject.
// Each declines, before its first write, a structure it would read or write that is not plain memory.
//
// luaC_barrierf and luaC_linkupval leave reallymarkobject to the title, through `mark(g, object)`: it makes the call
// with r3 and r4 and returns the callee's r3.
#pragma once

#include <cstdint>

#include "lua_gc.h"

namespace any360::xdk {

namespace detail {

inline uint32_t LuaLoad(const Memory& m, uint32_t at) { return LoadBig32(m.Host(at)); }
inline uint64_t LuaAddress(uint32_t address) { return uint64_t(int64_t(int32_t(address))); }
inline bool LuaApart(uint32_t a, uint32_t a_size, uint32_t b, uint32_t b_size) {
  return uint64_t(a) + a_size <= b || uint64_t(b) + b_size <= a;
}

// The hash chain of a string key. False: the table, the key or a node is not plain memory, or touches
// [kept, kept + kept_size).
inline bool LuaStringNode(const Memory& m, uint32_t table, uint32_t key, uint32_t nil_object, uint32_t kept,
                          uint32_t kept_size, uint64_t& r3) {
  if (!IsPlainMemory(table, 20) || !IsPlainMemory(key, 12) || !LuaApart(table, 20, kept, kept_size) ||
      !LuaApart(key, 12, kept, kept_size))
    return false;
  const uint32_t log2 = *m.Host(table + 7) & 63u;
  const uint32_t mask = (log2 < 32 ? 1u << log2 : 0u) - 1u;
  uint64_t node = uint64_t(uint32_t((mask & LuaLoad(m, key + 8)) << 5)) + LuaLoad(m, table + 16);
  do {
    const uint32_t at = uint32_t(node);
    if (!IsPlainMemory(at, 32) || !LuaApart(at, 32, kept, kept_size)) return false;
    if (LuaLoad(m, at + 24) == lua::kString && LuaLoad(m, at + 16) == key) {
      r3 = node;
      return true;
    }
    node = LuaLoad(m, at + 28);
  } while (uint32_t(node));
  r3 = LuaAddress(nil_object);
  return true;
}

}  // namespace detail

inline bool LuaHGetStr(const Memory& memory, uint32_t table, uint32_t key, uint32_t nil_object, uint64_t& r3) {
  return detail::LuaStringNode(memory, table, key, nil_object, 0, 0, r3);
}

// index2adr(L, idx): the address of a value. The environment pseudo-index (-10001) also writes it at L + 88.
inline bool LuaIndex2Adr(const Memory& memory, uint64_t state, uint32_t index_bits, uint32_t nil_object,
                         uint64_t& r3) {
  using detail::LuaLoad;
  const uint32_t l = uint32_t(state);
  if (!IsPlainMemory(l, 104)) return false;
  const int32_t index = int32_t(index_bits);
  const uint32_t scaled = index_bits << 4;
  if (index > 0) {
    const uint64_t at = uint64_t(LuaLoad(memory, l + 12)) + scaled - 16;
    r3 = uint32_t(at) < LuaLoad(memory, l + 8) ? at : detail::LuaAddress(nil_object);
    return true;
  }
  if (index > -10000) {
    r3 = uint64_t(LuaLoad(memory, l + 8)) + scaled;
    return true;
  }
  if (index == -10000) {
    r3 = uint64_t(LuaLoad(memory, l + 16)) + 96;
    return true;
  }
  if (index == -10002) {
    r3 = state + 72;
    return true;
  }
  const uint32_t ci = LuaLoad(memory, l + 20);
  if (!IsPlainMemory(ci, 8)) return false;
  const uint32_t func = LuaLoad(memory, ci + 4);
  if (!IsPlainMemory(func, 4)) return false;
  const uint32_t closure = LuaLoad(memory, func);
  if (!IsPlainMemory(closure, 16)) return false;
  if (index == -10001) {
    const uint32_t environment = LuaLoad(memory, closure + 12);
    r3 = state + 88;
    detail::StoreBig32(memory, uint32_t(r3) + 8, lua::kTable);
    detail::StoreBig32(memory, uint32_t(r3), environment);
    return true;
  }
  const uint32_t upvalue = uint32_t(-10002) - index_bits;
  if (int32_t(upvalue) > int32_t(*memory.Host(closure + 7))) {
    r3 = detail::LuaAddress(nil_object);
    return true;
  }
  r3 = uint64_t(uint32_t(upvalue << 4)) + closure + 8;
  return true;
}

// luaT_gettm(events, event, ename): the metamethod's address, or 0 with the event's bit set in the table's flags. Its
// 112-byte frame keeps r30, r31 and the return address below r1; the lookup is luaH_getstr's, inlined.
inline constexpr uint32_t kLuaTGetTmFrame = 112;
inline bool LuaTGetTm(const Memory& memory, uint32_t r1, uint32_t lr, uint64_t r30, uint64_t r31, uint32_t events,
                      uint32_t event, uint32_t name, uint32_t nil_object, uint64_t& r3) {
  if (r1 < kLuaTGetTmFrame || !IsPlainMemory(r1 - kLuaTGetTmFrame, kLuaTGetTmFrame)) return false;
  uint64_t value;
  if (!detail::LuaStringNode(memory, events, name, nil_object, r1 - kLuaTGetTmFrame, kLuaTGetTmFrame, value))
    return false;
  if (!IsPlainMemory(uint32_t(value), 16)) return false;
  detail::StoreBig32(memory, r1 - 8, lr);
  detail::StoreBig64(memory.Host(r1 - 24), r30);
  detail::StoreBig64(memory.Host(r1 - 16), r31);
  detail::StoreBig32(memory, r1 - kLuaTGetTmFrame, r1);
  if (detail::LuaLoad(memory, uint32_t(value) + 8)) {
    r3 = value;
    return true;
  }
  const uint32_t shift = event & 63;
  *memory.Host(events + 6) |= uint8_t(shift < 32 ? 1u << shift : 0u);
  r3 = 0;
  return true;
}

// luaC_barrierf(L, o, v). r3: g, or what the call left.
template <class Mark>
bool LuaBarrierF(const Memory& memory, uint32_t state, uint32_t object, uint64_t value, uint64_t& r3, Mark&& mark) {
  if (!IsPlainMemory(state, 20)) return false;
  const uint32_t g = detail::LuaLoad(memory, state + lua::kGlobal);
  if (!IsPlainMemory(g, 32) || !IsPlainMemory(object, 8)) return false;
  if (*memory.Host(g + lua::kGcState) == lua::kPropagate) {
    r3 = mark(uint64_t(g), value);
    return true;
  }
  const uint8_t white = *memory.Host(g + lua::kCurrentWhite);
  uint8_t* const marked = memory.Host(object + lua::kMarked);
  *marked = uint8_t(((*marked & 0xF8) | (white & 7)) & ~lua::kBlack);
  r3 = g;
  return true;
}

// luaC_linkupval(L, uv): uv linked at the head of g's root list, then its barrier if it is gray. r3: in L; out L,
// or g when the value is white, or what the call left.
template <class Mark>
bool LuaLinkUpvalue(const Memory& memory, uint64_t& r3, uint32_t upvalue, Mark&& mark) {
  using detail::LuaLoad;
  const uint32_t l = uint32_t(r3);
  if (!IsPlainMemory(l, 20)) return false;
  const uint32_t g = LuaLoad(memory, l + lua::kGlobal);
  if (!IsPlainMemory(g, 32) || !IsPlainMemory(upvalue, 32) || !detail::LuaApart(upvalue, 32, g, 32)) return false;
  const uint8_t before = *memory.Host(upvalue + lua::kMarked);
  if (!(before & (lua::kBlack | lua::kWhites)) && *memory.Host(g + lua::kGcState) == lua::kPropagate) {
    const uint32_t v = LuaLoad(memory, upvalue + 8);
    if (!IsPlainMemory(v, 16)) return false;
    if (int32_t(LuaLoad(memory, v + 8)) >= int32_t(lua::kString) && !IsPlainMemory(LuaLoad(memory, v), 8))
      return false;
  }

  detail::StoreBig32(memory, upvalue, LuaLoad(memory, g + lua::kRoot));
  detail::StoreBig32(memory, g + lua::kRoot, upvalue);
  uint8_t* const marked = memory.Host(upvalue + lua::kMarked);
  const uint8_t bits = *marked;
  if (bits & (lua::kBlack | lua::kWhites)) return true;
  const auto whiten = [&](uint32_t global, uint8_t from) {
    *marked = uint8_t(((from & 0xF8) | (*memory.Host(global + lua::kCurrentWhite) & 7)) & ~lua::kBlack);
  };
  if (*memory.Host(g + lua::kGcState) != lua::kPropagate) {
    whiten(g, bits);
    return true;
  }
  *marked = uint8_t(bits | lua::kBlack);
  const uint32_t v = LuaLoad(memory, upvalue + 8);
  if (int32_t(LuaLoad(memory, v + 8)) < int32_t(lua::kString)) return true;
  const uint32_t object = LuaLoad(memory, v);
  if (!(*memory.Host(object + lua::kMarked) & lua::kWhites)) return true;
  const uint32_t again = LuaLoad(memory, l + lua::kGlobal);
  r3 = again;
  if (*memory.Host(again + lua::kGcState) == lua::kPropagate) {
    r3 = mark(uint64_t(again), uint64_t(object));
    return true;
  }
  whiten(again, *marked);
  return true;
}

}  // namespace any360::xdk
