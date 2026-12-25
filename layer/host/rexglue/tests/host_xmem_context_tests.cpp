// XMemCreateDecompressionContext's and XMemDestroyDecompressionContext's bindings (any360/host/xdk_natives.h) against
// the title's own functions without them (GTA IV; tools/ppc_model.py --external the title's allocator and its free,
// which are the recording stand-ins below). Each call runs twice from the same registers and guest arena: the title's
// function alone, then through the binding, which runs the same function and makes or forgets the host stream
// XMemDecompressStream decodes with. Compared: every register, every byte of the arena and the allocator's calls with
// their arguments and return addresses.
//
// Inputs: codec 0 and 1, parameters given or not, windows given or the default, flags 0, 1, 0x80000000 and random, an
// allocation that fails; codec 2 and above only with a failed allocation (the title's code then writes to address 8);
// contexts destroyed as made, with another codec, and with the flag that has them freed cleared.
//
// This shows that the bindings change nothing the title sees, not that a native replaces the functions.
// Control: a byte of the arena changed after one binding must be found.
// Run: host_xmem_context_tests [calls]
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

#include <emmintrin.h>

#include "any360/host/xdk_natives.h"
#include "any360/sys/xmem_stream.h"
#include "any360/xdk/ppc_model.h"

namespace {
void External(any360::xdk::ppc_model::Ctx& c, uint32_t address);
}
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) ::External(ctx, address)
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) std::abort()
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xmem_context_model.h"

