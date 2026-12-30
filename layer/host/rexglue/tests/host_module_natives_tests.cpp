// A guest DLL module's natives (any360/host/module_host.h): this executable stands in for a title (any360_host_rexglue,
// the exported tables of module_exports.cpp and module_natives.cpp), host_module_natives_module for its module, with a
// binding of each kind. Checked in each mode, one process a mode:
//   native     the module loaded before anything resolved the settings: the first call resolves them in the executable;
//              each kind's result; the executable's and the module's D3D layouts each used on its own device
//   resolved   the settings resolved before the module loads: taken at load, no call into the executable first
//   original   --any360_xdk_natives=false: the module's own code
//   verify     every bound call checked in the executable, by its counters
//              a setter whose own code marks another dirty word than the native: one difference
//   old_layout, old_layout_module
//              the executable's or the module's D3D layout as an old d3d_layout.h gives it: its setters run the title's
//              own code, one line in the log
//   clock [s [rate]]
//              the time elapsed over s seconds (10) as a title computes it, the difference of two mftb over the frequency
//              KeQueryPerformanceFrequency tells it, in the executable and in the module: the host's within 10 us; one
//              order for the values read in the two. Over 49,875,000, the constant some titles hold: how far off
//   bench [n]  ns a call of the same handler bound in the module and in the executable
// host_module_natives_no_table is the same title without the table: it stops at the module with what is missing.
// Run: host_module_natives_tests <mode>
#include <algorithm>
#include <bit>
#include <csignal>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "any360/host/d3d_draw.h"
#include "any360/host/module_host.h"
#include "any360/host/system.h"
#include "any360/sys/threading.h"
#include "any360/sys/time_base.h"
#include "host_module_natives.h"

#if defined(_WIN32)
extern "C" __declspec(dllimport) void* __stdcall LoadLibraryA(const char* name);
extern "C" __declspec(dllimport) void* __stdcall GetProcAddress(void* module, const char* name);
#else
#include <dlfcn.h>
#endif

#if !defined(ANY360_TEST_NO_TABLE)
// The exports a title's system binding defines and the runtime does not have (module_exports.cpp lists them).
#define STUB(name) \
  extern "C" void __imp__##name(PPCContext& __restrict, uint8_t*) {}
STUB(XUsbcamCreate) STUB(XUsbcamDestroy) STUB(XUsbcamGetState) STUB(XUsbcamSetCaptureMode) STUB(XUsbcamGetConfig)
STUB(XUsbcamSetConfig) STUB(XUsbcamReadFrame) STUB(XUsbcamSnapshot) STUB(XUsbcamSetView) STUB(XUsbcamGetView)
STUB(XUsbcamReset)
// As a title's system_exports.inc.
ANY360_REXGLUE_BIND_TIME_BASE()
extern "C" void any360_KeQueryPerformanceFrequency(PPCContext& ctx, uint8_t* base);
extern "C" void __imp__KeQueryPerformanceFrequency(PPCContext& __restrict ctx, uint8_t* base) {
  any360_KeQueryPerformanceFrequency(ctx, base);
}
#endif

extern "C" void __imp__sub_82000100(PPCContext& __restrict, uint8_t*) {}
// SetRenderState_AlphaBlendEnable's: what the native writes, with the dirty bits where g_own_marks says.
enum class OwnMarks { kNothing, kSame, kOtherWord, kBothWords };
static OwnMarks g_own_marks = OwnMarks::kNothing;
static int g_own_calls = 0;
extern "C" void __imp__sub_82000400(PPCContext& __restrict ctx, uint8_t* base) {
  ++g_own_calls;
  if (g_own_marks == OwnMarks::kNothing) return;
  any360::xdk::Memory m;
  m.base = base;
  any360::xdk::D3dLayout own;
  if (g_own_marks != OwnMarks::kOtherWord) any360::xdk::D3dSetBlendEnable(m, own, ctx.r3.u32, ctx.r4.u32);
  if (g_own_marks == OwnMarks::kSame) return;
  own.variant = any360::xdk::kD3dVariantFields | any360::xdk::kD3dVariantDirty | any360::xdk::kD3dVariantBits;
  own.dirty_word[0] = 40, own.dirty_top[0] = 37;
  any360::xdk::D3dSetBlendEnable(m, own, ctx.r3.u32, ctx.r4.u32);
}
// Bound in host_module_natives_bench.cpp.
extern "C" void sub_82000100(PPCContext& __restrict ctx, uint8_t* base);
extern "C" void sub_82000400(PPCContext& __restrict ctx, uint8_t* base);

