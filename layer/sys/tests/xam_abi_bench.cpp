// xam_abi_bench: the original against Any360 for the xam and xbdm system calls the titles import, through the
// PowerPC ABI a title calls them by. The reference runtime (ReXGlue) is set up in tool mode (memory, kernel state, no
// GPU or audio) and a guest thread runs the rows, so the reference's implemented calls find their kernel state; its
// stubs log a warning to no sink. Any360's side is any360::sys::kExports on the same registers and guest memory, with
// its own objects in a kernel heap carved from the reference's system heap.
// Every row is timed in the same loop: the registers r3..r10, r1, r13 and lr set, the function called through a
// pointer. The "(ABI floor)" row calls an empty function through that loop: the cost no system call can go below.
// Prints ns a call (fastest of the runs), Any360's host heap a call (bytes, allocations), speed = original / Any360,
// floor % = floor / Any360 (100: at the floor), max = original / floor (the most any implementation could reach), and
// check: r3 and 256 output bytes of one call of each side from the same inputs ("=" equal; "r3" or "out" where they
// differ; "-" for a row whose two sides hold different objects).
// Left out: calls that end or relaunch the title (XamLoaderTerminateTitle, XamLoaderLaunchTitle).
//
//   xam_abi_bench [repeats] [rows|-] [affinity]   (rows: only those whose name holds this text; affinity: a core
//                                                  mask, e.g. 0x3F00; results kept in docs/perf/archive/<date>-<step>/)
// Rows marked "-" in the original column have no reference in tool mode (its call stops the guest thread there).
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#endif

#include "any360/sys/alloc_meter.h"
#include "any360/sys/exports.h"
#include "any360/sys/memory.h"
#include "any360/sys/objects.h"
#include "any360/sys/xam.h"

using Function = void (*)(PPCContext& ctx, uint8_t* base);

#define REFERENCE(name) extern "C" void __imp__##name(PPCContext& ctx, uint8_t* base);
#define XAM_CALLS(X)                                                                                                   \
  X(XMsgStartIORequest) X(XNotifyGetNext) X(XamAlloc) X(XamFree) X(XamSessionRefObjByHandle) X(XamSessionCreateHandle)  \
  X(XMsgInProcessCall) X(XamGetSystemVersion) X(XamUserGetSigninState) X(XGetGameRegion) X(XGetVideoMode)             \
  X(XamUserGetXUID) X(XamUserReadProfileSettings) X(XMsgCancelIORequest) X(XamUserCheckPrivilege) X(XamVoiceClose)     \
  X(XamLoaderSetLaunchData) X(XNetLogonGetTitleID) X(XamCreateEnumeratorHandle)                                        \
  X(XamGetPrivateEnumStructureFromHandle) X(XamNotifyCreateListener) X(XamVoiceSubmitPacket)                           \
  X(XamInputGetCapabilities) X(XMsgStartIORequestEx) X(XNotifyPositionUI) X(XamUserAreUsersFriends)                    \
  X(XamUserCreateStatsEnumerator) X(XGetLanguage) X(XamInputSetState) X(XamEnumerate) X(XamInputGetState)              \
  X(XamInputGetKeystrokeEx) X(XMsgSystemProcessCall) X(XamContentCreateEnumerator) X(XamGetExecutionId)                \
  X(XamUserGetName) X(XamContentGetDeviceState) X(XGetAVPack) X(XamContentGetDeviceData) X(XamUserGetSigninInfo)       \
  X(XamShowSigninUI) X(XamShowMarketplaceUI) X(XamShowGamerCardUIForXUID) X(XamShowFriendsUI) X(XamShowMessageBoxUIEx)   \
  X(XamShowDeviceSelectorUI) X(XamVoiceCreate) X(XamVoiceHeadsetPresent) X(NtClose)
XAM_CALLS(REFERENCE)