namespace {

using namespace any360::host::rexglue::xdk;
using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
using any360::xdk::ppc_model::Load32;
using any360::xdk::ppc_model::Store32;
using any360::xdk::ppc_model::Store64;

constexpr uint32_t kArena = 0x40000000u, kSize = 0x200000u;
constexpr uint32_t kStackPointer = kArena + 0x8000, kOut = kArena + 0x100, kParameters = kArena + 0x200,
                   kHeap = kArena + 0x10000;
constexpr uint32_t kFlushBits = 0x8040;
std::vector<uint8_t> g_arena(kSize);
Memory g_guest;
std::vector<uint32_t> g_log;
bool g_fail = false;

void External(Ctx& c, uint32_t address) {
  g_log.insert(g_log.end(), {address, c.r3.u32, c.r4.u32, uint32_t(c.lr)});
  Store32(g_guest, c.r1.u32 - 8, uint32_t(c.lr));
  Store64(g_guest, c.r1.u32 - 16, c.r31.u64);
  if (address == ANY360_XMEM_ALLOC) c.r3.u64 = g_fail ? 0 : kHeap;
  else if (address != ANY360_XMEM_FREE) std::abort();
}

struct Regs {
  std::array<uint64_t, 32> r{}, f{};
  std::array<std::array<uint64_t, 2>, 128> v{};
  uint64_t lr = 0, ctr = 0;
  uint32_t cr = 0, xer = 0, control = 0;
  bool operator==(const Regs&) const = default;
};
template <typename C>
void Put(C& c, const Regs& s) {
#define ANY360_PUT(n) c.r##n.u64 = s.r[n], c.f##n.u64 = s.f[n];
  ANY360_PPC_MODEL_REGS(ANY360_PUT)
#undef ANY360_PUT
  for (int n = 0; n < 128; ++n) (&c.v0)[n].u64[0] = s.v[n][0], (&c.v0)[n].u64[1] = s.v[n][1];
  for (int n = 0; n < 8; ++n) {
    const uint32_t field = s.cr >> (28 - 4 * n);
    (&c.cr0)[n].lt = field >> 3 & 1, (&c.cr0)[n].gt = field >> 2 & 1, (&c.cr0)[n].eq = field >> 1 & 1;
    (&c.cr0)[n].so = field & 1;
  }
  c.lr = s.lr, c.ctr.u64 = s.ctr;
  c.xer.so = s.xer >> 2 & 1, c.xer.ov = s.xer >> 1 & 1, c.xer.ca = s.xer & 1;
  c.fpscr.csr = s.control;
  _mm_setcsr(s.control);
}
template <typename C>
Regs Get(const C& c) {
  Regs s;
#define ANY360_GET(n) s.r[n] = c.r##n.u64, s.f[n] = c.f##n.u64;
  ANY360_PPC_MODEL_REGS(ANY360_GET)
#undef ANY360_GET
  for (int n = 0; n < 128; ++n) s.v[n] = {(&c.v0)[n].u64[0], (&c.v0)[n].u64[1]};
  for (int n = 0; n < 8; ++n) {
    const auto& field = (&c.cr0)[n];
    s.cr |= uint32_t(field.lt << 3 | field.gt << 2 | field.eq << 1 | field.so) << (28 - 4 * n);
  }
  s.lr = c.lr, s.ctr = c.ctr.u64;
  s.xer = uint32_t(c.xer.so << 2 | c.xer.ov << 1 | c.xer.ca);
  s.control = _mm_getcsr();
  return s;
}

using Function = void (*)(Ctx&, const Memory&);
constexpr Function kCreate = &any360::xdk::reference::xmem_context::ANY360_XMEM_CREATE;
constexpr Function kDestroy = &any360::xdk::reference::xmem_context::ANY360_XMEM_DESTROY;
template <Function F>
void Own(PPCContext& p, uint8_t*) {
  Ctx c;
  Put(c, Get(p));
  F(c, g_guest);
  Put(p, Get(c));
}

std::mt19937_64 g_random(0x5EED);
uint32_t Below(uint32_t n) { return uint32_t(g_random() % n); }
Regs Random() {
  Regs s;
  for (int n = 0; n < 32; ++n) s.r[n] = g_random(), s.f[n] = g_random();
  for (auto& v : s.v) v = {g_random(), g_random()};
  s.lr = 0x82000000u | (g_random() & 0xFFFFFC), s.ctr = g_random();
  s.cr = uint32_t(g_random()), s.xer = Below(8), s.control = 0x1F80 | (Below(2) ? kFlushBits : 0) | Below(4) << 13;
  s.r[1] = kStackPointer;
  return s;
}
void Low(uint64_t& r, uint32_t value) { r = (r & 0xFFFFFFFF00000000ull) | value; }

struct Check {
  uint64_t calls = 0, different = 0;
  bool harm = false, print = true;
};
// One call on both sides; the arena and `out` are left as the title's own call left them.
bool Compare(Check& check, const char* what, const Regs& in, Function title, any360::host::rexglue::GuestFunction own,
             void (*binding)(PPCContext&, uint8_t*, any360::host::rexglue::GuestFunction), Regs& out) {
  ++check.calls;
  const std::vector<uint8_t> before = g_arena;
  g_log.clear();
  Ctx c;
  Put(c, in);
  title(c, g_guest);
  out = Get(c);
  _mm_setcsr(0x1F80);
  const std::vector<uint8_t> after = g_arena;
  const std::vector<uint32_t> log = g_log;
  g_arena = before;
  g_log.clear();
  auto p = std::make_unique<PPCContext>();
  Put(*p, in);
  binding(*p, g_guest.base, own);
  const Regs bound = Get(*p);
  _mm_setcsr(0x1F80);
  if (check.harm) g_arena[kHeap - kArena + 24] ^= 1;
  const char* differs = !(bound == out) ? "a register" : g_arena != after ? "the arena" : g_log != log ? "the allocator's calls" : nullptr;
  g_arena = after;
  if (!differs) return true;
  if (check.print && check.different < 8) {
    std::printf("DIFFERENT: %s, call %llu: %s (r3 %016llx r4 %016llx r5 %016llx r6 %016llx; r3 after: title %016llx, bound %016llx)\n",
                what, (unsigned long long)check.calls, differs, (unsigned long long)in.r[3], (unsigned long long)in.r[4],
                (unsigned long long)in.r[5], (unsigned long long)in.r[6], (unsigned long long)out.r[3], (unsigned long long)bound.r[3]);
  }
  ++check.different;
  return false;
}

}  // namespace

