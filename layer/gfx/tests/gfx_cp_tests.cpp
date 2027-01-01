// Scenario tests of the command processor against the PM4 semantics: packets written by hand into a fake physical
// memory, executed synchronously (Execute) or by the worker thread, the effects read back from the register file,
// memory and a recording renderer.
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "any360/gfx/async_renderer.h"
#include "any360/gfx/capture.h"
#include "any360/gfx/command_processor.h"
#include "any360/xdk/d3d_records.h"
#include "any360/sys/graphics.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {
namespace record = any360::xdk::record;

using namespace any360;
using namespace any360::gfx;
using pm4::Type0;
using pm4::Type1;
using pm4::Type2;
using pm4::Type3;

int g_failures = 0;
#define CHECK(condition)                                                          \
  do {                                                                            \
    if (!(condition)) {                                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);                 \
      ++g_failures;                                                               \
    }                                                                             \
  } while (0)

std::vector<uint8_t> g_physical(0x200000);
constexpr uint32_t kRing = 0x10000, kRingLog2 = 10, kWriteBack = 0x8000, kData = 0x20000, kIb = 0x30000;  // 8 KB ring

uint32_t Big(uint32_t address) {
  uint32_t v;
  std::memcpy(&v, g_physical.data() + address, 4);
  return std::byteswap(v);
}
uint32_t Raw(uint32_t address) {
  uint32_t v;
  std::memcpy(&v, g_physical.data() + address, 4);
  return v;
}
void SetBig(uint32_t address, uint32_t value) {
  value = std::byteswap(value);
  std::memcpy(g_physical.data() + address, &value, 4);
}

struct Recorder : Renderer {
  std::vector<DrawCall> draws;
  std::vector<std::vector<uint32_t>> immediates;  // each draw's immediate indices, kept
  int copies = 0, swaps = 0, shaders = 0, invalidations = 0;
  uint32_t frontbuffer = 0, width = 0, height = 0, invalid_base = 0, invalid_size = 0;
  uint64_t last_hash = 0;
  void ShaderLoaded(const Shader& s) override { ++shaders, last_hash = s.hash; }
  void Draw(const DrawCall& d) override {
    draws.push_back(d);
    immediates.emplace_back(d.immediate.begin(), d.immediate.end());
  }
  void Copy(const uint32_t*) override { ++copies; }
  void Swap(uint32_t f, uint32_t w, uint32_t h, const uint32_t*) override { ++swaps, frontbuffer = f, width = w, height = h; }
  void Invalidate(uint32_t b, uint32_t s) override { ++invalidations, invalid_base = b, invalid_size = s; }
};

// A ring writer: packets appended at the write index, wrapping, then CP_RB_WPTR kicks.
struct Ring {
  CommandProcessor& cp;
  uint32_t write = 0;
  void Put(uint32_t dword) {
    SetBig(kRing + 4 * write, dword);
    write = (write + 1) % cp.ring_dwords();
  }
  void Put(std::initializer_list<uint32_t> dwords) {
    for (uint32_t d : dwords) Put(d);
  }
  void Kick() { cp.WriteRegister(reg::CP_RB_WPTR, write); }
  void Run() {
    Kick();
    CHECK(cp.Execute());
  }
};

void Fresh(CommandProcessor& cp, Ring& ring) {
  std::memset(g_physical.data(), 0, g_physical.size());
  cp.InitializeRingBuffer({}, kRing, kRingLog2);
  cp.EnableReadPointerWriteBack({}, kWriteBack, 6);
  ring.write = 0;
}

void RingAndRegisters() {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  Fresh(cp, ring);
  CHECK(cp.ring_dwords() == 2048);
  CHECK(cp.reg(reg::CP_RB_BASE) == kRing && cp.reg(reg::CP_RB_CNTL) == kRingLog2 && cp.reg(reg::CP_RB_RPTR_ADDR) == kWriteBack);
  // Type 0: a run of registers, then one register written three times (the last value stays); type 1; type 2.
  ring.Put({Type0(0x2000, 3), 0x11, 0x22, 0x33, Type0(0x2100, 3, true), 1, 2, 3, Type1(0x100, 0x200), 0xAA, 0xBB, Type2()});
  // Nothing runs before the write pointer moves.
  CHECK(cp.Execute() && cp.reg(0x2000) == 0);
  ring.Run();
  CHECK(cp.reg(0x2000) == 0x11 && cp.reg(0x2001) == 0x22 && cp.reg(0x2002) == 0x33);
  CHECK(cp.reg(0x2100) == 3 && cp.reg(0x2101) == 0);
  CHECK(cp.reg(0x100) == 0xAA && cp.reg(0x200) == 0xBB);
  // The read pointer: in the register, through MMIO, and written back big-endian.
  CHECK(cp.read_pointer() == 12 && cp.ReadRegister(reg::CP_RB_RPTR) == 12 && Big(kWriteBack) == 12 && cp.Idle());
  // A packet across the end of the ring.
  CommandProcessor wrap(g_physical.data());
  Ring w{wrap};
  Fresh(wrap, w);
  w.write = 2046;
  wrap.WriteRegister(reg::CP_RB_WPTR, 2046);
  CHECK(wrap.Execute());  // empty ring between 0 and 2046: zeros are type-0 writes of register 0
  w.Put({Type0(0x2005, 2), 0x55, 0x66, Type3(pm4::NOP, 1), 0});
  w.Run();
  CHECK(wrap.reg(0x2005) == 0x55 && wrap.reg(0x2006) == 0x66 && wrap.read_pointer() == 3 && Big(kWriteBack) == 3);
  // The waits for reads and prefetches to complete pass at once (nothing is in flight), their payload skipped.
  w.Put({Type3(pm4::WAIT_UNTIL_READ, 1), 0x1234, Type3(pm4::WAIT_IB_PFD_COMPLETE, 1), 0x5678, Type0(0x2007, 1), 0x77});
  w.Run();
  CHECK(wrap.reg(0x2007) == 0x77 && wrap.opcode_counts()[pm4::WAIT_UNTIL_READ] == 1 &&
        wrap.opcode_counts()[pm4::WAIT_IB_PFD_COMPLETE] == 1);
  // MMIO reads: the display constants and the register file.
  CHECK(cp.ReadRegister(reg::D1MODE_VIEWPORT_SIZE) == (1280u << 16 | 720u) && cp.ReadRegister(reg::RB_EDRAM_TIMING) == 0x08100748);
  CHECK(cp.ReadRegister(reg::D1MODE_INTERRUPT_STATUS) == 1 && cp.ReadRegister(0x2001) == 0x22);
  cp.SetDisplaySize(1920, 1080);
  CHECK(cp.ReadRegister(reg::D1MODE_VIEWPORT_SIZE) == (1920u << 16 | 1080u));
}

