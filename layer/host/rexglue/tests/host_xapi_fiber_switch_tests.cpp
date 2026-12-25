// XAPI's SwitchToFiber, DeleteFiber and ConvertFiberToThread bindings (any360/host/guest_fibers.h) against the titles'
// own functions, for each title whose generated code is on this machine (Forza Motorsport 2, Far Cry 3).
//
// The title's SwitchToFiber cannot switch in recompiled code (its blr returns to the host caller), but it is a whole
// description of a switch: registers saved in one structure, loaded from another, a tail call to
// KeSetCurrentStackPointers. Its recompiled statements (tools/xapi_fiber_models.py --switch) run here on one register
// file, and what they leave is what the resumed fiber gets back. The same script of steps (each with every register of
// the running side random: switches between seven fibers, structures freed and made again, the ends below) then runs
// through the bindings, on host fibers, on a second copy of the guest arena. After every step are compared: the
// registers the step gives back, every byte of the arena (the structures, the KTHREAD, the stacks) and the calls made
// (the kernel's and the allocator's, with their arguments and return addresses).
//
// What differs on purpose is not compared as equal but checked against what it has to be, counted and printed with its
// reason (kListed). Ends of a script: ConvertFiberToThread on the thread's fiber, twice (the second refuses);
// DeleteFiber of the running fiber, a started one or the thread's own (up to the thread's exit); ConvertFiberToThread
// on a started fiber, then the thread's exit.
//
// Control: the bindings with the other title's VMX layout, and a register changed after one switch: both must be found.
// Run: host_xapi_fiber_switch_tests [rounds | --time]
// --time: a switch between two fibers, there and back, on both sides. The title's side is its statements on one
// register file: no host stack changes, so it is less than what a switch needs.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#include <emmintrin.h>

#include "any360/host/guest_fibers.h"
#include "any360/xdk/ppc_model.h"

namespace {
void External(any360::xdk::ppc_model::Ctx& c, uint32_t address);
void Import(any360::xdk::ppc_model::Ctx& c, int ordinal);
}  // namespace
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) ::External(ctx, address)
#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) ::Import(ctx, ordinal)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xapi_fiber_switch_models.h"

namespace {

using namespace any360::host::rexglue::xdk;
using any360::host::rexglue::GuestFunction;
using any360::sys::FiberLayout;
using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
using any360::xdk::ppc_model::Load32;
using any360::xdk::ppc_model::Load64;
using any360::xdk::ppc_model::Store32;
using any360::xdk::ppc_model::Store64;

constexpr uint32_t kArena = 0x40000000u, kSize = 0x10000u;
constexpr uint32_t kPcr = kArena + 0x100, kThread = kArena + 0x1000, kProcess = kArena + 0x2000;
constexpr uint32_t kStacks = kArena + 0x4000, kStackSize = 0x800, kStructures = kArena + 0x9000, kStructureSize = 2640;
constexpr uint32_t kFibers = 7, kMain = 0;  // fiber 0 is the thread's own (ConvertThreadToFiber's)
constexpr uint32_t kStartThunk = 0x82100000u;
constexpr uint32_t kThreadFiber = 356, kThreadTop = 208, kThreadBase = 92, kThreadLimit = 96;
uint32_t Structure(uint32_t fiber) { return kStructures + fiber * kStructureSize; }
uint32_t StackTop(uint32_t fiber) { return kStacks + (fiber + 1) * kStackSize; }

uint64_t Mix(uint64_t seed, uint64_t i) {
  uint64_t x = seed * 0x9E3779B97F4A7C15ull + i * 0xBF58476D1CE4E5B9ull + 0x94D049BB133111EBull;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}

// ------------------------------------------------------------------------------------------------- the register file

constexpr uint32_t kFlushBits = 0x8040;
struct Regs {
  std::array<uint64_t, 32> r{}, f{};
  std::array<std::array<uint64_t, 2>, 128> v{};
  uint32_t cr = 0, rounding = 0, flush = 0, xer = 0;  // flush: the host's flush to zero; xer: so, ov, ca
  uint64_t lr = 0, ctr = 0;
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
  c.fpscr.csr = (_mm_getcsr() & ~kFlushBits) | (s.flush ? kFlushBits : 0);
  c.fpscr.storeFromGuest(s.rounding);
}
template <typename C>
Regs Get(C& c) {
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
  s.rounding = uint32_t(c.fpscr.loadFromHost()), s.flush = (c.fpscr.csr & kFlushBits) != 0;
  return s;
}

// ------------------------------------------------------------------------------------------------------- the two sides

struct Side {
  std::unique_ptr<uint8_t[]> bytes = std::make_unique<uint8_t[]>(kSize + 64);
  uint8_t* arena = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(bytes.get()) + 63) & ~uintptr_t(63));
  Memory memory{arena - kArena};
  std::vector<uint32_t> log;
  bool quiet = false;  // the title's own kernel call in a switch to the running fiber
};
enum class Kind { kSwitch, kDelete, kMake, kConvert, kExit, kEnd };
struct Step {
  Kind kind;
  uint32_t fiber;
  uint64_t seed;
};
struct ThreadExit {};

