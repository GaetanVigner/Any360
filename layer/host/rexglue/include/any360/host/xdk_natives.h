// A ReXGlue title's binding of any360::xdk's native replacements (layer/xdk: the functions a title links statically
// from the XDK's libraries, the C runtime first, done by the host's routines instead of recompiled PowerPC loops of
// byte-swapped loads and stores). Each replacement is written, unit-tested and benchmarked once in layer/xdk and
// bound in a title at the address library recognition finds the function at (tools/library_scan.py):
//
//   #include "any360/host/xdk_natives.h"
//   ANY360_XDK_BIND(82645BF0, CrtMemcpy)      // sub_82645BF0 runs CrtMemcpy, its own code kept as the fallback
//
// A guest DLL module binds its own copies the same way, in a source of the module's library (module_host.h).
//
// A replacement does the common case and hands everything else to the function's own code: ranges that are not
// plain memory (the GPU's registers), copies whose overlap the host routine would treat differently.
//
// Settings (docs/NATIVE_FUNCTIONS.md says when each is used):
//   any360_xdk_natives  on by default; off: every bound function runs its own code.
//   any360_xdk_verify   each call runs the function's own code first, then the replacement on the same input, and
//                       compares what both wrote and returned, and what either wrote around the destination
//                       (outside it: nothing should be); a difference is logged and the function's own result
//                       kept. Two sides that differ are run again on the same input: when they then agree, another
//                       thread wrote meanwhile, and the call is counted apart. Run once, in game, for every newly
//                       bound function.
//   any360_xdk_skip     the names of bound functions that run their own code, the others native ("strncpy,wcscpy"):
//                       to find which function a title's trouble comes from, by halves.
//   any360_xdk_bench    each call is timed both ways (the function's own code and the replacement, in alternating
//                       order) and the log gets, size class by size class, the calls and the nanoseconds of each:
//                       the title's own mix of sizes and what the replacement really saves.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include <rex/chrono/clock.h>
#include <rex/ppc/context.h>
#if __has_include(<rex/ppc/func.h>)
#include <rex/ppc/func.h>  // ResolveIndirectFunction; ReXGlue 0.8 has it in context.h
#endif

#include "any360/xdk/crt.h"
#include "any360/xdk/crt_sort.h"
#include "any360/xdk/crt_vector_iterator.h"
#include "any360/xdk/crt_math.h"
#include "any360/xdk/d3d.h"
#include "any360/xdk/d3d_buffer.h"
#include "any360/xdk/d3d_state.h"
#include "any360/xdk/d3d_texture.h"
#include "any360/xdk/xaudio.h"
#include "any360/xdk/xaudio_effect.h"
#include "any360/xdk/xaudio_mix.h"
#include "any360/xdk/xaudio_xma.h"
#include "any360/xdk/libpng.h"
#include "any360/xdk/zlib.h"
#include "any360/xdk/zlib_123.h"
#include "any360/xdk/lzma.h"
#include "d3d_selftest.h"
#include "d3d_wait_watch.h"
#include "any360/xdk/xapi.h"
#include "image_local.h"
#include "rexglue.h"

ANY360_IMAGE_LOCAL_BEGIN
namespace any360::host::rexglue::d3d_draw {
bool DrawRecords();  // any360_d3d_records (d3d_draw.cpp)
}

namespace any360::host::rexglue::xdk {

enum class Function : uint32_t {
  kMemcpy, kCopyForward, kMemset, kMemmove, kXMemCpy, kWcslen, kStrchr, kStrncmp, kStrncpy,
  kStrrchr, kTolower, kToupper, kWcsncpy, kWcscpy, kStrncat, kWcscmp, kStrlen, kStrcmp, kMbtowc,
  kGetLastError, kSetLastError, kStricmp, kStrstr, kFinite, kIsnan, kSptype, kGetExp, kSetExp, kAddExp, kMixRamp, kDirtyConstants, kDirtyWords, kSetConstants, kFill,
  kD3dBlend, kD3dBoolConstants, kD3dIntConstants, kD3dPixelConstants, kD3dSetTexture, kD3dSetStreamSource,
  kD3dSamplerFilter, kD3dSetVertexDeclaration, kD3dSetShader, kD3dFlushCpuRange, kInflateFast, kPngFilterRow, kXMemSet, kSin, kCos, kAsin,
  kD3dRenderState, kAtan2, kPow, kD3dSurfaces, kXAudioReverb, kXAudioI3dl2Reverb, kD3dViewport, kD3dQuery,
  kD3dResourceType, kD3dFormatBlock, kD3dDrawUp, kD3dTextureSize, kD3dField, kD3dBufferAppend, kD3dCommandBuffer, kD3dVertexBufferUnlock,
  kFloor, kCeil, kUint64ToDouble, kMemcpyS, kMemmoveS, kWcsicmp, kCtype, kStrtol, kStrtoi64,
  kStrlenWords, kWcschr, kWcsstr, kAsinAcos, kExp, kCreateFiber, kConvertThreadToFiber, kXAudioMix, kD3dCreateTexture,
  kXAudioXmaSubmit, kXAudioI3dl2Process, kXMemDecompressStream, kQueryPerformanceCounter, kQsort,
  kInflateFast123, kLzmaDecodeReal, kXMemDecompress, kCount
};

// How bound functions run: resolved from the settings at the first call.
enum class Mode : uint32_t { kUnresolved, kNative, kOriginal, kVerify, kBench, kSelect };
extern Mode g_mode;
// Resolves g_mode and g_memory, for a handler that has no slow path of its own.
void ResolveMode(uint8_t* base);
// Guest memory as the runtime maps it (the physical view's host offset), resolved with the mode.
extern any360::xdk::Memory g_memory;

// Every mode but the plain native one: resolves the mode, runs the function's own code, verifies or times.
// `value` is the function's parameter of the title, if it has one (XMemCpy: the address of its byte step).
void RunSlow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t value = 0);
// RunSlow out of line with the handlers' own arguments (all in registers): the native path of a handler that reaches
// it by a tail call needs no frame of its own.
template <Function F>
[[gnu::noinline, gnu::cold]] void SlowCall(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  RunSlow(F, ctx, base, original);
}
// The same for XAudio's mix (its own registers and memory: XAudioMixRamp below).
void RunMixSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, any360::xdk::VectorMultiplyAdd madd,
                any360::xdk::XAudioMixRampForm form = any360::xdk::XAudioMixRampForm::kA);
// And for the D3D runtime's upload of the dirty shader constants (D3dDirtyConstants below).
void RunConstantsSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t cursor_offset, bool words);
// And for its copy of a title's shader constants into the device (D3dSetShaderConstants below).
void RunSetConstantsSlow(PPCContext& ctx, uint8_t* base, GuestFunction original);
// And for XAudio's fill (XAudioFill below).
void RunFillSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t floats);
void RunBufferAppendSlow(PPCContext& ctx, uint8_t* base, GuestFunction original);
// And for zlib's inflate_fast (ZlibInflateFast below).
void RunInflateFastSlow(PPCContext& ctx, uint8_t* base, GuestFunction original);
// And for zlib 1.2.3's (ZlibInflateFast123 below).
void RunInflateFast123Slow(PPCContext& ctx, uint8_t* base, GuestFunction original,
                           const any360::xdk::InflateFast123Build& build);
// And for the C runtime's sin, cos and asin (CrtSin, CrtCos, CrtAsin below): `function` one of the three.
void RunCrtMathSlow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original,
                    const any360::xdk::CrtTrigBuild& trig, const any360::xdk::CrtAsinBuild& asin);
// XAudio's I3DL2 reverb (any360/xdk/xaudio_reverb.h): one frame of the effect, r3 its state, r4 and r5 its
// channels. Defined in xdk_natives.cpp (the native leaf is long; only that file compiles it).
void XAudioReverb(PPCContext& ctx, uint8_t* base, GuestFunction original);
// The same effect as each XDK build compiles it (any360/xdk/xaudio_i3dl2.h): r3 its state, r4 its two input pointers,
// r5 its output pointers; `build` the title's build, `madd` its recompiled vmaddfp. Defined in xdk_natives.cpp.
void XAudioI3dl2Reverb(PPCContext& ctx, uint8_t* base, GuestFunction original,
                       any360::xdk::XAudioI3dl2Build build = any360::xdk::XAudioI3dl2Build::kA,
                       any360::xdk::VectorMultiplyAdd madd = any360::xdk::VectorMultiplyAdd::kSplit);
// The XDK's XMemDecompressStream group on any360::sys::XMemStream (any360/sys/xmem_stream.h), defined in
// xdk_natives.cpp, each bound with ANY360_XDK_BIND at the title's address. The context's create, reset and destroy run
// the title's own code (its context stays the title's to read), then keep the context's stream beside it: made for a
// stream context (codec 1, flags bit 0) whose window the decoder covers, reset, forgotten. XMemDecompressStream (r3
// the context, r4 the destination, r5 its room in / bytes written out, r6 the source, r7 its bytes in / bytes read
// out) runs the native on the context's stream, r3 0; a context whose codec word (+4) is not 1 gives 0x80004005 as the
// title's code does; a context without a stream runs the title's code. A call whose ranges are not plain memory runs
// the title's code for the rest of the stream when it is the stream's first, else fails (0x80004005, nothing written
// or read). Bound while its in-game check is pending: the native runs with any360_xdk_unchecked.
void XMemCreateDecompressionContext(PPCContext& ctx, uint8_t* base, GuestFunction original);
void XMemResetDecompressionContext(PPCContext& ctx, uint8_t* base, GuestFunction original);
void XMemDestroyDecompressionContext(PPCContext& ctx, uint8_t* base, GuestFunction original);
void XMemDecompressStream(PPCContext& ctx, uint8_t* base, GuestFunction original);
// The XDK's one-shot XMemDecompress (any360/sys/xmem_stream.h: XMemDecompressWhole): r3 the context, r4 the
// destination, r5 where the bytes written go, r6 the source, r7 its size; r3 0, or 0x80004005 for a context whose codec
// word (+4) is not 1. The title's code runs a stream context (flags, +8, bit 0), ranges that are not plain memory or
// that meet, and chunks or a window the native does not take, over what a corrupt chunk left. Verify and measure as
// XMemDecompressStream's.
void XMemDecompress(PPCContext& ctx, uint8_t* base, GuestFunction original);
// And for the C runtime's atan2 and pow (CrtAtan2, CrtPow below): `function` one of the two.
void RunCrtMath2Slow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original,
                     const any360::xdk::CrtAtan2Build& atan2, const any360::xdk::CrtPowBuild& pow);
// And for libpng's png_read_filter_row (PngReadFilterRow below).
void RunPngFilterRowSlow(PPCContext& ctx, uint8_t* base, GuestFunction original);
// And for the D3D runtime's state setters (D3dState below): `native` the replacement on the registers (false: it
// declines), `writes` what it may write (false: it declines).
using D3dStateNative = bool (*)(const any360::xdk::Memory&, PPCContext&);
using D3dStateWrites = bool (*)(const PPCContext&, std::vector<any360::xdk::Range>&);
// `keeps_r3`: the function leaves r3 as it came (compared); otherwise it returns nothing and leaves r3 whatever its
// last use was (not compared).
void RunD3dStateSlow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original, D3dStateNative native,
                     D3dStateWrites writes, bool keeps_r3 = true);

// The D3D runtime's append to a recording buffer (any360/xdk/d3d.h, D3dBufferAppend): r3 the buffer, r4 the source,
// r5 the bytes; r3 left as the function's code leaves it.
inline void D3dBufferAppend(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint32_t r3;
    if (any360::xdk::D3dBufferAppend(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  RunBufferAppendSlow(ctx, base, original);
}

// r3 destination, r4 source, r5 size; returns the destination (r3 as it came).
inline void CrtMemcpy(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::CrtMemcpy(g_memory, ctx.r3.u64, ctx.r4.u32, ctx.r5.u32, ctx.r1.u32)) [[likely]] return;
    original(ctx, base);
    return;
  }
  SlowCall<Function::kMemcpy>(ctx, base, original);
}
inline void CrtCopyForward(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::CrtCopyForward(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32)) [[likely]] return;
    original(ctx, base);
    return;
  }
  SlowCall<Function::kCopyForward>(ctx, base, original);
}
// r3 destination, r4 fill byte, r5 size; returns the destination.
inline void CrtMemset(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::CrtMemset(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32)) [[likely]] return;
    original(ctx, base);
    return;
  }
  SlowCall<Function::kMemset>(ctx, base, original);
}

// r3 destination, r4 source, r5 size; returns the destination (crt.h: its register's upper half). Below the source it
// is memcpy.
inline void CrtMemmove(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::CrtMemmove(g_memory, ctx.r3.u64, ctx.r4.u32, ctx.r5.u64, ctx.r1.u32, ctx.r3.u64)) [[likely]] return;
    original(ctx, base);
    return;
  }
  SlowCall<Function::kMemmove>(ctx, base, original);
}
// Whether the 32-bit global at `address` is 1: the count XMemCpy's byte loop subtracts in the title's build
// (0: not given, taken as not 1).
inline bool ByteStepIsOne(uint32_t address) {
  if (!address) return false;
  const uint8_t* p = g_memory.Host(address);
  return p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 1;
}
// Whether the 32-bit global at `address` is 16: the step XMemSet adds after each vector it stores apart from the
// cache lines, in the title's build (0: not given, taken as not 16).
inline bool VectorStepIs16(uint32_t address) {
  if (!address) return false;
  const uint8_t* p = g_memory.Host(address);
  return p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 16;
}
// The XDK's vector fill: r3 destination, r4 the byte, r5 size; returns the destination. `vector_step_address` is the
// address of the global its vector stores step by, read from the title's build of the function (the lis / lwz pair
// before its first vector loop); without it fills of 16 bytes and more are left to the function's own code.
inline void XMemSet(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t vector_step_address = 0) {
  if (g_mode == Mode::kNative) [[likely]] {
    const uint32_t size = ctx.r5.u32;
    if (any360::xdk::XMemSet(g_memory, ctx.r3.u32, ctx.r4.u32, size, size < 16 || VectorStepIs16(vector_step_address)))
        [[likely]] {
      return;
    }
    original(ctx, base);
    return;
  }
  RunSlow(Function::kXMemSet, ctx, base, original, vector_step_address);
}
// The XDK's vector copy: r3 destination, r4 source, r5 size; returns the destination. `byte_step_address` is the
// address of the global its byte loop subtracts from the count, read from the title's build of the function (the
// lis / lwz pair before the loop); without it copies below 16 bytes are left to the function's own code.
inline void XMemCpy(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t byte_step_address = 0) {
  if (g_mode == Mode::kNative) [[likely]] {
    const uint32_t size = ctx.r5.u32;
    if (any360::xdk::XMemCpy(g_memory, ctx.r3.u32, ctx.r4.u32, size, size >= 16 || ByteStepIsOne(byte_step_address)))
        [[likely]] {
      return;
    }
    original(ctx, base);
    return;
  }
  RunSlow(Function::kXMemCpy, ctx, base, original, byte_step_address);
}

// The C runtime's string functions. Those that only read leave their value in r3.
// wcslen: r3 string; returns its length in 16-bit elements.
inline void CrtWcslen(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (any360::xdk::CrtWcslen(g_memory, ctx.r3.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kWcslen>(ctx, base, original);
}
extern bool g_unchecked;
// strchr: r3 string, r4 character; returns the address of its first occurrence or 0.
inline void CrtStrchr(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (any360::xdk::CrtStrchr(g_memory, ctx.r3.u64, ctx.r4.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kStrchr>(ctx, base, original);
}
// strncmp: r3 and r4 strings, r5 count; returns the difference of the first bytes that differ.
inline void CrtStrncmp(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (any360::xdk::CrtStrncmp(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kStrncmp>(ctx, base, original);
}
// strncpy: r3 destination, r4 source, r5 count; returns the destination.
inline void CrtStrncpy(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::CrtStrncpy(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32)) [[likely]] return;
    original(ctx, base);
    return;
  }
  SlowCall<Function::kStrncpy>(ctx, base, original);
}
// strrchr: r3 string, r4 character; returns the address of its last occurrence or 0.
inline void CrtStrrchr(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (any360::xdk::CrtStrrchr(g_memory, ctx.r3.u64, ctx.r4.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kStrrchr>(ctx, base, original);
}
// tolower and toupper: r3 the character, changed in place.
inline void CrtTolower(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    ctx.r3.u64 = any360::xdk::CrtTolower(ctx.r3.u64);
    return;
  }
  SlowCall<Function::kTolower>(ctx, base, original);
}
inline void CrtToupper(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    ctx.r3.u64 = any360::xdk::CrtToupper(ctx.r3.u64);
    return;
  }
  SlowCall<Function::kToupper>(ctx, base, original);
}
// wcsncpy: r3 destination, r4 source, r5 count of 16-bit elements; returns the destination.
inline void CrtWcsncpy(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::CrtWcsncpy(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32)) [[likely]] return;
    original(ctx, base);
    return;
  }
  SlowCall<Function::kWcsncpy>(ctx, base, original);
}
// wcscpy: r3 destination, r4 source; returns the destination.
inline void CrtWcscpy(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::CrtWcscpy(g_memory, ctx.r3.u32, ctx.r4.u32)) [[likely]] return;
    original(ctx, base);
    return;
  }
  SlowCall<Function::kWcscpy>(ctx, base, original);
}
// strncat: r3 destination, r4 source, r5 count; returns the destination.
inline void CrtStrncat(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::CrtStrncat(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32)) [[likely]] return;
    original(ctx, base);
    return;
  }
  SlowCall<Function::kStrncat>(ctx, base, original);
}

