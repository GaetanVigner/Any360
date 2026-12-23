// Lionhead engine (2008 build), lhaudio: the output stage's word-length reduction with dither and noise shaping,
// native. One call takes a block of samples of every channel to the output's word length (in place in Fable II).
//
// NoiseShapeBlock is the block function (82C60180 in Fable II). With the state's shaping flag clear it copies each
// channel's input to its output (82C605D8). Otherwise, for each channel and each sample: the input minus the shaping
// filter's last output (the "shaped" sample), plus a triangular dither (two draws of a linear congruential generator,
// shared by the channels, unless the state's quiet flag is set), times the scale, rounded half away from zero
// (82C60140); the rounded value times the step is the output, clamped to [-1, 1 - step]. Its error (the unclamped
// output minus the shaped sample, rounded to float) goes into the channel's filter (82C62548): an FIR over a delay
// line of the last N errors (oldest first, the coefficients h[N] down to h[1], then h[0] times the new error, each
// product added and rounded to float), whose output is subtracted from the next sample. The quiet flag zeroes the
// dither and the filter's output (the filter still runs).
//
// The state (r3, 152 bytes): +0 the channel count, +8 + 4c the channels' filters (0: none), +52 the shaping flag, +56
// the quiet flag, +60 the generator (multiplier, increment, state: state = multiplier * state + increment), +72 the
// output's scale (a double; the step is 2 / scale), +88 + 8c each channel's last filter output (a double). r4 and r5
// point to the channels' input and output buffer pointers, r6 is the sample count. A filter (44 bytes): +8 the count
// of calls whose coefficients still ramp (each coefficient adding its step from +20 after use), +12 the delay line,
// +16 the N + 1 coefficients, +36 N, +40 the delay line's next index. The engine makes its filters with room for 64
// taps and loads N + 1 coefficients (N 23, 31, 47 or 63 by the output's rate; 0 for its flat table).
//
// The function's own statements (made by tools/ppc_model.py from the recompiled code, the constants' addresses taken
// from the build) run on the caller's context, so its registers, stack frame and memory come out as the title's code
// leaves them. The samples of a channel but its last go through FastSamples when the filter does not ramp and nothing
// they write is read by another of them: the filter in its transposed form, each new error added into the partial sums
// of the N outputs it feeds (oldest error first, the same additions in the same order as the delay line's sum; the
// partial sums rebuilt from the delay line when the run starts). The product of two floats is exact in a double, so a
// product and a sum rounded once give what the title's fused multiply-add gives; with finite operands the result does
// not depend on which operand a NaN would come from, so a run stops before a sample whose shaped value or error is not
// finite, and the function's statements take the rest. The channel's last sample runs through the statements too, so
// the registers, the stack's temporaries and the generator are left by the same code.
//
// At the first channel's first sample, the channels after it run beside it, sample by sample, each from the generator
// jumped ahead by two draws a sample of each channel before it (the draws do not depend on the data, the quiet flag
// included); the statements take each channel's results (its generator state, r30, r28, f1) when they reach it. When
// two channels share a filter or a delay line, one writes another's buffers, or one touches the channels' last outputs
// or pointers, the channels run one at a time.
#pragma once

#include <algorithm>
#include <atomic>
#include <bit>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>

#include <emmintrin.h>

#include "any360/xdk/crt.h"
#include "any360/xdk/ppc_model.h"

