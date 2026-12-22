// The D3D runtime's state natives (any360/host/xdk_natives.h, D3dState<Kind>) against a title's own functions and
// against the least a bound call can cost, the 100x-or-limit rule (docs/perf/README.md). Each row of
// d3d_limit_rows.inc runs three ways through the binding's signature (PPCContext&, uint8_t* base), called through a
// function pointer as a hook is reached, its argument registers (r1, r3-r10) put back before each call:
//  - the title's function: its recompiled code (a model made by tools/d3d_reference_models.py into the build folder);
//  - Any360's: the handler a title's binding runs (D3dState<Kind> with the title's code as the fallback, here a stub
//    that counts: a declined call is reported, never timed as the native's);
//  - the floor: an empty function of the same signature in the same loop (the call, the return, the registers);
//  - the work floor, for a register field's row (Field<F>): the field's own work alone, its word read, changed and
//    stored and its dirty bits ORed in (or its value read into r3), through the same signature with none of the
//    handler's checks (the mode, the device's memory, the stage).
// Before timing, every row runs both sides on the same memory for 256 calls of the self-test's inputs
// (any360/host/d3d_cases.h) on a device of random words: every byte of guest memory either leaves (but the callee's
// own frame below r1) and r3 when the function returns it must be the same. A difference fails the run.
// Timing: the calls of one row cycle over 64 inputs (their argument registers in one 72-byte record each, the same
// array for every side), 2^20 calls a run; the three ways' runs alternate, 9 runs each;
// printed: the median (the table's Title / Any360 / Floor / Work), the mean and the fastest, the bytes and
// allocations a native call made.
// A row past 60 s of wall clock (check and timing) stops the run with exit code 4; runs are capped at 25.
// Run: host_d3d_limit_bench <image.bin of the title> [check | all | <part of a row's name>] [runs] [device, hex]
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <immintrin.h>
#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "any360/host/d3d_cases.h"
#include "any360/sys/alloc_meter.h"

namespace {
bool g_escaped = false;
inline void Escape() { g_escaped = true; }
}  // namespace
#define ANY360_CPU_TRAP(ctx, base, type) Escape()
#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) Escape()
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) Escape()
#define ANY360_CPU_MM_LOAD8(base, address) (Escape(), uint8_t(0))
#define ANY360_CPU_MM_LOAD16(base, address) (Escape(), uint16_t(0))
#define ANY360_CPU_MM_LOAD32(base, address) (Escape(), uint32_t(0))
#define ANY360_CPU_MM_LOAD64(base, address) (Escape(), uint64_t(0))
#define ANY360_CPU_MM_STORE8(base, address, value) Escape()
#define ANY360_CPU_MM_STORE16(base, address, value) Escape()
#define ANY360_CPU_MM_STORE32(base, address, value) Escape()
#define ANY360_CPU_MM_STORE64(base, address, value) Escape()
#define ANY360_CPU_CHECK_GLOBAL_LOCK() (Escape(), uint64_t(0))
#define ANY360_CPU_ENTER_GLOBAL_LOCK() Escape()
#define ANY360_CPU_LEAVE_GLOBAL_LOCK() Escape()
#define ANY360_CPU_QUERY_TIMEBASE() (Escape(), uint64_t(0))
#include "d3d_reference_models.h"

#if defined(__clang__) || defined(__GNUC__)
#define NOINLINE __attribute__((noinline))
#else
#define NOINLINE __declspec(noinline)
#endif

namespace {

namespace hx = any360::host::rexglue::xdk;
namespace d3d = any360::host::rexglue::d3d;
namespace xs = any360::host::rexglue::xdk::d3d_state;
namespace cs = any360::host::rexglue::d3d::state;
using any360::xdk::D3dLayout;
using Model = void (*)(any360::xdk::ppc_model::Ctx&, const any360::xdk::Memory&);
using Hook = void (*)(PPCContext&, uint8_t*);

// ---------------------------------------------------------------------------------------------------------------
// Guest memory: 4 GB reserved, a page committed when first touched: the title's image there, else zero.

constexpr uint64_t kGuestBytes = 1ull << 32;
constexpr uint32_t kPage = 4096, kImageBase = 0x82000000u;
uint8_t* g_base = nullptr;
std::vector<uint8_t> g_image;
std::vector<uint32_t> g_touched;
std::vector<uint8_t> g_is_touched(kGuestBytes / kPage);
constexpr size_t kMaxPages = 32768;

void InitialPage(uint32_t page, uint8_t* to) {
  const uint64_t at = uint64_t(page) * kPage;
  std::memset(to, 0, kPage);
  if (at >= kImageBase && at < kImageBase + g_image.size())
    std::memcpy(to, g_image.data() + (at - kImageBase), std::min<uint64_t>(kPage, kImageBase + g_image.size() - at));
}

#ifdef _WIN32
LONG CALLBACK CommitOnTouch(EXCEPTION_POINTERS* e) {
  if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
  const auto at = reinterpret_cast<uint8_t*>(e->ExceptionRecord->ExceptionInformation[1]);
  if (at < g_base || at >= g_base + kGuestBytes) return EXCEPTION_CONTINUE_SEARCH;
  const uint32_t page = uint32_t((at - g_base) / kPage);
  if (g_touched.size() >= kMaxPages) {
    std::fprintf(stderr, "host_d3d_limit_bench: more than %zu pages touched (at %08X)\n", kMaxPages, page * kPage);
    std::_Exit(3);
  }
  uint8_t* p = g_base + uint64_t(page) * kPage;
  if (!VirtualAlloc(p, kPage, MEM_COMMIT, PAGE_READWRITE)) return EXCEPTION_CONTINUE_SEARCH;
  InitialPage(page, p);
  if (!g_is_touched[page]) g_is_touched[page] = 1, g_touched.push_back(page);
  return EXCEPTION_CONTINUE_EXECUTION;
}
bool ReserveGuest() {
  g_touched.reserve(kMaxPages);
  g_base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kGuestBytes, MEM_RESERVE, PAGE_READWRITE));
  AddVectoredExceptionHandler(1, &CommitOnTouch);
  return g_base != nullptr;
}
void ForgetPages() {
  for (uint32_t page : g_touched) {
    VirtualFree(g_base + uint64_t(page) * kPage, kPage, MEM_DECOMMIT);
    g_is_touched[page] = 0;
  }
  g_touched.clear();
}
#else
#error host_d3d_limit_bench: Windows only (pages committed on first touch)
#endif