// What happened to a fiber's structure since it was made.
struct Saved {
  size_t image = 0;    // its bytes when it was made (Run::images)
  uint64_t r1 = 0;     // the r1 of the last switch that left it, or the one it was made with
  bool left = false;   // a switch left it
  bool saved = false;  // the title wrote its save area (a switch left it, or a switch to itself)
  bool self = false;   // the last to write it was a switch to itself
  uint32_t mode = 0;   // what its fpscr doubleword was made with (Make)
};

// What the title's side was after a step.
struct Event {
  const char* what = "";
  bool exact = true;           // every register is compared (no switch happened)
  bool first = false;          // the resumed fiber had never run
  Regs regs, left, switcher;   // what came back; what the resumed fiber left with; the side that switched to it
  std::vector<uint8_t> arena;
  size_t log = 0;
  std::array<Saved, kFibers> structures;
};

enum Listed { kVolatile, kFloatVolatile, kVmxOutside, kFlush, kSaveArea, kToken, kSelfSwitch, kListedCount };
constexpr const char* kListed[kListedCount][2] = {
    {"r0, r3-r12, ctr or xer after a switch",
     "volatile in the ABI; the title leaves its own scratch values, the native gives a resumed fiber its own back"},
    {"f0-f13 after a switch",
     "volatile in the ABI; the title leaves the other side's (f0 its fpscr), the native gives a resumed fiber its own back"},
    {"VMX registers the title's build does not save",
     "the title leaves the other side's values in them, the native gives a resumed fiber its own back"},
    {"the host's flush to zero in a resumed fiber",
     "no guest register: the title's stfd turns it off, the native gives a resumed fiber its own back; recompiled code sets "
     "it before each use"},
    {"the save area of a structure (r14-r31, cr, f14-f31, VMX)",
     "the title saves there; the native keeps the registers with the host fiber and leaves the structure as it was made"},
    {"the lr word (+28) of a structure a switch left",
     "the title saves lr there; the native its host fiber's token, an odd value"},
    {"a switch to the running fiber",
     "the title saves and loads the same registers and calls the kernel with the stack it has; the native returns"},
};

struct Run {
  const XapiFiberSwitchModel* model = nullptr;
  std::vector<Step> script;
  Side title, native;
  std::vector<std::vector<uint8_t>> images;
  std::vector<Event> events;
  const FiberLayout* layout = nullptr;
  size_t position = 0, event = 0;
  uint64_t seed = 0;
  int harm_at = -1;
  bool print = true;
  uint64_t different = 0;
  std::array<uint64_t, kListedCount> listed{};
  std::array<uint64_t, 4> modes{};  // first starts by Make's mode
  uint64_t other_mode = 0;          // first starts whose rounding mode is not the switching side's
  std::array<uint64_t, 6> calls{};  // switches, first starts, deletes, self deletes, converts, refused converts
};
Run* g_run = nullptr;
Side* g_side = nullptr;