namespace any360::engines::lionhead {

using xdk::Memory;

// Where a build keeps the block's constants (doubles unless said).
struct NoiseShapingBuild {
  uint32_t two = 0;         // 2.0: the step is two / scale
  uint32_t one = 0;         // 1.0
  uint32_t minus_one = 0;   // -1.0
  uint32_t zero = 0;        // 0.0
  uint32_t half = 0;        // 0.5
  uint32_t draw_scale = 0;  // 2^-32 (1 + 2^-32): a draw to [0, 1)
  uint32_t zero_float = 0;  // 0.0f: where the filter's sum starts
};

namespace noise_shaping {

using xdk::ppc_model::Load32;
using xdk::ppc_model::Load64;
using xdk::ppc_model::Reg;
using xdk::ppc_model::RestFpr;
using xdk::ppc_model::RestGprLr;
using xdk::ppc_model::SaveFpr;
using xdk::ppc_model::SaveGprLr;
using xdk::ppc_model::Store32;
using xdk::ppc_model::Store64;

inline constexpr uint32_t kStateBytes = 152;
inline constexpr uint32_t kFilterBytes = 44;
inline constexpr int32_t kMaxChannels = 8;  // the state's last outputs: 8 doubles from +88
inline constexpr int32_t kMaxOrder = 64;
inline constexpr uint32_t kMaxSamples = 0x00100000;
// What a call uses below r1: its frame (288 bytes, the registers it saves at its top) and the rounding's 8 bytes
// 16 under it.
inline constexpr uint32_t kFrameBytes = 288 + 16;

// Samples done by FastSamples, and a switch that sends every sample through the function's statements (the tests
// compare the two).
inline std::atomic<uint64_t> g_fast_samples{0};
inline std::atomic<bool> g_force_statements{false};
// Channels run beside an earlier one of the same call (their generator jumped ahead).
inline std::atomic<uint64_t> g_parallel_channels{0};

// The value `lis` gives the register a constant's address is formed in (its high half, adjusted for the signed low
// half the load adds).
inline int64_t High(uint32_t address) { return int64_t(int32_t((address + 0x8000u) & 0xFFFF0000u)); }

struct Span {
  uint32_t at = 0, size = 0;
};
inline bool Overlap(Span a, Span b) {
  return a.size && b.size && uint64_t(a.at) < uint64_t(b.at) + b.size && uint64_t(b.at) < uint64_t(a.at) + a.size;
}

}  // namespace noise_shaping

// What a call writes, known before it runs: the outputs, the state, the filters, their delay lines and (ramping)
// coefficients, its frame below r1.
struct NoiseShapingPlan {
  static constexpr int kMax = 2 + 4 * noise_shaping::kMaxChannels;
  noise_shaping::Span writes[kMax] = {};
  int count = 0;
};

// Whether the call can run here: every range it reads or writes is plain memory, the filters' orders and indexes are
// the engine's (N 0 to 64, the index under N), nothing it writes changes where it reads or writes (the state's
// control words, the buffer and filter pointers, the filters, the constants, its frame), and the sample count is
// under 2^20. `plan` (optional) gets the ranges it writes.
inline bool NoiseShapingPlanned(const Memory& m, const NoiseShapingBuild& build, uint32_t r1, uint32_t r3, uint32_t r4,
                                uint32_t r5, uint32_t r6, NoiseShapingPlan* plan = nullptr) {
  using namespace noise_shaping;
  if (r1 < kFrameBytes || !xdk::IsPlainMemory(r1 - kFrameBytes, kFrameBytes) ||
      !xdk::IsPlainMemory(r3, kStateBytes)) {
    return false;
  }
  for (uint32_t at : {build.two, build.one, build.minus_one, build.zero, build.half, build.draw_scale}) {
    if (!xdk::IsPlainMemory(at, 8)) return false;
  }
  if (!xdk::IsPlainMemory(build.zero_float, 4)) return false;
  const int32_t channels = int32_t(Load32(m, r3));
  const bool shaping = Load32(m, r3 + 52) != 0;
  NoiseShapingPlan local;
  NoiseShapingPlan& p = plan ? *plan : local;
  p.count = 0;
  p.writes[p.count++] = {r1 - kFrameBytes, kFrameBytes};
  p.writes[p.count++] = {r3, kStateBytes};
  if (channels <= 0) return true;
  if (channels > kMaxChannels || !xdk::IsPlainMemory(r4, 4 * uint32_t(channels)) ||
      !xdk::IsPlainMemory(r5, 4 * uint32_t(channels))) {
    return false;
  }
  // The copy compares its count unsigned; the shaping loop signed.
  const uint32_t samples = shaping ? (int32_t(r6) > 0 ? r6 : 0) : r6;
  if (samples > kMaxSamples) return false;
  // What sets addresses and control: the state's first words, the pointer arrays, the filters, the constants, the
  // frame.
  Span control[8 + 2 * kMaxChannels];
  int controls = 0;
  control[controls++] = {r3, 56};
  control[controls++] = {r4, 4 * uint32_t(channels)};
  control[controls++] = {r5, 4 * uint32_t(channels)};
  control[controls++] = {r1 - kFrameBytes, kFrameBytes};
  Span data[3 * kMaxChannels];
  int datas = 0;
  for (int32_t c = 0; c < channels; ++c) {
    const uint32_t in = Load32(m, r4 + 4 * uint32_t(c)), out = Load32(m, r5 + 4 * uint32_t(c));
    if (samples && (!xdk::IsPlainMemory(in, 4 * samples) || !xdk::IsPlainMemory(out, 4 * samples))) return false;
    data[datas++] = {out, 4 * samples};
    if (!shaping || !samples) continue;
    const uint32_t filter = Load32(m, r3 + 8 + 4 * uint32_t(c));
    if (!filter) continue;
    if (!xdk::IsPlainMemory(filter, kFilterBytes)) return false;
    const int32_t ramp = int32_t(Load32(m, filter + 8)), order = int32_t(Load32(m, filter + 36)),
                  index = int32_t(Load32(m, filter + 40));
    if (order < 0 || order > kMaxOrder || index < 0 || index >= (order ? order : 1)) return false;
    const uint32_t line = Load32(m, filter + 12), taps = Load32(m, filter + 16), steps = Load32(m, filter + 20);
    const uint32_t line_bytes = 4 * uint32_t(order ? order : 1), tap_bytes = 4 * uint32_t(order + 1);
    if (!xdk::IsPlainMemory(line, line_bytes) || !xdk::IsPlainMemory(taps, tap_bytes)) return false;
    if (ramp > 0 && !xdk::IsPlainMemory(steps, tap_bytes)) return false;
    control[controls++] = {filter, kFilterBytes};
    data[datas++] = {line, line_bytes};
    if (ramp > 0) data[datas++] = {taps, tap_bytes};
  }
  for (int d = 0; d < datas; ++d) {
    for (int k = 0; k < controls; ++k) {
      if (Overlap(data[d], control[k])) return false;
    }
    for (uint32_t at : {build.two, build.one, build.minus_one, build.zero, build.half, build.draw_scale}) {
      if (Overlap(data[d], {at, 8})) return false;
    }
    if (Overlap(data[d], {build.zero_float, 4})) return false;
    if (p.count < NoiseShapingPlan::kMax) p.writes[p.count++] = data[d];
  }
  for (int k = 4; k < controls; ++k) {
    if (p.count < NoiseShapingPlan::kMax) p.writes[p.count++] = control[k];
  }
  return true;
}

namespace noise_shaping {

// The function's callees, their recompiled statements.
// Draw (sub_82C627E0 in Fable II).
template <class C>
[[gnu::always_inline]] inline void Draw(C& ctx, const Memory& base) {
  ctx.r9.u64 = ctx.r3.u64;
  ctx.r8.u64 = Load32(base, ctx.r9.u32 + 8);
  ctx.r7.u64 = Load32(base, ctx.r9.u32 + 0);
  ctx.r10.u64 = Load32(base, ctx.r9.u32 + 4);
  ctx.r11.s64 = int64_t(ctx.r7.s32) * int64_t(ctx.r8.s32);
  ctx.r3.u64 = ctx.r11.u64 + ctx.r10.u64;
  Store32(base, ctx.r9.u32 + 8, ctx.r3.u32);
  return;
}

// Round (sub_82C60140 in Fable II).
template <class C>
[[gnu::always_inline]] inline void Round(C& ctx, const Memory& base, const NoiseShapingBuild& build) {
  ctx.r11.s64 = High(build.zero);
  ctx.fpscr.disableFlushMode();
  ctx.f0.u64 = Load64(base, build.zero);
  ctx.r11.s64 = High(build.half);
  ctx.cr6.compare(ctx.f1.f64, ctx.f0.f64);
  ctx.f0.u64 = Load64(base, build.half);
  if (!ctx.cr6.gt) goto loc_82C6016C;
  ctx.f0.f64 = ctx.f1.f64 + ctx.f0.f64;
  ctx.f0.s64 = std::isnan(ctx.f0.f64) ? int64_t(0x80000000U) : (ctx.f0.f64 >= double(INT_MAX)) ? INT_MAX : _mm_cvttsd_si32(_mm_load_sd(&ctx.f0.f64));
  Store64(base, ctx.r1.u32 + -16, ctx.f0.u64);
  ctx.r3.u64 = Load32(base, ctx.r1.u32 + -12);
  return;
loc_82C6016C:
  ctx.fpscr.disableFlushMode();
  ctx.f0.f64 = ctx.f1.f64 - ctx.f0.f64;
  ctx.f0.s64 = std::isnan(ctx.f0.f64) ? int64_t(0x80000000U) : (ctx.f0.f64 >= double(INT_MAX)) ? INT_MAX : _mm_cvttsd_si32(_mm_load_sd(&ctx.f0.f64));
  Store64(base, ctx.r1.u32 + -16, ctx.f0.u64);
  ctx.r3.u64 = Load32(base, ctx.r1.u32 + -12);
  return;
}

// Filter (sub_82C62548 in Fable II).
template <class C>
[[gnu::always_inline]] inline void Filter(C& ctx, const Memory& base, const NoiseShapingBuild& build) {
  Reg temp{.u64 = 0};
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 8);
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  ctx.r11.s64 = High(build.zero_float);
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, build.zero_float);
  ctx.f0.f64 = double(temp.f32);
  if (!ctx.cr6.gt) goto loc_82C6266C;
  ctx.r7.u64 = Load32(base, ctx.r3.u32 + 36);
  ctx.r10.u64 = Load32(base, ctx.r3.u32 + 40);
  ctx.cr6.template compare<int32_t>(ctx.r10.s32, ctx.r7.s32, ctx.xer);
  if (!ctx.cr6.lt) goto loc_82C625B8;
  ctx.r11.u64 = __builtin_rotateleft64(ctx.r7.u32 | (ctx.r7.u64 << 32), 2) & 0xFFFFFFFC;
  ctx.r9.u64 = __builtin_rotateleft64(ctx.r10.u32 | (ctx.r10.u64 << 32), 2) & 0xFFFFFFFC;
loc_82C62574:
  ctx.r8.u64 = Load32(base, ctx.r3.u32 + 16);
  ctx.r10.s64 = ctx.r10.s64 + 1;
  ctx.r6.u64 = Load32(base, ctx.r3.u32 + 20);
  ctx.r7.s64 = ctx.r7.s64 + -1;
  ctx.r8.u64 = ctx.r8.u64 + ctx.r11.u64;
  ctx.r5.u64 = Load32(base, ctx.r3.u32 + 12);
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r6.u32 + ctx.r11.u32);
  ctx.f13.f64 = double(temp.f32);
  ctx.r11.s64 = ctx.r11.s64 + -4;
  temp.u32 = Load32(base, ctx.r8.u32 + 0);
  ctx.f12.f64 = double(temp.f32);
  temp.u32 = Load32(base, ctx.r5.u32 + ctx.r9.u32);
  ctx.f11.f64 = double(temp.f32);
  ctx.f10.f64 = double(float(ctx.f13.f64 + ctx.f12.f64));
  temp.f32 = float(ctx.f10.f64);
  Store32(base, ctx.r8.u32 + 0, temp.u32);
  ctx.r4.u64 = Load32(base, ctx.r3.u32 + 36);
  ctx.f0.f64 = double(float(std::fma(ctx.f11.f64, ctx.f12.f64, ctx.f0.f64)));
  ctx.r9.s64 = ctx.r9.s64 + 4;
  ctx.cr6.template compare<int32_t>(ctx.r10.s32, ctx.r4.s32, ctx.xer);
  if (ctx.cr6.lt) goto loc_82C62574;