uint8_t* Host(uint32_t a) { return g_base + a; }
void Put(uint32_t a, uint32_t v) {
  for (int i = 0; i < 4; ++i) Host(a)[i] = uint8_t(v >> (24 - 8 * i));
}

// The touched pages' bytes, in the order of g_touched.
struct Pages {
  std::vector<uint32_t> pages;
  std::vector<uint8_t> bytes;
};
Pages TakePages() {
  Pages p;
  p.pages = g_touched;
  p.bytes.resize(p.pages.size() * kPage);
  for (size_t i = 0; i < p.pages.size(); ++i) std::memcpy(p.bytes.data() + i * kPage, Host(p.pages[i] * kPage), kPage);
  return p;
}
// Memory as `p` had it: its pages' bytes, and every page touched since as it was first committed.
void PutPages(const Pages& p) {
  for (size_t i = 0; i < p.pages.size(); ++i) std::memcpy(Host(p.pages[i] * kPage), p.bytes.data() + i * kPage, kPage);
  for (size_t i = p.pages.size(); i < g_touched.size(); ++i) InitialPage(g_touched[i], Host(g_touched[i] * kPage));
}
// The page `page` as `p` holds it (a page it does not hold: as first committed) into `to`.
void PageOf(const Pages& p, uint32_t page, uint8_t* to) {
  for (size_t i = 0; i < p.pages.size(); ++i) {
    if (p.pages[i] == page) {
      std::memcpy(to, p.bytes.data() + i * kPage, kPage);
      return;
    }
  }
  InitialPage(page, to);
}

// ---------------------------------------------------------------------------------------------------------------
// The rows.

uint32_t g_device = 0x40010000u;
constexpr uint32_t kScratch = 0x40100000u, kStack = 0x40200000u, kThread = 0x40400000u;
constexpr uint32_t kOwnFrame = 0x4000;  // below r1: the callee's own frame, not compared

uint64_t g_declined = 0;

// Each row has kRowSeconds of wall clock for its check and its timing; past it the run stops with exit code 4, from
// the row's loops or, for a call that does not return, from a watchdog thread.
constexpr int kRowSeconds = 60;
std::atomic<const char*> g_row_name{""};
std::atomic<int64_t> g_row_deadline{INT64_MAX / 2};
int64_t Now() { return std::chrono::steady_clock::now().time_since_epoch().count(); }
[[noreturn]] void RowOverTime(const char* where) {
  std::fprintf(stderr, "host_d3d_limit_bench: %s: over %d s (%s), stopped\n", g_row_name.load(), kRowSeconds, where);
  std::printf("\nhost_d3d_limit_bench: %s: over %d s (%s), stopped\n", g_row_name.load(), kRowSeconds, where);
  std::_Exit(4);
}
void StartRow(const char* name) {
  g_row_name = name;
  g_row_deadline = Now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                               std::chrono::seconds(kRowSeconds)).count();
}
void WithinRow(const char* where) {
  if (Now() >= g_row_deadline.load()) RowOverTime(where);
}
void StartWatchdog() {
  std::thread([] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      if (Now() - std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::seconds(5)).count() >=
          g_row_deadline.load()) {
        RowOverTime("a call that does not return");
      }
    }
  }).detach();
}
void Declined(PPCContext&, uint8_t*) { ++g_declined; }
// The binding's path; a kind that is not bound (kTitleCode) has its native timed on its own, as the binding ran it.
template <class Kind>
NOINLINE void Bound(PPCContext& ctx, uint8_t* base) {
  if constexpr (hx::RunsTitleCode<Kind>()) {
    if (hx::g_mode == hx::Mode::kNative && Kind::Native(hx::g_memory, ctx)) [[likely]] return;
    Declined(ctx, base);
  } else {
    hx::D3dState<Kind>(ctx, base, &Declined);
  }
}
NOINLINE void Bare(PPCContext&, uint8_t*) { asm volatile(""); }

