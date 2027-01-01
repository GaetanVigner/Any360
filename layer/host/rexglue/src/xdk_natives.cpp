#include "any360/host/d3d_selftest_call.h"
#include "any360/host/module_host.h"
#include "any360/host/rexglue.h"
#include "any360/host/xdk_natives.h"

#include "any360/xdk/xaudio_i3dl2.h"
#include "any360/xdk/xaudio_reverb.h"
#include "any360/sys/xmem_stream.h"
#include "xdk_sides.h"
#include "any360/host/thread_stacks.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/mmio_handler.h>
#include <rex/system/xmemory.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <bit>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#if defined(_M_X64) || defined(__x86_64__)
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#define ANY360_XDK_TSC 1
#endif

REXCVAR_DEFINE_BOOL(any360_xdk_natives, true, "Kernel",
                    "Any360: the library functions a title binds (the CRT's memcpy and memset) run as host routines; "
                    "off: their own recompiled code");
REXCVAR_DEFINE_BOOL(any360_xdk_verify, false, "Kernel",
                    "Any360: every call of a bound library function runs its own code too and compares the results "
                    "(slow; logs differences and keeps the function's own result)");
REXCVAR_DEFINE_STRING(any360_xdk_skip, "", "Kernel",
                      "Any360: bound library functions that run their own code while the others run as host routines, "
                      "by name, comma-separated (memcpy, forward copy, memset, memmove, XMemCpy, wcslen, strchr, "
                      "strncmp, strncpy, strrchr, tolower, toupper, wcsncpy, wcscpy, strncat, wcscmp, strlen, strcmp, "
                      "mbtowc, GetLastError, SetLastError, _stricmp, strstr, _finite, _isnan, _sptype, _get_exp, "
                      "_set_exp, _add_exp, XAudio mix ramp, D3D dirty constants, D3D dirty words, D3D set shader constants, XAudio fill, "
                      "CreateFiber, ConvertThreadToFiber, XAudio mix, QueryPerformanceCounter, qsort)");
REXCVAR_DEFINE_BOOL(any360_xdk_unchecked, false, "Kernel",
                    "Any360: the bound library functions whose in-game check is pending (the C runtime's floor, ceil, "
                    "unsigned 64-bit to double, memcpy_s, memmove_s and _strtoi64, XAPI's CreateFiber, ConvertThreadToFiber and QueryPerformanceCounter, the C runtime's qsort) run as host routines; off: their own code (any360_xdk_verify and any360_xdk_bench run "
                    "both sides whatever this says)");
REXCVAR_DEFINE_BOOL(any360_xdk_bench, false, "Kernel",
                    "Any360: every call of a bound library function is timed both ways, its own code and the host "
                    "routine; the log gets the calls and nanoseconds of each by size (slow)");

REXCVAR_DEFINE_BOOL(any360_d3d_wait_sleep, true, "GPU",
                    "Any360: the D3D runtime's GPU wait step a title binds sleeps until the GPU moves on (while the "
                    "graphics are on Any360); off: it spins as its recompiled code does");
REXCVAR_DEFINE_INT32(any360_d3d_wait_longest_us, 2000, "GPU",
                     "Any360: the longest the D3D GPU wait step sleeps before its own checks run again (the device "
                     "stopping, the GPU hang), in microseconds");