// Stand-ins for what both sides call.
template <typename C>
void StackPointers(C& c) {
  Side& s = *g_side;
  if (!s.quiet) s.log.insert(s.log.end(), {155, c.r3.u32, uint32_t(c.r3.u64 >> 32), c.r4.u32, c.r5.u32, c.r6.u32, c.r7.u32});
  Store32(s.memory, c.r4.u32 + kThreadTop, c.r5.u32);
  Store32(s.memory, c.r4.u32 + kThreadBase, c.r6.u32);
  Store32(s.memory, c.r4.u32 + kThreadLimit, c.r7.u32);
  c.r1.u64 = c.r3.u64;
}
void NativeStackPointers(PPCContext& ctx, uint8_t*) { StackPointers(ctx); }

void ConvertOwn(PPCContext& p, uint8_t*) {
  Ctx c;
  Put(c, Get(p));
  g_run->model->convert(c, g_side->memory);
  Put(p, Get(c));
}
void DeleteOwn(PPCContext& p, uint8_t*) {
  Ctx c;
  Put(c, Get(p));
  g_run->model->remove(c, g_side->memory);
  Put(p, Get(c));
}
void SwitchOwn(PPCContext&, uint8_t*) {
  std::printf("FAILED: the binding ran the title's own SwitchToFiber\n");
  ++g_run->different;
}

void Arrive(const Regs& regs);
void External(Ctx& c, uint32_t address) {
  Side& s = *g_side;
  const XapiFiberSwitchModel& m = *g_run->model;
  if (address == m.convert_address) {
    if (g_side == &g_run->title) return m.convert(c, s.memory);
    PPCContext p{};
    Put(p, Get(c));
    XapiConvertFiberToThread(p, s.memory.base, &ConvertOwn);
    Put(c, Get(p));
    return;
  }
  if (address == m.free) {
    s.log.insert(s.log.end(), {1, c.r3.u32, c.r4.u32, uint32_t(c.lr)});
    Store32(s.memory, c.r1.u32 - 8, uint32_t(c.lr));
    Store64(s.memory, c.r1.u32 - 16, c.r31.u64);
    return;
  }
  if (address == m.exit_thread) {
    s.log.insert(s.log.end(), {2, c.r3.u32, uint32_t(c.lr)});
    Arrive(Get(c));
    throw ThreadExit{};
  }
  std::printf("a call to %08X: no stand-in\n", address);
  std::abort();
}
void Import(Ctx& c, int ordinal) {
  if (ordinal == 155) return StackPointers(c);
  if (ordinal == 188) {
    g_side->log.insert(g_side->log.end(), {188, c.r3.u32, c.r4.u32, uint32_t(c.lr)});
    return;
  }
  std::printf("a call to the kernel's %d: no stand-in\n", ordinal);
  std::abort();
}

// ------------------------------------------------------------------------------------------------------- the comparison

void Different(const Event& e, const char* what, uint32_t index, uint64_t title, uint64_t native) {
  Run& run = *g_run;
  if (run.print && run.different < 12) {
    std::printf("DIFFERENT: %s, event %zu (%s): %s %u: title %016llx, native %016llx\n", run.model->title, run.event, e.what,
                what, index, (unsigned long long)title, (unsigned long long)native);
  }
  ++run.different;
}