// wcscmp: r3 and r4 strings of 16-bit elements; returns -1, 0 or 1.
inline void CrtWcscmp(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (any360::xdk::CrtWcscmp(g_memory, ctx.r3.u32, ctx.r4.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kWcscmp>(ctx, base, original);
}
// strlen and strcmp, the builds that are loops of bytes (Havok's own in the titles read: checked and measured
// through these, bound in no title): r3 string (and r4); return the length, the difference of the first bytes
// that differ.
inline void CrtStrlen(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (any360::xdk::CrtStrlen(g_memory, ctx.r3.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kStrlen>(ctx, base, original);
}
inline void CrtStrcmp(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (any360::xdk::CrtStrcmp(g_memory, ctx.r3.u32, ctx.r4.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kStrcmp>(ctx, base, original);
}
// _stricmp: r3 and r4 strings; returns the difference of the first bytes that differ, letters lowered.
inline void CrtStricmp(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (any360::xdk::CrtStricmp(g_memory, ctx.r3.u32, ctx.r4.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kStricmp>(ctx, base, original);
}
// strstr: r3 string, r4 the string looked for; returns the address of its first occurrence or 0.
inline void CrtStrstr(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (any360::xdk::CrtStrstr(g_memory, ctx.r3.u64, ctx.r4.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kStrstr>(ctx, base, original);
}
// mbtowc: r3 destination (or 0), r4 source, r5 count; returns 1 for a character, 0 for none or the terminator.
inline void CrtMbtowc(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (g_unchecked && any360::xdk::CrtMbtowc(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kMbtowc>(ctx, base, original);
}
// XAPI's GetLastError (returns the thread's last error) and SetLastError (r3 the error, left as it came): the
// thread is the one the control region in r13 names.
inline void XapiGetLastError(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t r3;
    if (any360::xdk::XapiGetLastError(g_memory, ctx.r13.u32, r3)) [[likely]] {
      ctx.r3.u64 = r3;
      return;
    }
    original(ctx, base);
    return;
  }
  SlowCall<Function::kGetLastError>(ctx, base, original);
}
inline void XapiSetLastError(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::XapiSetLastError(g_memory, ctx.r13.u32, ctx.r3.u32)) [[likely]] return;
    original(ctx, base);
    return;
  }
  SlowCall<Function::kSetLastError>(ctx, base, original);
}

// XAPI's QueryPerformanceCounter: r3 where the 64-bit count goes, returns 1. The count is the image's own mftb
// (REX_QUERY_TIMEBASE), so that it and the title's mftb instructions are one clock. XapiQueryPerformanceCounter is the
// build that reads again after a low half of 0, XapiQueryPerformanceCounterOnce the one that does not. The verify mode
// runs the function's own code, then the native: r3 the same, the second count at least the first. Bound while its
// in-game check is pending: the native runs with any360_xdk_unchecked.
void RunClockSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, bool rereads_zero);
template <bool RereadsZero>
void XapiPerformanceCounter(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (g_unchecked && any360::xdk::XapiQueryPerformanceCounter(
                           g_memory, ctx.r3.u32, RereadsZero, ctx.r3.u64,
                           [] { return rex::chrono::Clock::QueryGuestTickCount(); })) [[likely]] {
      return;
    }
    original(ctx, base);
    return;
  }
  RunClockSlow(ctx, base, original, RereadsZero);
}
inline void XapiQueryPerformanceCounter(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  XapiPerformanceCounter<true>(ctx, base, original);
}
inline void XapiQueryPerformanceCounterOnce(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  XapiPerformanceCounter<false>(ctx, base, original);
}

// The C runtime's qsort: r3 the array, r4 the elements, r5 an element's bytes, r6 the comparator, which is looked up
// once a sort. Each call of it has the title's r3, r4, ctr and r1 (the function's frame, its back chain stored) and sees
// the array as the title's code would have left it; lr stays the caller's. Declines what the function refuses with
// EINVAL and an array that is not plain memory. The verify mode sorts twice, the title's code first, and compares the
// arrays: the comparator runs twice as often. Bound while its in-game check is pending: the native runs with
// any360_xdk_unchecked.
void RunQsortSlow(PPCContext& ctx, uint8_t* base, GuestFunction original);
inline bool QsortAccepts(const PPCContext& ctx) {
  constexpr uint32_t kFrame = any360::xdk::kCrtQsortFrame;
  return any360::xdk::CrtQsortAccepts(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32) && ctx.r1.u32 >= kFrame &&
         any360::xdk::IsPlainMemory(ctx.r1.u32 - kFrame, kFrame);
}
inline bool Qsort(PPCContext& ctx, uint8_t* base) {
  if (!QsortAccepts(ctx)) return false;
  const uint32_t array = ctx.r3.u32, count = ctx.r4.u32, width = ctx.r5.u32, compare = ctx.r6.u32;
  if (count < 2) return true;
  const uint64_t caller_r1 = ctx.r1.u64;
  const uint32_t frame = ctx.r1.u32 - any360::xdk::kCrtQsortFrame;
  const uint32_t back_chain = __builtin_bswap32(ctx.r1.u32);
  std::memcpy(g_memory.Host(frame), &back_chain, 4);
  ctx.r1.u64 = frame;
  const auto function = rex::runtime::ResolveIndirectFunction(compare);
  any360::xdk::CrtQsort(g_memory, array, count, width, [&](uint32_t a, uint32_t b) {
    ctx.r3.u64 = a, ctx.r4.u64 = b, ctx.ctr.u64 = compare;
    ctx.last_indirect_target = compare;
    function(ctx, base);
    return ctx.r3.s32;
  });
  ctx.r1.u64 = caller_r1;
  return true;
}
inline void CrtQsortNative(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (!g_unchecked || !Qsort(ctx, base)) original(ctx, base);
    return;
  }
  RunQsortSlow(ctx, base, original);
}

// The C runtime's helpers on a double's bits: f1 the double (r4 an exponent for the last two). The first four
// return a value in r3, the last two a double in f1. Each stores f1 at r1 + 16 as its code does. The host's
// flush-to-zero mode is left off as the function's first instruction (a store of a double) leaves it.
#define ANY360_XDK_DOUBLE_TO_R3(Name, function)                                                    \
  inline void Name(PPCContext& ctx, uint8_t* base, GuestFunction original) {                        \
    if (g_mode == Mode::kNative) [[likely]] {                                                       \
      uint64_t r3;                                                                                  \
      if (any360::xdk::Name(g_memory, ctx.r1.u32, ctx.f1.u64, r3)) [[likely]] {                     \
        ctx.fpscr.disableFlushMode();                                                               \
        ctx.r3.u64 = r3;                                                                            \
        return;                                                                                     \
      }                                                                                             \
      original(ctx, base);                                                                          \
      return;                                                                                       \
    }                                                                                               \
    SlowCall<Function::function>(ctx, base, original);                                              \
  }
ANY360_XDK_DOUBLE_TO_R3(CrtFinite, kFinite)
ANY360_XDK_DOUBLE_TO_R3(CrtIsnan, kIsnan)
ANY360_XDK_DOUBLE_TO_R3(CrtSptype, kSptype)
ANY360_XDK_DOUBLE_TO_R3(CrtGetExp, kGetExp)
#undef ANY360_XDK_DOUBLE_TO_R3
#define ANY360_XDK_DOUBLE_TO_F1(Name, function)                                                    \
  inline void Name(PPCContext& ctx, uint8_t* base, GuestFunction original) {                        \
    if (g_mode == Mode::kNative) [[likely]] {                                                       \
      uint64_t f1;                                                                                  \
      if (any360::xdk::Name(g_memory, ctx.r1.u32, ctx.f1.u64, ctx.r4.u32, f1)) [[likely]] {         \
        ctx.fpscr.disableFlushMode();                                                               \
        ctx.f1.u64 = f1;                                                                            \
        return;                                                                                     \
      }                                                                                             \
      original(ctx, base);                                                                          \
      return;                                                                                       \
    }                                                                                               \
    SlowCall<Function::function>(ctx, base, original);                                              \
  }
ANY360_XDK_DOUBLE_TO_F1(CrtSetExp, kSetExp)
ANY360_XDK_DOUBLE_TO_F1(CrtAddExp, kAddExp)
#undef ANY360_XDK_DOUBLE_TO_F1

// XAudio's mix with a volume ramp (any360/xdk/xaudio.h): r3 destination, r4 source, r5 and r6 the gains and their
// step, r7 samples. The title's registers to and from the replacement's: vectors in the guest's element order
// there, host lane 3 - i holding element i here. Only the registers the function writes are given back.
inline void ToVmx(const PPCContext& ctx, any360::xdk::VmxRegisters& x) {
  const uint64_t r[] = {0,         ctx.r1.u64, 0,          ctx.r3.u64, ctx.r4.u64,  ctx.r5.u64,
                        ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64, ctx.r11.u64};
  std::memcpy(x.gpr, r, sizeof r);
  x.gpr[31] = ctx.r31.u64;
}
inline void VectorTo(decltype(PPCContext::v0)& v, const uint32_t (&e)[4]) {
  for (int i = 0; i < 4; ++i) v.u32[3 - i] = e[i];
}
inline void FromVmx(const any360::xdk::VmxRegisters& x, PPCContext& ctx) {
  ctx.r3.u64 = x.gpr[3];
  ctx.r4.u64 = x.gpr[4];
  ctx.r5.u64 = x.gpr[5];
  ctx.r6.u64 = x.gpr[6];
  ctx.r7.u64 = x.gpr[7];
  ctx.r8.u64 = x.gpr[8];
  ctx.r9.u64 = x.gpr[9];
  ctx.r10.u64 = x.gpr[10];
  ctx.r11.u64 = x.gpr[11];
  VectorTo(ctx.v0, x.vr[0]);
  VectorTo(ctx.v10, x.vr[10]);
  VectorTo(ctx.v11, x.vr[11]);
  VectorTo(ctx.v12, x.vr[12]);
  VectorTo(ctx.v13, x.vr[13]);
}
// Form B's (any360/xdk/xaudio.h): v0, v11-v13 and v61-v63 always, v1-v10, v30, v31 after a group.
inline void FromVmxFormB(const any360::xdk::VmxRegisters& x, PPCContext& ctx, bool groups) {
  ctx.r3.u64 = x.gpr[3];
  ctx.r4.u64 = x.gpr[4];
  ctx.r5.u64 = x.gpr[5];
  ctx.r6.u64 = x.gpr[6];
  ctx.r7.u64 = x.gpr[7];
  ctx.r8.u64 = x.gpr[8];
  ctx.r9.u64 = x.gpr[9];
  ctx.r10.u64 = x.gpr[10];
  ctx.r11.u64 = x.gpr[11];
  VectorTo(ctx.v0, x.vr[0]);
  VectorTo(ctx.v11, x.vr[11]);
  VectorTo(ctx.v12, x.vr[12]);
  VectorTo(ctx.v13, x.vr[13]);
  VectorTo(ctx.v61, x.vr61[0]);
  VectorTo(ctx.v62, x.vr61[1]);
  VectorTo(ctx.v63, x.vr61[2]);
  if (!groups) return;
  VectorTo(ctx.v1, x.vr[1]);
  VectorTo(ctx.v2, x.vr[2]);
  VectorTo(ctx.v3, x.vr[3]);
  VectorTo(ctx.v4, x.vr[4]);
  VectorTo(ctx.v5, x.vr[5]);
  VectorTo(ctx.v6, x.vr[6]);
  VectorTo(ctx.v7, x.vr[7]);
  VectorTo(ctx.v8, x.vr[8]);
  VectorTo(ctx.v9, x.vr[9]);
  VectorTo(ctx.v10, x.vr[10]);
  VectorTo(ctx.v30, x.vr[30]);
  VectorTo(ctx.v31, x.vr[31]);
}
// The vectors a mix of at least one group writes besides v0 and v10-v13.
inline void GroupVectorsFromVmx(const any360::xdk::VmxRegisters& x, PPCContext& ctx) {
  VectorTo(ctx.v1, x.vr[1]);
  VectorTo(ctx.v2, x.vr[2]);
  VectorTo(ctx.v3, x.vr[3]);
  VectorTo(ctx.v4, x.vr[4]);
  VectorTo(ctx.v5, x.vr[5]);
  VectorTo(ctx.v6, x.vr[6]);
  VectorTo(ctx.v7, x.vr[7]);
  VectorTo(ctx.v8, x.vr[8]);
  VectorTo(ctx.v9, x.vr[9]);
  VectorTo(ctx.v29, x.vr[29]);
  VectorTo(ctx.v30, x.vr[30]);
  VectorTo(ctx.v31, x.vr[31]);
}
// `madd`: the build's recompiled vmaddfp (kFused in Crackdown, kSplit in the titles whose code splits it); `form` the
// registers its build leaves (XAudioMixRampForm).
inline void XAudioMixRamp(PPCContext& ctx, uint8_t* base, GuestFunction original,
                          any360::xdk::VectorMultiplyAdd madd = any360::xdk::VectorMultiplyAdd::kFused,
                          any360::xdk::XAudioMixRampForm form = any360::xdk::XAudioMixRampForm::kA) {
  if (g_mode == Mode::kNative) [[likely]] {
    any360::xdk::VmxRegisters x;
    ToVmx(ctx, x);
    const bool groups = any360::xdk::detail::MixRampGroups(uint32_t(x.gpr[7])) != 0;
    ctx.fpscr.enableFlushMode();  // as the function's first vector instruction does
    if (any360::xdk::XAudioMixRamp(g_memory, x, madd, form)) [[likely]] {
      if (form == any360::xdk::XAudioMixRampForm::kB) {
        FromVmxFormB(x, ctx, groups);
        return;
      }
      FromVmx(x, ctx);
      if (groups) GroupVectorsFromVmx(x, ctx);
      return;
    }
    original(ctx, base);
    return;
  }
  RunMixSlow(ctx, base, original, madd, form);
}

// XAudio's mix of one voice into another (any360/xdk/xaudio_mix.h): r3 the mix, r4 and r5 the voices; returns r3.
// `lock` is the build's XAudio lock, `fill_step` the address of the global its XMemSet steps its vectors by (a clear
// is the native's only where it is 16), `madd` the build's recompiled vmaddfp (kSplit where it is a multiply then an
// add: Forza Motorsport 2, Sonic the Hedgehog, Test Drive Unlimited, The Simpsons Game). The lock's four kernel calls are the title's own imports, made on the call's
// context with r1 at the function's frame; a call declined after the lock was taken gives it back and runs the
// function's own code from the start, r1, r3, r4 and r5 as they came.
struct XAudioMixImports {
  GuestFunction raise, acquire, release, lower;
};
struct XAudioMixKernel {
  PPCContext* ctx;
  uint8_t* base;
  const XAudioMixImports* imports;
  uint32_t RaiseIrqlToDpcLevel() {
    imports->raise(*ctx, base);
    return ctx->r3.u32;
  }
  void AcquireSpinLockAtRaisedIrql(uint32_t lock) {
    ctx->r3.u64 = lock;
    imports->acquire(*ctx, base);
  }
  void ReleaseSpinLockFromRaisedIrql(uint32_t lock) {
    ctx->r3.u64 = lock;
    imports->release(*ctx, base);
  }
  void LowerIrql(uint32_t irql) {
    ctx->r3.u64 = irql;
    imports->lower(*ctx, base);
  }
};
inline bool XAudioMixNative(PPCContext& ctx, uint8_t* base, uint32_t lock, uint32_t fill_step,
                            const XAudioMixImports& imports,
                            any360::xdk::VectorMultiplyAdd madd = any360::xdk::VectorMultiplyAdd::kFused) {
  any360::xdk::XAudioMixPlan plan;
  if (!any360::xdk::XAudioMixPlanned(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, lock, VectorStepIs16(fill_step),
                                     plan, madd)) {
    return false;
  }
  const uint64_t r1 = ctx.r1.u64, r3 = ctx.r3.u64, r4 = ctx.r4.u64, r5 = ctx.r5.u64;
  ctx.r1.u64 = uint32_t(ctx.r1.u32 - any360::xdk::kXAudioMixFrame);
  XAudioMixKernel kernel{&ctx, base, &imports};
  uint32_t csr = ctx.fpscr.csr, result = 0;
  const bool done = any360::xdk::XAudioMix(g_memory, plan, ctx.r13.u32, kernel, csr, result);
  ctx.fpscr.csr = csr;
  ctx.r1.u64 = r1;
  if (done) {
    ctx.r3.u64 = result;
  } else {
    ctx.r3.u64 = r3, ctx.r4.u64 = r4, ctx.r5.u64 = r5;
  }
  return done;
}
void RunXAudioMixSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t lock, uint32_t fill_step,
                      const XAudioMixImports& imports,
                      any360::xdk::VectorMultiplyAdd madd = any360::xdk::VectorMultiplyAdd::kFused);
}  // namespace any360::host::rexglue::xdk
ANY360_IMAGE_LOCAL_END
extern "C" void __imp__KeRaiseIrqlToDpcLevel(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__KeAcquireSpinLockAtRaisedIrql(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__KeReleaseSpinLockFromRaisedIrql(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__KfLowerIrql(PPCContext& ctx, uint8_t* base);

ANY360_IMAGE_LOCAL_BEGIN
namespace any360::host::rexglue::xdk {
inline constexpr XAudioMixImports kXAudioImports{&__imp__KeRaiseIrqlToDpcLevel, &__imp__KeAcquireSpinLockAtRaisedIrql,
                                                 &__imp__KeReleaseSpinLockFromRaisedIrql, &__imp__KfLowerIrql};
inline void XAudioMix(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t lock, uint32_t fill_step,
                      any360::xdk::VectorMultiplyAdd madd = any360::xdk::VectorMultiplyAdd::kFused) {
  static constexpr const XAudioMixImports& kImports = kXAudioImports;
  if (g_mode == Mode::kNative) [[likely]] {
    if (XAudioMixNative(ctx, base, lock, fill_step, kImports, madd)) [[likely]] return;
    original(ctx, base);
    return;
  }
  RunXAudioMixSlow(ctx, base, original, lock, fill_step, kImports, madd);
}

// XAudio's submit of its XMA contexts (any360/xdk/xaudio_xma.h): r3 the list; returns r3 = 0. `stack` the stack slots
// its build keeps. The XMA registers are written through the runtime's MMIO handler, as the title's stores are.
void XmaRegisterStore(uint32_t address, uint32_t value);
struct XmaRegisterStores {
  void Store32(uint32_t address, uint32_t value) { XmaRegisterStore(address, value); }
};
void RunXmaSubmitSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, any360::xdk::XAudioXmaSubmitStack stack);
inline void XAudioXmaSubmit(PPCContext& ctx, uint8_t* base, GuestFunction original,
                            any360::xdk::XAudioXmaSubmitStack stack = any360::xdk::XAudioXmaSubmitStack::kNone) {
  if (g_mode == Mode::kNative) [[likely]] {
    XmaRegisterStores stores;
    if (any360::xdk::XAudioXmaSubmit(g_memory, ctx.r3.u32, ctx.r1.u32, stack, stores)) [[likely]] {
      ctx.r3.u64 = 0;
      return;
    }
    original(ctx, base);
    return;
  }
  RunXmaSubmitSlow(ctx, base, original, stack);
}

// XAudio's process of an I3DL2 reverb effect for one frame (any360/xdk/xaudio_effect.h): r3 the effect, r4 and r5 the
// frame's input and output; `lock` the build's XAudio lock, `reverb` the reverb's frame as the title binds it
// (ANY360_XDK_BIND_XAUDIO_I3DL2). The lock's kernel calls and the reverb run on the call's context with r1 at the
// function's frame.
inline bool XAudioI3dl2ProcessNative(PPCContext& ctx, uint8_t* base, uint32_t lock, GuestFunction reverb) {
  const uint64_t r1 = ctx.r1.u64, r3 = ctx.r3.u64, r4 = ctx.r4.u64, r5 = ctx.r5.u64;
  ctx.r1.u64 = uint32_t(ctx.r1.u32 - any360::xdk::kXAudioI3dl2ProcessFrame);
  XAudioMixKernel kernel{&ctx, base, &kXAudioImports};
  uint32_t state = 0;
  if (!any360::xdk::XAudioI3dl2ProcessLocked(g_memory, uint32_t(r3), lock, ctx.r13.u32, kernel, state)) {
    ctx.r1.u64 = r1, ctx.r3.u64 = r3, ctx.r4.u64 = r4, ctx.r5.u64 = r5;
    return false;
  }
  ctx.r3.u64 = state, ctx.r4.u64 = r4, ctx.r5.u64 = r5, ctx.r6.u64 = any360::xdk::kXAudioI3dl2ProcessSamples;
  reverb(ctx, base);
  ctx.r1.u64 = r1;
  return true;
}
void RunI3dl2ProcessSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t lock, GuestFunction reverb);
// The same with the lock's kernel imports given (RunI3dl2ProcessSlow's: kXAudioImports). Verify: the lock held around
// both sides; the native's side up to the reverb's frame, the title's side whole, its call of the frame seen by the
// frame's binding: what each hands to the frame compared, the frame run once.
void RunI3dl2ProcessWithImportsSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t lock,
                                    GuestFunction reverb, const XAudioMixImports& imports);
inline void XAudioI3dl2Process(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t lock,
                               GuestFunction reverb) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (XAudioI3dl2ProcessNative(ctx, base, lock, reverb)) [[likely]] return;
    original(ctx, base);
    return;
  }
  RunI3dl2ProcessSlow(ctx, base, original, lock, reverb);
}

// The D3D runtime's upload of the shader constants a mask marks as changed (any360/xdk/d3d.h): r3 the device,
// r4 the mask, r5 the first bit's register index, r6 the constants; `cursor_offset` is where the runtime's device
// keeps its command buffer's write pointer (the buffer's end next to it). Leaves r4 and r5 as the function does;
// a run without room in the buffer is the function's own code (it calls the runtime to make room).
inline void D3dDirtyConstants(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t cursor_offset) {
  d3d::SawDevice(ctx, base, ctx.r3.u32);
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t index = ctx.r5.u64, cursor = 0;
    // With any360_d3d_records, Any360's register records (the PM4 form when they would not fit).
    if ((d3d_draw::DrawRecords() &&
         any360::xdk::D3dDirtyConstantsRecords(g_memory, ctx.r3.u32, cursor_offset, ctx.r4.u64, index, ctx.r6.u32, cursor)) ||
        any360::xdk::D3dDirtyConstants(g_memory, ctx.r3.u32, cursor_offset, ctx.r4.u64, index, ctx.r6.u32, cursor))
        [[likely]] {
      ctx.r4.u64 = cursor;
      ctx.r5.u64 = index;
      return;
    }
    original(ctx, base);
    return;
  }
  RunConstantsSlow(ctx, base, original, cursor_offset, false);
}
// The same upload for constants of 4 bytes a bit (any360/xdk/d3d.h, D3dDirtyWords).
inline void D3dDirtyWords(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t cursor_offset) {
  d3d::SawDevice(ctx, base, ctx.r3.u32);
  if (g_mode == Mode::kNative) [[likely]] {
    uint64_t index = ctx.r5.u64, cursor = 0;
    if ((d3d_draw::DrawRecords() &&
         any360::xdk::D3dDirtyWordsRecords(g_memory, ctx.r3.u32, cursor_offset, ctx.r4.u64, index, ctx.r6.u32, cursor)) ||
        any360::xdk::D3dDirtyWords(g_memory, ctx.r3.u32, cursor_offset, ctx.r4.u64, index, ctx.r6.u32, cursor)) [[likely]] {
      ctx.r4.u64 = cursor;
      ctx.r5.u64 = index;
      return;
    }
    original(ctx, base);
    return;
  }
  RunConstantsSlow(ctx, base, original, cursor_offset, true);
}

// The D3D runtime's copy of a title's shader constants into the device (any360/xdk/d3d.h): r3 the device, r4 the
// first register, r5 the constants, r6 how many, r7 the dirty bits; r3 left as it came.
inline void D3dSetShaderConstants(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  d3d::SawDevice(ctx, base, ctx.r3.u32);  // the D3D self-test, when asked, starts here
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::D3dSetShaderConstants(g_memory, ctx.r3.u64, ctx.r4.u64, ctx.r5.u32, ctx.r6.u32, ctx.r7.u64,
                                           ctx.r1.u32)) [[likely]] {
      return;
    }
    original(ctx, base);
    return;
  }
  RunSetConstantsSlow(ctx, base, original);
}