namespace any360::host::rexglue::xdk {

Mode g_mode = Mode::kUnresolved;
any360::xdk::Memory g_memory;
bool g_unchecked = false;

namespace {

constexpr uint32_t kFunctions = uint32_t(Function::kCount);
constexpr const char* kNames[kFunctions] = {"memcpy", "forward copy", "memset",  "memmove", "XMemCpy",
                                            "wcslen", "strchr",       "strncmp", "strncpy", "strrchr",
                                            "tolower", "toupper",     "wcsncpy", "wcscpy",  "strncat",
                                            "wcscmp",  "strlen",      "strcmp",  "mbtowc",  "GetLastError",
                                            "SetLastError", "_stricmp", "strstr", "_finite", "_isnan", "_sptype",
                                            "_get_exp", "_set_exp", "_add_exp", "XAudio mix ramp", "D3D dirty constants", "D3D dirty words", "D3D set shader constants", "XAudio fill",
                                            "D3D blend", "D3D bool constants", "D3D int constants",
                                            "D3D pixel shader constants", "D3D SetTexture", "D3D SetStreamSource",
                                            "D3D sampler filter", "D3D SetVertexDeclaration", "D3D SetShader",
                                            "D3D CPU range flush", "zlib inflate_fast", "png_read_filter_row", "XMemSet", "sin", "cos", "asin",
                                            "D3D render state", "atan2", "pow", "D3D surfaces", "XAudio reverb", "XAudio I3DL2 reverb", "D3D viewport",
                                            "D3D query", "D3D resource type", "D3D format block",
                                            "D3D DrawVerticesUP", "D3D texture size",
                                            "D3D state field", "D3D buffer append", "D3D command buffer",
                                            "D3D vertex buffer unlock", "floor", "ceil",
                                            "unsigned 64-bit to double", "memcpy_s", "memmove_s", "_wcsicmp",
                                            "character class", "strtol", "_strtoi64",
                                            "strlen (words)", "wcschr", "wcsstr", "asin / acos", "exp", "CreateFiber",
                                            "ConvertThreadToFiber", "XAudio mix", "D3D CreateTexture",
                                            "XAudio XMA submit", "XAudio I3DL2 process", "XMemDecompressStream",
                                            "QueryPerformanceCounter", "qsort", "zlib 1.2.3 inflate_fast",
                                            "LzmaDec_DecodeReal", "XMemDecompress"};
// Calls larger than this are not verified or timed (their snapshot would cost more than they tell).
constexpr uint32_t kMostChecked = 4u << 20;
// The bytes compared on each side of a destination, to see a write outside it.
constexpr uint32_t kMargin = 256;

// What the slow paths count, also counted for the calling thread, so that the bound address a call came through
// (Attribute below) gets the counts of its call: compared, different, not settled, not compared (declined, or left
// to the title's code); and the kind of the thread's last call counted.
enum Tally : int { kCompared, kDifferentTally, kNotSettledTally, kNotCompared, kTallies };
thread_local uint64_t t_tally[kTallies] = {};
thread_local uint32_t t_kind = kFunctions;
template <int T>
struct Tallied {
  std::atomic<uint64_t> n{0};
  uint64_t fetch_add(uint64_t v, std::memory_order order) {
    t_tally[T] += v;
    return n.fetch_add(v, order);
  }
  uint64_t load() const { return n.load(); }
};
template <int T>
struct TalliedByKind {
  std::atomic<uint64_t> n[kFunctions] = {};
  struct Slot {
    TalliedByKind* counts;
    uint32_t f;
    uint64_t fetch_add(uint64_t v, std::memory_order order) {
      t_tally[T] += v;
      t_kind = f;
      return counts->n[f].fetch_add(v, order);
    }
    uint64_t load() const { return counts->n[f].load(); }
  };
  Slot operator[](uint32_t f) { return {this, f}; }
};

std::atomic<uint64_t> g_verified{0};
Tallied<kDifferentTally> g_different;
// With any360_xdk_skip: the functions that run their own code.
bool g_skipped[kFunctions] = {};
TalliedByKind<kCompared> g_verified_by;
TalliedByKind<kNotCompared> g_declined_by;
// Calls during which bytes next to the destination changed, while the function's own code ran and while the
// replacement ran. A function that writes outside its destination does it at every such call and only on its own
// side; a few calls on either side are another thread writing its own data there at that moment.
std::atomic<uint64_t> g_around_own[kFunctions] = {}, g_around_native[kFunctions] = {};
std::atomic<uint64_t> g_around_logged{0};
// Calls whose two sides differed at first and agreed when both were run again on the same input: another thread
// wrote the source or the destination between the two sides (a copy of a global another thread updates). A
// function that is wrong for an input is wrong at every try.
std::atomic<uint64_t> g_settled[kFunctions] = {};
constexpr int kTries = 3;
// The copies of `size` bytes whose two sides still differed after kTries (differed live), and what running both
// sides again on a frozen copy of the source as it was before the first side gave: the same (counted apart, never
// as the same), or not run (not settled: no scratch, a source overlapping the destination or not plain memory).
// Those that differ on the frozen copy too count as different.
std::atomic<uint64_t> g_differed_live[kFunctions] = {}, g_frozen_same[kFunctions] = {}, g_not_settled[kFunctions] = {};
std::atomic<uint64_t> g_differed_live_total{0}, g_frozen_same_total{0};
Tallied<kNotSettledTally> g_not_settled_total;
// The copies that differed live: by caller, by number of differing bytes, and each side's differing bytes by what
// they match (the source's snapshot, the source as it is after the sides, neither).
struct LiveDifferences {
  std::mutex lock;
  std::vector<std::pair<uint32_t, uint64_t>> callers, not_settled_callers;
  uint64_t other_callers = 0, other_not_settled_callers = 0;
  uint64_t by_bytes[33] = {};
  uint64_t own[3] = {}, native[3] = {};
};
LiveDifferences g_live;
constexpr size_t kCallersKept = 32;
void CountCaller(std::vector<std::pair<uint32_t, uint64_t>>& callers, uint64_t& other, uint32_t caller) {
  for (auto& entry : callers) {
    if (entry.first == caller) {
      ++entry.second;
      return;
    }
  }
  if (callers.size() < kCallersKept) callers.emplace_back(caller, 1);
  else ++other;
}
// Where the frozen copies run: a guest buffer for each thread, grown as needed, or the one a test gives.
struct Scratch {
  uint32_t at = 0, size = 0;
};
Scratch g_test_scratch;
thread_local Scratch t_scratch;

// Timed calls by function and size class (class c: sizes with bit_width c, so 0, 1, 2-3, 4-7, ...).
struct Timed {
  std::atomic<uint64_t> calls{0}, original{0}, native{0};
};
Timed g_timed[kFunctions][33];
// Calls by exact size below kExactSizes: which sizes a title really passes (the benchmark's mix is made of them).
constexpr uint32_t kExactSizes = 4096;
std::atomic<uint32_t> g_exact[kFunctions][kExactSizes] = {};
std::atomic<uint64_t> g_timed_calls{0};
// Which side runs first, call by call of each function (the second finds the memory in the cache, and the first
// pays a fault on a page the renderer watches). By function: with one count for all, two functions a title always
// calls one after the other could each keep the same place (GetLastError after SetLastError). Not plain
// alternation either: a title that calls a function twice a frame (D3D's constants: the vertex shader's, then
// the pixel shader's) put the second call on the same side every time, and only the replacement ever paid the
// fault of the frame's first write to a watched page of the command buffer (0.1x where it was 1.4x). The count
// times the golden ratio's fraction: half and half, with no period.
std::atomic<uint32_t> g_order[kFunctions] = {};
bool OriginalFirst(uint32_t f) {
  const uint64_t n = g_order[f].fetch_add(1, std::memory_order_relaxed);
  return (n * 0x9E3779B97F4A7C15ull) >> 63;
}
uint64_t g_ticks_start = 0, g_timer_overhead = 0;
std::chrono::steady_clock::time_point g_clock_start;

uint64_t Ticks() {
#ifdef ANY360_XDK_TSC
  _mm_lfence();
  const uint64_t ticks = __rdtsc();
  _mm_lfence();
  return ticks;
#else
  return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

// OldD3dLayout's line: once the process's settings are resolved (its log is open), once.
std::atomic<bool> g_old_layout{false}, g_log_ready{false};
std::atomic<uint64_t> g_old_layouts_logged{0};
void LogOldD3dLayout() {
  if (!g_old_layout.load() || !g_log_ready.load()) return;
  uint64_t none = 0;
  if (!g_old_layouts_logged.compare_exchange_strong(none, 1)) return;
  REXLOG_ERROR(
      "Any360 D3D: this title was built with an old src/d3d_layout.h, without its runtime's dirty bits or flag bits: the D3D natives "
      "that need them are off and the title's own code runs (correct, slower). In the Any360 checkout run "
      "\"python tools/d3d_layout_header.py <title> --out <title repository>/src/d3d_layout.h\", then build the title "
      "again");
}
void ReportBoundAtExit();

// DrawUpFormUnread's line, under the same rule.
std::atomic<bool> g_draw_up_unread{false}, g_draw_up_logged{false};
void LogDrawUpFormUnread() {
  if (!g_draw_up_unread.load(std::memory_order_relaxed) || !g_log_ready.load(std::memory_order_relaxed)) return;
  if (g_draw_up_logged.exchange(true)) return;
  REXLOG_ERROR(
      "Any360 D3D: DrawVerticesUP is bound and the title's d3d_layout.h does not say how it ends: the title's own code runs "
      "(correct, slower). Let the build make the header: any360_d3d_layout(<target> <title> <generated folder>)");
}

// The same for a DrawVerticesUP bound without the two functions of the title it calls.
std::atomic<bool> g_draw_up_unset{false}, g_draw_up_unset_logged{false};
void LogDrawUpUnset() {
  if (!g_draw_up_unset.load(std::memory_order_relaxed) || !g_log_ready.load(std::memory_order_relaxed)) return;
  if (g_draw_up_unset_logged.exchange(true)) return;
  REXLOG_ERROR(
      "Any360 D3D: DrawVerticesUP is bound and g_begin_vertices or g_vertex_copy is not set: the title's own code runs "
      "(correct, slower). tools/d3d_draw_up.py --form <generated folder> <address> prints both");
}

Mode Resolve(uint8_t* base) {
  // The physical view's host offset: what the runtime adds for guest addresses from 0xE0000000.
  g_memory.base = base;
  g_memory.physical_offset = uint32_t(rex::memory::GuestPtr<uint8_t*>(base, 0xE0000000u) - (base + 0xE0000000u));
  Mode mode = Mode::kNative;
  g_unchecked = REXCVAR_GET(any360_xdk_unchecked);
  if (!REXCVAR_GET(any360_xdk_natives)) {
    mode = Mode::kOriginal;
  } else if (const std::string skip = REXCVAR_GET(any360_xdk_skip); !skip.empty()) {
    mode = Mode::kSelect;
    std::string native;
    for (uint32_t f = 0; f < kFunctions; ++f) {
      g_skipped[f] = ("," + skip + ",").find("," + std::string(kNames[f]) + ",") != std::string::npos;
      if (!g_skipped[f]) native += (native.empty() ? "" : ", ") + std::string(kNames[f]);
    }
    REXLOG_INFO("Any360 xdk: any360_xdk_skip \"{}\": as host routines: {}", skip, native);
  } else if (REXCVAR_GET(any360_xdk_verify)) {
    mode = Mode::kVerify;
    std::atexit(&ReportBoundAtExit);
  } else if (REXCVAR_GET(any360_xdk_bench)) {
    mode = Mode::kBench;
    // What reading the clock twice costs, taken off every timed call.
    uint64_t least = UINT64_MAX;
    for (int i = 0; i < 20000; ++i) {
      const uint64_t a = Ticks(), b = Ticks();
      least = std::min(least, b - a);
    }
    g_timer_overhead = least;
    g_ticks_start = Ticks();
    g_clock_start = std::chrono::steady_clock::now();
  }
  g_log_ready.store(true);
  LogOldD3dLayout();
  LogDrawUpFormUnread();
  LogDrawUpUnset();
  d3d::WatchSelfTest();
  REXLOG_INFO("Any360 xdk: bound library functions run {}",
              mode == Mode::kNative     ? "as host routines"
              : mode == Mode::kOriginal ? "their own code (any360_xdk_natives off)"
              : mode == Mode::kSelect   ? "as host routines but those skipped (any360_xdk_skip)"
              : mode == Mode::kVerify   ? "both ways, compared (any360_xdk_verify)"
                                        : "both ways, timed (any360_xdk_bench)");
  // The state natives' calls take their slow path, which starts the self-test; none is skipped.
  if (mode == Mode::kNative && d3d::SelfTestAsked()) mode = Mode::kSelect;
  g_mode = mode;
  return mode;
}

// One call's arguments: r3 whole (memcpy saves all of it), r4, r5, the stack pointer and the function's parameter
// of the title.
struct Call {
  uint64_t dest_register;
  uint32_t dest, second, size, stack_pointer, value;
  // The processor's control region (r13), for the functions that look the thread up.
  uint32_t pcr;
  // What the call leaves in r3, for the functions that write and return a value (ReturnsValue).
  uint64_t result;
  // The bits of f1 as the call came, and what the call leaves there for the functions that return a double.
  uint64_t f1, f1_result;
  // The bytes the call is about to write: [dest, dest + size) for most, found by Accepts for the string functions
  // that write to where a string ends or as far as one goes.
  any360::xdk::Range write;
  uint64_t size_register;
};

// Whether the replacement takes the call, known before anything runs: the test the replacement itself makes. Says
// what the call will write.
bool Accepts(Function function, Call& c) {
  c.write = {c.dest, c.size};
  switch (function) {
    case Function::kWcsncpy: return any360::xdk::CrtWcsncpyPlan(c.dest, c.second, c.size, c.write);
    case Function::kWcscpy: return any360::xdk::CrtWcscpyPlan(g_memory, c.dest, c.second, c.write);
    case Function::kStrncat: return any360::xdk::CrtStrncatPlan(g_memory, c.dest, c.second, c.size, c.write);
    case Function::kMbtowc: return any360::xdk::CrtMbtowcPlan(c.dest, c.second, c.size, c.write);
    case Function::kFinite:
    case Function::kIsnan:
    case Function::kSptype:
    case Function::kGetExp:
    case Function::kSetExp:
    case Function::kAddExp: return any360::xdk::CrtDoublePlan(c.stack_pointer, c.write);
    case Function::kSetLastError: return any360::xdk::XapiSetLastErrorPlan(g_memory, c.pcr, c.write);
    case Function::kMemcpy:
    case Function::kCopyForward: return any360::xdk::CrtMemcpyAccepts(c.dest, c.second, c.size);
    case Function::kMemset: return any360::xdk::CrtMemsetAccepts(c.dest, c.size);
    case Function::kXMemSet: return any360::xdk::XMemSetAccepts(c.dest, c.size, c.size < 16 || VectorStepIs16(c.value));
    case Function::kMemmove: return any360::xdk::CrtMemmoveAccepts(c.dest, c.second, c.size);
    case Function::kStrncpy: return any360::xdk::CrtStrncpyAccepts(c.dest, c.second, c.size);
    default: return any360::xdk::XMemCpyAccepts(c.dest, c.second, c.size, c.size >= 16 || ByteStepIsOne(c.value));
  }
}

bool Native(Function function, Call& c) {
  switch (function) {
    case Function::kMbtowc: return any360::xdk::CrtMbtowc(g_memory, c.dest, c.second, c.size, c.result);
    case Function::kFinite: return any360::xdk::CrtFinite(g_memory, c.stack_pointer, c.f1, c.result);
    case Function::kIsnan: return any360::xdk::CrtIsnan(g_memory, c.stack_pointer, c.f1, c.result);
    case Function::kSptype: return any360::xdk::CrtSptype(g_memory, c.stack_pointer, c.f1, c.result);
    case Function::kGetExp: return any360::xdk::CrtGetExp(g_memory, c.stack_pointer, c.f1, c.result);
    case Function::kSetExp: return any360::xdk::CrtSetExp(g_memory, c.stack_pointer, c.f1, c.second, c.f1_result);
    case Function::kAddExp: return any360::xdk::CrtAddExp(g_memory, c.stack_pointer, c.f1, c.second, c.f1_result);
    case Function::kSetLastError: return any360::xdk::XapiSetLastError(g_memory, c.pcr, c.dest);
    case Function::kMemcpy: return any360::xdk::CrtMemcpy(g_memory, c.dest_register, c.second, c.size, c.stack_pointer);
    case Function::kCopyForward: return any360::xdk::CrtCopyForward(g_memory, c.dest, c.second, c.size);
    case Function::kMemset: return any360::xdk::CrtMemset(g_memory, c.dest, c.second, c.size);
    case Function::kXMemSet:
      return any360::xdk::XMemSet(g_memory, c.dest, c.second, c.size, c.size < 16 || VectorStepIs16(c.value));
    case Function::kMemmove: return any360::xdk::CrtMemmove(g_memory, c.dest_register, c.second, c.size_register, c.stack_pointer, c.result);
    case Function::kStrncpy: return any360::xdk::CrtStrncpy(g_memory, c.dest, c.second, c.size);
    case Function::kWcsncpy: return any360::xdk::CrtWcsncpy(g_memory, c.dest, c.second, c.size);
    case Function::kWcscpy: return any360::xdk::CrtWcscpy(g_memory, c.dest, c.second);
    case Function::kStrncat: return any360::xdk::CrtStrncat(g_memory, c.dest, c.second, c.size);
    default: return any360::xdk::XMemCpy(g_memory, c.dest, c.second, c.size, c.size >= 16 || ByteStepIsOne(c.value));
  }
}

// The functions that only read: their replacement gives the value they leave in r3.
bool IsPure(Function function) {
  return function == Function::kWcslen || function == Function::kStrchr || function == Function::kStrncmp ||
         function == Function::kStrrchr || function == Function::kTolower || function == Function::kToupper ||
         function == Function::kWcscmp || function == Function::kStrlen || function == Function::kStrcmp ||
         function == Function::kGetLastError || function == Function::kStricmp || function == Function::kStrstr;
}
// The functions that write and leave a value of their own in r3 (the others that write return r3 as it came).
bool ReturnsValue(Function function) {
  return function == Function::kMbtowc || function == Function::kFinite || function == Function::kIsnan ||
         function == Function::kSptype || function == Function::kGetExp || function == Function::kMemmove;
}
// The functions that leave a double in f1.
bool ReturnsDouble(Function function) { return function == Function::kSetExp || function == Function::kAddExp; }
// The functions whose first instruction stores a double: the host's flush-to-zero mode is off from there on.
bool TakesDouble(Function function) { return function >= Function::kFinite && function <= Function::kAddExp; }
[[gnu::always_inline]] inline bool Pure(Function function, const Call& c, uint64_t& r3) {
  switch (function) {
    case Function::kWcslen: return any360::xdk::CrtWcslen(g_memory, c.dest, r3);
    case Function::kStrchr: return any360::xdk::CrtStrchr(g_memory, c.dest_register, c.second, r3);
    case Function::kStrrchr: return any360::xdk::CrtStrrchr(g_memory, c.dest_register, c.second, r3);
    case Function::kTolower: r3 = any360::xdk::CrtTolower(c.dest_register); return true;
    case Function::kToupper: r3 = any360::xdk::CrtToupper(c.dest_register); return true;
    case Function::kWcscmp: return any360::xdk::CrtWcscmp(g_memory, c.dest, c.second, r3);
    case Function::kStrlen: return any360::xdk::CrtStrlen(g_memory, c.dest, r3);
    case Function::kStrcmp: return any360::xdk::CrtStrcmp(g_memory, c.dest, c.second, r3);
    case Function::kGetLastError: return any360::xdk::XapiGetLastError(g_memory, c.pcr, r3);
    case Function::kStricmp: return any360::xdk::CrtStricmp(g_memory, c.dest, c.second, r3);
    case Function::kStrstr: return any360::xdk::CrtStrstr(g_memory, c.dest_register, c.second, r3);
    default: return any360::xdk::CrtStrncmp(g_memory, c.dest, c.second, c.size, r3);
  }
}
// Each pure function's replacement on its own, called as the function's own code is (the bench times it).
using PureCall = bool (*)(const Call&, uint64_t&);
template <Function F>
bool PureOne(const Call& c, uint64_t& r3) {
  return Pure(F, c, r3);
}
PureCall PureDirect(Function function) {
  switch (function) {
    case Function::kWcslen: return PureOne<Function::kWcslen>;
    case Function::kStrchr: return PureOne<Function::kStrchr>;
    case Function::kStrrchr: return PureOne<Function::kStrrchr>;
    case Function::kTolower: return PureOne<Function::kTolower>;
    case Function::kToupper: return PureOne<Function::kToupper>;
    case Function::kWcscmp: return PureOne<Function::kWcscmp>;
    case Function::kStrlen: return PureOne<Function::kStrlen>;
    case Function::kStrcmp: return PureOne<Function::kStrcmp>;
    case Function::kGetLastError: return PureOne<Function::kGetLastError>;
    case Function::kStricmp: return PureOne<Function::kStricmp>;
    case Function::kStrstr: return PureOne<Function::kStrstr>;
    default: return PureOne<Function::kStrncmp>;
  }
}
// How much such a call had to read, for the timings by size: the length found, the distance to the character or the
// place found (the string's length when there is none), the count asked.
uint32_t PureWork(Function function, const Call& c, uint64_t r3) {
  switch (function) {
    case Function::kWcslen:
    case Function::kStrlen: return uint32_t(r3);
    case Function::kWcscmp:
    case Function::kStrcmp:
    case Function::kStricmp:
    case Function::kGetLastError: return 0;
    case Function::kStrstr:
    case Function::kStrchr:
    case Function::kStrrchr: {
      if (r3) return uint32_t(r3) - c.dest;
      uint64_t length = 0;
      return any360::xdk::CrtStrlen(g_memory, c.dest, length) ? uint32_t(length) : 0;
    }
    case Function::kTolower:
    case Function::kToupper: return 0;
    default: return std::min<uint32_t>(c.size, 1u << 20);
  }
}

// Whether a call reads nothing of what it writes, so that running it twice on the memory as it is gives the same
// bytes twice: fills, and copies whose source is apart from what is written. Not strncat (it looks for the
// terminator it then writes over) nor a copy onto its own source.
bool RunsTwiceInPlace(Function function, const Call& c) {
  switch (function) {
    case Function::kMemset:
    case Function::kXMemSet:
    case Function::kXMemCpy:
    case Function::kWcscpy:
    case Function::kFinite:
    case Function::kIsnan:
    case Function::kSptype:
    case Function::kGetExp:
    case Function::kSetExp:
    case Function::kAddExp:
    case Function::kSetLastError: return true;
    case Function::kMemcpy:
    case Function::kCopyForward:
    case Function::kMemmove:
    case Function::kStrncpy:
    case Function::kWcsncpy: return any360::xdk::AreApart(c.write.at, c.second, c.write.size);
    case Function::kMbtowc: return c.write.size == 0 || c.second < c.write.at || c.second - c.write.at >= c.write.size;
    default: return false;
  }
}

// The bytes a copy reads, apart from what it writes: the copies of `size` bytes. None for the others, and for a copy
// whose source overlaps what it writes (its own sides change it).
any360::xdk::Range SourceRead(Function function, const Call& c) {
  switch (function) {
    case Function::kMemcpy:
    case Function::kCopyForward:
    case Function::kMemmove:
    case Function::kXMemCpy:
      if (c.size && any360::xdk::AreApart(c.write.at, c.second, c.write.size) &&
          any360::xdk::IsPlainMemory(c.second, c.size)) {
        return {c.second, c.size};
      }
      return {};
    default: return {};
  }
}

// The bytes a sized copy whose source overlaps what it writes reads and writes: from the lower start to the higher
// end. None for the others.
any360::xdk::Range OverlapSpan(Function function, const Call& c) {
  switch (function) {
    case Function::kMemcpy:
    case Function::kCopyForward:
    case Function::kMemmove:
    case Function::kXMemCpy: {
      if (!c.size || any360::xdk::AreApart(c.write.at, c.second, c.write.size) || c.write.at != c.dest ||
          c.write.size != c.size) {
        return {};
      }
      const uint32_t low = std::min(c.dest, c.second);
      const uint64_t high = std::max(uint64_t(c.dest) + c.size, uint64_t(c.second) + c.size);
      if (high - low > 2ull * kMostChecked || !any360::xdk::IsPlainMemory(low, uint32_t(high - low))) return {};
      return {low, uint32_t(high - low)};
    }
    default: return {};
  }
}

// The 8 bytes below the stack pointer are compared for the functions that are leaves (memcpy leaves its
// destination there; the others leave it alone). XMemCpy and XMemSet build a frame there, which no caller can see.
bool ComparesStackSlot(Function function) { return function != Function::kXMemCpy && function != Function::kXMemSet; }

// The bytes just before and just after a destination that are safe to read: on the same 4 KB pages as its first
// and last bytes, plain memory, and away from the stack the function itself uses (below the stack pointer).
struct Margins {
  uint32_t before = 0, after = 0;  // guest addresses of the margins' starts
  uint32_t before_size = 0, after_size = 0;
};
Margins MarginsOf(const Call& c) {
  Margins m;
  if (!c.write.size) return m;
  const auto usable = [&](uint32_t address, uint32_t size) {
    if (!size || !any360::xdk::IsPlainMemory(address, size)) return false;
    const uint64_t stack_low = uint64_t(c.stack_pointer) - 2048, stack_high = c.stack_pointer;
    return uint64_t(address) + size <= stack_low || address >= stack_high;
  };
  const uint32_t page = c.write.at & ~0xFFFu;
  m.before_size = std::min(kMargin, c.write.at - page);
  m.before = c.write.at - m.before_size;
  if (!usable(m.before, m.before_size)) m.before_size = 0;
  const uint32_t end = c.write.at + c.write.size;  // plain memory: no wrap
  const uint64_t page_end = (uint64_t(end - 1) | 0xFFF) + 1;
  m.after_size = uint32_t(std::min<uint64_t>(kMargin, page_end - end));
  m.after = end;
  if (!usable(m.after, m.after_size)) m.after_size = 0;
  return m;
}
std::vector<uint8_t> ReadMargins(const Margins& m) {
  std::vector<uint8_t> bytes(m.before_size + m.after_size);
  if (m.before_size) std::memcpy(bytes.data(), g_memory.Host(m.before), m.before_size);
  if (m.after_size) std::memcpy(bytes.data() + m.before_size, g_memory.Host(m.after), m.after_size);
  return bytes;
}

std::string CountsByFunction(const std::atomic<uint64_t>* counts) {
  std::string text;
  for (uint32_t f = 0; f < kFunctions; ++f) {
    if (const uint64_t n = counts[f].load()) text += (text.empty() ? "" : ", ") + std::string(kNames[f]) + " " + std::to_string(n);
  }
  return text.empty() ? "none" : text;
}
template <int T>
std::string CountsByFunction(const TalliedByKind<T>& counts) {
  return CountsByFunction(counts.n);
}

// The bound guest addresses (RegisterBound, from the ANY360_XDK_BIND lines' static initializers) by the title's own
// code each binding passes its handler, with the counts of the calls that came through each under the verify. A
// host function several addresses share (merged by the recompiler or folded by the linker) keeps them all and counts
// their calls together; a function no ANY360_XDK_BIND line registered gets an entry, without an address, at its
// first counted call.
struct Bound {
  std::vector<uint32_t> addresses;
  std::string handler;
  // False for a handler whose verify counts by kind only (CountedByAddress).
  bool counted = true;
  std::atomic<uint32_t> kind{kFunctions};
  std::atomic<uint64_t> counts[kTallies] = {};
  // For a function no binding registered: its name in the symbols, looked up at the first report.
  std::string symbol;
};
struct BoundTable {
  std::mutex lock;
  std::vector<std::pair<uintptr_t, std::unique_ptr<Bound>>> entries;
  Bound* Find(uintptr_t key) {
    for (auto& [k, bound] : entries) {
      if (k == key) return bound.get();
    }
    return nullptr;
  }
};
BoundTable& Bounds() {
  static BoundTable table;
  return table;
}
thread_local uintptr_t t_bound_key = 0;
thread_local Bound* t_bound = nullptr;
Bound& BoundFor(GuestFunction original) {
  const uintptr_t key = reinterpret_cast<uintptr_t>(original);
  if (t_bound && t_bound_key == key) return *t_bound;
  BoundTable& table = Bounds();
  std::lock_guard<std::mutex> hold(table.lock);
  Bound* bound = table.Find(key);
  if (!bound) {
    table.entries.emplace_back(key, std::make_unique<Bound>());
    bound = table.entries.back().second.get();
  }
  t_bound_key = key, t_bound = bound;
  return *bound;
}
// The counts of the calls made while it lives, less those of the calls nested in it (a bound function the slow path
// runs, as the I3DL2 process runs its reverb), go to the bound address `original` came from: under the verify only,
// and only from the slow paths (the native path never builds one).
thread_local uint64_t t_attributed[kTallies] = {};
class Attribute {
 public:
  explicit Attribute(GuestFunction original) : original_(original) {
    for (int k = 0; k < kTallies; ++k) start_[k] = t_tally[k], attributed_start_[k] = t_attributed[k];
  }
  ~Attribute() {
    if (g_mode != Mode::kVerify) return;
    uint64_t delta[kTallies];
    bool any = false;
    for (int k = 0; k < kTallies; ++k) {
      delta[k] = (t_tally[k] - start_[k]) - (t_attributed[k] - attributed_start_[k]);
      any = any || delta[k];
    }
    if (!any) return;
    Bound& bound = BoundFor(original_);
    uint32_t unknown = kFunctions;
    bound.kind.compare_exchange_strong(unknown, t_kind, std::memory_order_relaxed);
    for (int k = 0; k < kTallies; ++k) {
      bound.counts[k].fetch_add(delta[k], std::memory_order_relaxed);
      t_attributed[k] += delta[k];
    }
  }
  Attribute(const Attribute&) = delete;
  Attribute& operator=(const Attribute&) = delete;

 private:
  GuestFunction original_;
  uint64_t start_[kTallies], attributed_start_[kTallies];
};

// A function no binding registered (a title's own bind macro): its guest address from its name in the executable's
// or the module's symbols (__imp__sub_<address>, the title's own code a binding passes), or its symbol text.
std::string UnregisteredName(uintptr_t key, Bound& bound) {
  if (bound.symbol.empty()) bound.symbol = any360::host::diagnostics::Describe(uint64_t(key));
  const std::string& s = bound.symbol;
  for (size_t at = s.find("sub_"); at != std::string::npos; at = s.find("sub_", at + 4)) {
    const std::string digits = s.substr(at + 4, 8);
    if (digits.size() == 8 && digits.find_first_not_of("0123456789ABCDEFabcdef") == std::string::npos &&
        (at + 12 >= s.size() || !std::isxdigit(uint8_t(s[at + 12])))) {
      return digits + " (not registered by a binding; address from the symbols: " + s + ")";
    }
  }
  return "host function " + s + " (not registered by a binding; no guest address in its symbols)";
}
std::string BoundName(uintptr_t key, Bound& bound) {
  if (bound.addresses.empty()) return UnregisteredName(key, bound);
  std::string text;
  for (const uint32_t address : bound.addresses) text += fmt::format("{}{:08X}", text.empty() ? "" : "=", address);
  if (bound.addresses.size() > 1) text += " (one host function: counted together)";
  return text;
}
std::string BoundCountsText(const Bound& bound) {
  return fmt::format("{} compared, {} different, {} not settled, {} not compared", bound.counts[kCompared].load(),
                     bound.counts[kDifferentTally].load(), bound.counts[kNotSettledTally].load(),
                     bound.counts[kNotCompared].load());
}
// The counts by bound address, a line a kind: with `all`, every kind and the addresses bound with no call counted yet
// (their kind is known from another address with the same handler that has one; otherwise listed by handler);
// without, the kinds with more than one address, then in one line each the addresses with no call so far and every
// other kind with its one address.
std::vector<std::string> BoundLines(bool all) {
  std::vector<std::string> lines;
  std::string single;
  BoundTable& table = Bounds();
  std::lock_guard<std::mutex> hold(table.lock);
  std::vector<std::pair<std::string, uint32_t>> kind_of_handler;
  for (const auto& [key, bound] : table.entries) {
    if (const uint32_t kind = bound->kind.load(); kind < kFunctions) kind_of_handler.emplace_back(bound->handler, kind);
  }
  const auto kind_of = [&](const Bound& bound) {
    if (const uint32_t kind = bound.kind.load(); kind < kFunctions) return kind;
    for (const auto& [handler, kind] : kind_of_handler) {
      if (!handler.empty() && handler == bound.handler) return kind;
    }
    return kFunctions;
  };
  for (uint32_t f = 0; f <= kFunctions; ++f) {
    std::string text, not_counted;
    size_t addresses = 0;
    for (const auto& [key, bound] : table.entries) {
      if (kind_of(*bound) != f) continue;
      if (f == kFunctions && !bound->counted) {
        not_counted += fmt::format("{}{} ({})", not_counted.empty() ? "" : "; ", BoundName(key, *bound), bound->handler);
        continue;
      }
      ++addresses;
      if (f == kFunctions) {
        text += fmt::format("{}{} ({})", text.empty() ? "" : "; ", BoundName(key, *bound), bound->handler);
        if (all) text += ": " + BoundCountsText(*bound);
      } else {
        text += fmt::format("{}{}: {}", text.empty() ? "" : "; ", BoundName(key, *bound), BoundCountsText(*bound));
      }
    }
    if (all && !not_counted.empty()) {
      lines.push_back("bound, not counted (their verify counts by kind only): " + not_counted);
    }
    if (!addresses) continue;
    if (f == kFunctions) {
      lines.push_back((all ? "bound, no call counted yet: " : "bound, no call so far: ") + text);
    } else if (!all && addresses < 2) {
      single += fmt::format("{}{} {}", single.empty() ? "" : "; ", kNames[f], text);
    } else {
      lines.push_back(fmt::format("{}: {}", kNames[f], text));
    }
  }
  if (!single.empty()) lines.push_back("kinds with one address known: " + single);
  if (all) {
    lines.push_back("the bindings a title makes with its own macros (not ANY360_XDK_BIND) are listed once a call of "
                    "theirs is counted: those never called cannot be shown");
  }
  return lines;
}
void ReportBound(bool all) {
  for (const std::string& line : BoundLines(all)) REXLOG_INFO("Any360 xdk verify by address: {}", line);
  if (all) return;  // the last line is the stop's
  if (const std::string line = TimeBaseCheckLine(); !line.empty()) REXLOG_INFO("Any360 time base check, so far: {}", line);
}
// The handlers whose verify, when they have one, runs outside the slow paths that hold an Attribute.
bool CountedByAddress(const std::string& handler) {
  static constexpr std::string_view kByKindOnly[] = {
      "XMemCreateDecompressionContext", "XMemResetDecompressionContext", "XMemDestroyDecompressionContext",
      "XMemDecompressStream", "XMemDecompress", "XapiSwitchToFiber", "XapiDeleteFiber", "XapiConvertFiberToThread", "D3dGpuWaitStep",
      "XapiSetEvent", "XapiResetEvent", "XapiPulseEvent", "XapiReleaseSemaphore",
      "XapiReleaseMutex", "XapiCloseHandle", "XapiWaitForSingleObject", "XapiWaitForSingleObjectEx",
      "XapiSleep", "XapiSleepEx", "XapiSwitchToThread", "XapiCancelOverlapped",
      "XapiSetLastNtError", "XapiCreateEventA", "XapiUserGetXuid", "XapiUserCheckPrivilege", "XapiDebugBreak",
      "XapiMultiByteToWideChar",
      "CrtVectorConstructorIterator", "CrtVectorDestructorIterator", "XapiGetProcessHeap",
      "LuaIndex2Adr", "LuaHGetStr", "LuaTGetTm",
      "LuaBarrierF", "LuaLinkUpvalue"};
  return std::find(std::begin(kByKindOnly), std::end(kByKindOnly), handler) == std::end(kByKindOnly);
}
std::atomic<bool> g_bound_reported{false};
void ReportBoundAtExit() {
  if (g_mode == Mode::kVerify && !g_bound_reported.exchange(true)) ReportBound(true);
}

// The guest address of `bytes` of scratch for this thread, 4 KB-aligned; 0 when there is none.
uint32_t ScratchFor(uint32_t bytes) {
  if (g_test_scratch.size) return bytes <= g_test_scratch.size ? g_test_scratch.at : 0;
  if (t_scratch.size >= bytes) return t_scratch.at;
  rex::system::KernelState* const kernel = rex::system::kernel_state();
  if (!kernel || !kernel->memory()) return 0;
  if (t_scratch.at) kernel->memory()->SystemHeapFree(t_scratch.at);
  t_scratch = {};
  if (const uint32_t at = kernel->memory()->SystemHeapAlloc(bytes, 4096)) t_scratch = {at, bytes};
  return t_scratch.at;
}

bool IsSizedCopy(Function function) {
  return function == Function::kMemcpy || function == Function::kCopyForward || function == Function::kMemmove ||
         function == Function::kXMemCpy;
}

enum class Frozen { kSame, kDifferent, kNotSettled };

// Both sides of a sized copy again, in the order the live run took, on a frozen copy of the source (`source_before`,
// its bytes before the first side) placed at the source's offset in a 4 KB page, into a scratch destination at the
// destination's offset in a page, each side starting from the same scratch bytes. A source that overlaps the
// destination is frozen with it: `span`, the bytes from the lower start to the higher end (`span_before`, as they were
// before the first side), goes into the scratch at its offset in a page, source and destination at their distance. Compared as the live sides are:
// the bytes written, the doubleword below the stack pointer, r3. The title's memory and registers are left as they
// were: the scratch is the thread's own, and the 2 KB below the stack pointer, where the sides keep their frame
// and memcpy its doubleword, are put back.
Frozen RunFrozen(Function function, const Call& live, const PPCContext& ctx, uint8_t* base, GuestFunction original,
                 const std::vector<uint8_t>& source_before, const any360::xdk::Range& span,
                 const std::vector<uint8_t>& span_before, bool in_place) {
  const uint32_t size = live.size;
  const bool overlapping = span.size != 0;
  if (!size || size > kMostChecked || live.write.at != live.dest || live.write.size != size ||
      (overlapping ? span_before.size() != span.size : source_before.size() != size)) {
    return Frozen::kNotSettled;
  }
  const uint32_t area = ((overlapping ? span.size + (span.at & 0xFFFu) : size + (live.second & 0xFFFu)) + 0xFFFu) & ~0xFFFu;
  const uint32_t second_area = overlapping ? 0 : (size + (live.dest & 0xFFFu) + 0xFFFu) & ~0xFFFu;
  const uint32_t scratch = ScratchFor(area + second_area);
  if (!scratch) return Frozen::kNotSettled;
  const uint32_t span_at = scratch + (span.at & 0xFFFu);
  const uint32_t source = overlapping ? span_at + (live.second - span.at) : scratch + (live.second & 0xFFFu);
  const uint32_t dest = overlapping ? span_at + (live.dest - span.at) : scratch + area + (live.dest & 0xFFFu);
  if (overlapping ? !any360::xdk::IsPlainMemory(span_at, span.size)
                  : !any360::xdk::IsPlainMemory(source, size) || !any360::xdk::IsPlainMemory(dest, size)) {
    return Frozen::kNotSettled;
  }
  const uint32_t frame = live.stack_pointer - 2048u;
  if (!any360::xdk::IsPlainMemory(frame, 2048)) return Frozen::kNotSettled;
  uint8_t* const frame_bytes = g_memory.Host(frame);
  const std::vector<uint8_t> frame_before(frame_bytes, frame_bytes + 2048);
  uint8_t* const from = g_memory.Host(source);
  uint8_t* const to = g_memory.Host(dest);
  uint8_t* const slot = g_memory.Host(live.stack_pointer - 8);
  std::vector<uint8_t> dest_start;
  if (!overlapping) dest_start.assign(g_memory.Host(live.dest), g_memory.Host(live.dest) + size);
  const auto reset = [&] {
    if (overlapping) {
      std::memcpy(g_memory.Host(span_at), span_before.data(), span.size);
    } else {
      std::memcpy(from, source_before.data(), size);
      std::memcpy(to, dest_start.data(), size);
    }
    std::memcpy(frame_bytes, frame_before.data(), 2048);
  };
  constexpr uint64_t kHigh = 0xFFFFFFFF00000000ull;
  Call call = live;
  call.dest_register = (live.dest_register & kHigh) | dest;
  call.dest = dest, call.second = source, call.write = {dest, size};
  PPCContext reference = ctx;
  reference.r3.u64 = call.dest_register;
  reference.r4.u64 = (ctx.r4.u64 & kHigh) | source;
  std::vector<uint8_t> first(size);
  uint8_t slot_first[8];
  bool taken;
  if (in_place) {
    reset();
    taken = Native(function, call);
    std::memcpy(first.data(), to, size);
    std::memcpy(slot_first, slot, 8);
    reset();
    original(reference, base);
  } else {
    reset();
    original(reference, base);
    std::memcpy(first.data(), to, size);
    std::memcpy(slot_first, slot, 8);
    reset();
    taken = Native(function, call);
  }
  const bool same = std::memcmp(to, first.data(), size) == 0 &&
                    (!ComparesStackSlot(function) || std::memcmp(slot, slot_first, 8) == 0) &&
                    (ReturnsValue(function) ? call.result == reference.r3.u64 : uint32_t(call.dest_register) == reference.r3.u32);
  std::memcpy(frame_bytes, frame_before.data(), 2048);
  if (!taken) return Frozen::kNotSettled;
  return same ? Frozen::kSame : Frozen::kDifferent;
}

// A copy that differed live: its caller, how many bytes differ, and what each side's differing bytes match.
void CountLive(uint32_t caller, const uint8_t* own, const uint8_t* native, uint32_t size, const uint8_t* snapshot,
               const uint8_t* now) {
  uint64_t differing = 0, own_class[3] = {}, native_class[3] = {};
  const auto classify = [&](uint64_t* classes, uint32_t i, uint8_t value) {
    if (snapshot && value == snapshot[i]) ++classes[0];
    else if (now && value == now[i]) ++classes[1];
    else ++classes[2];
  };
  for (uint32_t i = 0; i < size; ++i) {
    if (own[i] == native[i]) continue;
    ++differing;
    classify(own_class, i, own[i]);
    classify(native_class, i, native[i]);
  }
  std::lock_guard<std::mutex> hold(g_live.lock);
  CountCaller(g_live.callers, g_live.other_callers, caller);
  ++g_live.by_bytes[std::bit_width(differing)];
  for (int k = 0; k < 3; ++k) g_live.own[k] += own_class[k], g_live.native[k] += native_class[k];
}

std::string CallersText(const std::vector<std::pair<uint32_t, uint64_t>>& callers, uint64_t other) {
  std::vector<std::pair<uint64_t, uint32_t>> sorted;
  for (const auto& [caller, n] : callers) sorted.emplace_back(n, caller);
  std::sort(sorted.rbegin(), sorted.rend());
  std::string text;
  for (const auto& [n, caller] : sorted) text += fmt::format("{}{:08X} x {}", text.empty() ? "" : ", ", caller, n);
  if (other) text += fmt::format("{}others x {}", text.empty() ? "" : ", ", other);
  return text.empty() ? "none" : text;
}

// The copies' line of the verify report.
void ReportLive() {
  std::lock_guard<std::mutex> hold(g_live.lock);
  std::string sizes;
  for (uint32_t c = 0; c < 33; ++c) {
    if (!g_live.by_bytes[c]) continue;
    const uint64_t low = c ? 1ull << (c - 1) : 0, high = c ? (1ull << c) - 1 : 0;
    sizes += fmt::format(" [{}-{}: {}]", low, high, g_live.by_bytes[c]);
  }
  REXLOG_INFO("Any360 xdk verify, copies: {} differed live ({}); of them {} the same on a frozen copy of the source "
              "({}), {} not settled ({}; callers: {}); differed live by caller: {}; differing bytes a call:{}; the "
              "differing bytes of the function's own code: {} match the source's snapshot, {} the source now, {} "
              "neither; of the replacement: {}, {}, {} neither",
              g_differed_live_total.load(), CountsByFunction(g_differed_live), g_frozen_same_total.load(),
              CountsByFunction(g_frozen_same), g_not_settled_total.load(), CountsByFunction(g_not_settled),
              CallersText(g_live.not_settled_callers, g_live.other_not_settled_callers),
              CallersText(g_live.callers, g_live.other_callers), sizes.empty() ? " none" : sizes, g_live.own[0],
              g_live.own[1], g_live.own[2], g_live.native[0], g_live.native[1], g_live.native[2]);
}

// The timed calls so far, a line a function: for each size class its calls and the nanoseconds a call of the
// function's own code and of the host routine.
void ReportTimes() {
  const double elapsed_ns =
      std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - g_clock_start).count();
  const double ns_a_tick = elapsed_ns / double(Ticks() - g_ticks_start);
  for (uint32_t f = 0; f < kFunctions; ++f) {
    uint64_t calls = 0, original = 0, native = 0;
    std::string classes;
    for (uint32_t c = 0; c < 33; ++c) {
      const uint64_t n = g_timed[f][c].calls.load();
      if (!n) continue;
      const uint64_t overhead = n * g_timer_overhead;
      const uint64_t o = g_timed[f][c].original.load(), v = g_timed[f][c].native.load();
      const uint64_t o_net = o > overhead ? o - overhead : 0, v_net = v > overhead ? v - overhead : 0;
      calls += n, original += o_net, native += v_net;
      const uint32_t low = c ? 1u << (c - 1) : 0, high = c ? (c == 32 ? UINT32_MAX : (1u << c) - 1) : 0;
      classes += " [" + std::to_string(low) + "-" + std::to_string(high) + ": " + std::to_string(n) + " calls, " +
                 std::to_string(int(double(o_net) * ns_a_tick * 10 / double(n) + 0.5) / 10.0).substr(0, 6) + " -> " +
                 std::to_string(int(double(v_net) * ns_a_tick * 10 / double(n) + 0.5) / 10.0).substr(0, 6) + " ns]";
    }
    if (!calls) continue;
    REXLOG_INFO("Any360 xdk bench: {}: {} calls, own code {:.1f} ns a call, host routine {:.1f} ns ({:.1f}x); by size:{}",
                kNames[f], calls, double(original) * ns_a_tick / double(calls), double(native) * ns_a_tick / double(calls),
                native ? double(original) / double(native) : 0.0, classes);
    // The sizes below kExactSizes that make up most of the calls, most frequent first.
    std::vector<std::pair<uint32_t, uint32_t>> exact;  // calls, size
    for (uint32_t size = 0; size < kExactSizes; ++size) {
      if (const uint32_t n = g_exact[f][size].load()) exact.emplace_back(n, size);
    }
    std::sort(exact.rbegin(), exact.rend());
    std::string sizes;
    for (size_t i = 0; i < exact.size() && i < 24; ++i) {
      sizes += " " + std::to_string(exact[i].second) + " x " + std::to_string(exact[i].first);
    }
    REXLOG_INFO("Any360 xdk bench: {}: most frequent sizes (size x calls):{}", kNames[f], sizes);
  }
  REXLOG_INFO("Any360 xdk bench: calls left to the functions' own code (not timed): {}", CountsByFunction(g_declined_by));
}

}  // namespace

void ResolveMode(uint8_t* base) {
  if (g_mode == Mode::kUnresolved) Resolve(base);
}

namespace {
std::mutex g_xapi_lock;
XapiCount* g_xapi_counts = nullptr;
void ReportXapiCalls() {
  std::lock_guard<std::mutex> hold(g_xapi_lock);
  for (const XapiCount* count = g_xapi_counts; count; count = count->next) {
    REXLOG_INFO("Any360 xdk: {} ran {} calls", count->name, count->calls.load(std::memory_order_relaxed));
  }
}
}  // namespace

void XapiFirstCall(XapiCount& count) {
  std::lock_guard<std::mutex> hold(g_xapi_lock);
  for (const XapiCount* seen = g_xapi_counts; seen; seen = seen->next) {
    if (seen == &count) return;
  }
  if (!g_xapi_counts) std::atexit(&ReportXapiCalls);
  count.next = g_xapi_counts;
  g_xapi_counts = &count;
  REXLOG_INFO("Any360 xdk: {} is bound and called", count.name);
}

uint64_t XapiCalls(const char* name) {
  std::lock_guard<std::mutex> hold(g_xapi_lock);
  uint64_t calls = 0;
  for (const XapiCount* count = g_xapi_counts; count; count = count->next) {
    if (!std::strcmp(count->name, name)) calls += count->calls.load(std::memory_order_relaxed);
  }
  return calls;
}

void RunSlow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t value) {
  const Attribute attribute(original);
  Mode mode = g_mode;
  if (mode == Mode::kUnresolved) mode = Resolve(base);
  // Both sides start as the function's own code does: with a store of a double, which turns the host's
  // flush-to-zero mode off. Done on the title's registers, so that the copies the sides run on agree with them.
  if (TakesDouble(function)) ctx.fpscr.disableFlushMode();
  Call call{ctx.r3.u64, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r1.u32, value, ctx.r13.u32, ctx.r3.u64, ctx.f1.u64, ctx.f1.u64, {}, ctx.r5.u64};
  const uint64_t dest_register = call.dest_register;
  const uint32_t second = call.second, stack_pointer = call.stack_pointer;
  uint32_t dest = call.dest, size = call.size;
  if (mode == Mode::kSelect) {
    if (g_skipped[uint32_t(function)]) {
      original(ctx, base);
      return;
    }
    mode = Mode::kNative;
  }
  if (mode == Mode::kNative) {
    if (IsPure(function)) {
      uint64_t r3 = 0;
      if (Pure(function, call, r3)) ctx.r3.u64 = r3;
      else original(ctx, base);
    } else if (!Native(function, call)) {
      original(ctx, base);
    } else if (ReturnsValue(function)) {
      ctx.r3.u64 = call.result;
    } else if (ReturnsDouble(function)) {
      ctx.f1.u64 = call.f1_result;
    }
    return;
  }
  const uint32_t f = uint32_t(function);
  if (IsPure(function)) {
    // Nothing is written: the function's own code runs on a copy of the registers and its r3 stands; the
    // replacement's r3 is compared with it, or the two are timed.
    uint64_t r3 = 0;
    if (mode == Mode::kOriginal) {
      original(ctx, base);
      return;
    }
    PPCContext reference = ctx;
    if (mode == Mode::kVerify) {
      original(reference, base);
      const bool taken = Pure(function, call, r3);
      ctx.r3.u64 = reference.r3.u64;
      if (!taken) {
        g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
        return;
      }
      g_verified_by[f].fetch_add(1, std::memory_order_relaxed);
      g_verified.fetch_add(1, std::memory_order_relaxed);
      if (r3 != reference.r3.u64 && g_different.fetch_add(1, std::memory_order_relaxed) < 20) {
        REXLOG_ERROR("Any360 xdk: {} differs from the function's own code: r3 {:016X} r4 {:08X} r5 {:08X}: {:016X}, its "
                     "own code {:016X}",
                     kNames[f], dest_register, second, size, r3, reference.r3.u64);
      }
      return;
    }
    const uint64_t timed_call = g_timed_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    uint64_t original_ticks, native_ticks;
    bool taken;
    const PureCall pure = PureDirect(function);
    if (OriginalFirst(f)) {
      const uint64_t a = Ticks();
      original(reference, base);
      const uint64_t b = Ticks();
      taken = pure(call, r3);
      const uint64_t c = Ticks();
      original_ticks = b - a, native_ticks = c - b;
    } else {
      const uint64_t a = Ticks();
      taken = pure(call, r3);
      const uint64_t b = Ticks();
      original(reference, base);
      const uint64_t c = Ticks();
      native_ticks = b - a, original_ticks = c - b;
    }
    ctx.r3.u64 = reference.r3.u64;
    if (!taken) {
      g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
      return;
    }
    const uint32_t work = PureWork(function, call, reference.r3.u64);
    Timed& timed = g_timed[f][std::bit_width(work)];
    timed.calls.fetch_add(1, std::memory_order_relaxed);
    timed.original.fetch_add(original_ticks, std::memory_order_relaxed);
    timed.native.fetch_add(native_ticks, std::memory_order_relaxed);
    if (work < kExactSizes) g_exact[f][work].fetch_add(1, std::memory_order_relaxed);
    if (timed_call == 200000 || timed_call % 2000000 == 0) ReportTimes();
    return;
  }
  // Verifying and timing run both sides on the same input: only the calls the replacement accepts, known before
  // anything runs.
  if (mode == Mode::kOriginal || !Accepts(function, call) || call.write.size > kMostChecked) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // From here the destination is what the call writes.
  dest = call.write.at, size = call.write.size;
  uint8_t* const target = g_memory.Host(dest);
  uint8_t* const slot = g_memory.Host(stack_pointer - 8);
  const bool with_slot = ComparesStackSlot(function);
  // Most calls read nothing of what they write, so both sides can run one after the other on the memory as it is:
  // what the call writes never goes back to what it was. It matters: a title fills a structure on one thread while
  // another reads it, and bytes put back between the two sides showed that thread a pointer that was gone again
  // (The Simpsons Game crashed in a level that way, with every call verified). The few that read what they write
  // (a copy onto its own source, strncat's terminator) have the destination put back between the sides.
  const bool in_place = RunsTwiceInPlace(function, call);
  std::vector<uint8_t> before;
  if (!in_place) before.assign(target, target + size);
  uint8_t slot_before[8];
  std::memcpy(slot_before, slot, 8);
  const auto put_back = [&] {
    if (in_place) return;
    std::memcpy(target, before.data(), size);
    if (with_slot) std::memcpy(slot, slot_before, 8);
  };

  if (mode == Mode::kVerify) {
    // What each side wrote in [dest, dest + size) and in the 8 bytes below the stack pointer, and the r3 each
    // returned; and the bytes around the destination, which neither should change. The function's own code runs
    // on a copy of the registers and runs last when the call runs in place: its result is what stays.
    const Margins margins = MarginsOf(call);
    const any360::xdk::Range source = SourceRead(function, call);
    const std::vector<uint8_t> source_before(g_memory.Host(source.at), g_memory.Host(source.at) + source.size);
    const any360::xdk::Range span = OverlapSpan(function, call);
    const std::vector<uint8_t> span_before(g_memory.Host(span.at), g_memory.Host(span.at) + span.size);
    PPCContext reference = ctx;
    std::vector<uint8_t> first;
    uint8_t slot_first[8];
    bool own_code_outside = false, native_outside = false, same_bytes = false, same_slot = false, same_r3 = false;
    // When the two sides differ, both again (kTries in all): what another thread wrote between them the first time
    // is the same for both the second time.
    int tries = 0;
    for (; tries < kTries; ++tries) {
      if (tries) {
        put_back();
        reference = ctx;
        call.result = ctx.r3.u64;
      }
      // The bytes around are read just before and just after each side: the same span of time watched for both.
      if (in_place) {
        const std::vector<uint8_t> before_native = ReadMargins(margins);
        Native(function, call);
        const std::vector<uint8_t> after_native = ReadMargins(margins);
        first.assign(target, target + size);
        std::memcpy(slot_first, slot, 8);
        const std::vector<uint8_t> before_own = ReadMargins(margins);
        original(reference, base);
        if (!tries) {
          own_code_outside = ReadMargins(margins) != before_own;
          native_outside = after_native != before_native;
        }
      } else {
        const std::vector<uint8_t> before_own = ReadMargins(margins);
        original(reference, base);
        const std::vector<uint8_t> after_own = ReadMargins(margins);
        first.assign(target, target + size);
        std::memcpy(slot_first, slot, 8);
        put_back();
        const std::vector<uint8_t> before_native = ReadMargins(margins);
        Native(function, call);
        if (!tries) {
          native_outside = ReadMargins(margins) != before_native;
          own_code_outside = after_own != before_own;
        }
      }
      same_bytes = std::memcmp(target, first.data(), size) == 0;
      same_slot = !with_slot || std::memcmp(slot, slot_first, 8) == 0;
      same_r3 = ReturnsValue(function) ? call.result == reference.r3.u64 : ctx.r3.u32 == reference.r3.u32;
      if (ReturnsDouble(function)) same_r3 = same_r3 && call.f1_result == reference.f1.u64;
      if (same_bytes && same_slot && same_r3) break;
    }
    if (tries && tries < kTries) g_settled[f].fetch_add(1, std::memory_order_relaxed);
    g_verified_by[f].fetch_add(1, std::memory_order_relaxed);
    const uint64_t verified = g_verified.fetch_add(1, std::memory_order_relaxed) + 1;
    if (verified == 1000 || verified % 1000000 == 0) {
      REXLOG_INFO("Any360 xdk: {} calls verified against the functions' own code ({}), {} different; bytes next to a "
                  "destination changed during its own code: {}; during the replacement: {}; left to its own code: {}; "
                  "different at first and the same when run again (another thread wrote meanwhile): {}",
                  verified, CountsByFunction(g_verified_by), g_different.load(), CountsByFunction(g_around_own),
                  CountsByFunction(g_around_native), CountsByFunction(g_declined_by), CountsByFunction(g_settled));
      if (g_differed_live_total.load()) ReportLive();
      ReportBound(false);
    }
    if (own_code_outside || native_outside) {
      if (own_code_outside) g_around_own[f].fetch_add(1, std::memory_order_relaxed);
      if (native_outside) g_around_native[f].fetch_add(1, std::memory_order_relaxed);
      if (g_around_logged.fetch_add(1, std::memory_order_relaxed) < 8) {
        REXLOG_WARN("Any360 xdk: {} r3 {:016X} source/fill {:08X} size {}: bytes next to the destination changed during {}",
                    kNames[f], dest_register, second, size, own_code_outside ? "the function's own code" : "the replacement");
      }
    }
    if (ReturnsDouble(function)) ctx.f1.u64 = reference.f1.u64;  // the function's own double, whatever follows
    if (same_bytes && same_slot && same_r3) {
      if (ReturnsValue(function)) ctx.r3.u64 = reference.r3.u64;
      return;
    }
    // In place the replacement ran first (`first`) and the function's own code last (`target`); otherwise the other
    // way round.
    const uint8_t* own_bytes = in_place ? target : first.data();
    const uint8_t* native_bytes = in_place ? first.data() : target;
    const uint8_t* own_slot = in_place ? slot : slot_first;
    const uint8_t* native_slot = in_place ? slot_first : slot;
    Frozen frozen = Frozen::kDifferent;
    const bool rerun = IsSizedCopy(function) && call.size && !(same_bytes && same_slot);
    if (rerun) {
      const uint32_t caller = uint32_t(ctx.lr);
      g_differed_live[f].fetch_add(1, std::memory_order_relaxed);
      g_differed_live_total.fetch_add(1, std::memory_order_relaxed);
      const uint8_t* const snapshot = source.size == size ? source_before.data()
                                      : span.size        ? span_before.data() + (call.second - span.at)
                                                         : nullptr;
      CountLive(caller, own_bytes, native_bytes, size, snapshot, source.size == size ? g_memory.Host(source.at) : nullptr);
      frozen = source.size || span.size
                   ? RunFrozen(function, call, ctx, base, original, source_before, span, span_before, in_place)
                   : Frozen::kNotSettled;
      if (frozen == Frozen::kSame) {
        g_frozen_same[f].fetch_add(1, std::memory_order_relaxed);
        if (g_frozen_same_total.fetch_add(1, std::memory_order_relaxed) < 20) {
          REXLOG_WARN("Any360 xdk: {} r3 {:016X} source {:08X} size {} (called from {:08X}): the sides differ live and "
                      "are the same on a frozen copy of the source (another thread rewrote it meanwhile)",
                      kNames[f], dest_register, second, size, caller);
        }
      } else if (frozen == Frozen::kNotSettled) {
        g_not_settled[f].fetch_add(1, std::memory_order_relaxed);
        {
          std::lock_guard<std::mutex> hold(g_live.lock);
          CountCaller(g_live.not_settled_callers, g_live.other_not_settled_callers, caller);
        }
        if (g_not_settled_total.fetch_add(1, std::memory_order_relaxed) < 20) {
          REXLOG_WARN("Any360 xdk: {} r3 {:016X} source {:08X} size {} (called from {:08X}): the sides differ live and "
                      "could not run on a frozen copy of the source: not settled",
                      kNames[f], dest_register, second, size, caller);
        }
      }
    }
    if (frozen == Frozen::kDifferent && g_different.fetch_add(1, std::memory_order_relaxed) < 20) {
      std::string detail;
      if (rerun) detail += " (different on a frozen copy of the source too)";
      if (!same_bytes) {
        detail += " (" + DescribeBytes(own_bytes, native_bytes, size, source.size ? g_memory.Host(source.at) : nullptr) + ")";
      }
      if (!same_slot) {
        uint64_t own_value, native_value;
        std::memcpy(&own_value, own_slot, 8);
        std::memcpy(&native_value, native_slot, 8);
        detail += fmt::format(" (stack slot: own code {:016X}, replacement {:016X})",
                              any360::xdk::detail::ByteSwap64(own_value), any360::xdk::detail::ByteSwap64(native_value));
      }
      REXLOG_ERROR("Any360 xdk: {} differs from the function's own code: r3 {:016X} source/fill {:08X} size {} (called "
                   "from {:08X}): {}{}{}{}",
                   kNames[f], dest_register, second, size, uint32_t(ctx.lr), same_bytes ? "" : "bytes written ",
                   same_slot ? "" : "stack slot ", same_r3 ? "" : (ReturnsDouble(function) ? "f1 " : "r3 "), detail);
    }
    // The function's own result stands: it ran last in place; otherwise what it wrote is put there again.
    if (!in_place) {
      std::memcpy(target, first.data(), size);
      std::memcpy(slot, slot_first, 8);
    }
    ctx.r3.u64 = reference.r3.u64;
    return;
  }

  // Bench: both sides timed on the same input, in alternating order (the second finds the memory in the cache).
  const uint64_t timed_call = g_timed_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  uint64_t original_ticks, native_ticks;
  PPCContext copy = ctx;
  if (OriginalFirst(f)) {
    const uint64_t a = Ticks();
    original(copy, base);
    const uint64_t b = Ticks();
    put_back();
    const uint64_t c = Ticks();
    Native(function, call);
    const uint64_t d = Ticks();
    original_ticks = b - a, native_ticks = d - c;
  } else {
    const uint64_t a = Ticks();
    Native(function, call);
    const uint64_t b = Ticks();
    put_back();
    const uint64_t c = Ticks();
    original(copy, base);
    const uint64_t d = Ticks();
    native_ticks = b - a, original_ticks = d - c;
  }
  if (ReturnsValue(function)) ctx.r3.u64 = call.result;
  if (ReturnsDouble(function)) ctx.f1.u64 = call.f1_result;
  Timed& timed = g_timed[f][std::bit_width(size)];
  timed.calls.fetch_add(1, std::memory_order_relaxed);
  timed.original.fetch_add(original_ticks, std::memory_order_relaxed);
  timed.native.fetch_add(native_ticks, std::memory_order_relaxed);
  if (size < kExactSizes) g_exact[f][size].fetch_add(1, std::memory_order_relaxed);
  if (timed_call == 200000 || timed_call % 2000000 == 0) ReportTimes();
}

