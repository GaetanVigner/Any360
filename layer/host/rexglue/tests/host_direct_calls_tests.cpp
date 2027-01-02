// The overrides' direct path (system.h, DirectCall / DirectHandleCall) inside a running reference runtime (ReXGlue,
// tool mode), with no call tracing: each call must reach the side CallSystemExport / CallHandleExport would pick.
// Calls whose answers differ on the two sides tell them apart (XeCryptRandom: 0xFD bytes in the runtime, random in
// Any360; XamUserIsOnlineEnabled: 1 in the runtime, 0 offline in Any360).
// KeTlsGetValue's inline override is compared with any360_KeTlsGetValue and any360::sys::KeTlsGetValue.
//   host_direct_calls_tests          groups switched on go straight to any360::sys
//   host_direct_calls_tests kept     XamUserIsOnlineEnabled kept on the runtime: no group goes straight, handles do
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

#include "any360/host/system.h"
#include "any360/sys/files.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/threading.h"
#include "any360/host/system_exports.inc"

namespace {

using namespace any360::host::rexglue;

constexpr uint32_t kEntry = 0x82000000;
int g_failures = 0;
bool g_kept = false;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

std::atomic<bool> g_done{false};
rex::Runtime* g_runtime = nullptr;

uint32_t Load32(const uint8_t* base, uint32_t address) {
  uint32_t v;
  std::memcpy(&v, base + address, 4);
  return __builtin_bswap32(v);
}

// An ANSI_STRING (length, maximum, buffer) at `at`.
void StoreAnsi(uint8_t* base, uint32_t at, uint32_t buffer, uint16_t length) {
  const uint16_t n = __builtin_bswap16(length), m = __builtin_bswap16(uint16_t(length + 1));
  const uint32_t b = __builtin_bswap32(buffer);
  std::memcpy(base + at, &n, 2);
  std::memcpy(base + at + 2, &m, 2);
  std::memcpy(base + at + 4, &b, 4);
}

bool AllFd(const uint8_t* bytes, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (bytes[i] != 0xFD) return false;
  }
  return true;
}

// Whether XeCryptRandom reached any360::sys (random bytes) rather than the runtime (0xFD).
bool RandomOnAny360(PPCContext call, uint8_t* base, uint32_t buffer) {
  std::memset(base + buffer, 0, 32);
  call.r3.u64 = buffer;
  call.r4.u64 = 32;
  __imp__XeCryptRandom(call, base);
  return !AllFd(base + buffer, 32);
}

bool OnlineOnAny360(PPCContext call, uint8_t* base) {
  call.r3.u64 = 0;
  __imp__XamUserIsOnlineEnabled(call, base);
  return call.r3.u32 == 0;
}

