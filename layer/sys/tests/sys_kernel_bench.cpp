// sys_kernel_bench: xboxkrnl system calls, the reference runtime's implementation (ReXGlue's `__imp__<name>`, linked
// from the reference SDK) against Any360's, with the reference kernel running: the runtime is set up in tool mode and
// the bench runs on a guest thread it created (as sys_runtime_tests), so the reference finds its thread, PCR and process.
//
// Each row times, on the same state and registers:
//   original  the reference's __imp__ through the PowerPC ABI;
//   Any360    Any360's adapter through the same ABI (with the host heap a call: bytes, allocations);
//   direct    Any360's C++ function called without the ABI;
//   floor     the same loop calling an adapter (or a C++ function) that does nothing: what the loop, the registers and
//             the indirect call cost by themselves.
// A row's reset runs before every call on every side and in its floor, so a call that changes its object (a lock taken,
// a count moved) starts each time from the same state.
//
// The lower bound of a row is the largest of: its floor; its essential guest-structure accesses at the host's issue
// rates (Zen 4: 3 memory operations a cycle, 2 of them stores); its locked read-modify-writes at the bare cost measured
// here. "ceiling" is original / bound: the most any implementation can gain over the reference on this host.
//
// Before timing, every row checks once that original, Any360 and direct give the same r3 and the same bytes in the
// guest blocks, PCR, KTHREAD and KPROCESS.
//
//   sys_kernel_bench [repeats] [rows]   (rows: only those whose name holds this text)
#include <rex/filesystem/devices/host_path_device.h>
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
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/config.h"
#include "any360/sys/exports.h"
#include "any360/sys/files.h"
#include "any360/sys/guest.h"
#include "any360/sys/objects.h"
#include "any360/sys/rtl.h"
#include "any360/sys/threading.h"

#define KERNEL_CALLS(X)                                                                                               \
  X(KeTlsGetValue) X(KeTlsSetValue) X(KeTlsAlloc) X(KeTlsFree) X(RtlEnterCriticalSection) X(RtlLeaveCriticalSection) \
  X(RtlTryEnterCriticalSection) X(RtlInitializeCriticalSection) X(RtlInitializeCriticalSectionAndSpinCount)          \
  X(KeReleaseSpinLockFromRaisedIrql) X(KeAcquireSpinLockAtRaisedIrql) X(KeTryToAcquireSpinLockAtRaisedIrql)          \
  X(KfAcquireSpinLock) X(KfReleaseSpinLock) X(KfLowerIrql) X(KfRaiseIrql) X(KeRaiseIrqlToDpcLevel)                    \
  X(KeGetCurrentProcessType) X(KeSetCurrentProcessType) X(KeEnterCriticalRegion) X(KeLeaveCriticalRegion)            \
  X(KeQueryPerformanceFrequency) X(ExTryToAcquireReadWriteLockExclusive) X(ExTryToAcquireReadWriteLockShared)         \
  X(ExAcquireReadWriteLockExclusive) X(ExAcquireReadWriteLockShared) X(ExReleaseReadWriteLock)                        \
  X(InterlockedPushEntrySList) X(InterlockedPopEntrySList) X(InterlockedFlushSList) X(RtlInitAnsiString)             \
  X(RtlInitUnicodeString) X(RtlNtStatusToDosError) X(ExGetXConfigSetting) X(RtlTimeToTimeFields)                     \
  X(RtlTimeFieldsToTime) X(RtlCompareStringN) X(RtlFillMemoryUlong) X(RtlMultiByteToUnicodeN)                         \
  X(RtlUnicodeToMultiByteN) X(RtlUpcaseUnicodeChar) X(RtlComputeCrc32) X(KeQuerySystemTime)  \
  X(KeSetEvent) X(KeResetEvent) X(KeWaitForSingleObject) X(NtCreateEvent) X(NtSetEvent) X(NtClearEvent)             \
  X(NtPulseEvent) X(NtWaitForSingleObjectEx) X(NtOpenFile) X(NtSetInformationFile) X(NtQueryInformationFile)          \
  X(NtQueryFullAttributesFile) X(SetFilePointerEx) X(SetFileTime) X(CompareFileTime) X(GetFileAttributesExA)

#define REFERENCE(name) extern "C" void __imp__##name(PPCContext& ctx, uint8_t* base);
KERNEL_CALLS(REFERENCE)

namespace any360::sys {
bool HostFileStat(const std::filesystem::path& path, uint64_t& creation, uint64_t& access, uint64_t& write, uint64_t& size,
                  bool& directory, uint32_t* guest_attributes);
bool HostFileSetBasic(const std::filesystem::path& path, const uint64_t (&times)[3], uint32_t attributes);
}  // namespace any360::sys