loc_82C625B8:
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 40);
  ctx.r8.s64 = 0;
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) goto loc_82C62610;
  ctx.r11.u64 = __builtin_rotateleft64(ctx.r7.u32 | (ctx.r7.u64 << 32), 2) & 0xFFFFFFFC;
  ctx.r10.s64 = 0;
loc_82C625D0:
  ctx.r9.u64 = Load32(base, ctx.r3.u32 + 16);
  ctx.r8.s64 = ctx.r8.s64 + 1;
  ctx.r7.u64 = Load32(base, ctx.r3.u32 + 20);
  ctx.r9.u64 = ctx.r9.u64 + ctx.r11.u64;
  ctx.r6.u64 = Load32(base, ctx.r3.u32 + 12);
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r7.u32 + ctx.r11.u32);
  ctx.f13.f64 = double(temp.f32);
  ctx.r11.s64 = ctx.r11.s64 + -4;
  temp.u32 = Load32(base, ctx.r9.u32 + 0);
  ctx.f12.f64 = double(temp.f32);
  temp.u32 = Load32(base, ctx.r6.u32 + ctx.r10.u32);
  ctx.f11.f64 = double(temp.f32);
  ctx.f10.f64 = double(float(ctx.f13.f64 + ctx.f12.f64));
  temp.f32 = float(ctx.f10.f64);
  Store32(base, ctx.r9.u32 + 0, temp.u32);
  ctx.r5.u64 = Load32(base, ctx.r3.u32 + 40);
  ctx.f0.f64 = double(float(std::fma(ctx.f11.f64, ctx.f12.f64, ctx.f0.f64)));
  ctx.r10.s64 = ctx.r10.s64 + 4;
  ctx.cr6.template compare<int32_t>(ctx.r8.s32, ctx.r5.s32, ctx.xer);
  if (ctx.cr6.lt) goto loc_82C625D0;
loc_82C62610:
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 40);
  ctx.r10.u64 = Load32(base, ctx.r3.u32 + 12);
  ctx.r9.u64 = __builtin_rotateleft64(ctx.r11.u32 | (ctx.r11.u64 << 32), 2) & 0xFFFFFFFC;
  ctx.fpscr.disableFlushMode();
  temp.f32 = float(ctx.f1.f64);
  Store32(base, ctx.r9.u32 + ctx.r10.u32, temp.u32);
  ctx.r8.u64 = Load32(base, ctx.r3.u32 + 36);
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 40);
  ctx.r11.s64 = ctx.r11.s64 + 1;
  Store32(base, ctx.r3.u32 + 40, ctx.r11.u32);
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, ctx.r8.s32, ctx.xer);
  if (ctx.cr6.lt) goto loc_82C62640;
  ctx.r11.s64 = 0;
  Store32(base, ctx.r3.u32 + 40, ctx.r11.u32);
loc_82C62640:
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 16);
  ctx.r10.u64 = Load32(base, ctx.r3.u32 + 20);
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r11.u32 + 0);
  ctx.f13.f64 = double(temp.f32);
  temp.u32 = Load32(base, ctx.r10.u32 + 0);
  ctx.f12.f64 = double(temp.f32);
  ctx.f1.f64 = double(float(std::fma(ctx.f13.f64, ctx.f1.f64, ctx.f0.f64)));
  ctx.f11.f64 = double(float(ctx.f12.f64 + ctx.f13.f64));
  temp.f32 = float(ctx.f11.f64);
  Store32(base, ctx.r11.u32 + 0, temp.u32);
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 8);
  ctx.r9.s64 = ctx.r11.s64 + -1;
  Store32(base, ctx.r3.u32 + 8, ctx.r9.u32);
  return;
