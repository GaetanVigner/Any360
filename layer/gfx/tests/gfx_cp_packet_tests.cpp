// The command processor's hot packet handlers (type-0 runs, SET_CONSTANT, LOAD_ALU_CONSTANT, LOAD_CONSTANT_CONTEXT,
// IM_LOAD, IM_LOAD_IMMEDIATE, DRAW_INDX, DRAW_INDX_2, DRAW_INDX_BIN): what each draw sees, pinned, and their time.
//
//   gfx_cp_packet_tests                  the model test (synchronous and through the asynchronous renderer), the
//                                        captures named by ANY360_CP_CAPTURES (';'-separated) if any, a short bench
//   gfx_cp_packet_tests --bench [--repeat N] [--case TEXT] [--timers off|on]  the micro-benches, longer (N times:
//                                        for a sampling profiler; only the cases whose name holds TEXT; only the
//                                        timers off or on)
//   gfx_cp_packet_tests --digest CAPTURE [--write FILE | --expect FILE]
//                                        a digest of every draw, copy and swap of a capture (the whole register file,
//                                        the draw, both shaders' microcode), synchronous and asynchronous; written to
//                                        or compared with FILE (captures hold a title's data: digests stay local)
//   gfx_cp_packet_tests --profile CAPTURE
//                                        a capture's packets: count and payload dwords by opcode, and the command
//                                        processor's time by opcode with the timers on and the replay's with them off
//
// The model: a random stream of those packets (ring wraps, indirect buffers, predication, constants past the register
// file's end, unknown constant types, the registers the command processor acts on, shaders rewritten at the same
// address) whose register file, draws and shaders the test computes on its own; every draw and copy is compared with
// it, the whole register file from 0x2000 on and the special registers the stream wrote.
#include <algorithm>
#include <utility>
#include <array>
#include <functional>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__x86_64__)
#include <x86intrin.h>
#endif

#include "any360/gfx/async_renderer.h"
#include "any360/gfx/capture.h"
#include "any360/gfx/command_processor.h"
#include "any360/gfx/diagnostics.h"

namespace {

using namespace any360;
using namespace any360::gfx;
using pm4::Type0;
using pm4::Type1;
using pm4::Type3;

int g_failures = 0;
#define CHECK(condition)                                                          \
  do {                                                                            \
    if (!(condition)) {                                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);                 \
      ++g_failures;                                                               \
    }                                                                             \
  } while (0)

uint64_t Fnv1a(const std::vector<uint32_t>& words) {
  uint64_t hash = 0xCBF29CE484222325ull;
  for (uint32_t w : words) {
    for (int i = 0; i < 4; ++i) hash = (hash ^ ((w >> (8 * i)) & 0xFF)) * 0x100000001B3ull;
  }
  return hash;
}

// ---------------------------------------------------------------------------------------------------------------
// The model test.

constexpr uint32_t kMemoryBytes = 0x400000;
constexpr uint32_t kRing = 0x10000, kRingLog2 = 10, kRingDwords = 2048;
constexpr uint32_t kIb = 0x20000, kIbDwords = 0x4000;  // indirect buffers, one at a time
constexpr uint32_t kData = 0x40000, kDataDwords = 0x4000;  // LOAD_ALU_CONSTANT / LOAD_CONSTANT_CONTEXT sources
constexpr uint32_t kShaderArea = 0x80000, kShaderSlots = 6, kShaderSlotDwords = 0x400;
constexpr uint32_t kFirstCompared = 0x2000;

struct Expected {
  bool copy = false;
  DrawCall draw;
  std::vector<uint32_t> immediate;      // the draw's immediate indices (draw.immediate is not kept)
  std::vector<uint32_t> vertex, pixel;  // host-order microcode
  std::vector<uint32_t> registers;      // the model's whole file
};

struct ModelRecorder : Renderer {
  const std::vector<Expected>* expected = nullptr;
  std::vector<uint32_t> special;  // registers below kFirstCompared the stream writes
  size_t seen = 0;
  uint32_t mismatches = 0;
  void Report(const char* what, uint32_t index, uint32_t got, uint32_t want) {
    if (mismatches < 12) std::printf("  event %zu: %s %04X: %08X, the model's %08X\n", seen, what, index, got, want);
    ++mismatches;
  }
  void Compare(bool copy, const DrawCall* d, const uint32_t* registers) {
    if (!expected || seen >= expected->size()) {
      Report("an event the model does not have", 0, uint32_t(seen), 0);
      ++seen;
      return;
    }
    const Expected& e = (*expected)[seen];
    if (e.copy != copy) Report("kind", 0, copy, e.copy);
    for (uint32_t i = kFirstCompared; i < reg::kRegisterCount; ++i) {
      if (registers[i] != e.registers[i]) Report("register", i, registers[i], e.registers[i]);
    }
    for (uint32_t i : special) {
      if (registers[i] != e.registers[i]) Report("register", i, registers[i], e.registers[i]);
    }
    if (d && !copy) {
      const DrawCall& w = e.draw;
      if (d->primitive_type != w.primitive_type) Report("primitive_type", 0, d->primitive_type, w.primitive_type);
      if (d->index_count != w.index_count) Report("index_count", 0, d->index_count, w.index_count);
      if (d->source != w.source) Report("source", 0, uint32_t(d->source), uint32_t(w.source));
      if (d->index_32 != w.index_32) Report("index_32", 0, d->index_32, w.index_32);
      if (d->major_mode_explicit != w.major_mode_explicit) Report("major_mode", 0, d->major_mode_explicit, w.major_mode_explicit);
      if (d->edram_mode != w.edram_mode) Report("edram_mode", 0, d->edram_mode, w.edram_mode);
      if (d->source == DrawSource::kDma) {
        if (d->index_base != w.index_base) Report("index_base", 0, d->index_base, w.index_base);
        if (d->index_bytes != w.index_bytes) Report("index_bytes", 0, d->index_bytes, w.index_bytes);
        if (d->index_endian != w.index_endian) Report("index_endian", 0, uint32_t(d->index_endian), uint32_t(w.index_endian));
      }
      if (!std::equal(d->immediate.begin(), d->immediate.end(), e.immediate.begin(), e.immediate.end())) {
        Report("immediate indices", 0, uint32_t(d->immediate.size()), uint32_t(e.immediate.size()));
      }
      for (int type = 0; type < 2; ++type) {
        const Shader* s = type ? d->pixel_shader : d->vertex_shader;
        const std::vector<uint32_t>& want = type ? e.pixel : e.vertex;
        if (!s || s->microcode != want) {
          Report(type ? "pixel shader microcode" : "vertex shader microcode", 0, s ? uint32_t(s->microcode.size()) : 0,
                 uint32_t(want.size()));
        } else if (!want.empty() && s->hash != Fnv1a(want)) {  // a slot never loaded keeps hash 0
          Report(type ? "pixel shader hash" : "vertex shader hash", 0, uint32_t(s->hash), uint32_t(Fnv1a(want)));
        }
      }
    }
    ++seen;
  }
  void Draw(const DrawCall& d) override { Compare(false, &d, d.registers); }
  void Copy(const uint32_t* registers) override { Compare(true, nullptr, registers); }
};