void CompareRegs(const Event& e, const Regs& n) {
  Run& run = *g_run;
  const Regs& t = e.regs;
  const FiberLayout& l = *run.model->layout;
  const auto same = [&](const char* what, uint32_t index, uint64_t title, uint64_t native) {
    if (title != native) Different(e, what, index, title, native);
  };
  // A value of its own back (a resumed fiber), or the switching side's (one that starts): counted where the title's
  // differs.
  const auto listed = [&](Listed which, const char* what, uint32_t index, uint64_t title, uint64_t native, uint64_t left,
                          uint64_t switcher) {
    same(what, index, e.first ? switcher : left, native);
    run.listed[which] += title != native;
  };
  for (uint32_t i = 0; i < 32; ++i) {
    const bool kept = i == 1 || i == 2 || i >= 13;
    if (e.exact || kept) same("r", i, t.r[i], n.r[i]);
    else if (e.first && i >= 3 && i <= 7) same("r (the kernel call's)", i, t.r[i], n.r[i]);
    else listed(kVolatile, "r", i, t.r[i], n.r[i], e.left.r[i], e.switcher.r[i]);
    if (e.exact || i >= 14) same("f", i, t.f[i], n.f[i]);
    else listed(kFloatVolatile, "f", i, t.f[i], n.f[i], e.left.f[i], e.switcher.f[i]);
  }
  for (uint32_t i = 0; i < 128; ++i) {
    for (int half = 0; half < 2; ++half) {
      if (e.exact || (i >= l.vmx_first && i < l.vmx_first + l.vmx_count)) same("v", i, t.v[i][half], n.v[i][half]);
      else listed(kVmxOutside, "v", i, t.v[i][half], n.v[i][half], e.left.v[i][half], e.switcher.v[i][half]);
    }
  }
  same("cr", 0, t.cr, n.cr);
  same("lr", 0, t.lr, n.lr);
  if (e.exact) same("ctr", 0, t.ctr, n.ctr);
  else listed(kVolatile, "ctr", 0, t.ctr, n.ctr, e.left.ctr, e.switcher.ctr);
  if (e.exact) same("xer", 0, t.xer, n.xer);
  else listed(kVolatile, "xer", 0, t.xer, n.xer, e.left.xer, e.switcher.xer);
  same("rounding mode", 0, t.rounding, n.rounding);
  if (e.exact || e.first) same("flush", 0, t.flush, n.flush);
  else listed(kFlush, "flush", 0, t.flush, n.flush, e.left.flush, 0);
}

void CompareArena(const Event& e) {
  Run& run = *g_run;
  const uint8_t* n = run.native.arena;
  const uint8_t* t = e.arena.data();
  if (std::memcmp(n, t, kSize) == 0) return;
  const FiberLayout& l = *run.model->layout;
  for (uint32_t at = 0; at < kSize; ++at) {
    if (n[at] == t[at]) continue;
    const uint32_t offset = at - (kStructures - kArena), fiber = offset / kStructureSize, field = offset % kStructureSize;
    if (at >= kStructures - kArena && fiber < kFibers && e.structures[fiber].saved) {
      const Saved& s = e.structures[fiber];
      const std::vector<uint8_t>& image = run.images[s.image];
      if (field >= l.lr && field < l.lr + 4) {
        const bool token = n[at - field + l.lr + 3] & 1;
        if (s.left ? token : n[at] == image[field]) {
          ++run.listed[kToken];
          continue;
        }
      }
      const bool area = (field >= l.gprs && field < l.gprs + 144) || (field >= l.cr && field < l.cr + 4) ||
                        (field >= l.fprs && field < l.fprs + 144) ||
                        (field >= l.vmx + 16 * l.vmx_first && field < l.vmx + 16 * (l.vmx_first + l.vmx_count));
      if (area && n[at] == image[field]) {
        ++run.listed[kSaveArea];
        continue;
      }
      if (s.self && field >= l.r1 && field < l.r1 + 8 && n[at] == uint8_t(s.r1 >> (8 * (l.r1 + 7 - field)))) continue;
    }
    Different(e, "byte at", kArena + at, t[at], n[at]);
  }
}

// ------------------------------------------------------------------------------------------------- running the script

uint32_t Running(const Side& s) { return Load32(s.memory, kThread + kThreadFiber); }

// The registers a step starts from: all random but r1 (on the running fiber's stack), r2 and r13; r3 the step's fiber.
Regs Inputs(const Step& step, uint32_t running, uint64_t r2) {
  Regs s;
  for (uint32_t i = 0; i < 32; ++i) s.r[i] = Mix(step.seed, i), s.f[i] = Mix(step.seed, 100 + i);
  for (uint32_t i = 0; i < 128; ++i) s.v[i] = {Mix(step.seed, 200 + 2 * i), Mix(step.seed, 201 + 2 * i)};
  s.r[1] = StackTop(running) - 80 - 16 * (Mix(step.seed, 500) % 24);
  s.r[2] = r2, s.r[13] = kPcr;
  s.r[3] = (s.r[3] & 0xFFFFFFFF00000000ull) | Structure(step.fiber);
  s.cr = uint32_t(Mix(step.seed, 501)), s.lr = 0x82000000u | (Mix(step.seed, 502) & 0xFFFFFC), s.ctr = Mix(step.seed, 503);
  s.rounding = Mix(step.seed, 504) & 3, s.xer = Mix(step.seed, 505) & 7;
  s.flush = Mix(step.seed, 506) & 1;
  return s;
}