namespace {

// The registers XAudio's mix writes, named, for the comparison of its two sides: the first that differs, or null.
const char* FirstDifferentRegister(const PPCContext& a, const PPCContext& b, bool groups,
                                   any360::xdk::XAudioMixRampForm form) {
  const struct {
    const char* name;
    const PPCRegister& x;
    const PPCRegister& y;
  } gprs[] = {{"r3", a.r3, b.r3}, {"r4", a.r4, b.r4}, {"r5", a.r5, b.r5}, {"r6", a.r6, b.r6}, {"r7", a.r7, b.r7},
              {"r8", a.r8, b.r8}, {"r9", a.r9, b.r9}, {"r10", a.r10, b.r10}, {"r11", a.r11, b.r11}, {"r31", a.r31, b.r31}};
  for (const auto& g : gprs) {
    if (g.x.u64 != g.y.u64) return g.name;
  }
  using V = decltype(PPCContext::v0);
  const struct {
    const char* name;
    const V& x;
    const V& y;
    bool always;
  } vrs[] = {{"v0", a.v0, b.v0, true},     {"v1", a.v1, b.v1, false},    {"v2", a.v2, b.v2, false},
             {"v3", a.v3, b.v3, false},    {"v4", a.v4, b.v4, false},    {"v5", a.v5, b.v5, false},
             {"v6", a.v6, b.v6, false},    {"v7", a.v7, b.v7, false},    {"v8", a.v8, b.v8, false},
             {"v9", a.v9, b.v9, false},    {"v10", a.v10, b.v10, true},  {"v11", a.v11, b.v11, true},
             {"v12", a.v12, b.v12, true},  {"v13", a.v13, b.v13, true},  {"v29", a.v29, b.v29, false},
             {"v30", a.v30, b.v30, false}, {"v31", a.v31, b.v31, false}};
  const bool b_form = form == any360::xdk::XAudioMixRampForm::kB;
  for (const auto& v : vrs) {
    if (b_form && v.name == std::string_view("v29")) continue;
    const bool always = b_form ? v.always && v.name != std::string_view("v10") : v.always;
    if ((always || groups) && std::memcmp(v.x.u32, v.y.u32, 16) != 0) return v.name;
  }
  if (b_form) {
    const struct {
      const char* name;
      const V& x;
      const V& y;
    } high[] = {{"v61", a.v61, b.v61}, {"v62", a.v62, b.v62}, {"v63", a.v63, b.v63}};
    for (const auto& v : high) {
      if (std::memcmp(v.x.u32, v.y.u32, 16) != 0) return v.name;
    }
  }
  return nullptr;
}

// The replacement on a copy of the title's registers, as the plain native path gives them back.
bool MixNative(PPCContext& ctx, any360::xdk::VmxRegisters x, bool groups, any360::xdk::VectorMultiplyAdd madd,
               any360::xdk::XAudioMixRampForm form) {
  if (!any360::xdk::XAudioMixRamp(g_memory, x, madd, form)) return false;
  if (form == any360::xdk::XAudioMixRampForm::kB) {
    FromVmxFormB(x, ctx, groups);
    return true;
  }
  FromVmx(x, ctx);
  if (groups) GroupVectorsFromVmx(x, ctx);
  return true;
}

}  // namespace