// XAudio's fill of a block's buffer with its value (any360/xdk/xaudio.h): r3 the block; `floats` the build's size
// (eight times its rounds). Leaves f0 the value as a double, as the function's lfs does (flush mode off first).
inline void XAudioFill(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t floats) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint32_t bits;
    if (any360::xdk::XAudioFill(g_memory, ctx.r3.u32, floats, bits)) [[likely]] {
      ctx.fpscr.disableFlushMode();
      ctx.f0.f64 = double(std::bit_cast<float>(bits));
      return;
    }
    original(ctx, base);
    return;
  }
  RunFillSlow(ctx, base, original, floats);
}

// What the register save of a function that keeps r`first`-r31 leaves below r1 (the CRT's __savegprlr_<first>): the
// registers as doublewords from r1 - 8 * (33 - first), the return address (mflr r12) as a word at r1 - 8. A
// replacement that does the whole function writes it as the function would; r12 is left the return address, as its
// restore leaves it. The caller has checked that [r1 - 8 * (33 - first), r1) is plain memory.
inline void SaveGprLr(PPCContext& ctx, uint32_t first) {
  const uint32_t r1 = ctx.r1.u32;
  const uint64_t gpr[10] = {ctx.r22.u64, ctx.r23.u64, ctx.r24.u64, ctx.r25.u64, ctx.r26.u64,
                            ctx.r27.u64, ctx.r28.u64, ctx.r29.u64, ctx.r30.u64, ctx.r31.u64};
  any360::xdk::detail::StoreGprSave(g_memory, r1, gpr, first, uint32_t(ctx.lr));
  ctx.r12.u64 = uint32_t(ctx.lr);
}
inline void SaveGprLr22(PPCContext& ctx) { SaveGprLr(ctx, 22); }
// The same for a function that keeps r16-r31 or r17-r31 (`first` 16 to 22).
inline void SaveGprLr16(PPCContext& ctx, uint32_t first) {
  const uint64_t gpr[6] = {ctx.r16.u64, ctx.r17.u64, ctx.r18.u64, ctx.r19.u64, ctx.r20.u64, ctx.r21.u64};
  uint8_t* const frame = g_memory.Host(ctx.r1.u32 - 8 * (33 - first));
  for (uint32_t n = first; n < 22; ++n) {
    any360::xdk::detail::Store64(frame + 8 * (n - first), any360::xdk::detail::ByteSwap64(gpr[n - 16]));
  }
  SaveGprLr(ctx, 22);
}

// The LZMA SDK's LzmaDec_DecodeReal (any360/xdk/lzma.h): r3 the decoder, r4 the dictionary limit; r3 back 0 or 1.
// Saves r14-r31 and the return address below r1 and r4 in the caller's parameter area, as the function does; what it
// keeps below those registers is not written. A call declined is the function's own code.
inline bool LzmaDecodeRealCall(PPCContext& ctx) {
  const uint32_t r1 = ctx.r1.u32, limit = ctx.r4.u32;
  uint64_t r3 = 0;
  if (!any360::xdk::IsPlainMemory(r1 - 152, 184) ||
      any360::xdk::LzmaDecodeReal(g_memory, {ctx.r3.u32, limit}, r3) != any360::xdk::LzmaOutcome::kDone) {
    return false;
  }
  const uint64_t gpr[8] = {ctx.r14.u64, ctx.r15.u64, ctx.r16.u64, ctx.r17.u64,
                           ctx.r18.u64, ctx.r19.u64, ctx.r20.u64, ctx.r21.u64};
  uint8_t* const frame = g_memory.Host(r1 - 152);
  for (uint32_t n = 0; n < 8; ++n) any360::xdk::detail::Store64(frame + 8 * n, any360::xdk::detail::ByteSwap64(gpr[n]));
  SaveGprLr(ctx, 22);
  any360::xdk::detail::GuestStore32(g_memory, r1 + 28, limit);
  ctx.r3.u64 = r3;
  return true;
}
void RunLzmaDecodeSlow(PPCContext& ctx, uint8_t* base, GuestFunction original);
inline void LzmaSdkDecodeReal(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (!LzmaDecodeRealCall(ctx)) [[unlikely]] original(ctx, base);
    return;
  }
  RunLzmaDecodeSlow(ctx, base, original);
}

// The C runtime's functions bound while their in-game check is pending (any360_xdk_unchecked, off by default: their
// own code runs). The verify and bench modes run them whatever the setting says. Resolved with the mode.
extern bool g_unchecked;
// Where a strtol or _strtoi64 entry finds the core's arguments: a register (3-10) or, for -1, the constant. The core,
// strtol and atoi (and their 64-bit twins) are each bound with their own build; `save_first` is the first register
// the core's __savegprlr_N keeps, below its 160-byte frame.
struct CrtParseBuild {
  uint32_t locale_pointer;
  bool wide64;
  int8_t string_register, end_register, base_register, flags_register;
  uint32_t base, flags;
  uint32_t save_first;
};
// The slow modes (verify, bench, unchecked off, any360_xdk_skip) of the functions below; `build` the binding's
// parameter (CrtCtypeBuild, CrtParseBuild) or null.
void RunCrtSlow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original, const void* build);
// RunCrtSlow out of line with the handlers' own arguments (SlowCall's).
template <Function F>
[[gnu::noinline, gnu::cold]] void CrtSlowCall(PPCContext& ctx, uint8_t* base, GuestFunction original, const void* build) {
  RunCrtSlow(F, ctx, base, original, build);
}

// Each does the whole call on the title's registers and leaves what the function's own code leaves (the frame it
// builds below r1, r12 the return address where it saves lr), or returns false before writing anything.
namespace crt {
// floor and ceil: f1 to f1, the host's flush-to-zero mode off as the function's first instruction leaves it.
inline bool Floor(PPCContext& ctx) {
  ctx.fpscr.disableFlushMode();
  ctx.f1.u64 = any360::xdk::CrtFloor(ctx.f1.u64);
  return true;
}
inline bool Ceil(PPCContext& ctx) {
  ctx.fpscr.disableFlushMode();
  ctx.f1.u64 = any360::xdk::CrtCeil(ctx.f1.u64);
  return true;
}
// The unsigned 64-bit to double helper: r3 in, the bits in f1, at r1 - 8 and in r3; r5 the shift's complement.
inline bool Uint64ToDouble(PPCContext& ctx, uint8_t* base) {
  uint64_t f1, r5;
  const any360::xdk::Memory memory{base, g_memory.physical_offset};
  if (!any360::xdk::CrtUint64ToDouble(memory, ctx.r1.u32, ctx.r3.u64, f1, r5)) return false;
  ctx.r5.u64 = r5;
  ctx.r3.u64 = f1;
  ctx.fpscr.disableFlushMode();
  ctx.f1.u64 = f1;
  return true;
}
inline bool Uint64ToDouble(PPCContext& ctx) { return Uint64ToDouble(ctx, g_memory.base); }
// _wcsicmp: r3 and r4; lr at r1 - 8 and its 96-byte frame's back chain.
inline bool Wcsicmp(PPCContext& ctx) {
  const uint32_t r1 = ctx.r1.u32;
  uint64_t r3;
  if (r1 < 96 || !any360::xdk::IsPlainMemory(r1 - 96, 96) || !any360::xdk::CrtWcsicmp(g_memory, ctx.r3.u32, ctx.r4.u32, r3)) {
    return false;
  }
  any360::xdk::detail::GuestStore32(g_memory, r1 - 8, uint32_t(ctx.lr));
  any360::xdk::detail::GuestStore32(g_memory, r1 - 96, r1);
  ctx.r12.u64 = uint32_t(ctx.lr);
  ctx.r3.u64 = r3;
  return true;
}
// memcpy_s (r3 destination, r4 its size, r5 source, r6 count): r29-r31 and lr saved, its 112-byte frame, memcpy's
// save of the destination below that frame.
inline bool MemcpyS(PPCContext& ctx) {
  const uint32_t r1 = ctx.r1.u32;
  if (r1 < 120 || !any360::xdk::IsPlainMemory(r1 - 120, 120)) return false;
  const bool copies = ctx.r6.u32 != 0;
  if (copies && (!ctx.r3.u32 || !ctx.r5.u32 || ctx.r4.u32 < ctx.r6.u32 ||
                 !any360::xdk::CrtMemcpyAccepts(ctx.r3.u32, ctx.r5.u32, ctx.r6.u32))) {
    return false;
  }
  SaveGprLr(ctx, 29);
  any360::xdk::detail::GuestStore32(g_memory, r1 - 112, r1);
  uint64_t r3 = 0;
  any360::xdk::CrtMemcpyS(g_memory, ctx.r3.u64, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, r1, r3);
  ctx.r3.u64 = r3;
  return true;
}
// memmove_s: the same arguments; lr at r1 - 8, r31 at r1 - 16, its 96-byte frame, memmove's own writes below it.
inline bool MemmoveS(PPCContext& ctx) {
  const uint32_t r1 = ctx.r1.u32;
  if (r1 < 104 || !any360::xdk::IsPlainMemory(r1 - 104, 104)) return false;
  if (ctx.r6.u32 && (!ctx.r3.u32 || !ctx.r5.u32 || ctx.r4.u32 < ctx.r6.u32 ||
                     !any360::xdk::CrtMemmoveAccepts(ctx.r3.u32, ctx.r5.u32, ctx.r6.u32))) {
    return false;
  }
  any360::xdk::detail::GuestStore32(g_memory, r1 - 8, uint32_t(ctx.lr));
  any360::xdk::detail::Store64(g_memory.Host(r1 - 16), any360::xdk::detail::ByteSwap64(ctx.r31.u64));
  any360::xdk::detail::GuestStore32(g_memory, r1 - 96, r1);
  ctx.r12.u64 = uint32_t(ctx.lr);
  uint64_t r3 = 0;
  any360::xdk::CrtMemmoveS(g_memory, ctx.r3.u64, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, r1, r3);
  ctx.r3.u64 = r3;
  return true;
}
// isdigit, isalpha, isspace...: r3 the character.
inline bool Ctype(PPCContext& ctx, uint8_t* base, const any360::xdk::CrtCtypeBuild& build) {
  uint64_t r3;
  const any360::xdk::Memory memory{base, g_memory.physical_offset};
  if (!any360::xdk::CrtCtype(memory, build, ctx.r3.u32, r3)) return false;
  ctx.r3.u64 = r3;
  return true;
}
inline bool Ctype(PPCContext& ctx, const any360::xdk::CrtCtypeBuild& build) { return Ctype(ctx, g_memory.base, build); }
inline uint32_t ParseArgument(const PPCContext& ctx, int8_t reg, uint32_t constant) {
  switch (reg) {
    case 3: return ctx.r3.u32;
    case 4: return ctx.r4.u32;
    case 5: return ctx.r5.u32;
    case 6: return ctx.r6.u32;
    case 7: return ctx.r7.u32;
    case 8: return ctx.r8.u32;
    case 9: return ctx.r9.u32;
    case 10: return ctx.r10.u32;
    default: return constant;
  }
}
// strtol, _strtoi64 and the entries that end in them: the core's frame (the registers from save_first, lr, the back
// chain 160 bytes down), the end pointer, r3.
inline bool Parse(PPCContext& ctx, const CrtParseBuild& build) {
  const uint32_t r1 = ctx.r1.u32;
  const uint32_t string = ParseArgument(ctx, build.string_register, 0);
  const uint32_t end = ParseArgument(ctx, build.end_register, 0);
  const uint32_t number_base = ParseArgument(ctx, build.base_register, build.base);
  const uint32_t flags = ParseArgument(ctx, build.flags_register, build.flags);
  uint64_t r3;
  const bool taken = build.wide64 ? any360::xdk::CrtStrtoi64(g_memory, build.locale_pointer, string, end, number_base, flags, r1, r3)
                                  : any360::xdk::CrtStrtol(g_memory, build.locale_pointer, string, end, number_base, flags, r1, r3);
  if (!taken) return false;
  SaveGprLr(ctx, build.save_first);
  any360::xdk::detail::GuestStore32(g_memory, r1 - 160, r1);
  ctx.r3.u64 = r3;
  return true;
}
// strlen (the build that reads words), wcschr, wcsstr: r3 (and r4) in, r3 out.
inline bool StrlenWords(PPCContext& ctx) {
  uint64_t r3;
  if (!any360::xdk::CrtStrlen(g_memory, ctx.r3.u32, r3)) return false;
  ctx.r3.u64 = r3;
  return true;
}
inline bool Wcschr(PPCContext& ctx) {
  uint64_t r3;
  if (!any360::xdk::CrtWcschr(g_memory, ctx.r3.u64, ctx.r4.u32, r3)) return false;
  ctx.r3.u64 = r3;
  return true;
}
inline bool Wcsstr(PPCContext& ctx) {
  uint64_t r3;
  if (!any360::xdk::CrtWcsstr(g_memory, ctx.r3.u64, ctx.r4.u32, r3)) return false;
  ctx.r3.u64 = r3;
  return true;
}
// The asin / acos core: f1 and r4 (0 asin, 1 acos) in, f1 out.
inline bool AsinAcos(PPCContext& ctx, const any360::xdk::CrtAsinBuild& build) {
  double result;
  ctx.fpscr.disableFlushMode();
  if (!any360::xdk::CrtAsinAcos(g_memory, build, ctx.f1.f64, ctx.r4.u32, result)) return false;
  ctx.f1.f64 = result;
  return true;
}
// exp (the build of 55 instructions): f1 in, f1 out, a double left at r1 - 16.
inline bool Exp(PPCContext& ctx, const any360::xdk::CrtExpBuild& build) {
  double result;
  ctx.fpscr.disableFlushMode();
  if (!any360::xdk::CrtExp(g_memory, build, ctx.r1.u32, ctx.f1.f64, result)) return false;
  ctx.f1.f64 = result;
  return true;
}
// Whether each takes a call, with nothing written (the verify and bench modes ask before either side runs).
inline bool Takes(Function function, const PPCContext& ctx, const void* build) {
  const uint32_t r1 = ctx.r1.u32;
  uint64_t r3;
  switch (function) {
    case Function::kFloor:
    case Function::kCeil: return true;
    case Function::kUint64ToDouble: return r1 >= 8 && any360::xdk::IsPlainMemory(r1 - 8, 8);
    case Function::kWcsicmp:
      return r1 >= 96 && any360::xdk::IsPlainMemory(r1 - 96, 96) &&
             any360::xdk::CrtWcsicmp(g_memory, ctx.r3.u32, ctx.r4.u32, r3);
    case Function::kMemcpyS:
      return r1 >= 120 && any360::xdk::IsPlainMemory(r1 - 120, 120) &&
             (!ctx.r6.u32 || (ctx.r3.u32 && ctx.r5.u32 && ctx.r4.u32 >= ctx.r6.u32 &&
                              any360::xdk::CrtMemcpyAccepts(ctx.r3.u32, ctx.r5.u32, ctx.r6.u32)));
    case Function::kMemmoveS:
      return r1 >= 104 && any360::xdk::IsPlainMemory(r1 - 104, 104) &&
             (!ctx.r6.u32 || (ctx.r3.u32 && ctx.r5.u32 && ctx.r4.u32 >= ctx.r6.u32 &&
                              any360::xdk::CrtMemmoveAccepts(ctx.r3.u32, ctx.r5.u32, ctx.r6.u32)));
    case Function::kCtype:
      return any360::xdk::CrtCtype(g_memory, *static_cast<const any360::xdk::CrtCtypeBuild*>(build), ctx.r3.u32, r3);
    case Function::kStrlenWords: return any360::xdk::CrtStrlen(g_memory, ctx.r3.u32, r3);
    case Function::kWcschr: return any360::xdk::CrtWcschr(g_memory, ctx.r3.u64, ctx.r4.u32, r3);
    case Function::kWcsstr: return any360::xdk::CrtWcsstr(g_memory, ctx.r3.u64, ctx.r4.u32, r3);
    case Function::kAsinAcos: {
      double result;
      return any360::xdk::CrtAsinAcos(g_memory, *static_cast<const any360::xdk::CrtAsinBuild*>(build), ctx.f1.f64,
                                      ctx.r4.u32, result);
    }
    case Function::kExp: {
      const auto& b = *static_cast<const any360::xdk::CrtExpBuild*>(build);
      return !std::isnan(ctx.f1.f64) && r1 >= 16 && any360::xdk::IsPlainMemory(r1 - 16, 8) &&
             any360::xdk::IsPlainMemory(b.table, 112);
    }
    default: {
      const auto& b = *static_cast<const CrtParseBuild*>(build);
      any360::xdk::detail::ParsedNumber parsed;
      const uint32_t string = ParseArgument(ctx, b.string_register, 0), end = ParseArgument(ctx, b.end_register, 0);
      const uint32_t number_base = ParseArgument(ctx, b.base_register, b.base);
      const uint32_t flags = ParseArgument(ctx, b.flags_register, b.flags);
      return b.wide64 ? any360::xdk::CrtParseNumberPlan<uint64_t>(g_memory, b.locale_pointer, string, end, number_base, flags, r1, parsed)
                      : any360::xdk::CrtParseNumberPlan<uint32_t>(g_memory, b.locale_pointer, string, end, number_base, flags, r1, parsed);
    }
  }
}
}  // namespace crt