// The structure as CreateFiber leaves it, the rest of its bytes random (the heap's): +0 the parameter, +4, +8, +12 the
// stack, +28 the start thunk, +48 r1. The fpscr doubleword (+304) by mode: 0, as in a new block; a
// rounding mode other than nearest; random bits; what the memory held, the last fiber's there.
uint32_t ModeOf(uint64_t seed) { return uint32_t(Mix(seed, 2000) >> 8) % 4; }
void Make(Side& s, uint32_t fiber, uint64_t seed) {
  const uint32_t at = Structure(fiber), top = StackTop(fiber);
  const uint32_t mode = ModeOf(seed);
  for (uint32_t i = 0; i < kStructureSize; i += 8) {
    if (i != 304 || mode == 2) Store64(s.memory, at + i, Mix(seed, 1000 + i));
    else if (mode != 3) Store64(s.memory, at + i, mode ? 1 + Mix(seed, 2001) % 3 : 0);
  }
  Store32(s.memory, at + 4, top), Store32(s.memory, at + 8, top), Store32(s.memory, at + 12, top - kStackSize);
  Store32(s.memory, at + 28, kStartThunk);
  Store64(s.memory, at + 48, top - 80);
}
uint32_t FiberOf(uint32_t structure) { return (structure - kStructures) / kStructureSize; }

void Setup(Side& s, uint64_t seed) {
  for (uint32_t i = 0; i < kSize; i += 8) Store64(s.memory, kArena + i, Mix(seed, 5000 + i));
  Store32(s.memory, kPcr + 256, kThread);
  Store32(s.memory, kPcr + 336, 0);
  Store32(s.memory, kThread + 132, kProcess);
  for (uint32_t f = 0; f < kFibers; ++f) Make(s, f, Mix(seed, f));
  Store32(s.memory, kThread + kThreadFiber, Structure(kMain));
  Store32(s.memory, kThread + kThreadTop, StackTop(kMain));
  Store32(s.memory, kThread + kThreadBase, StackTop(kMain));
  Store32(s.memory, kThread + kThreadLimit, StackTop(kMain) - kStackSize);
  s.log.clear();
}

// The title's side: what the next event is recorded with.
struct TitleState {
  std::array<Saved, kFibers> structures;
  std::array<Regs, kFibers> left;
  Event next;
};
TitleState* g_title = nullptr;

// A step's end on the running side: recorded by the title's, compared by the native's.
void Arrive(const Regs& regs) {
  Run& run = *g_run;
  if (g_side == &run.title) {
    Event e = g_title->next;
    e.regs = regs;
    e.arena.assign(run.title.arena, run.title.arena + kSize);
    e.log = run.title.log.size();
    e.structures = g_title->structures;
    run.events.push_back(std::move(e));
    return;
  }
  if (run.event >= run.events.size()) {
    ++run.different;
    return;
  }
  const Event& e = run.events[run.event];
  CompareRegs(e, regs);
  CompareArena(e);
  if (e.log != run.native.log.size() ||
      !std::equal(run.native.log.begin(), run.native.log.end(), run.title.log.begin())) {
    Different(e, "calls made", 0, e.log, run.native.log.size());
  }
  ++run.event;
}

