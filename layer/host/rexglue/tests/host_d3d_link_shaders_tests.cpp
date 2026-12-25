// D3D_LinkShaders' native (any360/host/d3d_draw.h LinkShadersWith) against the titles' own functions: for each title
// module whose generated code is on this machine, its recompiled LinkShaders with the two functions it calls
// (tools/d3d_link_shaders_models.py: their statements on any360/xdk/ppc_model.h's context) and the handler
// tools/d3d_link_shaders.py prints for it, on two copies of a guest arena from the same registers. Compared: every byte
// of the arena but the dead stack below r1, r1, r13-r31 and lr. Inputs: 0 to 16 outputs with export lists of 1 to 3
// instructions, anywhere in the copy, some shared; inputs that skip outputs or name a semantic no output has; no pixel
// shader; every flag that says nothing to link. Then the other forms (the first register, the byte, the counts, the
// outputs, every combination): each gives another result than the title's on some call. Then what the handler leaves to
// the title: its helpers off, memory that is not plain, an export list with no end; nothing is written before.
// Run: host_d3d_link_shaders_tests [<title>]: that title's modules, or every title's; 77 (skipped) when its generated
// code is not on this machine, a failure when the code is there and no function of it was read. --bench [calls]: per
// title module, a call of the title's code and of the handler (8 outputs, 6 inputs): average, median, 10% and 1% lows
// over batches of 256, host bytes and allocations a call.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <rex/cvar.h>

#include "any360/host/d3d_draw.h"
#include "any360/sys/alloc_meter.h"
#include "any360/xdk/ppc_model.h"
#include "d3d_link_shaders_models.h"