#define ANY360_XDK_CRT_HANDLER(Name, function, step, checked)                           \
  inline void Name(PPCContext& ctx, uint8_t* base, GuestFunction original) {             \
    if (g_mode == Mode::kNative) [[likely]] {                                            \
      if ((checked || g_unchecked) && step(ctx)) [[likely]] return;                      \
      original(ctx, base);                                                               \
      return;                                                                            \
    }                                                                                    \
    CrtSlowCall<Function::function>(ctx, base, original, nullptr);                       \
  }
ANY360_XDK_CRT_HANDLER(CrtFloorNative, kFloor, crt::Floor, true)
ANY360_XDK_CRT_HANDLER(CrtCeilNative, kCeil, crt::Ceil, true)
ANY360_XDK_CRT_HANDLER(CrtUint64ToDoubleNative, kUint64ToDouble, crt::Uint64ToDouble, true)
ANY360_XDK_CRT_HANDLER(CrtWcsicmpNative, kWcsicmp, crt::Wcsicmp, true)
ANY360_XDK_CRT_HANDLER(CrtWcsicmpUncheckedNative, kWcsicmp, crt::Wcsicmp, false)
ANY360_XDK_CRT_HANDLER(CrtMemcpySNative, kMemcpyS, crt::MemcpyS, true)
ANY360_XDK_CRT_HANDLER(CrtMemmoveSNative, kMemmoveS, crt::MemmoveS, true)
ANY360_XDK_CRT_HANDLER(CrtStrlenWordsNative, kStrlenWords, crt::StrlenWords, true)
ANY360_XDK_CRT_HANDLER(CrtWcschrNative, kWcschr, crt::Wcschr, true)
ANY360_XDK_CRT_HANDLER(CrtWcsstrNative, kWcsstr, crt::Wcsstr, true)
#undef ANY360_XDK_CRT_HANDLER
#define ANY360_XDK_CRT_BUILD_HANDLER(Name, function, Build, step, checked)               \
  inline void Name(PPCContext& ctx, uint8_t* base, GuestFunction original, const Build* build) { \
    if (g_mode == Mode::kNative) [[likely]] {                                            \
      if ((checked || g_unchecked) && step) [[likely]] return;                           \
      original(ctx, base);                                                               \
      return;                                                                            \
    }                                                                                    \
    CrtSlowCall<Function::function>(ctx, base, original, build);                         \
  }
ANY360_XDK_CRT_BUILD_HANDLER(CrtAsinAcosNative, kAsinAcos, any360::xdk::CrtAsinBuild, crt::AsinAcos(ctx, *build), true)
ANY360_XDK_CRT_BUILD_HANDLER(CrtAsinAcosMergedNative, kAsinAcos, any360::xdk::CrtAsinBuild, crt::AsinAcos(ctx, *build),
                             false)
ANY360_XDK_CRT_BUILD_HANDLER(CrtExpNative, kExp, any360::xdk::CrtExpBuild, crt::Exp(ctx, *build), true)
ANY360_XDK_CRT_BUILD_HANDLER(CrtCtypeNative, kCtype, any360::xdk::CrtCtypeBuild, crt::Ctype(ctx, base, *build), true)
inline void CrtParseNative(PPCContext& ctx, uint8_t* base, GuestFunction original, const CrtParseBuild* build) {
  if (g_mode == Mode::kNative) [[likely]] {
    if ((!build->wide64 || g_unchecked) && crt::Parse(ctx, *build)) [[likely]] return;
    original(ctx, base);
    return;
  }
  RunCrtSlow(build->wide64 ? Function::kStrtoi64 : Function::kStrtol, ctx, base, original, build);
}

// libpng 1.0.5's png_read_filter_row (any360/xdk/libpng.h): r3 png_ptr, r4 row_info, r5 row, r6 prev_row, r7 the
// filter. Leaves what the function leaves below r1: r29-r31 and the return address saved, and its 112-byte frame's
// back chain (stwu r1,-112(r1): the caller's r1 at r1 - 112). Declined (a bad filter, the function warns): its own code.
inline void PngReadFilterRow(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (any360::xdk::IsPlainMemory(ctx.r1.u32 - 112, 112) &&
        any360::xdk::PngReadFilterRow(g_memory, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32)) [[likely]] {
      SaveGprLr(ctx, 29);
      any360::xdk::detail::GuestStore32(g_memory, ctx.r1.u32 - 112, ctx.r1.u32);
      return;
    }
    original(ctx, base);
    return;
  }
  RunPngFilterRowSlow(ctx, base, original);
}

// zlib 1.1.4's inflate_fast (any360/xdk/zlib.h): r3 bl, r4 bd, r5 tl, r6 td, r7 the blocks state, r8 the stream;
// returns r3 (0, 1). A call handed back mid-way (an invalid code) goes on in the function's own code from the state
// the native one left; one declined is the function's own code from the start.
inline void ZlibInflateFast(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (g_mode == Mode::kNative) [[likely]] {
    uint32_t result = 0;
    const any360::xdk::InflateFastCall call{ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
    if (any360::xdk::IsPlainMemory(ctx.r1.u32 - 88, 88) &&
        any360::xdk::InflateFast(g_memory, call, result) == any360::xdk::InflateOutcome::kDone) [[likely]] {
      SaveGprLr22(ctx);
      ctx.r3.u64 = result;
      return;
    }
    original(ctx, base);  // declined, or handed back: the function goes on from the state left
    return;
  }
  RunInflateFastSlow(ctx, base, original);
}

// zlib 1.2.3's inflate_fast (any360/xdk/zlib_123.h): r3 the stream, r4 the avail_out inflate() was entered with;
// returns nothing. `build` says what the title's build has of its own (its messages, the registers it keeps, its table
// entries). A call declined is the function's own code from the start.
inline bool InflateFast123Call(PPCContext& ctx, const any360::xdk::InflateFast123Build& build) {
  if (!any360::xdk::InflateFast123(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r1.u32, build)) return false;
  SaveGprLr16(ctx, build.save_first);
  return true;
}
inline void ZlibInflateFast123(PPCContext& ctx, uint8_t* base, GuestFunction original,
                               const any360::xdk::InflateFast123Build& build) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (!InflateFast123Call(ctx, build)) [[unlikely]] original(ctx, base);
    return;
  }
  RunInflateFast123Slow(ctx, base, original, build);
}

// The C runtime's sin, cos and asin (any360/xdk/crt_math.h): f1 the argument and the result; sin and cos leave the
// words the function stores below r1. `build` says where the title's build keeps its coefficients. The host's
// flush-to-zero mode is turned off first, as the function's first instruction does (and stays off, as after it).
inline void CrtSin(PPCContext& ctx, uint8_t* base, GuestFunction original, const any360::xdk::CrtTrigBuild& build) {
  ctx.fpscr.disableFlushMode();
  if (g_mode == Mode::kNative) [[likely]] {
    double result;
    const any360::xdk::CrtTrigSaved saved{ctx.f30.u64, ctx.f31.u64};  // what a build that saves them stores
    if (any360::xdk::CrtSin(g_memory, build, ctx.r1.u32, ctx.f1.f64, result, &saved)) [[likely]] {
      ctx.f1.f64 = result;
      return;
    }
    original(ctx, base);
    return;
  }
  RunCrtMathSlow(Function::kSin, ctx, base, original, build, {});
}
inline void CrtCos(PPCContext& ctx, uint8_t* base, GuestFunction original, const any360::xdk::CrtTrigBuild& build) {
  ctx.fpscr.disableFlushMode();
  if (g_mode == Mode::kNative) [[likely]] {
    double result;
    const any360::xdk::CrtTrigSaved saved{ctx.f30.u64, ctx.f31.u64};  // what a build that saves them stores
    if (any360::xdk::CrtCos(g_memory, build, ctx.r1.u32, ctx.f1.f64, result, &saved)) [[likely]] {
      ctx.f1.f64 = result;
      return;
    }
    original(ctx, base);
    return;
  }
  RunCrtMathSlow(Function::kCos, ctx, base, original, build, {});
}
inline void CrtAsin(PPCContext& ctx, uint8_t* base, GuestFunction original, const any360::xdk::CrtAsinBuild& build) {
  ctx.fpscr.disableFlushMode();
  if (g_mode == Mode::kNative) [[likely]] {
    double result;
    if (any360::xdk::CrtAsin(g_memory, build, ctx.f1.f64, result)) [[likely]] {
      ctx.f1.f64 = result;
      return;
    }
    original(ctx, base);
    return;
  }
  RunCrtMathSlow(Function::kAsin, ctx, base, original, {}, build);
}
// atan2 (f1 = y, f2 = x) and pow (f1 = x, f2 = y): f1 the result; both leave their two arguments in the caller's
// parameter words (r1 + 16 and r1 + 24), as the functions store them.
inline void CrtAtan2(PPCContext& ctx, uint8_t* base, GuestFunction original, const any360::xdk::CrtAtan2Build& build) {
  ctx.fpscr.disableFlushMode();
  if (g_mode == Mode::kNative) [[likely]] {
    double result;
    if (any360::xdk::CrtAtan2(g_memory, build, ctx.r1.u32, ctx.f1.f64, ctx.f2.f64, result)) [[likely]] {
      ctx.f1.f64 = result;
      return;
    }
    original(ctx, base);
    return;
  }
  RunCrtMath2Slow(Function::kAtan2, ctx, base, original, build, {});
}
inline void CrtPow(PPCContext& ctx, uint8_t* base, GuestFunction original, const any360::xdk::CrtPowBuild& build) {
  ctx.fpscr.disableFlushMode();
  if (g_mode == Mode::kNative) [[likely]] {
    double result;
    if (any360::xdk::CrtPow(g_memory, build, ctx.r1.u32, ctx.f1.f64, ctx.f2.f64, result)) [[likely]] {
      ctx.f1.f64 = result;
      return;
    }
    original(ctx, base);
    return;
  }
  RunCrtMath2Slow(Function::kPow, ctx, base, original, {}, build);
}
// pow as tools/xdk_crt.py binds it: the build given by address (ANY360_XDK_BIND_WITH).
inline void CrtPowNative(PPCContext& ctx, uint8_t* base, GuestFunction original, const any360::xdk::CrtPowBuild* build) {
  CrtPow(ctx, base, original, *build);
}

// The D3D runtime's GPU wait step (any360/xdk/d3d.h): r3 the wait's state; returns nonzero while the wait goes on.
// Its own code runs; then, while the graphics are bound to Any360 and any360_d3d_wait_sleep is on, the thread sleeps
// until the GPU's progress count moves (or any360_d3d_wait_longest_us passes) instead of going straight back to its
// caller's look. Not bound: the step is the function's own code alone (the runtime's GPU has its own progress). In a
// D3D self-test's call the wait ends at its first step (d3d_wait_watch.h).
struct D3dWaitSettings {
  bool sleeps = false;
  uint32_t longest_us = 0;
};
const D3dWaitSettings& D3dWait();
// Steps run, slept, and slept to their time-out: counted, logged every few seconds.
void CountD3dWait(bool slept, bool moved);
// A step of a wait that goes on: whether it is to say the wait is over (d3d_wait_watch.h).
bool D3dEndsWait();
inline void D3dGpuWaitStep(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  original(ctx, base);
  if (!ctx.r3.u32) return;
  if (D3dEndsWait()) {
    ctx.r3.u64 = 0;
    return;
  }
  const D3dWaitSettings& settings = D3dWait();
  if (!settings.sleeps || !GraphicsBound()) {
    CountD3dWait(false, false);
    return;
  }
  struct Gpu {
    uint64_t Progress() { return GpuProgress(); }
    void WaitProgress(uint64_t seen, std::chrono::microseconds longest) { WaitGpuProgress(seen, uint32_t(longest.count())); }
  } gpu;
  static thread_local any360::xdk::D3dGpuWait wait;
  const bool moved = wait.Sleep(gpu, std::chrono::microseconds(settings.longest_us));
  CountD3dWait(true, moved);
}

// The D3D runtime's state setters (any360/xdk/d3d_state.h), one kind each: r3 the device. `Kind` has Native (the
// replacement on the registers), Writes (the device bytes, sources and stack it may write) and kFunction. The
// device's layout (g_d3d_layout): the title's runtime's, set by the title before its first D3D call (SetD3dLayout;
// titles/<title>/d3d_layout.json, tools/d3d_layout_map.py); the default is the runtime Crackdown links.
// g_d3d_ring_extent: its D3dRingExtent, g_d3d_lock_extent: its D3dLockExtent, and g_end_vertices: its EndVertices plan, kept with it.
alignas(64) inline constinit any360::xdk::D3dLayout g_d3d_layout_set{};
inline constexpr const any360::xdk::D3dLayout& g_d3d_layout = g_d3d_layout_set;
inline uint32_t g_d3d_ring_extent = any360::xdk::D3dRingExtent(any360::xdk::D3dLayout{});
inline uint32_t g_d3d_lock_extent = any360::xdk::D3dLockExtent(any360::xdk::D3dLayout{});
inline any360::xdk::D3dEndVerticesPlan g_end_vertices = any360::xdk::EndVerticesPlan(any360::xdk::D3dLayout{});
// Each bound setter's plan (any360::xdk::detail::SetterPlan) for g_d3d_layout: declined until the setter's entry is made,
// at the image's static initialization, made again by SetD3dLayout; constant once the title runs.
struct SetterEntry {
  void (*plan)(const any360::xdk::D3dLayout&);
  SetterEntry* next;
};
inline constinit SetterEntry* g_setter_entries = nullptr;
template <class Needs>
inline constinit any360::xdk::detail::SetterPlan g_setter_plan{};
template <class Needs>
struct SetterRegistration {
  SetterEntry entry;
  SetterRegistration() : entry{[](const any360::xdk::D3dLayout& l) { g_setter_plan<Needs> = Needs::Plan(l); }, g_setter_entries} {
    g_setter_entries = &entry;
    entry.plan(g_d3d_layout);
  }
};
template <class Needs>
inline SetterRegistration<Needs> g_setter_registration;
struct SetterPlans {
  template <class Needs>
  [[gnu::always_inline]] static const any360::xdk::detail::SetterPlan& Of(const any360::xdk::D3dLayout&) {
    static_cast<void>(&g_setter_registration<Needs>);
    return g_setter_plan<Needs>;
  }
};
// The layout as given, with everything kept for it. Only before the title's threads run.
inline void UseD3dLayout(const any360::xdk::D3dLayout& layout) {
  g_d3d_layout_set = layout;
  g_d3d_ring_extent = any360::xdk::D3dRingExtent(g_d3d_layout);
  g_d3d_lock_extent = any360::xdk::D3dLockExtent(g_d3d_layout);
  g_end_vertices = any360::xdk::EndVerticesPlan(g_d3d_layout);
  for (const SetterEntry* e = g_setter_entries; e; e = e->next) e->plan(g_d3d_layout);
}
// A layout made before D3dLayout held the dirty groups (a title's old d3d_layout.h) says nothing of them, nor of the
// fields added since: TakeD3dLayout leaves unread its device size and every value it has as the reference (one the header
// gives or one it lacks: the same here), so that the natives on the device run the title's own code, and calls this,
// which logs it once for the process with the command that makes the header again (Counters::old_layouts). One made
// before it held the flag bytes' bits (no kD3dVariantBits) keeps its fields, and those bits are unread.
void OldD3dLayout();
// How the title's DrawVerticesUP ends: its d3d_layout.h's, the reference's without one.
namespace d3d_state {
inline constinit any360::xdk::D3dDrawUp g_draw_up_form = any360::xdk::kD3dReferenceDrawUp;
// The pair its runtime takes room through, for the self-test's inputs; none without its header.
inline constinit any360::xdk::D3dAllocator g_allocator{};
}
// DrawVerticesUP bound and its form unread: logged once for the process.
void DrawUpFormUnread();
// The same without the two functions of the title it calls (g_begin_vertices, g_vertex_copy).
void DrawUpUnset();
inline void TakeD3dLayout(const any360::xdk::D3dLayout& layout) {
  if (layout.variant != 0 && !(layout.variant & any360::xdk::kD3dVariantBits)) {
    any360::xdk::D3dLayout unread = layout;
    for (const auto bits : any360::xdk::kD3dFlagBits) unread.*bits = any360::xdk::kD3dUnread;
    unread.variant |= any360::xdk::kD3dVariantBits | any360::xdk::kD3dVariantBitsMoved;
    UseD3dLayout(unread);
    return OldD3dLayout();
  }
  if (layout.variant != 0 || std::memcmp(&layout, &any360::xdk::kD3dReferenceLayout, sizeof layout) == 0) {
    return UseD3dLayout(layout);
  }
  using Words = std::array<uint32_t, sizeof layout / sizeof(uint32_t)>;
  Words words = std::bit_cast<Words>(layout);
  constexpr Words kReference = std::bit_cast<Words>(any360::xdk::kD3dReferenceLayout);
  for (size_t i = 0; i < words.size(); ++i) {
    if (words[i] == kReference[i]) words[i] = any360::xdk::kD3dUnread;
  }
  any360::xdk::D3dLayout old = std::bit_cast<any360::xdk::D3dLayout>(words);
  old.variant = any360::xdk::kD3dVariantFields | any360::xdk::kD3dVariantDirty | any360::xdk::kD3dVariantBits |
                any360::xdk::kD3dVariantBitsMoved;
  old.device_bytes = any360::xdk::kD3dUnread;
  UseD3dLayout(old);
  OldD3dLayout();
}
// The title's layout, from its d3d_layout.h. One made for another version of D3dLayout builds, with a warning at the
// title's call: TakeD3dLayout leaves unread what it does not say.
inline void SetD3dLayout(const any360::xdk::D3dTitleLayout<any360::xdk::kD3dLayoutVersion>& layout) {
  TakeD3dLayout(layout);
  d3d_state::g_draw_up_form = layout.draw_up;
  d3d_state::g_allocator = layout.allocator;
}
[[deprecated(
    "this title's d3d_layout.h is old: D3D natives are off and the title's own code runs in their place (correct, slower). "
    "Let the build make it: any360_d3d_layout(<target> <title> <generated folder>) in the title's CMakeLists.txt and this "
    "file removed. Or by hand, in the Any360 checkout: python -I tools/d3d_layout_header.py <title> --out <title repository>/src/d3d_layout.h")]]