loc_82C6266C:
  ctx.r10.u64 = Load32(base, ctx.r3.u32 + 36);
  ctx.r5.u64 = Load32(base, ctx.r3.u32 + 40);
  ctx.cr6.template compare<int32_t>(ctx.r5.s32, ctx.r10.s32, ctx.xer);
  if (!ctx.cr6.lt) goto loc_82C626BC;
  ctx.r11.u64 = __builtin_rotateleft32(ctx.r10.u32, 0);
  ctx.r9.u64 = Load32(base, ctx.r3.u32 + 16);
  ctx.r8.u64 = __builtin_rotateleft64(ctx.r10.u32 | (ctx.r10.u64 << 32), 2) & 0xFFFFFFFC;
  ctx.r7.u64 = Load32(base, ctx.r3.u32 + 12);
  ctx.r6.u64 = __builtin_rotateleft64(ctx.r5.u32 | (ctx.r5.u64 << 32), 2) & 0xFFFFFFFC;
  ctx.r11.u64 = ctx.r11.u64 - ctx.r5.u64;
  ctx.r9.u64 = ctx.r8.u64 + ctx.r9.u64;
  ctx.r8.u64 = ctx.r6.u64 + ctx.r7.u64;
  ctx.r10.u64 = ctx.r10.u64 - ctx.r11.u64;
loc_82C626A0:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r9.u32 + 0);
  ctx.f13.f64 = double(temp.f32);
  ctx.xer.ca = ctx.r11.u32 > 0;
  ctx.r11.s64 = ctx.r11.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  temp.u32 = Load32(base, ctx.r8.u32 + 0);
  ctx.f12.f64 = double(temp.f32);
  ctx.r9.s64 = ctx.r9.s64 + -4;
  ctx.f0.f64 = double(float(std::fma(ctx.f13.f64, ctx.f12.f64, ctx.f0.f64)));
  ctx.r8.s64 = ctx.r8.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C626A0;
loc_82C626BC:
  ctx.cr6.template compare<int32_t>(ctx.r5.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) goto loc_82C626F4;
  ctx.r8.u64 = Load32(base, ctx.r3.u32 + 16);
  ctx.r10.u64 = __builtin_rotateleft64(ctx.r10.u32 | (ctx.r10.u64 << 32), 2) & 0xFFFFFFFC;
  ctx.r9.u64 = Load32(base, ctx.r3.u32 + 12);
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 40);
  ctx.r10.u64 = ctx.r10.u64 + ctx.r8.u64;
loc_82C626D8:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r10.u32 + 0);
  ctx.f13.f64 = double(temp.f32);
  ctx.xer.ca = ctx.r11.u32 > 0;
  ctx.r11.s64 = ctx.r11.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  temp.u32 = Load32(base, ctx.r9.u32 + 0);
  ctx.f12.f64 = double(temp.f32);
  ctx.r10.s64 = ctx.r10.s64 + -4;
  ctx.f0.f64 = double(float(std::fma(ctx.f13.f64, ctx.f12.f64, ctx.f0.f64)));
  ctx.r9.s64 = ctx.r9.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C626D8;
loc_82C626F4:
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 12);
  ctx.r10.u64 = __builtin_rotateleft64(ctx.r5.u32 | (ctx.r5.u64 << 32), 2) & 0xFFFFFFFC;
  ctx.fpscr.disableFlushMode();
  temp.f32 = float(ctx.f1.f64);
  Store32(base, ctx.r10.u32 + ctx.r11.u32, temp.u32);
  ctx.r9.u64 = Load32(base, ctx.r3.u32 + 36);
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 40);
  ctx.r11.s64 = ctx.r11.s64 + 1;
  Store32(base, ctx.r3.u32 + 40, ctx.r11.u32);
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, ctx.r9.s32, ctx.xer);
  if (ctx.cr6.lt) goto loc_82C62720;
  ctx.r11.s64 = 0;
  Store32(base, ctx.r3.u32 + 40, ctx.r11.u32);
loc_82C62720:
  ctx.r11.u64 = Load32(base, ctx.r3.u32 + 16);
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r11.u32 + 0);
  ctx.f13.f64 = double(temp.f32);
  ctx.f1.f64 = double(float(std::fma(ctx.f13.f64, ctx.f1.f64, ctx.f0.f64)));
  return;
}

// Copy (sub_82C605D8 in Fable II).
template <class C>
[[gnu::always_inline]] inline void Copy(C& ctx, const Memory& base) {
  Reg temp{.u64 = 0};
  ctx.cr6.template compare<uint32_t>(ctx.r3.u32, ctx.r4.u32, ctx.xer);
  if (!ctx.cr6.gt) goto loc_82C60610;
  ctx.r11.u64 = __builtin_rotateleft64(ctx.r5.u32 | (ctx.r5.u64 << 32), 2) & 0xFFFFFFFC;
  ctx.cr6.template compare<uint32_t>(ctx.r5.u32, 0, ctx.xer);
  ctx.r10.u64 = ctx.r11.u64 + ctx.r3.u64;
  ctx.r11.u64 = ctx.r11.u64 + ctx.r4.u64;
  if (ctx.cr6.eq) return;
loc_82C605F4:
  ctx.r11.s64 = ctx.r11.s64 + -4;
  ctx.r10.s64 = ctx.r10.s64 + -4;
  ctx.xer.ca = ctx.r5.u32 > 0;
  ctx.r5.s64 = ctx.r5.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r5.s32, 0, ctx.xer);
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r11.u32 + 0);
  ctx.f0.f64 = double(temp.f32);
  temp.f32 = float(ctx.f0.f64);
  Store32(base, ctx.r10.u32 + 0, temp.u32);
  if (!ctx.cr0.eq) goto loc_82C605F4;
  return;
loc_82C60610:
  ctx.cr6.template compare<uint32_t>(ctx.r5.u32, 0, ctx.xer);
  if (ctx.cr6.eq) return;
loc_82C60618:
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r4.u32 + 0);
  ctx.f0.f64 = double(temp.f32);
  ctx.xer.ca = ctx.r5.u32 > 0;
  ctx.r5.s64 = ctx.r5.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r5.s32, 0, ctx.xer);
  temp.f32 = float(ctx.f0.f64);
  Store32(base, ctx.r3.u32 + 0, temp.u32);
  ctx.r3.s64 = ctx.r3.s64 + 4;
  ctx.r4.s64 = ctx.r4.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C60618;
  return;
}

// The shaping loop's constants (the registers 82C60228 reads them from) and the generator.
struct Common {
  uint32_t state = 0, frame = 0, samples = 0;
  double draw_scale = 0, one = 0, step = 0, zero = 0, scale = 0, high = 0, low = 0, round_zero = 0, half = 0;
  bool quiet = false;
  uint32_t multiplier = 0, increment = 0;
};

