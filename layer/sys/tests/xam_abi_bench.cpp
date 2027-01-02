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
#include <utility>
#include <vector>
#if defined(_WIN32)
#include <winsock2.h>
#include <windows.h>
#endif

#include "any360/sys/alloc_meter.h"
#include "any360/sys/exports.h"
#include "any360/sys/memory.h"
#include "any360/sys/objects.h"
#include "any360/sys/online.h"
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
  X(XamUserCreateStatsEnumerator) X(XamUserCreatePlayerEnumerator) X(XGetLanguage) X(XamInputSetState) X(XamEnumerate) X(XamInputGetState)              \
  X(XamInputGetKeystrokeEx) X(XMsgSystemProcessCall) X(XamContentCreateEnumerator) X(XamGetExecutionId)                \
  X(XamUserGetName) X(XamContentGetDeviceState) X(XGetAVPack) X(XamContentGetDeviceData) X(XamUserGetSigninInfo)       \
  X(XamShowSigninUI) X(XamShowMarketplaceUI) X(XamShowGamerCardUIForXUID) X(XamShowFriendsUI) X(XamShowMessageBoxUIEx)   \
  X(XamShowDeviceSelectorUI) X(XamVoiceCreate) X(XamVoiceHeadsetPresent) X(NtClose)    \
  X(XNotifyBroadcast) X(NtWaitForSingleObjectEx)                                                                       \
  X(NetDll_WSAStartup) X(NetDll_WSAGetLastError) X(NetDll_XNetStartup) X(NetDll_XNetGetTitleXnAddr) X(NetDll_inet_addr) \
  X(NetDll_XNetRandom) X(NetDll_XNetXnAddrToInAddr) X(NetDll_XNetServerToInAddr) X(NetDll_XNetConnect)                \
  X(NetDll_XNetGetConnectStatus) X(NetDll_XNetQosListen) X(NetDll___WSAFDIsSet) X(NetDll_socket) X(NetDll_closesocket) \
  X(NetDll_setsockopt) X(NetDll_ioctlsocket) X(NetDll_select) X(NetDll_bind) X(NetDll_sendto) X(NetDll_recvfrom)      \
  X(NetDll_getsockname) X(NetDll_connect) X(NetDll_XNetGetEthernetLinkStatus) X(NetDll_WSACleanup) X(NetDll_XNetCleanup) \
  X(NetDll_WSACreateEvent) X(NetDll_WSAEventSelect) X(NetDll_WSACloseEvent) X(NetDll_XNetRegisterKey) X(NetDll_XNetUnregisterKey) X(NetDll_XNetCreateKey) \
  X(NetDll_XNetInAddrToString) X(NetDll_XNetInAddrToXnAddr) X(NetDll_WSAResetEvent) X(NetDll_WSAWaitForMultipleEvents) X(NetDll_getsockopt) \
  X(NetDll_listen) X(NetDll_shutdown) X(XamShowFriendRequestUI) X(XamShowGameInviteUI) X(XamShowPlayerReviewUI) \
  X(XamUserGetMembershipTierFromXUID) X(XamUserGetOnlineCountryFromXUID)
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
any360::sys::online::MemoryFriends* g_friends[2] = {};
Function g_friends_call;
uint32_t g_friends_handle = 0;
template <int store>
void FriendsListed(PPCContext& ctx, uint8_t* base) {
  any360::sys::online::Online().friends = g_friends[store];
  Store32(g_friends_handle, 0);
  g_friends_call(ctx, base);
  any360::sys::online::Online().friends = nullptr;
  if (const uint32_t handle = Load32(g_friends_handle)) any360::sys::Objects().Close(handle);
}
Function g_session[2], g_content_open, g_content_close;
uint32_t g_root = 0;
void SessionClose(int side, PPCContext& ctx, uint8_t* base) {
  g_session[side](ctx, base);
  ctx.r3.u64 = Load32(g_pair_out);
  g_close[side](ctx, base);
}
void SessionCloseReference(PPCContext& ctx, uint8_t* base) { SessionClose(0, ctx, base); }
void SessionCloseNative(PPCContext& ctx, uint8_t* base) { SessionClose(1, ctx, base); }
Function g_socket[2], g_closesocket[2], g_sendto[2], g_recvfrom[2];
uint32_t g_udp[2] = {}, g_peer[2] = {}, g_from[2] = {};
void SocketClose(int side, PPCContext& ctx, uint8_t* base) {
  g_socket[side](ctx, base);
  ctx.r4.u64 = ctx.r3.u32, ctx.r3.u64 = 0;
  g_closesocket[side](ctx, base);
}
void SocketCloseReference(PPCContext& ctx, uint8_t* base) { SocketClose(0, ctx, base); }
void SocketCloseNative(PPCContext& ctx, uint8_t* base) { SocketClose(1, ctx, base); }
// A datagram to the socket's own address, then received back: (caller, socket, buffer, length, flags, to, to length).
void SendReceive(int side, PPCContext& ctx, uint8_t* base) {
  ctx.r3.u64 = 0, ctx.r4.u64 = g_udp[side], ctx.r5.u64 = g_in + 0x80, ctx.r6.u64 = 16, ctx.r7.u64 = 0;
  ctx.r8.u64 = g_peer[side], ctx.r9.u64 = 16;
  g_sendto[side](ctx, base);
  Store32(g_from[side] + 16, 16);
  ctx.r3.u64 = 0, ctx.r4.u64 = g_udp[side], ctx.r5.u64 = g_out + 0x200, ctx.r6.u64 = 64, ctx.r7.u64 = 0;
  ctx.r8.u64 = g_from[side], ctx.r9.u64 = g_from[side] + 16;
  g_recvfrom[side](ctx, base);
}
// select on the bound socket alone, the set refilled first (select leaves only the ready sockets in it).
Function g_select[2];
uint32_t g_fdset[2] = {}, g_timeval = 0;
void SelectOne(int side, PPCContext& ctx, uint8_t* base) {
  Store32(g_fdset[side], 1), Store32(g_fdset[side] + 4, g_udp[side]);
  ctx.r3.u64 = 0, ctx.r4.u64 = 0, ctx.r5.u64 = g_fdset[side], ctx.r6.u64 = 0, ctx.r7.u64 = 0, ctx.r8.u64 = g_timeval;
  g_select[side](ctx, base);
}
void SelectReference(PPCContext& ctx, uint8_t* base) { SelectOne(0, ctx, base); }
void SelectNative(PPCContext& ctx, uint8_t* base) { SelectOne(1, ctx, base); }
void SendReceiveReference(PPCContext& ctx, uint8_t* base) { SendReceive(0, ctx, base); }
void SendReceiveNative(PPCContext& ctx, uint8_t* base) { SendReceive(1, ctx, base); }
#if defined(_WIN32)
SOCKET g_host_udp = INVALID_SOCKET;
sockaddr_in g_host_peer{};
__attribute__((noinline)) void HostSocketClose(PPCContext& ctx, uint8_t*) {
  const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  BOOL report = FALSE;
  DWORD returned = 0;
  WSAIoctl(s, 0x9800000C /* SIO_UDP_CONNRESET */, &report, sizeof report, nullptr, 0, &returned, nullptr, nullptr);
  ctx.r3.u64 = closesocket(s);
}
__attribute__((noinline)) void HostSetSockOpt(PPCContext& ctx, uint8_t*) {
  const BOOL on = TRUE;
  ctx.r3.u64 = uint32_t(setsockopt(g_host_udp, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof on));
}
__attribute__((noinline)) void HostIoctlSocket(PPCContext& ctx, uint8_t*) {
  u_long on = 1;
  ctx.r3.u64 = uint32_t(ioctlsocket(g_host_udp, FIONBIO, &on));
}
__attribute__((noinline)) void HostSelect(PPCContext& ctx, uint8_t*) {
  fd_set read;
  FD_ZERO(&read);
  FD_SET(g_host_udp, &read);
  timeval zero{};
  ctx.r3.u64 = uint32_t(select(0, &read, nullptr, nullptr, &zero));
}
__attribute__((noinline)) void HostGetSockName(PPCContext& ctx, uint8_t*) {
  sockaddr_in a{};
  int length = sizeof a;
  ctx.r3.u64 = uint32_t(getsockname(g_host_udp, reinterpret_cast<sockaddr*>(&a), &length));
}
__attribute__((noinline)) void HostSendReceive(PPCContext& ctx, uint8_t*) {
  char data[64] = {};
  sendto(g_host_udp, data, 16, 0, reinterpret_cast<const sockaddr*>(&g_host_peer), sizeof g_host_peer);
  sockaddr_in from{};
  int length = sizeof from;
  ctx.r3.u64 = uint32_t(recvfrom(g_host_udp, data, sizeof data, 0, reinterpret_cast<sockaddr*>(&from), &length));
}
__attribute__((noinline)) void HostConnect(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = uint32_t(connect(g_host_udp, reinterpret_cast<const sockaddr*>(&g_host_peer), sizeof g_host_peer));
}
SOCKET g_host_tcp = INVALID_SOCKET, g_host_other = INVALID_SOCKET;
__attribute__((noinline)) void HostGetSockOpt(PPCContext& ctx, uint8_t*) {
  int type = 0, length = sizeof type;
  ctx.r3.u64 = uint32_t(getsockopt(g_host_udp, SOL_SOCKET, SO_TYPE, reinterpret_cast<char*>(&type), &length));
}
__attribute__((noinline)) void HostListen(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = uint32_t(listen(g_host_tcp, 1)); }
__attribute__((noinline)) void HostShutdown(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = uint32_t(shutdown(g_host_other, SD_SEND)); }
#endif
// Two calls in a row on one side, the second with its own arguments and, when result_to names one, the first's result
// in that argument register (r3 + result_to): a call and the one that undoes it, timed together.
struct Pair {
  Function first[2] = {}, second[2] = {};
  Arguments second_args[2];
  int result_to = -1;
};
Pair g_pairs[4];
template <int I, int S>
void PairRun(PPCContext& ctx, uint8_t* base) {
  Pair& p = g_pairs[I];
  p.first[S](ctx, base);
  const uint64_t result = ctx.r3.u32;
  const Arguments& a = p.second_args[S];
  PPCRegister* regs[8] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (int i = 0; i < 8; ++i) regs[i]->u64 = a.r[i];
  if (p.result_to >= 0) regs[p.result_to]->u64 = result;
  p.second[S](ctx, base);
}
// Session messages (app 0xFB) in a row through XMsgStartIORequest, without an overlapped.
struct Messages {
  uint32_t count = 0;
  struct {
    uint32_t message, buffer, length;
  } step[4];
};
Messages g_messages[5];
Function g_message[2];
template <int I, int S>
void MessageRun(PPCContext& ctx, uint8_t* base) {
  const Messages& m = g_messages[I];
  for (uint32_t i = 0; i < m.count; ++i) {
    ctx.r3.u64 = 0xFB, ctx.r4.u64 = m.step[i].message, ctx.r5.u64 = 0, ctx.r6.u64 = m.step[i].buffer,
    ctx.r7.u64 = m.step[i].length;
    g_message[S](ctx, base);
  }
}