inline void SetD3dLayout(const any360::xdk::D3dLayout& layout) {
  TakeD3dLayout(layout);
  const bool reference = std::memcmp(&layout, &any360::xdk::kD3dReferenceLayout, sizeof(any360::xdk::D3dLayout)) == 0;
  d3d_state::g_draw_up_form = reference ? any360::xdk::kD3dReferenceDrawUp : any360::xdk::D3dDrawUp{};
  d3d_state::g_allocator = {};
}
// A kind whose function returns nothing (its r3 left as its code last used it) says so with kVoid.
template <class Kind>
constexpr bool KeepsR3() {
  if constexpr (requires { Kind::kVoid; }) return !Kind::kVoid;
  return true;
}
// A kind that is not bound says so with kTitleCode: the title's own code runs, in every mode.
template <class Kind>
constexpr bool RunsTitleCode() {
  if constexpr (requires { Kind::kTitleCode; }) return Kind::kTitleCode;
  return false;
}
template <class Kind>
[[gnu::always_inline]] inline void D3dState(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if constexpr (RunsTitleCode<Kind>()) {
    return original(ctx, base);
  }
  if (g_mode == Mode::kNative) [[likely]] {
    if (Kind::Native(g_memory, ctx)) [[likely]] return;
    original(ctx, base);
    return;
  }
  RunD3dStateSlow(Kind::kFunction, ctx, base, original, &Kind::Native, &Kind::Writes, KeepsR3<Kind>());
}
// EndVertices (any360/xdk/d3d_buffer.h): r3 the device; the title's end-of-vertices function `tail` called after it
// where the runtime's code calls it (with r3 the device).
inline void D3dEndVertices(PPCContext& ctx, uint8_t* base, GuestFunction original, GuestFunction tail) {
  d3d::SawDevice(ctx, base, ctx.r3.u32);
  if (g_mode == Mode::kNative && g_memory.base == base) [[likely]] {
    const int done = any360::xdk::D3dEndVertices(g_memory, g_end_vertices, ctx.r3.u32);
    if (done == any360::xdk::kEndVerticesDoneTail) return tail(ctx, base);
    if (done == any360::xdk::kEndVerticesDone) [[likely]] return;
  }
  original(ctx, base);
}
namespace d3d_state {
inline void AddRange(std::vector<any360::xdk::Range>& w, uint32_t at, uint32_t size) { w.push_back({at, size}); }
// The device's dirty words: +16 to +55, where every runtime read so far keeps them (with its busy bits and the command
// cursor between them, the rendering thread's as well), all of them whatever the setter marks, so that the title's own
// code marking another word than the native is seen; and the layout's word of `bits` when it is elsewhere.
inline void AddDirty(std::vector<any360::xdk::Range>& w, uint32_t device, const any360::xdk::D3dDirty& bits) {
  constexpr uint32_t kFirst = 16, kBytes = 40;
  AddRange(w, device + kFirst, kBytes);
  for (uint32_t g = 0; g < any360::xdk::kD3dDirtyGroupCount; ++g) {
    if (!bits.In(g)) continue;
    const uint32_t at = any360::xdk::detail::DirtyWordOf(g_d3d_layout, g);
    if (at < kFirst || at >= kFirst + kBytes) AddRange(w, device + at, 8);
  }
}
// The blend setters: the blend word and flags, the render targets' words, the dirty bits.
inline bool BlendWrites(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
  const any360::xdk::D3dLayout& l = g_d3d_layout;
  const uint32_t device = ctx.r3.u32;
  if (!any360::xdk::D3dBlendAccepts(l, device)) return false;
  AddRange(w, device + l.blend_control, 4);
  AddRange(w, device + l.blend_flags, 4);
  for (uint32_t t : l.target_blend) AddRange(w, device + t, 4);
  AddDirty(w, device, any360::xdk::kD3dBlendDirty);
  return true;
}
template <any360::xdk::D3dBlendField kField>
struct BlendField {
  static constexpr Function kFunction = Function::kD3dBlend;
  [[gnu::always_inline]] static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetBlendField<SetterPlans>(m, g_d3d_layout, ctx.r3.u32, kField, ctx.r4.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) { return BlendWrites(ctx, w); }
};
struct BlendEnable {
  static constexpr Function kFunction = Function::kD3dBlend;
  [[gnu::always_inline]] static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetBlendEnable<SetterPlans>(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) { return BlendWrites(ctx, w); }
};
struct SeparateAlphaBlend {
  static constexpr Function kFunction = Function::kD3dBlend;
  [[gnu::always_inline]] static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetSeparateAlphaBlend<SetterPlans>(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) { return BlendWrites(ctx, w); }
};
// r4 the first register, r5 the source, r6 the count.
template <bool kPixel>
struct BoolConstants {
  static constexpr Function kFunction = Function::kD3dBoolConstants;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetBoolConstants(m, g_d3d_layout, ctx.r3.u32, kPixel, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    any360::xdk::Range words;
    if (!any360::xdk::D3dBoolConstantsAccepts(g_d3d_layout, ctx.r3.u32, kPixel, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                              words))
      return false;
    w.push_back(words);
    AddDirty(w, ctx.r3.u32, any360::xdk::kD3dConstantsDirty);
    return true;
  }
};
template <bool kPixel>
struct IntConstants {
  static constexpr Function kFunction = Function::kD3dIntConstants;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetIntConstants(m, g_d3d_layout, ctx.r3.u32, kPixel, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    any360::xdk::Range words;
    if (!any360::xdk::D3dIntConstantsAccepts(g_d3d_layout, ctx.r3.u32, kPixel, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                             words))
      return false;
    w.push_back(words);
    AddDirty(w, ctx.r3.u32, any360::xdk::kD3dConstantsDirty);
    return true;
  }
};
// SetPixelShaderConstantF: r4 the first register, r5 the constants, r6 how many, r7 the dirty bits.
struct PixelConstants {
  static constexpr Function kFunction = Function::kD3dPixelConstants;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetPixelShaderConstants(m, g_d3d_layout, ctx.r3.u64, ctx.r4.u64, ctx.r5.u32, ctx.r6.u32,
                                                   ctx.r7.u64, ctx.r1.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    any360::xdk::Range constants;
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    if (!any360::xdk::detail::LayoutHas(l, {}, l.float_constant_base[1], l.float_dirty[1]) ||
        !any360::xdk::D3dSetShaderConstantsAccepts(ctx.r3.u64, ctx.r4.u64, ctx.r5.u32, ctx.r6.u32, ctx.r1.u32,
                                                   constants, l.float_constant_base[1], l.float_dirty[1]))
      return false;
    w.push_back(constants);
    AddRange(w, ctx.r3.u32 + l.float_dirty[1], 8);
    AddRange(w, ctx.r1.u32 + 48, 8);
    return true;
  }
};
// The resource binders: what they may write, from the same plan as the replacement's.
inline bool BinderWrites(const PPCContext& ctx, std::vector<any360::xdk::Range>& w, uint32_t slot, uint32_t stack_word,
                         const any360::xdk::D3dDirty& dirty) {
  const any360::xdk::D3dLayout& l = g_d3d_layout;
  const uint32_t device = ctx.r3.u32;
  if (!any360::xdk::detail::LayoutHas(l, dirty, slot, l.resource_fence, l.resource_busy_mask, l.release_cursor, l.release_end))
    return false;
  const uint8_t* d = g_memory.Host(device);
  any360::xdk::detail::Release r;
  if (!any360::xdk::detail::PlanRelease(g_memory, l, d, device, any360::xdk::detail::At32(d + slot), stack_word, r))
    return false;
  AddRange(w, device + slot, 4);
  AddDirty(w, device, dirty);
  AddRange(w, stack_word, 8);
  if (r.kind == any360::xdk::detail::Release::kFence) AddRange(w, r.old + 8, 4);
  if (r.kind == any360::xdk::detail::Release::kRecord) AddRange(w, r.record, 8), AddRange(w, device + l.release_cursor, 4);
  return true;
}
// SetRenderState_ViewportEnable: r4 the value.
struct ViewportEnable {
  static constexpr Function kFunction = Function::kD3dRenderState;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetViewportEnable(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dViewportEnableDirty, l.vte_control, l.clip_control) ||
        !any360::xdk::detail::DeviceAccepts(l, device))
      return false;
    AddRange(w, device + l.vte_control, 4);
    AddRange(w, device + l.clip_control, 4);
    AddDirty(w, device, any360::xdk::kD3dViewportEnableDirty);
    return true;
  }
};
// SetRenderState_DepthBias: r4 the bias's float bits, kept at the caller's r1 + 28; the host's denormal flush turned
// off first, as the runtime's code does (its lfs).
struct DepthBias {
  static constexpr Function kFunction = Function::kD3dRenderState;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    ctx.fpscr.disableFlushMode();
    return any360::xdk::D3dSetDepthBias(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, ctx.r1.u32 + 28);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dDepthBiasDirty, l.poly_offset, l.mode_control, l.zero_float) ||
        !any360::xdk::detail::DeviceAccepts(l, device) || !any360::xdk::IsPlainMemory(ctx.r1.u32 + 28, 4))
      return false;
    AddRange(w, ctx.r1.u32 + 28, 4);
    AddRange(w, device + l.poly_offset + 4, 4);
    AddRange(w, device + l.poly_offset + 12, 4);
    AddRange(w, device + l.mode_control, 4);
    AddDirty(w, device, any360::xdk::kD3dDepthBiasDirty);
    return true;
  }
};
// The runtime's function SetRenderTarget and SetDepthStencilSurface call (the title sets it): r3 the device, r4 a
// surface: the viewport and scissor set to the surface, their packets written (Crackdown sub_826AF2D8).
inline GuestFunction g_surface_viewport = nullptr;
// That function as the setters' bl runs it: r1 their frame (112 bytes), r3 the device, r4 the surface.
struct SurfaceViewport {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t device;
  void operator()(uint32_t surface) const {
    const uint64_t r1 = ctx.r1.u64;
    ctx.r1.u64 = r1 - 112;
    ctx.r3.u64 = device;
    ctx.r4.u64 = surface;
    g_surface_viewport(ctx, base);
    ctx.r1.u64 = r1;
  }
};
// What the two setters write: their device fields, the viewport function's (the surface's word and sample count, the
// window scissor, the viewport's scale, the viewport and scissor as set, the command buffer's cursor) and, for a render
// target, the surface's word 28. Only those: the device's other fields are other threads' too (put back when verified,
// their writes would be lost). The function's packets go past the cursor (the same on both sides when verified).
// Declined when the layout has not read one of them, or when the function could make room for its packets on the way
// (one header and a packet a tile, 8 words each, past its end): run twice when verified, that would send twice.
inline bool SurfaceWrites(const PPCContext& ctx, const any360::xdk::D3dDirty& dirty, uint32_t surface,
                          std::vector<any360::xdk::Range>& w) {
  const any360::xdk::D3dLayout& l = g_d3d_layout;
  const uint32_t device = ctx.r3.u32;
  if (!g_surface_viewport || !any360::xdk::detail::SurfaceSetterAccepts(l, dirty, device, surface) ||
      !any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dSurfaceInfoDirty, l.tile_count, l.surface_info, l.window_scissor,
                                      l.viewport_scale, l.sample_control, l.viewport_set, l.scissor_set, l.command_cursor,
                                      l.command_end, l.color_mask, l.depth_control, l.depth_word, l.depth_flags))
    return false;
  const any360::xdk::Memory& m = g_memory;
  const uint32_t cursor = any360::xdk::detail::Get32(m, device + l.command_cursor);
  const uint32_t end = any360::xdk::detail::Get32(m, device + l.command_end);
  const uint32_t tiles = any360::xdk::detail::Get32(m, device + l.tile_count);
  if (tiles > 64 || cursor > end || end - cursor < 4 * 8 * (tiles + 4)) return false;
  AddRange(w, device + l.surface_info, 4);
  AddRange(w, device + l.window_scissor, 8);
  AddRange(w, device + l.viewport_scale, 24);
  AddRange(w, device + l.sample_control, 4);
  AddRange(w, device + l.viewport_set, 28);
  AddRange(w, device + l.scissor_set, 16);
  AddRange(w, device + l.command_cursor, 4);
  AddDirty(w, device, {.state = dirty.state | any360::xdk::kD3dSurfaceInfoDirty.state | any360::xdk::kD3dViewportDirty.state,
                       .constant = any360::xdk::kD3dSurfaceInfoDirty.constant});
  AddRange(w, device + l.surfaces, 20);
  AddRange(w, device + l.color_info, 20);
  AddRange(w, device + l.color_mask, 4);
  AddRange(w, device + l.depth_control, 4);
  AddRange(w, device + l.depth_word, 4);
  AddRange(w, device + l.tiling_flags, 1);
  AddRange(w, device + l.depth_flags, 1);
  return true;
}
// SetRenderTarget: r4 the target (0-3), r5 the surface.
struct SetRenderTarget {
  static constexpr Function kFunction = Function::kD3dSurfaces;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    if (!g_surface_viewport) return false;
    const uint32_t device = ctx.r3.u32;
    return any360::xdk::D3dSetRenderTarget(m, g_d3d_layout, device, ctx.r4.u32, ctx.r5.u32,
                                           SurfaceViewport{ctx, m.base, device});
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    if (ctx.r4.u32 > 3 || !SurfaceWrites(ctx, any360::xdk::kD3dRenderTargetDirty, ctx.r5.u32, w)) return false;
    if (ctx.r5.u32) AddRange(w, ctx.r5.u32 + 28, 4);
    return true;
  }
};
// SetDepthStencilSurface: r4 the surface.
struct SetDepthStencilSurface {
  static constexpr Function kFunction = Function::kD3dSurfaces;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    if (!g_surface_viewport) return false;
    const uint32_t device = ctx.r3.u32;
    return any360::xdk::D3dSetDepthStencilSurface(m, g_d3d_layout, device, ctx.r4.u32,
                                                  SurfaceViewport{ctx, m.base, device});
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    return SurfaceWrites(ctx, any360::xdk::kD3dDepthSurfaceDirty, ctx.r4.u32, w);
  }
};
// The viewport and scissor (any360/xdk/d3d_state.h): the scissor (Crackdown sub_826B1B60), the viewport on its floats
// (sub_826AF650), SetViewport (sub_826B1C60), a surface's viewport (sub_826AF2D8). Their packets through the window
// scissor's packets function (sub_826AF370, the title sets it: its bound replacement or its own code runs there).
inline GuestFunction g_scissor_packets = nullptr;
// That function as their bl runs it: r1 below the callers' frames (`frames` bytes), r3 the device, r4-r7 the rect.
struct ScissorPacketsCall {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t device, frames;
  void operator()(uint32_t left, uint32_t top, uint32_t right, uint32_t bottom) const {
    const uint64_t r1 = ctx.r1.u64;
    ctx.r1.u64 = r1 - frames;
    ctx.r3.u64 = device, ctx.r4.u64 = left, ctx.r5.u64 = top, ctx.r6.u64 = right, ctx.r7.u64 = bottom;
    g_scissor_packets(ctx, base);
    ctx.r1.u64 = r1;
  }
};
// The frames below each entry when the packets function runs: the scissor's 112 bytes, the viewport function's 176,
// SetViewport's 128 (a surface's viewport branches to SetViewport: none of its own).
inline constexpr uint32_t kScissorFrames = 112, kViewportFloatsFrames = 176 + 112, kViewportFrames = 128 + 176 + 112;
// What they write: the scissor as set, the window scissor's mirror, the command buffer's cursor and the packets after it
// (their records form, the larger: compared on both sides). Declined when the packets could make room (their PM4 form
// past the buffer's end: the runtime's function would then make room, twice when verified).
inline bool ScissorWrites(uint32_t device, std::vector<any360::xdk::Range>& w) {
  const any360::xdk::D3dLayout& l = g_d3d_layout;
  const any360::xdk::Memory& m = g_memory;
  uint32_t words = 0;
  if (!g_scissor_packets || !any360::xdk::D3dWindowScissorFits(m, l, device, false, words)) return false;
  const uint32_t cursor = any360::xdk::detail::Get32(m, device + l.command_cursor);
  const uint32_t bytes = 4 * any360::xdk::D3dWindowScissorWords(m, l, device, true);
  if (!any360::xdk::IsPlainMemory(cursor + 4, bytes) || !any360::xdk::detail::Disjoint(cursor + 4, bytes, device, l.device_bytes))
    return false;
  AddRange(w, cursor + 4, bytes);
  AddRange(w, device + l.command_cursor, 4);
  AddRange(w, device + l.scissor_set, 16);
  AddRange(w, device + l.window_scissor, 8);
  return true;
}
// The viewport function's: the scissor's, the viewport as set, its scale and offset, the state's dirty bits.
inline bool ViewportWrites(uint32_t device, std::vector<any360::xdk::Range>& w) {
  const any360::xdk::D3dLayout& l = g_d3d_layout;
  if (!any360::xdk::detail::ViewportAccepts(g_memory, l, device) || !ScissorWrites(device, w)) return false;
  AddRange(w, device + l.viewport_set, 28);
  AddRange(w, device + l.viewport_scale, 24);
  AddDirty(w, device, any360::xdk::kD3dViewportDirty);
  return true;
}
// The scissor: r4 the rect.
struct ApplyScissor {
  static constexpr Function kFunction = Function::kD3dViewport;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    if (!g_scissor_packets) return false;
    const uint32_t device = ctx.r3.u32;
    return any360::xdk::D3dApplyScissor(m, g_d3d_layout, device, ctx.r4.u32,
                                        ScissorPacketsCall{ctx, m.base, device, kScissorFrames});
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    return any360::xdk::IsPlainMemory(ctx.r4.u32, 16) && ScissorWrites(ctx.r3.u32, w);
  }
};
// The viewport function: f1-f6 x, y, width, height, min z, max z.
struct ViewportFloats {
  static constexpr Function kFunction = Function::kD3dViewport;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    if (!g_scissor_packets) return false;
    ctx.fpscr.disableFlushMode();
    const uint32_t device = ctx.r3.u32;
    return any360::xdk::D3dSetViewportFloats(m, g_d3d_layout, device, ctx.f1.f64, ctx.f2.f64, ctx.f3.f64, ctx.f4.f64,
                                             ctx.f5.f64, ctx.f6.f64,
                                             ScissorPacketsCall{ctx, m.base, device, kViewportFloatsFrames});
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) { return ViewportWrites(ctx.r3.u32, w); }
};
// SetViewport: r4 the D3DVIEWPORT9.
struct Viewport {
  static constexpr Function kFunction = Function::kD3dViewport;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    if (!g_scissor_packets) return false;
    ctx.fpscr.disableFlushMode();
    const uint32_t device = ctx.r3.u32;
    return any360::xdk::D3dSetViewport(m, g_d3d_layout, device, ctx.r4.u32,
                                       ScissorPacketsCall{ctx, m.base, device, kViewportFrames});
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    return any360::xdk::IsPlainMemory(ctx.r4.u32, 24) && ViewportWrites(ctx.r3.u32, w);
  }
};
// A surface's viewport: r4 the surface.
struct ViewportOfSurface {
  static constexpr Function kFunction = Function::kD3dViewport;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    if (!g_scissor_packets) return false;
    ctx.fpscr.disableFlushMode();
    const uint32_t device = ctx.r3.u32;
    return any360::xdk::D3dViewportOfSurface(m, g_d3d_layout, device, ctx.r4.u32,
                                             ScissorPacketsCall{ctx, m.base, device, kViewportFrames});
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dSurfaceInfoDirty, l.surface_scissor, l.surface_viewport,
                                        l.sample_control, l.surface_info) ||
        !any360::xdk::IsPlainMemory(ctx.r4.u32 + 24, 4) || !any360::xdk::IsPlainMemory(l.surface_scissor, 16) ||
        !any360::xdk::IsPlainMemory(l.surface_viewport, 24) ||
        !any360::xdk::detail::Disjoint(l.surface_scissor, 16, device, l.device_bytes) ||
        !any360::xdk::detail::Disjoint(l.surface_viewport, 24, device, l.device_bytes) || !ViewportWrites(device, w))
      return false;
    AddRange(w, device + l.surface_info, 4);
    AddRange(w, device + l.sample_control, 4);
    AddDirty(w, device, any360::xdk::kD3dSurfaceInfoDirty);
    return true;
  }
};
// IDirect3DQuery9::GetData: r3 the query, r4 the data, r5 its size -> r3 S_OK or S_FALSE. Its kick is the runtime's
// make_room (`g_make_room`, the title's) on the query's device, from GetData's frame (208 bytes).
inline GuestFunction g_make_room = nullptr;
inline constexpr uint32_t kGetDataFrame = 208;
struct MakeRoomCall {
  PPCContext& ctx;
  uint8_t* base;
  uint32_t query;
  void operator()() const {
    const uint64_t r1 = ctx.r1.u64;
    ctx.r1.u64 = r1 - kGetDataFrame;
    ctx.r3.u64 = any360::xdk::detail::Get32(g_memory, query + g_d3d_layout.query_device);
    g_make_room(ctx, base);
    ctx.r1.u64 = r1;
  }
};
struct QueryGetData {
  static constexpr Function kFunction = Function::kD3dQuery;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    if (!g_make_room) return false;
    const uint32_t query = ctx.r3.u32;
    uint32_t result;
    if (!any360::xdk::D3dQueryGetData(m, g_d3d_layout, query, ctx.r4.u32, ctx.r5.u32, result,
                                      MakeRoomCall{ctx, m.base, query}))
      return false;
    ctx.r3.u64 = result;
    return true;
  }
  // The data's bytes. Declined when the call would kick the command buffer (twice when verified).
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    uint32_t written;
    bool kicks;
    if (!g_make_room ||
        !any360::xdk::D3dQueryGetDataPlan(g_memory, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, written, kicks) ||
        kicks)
      return false;
    if (written) AddRange(w, ctx.r4.u32, written);
    return true;
  }
};
// The command buffer's small writers (any360/xdk/d3d_buffer.h), r3 the device: RingAlloc (r4 dwords -> r3 the
// cursor; reads only), BeginVizQuery (r4 the id, r5 its flag), EndVizQuery (r4 bit 0: abandoned) and
// GpuBeginShaderConstantF4 (r4 pixel, r5 the first register, r6 and r7 where the two addresses go, r8 the count -> r3
// 0). Each declines where the runtime makes room first.
struct Reserve {
  static constexpr Function kFunction = Function::kD3dCommandBuffer;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    uint32_t cursor;
    if (!any360::xdk::D3dReserve(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, cursor)) return false;
    ctx.r3.u64 = cursor;
    return true;
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>&) {
    uint32_t cursor;
    return any360::xdk::D3dReserve(g_memory, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, cursor);
  }
};
inline bool VizWrites(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
  const any360::xdk::D3dLayout& l = g_d3d_layout;
  const uint32_t device = ctx.r3.u32;
  uint32_t cursor;
  if (!any360::xdk::detail::VizFields(g_memory, l, device, cursor, any360::xdk::detail::VizDirtyOf(l))) return false;
  AddRange(w, device + l.viz_ids, 256), AddRange(w, device + l.viz_depth, 1), AddRange(w, device + l.viz_used, 8);
  AddRange(w, device + l.viz_control, 4), AddDirty(w, device, any360::xdk::kD3dVizDirty);
  AddRange(w, device + l.command_cursor, 4), AddRange(w, cursor + 4, 16);
  return true;
}
struct BeginVizQuery {
  static constexpr Function kFunction = Function::kD3dCommandBuffer;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dBeginVizQuery(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u64, ctx.r5.u64);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) { return VizWrites(ctx, w); }
};
struct EndVizQuery {
  static constexpr Function kFunction = Function::kD3dCommandBuffer;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dEndVizQuery(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u64);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) { return VizWrites(ctx, w); }
};
struct GpuBeginShaderConstantF4 {
  static constexpr Function kFunction = Function::kD3dCommandBuffer;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    if (!any360::xdk::D3dGpuBeginShaderConstantF4(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u64, ctx.r5.u64, ctx.r6.u32,
                                                   ctx.r7.u32, ctx.r8.u64))
      return false;
    ctx.r3.u64 = 0;
    return true;
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32, pixel = int32_t(ctx.r4.u32) != 0;
    uint32_t cursor;
    if (!any360::xdk::D3dReserve(g_memory, l, device, uint32_t(ctx.r8.u32) * 4 + 4, cursor)) return false;
    AddRange(w, device + l.float_dirty[pixel], 8), AddRange(w, cursor + 4, 28);
    AddRange(w, ctx.r6.u32, 4), AddRange(w, ctx.r7.u32, 4), AddRange(w, device + l.command_cursor, 4);
    return true;
  }
};
// D3DResource_GetType: r3 the resource -> r3 its type (any360/xdk/d3d.h). Reads only.
struct ResourceType {
  static constexpr Function kFunction = Function::kD3dResourceType;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    uint32_t type;
    if (!any360::xdk::D3dResourceType(m, ctx.r3.u32, type)) return false;
    ctx.r3.u64 = type;
    return true;
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>&) {
    uint32_t type;
    return any360::xdk::D3dResourceType(g_memory, ctx.r3.u32, type);
  }
};
// The block of a GPU texture format: r3 the format, its width to *r4 and then its height to *r5 (r3 kept).
struct FormatBlock {
  static constexpr Function kFunction = Function::kD3dFormatBlock;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    const uint32_t width_at = ctx.r4.u32, height_at = ctx.r5.u32;
    if (!any360::xdk::IsPlainMemory(width_at, 4) || !any360::xdk::IsPlainMemory(height_at, 4)) return false;
    uint32_t width, height;
    any360::xdk::D3dFormatBlock(ctx.r3.u32, width, height);
    any360::xdk::detail::Set32(m.Host(width_at), width);
    any360::xdk::detail::Set32(m.Host(height_at), height);
    return true;
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    if (!any360::xdk::IsPlainMemory(ctx.r4.u32, 4) || !any360::xdk::IsPlainMemory(ctx.r5.u32, 4)) return false;
    AddRange(w, ctx.r4.u32, 4), AddRange(w, ctx.r5.u32, 4);
    return true;
  }
};
// A texture's sizes from its fetch constant: r3 the texture, to *r4, *r5, *r6 (r3 kept).
struct TextureDimensions {
  static constexpr Function kFunction = Function::kD3dTextureSize;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dTextureDimensions(m, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    if (!any360::xdk::IsPlainMemory(ctx.r3.u32 + 36, 16)) return false;
    for (const uint32_t at : {ctx.r4.u32, ctx.r5.u32, ctx.r6.u32}) {
      if (!any360::xdk::IsPlainMemory(at, 4)) return false;
      AddRange(w, at, 4);
    }
    return true;
  }
};
// A texture level's bytes: r3, r4, r5 its width, height and depth words (aligned in place), r6 bits, r7 the format, r8
// the dimension, r9 the fixed pitch -> r3 the bytes. A title binds the one of its own code's form (TextureLevelBytes or
// TextureLevelBytes32, the older runtimes'): its build stops on the other (tools/d3d_level_bytes.py).
template <any360::xdk::D3dLevelRows kRows>
struct TextureLevelBytesOf {
  static constexpr Function kFunction = Function::kD3dTextureSize;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    uint64_t bytes;
    if (!any360::xdk::D3dTextureLevelBytes<kRows>(m, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                                  ctx.r8.u32, ctx.r9.u32, bytes))
      return false;
    ctx.r3.u64 = bytes;
    return true;
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    for (const uint32_t at : {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32}) {
      if (!any360::xdk::IsPlainMemory(at, 4)) return false;
      AddRange(w, at, 4);
    }
    // The runtime traps on a block of 0 bytes without the fixed pitch: declined.
    uint32_t block_w, block_h;
    any360::xdk::D3dFormatBlock(ctx.r7.u32, block_w, block_h);
    return ctx.r9.u32 || ((block_w * block_h * ctx.r6.u32) >> 3) != 0;
  }
};
struct TextureLevelBytes : TextureLevelBytesOf<any360::xdk::D3dLevelRows::kByKind> {};
struct TextureLevelBytes32 : TextureLevelBytesOf<any360::xdk::D3dLevelRows::kAlways32> {};
// DrawPrimitiveUP's body (Crackdown sub_826B9688): r3 the device, r4 the primitive type, r5 the vertex count, r6 the
// vertices, r7 the stride -> r3 the block (0: none). BeginVertices (the title's entry, `g_begin_vertices`: its hooks
// and bindings run) from its 128-byte frame with r6 the stride; when it gives a block, the vertices copied into it
// (count x stride bytes, 32 bits) by the CRT's memcpy, here natively, by the title's (`g_vertex_copy`) when the copy
// is one the native declines; then EndVertices: the cursor (command_cursor) moved past the draw (begin_end).
// Then the title's own end (D3dDrawUp, g_draw_up_form); one that was not read declines every call.
// Declined when verified or timed: BeginVertices makes room in the command buffer (the draw would be sent twice).
inline GuestFunction g_begin_vertices = nullptr, g_vertex_copy = nullptr;
inline constexpr uint32_t kDrawUpFrame = 128;
inline constexpr uint8_t kDrawUpNoTail = 0x80;  // rlwinm. r10,r10,0,0,24
struct DrawVerticesUp {
  static constexpr Function kFunction = Function::kD3dDrawUp;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32, vertices = ctx.r6.u32;
    using any360::xdk::D3dDrawUpEnd;
    const any360::xdk::D3dDrawUp form = g_draw_up_form;
    if (form.end == D3dDrawUpEnd::kUnread) [[unlikely]] {
      DrawUpFormUnread();
      return false;
    }
    if (!g_begin_vertices || !g_vertex_copy) [[unlikely]] {
      DrawUpUnset();
      return false;
    }
    if (form.flags == any360::xdk::kD3dUnread ||
        !any360::xdk::detail::LayoutHas(l, {}, l.command_cursor, l.begin_end) ||
        !any360::xdk::IsPlainMemory(device + form.flags, 1) ||
        !any360::xdk::IsPlainMemory(device + l.command_cursor, 4) ||
        !any360::xdk::IsPlainMemory(device + l.begin_end, 4))
      return false;
    const uint32_t bytes = ctx.r5.u32 * ctx.r7.u32;  // mullw r5,r30,r29
    const uint64_t r1 = ctx.r1.u64, device_r3 = ctx.r3.u64;
    ctx.r1.u64 = r1 - kDrawUpFrame;
    ctx.r6.u64 = ctx.r7.u64;  // mr r6,r29: the stride
    g_begin_vertices(ctx, m.base);
    if (const uint64_t block = ctx.r3.u64; uint32_t(block)) {
      if (!any360::xdk::CrtMemcpy(m, block, vertices, bytes, ctx.r1.u32)) {
        ctx.r4.u64 = vertices, ctx.r5.u64 = bytes;
        g_vertex_copy(ctx, m.base);
      }
      uint8_t* d = m.Host(device);
      const bool ends = form.end == D3dDrawUpEnd::kTail && !(d[form.flags] & kDrawUpNoTail);
      any360::xdk::detail::Set32(d + l.command_cursor, any360::xdk::detail::At32(d + l.begin_end));
      if (ends) {
        ctx.r3.u64 = device_r3;
        if (form.tail) form.tail(ctx, m.base);
      }
    }
    ctx.r1.u64 = r1;
    return true;
  }
  static bool Writes(const PPCContext&, std::vector<any360::xdk::Range>&) { return false; }
};
// The render and sampler state fields (any360/xdk/d3d_state.h, d3d_fields): r3 the device; a setter's r4 the value
// (a stage's: r4 the stage, r5 the value), a getter's r3 the value back. The getters are not bound (kTitleCode).
template <const any360::xdk::D3dField& F>
struct Field {
  static constexpr Function kFunction = Function::kD3dField;
  static constexpr bool kTitleCode = F.Reads();
  [[gnu::always_inline]] static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    if constexpr (F.Reads()) {
      uint64_t value;
      if (!any360::xdk::D3dGetField<F>(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u64, value)) return false;
      ctx.r3.u64 = value;
      return true;
    } else {
      return any360::xdk::D3dSetField<F, SetterPlans>(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u64, ctx.r5.u64);
    }
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    using Op = any360::xdk::D3dField::Op;
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32;
    if (!any360::xdk::detail::LayoutHas(l, F.Dirty(), l.*F.field) || !any360::xdk::detail::DeviceAccepts(l, device) || (F.Staged() && ctx.r4.u64 >= 32)) {
      return false;
    }
    if constexpr (F.op == Op::kSet) {
      AddRange(w, device + l.*F.field + F.offset, 4), AddDirty(w, device, F.Dirty());
    } else if constexpr (F.op == Op::kSetByte) {
      AddRange(w, device + l.*F.field + F.offset, 1), AddDirty(w, device, F.Dirty());
    } else if constexpr (F.op == Op::kStageSet || F.op == Op::kStageBorder) {
      AddRange(w, device + l.*F.field + 24 * ctx.r4.u32 + F.offset, 4), AddDirty(w, device, F.Dirty());
    }
    return true;
  }
};
// The render state fields' setters (any360/xdk/d3d_state.h): r4 the value; each writes its fields and the state's
// dirty bits, and declines when the layout leaves one of its fields unknown (0xFFFFFFFF).
struct DeviceField {
  uint32_t any360::xdk::D3dLayout::*field;
  uint32_t size;
};
template <bool (*kSet)(const any360::xdk::Memory&, const any360::xdk::D3dLayout&, uint32_t, uint32_t),
          any360::xdk::D3dDirty kDirty, DeviceField... kFields>