void Memory() {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  Fresh(cp, ring);
  // MEM_WRITE: little-endian as the GPU writes, unless the address asks for a swap.
  ring.Put({Type3(pm4::MEM_WRITE, 3), kData | 2, 0x12345678, 0x9ABCDEF0, Type3(pm4::MEM_WRITE, 2), (kData + 8) | 0, 0x12345678});
  ring.Put({Type3(pm4::MEM_WRITE, 2), (kData + 12) | 1, 0x11223344, Type3(pm4::MEM_WRITE, 2), (kData + 16) | 3, 0x11223344});
  ring.Run();
  CHECK(Big(kData) == 0x12345678 && Big(kData + 4) == 0x9ABCDEF0 && Raw(kData + 8) == 0x12345678);
  CHECK(Raw(kData + 12) == 0x22114433 && Raw(kData + 16) == 0x33441122);
  // Fences: EVENT_WRITE_SHD writes its value, or the vertical blank counter with bit 31 of the initiator.
  cp.Vblank();
  cp.Vblank();
  ring.Put({Type3(pm4::EVENT_WRITE_SHD, 3), 0x7, (kData + 20) | 2, 0xF00D, Type3(pm4::EVENT_WRITE_SHD, 3), 0x80000007,
            (kData + 24) | 2, 0xF00D});
  ring.Put({Type3(pm4::EVENT_WRITE, 1), 0x15});
  ring.Run();
  CHECK(Big(kData + 20) == 0xF00D && Big(kData + 24) == 2 && cp.counter() == 2 && cp.reg(reg::VGT_EVENT_INITIATOR) == 0x15);
  // REG_TO_MEM, REG_RMW (immediate masks, then masks from registers).
  ring.Put({Type0(0x1810, 3), 0xFF00FF00, 0x0F0F0F0F, 0x00000001, Type3(pm4::REG_TO_MEM, 2), 0x1810, (kData + 28) | 2});
  ring.Put({Type3(pm4::REG_RMW, 3), 0x1810, 0xFFFF0000, 0x000000AA, Type3(pm4::REG_RMW, 3), 0xC0000000u | 0x1811, 0x1810, 0x1812});
  ring.Run();
  CHECK(Big(kData + 28) == 0xFF00FF00);
  CHECK(cp.reg(0x1810) == 0xFF0000AA && cp.reg(0x1811) == ((0x0F0F0F0Fu & 0xFF0000AAu) | 1u));
  // COND_WRITE: to memory when the polled memory matches, to a register otherwise not at all.
  SetBig(kData + 32, 5);
  ring.Put({Type3(pm4::COND_WRITE, 6), 0x113, (kData + 32) | 2, 5, 0xFFFFFFFF, (kData + 36) | 2, 0xBEEF});
  ring.Put({Type3(pm4::COND_WRITE, 6), 0x014, (kData + 32) | 2, 5, 0xFFFFFFFF, 0x2020, 0xBEEF});
  ring.Put({Type3(pm4::COND_WRITE, 6), 0x003, 0x1810, 0xAA, 0xFF, 0x2021, 0xCAFE});
  ring.Run();
  CHECK(Big(kData + 36) == 0xBEEF && cp.reg(0x2020) == 0 && cp.reg(0x2021) == 0xCAFE);
  // Scratch registers mirrored to memory for the bits of SCRATCH_UMSK.
  ring.Put({Type0(reg::SCRATCH_UMSK, 2), 0x5, kData + 0x40, Type0(reg::SCRATCH_REG0, 3), 0xA0, 0xA1, 0xA2});
  ring.Run();
  CHECK(Big(kData + 0x40) == 0xA0 && Big(kData + 0x44) == 0 && Big(kData + 0x48) == 0xA2 && cp.reg(reg::SCRATCH_REG0 + 1) == 0xA1);
  // EVENT_WRITE_EXT: the whole surface as extents; EVENT_WRITE_ZPD: a finished query reports samples, an open one zero.
  ring.Put({Type3(pm4::EVENT_WRITE_EXT, 2), 0x1A, (kData + 0x60) | 1});
  const uint32_t query = kData + 0x80;
  SetBig(query + 16, 0xFFFFFEED);
  SetBig(query + 20, 0xFFFFFEED);
  SetBig(query + 0x24, 0x1234);  // past the counts: untouched
  ring.Put({Type0(reg::RB_SAMPLE_COUNT_ADDR, 1), query, Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
  ring.Run();
  CHECK(Big(kData + 0x60) == (0u << 16 | (8192u >> 3)) && Big(kData + 0x64) == (0u << 16 | (8192u >> 3)) && Big(kData + 0x68) == 1);
  CHECK(Raw(query) == 1000 && Raw(query + 16) == 1000 && Raw(query + 20) == 0 && Big(query + 0x24) == 0x1234);
  SetBig(query + 4, 7);
  ring.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
  ring.Run();
  CHECK(Raw(query) == 0 && Raw(query + 4) == 0 && Raw(query + 16) == 0);
}

void Constants() {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  Fresh(cp, ring);
  // SET_CONSTANT into each space: ALU, fetch, bool, loop, context registers.
  ring.Put({Type3(pm4::SET_CONSTANT, 3), 0 << 16 | 4, 0x3F800000, 0x40000000});
  ring.Put({Type3(pm4::SET_CONSTANT, 2), 1 << 16 | 6, 0xF1});
  ring.Put({Type3(pm4::SET_CONSTANT, 2), 2 << 16 | 1, 0xB1});
  ring.Put({Type3(pm4::SET_CONSTANT, 2), 3 << 16 | 2, 0x1F});
  ring.Put({Type3(pm4::SET_CONSTANT, 2), 4 << 16 | 0x208, 6});
  ring.Put({Type3(pm4::SET_CONSTANT2, 3), 0x2300, 0x77, 0x78, Type3(pm4::SET_SHADER_CONSTANTS, 2), 0x4100, 0x99});
  // LOAD_ALU_CONSTANT from memory (big-endian there).
  for (uint32_t i = 0; i < 4; ++i) SetBig(kData + 4 * i, 0xC0 + i);
  ring.Put({Type3(pm4::LOAD_ALU_CONSTANT, 3), kData, 0 << 16 | 0x40, 4});
  ring.Run();
  CHECK(cp.reg(reg::kAluConstants + 4) == 0x3F800000 && cp.reg(reg::kAluConstants + 5) == 0x40000000);
  CHECK(cp.reg(reg::kFetchConstants + 6) == 0xF1 && cp.reg(reg::kBoolConstants + 1) == 0xB1 && cp.reg(reg::kLoopConstants + 2) == 0x1F);
  CHECK(cp.reg(reg::RB_MODECONTROL) == 6 && cp.reg(0x2300) == 0x77 && cp.reg(0x2301) == 0x78 && cp.reg(0x4100) == 0x99);
  CHECK(cp.reg(reg::kAluConstants + 0x40) == 0xC0 && cp.reg(reg::kAluConstants + 0x43) == 0xC3);
  // Bin predication: a predicated packet runs only when BIN_SELECT & BIN_MASK has a bit set.
  ring.Put({Type3(pm4::SET_BIN_MASK, 2), 0, 0x1, Type3(pm4::SET_BIN_SELECT_LO, 1), 0x2});
  ring.Put({Type3(pm4::SET_CONSTANT, 2, true), 4 << 16 | 0x10, 0xDEAD});
  ring.Put({Type3(pm4::SET_BIN_SELECT_LO, 1), 0x1, Type3(pm4::SET_CONSTANT, 2, true), 4 << 16 | 0x11, 0xFEED});
  ring.Put({Type3(pm4::SET_BIN_MASK_HI, 1), 0x8, Type3(pm4::SET_BIN_MASK_LO, 1), 0, Type3(pm4::SET_BIN_SELECT_HI, 1), 0x8});
  ring.Put({Type3(pm4::SET_CONSTANT, 2, true), 4 << 16 | 0x12, 0xF00D});
  ring.Run();
  CHECK(cp.reg(0x2010) == 0 && cp.reg(0x2011) == 0xFEED && cp.reg(0x2012) == 0xF00D);
}

void IndirectAndShaders() {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  Recorder recorder;
  cp.SetRenderer(&recorder);
  Fresh(cp, ring);
  // An indirect buffer calling a second one.
  const uint32_t ib2 = kIb + 0x100;
  const uint32_t ib1_words[] = {Type0(0x2030, 1), 0x31, Type3(pm4::INDIRECT_BUFFER_PFD, 2), ib2, 2};
  for (uint32_t i = 0; i < 5; ++i) SetBig(kIb + 4 * i, ib1_words[i]);
  SetBig(ib2, Type0(0x2031, 1));
  SetBig(ib2 + 4, 0x32);
  ring.Put({Type3(pm4::INDIRECT_BUFFER, 2), 0xA0000000u | kIb, 5, Type0(0x2032, 1), 0x33});
  ring.Run();
  CHECK(cp.reg(0x2030) == 0x31 && cp.reg(0x2031) == 0x32 && cp.reg(0x2032) == 0x33);
  // Shaders: IM_LOAD from memory (type in the address's low bits), IM_LOAD_IMMEDIATE from the packet.
  for (uint32_t i = 0; i < 3; ++i) SetBig(kData + 4 * i, 0x5000 + i);
  ring.Put({Type3(pm4::IM_LOAD, 2), kData | 0, 3, Type3(pm4::IM_LOAD_IMMEDIATE, 4), 1, 2, 0x6000, 0x6001});
  ring.Run();
  CHECK(recorder.shaders == 2);
  CHECK(cp.shader(0).type == 0 && cp.shader(0).address == kData && cp.shader(0).microcode == std::vector<uint32_t>({0x5000, 0x5001, 0x5002}));
  CHECK(cp.shader(1).type == 1 && cp.shader(1).microcode == std::vector<uint32_t>({0x6000, 0x6001}) && recorder.last_hash == cp.shader(1).hash);
  CHECK(cp.shader(0).hash != cp.shader(1).hash && cp.shader(0).hash != 0);
  // An immediate load whose microcode wraps around the ring's end (after type-2 no-ops up to it): gathered.
  while (ring.write != cp.ring_dwords() - 4) ring.Put(0x80000000u);
  ring.Put({Type3(pm4::IM_LOAD_IMMEDIATE, 6), 1, 4, 0x7000, 0x7001, 0x7002, 0x7003});
  ring.Run();
  CHECK(cp.shader(1).microcode == std::vector<uint32_t>({0x7000, 0x7001, 0x7002, 0x7003}));
  // IM_LOAD whose microcode would run past physical memory (an address near its end, or a size past it): declined,
  // the slot keeping its shader, nothing read; at its very end, loaded. With the console's 512 MB the same: the size
  // check is on the address and the size together.
  cp.SetPhysicalBytes(uint32_t(g_physical.size()));
  const std::vector<uint32_t> kept = cp.shader(0).microcode;
  const int shaders_before = recorder.shaders;
  const uint32_t last = uint32_t(g_physical.size()) - 8;
  SetBig(last, 0x5100);
  SetBig(last + 4, 0x5101);
  ring.Put({Type3(pm4::IM_LOAD, 2), last | 0, 3});              // 12 bytes from 8 before the end
  ring.Put({Type3(pm4::IM_LOAD, 2), (last - 0x10000) | 0, 0xFFFF});  // 256 KB from 64 KB before the end
  ring.Put({Type3(pm4::IM_LOAD, 2), 0x1FFFFF00u | 0, 0x100});   // past 512 MB, any memory
  ring.Run();
  CHECK(cp.declined_shader_loads() == 3);
  CHECK(cp.shader(0).microcode == kept && cp.shader(0).address == kData && recorder.shaders == shaders_before);
  ring.Put({Type3(pm4::IM_LOAD, 2), last | 0, 2});              // the last 8 bytes exactly
  ring.Run();
  CHECK(cp.declined_shader_loads() == 3 && cp.shader(0).microcode == std::vector<uint32_t>({0x5100, 0x5101}));
  cp.SetPhysicalBytes(CommandProcessor::kPhysicalBytes);
  ring.Put({Type3(pm4::IM_LOAD, 2), 0x1FFFFFF8u | 0, 3});       // 12 bytes from 8 before 512 MB
  ring.Run();
  CHECK(cp.declined_shader_loads() == 4);
  ring.Put({Type3(pm4::IM_LOAD, 2), kData | 0, 3});
  ring.Run();
  CHECK(cp.declined_shader_loads() == 4 && cp.shader(0).microcode == std::vector<uint32_t>({0x5000, 0x5001, 0x5002}));
  // Draws by EDRAM mode: colour+depth draws, copy resolves, ignore does nothing.
  const uint32_t dma_initiator = 6u << 16 | 0u << 6 | 4;            // 6 indices, DMA, 16-bit, triangle list
  const uint32_t auto_initiator = 4u << 16 | 2u << 6 | 1u << 11 | 8;  // 4 indices, auto, rect list
  ring.Put({Type0(reg::RB_MODECONTROL, 1), 4, Type3(pm4::DRAW_INDX, 4), 0, dma_initiator, 0xA0000000u | 0x40000, 2u << 30 | 3});
  ring.Put({Type3(pm4::DRAW_INDX_2, 1), auto_initiator, Type3(pm4::DRAW_INDX_2, 3), 3u << 16 | 1u << 6 | 4, 0x00010002, 0x00030000});
  ring.Put({Type0(reg::RB_MODECONTROL, 1), 6, Type3(pm4::DRAW_INDX_2, 1), auto_initiator});
  ring.Put({Type0(reg::RB_MODECONTROL, 1), 0, Type3(pm4::DRAW_INDX_2, 1), auto_initiator});
  ring.Run();
  CHECK(recorder.draws.size() == 4 && recorder.copies == 1);  // mode 0 is a draw too: the renderer judges it
  if (recorder.draws.size() == 4) {
    CHECK(recorder.draws[3].edram_mode == 0 && recorder.draws[0].edram_mode == 4);
    const DrawCall& d = recorder.draws[0];
    CHECK(d.primitive_type == 4 && d.index_count == 6 && d.source == DrawSource::kDma && !d.index_32);
    CHECK(d.index_base == 0x40000 && d.index_bytes == 6 && d.index_endian == Endian::k8in32);
    CHECK(d.vertex_shader == &cp.shader(0) && d.pixel_shader == &cp.shader(1) && d.registers == cp.registers());
    const DrawCall& a = recorder.draws[1];
    CHECK(a.primitive_type == 8 && a.index_count == 4 && a.source == DrawSource::kAuto && a.index_32);
    const DrawCall& im = recorder.draws[2];
    CHECK(im.source == DrawSource::kImmediate && im.index_count == 3 && recorder.immediates[2] == std::vector<uint32_t>({0x00010002, 0x00030000}));
  }
  CHECK(cp.reg(reg::VGT_DMA_BASE) == (0xA0000000u | 0x40000) && cp.reg(reg::VGT_DRAW_INITIATOR) == auto_initiator);
  // The a2xx packets Mesa's freedreno driver emits: DRAW_INDX_BIN (DRAW_INDX with two binning dwords after the
  // initiator, ignored), WAIT_REG_EQ / WAIT_REG_GTE on a register that already holds the value (register, reference,
  // mask, interval), LOAD_CONSTANT_CONTEXT (registers from memory at the address plus the offset), SET_SHADER_BASES.
  const size_t draws_before = recorder.draws.size();
  ring.Put({Type0(reg::RB_MODECONTROL, 1), 4, Type3(pm4::DRAW_INDX_BIN, 6), 0, dma_initiator, 0x11, 0x22,
            0xA0000000u | 0x44000, 2u << 30 | 3});
  SetBig(kData + 4 * 0x10, 0xABCD);
  ring.Put({Type0(0x2011, 1), 5, Type3(pm4::WAIT_REG_EQ, 4), 0x2011, 5, 0xFF, 1, Type3(pm4::WAIT_REG_GTE, 4), 0x2011, 3, 0xFF, 1,
            Type3(pm4::LOAD_CONSTANT_CONTEXT, 3), kData, 4u << 16 | 0x10, 1, Type3(pm4::SET_SHADER_BASES, 1), 0x80000180,
            Type0(0x2012, 1), 0x99});
  ring.Run();
  CHECK(recorder.draws.size() == draws_before + 1);
  if (recorder.draws.size() == draws_before + 1) {
    const DrawCall& bin = recorder.draws.back();
    CHECK(bin.primitive_type == 4 && bin.index_count == 6 && bin.source == DrawSource::kDma && bin.index_base == 0x44000 &&
          bin.index_bytes == 6);
  }
  CHECK(cp.reg(0x2010) == 0xABCD && cp.reg(0x2012) == 0x99 && cp.opcode_counts()[pm4::WAIT_REG_EQ] == 1 &&
        cp.opcode_counts()[pm4::WAIT_REG_GTE] == 1 && cp.opcode_counts()[pm4::SET_SHADER_BASES] == 1);
  CHECK(std::string(pm4::OpcodeName(pm4::LOAD_ALU_CONSTANT)) == "LOAD_ALU_CONSTANT" && pm4::OpcodeName(0x7F) == nullptr);
  // XE_SWAP: the front buffer to present.
  ring.Put({Type3(pm4::XE_SWAP, 64), 0x53574150, 0xBE000000u | 0x100000, 1280, 720});
  for (int i = 0; i < 60; ++i) ring.Put(Type2());
  ring.Run();
  CHECK(recorder.swaps == 1 && recorder.frontbuffer == 0x1E100000 && recorder.width == 1280 && recorder.height == 720);
  // Interrupts: one per CPU in the mask, source 1.
  std::vector<std::pair<uint32_t, uint32_t>> interrupts;
  cp.SetInterruptHandler([&](uint32_t source, uint32_t cpu) { interrupts.push_back({source, cpu}); });
  ring.Put({Type3(pm4::INTERRUPT, 1), 0x5});
  ring.Run();
  CHECK(interrupts.size() == 2 && interrupts[0] == std::make_pair(1u, 0u) && interrupts[1] == std::make_pair(1u, 2u));
}

void Waits() {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  Recorder recorder;
  cp.SetRenderer(&recorder);
  Fresh(cp, ring);
  // COHER_STATUS_HOST: the CPU asks for coherency, the wait on the status bit sees it done, the renderer invalidates.
  ring.Put({Type0(reg::COHER_SIZE_HOST, 3), 0x1000, 0x50000, 0x80000000});
  ring.Put({Type3(pm4::WAIT_REG_MEM, 5), 0x3, reg::COHER_STATUS_HOST, 0, 0x80000000, 0x10, Type0(0x2040, 1), 1});
  ring.Run();
  CHECK(cp.reg(0x2040) == 1 && cp.reg(reg::COHER_STATUS_HOST) == 0);
  CHECK(recorder.invalidations == 1 && recorder.invalid_base == 0x50000 && recorder.invalid_size == 0x1000);
  // The worker: a wait on memory holds the stream until the CPU writes the value.
  cp.Start();
  const uint32_t fence = kData + 0x100, marker = kData + 0x104;
  ring.Put({Type3(pm4::WAIT_REG_MEM, 5), 0x13, fence | 2, 5, 0xFFFFFFFF, 0x100, Type3(pm4::MEM_WRITE, 2), marker | 2, 0x600D});
  ring.Kick();
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  CHECK(Big(marker) == 0 && !cp.Idle());
  SetBig(fence, 5);
  for (int i = 0; i < 200 && !cp.Idle(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(Big(marker) == 0x600D && cp.Idle() && Big(kWriteBack) == ring.write);
  // Comparisons: >= on a register the stream writes.
  ring.Put({Type0(0x2041, 1), 9, Type3(pm4::WAIT_REG_MEM, 5), 0x5, 0x2041, 9, 0xFF, 0, Type0(0x2042, 1), 2});
  ring.Kick();
  for (int i = 0; i < 200 && !cp.Idle(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(cp.reg(0x2042) == 2);
  // Stopping releases a wait that never ends.
  ring.Put({Type3(pm4::WAIT_REG_MEM, 5), 0x0, 0x2041, 0, 0, 0x100});
  ring.Kick();
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  cp.Stop();
  CHECK(!cp.Idle());
}

// A title's thread waiting for the GPU the way the D3D runtime's waits do once they sleep (any360/xdk/d3d.h): it
// looks at its word (a memory write, then the read pointer written back), and sleeps on the progress count it read
// before that look. Every write the guest can see moves the count after it: no wait reaches its time-out (seconds
// here), with the writes in stream order (no renderer) and after the draws (a renderer).
void GuestWaits(bool with_renderer) {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  Recorder recorder;
  if (with_renderer) cp.SetRenderer(&recorder);
  Fresh(cp, ring);
  cp.Start();
  const uint32_t marker = kData + 0x200;
  uint64_t seen = ~uint64_t{0}, timed_out = 0, sleeps = 0;
  const auto start = std::chrono::steady_clock::now();
  auto sleep = [&] {
    ++sleeps;
    cp.WaitProgress(seen, std::chrono::seconds(5));
    const uint64_t now = cp.Progress();
    if (now == seen) ++timed_out;
    seen = now;
  };
  for (uint32_t i = 1; i <= 3000; ++i) {
    ring.Put({Type3(pm4::MEM_WRITE, 2), marker | 2, i, Type0(0x2060, 1), i});
    ring.Kick();
    while (Big(marker) != i) sleep();
    while (Big(kWriteBack) != ring.write) sleep();
  }
  CHECK(timed_out == 0 && sleeps > 0);
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
  CHECK(cp.reg(0x2060) == 3000);
  cp.Stop();
}

void Kernel() {
  // Through any360::sys: VdInitializeRingBuffer and the MMIO kick reach the command processor; the vblank counter moves.
  CommandProcessor cp(g_physical.data());
  std::memset(g_physical.data(), 0, g_physical.size());
  sys::Graphics().Reset();
  sys::Graphics().SetBackend(&cp);
  sys::Graphics().InitializeRingBuffer({}, kRing, kRingLog2);
  sys::Graphics().EnableReadPointerWriteBack({}, kWriteBack, 6);
  SetBig(kRing, Type0(0x2050, 1));
  SetBig(kRing + 4, 0x51);
  CHECK(sys::IsGpuMmio(0x7FC80714) && sys::GpuRegisterIndex(0x7FC80714) == reg::CP_RB_WPTR);
  sys::Graphics().WriteRegister(sys::GpuRegisterIndex(0x7FC80714), 2);
  CHECK(cp.Execute() && cp.reg(0x2050) == 0x51 && sys::Graphics().ReadRegister(reg::CP_RB_RPTR) == 2 && Big(kWriteBack) == 2);
  cp.SetInterruptHandler([](uint32_t, uint32_t) {});
  // The counter moves: waited for, not read after a fixed 30 ms. The vblank thread's sleeps last a timer tick
  // (15.6 ms by default on Windows) or longer on a loaded machine, so 30 ms gave 2 vblanks now and then.
  sys::Graphics().StartVblank(1000.0);
  const auto vblank_start = std::chrono::steady_clock::now();
  while (cp.counter() <= 5 && std::chrono::steady_clock::now() - vblank_start < std::chrono::seconds(10)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  sys::Graphics().StopVblank();
  CHECK(cp.counter() > 5);
  sys::Graphics().Reset();
}

// What the reference command processor does that the packet descriptions alone do not say.
void ReferenceDetails() {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  Recorder recorder;
  cp.SetRenderer(&recorder);
  Fresh(cp, ring);
  // A zero dword is padding; a swap moves the counter; a predicated swap never runs; a write to COHER_STATUS_HOST
  // keeps the request pending (bit 31) whatever the value.
  ring.Put({0, 0, Type0(0x2060, 1), 0x61, Type3(pm4::XE_SWAP, 4), 0x53574150, 0x100000, 640, 480});
  ring.Put({Type3(pm4::XE_SWAP, 4, true), 0x53574150, 0x200000, 640, 480, Type0(reg::COHER_STATUS_HOST, 1), 0x3000000});
  ring.Run();
  CHECK(cp.reg(0x2060) == 0x61 && cp.reg(0) == 0 && recorder.swaps == 1 && recorder.frontbuffer == 0x100000 && cp.counter() == 1);
  CHECK(cp.reg(reg::COHER_STATUS_HOST) == 0x83000000);
  // A visibility query that kills pixels draws nothing.
  ring.Put({Type0(reg::RB_MODECONTROL, 1), 4, Type0(reg::PA_SC_VIZ_QUERY, 1), 0x81, Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 4});
  ring.Put({Type0(reg::PA_SC_VIZ_QUERY, 1), 0x1, Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 4});
  ring.Run();
  CHECK(recorder.draws.size() == 1);
  // An opcode no title emits stops the rest of what was kicked; the read pointer still moves to the write pointer.
  ring.Put({Type3(0x7D, 2), 1, 2, Type0(0x2061, 1), 0x62});  // (0x7E is Any360's records: d3d_records.h)
  ring.Run();
  CHECK(cp.reg(0x2061) == 0 && cp.read_pointer() == ring.write);
  ring.Put({Type0(0x2062, 1), 0x63});
  ring.Run();
  CHECK(cp.reg(0x2062) == 0x63);
}

// The display gamma ramp, kept as the reference keeps it from the DC_LUT_* writes (through MMIO here; PM4 register
// writes reach it the same way), and handed to the renderer before each swap.
void GammaRamp() {
  CommandProcessor cp(g_physical.data());
  // The defaults: linear.
  CHECK(cp.gamma_table()[255] == (0x3FFu | 0x3FFu << 10 | 0x3FFu << 20) && cp.gamma_table()[0] == 0);
  cp.WriteRegister(reg::DC_LUT_RW_MODE, 0);
  cp.WriteRegister(reg::DC_LUT_WRITE_EN_MASK, 7);
  // A whole entry (DC_LUT_30_COLOR), then one red, green, blue at a time (DC_LUT_SEQ_COLOR: 16-bit values, the top
  // 10 bits kept); each moves the index on.
  cp.WriteRegister(reg::DC_LUT_RW_INDEX, 5);
  cp.WriteRegister(reg::DC_LUT_30_COLOR, 0x3FFu | 0x155u << 10 | 0x2AAu << 20);
  cp.WriteRegister(reg::DC_LUT_SEQ_COLOR, 0x100u << 6);
  cp.WriteRegister(reg::DC_LUT_SEQ_COLOR, 0x040u << 6);
  cp.WriteRegister(reg::DC_LUT_SEQ_COLOR, 0x3FFu << 6);
  CHECK(cp.gamma_table()[5] == (0x3FFu | 0x155u << 10 | 0x2AAu << 20));
  CHECK(cp.gamma_table()[6] == (0x3FFu | 0x040u << 10 | 0x100u << 20) && cp.reg(reg::DC_LUT_RW_INDEX) == 7);
  // Disabled components keep their value.
  cp.WriteRegister(reg::DC_LUT_WRITE_EN_MASK, 0b100);  // red only
  cp.WriteRegister(reg::DC_LUT_RW_INDEX, 5);
  cp.WriteRegister(reg::DC_LUT_30_COLOR, 0);
  CHECK(cp.gamma_table()[5] == (0x3FFu | 0x155u << 10));
  // The PWL ramp: three values an entry (red, green, blue), bit 7 of the index ignored, bits 0-5 of each half zero.
  cp.WriteRegister(reg::DC_LUT_RW_MODE, 1);
  cp.WriteRegister(reg::DC_LUT_WRITE_EN_MASK, 7);
  cp.WriteRegister(reg::DC_LUT_RW_INDEX, 0x80 | 3);
  for (uint32_t v : {0x0200FFFFu, 0x04001234u, 0x0600ABCDu}) cp.WriteRegister(reg::DC_LUT_PWL_DATA, v);
  CHECK(cp.gamma_pwl()[9] == 0x0200FFC0u && cp.gamma_pwl()[10] == 0x04001200u && cp.gamma_pwl()[11] == 0x0600ABC0u);
  CHECK(cp.reg(reg::DC_LUT_RW_INDEX) == (0x80u | 4));
  // A swap hands the ramp to the renderer first.
  struct RampRecorder : Renderer {
    uint32_t entry6 = 0, swaps = 0;
    void GammaRamp(const uint32_t* table, const uint32_t*) override { entry6 = table[6]; }
    void Swap(uint32_t, uint32_t, uint32_t, const uint32_t*) override { swaps += entry6 != 0; }
  } recorder;
  Ring ring{cp};
  cp.SetRenderer(&recorder);
  Fresh(cp, ring);
  ring.Put({Type3(pm4::XE_SWAP, 4), 0x53574150, 0x100000, 640, 480});
  ring.Run();
  CHECK(recorder.swaps == 1 && recorder.entry6 == (0x3FFu | 0x040u << 10 | 0x100u << 20));
}

}  // namespace

// A capture requested while the command processor is never idle at a kick (a wait always queued: Call of Duty: Black
// Ops in a level) starts on its own thread before the next kick it runs and records the kicks asked for.
void CaptureWhileBusy() {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  Fresh(cp, ring);
  cp.Start();
  const uint32_t fence = kData + 0x300, marker = kData + 0x304;
  SetBig(fence, 0);
  ring.Put({Type3(pm4::WAIT_REG_MEM, 5), 0x13, fence | 2, 7, 0xFFFFFFFF, 0x100});
  ring.Kick();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK(!cp.Idle());  // held by the wait: an idle check at a kick never passes
  const std::string path = (std::filesystem::temp_directory_path() / "gfx_cp_tests_capture.a360cap").string();
  std::unique_ptr<capture::Writer> writer;
  std::thread::id started_on;
  cp.RequestCapture([&] {
    started_on = std::this_thread::get_id();
    writer = std::make_unique<capture::Writer>();
    CHECK(writer->Open(path, g_physical.data(), uint32_t(g_physical.size()), cp.registers(), reg::kRegisterCount,
                       "gfx_cp_tests"));
    cp.SetCapture(writer.get(), 2);
  });
  SetBig(fence, 7);  // the wait passes; the next kicks start the capture, then are recorded
  for (uint32_t i = 1; i <= 3; ++i) {
    ring.Put({Type3(pm4::MEM_WRITE, 2), marker | 2, i});
    ring.Kick();
    for (int t = 0; t < 200 && Big(marker) != i; ++t) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  CHECK(Big(marker) == 3);
  CHECK(writer && started_on != std::thread::id() && started_on != std::this_thread::get_id());
  CHECK(cp.CaptureDone());
  cp.Stop();
  uint32_t kicks = 0;
  if (writer) {
    writer->Close();
    capture::Reader reader;
    CHECK(reader.Open(path));
    uint32_t type = 0;
    std::vector<uint8_t> payload;
    while (reader.Next(type, payload)) kicks += type == capture::kKick;
  }
  CHECK(kicks == 2);
  std::printf("gfx_cp_tests: capture started on the command processor's thread, %u kicks recorded\n", kicks);
  std::error_code error;
  std::filesystem::remove(path, error);
}

// A capture records guest memory as the renderer leaves it: what the renderer still writes there for earlier kicks (a
// resolve read back on its own thread, or once the GPU ran) is in the pages recorded at the next kick.
void CaptureWaitsForRenderer() {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  Fresh(cp, ring);
  const uint32_t target = kData + 0x400;
  struct LateWriter : Renderer {
    uint32_t address = 0;
    std::thread worker;
    void WhenDone(std::function<void()> action) override {
      if (worker.joinable()) worker.join();
      worker = std::thread([this, action = std::move(action)] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        SetBig(address, 0x600DF00Du);
        action();
      });
    }
  } late;
  late.address = target;
  cp.SetRenderer(&late);
  const std::string path = (std::filesystem::temp_directory_path() / "gfx_cp_tests_capture_waits.a360cap").string();
  capture::Writer writer;
  CHECK(writer.Open(path, g_physical.data(), uint32_t(g_physical.size()), cp.registers(), reg::kRegisterCount,
                    "gfx_cp_tests"));
  cp.SetCapture(&writer, 1);
  ring.Put({Type2()});
  ring.Run();
  if (late.worker.joinable()) late.worker.join();
  cp.SetRenderer(nullptr);
  writer.Close();
  capture::Reader reader;
  CHECK(reader.Open(path));
  uint32_t type = 0, found = 0;
  std::vector<uint8_t> payload;
  while (reader.Next(type, payload)) {
    if (type != capture::kPages || payload.size() < 4) continue;
    uint32_t count;
    std::memcpy(&count, payload.data(), 4);
    for (uint32_t i = 0; i < count; ++i) {
      const uint8_t* entry = payload.data() + 4 + size_t(i) * (4 + capture::kPageBytes);
      uint32_t page;
      std::memcpy(&page, entry, 4);
      if (page != target / capture::kPageBytes) continue;
      std::memcpy(&found, entry + 4 + target % capture::kPageBytes, 4);
      found = std::byteswap(found);
    }
  }
  CHECK(found == 0x600DF00Du);
  std::printf("gfx_cp_tests: capture waits for the renderer's writes (%08X recorded)\n", found);
  std::error_code error;
  std::filesystem::remove(path, error);
}

// WAIT_UNTIL (register 05C8) and the signals after it told to the renderer, in stream order, with SetCountWaits alone: the
// register written alone, inside a run and by a record.
void CountWaits() {
  struct Seen : Renderer {
    std::vector<std::pair<uint32_t, bool>> calls;  // a wait's value; or 0x100 + the signal, and whether through WhenDone
    void WaitUntilSeen(uint32_t value) override { calls.emplace_back(value, false); }
    void SignalSeen(Signal signal, bool after_draws) override { calls.emplace_back(0x100 + uint32_t(signal), after_draws); }
  };
  for (const bool on : {false, true}) {
    for (const bool writes_after : {false, true}) {
      CommandProcessor cp(g_physical.data());
      Ring ring{cp};
      Fresh(cp, ring);
      Seen seen;
      cp.SetRenderer(&seen);
      cp.SetInterruptHandler([](uint32_t, uint32_t) {});
      cp.SetWritesAfterDraws(writes_after);
      cp.SetCountWaits(on);
      ring.Put({Type0(reg::WAIT_UNTIL, 1), 0x20000});
      ring.Put({Type0(reg::WAIT_UNTIL - 1, 3), 0x11, 0x30000, 0x22});
      ring.Put(record::Header(record::RegistersWords(3)));
      for (uint32_t v : {record::KindWord(record::kRegisters, reg::WAIT_UNTIL - 1), 0x33u, 0x8000u, 0x44u}) ring.Put(std::byteswap(v));
      ring.Put({Type3(pm4::MEM_WRITE, 2), (kData + 0x200) | 2, 0x1234, Type3(pm4::INTERRUPT, 1), 4});
      ring.Put({Type3(pm4::EVENT_WRITE_SHD, 3), 0x14, (kData + 0x300) | 2, 0x55});
      ring.Run();
      CHECK(cp.reg(reg::WAIT_UNTIL) == 0x8000 && cp.reg(reg::WAIT_UNTIL - 1) == 0x33 && cp.reg(reg::WAIT_UNTIL + 1) == 0x44);
      // The plain registers between the scratch registers and it.
      constexpr uint32_t kBetween = reg::SCRATCH_REG0 + 8;
      ring.Put({Type0(kBetween, 3), 0x61, 0x62, 0x63, Type0(reg::WAIT_UNTIL - 2, 1), 0x64});
      ring.Put(record::Header(record::RegistersWords(2)));
      for (uint32_t v : {record::KindWord(record::kRegisters, kBetween + 3), 0x65u, 0x66u}) ring.Put(std::byteswap(v));
      ring.Run();
      for (uint32_t i = 0; i < 3; ++i) CHECK(cp.reg(kBetween + i) == 0x61 + i);
      CHECK(cp.reg(reg::WAIT_UNTIL - 2) == 0x64 && cp.reg(kBetween + 3) == 0x65 && cp.reg(kBetween + 4) == 0x66);
      CHECK(Big(kData + 0x200) == 0x1234 && Big(kData + 0x300) == 0x55);
      const std::vector<std::pair<uint32_t, bool>> expected = {
          {0x20000, false}, {0x30000, false}, {0x8000, false},
          {0x100 + uint32_t(Renderer::Signal::kMemoryWrite), writes_after},
          {0x100 + uint32_t(Renderer::Signal::kInterrupt), writes_after},
          {0x100 + uint32_t(Renderer::Signal::kFence), true}};
      CHECK(on ? seen.calls == expected : seen.calls.empty());
      cp.SetRenderer(nullptr);
    }
  }
}

// WAIT_UNTIL (register 05C8) after a small resolve: the memory writes, mirrored scratch registers, fences and interrupts
// that follow wait for the resolve and keep their order, a wait in the stream on one of them passes, and the signals after
// the last held one come at once again. Without the setting, the idle-and-clean bit or a small resolve: at once. The
// register written alone, inside a run and by a record. Bits it does not handle are told once.
void WaitUntilIdle() {
  struct Holder : Renderer {
    std::vector<std::function<void()>> held;
    std::vector<std::string> notes;
    std::vector<std::pair<Signal, bool>> signals;
    void WhenCopied(std::function<void()> action, bool) override { held.push_back(std::move(action)); }
    void WhenDone(std::function<void()> action) override { action(); }
    void SignalGiven(Signal signal, bool on) override { signals.emplace_back(signal, on); }
    void Note(const std::string& line) override { notes.push_back(line); }
  };
  enum Write { kAlone, kInRun, kRecord };
  struct Case {
    const char* name;
    bool on;
    Write write;
    uint32_t value, pitch, height;
    bool holds, counted = true;
  };
  constexpr uint32_t kClean = 1u << 17;
  const Case cases[] = {{"alone", true, kAlone, kClean, 80, 48, true},
                        {"in a run", true, kInRun, kClean, 80, 48, true},
                        {"by a record", true, kRecord, kClean, 80, 48, true},
                        {"with other bits", true, kAlone, kClean | 1u << 15, 80, 48, true},
                        {"off", false, kAlone, kClean, 80, 48, false},
                        {"off, not counted", false, kAlone, kClean | 1u << 15, 80, 48, false, false},
                        {"not counted", true, kAlone, kClean, 80, 48, true, false},
                        {"without its bit", true, kAlone, 1u << 15, 80, 48, false},
                        {"after a large resolve", true, kAlone, kClean, 1280, 720, false}};
  const uint32_t scratch = kData + 0x100, word = kData + 0x200, fence = kData + 0x300, later = kData + 0x400;
  for (const Case& c : cases) {
    CommandProcessor cp(g_physical.data());
    Ring ring{cp};
    Fresh(cp, ring);
    Holder holder;
    cp.SetRenderer(&holder);
    cp.SetWritesAfterDraws(false);
    cp.SetWaitUntilIdle(c.on);
    cp.SetCountWaits(c.counted);
    uint32_t interrupts = 0, seen = 0;
    bool from_renderer = false;
    cp.SetInterruptHandler([&](uint32_t, uint32_t) {
      ++interrupts;
      seen = Big(scratch) == 7 && Big(word) == 0x1234;  // the writes before it are there
      from_renderer = in_renderer_signal;
    });
    const uint32_t mode = 6;  // the EDRAM's copy mode
    ring.Put({Type0(reg::SCRATCH_UMSK, 2), 1, scratch, Type0(reg::RB_MODECONTROL, 1), mode});
    ring.Put({Type0(0x2318, 4), 0, 0x100000, c.pitch | c.height << 16, 31u << 7});
    ring.Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 8});
    for (int again = 0; again < 2; ++again) {
      if (again) ring.Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 8});
      if (c.write == kAlone) ring.Put({Type0(reg::WAIT_UNTIL, 1), c.value});
      if (c.write == kInRun) ring.Put({Type0(reg::WAIT_UNTIL - 1, 3), 0x11, c.value, 0x22});
      if (c.write == kRecord) {
        ring.Put(record::Header(record::RegistersWords(3)));
        for (uint32_t v : {record::KindWord(record::kRegisters, reg::WAIT_UNTIL - 1), 0x11u, c.value, 0x22u}) ring.Put(std::byteswap(v));
      }
      if (again) break;
      ring.Put({Type0(reg::SCRATCH_REG0, 1), 7});
      ring.Put({Type3(pm4::WAIT_REG_MEM, 5), 0x13, scratch | 2, 7, 0xFFFFFFFF, 0x100});  // equal, memory
      ring.Put({Type3(pm4::MEM_WRITE, 2), word | 2, 0x1234, Type3(pm4::INTERRUPT, 1), 4});
      ring.Put({Type3(pm4::EVENT_WRITE_SHD, 3), 0x14, fence | 2, 0x55});
      ring.Run();
      CHECK(cp.reg(reg::WAIT_UNTIL) == c.value);
      CHECK(holder.held.size() == (c.holds ? 4u : 0u) && interrupts == (c.holds ? 0u : 1u));
      CHECK((Big(scratch) == 7 && Big(word) == 0x1234 && Big(fence) == 0x55) == !c.holds);
      // One held is still to run: a later signal waits too.
      for (size_t i = 0; i + 1 < holder.held.size(); ++i) holder.held[i]();
      ring.Put({Type3(pm4::MEM_WRITE, 2), later | 2, 0x99});
      ring.Run();
      CHECK((Big(later) == 0x99) == !c.holds && holder.held.size() == (c.holds ? 5u : 0u));
      if (c.holds) holder.held[3](), holder.held[4]();
      CHECK(interrupts == 1 && seen && from_renderer == c.holds && Big(fence) == 0x55 && Big(later) == 0x99);
      CHECK(!in_renderer_signal);
      holder.held.clear();
      // None is left: at once.
      ring.Put({Type3(pm4::MEM_WRITE, 2), later | 2, 0x9A});
      ring.Run();
      CHECK(Big(later) == 0x9A && holder.held.empty());
    }
    const uint32_t unknown = c.value & ~kClean;
    ring.Run();
    const bool told = unknown && (c.on || c.counted);
    CHECK(holder.notes.size() == (told ? 1u : 0u));
    CHECK(!told || holder.notes[0].find("bits 00008000") != std::string::npos);
    // Each kind of signal told once after a small resolve (the second resolve has none yet).
    CHECK(holder.signals.size() == (c.counted && c.pitch == 80 ? 3u : 0u));
    for (const auto& [signal, on] : holder.signals) CHECK(on == c.holds);
    std::printf("gfx_cp_tests: WAIT_UNTIL %s: %s, %zu lines in the log\n", c.name, c.holds ? "holds the signals" : "holds none",
                holder.notes.size());
    cp.SetRenderer(nullptr);
  }
}

// The interrupt queue with room for two, its runner's first callback waiting for what the raiser does after its raises,
// as a title's callback waits for the batches behind its interrupt: in a renderer signal no raise waits; outside one,
// the raise over the bound waits for room; a request not posted returns once served. And the command processor marks the
// signals the renderer gives back, not those it gives as it reads the stream.
void InterruptsDoNotStopTheRenderer() {
  constexpr auto kLimit = std::chrono::seconds(5);
  for (const bool renderer : {true, false}) {
    InterruptQueue<uint32_t> queue(2);
    std::atomic<bool> behind{false}, seen_in_time{false};
    std::atomic<uint32_t> ran{0}, full{0}, waits{0};
    std::thread runner([&] {
      uint32_t request;
      while (queue.Take(request)) {
        if (request == 1) {
          // Outside a renderer signal the raiser is stuck over the bound: the callback gives up once it is there.
          const auto limit = std::chrono::steady_clock::now() + kLimit;
          while (!(renderer ? behind.load() : full.load() != 0) && std::chrono::steady_clock::now() < limit) std::this_thread::yield();
          seen_in_time = behind.load();
        }
        ++ran;
        queue.Served();
      }
    });
    const auto count = [&](bool w) { ++full, waits += w; };
    {
      std::unique_ptr<RendererSignalScope> scope;
      if (renderer) scope = std::make_unique<RendererSignalScope>();
      queue.Raise(1, true, count);
      while (queue.queued()) std::this_thread::yield();  // the runner holds the first
      for (uint32_t i = 2; i <= 4; ++i) queue.Raise(i, true, count);
      behind = true;
    }
    CHECK(!in_renderer_signal);
    queue.Raise(5, false, count);
    CHECK(ran == 5);
    CHECK(renderer ? seen_in_time && full == 1 && waits == 0 : !seen_in_time && full == 1 && waits == 1);
    queue.Stop();
    runner.join();
  }
  struct Inline : Renderer {
    void WhenDone(std::function<void()> action) override { action(); }
  };
  for (const bool writes_after : {false, true}) {
    CommandProcessor cp(g_physical.data());
    Ring ring{cp};
    Fresh(cp, ring);
    Inline inline_renderer;
    cp.SetRenderer(&inline_renderer);
    cp.SetWritesAfterDraws(writes_after);
    bool from_renderer = !writes_after;
    cp.SetInterruptHandler([&](uint32_t, uint32_t) { from_renderer = in_renderer_signal; });
    ring.Put({Type3(pm4::INTERRUPT, 1), 4});
    ring.Run();
    CHECK(from_renderer == writes_after && !in_renderer_signal);
    cp.SetRenderer(nullptr);
  }
}

// Any360's records (any360/xdk/d3d_records.h) against the PM4 they replace: the same registers and draws, in order with PM4 around
// them, in the ring and in an indirect buffer, across the ring's end.
void Records() {
  struct Side {
    CommandProcessor cp{g_physical.data()};
    Recorder recorder;
    Ring ring{cp};
  };
  Side pm4_side, record_side;
  for (Side* s : {&pm4_side, &record_side}) s->cp.SetRenderer(&s->recorder);
  const auto raw = [](Ring& ring, uint32_t dword) {
    std::memcpy(g_physical.data() + kRing + 4 * ring.write, &dword, 4);
    ring.write = (ring.write + 1) % ring.cp.ring_dwords();
  };
  const uint32_t values[5] = {0x11111111, 0x80000022, 0x3300FF00, 0x44, 0x55555555};
  const uint32_t dma_initiator = (6u << 16) | (0u << 6) | 4;          // 6 indices, DMA, triangle list
  const uint32_t auto_initiator = (3u << 16) | (2u << 6) | 4;         // 3 vertices, auto
  for (int round = 0; round < 3; ++round) {
    for (Side* s : {&pm4_side, &record_side}) {
      std::memset(g_physical.data(), 0, g_physical.size());
      s->cp.InitializeRingBuffer({}, kRing, kRingLog2);
      s->cp.EnableReadPointerWriteBack({}, kWriteBack, 6);
      s->ring.write = round == 2 ? 2045 : 0;  // the third round crosses the ring's end
      s->cp.WriteRegister(reg::CP_RB_WPTR, s->ring.write);
      CHECK(s->cp.Execute());
      s->recorder.draws.clear();
    }
    // PM4: registers, an indexed draw, a register, an auto draw.
    Ring& a = pm4_side.ring;
    a.Put({Type0(0x2300 + round, 5), values[0], values[1], values[2], values[3], values[4]});
    a.Put({Type3(pm4::DRAW_INDX, 4), 0, dma_initiator, 0x00100000, 0x40000006, Type0(0x2400, 1), 0x77});
    a.Put({Type3(pm4::DRAW_INDX, 2), 0, auto_initiator});
    a.Run();
    // Records: the same, with a PM4 type-0 write between them (records and PM4 mixed keep their order).
    Ring& b = record_side.ring;
    b.Put(record::Header(record::RegistersWords(5)));
    raw(b, record::KindWord(record::kRegisters, 0x2300 + round));
    for (uint32_t v : values) raw(b, v);
    b.Put(record::Header(record::DrawWords(true)));
    raw(b, record::KindWord(record::kDraw, 0));
    raw(b, dma_initiator), raw(b, 0x00100000), raw(b, 0x40000006);
    b.Put({Type0(0x2400, 1), 0x77});
    b.Put(record::Header(record::DrawWords(false)));
    raw(b, record::KindWord(record::kDraw, 2));
    raw(b, auto_initiator);
    b.Run();
    for (uint32_t i = 0; i < 5; ++i) CHECK(record_side.cp.reg(0x2300 + round + i) == values[i]);
    for (uint32_t r : {uint32_t(0x2300 + round), uint32_t(0x2304 + round), 0x2400u, uint32_t(reg::VGT_DRAW_INITIATOR),
                       uint32_t(reg::VGT_DMA_BASE), uint32_t(reg::VGT_DMA_SIZE)})
      CHECK(pm4_side.cp.reg(r) == record_side.cp.reg(r));
    CHECK(pm4_side.recorder.draws.size() == 2 && record_side.recorder.draws.size() == 2);
    for (size_t i = 0; i < 2 && i < record_side.recorder.draws.size() && i < pm4_side.recorder.draws.size(); ++i) {
      const DrawCall &x = pm4_side.recorder.draws[i], &y = record_side.recorder.draws[i];
      CHECK(x.primitive_type == y.primitive_type && x.source == y.source && x.index_count == y.index_count &&
            x.index_32 == y.index_32 && x.index_base == y.index_base && x.index_bytes == y.index_bytes &&
            x.index_endian == y.index_endian);
    }
    CHECK(record_side.cp.opcode_counts()[record::kOpcode] == 3u * (round + 1) && Big(kWriteBack) == record_side.ring.write);
  }
  // An unknown kind and registers past the file are skipped, the packets after them run.
  Side& s = record_side;
  s.ring.Put(record::Header(2));
  raw(s.ring, record::KindWord(record::Kind(99), 0)), raw(s.ring, 0xDEAD);
  s.ring.Put(record::Header(record::RegistersWords(1)));
  raw(s.ring, record::KindWord(record::kRegisters, reg::kRegisterCount)), raw(s.ring, 0xBEEF);
  s.ring.Put({Type0(0x2500, 1), 0x99});
  s.ring.Run();
  CHECK(s.cp.reg(0x2500) == 0x99);
  // Bin records as SET_BIN_MASK/SELECT: a predicated draw record runs only for a tile both have.
  s.recorder.draws.clear();
  const auto bins = [&](uint32_t which, uint32_t value) {
    s.ring.Put(record::Header(record::kBinsWords));
    raw(s.ring, record::KindWord(record::kBins, which)), raw(s.ring, value);
  };
  const auto predicated_draw = [&] {
    s.ring.Put(record::Header(record::DrawWords(false), true));
    raw(s.ring, record::KindWord(record::kDraw, 2)), raw(s.ring, auto_initiator);
  };
  bins(0, 0x1), bins(1, 0), bins(2, 0x2), bins(3, 0);
  predicated_draw();
  bins(2, 0x3);
  predicated_draw();
  bins(0, 0), bins(1, 0x80000000u), bins(3, 0x80000000u);
  predicated_draw();
  s.ring.Run();
  CHECK(s.recorder.draws.size() == 2);
  // Event records as the packets: EVENT_WRITE's initiator, EVENT_WRITE_EXT's extents, EVENT_WRITE_SHD's fence.
  s.ring.Put(record::Header(record::EventWords(1)));
  raw(s.ring, record::KindWord(record::kEvent, pm4::EVENT_WRITE)), raw(s.ring, 25);
  s.ring.Run();
  CHECK(s.cp.reg(reg::VGT_EVENT_INITIATOR) == 25);
  s.ring.Put(record::Header(record::EventWords(2)));
  raw(s.ring, record::KindWord(record::kEvent, pm4::EVENT_WRITE_EXT)), raw(s.ring, 26), raw(s.ring, kData | 1);
  s.ring.Run();
  CHECK(s.cp.reg(reg::VGT_EVENT_INITIATOR) == 26 && Big(kData) == (8192u >> 3));
  s.ring.Put(record::Header(record::EventWords(3)));
  raw(s.ring, record::KindWord(record::kEvent, pm4::EVENT_WRITE_SHD)), raw(s.ring, 7), raw(s.ring, (kData + 64) | 2),
      raw(s.ring, 0x12345678);
  s.ring.Run();
  CHECK(Big(kData + 64) == 0x12345678);
  // A shader record loads the microcode IM_LOAD_IMMEDIATE does (the same hash); invalidate and wait records pass.
  pm4_side.recorder.shaders = 0, s.recorder.shaders = 0;
  const uint32_t microcode[3] = {0x11223344u, 0x55667788u, 0x99AABBCCu};
  pm4_side.ring.Put({Type3(pm4::IM_LOAD_IMMEDIATE, 5), 1, 3, microcode[0], microcode[1], microcode[2]});
  pm4_side.ring.Run();
  s.ring.Put(record::Header(4));
  raw(s.ring, record::KindWord(record::kShader, 1));
  for (uint32_t w : microcode) s.ring.Put(w);  // as in memory: big-endian, as the packet carries it
  s.ring.Put(record::Header(2));
  raw(s.ring, record::KindWord(record::kInvalidate, 0)), raw(s.ring, 256);
  s.ring.Put(record::Header(6));
  raw(s.ring, record::KindWord(record::kWait, 0));
  for (uint32_t w : {3u, uint32_t(reg::SCRATCH_REG0), 0u, 0u, 1u}) raw(s.ring, w);
  s.ring.Put({Type0(0x2501, 1), 0x9A});
  s.ring.Run();
  CHECK(s.recorder.shaders == 1 && pm4_side.recorder.shaders == 1 && s.recorder.last_hash == pm4_side.recorder.last_hash);
  CHECK(s.cp.reg(0x2501) == 0x9A);
  // Shader-load and constant-load records as IM_LOAD and LOAD_ALU_CONSTANT: the same microcode (hash), the same
  // constants from memory.
  for (uint32_t i = 0; i < 3; ++i) SetBig(kData + 256 + 4 * i, microcode[i] ^ 0x0F0F0F0Fu);
  for (uint32_t i = 0; i < 4; ++i) SetBig(kData + 512 + 4 * i, 0xA0000000u + i);
  pm4_side.ring.Put({Type3(pm4::IM_LOAD, 2), (kData + 256) | 1, 3});
  pm4_side.ring.Put({Type3(pm4::LOAD_ALU_CONSTANT, 3), kData + 512, 0 << 16 | 0x48, 4});
  pm4_side.ring.Run();
  s.ring.Put(record::Header(record::kShaderLoadWords));
  raw(s.ring, record::KindWord(record::kShaderLoad, 0)), raw(s.ring, (kData + 256) | 1), raw(s.ring, 3);
  s.ring.Put(record::Header(record::kConstantLoadWords));
  raw(s.ring, record::KindWord(record::kConstantLoad, 0)), raw(s.ring, kData + 512), raw(s.ring, 0 << 16 | 0x48),
      raw(s.ring, 4);
  s.ring.Run();
  CHECK(s.recorder.shaders == 2 && pm4_side.recorder.shaders == 2 && s.recorder.last_hash == pm4_side.recorder.last_hash);
  for (uint32_t i = 0; i < 4; ++i)
    CHECK(s.cp.reg(0x4000 + 0x48 + i) == 0xA0000000u + i && pm4_side.cp.reg(0x4000 + 0x48 + i) == 0xA0000000u + i);
  // An indirect record runs its buffer as INDIRECT_BUFFER does: PM4 and a record inside it alike.
  SetBig(kIb, Type0(0x2503, 1)), SetBig(kIb + 4, 0xBEEF);
  SetBig(kIb + 8, record::Header(record::RegistersWords(1)));
  {
    const uint32_t kind = record::KindWord(record::kRegisters, 0x2504), value = 0xCAFE;
    std::memcpy(g_physical.data() + kIb + 12, &kind, 4), std::memcpy(g_physical.data() + kIb + 16, &value, 4);
  }
  pm4_side.ring.Put({Type3(pm4::INDIRECT_BUFFER, 2), kIb, 5});
  pm4_side.ring.Run();
  s.ring.Put(record::Header(record::kIndirectWords));
  raw(s.ring, record::KindWord(record::kIndirect, 0)), raw(s.ring, kIb), raw(s.ring, 5);
  s.ring.Run();
  for (Side* side : {&pm4_side, &record_side})
    CHECK(side->cp.reg(0x2503) == 0xBEEF && side->cp.reg(0x2504) == 0xCAFE);
  // An interrupt record as INTERRUPT: the CPUs its bits name.
  std::vector<std::pair<uint32_t, uint32_t>> interrupts;
  s.cp.SetInterruptHandler([&](uint32_t source, uint32_t cpu) { interrupts.push_back({source, cpu}); });
  s.ring.Put(record::Header(2));
  raw(s.ring, record::KindWord(record::kInterrupt, 0)), raw(s.ring, 0x12);
  s.ring.Run();
  CHECK(interrupts.size() == 2 && interrupts[0] == std::make_pair(1u, 1u) && interrupts[1] == std::make_pair(1u, 4u));
}

// A direct submission (D6) runs where the ring's INDIRECT_BUFFER would: the same registers, in ring order with the
// ring's own packets, the read pointer written back after its 3 dwords as after the packet's.
void DirectSubmission() {
  // A command buffer handed over at the ring's write index runs there, after what was kicked before and before what
  // is kicked after, taking no ring dword: the same registers as through the ring's INDIRECT_BUFFER.
  CommandProcessor a(g_physical.data()), b(g_physical.data());
  Ring ra{a}, rb{b};
  for (CommandProcessor* cp : {&a, &b}) {
    Ring& ring = cp == &a ? ra : rb;
    Fresh(*cp, ring);
    SetBig(kIb, Type0(0x2506, 1)), SetBig(kIb + 4, 0x11);
    ring.Put({Type0(0x2506, 1), 0x10, Type0(0x2507, 1), 0x20});
    if (cp == &a) {
      ring.Put({Type3(pm4::INDIRECT_BUFFER, 2), kIb, 2});
    } else {
      CHECK(!cp->SubmitIndirect(ring.write, kIb, 2));  // ring words not kicked yet: they come first
      ring.Kick();
      CHECK(cp->SubmitIndirect(ring.write, kIb, 2));
    }
    CHECK(cp->reg(0x2506) != 0x11);
    ring.Put({Type0(0x2507, 1), 0x21});
    ring.Run();
    CHECK(cp->reg(0x2506) == 0x11 && cp->reg(0x2507) == 0x21 && Big(kWriteBack) == ring.write);
  }
  CHECK(b.reg(reg::CP_RB_RPTR) + 3 == a.reg(reg::CP_RB_RPTR));  // the ring three dwords shorter
  // Handed over with the ring idle: run with nothing kicked after it; then the ring goes on from there.
  Fresh(b, rb);
  rb.Put({Type0(0x2506, 1), 0x30});
  rb.Run();
  SetBig(kIb, Type0(0x2506, 1)), SetBig(kIb + 4, 0x12);  // Fresh cleared it
  CHECK(b.SubmitIndirect(rb.write, kIb, 2));
  CHECK(b.Execute() && b.reg(0x2506) == 0x12 && Big(kWriteBack) == rb.write);
  rb.Put({Type0(0x2506, 1), 0x31});
  rb.Run();
  CHECK(b.reg(0x2506) == 0x31);
  // A tile's bin select then a command buffer of predicated constants, for each of two tiles: the same tiles drawn
  // as through the ring's SET_BIN_SELECT_LO and INDIRECT_BUFFER.
  for (CommandProcessor* cp : {&a, &b}) {
    Ring& ring = cp == &a ? ra : rb;
    Fresh(*cp, ring);
    ring.Put({Type3(pm4::SET_BIN_MASK, 2), 0, 0x2, Type3(pm4::SET_BIN_SELECT_LO, 1), 0x1});
    ring.Run();
    SetBig(kIb, Type3(pm4::SET_CONSTANT, 2, true)), SetBig(kIb + 4, 4 << 16 | 0x10), SetBig(kIb + 8, 0xBEEF);
    for (uint32_t tile : {0x1u, 0x2u}) {
      if (cp == &a) {
        ring.Put({Type3(pm4::SET_BIN_SELECT_LO, 1), tile});
        ring.Put({Type3(pm4::INDIRECT_BUFFER, 2), kIb, 3});
        ring.Run();
      } else {
        CHECK(cp->SubmitBins(ring.write, 2, tile));
        CHECK(cp->SubmitIndirect(ring.write, kIb, 3));
        CHECK(cp->Execute());
      }
      CHECK((cp->reg(0x2010) == 0xBEEF) == (tile == 0x2));
    }
    CHECK(Big(kWriteBack) == ring.write);
  }
  CHECK(!b.SubmitBins(rb.write, 4, 0));
}

// CPU writes the host's watch reports become visible in stream order: the command processor marks each kick as it
// starts running it, and each wait on memory as it passes, with the count of writes reported so far (not a wait on a
// register, which the stream itself completes: coherency waits, hundreds a frame in XDK titles); the asynchronous
// renderer passes each new mark to its target in order with the draws, once.
struct MarkRecorder : Recorder {
  std::atomic<uint64_t> reported{0};
  std::vector<std::pair<uint64_t, size_t>> marks;  // the mark, and the draws seen before it
  uint64_t CpuWriteMark() const override { return reported.load(); }
  void CpuWritesVisible(uint64_t mark) override { marks.emplace_back(mark, draws.size()); }
};

void CpuWriteMarks() {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  MarkRecorder recorder;
  cp.SetRenderer(&recorder);
  Fresh(cp, ring);
  recorder.reported = 3;
  ring.Put(Type2());
  ring.Run();
  CHECK(!recorder.marks.empty() && recorder.marks.back().first == 3);
  // A wait the CPU satisfies after writing: the writes before it are visible to what follows the wait.
  cp.Start();
  const uint32_t fence = kData + 0x100, marker = kData + 0x104;
  ring.Put({Type3(pm4::WAIT_REG_MEM, 5), 0x13, fence | 2, 1, 0xFFFFFFFF, 0x100, Type3(pm4::MEM_WRITE, 2), marker | 2, 0x600D});
  ring.Kick();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK(Big(marker) == 0);
  recorder.reported = 7;
  SetBig(fence, 1);
  for (int i = 0; i < 200 && !cp.Idle(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(Big(marker) == 0x600D && cp.Idle());
  CHECK(!recorder.marks.empty() && recorder.marks.back().first == 7);
  // A wait on a register the stream wrote passes without a mark: the writes reported since wait for the next kick.
  const size_t marks = recorder.marks.size();
  recorder.reported = 9;
  ring.Put({Type0(0x2041, 1), 9, Type3(pm4::WAIT_REG_MEM, 5), 0x3, 0x2041, 9, 0xFF, 0, Type3(pm4::MEM_WRITE, 2), marker | 2, 0xBEEF});
  ring.Kick();
  for (int i = 0; i < 200 && !cp.Idle(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(Big(marker) == 0xBEEF && cp.Idle());
  CHECK(recorder.marks.size() == marks + 1 && recorder.marks.back().first == 9);  // the kick's mark only
  recorder.reported = 11;
  ring.Put({Type0(0x2041, 1), 10, Type3(pm4::WAIT_REG_MEM, 5), 0x3, 0x2041, 10, 0xFF, 0});
  ring.Kick();
  for (int i = 0; i < 200 && !cp.Idle(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(recorder.marks.size() == marks + 2 && recorder.marks.back().first == 11);
  cp.Stop();

  // The asynchronous renderer: the mark read from the target, each new one queued once, in order with the calls.
  CommandProcessor cp2(g_physical.data());
  MarkRecorder target;
  {
    AsyncRenderer async(cp2, target);
    target.reported = 4;
    CHECK(async.CpuWriteMark() == 4);
    async.CpuWritesVisible(async.CpuWriteMark());
    async.CpuWritesVisible(4);
    async.CpuWritesVisible(2);
    async.Flush();
    async.CpuWritesVisible(9);
    async.Drain();
    CHECK(target.marks.size() == 2 && target.marks[0].first == 4 && target.marks[1].first == 9);
  }
}

// The asynchronous renderer's handoff of draws (the producer's side of every draw a title makes): each draw reaches
// the target with its shaders, the same stable copy for the same shader and never the producer's own, as the shaders
// change between runs of draws; and the producer's time a draw.
struct ShaderTarget : Renderer {
  std::vector<const Shader*> vertex, pixel;
  std::vector<uint32_t> values;  // per draw, when `watch` is set: the registers watch names, as the draw saw them
  std::vector<uint32_t> watch;
  void Draw(const DrawCall& d) override {
    vertex.push_back(d.vertex_shader), pixel.push_back(d.pixel_shader);
    for (uint32_t r : watch) values.push_back(d.registers[r]);
  }
};

void AsyncDrawHandoff() {
  CommandProcessor cp(g_physical.data());
  ShaderTarget target;
  constexpr uint32_t kDraws = 200000;
  target.vertex.reserve(kDraws), target.pixel.reserve(kDraws);
  Shader shaders[2][3];
  for (uint32_t type = 0; type < 2; ++type) {
    for (uint32_t k = 0; k < 3; ++k) {
      Shader& s = shaders[type][k];
      s.type = type, s.address = 0x10000 * (1 + k) + 0x100 * type;
      s.microcode = {0x1000u + k, 0x2000u + type, 0x3000u};
      s.hash = 0x9E3779B97F4A7C15ull * (1 + k + 3 * type);
    }
  }
  auto vertex_of = [&](uint32_t i) { return &shaders[0][(i / 1000) % 3]; };  // runs of draws, then a change
  auto pixel_of = [&](uint32_t i) { return &shaders[1][(i / 700 + i / 13 % 2) % 3]; };  // some draws alternating
  double ns = 0;
  {
    // A queue of 1 MB, warmed by a first pass: in a title the queue wraps within the first frames and stays in
    // memory; a first touch of fresh pages would be timed otherwise.
    AsyncRenderer async(cp, target, size_t(1) << 20);
    for (auto& type : shaders) {
      for (const Shader& s : type) async.ShaderLoaded(s);
    }
    DrawCall d;
    d.primitive_type = 4, d.index_count = 3;
    for (uint32_t i = 0; i < 20000; ++i) d.vertex_shader = vertex_of(i), d.pixel_shader = pixel_of(i), async.Draw(d);
    async.Drain();
    target.vertex.clear(), target.pixel.clear();
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < kDraws; ++i) {
      d.vertex_shader = vertex_of(i), d.pixel_shader = pixel_of(i);
      async.Draw(d);
    }
    ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kDraws;
    async.Drain();
  }
  CHECK(target.vertex.size() == kDraws && target.pixel.size() == kDraws);
  const Shader* stable[2][3] = {};
  uint32_t wrong = 0;
  for (uint32_t i = 0; i < kDraws && i < target.vertex.size(); ++i) {
    for (uint32_t type = 0; type < 2; ++type) {
      const Shader* sent = type ? pixel_of(i) : vertex_of(i);
      const Shader* got = type ? target.pixel[i] : target.vertex[i];
      const uint32_t k = uint32_t(sent - shaders[type]);
      if (!stable[type][k]) stable[type][k] = got;
      wrong += !got || got == sent || got != stable[type][k] || got->hash != sent->hash || got->type != type ||
               got->microcode != sent->microcode;
    }
  }
  CHECK(wrong == 0);
  std::printf("gfx_cp_tests: the asynchronous renderer's draw handoff: %u draws, %.1f ns a draw on the producer, %u "
              "shaders wrong\n",
              kDraws, ns, wrong);
}

// A draw's whole way through the command processor as a title sends it: a few constant registers then DRAW_INDX_2,
// 64 draws a kick, the packets decoded, the registers marked, the draw started and handed to the asynchronous
// renderer. Every draw reaches the target; the command processor's time a draw (minimum and median of 5 passes).
// The calling thread and `worker` pinned to logical processors `here` and `there` (Windows; elsewhere nothing),
// false when the process may not run on both.
bool PinPair(std::thread::native_handle_type worker, int here, int there) {
#if defined(_WIN32)
  DWORD_PTR process = 0, system = 0;
  if (!GetProcessAffinityMask(GetCurrentProcess(), &process, &system)) return false;
  const DWORD_PTR a = DWORD_PTR(1) << here, b = DWORD_PTR(1) << there;
  if (!(process & a) || !(process & b)) return false;
  return SetThreadAffinityMask(GetCurrentThread(), a) && SetThreadAffinityMask(HANDLE(worker), b);
#else
  (void)worker, (void)here, (void)there;
  return false;
#endif
}

void UnpinSelf() {
#if defined(_WIN32)
  DWORD_PTR process = 0, system = 0;
  if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system)) SetThreadAffinityMask(GetCurrentThread(), process);
#endif
}

// here, there: the logical processors for the command processor's thread (the caller) and the renderer's worker;
// -1: where the system puts them.
void CpDrawPath(int here = -1, int there = -1) {
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  Fresh(cp, ring);
  ShaderTarget target;
  constexpr uint32_t kKicks = 600, kDrawsPerKick = 64, kPasses = 5;
  target.vertex.reserve(size_t(kKicks) * kDrawsPerKick * (kPasses + 1)), target.pixel.reserve(target.vertex.capacity());
  const uint32_t auto_initiator = 4u << 16 | 2u << 6 | 1u << 11 | 8;  // 4 indices, auto, rect list
  std::vector<double> ns;
  {
    AsyncRenderer async(cp, target, size_t(1) << 20);
    if (here >= 0 && !PinPair(async.worker_handle(), here, there)) {
      std::printf("gfx_cp_tests: processors %d and %d not available: the pinned draw path skipped\n", here, there);
      return;
    }
    cp.SetRenderer(&async);
    auto kick = [&](uint32_t k) {
      for (uint32_t d = 0; d < kDrawsPerKick; ++d) {
        const uint32_t block = 0x4000 + 8 * ((k * kDrawsPerKick + d) % 32);
        ring.Put({Type0(block, 8), d, d + 1, d + 2, d + 3, k, k + 1, k + 2, k + 3});
        ring.Put({Type0(0x2102, 1), d, Type3(pm4::DRAW_INDX_2, 1), auto_initiator});  // VGT_INDX_OFFSET
      }
      ring.Run();
    };
    for (uint32_t pass = 0; pass <= kPasses; ++pass) {  // pass 0 warms the queue and the caches
      const auto start = std::chrono::steady_clock::now();
      for (uint32_t k = 0; k < kKicks; ++k) kick(k);
      const double t = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
      if (pass) ns.push_back(t / (kKicks * kDrawsPerKick));
      async.Drain();
    }
    cp.SetRenderer(nullptr);
  }
  CHECK(target.vertex.size() == size_t(kKicks) * kDrawsPerKick * (kPasses + 1));
  std::sort(ns.begin(), ns.end());
  // Each draw sees the registers written before it, in the blocks the kick wrote and in a block an MMIO write on
  // another thread marked between kicks (the renderer's copy follows only the blocks marked written).
  {
    ShaderTarget check;
    check.watch = {0x2102, 0x4000, 0x4007, 0x40F8, 0x40FF, 0x2041};
    // The model: the registers as they are now, then every register the stream writes, in order.
    std::vector<uint32_t> model(cp.registers(), cp.registers() + 0x5003);
    AsyncRenderer async(cp, check, size_t(1) << 20);
    cp.SetRenderer(&async);
    uint32_t mismatches = 0, draws = 0;
    for (uint32_t k = 0; k < 40; ++k) {
      std::thread([&] { cp.WriteRegister(0x2041, 0xC0DE0000u + k); }).join();
      for (uint32_t d = 0; d < 16; ++d) {
        const uint32_t block = 0x4000 + 8 * ((k * 16 + d) % 32);
        ring.Put({Type0(block, 8), k, d, 2, 3, 4, 5, 6, k ^ d});
        ring.Put({Type0(0x2102, 1), k * 100 + d, Type3(pm4::DRAW_INDX_2, 1), auto_initiator});
      }
      ring.Run();
    }
    async.Drain();
    cp.SetRenderer(nullptr);
    for (uint32_t k = 0; k < 40; ++k) {
      model[0x2041] = 0xC0DE0000u + k;
      for (uint32_t d = 0; d < 16; ++d, ++draws) {
        const uint32_t block = 0x4000 + 8 * ((k * 16 + d) % 32);
        const uint32_t v[8] = {k, d, 2, 3, 4, 5, 6, k ^ d};
        for (uint32_t i = 0; i < 8; ++i) model[block + i] = v[i];
        model[0x2102] = k * 100 + d;
        for (size_t w = 0; w < check.watch.size(); ++w) {
          const size_t at = size_t(draws) * check.watch.size() + w;
          const bool bad = at >= check.values.size() || check.values[at] != model[check.watch[w]];
          if (bad && mismatches < 8) {
            std::printf("  draw %u (kick %u) register %04X: %08X, the stream's %08X\n", draws, k, check.watch[w],
                        at < check.values.size() ? check.values[at] : 0u, model[check.watch[w]]);
          }
          mismatches += bad;
        }
      }
    }
    CHECK(check.vertex.size() == draws && mismatches == 0);
    if (mismatches) std::printf("gfx_cp_tests: %u register values differ from the stream's\n", mismatches);
  }
  UnpinSelf();
  char where[64] = "unpinned";
  if (here >= 0) std::snprintf(where, sizeof where, "on processors %d and %d", here, there);
  std::printf("gfx_cp_tests: a draw through the command processor and the asynchronous renderer (%s): %.1f ns (minimum), "
              "%.1f ns (median of %u passes of %u draws)\n",
              where, ns.front(), ns[ns.size() / 2], kPasses, kKicks * kDrawsPerKick);
}

int main() {
  AsyncDrawHandoff();
  CpDrawPath();
  // Pinned layouts, for A/Bs on a quiet machine only (in the suite, other processes on those processors make them
  // meaningless): ANY360_CP_PINNED=1.
  if (const char* pinned = std::getenv("ANY360_CP_PINNED"); pinned && *pinned == '1') {
    CpDrawPath(8, 9);   // two SMT threads of one core
    CpDrawPath(8, 10);  // two cores of one CCD
  }
  ReferenceDetails();
  GammaRamp();
  RingAndRegisters();
  Memory();
  Constants();
  IndirectAndShaders();
  Waits();
  GuestWaits(false);
  GuestWaits(true);
  Kernel();
  CaptureWhileBusy();
  CaptureWaitsForRenderer();
  CountWaits();
  WaitUntilIdle();
  InterruptsDoNotStopTheRenderer();
  Records();
  DirectSubmission();
  CpuWriteMarks();
  std::printf("gfx_cp_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