uint32_t BigAt(const std::vector<uint8_t>& memory, uint32_t address) {
  uint32_t v;
  std::memcpy(&v, memory.data() + address, 4);
  return std::byteswap(v);
}
void SetBigAt(std::vector<uint8_t>& memory, uint32_t address, uint32_t value) {
  value = std::byteswap(value);
  std::memcpy(memory.data() + address, &value, 4);
}

// Generates the stream kick by kick, the model following each packet as it is written.
struct ModelStream {
  std::vector<uint8_t>& memory;
  std::mt19937 rng;
  std::vector<uint32_t> model;
  std::vector<uint32_t> slot_microcode[2];  // the model's shaders
  uint32_t shader_words[kShaderSlots] = {};
  uint64_t bin_mask = ~0ull, bin_select = ~0ull;
  uint32_t ring_write = 0;
  std::vector<uint32_t> pending;  // the kick's packets (to the ring or to an indirect buffer)
  std::vector<Expected> expected;
  std::vector<uint32_t> special_written;
  uint32_t draws = 0, copies = 0, packets = 0, predicated_skipped = 0, wraps = 0, indirect = 0;
  bool immediate_heavy = false;  // half the packets IM_LOAD_IMMEDIATE: the command processor's shader cache fills up

  ModelStream(std::vector<uint8_t>& m, uint32_t seed) : memory(m), rng(seed) {}

  uint32_t Rand(uint32_t n) { return std::uniform_int_distribution<uint32_t>(0, n - 1)(rng); }
  bool Chance(uint32_t percent) { return Rand(100) < percent; }
  void Set(uint32_t index, uint32_t value) {
    if (index < reg::kRegisterCount) model[index] = value;
  }
  bool Excluded(uint32_t index) const { return index == reg::RB_MODECONTROL || index == reg::PA_SC_VIZ_QUERY; }
  uint32_t Value() { return Chance(10) ? 0 : uint32_t(rng()); }

  std::vector<uint32_t> snapshot_immediate_;  // the immediate indices of the draw being modelled
  void Snapshot(bool copy, const DrawCall& d) {
    Expected e;
    e.copy = copy;
    e.draw = d;
    e.draw.immediate = {};
    e.immediate = std::exchange(snapshot_immediate_, {});
    e.vertex = slot_microcode[0];
    e.pixel = slot_microcode[1];
    e.registers = model;
    expected.push_back(std::move(e));
  }

  // The model of a draw packet as the command processor runs it.
  void ModelDraw(uint32_t initiator, bool dma, uint32_t base, uint32_t size, const std::vector<uint32_t>& immediate) {
    Set(reg::VGT_DRAW_INITIATOR, initiator);
    DrawCall d;
    d.primitive_type = initiator & 0x3F;
    d.source = DrawSource((initiator >> 6) & 3);
    d.major_mode_explicit = ((initiator >> 8) & 3) != 0;
    d.index_32 = (initiator >> 11) & 1;
    d.index_count = initiator >> 16;
    if (dma) {
      Set(reg::VGT_DMA_BASE, base);
      Set(reg::VGT_DMA_SIZE, size);
      d.index_base = base & 0x1FFFFFFF & ~(d.index_32 ? 3u : 1u);
      d.index_endian = Endian(size >> 30);
      d.index_bytes = (size & 0x00FFFFFF) * (d.index_32 ? 4 : 2);
    }
    snapshot_immediate_ = immediate;
    const uint32_t viz = model[reg::PA_SC_VIZ_QUERY];
    if ((viz & 1) && (viz & 0x80)) return;
    const uint32_t mode = model[reg::RB_MODECONTROL] & 7;
    d.edram_mode = mode;
    if (mode == 6) {
      ++copies;
      Snapshot(true, d);
    } else {
      ++draws;
      Snapshot(false, d);
    }
  }

  bool Predicated(bool& skip) {
    const bool p = Chance(8);
    skip = p && !(bin_select & bin_mask);
    if (skip) ++predicated_skipped;
    return p;
  }

  void ConstantWrite(uint32_t type, uint32_t index, const std::vector<uint32_t>& values) {
    static constexpr uint32_t kBase[] = {reg::kAluConstants, reg::kFetchConstants, reg::kBoolConstants,
                                         reg::kLoopConstants, reg::kContextRegisters};
    if (type > 4) return;
    for (size_t i = 0; i < values.size(); ++i) Set(kBase[type] + index + uint32_t(i), values[i]);
  }

  // A constant destination the stream may write: any type but a context index reaching the registers the draw reads
  // (RB_MODECONTROL, PA_SC_VIZ_QUERY) the stream sets on its own.
  void ConstantTarget(uint32_t& type, uint32_t& index, uint32_t n) {
    for (;;) {
      type = Chance(4) ? 5 + Rand(3) : Rand(5);
      index = Chance(5) ? 0x7FF - Rand(8) : Rand(0x800);
      if (type == 4) {
        const uint32_t first = reg::kContextRegisters + index;
        if (first <= reg::PA_SC_VIZ_QUERY && first + n > reg::RB_MODECONTROL) continue;
      }
      return;
    }
  }

  uint32_t Count() {
    const uint32_t k = Rand(10);
    return k < 3 ? 1 + Rand(4) : k < 7 ? 4 * (1 + Rand(8)) : k < 9 ? 1 + Rand(64) : 64 + Rand(200);
  }