struct RenderStateField {
  static constexpr Function kFunction = Function::kD3dRenderState;
  [[gnu::always_inline]] static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return kSet(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32;
    if (!any360::xdk::detail::LayoutHas(l, kDirty, l.*(kFields.field)...) ||
        !any360::xdk::detail::DeviceAccepts(l, device)) return false;
    (AddRange(w, device + l.*(kFields.field), kFields.size), ...);
    AddDirty(w, device, kDirty);
    return true;
  }
};
using D3dLayout_ = any360::xdk::D3dLayout;
using CullMode = RenderStateField<any360::xdk::D3dSetCullMode<SetterPlans>, any360::xdk::kD3dCullModeDirty, DeviceField{&D3dLayout_::mode_control, 4}>;
using AlphaTestEnable = RenderStateField<any360::xdk::D3dSetAlphaTestEnable<SetterPlans>, any360::xdk::kD3dAlphaTestDirty, DeviceField{&D3dLayout_::color_control, 4}>;
using AlphaFunc = RenderStateField<any360::xdk::D3dSetAlphaFunc<SetterPlans>, any360::xdk::kD3dAlphaFuncDirty, DeviceField{&D3dLayout_::color_control, 4}>;
using ZEnable = RenderStateField<any360::xdk::D3dSetZEnable<SetterPlans>, any360::xdk::kD3dZEnableDirty, DeviceField{&D3dLayout_::depth_enable_set, 4},
                                 DeviceField{&D3dLayout_::depth_control, 4}>;