inline void OrDirty(uint8_t* p, uint64_t bits) {
  namespace dt = any360::xdk::detail;
  dt::Store64(p, dt::ByteSwap64(dt::ByteSwap64(dt::Load64(p)) | bits));
}
template <const any360::xdk::D3dField& F>
NOINLINE void WorkField(PPCContext& ctx, uint8_t* base) {
  using Op = any360::xdk::D3dField::Op;
  namespace dt = any360::xdk::detail;
  const D3dLayout& l = hx::g_d3d_layout;
  uint8_t* d = base + ctx.r3.u32;
  if constexpr (F.op == Op::kSet) {
    uint8_t* w = d + l.*F.field + F.offset;
    dt::Set32(w, (dt::At32(w) & F.keep) | (std::rotl(ctx.r4.u32, int(F.rotate)) & F.take));
    OrDirty(d + l.state_dirty, F.dirty);
  } else if constexpr (F.op == Op::kSetByte) {
    d[l.*F.field + F.offset] = uint8_t(ctx.r4.u64);
    OrDirty(d + l.state_dirty, F.dirty);
  } else if constexpr (F.op == Op::kStageSet || F.op == Op::kStageBorder) {
    const uint32_t stage = ctx.r4.u32;
    uint8_t* w = d + l.*F.field + 24 * stage + F.offset;
    if constexpr (F.op == Op::kStageSet)
      dt::Set32(w, (dt::At32(w) & F.keep) | (std::rotl(ctx.r5.u32, int(F.rotate)) & F.take));
    else
      dt::Set32(w, (dt::At32(w) & F.keep) | (ctx.r5.u32 != 0 ? 1u : 0u));
    OrDirty(d + l.fetch_dirty, uint64_t(1) << (31 - stage));
  } else if constexpr (F.op == Op::kGet) {
    ctx.r3.u64 = (dt::At32(d + l.*F.field + F.offset) >> F.rotate) & F.take;
  } else if constexpr (F.op == Op::kStageByte) {
    ctx.r3.u64 = d[l.*F.field + ctx.r4.u32];
  } else {
    const uint32_t w = dt::At32(d + l.*F.field + 24 * ctx.r4.u32 + F.offset);
    if constexpr (F.op == Op::kStageGet) ctx.r3.u64 = (w >> F.rotate) & F.take;
    else ctx.r3.u64 = (w & F.take) ? ~uint64_t(0) : 0;
  }
}
template <class Kind>
struct WorkOf {
  static constexpr Hook kHook = nullptr;
};
template <const any360::xdk::D3dField& F>
struct WorkOf<xs::Field<F>> {
  static constexpr Hook kHook = &WorkField<F>;
};
// The work floors of the rows with more work than a field: the native's own work once its checks passed (the
// detail:: functions of d3d_state.h and d3d.h its native calls, or for the resource rows the native's steps without
// their checks), on the device's host pointer, through the same signature.
namespace work {
namespace dt = any360::xdk::detail;
inline const D3dLayout& Lay() { return hx::g_d3d_layout; }
template <any360::xdk::D3dBlendField kField>
NOINLINE void BlendField(PPCContext& c, uint8_t* b) { dt::BlendField(b + c.r3.u32, Lay(), kField, c.r4.u32); }
NOINLINE void BlendEnable(PPCContext& c, uint8_t* b) { dt::BlendEnable(b + c.r3.u32, Lay(), c.r4.u32); }
NOINLINE void SeparateAlphaBlend(PPCContext& c, uint8_t* b) { dt::SeparateAlphaBlend(b + c.r3.u32, Lay(), c.r4.u32); }
template <bool kPixel>
NOINLINE void BoolConstants(PPCContext& c, uint8_t* b) {
  const D3dLayout& l = Lay();
  const uint32_t device = c.r3.u32, first = c.r4.u32;
  const uint32_t at = uint32_t(device + ((((first >> 5) + l.bool_constants[kPixel] / 4) << 2)));
  dt::BoolConstants(b + at, b + c.r5.u32, b + device + l.constant_dirty, first, c.r6.u32);
}
template <bool kPixel>
NOINLINE void IntConstants(PPCContext& c, uint8_t* b) {
  const D3dLayout& l = Lay();
  const uint32_t device = c.r3.u32;
  const uint32_t at = uint32_t(device + (((c.r4.u32 + l.int_constants[kPixel] / 4) << 2) & 0xFFFFFFFCu));
  dt::IntConstants(b + at, b + c.r5.u32, b + device + l.constant_dirty, c.r6.u32);
}
NOINLINE void PixelConstants(PPCContext& c, uint8_t* b) {
  const D3dLayout& l = Lay();
  const uint32_t dest = uint32_t(c.r3.u64 + ((uint32_t(c.r4.u64 + l.float_constant_base[1]) << 4) & 0xFFFFFFF0u)) & ~0xFu;
  dt::ShaderConstants(b + dest, b + c.r5.u32, c.r6.u32 * 16, b + c.r1.u32 + 48, b + uint32_t(c.r3.u64 + l.float_dirty[1]),
                      c.r7.u64);
}
NOINLINE void ViewportEnable(PPCContext& c, uint8_t* b) { dt::ViewportEnable(b + c.r3.u32, Lay(), c.r4.u32); }
NOINLINE void DepthBias(PPCContext& c, uint8_t* b) {
  c.fpscr.disableFlushMode();
  dt::DepthBias(b + c.r3.u32, Lay(), c.r4.u32, b + c.r1.u32 + 28, b + Lay().zero_float);
}
NOINLINE void BlendFactor(PPCContext& c, uint8_t* b) {
  c.fpscr.disableFlushMode();
  dt::BlendFactor(b + c.r3.u32, Lay(), c.r4.u32, b + Lay().blend_byte_scale);
}
NOINLINE void ZEnable(PPCContext& c, uint8_t* b) { dt::ZEnable(b + c.r3.u32, Lay(), c.r4.u32); }
NOINLINE void SlopeScaleDepthBias(PPCContext& c, uint8_t* b) {
  c.fpscr.disableFlushMode();
  const D3dLayout& l = Lay();
  dt::SlopeScaleDepthBias(b + c.r3.u32, l, c.r4.u32, b + c.r1.u32 + 28, b + l.slope_scale_factor, b + l.zero_float);
}
NOINLINE void SetClipPlane(PPCContext& c, uint8_t* b) { dt::ClipPlane(b + c.r3.u32, Lay(), c.r4.u32, b + c.r5.u32); }
NOINLINE void GetBlendFactor(PPCContext& c, uint8_t* b) {
  c.fpscr.disableFlushMode();
  const D3dLayout& l = Lay();
  c.r3.u64 = dt::BlendFactorOf(b + c.r3.u32, l, b + l.blend_float_scale, b + l.blend_rounding);
}
NOINLINE void SamplerAnisotropy(PPCContext& c, uint8_t* b) {
  dt::SamplerAnisotropy(b + c.r3.u32, Lay(), c.r4.u32, c.r5.u32, b + dt::AnisotropyEntry(Lay(), c.r5.u32));
}
template <uint32_t kBit>
NOINLINE void SamplerLodFlag(PPCContext& c, uint8_t* b) { dt::SamplerLodFlag(b + c.r3.u32, Lay(), c.r4.u32, c.r5.u32, kBit); }
template <bool kMagnification>
NOINLINE void SamplerFilter(PPCContext& c, uint8_t* b) {
  const D3dLayout& l = Lay();
  uint8_t* d = b + c.r3.u32;
  const uint32_t stage = c.r4.u32;
  dt::SamplerFilter(d, l, stage, c.r5.u32, kMagnification, b + l.sampler_filter_table + 4 * uint32_t(d[l.stage_filter_index + stage]));
}
NOINLINE void ResourceType(PPCContext& c, uint8_t* b) {
  const auto word = [&](uint32_t at) { return dt::At32(b + at); };
  const uint32_t resource = c.r3.u32, first = word(resource);
  uint32_t t = first & 0xF;
  if (t == 3) {
    constexpr uint32_t kByDimension = 20u | 0u << 8 | 17u << 16 | 18u << 24;
    const uint32_t dimension = (word(resource + 48) >> 9) & 3;
    t = dimension == 1 ? (word(resource + 32) & 0x400 ? 19 : 3) : (kByDimension >> (8 * dimension)) & 0xFF;
  } else if (t == 4 && (first & 0x40000000u)) {
    if ((word(word(resource + 24) + 48) & 0x600) == 0x400) t = 16;
  }
  c.r3.u64 = t;
}
NOINLINE void FormatBlock(PPCContext& c, uint8_t* b) {
  uint32_t width, height;
  any360::xdk::D3dFormatBlock(c.r3.u32, width, height);
  dt::Set32(b + c.r4.u32, width), dt::Set32(b + c.r5.u32, height);
}
NOINLINE void TextureDimensions(PPCContext& c, uint8_t* b) {
  const auto get = [&](uint32_t at) { return dt::At32(b + at); };
  const uint32_t texture = c.r3.u32;
  const uint32_t sizes = get(texture + 36), extra = (get(texture + 40) >> 31) * 2 + 1;
  const uint32_t dimension = (get(texture + 48) >> 9) & 3;
  uint32_t width, height, depth = 1;
  if (dimension == 0) {
    width = (sizes & 0xFFFFFF) + extra, height = 1;
  } else if (dimension == 2) {
    width = (sizes & 0x7FF) + extra, height = ((sizes >> 11) & 0x7FF) + extra, depth = (sizes >> 22) + extra;
  } else {
    width = (sizes & 0x1FFF) + extra, height = ((sizes >> 13) & 0x1FFF) + extra;
  }
  dt::Set32(b + c.r4.u32, width), dt::Set32(b + c.r5.u32, height), dt::Set32(b + c.r6.u32, depth);
}
NOINLINE void TextureLevelBytes(PPCContext& c, uint8_t* b) {
  uint32_t block_w, block_h;
  any360::xdk::D3dFormatBlock(c.r7.u32, block_w, block_h);
  c.r3.u64 = dt::TextureLevelBytes(hx::g_memory, c.r3.u32, c.r4.u32, c.r5.u32, c.r6.u32, block_w, block_h, c.r8.u32, c.r9.u32);
}
}  // namespace work
template <any360::xdk::D3dBlendField kField>
struct WorkOf<xs::BlendField<kField>> { static constexpr Hook kHook = &work::BlendField<kField>; };
template <> struct WorkOf<xs::BlendEnable> { static constexpr Hook kHook = &work::BlendEnable; };
template <> struct WorkOf<xs::SeparateAlphaBlend> { static constexpr Hook kHook = &work::SeparateAlphaBlend; };
template <bool kPixel>
struct WorkOf<xs::BoolConstants<kPixel>> { static constexpr Hook kHook = &work::BoolConstants<kPixel>; };
template <bool kPixel>
struct WorkOf<xs::IntConstants<kPixel>> { static constexpr Hook kHook = &work::IntConstants<kPixel>; };
template <> struct WorkOf<xs::PixelConstants> { static constexpr Hook kHook = &work::PixelConstants; };
template <> struct WorkOf<xs::ViewportEnable> { static constexpr Hook kHook = &work::ViewportEnable; };
template <> struct WorkOf<xs::DepthBias> { static constexpr Hook kHook = &work::DepthBias; };
template <> struct WorkOf<xs::BlendFactor> { static constexpr Hook kHook = &work::BlendFactor; };
template <> struct WorkOf<xs::ZEnable> { static constexpr Hook kHook = &work::ZEnable; };
template <> struct WorkOf<xs::SlopeScaleDepthBias> { static constexpr Hook kHook = &work::SlopeScaleDepthBias; };
template <> struct WorkOf<xs::SetClipPlane> { static constexpr Hook kHook = &work::SetClipPlane; };
template <> struct WorkOf<xs::GetBlendFactor> { static constexpr Hook kHook = &work::GetBlendFactor; };
template <> struct WorkOf<xs::SamplerAnisotropy> { static constexpr Hook kHook = &work::SamplerAnisotropy; };
template <uint32_t kBit>
struct WorkOf<xs::SamplerLodFlag<kBit>> { static constexpr Hook kHook = &work::SamplerLodFlag<kBit>; };
template <bool kMagnification>
struct WorkOf<xs::SamplerFilter<kMagnification>> { static constexpr Hook kHook = &work::SamplerFilter<kMagnification>; };
template <> struct WorkOf<xs::ResourceType> { static constexpr Hook kHook = &work::ResourceType; };
template <> struct WorkOf<xs::FormatBlock> { static constexpr Hook kHook = &work::FormatBlock; };
template <> struct WorkOf<xs::TextureDimensions> { static constexpr Hook kHook = &work::TextureDimensions; };
template <> struct WorkOf<xs::TextureLevelBytes> { static constexpr Hook kHook = &work::TextureLevelBytes; };
// Memory the native accepts over every timed call, set once the inputs are built: for the binders a fence pending, so
// that the old resource takes the fence and the release list (32 records of room) never fills.
template <class Kind>
struct TimingMemory {
  static constexpr void (*kPrepare)() = nullptr;
};
inline void FencePending() { any360::xdk::detail::Set32(g_base + g_device + hx::g_d3d_layout.resource_fence, 0x00C0FFEEu); }
template <> struct TimingMemory<xs::SetTexture> { static constexpr void (*kPrepare)() = &FencePending; };
template <> struct TimingMemory<xs::SetStreamSource> { static constexpr void (*kPrepare)() = &FencePending; };
template <> struct TimingMemory<xs::SetVertexDeclaration> { static constexpr void (*kPrepare)() = &FencePending; };
// An empty function of the models' signature: the title's side's call floor.
NOINLINE void BareModel(any360::xdk::ppc_model::Ctx&, const any360::xdk::Memory&) { asm volatile(""); }