// One channel run fast: its buffers and filter, the generator's state at its start, and what it leaves.
struct Lane {
  uint32_t channel = 0, out = 0, in = 0, filter = 0, line = 0, taps_at = 0;
  int32_t order = 0, index = 0;
  double y = 0;
  uint32_t draw = 0, done = 0;
  bool live = true;
  int which = 0;
  alignas(32) double taps[kMaxOrder + 4];
  alignas(32) double sums[2][kMaxOrder + 4];
  Span writes[3], reads[3];
};

inline bool Finite(double v) { return (std::bit_cast<uint64_t>(v) & 0x7FF0000000000000ull) != 0x7FF0000000000000ull; }

// The generator advanced by n draws: s -> a s + c composed n times (multiplier and increment doubled up).
inline uint32_t Jump(uint32_t s, uint32_t a, uint32_t c, uint64_t n) {
  uint32_t total_a = 1, total_c = 0;
  while (n) {
    if (n & 1) total_a *= a, total_c = total_c * a + c;
    c = c * a + c, a *= a, n >>= 1;
  }
  return total_a * s + total_c;
}

// Sets a lane up for its channel: false when the filter ramps, its order or index is out of the engine's range, a
// range a sample writes is read or written by another range of its own or of the shaping loop (the outputs may lie
// over the inputs: each sample's input is read before its output is written, here as there), or the filter's
// coefficients, delay line or last output are not finite.
inline bool Prepare(const Memory& m, const NoiseShapingBuild& build, const Common& k, Lane& lane) {
  const uint32_t bytes = 4 * k.samples;
  if (!xdk::IsPlainMemory(lane.out, bytes) || !xdk::IsPlainMemory(lane.in, bytes) || !Finite(lane.y)) return false;
  lane.order = 0, lane.index = 0;
  if (lane.filter) {
    if (!xdk::IsPlainMemory(lane.filter, kFilterBytes) || int32_t(Load32(m, lane.filter + 8)) > 0) return false;
    lane.order = int32_t(Load32(m, lane.filter + 36)), lane.index = int32_t(Load32(m, lane.filter + 40));
    if (lane.order < 0 || lane.order > kMaxOrder || lane.index < 0 || lane.index >= (lane.order ? lane.order : 1)) {
      return false;
    }
    lane.line = Load32(m, lane.filter + 12), lane.taps_at = Load32(m, lane.filter + 16);
    if (!xdk::IsPlainMemory(lane.line, 4 * uint32_t(lane.order ? lane.order : 1)) ||
        !xdk::IsPlainMemory(lane.taps_at, 4 * uint32_t(lane.order + 1))) {
      return false;
    }
  }
  const uint32_t line_bytes = lane.filter ? 4 * uint32_t(lane.order ? lane.order : 1) : 0;
  const uint32_t tap_bytes = lane.filter ? 4 * uint32_t(lane.order + 1) : 0;
  lane.writes[0] = {lane.out, bytes}, lane.writes[1] = {lane.line, line_bytes};
  lane.writes[2] = {lane.filter + 40, lane.filter ? 4u : 0u};
  lane.reads[0] = {lane.in, bytes}, lane.reads[1] = {lane.taps_at, tap_bytes};
  lane.reads[2] = {lane.filter, lane.filter ? 40u : 0u};
  // What the loop itself writes (the generator, the frame's temporaries: the two draws and the rounded value at +80,
  // the rounding's 8 bytes 16 under r1) and reads (the flags and the generator's constants, the rounding's constants,
  // the filter's 0.0f).
  const Span loop_writes[] = {{k.state + 68, 4}, {k.frame + 80, 24}, {k.frame - 16, 8}};
  const Span loop_reads[] = {{k.state + 56, 12}, {build.zero, 8}, {build.half, 8}, {build.zero_float, 4}};
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      if ((i || j) && Overlap(lane.writes[i], lane.reads[j])) return false;
      if (j > i && Overlap(lane.writes[i], lane.writes[j])) return false;
      if (Overlap(lane.writes[i], loop_writes[j]) || Overlap(loop_writes[j], lane.reads[i])) return false;
    }
    for (const Span& r : loop_reads) {
      if (Overlap(lane.writes[i], r)) return false;
    }
  }
  for (int32_t j = 0; lane.filter && j <= lane.order; ++j) {
    lane.taps[j] = std::bit_cast<float>(Load32(m, lane.taps_at + 4 * uint32_t(j)));
    if (!Finite(lane.taps[j])) return false;
  }
  for (int32_t j = lane.order + 1; j < kMaxOrder + 4; ++j) lane.taps[j] = 0;
  for (int32_t j = 0; j < kMaxOrder + 4; ++j) lane.sums[0][j] = lane.sums[1][j] = 0;
  // The partial sums of the next N outputs from the delay line, oldest first.
  for (int32_t t = 0; t < lane.order; ++t) {
    const int32_t at = lane.index + t < lane.order ? lane.index + t : lane.index + t - lane.order;
    const double x = std::bit_cast<float>(Load32(m, lane.line + 4 * uint32_t(at)));
    if (!Finite(x)) return false;
    for (int32_t j = 0; j <= t; ++j) lane.sums[0][j] = double(float(lane.sums[0][j] + lane.taps[lane.order + j - t] * x));
  }
  lane.which = 0, lane.done = 0, lane.live = true;
  return true;
}

// Whether two lanes are apart: nothing one writes is read or written by the other.
inline bool Apart(const Lane& a, const Lane& b) {
  for (const Span& w : a.writes) {
    for (int j = 0; j < 3; ++j) {
      if (Overlap(w, b.writes[j]) || Overlap(w, b.reads[j])) return false;
    }
  }
  for (const Span& w : b.writes) {
    for (const Span& r : a.reads) {
      if (Overlap(w, r)) return false;
    }
  }
  return true;
}