// Stand-ins for a runtime export: how many threads are inside it at once.
std::atomic<int> g_inside{0}, g_most{0}, g_calls{0};
void CountedReference(PPCContext&, uint8_t*) {
  const int inside = ++g_inside;
  int most = g_most.load();
  while (inside > most && !g_most.compare_exchange_weak(most, inside)) {
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
  ++g_calls;
  --g_inside;
}
// Returns once two threads are inside it, or after 5 s.
void MeetingReference(PPCContext&, uint8_t*) {
  ++g_inside;
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (g_inside.load() < 2 && std::chrono::steady_clock::now() < end) std::this_thread::yield();
  if (g_inside.load() >= 2) ++g_calls;
}
void NotCalled(PPCContext&, uint8_t*) { CHECK(!"any360::sys's side called"); }

// The input calls that reach the runtime run one at a time, and never while LockHostInput is held elsewhere; another
// group's calls are not held back.
void InputCallsOneAtATime(const PPCContext& ctx, uint8_t* base) {
  const auto call = [&](SysGroup group, void (*reference)(PPCContext&, uint8_t*)) {
    PPCContext own = ctx;
    CallSystemExport(group, "XamInputGetState", &NotCalled, reference, own, base);
  };
  g_inside = g_most = g_calls = 0;
  std::thread threads[4];
  for (std::thread& t : threads)
    t = std::thread([&] {
      for (int i = 0; i < 25; ++i) call(SysGroup::kInput, &CountedReference);
    });
  for (std::thread& t : threads) t.join();
  CHECK(g_calls.load() == 100 && g_most.load() == 1);

  g_calls = 0;
  std::thread waiting;
  {
    const auto held = LockHostInput();
    waiting = std::thread([&] { call(SysGroup::kInput, &CountedReference); });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(g_calls.load() == 0 && g_inside.load() == 0);
  }
  waiting.join();
  CHECK(g_calls.load() == 1);

  g_inside = g_calls = 0;
  std::thread first([&] { call(SysGroup::kStateless, &MeetingReference); });
  call(SysGroup::kStateless, &MeetingReference);
  first.join();
  CHECK(g_calls.load() == 2);
}

// The three paths of KeTlsGetValue on the thread of `pcr`: the export through the ABI, any360::sys's C++ function and
// the title's override. The two ABI calls must leave identical contexts. Returns the number of differences.
int TlsPathsDiffer(const PPCContext& ctx, uint8_t* base, uint32_t pcr, uint32_t slot) {
  PPCContext start, exported, overridden;
  std::memcpy(&start, &ctx, sizeof start);
  start.r3.u64 = 0xDEADBEEF00000000ull | slot;
  start.r13.u64 = 0xFEEDFACE00000000ull | pcr;
  std::memcpy(&exported, &start, sizeof start);
  std::memcpy(&overridden, &start, sizeof start);
  any360_KeTlsGetValue(exported, base);
  __imp__KeTlsGetValue(overridden, base);
  const uint32_t direct = any360::sys::KeTlsGetValue(any360::sys::Guest{base}, pcr, slot);
  return int(std::memcmp(&exported, &overridden, sizeof exported) != 0) + int(exported.r3.u64 != direct);
}

uint64_t TlsGet(const PPCContext& ctx, uint8_t* base, uint32_t pcr, uint32_t slot) {
  PPCContext call = ctx;
  call.r3.u64 = slot;
  call.r13.u64 = pcr;
  __imp__KeTlsGetValue(call, base);
  return call.r3.u64;
}

// Every slot of interest, a thread's slots filled with `tag` | slot: the valid ones, the bound's own (slot * 4 ==
// tls_bytes, which the bound's check lets through), the first rejected one, and large ones whose slot * 4 wraps.
void CheckTlsSlots(const PPCContext& ctx, uint8_t* base, uint32_t pcr, uint32_t tag) {
  const any360::sys::Guest g{base};
  const uint32_t bytes = any360::sys::Threads().tls_bytes(), slots = bytes / 4;
  for (uint32_t slot = 0; slot < slots; ++slot) {
    CHECK(TlsPathsDiffer(ctx, base, pcr, slot) == 0);
    CHECK(TlsGet(ctx, base, pcr, slot) == (tag | slot));
  }
  for (const uint32_t slot : {slots, slots + 1, slots + 2, 0x3FFFFFFFu, 0x40000000u, 0x40000001u, 0x40000000u + slots,
                              0x40000001u + slots, 0x80000005u, 0xC0000003u, 0xFFFFFFFFu}) {
    CHECK(TlsPathsDiffer(ctx, base, pcr, slot) == 0);
    if (slot * 4 > bytes) CHECK(TlsGet(ctx, base, pcr, slot) == 0);
  }
  CHECK(TlsGet(ctx, base, pcr, 0x40000001u) == (tag | 1));
  CHECK(g.Load32(g.Load32(pcr + any360::sys::kPcrCurrentThread) + any360::sys::kKthreadTlsSlots) != 0);
}

any360::sys::GuestContext TlsThread(uint8_t* base, uint32_t tag) {
  const any360::sys::Guest g{base};
  any360::sys::GuestContext context{};
  CHECK(any360::sys::Threads().CreateContext(g, 0x4000, context) == 0);
  for (uint32_t slot = 0; slot < any360::sys::Threads().tls_slots(); ++slot) {
    any360::sys::KeTlsSetValue(g, context.pcr, slot, tag | slot);
  }
  return context;
}

void TlsGetValue(const PPCContext& ctx, uint8_t* base) {
  using any360::sys::published_tls_bytes;
  constexpr uint32_t kFirst = 0xA5000000, kSecond = 0x5A000000, kSlots = 64;
  any360::sys::Threads().SetTls(kSlots, 0, 0, 0);
  CHECK(published_tls_bytes.load() == kSlots * 4);
  const any360::sys::GuestContext small = TlsThread(base, kFirst);
  EnableSystemGroup(SysGroup::kThreads, true);
  CHECK(DirectCall(SysGroup::kThreads) == !g_kept);
  CheckTlsSlots(ctx, base, small.pcr, kFirst);
  any360::sys::Threads().SetTls(0, 0, 0, 0);
  CHECK(published_tls_bytes.load() == any360::sys::kTlsSlots * 4);
  const any360::sys::GuestContext first = TlsThread(base, kFirst), second = TlsThread(base, kSecond);
  CheckTlsSlots(ctx, base, first.pcr, kFirst);

  // Two threads, each its own values, at once.
  std::thread other([&] { CheckTlsSlots(ctx, base, second.pcr, kSecond); });
  CheckTlsSlots(ctx, base, first.pcr, kFirst);
  other.join();

  // The override reads against the published bound while its group is called directly, and only then.
  published_tls_bytes.store(8);
  CHECK(TlsGet(ctx, base, first.pcr, 5) == (g_kept ? kFirst | 5 : 0u));
  CHECK(TlsGet(ctx, base, first.pcr, 2) == (kFirst | 2));

  // Unpublished: the export's answers, the rejected slots' 0 included.
  published_tls_bytes.store(any360::sys::kTlsBytesUnpublished);
  CheckTlsSlots(ctx, base, first.pcr, kFirst);
  published_tls_bytes.store(any360::sys::Threads().tls_bytes());

  // Group off: the runtime's export, whatever the bound. The tag goes in a slot other than 0, which a read against a
  // bound of 0 answers with 0.
  EnableSystemGroup(SysGroup::kThreads, false);
  const auto call = [&](GuestFunction function, uint32_t r3, uint32_t r4) {
    PPCContext own = ctx;
    own.r3.u64 = r3;
    own.r4.u64 = r4;
    function(own, base);
    return own.r3.u32;
  };
  constexpr uint32_t kRuntimeTag = 0x12345678;
  // A fixed slot: the runtime's KeTlsAlloc has no free slot in a process with no XEX loaded.
  constexpr uint32_t kSlot = 5;
  call(&__imp__KeTlsSetValue, kSlot, kRuntimeTag);
  published_tls_bytes.store(0);
  CHECK(call(&__imp__KeTlsGetValue, kSlot, 0) == kRuntimeTag);
  const GuestFunction reference = ReferenceExport("__imp__KeTlsGetValue");
  CHECK(reference != nullptr);
  for (const uint32_t slot : {0u, kSlot}) {
    if (!reference) break;
    PPCContext theirs, overridden;
    std::memcpy(&theirs, &ctx, sizeof theirs);
    theirs.r3.u64 = slot;
    std::memcpy(&overridden, &theirs, sizeof theirs);
    reference(theirs, base);
    __imp__KeTlsGetValue(overridden, base);
    CHECK(std::memcmp(&theirs, &overridden, sizeof theirs) == 0);
  }
  published_tls_bytes.store(any360::sys::Threads().tls_bytes());
}

void Entry(PPCContext& ctx, uint8_t* base) {
  const uint32_t buffer = g_runtime->memory()->SystemHeapAlloc(64);
  CHECK(direct_calls.load() == 0);
  CHECK(!RandomOnAny360(ctx, base, buffer));
  InputCallsOneAtATime(ctx, base);
  EnableSystemGroup(SysGroup::kStateless, true);
  CHECK(direct_calls.load() == 0 && !RandomOnAny360(ctx, base, buffer));  // not started: the runtime's
  EnableSystemGroup(SysGroup::kStateless, false);

  std::string error;
  SystemOptions options;
  options.kernel_heap_size = 16 << 20;
  if (g_kept) options.runtime_calls = {"XamUserIsOnlineEnabled"};
  CHECK(StartSystem(options, error));
  CHECK(DirectHandleCall(SysGroup::kObjects, options.handle_base));
  CHECK(!DirectHandleCall(SysGroup::kObjects, options.handle_base - 1));
  CHECK(!DirectHandleCall(SysGroup::kObjects, options.handle_base + any360::sys::ObjectManager::handle_range()));
  CHECK(!DirectHandleCall(SysGroup::kObjects, 0xFFFFFFFE));
  CHECK(!DirectCall(SysGroup::kStateless) && !RandomOnAny360(ctx, base, buffer));
  CHECK(!OnlineOnAny360(ctx, base));

  EnableSystemGroup(SysGroup::kStateless, true);
  EnableSystemGroup(SysGroup::kXam, true);
  EnableSystemGroup(SysGroup::kObjects, true);
  CHECK(DirectCall(SysGroup::kStateless) == !g_kept && DirectCall(SysGroup::kXam) == !g_kept);
  CHECK(!DirectCall(SysGroup::kFiles));
  CHECK(DirectHandleCall(SysGroup::kObjects, 0xFFFFFFFE) == !g_kept);
  CHECK(RandomOnAny360(ctx, base, buffer));
  CHECK(OnlineOnAny360(ctx, base) == !g_kept);  // kept: the runtime's though its group is on

  // Handles: any360::sys's straight to it, the runtime's to the runtime, whatever the group.
  const uint32_t out = g_runtime->memory()->SystemHeapAlloc(16);
  CHECK(any360::sys::Objects().CreateEvent(any360::sys::Guest{base}, out, 0, 0, 0) == 0);
  const uint32_t ours = Load32(base, out);
  CHECK(DirectHandleCall(SysGroup::kObjects, ours));
  PPCContext call = ctx;
  call.r3.u64 = ours;
  call.r4.u64 = 0;
  __imp__NtSetEvent(call, base);
  CHECK(call.r3.u32 == 0);
  call.r3.u64 = ours;
  __imp__NtClose(call, base);
  CHECK(call.r3.u32 == 0 && any360::sys::Objects().Lookup(ours) == 0);
  EnableSystemGroup(SysGroup::kObjects, false);
  call.r3.u64 = out, call.r4.u64 = 0, call.r5.u64 = 0, call.r6.u64 = 0;
  __imp__NtCreateEvent(call, base);  // objects off: the runtime's
  const uint32_t theirs = Load32(base, out);
  CHECK(call.r3.u32 == 0 && !DirectHandleCall(SysGroup::kObjects, theirs));
  call.r3.u64 = theirs;
  __imp__NtClose(call, base);
  CHECK(call.r3.u32 == 0);

  // Switched off again: the runtime's.
  EnableSystemGroup(SysGroup::kStateless, false);
  CHECK(!DirectCall(SysGroup::kStateless) && !RandomOnAny360(ctx, base, buffer));

  // Both sides (symbolic links): with the files on, any360::sys's link then the runtime's.
  EnableSystemGroup(SysGroup::kFiles, true);
  CHECK(DirectCall(SysGroup::kFiles) == !g_kept);
  const uint32_t strings = g_runtime->memory()->SystemHeapAlloc(128);
  const char link[] = "\\??\\fxabi:", target[] = "\\Device\\Harddisk0\\Partition1";
  std::memcpy(base + strings + 32, link, sizeof link);
  std::memcpy(base + strings + 64, target, sizeof target);
  StoreAnsi(base, strings, strings + 32, uint16_t(sizeof link - 1));
  StoreAnsi(base, strings + 8, strings + 64, uint16_t(sizeof target - 1));
  call.r3.u64 = strings, call.r4.u64 = strings + 8;
  __imp__ObCreateSymbolicLink(call, base);
  CHECK(call.r3.u32 == 0 && any360::sys::Files().HasLink("fxabi:"));
  call.r3.u64 = strings;
  __imp__ObDeleteSymbolicLink(call, base);
  CHECK(call.r3.u32 == 0 && !any360::sys::Files().HasLink("fxabi:"));

  TlsGetValue(ctx, base);

  any360::sys::BeginShutdown();
  CHECK(direct_calls.load() == 0);
  g_done = true;
}

}  // namespace