  // One packet appended to `out`, the model updated.
  void Packet(std::vector<uint32_t>& out) {
    ++packets;
    const uint32_t kind = immediate_heavy && Chance(50) ? 71 : Rand(100);
    if (kind < 18) {  // type 0
      const bool one = Chance(10);
      uint32_t count = Count(), first;
      do {
        first = Chance(50) ? reg::kAluConstants + Rand(0x1003 + 8) : reg::kContextRegisters + Rand(0x800);
      } while ((first <= reg::PA_SC_VIZ_QUERY && first + (one ? 1 : count) > reg::RB_MODECONTROL) ||
               first + (one ? 1 : count) > 0x8000);
      out.push_back(Type0(first, count, one));
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t v = Value();
        out.push_back(v);
        Set(one ? first : first + i, v);
      }
    } else if (kind < 21) {  // type 1: two registers below 0x800 (0x600 on: none the command processor acts on)
      const uint32_t a = 0x600 + Rand(0x200), b = 0x600 + Rand(0x200);
      const uint32_t va = Value(), vb = Value();
      out.push_back(Type1(a, b));
      out.push_back(va);
      out.push_back(vb);
      special_written.push_back(a), special_written.push_back(b);
      Set(a, va);
      Set(b, vb);
    } else if (kind < 50) {  // SET_CONSTANT
      const uint32_t n = Chance(5) ? 0 : Count();
      uint32_t type, index;
      ConstantTarget(type, index, n);
      bool skip;
      const bool p = Predicated(skip);
      out.push_back(Type3(pm4::SET_CONSTANT, 1 + n, p));
      out.push_back(type << 16 | index);
      std::vector<uint32_t> values(n);
      for (uint32_t& v : values) v = Value(), out.push_back(v);
      if (!skip) ConstantWrite(type, index, values);
    } else if (kind < 60) {  // LOAD_ALU_CONSTANT, LOAD_CONSTANT_CONTEXT
      const bool context = Chance(25);
      const uint32_t n = Chance(5) ? 0 : Count();
      uint32_t type, index;
      ConstantTarget(type, index, n);
      const uint32_t source = kData + 4 * Rand(kDataDwords - 0x900);
      bool skip;
      const bool p = Predicated(skip);
      out.push_back(Type3(context ? pm4::LOAD_CONSTANT_CONTEXT : pm4::LOAD_ALU_CONSTANT, 3, p));
      out.push_back(source | (Chance(20) ? 0x40000000u : 0));
      out.push_back(type << 16 | index);
      out.push_back(n);
      std::vector<uint32_t> values(n);
      for (uint32_t i = 0; i < n; ++i) values[i] = BigAt(memory, source + 4 * ((context ? index : 0) + i));
      if (!skip) ConstantWrite(type, index, values);
    } else if (kind < 70) {  // IM_LOAD
      const uint32_t type = Rand(2), slot = Rand(kShaderSlots);
      const uint32_t address = kShaderArea + slot * kShaderSlotDwords * 4;
      const uint32_t dwords = Chance(20) ? 1 + Rand(shader_words[slot]) : shader_words[slot];
      bool skip;
      const bool p = Predicated(skip);
      out.push_back(Type3(pm4::IM_LOAD, 2, p));
      out.push_back(address | type);
      out.push_back(dwords);
      if (!skip) {
        slot_microcode[type].resize(dwords);
        for (uint32_t i = 0; i < dwords; ++i) slot_microcode[type][i] = BigAt(memory, address + 4 * i);
      }
    } else if (kind < 73) {  // IM_LOAD_IMMEDIATE
      const uint32_t type = Rand(2), dwords = 1 + Rand(Chance(50) ? 8 : 200);
      bool skip;
      const bool p = Predicated(skip);
      out.push_back(Type3(pm4::IM_LOAD_IMMEDIATE, 2 + dwords, p));
      out.push_back(type);
      out.push_back(dwords);
      std::vector<uint32_t> words(dwords);
      for (uint32_t& w : words) w = Chance(70) ? 0x1000u + Rand(4) : uint32_t(rng()), out.push_back(w);
      if (!skip) slot_microcode[type] = words;
    } else if (kind < 92) {  // draws
      const uint32_t which = Rand(3);
      const uint32_t opcode = which == 0 ? pm4::DRAW_INDX : which == 1 ? pm4::DRAW_INDX_2 : pm4::DRAW_INDX_BIN;
      const uint32_t s = Rand(10);
      const uint32_t source = s < 5 ? 0 : s < 9 ? 2 : 1;  // DMA, auto, immediate
      uint32_t initiator = (1 + Rand(512)) << 16 | Rand(2) << 11 | Rand(4) << 8 | source << 6 | Rand(0x40);
      const uint32_t base = uint32_t(rng()), size = uint32_t(rng());
      std::vector<uint32_t> immediate;
      if (source == 1) immediate.resize(Rand(6));
      for (uint32_t& i : immediate) i = uint32_t(rng());
      const uint32_t before = (opcode == pm4::DRAW_INDX_2 ? 0 : 1) + (opcode == pm4::DRAW_INDX_BIN ? 2 : 0);
      const uint32_t count = before + 1 + (source == 0 ? 2 : 0) + uint32_t(immediate.size());
      bool skip;
      const bool p = Predicated(skip);
      out.push_back(Type3(opcode, count, p));
      if (opcode != pm4::DRAW_INDX_2) out.push_back(uint32_t(rng()));  // the visibility query
      out.push_back(initiator);
      if (opcode == pm4::DRAW_INDX_BIN) out.push_back(uint32_t(rng())), out.push_back(uint32_t(rng()));
      if (source == 0) out.push_back(base), out.push_back(size);
      for (uint32_t i : immediate) out.push_back(i);
      if (!skip) ModelDraw(initiator, source == 0, base, size, immediate);
    } else if (kind < 94) {  // the EDRAM mode and the visibility query a draw reads
      const uint32_t which = Rand(4);
      if (which < 3) {
        const uint32_t mode = which == 0 ? 6 : which == 1 ? 4 + Rand(2) : Rand(8) | (uint32_t(rng()) & ~7u);
        out.push_back(Type0(reg::RB_MODECONTROL, 1)), out.push_back(mode);
        Set(reg::RB_MODECONTROL, mode);
      } else {
        const uint32_t viz = Chance(50) ? 0x81 : Rand(2);
        out.push_back(Type0(reg::PA_SC_VIZ_QUERY, 1)), out.push_back(viz);
        Set(reg::PA_SC_VIZ_QUERY, viz);
      }
    } else if (kind < 96) {  // bins
      const uint64_t value = Chance(50) ? ~0ull : Chance(50) ? 0 : (uint64_t(rng()) << 32 | rng());
      const bool mask = Chance(50);
      out.push_back(Type3(mask ? pm4::SET_BIN_MASK : pm4::SET_BIN_SELECT, 2));
      out.push_back(uint32_t(value >> 32)), out.push_back(uint32_t(value));
      (mask ? bin_mask : bin_select) = value;
    } else if (kind < 98) {  // the special registers: scratch (not mirrored: SCRATCH_UMSK 0) and a coherency request
      if (Chance(50)) {
        const uint32_t n = 1 + Rand(8), first = reg::SCRATCH_REG0 + Rand(9 - n);
        out.push_back(Type0(first, n));
        for (uint32_t i = 0; i < n; ++i) {
          const uint32_t v = Value();
          out.push_back(v);
          Set(first + i, v);
          special_written.push_back(first + i);
        }
      } else {
        const uint32_t v = uint32_t(rng()) & 0x7FFFFFFF;
        out.push_back(Type0(reg::COHER_STATUS_HOST - 1, 3));
        out.push_back(0x1000), out.push_back(v), out.push_back(0x22);
        Set(reg::COHER_STATUS_HOST - 1, 0x1000), Set(reg::COHER_STATUS_HOST, v | 0x80000000u),
            Set(reg::COHER_STATUS_HOST + 1, 0x22);
        special_written.push_back(reg::COHER_STATUS_HOST - 1), special_written.push_back(reg::COHER_STATUS_HOST),
            special_written.push_back(reg::COHER_STATUS_HOST + 1);
      }
    } else {  // padding and NOPs
      if (Chance(50)) {
        out.push_back(0);
      } else {
        const uint32_t n = 1 + Rand(4);
        out.push_back(Type3(pm4::NOP, n));
        for (uint32_t i = 0; i < n; ++i) out.push_back(uint32_t(rng()));
      }
    }
  }

  // Between kicks, as a CPU would: constant sources and shaders rewritten (a shader at the same address with a new
  // content, a size change).
  void ChangeMemory(bool first) {
    const uint32_t changes = first ? kDataDwords : Rand(64);
    for (uint32_t i = 0; i < changes; ++i) SetBigAt(memory, kData + 4 * (first ? i : Rand(kDataDwords)), uint32_t(rng()));
    for (uint32_t slot = 0; slot < kShaderSlots; ++slot) {
      if (!first && !Chance(10)) continue;
      shader_words[slot] = 1 + Rand(Chance(30) ? kShaderSlotDwords : 96);
      const uint32_t address = kShaderArea + slot * kShaderSlotDwords * 4;
      if (first || Chance(50)) {
        for (uint32_t i = 0; i < kShaderSlotDwords; ++i) SetBigAt(memory, address + 4 * i, 0x5000u * slot + uint32_t(rng() % 7));
      } else {
        SetBigAt(memory, address + 4 * Rand(shader_words[slot]), uint32_t(rng()));  // one word of the same shader
      }
    }
  }
};