// Sample i of a lane; false (nothing written) when its shaped value or error is not finite.
[[gnu::always_inline]] inline bool Step(const Memory& m, const Common& k, Lane& lane, uint32_t i) {
#pragma clang fp contract(off)
  const double shaped = double(std::bit_cast<float>(Load32(m, lane.in + 4 * i))) - lane.y;
  if (!Finite(shaped)) return false;
  const uint32_t first_draw = k.multiplier * lane.draw + k.increment;
  const uint32_t second_draw = k.multiplier * first_draw + k.increment;
  const double first = double(first_draw) * k.draw_scale;
  const double dither = k.quiet ? k.zero : (std::fma(double(second_draw), k.draw_scale, first) - k.one) * k.step;
  const double v = (dither + shaped) * k.scale;
  const double t = v > k.round_zero ? v + k.half : v - k.half;
  const int32_t q = std::isnan(t) ? int32_t(0x80000000u) : t >= double(INT_MAX) ? INT_MAX : _mm_cvttsd_si32(_mm_set_sd(t));
  double quantized = double(q) * k.step;
  double y = k.zero;
  if (lane.filter) {
    const float error = float(quantized - shaped);
    if (!Finite(error)) return false;
    const double e = error;
    Store32(m, lane.line + 4 * uint32_t(lane.index), std::bit_cast<uint32_t>(error));
    if (++lane.index >= lane.order) lane.index = 0;
    const double* __restrict now = lane.sums[lane.which];
    double* __restrict next = lane.sums[lane.which ^ 1];
    y = double(float(now[0] + lane.taps[0] * e));
    for (int32_t j = 0; j < lane.order; ++j) next[j] = double(float(now[j + 1] + lane.taps[j + 1] * e));
    lane.which ^= 1;
  }
  lane.draw = second_draw;
  lane.y = k.quiet ? k.zero : y;
  if (quantized > k.high) {
    quantized = k.high;
  } else if (quantized < k.low) {
    quantized = k.low;
  }
  Store32(m, lane.out + 4 * i, std::bit_cast<uint32_t>(float(quantized)));
  lane.done = i + 1;
  return true;
}

// The lanes side by side, sample by sample (each channel's samples are a chain; the channels' chains overlap).
[[gnu::always_inline]] inline void RunLanes(const Memory& m, const Common& k, Lane* lanes, int count) {
  for (uint32_t i = 0; i < k.samples; ++i) {
    bool any = false;
    for (int l = 0; l < count; ++l) {
      if (lanes[l].live) lanes[l].live = Step(m, k, lanes[l], i), any |= lanes[l].live;
    }
    if (!any) break;
  }
  for (int l = 0; l < count; ++l) {
    if (lanes[l].done && lanes[l].filter) Store32(m, lanes[l].filter + 40, uint32_t(lanes[l].index));
  }
}
__attribute__((target("fma"))) inline void RunLanesFused(const Memory& m, const Common& k, Lane* lanes, int count) {
  RunLanes(m, k, lanes, count);
}
inline void RunLanesPlain(const Memory& m, const Common& k, Lane* lanes, int count) { RunLanes(m, k, lanes, count); }

// What a call's channels run fast left for the statements: by channel, the samples done, the filter's last output and
// the generator's state after them (written when the statements reach the channel).
struct Pending {
  uint32_t covered = 0;  // bit c: channel c was run
  uint32_t samples = 0;
  uint32_t done[kMaxChannels] = {};
  uint32_t draw[kMaxChannels] = {};
  double y[kMaxChannels] = {};
};

template <class C>
inline void Apply(C& ctx, const Memory& m, uint32_t state, uint32_t done, uint32_t draw, double y) {
  if (!done) return;
  Store32(m, state + 68, draw);
  ctx.f1.f64 = y;
  ctx.r30.u64 = uint64_t(ctx.r30.s64 + 4 * int64_t(done));
  ctx.r28.s64 = ctx.r28.s64 - int64_t(done);
  g_fast_samples.fetch_add(done, std::memory_order_relaxed);
}

// At the shaping loop's head (82C60228), with more than one sample left. At a channel's first sample, this channel
// and the ones after it (their generator's start jumped ahead by two draws a sample of each channel before) run side
// by side, all but their last sample, when every one can and no two share a range; else this channel alone. A
// channel run so before its turn gets its results here: r30, r28 and f1 stepped as the loop steps them, the
// generator's state as its samples leave it (the other registers its samples set are set again by its last sample,
// which the statements run). False when the filter still ramps (the loop's next sample tries again).
template <class C>
inline bool FastSamplesHook(C& ctx, const Memory& m, const NoiseShapingBuild& build, Pending& pending) {
  if (g_force_statements.load(std::memory_order_relaxed)) return true;
  const uint32_t channel = ctx.r20.u32, state = ctx.r31.u32;
  if (channel < uint32_t(kMaxChannels) && (pending.covered >> channel & 1)) {
    if (ctx.r28.u32 == pending.samples + 1) {
      Apply(ctx, m, state, pending.done[channel], pending.draw[channel], pending.y[channel]);
    }
    return true;
  }
  const uint32_t filter = ctx.r22.u32;
  if (filter && xdk::IsPlainMemory(filter + 8, 4) && int32_t(Load32(m, filter + 8)) > 0) return false;
  if (!xdk::IsPlainMemory(state, kStateBytes)) return true;
  Common k;
  k.state = state, k.frame = ctx.r1.u32, k.samples = ctx.r28.u32 - 1;
  k.draw_scale = ctx.f28.f64, k.one = ctx.f27.f64, k.step = ctx.f29.f64, k.zero = ctx.f25.f64;
  k.scale = ctx.f26.f64, k.high = ctx.f23.f64, k.low = ctx.f24.f64;
  if (k.samples > kMaxSamples || !Finite(k.step) || !Finite(k.scale)) return true;
  k.round_zero = std::bit_cast<double>(Load64(m, build.zero)), k.half = std::bit_cast<double>(Load64(m, build.half));
  k.quiet = int32_t(Load32(m, state + 56)) != 0;
  k.multiplier = Load32(m, state + 60), k.increment = Load32(m, state + 64);
  const uint32_t start = Load32(m, state + 68);
  Lane lanes[kMaxChannels];
  int count = 0;
  lanes[0].channel = channel, lanes[0].out = ctx.r30.u32, lanes[0].in = ctx.r27.u32 + ctx.r30.u32;
  lanes[0].filter = filter, lanes[0].y = ctx.f1.f64, lanes[0].draw = start;
  if (!Prepare(m, build, k, lanes[0])) return true;
  count = 1;
  // The channels after this one, from their first sample, when this one starts from its own first.
  const int32_t channels = int32_t(Load32(m, state));
  const uint32_t whole = ctx.r23.u32;
  if (ctx.r28.u32 == whole && channels <= kMaxChannels && int32_t(channel) < channels &&
      xdk::IsPlainMemory(ctx.r24.u32, 4 * uint32_t(channels - int32_t(channel))) &&
      xdk::IsPlainMemory(ctx.r26.u32, 4 * uint32_t(channels - int32_t(channel))) &&
      xdk::IsPlainMemory(ctx.r25.u32, 8 * uint32_t(channels - int32_t(channel)))) {
    bool all = true;
    for (int32_t c = int32_t(channel) + 1; all && c < channels; ++c) {
      const uint32_t at = uint32_t(c) - channel;
      Lane& lane = lanes[count];
      lane.channel = uint32_t(c);
      lane.out = Load32(m, ctx.r26.u32 + 4 * at);
      lane.in = Load32(m, ctx.r21.u32 + ctx.r26.u32 + 4 * at);
      lane.filter = Load32(m, ctx.r24.u32 + 4 * at);
      lane.y = std::bit_cast<double>(Load64(m, ctx.r25.u32 + 8 * at));
      lane.draw = Jump(start, k.multiplier, k.increment, 2ull * whole * at);
      all = Prepare(m, build, k, lane);
      for (int l = 0; all && l < count; ++l) all = Apart(lanes[l], lane);
      // The y the next channels start from and their pointers: not written by any lane.
      const Span channel_words[] = {{ctx.r25.u32 + 8 * at, 8}, {ctx.r26.u32 + 4 * at, 4}, {ctx.r24.u32 + 4 * at, 4},
                                    {ctx.r21.u32 + ctx.r26.u32 + 4 * at, 4}};
      for (int l = 0; all && l <= count; ++l) {
        for (const Span& w : lanes[l].writes) {
          for (const Span& s : channel_words) all = all && !Overlap(w, s);
        }
      }
      if (all) ++count;
    }
    // The channels' last outputs, kept in the state between calls: the statements read each at its channel's start
    // and write it at its end.
    const Span outputs{ctx.r25.u32, 8 * uint32_t(channels - int32_t(channel))};
    for (int l = 0; all && l < count; ++l) {
      for (int j = 0; j < 3; ++j) all = all && !Overlap(lanes[l].writes[j], outputs) && !Overlap(lanes[l].reads[j], outputs);
    }
    if (!all) count = 1;
  }
  if (xdk::ppc_model::detail::kHostHasFma) {
    RunLanesFused(m, k, lanes, count);
  } else {
    RunLanesPlain(m, k, lanes, count);
  }
  if (count > 1) g_parallel_channels.fetch_add(uint64_t(count - 1), std::memory_order_relaxed);
  pending.samples = k.samples;
  for (int l = 1; l < count; ++l) {
    const uint32_t c = lanes[l].channel;
    pending.covered |= 1u << c;
    pending.done[c] = lanes[l].done, pending.draw[c] = lanes[l].draw, pending.y[c] = lanes[l].y;
  }
  Apply(ctx, m, state, lanes[0].done, lanes[0].draw, lanes[0].y);
  return true;
}

}  // namespace noise_shaping