void RunTitle(Run& run, uint64_t r2) {
  TitleState state;
  g_title = &state;
  g_side = &run.title;
  const Memory& m = run.title.memory;
  const auto image = [&](uint32_t fiber, uint32_t mode) {
    const uint8_t* at = m.Host(Structure(fiber));
    const bool was_left = state.structures[fiber].left;
    run.images.emplace_back(at, at + kStructureSize);
    state.structures[fiber] = {run.images.size() - 1, StackTop(fiber) - 80, false, false, false, mode == 3 && !was_left ? 2 : mode};
  };
  for (uint32_t f = 0; f < kFibers; ++f) image(f, ModeOf(Mix(run.seed, f)));
  try {
    for (const Step& step : run.script) {
      const uint32_t running_at = Running(run.title), running = running_at ? FiberOf(running_at) : kMain;
      const Regs in = Inputs(step, running, r2);
      Event& next = state.next;
      next = {};
      Ctx c;
      Put(c, in);
      switch (step.kind) {
        case Kind::kSwitch: {
          next.what = "SwitchToFiber";
          next.exact = false;
          next.first = !state.structures[step.fiber].left && step.fiber != running;
          const bool self = step.fiber == running;
          state.left[running] = in;
          Saved& s = state.structures[running];
          s.saved = true, s.self = self;
          if (!self) s.left = true, s.r1 = in.r[1];
          next.left = state.left[step.fiber];
          next.switcher = in;
          run.title.quiet = self;
          run.model->switch_to(c, m);
          run.title.quiet = false;
          run.listed[kSelfSwitch] += self;
          run.calls[0] += 1, run.calls[1] += next.first;
          const Regs out = Get(c);
          if (next.first) ++run.modes[state.structures[step.fiber].mode], run.other_mode += out.rounding != in.rounding;
          Arrive(out);
          break;
        }
        case Kind::kDelete:
          next.what = step.fiber == running ? "DeleteFiber of the running fiber" : "DeleteFiber";
          run.calls[step.fiber == running ? 3 : 2] += 1;
          run.model->remove(c, m);
          Arrive(Get(c));
          break;
        case Kind::kConvert:
          next.what = running_at ? "ConvertFiberToThread" : "ConvertFiberToThread, no fiber";
          run.calls[running_at ? 4 : 5] += 1;
          run.model->convert(c, m);
          Arrive(Get(c));
          break;
        case Kind::kMake:
          Make(run.title, step.fiber, step.seed);
          image(step.fiber, ModeOf(step.seed));
          break;
        case Kind::kExit:
          throw ThreadExit{};
        case Kind::kEnd:
          return;
      }
    }
  } catch (const ThreadExit&) {
  }
}

uint64_t g_r2 = 0;
// Every fiber's guest code on the native side, the thread's own included.
void Script(PPCContext& ctx) {
  Run& run = *g_run;
  uint8_t* base = run.native.memory.base;
  for (;;) {
    const Step step = run.script[run.position++];
    const uint32_t running_at = Running(run.native), running = running_at ? FiberOf(running_at) : kMain;
    if (step.kind != Kind::kMake && step.kind != Kind::kExit && step.kind != Kind::kEnd) Put(ctx, Inputs(step, running, g_r2));
    switch (step.kind) {
      case Kind::kSwitch:
        XapiSwitchToFiber(ctx, base, &SwitchOwn, run.layout);
        if (run.harm_at >= 0 && int(run.event) >= run.harm_at) run.harm_at = -1, ctx.r20.u64 ^= 1;
        Arrive(Get(ctx));
        break;
      case Kind::kDelete:
        XapiDeleteFiber(ctx, base, &DeleteOwn);
        Arrive(Get(ctx));
        break;
      case Kind::kConvert:
        XapiConvertFiberToThread(ctx, base, &ConvertOwn);
        Arrive(Get(ctx));
        break;
      case Kind::kMake:
        Make(run.native, step.fiber, step.seed);
        break;
      case Kind::kExit:
        throw ThreadExit{};
      case Kind::kEnd:
        return;
    }
  }
}
void Start(PPCContext& ctx, uint8_t*) {
  Arrive(Get(ctx));
  Script(ctx);
}
void Back(PPCContext& ctx, uint8_t* base) {
  for (;;) {
    ctx.r3.u64 = Structure(kMain);
    XapiSwitchToFiber(ctx, base, &SwitchOwn, g_run->layout);
  }
}
bool g_timing = false;
GuestFunction Lookup(uint32_t address) { return address != kStartThunk ? nullptr : g_timing ? &Back : &Start; }