REXCVAR_DECLARE(bool, any360_d3d_native_draw_helpers);

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    ++g_checks;                                                                       \
    if (!(condition)) {                                                               \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

namespace dd = any360::host::rexglue::d3d_draw;
namespace hx = any360::host::rexglue::xdk;
using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;

constexpr uint32_t kArena = 0x40000000u, kSize = 0x180000u;
constexpr uint32_t kPart = kArena + 0x20000, kPixel = kArena + 0x60000, kCode = kArena + 0x80000,
                   kWord = kArena + 0xC0000, kDevice = kArena + 0xE0000, kStack = kArena + 0x140000;
// The first of what a call may write or read, the end; the stack's dead part below r1.
constexpr uint32_t kFrom = 0x20000, kTo = 0xF0000, kDead = 0x1000;
constexpr uint32_t kCopy = 0xC000;  // 4096 instructions: every index an export word holds

struct Side {
  std::vector<uint8_t> arena = std::vector<uint8_t>(kSize);
  Memory memory;
};
Side g_title, g_native;
std::vector<uint8_t> g_before(kTo - kFrom);

void Put32(uint32_t at, uint32_t v) {
  for (Side* s : {&g_title, &g_native}) any360::xdk::detail::StoreBig32(s->memory, at, v);
}
uint32_t Get32(uint32_t at) { return any360::xdk::detail::GuestWord(g_title.memory, at); }

struct Form {
  uint32_t first, no_link_byte, counts, outputs;
  friend bool operator==(const Form&, const Form&) = default;
};
struct Input {
  uint32_t outputs, inputs, entries;  // `entries`: the instructions an export word names are below it
  bool pixel, flags;                  // `flags`: now and then one that says nothing to link
};

// The parts, the copy's first instructions and the program word, on both sides.
void Setup(std::mt19937_64& rng, const Form& f, const Input& in) {
  const auto random = [&] { return uint32_t(rng()); };
  for (uint32_t i = 0; i < 8; ++i) Put32(kPart + 4 * i, random()), Put32(kPixel + 4 * i, random());
  for (uint32_t i = 0; i < 3 * 64; ++i) Put32(kCode + 4 * i, random());
  Put32(kCode + 24, random() % 4), Put32(kCode + 28, random() % 8);
  Put32(kPart + 24, random() % 4), Put32(kPart + 28, random() % 8);
  const auto byte = [&](uint32_t offset, bool stops) {
    const uint32_t word = kPart + (offset & ~3u), shift = 24 - 8 * (offset & 3);
    Put32(word, (Get32(word) & ~(7u << shift)) | (stops ? 7 : random() % 7) << shift);
  };
  const uint32_t words = Get32(kPart + 28) + Get32(kPart + 24) + f.outputs;
  Put32(kPart + f.counts, (random() & ~0x403E0u) | in.outputs << 5 | (in.flags && rng() % 16 == 0 ? 0x40000u : 0));
  if (f.no_link_byte != dd::kNoLinkByteUnread) byte(f.no_link_byte, in.flags && rng() % 8 == 0);
  uint32_t inputs = 0, semantic = random() % 3;
  for (uint32_t i = 0; i < in.outputs; ++i) {
    const uint32_t output = kPart + 4 * (words + i), below = i ? Get32(output - 4) & 0xFF : ~0u;
    Put32(output, (random() & 0xF000F000u) | (3 * i) << 16 | (random() % 16) << 8 | semantic);
    const uint32_t n = 1 + random() % 3;
    for (uint32_t k = 0; k < 3; ++k)
      Put32(kPart + 4 * (words + in.outputs + 3 * i + k),
            (random() & 0xFFFFE000u) | (k + 1 >= n ? 0x1000u : 0) | random() % in.entries);
    // An input for it: its semantic, or one just below it that no output has.
    if (in.pixel && inputs < in.inputs && (in.outputs - i <= in.inputs - inputs || rng() % 2)) {
      const bool absent = semantic && below != semantic - 1 && rng() % 8 == 0;
      Put32(kPixel + 32 + 4 * inputs++, (random() & 0xFFFFF000u) | (random() % 16) << 8 | (semantic - absent));
    }
    semantic += 1 + random() % 3;
  }
  Put32(kPixel + f.counts, (random() & ~0x203FFu) | inputs << 5 | random() % 32 | (in.flags && rng() % 16 == 0 ? 0x20000u : 0));
  Put32(kWord, random());
}

template <class C>
void Registers(C& ctx, const Form& f, bool pixel) {
  uint64_t v = 0x1111000000000000ull;
  for (auto* r : {&ctx.r13, &ctx.r14, &ctx.r15, &ctx.r16, &ctx.r17, &ctx.r18, &ctx.r19, &ctx.r20, &ctx.r21, &ctx.r22,
                  &ctx.r23, &ctx.r24, &ctx.r25, &ctx.r26, &ctx.r27, &ctx.r28, &ctx.r29, &ctx.r30, &ctx.r31})
    r->u64 = v += 0x0001000100010001ull;
  ctx.r1.u64 = kStack;
  ctx.lr = 0x82000000u;
  ctx.r3.u64 = kDevice, ctx.r7.u64 = 0;
  auto* r = f.first == 4 ? &ctx.r4 : &ctx.r3;
  auto* q = f.first == 4 ? &ctx.r5 : &ctx.r4;
  auto* w = f.first == 4 ? &ctx.r6 : &ctx.r5;
  auto* p = f.first == 4 ? &ctx.r7 : &ctx.r6;
  r->u64 = kPart, q->u64 = kCode, w->u64 = kWord, p->u64 = pixel ? kPixel : 0;
}
template <class C>
std::vector<uint64_t> Kept(const C& ctx) {
  return {ctx.r1.u64,  ctx.r13.u64, ctx.r14.u64, ctx.r15.u64, ctx.r16.u64, ctx.r17.u64, ctx.r18.u64,
          ctx.r19.u64, ctx.r20.u64, ctx.r21.u64, ctx.r22.u64, ctx.r23.u64, ctx.r24.u64, ctx.r25.u64,
          ctx.r26.u64, ctx.r27.u64, ctx.r28.u64, ctx.r29.u64, ctx.r30.u64, ctx.r31.u64, uint64_t(ctx.lr)};
}

bool Same(uint32_t from, uint32_t to) {
  return std::memcmp(g_title.arena.data() + from, g_native.arena.data() + from, to - from) == 0;
}
bool SameCall() {
  return Same(kPart - kArena, kPart - kArena + 0x1000) && Same(kPixel - kArena, kPixel - kArena + 0x1000) &&
         Same(kCode - kArena, kCode - kArena + kCopy) && Same(kWord - kArena, kWord - kArena + 0x100) &&
         Same(kDevice - kArena, kDevice - kArena + 0x1000);
}

int g_original_calls = 0;
uint32_t g_original_r3 = 0;
void Original(PPCContext& ctx, uint8_t*) { ++g_original_calls, g_original_r3 = ctx.r3.u32; }

Form FormOf(const D3dLinkShadersModel& m) { return {m.first, m.no_link_byte, m.counts, m.outputs}; }

void Reset() {
  for (Side* s : {&g_title, &g_native}) {
    std::fill(s->arena.begin(), s->arena.end(), uint8_t(0));
    s->memory = {};
    s->memory.base = s->arena.data() - kArena;
  }
  hx::g_memory = g_native.memory;
}

Input InputOf(std::mt19937_64& rng) {
  Input in;
  in.outputs = uint32_t(rng() % 17), in.inputs = uint32_t(rng() % (in.outputs + 1));
  in.entries = rng() % 8 == 0 ? 4096 : 64;
  in.pixel = rng() % 4 != 0, in.flags = true;
  return in;
}

struct Compared {
  int calls = 0, different = 0;
};
Compared Compare(const D3dLinkShadersModel& m) {
  Compared out;
  Reset();
  std::mt19937_64 rng(m.function);
  const Form f = FormOf(m);
  long linked = 0;
  for (int i = 0; i < 20000 && g_failures < 20; ++i) {
    const Input in = InputOf(rng);
    Setup(rng, f, in);
    const uint32_t word = Get32(kWord);
    std::vector<uint8_t> copy(g_title.arena.begin() + (kCode - kArena), g_title.arena.begin() + (kCode - kArena + 768));
    Ctx title{};
    PPCContext native{};
    Registers(title, f, in.pixel), Registers(native, f, in.pixel);
    const std::vector<uint64_t> kept = Kept(native);
    m.link(title, g_title.memory);
    g_original_calls = 0;
    m.handler(native, g_native.memory.base, &Original);
    const bool same = g_original_calls == 0 && SameCall() && Kept(title) == kept && Kept(native) == kept;
    CHECK(same);
    ++out.calls, out.different += !same;
    linked += Get32(kWord) != word || std::memcmp(copy.data(), g_title.arena.data() + (kCode - kArena), copy.size()) != 0;
  }
  CHECK(linked > 10000);
  CHECK(Same(0, kStack - kArena - kDead) && Same(kStack - kArena, kSize));
  return out;
}

template <uint32_t kFirst, uint32_t kByte, uint32_t kCounts, uint32_t kOutputs>
bool Run(PPCContext& ctx, const Memory& m) {
  return dd::LinkShaders<kFirst, dd::ShaderPartForm{kByte, kCounts, kOutputs}>(ctx, m);
}
struct Other {
  Form form;
  bool (*run)(PPCContext&, const Memory&);
};
template <uint32_t kFirst, uint32_t kByte, uint32_t kCounts>
void AddOutputs(std::vector<Other>& out) {
  out.push_back({{kFirst, kByte, kCounts, 9}, &Run<kFirst, kByte, kCounts, 9>});
  out.push_back({{kFirst, kByte, kCounts, 10}, &Run<kFirst, kByte, kCounts, 10>});
}
template <uint32_t kFirst, uint32_t kByte>
void AddCounts(std::vector<Other>& out) {
  AddOutputs<kFirst, kByte, 16>(out), AddOutputs<kFirst, kByte, 20>(out);
}
template <uint32_t kFirst>
void AddBytes(std::vector<Other>& out) {
  AddCounts<kFirst, dd::kNoLinkByteUnread>(out), AddCounts<kFirst, 0>(out), AddCounts<kFirst, 8>(out);
}

// Every form on the title's inputs: the title's own never differs, each other one does. The number of others that did.
int OtherForms(const D3dLinkShadersModel& m) {
  std::vector<Other> forms;
  AddBytes<3>(forms), AddBytes<4>(forms);
  const Form own = FormOf(m);
  int same = 0, caught = 0;
  for (const Other& o : forms) {
    Reset();
    std::mt19937_64 rng(m.function + 1);
    bool differs = false;
    for (int i = 0; i < 400 && !differs; ++i) {
      Input in = InputOf(rng);
      in.pixel = true;  // no register of the title's call is 0 where another form takes an address
      Setup(rng, own, in);
      Ctx title{};
      PPCContext native{};
      Registers(title, own, in.pixel), Registers(native, own, in.pixel);
      m.link(title, g_title.memory);
      differs = !o.run(native, g_native.memory) || !Same(kFrom, kTo);
    }
    if (differs && o.form == own) std::printf("FAILED %s %s: its own form differs\n", m.title, m.module);
    if (!differs && !(o.form == own))
      std::printf("FAILED %s %s: <%u, %d, %u, %u> gives the same\n", m.title, m.module, o.form.first,
                  int(o.form.no_link_byte), o.form.counts, o.form.outputs);
    CHECK(differs == !(o.form == own));
    same += !differs, caught += differs && !(o.form == own);
  }
  CHECK(same == 1);
  return caught;
}

// What the handler leaves to the title's code, with nothing written.
void Declines(const D3dLinkShadersModel& m) {
  const Form f = FormOf(m);
  const auto left = [&](auto&& change) {
    Reset();
    std::mt19937_64 rng(7);
    Setup(rng, f, {8, 6, 64, true, false});
    PPCContext ctx{};
    Registers(ctx, f, true);
    change(ctx);
    std::copy_n(g_native.arena.begin() + kFrom, kTo - kFrom, g_before.begin());
    const std::vector<uint64_t> kept = Kept(ctx);
    const uint32_t r3 = ctx.r3.u32;
    g_original_calls = 0;
    m.handler(ctx, g_native.memory.base, &Original);
    CHECK(std::memcmp(g_before.data(), g_native.arena.data() + kFrom, kTo - kFrom) == 0);
    CHECK(Kept(ctx) == kept);
    return g_original_calls == 1 && g_original_r3 == r3;
  };
  const auto argument = [&](PPCContext& ctx, uint32_t i) -> PPCRegister& {
    PPCRegister* const r[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7};
    return *r[f.first - 3 + i];
  };
  for (uint32_t i = 0; i < 4; ++i) CHECK(left([&](PPCContext& ctx) { argument(ctx, i).u64 = 0x7F000000u; }));
  CHECK(left([&](PPCContext&) {  // the last output's exports: no word with bit 12
    const uint32_t words = Get32(kPart + 28) + Get32(kPart + 24) + f.outputs;
    const uint32_t output = kPart + 4 * (words + 7);
    Put32(output, (Get32(output) & 0xF000FFFFu) | 0x800u << 16);
    Put32(kPixel + f.counts, 1);  // no input: every output is emptied
  }));
  REXCVAR_SET(any360_d3d_native_draw_helpers, false);
  CHECK(left([](PPCContext&) {}));
  REXCVAR_SET(any360_d3d_native_draw_helpers, true);
}

struct Stats {
  double average, median, low10, low1;
};
Stats StatsOf(std::vector<double>& batches) {
  std::sort(batches.begin(), batches.end());
  double sum = 0;
  for (double v : batches) sum += v;
  const size_t n = batches.size();
  return {sum / double(n), batches[n / 2], batches[std::min(n - 1, n * 90 / 100)], batches[std::min(n - 1, n * 99 / 100)]};
}
template <typename F>
std::vector<double> Batches(int calls, F&& call) {
  constexpr int kBatch = 256;
  std::vector<double> out;
  out.reserve(calls / kBatch + 1);
  for (int done = 0; done < calls; done += kBatch) {
    const auto a = std::chrono::steady_clock::now();
    for (int i = 0; i < kBatch; ++i) call();
    out.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count() / kBatch);
  }
  return out;
}
void Bench(const D3dLinkShadersModel& m, int calls) {
  Reset();
  std::mt19937_64 rng(3);
  const Form f = FormOf(m);
  Setup(rng, f, {8, 6, 64, true, false});
  Ctx title{};
  PPCContext native{};
  Registers(title, f, true), Registers(native, f, true);
  const Ctx title_entry = title;
  const PPCContext native_entry = native;
  const auto own_call = [&] {
    title.r3 = title_entry.r3, title.r4 = title_entry.r4, title.r5 = title_entry.r5, title.r6 = title_entry.r6;
    title.r7 = title_entry.r7;
    m.link(title, g_title.memory);
  };
  const auto native_call = [&] {
    native.r3 = native_entry.r3, native.r4 = native_entry.r4, native.r5 = native_entry.r5, native.r6 = native_entry.r6;
    native.r7 = native_entry.r7;
    m.handler(native, g_native.memory.base, &Original);
  };
  Batches(calls / 10, own_call), Batches(calls / 10, native_call);
  std::vector<double> own = Batches(calls, own_call);
  g_original_calls = 0;
  const auto before = any360::sys::ThreadAllocations();
  for (int i = 0; i < 1024; ++i) native_call();
  const auto spent = any360::sys::ThreadAllocations() - before;
  std::vector<double> fast = Batches(calls, native_call);
  CHECK(g_original_calls == 0 && SameCall());
  const Stats o = StatsOf(own), n = StatsOf(fast);
  std::printf("    %-15s %-13s | original %7.1f %7.1f %7.1f %7.1f | Any360 %7.1f %7.1f %7.1f %7.1f\n", m.title, m.module,
              o.average, o.median, o.low10, o.low1, n.average, n.median, n.low10, n.low1);
  const std::string name = std::string("LinkShaders (") + m.title + " " + m.module + ")";
  std::printf("  %-40s | %10.2f | %10.2f %9.3f %7.4f | %9.2fx\n", name.c_str(), o.median, n.median,
              double(spent.bytes) / 1024, double(spent.count) / 1024, o.median / n.median);
}

}  // namespace