using ZWriteEnable = RenderStateField<any360::xdk::D3dSetZWriteEnable<SetterPlans>, any360::xdk::kD3dZWriteDirty, DeviceField{&D3dLayout_::depth_control, 4}>;
using ClipPlaneEnable = RenderStateField<any360::xdk::D3dSetClipPlaneEnable<SetterPlans>, any360::xdk::kD3dClipPlaneEnableDirty, DeviceField{&D3dLayout_::clip_plane_flag, 4},
                                         DeviceField{&D3dLayout_::clip_control, 4}>;
using SetIndices = RenderStateField<any360::xdk::D3dSetIndices<SetterPlans>, any360::xdk::kD3dIndicesDirty, DeviceField{&D3dLayout_::index_buffer, 4}>;
// SetRenderState_BlendFactor: r4 the color; the host's denormal flush turned off first, as the runtime's code does.
// (Its doubles through the stack below r1 are its own scratch, not written here.)
struct BlendFactor {
  static constexpr Function kFunction = Function::kD3dRenderState;
  [[gnu::always_inline]] static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    ctx.fpscr.disableFlushMode();
    return any360::xdk::D3dSetBlendFactor<SetterPlans>(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dBlendFactorDirty, l.blend_byte_scale, l.blend_color) ||
        !any360::xdk::detail::DeviceAccepts(l, device) || !any360::xdk::IsPlainMemory(l.blend_byte_scale, 4)) return false;
    AddRange(w, device + l.blend_color, 16);
    AddDirty(w, device, any360::xdk::kD3dBlendFactorDirty);
    return true;
  }
};
// SetRenderState_SlopeScaleDepthBias: r4 the scale's float bits, kept at the caller's r1 + 28; denormals kept.
struct SlopeScaleDepthBias {
  static constexpr Function kFunction = Function::kD3dRenderState;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    ctx.fpscr.disableFlushMode();
    return any360::xdk::D3dSetSlopeScaleDepthBias(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, ctx.r1.u32 + 28);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32, stack_word = ctx.r1.u32 + 28;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dSlopeScaleDirty, l.poly_offset, l.mode_control, l.zero_float,
                                        l.slope_scale_factor) ||
        !any360::xdk::detail::DeviceAccepts(l, device) || !any360::xdk::IsPlainMemory(stack_word, 4) ||
        !any360::xdk::IsPlainMemory(l.zero_float, 4) || !any360::xdk::IsPlainMemory(l.slope_scale_factor, 4) ||
        any360::xdk::detail::Overlap(stack_word, 4, device, l.device_bytes) ||
        any360::xdk::detail::Overlap(stack_word, 4, l.zero_float, 4) ||
        any360::xdk::detail::Overlap(stack_word, 4, l.slope_scale_factor, 4))
      return false;
    AddRange(w, stack_word, 4);
    AddRange(w, device + l.poly_offset, 4);
    AddRange(w, device + l.poly_offset + 8, 4);
    AddRange(w, device + l.mode_control, 4);
    AddDirty(w, device, any360::xdk::kD3dSlopeScaleDirty);
    return true;
  }
};
// SetClipPlane: r4 the plane's index (0-5), r5 its four floats.
struct SetClipPlane {
  static constexpr Function kFunction = Function::kD3dRenderState;
  [[gnu::always_inline]] static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetClipPlane<SetterPlans>(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32, plane = ctx.r5.u32;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dClipPlanesDirty, l.clip_planes) || ctx.r4.u32 > 5 || !any360::xdk::detail::DeviceAccepts(l, device) || !any360::xdk::IsPlainMemory(plane, 16) ||
        any360::xdk::detail::Overlap(plane, 16, device, l.device_bytes))
      return false;
    AddRange(w, device + l.clip_planes + 16 * ctx.r4.u32, 16);
    AddDirty(w, device, any360::xdk::kD3dClipPlanesDirty);
    return true;
  }
};
// The render state getters: r3 the value. Not bound (kTitleCode).
template <any360::xdk::D3dRenderStateRead kState>
struct GetRenderState {
  static constexpr Function kFunction = Function::kD3dRenderState;
  static constexpr bool kTitleCode = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    uint32_t value;
    if (!any360::xdk::D3dGetRenderState(m, g_d3d_layout, ctx.r3.u32, kState, value)) return false;
    ctx.r3.u64 = value;
    return true;
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>&) {
    return any360::xdk::detail::DeviceAccepts(g_d3d_layout, ctx.r3.u32);
  }
};
// GetRenderState_BlendFactor: r3 the color; denormals kept. (Its words through the stack below r1 are its scratch.)
struct GetBlendFactor {
  static constexpr Function kFunction = Function::kD3dRenderState;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    ctx.fpscr.disableFlushMode();
    uint32_t color;
    if (!any360::xdk::D3dGetBlendFactor(m, g_d3d_layout, ctx.r3.u32, color)) return false;
    ctx.r3.u64 = color;
    return true;
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>&) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    return any360::xdk::detail::DeviceAccepts(l, ctx.r3.u32) && any360::xdk::IsPlainMemory(l.blend_float_scale, 4) &&
           any360::xdk::IsPlainMemory(l.blend_rounding, 4);
  }
};
// SetSamplerState for a stage's anisotropy: r4 the stage, r5 the table index.
struct SamplerAnisotropy {
  static constexpr Function kFunction = Function::kD3dSamplerFilter;
  static constexpr bool kVoid = true;
  [[gnu::always_inline]] static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetSamplerAnisotropy<SetterPlans>(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32, stage = ctx.r4.u32;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dAnyStageDirty, l.fetch_constants, l.sampler_filter_table,
                                        l.stage_filter_index) ||
        stage >= 32 || !any360::xdk::detail::DeviceAccepts(l, device)) return false;
    const uint32_t f = device + l.fetch_constants + 24 * stage;
    if (any360::xdk::detail::Get32(g_memory, f + 16) & 0xC00u) {
      const uint32_t table_at = l.sampler_filter_table + ((ctx.r5.u32 << 2) & 0xFFFFFFFCu);
      if (!any360::xdk::IsPlainMemory(table_at, 4) || any360::xdk::detail::Overlap(table_at, 4, device, l.device_bytes))
        return false;
    }
    AddRange(w, f + 12, 4);
    AddDirty(w, device, any360::xdk::D3dStageDirty(stage));
    AddRange(w, device + l.stage_filter_index + stage, 1);
    return true;
  }
};
// SetSamplerState for a flag of the stage's LOD byte (`kBit` 1 or 0): r4 the stage, r5 the value.
template <uint32_t kBit>
struct SamplerLodFlag {
  static constexpr Function kFunction = Function::kD3dSamplerFilter;
  static constexpr bool kVoid = true;
  [[gnu::always_inline]] static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetSamplerLodFlag<SetterPlans>(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, kBit);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t device = ctx.r3.u32, stage = ctx.r4.u32;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dAnyStageDirty, l.fetch_constants, l.stage_lod_limit) ||
        stage >= 32 || !any360::xdk::detail::DeviceAccepts(l, device)) return false;
    AddRange(w, device + l.fetch_constants + 24 * stage + 16, 4);
    AddDirty(w, device, any360::xdk::D3dStageDirty(stage));
    AddRange(w, device + l.stage_lod_limit + stage, 1);
    return true;
  }
};
// SetTexture: r4 the stage, r5 the texture, r6 the dirty bits.
struct SetTexture {
  static constexpr Function kFunction = Function::kD3dSetTexture;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetTexture(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u64, ctx.r1.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t stage = ctx.r4.u32, texture = ctx.r5.u32;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dAnyStageDirty, l.fetch_constants, l.texture_bound,
                                        l.texture_record) ||
        stage >= 32 || !any360::xdk::IsPlainMemory(ctx.r3.u32, l.device_bytes)) return false;
    if (texture && (!any360::xdk::IsPlainMemory(texture + 28, 24) ||
                    any360::xdk::detail::Overlap(texture + 28, 24, ctx.r3.u32, l.device_bytes)))
      return false;
    AddRange(w, ctx.r3.u32 + l.fetch_constants + 24 * stage, 24);
    return BinderWrites(ctx, w, l.texture_bound + 4 * stage, ctx.r1.u32 - l.texture_record,
                        any360::xdk::kD3dAnyStageDirty);
  }
};
// SetStreamSource: r4 the stream, r5 the buffer, r6 the offset, r7 the stride, r8 the dirty bits.
struct SetStreamSource {
  static constexpr Function kFunction = Function::kD3dSetStreamSource;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetStreamSource(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                           ctx.r8.u64, ctx.r1.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    const uint32_t stream = ctx.r4.u32, buffer = ctx.r5.u32;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dStreamDirty, l.vertex_fetch_last, l.stream_stride,
                                        l.stream_bound, l.stream_record) ||
        stream > 15 || !any360::xdk::IsPlainMemory(ctx.r3.u32, l.device_bytes)) return false;
    if (buffer && (!any360::xdk::IsPlainMemory(buffer + 24, 8) ||
                   any360::xdk::detail::Overlap(buffer + 24, 8, ctx.r3.u32, l.device_bytes)))
      return false;
    AddRange(w, ctx.r3.u32 + l.vertex_fetch_last - 8 * stream, 8);
    AddRange(w, ctx.r3.u32 + l.stream_stride + stream, 1);
    return BinderWrites(ctx, w, l.stream_bound + 4 * stream, ctx.r1.u32 - l.stream_record,
                        any360::xdk::kD3dStreamDirty);
  }
};
// SetSamplerState for a stage's minification or magnification filter: r4 the stage, r5 the filter.
template <bool kMagnification>
struct SamplerFilter {
  static constexpr Function kFunction = Function::kD3dSamplerFilter;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetSamplerFilter(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, kMagnification);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    if (!any360::xdk::detail::LayoutHas(l, any360::xdk::kD3dAnyStageDirty, l.fetch_constants, l.sampler_filter_table,
                                        l.stage_filter_index, l.stage_lod_limit) ||
        ctx.r4.u32 >= 32 || !any360::xdk::IsPlainMemory(ctx.r3.u32, l.device_bytes)) return false;
    AddRange(w, ctx.r3.u32 + l.fetch_constants + 24 * ctx.r4.u32, 24);
    AddDirty(w, ctx.r3.u32, any360::xdk::D3dStageDirty(ctx.r4.u32));
    return true;
  }
};
// SetVertexDeclaration: r4 the declaration.
struct SetVertexDeclaration {
  static constexpr Function kFunction = Function::kD3dSetVertexDeclaration;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetVertexDeclaration(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, ctx.r1.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    if (!any360::xdk::IsPlainMemory(ctx.r3.u32, g_d3d_layout.device_bytes)) return false;
    return BinderWrites(ctx, w, g_d3d_layout.vertex_declaration, ctx.r1.u32 - 48, {});
  }
};
// SetPixelShader / SetVertexShader: r4 the shader. Verify compares the device words it sets and the fetch
// constants its program writes.
template <bool kVertex>
struct SetShader {
  static constexpr Function kFunction = Function::kD3dSetShader;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) {
    return any360::xdk::D3dSetShader(m, g_d3d_layout, ctx.r3.u32, ctx.r4.u32, kVertex, ctx.r1.u32);
  }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    const any360::xdk::D3dLayout& l = g_d3d_layout;
    if (!any360::xdk::IsPlainMemory(ctx.r3.u32, l.device_bytes)) return false;
    any360::xdk::detail::ShaderProgram program;
    bool has_program = false;
    if (!any360::xdk::D3dShaderProgramOf(g_memory, l, ctx.r3.u32, ctx.r4.u32, kVertex, program, has_program)) return false;
    if (!any360::xdk::detail::LayoutHas(l, {}, l.shader_flags, l.float_dirty[kVertex ? 0 : 1], l.fetch_constants) ||
        !BinderWrites(ctx, w, kVertex ? l.vertex_shader : l.pixel_shader, ctx.r1.u32 - 48,
                      kVertex ? any360::xdk::kD3dVertexShaderDirty : any360::xdk::kD3dPixelShaderDirty))
      return false;
    AddRange(w, ctx.r3.u32 + l.float_dirty[kVertex ? 0 : 1], 8);
    if (any360::xdk::detail::DirtyRead(l, any360::xdk::kD3dConstantsDirty))
      AddDirty(w, ctx.r3.u32, any360::xdk::kD3dConstantsDirty);
    AddRange(w, ctx.r3.u32 + l.shader_flags, 1);
    if (has_program && program.write_low < program.write_high)
      AddRange(w, ctx.r3.u32 + l.fetch_constants + program.write_low, program.write_high - program.write_low);
    return true;
  }
};
// The runtime's CPU range write-back (dcbf, sync): nothing in recompiled code.
struct FlushCpuRange {
  static constexpr Function kFunction = Function::kD3dFlushCpuRange;
  static bool Native(const any360::xdk::Memory&, PPCContext&) { return any360::xdk::D3dFlushCpuRange(); }
  static bool Writes(const PPCContext&, std::vector<any360::xdk::Range>&) { return true; }
};
// D3DVertexBuffer_Unlock (any360/xdk/d3d.h): r3 the vertex buffer. The lock count in its first word lowered (atomic);
// on the last unlock the locked lines at +20 reset (their write-back a no-op, as FlushCpuRange). Reads no device field.
struct VertexBufferUnlock {
  static constexpr Function kFunction = Function::kD3dVertexBufferUnlock;
  static constexpr bool kVoid = true;
  static bool Native(const any360::xdk::Memory& m, PPCContext& ctx) { return any360::xdk::D3dVertexBufferUnlock(m, ctx.r3.u32); }
  static bool Writes(const PPCContext& ctx, std::vector<any360::xdk::Range>& w) {
    AddRange(w, ctx.r3.u32, 4);
    AddRange(w, ctx.r3.u32 + 20, 4);
    return true;
  }
};
}  // namespace d3d_state

// XAPI's CreateFiber and ConvertThreadToFiber in a title's build, as tools/xapi_fibers.py finds them: the functions'
// addresses (their calls' return addresses follow from them), the allocator (XMemAlloc) and its free, the last
// error's setter, the kernel's MmCreateKernelStack and MmDeleteKernelStack (the verify and bench modes free their
// second fiber with it), the tag both functions pass the allocator and the start thunk CreateFiber leaves in a
// fiber's lr slot.
struct XapiFiberBuild {
  GuestFunction alloc, free, set_last_error, create_stack, delete_stack;
  uint32_t tag, start_thunk, create_fiber, convert_thread;
};

void RunFiberSlow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original, const XapiFiberBuild& b);

namespace fiber {
// The two functions' frames, and their calls' return addresses from the function's address.
constexpr uint32_t kCreateFrame = 128, kConvertFrame = 112;
constexpr uint32_t kCreateAlloc = 36, kCreateError = 52, kCreateStack = 116, kCreateFree = 136;
constexpr uint32_t kConvertError = 48, kConvertAlloc = 68;

inline void Call(GuestFunction function, PPCContext& ctx, uint8_t* base, uint32_t return_address) {
  ctx.lr = return_address;
  function(ctx, base);
}
inline int64_t Tag(const XapiFiberBuild& b) { return int64_t(int32_t(b.tag)); }

// CreateFiber (r3 stack size, r4 start routine, r5 parameter): its frame (r27-r31 and the return address saved, the
// back chain at r1 - 128), the allocator for the structure, MmCreateKernelStack for the stack (the structure freed when
// there is none), SetLastError(8) on either failure, and its stores (any360::xdk::XapiCreateFiberFill). Each call gets
// the registers the function's own code has at that point (r27 the parameter, r28 the start routine, r29 the size, r30
// the size asked, r31 the structure, lr its return address in the function). Returns r3 the structure or 0, r12 and
// lr the return address, r1 and r27-r31 as they came. Declines (false, before anything) a frame, control region,
// thread or process that is not plain memory.
inline bool CreateFiber(PPCContext& ctx, uint8_t* base, const XapiFiberBuild& b) {
  const uint32_t r1 = ctx.r1.u32;
  const any360::xdk::Memory m = g_memory;
  if (r1 < kCreateFrame || !any360::xdk::IsPlainMemory(r1 - kCreateFrame, kCreateFrame) ||
      !any360::xdk::XapiCreateFiberReadable(m, ctx.r13.u32, ctx.r3.u32)) {
    return false;
  }
  const uint64_t entry_r1 = ctx.r1.u64, lr = ctx.lr, asked = ctx.r3.u64, start = ctx.r4.u64, parameter = ctx.r5.u64;
  const uint64_t r27 = ctx.r27.u64, r28 = ctx.r28.u64, r29 = ctx.r29.u64, r30 = ctx.r30.u64, r31 = ctx.r31.u64;
  SaveGprLr(ctx, 27);
  any360::xdk::detail::StoreBig32(m, r1 - kCreateFrame, r1);
  ctx.r1.u32 = r1 - kCreateFrame;
  ctx.r30.u64 = asked, ctx.r28.u64 = start, ctx.r27.u64 = parameter;
  ctx.r4.s64 = Tag(b);
  ctx.r3.s64 = any360::xdk::kXapiFiberSize;
  Call(b.alloc, ctx, base, b.create_fiber + kCreateAlloc);
  ctx.r31.u64 = ctx.r3.u64;
  uint64_t result = 0;
  if (ctx.r31.u32) {
    const uint32_t size = any360::xdk::XapiFiberStackSize(m, ctx.r13.u32, uint32_t(asked));
    ctx.r29.u64 = size, ctx.r3.u64 = size, ctx.r4.s64 = 0;
    Call(b.create_stack, ctx, base, b.create_fiber + kCreateStack);
    if (const uint32_t top = ctx.r3.u32) {
      any360::xdk::XapiCreateFiberFill(m, ctx.r31.u32, top, size, uint32_t(parameter), uint32_t(start),
                                       b.start_thunk);
      result = ctx.r31.u64;
    } else {
      ctx.r4.s64 = Tag(b), ctx.r3.u64 = ctx.r31.u64;
      Call(b.free, ctx, base, b.create_fiber + kCreateFree);
    }
  }
  if (!result) {
    ctx.r3.s64 = 8;
    Call(b.set_last_error, ctx, base, b.create_fiber + kCreateError);
  }
  ctx.r27.u64 = r27, ctx.r28.u64 = r28, ctx.r29.u64 = r29, ctx.r30.u64 = r30, ctx.r31.u64 = r31;
  ctx.r1.u64 = entry_r1;
  ctx.r3.u64 = result;
  ctx.r12.u64 = uint32_t(lr);
  ctx.lr = uint32_t(lr);
  return true;
}

// ConvertThreadToFiber (r3 parameter): its frame (the return address at r1 - 8, r30 and r31 at r1 - 24 and r1 - 16,
// the back chain at r1 - 112), SetLastError(1280) when the thread (r13 + 256) has a fiber (+356), the allocator for
// the structure (r30 the parameter, r31 the thread), SetLastError(8) when there is none, and its stores
// (any360::xdk::XapiThreadFiberFill). Returns r3 the structure or 0, r12 and lr the return address, r1, r30, r31 as
// they came. Declines (false, before anything) a frame, control region or thread that is not plain memory.
inline bool ConvertThreadToFiber(PPCContext& ctx, uint8_t* base, const XapiFiberBuild& b) {
  const uint32_t r1 = ctx.r1.u32;
  const any360::xdk::Memory m = g_memory;
  if (r1 < kConvertFrame || !any360::xdk::IsPlainMemory(r1 - kConvertFrame, kConvertFrame) ||
      !any360::xdk::XapiThreadFiberReadable(m, ctx.r13.u32)) {
    return false;
  }
  using any360::xdk::detail::ByteSwap64;
  using any360::xdk::detail::GuestWord;
  using any360::xdk::detail::StoreBig32;
  const uint64_t entry_r1 = ctx.r1.u64, lr = ctx.lr, parameter = ctx.r3.u64, r30 = ctx.r30.u64, r31 = ctx.r31.u64;
  ctx.r12.u64 = lr;
  StoreBig32(m, r1 - 8, uint32_t(lr));
  any360::xdk::detail::Store64(m.Host(r1 - 24), ByteSwap64(r30));
  any360::xdk::detail::Store64(m.Host(r1 - 16), ByteSwap64(r31));
  StoreBig32(m, r1 - kConvertFrame, r1);
  ctx.r1.u32 = r1 - kConvertFrame;
  const uint32_t thread = GuestWord(m, ctx.r13.u32 + 256);
  ctx.r31.u64 = thread, ctx.r30.u64 = parameter;
  uint64_t result = 0;
  if (GuestWord(m, thread + any360::xdk::kXapiThreadFiber)) {
    ctx.r3.s64 = 1280;
    Call(b.set_last_error, ctx, base, b.convert_thread + kConvertError);
  } else {
    ctx.r4.s64 = Tag(b), ctx.r3.s64 = any360::xdk::kXapiFiberSize;
    Call(b.alloc, ctx, base, b.convert_thread + kConvertAlloc);
    if (const uint32_t fiber = ctx.r3.u32) {
      any360::xdk::XapiThreadFiberFill(m, thread, fiber, uint32_t(parameter));
      result = ctx.r3.u64;
    } else {
      ctx.r3.s64 = 8;
      Call(b.set_last_error, ctx, base, b.convert_thread + kConvertError);
    }
  }
  ctx.r30.u64 = r30, ctx.r31.u64 = r31;
  ctx.r1.u64 = entry_r1;
  ctx.r3.u64 = result;
  ctx.r12.u64 = uint32_t(lr);
  ctx.lr = uint32_t(lr);
  return true;
}
}  // namespace fiber

