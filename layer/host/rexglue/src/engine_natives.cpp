#include "any360/host/engine_natives.h"
#include "any360/host/guest_fpscr.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/xmemory.h>

#include <atomic>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

REXCVAR_DECLARE(bool, any360_xdk_natives);
REXCVAR_DECLARE(bool, any360_xdk_verify);
REXCVAR_DECLARE(std::string, any360_xdk_skip);

namespace any360::host::rexglue::engines {

namespace {

namespace lh = any360::engines::lionhead;
constexpr uint32_t kFunctions = uint32_t(Function::kCount);
constexpr const char* kNames[kFunctions] = {"LionheadHuffmanDxt1Image", "LionheadHuffmanAlphaImage",
                                            "LionheadNoiseShapeBlock", "LionheadEnvelope", "LionheadClamp"};

enum class Mode : uint32_t { kNative, kOriginal, kVerify };

struct Counters {
  std::atomic<uint64_t> calls{0}, declined_r5{0}, declined{0}, verified{0}, different{0};
};
Counters g_counts[kFunctions];
uint64_t g_reported[kFunctions][5] = {};
std::mutex g_report_lock;

any360::xdk::Memory g_memory;
Mode g_modes[kFunctions] = {};

std::atomic<bool> g_resolved{false};
// The last noise-shaping call's shape: channels << 48 | the first filter's taps (0: none or shaping off) << 32 | samples.
std::atomic<uint64_t> g_noise_shape{0};
// The envelope follower's and the clamp's calls: the last call's channels << 32 | samples, and the most samples seen.
std::atomic<uint64_t> g_envelope_shape{0}, g_clamp_shape{0};
std::atomic<uint32_t> g_envelope_most{0}, g_clamp_most{0};
void NoteShape(std::atomic<uint64_t>& shape, std::atomic<uint32_t>& most, uint32_t channels, uint32_t samples) {
  shape.store(uint64_t(channels) << 32 | samples, std::memory_order_relaxed);
  uint32_t seen = most.load(std::memory_order_relaxed);
  while (int32_t(samples) > int32_t(seen) && !most.compare_exchange_weak(seen, samples, std::memory_order_relaxed)) {
  }
}

Mode ModeOf(Function f, uint8_t* base) {
  if (!g_resolved.load(std::memory_order_acquire)) [[unlikely]] {
    std::lock_guard<std::mutex> lock(g_report_lock);
    if (!g_resolved.load(std::memory_order_relaxed)) Resolve(base);
  }
  return g_modes[uint32_t(f)];
}

// The registers a caller of the decoders can read after the call: the non-volatile ones, and the floating-point
// control bits the guest owns (the alpha decoder's level setup clears the flush mode).
constexpr PPCRegister PPCContext::* kNonVolatile[] = {
    &PPCContext::r1, &PPCContext::r2, &PPCContext::r13, &PPCContext::r14, &PPCContext::r15, &PPCContext::r16,
    &PPCContext::r17, &PPCContext::r18, &PPCContext::r19, &PPCContext::r20, &PPCContext::r21, &PPCContext::r22,
    &PPCContext::r23, &PPCContext::r24, &PPCContext::r25, &PPCContext::r26, &PPCContext::r27, &PPCContext::r28,
    &PPCContext::r29, &PPCContext::r30, &PPCContext::r31, &PPCContext::f14, &PPCContext::f15, &PPCContext::f16,
    &PPCContext::f17, &PPCContext::f18, &PPCContext::f19, &PPCContext::f20, &PPCContext::f21, &PPCContext::f22,
    &PPCContext::f23, &PPCContext::f24, &PPCContext::f25, &PPCContext::f26, &PPCContext::f27, &PPCContext::f28,
    &PPCContext::f29, &PPCContext::f30, &PPCContext::f31};
constexpr const char* kNonVolatileNames[] = {
    "r1", "r2", "r13", "r14", "r15", "r16", "r17", "r18", "r19", "r20", "r21", "r22", "r23", "r24", "r25", "r26",
    "r27", "r28", "r29", "r30", "r31", "f14", "f15", "f16", "f17", "f18", "f19", "f20", "f21", "f22", "f23", "f24",
    "f25", "f26", "f27", "f28", "f29", "f30", "f31"};
const char* RegisterDifference(const PPCContext& a, const PPCContext& b) {
  for (size_t i = 0; i < std::size(kNonVolatile); ++i) {
    if ((a.*kNonVolatile[i]).u64 != (b.*kNonVolatile[i]).u64) return kNonVolatileNames[i];
  }
  constexpr uint32_t mask = kGuestFpscrMask<PPCFPSCRRegister>;
  if ((a.fpscr.csr & mask) != (b.fpscr.csr & mask)) return "fpscr";
  return nullptr;
}

struct Saved {
  std::vector<std::pair<uint32_t, std::vector<uint8_t>>> ranges;
  void Take(uint64_t begin, uint64_t end) {
    ranges.emplace_back(uint32_t(begin), std::vector<uint8_t>(g_memory.Host(uint32_t(begin)),
                                                              g_memory.Host(uint32_t(begin)) + (end - begin)));
  }
  void Put() const {
    for (const auto& [at, bytes] : ranges) std::memcpy(g_memory.Host(at), bytes.data(), bytes.size());
  }
};

// `native(ctx, plan)`: the native on the registers (writing nothing, and giving the ranges it would write, when `plan`
// is set); false when it declines. `frame`: the bytes below r1 the native reads (the caller's tree builder's locals).
template <class Native>
void Run(Function f, PPCContext& ctx, uint8_t* base, GuestFunction original, const LionheadHuffmanBuild& build,
         uint32_t frame, Native native) {
  Counters& c = g_counts[uint32_t(f)];
  c.calls.fetch_add(1, std::memory_order_relaxed);
  const Mode mode = ModeOf(f, base);
  if (mode == Mode::kOriginal) {
    original(ctx, base);
    return;
  }
  if (LionheadHuffmanCallerReadsR5(g_memory, ctx, build)) {
    c.declined_r5.fetch_add(1, std::memory_order_relaxed);
    original(ctx, base);
    return;
  }
  if (mode == Mode::kNative) {
    if (!native(ctx, nullptr)) {
      c.declined.fetch_add(1, std::memory_order_relaxed);
      original(ctx, base);
    }
    return;
  }
  lh::huffman::Ranges plan;
  if (!native(ctx, &plan)) {
    c.declined.fetch_add(1, std::memory_order_relaxed);
    original(ctx, base);
    return;
  }
  // Both sides from the call's memory: the title's code, then the native on the same bytes; the title's result stands.
  Saved before, after;
  const uint32_t r1 = ctx.r1.u32;
  before.Take(r1 - frame, r1);
  for (int i = 0; i < plan.writes; ++i) before.Take(plan.written[i].begin, plan.written[i].end);
  const PPCContext entry = ctx;
  original(ctx, base);
  for (int i = 0; i < plan.writes; ++i) after.Take(plan.written[i].begin, plan.written[i].end);
  before.Put();
  PPCContext side = entry;
  const bool taken = native(side, nullptr);
  const char* differs = taken ? RegisterDifference(ctx, side) : "declined on the second try";
  uint32_t at = 0;
  for (size_t i = 0; taken && !differs && i < after.ranges.size(); ++i) {
    const auto& [begin, bytes] = after.ranges[i];
    const uint8_t* now = g_memory.Host(begin);
    for (size_t k = 0; k < bytes.size(); ++k) {
      if (now[k] != bytes[k]) {
        differs = "memory", at = begin + uint32_t(k);
        break;
      }
    }
  }
  after.Put();
  ctx.fpscr.setcsr(ctx.fpscr.csr);
  c.verified.fetch_add(1, std::memory_order_relaxed);
  if (differs && c.different.fetch_add(1, std::memory_order_relaxed) < 20) {
    REXLOG_WARN("Any360 engines: {}: r3 {:08X} r4 {:08X} lr {:08X}: the native differs ({}{})", kNames[uint32_t(f)],
                entry.r3.u32, entry.r4.u32, uint32_t(entry.lr), differs, at ? fmt::format(" at {:08X}", at) : "");
  }
}

// Every register the block function and its callees write (it is a leaf as its callers see it: volatile ones
// included, since its one caller's later callees are not all known), and the guest's control bits.
const char* AllRegisterDifference(const PPCContext& a, const PPCContext& b) {
  static constexpr const char* kGprNames[] = {"r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11",
                                              "r12", "r13", "r14", "r15", "r16", "r17", "r18", "r19", "r20", "r21",
                                              "r22", "r23", "r24", "r25", "r26", "r27", "r28", "r29", "r30", "r31"};
  static constexpr const char* kFprNames[] = {"f0", "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10", "f11",
                                              "f12", "f13", "f14", "f15", "f16", "f17", "f18", "f19", "f20", "f21",
                                              "f22", "f23", "f24", "f25", "f26", "f27", "f28", "f29", "f30", "f31"};
  for (int n = 0; n < 32; ++n) {
    if (any360::xdk::ppc_model::GprOf(const_cast<PPCContext&>(a), n).u64 !=
        any360::xdk::ppc_model::GprOf(const_cast<PPCContext&>(b), n).u64) {
      return kGprNames[n];
    }
    if (any360::xdk::ppc_model::FprOf(const_cast<PPCContext&>(a), n).u64 !=
        any360::xdk::ppc_model::FprOf(const_cast<PPCContext&>(b), n).u64) {
      return kFprNames[n];
    }
  }
  const PPCCRRegister* ca[] = {&a.cr0, &a.cr1, &a.cr2, &a.cr3, &a.cr4, &a.cr5, &a.cr6, &a.cr7};
  const PPCCRRegister* cb[] = {&b.cr0, &b.cr1, &b.cr2, &b.cr3, &b.cr4, &b.cr5, &b.cr6, &b.cr7};
  static constexpr const char* kCrNames[] = {"cr0", "cr1", "cr2", "cr3", "cr4", "cr5", "cr6", "cr7"};
  for (int n = 0; n < 8; ++n) {
    if (ca[n]->raw() != cb[n]->raw()) return kCrNames[n];
  }
  if (a.xer.so != b.xer.so || a.xer.ov != b.xer.ov || a.xer.ca != b.xer.ca) return "xer";
  if (a.lr != b.lr) return "lr";
  if (a.ctr.u64 != b.ctr.u64) return "ctr";
  if ((a.fpscr.csr ^ b.fpscr.csr) & kGuestFpscrMask<PPCFPSCRRegister>) return "fpscr";
  return nullptr;
}

}  // namespace

void Resolve(uint8_t* base) {
  g_memory.base = base;
  g_memory.physical_offset = uint32_t(rex::memory::GuestPtr<uint8_t*>(base, 0xE0000000u) - (base + 0xE0000000u));
  const std::string skip = "," + REXCVAR_GET(any360_xdk_skip) + ",";
  for (uint32_t i = 0; i < kFunctions; ++i) {
    g_modes[i] = !REXCVAR_GET(any360_xdk_natives) || skip.find("," + std::string(kNames[i]) + ",") != std::string::npos
                     ? Mode::kOriginal
                 : REXCVAR_GET(any360_xdk_verify) ? Mode::kVerify
                                                  : Mode::kNative;
    REXLOG_INFO("Any360 engines: {} runs {}", kNames[i],
                g_modes[i] == Mode::kOriginal ? "its own code"
                : g_modes[i] == Mode::kVerify ? "both ways, compared (any360_xdk_verify)"
                                              : "as a host routine");
  }
  g_resolved.store(true, std::memory_order_release);
}

bool LionheadHuffmanCallerReadsR5(const any360::xdk::Memory& m, const PPCContext& ctx, const LionheadHuffmanBuild& build) {
  const uint32_t lr = uint32_t(ctx.lr);
  bool known = false;
  for (const uint32_t r : build.returns) known |= r == lr;
  if (!known) return true;
  if (ctx.r20.u32 != 0) return false;
  const uint32_t format_at = ctx.r1.u32 + build.format_offset;
  if (!any360::xdk::IsPlainMemory(format_at, 4)) return true;
  const uint32_t format = lh::huffman::Load32(m, format_at);
  if (format < 1 || format > 3) return false;
  if (!any360::xdk::IsPlainMemory(ctx.r19.u32 + 12, 4)) return true;
  const uint32_t type = lh::huffman::Load32(m, ctx.r19.u32 + 12) - 1;
  return type < 32 && (build.r5_types >> type & 1);
}

void LionheadHuffmanDxt1Image(PPCContext& ctx, uint8_t* base, GuestFunction original, const LionheadHuffmanBuild& build) {
  Run(Function::kLionheadHuffmanDxt1Image, ctx, base, original, build,
      lh::huffman::kDxt1Frame + lh::huffman::kTreeFrame, [&](PPCContext& c, lh::huffman::Ranges* plan) {
        return lh::HuffmanDxt1Image(g_memory, build.image, c.r1.u32, c.r3.u32, c.r4.u32, c.r7.u32, c.r8.u32,
                                    c.r9.u32, c.r10.u32, plan);
      });
}

void LionheadHuffmanAlphaImage(PPCContext& ctx, uint8_t* base, GuestFunction original, const LionheadHuffmanBuild& build) {
  Run(Function::kLionheadHuffmanAlphaImage, ctx, base, original, build,
      lh::huffman::kAlphaFrame + lh::huffman::kTreeFrame, [&](PPCContext& c, lh::huffman::Ranges* plan) {
        if (!lh::HuffmanAlphaImage(g_memory, build.image, c.r1.u32, c.r3.u32, c.r4.u32, c.r5.u32, c.r6.u32, c.r7.u32,
                                   c.r8.u32, c.r9.u32, plan)) {
          return false;
        }
        if (!plan) c.fpscr.disableFlushMode();
        return true;
      });
}

void LionheadNoiseShapeBlock(PPCContext& ctx, uint8_t* base, GuestFunction original, const lh::NoiseShapingBuild& build) {
  constexpr Function f = Function::kLionheadNoiseShapeBlock;
  Counters& c = g_counts[uint32_t(f)];
  c.calls.fetch_add(1, std::memory_order_relaxed);
  const Mode mode = ModeOf(f, base);
  if (mode == Mode::kOriginal) {
    original(ctx, base);
    return;
  }
  lh::NoiseShapingPlan plan;
  if (!lh::NoiseShapingPlanned(g_memory, build, ctx.r1.u32, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                               mode == Mode::kVerify ? &plan : nullptr)) {
    c.declined.fetch_add(1, std::memory_order_relaxed);
    original(ctx, base);
    return;
  }
  {
    const uint32_t channels = lh::noise_shaping::Load32(g_memory, ctx.r3.u32);
    const uint32_t filter = channels ? lh::noise_shaping::Load32(g_memory, ctx.r3.u32 + 8) : 0;
    const uint32_t order = filter && lh::noise_shaping::Load32(g_memory, ctx.r3.u32 + 52)
                               ? lh::noise_shaping::Load32(g_memory, filter + 36) + 1
                               : 0;
    g_noise_shape.store(uint64_t(channels & 0xFF) << 48 | uint64_t(order & 0xFFFF) << 32 | ctx.r6.u32,
                        std::memory_order_relaxed);
  }
  if (mode == Mode::kNative) [[likely]] {
    lh::NoiseShapeBlock(ctx, g_memory, build);
    return;
  }
  // Both sides from the call's memory: the title's code, then the native on the same bytes; the title's result stands.
  Saved before, after;
  for (int i = 0; i < plan.count; ++i) before.Take(plan.writes[i].at, uint64_t(plan.writes[i].at) + plan.writes[i].size);
  const PPCContext entry = ctx;
  original(ctx, base);
  for (int i = 0; i < plan.count; ++i) after.Take(plan.writes[i].at, uint64_t(plan.writes[i].at) + plan.writes[i].size);
  before.Put();
  PPCContext side = entry;
  side.fpscr.setcsr(side.fpscr.csr);
  lh::NoiseShapeBlock(side, g_memory, build);
  const char* differs = AllRegisterDifference(ctx, side);
  uint32_t at = 0;
  for (size_t i = 0; !differs && i < after.ranges.size(); ++i) {
    const auto& [begin, bytes] = after.ranges[i];
    const uint8_t* now = g_memory.Host(begin);
    for (size_t k = 0; k < bytes.size(); ++k) {
      if (now[k] != bytes[k]) {
        differs = "memory", at = begin + uint32_t(k);
        break;
      }
    }
  }
  after.Put();
  ctx.fpscr.setcsr(ctx.fpscr.csr);
  c.verified.fetch_add(1, std::memory_order_relaxed);
  if (differs && c.different.fetch_add(1, std::memory_order_relaxed) < 20) {
    REXLOG_WARN("Any360 engines: {}: r3 {:08X} r6 {} lr {:08X}: the native differs ({}{})", kNames[uint32_t(f)],
                entry.r3.u32, entry.r6.s32, uint32_t(entry.lr), differs, at ? fmt::format(" at {:08X}", at) : "");
  }
}

// The envelope follower and the clamp: `planned` checks the call (false: the function's own code), `native` runs it,
// `writes` gives the ranges it writes for verify.
template <class Planned, class Native, class Writes>
void RunDynamics(Function f, PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t channels,
                 uint32_t samples, Planned planned, Native native, Writes writes) {
  Counters& c = g_counts[uint32_t(f)];
  c.calls.fetch_add(1, std::memory_order_relaxed);
  const Mode mode = ModeOf(f, base);
  if (mode == Mode::kOriginal) {
    original(ctx, base);
    return;
  }
  if (!planned()) {
    c.declined.fetch_add(1, std::memory_order_relaxed);
    original(ctx, base);
    return;
  }
  if (f == Function::kLionheadEnvelope) NoteShape(g_envelope_shape, g_envelope_most, channels, samples);
  else NoteShape(g_clamp_shape, g_clamp_most, channels, samples);
  if (mode == Mode::kNative) [[likely]] {
    native(ctx);
    return;
  }
  Saved before, after;
  std::vector<std::pair<uint32_t, uint32_t>> ranges;
  writes(ranges);
  for (const auto& [at, size] : ranges) before.Take(at, uint64_t(at) + size);
  const PPCContext entry = ctx;
  original(ctx, base);
  for (const auto& [at, size] : ranges) after.Take(at, uint64_t(at) + size);
  before.Put();
  PPCContext side = entry;
  side.fpscr.setcsr(side.fpscr.csr);
  native(side);
  const char* differs = AllRegisterDifference(ctx, side);
  uint32_t at = 0;
  for (size_t i = 0; !differs && i < after.ranges.size(); ++i) {
    const auto& [begin, bytes] = after.ranges[i];
    const uint8_t* now = g_memory.Host(begin);
    for (size_t k = 0; k < bytes.size(); ++k) {
      if (now[k] != bytes[k]) {
        differs = "memory", at = begin + uint32_t(k);
        break;
      }
    }
  }
  after.Put();
  ctx.fpscr.setcsr(ctx.fpscr.csr);
  c.verified.fetch_add(1, std::memory_order_relaxed);
  if (differs && c.different.fetch_add(1, std::memory_order_relaxed) < 20) {
    REXLOG_WARN("Any360 engines: {}: r3 {:08X} {} channels, {} samples, lr {:08X}: the native differs ({}{})",
                kNames[uint32_t(f)], entry.r3.u32, channels, samples, uint32_t(entry.lr), differs,
                at ? fmt::format(" at {:08X}", at) : "");
  }
}

void LionheadEnvelope(PPCContext& ctx, uint8_t* base, GuestFunction original, const lh::DynamicsBuild& build) {
  if (ctx.r6.s32 < lh::dynamics::kEnvelopeStatementsBelow &&
      ModeOf(Function::kLionheadEnvelope, base) == Mode::kNative) [[unlikely]] {
    g_counts[uint32_t(Function::kLionheadEnvelope)].calls.fetch_add(1, std::memory_order_relaxed);
    lh::Envelope(ctx, g_memory, build, false);
    return;
  }
  bool fast = false;
  const uint32_t r3 = ctx.r3.u32;
  const uint32_t channels = any360::xdk::IsPlainMemory(r3, 4) ? lh::dynamics::Load32(g_memory, r3) : 0;
  RunDynamics(
      Function::kLionheadEnvelope, ctx, base, original, channels, ctx.r6.u32,
      [&] { return lh::EnvelopePlanned(g_memory, build, ctx.r1.u32, r3, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, &fast); },
      [&](PPCContext& x) { lh::Envelope(x, g_memory, build, fast); },
      [&](std::vector<std::pair<uint32_t, uint32_t>>& w) {
        w.emplace_back(ctx.r1.u32 - 16, 8u);
        w.emplace_back(r3 + 28, 4u);
        if (ctx.r6.s32 > 0) w.emplace_back(ctx.r5.u32, 4 * ctx.r6.u32);
      });
}

void LionheadClamp(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  if (ctx.r5.s32 < lh::dynamics::kClampStatementsBelow && ModeOf(Function::kLionheadClamp, base) == Mode::kNative)
      [[unlikely]] {
    g_counts[uint32_t(Function::kLionheadClamp)].calls.fetch_add(1, std::memory_order_relaxed);
    lh::Clamp(ctx, g_memory);
    return;
  }
  RunDynamics(
      Function::kLionheadClamp, ctx, base, original, ctx.r4.u32, ctx.r5.u32,
      [&] { return lh::ClampPlanned(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32); },
      [&](PPCContext& x) { lh::Clamp(x, g_memory); },
      [&](std::vector<std::pair<uint32_t, uint32_t>>& w) {
        if (ctx.r5.s32 <= 0) return;
        for (int32_t c = 0; c < ctx.r4.s32; ++c) {
          w.emplace_back(lh::dynamics::Load32(g_memory, ctx.r3.u32 + 4 * c), 4 * ctx.r5.u32);
        }
      });
}

std::string TakeReport() {
  std::lock_guard<std::mutex> lock(g_report_lock);
  std::string text;
  for (uint32_t f = 0; f < kFunctions; ++f) {
    const Counters& c = g_counts[f];
    const uint64_t now[5] = {c.calls.load(), c.declined_r5.load(), c.declined.load(), c.verified.load(),
                             c.different.load()};
    uint64_t d[5];
    for (int i = 0; i < 5; ++i) d[i] = now[i] - g_reported[f][i], g_reported[f][i] = now[i];
    if (!d[0]) continue;
    text += fmt::format("{}{} {} calls, {} left to its own code ({} for its caller, {} declined by the native)",
                        text.empty() ? "Any360 engines: " : "; ", kNames[f], d[0], d[1] + d[2], d[1], d[2]);
    if (d[3]) text += fmt::format(", {} verified, {} different", d[3], d[4]);
    if (f == uint32_t(Function::kLionheadNoiseShapeBlock)) {
      const uint64_t shape = g_noise_shape.load(std::memory_order_relaxed);
      text += fmt::format(" (last: {} channels, {} samples, {} taps)", shape >> 48, uint32_t(shape),
                          uint32_t(shape >> 32) & 0xFFFF);
    }
    if (f == uint32_t(Function::kLionheadEnvelope) || f == uint32_t(Function::kLionheadClamp)) {
      const bool envelope = f == uint32_t(Function::kLionheadEnvelope);
      const uint64_t shape = (envelope ? g_envelope_shape : g_clamp_shape).load(std::memory_order_relaxed);
      text += fmt::format(" (last: {} channels, {} samples; most samples {})", shape >> 32, uint32_t(shape),
                          (envelope ? g_envelope_most : g_clamp_most).load(std::memory_order_relaxed));
    }
  }
  return text;
}

Counts GetCounts(Function f) {
  const Counters& c = g_counts[uint32_t(f)];
  return {c.calls.load(), c.declined_r5.load() + c.declined.load(), c.verified.load(), c.different.load()};
}

}  // namespace any360::host::rexglue::engines
