// A title's own inflate() (zlib 1.2.3), as its recompiled code made into models by tools/ppc_model.py, run through the
// PowerPC ABI in a guest of its own: XDK_ZLIB_HEADER has it whole, XDK_ZLIB_BOUND_HEADER with inflate_fast left out,
// where Any360's (any360/xdk/zlib_123.h) stands as the title's binding calls it. One build a binary: XDK_ZLIB_WHOLE and
// XDK_ZLIB_BOUND (the namespaces), XDK_ZLIB_INFLATE, XDK_ZLIB_INIT and XDK_ZLIB_FAST (sub_<address>, inflate,
// inflateInit2_ and inflate_fast), XDK_ZLIB_BUILD (InflateFast123Build's values), XDK_ZLIB_IMAGE_BASE.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <vector>

#include "any360/xdk/ppc_model.h"
#include "any360/xdk/zlib_123.h"
#include "xdk_xaudio_reverb_state.h"
#include "xdk_zlib_123_calls.h"

namespace xdk_zlib123 {

namespace xdk = any360::xdk;
using Ctx = xdk::ppc_model::Ctx;

inline constexpr xdk::InflateFast123Build kBuild = XDK_ZLIB_BUILD;

// The stream's allocator: zalloc and zfree are guest function pointers inflate() calls.
constexpr uint32_t kAlloc = 0x7E000000, kFree = 0x7E000010;
inline uint32_t g_heap = 0;
inline uint64_t g_fast_calls = 0, g_fast_declined = 0;

inline void Indirect(Ctx& ctx, uint32_t target) {
  if (target == kAlloc) {
    const uint32_t size = ctx.r4.u32 * ctx.r5.u32;
    ctx.r3.u64 = g_heap;
    g_heap += (size + 15) & ~15u;
  } else if (target != kFree) {
    std::printf("an indirect call to %08X\n", target);
    std::abort();
  }
}

// inflate_fast as the binding does it: the registers saved below r1, the native. Declined: the title's own code.
inline void BoundFast(Ctx& ctx, const xdk::Memory& base);

}  // namespace xdk_zlib123

#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) xdk_zlib123::Indirect(ctx, target)
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) std::abort()
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) xdk_zlib123::BoundFast(ctx, base)
#include XDK_ZLIB_HEADER
#include XDK_ZLIB_BOUND_HEADER

namespace xdk_zlib123 {

inline void BoundFast(Ctx& ctx, const xdk::Memory& base) {
  ++g_fast_calls;
  if (!xdk::InflateFast123(base, ctx.r3.u32, ctx.r4.u32, ctx.r1.u32, kBuild)) {
    ++g_fast_declined;
    XDK_ZLIB_WHOLE::XDK_ZLIB_FAST(ctx, base);
    return;
  }
  ctx.r12.u64 = uint32_t(ctx.lr);
  xdk::ppc_model::SaveGprLr(ctx, base, kBuild.save_first);
}

// The guest: the function's megabyte (xdk_zlib_123_calls.h), the title's image, and a region for whole streams.
constexpr uint32_t kRegion = 0x10000000, kZ = kRegion + 0x100, kVersion = kRegion + 0x80, kHeap = kRegion + 0x1000;
constexpr uint32_t kSp = kRegion + 0x3F000, kSmall = 0x40000;  // the stream, the heap and the stack
constexpr uint32_t kIn = kRegion + 0x100000, kOut = kRegion + 0x800000, kMost = 0x600000;

struct Side {
  xaudio_reverb_test::SparseGuest guest;
  xdk::Memory m;
  Side() {
    guest.Commit(0, kArena);
    guest.Commit(kRegion, kSmall);
    guest.Commit(kIn, kMost);
    guest.Commit(kOut, kMost);
    m = guest.Memory();
  }
  bool Load(const char* path) {
    std::ifstream in(path, std::ios::binary);
    const std::vector<char> image((std::istreambuf_iterator<char>(in)), {});
    if (image.size() < 0x10000) return false;
    guest.Commit(XDK_ZLIB_IMAGE_BASE, uint32_t(image.size()));
    std::memcpy(m.Host(XDK_ZLIB_IMAGE_BASE), image.data(), image.size());
    return true;
  }
};

// inflateInit2_(strm, bits, "1.2.x", 56) and inflate(strm, flush) on one side; the callee-saved registers hold what a
// caller's would.
struct Stream {
  Side& side;
  bool bound;
  Ctx ctx;
  uint32_t heap = 0;
  Stream(Side& s, bool b) : side(s), bound(b) {}
  void Registers() {
    ctx.r1.u64 = kSp;
    uint64_t v = 0x1122334455660000ull;
    for (auto r : {&Ctx::r14, &Ctx::r15, &Ctx::r16, &Ctx::r17, &Ctx::r18, &Ctx::r19, &Ctx::r20, &Ctx::r21, &Ctx::r22,
                   &Ctx::r23, &Ctx::r24, &Ctx::r25, &Ctx::r26, &Ctx::r27, &Ctx::r28, &Ctx::r29, &Ctx::r30, &Ctx::r31}) {
      (ctx.*r).u64 = ++v;
    }
    ctx.lr = 0x82345678;
  }
  // A raw stream's state is a zlib one's with `wrap` (+8) off: Crackdown's and Mirror's Edge's inflateInit2_ take no
  // window bits (15, a header) and Fable II's refuses negative ones.
  int32_t Init(bool raw) {
    const xdk::Memory& m = side.m;
    Registers();
    Put32(m, kVersion, 0x312E322Eu);  // "1.2."
    for (uint32_t i = 0; i < 56; i += 4) Put32(m, kZ + i, 0);
    Put32(m, kZ + 32, kAlloc), Put32(m, kZ + 36, kFree);
    ctx.r3.u64 = kZ, ctx.r4.u64 = 15, ctx.r5.u64 = kVersion, ctx.r6.u64 = 56;
    g_heap = kHeap;
    if (bound) {
      XDK_ZLIB_BOUND::XDK_ZLIB_INIT(ctx, m);
    } else {
      XDK_ZLIB_WHOLE::XDK_ZLIB_INIT(ctx, m);
    }
    heap = g_heap;
    if (raw && ctx.r3.s32 == 0) Put32(m, Field(28) + 8, 0);
    return ctx.r3.s32;
  }
  int32_t Inflate(uint32_t flush) {
    ctx.r3.u64 = kZ, ctx.r4.u64 = flush, ctx.r1.u64 = kSp;
    g_heap = heap;
    if (bound) {
      XDK_ZLIB_BOUND::XDK_ZLIB_INFLATE(ctx, side.m);
    } else {
      XDK_ZLIB_WHOLE::XDK_ZLIB_INFLATE(ctx, side.m);
    }
    heap = g_heap;
    return ctx.r3.s32;
  }
  uint32_t Field(uint32_t at) const { return Get32(side.m, kZ + at); }
  void Set(uint32_t at, uint32_t v) { Put32(side.m, kZ + at, v); }
  bool RegistersKept() const { return ctx.r1.u32 == kSp && ctx.r14.u64 == 0x1122334455660001ull && ctx.r31.u64 == 0x1122334455660012ull; }
};

}  // namespace xdk_zlib123