struct Row {
  const char* name;
  uint32_t address;
  Hook hook;
  void (*setup)(d3d::CallSetup&, PPCContext&);
  bool keeps_r3;
  Model model;
  Hook work;
  bool bound;
  void (*prepare)();
};
#define ANY360_STRIP(...) __VA_ARGS__
#define ROW(name, address, kind, inputs)                                                                           \
  Row{name, 0x##address##u, &Bound<ANY360_STRIP kind>, &d3d::State<ANY360_STRIP kind, ANY360_STRIP inputs>::Setup, \
      hx::KeepsR3<ANY360_STRIP kind>(), &ANY360_D3D_REF(address), WorkOf<ANY360_STRIP kind>::kHook,  \
      !hx::RunsTitleCode<ANY360_STRIP kind>(), TimingMemory<ANY360_STRIP kind>::kPrepare},
const Row kRows[] = {
#include "d3d_limit_rows.inc"
};
#undef ROW

// A call's start: the device (random words, an eighth 0, a quarter small, none pointing into it), the scratch and
// the stack random, the thread block at r13, then the self-test's inputs.
PPCContext Build(const Row& row, std::mt19937_64& rng) {
  ForgetPages();
  const uint32_t device_bytes = std::max<uint32_t>(hx::g_d3d_layout.device_bytes, d3d::kDeviceBytes);
  for (uint32_t a = g_device; a < g_device + device_bytes; a += 4) {
    uint32_t v = uint32_t(rng());
    if (v >= g_device && v < g_device + device_bytes + 0x100000u) v ^= 0x80000000u;
    const uint32_t kind = uint32_t(rng() % 8);
    Put(a, kind == 0 ? 0 : kind < 3 ? uint32_t(rng() % 256) : v);
  }
  for (uint32_t a = kScratch; a < kScratch + d3d::kScratchBytes; a += 4) Put(a, uint32_t(rng()));
  for (uint32_t a = kStack - kOwnFrame; a < kStack + 0x1000; a += 4) Put(a, uint32_t(rng()));
  Put(kThread + 256, kThread + 0x400), Put(kThread + 0x400 + 332, 0x1234);
  PPCContext ctx{};
  ctx.r1.u64 = kStack, ctx.r13.u64 = kThread;
  ctx.fpscr.csr = 0x1F80;
  d3d::CallSetup s;
  s.base = g_base, s.device = g_device, s.scratch = kScratch, s.stack = kStack, s.rng = &rng;
  row.setup(s, ctx);
  ctx.r1.u64 = kStack;
  return ctx;
}