namespace {

using any360::sys::AllocCounts;
using any360::sys::Guest;
using any360::sys::ThreadAllocations;
namespace sys = any360::sys;

using Function = void (*)(PPCContext&, uint8_t*);
using Direct = uint64_t (*)(Guest, uint32_t pcr, const uint32_t* args);

constexpr uint32_t kBlockSize = 0x4000, kPcrSize = 0x2D8, kThreadSize = 0x100, kProcessSize = 0x60;
constexpr uint32_t kEntry = 0x82000000;

struct Scene {
  uint8_t* base = nullptr;
  uint32_t a = 0, b = 0, pcr = 0, thread = 0, process = 0, tls = 0;
  void Word(uint32_t at, uint32_t v) const {
    v = __builtin_bswap32(v);
    std::memcpy(base + at, &v, 4);
  }
  void Host(uint32_t at, uint32_t v) const { std::memcpy(base + at, &v, 4); }
  uint32_t Read(uint32_t at) const {
    uint32_t v;
    std::memcpy(&v, base + at, 4);
    return __builtin_bswap32(v);
  }
};
Scene s;
volatile uint64_t g_sink = 0;

// The guest-structure accesses a call cannot do without (its definition's loads, stores and locked read-modify-writes).
struct Work {
  uint8_t loads = 0, stores = 0, atomics = 0;
  uint16_t bytes = 0;   // bytes the call must read or write in bulk (strings, buffers)
  uint16_t cycles = 0;  // the shortest dependency chain or issue count of the work itself (NOTES.md derives each)
};

// What the one-time check compares: everything, r3 alone, or nothing (an answer that is the time).
enum Check { kFull, kR3, kNone, kConsole };

struct Row {
  const char* name;
  Function reference;
  Direct direct;
  void (*reset)();
  uint32_t args[6];
  Work work;
  Check check = kFull;
  void (*host)() = nullptr;  // the host operation the call cannot do without, timed bare
  Function adapter = nullptr;
  uint64_t console = 0;  // kConsole: the console's answer, which the reference does not give
  uint32_t reference_args[6] = {};  // with `own_handle`: the reference's arguments (its own handle)
  bool own_handle = false;
};

const uint32_t* ArgsFor(const Row& row, Function f) {
  return row.own_handle && f == row.reference ? row.reference_args : row.args;
}

Function Native(const char* name) {
  for (unsigned i = 0; i < sys::kExportCount; ++i) {
    if (!std::strcmp(sys::kExports[i].name, name)) return sys::kExports[i].function;
  }
  std::printf("sys_kernel_bench: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

// The states the rows start from: a critical section, a spin lock and a read/write lock at block A, an SLIST at block
// A whose entries are in block B.
constexpr uint32_t kOff = 0;
void FreeSection() {
  s.Host(s.a + 0x10, 0xFFFFFFFF);
  s.Word(s.a + 0x14, 0);
  s.Word(s.a + 0x18, 0);
}
void OwnedSection() {
  s.Host(s.a + 0x10, 0);
  s.Word(s.a + 0x14, 1);
  s.Word(s.a + 0x18, s.thread);
}
void FreeLock() { s.Word(s.a + kOff, 0); }
void HeldLock() { s.Word(s.a + kOff, s.pcr); }
void Irql0() { s.base[s.pcr + 0x18] = 0; }
void FreeLockIrql0() {
  FreeLock();
  Irql0();
}
void HeldLockIrql2() {
  HeldLock();
  s.base[s.pcr + 0x18] = 2;
}
void FreeRwLock() {
  s.Word(s.a, 0xFFFFFFFF);
  s.Word(s.a + 4, 0);
  s.Word(s.a + 8, 0);
  s.Word(s.a + 0xC, 0);
  s.Word(s.a + 0x34, 0);
}
void HeldRwLock() {
  s.Word(s.a, 0);
  s.Word(s.a + 4, 0);
  s.Word(s.a + 8, 0);
  s.Word(s.a + 0xC, 0);
  s.Word(s.a + 0x34, 0);
}
void SListOfTwo() {
  s.Word(s.b + 0x100, 0);
  s.Word(s.b + 0x108, s.b + 0x100);
  s.Word(s.a, s.b + 0x108);
  s.Word(s.a + 4, 2u << 16 | 7);
}
void TlsBitmap() { s.Word(s.process + 0x30, 0x0000FFFF); }
void Nothing() {}
// A notification event (KEVENT: dispatcher header type 0, signal state at +4, an empty wait list) at block A + 0x900.
constexpr uint32_t kEvent = 0x900;
void EventHeader() {
  s.Word(s.a + kEvent, 0x00000000);
  s.Word(s.a + kEvent + 4, 0);
  s.Word(s.a + kEvent + 8, s.a + kEvent + 8);
  s.Word(s.a + kEvent + 12, s.a + kEvent + 8);
}
void Event(uint32_t state) { s.Word(s.a + kEvent + 4, state); }
void EventClear() { Event(0); }
void EventSet() { Event(1); }

#define ROW(name, direct, reset, args, work) {#name, &__imp__##name, direct, reset, args, work}
#define A(...) {__VA_ARGS__}
#define W(l, st, at) Work{l, st, at, 0}
#define WB(l, st, at, bytes) Work{l, st, at, bytes}
#define WC(l, st, at, bytes, cycles) Work{l, st, at, bytes, cycles}
#define ROWX(name, direct, reset, args, work, check, host) {#name, &__imp__##name, direct, reset, args, work, check, host}
#define ROWC(name, direct, reset, args, work, console) \
  {#name, &__imp__##name, direct, reset, args, work, kConsole, nullptr, nullptr, console}

void HostSystemTime() { g_sink = uint64_t(std::chrono::system_clock::now().time_since_epoch().count()); }

// One notification event made on each side (its handle stored at block B + 0x900 by the reference, + 0x904 by
// Any360), signalled, and a zero time-out at + 0x908.
uint32_t g_reference_event = 0, g_event = 0;

// One file of the host opened on each side on the device "\\Device\\Bench", and its information blocks: a time alone (XAPI's
// SetFileTime), the normal attributes alone (SetFileAttributes), a hidden file's, a position, a mode.
uint32_t g_reference_file = 0, g_file = 0;
std::filesystem::path g_host_file;
constexpr uint32_t kFileIosb = 0xA00, kFileOut = 0xA10, kFileName = 0xB00, kSetTime = 0xC00, kSetNormal = 0xC40, kSetHidden = 0xC80,
                   kSetPosition = 0xCC0, kSetMode = 0xCD0;
constexpr uint64_t kBenchTime = 128539712961234567ull;

void HostSetTime() {
  const uint64_t times[3] = {0, 0, kBenchTime};
  g_sink = sys::HostFileSetBasic(g_host_file, times, 0);
}
void HostStat() {
  uint64_t creation, access, write, size;
  bool directory;
  g_sink = sys::HostFileStat(g_host_file, creation, access, write, size, directory, nullptr);
}

Row HandleRow(Row row, std::initializer_list<uint32_t> rest, uint32_t handle = 0, uint32_t reference_handle = 0) {
  row.own_handle = true;
  row.args[0] = handle ? handle : g_event, row.reference_args[0] = reference_handle ? reference_handle : g_reference_event;
  uint32_t i = 1;
  for (const uint32_t v : rest) row.args[i] = row.reference_args[i] = v, ++i;
  return row;
}

uint64_t DirectSet(Guest g, uint32_t, const uint32_t* a) {
  return sys::Files().SetInformation(g, a[0], a[1], a[2], a[3], a[4]);
}
uint64_t DirectQuery(Guest g, uint32_t, const uint32_t* a) {
  return sys::Files().QueryInformation(g, a[0], a[1], a[2], a[3], a[4]);
}
Row FileRow(const char* name, Function reference, Direct direct, uint32_t info, uint32_t length, uint32_t info_class,
            void (*host)()) {
  return HandleRow({name, reference, direct, Nothing, {}, W(uint8_t(length / 8), uint8_t(length / 8), 0), kR3, host},
                   {s.b + kFileIosb, s.b + info, length, info_class}, g_file, g_reference_file);
}

// The Win32 calls whose arguments the reference reads from other registers than XAPI passes: each side's own.
Row OwnArguments(Row row, std::initializer_list<uint32_t> any360, std::initializer_list<uint32_t> reference) {
  row.own_handle = true;
  std::copy(any360.begin(), any360.end(), row.args);
  std::copy(reference.begin(), reference.end(), row.reference_args);
  return row;
}

std::vector<Row> Rows() {
  const uint32_t lock = s.a, list = s.a, entry = s.b + 0x800;
  const uint32_t kAnsi = s.b + 0x200, kAnsi2 = s.b + 0x280, kWide = s.b + 0x400, kTime = s.b + 0x600, kFields = s.b + 0x700;
  return {
      ROW(KeTlsGetValue, [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { return sys::KeTlsGetValue(g, p, a[0]); },
          Nothing, A(5), W(3, 0, 0)),
      ROW(KeTlsSetValue,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { return sys::KeTlsSetValue(g, p, a[0], a[1]); }, Nothing,
          A(5, 0x12345678), W(2, 1, 0)),
      ROW(KeTlsAlloc, [](Guest g, uint32_t p, const uint32_t*) -> uint64_t { return sys::KeTlsAlloc(g, p); }, TlsBitmap,
          A(), W(4, 2, 0)),
      ROW(KeTlsFree, [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { return sys::KeTlsFree(g, p, a[0]); },
          TlsBitmap, A(20), W(3, 1, 0)),
      ROW(RtlEnterCriticalSection,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { sys::RtlEnterCriticalSection(g, p, a[0]); return 0; },
          FreeSection, A(lock), W(3, 2, 1)),
      ROW(RtlLeaveCriticalSection,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { sys::RtlLeaveCriticalSection(g, p, a[0]); return 0; },
          OwnedSection, A(lock), W(1, 2, 1)),
      ROW(RtlTryEnterCriticalSection,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { return sys::RtlTryEnterCriticalSection(g, p, a[0]); },
          FreeSection, A(lock), W(2, 2, 1)),
      ROW(RtlInitializeCriticalSection,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { sys::RtlInitializeCriticalSection(g, a[0]); return 0; },
          Nothing, A(lock), W(0, 6, 0)),
      ROW(RtlInitializeCriticalSectionAndSpinCount,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t {
            return sys::RtlInitializeCriticalSectionAndSpinCount(g, a[0], a[1]);
          },
          Nothing, A(lock, 4000), W(0, 6, 0)),
      ROW(KeReleaseSpinLockFromRaisedIrql,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { sys::KeReleaseSpinLockFromRaisedIrql(g, a[0]); return 0; },
          HeldLock, A(lock), W(0, 1, 0)),
      ROW(KeAcquireSpinLockAtRaisedIrql,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { sys::KeAcquireSpinLockAtRaisedIrql(g, p, a[0]); return 0; },
          FreeLock, A(lock), W(0, 0, 1)),
      ROW(KeTryToAcquireSpinLockAtRaisedIrql,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t {
            return sys::KeTryToAcquireSpinLockAtRaisedIrql(g, p, a[0]);
          },
          FreeLock, A(lock), W(0, 0, 1)),
      ROW(KfAcquireSpinLock,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { return sys::KfAcquireSpinLock(g, p, a[0]); },
          FreeLockIrql0, A(lock), W(1, 1, 1)),
      ROW(KfReleaseSpinLock,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { sys::KfReleaseSpinLock(g, p, a[0], a[1]); return 0; },
          HeldLockIrql2, A(lock, 0), W(0, 2, 0)),
      ROW(KfLowerIrql, [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { sys::KfLowerIrql(g, p, a[0]); return 0; },
          Nothing, A(0), W(0, 1, 0)),
      ROW(KfRaiseIrql, [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { return sys::KfRaiseIrql(g, p, a[0]); },
          Irql0, A(2), W(1, 1, 0)),
      ROW(KeRaiseIrqlToDpcLevel,
          [](Guest g, uint32_t p, const uint32_t*) -> uint64_t { return sys::KeRaiseIrqlToDpcLevel(g, p); }, Irql0, A(),
          W(1, 1, 0)),
      ROW(KeGetCurrentProcessType,
          [](Guest g, uint32_t p, const uint32_t*) -> uint64_t { return sys::KeGetCurrentProcessType(g, p); }, Nothing, A(),
          W(3, 0, 0)),
      ROW(KeSetCurrentProcessType,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { sys::KeSetCurrentProcessType(g, p, a[0]); return 0; },
          Nothing, A(1), W(3, 1, 0)),
      ROW(KeEnterCriticalRegion,
          [](Guest g, uint32_t p, const uint32_t*) -> uint64_t { sys::KeEnterCriticalRegion(g, p); return 0; }, Nothing,
          A(), W(1, 0, 1)),
      ROW(KeLeaveCriticalRegion,
          [](Guest g, uint32_t p, const uint32_t*) -> uint64_t { sys::KeLeaveCriticalRegion(g, p); return 0; }, Nothing,
          A(), W(1, 0, 1)),
      ROW(KeQueryPerformanceFrequency,
          [](Guest, uint32_t, const uint32_t*) -> uint64_t { return sys::KeQueryPerformanceFrequency(); }, Nothing, A(),
          W(0, 0, 0)),
      ROW(ExTryToAcquireReadWriteLockExclusive,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t {
            return sys::ExTryToAcquireReadWriteLockExclusive(g, p, a[0]);
          },
          FreeRwLock, A(lock), W(1, 1, 2)),
      ROW(ExTryToAcquireReadWriteLockShared,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t {
            return sys::ExTryToAcquireReadWriteLockShared(g, p, a[0]);
          },
          FreeRwLock, A(lock), W(2, 2, 2)),
      ROW(ExAcquireReadWriteLockExclusive,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t {
            sys::ExAcquireReadWriteLockExclusive(g, p, a[0]); return 0;
          },
          FreeRwLock, A(lock), W(1, 1, 2)),
      ROW(ExAcquireReadWriteLockShared,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t {
            sys::ExAcquireReadWriteLockShared(g, p, a[0]); return 0;
          },
          FreeRwLock, A(lock), W(2, 2, 2)),
      ROW(ExReleaseReadWriteLock,
          [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t { sys::ExReleaseReadWriteLock(g, p, a[0]); return 0; },
          HeldRwLock, A(lock), W(3, 1, 2)),
      ROW(InterlockedPushEntrySList,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::InterlockedPushEntrySList(g, a[0], a[1]); },
          SListOfTwo, A(list, entry), W(1, 1, 1)),
      ROW(InterlockedPopEntrySList,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::InterlockedPopEntrySList(g, a[0]); },
          SListOfTwo, A(list), W(2, 0, 1)),
      ROW(InterlockedFlushSList,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::InterlockedFlushSList(g, a[0]); }, SListOfTwo,
          A(list), W(0, 0, 1)),
      ROW(RtlInitAnsiString,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { sys::RtlInitAnsiString(g, a[0], a[1]); return 0; },
          Nothing, A(s.a + 0x100, kAnsi), WB(0, 2, 0, 41)),
      ROW(RtlInitUnicodeString,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { sys::RtlInitUnicodeString(g, a[0], a[1]); return 0; },
          Nothing, A(s.a + 0x100, kWide), WB(0, 2, 0, 82)),
      ROW(RtlNtStatusToDosError,
          [](Guest, uint32_t, const uint32_t* a) -> uint64_t { return sys::RtlNtStatusToDosError(a[0]); }, Nothing,
          A(0xC0000034), W(1, 0, 0)),
      ROW(ExGetXConfigSetting,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::ExGetXConfigSetting(g, a[0], a[1], a[2], a[3], a[4]); },
          Nothing, A(3, 1, s.a + 0x200, 4, s.a + 0x210), W(1, 2, 0)),
      ROW(RtlTimeToTimeFields,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { sys::RtlTimeToTimeFields(g, a[0], a[1]); return 0; },
          Nothing, A(kTime, s.a + 0x300), WC(1, 8, 0, 0, 30)),
      ROW(RtlTimeFieldsToTime,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::RtlTimeFieldsToTime(g, a[0], a[1]); }, Nothing,
          A(kFields, s.a + 0x310), WC(8, 1, 0, 0, 18)),
      ROW(RtlCompareStringN,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::RtlCompareStringN(g, a[0], a[1], a[2], a[3], a[4]); },
          Nothing, A(kAnsi, 40, kAnsi2, 40, 0), WB(0, 0, 0, 80)),
      ROW(RtlFillMemoryUlong,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { sys::RtlFillMemoryUlong(g, a[0], a[1], a[2]); return 0; },
          Nothing, A(s.a + 0x400, 256, 0xDEADBEEF), WB(0, 0, 0, 256)),
      ROW(RtlMultiByteToUnicodeN,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t {
            return sys::RtlMultiByteToUnicodeN(g, a[0], a[1], a[2], a[3], a[4]);
          },
          Nothing, A(s.a + 0x600, 128, s.a + 0x5F0, kAnsi, 40), WB(0, 1, 0, 120)),
      ROW(RtlUnicodeToMultiByteN,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t {
            return sys::RtlUnicodeToMultiByteN(g, a[0], a[1], a[2], a[3], a[4]);
          },
          Nothing, A(s.a + 0x700, 64, s.a + 0x5F0, kWide, 80), WB(0, 1, 0, 120)),
      ROWC(RtlUpcaseUnicodeChar, [](Guest, uint32_t, const uint32_t* a) -> uint64_t { return sys::RtlUpcaseUnicodeChar(a[0]); },
           Nothing, A('a'), W(0, 0, 0), 'A'),
      ROW(RtlComputeCrc32,
          [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::RtlComputeCrc32(g, a[0], a[1], a[2]); }, Nothing,
          A(0, s.b, 256), WC(0, 0, 0, 256, 30)),
      ROWX(KeQuerySystemTime,
           [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { g.Store64(a[0], sys::SystemTime()); return 0; }, Nothing,
           A(s.a + 0x320), W(0, 1, 0), kNone, HostSystemTime),
      ROWC(KeSetEvent, [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::Objects().SetEvent(g, a[0]); },
           EventClear, A(s.a + kEvent, 1, 0), W(1, 1, 1), 0),
      ROWX(KeResetEvent, [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::Objects().ResetEvent(g, a[0]); },
           EventSet, A(s.a + kEvent), W(1, 1, 1), kR3, nullptr),
      ROWX(KeWaitForSingleObject,
           [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t {
             return sys::Objects().WaitForObject(g, a[0], g.Load32(p + 0x100), nullptr, false);
           },
           EventSet, A(s.a + kEvent, 0, 0, 0, 0), W(2, 0, 1), kR3, nullptr),
      HandleRow(ROWX(NtWaitForSingleObjectEx,
                     [](Guest g, uint32_t p, const uint32_t* a) -> uint64_t {
                       const int64_t zero = 0;
                       return sys::Objects().WaitForHandle(g, a[0], g.Load32(p + 0x100), &zero, false);
                     },
                     Nothing, A(), W(4, 0, 1), kR3, nullptr),
                {1, 0, s.b + 0x908}),
      HandleRow(ROWX(NtSetEvent,
                     [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::Objects().NtSetEvent(g, a[0], a[1]); },
                     Nothing, A(), W(3, 1, 1), kR3, nullptr),
                {0}),
      HandleRow(ROWX(NtClearEvent,
                     [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::Objects().NtClearEvent(g, a[0]); },
                     Nothing, A(), W(3, 1, 1), kR3, nullptr),
                {}),
      HandleRow(ROWX(NtPulseEvent,
                     [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::Objects().NtPulseEvent(g, a[0], a[1]); },
                     Nothing, A(), W(3, 1, 1), kR3, nullptr),
                {0}),
      FileRow("NtSetInformationFile (basic, a time)", &__imp__NtSetInformationFile, DirectSet, kSetTime, 40, 4, HostSetTime),
      FileRow("NtSetInformationFile (basic, normal)", &__imp__NtSetInformationFile, DirectSet, kSetNormal, 40, 4, HostStat),
      FileRow("NtSetInformationFile (position)", &__imp__NtSetInformationFile, DirectSet, kSetPosition, 8, 14, nullptr),
      FileRow("NtSetInformationFile (mode)", &__imp__NtSetInformationFile, DirectSet, kSetMode, 4, 16, nullptr),
      FileRow("NtQueryInformationFile (network open)", &__imp__NtQueryInformationFile, DirectQuery, kFileOut, 56, 34, HostStat),
      FileRow("NtQueryInformationFile (position)", &__imp__NtQueryInformationFile, DirectQuery, kFileOut, 8, 14, nullptr),
      ROWX(NtQueryFullAttributesFile,
           [](Guest g, uint32_t, const uint32_t* a) -> uint64_t { return sys::Files().QueryFullAttributes(g, a[0], a[1]); },
           Nothing, A(s.b + kFileName, s.b + kFileOut), W(0, 0, 0), kR3, HostStat),
      OwnArguments(ROWX(SetFilePointerEx,
                        [](Guest g, uint32_t, const uint32_t* a) -> uint64_t {
                          return sys::Files().Win32SetFilePointerEx(g, a[0], a[1], a[2], a[3]);
                        },
                        Nothing, A(), W(0, 1, 0), kR3, nullptr),
                   {g_file, 8, s.b + kFileOut, 0}, {g_reference_file, 0, 8, s.b + kFileOut, 0}),
      OwnArguments(ROWX(SetFileTime,
                        [](Guest g, uint32_t, const uint32_t* a) -> uint64_t {
                          return sys::Files().Win32SetFileTime(g, a[0], a[1], a[2], a[3]);
                        },
                        Nothing, A(), W(1, 0, 0), kR3, HostSetTime),
                   {g_file, 0, 0, s.b + kSetTime + 16}, {g_reference_file, 0, 0, s.b + kSetTime + 16}),
      OwnArguments(ROWX(GetFileAttributesExA,
                        [](Guest g, uint32_t, const uint32_t* a) -> uint64_t {
                          return sys::Files().Win32GetFileAttributesEx(g, a[0], a[2]);
                        },
                        Nothing, A(), W(3, 5, 0), kR3, HostStat),
                   {s.b + kFileName + 32, 0, s.b + kFileOut}, {0, s.b + kFileName + 32, s.b + kFileOut}),
      ROWX(CompareFileTime,
           [](Guest g, uint32_t, const uint32_t* a) -> uint64_t {
             const uint64_t x = g.Load64(a[0]);
             const uint64_t y = g.Load64(a[1]);
             return x < y ? 0xFFFFFFFF : x > y ? 1 : 0;
           },
           Nothing, A(s.b + kSetTime + 16, s.b + kSetTime + 16), W(2, 0, 0), kR3, nullptr),
      FileRow("NtSetInformationFile (basic, hidden)", &__imp__NtSetInformationFile, DirectSet, kSetHidden, 40, 4, HostSetTime),
      FileRow("NtQueryInformationFile (network open, hidden)", &__imp__NtQueryInformationFile, DirectQuery, kFileOut, 56, 34, HostStat),
  };
}

uint32_t g_repeats = 9;
const char* g_only = nullptr;
constexpr uint32_t kCalls = 20000;

extern "C" void NoopAdapter(PPCContext&, uint8_t*) {}
uint64_t NoopDirect(Guest, uint32_t, const uint32_t*) { return 0; }

struct Measure {
  double ns = 1e30, bytes = 0, allocations = 0;
};

[[gnu::noinline]] Measure TimeAbi(Function f, const Row& row, PPCContext& ctx, uint8_t* base) {
  Measure m;
  uint64_t calls = 0, bytes = 0, count = 0;
  const uint32_t* args = ArgsFor(row, f);
  for (uint32_t r = 0; r < g_repeats; ++r) {
    const AllocCounts before = ThreadAllocations();
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < kCalls; ++i) {
      row.reset();
      ctx.r3.u64 = args[0], ctx.r4.u64 = args[1], ctx.r5.u64 = args[2], ctx.r6.u64 = args[3];
      ctx.r7.u64 = args[4], ctx.r8.u64 = args[5];
      f(ctx, base);
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kCalls;
    const AllocCounts spent = ThreadAllocations() - before;
    calls += kCalls, bytes += spent.bytes, count += spent.count;
    m.ns = std::min(m.ns, ns);
  }
  m.bytes = double(bytes) / double(calls), m.allocations = double(count) / double(calls);
  return m;
}

[[gnu::noinline]] double TimeDirect(Direct f, const Row& row, Guest g) {
  double best = 1e30;
  for (uint32_t r = 0; r < g_repeats; ++r) {
    uint64_t sink = 0;
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < kCalls; ++i) {
      row.reset();
      sink += f(g, s.pcr, row.args);
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kCalls;
    g_sink = sink;
    best = std::min(best, ns);
  }
  return best;
}

// Host costs measured bare: the core's cycle (a chain of dependent adds), one uncontended locked compare-and-swap on a
// line this core owns (a stream of them: their throughput).
double g_cycle_ns = 0, g_atomic_ns = 0;

void MeasureHost() {
  constexpr uint64_t kAdds = 200'000'000;
  double best = 1e30;
  for (int r = 0; r < 5; ++r) {
    uint64_t x = 0;
    const auto start = std::chrono::steady_clock::now();
    for (uint64_t i = 0; i < kAdds; i += 8) {
      asm volatile("add $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\t"
                   "add $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0"
                   : "+r"(x));
    }
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count());
    g_sink = x;
  }
  g_cycle_ns = best / double(kAdds);
  std::atomic<uint32_t> word{0};
  best = 1e30;
  for (int r = 0; r < 9; ++r) {
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < 1'000'000; ++i) {
      uint32_t expected = 0;
      word.compare_exchange_strong(expected, 0);
    }
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count());
  }
  g_atomic_ns = best / 1e6;
}

double WorkNs(const Work& w) {
  const double cycles =
      std::max({w.loads / 3.0, w.stores / 2.0, (w.loads + w.stores) / 3.0, w.bytes / 64.0, double(w.cycles)});
  return std::max(cycles * g_cycle_ns, w.atomics * g_atomic_ns);
}

double TimeHost(void (*host)()) {
  if (!host) return 0;
  double best = 1e30;
  for (uint32_t r = 0; r < g_repeats; ++r) {
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < kCalls; ++i) host();
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kCalls);
  }
  return best;
}