void RunNative(Run& run) {
  g_side = &run.native;
  // A host thread of its own: its host fibers end with it.
  std::thread([&run] {
    _mm_setcsr(0x1F80);
    PPCContext ctx{};
    try {
      Script(ctx);
    } catch (const ThreadExit&) {
    }
    _mm_setcsr(0x1F80);
    if (run.event != run.events.size()) {
      if (run.print) std::printf("DIFFERENT: %s: %zu events, the title's %zu\n", run.model->title, run.event, run.events.size());
      ++run.different;
    }
  }).join();
}

std::vector<Step> MakeScript(std::mt19937_64& rng, uint32_t steps, uint32_t end) {
  std::vector<Step> script;
  std::array<bool, kFibers> alive;
  alive.fill(true);
  uint32_t running = kMain;
  const auto add = [&](Kind kind, uint32_t fiber) { script.push_back({kind, fiber, rng()}); };
  const auto go = [&](uint32_t fiber) { add(Kind::kSwitch, fiber), running = fiber; };
  const auto started = [&] {
    uint32_t fiber;
    do fiber = 1 + uint32_t(rng() % (kFibers - 1));
    while (!alive[fiber]);
    return fiber;
  };
  while (script.size() < steps) {
    const uint32_t pick = uint32_t(rng() % kFibers), kind = uint32_t(rng() % 100);
    if (!alive[pick]) {
      add(Kind::kMake, pick), alive[pick] = true;
    } else if (pick == running) {
      if (kind < 15) go(pick);
    } else if (kind < 12 && pick != kMain) {
      add(Kind::kDelete, pick), alive[pick] = false;
    } else {
      go(pick);
    }
  }
  if (!alive[1]) add(Kind::kMake, 1), alive[1] = true;
  if (end == 0 || end == 3) {
    if (running != kMain) go(kMain);
    if (end == 3) add(Kind::kDelete, kMain);
    else add(Kind::kConvert, kMain), add(Kind::kConvert, kMain);
    add(Kind::kEnd, kMain);
  } else {
    if (running == kMain) go(started());
    if (end == 1) add(Kind::kDelete, running);
    else add(Kind::kConvert, running);
    add(Kind::kExit, running);
  }
  return script;
}

// One script on both sides.
void Round(Run& run, uint64_t seed, uint32_t end) {
  std::mt19937_64 rng(seed);
  run.script = MakeScript(rng, 90, end);
  run.images.clear(), run.events.clear();
  run.position = run.event = 0;
  run.seed = seed;
  g_run = &run;
  g_r2 = rng();
  Setup(run.title, seed), Setup(run.native, seed);
  RunTitle(run, g_r2);
  _mm_setcsr(0x1F80);
  RunNative(run);
  _mm_setcsr(0x1F80);
}

int Check(const XapiFiberSwitchModel& m, uint32_t rounds) {
  Run run;
  run.model = &m, run.layout = m.layout;
  uint64_t events = 0;
  for (uint32_t n = 0; n < rounds; ++n) Round(run, Mix(m.switch_address, n), n % 4), events += run.events.size();
  const auto& c = run.calls;
  std::printf("%s: %s: %u scripts, %llu results compared, %llu different\n", run.different ? "FAILED" : "ok", m.title, rounds,
              (unsigned long long)events, (unsigned long long)run.different);
  std::printf("  SwitchToFiber %08X: %llu calls, %llu to a fiber that had not run\n", m.switch_address, (unsigned long long)c[0],
              (unsigned long long)c[1]);
  std::printf("    their fpscr doubleword 0 %llu, another rounding mode %llu, random bits %llu, the last fiber's there %llu; "
              "%llu not the switching side's mode\n", (unsigned long long)run.modes[0], (unsigned long long)run.modes[1],
              (unsigned long long)run.modes[2], (unsigned long long)run.modes[3], (unsigned long long)run.other_mode);
  std::printf("  DeleteFiber %08X: %llu calls on another fiber, %llu on the running one, up to the thread's exit"
              " (the title's own code runs; the binding adds nothing visible)\n",
              m.delete_address, (unsigned long long)c[2], (unsigned long long)c[3]);
  std::printf("  ConvertFiberToThread %08X: %llu calls on a fiber, %llu refused"
              " (the title's own code runs; the binding adds nothing visible)\n", m.convert_address, (unsigned long long)c[4],
              (unsigned long long)c[5]);
  for (int n = 0; n < kListedCount; ++n) {
    std::printf("  differs on purpose, %llu times: %s: %s\n", (unsigned long long)run.listed[n], kListed[n][0], kListed[n][1]);
  }
  int failed = run.different != 0;
  for (int n = 0; n < 6; ++n) {
    if (!c[n]) std::printf("FAILED: %s: a kind of call was never made (%d)\n", m.title, n), failed = 1;
  }
  for (uint64_t count : {run.modes[0], run.modes[1], run.modes[2], run.modes[3], run.other_mode}) {
    if (!count) std::printf("FAILED: %s: an fpscr case was never started\n", m.title), failed = 1;
  }
  Run layout, harm;
  layout.model = harm.model = &m;
  layout.print = harm.print = false;
  layout.layout = m.layout->vmx_first == 64 ? &any360::sys::kXapiFiberVmx14 : &any360::sys::kXapiFiberVmx64;
  harm.layout = m.layout, harm.harm_at = 5;
  Round(layout, 1, 0), Round(harm, 1, 0);
  std::printf("  control: another VMX layout %s (%llu different), r20 changed after one switch %s (%llu different)\n",
              layout.different ? "caught" : "MISSED", (unsigned long long)layout.different, harm.different ? "caught" : "MISSED",
              (unsigned long long)harm.different);
  return failed || !layout.different || !harm.different;
}