void RunModel(bool async, uint32_t seed, uint32_t kicks, bool immediate_heavy = false) {
  std::vector<uint8_t> memory(kMemoryBytes);
  CommandProcessor cp(memory.data());
  cp.InitializeRingBuffer({}, kRing, kRingLog2);
  CHECK(cp.ring_dwords() == kRingDwords);
  ModelStream s(memory, seed);
  s.immediate_heavy = immediate_heavy;
  s.model.assign(cp.registers(), cp.registers() + reg::kRegisterCount);
  s.ChangeMemory(true);
  ModelRecorder recorder;
  std::unique_ptr<AsyncRenderer> asynchronous;
  if (async) asynchronous = std::make_unique<AsyncRenderer>(cp, recorder, size_t(1) << 20);
  cp.SetRenderer(async ? static_cast<Renderer*>(asynchronous.get()) : &recorder);
  // The draw's registers start known: colour and depth, no visibility query.
  {
    std::vector<uint32_t> start = {Type0(reg::RB_MODECONTROL, 1), 4, Type0(reg::PA_SC_VIZ_QUERY, 1), 0};
    s.model[reg::RB_MODECONTROL] = 4, s.model[reg::PA_SC_VIZ_QUERY] = 0;
    for (uint32_t d : start) SetBigAt(memory, kRing + 4 * s.ring_write, d), s.ring_write = (s.ring_write + 1) % kRingDwords;
    cp.WriteRegister(reg::CP_RB_WPTR, s.ring_write);
    CHECK(cp.Execute());
  }
  size_t events = 0;
  for (uint32_t k = 0; k < kicks; ++k) {
    if (k) s.ChangeMemory(false);
    s.expected.clear();
    recorder.expected = &s.expected;
    recorder.seen = 0;
    std::vector<uint32_t> ring;
    // Some of the kick in an indirect buffer the ring calls.
    const bool use_ib = s.Chance(30);
    const uint32_t ib_at = use_ib ? s.Rand(48) : ~0u;
    std::vector<uint32_t> ib;
    for (uint32_t p = 0; ring.size() < 1200 && p < 64; ++p) {
      if (p == ib_at) {
        for (uint32_t q = 0; q < 24 && ib.size() < kIbDwords - 600; ++q) s.Packet(ib);
        ring.push_back(Type3(s.Chance(50) ? pm4::INDIRECT_BUFFER : pm4::INDIRECT_BUFFER_PFD, 2));
        ring.push_back(kIb), ring.push_back(uint32_t(ib.size()));
        ++s.indirect;
      } else {
        s.Packet(ring);
      }
    }
    for (size_t i = 0; i < ib.size(); ++i) SetBigAt(memory, kIb + 4 * uint32_t(i), ib[i]);
    if (s.ring_write + ring.size() > kRingDwords) ++s.wraps;
    for (uint32_t d : ring) SetBigAt(memory, kRing + 4 * s.ring_write, d), s.ring_write = (s.ring_write + 1) % kRingDwords;
    cp.WriteRegister(reg::CP_RB_WPTR, s.ring_write);
    recorder.special = s.special_written;
    std::sort(recorder.special.begin(), recorder.special.end());
    recorder.special.erase(std::unique(recorder.special.begin(), recorder.special.end()), recorder.special.end());
    CHECK(cp.Execute());
    if (async) asynchronous->Drain();
    if (recorder.seen != s.expected.size()) {
      std::printf("  kick %u: %zu events, the model %zu\n", k, recorder.seen, s.expected.size());
      ++recorder.mismatches;
    }
    events += recorder.seen;
    if (recorder.mismatches) break;
  }
  cp.SetRenderer(nullptr);
  asynchronous.reset();
  CHECK(recorder.mismatches == 0);
  CHECK(s.draws > 500 && s.copies > 10 && s.wraps > 10 && s.indirect > 10 && s.predicated_skipped > 10);
  std::printf("gfx_cp_packet_tests: model (%s%s, seed %u): %u packets, %u draws, %u copies, %u ring wraps, %u indirect "
              "buffers, %u predicated packets skipped: %u differences\n",
              async ? "asynchronous renderer" : "synchronous", immediate_heavy ? ", immediate shader loads" : "", seed, s.packets, s.draws, s.copies, s.wraps, s.indirect,
              s.predicated_skipped, recorder.mismatches);
  (void)events;
}

// ---------------------------------------------------------------------------------------------------------------
// Captures.

uint64_t Mix(uint64_t h, uint64_t v) {
  h ^= v;
  h *= 0x9E3779B97F4A7C15ull;
  return h ^ (h >> 29);
}
uint64_t HashWords(uint64_t h, const uint32_t* words, size_t n) {
  size_t i = 0;
  for (; i + 2 <= n; i += 2) {
    uint64_t v;
    std::memcpy(&v, words + i, 8);
    h = Mix(h, v);
  }
  if (i < n) h = Mix(h, words[i]);
  return Mix(h, n);
}

struct DigestRenderer : Renderer {
  std::vector<uint64_t> events;  // one hash an event
  uint64_t draws = 0, copies = 0, swaps = 0;
  uint64_t ShaderHash(const Shader* s) {
    if (!s) return 1;
    return Mix(HashWords(s->hash, s->microcode.data(), s->microcode.size()), s->type);
  }
  void Draw(const DrawCall& d) override {
    ++draws;
    uint64_t h = Mix(0xD4A3, d.primitive_type);
    h = Mix(h, d.index_count), h = Mix(h, uint32_t(d.source)), h = Mix(h, d.index_32), h = Mix(h, d.major_mode_explicit);
    h = Mix(h, d.edram_mode), h = Mix(h, d.index_base), h = Mix(h, d.index_bytes), h = Mix(h, uint32_t(d.index_endian));
    h = HashWords(h, d.immediate.data(), d.immediate.size());
    h = Mix(h, ShaderHash(d.vertex_shader)), h = Mix(h, ShaderHash(d.pixel_shader));
    events.push_back(HashWords(h, d.registers, reg::kRegisterCount));
  }
  void Copy(const uint32_t* registers) override {
    ++copies;
    events.push_back(HashWords(0xC0B7, registers, reg::kRegisterCount));
  }
  void Swap(uint32_t frontbuffer, uint32_t width, uint32_t height, const uint32_t* registers) override {
    ++swaps;
    events.push_back(HashWords(Mix(Mix(Mix(0x5AB, frontbuffer), width), height), registers, reg::kRegisterCount));
  }
};