namespace {
namespace hx = any360::host::rexglue::xdk;
using any360::host::rexglue::GuestFunction;
using any360::host::rexglue::ModuleHost;

int g_failures = 0, g_checks = 0;
#define CHECK(condition)                                                \
  do {                                                                  \
    ++g_checks;                                                         \
    if (!(condition)) {                                                 \
      ++g_failures;                                                     \
      std::printf("FAILED line %d: %s\n", __LINE__, #condition);        \
    }                                                                   \
  } while (0)

std::vector<uint8_t> g_arena(kTestArenaSize);
uint8_t* Base() { return g_arena.data() - kTestArena; }
uint8_t* At(uint32_t address) { return g_arena.data() + (address - kTestArena); }
void Put32(uint32_t address, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(At(address), &v, 4);
}
uint32_t Get32(uint32_t address) {
  uint32_t v;
  std::memcpy(&v, At(address), 4);
  return std::byteswap(v);
}

const ModuleNativesTest* Load() {
#if defined(_WIN32)
  void* library = LoadLibraryA(ANY360_TEST_MODULE ".dll");
  void* get = library ? GetProcAddress(library, "test_module_natives") : nullptr;
#else
  void* library = dlopen("./lib" ANY360_TEST_MODULE ".so", RTLD_NOW);
  void* get = library ? dlsym(library, "test_module_natives") : nullptr;
#endif
  return get ? reinterpret_cast<const ModuleNativesTest* (*)()>(get)() : nullptr;
}

constexpr uint32_t kBuffer = kTestArena + 0x1000, kSource = kTestArena + 0x2000, kStack = kTestArena + 0x3000;
constexpr uint32_t kList = kTestArena + 0x4000, kResource = kTestArena + 0x5000, kPcr = kTestArena + 0x6000;
constexpr uint32_t kModuleDevice = kTestArena + 0x8000, kExeDevice = kTestArena + 0x10000;

PPCContext Entry(uint32_t r3, uint32_t r4, uint32_t r5) {
  PPCContext ctx{};
  ctx.r1.u64 = kStack;
  ctx.r3.u64 = r3, ctx.r4.u64 = r4, ctx.r5.u64 = r5;
  ctx.r13.u64 = kPcr;
  ctx.fpscr.csr = 0x1F80;
  return ctx;
}
PPCContext Run(GuestFunction f, uint32_t r3, uint32_t r4 = 0, uint32_t r5 = 0) {
  PPCContext ctx = Entry(r3, r4, r5);
  f(ctx, Base());
  return ctx;
}

// Every kind's own effect, and that the module's own code did not run.
void Kinds(const ModuleNativesTest& m) {
  const uint64_t own = *m.original_calls;
  Run(m.memset, kBuffer, 0xAB, 100);
  CHECK(*At(kBuffer) == 0xAB && *At(kBuffer + 99) == 0xAB && *At(kBuffer + 100) == 0);
  for (uint32_t i = 0; i < 64; ++i) *At(kSource + i) = uint8_t(i + 1);
  Run(m.copy_forward, kBuffer + 0x200, kSource, 37);
  CHECK(!std::memcmp(At(kBuffer + 0x200), At(kSource), 37) && *At(kBuffer + 0x200 + 37) == 0);

  // The value of ANY360_XDK_BIND_WITH: a copy below 16 bytes is the native's only when the title's global is 1.
  Put32(kTestByteStep, 1);
  Run(m.xmemcpy, kBuffer + 0x400, kSource, 7);
  CHECK(!std::memcmp(At(kBuffer + 0x400), At(kSource), 7));
  CHECK(*m.original_calls == own);
  Put32(kTestByteStep, 2);
  Run(m.xmemcpy, kBuffer + 0x500, kSource, 7);
  CHECK(*At(kBuffer + 0x500) == 0);
  CHECK(*m.original_calls == own + 1);

  // The build of ANY360_XDK_BIND_XAUDIO_XMA_SUBMIT: kSpills keeps the list at r1 + 20; the flags 0x30000 cleared.
  Put32(kList, 0), Put32(kList + 4, 0x30005), Put32(kList + 8, 0);
  const PPCContext submit = Run(m.xma_submit, kList);
  CHECK(submit.r3.u64 == 0 && Get32(kList + 4) == 5 && Get32(kStack + 20) == kList);

  // zlib's inflate_fast: two literals of one bit, then the end of the block; one byte of input taken.
  constexpr uint32_t kStream = kTestArena + 0x1A000, kInput = kStream + 0x80, kState = kStream + 0x100;
  constexpr uint32_t kLens = kTestArena + 0x1C000, kDists = kTestArena + 0x1E000, kText = kBuffer + 0x900;
  for (uint32_t i = 0; i < 512; ++i) Put32(kLens + i * 4, i & 1 ? 0x60010000 : 0x00010041);
  std::memset(At(kInput), 0, 16);
  *At(kInput) = 4;
  Put32(kStream, kInput), Put32(kStream + 4, 16), Put32(kStream + 12, kText), Put32(kStream + 16, 300);
  Put32(kStream + 28, kState);
  std::memset(At(kState), 0, 100);
  Put32(kState + 76, kLens), Put32(kState + 80, kDists), Put32(kState + 84, 9), Put32(kState + 88, 6);
  Run(m.inflate_fast, kStream, 300);
  CHECK(!std::memcmp(At(kText), "AA\0", 3));
  CHECK(Get32(kStream) == kInput + 1 && Get32(kStream + 4) == 15);
  CHECK(Get32(kStream + 12) == kText + 2 && Get32(kStream + 16) == 298);
  CHECK(Get32(kState) == 11 && Get32(kState + 60) == 5);
  CHECK(*m.original_calls == own + 1);

  Put32(kPcr + 0x100, kTestArena + 0x7000);
  Run(m.set_last_error, 1234);
  CHECK(*m.original_calls == own + 1);
}

// The same setter on two devices: each image writes its own layout's fields.
void Layouts(const ModuleNativesTest& m) {
  const any360::xdk::D3dLayout &mine = hx::g_d3d_layout, &its = *m.layout;
  CHECK(&mine != &its);
  CHECK(m.mode != static_cast<const void*>(&hx::g_mode));
  CHECK(mine.blend_flags == 11572 && its.blend_flags == 11852);
  Run(m.blend_enable, kModuleDevice, 1);
  Run(&sub_82000400, kExeDevice, 1);
  CHECK(Get32(kModuleDevice + 11852) == 0x80000000u && Get32(kModuleDevice + 11572) == 0);
  CHECK(Get32(kExeDevice + 11572) == 0x80000000u && Get32(kExeDevice + 11852) == 0);
}

// An I3DL2 process and its reverb's frame, both bound in the module, verified in the executable: compared and
// counted (not left to the module's code), the frame run once; a wrong hand-off one difference.
void Process(const ModuleNativesTest& m) {
  for (int wrong = 0; wrong < 2; ++wrong) {
    std::memset(At(kTestEffect), 0x5A, 0x1000);
    Put32(kTestEffect, kTestEffectTable);
    Put32(kTestEffectTable + 4, kTestStateOffset);
    *At(kTestEffect + 188) = 0, *At(kTestEffect + 189) = 0, *At(kTestEffect + 190) = 0;
    // The frame's inputs not 16-byte aligned: its binding leaves them to its own code.
    Put32(kTestFramePointers, kTestArena + 0x1A004), Put32(kTestFramePointers + 4, kTestArena + 0x1B004);
    for (uint32_t i = 0; i < 5; ++i) Put32(kTestFramePointers + 0x40 + 4 * i, kTestArena + 0x1C000 + 0x400 * i);
    for (uint32_t i = 0; i < 16; i += 4) Put32(kTestLock + i, 0);
    *At(kTestPcr + 0x18) = 0;
    const uint32_t state = kTestState + (wrong ? 16 : 0), counter = Get32(state + 0x20);
    *m.process_wrong = wrong != 0;
    const uint64_t runs = *m.reverb_runs;
    const hx::Counters start = hx::GetCounters();
    const PPCContext ctx = Run(m.i3dl2_process, kTestEffect, kTestFramePointers, kTestFramePointers + 0x40);
    const hx::Counters end = hx::GetCounters();
    CHECK(end.verified == start.verified + 1);
    CHECK(end.different == start.different + uint64_t(wrong));
    CHECK(*m.reverb_runs == runs + 1);
    CHECK(Get32(state + 0x20) == counter + 1);
    CHECK(ctx.r3.u64 == kTestReverbResult && ctx.r1.u64 == kStack);
    CHECK(Get32(kTestLock) == 0 && Get32(kTestLock + 4) == 0 && Get32(kTestLock + 8) == 0 && *At(kTestPcr + 0x18) == 0);
  }
  *m.process_wrong = false;
}

// A setter verified against its own code marking the same dirty word, another one, and another one as well.
void DirtyWords() {
  struct Case {
    OwnMarks marks;
    uint64_t different;
    bool first, other;
  };
  for (const Case& c : {Case{OwnMarks::kSame, 0, true, false}, Case{OwnMarks::kOtherWord, 1, false, true},
                        Case{OwnMarks::kBothWords, 1, true, true}}) {
    std::memset(At(kExeDevice), 0, 0x4000);
    g_own_marks = c.marks;
    const hx::Counters start = hx::GetCounters();
    Run(&sub_82000400, kExeDevice, 1);
    const hx::Counters end = hx::GetCounters();
    CHECK(end.verified == start.verified + 1);
    CHECK(end.different == start.different + c.different);
    CHECK((Get32(kExeDevice + 20) != 0) == c.first);
    CHECK(((Get32(kExeDevice + 40) | Get32(kExeDevice + 44)) != 0) == c.other);
    CHECK(Get32(kExeDevice + 11572) == 0x80000000u);
  }
  g_own_marks = OwnMarks::kNothing;
}

// A layout without its dirty groups: the setter leaves the device to the title's code; the log line once.
void OldLayoutInExecutable() {
  any360::xdk::D3dLayout old;
  old.blend_flags = 11852;
  hx::TakeD3dLayout(old);
  CHECK(hx::GetCounters().old_layouts == 0);
  for (int i = 1; i <= 3; ++i) {
    Run(&sub_82000400, kExeDevice, 1);
    CHECK(g_own_calls == i && Get32(kExeDevice + 11852) == 0 && Get32(kExeDevice + 20) == 0);
    CHECK(hx::GetCounters().old_layouts == 1);
  }
  hx::TakeD3dLayout(old);
  CHECK(hx::GetCounters().old_layouts == 1);
  hx::TakeD3dLayout(any360::xdk::D3dLayout{});
  Run(&sub_82000400, kExeDevice, 1);
  CHECK(g_own_calls == 3 && Get32(kExeDevice + 11572) == 0x80000000u);
}
void OldLayoutInModule(const ModuleNativesTest& m) {
  m.old_layout();
  const uint64_t own = *m.original_calls;
  for (int i = 1; i <= 3; ++i) {
    Run(m.blend_enable, kModuleDevice, 1);
    CHECK(*m.original_calls == own + i && Get32(kModuleDevice + 11852) == 0);
    CHECK(hx::GetCounters().old_layouts == 1);
  }
  Run(&sub_82000400, kExeDevice, 1);
  CHECK(g_own_calls == 0 && Get32(kExeDevice + 11572) == 0x80000000u);
  CHECK(hx::GetCounters().old_layouts == 1);
}

#if !defined(ANY360_TEST_NO_TABLE)
void Table() {
  const ModuleHost* host = any360_module_host();
  using any360::host::rexglue::ModuleHostProblem;
  CHECK(ModuleHostProblem(host).empty());
  CHECK(ModuleHostProblem(nullptr).find("any360_bind_module_targets") != std::string::npos);
  ModuleHost other = *host;
  other.version += 1;
  CHECK(ModuleHostProblem(&other).find("version 2") != std::string::npos);
  other = *host, other.size -= 8;
  CHECK(ModuleHostProblem(&other).find("size") != std::string::npos);
  other = *host, other.contract ^= 1;
  CHECK(ModuleHostProblem(&other).find("contract") != std::string::npos);
}
#endif

#if !defined(ANY360_TEST_NO_TABLE)
struct ClockReading {
  double host_ns = 0, apart_ns = 1e30;
  uint64_t ticks = 0;
};
// A read of `mftb` and the host's clock around it: the closest of 200.
ClockReading ReadClocks(uint64_t (*mftb)()) {
  ClockReading best;
  for (int i = 0; i < 200; ++i) {
    const auto a = std::chrono::steady_clock::now();
    const uint64_t ticks = mftb();
    const auto b = std::chrono::steady_clock::now();
    const double gap = std::chrono::duration<double, std::nano>(b - a).count();
    if (gap < best.apart_ns) best = {std::chrono::duration<double, std::nano>(a.time_since_epoch()).count() + gap / 2, gap, ticks};
  }
  return best;
}
void ElapsedAsATitleHasIt(const ModuleNativesTest& m, int seconds) {
  PPCContext ctx{};
  __imp__KeQueryPerformanceFrequency(ctx, nullptr);
  const uint32_t told = ctx.r3.u32;
  CHECK(told == any360::sys::KeQueryPerformanceFrequency() && told == m.frequency());
  uint64_t (*const mftb[2])() = {[] { return rex::chrono::Clock::QueryGuestTickCount(); }, m.mftb};
  uint64_t last = 0, backwards = 0;
  for (int i = 0; i < 1'000'000; ++i) {
    const uint64_t now = mftb[i & 1]();
    backwards += now < last;
    last = now;
  }
  CHECK(backwards == 0);
  const ClockReading start[2] = {ReadClocks(mftb[0]), ReadClocks(mftb[1])};
  std::this_thread::sleep_for(std::chrono::seconds(seconds));
  for (int side = 0; side < 2; ++side) {
    const ClockReading end = ReadClocks(mftb[side]);
    const double host = end.host_ns - start[side].host_ns, ticks = double(end.ticks - start[side].ticks);
    const double by_told = ticks * 1e9 / told - host, by_constant = ticks * 1e9 / 49'875'000 - host;
    std::printf("  %s: %.6f s of the host; over the %u it is told %+.0f ns; over 49875000 %+.0f ns (%+.4f%%)\n",
                side ? "guest DLL" : "executable", host * 1e-9, told, by_told, by_constant, by_constant / host * 100);
    CHECK(by_told > -10'000 && by_told < 10'000);
    const double expected = host * (double(told) / 49'875'000 - 1);
    CHECK(by_constant > expected - 10'000 && by_constant < expected + 10'000);
  }
}
#endif

double Time(GuestFunction f, uint32_t r3, uint32_t r4, uint32_t r5, uint32_t calls) {
  PPCContext ctx = Entry(r3, r4, r5);
  uint8_t* base = Base();
  const auto start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < calls; ++i) {
    ctx.r3.u64 = r3, ctx.r4.u64 = r4;
    f(ctx, base);
  }
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / calls;
}

void Bench(const ModuleNativesTest& m, uint32_t calls) {
  struct Row {
    const char* name;
    GuestFunction exe, module;
    uint32_t r3, r3_module, r4, r5;
  };
  const Row rows[] = {
      {"CrtMemset 16 bytes", &sub_82000100, m.memset, kBuffer, kBuffer, 0, 16},
      {"D3dState<BlendEnable>", &sub_82000400, m.blend_enable, kExeDevice, kModuleDevice, 1, 0},
  };
  constexpr int kRounds = 31;
  for (const Row& row : rows) {
    std::vector<double> exe, module, difference;
    for (int round = -2; round < kRounds; ++round) {
      double a, b;
      if (round & 1) {
        a = Time(row.exe, row.r3, row.r4, row.r5, calls), b = Time(row.module, row.r3_module, row.r4, row.r5, calls);
      } else {
        b = Time(row.module, row.r3_module, row.r4, row.r5, calls), a = Time(row.exe, row.r3, row.r4, row.r5, calls);
      }
      if (round >= 0) exe.push_back(a), module.push_back(b), difference.push_back(b - a);
    }
    for (auto* v : {&exe, &module, &difference}) std::sort(v->begin(), v->end());
    std::printf("  %-24s executable %.3f ns a call, module %.3f; difference: median %+.3f, quartiles %+.3f %+.3f\n",
                row.name, exe[kRounds / 2], module[kRounds / 2], difference[kRounds / 2], difference[kRounds / 4],
                difference[3 * kRounds / 4]);
  }
}

}  // namespace