void RunSides(Mode mode, const Sides& s, PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const uint32_t f = s.f;
  // The host's floating-point control word as the call found it: each side starts with it, the one the context
  // says. The recompiled code and the replacements only write it when the guest's mode changes, so a side started
  // with the other's leftover flush mode would compute denormals another way than its context says.
  const uint32_t entry_csr = ctx.fpscr.csr;
  const auto at_entry = [entry_csr] { _mm_setcsr(entry_csr); };
  std::vector<std::vector<uint8_t>> before;
  for (const any360::xdk::Range& w : s.writes) before.emplace_back(g_memory.Host(w.at), g_memory.Host(w.at) + w.size);
  const auto put_back = [&] {
    for (size_t i = 0; i < s.writes.size(); ++i) std::memcpy(g_memory.Host(s.writes[i].at), before[i].data(), s.writes[i].size);
  };
  const auto same_as = [&](const std::vector<std::vector<uint8_t>>& bytes, size_t& range, uint32_t& at) {
    for (range = 0; range < s.writes.size(); ++range) {
      const uint8_t* now = g_memory.Host(s.writes[range].at);
      for (at = 0; at < s.writes[range].size; ++at) {
        if (now[at] != bytes[range][at]) return false;
      }
    }
    return true;
  };

  if (mode == Mode::kVerify) {
    PPCContext reference = ctx, mine = ctx;
    std::vector<std::vector<uint8_t>> first(s.writes.size());
    bool same_bytes = false;
    const char* register_differs = nullptr;
    size_t range = 0;
    uint32_t at = 0;
    int tries = 0;
    for (; tries < kTries; ++tries) {
      if (tries) put_back();
      reference = ctx;
      at_entry();
      original(reference, base);
      for (size_t i = 0; i < s.writes.size(); ++i) {
        first[i].assign(g_memory.Host(s.writes[i].at), g_memory.Host(s.writes[i].at) + s.writes[i].size);
      }
      put_back();
      mine = ctx;
      at_entry();
      s.native(mine);
      same_bytes = same_as(first, range, at);
      register_differs = s.differs(mine, reference);
      if (same_bytes && !register_differs) break;
      // The first few calls that differ at first: where, for the cases that agree when run again.
      static std::atomic<uint32_t> first_logged{0};
      if (!tries && first_logged.fetch_add(1, std::memory_order_relaxed) < 8) {
        const uint32_t word_at = s.writes.empty() ? 0 : s.writes[std::min(range, s.writes.size() - 1)].at + (at & ~3u);
        uint32_t replacement = 0, own = 0;
        if (!same_bytes && !s.writes.empty()) {
          std::memcpy(&replacement, g_memory.Host(word_at), 4);
          std::memcpy(&own, first[range].data() + (at & ~3u), 4);
        }
        // The function's own code once more on the same input: does it give itself the same bytes?
        std::vector<std::vector<uint8_t>> native_bytes(s.writes.size());
        for (size_t i = 0; i < s.writes.size(); ++i) {
          native_bytes[i].assign(g_memory.Host(s.writes[i].at), g_memory.Host(s.writes[i].at) + s.writes[i].size);
        }
        put_back();
        PPCContext own_again = ctx;
        at_entry();
        original(own_again, base);
        size_t own_range = 0;
        uint32_t own_at = 0;
        const bool own_repeats = same_as(first, own_range, own_at);
        uint32_t own_second = 0;
        if (!s.writes.empty()) std::memcpy(&own_second, g_memory.Host(word_at), 4);
        REXLOG_WARN("Any360 xdk: {}: its own code again on the same input: {} (range {} at +{:X}; the word {:08X})",
                    kNames[f], own_repeats ? "the same bytes" : "other bytes", own_range, own_at,
                    std::byteswap(own_second));
        for (size_t i = 0; i < s.writes.size(); ++i) {
          std::memcpy(g_memory.Host(s.writes[i].at), native_bytes[i].data(), s.writes[i].size);
        }
        _mm_setcsr(mine.fpscr.csr);
        REXLOG_WARN("Any360 xdk: {} differs at first: {}: {}{} (range {} at +{:X}, word {:08X}: replacement {:08X}, own "
                    "code {:08X})",
                    kNames[f], s.call, same_bytes ? "" : "bytes written ", register_differs ? register_differs : "",
                    range, at, word_at, std::byteswap(replacement),
                    std::byteswap(own));
      }
    }
    if (tries && tries < kTries) g_settled[f].fetch_add(1, std::memory_order_relaxed);
    g_verified_by[f].fetch_add(1, std::memory_order_relaxed);
    const uint64_t verified = g_verified.fetch_add(1, std::memory_order_relaxed) + 1;
    if (verified == 1000 || verified % 1000000 == 0) {
      REXLOG_INFO("Any360 xdk: {} calls verified against the functions' own code ({}), {} different; left to its own "
                  "code: {}; different at first and the same when run again: {}; loops in locals (tools/ppc_model.py "
                  "--promote-memory): {} promoted, {} plain",
                  verified, CountsByFunction(g_verified_by), g_different.load(), CountsByFunction(g_declined_by),
                  CountsByFunction(g_settled), any360::xdk::ppc_model::g_promoted_loops.load(),
                  any360::xdk::ppc_model::g_plain_loops.load());
      ReportBound(false);
    }
    if (!(same_bytes && !register_differs) && g_different.fetch_add(1, std::memory_order_relaxed) < 20) {
      REXLOG_ERROR("Any360 xdk: {} differs from the function's own code: {}: {}{}{} (first byte different: range {} "
                   "at +{})",
                   kNames[f], s.call, same_bytes ? "" : "bytes written ", register_differs ? "register " : "",
                   register_differs ? register_differs : "", range, at);
    }
    // The function's own result stands.
    for (size_t i = 0; i < s.writes.size(); ++i) std::memcpy(g_memory.Host(s.writes[i].at), first[i].data(), s.writes[i].size);
    ctx = reference;
    _mm_setcsr(ctx.fpscr.csr);
    return;
  }

  // Bench: both sides timed on the same input, in alternating order; the side that ran last stands.
  const auto run_native = [&](PPCContext& c) {
    if (s.direct) {
      s.direct(c, base, original, s.build);
    } else {
      s.native(c);
    }
  };
  const uint64_t timed_call = g_timed_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  uint64_t original_ticks, native_ticks;
  const PPCContext entry = ctx;
  PPCContext own = ctx, mine = ctx;
  if (OriginalFirst(f)) {
    const uint64_t a = Ticks();
    original(own, base);
    const uint64_t b = Ticks();
    put_back();
    at_entry();
    const uint64_t c = Ticks();
    run_native(mine);
    const uint64_t d = Ticks();
    original_ticks = b - a, native_ticks = d - c;
    ctx = mine;
  } else {
    const uint64_t a = Ticks();
    run_native(mine);
    const uint64_t b = Ticks();
    put_back();
    at_entry();
    const uint64_t c = Ticks();
    original(own, base);
    const uint64_t d = Ticks();
    native_ticks = b - a, original_ticks = d - c;
    ctx = own;
  }
  // A replacement call ten times slower than the function's own code is a fault or a wait, not its work: the first
  // few are logged with their arguments (a page the renderer watches, memory that is not where it seems).
  static std::atomic<uint32_t> slow_logged{0};
  if (native_ticks > 10 * original_ticks + 2000 && slow_logged.fetch_add(1, std::memory_order_relaxed) < 6) {
    // Once more on the same input, right away: a second run as slow is the replacement's own work; a fast one, the
    // first touch of the memory (a page fault, a watched page).
    std::vector<std::vector<uint8_t>> stood;
    for (const any360::xdk::Range& w : s.writes) stood.emplace_back(g_memory.Host(w.at), g_memory.Host(w.at) + w.size);
    put_back();
    PPCContext again = entry;
    at_entry();
    const uint64_t a = Ticks();
    run_native(again);
    const uint64_t again_ticks = Ticks() - a;
    for (size_t i = 0; i < s.writes.size(); ++i) std::memcpy(g_memory.Host(s.writes[i].at), stood[i].data(), s.writes[i].size);
    _mm_setcsr(ctx.fpscr.csr);
    REXLOG_WARN("Any360 xdk bench: {} took {} ticks, its own code {}, again {}: {}", kNames[f], native_ticks,
                original_ticks, again_ticks, s.call);
  }
  Timed& timed = g_timed[f][std::bit_width(s.work)];
  timed.calls.fetch_add(1, std::memory_order_relaxed);
  timed.original.fetch_add(original_ticks, std::memory_order_relaxed);
  timed.native.fetch_add(native_ticks, std::memory_order_relaxed);
  if (s.work < kExactSizes) g_exact[f][s.work].fetch_add(1, std::memory_order_relaxed);
  if (timed_call == 200000 || timed_call % 2000000 == 0) ReportTimes();
}