// A capture's chunks, as capture::Replay applies them, with a look at each kick's packets before it runs.
struct PacketCensus {
  std::map<uint32_t, std::vector<uint32_t>> payload;  // by opcode (128: type 0, 129: type 1): payload dwords a packet
  std::vector<uint32_t> shader_dwords, constant_dwords;  // IM_LOAD sizes, LOAD_ALU_CONSTANT sizes
  void Walk(const uint8_t* physical, uint64_t bytes, uint32_t base, uint32_t capacity, uint32_t read, uint32_t write,
            int depth) {
    if (depth > 4 || !capacity) return;
    auto at = [&](uint32_t offset) -> uint32_t {
      const uint64_t address = uint64_t(base) + 4ull * (offset % capacity);
      if (address + 4 > bytes) return 0;
      uint32_t v;
      std::memcpy(&v, physical + address, 4);
      return std::byteswap(v);
    };
    uint32_t left = write >= read ? write - read : capacity - read + write, offset = read;
    while (left) {
      const uint32_t packet = at(offset);
      ++offset, --left;
      if (!packet) continue;
      const uint32_t type = packet >> 30;
      uint32_t n = 0;
      if (type == 0) {
        n = ((packet >> 16) & 0x3FFF) + 1;
        payload[128].push_back(n);
      } else if (type == 1) {
        n = 2;
        payload[129].push_back(n);
      } else if (type == 3) {
        n = ((packet >> 16) & 0x3FFF) + 1;
        const uint32_t opcode = (packet >> 8) & 0x7F;
        payload[opcode].push_back(n);
        if (n > left) return;
        if ((opcode == pm4::INDIRECT_BUFFER || opcode == pm4::INDIRECT_BUFFER_PFD) && n >= 2) {
          const uint32_t address = at(offset) & 0x1FFFFFFF, dwords = at(offset + 1) & 0xFFFFF;
          if (dwords) WalkLinear(physical, bytes, address, dwords, depth + 1);
        } else if (opcode == pm4::IM_LOAD && n >= 2) {
          shader_dwords.push_back(at(offset + 1) & 0xFFFF);
        } else if (opcode == pm4::LOAD_ALU_CONSTANT && n >= 3) {
          constant_dwords.push_back(at(offset + 2) & 0xFFF);
        }
      }
      if (n > left) return;
      offset += n, left -= n;
    }
  }
  void WalkLinear(const uint8_t* physical, uint64_t bytes, uint32_t address, uint32_t dwords, int depth) {
    // An indirect buffer: from its start to its end, not wrapping.
    Walk(physical, bytes, address, dwords + 1, 0, dwords, depth);
  }
};

bool ReplayCapture(const std::string& path, CommandProcessor& cp, uint8_t* physical, uint64_t bytes,
                   const std::function<void()>& before_memory, PacketCensus* census, uint64_t& ns_kicks, uint32_t& kicks,
                   uint32_t& failed) {
  capture::Reader reader;
  if (!reader.Open(path)) {
    std::printf("gfx_cp_packet_tests: %s: %s\n", path.c_str(), reader.error().c_str());
    return false;
  }
  uint32_t type;
  std::vector<uint8_t> payload;
  auto u32 = [&](size_t at) {
    uint32_t v = 0;
    if (at + 4 <= payload.size()) std::memcpy(&v, payload.data() + at, 4);
    return v;
  };
  ns_kicks = 0, kicks = 0, failed = 0;
  while (reader.Next(type, payload)) {
    switch (type) {
      case capture::kRegisters:
        cp.Restore(reinterpret_cast<const uint32_t*>(payload.data() + 4),
                   std::min<uint32_t>(u32(0), uint32_t((payload.size() - 4) / 4)));
        break;
      case capture::kShaders: {
        const uint32_t vs = u32(0), ps = u32(4);
        if (8 + (uint64_t(vs) + ps) * 4 > payload.size()) return false;
        const uint32_t* words = reinterpret_cast<const uint32_t*>(payload.data() + 8);
        cp.RestoreShader(0, std::vector<uint32_t>(words, words + vs));
        cp.RestoreShader(1, std::vector<uint32_t>(words + vs, words + vs + ps));
        break;
      }
      case capture::kPages: {
        if (before_memory) before_memory();
        const uint32_t count = u32(0);
        if (4 + uint64_t(count) * (4 + capture::kPageBytes) > payload.size()) return false;
        for (uint32_t i = 0; i < count; ++i) {
          const uint8_t* entry = payload.data() + 4 + size_t(i) * (4 + capture::kPageBytes);
          uint32_t page;
          std::memcpy(&page, entry, 4);
          if ((uint64_t(page) + 1) * capture::kPageBytes > bytes) continue;
          std::memcpy(physical + size_t(page) * capture::kPageBytes, entry + 4, capture::kPageBytes);
        }
        break;
      }
      case capture::kGammaRamp:
        if (payload.size() >= (256 + 384) * 4) {
          const uint32_t* words = reinterpret_cast<const uint32_t*>(payload.data());
          cp.RestoreGammaRamp(words, words + 256);
        }
        break;
      case capture::kKick: {
        ++kicks;
        if (census) census->Walk(physical, bytes, u32(0) & 0x1FFFFFFF, u32(4), u32(8), u32(12), 0);
        const auto start = std::chrono::steady_clock::now();
        if (!cp.Replay(u32(0), u32(4), u32(8), u32(12))) ++failed;
        ns_kicks += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
        break;
      }
      default:
        break;
    }
  }
  return reader.error().empty();
}

constexpr uint64_t kCapturePhysical = 0x20000000;

std::vector<uint64_t> DigestCapture(const std::string& path, bool async, DigestRenderer& digest) {
  std::vector<uint8_t> physical(kCapturePhysical);
  CommandProcessor cp(physical.data());
  std::unique_ptr<AsyncRenderer> asynchronous;
  if (async) asynchronous = std::make_unique<AsyncRenderer>(cp, digest, size_t(16) << 20);
  cp.SetRenderer(async ? static_cast<Renderer*>(asynchronous.get()) : &digest);
  uint64_t ns = 0;
  uint32_t kicks = 0, failed = 0;
  const bool ok = ReplayCapture(path, cp, physical.data(), physical.size(),
                                [&] {
                                  if (asynchronous) asynchronous->Drain();
                                },
                                nullptr, ns, kicks, failed);
  if (asynchronous) asynchronous->Drain();
  cp.SetRenderer(nullptr);
  asynchronous.reset();
  CHECK(ok);
  return digest.events;
}

uint64_t Total(const std::vector<uint64_t>& events) { return HashWords(0, reinterpret_cast<const uint32_t*>(events.data()), 2 * events.size()); }

bool WriteDigest(const std::string& file, const std::vector<uint64_t>& events) {
  std::FILE* f = std::fopen(file.c_str(), "w");
  if (!f) return false;
  std::fprintf(f, "%zu %016llx\n", events.size(), (unsigned long long)Total(events));
  for (uint64_t e : events) std::fprintf(f, "%016llx\n", (unsigned long long)e);
  std::fclose(f);
  return true;
}
bool ReadDigest(const std::string& file, std::vector<uint64_t>& events) {
  std::FILE* f = std::fopen(file.c_str(), "r");
  if (!f) return false;
  size_t n = 0;
  unsigned long long total = 0, e = 0;
  if (std::fscanf(f, "%zu %llx", &n, &total) != 2) return std::fclose(f), false;
  events.clear();
  while (events.size() < n && std::fscanf(f, "%llx", &e) == 1) events.push_back(e);
  std::fclose(f);
  return events.size() == n;
}