any360::xdk::ppc_model::Ctx ModelContext(const PPCContext& c) {
  any360::xdk::ppc_model::Ctx m;
#define ANY360_COPY(n) m.r##n.u64 = c.r##n.u64, m.f##n.u64 = c.f##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_COPY)
#undef ANY360_COPY
  return m;
}

// The title's window scissor packets (sub_826AF370), which the viewport and scissor natives call as their bl does: its
// model on the registers the native passes, the registers back.
void ScissorPacketsModel(PPCContext& c, uint8_t*) {
  any360::xdk::ppc_model::Ctx m = ModelContext(c);
  ANY360_D3D_REF(826AF370)(m, hx::g_memory);
#define ANY360_COPY(n) c.r##n.u64 = m.r##n.u64, c.f##n.u64 = m.f##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_COPY)
#undef ANY360_COPY
}

int g_failures = 0;

struct Checked {
  uint32_t calls = 0, declined = 0, escaped = 0, different = 0, quieted = 0;
  uint64_t alloc_bytes = 0, alloc_count = 0;
};

// A register holding a signaling NaN, as a single (its low word) or a double. The models (their registers in memory)
// quiet one their code passes through a float register; the title's code keeps it, as lfs and stfs do.
bool SignalingNan(const PPCContext& c) {
  for (uint64_t v : {c.r4.u64, c.r5.u64, c.r6.u64, c.r7.u64, c.r8.u64, c.r9.u64, c.r10.u64}) {
    const uint32_t s = uint32_t(v);
    if ((s & 0x7FC00000u) == 0x7F800000u && (s & 0x003FFFFFu)) return true;
    if ((v & 0x7FF8000000000000ull) == 0x7FF0000000000000ull && (v & 0x0007FFFFFFFFFFFFull)) return true;
  }
  return false;
}

