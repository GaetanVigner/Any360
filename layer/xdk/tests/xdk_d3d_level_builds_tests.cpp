// D3D_TextureLevelBytes and the format block function it calls, each title's own (its recompiled code made into a model
// by tools/d3d_level_bytes.py at build time, run through the PowerPC ABI: every module on this machine) against the
// natives. The level bytes in the form the tool read from the function's code (any360::xdk::D3dLevelRows): dimensions
// 0 to 3, sizes small and any 32 bits, bits 0 to 128, formats 0 to 70 and past, the fixed pitch on or off, the size
// words apart or the same; r3 whole and memory. The other form on the same calls: caught on every title, on lines
// (dimension 0) only. D3dTextureLayoutOf's own level bytes (d3d_texture.h) and the older runtimes' reference model too.
// The format block: every format 0 to 255 and some past, the two outputs apart, the same word, 2 bytes over each other
// either way.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>

#include "any360/xdk/d3d.h"
#include "any360/xdk/d3d_reference.h"
#include "any360/xdk/d3d_texture.h"
#include "xdk_test.h"
#include "xdk_xaudio_reverb_state.h"

namespace d3d_level_test {
bool g_trapped = false;
}
#define ANY360_CPU_TRAP(ctx, base, type) (d3d_level_test::g_trapped = true)
#include "d3d_level_models.h"