// The capture's digests synchronous and asynchronous agree, and with `expect`, equal the file's.
void CaptureDigests(const std::string& path, const std::string& write, const std::string& expect) {
  DigestRenderer sync_digest, async_digest;
  const auto t0 = std::chrono::steady_clock::now();
  const std::vector<uint64_t> sync = DigestCapture(path, false, sync_digest);
  const std::vector<uint64_t> async = DigestCapture(path, true, async_digest);
  const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  size_t first = 0;
  while (first < sync.size() && first < async.size() && sync[first] == async[first]) ++first;
  const bool agree = sync.size() == async.size() && first == sync.size();
  CHECK(agree);
  CHECK(!sync.empty());
  std::printf("gfx_cp_packet_tests: %s: %llu draws, %llu copies, %llu swaps, digest %016llx; asynchronous %s",
              path.c_str(), (unsigned long long)sync_digest.draws, (unsigned long long)sync_digest.copies,
              (unsigned long long)sync_digest.swaps, (unsigned long long)Total(sync), agree ? "the same" : "DIFFERENT");
  if (!agree) std::printf(" (first at event %zu of %zu / %zu)", first, sync.size(), async.size());
  std::printf(" (%.1f s)\n", s);
  if (!write.empty()) CHECK(WriteDigest(write, sync));
  if (!expect.empty()) {
    std::vector<uint64_t> want;
    if (!ReadDigest(expect, want)) {
      std::printf("gfx_cp_packet_tests: %s: no digest to compare with\n", expect.c_str());
      ++g_failures;
      return;
    }
    size_t at = 0;
    while (at < want.size() && at < sync.size() && want[at] == sync[at]) ++at;
    const bool same = want.size() == sync.size() && at == want.size();
    CHECK(same);
    std::printf("gfx_cp_packet_tests: %s against %s: %s", path.c_str(), expect.c_str(), same ? "the same" : "DIFFERENT");
    if (!same) std::printf(" (first at event %zu of %zu / %zu)", at, sync.size(), want.size());
    std::printf("\n");
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Micro-benches: each handler alone, packets of one kind in an indirect buffer run again and again.

struct NullRenderer : Renderer {
  uint64_t draws = 0;
  void Draw(const DrawCall&) override { ++draws; }
};

struct Bench {
  std::vector<uint8_t> memory = std::vector<uint8_t>(size_t(64) << 20);
  static constexpr uint32_t kIbAddress = 0x100000, kSource = 0x2000000, kShaders = 0x2800000;
  std::vector<uint32_t> ib;
  uint32_t packets = 0;
  void Begin() { ib.clear(), packets = 0; }
  void Put(std::initializer_list<uint32_t> words) { ib.insert(ib.end(), words); }
  void Store() {
    for (size_t i = 0; i < ib.size(); ++i) SetBigAt(memory, kIbAddress + 4 * uint32_t(i), ib[i]);
  }
};

// ns a packet: the minimum over `passes` of the indirect buffer run `repeat` times.
double Time(Bench& b, CommandProcessor& cp, uint32_t passes, uint32_t repeat, AsyncRenderer* async) {
  b.Store();
  double best = 1e30;
  for (uint32_t pass = 0; pass <= passes; ++pass) {
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < repeat; ++i) cp.ExecuteIndirect(Bench::kIbAddress, uint32_t(b.ib.size()));
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    if (async) async->Drain();
    if (pass) best = std::min(best, ns / (double(repeat) * b.packets));
  }
  return best;
}

// IM_LOAD_IMMEDIATE: the same microcode, wherever in the stream it lands, is swapped and hashed once; other microcode
// at the same place is loaded again; every draw sees the microcode loaded last, in both shader slots.
void ImmediateLoads() {
  auto b = std::make_unique<Bench>();
  CommandProcessor cp(b->memory.data());
  struct LastDraw : Renderer {
    std::vector<uint32_t> vertex, pixel;
    uint64_t vertex_hash = 0, draws = 0;
    void Draw(const DrawCall& d) override {
      vertex = d.vertex_shader ? d.vertex_shader->microcode : std::vector<uint32_t>{};
      pixel = d.pixel_shader ? d.pixel_shader->microcode : std::vector<uint32_t>{};
      vertex_hash = d.vertex_shader ? d.vertex_shader->hash : 0;
      ++draws;
    }
  } last;
  cp.SetRenderer(&last);
  auto words_of = [](uint32_t seed) {
    std::vector<uint32_t> words(63 + seed % 2);  // odd and even lengths
    for (uint32_t i = 0; i < words.size(); ++i) words[i] = 0x10000u * seed + i;
    return words;
  };
  auto load = [&](uint32_t type, const std::vector<uint32_t>& words) {
    b->Put({Type3(pm4::IM_LOAD_IMMEDIATE, 2 + uint32_t(words.size())), type, uint32_t(words.size())});
    b->ib.insert(b->ib.end(), words.begin(), words.end());
  };
  auto run = [&](uint32_t pad, uint32_t vertex, uint32_t pixel) {
    b->Begin();
    for (uint32_t i = 0; i < pad; ++i) b->Put({Type3(pm4::NOP, 1), 0});
    load(0, words_of(vertex));
    if (pixel) load(1, words_of(pixel));
    b->Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 4});
    b->Store();
    cp.ExecuteIndirect(Bench::kIbAddress, uint32_t(b->ib.size()));
    CHECK(last.vertex == words_of(vertex));
    CHECK(last.vertex_hash == Fnv1a(words_of(vertex)));
    if (pixel) CHECK(last.pixel == words_of(pixel));
  };
  const auto misses = [&, start = cp.shader_load_misses()] { return cp.shader_load_misses() - start; };
  for (uint32_t pad = 0; pad < 8; ++pad) run(pad, 1, 0);
  CHECK(misses() == 1);
  run(0, 2, 0);
  run(3, 1, 0);
  run(0, 2, 0);
  CHECK(misses() == 2);
  run(1, 1, 1);  // the same microcode in both slots
  run(2, 2, 1);
  run(0, 1, 2);
  CHECK(misses() == 2);
  CHECK(last.draws == 14);
  // More shaders than the cache keeps: all of them right, the first loaded again after the cache was emptied.
  for (uint32_t seed = 3; seed < 4200; ++seed) run(seed % 5, seed, 0);
  CHECK(misses() == 4199);
  run(0, 1, 0);
  CHECK(misses() == 4200);
  cp.SetRenderer(nullptr);
  std::printf("gfx_cp_packet_tests: immediate loads: %llu draws, %llu loads swapped and hashed\n",
              (unsigned long long)last.draws, (unsigned long long)misses());
}