// Both sides from the same memory on 256 calls: every byte but the callee's own frame, and r3 if returned. A
// difference on a call with a signaling NaN in its registers is counted apart (SignalingNan), not as a failure.
Checked Check(const Row& row) {
  Checked c;
  std::mt19937_64 rng(0xD3D00000u ^ row.address);
  for (uint32_t i = 0; i < 256; ++i) {
    WithinRow("check");
    const PPCContext call = Build(row, rng);
    const Pages start = TakePages();
    any360::xdk::ppc_model::Ctx own = ModelContext(call);
    g_escaped = false;
    _mm_setcsr(call.fpscr.csr);
    row.model(own, hx::g_memory);
    const Pages own_end = TakePages();
    PutPages(start);
    if (g_escaped) {
      ++c.escaped;
      continue;
    }
    PPCContext mine = call;
    const uint64_t declined = g_declined;
    _mm_setcsr(call.fpscr.csr);
    const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
    row.hook(mine, g_base);
    const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
    ++c.calls;
    if (g_declined != declined) {
      ++c.declined;
      PutPages(start);
      continue;
    }
    c.alloc_bytes += spent.bytes, c.alloc_count += spent.count;
    const Pages mine_end = TakePages();
    PutPages(start);
    bool same = !row.keeps_r3 || own.r3.u64 == mine.r3.u64;
    uint32_t where = 0;
    static uint8_t a[kPage], b[kPage];
    for (uint32_t page : g_touched) {
      PageOf(own_end, page, a), PageOf(mine_end, page, b);
      for (uint32_t k = 0; same && k < kPage; ++k) {
        const uint32_t at = page * kPage + k;
        if (at >= kStack - kOwnFrame && at < kStack) continue;
        if (a[k] != b[k]) same = false, where = at;
      }
      if (!same) break;
    }
    if (!same && SignalingNan(call)) {
      ++c.quieted;
    } else if (!same) {
      if (c.different++ == 0)
        std::printf("DIFFERENT: %s call %u at %08X (r3 %llX/%llX; r4 %llX r5 %llX)\n", row.name, i, where,
                    (unsigned long long)own.r3.u64, (unsigned long long)mine.r3.u64,
                    (unsigned long long)call.r4.u64, (unsigned long long)call.r5.u64);
      ++g_failures;
    }
  }
  return c;
}