int main(int argc, char** argv) {
  g_kept = argc > 1 && std::strcmp(argv[1], "kept") == 0;
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360-host-direct-calls-tests";
  std::filesystem::create_directories(root);
  rex::Runtime runtime(root);
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != 0) {
    std::printf("host_direct_calls_tests: the reference runtime did not set up\n");
    return 2;
  }
  g_runtime = &runtime;
  auto* dispatcher = runtime.function_dispatcher();
  if (!dispatcher->InitializeFunctionTable(kEntry, 0x10000, kEntry, 0x20000, true) || !dispatcher->SetFunction(kEntry, &Entry)) {
    std::printf("host_direct_calls_tests: cannot register the guest function\n");
    return 2;
  }
  auto thread = rex::system::make_object<rex::system::XThread>(runtime.kernel_state(), 256 * 1024, 0, kEntry, 0, 0, true, true);
  if (thread->Create() != 0) {
    std::printf("host_direct_calls_tests: cannot create the guest thread\n");
    return 2;
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
  while (!g_done && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  if (!g_done) ++g_failures;
  std::printf("host_direct_calls_tests%s: %d failing checks\n", g_kept ? " kept" : "", g_failures);
  std::fflush(stdout);
  std::_Exit(g_failures ? 1 : 0);
}