void ContentOpenCloseNative(PPCContext& ctx, uint8_t* base) {
  g_content_open(ctx, base);
  ctx.r3.u64 = g_root, ctx.r4.u64 = 0;
  g_content_close(ctx, base);
}

// A notification of area 5 (nothing else posts there) sent to a listener of it and read back, with and without the
// wait on the listener's handle between the two.
constexpr uint32_t kBenchNotification = 0x0A000001;
Function g_post[2], g_wait[2], g_next[2];
uint32_t g_noted[2], g_zero_timeout = 0;
template <int S, bool Wait>
void NotifyRun(PPCContext& ctx, uint8_t* base) {
  ctx.r3.u64 = kBenchNotification, ctx.r4.u64 = 7;
  g_post[S](ctx, base);
  if (Wait) {
    ctx.r3.u64 = g_noted[S], ctx.r4.u64 = 1, ctx.r5.u64 = 0, ctx.r6.u64 = g_zero_timeout;
    g_wait[S](ctx, base);
  }
  ctx.r3.u64 = g_noted[S], ctx.r4.u64 = 0, ctx.r5.u64 = g_out, ctx.r6.u64 = g_out + 4;
  g_next[S](ctx, base);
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
  // XSessionSearchByID's and XSessionSearchEx's buffers as their XDK wrappers build them, the results in g_out.
  const uint32_t by_id = g_in + 0xE00, search_ex = g_in + 0xE40;
  Store32(by_id, 0), Store64(by_id + 4, 0x0102030405060708ull), Store32(by_id + 12, 1334), Store32(by_id + 16, g_out + 0x800);
  for (uint32_t at = 0; at < 24; at += 4) Store32(search_ex + at, at == 8 ? 1 : 0);
  Store32(search_ex + 24, 1334), Store32(search_ex + 28, g_out + 0x800), Store32(search_ex + 32, 1);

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
  // The network: started on both sides; on each a datagram socket bound to 127.0.0.1 (non-blocking, its own address
  // read back as the peer), another to connect, an fd_set holding the first, a zero timeval.
  const uint32_t net = g_in + 0x400, one = net, tv = net + 8, xna = net + 0x10, xnkid = net + 0x40, dotted = net + 0x50;
  Store32(one, 1);
  std::memcpy(base + dotted, "127.0.0.1", 10);
  const Function startup[2] = {__imp__NetDll_WSAStartup, Native("NetDll_WSAStartup")};
  const Function xnet_startup[2] = {__imp__NetDll_XNetStartup, Native("NetDll_XNetStartup")};
  g_socket[0] = __imp__NetDll_socket, g_socket[1] = Native("NetDll_socket");
  g_closesocket[0] = __imp__NetDll_closesocket, g_closesocket[1] = Native("NetDll_closesocket");
  g_sendto[0] = __imp__NetDll_sendto, g_sendto[1] = Native("NetDll_sendto");
  g_recvfrom[0] = __imp__NetDll_recvfrom, g_recvfrom[1] = Native("NetDll_recvfrom");
  const Function bind_call[2] = {__imp__NetDll_bind, Native("NetDll_bind")};
  const Function ioctl[2] = {__imp__NetDll_ioctlsocket, Native("NetDll_ioctlsocket")};
  const Function name_call[2] = {__imp__NetDll_getsockname, Native("NetDll_getsockname")};
  uint32_t udp_other[2] = {}, fdset[2] = {}, local[2] = {};
  for (int side = 0; side < 2; ++side) {
    std::fprintf(stderr, "setup network %d\n", side);
    const uint32_t area = g_side + 0x100 + 0x100 * side;
    local[side] = area, g_peer[side] = area + 0x20, g_from[side] = area + 0x40, fdset[side] = area + 0x80;
    Call(startup[side], Args({0, 0x202, g_out + 0x400}));
    Call(xnet_startup[side], Args({0, 0}));
    g_udp[side] = uint32_t(Call(g_socket[side], Args({0, 2, 2, 17})));
    udp_other[side] = uint32_t(Call(g_socket[side], Args({0, 2, 2, 17})));
    Store16(local[side], 2), Store16(local[side] + 2, 0), Store32(local[side] + 4, 0x7F000001);
    const uint32_t bound = uint32_t(Call(bind_call[side], Args({0, g_udp[side], local[side], 16})));
    Call(ioctl[side], Args({0, g_udp[side], 0x8004667E, one}));
    Store32(g_peer[side] + 16, 16);
    Call(name_call[side], Args({0, g_udp[side], g_peer[side], g_peer[side] + 16}));
    Store32(fdset[side], 1), Store32(fdset[side] + 4, g_udp[side]);
    std::printf("xam_abi_bench: network side %d: sockets %X %X, bind %X, port %u\n", side, g_udp[side], udp_other[side], bound,
                unsigned(__builtin_bswap16(*reinterpret_cast<uint16_t*>(base + g_peer[side] + 2))));
  }
  for (int side = 0; side < 2; ++side) {
    PPCContext ctx{};
    ctx.r1.u64 = g_stack, ctx.r13.u64 = g_pcr, ctx.lr = kEntry;
    SendReceive(side, ctx, base);
    const uint32_t received = ctx.r3.u32;
    ctx.r3.u64 = 0;
    const uint32_t error = uint32_t(Call(side ? Native("NetDll_WSAGetLastError") : __imp__NetDll_WSAGetLastError, Args({0})));
    std::printf("xam_abi_bench: network side %d: a datagram to itself received %d bytes (last error %u)\n", side,
                int32_t(received), error);
  }
  std::memset(base + g_side + 0x300, 0xEE, 16);
  Call(__imp__NetDll_XNetRandom, Args({0, g_side + 0x300, 16}));
  std::printf("xam_abi_bench: the reference's XNetRandom of 16 bytes over 0xEE: %08X %08X %08X %08X\n", Load32(g_side + 0x300),
              Load32(g_side + 0x304), Load32(g_side + 0x308), Load32(g_side + 0x30C));
#if defined(_WIN32)
  g_host_udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  sockaddr_in host_local{};
  host_local.sin_family = AF_INET, host_local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  bind(g_host_udp, reinterpret_cast<const sockaddr*>(&host_local), sizeof host_local);
  g_host_tcp = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  bind(g_host_tcp, reinterpret_cast<const sockaddr*>(&host_local), sizeof host_local);
  listen(g_host_tcp, 1);
  g_host_other = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  u_long nonblocking = 1;
  ioctlsocket(g_host_udp, FIONBIO, &nonblocking);
  int host_length = sizeof g_host_peer;
  getsockname(g_host_udp, reinterpret_cast<sockaddr*>(&g_host_peer), &host_length);
  connect(g_host_other, reinterpret_cast<const sockaddr*>(&g_host_peer), sizeof g_host_peer);
#endif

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
#if defined(_WIN32)
  add("(bound: socket + no UDP reset + closesocket)", HostSocketClose, HostSocketClose, Args({}));
  add("(bound: setsockopt)", HostSetSockOpt, HostSetSockOpt, Args({}));
  add("(bound: ioctlsocket)", HostIoctlSocket, HostIoctlSocket, Args({}));
  add("(bound: select)", HostSelect, HostSelect, Args({}));
  add("(bound: getsockname)", HostGetSockName, HostGetSockName, Args({}));
  add("(bound: sendto + recvfrom)", HostSendReceive, HostSendReceive, Args({}));
  add("(bound: connect)", HostConnect, HostConnect, Args({}));
#endif
  ROW(XMsgStartIORequest, {0xFB, 0x58001, 0, g_in + 0x80, 16});
  OWN(XNotifyGetNext, Args({listener[0], 0, g_out, g_out + 4}), Args({listener[1], 0, g_out, g_out + 4}));
  own("XamAlloc + XamFree", AllocFreeReference, AllocFreeNative, Args({0, 64, g_pair_out}), Args({0, 64, g_pair_out}));
  OWN(XamSessionRefObjByHandle, Args({session[0], g_out}), Args({session[1], g_out}));
  ROW(XMsgInProcessCall, {0xFE, 0x58001, g_in + 0x80, 16});
  // The message rows the titles reach (xam_messages.h), each through both exports' paths.
  add("XMsgInProcessCall XOnlineGetNatType", __imp__XMsgInProcessCall, Native("XMsgInProcessCall"), Args({0xFC, 0x58006, g_out, 0}));
  add("XMsgInProcessCall XLiveBaseGetLogonId", __imp__XMsgInProcessCall, Native("XMsgInProcessCall"), Args({0xFC, 0x58004, g_out, 4}));
  add("XMsgInProcessCall XOnlineGetServiceInfo", __imp__XMsgInProcessCall, Native("XMsgInProcessCall"), Args({0xFC, 0x58007, 7, g_out}));
  add("XMsgInProcessCall XFriendsCreateEnumerator", __imp__XMsgInProcessCall, Native("XMsgInProcessCall"), Args({0xFC, 0x58020, g_in + 0x80, 16}));
  add("XMsgInProcessCall XInviteGetAcceptedInfo", __imp__XMsgInProcessCall, Native("XMsgInProcessCall"), Args({0xFC, 0x58023, g_in + 0x80, 16}));
  add("XMsgInProcessCall unknown Live id 0x5800E", __imp__XMsgInProcessCall, Native("XMsgInProcessCall"), Args({0xFC, 0x5800E, g_in + 0x80, g_out}));
  add("XMsgInProcessCall unknown app 0xF4", __imp__XMsgInProcessCall, Native("XMsgInProcessCall"), Args({0xF4, 0x50001F, g_in + 0x80, 0}));
  add("XMsgInProcessCall XSessionSearchByID", __imp__XMsgInProcessCall, Native("XMsgInProcessCall"), Args({0xFB, 0xB001B, g_in + 0xE00, 20}));
  add("XMsgInProcessCall XSessionSearchEx", __imp__XMsgInProcessCall, Native("XMsgInProcessCall"), Args({0xFB, 0xB001C, g_in + 0xE40, 36}));
  add("XMsgStartIORequest XSessionStart, unknown session", __imp__XMsgStartIORequest, Native("XMsgStartIORequest"), Args({0xFB, 0xB0014, 0, g_in + 0x80, 16}));
  add("XMsgStartIORequest XSessionLeave, unknown session", __imp__XMsgStartIORequest, Native("XMsgStartIORequest"), Args({0xFB, 0xB0013, 0, g_in + 0x80, 16}));
  add("XMsgStartIORequest unknown Live id 0x58017", __imp__XMsgStartIORequest, Native("XMsgStartIORequest"), Args({0xFC, 0x58017, 0, g_in + 0x80, 16}));
  add("XMsgStartIORequest unknown app 0xF4", __imp__XMsgStartIORequest, Native("XMsgStartIORequest"), Args({0xF4, 0x50001F, 0, g_in + 0x80, 16}));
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
  g_post[0] = __imp__XNotifyBroadcast, g_post[1] = Native("XNotifyBroadcast");
  g_wait[0] = __imp__NtWaitForSingleObjectEx, g_wait[1] = Native("NtWaitForSingleObjectEx");
  g_next[0] = __imp__XNotifyGetNext, g_next[1] = Native("XNotifyGetNext");
  g_noted[0] = uint32_t(Call(__imp__XamNotifyCreateListener, Args({1u << 5})));
  g_noted[1] = uint32_t(Call(Native("XamNotifyCreateListener"), Args({1u << 5})));
  g_zero_timeout = g_in + 0x600;
  Store64(g_zero_timeout, 0);
  own("XNotifyBroadcast + XNotifyGetNext", NotifyRun<0, false>, NotifyRun<1, false>, Args({}), Args({}));
  own("XNotifyBroadcast + NtWaitForSingleObjectEx + XNotifyGetNext", NotifyRun<0, true>, NotifyRun<1, true>, Args({}), Args({}));
  ROW(XamVoiceSubmitPacket, {0, 0, 0});
  NATIVE_ONLY(XamInputGetCapabilities, Args({0, 1, g_out}));
  ROW(XMsgStartIORequestEx, {0xFB, 0x58001, 0, g_in + 0x80, 16});
  ROW(XNotifyPositionUI, {0});
  ROW(XamUserAreUsersFriends, {0, xuids + 8, 1, g_out, 0});
  ROW(XamUserCreateStatsEnumerator, {0, 0, 0, 0, 0, 0, g_out, g_out + 4});
  ROW(XamUserCreatePlayerEnumerator, {0, 0, 0, 0, g_out, g_out + 4});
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
  ROW(NetDll_WSAStartup, {0, 0x202, g_out});
  ROW(NetDll_XNetStartup, {0, 0});
  ROW(NetDll_WSAGetLastError, {0});
  ROW(NetDll_inet_addr, {dotted});
  ROW(NetDll_XNetGetTitleXnAddr, {0, g_out});
  ROW(NetDll_XNetRandom, {0, g_out, 16});
  ROW(NetDll_XNetXnAddrToInAddr, {0, xna, xnkid, g_out});
  ROW(NetDll_XNetServerToInAddr, {0, 0x0A000001, 0, g_out});
  ROW(NetDll_XNetConnect, {0, 0x0A000001});
  ROW(NetDll_XNetGetConnectStatus, {0, 0x0A000001});
  ROW(NetDll_XNetQosListen, {0, xnkid, 0, 0, 0, 0});
  ROW(NetDll_XNetGetEthernetLinkStatus, {0});
  OWN(NetDll___WSAFDIsSet, Args({g_udp[0], fdset[0]}), Args({g_udp[1], fdset[1]}));
  add("NetDll_socket + NetDll_closesocket", SocketCloseReference, SocketCloseNative, Args({0, 2, 2, 17}));
  OWN(NetDll_setsockopt, Args({0, g_udp[0], 0xFFFF, 0x20, one, 4}), Args({0, g_udp[1], 0xFFFF, 0x20, one, 4}));
  OWN(NetDll_ioctlsocket, Args({0, g_udp[0], 0x8004667E, one}), Args({0, g_udp[1], 0x8004667E, one}));
  g_select[0] = __imp__NetDll_select, g_select[1] = Native("NetDll_select");
  g_fdset[0] = fdset[0], g_fdset[1] = fdset[1], g_timeval = tv;
  own("NetDll_select", SelectReference, SelectNative, Args({}), Args({}));
  OWN(NetDll_getsockname, Args({0, g_udp[0], g_out, g_peer[0] + 16}), Args({0, g_udp[1], g_out, g_peer[1] + 16}));
  own("NetDll_sendto + NetDll_recvfrom", SendReceiveReference, SendReceiveNative, Args({}), Args({}));
  OWN(NetDll_connect, Args({0, udp_other[0], g_peer[0], 16}), Args({0, udp_other[1], g_peer[1], 16}));
  // Batch 3: the network's other calls, the remaining guide screens, the XUID queries. Each side: a TCP socket bound
  // to 127.0.0.1 and listening, an event, a list holding it, a key exchange id and key.
  {
    const Function create_event[2] = {__imp__NetDll_WSACreateEvent, Native("NetDll_WSACreateEvent")};
    const Function listen_call[2] = {__imp__NetDll_listen, Native("NetDll_listen")};
    uint32_t tcp[2] = {}, event[2] = {}, events[2] = {};
    const uint32_t key = g_in + 0x500, length = g_in + 0x540;
    for (int side = 0; side < 2; ++side) {
      tcp[side] = uint32_t(Call(g_socket[side], Args({0, 2, 1, 6})));
      const uint32_t local = g_side + 0x400 + 0x40 * side;
      Store16(local, 2), Store16(local + 2, 0), Store32(local + 4, 0x7F000001);
      Call(bind_call[side], Args({0, tcp[side], local, 16}));
      const uint32_t listening = uint32_t(Call(listen_call[side], Args({0, tcp[side], 1})));
      event[side] = uint32_t(Call(create_event[side], Args({})));
      events[side] = g_side + 0x480 + 8 * side;
      Store32(events[side], event[side]);
      std::printf("xam_abi_bench: batch 3 side %d: TCP socket %X listen %X, event %X\n", side, tcp[side], listening, event[side]);
    }
    Store32(length, 4);
    g_pairs[0] = {{__imp__NetDll_WSAStartup, Native("NetDll_WSAStartup")}, {__imp__NetDll_WSACleanup, Native("NetDll_WSACleanup")}};
    g_pairs[0].second_args[0] = g_pairs[0].second_args[1] = Args({0});
    own("NetDll_WSAStartup + NetDll_WSACleanup", PairRun<0, 0>, PairRun<0, 1>, Args({0, 0x202, g_out}), Args({0, 0x202, g_out}));
    g_pairs[1] = {{__imp__NetDll_XNetStartup, Native("NetDll_XNetStartup")}, {__imp__NetDll_XNetCleanup, Native("NetDll_XNetCleanup")}};
    g_pairs[1].second_args[0] = g_pairs[1].second_args[1] = Args({0});
    own("NetDll_XNetStartup + NetDll_XNetCleanup", PairRun<1, 0>, PairRun<1, 1>, Args({0, 0}), Args({0, 0}));
    g_pairs[2] = {{__imp__NetDll_WSACreateEvent, Native("NetDll_WSACreateEvent")}, {__imp__NetDll_WSACloseEvent, Native("NetDll_WSACloseEvent")}};
    g_pairs[2].result_to = 0;
    own("NetDll_WSACreateEvent + NetDll_WSACloseEvent", PairRun<2, 0>, PairRun<2, 1>, Args({}), Args({}));
    g_pairs[3] = {{__imp__NetDll_XNetRegisterKey, Native("NetDll_XNetRegisterKey")},
                  {__imp__NetDll_XNetUnregisterKey, Native("NetDll_XNetUnregisterKey")}};
    g_pairs[3].second_args[0] = g_pairs[3].second_args[1] = Args({0, key});
    own("NetDll_XNetRegisterKey + NetDll_XNetUnregisterKey", PairRun<3, 0>, PairRun<3, 1>, Args({0, key, key + 0x10}),
        Args({0, key, key + 0x10}));
    ROW(NetDll_XNetCreateKey, {0, key, key + 0x10});
    ROW(NetDll_XNetInAddrToString, {0, 0x7F000001, g_out, 16});
    ROW(NetDll_XNetInAddrToXnAddr, {0, 0x7F000001, g_out, g_out + 0x40});
    OWN(NetDll_WSAResetEvent, Args({event[0]}), Args({event[1]}));
    OWN(NetDll_WSAWaitForMultipleEvents, Args({1, events[0], 0, 0, 0}), Args({1, events[1], 0, 0, 0}));
    OWN(NetDll_getsockopt, Args({0, g_udp[0], 0xFFFF, 0x1008, g_out, length}), Args({0, g_udp[1], 0xFFFF, 0x1008, g_out, length}));
    OWN(NetDll_listen, Args({0, tcp[0], 1}), Args({0, tcp[1], 1}));
    OWN(NetDll_shutdown, Args({0, udp_other[0], 1}), Args({0, udp_other[1], 1}));
    OWN(NetDll_WSAEventSelect, Args({0, g_udp[0], event[0], 1}), Args({0, g_udp[1], event[1], 1}));
    const uint64_t xuid = any360::sys::XamState().title().xuid;
    ROW(XamShowFriendRequestUI, {0, xuid});
    ROW(XamShowGameInviteUI, {0, xuid});
    ROW(XamShowPlayerReviewUI, {0, xuid});
    ROW(XamUserGetMembershipTierFromXUID, {xuid});
    ROW(XamUserGetOnlineCountryFromXUID, {xuid});
#if defined(_WIN32)
    add("(bound: getsockopt)", HostGetSockOpt, HostGetSockOpt, Args({}));
    add("(bound: listen)", HostListen, HostListen, Args({}));
    add("(bound: shutdown)", HostShutdown, HostShutdown, Args({}));
#endif
  }
  // The session table: each side gets the same message buffers. Session A is made and closed by its row; session B is
  // made once here, with one public member added and removed by its row. Neither hosts, so no key is made.
  {
    uint32_t objects[2] = {};
    for (uint32_t& object : objects) {
      const uint32_t at = g_side + 0x800;
      Call(Native("XamSessionCreateHandle"), Args({at}));
      Call(Native("XamSessionRefObjByHandle"), Args({Load32(at), at + 4}));
      object = Load32(at + 4);
    }
    const uint32_t a = objects[0], b = objects[1], info = g_in + 0x900, nonce = g_in + 0x940;
    const uint32_t create_a = g_in + 0x800, create_b = g_in + 0x820, close_a = g_in + 0x840, join_b = g_in + 0x860,
                   modify_b = g_in + 0x880, details_b = g_in + 0x8A0, users = g_in + 0x960, size = g_in + 0x970;
    for (const auto& [at, object] : {std::pair{create_a, a}, std::pair{create_b, b}}) {
      Store32(at, object), Store32(at + 4, 0), Store32(at + 8, 8), Store32(at + 12, 0), Store32(at + 16, 0);
      Store32(at + 20, info), Store32(at + 24, nonce);
    }
    Store32(close_a, a), Store32(close_a + 4, 0), Store32(close_a + 8, 0), Store32(close_a + 12, 0);
    Store32(join_b, b), Store32(join_b + 4, 1), Store32(join_b + 8, 0), Store32(join_b + 12, users), Store32(join_b + 16, 0);
    Store32(users, 0);
    Store32(modify_b, b), Store32(modify_b + 4, 0), Store32(modify_b + 8, 8), Store32(modify_b + 12, 0);
    Store32(size, 128 + 16);
    Store32(details_b, b), Store32(details_b + 4, size), Store32(details_b + 8, g_out);
    g_message[0] = __imp__XMsgStartIORequest, g_message[1] = Native("XMsgStartIORequest");
    g_messages[0] = {2, {{0xB0010, create_a, 28}, {0xB0011, close_a, 16}}};
    g_messages[1] = {4, {{0xB0010, create_a, 28}, {0xB0014, close_a, 16}, {0xB0015, close_a, 16}, {0xB0011, close_a, 16}}};
    g_messages[2] = {1, {{0xB001D, details_b, 24}}};
    g_messages[3] = {1, {{0xB0018, modify_b, 16}}};
    g_messages[4] = {2, {{0xB0012, join_b, 20}, {0xB0013, join_b, 20}}};
    for (int side = 0; side < 2; ++side) Call(g_message[side], Args({0xFB, 0xB0010, 0, create_b, 28}));
    // The messages by the names db/system_calls.json gives them; the sequences the session table needs, then one row each
    // for the calls that answer without state.
    add("XSessionCreate (0xB0010) + XSessionDelete", MessageRun<0, 0>, MessageRun<0, 1>, Args({}));
    add("XSessionStart (0xB0014) + XSessionEnd", MessageRun<1, 0>, MessageRun<1, 1>, Args({}));
    add("XSessionGetDetails (0xB001D)", MessageRun<2, 0>, MessageRun<2, 1>, Args({}));
    add("XSessionModify (0xB0018)", MessageRun<3, 0>, MessageRun<3, 1>, Args({}));
    add("XSessionJoin (0xB0012) + XSessionLeave", MessageRun<4, 0>, MessageRun<4, 1>, Args({}));
    {
      const uint32_t migrate = g_in + 0x8C0, moved = g_in + 0x980;
      Store32(migrate, b), Store32(migrate + 4, moved), Store32(migrate + 8, 0);
      Store32(migrate + 12, 0), Store32(migrate + 16, 0), Store32(migrate + 20, 0);
      add("XSessionMigrateHost (0xB001E)", __imp__XMsgStartIORequest, Native("XMsgStartIORequest"),
          Args({0xFB, 0xB001E, 0, migrate, 24}));
      const uint32_t zeros = g_in + 0xA00, mute = g_in + 0xA40, stats = g_in + 0xA80, specs = g_in + 0xB00;
      for (uint32_t at = 0; at < 0x100; at += 4) Store32(zeros + at, 0);
      Store32(specs, 1);
      Store32(stats + 12, 1), Store32(stats + 16, specs), Store32(stats + 20, 24), Store32(stats + 24, g_out);
      const struct {
        const char* name;
        uint32_t id, length;
      } live[] = {{"XLiveBaseGetLogonId (0x58004)", 0x58004, 0},    {"XOnlineGetNatType (0x58006)", 0x58006, 0},
                  {"XOnlineGetServiceInfo (0x58007)", 0x58007, 0},  {"XLiveBase message (0x58009)", 0x58009, 16},
                  {"XLiveBase message (0x58017)", 0x58017, 0},      {"XLiveBase message (0x58019)", 0x58019, 0},
                  {"XLiveBase message (0x5801E)", 0x5801E, 0},      {"XFriendsCreateEnumerator (0x58020)", 0x58020, 0},
                  {"XInviteGetAcceptedInfo (0x58023)", 0x58023, 0}, {"XLiveBase message (0x58032)", 0x58032, 0},
                  {"XLiveBase message (0x58035)", 0x58035, 0},      {"XLiveBase message (0x58044)", 0x58044, 0}};
      for (const auto& m : live) {
        add(m.name, __imp__XMsgInProcessCall, Native("XMsgInProcessCall"), Args({0xFC, m.id, zeros, m.length}));
      }
      add("XLiveBase message (0x5800E)", __imp__XMsgInProcessCall, Native("XMsgInProcessCall"),
          Args({0xFC, 0x5800E, mute, g_out}));
      const struct {
        const char* name;
        uint32_t id, length, buffer;
      } xgi[] = {{"XSessionSearch (0xB0016)", 0xB0016, 32, zeros},
                 {"XSessionArbitrationRegister (0xB001A)", 0xB001A, 32, zeros},
                 {"XSessionSearchByID (0xB001B)", 0xB001B, 20, zeros},
                 {"XSessionSearchEx (0xB001C)", 0xB001C, 36, zeros},
                 {"XSessionModifySkill (0xB001F)", 0xB001F, 16, zeros},
                 {"XUserResetStatsView (0xB0020)", 0xB0020, 8, zeros},
                 {"XUserReadStats (0xB0021)", 0xB0021, 28, stats},
                 {"XSessionWriteStats (0xB0025)", 0xB0025, 24, zeros},
                 {"XSessionFlushStats (0xB0026)", 0xB0026, 16, zeros}};
      for (const auto& m : xgi) {
        add(m.name, __imp__XMsgStartIORequest, Native("XMsgStartIORequest"), Args({0xFB, m.id, 0, m.buffer, m.length}));
      }
    }
  }
  // XSessionSearchEx over 50 advertised sessions of this title: no result (more users than any has open slots), 1, 50.
  {
    namespace online = any360::sys::online;
    for (uint32_t i = 0; i < 50; ++i) {
      online::Advert advert;
      advert.title_id = any360::sys::XamState().TitleId(any360::sys::Guest{base});
      advert.info[0] = uint8_t(i + 1);
      advert.open_public = 4, advert.filled_public = 4;
      advert.properties = {{0x1000000E, {online::kUserDataInt32, uint64_t(i) << 32, {}}},
                           {0x40008109, {online::kUserDataUnicode, 0, {0, 'h', 0, 'o', 0, 's', 0, 't', 0, 0}}}};
      advert.contexts = {{0x0000800B, 0}};
      online::Online().directory->Publish(advert);
    }
    constexpr uint32_t kSize = 50 * 1326 + 8;
    const uint32_t results = runtime->memory()->SystemHeapAlloc(0x20000, 0x1000);
    const struct {
      const char* name;
      uint32_t at, count, users;
    } searches[] = {{"XSessionSearchEx (0xB001C), 0 results", 0xC00, 50, 0xFFFFFFFF},
                    {"XSessionSearchEx (0xB001C), 1 result", 0xC40, 1, 1},
                    {"XSessionSearchEx (0xB001C), 50 results", 0xC80, 50, 1}};
    for (const auto& s : searches) {
      const uint32_t at = g_in + s.at;
      for (uint32_t word = 0; word < 36; word += 4) Store32(at + word, 0);
      Store32(at + 8, s.count), Store32(at + 24, kSize), Store32(at + 28, results), Store32(at + 32, s.users);
      add(s.name, __imp__XMsgStartIORequest, Native("XMsgStartIORequest"), Args({0xFB, 0xB001C, 0, at, 36}));
    }
  }
  // XUserReadStats over 8 kept rows of 4 columns, with an in-memory stats store set: 1 row, 8 rows.
  {
    namespace online = any360::sys::online;
    const uint32_t title = any360::sys::XamState().TitleId(any360::sys::Guest{base});
    const uint32_t xuids = g_in + 0xD00, spec = g_in + 0xD40;
    static online::MemoryStats store;
    online::Online().stats = &store;
    for (uint32_t i = 0; i < 8; ++i) {
      online::StatsRow row;
      row.xuid = 0x0009000000000001ull + i;
      for (uint16_t id = 1; id <= 4; ++id) row.columns.push_back({id, {online::kUserDataInt32, uint64_t(i) << 32, {}}});
      store.Write(title, 1, row);
      Store32(xuids + 8 * i, uint32_t(row.xuid >> 32)), Store32(xuids + 8 * i + 4, uint32_t(row.xuid));
    }
    Store32(spec, 1), Store32(spec + 4, 4), Store32(spec + 8, 0x00010002), Store32(spec + 12, 0x00030004);
    const uint32_t results = runtime->memory()->SystemHeapAlloc(0x10000, 0x1000);
    const struct {
      const char* name;
      uint32_t at, rows;
    } reads[] = {{"XUserReadStats (0xB0021), 1 row", 0xE80, 1}, {"XUserReadStats (0xB0021), 8 rows", 0xEC0, 8}};
    for (const auto& r : reads) {
      const uint32_t at = g_in + r.at;
      Store32(at, 0), Store32(at + 4, r.rows), Store32(at + 8, xuids), Store32(at + 12, 1), Store32(at + 16, spec);
      Store32(at + 20, 0x10000), Store32(at + 24, results);
      add(r.name, __imp__XMsgStartIORequest, Native("XMsgStartIORequest"), Args({0xFB, 0xB0021, 0, at, 28}));
    }
  }
  // XFriendsCreateEnumerator with a friends source set for the call alone: no friend, then 50 and the handle's close.
  {
    namespace online = any360::sys::online;
    static online::MemoryFriends none, fifty;
    for (uint32_t i = 0; i < 50; ++i) {
      online::Friend f;
      f.xuid = 0x0009000000000001ull + i;
      f.gamertag = "Friend" + std::to_string(i);
      fifty.Add(0, f);
    }
    g_friends[0] = &none, g_friends[1] = &fifty;
    g_friends_call = Native("XMsgInProcessCall");
    const uint32_t list = g_in + 0x2000, numbers = g_in + 0x2240;
    g_friends_handle = g_in + 0x2260;
    Store32(numbers, 0), Store32(numbers + 4, 0), Store32(numbers + 8, 100);
    const uint32_t arguments[] = {numbers, numbers + 4, numbers + 8, g_in + 0x2250, g_friends_handle};
    for (uint32_t i = 0; i < 5; ++i) {
      Store32(list + 16 * i, 4), Store32(list + 16 * i + 8, 0xFFFFFFFF), Store32(list + 16 * i + 12, arguments[i]);
    }
    Store32(list + 512, 5);
    const Arguments call = Args({0xFC, 0x58020, 0, list});
    own("XFriendsCreateEnumerator (0x58020), 0 friends", nullptr, FriendsListed<0>, call, call);
    own("XFriendsCreateEnumerator (0x58020), 50 friends + close", nullptr, FriendsListed<1>, call, call);
  }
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