#if defined(ANY360_TEST_NO_TABLE)
int main() {
  std::signal(SIGABRT, [](int) { std::_Exit(3); });
  const ModuleNativesTest* m = Load();
  CHECK(m != nullptr);
  if (!m) return 1;
  Run(m->memset, kBuffer, 0xAB, 100);
  std::printf("FAILED: the module ran a native without the executable's table\n");
  return 1;
}
#else
int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "native";
  if (mode == "clock" && argc > 4) CHECK(any360::sys::UseProcessorTimeBase());
  if (mode == "clock" && argc > 3) CHECK(any360::sys::SetTimeBaseHz(std::strtoull(argv[3], nullptr, 10)));
  if (mode == "resolved" || mode == "original" || mode == "verify" || mode == "bench") {
    Run(&sub_82000100, kBuffer, 0, 16);
    if (mode == "original") hx::g_mode = hx::Mode::kOriginal;
    if (mode == "verify") hx::g_mode = hx::Mode::kVerify;
  } else {
    CHECK(hx::g_mode == hx::Mode::kUnresolved);
  }
  const hx::Mode before = hx::g_mode;
  const ModuleNativesTest* m = Load();
  CHECK(m != nullptr);
  if (!m) return 1;
  std::fflush(stdout);
  CHECK(m->mode_value() == uint32_t(before));

  if (mode == "clock") {
    ElapsedAsATitleHasIt(*m, argc > 2 ? std::max(1, std::atoi(argv[2])) : 10);
  } else if (mode == "bench") {
    Bench(*m, argc > 2 ? uint32_t(std::strtoul(argv[2], nullptr, 10)) : 2'000'000);
  } else if (mode == "old_layout") {
    OldLayoutInExecutable();
  } else if (mode == "old_layout_module") {
    OldLayoutInModule(*m);
  } else if (mode == "original") {
    Run(m->memset, kBuffer + 0x100, 0xAB, 100);
    Run(m->blend_enable, kModuleDevice, 1);
    CHECK(*m->original_calls == 2 && *At(kBuffer + 0x100) == 0xAA && Get32(kModuleDevice + 11852) == 0);
  } else if (mode == "verify") {
    // The module's own memset is wrong for 0xAB: the executable counts one difference and leaves its result.
    const hx::Counters start = hx::GetCounters();
    Run(m->memset, kBuffer + 0x100, 0xAB, 100);
    CHECK(*At(kBuffer + 0x100) == 0xAA && *At(kBuffer + 0x163) == 0xAA);
    Run(m->memset, kBuffer + 0x100, 0x55, 100);
    const hx::Counters end = hx::GetCounters();
    CHECK(end.verified == start.verified + 2 && end.different == start.different + 1);
    CHECK(*m->original_calls >= 2 && *At(kBuffer + 0x100) == 0x55);
    Process(*m);
    DirtyWords();
  } else {
    Run(m->memset, kBuffer + 0x800, 1, 4);
    CHECK(*At(kBuffer + 0x803) == 1 && *m->original_calls == 0);
    CHECK(hx::g_mode == hx::Mode::kNative && m->mode_value() == uint32_t(hx::Mode::kNative));
    Kinds(*m);
    Layouts(*m);
    const uint64_t own = *m->original_calls;
    CHECK(Run(m->wait_step, kModuleDevice).r3.u64 == 1 && *m->original_calls == own + 1);
    Put32(kResource, 0), Put32(kResource + 4, 1);
    const PPCContext counted = Run(m->add_ref, kResource);
    CHECK(*m->original_calls == own + (any360::host::rexglue::d3d_draw::NativeRefCounts() ? 1 : 2));
    if (any360::host::rexglue::d3d_draw::NativeRefCounts()) CHECK(counted.r3.u32 == 2 && Get32(kResource + 4) == 2);
    Table();
  }
  std::printf("host_module_natives_tests %s: %d checks, %d failures\n", mode.c_str(), g_checks, g_failures);
  return g_failures ? 1 : 0;
}
#endif