// A full queue: the renderer thread takes 2 ms a draw and the queue holds about two, so the producer waits for room
// at nearly every draw. Every draw arrives, in order, and the producer wakes as room frees: the run takes the target's
// time, not that plus a timer's tick a wait.
void FullQueue() {
  struct SlowTarget : Renderer {
    std::vector<uint32_t> bases;
    void Draw(const DrawCall& d) override {
      const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
      while (std::chrono::steady_clock::now() < until) {
      }
      bases.push_back(d.index_base);
    }
  } target;
  auto b = std::make_unique<Bench>();
  CommandProcessor cp(b->memory.data());
  constexpr uint32_t kDraws = 60;
  double ms = 0;
  {
    AsyncRenderer async(cp, target, 512);
    cp.SetRenderer(&async);
    b->Begin();
    for (uint32_t p = 0; p < kDraws; ++p) {
      b->Put({Type3(pm4::DRAW_INDX, 4), 0, 3u << 16 | 0u << 6 | 4, 0x1000000u + 64 * p, 2u << 30 | 3});
    }
    b->Store();
    const auto start = std::chrono::steady_clock::now();
    cp.ExecuteIndirect(Bench::kIbAddress, uint32_t(b->ib.size()));
    async.Drain();
    ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    cp.SetRenderer(nullptr);
  }
  CHECK(target.bases.size() == kDraws);
  for (uint32_t p = 0; p < target.bases.size() && p < kDraws; ++p) CHECK(target.bases[p] == ((0x1000000u + 64 * p) & 0x1FFFFFFF));
  const double ideal = 2.0 * kDraws;
  CHECK(ms < 1.25 * ideal + 10);
  std::printf("gfx_cp_packet_tests: full queue, %u draws of 2 ms through 512 bytes: %.1f ms (the target's %.0f ms)\n",
              kDraws, ms, ideal);
}

struct BenchRow {
  std::string name;
  double ns_off = 0, ns_on = 0;  // the timers off, on
  uint32_t dwords = 0;           // dwords a packet
};

void Benches(bool long_run, const std::string& only_case = "", const std::string& timers = "") {
  const uint32_t passes = long_run ? 9 : 3, target_dwords = long_run ? 600000 : 120000;
  auto b = std::make_unique<Bench>();
  CommandProcessor cp(b->memory.data());
  NullRenderer null_target;
  for (uint32_t i = 0; i < 0x10000; ++i) SetBigAt(b->memory, Bench::kSource + 4 * i, 0x3F800000u + i);
  for (uint32_t i = 0; i < 0x4000; ++i) SetBigAt(b->memory, Bench::kShaders + 4 * i, 0x10000u * (i % 7) + i);
  std::vector<BenchRow> rows;
  auto run = [&](const char* name, uint32_t dwords_per_packet, auto&& put_one, bool with_async, uint32_t least_packets = 0) {
    if (!only_case.empty() && std::string(name).find(only_case) == std::string::npos) return;
    b->Begin();
    while (b->ib.size() + dwords_per_packet < target_dwords || b->packets < least_packets) put_one(*b, b->packets), ++b->packets;
    const uint32_t repeat = 4;
    BenchRow row{name, 0, 0, dwords_per_packet};
    std::unique_ptr<AsyncRenderer> async;
    if (with_async) async = std::make_unique<AsyncRenderer>(cp, null_target, size_t(8) << 20);
    cp.SetRenderer(with_async ? static_cast<Renderer*>(async.get()) : &null_target);
    const bool saved = g_diagnostics.load();
    g_diagnostics = false;
    if (timers != "on") row.ns_off = Time(*b, cp, passes, repeat, async.get());
    g_diagnostics = true;
    if (timers != "off") row.ns_on = Time(*b, cp, passes, repeat, async.get());
    g_diagnostics = saved;
    cp.SetRenderer(nullptr);
    async.reset();
    rows.push_back(row);
  };
  const uint32_t kAuto = 3u << 16 | 2u << 6 | 4;  // 3 indices, auto, triangle list
  run("NOP (1 dword)", 2, [](Bench& b, uint32_t) { b.Put({Type3(pm4::NOP, 1), 0}); }, false);
  for (uint32_t n : {4u, 16u, 64u}) {
    static char names[3][48];
    char* name = names[n == 4 ? 0 : n == 16 ? 1 : 2];
    std::snprintf(name, 48, "type-0 run (%u dwords)", n);
    run(name, n + 1, [n](Bench& b, uint32_t p) {
      b.ib.push_back(Type0(reg::kAluConstants + 8 * (p % 64), n));
      for (uint32_t i = 0; i < n; ++i) b.ib.push_back(p + i);
    }, false);
  }
  for (uint32_t n : {4u, 16u, 64u}) {
    static char names[3][48];
    char* name = names[n == 4 ? 0 : n == 16 ? 1 : 2];
    std::snprintf(name, 48, "SET_CONSTANT (%u dwords)", n);
    run(name, n + 2, [n](Bench& b, uint32_t p) {
      b.ib.push_back(Type3(pm4::SET_CONSTANT, n + 1));
      b.ib.push_back((p % 3 == 2 ? 4u : 0u) << 16 | (p % 3 == 2 ? 0x400 + 8 * (p % 32) : 8 * (p % 64)));
      for (uint32_t i = 0; i < n; ++i) b.ib.push_back(p + i);
    }, false);
  }
  for (uint32_t n : {16u, 64u}) {
    static char names[2][48];
    char* name = names[n == 16 ? 0 : 1];
    std::snprintf(name, 48, "LOAD_ALU_CONSTANT (%u dwords)", n);
    run(name, 4, [n](Bench& b, uint32_t p) {
      b.Put({Type3(pm4::LOAD_ALU_CONSTANT, 3), Bench::kSource + 4 * (8 * (p % 512)), 8 * (p % 64), n});
    }, false);
  }
  for (uint32_t n : {64u, 256u}) {
    static char names[2][48];
    char* name = names[n == 64 ? 0 : 1];
    std::snprintf(name, 48, "IM_LOAD (%u dwords, reloaded)", n);
    run(name, 3, [n](Bench& b, uint32_t p) {
      const uint32_t type = p & 1, which = (p >> 1) % 3;
      b.Put({Type3(pm4::IM_LOAD, 2), (Bench::kShaders + 0x1000 * (which + 3 * type)) | type, n});
    }, false);
  }
  // Immediate loads at more addresses than the shader cache keeps (4096): 6 shaders loaded again and again, and a
  // different one every load.
  for (uint32_t n : {64u, 128u}) {
    static char names[4][64];
    char* name = names[n == 64 ? 0 : 1];
    std::snprintf(name, 64, "IM_LOAD_IMMEDIATE (%u dwords, 6 shaders)", n);
    run(name, n + 3, [n](Bench& b, uint32_t p) {
      b.Put({Type3(pm4::IM_LOAD_IMMEDIATE, n + 2), p & 1, n});
      for (uint32_t i = 0; i < n; ++i) b.ib.push_back(0x10000u * (p % 6) + i);
    }, false, 4500);
    name = names[n == 64 ? 2 : 3];
    std::snprintf(name, 64, "IM_LOAD_IMMEDIATE (%u dwords, all different)", n);
    run(name, n + 3, [n](Bench& b, uint32_t p) {
      b.Put({Type3(pm4::IM_LOAD_IMMEDIATE, n + 2), p & 1, n});
      for (uint32_t i = 0; i < n; ++i) b.ib.push_back(0x10000u * p + i);
    }, false, 4500);
  }
  run("DRAW_INDX_2 auto (no-op renderer)", 2, [&](Bench& b, uint32_t) { b.Put({Type3(pm4::DRAW_INDX_2, 1), kAuto}); }, false);
  run("DRAW_INDX DMA (no-op renderer)", 5, [&](Bench& b, uint32_t p) {
    b.Put({Type3(pm4::DRAW_INDX, 4), 0, 3u << 16 | 0u << 6 | 4, 0x1000000u + 64 * (p % 64), 2u << 30 | 3});
  }, false);
  run("DRAW_INDX DMA (asynchronous renderer)", 5, [&](Bench& b, uint32_t p) {
    b.Put({Type3(pm4::DRAW_INDX, 4), 0, 3u << 16 | 0u << 6 | 4, 0x1000000u + 64 * (p % 64), 2u << 30 | 3});
  }, true);
  run("SET_CONSTANT 16 + DRAW_INDX (asynchronous renderer)", 23, [&](Bench& b, uint32_t p) {
    b.ib.push_back(Type3(pm4::SET_CONSTANT, 17));
    b.ib.push_back(8 * (p % 64));
    for (uint32_t i = 0; i < 16; ++i) b.ib.push_back(p + i);
    b.Put({Type3(pm4::DRAW_INDX, 4), 0, 3u << 16 | 0u << 6 | 4, 0x1000000u + 64 * (p % 64), 2u << 30 | 3});
  }, true);
  std::printf("gfx_cp_packet_tests: micro-benches (ns a packet, minimum of %u passes; timers off / on):\n", passes);
  for (const BenchRow& r : rows) {
    std::printf("  %-52s %7.2f  %7.2f   (%u dwords, %.2f ns a dword)\n", r.name.c_str(), r.ns_off, r.ns_on, r.dwords,
                r.ns_off / r.dwords);
  }
}