void BenchTotals(uint32_t f, uint64_t& calls, uint64_t& original_ticks, uint64_t& native_ticks) {
  calls = original_ticks = native_ticks = 0;
  for (const Timed& t : g_timed[f]) {
    calls += t.calls.load(), original_ticks += t.original.load(), native_ticks += t.native.load();
  }
}

namespace {

// The mode, resolved; kSelect turned into the native or the original one for function `f`.
Mode SlowMode(uint32_t f, uint8_t* base) {
  Mode mode = g_mode;
  if (mode == Mode::kUnresolved) mode = Resolve(base);
  if (mode == Mode::kSelect) mode = g_skipped[f] ? Mode::kOriginal : Mode::kNative;
  return mode;
}

}  // namespace

void RunMixSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, any360::xdk::VectorMultiplyAdd madd,
                any360::xdk::XAudioMixRampForm form) {
  const Attribute attribute(original);
  constexpr uint32_t f = uint32_t(Function::kMixRamp);
  const Mode mode = SlowMode(f, base);
  any360::xdk::VmxRegisters x;
  ToVmx(ctx, x);
  const uint32_t samples = uint32_t(x.gpr[7]);
  const bool groups = any360::xdk::detail::MixRampGroups(samples) != 0;
  ctx.fpscr.enableFlushMode();  // as the function's first vector instruction does: both sides start so
  if (mode == Mode::kNative) {
    if (!MixNative(ctx, x, groups, madd, form)) original(ctx, base);
    return;
  }
  if (mode == Mode::kOriginal || !any360::xdk::XAudioMixRampAccepts(x)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // The buffers are the mixing thread's own.
  Sides s;
  s.f = f;
  s.writes = {any360::xdk::XAudioMixRampWrite(x), {uint32_t(x.gpr[1]) - 8, 8}};
  s.work = samples;
  s.native = [&](PPCContext& c) { MixNative(c, x, groups, madd, form); };
  s.differs = [&](const PPCContext& a, const PPCContext& b) { return FirstDifferentRegister(a, b, groups, form); };
  s.call = fmt::format("r3 {:016X} r4 {:016X} r5 {:08X} r6 {:08X} samples {}", x.gpr[3], x.gpr[4], uint32_t(x.gpr[5]),
                       uint32_t(x.gpr[6]), samples);
  RunSides(mode, s, ctx, base, original);
}

void RunConstantsSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t cursor_offset, bool words) {
  const Attribute attribute(original);
  const uint32_t f = uint32_t(words ? Function::kDirtyWords : Function::kDirtyConstants);
  const Mode mode = SlowMode(f, base);
  const uint32_t device = ctx.r3.u32, source = ctx.r6.u32;
  const uint64_t mask = ctx.r4.u64, index = ctx.r5.u64;
  const auto native = [=](PPCContext& c) {
    uint64_t i = index, cursor = 0;
    if (!(words ? any360::xdk::D3dDirtyWords(g_memory, device, cursor_offset, mask, i, source, cursor)
                : any360::xdk::D3dDirtyConstants(g_memory, device, cursor_offset, mask, i, source, cursor))) {
      return false;
    }
    c.r4.u64 = cursor;
    c.r5.u64 = i;
    return true;
  };
  if (mode == Mode::kNative) {
    if (!native(ctx)) original(ctx, base);
    return;
  }
  any360::xdk::Range buffer;
  if (mode == Mode::kOriginal ||
      !(words ? any360::xdk::D3dDirtyWordsAccepts(g_memory, device, cursor_offset, mask, index, source, buffer)
              : any360::xdk::D3dDirtyConstantsAccepts(g_memory, device, cursor_offset, mask, index, source, buffer))) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // The command buffer is the rendering thread's own until it is kicked.
  Sides s;
  s.f = f;
  s.writes = {buffer, {device + cursor_offset, 4}};
  s.work = uint32_t(std::popcount(mask)) * (words ? 4 : 64);
  s.native = [&](PPCContext& c) { native(c); };
  s.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    if (a.r3.u64 != b.r3.u64) return "r3";
    if (a.r4.u64 != b.r4.u64) return "r4";
    if (a.r5.u64 != b.r5.u64) return "r5";
    return nullptr;
  };
  s.call = fmt::format("device {:08X} mask {:016X} index {:X} constants {:08X} buffer {:08X}", device, mask, index,
                       source, buffer.at);
  RunSides(mode, s, ctx, base, original);
}

void RunSetConstantsSlow(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const Attribute attribute(original);
  constexpr uint32_t f = uint32_t(Function::kSetConstants);
  const Mode mode = SlowMode(f, base);
  const uint64_t device = ctx.r3.u64, first = ctx.r4.u64, dirty = ctx.r7.u64;
  const uint32_t source = ctx.r5.u32, count = ctx.r6.u32, stack_pointer = ctx.r1.u32;
  const auto native = [=](PPCContext&) {
    return any360::xdk::D3dSetShaderConstants(g_memory, device, first, source, count, dirty, stack_pointer);
  };
  if (mode == Mode::kNative) {
    if (!native(ctx)) original(ctx, base);
    return;
  }
  any360::xdk::Range constants;
  if (mode == Mode::kOriginal ||
      !any360::xdk::D3dSetShaderConstantsAccepts(device, first, source, count, stack_pointer, constants)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // The device is the rendering thread's own.
  Sides s;
  s.f = f;
  s.writes = {constants, {uint32_t(device), 8}, {stack_pointer + 48, 8}};
  s.work = count * 16;
  s.native = [&](PPCContext& c) { native(c); };
  s.differs = [](const PPCContext& a, const PPCContext& b) -> const char* { return a.r3.u64 != b.r3.u64 ? "r3" : nullptr; };
  s.call = fmt::format("device {:016X} first {} constants {:08X} count {} dirty {:016X}", device, first, source, count, dirty);
  RunSides(mode, s, ctx, base, original);
}

// The state natives' functions whose r3 is the device.
static bool NamesDevice(Function function) {
  switch (function) {
    case Function::kD3dBlend:
    case Function::kD3dBoolConstants:
    case Function::kD3dIntConstants:
    case Function::kD3dPixelConstants:
    case Function::kD3dRenderState:
    case Function::kD3dField:
    case Function::kD3dSamplerFilter:
    case Function::kD3dSetTexture:
    case Function::kD3dSetStreamSource:
    case Function::kD3dSetVertexDeclaration:
    case Function::kD3dSetShader:
    case Function::kD3dSurfaces:
    case Function::kD3dViewport:
      return true;
    default:
      return false;
  }
}
void RunD3dStateSlow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original, D3dStateNative native,
                     D3dStateWrites writes, bool keeps_r3) {
  if (NamesDevice(function)) d3d::SawDevice(ctx, base, ctx.r3.u32);
  const Attribute attribute(original);
  const uint32_t f = uint32_t(function);
  const Mode mode = SlowMode(f, base);
  if (mode == Mode::kNative) {
    if (!native(g_memory, ctx)) original(ctx, base);
    return;
  }
  std::vector<any360::xdk::Range> written;
  if (mode == Mode::kOriginal || !writes(ctx, written)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // The device is the rendering thread's own.
  Sides s;
  s.f = f;
  s.writes = std::move(written);
  s.work = 0;
  for (const any360::xdk::Range& r : s.writes) s.work += r.size;
  s.native = [native](PPCContext& c) { native(g_memory, c); };
  s.differs = [keeps_r3](const PPCContext& a, const PPCContext& b) -> const char* {
    return keeps_r3 && a.r3.u64 != b.r3.u64 ? "r3" : nullptr;
  };
  s.call = fmt::format("device {:08X} r4 {:X} r5 {:X} r6 {:X} r7 {:X}", ctx.r3.u32, ctx.r4.u64, ctx.r5.u64, ctx.r6.u64,
                       ctx.r7.u64);
  RunSides(mode, s, ctx, base, original);
}

void RunFillSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t floats) {
  const Attribute attribute(original);
  constexpr uint32_t f = uint32_t(Function::kFill);
  const Mode mode = SlowMode(f, base);
  const uint32_t block = ctx.r3.u32;
  const auto native = [=](PPCContext& c) {
    uint32_t bits;
    if (!any360::xdk::XAudioFill(g_memory, block, floats, bits)) return false;
    c.fpscr.disableFlushMode();
    c.f0.f64 = double(std::bit_cast<float>(bits));
    return true;
  };
  if (mode == Mode::kNative) {
    if (!native(ctx)) original(ctx, base);
    return;
  }
  if (mode == Mode::kOriginal || !any360::xdk::XAudioFillAccepts(block, floats)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // The block is the audio thread's own.
  Sides s;
  s.f = f;
  s.writes = {{block, 8 + 4 * floats}};
  s.work = floats * 4;
  s.native = [&](PPCContext& c) { native(c); };
  s.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    if (a.r3.u64 != b.r3.u64) return "r3";
    if (a.f0.u64 != b.f0.u64) return "f0";
    return nullptr;
  };
  s.call = fmt::format("block {:08X} floats {}", block, floats);
  RunSides(mode, s, ctx, base, original);
}

void RunBufferAppendSlow(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const Attribute attribute(original);
  constexpr uint32_t f = uint32_t(Function::kD3dBufferAppend);
  const Mode mode = SlowMode(f, base);
  const uint32_t buffer = ctx.r3.u32, source = ctx.r4.u32, bytes = ctx.r5.u32;
  const auto native = [=](PPCContext& c) {
    uint32_t r3;
    if (!any360::xdk::D3dBufferAppend(g_memory, buffer, source, bytes, r3)) return false;
    c.r3.u64 = r3;
    return true;
  };
  if (mode == Mode::kNative) {
    if (!native(ctx)) original(ctx, base);
    return;
  }
  bool accepted = mode != Mode::kOriginal && any360::xdk::IsPlainMemory(buffer, 20);
  uint32_t destination = 0;
  bool copies = false;
  if (accepted) {
    const auto at = [&](uint32_t o) { return std::byteswap(any360::xdk::detail::Load32(g_memory.Host(buffer + o))); };
    const uint32_t used = at(4), after = used + bytes;
    copies = source && after <= at(8);
    destination = at(0) + used;
    if (copies) {
      accepted = bytes <= kMostChecked && any360::xdk::IsPlainMemory(destination, bytes) &&
                 any360::xdk::IsPlainMemory(source, bytes) &&
                 any360::xdk::detail::Disjoint(destination, bytes, source, bytes) &&
                 any360::xdk::detail::Disjoint(destination, bytes, buffer, 20) &&
                 any360::xdk::detail::Disjoint(source, bytes, buffer, 20);
    }
  }
  if (!accepted) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // The buffer is the recording thread's own.
  Sides s;
  s.f = f;
  s.writes = {{buffer + 4, 16}};
  if (copies && bytes) s.writes.push_back({destination, bytes});
  s.work = copies ? bytes : 0;
  s.native = [&](PPCContext& c) { native(c); };
  s.differs = [](const PPCContext& a, const PPCContext& b) -> const char* { return a.r3.u64 != b.r3.u64 ? "r3" : nullptr; };
  s.call = fmt::format("buffer {:08X} source {:08X} bytes {}", buffer, source, bytes);
  RunSides(mode, s, ctx, base, original);
}

void RunInflateFastSlow(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const Attribute attribute(original);
  constexpr uint32_t f = uint32_t(Function::kInflateFast);
  const Mode mode = SlowMode(f, base);
  const any360::xdk::InflateFastCall call{ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
  // The native side: the replacement, and the function's own code where it stops.
  const auto native = [=](PPCContext& c) {
    uint32_t result = 0;
    if (any360::xdk::IsPlainMemory(c.r1.u32 - 88, 88) &&
        any360::xdk::InflateFast(g_memory, call, result) == any360::xdk::InflateOutcome::kDone) {
      SaveGprLr22(c);
      c.r3.u64 = result;
      return;
    }
    original(c, base);
  };
  if (mode == Mode::kNative) {
    native(ctx);
    return;
  }
  // What either side may write: the window, the state's bit buffer and write pointer, the stream's input fields and
  // message, the register save. A call whose state cannot be read that far is the function's own.
  const uint32_t s = call.s, z = call.z, r1 = ctx.r1.u32;
  const bool readable = any360::xdk::IsPlainMemory(s, 56) && any360::xdk::IsPlainMemory(z, 28) &&
                        any360::xdk::IsPlainMemory(r1 - 88, 88);
  const uint32_t window = readable ? any360::xdk::detail::GuestLoad32(g_memory, s + 40) : 0;
  const uint32_t end = readable ? any360::xdk::detail::GuestLoad32(g_memory, s + 44) : 0;
  const uint32_t avail_in = readable ? any360::xdk::detail::GuestLoad32(g_memory, z + 4) : 0;
  if (mode == Mode::kOriginal || !readable || window >= end || end - window > kMostChecked ||
      !any360::xdk::IsPlainMemory(window, end - window)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  Sides sides;
  sides.f = f;
  sides.writes = {{window, end - window}, {s + 28, 8}, {s + 52, 4}, {z, 12}, {z + 24, 4}, {r1 - 88, 88}};
  sides.work = avail_in;
  sides.native = native;
  sides.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    if (a.r3.u64 != b.r3.u64) return "r3";
    if (a.r12.u32 != b.r12.u32) return "r12";
    return nullptr;
  };
  sides.call = fmt::format("bl {} bd {} tl {:08X} td {:08X} s {:08X} z {:08X} window {:08X}-{:08X} in {}", call.bl,
                           call.bd, call.tl, call.td, s, z, window, end, avail_in);
  RunSides(mode, sides, ctx, base, original);
}

void RunInflateFast123Slow(PPCContext& ctx, uint8_t* base, GuestFunction original,
                           const any360::xdk::InflateFast123Build& build) {
  using any360::xdk::IsPlainMemory;
  using any360::xdk::detail::GuestLoad32;
  constexpr uint32_t f = uint32_t(Function::kInflateFast123);
  const Mode mode = SlowMode(f, base);
  if (mode == Mode::kNative) {
    if (!InflateFast123Call(ctx, build)) original(ctx, base);
    return;
  }
  // What either side may write: the output's room (no more than the input can give: 258 bytes for two bits), the
  // stream's fields and message, the state's mode and bit buffer, the last table entry and the registers below r1.
  const uint32_t z = ctx.r3.u32, r1 = ctx.r1.u32;
  bool readable = IsPlainMemory(z, 56) && IsPlainMemory(r1 - 144, 144);
  const uint32_t state = readable ? GuestLoad32(g_memory, z + 28) : 0;
  const uint32_t avail_in = readable ? GuestLoad32(g_memory, z + 4) : 0;
  const uint32_t next_out = readable ? GuestLoad32(g_memory, z + 12) : 0;
  const uint32_t avail_out = readable ? GuestLoad32(g_memory, z + 16) : 0;
  const uint32_t room = uint32_t(std::min<uint64_t>(avail_out, (uint64_t(avail_in) * 8 + 32) / 2 * 258));
  readable = readable && IsPlainMemory(state, 7108) && room <= kMostChecked && IsPlainMemory(next_out, room);
  if (mode == Mode::kOriginal || !readable) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  Sides sides;
  sides.f = f;
  sides.writes = {{next_out, room}, {z, 20}, {z + 24, 4}, {state, 4}, {state + 56, 8}, {r1 - 144, 144}};
  sides.work = avail_in;
  sides.native = [&](PPCContext& c) {
    if (!InflateFast123Call(c, build)) original(c, base);
  };
  sides.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    return a.r12.u32 != b.r12.u32 ? "r12" : nullptr;
  };
  sides.call = fmt::format("stream {:08X} state {:08X} in {} out {:08X} room {} start {}", z, state, avail_in, next_out,
                           avail_out, ctx.r4.u32);
  RunSides(mode, sides, ctx, base, original);
}

void RunLzmaDecodeSlow(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  using any360::xdk::IsPlainMemory;
  using any360::xdk::detail::GuestLoad32;
  namespace lzma = any360::xdk::lzma;
  const Attribute attribute(original);
  constexpr uint32_t f = uint32_t(Function::kLzmaDecodeReal);
  const Mode mode = SlowMode(f, base);
  if (mode == Mode::kNative) {
    if (!LzmaDecodeRealCall(ctx)) original(ctx, base);
    return;
  }
  // What either side may write: the structure, the probabilities, the dictionary up to the limit, the registers below
  // r1 and r4 above it.
  const uint32_t decoder = ctx.r3.u32, limit = ctx.r4.u32, r1 = ctx.r1.u32;
  uint32_t probs = 0, probs_size = 0, dic = 0, dic_pos = 0;
  bool readable = IsPlainMemory(decoder, lzma::kSize) && IsPlainMemory(r1 - 152, 184);
  if (readable) {
    const uint32_t lc = GuestLoad32(g_memory, decoder + lzma::kLc), lp = GuestLoad32(g_memory, decoder + lzma::kLp);
    probs = GuestLoad32(g_memory, decoder + lzma::kProbs), dic = GuestLoad32(g_memory, decoder + lzma::kDic);
    dic_pos = GuestLoad32(g_memory, decoder + lzma::kDicPos);
    readable = lc <= 8 && lp <= 4 && dic_pos < limit && limit - dic_pos <= kMostChecked;
    if (readable) probs_size = 2 * lzma::Probs(lc, lp);
    readable = readable && probs_size <= kMostChecked && IsPlainMemory(probs, probs_size) &&
               IsPlainMemory(dic + dic_pos, limit - dic_pos);
  }
  if (mode == Mode::kOriginal || !readable) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  Sides sides;
  sides.f = f;
  sides.writes = {{decoder, lzma::kSize}, {probs, probs_size}, {dic + dic_pos, limit - dic_pos}, {r1 - 152, 152}, {r1 + 28, 4}};
  sides.work = limit - dic_pos;
  sides.native = [&](PPCContext& c) {
    if (!LzmaDecodeRealCall(c)) original(c, base);
  };
  sides.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    return a.r3.u64 != b.r3.u64 ? "r3" : a.r12.u32 != b.r12.u32 ? "r12" : nullptr;
  };
  sides.call = fmt::format("decoder {:08X} limit {} position {}", decoder, limit, dic_pos);
  RunSides(mode, sides, ctx, base, original);
}