// The handlers a title's fiber bindings use (tools/xapi_fibers.py).
inline void XapiCreateFiber(PPCContext& ctx, uint8_t* base, GuestFunction original, const XapiFiberBuild* build) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (fiber::CreateFiber(ctx, base, *build)) [[likely]] return;
    original(ctx, base);
    return;
  }
  RunFiberSlow(Function::kCreateFiber, ctx, base, original, *build);
}
inline void XapiConvertThreadToFiber(PPCContext& ctx, uint8_t* base, GuestFunction original,
                                     const XapiFiberBuild* build) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (fiber::ConvertThreadToFiber(ctx, base, *build)) [[likely]] return;
    original(ctx, base);
    return;
  }
  RunFiberSlow(Function::kConvertThreadToFiber, ctx, base, original, *build);
}

// D3DDevice_CreateTexture in a title's build, as tools/d3d_textures.py finds it: the allocator it calls (XMemAlloc or
// the title's own), how its failure paths free (the free with a tag, or a scoped object at `scope_object` in its
// frame that `scope_put` fills and `scope_end` releases), its header function (run in place of the native fill when
// the header the allocator gave is not plain memory), the table of texel bits (any360/xdk/d3d_texture.h), its frame,
// the return addresses of its calls and the tags of its frees.
struct D3dTextureBuild {
  GuestFunction alloc, free, scope_put, scope_end, header;
  uint32_t function, frame, table, scope_object;
  uint32_t header_alloc, base_alloc, mip_alloc, header_call;
  uint32_t first_free[2], second_free[2];  // a scoped free: [put, end]; else [free, 0]
  uint32_t header_free_tag, memory_free_tag;
  uint32_t line_as_2d;  // the runtime lays a line texture out as a 2D one: those calls declined (d3d_texture.h)
};

void RunTextureSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, const D3dTextureBuild& b);

namespace texture {
inline void Call(GuestFunction function, PPCContext& ctx, uint8_t* base, uint32_t return_address) {
  ctx.lr = return_address;
  function(ctx, base);
}
// One of the failure paths' frees: `site` 0 the first (the header when the base memory is refused, the base memory when
// the mips are), 1 the second (the header when the mips are refused).
inline void Free(PPCContext& ctx, uint8_t* base, const D3dTextureBuild& b, int site, uint32_t pointer, uint32_t tag) {
  const uint32_t* returns = site ? b.second_free : b.first_free;
  if (b.scope_put) {
    const uint32_t object = ctx.r1.u32 + b.scope_object;
    ctx.r3.u64 = object, ctx.r4.u64 = pointer, ctx.r5.u64 = 0;
    Call(b.scope_put, ctx, base, returns[0]);
    ctx.r3.u64 = object;
    Call(b.scope_end, ctx, base, returns[1]);
    return;
  }
  ctx.r3.u64 = pointer, ctx.r4.s64 = int32_t(tag);
  Call(b.free, ctx, base, returns[0]);
}

// CreateTexture (r3 width, r4 height, r5 depth, r6 levels, r7 usage, r8 format, r10 type): its frame (r22-r31 and
// the return address saved, the back chain, the header function's stack arguments and the two sizes), the header
// from the allocator (52 bytes, 0x64800000), its layout and fill (any360/xdk/d3d_texture.h), the base level's memory
// and the mips' (when there are any) from the allocator with the attributes of the usage, their addresses into the
// header; a refusal frees what was had and returns 0. Returns r3 the header or 0, r12 and lr the return address, r1
// as it came. Declines (false, before anything) what D3dTextureLayoutOf declines and a frame that is not plain memory.
inline bool CreateTexture(PPCContext& ctx, uint8_t* base, const D3dTextureBuild& b) {
  using any360::xdk::detail::StoreBig32;
  const any360::xdk::Memory m = g_memory;
  const uint32_t r1 = ctx.r1.u32;
  if (r1 < b.frame || !any360::xdk::IsPlainMemory(r1 - b.frame, b.frame)) return false;
  const any360::xdk::D3dTextureRequest q{ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                         ctx.r7.u32, ctx.r8.u32, ctx.r10.u32};
  any360::xdk::D3dTextureLayout l;
  if (!any360::xdk::D3dTextureLayoutOf(m, b.table, q, l, b.line_as_2d)) return false;
  const uint64_t entry_r1 = ctx.r1.u64, lr = ctx.lr;
  SaveGprLr(ctx, 22);
  const uint32_t f = r1 - b.frame;
  StoreBig32(m, f, r1);
  ctx.r1.u32 = f;
  ctx.r3.u64 = any360::xdk::kD3dTextureHeaderBytes, ctx.r4.s64 = int32_t(any360::xdk::kD3dTextureHeaderAttributes);
  Call(b.alloc, ctx, base, b.header_alloc);
  const uint32_t header = ctx.r3.u32;
  uint32_t result = 0;
  if (header) {
    StoreBig32(m, f + 84, 0), StoreBig32(m, f + 92, 0), StoreBig32(m, f + 100, 0);
    StoreBig32(m, f + 108, header), StoreBig32(m, f + 116, f + 128), StoreBig32(m, f + 124, f + 132);
    if (any360::xdk::IsPlainMemory(header, any360::xdk::kD3dTextureHeaderBytes)) [[likely]] {
      any360::xdk::D3dTextureHeaderFill(m, header, q, l);
      StoreBig32(m, f + 128, l.base_bytes), StoreBig32(m, f + 132, l.mip_bytes);
    } else {
      ctx.r3.u64 = q.type, ctx.r4.u64 = q.width, ctx.r5.u64 = q.height, ctx.r6.u64 = q.depth;
      ctx.r7.u64 = q.levels, ctx.r8.u64 = q.usage, ctx.r9.u64 = q.format, ctx.r10.u64 = 2;
      Call(b.header, ctx, base, b.header_call);
      l.base_bytes = any360::xdk::detail::GuestWord(m, f + 128), l.mip_bytes = any360::xdk::detail::GuestWord(m, f + 132);
    }
    const uint32_t attributes = any360::xdk::D3dTextureMemoryAttributes(q.usage);
    ctx.r3.u64 = l.base_bytes, ctx.r4.s64 = int32_t(attributes);
    Call(b.alloc, ctx, base, b.base_alloc);
    const uint32_t memory = ctx.r3.u32;
    if (!memory) {
      Free(ctx, base, b, 0, header, b.header_free_tag);
    } else {
      uint32_t mips = 0;
      if (l.mip_bytes) {
        ctx.r3.u64 = l.mip_bytes, ctx.r4.s64 = int32_t(attributes);
        Call(b.alloc, ctx, base, b.mip_alloc);
        mips = ctx.r3.u32;
      }
      if (l.mip_bytes && !mips) {
        Free(ctx, base, b, 1, header, b.header_free_tag);
        Free(ctx, base, b, 0, memory, b.memory_free_tag);
      } else {
        any360::xdk::D3dTextureHeaderAddresses(m, header, memory, mips);
        result = header;
      }
    }
  }
  ctx.r1.u64 = entry_r1;
  ctx.r3.u64 = result;
  ctx.r12.u64 = uint32_t(lr);
  ctx.lr = uint32_t(lr);
  return true;
}
}  // namespace texture

// The handler a title's CreateTexture binding uses (tools/d3d_textures.py). Bound while its in-game check is pending:
// it runs as a host routine with any360_xdk_unchecked, its own code otherwise.
inline void D3dCreateTexture(PPCContext& ctx, uint8_t* base, GuestFunction original, const D3dTextureBuild* build) {
  if (g_mode == Mode::kNative) [[likely]] {
    if (g_unchecked && texture::CreateTexture(ctx, base, *build)) [[likely]] return;
    original(ctx, base);
    return;
  }
  RunTextureSlow(ctx, base, original, *build);
}

// Calls verified against the functions' own code and found different, since the start (any360_xdk_verify).
struct Counters {
  uint64_t verified = 0, different = 0;
  // The sized copies whose sides still differed after their retries; of them, those whose sides were the same on a
  // frozen copy of the source (not in `different`), and those that could not run on one (not settled, not in
  // `different` either).
  uint64_t differed_live = 0, frozen_same = 0, not_settled = 0;
  // Of those copies' differing bytes, each side's that match neither the source's snapshot nor the source after the
  // sides.
  uint64_t own_neither = 0, native_neither = 0;
  uint64_t old_layouts = 0;  // the times OldD3dLayout's line was logged: 1 at most
};
Counters GetCounters();
// Where the verify runs its frozen copies, for every thread: `size` bytes of guest memory at `at` (0: a buffer of
// each thread's own from the system heap).
void SetVerifyScratch(uint32_t at, uint32_t size);
// A binding's guest address and the title's own code it passes its handler (ANY360_XDK_BIND's static initializer):
// the verify counts the calls of each bound address apart.
bool RegisterBound(uint32_t address, GuestFunction original, const char* handler);
// The executable's list RegisterBound adds to: a guest DLL module's RegisterBound keeps its bindings until it has the
// executable's table, then sends them here.
bool RegisterBoundInHost(uint32_t address, GuestFunction original, const char* handler);
// The verify's counts by bound address: every registered binding, called or not, and the functions no binding
// registered that the verify counted. `addresses` has more than one address when they share one host function, and
// none for a function no binding registered; `kind` is empty until a call is counted; `counted` is false for a
// handler whose verify counts by kind only (the XMem decompression calls, the fiber calls, the D3D GPU wait step).
struct BoundCounts {
  std::vector<uint32_t> addresses;
  std::string handler, kind;
  bool counted = true;
  uint64_t compared = 0, different = 0, not_settled = 0, not_compared = 0;
};
std::vector<BoundCounts> GetBoundCounts();
// Under the verify, logs the counts of every bound address (once: at the runtime's stop, or at exit).
void ReportVerifyByAddress();
// The lines of the report by address, as logged: with `all`, the last report's; without, the periodic one's.
std::vector<std::string> VerifyByAddressLines(bool all);
// What differs between the function's own bytes and the replacement's (`size` each): the offset of the first
// different byte, how many differ, both sides' 8 bytes there and, when `source` is given, the source's 8 bytes at that
// offset as they are now (a torn copy matches one side or the source; a wrong one matches neither).
std::string DescribeBytes(const uint8_t* own, const uint8_t* replacement, uint32_t size, const uint8_t* source);

}  // namespace any360::host::rexglue::xdk
ANY360_IMAGE_LOCAL_END

// `sub_<address>` (the name the title's generated code calls) runs `handler`, with the function's own code
// (`__imp__sub_<address>`, what the weak `sub_<address>` otherwise aliases) as its fallback.
// Each binding registers its address and the title's own code it passes its handler, once, when its image loads.
#define ANY360_XDK_BOUND(address, handler)                                                                 \
  [[maybe_unused]] static const bool any360_xdk_bound_##address =                                          \
      ::any360::host::rexglue::xdk::RegisterBound(0x##address##u, &__imp__sub_##address, #handler);
#define ANY360_XDK_BIND(address, handler)                                                                  \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::xdk::handler(ctx, base, &__imp__sub_##address);                               \
  }                                                                                                        \
  ANY360_XDK_BOUND(address, handler)
// The same for a handler that takes a parameter of the title (XMemCpy: the address of its byte step).
#define ANY360_XDK_BIND_WITH(address, handler, value)                                                      \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::xdk::handler(ctx, base, &__imp__sub_##address, value);                        \
  }                                                                                                        \
  ANY360_XDK_BOUND(address, handler)
// XAudio's mix (XAudioMix) with its build's lock, XMemSet's step global and vmaddfp (kFused or kSplit), and XAudio's
// I3DL2 reverb (XAudioI3dl2Reverb) with its build (kA..kE) and vmaddfp; tools/xaudio_bindings.py writes these lines
// from a title's recompiled code:
//   ANY360_XDK_BIND_XAUDIO_MIX(823F29A8, 0x829F102C, 0x82997D54, kSplit)
//   ANY360_XDK_BIND_XAUDIO_I3DL2(823EFE68, kB, kSplit)
#define ANY360_XDK_BIND_XAUDIO_MIX(address, lock, fill_step, madd)                                         \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::xdk::XAudioMix(ctx, base, &__imp__sub_##address, lock, fill_step,             \
                                            ::any360::xdk::VectorMultiplyAdd::madd);                       \
  }                                                                                                        \
  ANY360_XDK_BOUND(address, XAudioMix)
// XAudio's submit of its XMA contexts (XAudioXmaSubmit) with its build's stack slots (kNone, kFlushLocals, kSpills):
//   ANY360_XDK_BIND_XAUDIO_XMA_SUBMIT(82CD42B8, kNone)
#define ANY360_XDK_BIND_XAUDIO_XMA_SUBMIT(address, stack)                                                  \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::xdk::XAudioXmaSubmit(ctx, base, &__imp__sub_##address,                        \
                                                  ::any360::xdk::XAudioXmaSubmitStack::stack);             \
  }                                                                                                        \
  ANY360_XDK_BOUND(address, XAudioXmaSubmit)
// XAudio's process of an I3DL2 effect (XAudioI3dl2Process) with its build's lock and the reverb's frame it calls (the
// frame bound with ANY360_XDK_BIND_XAUDIO_I3DL2):
//   ANY360_XDK_BIND_XAUDIO_I3DL2_PROCESS(82CD7788, 0x83337070, 82CD6010)
#define ANY360_XDK_BIND_XAUDIO_I3DL2_PROCESS(address, lock, reverb)                                        \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##reverb(PPCContext& __restrict ctx, uint8_t* base);                                 \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::xdk::XAudioI3dl2Process(ctx, base, &__imp__sub_##address, lock, &sub_##reverb); \
  }                                                                                                        \
  ANY360_XDK_BOUND(address, XAudioI3dl2Process)
// zlib 1.2.3's inflate_fast (ZlibInflateFast123) with its build (any360::xdk::InflateFast123Build: the messages, then
// what is not zlib's usual; docs/NATIVE_FUNCTIONS.md has each title's line):
//   ANY360_XDK_BIND_ZLIB_INFLATE_FAST_123(82802458, 0x8215C2FC, 0x8202DEC0, 0x8202DEA4, 17)
#define ANY360_XDK_BIND_ZLIB_INFLATE_FAST_123(address, ...)                                                \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    static constexpr ::any360::xdk::InflateFast123Build build{__VA_ARGS__};                                \
    ::any360::host::rexglue::xdk::ZlibInflateFast123(ctx, base, &__imp__sub_##address, build);             \
  }                                                                                                        \
  ANY360_XDK_BOUND(address, ZlibInflateFast123)
// XAudio's mix ramp (XAudioMixRamp) in its build's form (kA, kB) and vmaddfp:
//   ANY360_XDK_BIND_XAUDIO_MIX_RAMP(82CD8E38, kB, kSplit)
#define ANY360_XDK_BIND_XAUDIO_MIX_RAMP(address, form, madd)                                               \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::xdk::XAudioMixRamp(ctx, base, &__imp__sub_##address,                          \
                                                ::any360::xdk::VectorMultiplyAdd::madd,                    \
                                                ::any360::xdk::XAudioMixRampForm::form);                   \
  }                                                                                                        \
  ANY360_XDK_BOUND(address, XAudioMixRamp)
#define ANY360_XDK_BIND_XAUDIO_I3DL2(address, build, madd)                                                 \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::xdk::XAudioI3dl2Reverb(ctx, base, &__imp__sub_##address,                      \
                                                    ::any360::xdk::XAudioI3dl2Build::build,                \
                                                    ::any360::xdk::VectorMultiplyAdd::madd);               \
  }                                                                                                        \
  ANY360_XDK_BOUND(address, XAudioI3dl2Reverb)

#include "xapi_natives.h"
#include "lua_natives.h"