struct Snapshot {
  std::vector<uint8_t> a, b, pcr, thread, process, tls;
  uint64_t r3 = 0;
};
void Capture(Snapshot& out) {
  auto take = [](std::vector<uint8_t>& v, uint32_t at, uint32_t size) { v.assign(s.base + at, s.base + at + size); };
  take(out.a, s.a, kBlockSize), take(out.b, s.b, kBlockSize), take(out.pcr, s.pcr, kPcrSize);
  take(out.thread, s.thread, kThreadSize), take(out.process, s.process, kProcessSize), take(out.tls, s.tls, 0x1000);
}
void Restore(const Snapshot& in) {
  auto put = [](const std::vector<uint8_t>& v, uint32_t at) { std::memcpy(s.base + at, v.data(), v.size()); };
  put(in.a, s.a), put(in.b, s.b), put(in.pcr, s.pcr), put(in.thread, s.thread), put(in.process, s.process), put(in.tls, s.tls);
}
bool Same(const Snapshot& x, const Snapshot& y) {
  return x.r3 == y.r3 && x.a == y.a && x.b == y.b && x.pcr == y.pcr && x.thread == y.thread && x.process == y.process &&
         x.tls == y.tls;
}

int g_failures = -1;

void Entry(PPCContext& ctx, uint8_t* base) {
  auto* runtime = rex::Runtime::instance();
  s.base = base;
  s.a = runtime->memory()->SystemHeapAlloc(kBlockSize, 0x1000);
  s.b = runtime->memory()->SystemHeapAlloc(kBlockSize, 0x1000);
  s.pcr = ctx.r13.u32;
  s.thread = s.Read(s.pcr + 0x100);
  s.process = s.Read(s.thread + 0x84);
  s.tls = s.Read(s.thread + 0x68);
  std::memset(base + s.a, 0, kBlockSize);
  std::memset(base + s.b, 0, kBlockSize);
  const Guest g{base};
  sys::Objects().SetGuest(g);
  // Two equal 40-character strings, the same text in UTF-16 (big-endian), a time and valid time fields.
  for (uint32_t i = 0; i < 40; ++i) {
    const char c = char('a' + i % 26);
    base[s.b + 0x200 + i] = base[s.b + 0x280 + i] = uint8_t(c);
    g.Store16(s.b + 0x400 + 2 * i, uint16_t(c));
  }
  g.Store64(s.b + 0x600, 132514560000000000ull + 123456789);
  const uint16_t fields[8] = {2020, 12, 10, 11, 42, 7, 250, 4};
  for (uint32_t i = 0; i < 8; ++i) g.Store16(s.b + 0x700 + 2 * i, fields[i]);
  for (uint32_t i = 0; i < 256; ++i) base[s.b + i] = uint8_t(i * 131 + 7);
  const uint64_t saved[] = {ctx.r3.u64, ctx.r4.u64, ctx.r5.u64, ctx.r6.u64};
  MeasureHost();

  EventHeader();
  sys::Objects().SetKernelHeap(runtime->memory()->SystemHeapAlloc(0x10000, 0x1000), 0x10000);
  {
    const uint32_t out = s.b + 0x900;
    ctx.r3.u64 = out, ctx.r4.u64 = 0, ctx.r5.u64 = 0, ctx.r6.u64 = 1;
    __imp__NtCreateEvent(ctx, base);
    ctx.r3.u64 = out + 4, ctx.r4.u64 = 0, ctx.r5.u64 = 0, ctx.r6.u64 = 1;
    Native("NtCreateEvent")(ctx, base);
    g_reference_event = g.Load32(out), g_event = g.Load32(out + 4);
    g.Store64(s.b + 0x908, 0);
  }
  {
    g_host_file = std::filesystem::temp_directory_path() / "any360-sys-kernel-bench" / "files" / "file.bin";
    std::filesystem::create_directories(g_host_file.parent_path());
    std::ofstream(g_host_file, std::ios::binary) << "sixteen bytes in";
    auto device = std::make_unique<rex::filesystem::HostPathDevice>("\\Device\\Bench", g_host_file.parent_path(), false);
    if (!device->Initialize() || !runtime->file_system()->RegisterDevice(std::move(device))) {
      std::printf("sys_kernel_bench: the reference has no file device\n");
    }
    sys::Files().Mount("\\Device\\Bench", g_host_file.parent_path(), false);
    const uint32_t at = s.b + kFileName;
    const std::string name = "\\Device\\Bench\\file.bin";
    g.Store32(at, 0), g.Store32(at + 4, at + 16), g.Store32(at + 8, 0x40);
    g.Store16(at + 16, uint16_t(name.size())), g.Store16(at + 18, uint16_t(name.size())), g.Store32(at + 20, at + 32);
    std::memcpy(base + at + 32, name.data(), name.size());
    const auto open = [&](Function f, uint32_t out) {
      ctx.r3.u64 = out, ctx.r4.u64 = 0xC0000000, ctx.r5.u64 = at, ctx.r6.u64 = s.b + kFileIosb, ctx.r7.u64 = 0, ctx.r8.u64 = 0x60;
      f(ctx, base);
      if (ctx.r3.u32) std::printf("sys_kernel_bench: the file does not open (%08X)\n", ctx.r3.u32);
      return g.Load32(out);
    };
    g_reference_file = open(&__imp__NtOpenFile, s.b + 0x910);
    g_file = open(Native("NtOpenFile"), s.b + 0x914);
    g.Store64(s.b + kSetTime + 16, kBenchTime);
    g.Store32(s.b + kSetNormal + 32, 0x80);
    g.Store32(s.b + kSetHidden + 32, 0x82);
    g.Store64(s.b + kSetPosition, 8);
    g.Store32(s.b + kSetMode, 0x20);
  }
  std::vector<Row> rows = Rows();
  for (Row& row : rows) row.adapter = Native(std::string(row.name, std::strcspn(row.name, " ")).c_str());

  std::printf("sys_kernel_bench: xboxkrnl calls with the reference kernel running (tool mode, a guest thread), ns a call "
              "(fastest of %u runs of %u calls); original = the reference runtime's __imp__; speed = original / Any360\n",
              g_repeats, kCalls);
  std::printf("host: cycle %.3f ns (%.2f GHz), locked compare-and-swap %.2f ns\n", g_cycle_ns, 1.0 / g_cycle_ns, g_atomic_ns);
  std::printf("  call                                     |   original |     Any360    B/call  allocs |     speed\n");
  struct Result {
    const Row* row;
    double original, any360, direct, floor_abi, floor_direct, host;
  };
  std::vector<Result> results;
  int failures = 0;
  for (const Row& row : rows) {
    if (g_only && !std::strstr(row.name, g_only)) continue;
    std::printf("  %-40s | checking\r", row.name);
    // Same answer on every side, from the same state.
    row.reset();
    Snapshot initial, reference, adapter, direct;
    Capture(initial);
    auto run = [&](Function f, Snapshot& out) {
      Restore(initial);
      const uint32_t* args = ArgsFor(row, f);
      ctx.r3.u64 = args[0], ctx.r4.u64 = args[1], ctx.r5.u64 = args[2], ctx.r6.u64 = args[3];
      ctx.r7.u64 = args[4], ctx.r8.u64 = args[5];
      f(ctx, base);
      Capture(out);
      out.r3 = ctx.r3.u64;
    };
    run(row.reference, reference);
    run(row.adapter, adapter);
    Restore(initial);
    direct.r3 = row.direct(g, s.pcr, row.args);
    Capture(direct);
    const uint64_t direct_r3 = direct.r3;
    direct.r3 = adapter.r3;  // a void call leaves r3 as it was on the ABI sides
    const bool differ = row.check == kFull       ? !Same(reference, adapter) || !Same(direct, adapter)
                        : row.check == kR3       ? reference.r3 != adapter.r3
                        : row.check == kConsole ? adapter.r3 != row.console || direct_r3 != row.console
                                                 : false;
    if (row.check == kConsole && reference.r3 != row.console)
      std::printf("  %-40s | original answers %#llx, the console %#llx\n", row.name, (unsigned long long)reference.r3,
                  (unsigned long long)row.console);
    if (differ) {
      std::printf("  %-40s | answers differ (r3 original %#llx, Any360 %#llx)\n", row.name,
                  (unsigned long long)reference.r3, (unsigned long long)adapter.r3);
      ++failures;
    }
    Restore(initial);

    const Measure original = TimeAbi(row.reference, row, ctx, base);
    const Measure any360 = TimeAbi(row.adapter, row, ctx, base);
    const Measure floor_abi = TimeAbi(&NoopAdapter, row, ctx, base);
    const double direct_ns = TimeDirect(row.direct, row, g), floor_direct = TimeDirect(&NoopDirect, row, g);
    Restore(initial);
    std::printf("  %-40s | %10.1f | %10.1f %9.1f %7.2f | %8.1fx\n", row.name, original.ns, any360.ns, any360.bytes,
                any360.allocations, original.ns / any360.ns);
    results.push_back({&row, original.ns, any360.ns, direct_ns, floor_abi.ns, floor_direct, TimeHost(row.host)});
  }

  std::printf("\nbounds: bound = max(floor, essential accesses at the issue rates or the work's own chain in cycles, locked RMWs x %.2f ns, the host operation it needs timed bare); %% of bound = "
              "bound / measured; ceiling = original / bound (the most any implementation gains here)\n",
              g_atomic_ns);
  std::printf("  call                                     | path   |  measured |    floor |     work |    bound | %% of bound |"
              "  ceiling |   speed | verdict\n");
  for (const Result& r : results) {
    const double work = std::max(WorkNs(r.row->work), r.host);
    auto line = [&](const char* path, double measured, double floor) {
      const double bound = std::max(floor, work), speed = r.original / measured, ceiling = r.original / bound;
      const double share = 100.0 * bound / measured;
      const char* verdict = speed >= 100 ? "100x" : ceiling < 100 && share >= 75 ? "limit" : "open";
      std::printf("  %-40s | %-6s | %9.2f | %8.2f | %8.2f | %8.2f | %9.0f%% | %7.1fx | %6.1fx | %s\n", r.row->name, path,
                  measured, floor, work, bound, share, ceiling, speed, verdict);
    };
    line("abi", r.any360, r.floor_abi);
    line("direct", r.direct, r.floor_direct);
  }
  std::printf("sys_kernel_bench: %zu calls, %d answering differently\n", results.size(), failures);
  std::fflush(stdout);
  ctx.r3.u64 = saved[0], ctx.r4.u64 = saved[1], ctx.r5.u64 = saved[2], ctx.r6.u64 = saved[3];
  g_failures = failures;
}