void Profile(const std::string& path) {
  std::vector<uint8_t> physical(kCapturePhysical);
  NullRenderer null_target;
  PacketCensus census;
  double tsc_per_ns = 0;
  {
    const auto t0 = std::chrono::steady_clock::now();
    const uint64_t c0 = __rdtsc();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(100)) {
    }
    tsc_per_ns = double(__rdtsc() - c0) / std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
  }
  uint64_t ns_on = 0, ns_off = 0;
  uint32_t kicks = 0, failed = 0;
  std::array<uint64_t, 129> ticks{};
  std::array<uint64_t, 128> counts{};
  uint64_t shader_misses = 0;
  for (int timers = 1; timers >= 0; --timers) {
    std::fill(physical.begin(), physical.end(), uint8_t(0));
    CommandProcessor cp(physical.data());
    cp.SetRenderer(&null_target);
    g_diagnostics = timers != 0;
    uint64_t& ns = timers ? ns_on : ns_off;
    ReplayCapture(path, cp, physical.data(), physical.size(), {}, timers ? &census : nullptr, ns, kicks, failed);
    if (timers) {
      for (uint32_t op = 0; op < 129; ++op) ticks[op] = cp.opcode_ticks(op);
      counts = cp.opcode_counts();
      shader_misses = cp.shader_load_misses();
    }
    cp.SetRenderer(nullptr);
  }
  g_diagnostics = true;
  std::printf("gfx_cp_packet_tests: %s: %u kicks (%u stopped), %llu draws; the kicks %.2f ms with the timers, %.2f ms "
              "without\n",
              path.c_str(), kicks, failed, (unsigned long long)null_target.draws / 2, ns_on / 1e6, ns_off / 1e6);
  std::printf("  %-22s %10s %10s %12s %10s %10s\n", "opcode", "packets", "timed", "ns a packet", "dwords", "median");
  std::vector<std::pair<uint64_t, uint32_t>> order;
  for (uint32_t op = 0; op < 129; ++op) {
    if (ticks[op]) order.push_back({ticks[op], op});
  }
  std::sort(order.rbegin(), order.rend());
  for (const auto& [t, op] : order) {
    std::vector<uint32_t>& sizes = census.payload[op];
    std::sort(sizes.begin(), sizes.end());
    double mean = 0;
    for (uint32_t s : sizes) mean += s;
    mean = sizes.empty() ? 0 : mean / sizes.size();
    const uint64_t n = op == 128 ? sizes.size() + census.payload[129].size() : counts[op];
    const char* name = op == 128 ? "type 0/1" : pm4::OpcodeName(op);
    char hex[8];
    std::snprintf(hex, sizeof hex, "%02X", op);
    std::printf("  %-22s %10zu %10llu %12.1f %10.1f %10u\n", name ? name : hex, sizes.size(), (unsigned long long)n,
                n ? t / tsc_per_ns / double(n) : 0.0, mean, sizes.empty() ? 0u : sizes[sizes.size() / 2]);
  }
  auto summary = [](const char* what, std::vector<uint32_t>& v) {
    if (v.empty()) return;
    std::sort(v.begin(), v.end());
    double mean = 0;
    for (uint32_t s : v) mean += s;
    std::printf("  %s: %zu, dwords mean %.1f, median %u, 90%% %u, max %u\n", what, v.size(), mean / v.size(),
                v[v.size() / 2], v[v.size() * 9 / 10], v.back());
  };
  std::printf("  shader loads: %llu IM_LOAD, %llu IM_LOAD_IMMEDIATE, %llu of them swapped and hashed\n",
              (unsigned long long)counts[pm4::IM_LOAD], (unsigned long long)counts[pm4::IM_LOAD_IMMEDIATE],
              (unsigned long long)shader_misses);
  summary("IM_LOAD microcode", census.shader_dwords);
  summary("LOAD_ALU_CONSTANT", census.constant_dwords);
}

std::vector<std::string> Split(const char* list) {
  std::vector<std::string> out;
  std::string item;
  for (const char* c = list; c && *c; ++c) {
    if (*c == ';') {
      if (!item.empty()) out.push_back(item);
      item.clear();
    } else {
      item += *c;
    }
  }
  if (!item.empty()) out.push_back(item);
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  std::string digest, write, expect, profile;
  bool long_bench = false, only = false;
  uint32_t repeat = 1;
  std::string only_case, timers;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--bench") long_bench = true, only = true;
    else if (a == "--digest" && i + 1 < argc) digest = argv[++i], only = true;
    else if (a == "--write" && i + 1 < argc) write = argv[++i];
    else if (a == "--expect" && i + 1 < argc) expect = argv[++i];
    else if (a == "--profile" && i + 1 < argc) profile = argv[++i], only = true;
    else if (a == "--repeat" && i + 1 < argc) repeat = uint32_t(std::strtoul(argv[++i], nullptr, 10));
    else if (a == "--case" && i + 1 < argc) only_case = argv[++i];
    else if (a == "--timers" && i + 1 < argc) timers = argv[++i];
  }
  if (!digest.empty()) CaptureDigests(digest, write, expect);
  if (!profile.empty()) Profile(profile);
  for (uint32_t i = 0; long_bench && i < repeat; ++i) Benches(true, only_case, timers);
  if (!only) {
    // With the diagnostics (timers, recent packets) and without them: the packets take other paths.
    for (const bool diagnostics : {true, false}) {
      g_diagnostics = diagnostics;
      for (uint32_t seed : {1u, 2u, 3u}) RunModel(false, seed, 400);
      for (uint32_t seed : {1u, 4u}) RunModel(true, seed, 400);
      RunModel(false, 5, 600, true);
      RunModel(true, 6, 600, true);
    }
    g_diagnostics = true;
    ImmediateLoads();
    FullQueue();
    for (const std::string& path : Split(std::getenv("ANY360_CP_CAPTURES"))) CaptureDigests(path, "", "");
    Benches(false);
  }
  std::printf("gfx_cp_packet_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