// One call of the block function on `ctx` (r1, r3 to r6 its arguments, lr its return address), as the title's code
// leaves the registers and memory. The caller first checks NoiseShapingPlanned.
template <class C>
inline void NoiseShapeBlock(C& ctx, const Memory& base, const NoiseShapingBuild& build) {
  using namespace noise_shaping;
  Reg temp{.u64 = 0};
  uint32_t ea{};
  bool fast_done = false;
  Pending pending;
  ctx.r12.u64 = ctx.lr;
  ctx.lr = 0x82C60188;
  SaveGprLr(ctx, base, 20);
  ctx.r12.s64 = ctx.r1.s64 + -104;
  ctx.lr = 0x82C60190;
  SaveFpr(ctx, base, 23);
  ea = -288 + ctx.r1.u32;
  Store32(base, ea, ctx.r1.u32);
  ctx.r1.u32 = ea;
  ctx.r31.u64 = ctx.r3.u64;
  ctx.r11.s64 = High(build.two);
  ctx.r10.s64 = High(build.one);
  ctx.r23.u64 = ctx.r6.u64;
  ctx.fpscr.disableFlushMode();
  ctx.f13.u64 = Load64(base, ctx.r31.u32 + 72);
  ctx.r9.u64 = Load32(base, ctx.r31.u32 + 52);
  ctx.f0.u64 = Load64(base, build.two);
  ctx.r11.u64 = Load32(base, ctx.r31.u32 + 0);
  ctx.f29.f64 = ctx.f0.f64 / ctx.f13.f64;
  ctx.f27.u64 = Load64(base, build.one);
  ctx.cr6.template compare<int32_t>(ctx.r9.s32, 0, ctx.xer);
  ctx.f23.f64 = ctx.f27.f64 - ctx.f29.f64;
  if (ctx.cr6.eq) goto loc_82C60330;
  ctx.r20.s64 = 0;
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) goto loc_82C60368;
  ctx.r11.s64 = High(build.minus_one);
  ctx.r10.s64 = High(build.zero);
  ctx.r9.s64 = High(build.draw_scale);
  ctx.r26.u64 = ctx.r5.u64;
  ctx.r25.s64 = ctx.r31.s64 + 88;
  ctx.f24.u64 = Load64(base, build.minus_one);
  ctx.r24.s64 = ctx.r31.s64 + 8;
  ctx.f25.u64 = Load64(base, build.zero);
  ctx.r21.u64 = ctx.r4.u64 - ctx.r5.u64;
  ctx.f28.u64 = Load64(base, build.draw_scale);
loc_82C601FC:
  fast_done = false;
  ctx.r10.u64 = Load32(base, ctx.r21.u32 + ctx.r26.u32);
  ctx.fpscr.disableFlushMode();
  ctx.f1.u64 = Load64(base, ctx.r25.u32 + 0);
  ctx.r11.u64 = Load32(base, ctx.r26.u32 + 0);
  ctx.cr6.template compare<int32_t>(ctx.r23.s32, 0, ctx.xer);
  ctx.r22.u64 = Load32(base, ctx.r24.u32 + 0);
  if (!ctx.cr6.gt) goto loc_82C60300;
  ctx.r29.s64 = ctx.r31.s64 + 60;
  ctx.f26.f64 = ctx.f27.f64 / ctx.f29.f64;
  ctx.r30.u64 = ctx.r11.u64;
  ctx.r27.u64 = ctx.r10.u64 - ctx.r11.u64;
  ctx.r28.u64 = ctx.r23.u64;