// ---------------------------------------------------------------------------------------------------------------
// Timing.

constexpr uint32_t kInputs = 64;
// A call's argument registers (r1, r3-r10), put back before each timed call: the same 72 bytes for both sides.
struct Arguments {
  uint64_t r1, r3, r4, r5, r6, r7, r8, r9, r10;
};
Arguments ArgumentsOf(const PPCContext& c) {
  return {c.r1.u64, c.r3.u64, c.r4.u64, c.r5.u64, c.r6.u64, c.r7.u64, c.r8.u64, c.r9.u64, c.r10.u64};
}
NOINLINE double RunHook(Hook hook, PPCContext ctx, const Arguments* calls, uint32_t n) {
  const auto start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < n; ++i) {
    const Arguments& a = calls[i & (kInputs - 1)];
    ctx.r1.u64 = a.r1, ctx.r3.u64 = a.r3, ctx.r4.u64 = a.r4, ctx.r5.u64 = a.r5, ctx.r6.u64 = a.r6;
    ctx.r7.u64 = a.r7, ctx.r8.u64 = a.r8, ctx.r9.u64 = a.r9, ctx.r10.u64 = a.r10;
    hook(ctx, g_base);
  }
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / n;
}
NOINLINE double RunModel(Model model, any360::xdk::ppc_model::Ctx ctx, const Arguments* calls, uint32_t n) {
  const auto start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < n; ++i) {
    const Arguments& a = calls[i & (kInputs - 1)];
    ctx.r1.u64 = a.r1, ctx.r3.u64 = a.r3, ctx.r4.u64 = a.r4, ctx.r5.u64 = a.r5, ctx.r6.u64 = a.r6;
    ctx.r7.u64 = a.r7, ctx.r8.u64 = a.r8, ctx.r9.u64 = a.r9, ctx.r10.u64 = a.r10;
    model(ctx, hx::g_memory);
  }
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / n;
}