namespace {

namespace xdk = any360::xdk;
using xaudio_reverb_test::SparseGuest;
using xdk::D3dLevelRows;

constexpr uint32_t kWork = 0x100000, kWorkEnd = 0x110000, kOut = 0x100000, kOutEnd = 0x100100, kStack = 0x10F000;

struct Side {
  SparseGuest guest;
  xdk::Memory m;
  Side() {
    guest.Commit(kWork, kWorkEnd - kWork);
    m = guest.Memory();
    std::memset(m.Host(kWork), 0, kWorkEnd - kWork);
  }
};
Side g_title, g_native, g_other, g_reference;

bool Same(const Side& a, const Side& b) {
  return std::memcmp(a.m.Host(kOut), b.m.Host(kOut), kOutEnd - kOut) == 0;
}

struct Call {
  uint32_t at[3], sizes[3], bits, format, kind, fixed;
};

Call NewCall(std::mt19937_64& rng, uint32_t kind) {
  constexpr uint32_t kBits[] = {4, 8, 16, 32, 64, 128, 0, 24};
  Call c;
  for (int i = 0; i < 3; ++i) {
    c.at[i] = kOut + 4 * uint32_t(rng() % 16);
    c.sizes[i] = rng() % 8 ? uint32_t(rng() % 4097) : uint32_t(rng());
  }
  if (rng() % 8 == 0) c.at[1] = c.at[0];
  if (rng() % 16 == 0) c.at[2] = c.at[1];
  c.bits = kBits[rng() % 8];
  c.format = rng() % 16 ? uint32_t(rng() % 71) : uint32_t(rng());
  c.kind = kind;
  c.fixed = rng() % 2 ? 0 : 1 + uint32_t(rng() % 4);
  return c;
}

void Put(Side& s, const Call& c) {
  for (int i = 0; i < 3; ++i) xdk::detail::Set32(s.m.Host(c.at[i]), c.sizes[i]);
}

template <D3dLevelRows kRows>
void Levels(const D3dLevelModel& t) {
  constexpr D3dLevelRows kOther = kRows == D3dLevelRows::kByKind ? D3dLevelRows::kAlways32 : D3dLevelRows::kByKind;
  std::mt19937_64 rng(0x826AD108);
  uint64_t compared[4] = {}, wrong[4] = {}, declined = 0;
  for (int i = 0; i < 80000; ++i) {
    const Call c = NewCall(rng, uint32_t(i & 3));
    for (Side* s : {&g_title, &g_native, &g_other, &g_reference}) Put(*s, c);
    xdk::ppc_model::Ctx ctx;
    ctx.r1.u64 = kStack;
    ctx.r3.u64 = c.at[0], ctx.r4.u64 = c.at[1], ctx.r5.u64 = c.at[2], ctx.r6.u64 = c.bits, ctx.r7.u64 = c.format;
    ctx.r8.u64 = c.kind, ctx.r9.u64 = c.fixed;
    uint64_t bytes = 0, other = 0;
    if (!xdk::D3dTextureLevelBytes<kRows>(g_native.m, c.at[0], c.at[1], c.at[2], c.bits, c.format, c.kind, c.fixed,
                                          bytes)) {
      // A block of 0 bytes: the title's code traps there. Nothing written by the native.
      uint32_t w, h;
      xdk::D3dFormatBlock(c.format, w, h);
      CHECK(!c.fixed && ((w * h * c.bits) >> 3) == 0);
      CHECK(Same(g_native, g_reference));
      Put(g_title, c), Put(g_other, c);
      ++declined;
      continue;
    }
    d3d_level_test::g_trapped = false;
    t.level(ctx, g_title.m);
    CHECK(!d3d_level_test::g_trapped);
    CHECK(ctx.r3.u64 == bytes);
    CHECK(Same(g_title, g_native));
    ++compared[c.kind];
    CHECK(xdk::D3dTextureLevelBytes<kOther>(g_other.m, c.at[0], c.at[1], c.at[2], c.bits, c.format, c.kind, c.fixed,
                                            other));
    if (other != bytes || !Same(g_title, g_other)) ++wrong[c.kind];
    const uint64_t reference =
        kRows == D3dLevelRows::kByKind
            ? xdk::reference::resource::TextureLevelBytes(g_reference.m, c.at[0], c.at[1], c.at[2], c.bits, c.format,
                                                          c.kind, c.fixed)
            : xdk::reference::resource::TextureLevelBytes32(g_reference.m, c.at[0], c.at[1], c.at[2], c.bits,
                                                            c.format, c.kind, c.fixed);
    CHECK(reference == ctx.r3.u64);
    CHECK(Same(g_title, g_reference));
    if (c.at[0] != c.at[1] && c.at[0] != c.at[2] && c.at[1] != c.at[2]) {
      uint32_t w = c.sizes[0], h = c.sizes[1], d = c.sizes[2];
      const uint32_t level = xdk::detail::TextureLevelBytes<kRows>(w, h, d, c.bits, c.format, c.kind, c.fixed);
      CHECK(level == ctx.r3.u32);
      CHECK(w == xdk::detail::At32(g_title.m.Host(c.at[0])) && h == xdk::detail::At32(g_title.m.Host(c.at[1])) &&
            d == xdk::detail::At32(g_title.m.Host(c.at[2])));
    }
    std::memcpy(g_other.m.Host(kOut), g_title.m.Host(kOut), kOutEnd - kOut);
  }
  for (uint64_t n : compared) CHECK(n > 15000);
  CHECK(wrong[0] > 10000);
  CHECK(wrong[1] == 0 && wrong[2] == 0 && wrong[3] == 0);
  CHECK(declined > 1000);
  std::printf("  %s %s sub_%08X (%s): %llu / %llu / %llu / %llu calls of dimension 0-3, %llu declined; the other form "
              "caught on %llu lines\n",
              t.title, t.module, t.level_address, kRows == D3dLevelRows::kByKind ? "kByKind" : "kAlways32",
              (unsigned long long)compared[0], (unsigned long long)compared[1], (unsigned long long)compared[2],
              (unsigned long long)compared[3], (unsigned long long)declined, (unsigned long long)wrong[0]);
}

void Blocks(const D3dLevelModel& t) {
  constexpr uint32_t kPast[] = {256, 257, 0x112, 0x3FF, 0x10012, 0x7FFFFFFF, 0x80000000, 0x80000012, 0xFFFFFFC0,
                                0xFFFFFFFF};
  // Width at, height at.
  constexpr uint32_t kOutputs[][2] = {{0x40, 0x80}, {0x40, 0x40}, {0x40, 0x42}, {0x42, 0x40}};
  uint32_t different = 0, calls = 0, past_1x1 = 0;
  for (uint32_t i = 0; i < 256 + std::size(kPast); ++i) {
    const uint32_t format = i < 256 ? i : kPast[i - 256];
    for (const auto& out : kOutputs) {
      const uint32_t width_at = kOut + out[0], height_at = kOut + out[1];
      for (Side* s : {&g_title, &g_native}) std::memset(s->m.Host(kOut), 0xA5, kOutEnd - kOut);
      xdk::ppc_model::Ctx ctx;
      ctx.r1.u64 = kStack;
      ctx.r3.u64 = format, ctx.r4.u64 = width_at, ctx.r5.u64 = height_at;
      t.block(ctx, g_title.m);
      uint32_t w, h;
      xdk::D3dFormatBlock(format, w, h);
      xdk::detail::Set32(g_native.m.Host(width_at), w), xdk::detail::Set32(g_native.m.Host(height_at), h);
      ++calls;
      past_1x1 += w * h > 1;
      if (!Same(g_title, g_native)) {
        if (++different <= 4)
          std::printf("  %s %s sub_%08X: format %u, outputs +%X +%X different from the native's %ux%u\n", t.title,
                      t.module, t.block_address, format, out[0], out[1], w, h);
      }
    }
  }
  CHECK(different == 0);
  CHECK(past_1x1 == 16 * std::size(kOutputs));
  for (Side* s : {&g_title, &g_native, &g_other, &g_reference}) std::memset(s->m.Host(kOut), 0, kOutEnd - kOut);
  std::printf("  %s %s sub_%08X: format block, %u calls, %u different\n", t.title, t.module, t.block_address, calls,
              different);
}

}  // namespace

int main() {
  uint32_t modules = 0;
  for (const D3dLevelModel* t = kD3dLevelModels; t->title; ++t, ++modules) {
    Blocks(*t);
    if (t->rows == D3dLevelRows::kByKind) {
      Levels<D3dLevelRows::kByKind>(*t);
    } else {
      Levels<D3dLevelRows::kAlways32>(*t);
    }
  }
  std::printf("  %u functions\n", modules);
  return xdk_test::Finish("xdk_d3d_level_builds_tests");
}