loc_82C60228:
  if (!fast_done && ctx.r28.s32 > 1) fast_done = FastSamplesHook(ctx, base, build, pending);
  ctx.fpscr.disableFlushMode();
  temp.u32 = Load32(base, ctx.r27.u32 + ctx.r30.u32);
  ctx.f0.f64 = double(temp.f32);
  ctx.r3.u64 = ctx.r29.u64;
  ctx.f30.f64 = ctx.f0.f64 - ctx.f1.f64;
  ctx.lr = 0x82C60238;
  Draw(ctx, base);
  ctx.r11.u64 = ctx.r3.u64 & 0xFFFFFFFF;
  ctx.r3.u64 = ctx.r29.u64;
  Store64(base, ctx.r1.u32 + 80, ctx.r11.u64);
  ctx.fpscr.disableFlushMode();
  ctx.f13.u64 = Load64(base, ctx.r1.u32 + 80);
  ctx.f12.f64 = double(ctx.f13.s64);
  ctx.f31.f64 = ctx.f12.f64 * ctx.f28.f64;
  ctx.lr = 0x82C60254;
  Draw(ctx, base);
  ctx.r10.u64 = ctx.r3.u64 & 0xFFFFFFFF;
  ctx.r9.u64 = Load32(base, ctx.r31.u32 + 56);
  Store64(base, ctx.r1.u32 + 88, ctx.r10.u64);
  ctx.fpscr.disableFlushMode();
  ctx.f11.u64 = Load64(base, ctx.r1.u32 + 88);
  ctx.f10.f64 = double(ctx.f11.s64);
  ctx.cr6.template compare<int32_t>(ctx.r9.s32, 0, ctx.xer);
  ctx.f9.f64 = std::fma(ctx.f10.f64, ctx.f28.f64, ctx.f31.f64);
  ctx.f8.f64 = ctx.f9.f64 - ctx.f27.f64;
  ctx.f0.f64 = ctx.f8.f64 * ctx.f29.f64;
  if (ctx.cr6.eq) goto loc_82C60280;
  ctx.f0.f64 = ctx.f25.f64;
loc_82C60280:
  ctx.fpscr.disableFlushMode();
  ctx.f0.f64 = ctx.f0.f64 + ctx.f30.f64;
  ctx.f1.f64 = ctx.f0.f64 * ctx.f26.f64;
  ctx.lr = 0x82C6028C;
  Round(ctx, base, build);
  ctx.r11.s64 = ctx.r3.s32;
  ctx.cr6.template compare<uint32_t>(ctx.r22.u32, 0, ctx.xer);
  Store64(base, ctx.r1.u32 + 96, ctx.r11.u64);
  ctx.fpscr.disableFlushMode();
  ctx.f13.u64 = Load64(base, ctx.r1.u32 + 96);
  ctx.f12.f64 = double(ctx.f13.s64);
  ctx.f31.f64 = ctx.f12.f64 * ctx.f29.f64;
  if (ctx.cr6.eq) goto loc_82C602BC;
  ctx.f0.f64 = ctx.f31.f64 - ctx.f30.f64;
  ctx.r3.u64 = ctx.r22.u64;
  ctx.f1.f64 = double(float(ctx.f0.f64));
  ctx.lr = 0x82C602B8;
  Filter(ctx, base, build);
  goto loc_82C602C0;
loc_82C602BC:
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = ctx.f25.f64;
loc_82C602C0:
  ctx.r11.u64 = Load32(base, ctx.r31.u32 + 56);
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  if (ctx.cr6.eq) goto loc_82C602D0;
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = ctx.f25.f64;
loc_82C602D0:
  ctx.fpscr.disableFlushMode();
  ctx.cr6.compare(ctx.f31.f64, ctx.f23.f64);
  if (!ctx.cr6.gt) goto loc_82C602E0;
  ctx.f31.f64 = ctx.f23.f64;
  goto loc_82C602EC;
loc_82C602E0:
  ctx.fpscr.disableFlushMode();
  ctx.cr6.compare(ctx.f31.f64, ctx.f24.f64);
  if (!ctx.cr6.lt) goto loc_82C602EC;
  ctx.f31.f64 = ctx.f24.f64;
loc_82C602EC:
  ctx.fpscr.disableFlushMode();
  ctx.f0.f64 = double(float(ctx.f31.f64));
  temp.f32 = float(ctx.f0.f64);
  Store32(base, ctx.r30.u32 + 0, temp.u32);
  ctx.xer.ca = ctx.r28.u32 > 0;
  ctx.r28.s64 = ctx.r28.s64 + -1;
  ctx.cr0.template compare<int32_t>(ctx.r28.s32, 0, ctx.xer);
  ctx.r30.s64 = ctx.r30.s64 + 4;
  if (!ctx.cr0.eq) goto loc_82C60228;
loc_82C60300:
  ctx.r20.s64 = ctx.r20.s64 + 1;
  ctx.fpscr.disableFlushMode();
  Store64(base, ctx.r25.u32 + 0, ctx.f1.u64);
  ctx.r11.u64 = Load32(base, ctx.r31.u32 + 0);
  ctx.r25.s64 = ctx.r25.s64 + 8;
  ctx.r26.s64 = ctx.r26.s64 + 4;
  ctx.r24.s64 = ctx.r24.s64 + 4;
  ctx.cr6.template compare<int32_t>(ctx.r20.s32, ctx.r11.s32, ctx.xer);
  if (ctx.cr6.lt) goto loc_82C601FC;
  ctx.r1.s64 = ctx.r1.s64 + 288;
  ctx.r12.s64 = ctx.r1.s64 + -104;
  ctx.lr = 0x82C6032C;
  RestFpr(ctx, base, 23);
  RestGprLr(ctx, base, 20);
  return;
loc_82C60330:
  ctx.r29.s64 = 0;
  ctx.cr6.template compare<int32_t>(ctx.r11.s32, 0, ctx.xer);
  if (!ctx.cr6.gt) goto loc_82C60368;
  ctx.r30.u64 = ctx.r5.u64;
  ctx.r28.u64 = ctx.r4.u64 - ctx.r5.u64;
loc_82C60344:
  ctx.r5.u64 = ctx.r23.u64;
  ctx.r4.u64 = Load32(base, ctx.r30.u32 + ctx.r28.u32);
  ctx.r3.u64 = Load32(base, ctx.r30.u32 + 0);
  ctx.lr = 0x82C60354;
  Copy(ctx, base);
  ctx.r11.u64 = Load32(base, ctx.r31.u32 + 0);
  ctx.r29.s64 = ctx.r29.s64 + 1;
  ctx.r30.s64 = ctx.r30.s64 + 4;
  ctx.cr6.template compare<int32_t>(ctx.r29.s32, ctx.r11.s32, ctx.xer);
  if (ctx.cr6.lt) goto loc_82C60344;
loc_82C60368:
  ctx.r1.s64 = ctx.r1.s64 + 288;
  ctx.r12.s64 = ctx.r1.s64 + -104;
  ctx.lr = 0x82C60374;
  RestFpr(ctx, base, 23);
  RestGprLr(ctx, base, 20);
  return;
}

}  // namespace any360::engines::lionhead