struct Stats {
  double median, mean, fastest;
};
Stats Of(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  double sum = 0;
  for (double x : v) sum += x;
  return {v.size() % 2 ? v[v.size() / 2] : (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2, sum / v.size(), v.front()};
}

struct Timed {
  bool ok = false;
  Stats title{}, native{}, floor{}, work{}, model_floor{};
  uint64_t declined = 0, escaped = 0, calls = 0;
  any360::sys::AllocCounts spent{};
};

// 64 inputs on one device, each set up on the memory the ones before left; those the native or the model would not
// run whole (declined, past the modelled code) left out.
Timed Time(const Row& row, int runs) {
  Timed t;
  std::mt19937_64 rng(0x71AE0000u ^ row.address);
  PPCContext call = Build(row, rng);
  d3d::CallSetup s;
  s.base = g_base, s.device = g_device, s.scratch = kScratch, s.stack = kStack, s.rng = &rng;
  std::vector<PPCContext> calls;
  for (int tries = 0; tries < 512 && calls.size() < kInputs; ++tries) {
    WithinRow("inputs");
    if (tries) {
      call = PPCContext{};
      call.r13.u64 = kThread;
      call.fpscr.csr = 0x1F80;
      row.setup(s, call);
      call.r1.u64 = kStack;
    }
    const Pages start = TakePages();
    any360::xdk::ppc_model::Ctx own = ModelContext(call);
    g_escaped = false;
    row.model(own, hx::g_memory);
    PutPages(start);
    PPCContext mine = call;
    const uint64_t declined = g_declined;
    row.hook(mine, g_base);
    if (g_escaped || g_declined != declined) {
      PutPages(start);
      continue;
    }
    calls.push_back(call);
  }
  if (calls.empty()) return t;
  if (row.prepare) row.prepare();
  for (size_t i = 0; calls.size() < kInputs; ++i) calls.push_back(calls[i]);
  std::vector<Arguments> arguments;
  for (const PPCContext& c : calls) arguments.push_back(ArgumentsOf(c));
  const any360::xdk::ppc_model::Ctx model_start = ModelContext(calls[0]);
  constexpr uint32_t kCalls = 1u << 20;
  std::vector<double> title, native, floor, work, model_floor;
  const uint64_t declined = g_declined;
  g_escaped = false;
  for (int r = 0; r < runs; ++r) {
    WithinRow("timing");
    title.push_back(RunModel(row.model, model_start, arguments.data(), kCalls));
    const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
    native.push_back(RunHook(row.hook, calls[0], arguments.data(), kCalls));
    const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
    t.spent.bytes += spent.bytes, t.spent.count += spent.count;
    floor.push_back(RunHook(&Bare, calls[0], arguments.data(), kCalls));
    model_floor.push_back(RunModel(&BareModel, model_start, arguments.data(), kCalls));
    if (row.work) work.push_back(RunHook(row.work, calls[0], arguments.data(), kCalls));
  }
  t.calls = uint64_t(runs) * kCalls;
  t.declined = g_declined - declined;
  t.escaped = g_escaped;
  t.title = Of(title), t.native = Of(native), t.floor = Of(floor), t.model_floor = Of(model_floor);
  if (!work.empty()) t.work = Of(work);
  t.ok = true;
  return t;
}

double CoreGhz() {
  double best = 0;
  for (int r = 0; r < 5; ++r) {
    uint64_t x = 0;
    constexpr int kLoops = 20000000;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kLoops; ++i) asm volatile("add $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0" : "+r"(x));
    best = std::max(best, 4.0 * kLoops / std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count());
  }
  return best;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: host_d3d_limit_bench <image.bin> [check | all | <part of a row's name>] [runs] "
                         "[device address, hex]\n");
    return 2;
  }
  {
    std::ifstream f(argv[1], std::ios::binary | std::ios::ate);
    if (!f) {
      std::fprintf(stderr, "host_d3d_limit_bench: cannot read %s\n", argv[1]);
      return 2;
    }
    g_image.resize(size_t(f.tellg()));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(g_image.data()), std::streamsize(g_image.size()));
  }
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  const std::string filter = argc > 2 && std::string(argv[2]) != "all" ? argv[2] : "";
  const bool check_only = filter == "check";
  const int runs = argc > 3 ? std::clamp(std::atoi(argv[3]), 1, 25) : 9;
  if (argc > 4) g_device = uint32_t(std::strtoul(argv[4], nullptr, 16)) & ~0xFFFu;
  if (!ReserveGuest()) return 2;
  StartWatchdog();
  hx::g_memory.base = g_base;
  hx::g_memory.physical_offset = 0;
  d3d::g_selftest_memory = hx::g_memory;
  hx::g_mode = hx::Mode::kNative;
  hx::SetD3dLayout(D3dLayout{});
  hx::g_scissor_packets = &ScissorPacketsModel;

  std::printf("host_d3d_limit_bench: %s's D3D state natives through the binding (D3dState<Kind>) against its recompiled "
              "code (%s), %zu rows, device at %08X; core %.2f GHz (dependent adds); median of %d alternating runs "
              "of 2^20 calls\n\n",
              ANY360_D3D_REF_TITLE, ANY360_D3D_REF_TITLE, std::size(kRows), g_device, check_only ? 0.0 : CoreGhz(),
              runs);
  if (!check_only)
    std::printf("| Case | Title (ns) | Any360 (ns) | Any360 allocated | Floor (ns) | Title mean / fastest | Any360 mean / "
                "fastest | Floor mean / fastest | Work (ns) | Work mean / fastest | Speed | Any360 / floor | Checked | Declined | "
                "Escaped | Different | Model floor (ns) | Bound |\n"
                "|---|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|\n");
  for (const Row& row : kRows) {
    if (!check_only && !filter.empty() && std::string(row.name).find(filter) == std::string::npos) continue;
    const auto row_start = std::chrono::steady_clock::now();
    StartRow(row.name);
    std::fprintf(stderr, "%s\n", row.name);
    const Checked c = Check(row);
    if (check_only) {
      std::printf("%-44s %3u calls, %3u declined, %3u past the model, %u different, %u with a signaling NaN the model "
                  "quieted, %llu B in %llu allocations\n",
                  row.name, c.calls, c.declined, c.escaped, c.different, c.quieted, (unsigned long long)c.alloc_bytes,
                  (unsigned long long)c.alloc_count);
      continue;
    }
    const Timed t = Time(row, runs);
    if (!t.ok || t.declined) {
      std::printf("| %s | - | - | - | - | - | - | - | - | - | - | - | %u | %u%s | %u | %u |\n", row.name, c.calls,
                  c.declined, t.declined ? " (timed calls declined on the memory the calls before left: not timed)" : "",
                  c.escaped, c.different);
      continue;
    }
    char work[64] = "- | -";
    if (row.work) std::snprintf(work, sizeof work, "%.3f | %.3f / %.3f", t.work.median, t.work.mean, t.work.fastest);
    std::printf("| %s | %.3f | %.3f | %.2f B / %.4f | %.3f | %.3f / %.3f | %.3f / %.3f | %.3f / %.3f | %s | %.2fx | "
                "%.2f | %u | %u%s | %u | %u%s | %.3f | %s |\n",
                row.name, t.title.median, t.native.median, double(t.spent.bytes) / double(t.calls),
                double(t.spent.count) / double(t.calls), t.floor.median, t.title.mean, t.title.fastest, t.native.mean,
                t.native.fastest, t.floor.mean, t.floor.fastest, work, t.title.median / t.native.median,
                t.native.median / t.floor.median, c.calls, c.declined, "",
                c.escaped, c.different, c.quieted ? (" (+" + std::to_string(c.quieted) + " signaling NaN quieted by the model)").c_str() : "",
                t.model_floor.median, row.bound ? "yes" : "no (the title's code runs)");
    std::fprintf(stderr, "  %.1f s\n",
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - row_start).count());
  }
  std::printf("\nhost_d3d_limit_bench: %d failures\n", g_failures);
  return g_failures ? 1 : 0;
}