namespace {

using any360::sys::AllocCounts;
using any360::sys::ThreadAllocations;

constexpr uint32_t kEntry = 0x82000000;
uint8_t* g_base = nullptr;
uint32_t g_repeats = 9;
const char* g_only = nullptr;
uint64_t g_affinity = 0;
uint32_t g_in = 0, g_out = 0, g_side = 0, g_stack = 0, g_pcr = 0;  // guest blocks, the stack the rows run on
uint64_t g_calls = 0, g_bytes = 0, g_count = 0;

void Store32(uint32_t at, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(g_base + at, &v, 4);
}
void Store16(uint32_t at, uint16_t v) {
  v = __builtin_bswap16(v);
  std::memcpy(g_base + at, &v, 2);
}
void Store64(uint32_t at, uint64_t v) {
  v = __builtin_bswap64(v);
  std::memcpy(g_base + at, &v, 8);
}
uint32_t Load32(uint32_t at) {
  uint32_t v;
  std::memcpy(&v, g_base + at, 4);
  return __builtin_bswap32(v);
}

Function Native(const char* name) {
  for (unsigned i = 0; i < any360::sys::kExportCount; ++i) {
    if (!std::strcmp(any360::sys::kExports[i].name, name)) return any360::sys::kExports[i].function;
  }
  std::printf("xam_abi_bench: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

struct Arguments {
  uint64_t r[8] = {};
  uint32_t stack[2] = {};  // the 9th and 10th arguments
};

Arguments Args(std::initializer_list<uint64_t> regs, std::initializer_list<uint32_t> stack = {}) {
  Arguments a;
  int i = 0;
  for (uint64_t v : regs) a.r[i++] = v;
  i = 0;
  for (uint32_t v : stack) a.stack[i++] = v;
  return a;
}

void Prepare(const Arguments& args) {
  Store32(g_stack + 0x54, args.stack[0]);
  Store32(g_stack + 0x5C, args.stack[1]);
}

struct Measure {
  double ns = 0, bytes = 0, allocations = 0;
};

__attribute__((noinline)) Measure Time(Function f, const Arguments& args, uint32_t n, bool count) {
  Measure m{1e30, 0, 0};
  uint64_t calls = 0, bytes = 0, allocs = 0;
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  Prepare(args);
  for (uint32_t r = 0; r < g_repeats; ++r) {
    const AllocCounts before = ThreadAllocations();
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < n; ++i) {
      PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
      for (int k = 0; k < 8; ++k) regs[k]->u64 = args.r[k];
      ctx.r1.u64 = g_stack;
      ctx.r13.u64 = g_pcr;
      ctx.lr = kEntry;
      f(ctx, g_base);
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / n;
    const AllocCounts spent = ThreadAllocations() - before;
    calls += n, bytes += spent.bytes, allocs += spent.count;
    m.ns = std::min(m.ns, ns);
  }
  m.bytes = double(bytes) / double(calls), m.allocations = double(allocs) / double(calls);
  if (count) g_calls += calls, g_bytes += bytes, g_count += allocs;
  return m;
}

__attribute__((noinline)) void Empty(PPCContext&, uint8_t*) { asm volatile(""); }
// Bounds: what a call needs at least, each through the same loop.
std::mutex g_bound_mutex;
__attribute__((noinline)) void ClockRead(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
}
__attribute__((noinline)) void LockUnlock(PPCContext&, uint8_t*) {
  g_bound_mutex.lock();
  asm volatile("" ::: "memory");
  g_bound_mutex.unlock();
}
std::filesystem::path g_package;
__attribute__((noinline)) void PackageExists(PPCContext& ctx, uint8_t*) {
  std::error_code error;
  ctx.r3.u64 = std::filesystem::exists(g_package, error);
}
__attribute__((noinline)) void PackageExistsAndCreate(PPCContext& ctx, uint8_t*) {
  std::error_code error;
  ctx.r3.u64 = std::filesystem::exists(g_package, error);
  std::filesystem::create_directories(g_package, error);
}
__attribute__((noinline)) void Zero4K(PPCContext& ctx, uint8_t* base) {
  std::memset(base + ctx.r3.u32, 0, 0x1000);
  asm volatile("" ::: "memory");
}

struct Row {
  std::string name;
  Function reference, native;
  Arguments args;            // both sides, unless native_args is set
  bool own_args = false;     // the sides hold different objects: native_args for Any360's side, no check
  Arguments native_args;
  uint32_t calls = 20000;
};

uint64_t Call(Function f, const Arguments& args) {
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  Prepare(args);
  PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (int k = 0; k < 8; ++k) regs[k]->u64 = args.r[k];
  ctx.r1.u64 = g_stack;
  ctx.r13.u64 = g_pcr;
  ctx.lr = kEntry;
  f(ctx, g_base);
  return ctx.r3.u64;
}

const char* Check(const Row& row) {
  if (row.own_args) return "-";
  std::vector<uint8_t> in(g_base + g_in, g_base + g_in + 0x1000);
  std::memset(g_base + g_out, 0, 0x1000);
  const uint64_t reference = Call(row.reference, row.args);
  std::vector<uint8_t> reference_out(g_base + g_out, g_base + g_out + 256);
  std::memcpy(g_base + g_in, in.data(), in.size());
  std::memset(g_base + g_out, 0, 0x1000);
  const uint64_t native = Call(row.native, row.args);
  std::memcpy(g_base + g_in, in.data(), in.size());
  if (uint32_t(reference) != uint32_t(native)) {
    static char text[64];
    std::snprintf(text, sizeof(text), "r3 %X/%X", uint32_t(reference), uint32_t(native));
    return text;
  }
  return std::memcmp(reference_out.data(), g_base + g_out, 256) ? "out" : "=";
}

// Pairs: a call that leaves something behind, timed with the call that releases it, on either side.
Function g_alloc[2], g_free[2], g_listener[2], g_close[2];
uint32_t g_pair_out = 0;
void AllocFree(int side, PPCContext& ctx, uint8_t* base) {
  g_alloc[side](ctx, base);
  ctx.r3.u64 = Load32(g_pair_out);
  g_free[side](ctx, base);
}
void AllocFreeReference(PPCContext& ctx, uint8_t* base) { AllocFree(0, ctx, base); }
void AllocFreeNative(PPCContext& ctx, uint8_t* base) { AllocFree(1, ctx, base); }
void ListenerClose(int side, PPCContext& ctx, uint8_t* base) {
  g_listener[side](ctx, base);
  ctx.r3.u64 = ctx.r3.u32;
  g_close[side](ctx, base);
}
void ListenerCloseReference(PPCContext& ctx, uint8_t* base) { ListenerClose(0, ctx, base); }
void ListenerCloseNative(PPCContext& ctx, uint8_t* base) { ListenerClose(1, ctx, base); }
void NativeClose(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = any360::sys::Objects().Close(ctx.r3.u32); }
Function g_session[2], g_content_open, g_content_close;
uint32_t g_root = 0;
void SessionClose(int side, PPCContext& ctx, uint8_t* base) {
  g_session[side](ctx, base);
  ctx.r3.u64 = Load32(g_pair_out);
  g_close[side](ctx, base);
}
void SessionCloseReference(PPCContext& ctx, uint8_t* base) { SessionClose(0, ctx, base); }
void SessionCloseNative(PPCContext& ctx, uint8_t* base) { SessionClose(1, ctx, base); }
void ContentOpenCloseNative(PPCContext& ctx, uint8_t* base) {
  g_content_open(ctx, base);
  ctx.r3.u64 = g_root, ctx.r4.u64 = 0;
  g_content_close(ctx, base);
}

std::atomic<int> g_done{-1};

void Entry(PPCContext& entry, uint8_t* base) {
  g_base = base;
  auto* runtime = rex::Runtime::instance();
#if defined(_WIN32)
  if (g_affinity) {
    SetProcessAffinityMask(GetCurrentProcess(), DWORD_PTR(g_affinity));
    SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(g_affinity));
  }
  DWORD_PTR process_mask = 0, system_mask = 0;
  GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask);
  std::printf("xam_abi_bench: process affinity mask 0x%llX\n", (unsigned long long)process_mask);
#endif
  g_pcr = entry.r13.u32;
  g_stack = (entry.r1.u32 - 0x2000) & ~0xFu;
  g_in = runtime->memory()->SystemHeapAlloc(0x10000, 0x1000);
  g_out = runtime->memory()->SystemHeapAlloc(0x10000, 0x1000);
  g_side = runtime->memory()->SystemHeapAlloc(0x10000, 0x1000);
  const uint32_t kernel_heap = runtime->memory()->SystemHeapAlloc(0x400000, 0x10000);
  const uint32_t pages = runtime->memory()->SystemHeapAlloc(0x400000, 0x10000);
  std::memset(base + g_in, 0, 0x10000);
  std::memset(base + g_out, 0, 0x10000);
  std::memset(base + g_side, 0, 0x10000);
  std::memset(base + kernel_heap, 0, 0x400000);
  any360::sys::Objects().SetKernelHeap(kernel_heap, 0x400000);
  any360::sys::Objects().SetGuest({base});
  any360::sys::Objects().Reset();
  any360::sys::Memory().Reset({{pages, 0x400000, 0x1000, false}});
  any360::sys::XamState().title().content_root = std::filesystem::temp_directory_path() / "any360-xam-abi-bench";

  // Inputs: a profile setting id, two XUIDs, a vibration, launch data.
  const uint32_t setting_ids = g_in, size = g_in + 0x10, xuids = g_in + 0x20, vibration = g_in + 0x40, user = g_in + 0x48;
  Store32(setting_ids, 0x10040003);  // XPROFILE_OPTION_CONTROLLER_VIBRATION
  Store32(size, 0x1000);
  Store64(xuids, 0xE000000000000001ull), Store64(xuids + 8, 0xE000000000000002ull);
  Store16(vibration, 0x4000), Store16(vibration + 2, 0x2000);
  Store32(user, 0);
  for (uint32_t i = 0; i < 16; ++i) base[g_in + 0x80 + i] = uint8_t(i);

  std::printf("xam_abi_bench: guest blocks %X %X %X, kernel heap %X, pages %X\n", g_in, g_out, g_side, kernel_heap, pages);
  // Objects each side makes for itself: a session handle, a listener, a content enumerator.
  auto make = [&](Function f, const Arguments& a) {
    std::fprintf(stderr, "setup call\n");
    std::memset(base + g_side, 0, 16);
    Call(f, a);
    return Load32(g_side);
  };
  const uint32_t session[2] = {make(__imp__XamSessionCreateHandle, Args({g_side})),
                               make(Native("XamSessionCreateHandle"), Args({g_side}))};
  std::fprintf(stderr, "setup listeners\n");
  const uint32_t listener[2] = {uint32_t(Call(__imp__XamNotifyCreateListener, Args({0}))),
                                uint32_t(Call(Native("XamNotifyCreateListener"), Args({0})))};
  const Arguments enumerate = Args({0xFF, 1, 1, 0, 1, g_side + 0x10, g_side});
  const uint32_t enumerator[2] = {0, make(Native("XamContentCreateEnumerator"), enumerate)};
  std::printf("xam_abi_bench: session %X/%X, listener %X/%X, content enumerator %X/%X (reference/Any360)\n", session[0],
              session[1], listener[0], listener[1], enumerator[0], enumerator[1]);

  g_alloc[0] = __imp__XamAlloc, g_free[0] = __imp__XamFree, g_alloc[1] = Native("XamAlloc"), g_free[1] = Native("XamFree");
  g_listener[0] = __imp__XamNotifyCreateListener, g_close[0] = __imp__NtClose;
  g_listener[1] = Native("XamNotifyCreateListener"), g_close[1] = NativeClose;
  g_pair_out = g_side + 0x20;
  g_session[0] = __imp__XamSessionCreateHandle, g_session[1] = Native("XamSessionCreateHandle");
  g_content_open = Native("XamContentCreateEx"), g_content_close = Native("XamContentClose");
  // A saved game Any360's side opens (the reference's content calls fault in tool mode): root name "bench", XCONTENT_DATA (device, type, display name, file name), made once.
  g_root = g_in + 0x100;
  const uint32_t content = g_in + 0x200;
  std::memcpy(base + g_root, "bench", 6);
  Store32(content, 1), Store32(content + 4, 1);
  std::memcpy(base + content + 0x108, "bench", 6);
  std::printf("xam_abi_bench: content open always: %X\n",
              uint32_t(Call(g_content_open, Args({0, g_root, content, 4, g_side + 0x30, 0, 0, 0}, {0}))));
  Call(g_content_close, Args({g_root, 0}));
  g_package = any360::sys::XamState().title().content_root / "00000001" / "bench";

  std::vector<Row> rows;
auto add = [&](const char* name, Function reference, Function native, const Arguments& args) {
    Row row;
    row.name = name, row.reference = reference, row.native = native, row.args = args;
    rows.push_back(row);
  };
#define ROW(name, ...) add(#name, __imp__##name, Native(#name), Args(__VA_ARGS__))
auto own = [&](const char* name, Function reference, Function native, const Arguments& args, const Arguments& native_args) {
    Row row;
    row.name = name, row.reference = reference, row.native = native, row.args = args;
    row.own_args = true, row.native_args = native_args;
    rows.push_back(row);
  };
#define OWN(name, ref, nat) own(#name, __imp__##name, Native(#name), ref, nat)
#define NATIVE_ONLY(name, nat) own(#name, nullptr, Native(#name), nat, nat)
  add("(ABI floor)", Empty, Empty, Args({}));
  add("(bound: clock read)", ClockRead, ClockRead, Args({}));
  add("(bound: lock + unlock)", LockUnlock, LockUnlock, Args({}));
  add("(bound: zero 4 KB)", Zero4K, Zero4K, Args({g_side + 0x1000}));
  add("(bound: package exists)", PackageExists, PackageExists, Args({}));
  add("(bound: exists + create folder)", PackageExistsAndCreate, PackageExistsAndCreate, Args({}));
  ROW(XMsgStartIORequest, {0xFB, 0x58001, 0, g_in + 0x80, 16});
  OWN(XNotifyGetNext, Args({listener[0], 0, g_out, g_out + 4}), Args({listener[1], 0, g_out, g_out + 4}));
  own("XamAlloc + XamFree", AllocFreeReference, AllocFreeNative, Args({0, 64, g_pair_out}), Args({0, 64, g_pair_out}));
  OWN(XamSessionRefObjByHandle, Args({session[0], g_out}), Args({session[1], g_out}));
  ROW(XMsgInProcessCall, {0xFE, 0x58001, g_in + 0x80, 16});
  ROW(XamGetSystemVersion, {});
  ROW(XamUserGetSigninState, {0});
  ROW(XGetGameRegion, {});
  ROW(XGetVideoMode, {g_out});
  ROW(XamUserGetXUID, {0, 1, g_out});
  ROW(XamUserReadProfileSettings, {0, 0, 0, 0, 1, setting_ids, size, g_out}, {0});
  ROW(XMsgCancelIORequest, {g_out + 0x800, 1});
  ROW(XamUserCheckPrivilege, {0, 0xFC, g_out});
  ROW(XamVoiceClose, {0});
  NATIVE_ONLY(XamLoaderSetLaunchData, Args({g_in + 0x80, 16}));
  ROW(XNetLogonGetTitleID, {});
  ROW(XamCreateEnumeratorHandle, {0, 0, 0, 0, 0, 0, g_out});
  NATIVE_ONLY(XamGetPrivateEnumStructureFromHandle, Args({enumerator[1], g_out}));
  own("XamNotifyCreateListener + NtClose", ListenerCloseReference, ListenerCloseNative, Args({1}), Args({1}));
  ROW(XamVoiceSubmitPacket, {0, 0, 0});
  NATIVE_ONLY(XamInputGetCapabilities, Args({0, 1, g_out}));
  ROW(XMsgStartIORequestEx, {0xFB, 0x58001, 0, g_in + 0x80, 16});
  ROW(XNotifyPositionUI, {0});
  ROW(XamUserAreUsersFriends, {0, xuids + 8, 1, g_out, 0});
  ROW(XamUserCreateStatsEnumerator, {0, 0, 0, 0, 0, 0, g_out, g_out + 4});
  ROW(XGetLanguage, {});
  NATIVE_ONLY(XamInputSetState, Args({0, 0, vibration}));
  NATIVE_ONLY(XamEnumerate, Args({enumerator[1], 0, g_out, 0x400, g_out + 0x800, 0}));
  NATIVE_ONLY(XamInputGetState, Args({0, 1, g_out}));
  NATIVE_ONLY(XamInputGetKeystrokeEx, Args({user, 1, g_out}));
  ROW(XMsgSystemProcessCall, {0xFE, 0x58001, g_in + 0x80, 16});
  NATIVE_ONLY(XamGetExecutionId, Args({g_out}));
  ROW(XamUserGetName, {0, g_out, 16});
  ROW(XamContentGetDeviceState, {1, 0});
  ROW(XGetAVPack, {});
  ROW(XamContentGetDeviceData, {1, g_out});
  ROW(XamUserGetSigninInfo, {0, 1, g_out});
  add("XamSessionCreateHandle + NtClose", SessionCloseReference, SessionCloseNative, Args({g_pair_out}));
  ROW(XamShowSigninUI, {1, 0});
  ROW(XamShowMarketplaceUI, {0, 0, 0, 0});
  ROW(XamShowGamerCardUIForXUID, {0, 0xE000000000000002ull});
  ROW(XamShowFriendsUI, {0});
  ROW(XamShowMessageBoxUIEx, {0, 0, 0, 0, 0, 0, 0, g_out}, {0});
  ROW(XamShowDeviceSelectorUI, {0, 1, 0, 0, g_out, g_out + 0x100});
  ROW(XamVoiceCreate, {0, 0, g_out});
  ROW(XamVoiceHeadsetPresent, {0});
  own("XamContentCreateEx + XamContentClose", nullptr, ContentOpenCloseNative, Args({0, g_root, content, 3, g_out, 0, 0, 0}, {0}),
      Args({0, g_root, content, 3, g_out, 0, 0, 0}, {0}));
  NATIVE_ONLY(XamContentGetCreator, Args({0, content, g_out, g_out + 8, 0}));
#undef ROW
#undef OWN

  std::printf("xam_abi_bench: ns a call through the PowerPC ABI (fastest of %u runs); original = the reference runtime's "
              "__imp__ (stubs log to no sink); speed = original / Any360 (> 1: Any360 faster)\n",
              g_repeats);
  std::printf("  %-36s | %10s | %10s %9s %7s | %9s\n", "call", "original", "Any360", "B/call", "allocs", "speed");
  struct Result {
    std::string name;
    double original, native;
    std::string check;
  };
  std::vector<Result> results;
  const Measure floor = Time(Empty, Args({}), 200000, false);
  for (const Row& row : rows) {
    if (g_only && row.name.find(g_only) == std::string::npos && row.name[0] != '(') continue;
    std::fprintf(stderr, "row %s\n", row.name.c_str());
    const std::string check = Check(row);
    const Arguments& native_args = row.own_args ? row.native_args : row.args;
    auto calls_for = [&](Function f, const Arguments& args) {
      const auto start = std::chrono::steady_clock::now();
      Call(f, args);
      const double probe = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
      return uint32_t(std::clamp(2e7 / std::max(probe, 1.0), 4.0, double(row.calls)));
    };
    const Measure original = row.reference ? Time(row.reference, row.args, calls_for(row.reference, row.args), false) : Measure{};
    const Measure native = Time(row.native, native_args, calls_for(row.native, native_args), true);
    if (row.reference) {
      std::printf("  %-36s | %10.2f | %10.2f %9.1f %7.2f | %8.1fx\n", row.name.c_str(), original.ns, native.ns, native.bytes,
                  native.allocations, original.ns / native.ns);
    } else {
      std::printf("  %-36s | %10s | %10.2f %9.1f %7.2f | %9s\n", row.name.c_str(), "-", native.ns, native.bytes,
                  native.allocations, "-");
    }
    std::fflush(stdout);
    results.push_back({row.name, original.ns, native.ns, check});
  }
  std::printf("xam_abi_bench: against the (ABI floor), %.2f ns: floor%% = floor / Any360 (100: at the floor), max = original "
              "/ floor (the most any implementation reaches through this ABI); check = r3 and 256 output bytes of one call "
              "of each side from the same inputs (= equal, - the sides hold different objects)\n",
              floor.ns);
  std::printf("  %-36s | %10s | %10s | %6s | %9s | %s\n", "call", "original", "Any360", "floor%", "max", "check");
  for (const Result& r : results) {
    std::printf("  %-36s | %10.2f | %10.2f | %6.0f | %8.1fx | %s\n", r.name.c_str(), r.original, r.native, 100.0 * floor.ns / r.native,
                r.original / floor.ns, r.check.c_str());
  }
  std::printf("xam_abi_bench: Any360 allocated per call %.2f B in %.4f allocations over %llu timed calls\n",
              g_calls ? double(g_bytes) / double(g_calls) : 0.0, g_calls ? double(g_count) / double(g_calls) : 0.0,
              (unsigned long long)g_calls);
  std::fflush(stdout);
  std::printf("xam_abi_bench: done\n");
  std::fflush(stdout);
  g_done = 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc > 1) g_repeats = std::max(1, std::atoi(argv[1]));
  if (argc > 2 && argv[2][0] && std::strcmp(argv[2], "-") != 0) g_only = argv[2];
  if (argc > 3) g_affinity = std::strtoull(argv[3], nullptr, 0);
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360-xam-abi-bench";
  std::filesystem::create_directories(root);
  rex::Runtime runtime(root);
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != 0) {
    std::printf("xam_abi_bench: the reference runtime did not set up\n");
    return 2;
  }
  auto* dispatcher = runtime.function_dispatcher();
  if (!dispatcher->InitializeFunctionTable(kEntry, 0x10000, kEntry, 0x20000, true) || !dispatcher->SetFunction(kEntry, &Entry)) {
    std::printf("xam_abi_bench: cannot register the entry function\n");
    return 2;
  }
  auto thread = rex::system::make_object<rex::system::XThread>(runtime.kernel_state(), 256 * 1024, 0, kEntry, 0, 0, true, true);
  if (thread->Create() != 0) {
    std::printf("xam_abi_bench: cannot create the guest thread\n");
    return 2;
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(10);
  while (g_done.load() < 0 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  std::fflush(stdout);
  std::_Exit(g_done.load() < 0 ? 3 : 0);
}