template <typename F>
double SwitchNs(int trips, F&& trip) {
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < trips; ++i) trip();
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / (2.0 * trips);
}
void Time(const XapiFiberSwitchModel& m) {
  constexpr int kTrips = 300000, kRepeats = 9;
  Run run;
  run.model = &m, run.layout = m.layout;
  g_run = &run, g_timing = true;
  Setup(run.title, 1), Setup(run.native, 1);
  run.title.quiet = run.native.quiet = true;
  std::vector<double> title, native;
  std::thread([&] {
    const Regs in = Inputs({Kind::kSwitch, 1, 1}, kMain, 0);
    Ctx c;
    Put(c, in);
    PPCContext p{};
    Put(p, in);
    for (int n = 0; n < kRepeats; ++n) {
      g_side = &run.title;
      title.push_back(SwitchNs(kTrips, [&] {
        for (uint32_t f : {1u, kMain}) c.r3.u64 = Structure(f), m.switch_to(c, run.title.memory);
      }));
      g_side = &run.native;
      native.push_back(SwitchNs(kTrips, [&] {
        p.r3.u64 = Structure(1);
        XapiSwitchToFiber(p, run.native.memory.base, &SwitchOwn, run.layout);
      }));
    }
  }).join();
  g_timing = false;
  std::sort(title.begin(), title.end()), std::sort(native.begin(), native.end());
  std::printf("%s SwitchToFiber %08X, ns a switch, fastest / median / slowest of %d: title's statements %.1f / %.1f / %.1f, native "
              "%.1f / %.1f / %.1f (%.2fx)\n", m.title, m.switch_address, kRepeats, title.front(), title[kRepeats / 2], title.back(),
              native.front(), native[kRepeats / 2], native.back(), title.front() / native.front());
}

}  // namespace

int main(int argc, char** argv) {
  const bool time = argc > 1 && std::strcmp(argv[1], "--time") == 0;
  const uint32_t rounds = argc > 1 ? uint32_t(std::atoi(argv[1])) : 60;
  SetFiberLookup(&Lookup);
  SetFiberStackPointers(&NativeStackPointers);
  SetFiberHostStackSize(1u << 20);
  if (time) {
    for (const XapiFiberSwitchModel* m = kXapiFiberSwitchModels; m->title; ++m) Time(*m);
    return 0;
  }
  int titles = 0, failed = 0;
  for (const XapiFiberSwitchModel* m = kXapiFiberSwitchModels; m->title; ++m, ++titles) failed += Check(*m, rounds);
  if (!titles) std::printf("host_xapi_fiber_switch_tests: no title's generated code on this machine\n");
  std::printf("host_xapi_fiber_switch_tests: %d titles, %d failing\n", titles, failed);
  return failed ? 1 : 0;
}