std::atomic<bool> g_done{false};
void EntryAndSignal(PPCContext& ctx, uint8_t* base) {
  Entry(ctx, base);
  g_done = true;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc > 1) g_repeats = std::max(1, std::atoi(argv[1]));
  if (argc > 2) g_only = argv[2];
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360-sys-kernel-bench";
  std::filesystem::create_directories(root);
  rex::Runtime runtime(root);
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != 0) {
    std::printf("sys_kernel_bench: the reference runtime did not set up\n");
    return 2;
  }
  auto* dispatcher = runtime.function_dispatcher();
  if (!dispatcher->InitializeFunctionTable(kEntry, 0x10000, kEntry, 0x20000, true) ||
      !dispatcher->SetFunction(kEntry, &EntryAndSignal)) {
    std::printf("sys_kernel_bench: cannot register the entry function\n");
    return 2;
  }
  auto thread = rex::system::make_object<rex::system::XThread>(runtime.kernel_state(), 256 * 1024, 0, kEntry, 0, 0, true, true);
  if (thread->Create() != 0) {
    std::printf("sys_kernel_bench: cannot create the guest thread\n");
    return 2;
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(10);
  while (!g_done && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  std::fflush(stdout);
  std::_Exit(!g_done ? 3 : g_failures ? 1 : 0);
}