int main(int argc, char** argv) {
  const uint32_t calls = argc > 1 ? uint32_t(std::atoi(argv[1])) : 600;
  g_guest.base = g_arena.data() - kArena;
  g_memory = g_guest;
  g_mode = Mode::kNative;
  any360::sys::XMemStreams& streams = any360::sys::XMemDecompressStreams();
  Check create, destroy;
  uint64_t failed = 0, other_codec = 0, no_parameters = 0, plain = 0, made = 0, codec_1 = 0, codec_not_1 = 0, freed = 0,
           not_freed = 0, streams_wrong = 0;
  const uint32_t windows[] = {0, 0x8000, 0x10000, 0x20000, 0x40000, 0x80000, 0x100000};
  for (uint32_t n = 0; n < calls; ++n) {
    for (uint32_t i = 0; i < 0x10000 + 0x3000; i += 8) Store64(g_guest, kArena + i, g_random());
    Regs in = Random(), out;
    g_fail = Below(5) == 0;
    const uint32_t codec = g_fail && Below(2) ? 2 + uint32_t(g_random() >> 33) : Below(4) != 0;
    const bool parameters = Below(4) != 0;
    const uint32_t flag_cases[] = {0, 1, 1, 0x80000000u, uint32_t(g_random())}, flags = flag_cases[Below(5)];
    Store32(g_guest, kParameters + 4, windows[Below(7)]);
    Store32(g_guest, kParameters + 8, Below(2) ? 0 : 0x80000);
    Low(in.r[3], codec), Low(in.r[4], parameters ? kParameters : 0), Low(in.r[5], flags), Low(in.r[6], kOut);
    failed += g_fail, other_codec += codec >= 2, no_parameters += !parameters, plain += !(flags & 1);
    Compare(create, "XMemCreateDecompressionContext", in, kCreate, &Own<kCreate>, &XMemCreateDecompressionContext, out);
    if (uint32_t(out.r[3])) continue;
    const uint32_t context = Load32(g_guest, kOut);
    const bool stream = streams.Find(context) != nullptr;
    made += stream;
    if (stream && !(codec == 1 && (flags & 1))) ++streams_wrong;

    in = Random();
    const uint32_t change = Below(4);
    if (change == 0) Store32(g_guest, context + 4, uint32_t(g_random()) | 2);
    if (change == 1) Store32(g_guest, context + 8, Load32(g_guest, context + 8) & ~0x40000000u);
    ++(Load32(g_guest, context + 4) == 1 ? codec_1 : codec_not_1);
    ++(Load32(g_guest, context + 8) & 0x40000000u ? freed : not_freed);
    Low(in.r[3], context);
    Compare(destroy, "XMemDestroyDecompressionContext", in, kDestroy, &Own<kDestroy>, &XMemDestroyDecompressionContext, out);
    if (streams.Find(context)) ++streams_wrong;
  }
  int bad = create.different || destroy.different || streams_wrong;
  std::printf("%s: XMemCreateDecompressionContext: %llu calls, %llu different (allocation failed %llu, codec 2 and above %llu, "
              "no parameters %llu, not a stream %llu; host streams made %llu)\n",
              create.different ? "FAILED" : "ok", (unsigned long long)create.calls, (unsigned long long)create.different,
              (unsigned long long)failed, (unsigned long long)other_codec, (unsigned long long)no_parameters,
              (unsigned long long)plain, (unsigned long long)made);
  std::printf("%s: XMemDestroyDecompressionContext: %llu calls, %llu different (codec 1 %llu, another %llu, freed %llu, not "
              "freed %llu)\n",
              destroy.different ? "FAILED" : "ok", (unsigned long long)destroy.calls, (unsigned long long)destroy.different,
              (unsigned long long)codec_1, (unsigned long long)codec_not_1, (unsigned long long)freed, (unsigned long long)not_freed);
  if (streams_wrong) std::printf("FAILED: %llu host streams made or kept that should not be\n", (unsigned long long)streams_wrong);
  for (uint64_t count : {failed, other_codec, no_parameters, plain, made, codec_1, codec_not_1, freed, not_freed}) {
    if (!count) std::printf("FAILED: a case above was never called\n"), bad = 1;
  }
  Check harm;
  harm.harm = true, harm.print = false;
  g_fail = false;
  Regs in = Random(), out;
  Low(in.r[3], 1), Low(in.r[4], 0), Low(in.r[5], 1), Low(in.r[6], kOut);
  const bool missed = Compare(harm, "control", in, kCreate, &Own<kCreate>, &XMemCreateDecompressionContext, out);
  std::printf("control: a byte changed after the binding %s\n", missed ? "MISSED" : "caught");
  std::printf("host_xmem_context_tests: the title's own code runs under both bindings, which add nothing visible: %s\n",
              bad || missed ? "FAILED" : "ok");
  return bad || missed ? 1 : 0;
}