void RunPngFilterRowSlow(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const Attribute attribute(original);
  constexpr uint32_t f = uint32_t(Function::kPngFilterRow);
  const Mode mode = SlowMode(f, base);
  const uint32_t info = ctx.r4.u32, row = ctx.r5.u32, prev = ctx.r6.u32, filter = ctx.r7.u32, r1 = ctx.r1.u32;
  const auto native = [=](PPCContext& c) {
    if (any360::xdk::IsPlainMemory(r1 - 112, 112) && any360::xdk::PngReadFilterRow(g_memory, info, row, prev, filter)) {
      SaveGprLr(c, 29);
      any360::xdk::detail::GuestStore32(g_memory, r1 - 112, r1);
      return;
    }
    original(c, base);
  };
  if (mode == Mode::kNative) {
    native(ctx);
    return;
  }
  // What either side may write: the row (and row[0] on a bad filter), the frame below r1.
  const uint32_t rowbytes = any360::xdk::IsPlainMemory(info, 12) ? any360::xdk::detail::GuestLoad32(g_memory, info + 4) : 0;
  if (mode == Mode::kOriginal || !any360::xdk::IsPlainMemory(info, 12) || rowbytes > kMostChecked ||
      !any360::xdk::IsPlainMemory(row, std::max<uint32_t>(rowbytes, 1)) || !any360::xdk::IsPlainMemory(r1 - 112, 112)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  Sides sides;
  sides.f = f;
  sides.writes = {{row, std::max<uint32_t>(rowbytes, 1)}, {r1 - 112, 112}};
  sides.work = rowbytes;
  sides.native = native;
  sides.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    if (a.r12.u32 != b.r12.u32) return "r12";
    return nullptr;
  };
  sides.call = fmt::format("filter {} row {:08X} prev {:08X} rowbytes {} depth {}", filter, row, prev, rowbytes,
                           any360::xdk::IsPlainMemory(info, 12) ? *g_memory.Host(info + 11) : 0);
  RunSides(mode, sides, ctx, base, original);
}

// The parse entries end in one another (atoi in strtol, strtol in its core), each bound: only the outermost of a
// thread's nested calls runs both sides, the inner ones their own code.
thread_local bool g_in_crt_parse = false;

namespace {
template <bool (*Step)(PPCContext&)>
void CrtStep(PPCContext& c, uint8_t* base, GuestFunction original, const void*) {
  if (!Step(c)) original(c, base);
}
template <bool (*Step)(PPCContext&, uint8_t*)>
void CrtStepBase(PPCContext& c, uint8_t* base, GuestFunction original, const void*) {
  if (!Step(c, base)) original(c, base);
}
template <class Build, bool (*Step)(PPCContext&, uint8_t*, const Build&)>
void CrtStepWithBase(PPCContext& c, uint8_t* base, GuestFunction original, const void* build) {
  if (!Step(c, base, *static_cast<const Build*>(build))) original(c, base);
}
template <class Build, bool (*Step)(PPCContext&, const Build&)>
void CrtStepWith(PPCContext& c, uint8_t* base, GuestFunction original, const void* build) {
  if (!Step(c, *static_cast<const Build*>(build))) original(c, base);
}
// Each function's step called as the title calls the function, its own code when the step declines.
using CrtCall = void (*)(PPCContext&, uint8_t*, GuestFunction, const void*);
CrtCall CrtDirect(Function function) {
  switch (function) {
    case Function::kFloor: return CrtStep<crt::Floor>;
    case Function::kCeil: return CrtStep<crt::Ceil>;
    case Function::kUint64ToDouble: return CrtStepBase<crt::Uint64ToDouble>;
    case Function::kMemcpyS: return CrtStep<crt::MemcpyS>;
    case Function::kMemmoveS: return CrtStep<crt::MemmoveS>;
    case Function::kWcsicmp: return CrtStep<crt::Wcsicmp>;
    case Function::kCtype: return CrtStepWithBase<any360::xdk::CrtCtypeBuild, crt::Ctype>;
    case Function::kStrlenWords: return CrtStep<crt::StrlenWords>;
    case Function::kWcschr: return CrtStep<crt::Wcschr>;
    case Function::kWcsstr: return CrtStep<crt::Wcsstr>;
    case Function::kAsinAcos: return CrtStepWith<any360::xdk::CrtAsinBuild, crt::AsinAcos>;
    case Function::kExp: return CrtStepWith<any360::xdk::CrtExpBuild, crt::Exp>;
    default: return CrtStepWith<CrtParseBuild, crt::Parse>;
  }
}
}  // namespace

void RunCrtSlow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original, const void* build) {
  const Attribute attribute(original);
  const uint32_t f = uint32_t(function);
  Mode mode = SlowMode(f, base);
  const bool checked = function == Function::kWcsicmp || function == Function::kCtype ||
                       function == Function::kStrtol;
  if (mode == Mode::kOriginal || (mode == Mode::kNative && !g_unchecked && !checked)) {
    original(ctx, base);
    return;
  }
  const CrtCall step = CrtDirect(function);
  if (mode == Mode::kNative) {
    step(ctx, base, original, build);
    return;
  }
  const bool parse = function == Function::kStrtol || function == Function::kStrtoi64;
  if (parse && g_in_crt_parse) {
    original(ctx, base);
    return;
  }
  const uint32_t r1 = ctx.r1.u32;
  if (!crt::Takes(function, ctx, build)) {
    original(ctx, base);
    g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  Sides sides;
  sides.f = f;
  sides.work = 1;
  const auto add = [&](uint32_t at, uint32_t size) {
    if (size) sides.writes.push_back({at, size});
  };
  switch (function) {
    case Function::kUint64ToDouble: add(r1 - 8, 8); break;
    case Function::kExp: add(r1 - 16, 8); break;
    case Function::kWcsicmp: add(r1 - 96, 96); break;
    case Function::kMemcpyS:
      add(r1 - 120, 120);
      add(ctx.r3.u32, ctx.r6.u32);
      sides.work = ctx.r6.u32;
      break;
    case Function::kMemmoveS:
      add(r1 - 104, 104);
      add(ctx.r3.u32, ctx.r6.u32);
      sides.work = ctx.r6.u32;
      break;
    case Function::kStrtol:
    case Function::kStrtoi64: {
      const auto& b = *static_cast<const CrtParseBuild*>(build);
      add(r1 - 160, 160);
      if (const uint32_t end = crt::ParseArgument(ctx, b.end_register, 0)) add(end, 4);
      break;
    }
    default: break;
  }
  if (sides.work > kMostChecked) {
    original(ctx, base);
    g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  sides.direct = step;
  sides.build = build;
  sides.native = [step, original, base, build](PPCContext& c) { step(c, base, original, build); };
  sides.differs = [function](const PPCContext& a, const PPCContext& b) -> const char* {
    switch (function) {
      case Function::kFloor:
      case Function::kCeil:
      case Function::kAsinAcos:
      case Function::kExp: return a.f1.u64 != b.f1.u64 ? "f1" : nullptr;
      case Function::kUint64ToDouble:
        if (a.f1.u64 != b.f1.u64) return "f1";
        if (a.r3.u64 != b.r3.u64) return "r3";
        return a.r5.u64 != b.r5.u64 ? "r5" : nullptr;
      case Function::kCtype: return a.r3.u64 != b.r3.u64 ? "r3" : nullptr;
      default:
        if (a.r3.u64 != b.r3.u64) return "r3";
        return a.r12.u32 != b.r12.u32 ? "r12" : nullptr;
    }
  };
  sides.call = fmt::format("r3 {:016X} r4 {:08X} r5 {:08X} r6 {:08X} f1 {:016X}", ctx.r3.u64, ctx.r4.u32, ctx.r5.u32,
                           ctx.r6.u32, ctx.f1.u64);
  if (parse) g_in_crt_parse = true;
  RunSides(mode, sides, ctx, base, original);
  if (parse) g_in_crt_parse = false;
}

void RunCrtMathSlow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original,
                    const any360::xdk::CrtTrigBuild& trig, const any360::xdk::CrtAsinBuild& asin) {
  const Attribute attribute(original);
  const uint32_t f = uint32_t(function);
  const Mode mode = SlowMode(f, base);
  const uint32_t r1 = ctx.r1.u32;
  const uint32_t below = function == Function::kSin ? trig.sin_quadrant : 16;  // the bytes under r1 it stores in
  const auto native = [=](PPCContext& c) {
    double result = 0;
    const any360::xdk::CrtTrigSaved saved{c.f30.u64, c.f31.u64};
    const bool taken = function == Function::kSin   ? any360::xdk::CrtSin(g_memory, trig, r1, c.f1.f64, result, &saved)
                       : function == Function::kCos ? any360::xdk::CrtCos(g_memory, trig, r1, c.f1.f64, result, &saved)
                                                    : any360::xdk::CrtAsin(g_memory, asin, c.f1.f64, result);
    if (taken) {
      c.f1.f64 = result;
      return;
    }
    original(c, base);
  };
  if (mode == Mode::kNative) {
    native(ctx);
    return;
  }
  if (mode == Mode::kOriginal || !any360::xdk::IsPlainMemory(r1 - below, below)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // What either side may write: the words below r1 (asin none); what it leaves: f1.
  Sides sides;
  sides.f = f;
  sides.writes = {{r1 - below, below}};
  sides.work = 1;
  sides.native = native;
  sides.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    return a.f1.u64 != b.f1.u64 ? "f1" : nullptr;
  };
  sides.call = fmt::format("f1 {:016X} ({})", ctx.f1.u64, ctx.f1.f64);
  RunSides(mode, sides, ctx, base, original);
}

void XAudioI3dl2Reverb(PPCContext& ctx, uint8_t* base, GuestFunction original, any360::xdk::XAudioI3dl2Build build,
                       any360::xdk::VectorMultiplyAdd madd) {
  const auto native = [&](PPCContext& c, const any360::xdk::XAudioI3dl2Plan* known) {
    any360::xdk::XAudioI3dl2Plan plan;
    if (known) plan = *known;
    if (known || any360::xdk::XAudioI3dl2Planned(g_memory, c.r1.u32, c.r3.u32, c.r4.u32, c.r5.u32, plan, build, madd)) {
      uint32_t csr = c.fpscr.csr;
      any360::xdk::XAudioI3dl2Reverb(g_memory, c.r1.u32, c.r3.u32, plan, csr);
      c.fpscr.csr = csr;
      return true;
    }
    original(c, base);
    return false;
  };
  if (g_mode == Mode::kNative) [[likely]] {
    native(ctx, nullptr);
    return;
  }
  const Attribute attribute(original);
  // Called by a verified I3DL2 process: what it hands over seen, then the frame as it runs here.
  if (I3dl2Handoff* const handoff = I3dl2HandoffEnter(ctx)) {
    XAudioI3dl2Reverb(ctx, base, original, build, madd);
    I3dl2HandoffLeave(handoff, ctx);
    return;
  }
  const uint32_t f = uint32_t(Function::kXAudioI3dl2Reverb);
  const Mode mode = SlowMode(f, base);
  any360::xdk::XAudioI3dl2Plan plan;
  if (mode == Mode::kNative) {
    native(ctx, nullptr);
    return;
  }
  if (mode == Mode::kOriginal ||
      !any360::xdk::XAudioI3dl2Planned(g_memory, ctx.r1.u32, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, plan, build, madd)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // What either side leaves for its caller: the state, the four outputs, the caller's word; registers: the flush
  // mode (the nonvolatile ones come back as they were).
  Sides sides;
  sides.f = f;
  sides.writes.assign(std::begin(plan.writes), std::end(plan.writes));
  sides.work = 1;
  sides.native = [native, plan](PPCContext& c) { native(c, &plan); };
  sides.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    return (a.fpscr.csr ^ b.fpscr.csr) & any360::xdk::kXAudioI3dl2FlushMask ? "flush mode" : nullptr;
  };
  sides.call = fmt::format("state {:08X}, inputs {:08X} {:08X}", ctx.r3.u32, plan.inputs[0], plan.inputs[1]);
  RunSides(mode, sides, ctx, base, original);
}

void XAudioReverb(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const auto native = [&](PPCContext& c, const any360::xdk::XAudioReverbPlan* known) {
    any360::xdk::XAudioReverbPlan plan;
    if (known || any360::xdk::XAudioReverbPlanned(g_memory, c.r1.u32, c.r3.u32, c.r4.u32, c.r5.u32, plan)) {
      uint32_t csr = c.fpscr.csr;
      any360::xdk::XAudioReverb(g_memory, c.r1.u32, c.r3.u32, c.r4.u32, c.r5.u32, csr);
      c.fpscr.csr = csr;
      return true;
    }
    original(c, base);
    return false;
  };
  if (g_mode == Mode::kNative) [[likely]] {
    native(ctx, nullptr);
    return;
  }
  const Attribute attribute(original);
  // Called by a verified I3DL2 process: what it hands over seen, then the frame as it runs here.
  if (I3dl2Handoff* const handoff = I3dl2HandoffEnter(ctx)) {
    XAudioReverb(ctx, base, original);
    I3dl2HandoffLeave(handoff, ctx);
    return;
  }
  const uint32_t f = uint32_t(Function::kXAudioReverb);
  const Mode mode = SlowMode(f, base);
  any360::xdk::XAudioReverbPlan plan;
  if (mode == Mode::kNative) {
    native(ctx, nullptr);
    return;
  }
  if (mode == Mode::kOriginal ||
      !any360::xdk::XAudioReverbPlanned(g_memory, ctx.r1.u32, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, plan)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // What either side leaves for its caller: the state, the four outputs, the caller's word; registers: the flush
  // mode (the nonvolatile ones come back as they were).
  Sides sides;
  sides.f = f;
  sides.writes.assign(std::begin(plan.writes), std::end(plan.writes));
  sides.work = 1;
  sides.native = [native, plan](PPCContext& c) { native(c, &plan); };
  sides.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    return (a.fpscr.csr ^ b.fpscr.csr) & any360::xdk::kXAudioI3dl2FlushMask ? "flush mode" : nullptr;
  };
  sides.call = fmt::format("state {:08X}, inputs {:08X} {:08X}", ctx.r3.u32, plan.inputs[0], plan.inputs[1]);
  RunSides(mode, sides, ctx, base, original);
}

void RunXAudioMixSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t lock, uint32_t fill_step,
                      const XAudioMixImports& imports, any360::xdk::VectorMultiplyAdd madd) {
  const Attribute attribute(original);
  const uint32_t f = uint32_t(Function::kXAudioMix);
  const Mode mode = SlowMode(f, base);
  const auto native = [=, &imports](PPCContext& c) {
    if (!XAudioMixNative(c, base, lock, fill_step, imports, madd)) original(c, base);
  };
  if (mode == Mode::kNative) {
    native(ctx);
    return;
  }
  any360::xdk::XAudioMixPlan plan;
  if (mode == Mode::kOriginal ||
      !any360::xdk::XAudioMixPlanned(g_memory, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, lock, VectorStepIs16(fill_step),
                                     plan, madd)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // What either side leaves for its caller: the destination's samples, the matrix's gains, the destination's channel
  // count, the lock's words; r3 and the flush mode. The stack frame is each side's own.
  Sides sides;
  sides.f = f;
  sides.writes.assign(std::begin(plan.writes), std::end(plan.writes));
  sides.work = plan.entries ? plan.entries : plan.destination_channels;
  sides.native = native;
  sides.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    if (a.r3.u32 != b.r3.u32) return "r3";
    return (a.fpscr.csr ^ b.fpscr.csr) & 0x8040u ? "flush mode" : nullptr;
  };
  sides.call = fmt::format("mix {:08X} (mode {}, {} entries), voices {:08X} {:08X}, {} -> {} channels", ctx.r3.u32,
                           plan.mode, plan.entries, ctx.r4.u32, ctx.r5.u32, plan.source_channels,
                           plan.destination_channels);
  // The lock held around both sides: each side takes it again as its owner, and no other thread changes the matrix,
  // the samples or the lock's words while they are put back between the sides.
  PPCContext held = ctx;
  held.r1.u64 = uint32_t(ctx.r1.u32 - any360::xdk::kXAudioMixFrame);
  XAudioMixKernel kernel{&held, base, &imports};
  any360::xdk::XAudioMixLock(g_memory, lock, ctx.r13.u32, kernel);
  RunSides(mode, sides, ctx, base, original);
  any360::xdk::XAudioMixUnlock(g_memory, lock, ctx.r13.u32, kernel);
}

void XmaRegisterStore(uint32_t address, uint32_t value) {
  rex::runtime::MMIOHandler::global_handler()->CheckStore(address, value);
}

namespace {
using XmaStores = std::vector<std::pair<uint32_t, uint32_t>>;

// The XMA register writes of a side that must not reach the decoder: kept, in order, not written.
struct XmaRegisterLog {
  XmaStores stores;
  void Store32(uint32_t address, uint32_t value) { stores.emplace_back(address, value); }
};

// The XMA registers' range in the runtime's MMIO handler, its write callback wrapped: on a thread whose verify armed
// t_xma_kept, the title's register writes are kept there instead of reaching the decoder.
thread_local XmaStores* t_xma_kept = nullptr;
std::atomic<rex::runtime::MMIOWriteCallback> g_xma_write{nullptr};
void XmaWriteKept(void* ppc_context, void* callback_context, uint32_t address, uint32_t value) {
  if (XmaStores* kept = t_xma_kept) {
    kept->emplace_back(address, value);
    return;
  }
  g_xma_write.load(std::memory_order_acquire)(ppc_context, callback_context, address, value);
}
// The decoder's range with the callback above: null when the runtime has no handler or no range there.
rex::runtime::MMIORange* XmaRangeKept() {
  static std::mutex mutex;
  static rex::runtime::MMIORange* range = nullptr;
  std::lock_guard lock(mutex);
  rex::runtime::MMIOHandler* const mmio = rex::runtime::MMIOHandler::global_handler();
  rex::runtime::MMIORange* const now = mmio ? mmio->LookupRange(any360::xdk::kXAudioXmaKickRegister) : nullptr;
  if (now && now != range) {
    // A handler made since (a test's second): its callback wrapped once more.
    if (now->write != &XmaWriteKept) {
      g_xma_write.store(now->write, std::memory_order_release);
      std::atomic_ref<rex::runtime::MMIOWriteCallback>(now->write).store(&XmaWriteKept, std::memory_order_release);
    }
    range = now;
  }
  return now;
}

// The title's own code run by the sides with its register writes kept (RunSides calls a GuestFunction).
thread_local GuestFunction t_xma_original = nullptr;
thread_local XmaStores t_xma_own;
void XmaOriginalKept(PPCContext& ctx, uint8_t* base) {
  t_xma_own.clear();
  t_xma_kept = &t_xma_own;
  t_xma_original(ctx, base);
  t_xma_kept = nullptr;
}
}  // namespace

void RunXmaSubmitSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, any360::xdk::XAudioXmaSubmitStack stack) {
  const Attribute attribute(original);
  const uint32_t f = uint32_t(Function::kXAudioXmaSubmit);
  const Mode mode = SlowMode(f, base);
  const auto native = [=](PPCContext& c) {
    XmaRegisterStores stores;
    if (any360::xdk::XAudioXmaSubmit(g_memory, c.r3.u32, c.r1.u32, stack, stores)) {
      c.r3.u64 = 0;
      return;
    }
    original(c, base);
  };
  if (mode == Mode::kNative || mode == Mode::kBench) {
    native(ctx);
    return;
  }
  if (mode == Mode::kOriginal) {
    original(ctx, base);
    return;
  }
  // Verify: both sides with their register writes kept, their bytes, r3 and register writes (address, value, order)
  // compared; then the title's result stands and its writes reach the decoder, once.
  const uint32_t list = ctx.r3.u32, r1 = ctx.r1.u32;
  rex::runtime::MMIORange* const range = XmaRangeKept();
  if (!range || !any360::xdk::XAudioXmaSubmitAccepts(g_memory, list, r1, stack)) {
    if (!range) {
      static std::atomic<bool> told{false};
      if (!told.exchange(true)) {
        REXLOG_WARN("Any360 xdk: XAudio XMA submit: no XMA register range in the runtime's MMIO handler: its own code");
      }
    }
    original(ctx, base);
    g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  Sides sides;
  sides.f = f;
  sides.writes.push_back({list, 12});
  const uint32_t count = any360::xdk::detail::LoadBE32(g_memory, list), entries = any360::xdk::detail::LoadBE32(g_memory, list + 8);
  if (any360::xdk::detail::LoadBE32(g_memory, list + 4) & any360::xdk::kXAudioXmaSubmitCopy) {
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t context =
          any360::xdk::detail::LoadBE32(g_memory, entries + any360::xdk::kXAudioXmaSubmitEntry * i + 64) & ~0xFu;
      sides.writes.push_back({context, 48});
    }
  }
  any360::xdk::Range slots[2];
  const uint32_t n = any360::xdk::detail::XAudioXmaStackSlots(stack, r1, slots);
  for (uint32_t s = 0; s < n; ++s) sides.writes.push_back(slots[s]);
  sides.work = count;
  auto mine = std::make_shared<XmaStores>();
  sides.native = [=](PPCContext& c) {
    XmaRegisterLog log;
    if (any360::xdk::XAudioXmaSubmit(g_memory, c.r3.u32, c.r1.u32, stack, log)) c.r3.u64 = 0;
    *mine = std::move(log.stores);
  };
  sides.differs = [mine](const PPCContext& a, const PPCContext& b) -> const char* {
    if (a.r3.u32 != b.r3.u32) return "r3";
    return *mine != t_xma_own ? "XMA register writes" : nullptr;
  };
  sides.call = fmt::format("list {:08X}, {} entries", list, count);
  t_xma_original = original;
  RunSides(mode, sides, ctx, base, &XmaOriginalKept);
  t_xma_original = nullptr;
  // The title's writes, as its code made them, now that its bytes stand.
  const rex::runtime::MMIOWriteCallback write = g_xma_write.load(std::memory_order_acquire);
  XmaStores own;
  own.swap(t_xma_own);
  for (const auto& [address, value] : own) write(nullptr, range->callback_context, address, value);
}

// What the I3DL2 process hands to the reverb's frame, seen at the frame's entry: the registers, the flush mode, the
// lock's words and the effect's bytes then; and the r3 the frame leaves.
struct I3dl2Handoff {
  uint32_t lock = 0, effect = 0;
  bool seen = false;
  uint64_t r1 = 0, r3 = 0, r4 = 0, r5 = 0, r6 = 0, r3_after = 0;
  uint32_t flush = 0;
  uint8_t words[any360::xdk::XAudioMixLockLayout::kSize] = {};
  uint8_t object[any360::xdk::XAudioI3dl2ProcessLayout::kSize] = {};
  void Enter(const PPCContext& c) {
    seen = true;
    r1 = c.r1.u32, r3 = c.r3.u32, r4 = c.r4.u32, r5 = c.r5.u32, r6 = c.r6.u32;
    flush = c.fpscr.csr & any360::xdk::kXAudioI3dl2FlushMask;
    std::memcpy(words, g_memory.Host(lock), sizeof(words));
    std::memcpy(object, g_memory.Host(effect), sizeof(object));
  }
  // The first field that differs from `o`'s, or null.
  const char* Differs(const I3dl2Handoff& o) const {
    if (r3 != o.r3) return "the state given to the reverb (r3)";
    if (r4 != o.r4 || r5 != o.r5) return "the input or output given to the reverb (r4, r5)";
    if (r6 != o.r6) return "the samples given to the reverb (r6)";
    if (r1 != o.r1) return "the reverb's stack (r1)";
    if (flush != o.flush) return "the flush mode given to the reverb";
    if (std::memcmp(words, o.words, sizeof(words))) return "the lock's words";
    if (std::memcmp(object, o.object, sizeof(object))) return "the effect's bytes";
    return nullptr;
  }
};
namespace {
thread_local I3dl2Handoff* t_i3dl2_handoff = nullptr;

// A call of function `f` verified outside RunSides: counted as RunSides counts its calls, `differs` the first thing
// different (null: the same).
void NoteVerified(uint32_t f, const char* differs, const std::string& call) {
  g_verified_by[f].fetch_add(1, std::memory_order_relaxed);
  const uint64_t verified = g_verified.fetch_add(1, std::memory_order_relaxed) + 1;
  if (verified == 1000 || verified % 1000000 == 0) {
    REXLOG_INFO("Any360 xdk: {} calls verified against the functions' own code ({}), {} different; left to its own "
                "code: {}; different at first and the same when run again: {}",
                verified, CountsByFunction(g_verified_by), g_different.load(), CountsByFunction(g_declined_by),
                CountsByFunction(g_settled));
    ReportBound(false);
  }
  if (differs && g_different.fetch_add(1, std::memory_order_relaxed) < 20) {
    REXLOG_ERROR("Any360 xdk: {} differs from the function's own code: {}: {}", kNames[f], call, differs);
  }
}
}  // namespace

I3dl2Handoff* I3dl2HandoffEnter(const PPCContext& ctx) {
  I3dl2Handoff* const handoff = t_i3dl2_handoff;
  if (!handoff) [[likely]] return nullptr;
  t_i3dl2_handoff = nullptr;
  handoff->Enter(ctx);
  return handoff;
}

void I3dl2HandoffLeave(I3dl2Handoff* handoff, const PPCContext& ctx) { handoff->r3_after = ctx.r3.u64; }

void RunI3dl2ProcessSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t lock, GuestFunction reverb) {
  const Attribute attribute(original);
  RunI3dl2ProcessWithImportsSlow(ctx, base, original, lock, reverb, kXAudioImports);
}

void RunI3dl2ProcessWithImportsSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t lock,
                                    GuestFunction reverb, const XAudioMixImports& imports) {
  const Attribute attribute(original);
  const uint32_t f = uint32_t(Function::kXAudioI3dl2Process);
  const Mode mode = SlowMode(f, base);
  if (mode == Mode::kNative) {
    if (!XAudioI3dl2ProcessNative(ctx, base, lock, reverb)) original(ctx, base);
    return;
  }
  if (mode == Mode::kBench) {
    // The reverb's frame it calls is timed by its own binding; the process around it is four kernel calls.
    original(ctx, base);
    return;
  }
  const uint32_t effect = ctx.r3.u32;
  using L = any360::xdk::XAudioI3dl2ProcessLayout;
  const any360::xdk::Range object{effect, L::kSize}, words{lock, any360::xdk::XAudioMixLockLayout::kSize};
  if (mode == Mode::kOriginal || !any360::xdk::detail::PlainRange(object) || !any360::xdk::detail::PlainRange(words) ||
      any360::xdk::detail::Overlap(object, words) ||
      !any360::xdk::IsPlainMemory(any360::xdk::detail::LoadBE32(g_memory, effect) + 4, 4) ||
      any360::xdk::detail::XAudioI3dl2Pending(g_memory, effect)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // Verify. The lock held around both sides (each takes it again as its owner): no other thread sets a change or
  // takes the lock between them. The native's side runs up to the reverb's frame and gives what it would hand to it;
  // the title's side runs whole, its call of the frame seen at the frame's entry (I3dl2ReverbHandoff, in the reverb's
  // binding): the frame runs once, the title's, and its state moves on once.
  PPCContext held = ctx;
  held.r1.u64 = uint32_t(ctx.r1.u32 - any360::xdk::kXAudioI3dl2ProcessFrame);
  XAudioMixKernel held_kernel{&held, base, &imports};
  any360::xdk::XAudioMixLock(g_memory, lock, ctx.r13.u32, held_kernel);

  uint8_t words_before[sizeof(I3dl2Handoff::words)];
  std::memcpy(words_before, g_memory.Host(lock), sizeof(words_before));
  const uint32_t entry_csr = ctx.fpscr.csr;

  I3dl2Handoff mine;
  mine.lock = lock, mine.effect = effect;
  PPCContext c = ctx;
  c.r1.u64 = uint32_t(ctx.r1.u32 - any360::xdk::kXAudioI3dl2ProcessFrame);
  XAudioMixKernel kernel{&c, base, &imports};
  uint32_t state = 0;
  const bool taken = any360::xdk::XAudioI3dl2ProcessLocked(g_memory, effect, lock, ctx.r13.u32, kernel, state);
  if (taken) {
    c.r3.u64 = state, c.r4.u64 = ctx.r4.u32, c.r5.u64 = ctx.r5.u32, c.r6.u64 = any360::xdk::kXAudioI3dl2ProcessSamples;
    c.fpscr.csr = entry_csr;
    mine.Enter(c);
  }
  std::memcpy(g_memory.Host(lock), words_before, sizeof(words_before));

  I3dl2Handoff own;
  own.lock = lock, own.effect = effect;
  PPCContext reference = ctx;
  _mm_setcsr(entry_csr);
  t_i3dl2_handoff = &own;
  original(reference, base);
  t_i3dl2_handoff = nullptr;
  any360::xdk::XAudioMixUnlock(g_memory, lock, ctx.r13.u32, held_kernel);

  if (!own.seen || !taken) {
    // The title's code did not call the frame through a binding that sees it (the reverb not bound, or a module's),
    // or the native declined (a change set meanwhile): its own code ran, nothing to compare.
    static std::atomic<bool> told{false};
    if (!own.seen && !told.exchange(true)) {
      REXLOG_WARN("Any360 xdk: XAudio I3DL2 process: the reverb's frame is not bound (ANY360_XDK_BIND_XAUDIO_I3DL2): "
                  "its call is not seen, the process left to its own code");
    }
    g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    ctx = reference;
    _mm_setcsr(ctx.fpscr.csr);
    return;
  }
  const char* differs = mine.Differs(own);
  if (!differs && reference.r3.u64 != own.r3_after) differs = "r3 (the reverb's result)";
  if (!differs && reference.r1.u64 != ctx.r1.u64) differs = "r1";
  NoteVerified(f, differs, fmt::format("effect {:08X}, state {:08X}", effect, own.r3));
  ctx = reference;
  _mm_setcsr(ctx.fpscr.csr);
}

void RunCrtMath2Slow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original,
                     const any360::xdk::CrtAtan2Build& atan2, const any360::xdk::CrtPowBuild& pow) {
  const Attribute attribute(original);
  const uint32_t f = uint32_t(function);
  const Mode mode = SlowMode(f, base);
  const uint32_t r1 = ctx.r1.u32;
  const auto native = [=](PPCContext& c) {
    double result = 0;
    const bool taken = function == Function::kAtan2
                           ? any360::xdk::CrtAtan2(g_memory, atan2, r1, c.f1.f64, c.f2.f64, result)
                           : any360::xdk::CrtPow(g_memory, pow, r1, c.f1.f64, c.f2.f64, result);
    if (taken) {
      c.f1.f64 = result;
      return;
    }
    original(c, base);
  };
  if (mode == Mode::kNative) {
    native(ctx);
    return;
  }
  if (mode == Mode::kOriginal || !any360::xdk::IsPlainMemory(r1 + 16, 16)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // What either side may write: the caller's two parameter words; what it leaves: f1.
  Sides sides;
  sides.f = f;
  sides.writes = {{r1 + 16, 16}};
  sides.work = 1;
  sides.native = native;
  sides.differs = [](const PPCContext& a, const PPCContext& b) -> const char* {
    return a.f1.u64 != b.f1.u64 ? "f1" : nullptr;
  };
  sides.call = fmt::format("f1 {:016X} ({}), f2 {:016X} ({})", ctx.f1.u64, ctx.f1.f64, ctx.f2.u64, ctx.f2.f64);
  RunSides(mode, sides, ctx, base, original);
}

namespace {

constexpr uint32_t kXMemFailed = 0x80004005u;

uint32_t GuestWord(uint32_t address) {
  uint32_t v;
  std::memcpy(&v, g_memory.Host(address), 4);
  return std::byteswap(v);
}
void PutGuestWord(uint32_t address, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(g_memory.Host(address), &v, 4);
}

}  // namespace

void RunClockSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, bool rereads_zero) {
  const Attribute attribute(original);
  constexpr uint32_t f = uint32_t(Function::kQueryPerformanceCounter);
  const Mode mode = SlowMode(f, base);
  const uint32_t counter = ctx.r3.u32;
  const auto native = [&](uint64_t& r3) {
    return any360::xdk::XapiQueryPerformanceCounter(g_memory, counter, rereads_zero, r3,
                                                    [] { return rex::chrono::Clock::QueryGuestTickCount(); });
  };
  if (mode == Mode::kNative) {
    if (!g_unchecked || !native(ctx.r3.u64)) original(ctx, base);
    return;
  }
  if (mode == Mode::kOriginal || !any360::xdk::IsPlainMemory(counter, 8)) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint64_t a = Ticks();
  original(ctx, base);
  const uint64_t b = Ticks();
  const uint64_t own = uint64_t(GuestWord(counter)) << 32 | GuestWord(counter + 4);
  uint64_t r3 = 0;
  const uint64_t c = Ticks();
  native(r3);
  const uint64_t d = Ticks();
  if (mode == Mode::kBench) {
    Timed& timed = g_timed[f][0];
    timed.calls.fetch_add(1, std::memory_order_relaxed);
    timed.original.fetch_add(b - a, std::memory_order_relaxed);
    timed.native.fetch_add(d - c, std::memory_order_relaxed);
    const uint64_t timed_call = g_timed_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (timed_call == 200000 || timed_call % 2000000 == 0) ReportTimes();
    return;
  }
  const uint64_t ours = uint64_t(GuestWord(counter)) << 32 | GuestWord(counter + 4);
  const char* const differs = r3 != ctx.r3.u64 ? "r3" : ours < own ? "the count went back" : nullptr;
  NoteVerified(f, differs,
               differs ? fmt::format("counter at {:08X}: own {:016X} r3 {:X}, native {:016X} r3 {:X}", counter, own,
                                     ctx.r3.u64, ours, r3)
                       : std::string());
}

void RunQsortSlow(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const Attribute attribute(original);
  constexpr uint32_t f = uint32_t(Function::kQsort);
  constexpr uint32_t kMostBytes = 16u << 20;  // the largest array copied for the comparison
  const Mode mode = SlowMode(f, base);
  if (mode == Mode::kNative) {
    if (!g_unchecked || !Qsort(ctx, base)) original(ctx, base);
    return;
  }
  const uint32_t array = ctx.r3.u32, count = ctx.r4.u32, width = ctx.r5.u32, compare = ctx.r6.u32;
  if (mode == Mode::kOriginal || !QsortAccepts(ctx) || uint64_t(count) * width > kMostBytes) {
    original(ctx, base);
    if (mode != Mode::kOriginal) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint32_t size = count * width;
  uint8_t* const at = g_memory.Host(array);
  const std::vector<uint8_t> given(at, at + size);
  const uint64_t r3 = ctx.r3.u64, r4 = ctx.r4.u64, r5 = ctx.r5.u64, r6 = ctx.r6.u64;
  const uint64_t a = Ticks();
  original(ctx, base);
  const uint64_t b = Ticks();
  const std::vector<uint8_t> own(at, at + size);
  std::memcpy(at, given.data(), size);
  ctx.r3.u64 = r3, ctx.r4.u64 = r4, ctx.r5.u64 = r5, ctx.r6.u64 = r6;
  const uint64_t c = Ticks();
  Qsort(ctx, base);
  const uint64_t d = Ticks();
  if (mode == Mode::kBench) {
    Timed& timed = g_timed[f][0];
    timed.calls.fetch_add(1, std::memory_order_relaxed);
    timed.original.fetch_add(b - a, std::memory_order_relaxed);
    timed.native.fetch_add(d - c, std::memory_order_relaxed);
    const uint64_t timed_call = g_timed_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (timed_call == 200000 || timed_call % 2000000 == 0) ReportTimes();
    return;
  }
  const bool differs = std::memcmp(at, own.data(), size) != 0;
  NoteVerified(f, differs ? "the array" : nullptr,
               differs ? fmt::format("{} elements of {} bytes at {:08X}, comparator {:08X}", count, width, array, compare)
                       : std::string());
  if (differs) std::memcpy(at, own.data(), size);
}

void XMemCreateDecompressionContext(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const uint32_t codec = ctx.r3.u32, flags = ctx.r5.u32, out = ctx.r6.u32;
  SlowMode(uint32_t(Function::kXMemDecompressStream), base);
  original(ctx, base);
  if (ctx.r3.u32 != 0) return;
  const uint32_t context = GuestWord(out);
  any360::sys::XMemStreams& streams = any360::sys::XMemDecompressStreams();
  if (codec != 1 || !(flags & 1)) {
    streams.Destroy(context);
    return;
  }
  const uint32_t window = GuestWord(context + 24);
  if (!streams.Create(context, window)) {
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
      REXLOG_WARN("Any360 xdk: XMemDecompressStream: a context with a window of {} bytes is left to the title's code",
                  window);
    }
  }
}

void XMemResetDecompressionContext(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  const uint32_t context = ctx.r3.u32;
  original(ctx, base);
  if (any360::sys::XMemStream* stream = any360::sys::XMemDecompressStreams().Find(context)) stream->Reset();
}

void XMemDestroyDecompressionContext(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  any360::sys::XMemDecompressStreams().Destroy(ctx.r3.u32);
  original(ctx, base);
}

void XMemDecompressStream(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  constexpr uint32_t f = uint32_t(Function::kXMemDecompressStream);
  const Mode mode = g_mode == Mode::kNative ? Mode::kNative : SlowMode(f, base);
  if (mode == Mode::kOriginal || (mode == Mode::kNative && !g_unchecked)) {
    original(ctx, base);
    return;
  }
  const uint32_t context = ctx.r3.u32, dest = ctx.r4.u32, room_at = ctx.r5.u32, source = ctx.r6.u32,
                 available_at = ctx.r7.u32;
  any360::sys::XMemStream* const stream = any360::sys::XMemDecompressStreams().Find(context);
  if (!stream || stream->own_code()) {
    original(ctx, base);
    if (mode != Mode::kNative) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (GuestWord(context + 4) != 1) {
    ctx.r3.u64 = kXMemFailed;
    return;
  }
  const uint32_t room = GuestWord(room_at), available = GuestWord(available_at);
  if (!any360::xdk::IsPlainMemory(dest, room) || !any360::xdk::IsPlainMemory(source, available)) {
    if (stream->fresh()) {
      stream->set_own_code();
      original(ctx, base);
      if (mode != Mode::kNative) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
      return;
    }
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
      REXLOG_ERROR("Any360 xdk: XMemDecompressStream: a call mid-stream on memory that is not plain "
                   "(destination {:08X} + {}, source {:08X} + {}): failed",
                   dest, room, source, available);
    }
    PutGuestWord(room_at, 0);
    PutGuestWord(available_at, 0);
    ctx.r3.u64 = kXMemFailed;
    return;
  }
  if (mode == Mode::kNative) [[likely]] {
    uint32_t written = room, read = available;
    stream->Decompress(g_memory.Host(dest), written, g_memory.Host(source), read);
    PutGuestWord(room_at, written);
    PutGuestWord(available_at, read);
    ctx.r3.u64 = 0;
    return;
  }
  thread_local std::vector<uint8_t> scratch;
  if (scratch.size() < room) scratch.resize(room);
  uint32_t written = room, read = available;
  const uint64_t a = Ticks();
  stream->Decompress(scratch.data(), written, g_memory.Host(source), read);
  const uint64_t b = Ticks();
  original(ctx, base);
  const uint64_t c = Ticks();
  const uint32_t own_written = GuestWord(room_at), own_read = GuestWord(available_at);
  if (mode == Mode::kBench) {
    Timed& timed = g_timed[f][std::bit_width(available)];
    timed.calls.fetch_add(1, std::memory_order_relaxed);
    timed.original.fetch_add(c - b, std::memory_order_relaxed);
    timed.native.fetch_add(b - a, std::memory_order_relaxed);
    if (available < kExactSizes) g_exact[f][available].fetch_add(1, std::memory_order_relaxed);
    const uint64_t timed_call = g_timed_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (timed_call == 200000 || timed_call % 2000000 == 0) ReportTimes();
    return;
  }
  const char* differs = ctx.r3.u32 != 0                        ? "r3"
                        : own_written != written                ? "the bytes written"
                        : own_read != read                      ? "the bytes read"
                        : std::memcmp(g_memory.Host(dest), scratch.data(), written) ? "the destination's bytes"
                                                                                     : nullptr;
  NoteVerified(f, differs,
               differs ? fmt::format("context {:08X}, destination {:08X} room {}, source {:08X} bytes {}: own wrote {} "
                                     "read {}, native wrote {} read {}",
                                     context, dest, room, source, available, own_written, own_read, written, read)
                       : std::string());
}