int main(int argc, char** argv) {
  const bool bench = argc > 1 && std::string(argv[1]) == "--bench";
  const int calls = std::clamp(bench && argc > 2 ? std::atoi(argv[2]) : 200000, 2560, 4000000);
  const std::string only = argc > 1 && !bench ? argv[1] : "";
  REXCVAR_SET(any360_d3d_native_draw_helpers, true);
  int modules = 0, titles = 0;
  for (const D3dLinkShadersTitle* t = kD3dLinkShadersTitles; t->title; ++t) {
    if (!only.empty() && only != t->title) continue;
    ++titles;
    if (t->refused) std::printf("FAILED %s %s\n", t->title, t->refused), ++g_failures;
  }
  if (!titles) {
    std::printf("host_d3d_link_shaders_tests: no generated code of %s on this machine\n", only.empty() ? "a title" : only.c_str());
    return 77;
  }
  if (bench) std::printf("ns a call: average, median, 10%% low, 1%% low over batches of 256; %d calls\n", calls);
  for (const D3dLinkShadersModel* m = kD3dLinkShadersModels; m->title; ++m) {
    if (!only.empty() && only != m->title) continue;
    ++modules;
    if (bench) {
      Bench(*m, calls);
      continue;
    }
    const int before = g_failures;
    const Compared c = Compare(*m);
    const int caught = OtherForms(*m);
    Declines(*m);
    std::printf("  %s %s sub_%08X <%u, %d, %u, %u>: %d calls, %d different, %d other forms caught%s\n", m->title, m->module,
                m->function, m->first, int(m->no_link_byte), m->counts, m->outputs, c.calls, c.different, caught,
                g_failures == before ? "" : ": FAILED");
  }
  if (!modules) std::printf("FAILED no LinkShaders read in the generated code\n"), ++g_failures;
  std::printf("host_d3d_link_shaders_tests: %d title modules, %ld checks, %d failing\n", modules, g_checks, g_failures);
  return g_failures ? 1 : 0;
}