void XMemDecompress(PPCContext& ctx, uint8_t* base, GuestFunction original) {
  constexpr uint32_t f = uint32_t(Function::kXMemDecompress);
  const Mode mode = g_mode == Mode::kNative ? Mode::kNative : SlowMode(f, base);
  if (mode == Mode::kOriginal) {
    original(ctx, base);
    return;
  }
  const uint32_t context = ctx.r3.u32, dest = ctx.r4.u32, written_at = ctx.r5.u32, source = ctx.r6.u32,
                 bytes = ctx.r7.u32;
  const auto own = [&] {
    original(ctx, base);
    if (mode != Mode::kNative) g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
  };
  if (GuestWord(context + 4) != 1) {
    ctx.r3.u64 = kXMemFailed;
    return;
  }
  uint32_t size = 0;
  if ((GuestWord(context + 8) & 1) || !any360::xdk::IsPlainMemory(source, bytes) ||
      !any360::xdk::IsPlainMemory(written_at, 4) ||
      !any360::sys::XMemDecompressedSize(g_memory.Host(source), bytes, size) ||
      !any360::xdk::IsPlainMemory(dest, size) ||
      (uint64_t(dest) < uint64_t(source) + bytes && uint64_t(source) < uint64_t(dest) + size)) {
    own();
    return;
  }
  const uint32_t window = GuestWord(context + 24);
  if (mode == Mode::kNative) [[likely]] {
    if (!any360::sys::XMemDecompressWhole(window, g_memory.Host(dest), g_memory.Host(source), bytes)) {
      own();
      return;
    }
    PutGuestWord(written_at, size);
    ctx.r3.u64 = 0;
    return;
  }
  thread_local std::vector<uint8_t> scratch;
  if (scratch.size() < size) scratch.resize(size);
  const uint64_t a = Ticks();
  const bool decoded = any360::sys::XMemDecompressWhole(window, scratch.data(), g_memory.Host(source), bytes);
  const uint64_t b = Ticks();
  if (!decoded) {
    own();
    return;
  }
  original(ctx, base);
  const uint64_t c = Ticks();
  if (mode == Mode::kBench) {
    Timed& timed = g_timed[f][std::bit_width(bytes)];
    timed.calls.fetch_add(1, std::memory_order_relaxed);
    timed.original.fetch_add(c - b, std::memory_order_relaxed);
    timed.native.fetch_add(b - a, std::memory_order_relaxed);
    if (bytes < kExactSizes) g_exact[f][bytes].fetch_add(1, std::memory_order_relaxed);
    const uint64_t timed_call = g_timed_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (timed_call == 200000 || timed_call % 2000000 == 0) ReportTimes();
    return;
  }
  const char* differs = ctx.r3.u32 != 0                                               ? "r3"
                        : GuestWord(written_at) != size                                ? "the bytes written"
                        : std::memcmp(g_memory.Host(dest), scratch.data(), size) != 0 ? "the destination's bytes"
                                                                                       : nullptr;
  NoteVerified(f, differs,
               differs ? fmt::format("context {:08X}, destination {:08X}, source {:08X} bytes {}: {} bytes", context,
                                     dest, source, bytes, size)
                       : std::string());
}

std::string DescribeBytes(const uint8_t* own, const uint8_t* replacement, uint32_t size, const uint8_t* source) {
  uint32_t first = 0, count = 0;
  while (first < size && own[first] == replacement[first]) ++first;
  for (uint32_t i = first; i < size; ++i) count += own[i] != replacement[i];
  if (first == size) return "the same bytes";
  const uint32_t n = std::min<uint32_t>(8, size - first);
  const auto hex = [&](const uint8_t* bytes) {
    std::string text;
    for (uint32_t i = 0; i < n; ++i) text += fmt::format("{:02X}", bytes[first + i]);
    return text;
  };
  std::string text = fmt::format("first different byte at +0x{:X}, {} bytes different; own code {}, replacement {}",
                                 first, count, hex(own), hex(replacement));
  if (source) text += ", source now " + hex(source);
  return text;
}

Counters GetCounters() {
  Counters c{g_verified.load(), g_different.load(), g_differed_live_total.load(), g_frozen_same_total.load(),
             g_not_settled_total.load(), 0, 0, g_old_layouts_logged.load()};
  std::lock_guard<std::mutex> hold(g_live.lock);
  c.own_neither = g_live.own[2], c.native_neither = g_live.native[2];
  return c;
}

void OldD3dLayout() {
  g_old_layout.store(true);
  LogOldD3dLayout();
}

void SetVerifyScratch(uint32_t at, uint32_t size) { g_test_scratch = {at, size}; }

bool RegisterBound(uint32_t address, GuestFunction original, const char* handler) {
  return RegisterBoundInHost(address, original, handler);
}

bool RegisterBoundInHost(uint32_t address, GuestFunction original, const char* handler) {
  BoundTable& table = Bounds();
  std::lock_guard<std::mutex> hold(table.lock);
  const uintptr_t key = reinterpret_cast<uintptr_t>(original);
  Bound* bound = table.Find(key);
  if (!bound) {
    table.entries.emplace_back(key, std::make_unique<Bound>());
    bound = table.entries.back().second.get();
  }
  if (std::find(bound->addresses.begin(), bound->addresses.end(), address) == bound->addresses.end()) {
    bound->addresses.push_back(address);
  }
  const std::string name = handler ? handler : "";
  bound->counted = bound->counted && CountedByAddress(name);
  if (bound->handler.empty()) {
    bound->handler = name;
  } else if (bound->handler != name && bound->handler.find(" / " + name) == std::string::npos) {
    bound->handler += " / " + name;
  }
  return true;
}

std::vector<BoundCounts> GetBoundCounts() {
  BoundTable& table = Bounds();
  std::lock_guard<std::mutex> hold(table.lock);
  std::vector<BoundCounts> out;
  for (const auto& [key, bound] : table.entries) {
    const uint32_t kind = bound->kind.load();
    out.push_back({bound->addresses, bound->handler, kind < kFunctions ? kNames[kind] : "", bound->counted,
                   bound->counts[kCompared].load(), bound->counts[kDifferentTally].load(),
                   bound->counts[kNotSettledTally].load(), bound->counts[kNotCompared].load()});
  }
  return out;
}

void ReportVerifyByAddress() { ReportBoundAtExit(); }
std::vector<std::string> VerifyByAddressLines(bool all) { return BoundLines(all); }

void DrawUpFormUnread() {
  if (g_draw_up_logged.load(std::memory_order_relaxed)) return;
  g_draw_up_unread.store(true);
  LogDrawUpFormUnread();
}

void DrawUpUnset() {
  if (g_draw_up_unset_logged.load(std::memory_order_relaxed)) return;
  g_draw_up_unset.store(true);
  LogDrawUpUnset();
}

const D3dWaitSettings& D3dWait() {
  static const D3dWaitSettings settings = [] {
    D3dWaitSettings s;
    s.sleeps = REXCVAR_GET(any360_d3d_wait_sleep);
    s.longest_us = uint32_t(std::clamp(REXCVAR_GET(any360_d3d_wait_longest_us), 50, 100000));
    REXLOG_INFO("Any360 d3d: the GPU wait step {}", s.sleeps ? "sleeps until the GPU moves (at most " +
                                                                    std::to_string(s.longest_us) + " us)"
                                                              : "spins (any360_d3d_wait_sleep off)");
    return s;
  }();
  return settings;
}

// CreateFiber and ConvertThreadToFiber in the verify and bench modes. Both functions allocate, so their two sides
// cannot both stand: the function's own code runs first and stands; the thread's fiber word, the last error and the
// frame are put back as they were at the entry, the host routine runs on the entry registers, and its structure (and
// CreateFiber's kernel stack) is freed with the title's own calls once compared. Compared: r3 (zero or not), r12,
// the frame below r1, the last error, and for two structures the words each wrote, those that hold its own stack
// taken relative to that stack (CreateFiber) or to the structure (the thread's fiber word).
// CreateTexture allocates, so verify does not run it twice: the title's own call runs, then the native layout and
// fill are applied to a copy of the header it made (the fill keeps the bits it does not set, so on its own result it
// gives that result again when both agree) with the addresses the title's call put in it; whether it asked for mip
// memory must match the native layout's mips.
void RunTextureSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, const D3dTextureBuild& b) {
  const Attribute attribute(original);
  const uint32_t f = uint32_t(Function::kD3dCreateTexture);
  const Mode mode = SlowMode(f, base);
  if (mode == Mode::kOriginal || (mode == Mode::kNative && !g_unchecked)) {
    original(ctx, base);
    return;
  }
  if (mode == Mode::kNative) {
    if (!texture::CreateTexture(ctx, base, b)) original(ctx, base);
    return;
  }
  const PPCContext entry = ctx;
  const any360::xdk::D3dTextureRequest q{entry.r3.u32, entry.r4.u32, entry.r5.u32, entry.r6.u32,
                                         entry.r7.u32, entry.r8.u32, entry.r10.u32};
  any360::xdk::D3dTextureLayout l;
  const bool taken = any360::xdk::D3dTextureLayoutOf(g_memory, b.table, q, l, b.line_as_2d);
  original(ctx, base);
  const uint32_t own = ctx.r3.u32;
  if (!taken) {
    g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (!own || !any360::xdk::IsPlainMemory(own, any360::xdk::kD3dTextureHeaderBytes)) return;
  uint8_t copy[any360::xdk::kD3dTextureHeaderBytes];
  std::memcpy(copy, g_memory.Host(own), sizeof copy);
  const any360::xdk::Memory local{copy - own, 0};
  const uint32_t memory = any360::xdk::detail::LoadBig32(copy + 32), mips = any360::xdk::detail::LoadBig32(copy + 48);
  any360::xdk::D3dTextureHeaderFill(local, own, q, l);
  any360::xdk::D3dTextureHeaderAddresses(local, own, memory, mips);
  const char* differs = nullptr;
  if (std::memcmp(copy, g_memory.Host(own), sizeof copy) != 0) {
    differs = "header";
  } else if ((l.mip_bytes != 0) != ((mips & 0xFFFFF000u) != 0)) {
    differs = "mip memory";
  }
  g_verified_by[f].fetch_add(1, std::memory_order_relaxed);
  g_verified.fetch_add(1, std::memory_order_relaxed);
  if (differs && g_different.fetch_add(1, std::memory_order_relaxed) < 20) {
    REXLOG_WARN("Any360 xdk verify: {} differs ({}): {}x{}x{} levels {} usage {:08X} format {:08X} type {}", kNames[f],
                differs, q.width, q.height, q.depth, q.levels, q.usage, q.format, q.type);
  }
}

void RunFiberSlow(Function function, PPCContext& ctx, uint8_t* base, GuestFunction original, const XapiFiberBuild& b) {
  const Attribute attribute(original);
  const uint32_t f = uint32_t(function);
  const Mode mode = SlowMode(f, base);
  const bool create = function == Function::kCreateFiber;
  const auto native = [&](PPCContext& c) {
    return create ? fiber::CreateFiber(c, base, b) : fiber::ConvertThreadToFiber(c, base, b);
  };
  if (mode == Mode::kOriginal) {
    original(ctx, base);
    return;
  }
  if (mode == Mode::kNative) {
    if (!native(ctx)) original(ctx, base);
    return;
  }
  using any360::xdk::detail::GuestWord;
  using any360::xdk::detail::StoreBig32;
  const uint32_t r1 = ctx.r1.u32, frame = create ? fiber::kCreateFrame : fiber::kConvertFrame;
  const uint32_t pcr = ctx.r13.u32;
  const bool readable = r1 >= frame && any360::xdk::IsPlainMemory(r1 - frame, frame) &&
                        any360::xdk::XapiThreadFiberReadable(g_memory, pcr) &&
                        any360::xdk::IsPlainMemory(pcr + 336, 4) &&
                        (!create || any360::xdk::XapiCreateFiberReadable(g_memory, pcr, ctx.r3.u32));
  if (!readable) {
    original(ctx, base);
    g_declined_by[f].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint32_t thread = GuestWord(g_memory, pcr + 256);
  const uint32_t error_at = thread + 352, fiber_at = thread + any360::xdk::kXapiThreadFiber;
  const PPCContext entry = ctx;
  const uint32_t entry_error = GuestWord(g_memory, error_at), entry_fiber = GuestWord(g_memory, fiber_at);
  std::vector<uint8_t> entry_frame(g_memory.Host(r1 - frame), g_memory.Host(r1));

  const uint64_t a = Ticks();
  original(ctx, base);
  const uint64_t original_ticks = Ticks() - a;
  const uint32_t own_error = GuestWord(g_memory, error_at), own_fiber = GuestWord(g_memory, fiber_at);
  const std::vector<uint8_t> own_frame(g_memory.Host(r1 - frame), g_memory.Host(r1));
  const uint32_t own = ctx.r3.u32;
  uint8_t own_words[296];
  if (own) std::memcpy(own_words, g_memory.Host(own), create ? 296 : 16);

  StoreBig32(g_memory, error_at, entry_error);
  StoreBig32(g_memory, fiber_at, entry_fiber);
  std::memcpy(g_memory.Host(r1 - frame), entry_frame.data(), frame);
  PPCContext mine = entry;
  const uint64_t c = Ticks();
  const bool taken = native(mine);
  const uint64_t native_ticks = Ticks() - c;
  const uint32_t made = taken ? mine.r3.u32 : 0;

  const char* differs = nullptr;
  if (!taken) {
    differs = "declined";
  } else if ((own != 0) != (made != 0)) {
    differs = "r3";
  } else if (mine.r12.u64 != ctx.r12.u64) {
    differs = "r12";
  } else if (std::memcmp(g_memory.Host(r1 - frame), own_frame.data(), frame) != 0) {
    differs = "frame";
  } else if (GuestWord(g_memory, error_at) != own_error) {
    differs = "last error";
  } else if (GuestWord(g_memory, fiber_at) != (own_fiber == own && own ? made : own_fiber)) {
    differs = "thread's fiber";
  } else if (own && create) {
    const auto word = [](const uint8_t* p, uint32_t at) { return any360::xdk::detail::LoadBig32(p + at); };
    const uint8_t* m = g_memory.Host(made);
    const uint32_t own_top = word(own_words, 4), top = word(m, 4);
    bool zero = true;
    for (uint32_t i = 0; i < 80; ++i) zero = zero && *g_memory.Host(top - 80 + i) == 0;
    if (word(m, 0) != word(own_words, 0) || word(m, 8) != top || word(own_words, 8) != own_top ||
        top - word(m, 12) != own_top - word(own_words, 12) || word(m, 28) != word(own_words, 28) ||
        word(m, 48) != word(own_words, 48) || word(m, 52) - top != word(own_words, 52) - own_top ||
        std::memcmp(m + 288, own_words + 288, 8) != 0 || !zero) {
      differs = "structure";
    }
  } else if (own && std::memcmp(g_memory.Host(made), own_words, 16) != 0) {
    differs = "structure";
  }

  if (made) {
    PPCContext release = entry;
    release.r1.u32 = r1 - frame;
    if (create) {
      release.r3.u64 = GuestWord(g_memory, made + 4);
      release.r4.u64 = GuestWord(g_memory, made + 12);
      fiber::Call(b.delete_stack, release, base, b.create_fiber + fiber::kCreateFree);
    }
    release.r3.u64 = made;
    release.r4.s64 = fiber::Tag(b);
    fiber::Call(b.free, release, base, create ? b.create_fiber + fiber::kCreateFree : b.convert_thread + fiber::kConvertAlloc);
  }
  StoreBig32(g_memory, error_at, own_error);
  StoreBig32(g_memory, fiber_at, own_fiber);
  std::memcpy(g_memory.Host(r1 - frame), own_frame.data(), frame);

  if (mode == Mode::kVerify) {
    g_verified_by[f].fetch_add(1, std::memory_order_relaxed);
    g_verified.fetch_add(1, std::memory_order_relaxed);
    if (differs && g_different.fetch_add(1, std::memory_order_relaxed) < 20) {
      REXLOG_WARN("Any360 xdk verify: {} differs ({}): r3 {:08X} r4 {:08X} r5 {:08X}, its own code gave {:08X}, the "
                  "host routine {:08X}",
                  kNames[f], differs, entry.r3.u32, entry.r4.u32, entry.r5.u32, own, made);
    }
    return;
  }
  const uint64_t timed_call = g_timed_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  Timed& timed = g_timed[f][1];
  timed.calls.fetch_add(1, std::memory_order_relaxed);
  timed.original.fetch_add(original_ticks, std::memory_order_relaxed);
  timed.native.fetch_add(native_ticks, std::memory_order_relaxed);
  g_exact[f][1].fetch_add(1, std::memory_order_relaxed);
  if (timed_call == 200000 || timed_call % 2000000 == 0) ReportTimes();
}

namespace {
std::atomic<uint64_t> g_wait_steps{0}, g_wait_slept{0}, g_wait_timed_out{0};
std::atomic<int64_t> g_wait_next_report{0};
thread_local D3dWaitWatch t_watched_waits;
}  // namespace

D3dWaitWatch& D3dWatchedWaits() { return t_watched_waits; }
bool D3dEndsWait() {
  D3dWaitWatch& watch = t_watched_waits;
  if (!watch.on) [[likely]] return false;
  if (++watch.steps > kD3dWaitSteps && watch.stuck) watch.stuck();
  return true;
}

void CountD3dWait(bool slept, bool moved) {
  const uint64_t steps = g_wait_steps.fetch_add(1, std::memory_order_relaxed) + 1;
  // A step that spins looks at the clock once every 4096 (millions of steps a second: the clock would be most of them).
  if (!slept && (steps & 4095)) return;
  if (slept) g_wait_slept.fetch_add(1, std::memory_order_relaxed);
  if (slept && !moved) g_wait_timed_out.fetch_add(1, std::memory_order_relaxed);
  const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  int64_t next = g_wait_next_report.load(std::memory_order_relaxed);
  if (now < next || !g_wait_next_report.compare_exchange_strong(next, now + 10)) return;
  if (next == 0) return;  // the first step: the report starts in 10 s
  const uint64_t counted = g_wait_steps.exchange(0), sleeps = g_wait_slept.exchange(0), timed_out = g_wait_timed_out.exchange(0);
  REXLOG_INFO("Any360 d3d: GPU wait steps in 10 s: {} ({} slept, {} of them to the time-out)", counted, sleeps, timed_out);
}

}  // namespace any360::host::rexglue::xdk

namespace any360::host::rexglue {
void SharedStateFor(uint8_t* base, SharedState& out) {
  if (xdk::g_mode == xdk::Mode::kUnresolved && base) xdk::Resolve(base);
  out = {xdk::g_mode, xdk::g_memory, xdk::g_unchecked};
}
}  // namespace any360::host::rexglue
