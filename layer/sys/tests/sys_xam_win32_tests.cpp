// xam_win32.h's calls against the documented Win32 contracts: every returned value, byte written and last error, the
// bytes around each destination, the refused calls, the handles left and the host heap.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/objects.h"
#include "any360/sys/time_base.h"
#include "any360/sys/win32.h"
#include "any360/sys/xam_win32.h"
#include "guest_memory.h"

#if defined(_WIN32)
#undef CreateMutant
#undef CreateSemaphore
#endif

namespace {

using namespace any360::sys;

int g_failures = 0;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kThread = 0x40001000, kOtherThread = 0x40002000, kScratch = 0x40003000, kName = 0x40004000,
                   kName2 = 0x40004200, kA = 0x40010000, kB = 0x40011000, kOverlapped = 0x40012000, kOut = 0x40012100,
                   kHeap = 0x40100000;
constexpr uint8_t kFill = 0xEE;
constexpr uint32_t kSentinel = 0xABCD;

Guest G() { return Guest{any360::test::GuestMemory::Get().base()}; }

void Clear() {
  any360::test::GuestMemory::Get().Fill(kA, kHeap - kA, kFill);
  SetWin32LastError(G(), kThread, kSentinel);
}

uint32_t Error() { return Win32LastError(G(), kThread); }
void Reset() { SetWin32LastError(G(), kThread, kSentinel); }

bool Filled(uint32_t at, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) {
    if (G().Load8(at + i) != kFill) return false;
  }
  return true;
}

void Narrow(uint32_t at, const char* text) { std::memcpy(G().host(at), text, std::strlen(text) + 1); }
void Wide(uint32_t at, const std::u16string& text) {
  for (uint32_t i = 0; i <= text.size(); ++i) G().Store16(at + 2 * i, text.c_str()[i]);
}
bool Is(uint32_t at, const char* text) { return std::memcmp(G().host(at), text, std::strlen(text) + 1) == 0; }
bool IsWide(uint32_t at, const std::u16string& text) {
  for (uint32_t i = 0; i <= text.size(); ++i) {
    if (G().Load16(at + 2 * i) != text.c_str()[i]) return false;
  }
  return true;
}

void Strings() {
  const Guest g = G();
  Clear();
  Narrow(kA, "abc");
  CHECK(Win32LstrlenA(g, kA) == 3 && Win32LstrlenA(g, 0) == 0);
  CHECK(Win32LstrcpyA(g, kB, kA) == kB && Is(kB, "abc") && Filled(kB + 4, 8));
  CHECK(Win32LstrcatA(g, kB, kA) == kB && Is(kB, "abcabc") && Filled(kB + 7, 8));
  CHECK(Win32LstrcpyA(g, 0, kA) == 0 && Win32LstrcpyA(g, kB, 0) == 0 && Is(kB, "abcabc"));
  CHECK(Win32LstrcatA(g, 0, kA) == 0 && Win32LstrcatA(g, kB, 0) == 0 && Is(kB, "abcabc"));

  Clear();
  Narrow(kA, "abcdef");
  CHECK(Win32LstrcpynA(g, kB, kA, 4) == kB && Is(kB, "abc") && Filled(kB + 4, 8));
  CHECK(Win32LstrcpynA(g, kB, kA, 100) == kB && Is(kB, "abcdef") && Filled(kB + 7, 8));
  Clear();
  Narrow(kA, "abcdef");
  CHECK(Win32LstrcpynA(g, kB, kA, 1) == kB && g.Load8(kB) == 0 && Filled(kB + 1, 8));
  Clear();
  CHECK(Win32LstrcpynA(g, kB, kA, 0) == kB && Win32LstrcpynA(g, kB, kA, 0x80000000u) == kB && Filled(kB, 8));
  CHECK(Win32LstrcpynA(g, 0, kA, 4) == 0 && Win32LstrcpynA(g, kB, 0, 4) == 0 && Filled(kB, 8));

  for (const uint32_t offset : {0u, 1u}) {
    Clear();
    const uint32_t a = kA + offset, b = kB + offset;
    const std::u16string text = u"ab\u00E9\u4E2Dcdefghij";
    Wide(a, text);
    CHECK(Win32LstrcpyW(g, b, a) == b && IsWide(b, text) && Filled(b + 2 * uint32_t(text.size() + 1), 8));
    CHECK(Win32LstrcatW(g, b, a) == b && IsWide(b, text + text) && Filled(b + 2 * uint32_t(2 * text.size() + 1), 8));
    Clear();
    Wide(a, text);
    CHECK(Win32LstrcpynW(g, b, a, 3) == b && IsWide(b, u"ab") && Filled(b + 6, 8));
    CHECK(Win32LstrcpynW(g, b, a, 100) == b && IsWide(b, text));
  }
  Clear();
  CHECK(Win32LstrcpynW(g, kB, kA, 0) == kB && Filled(kB, 8));
  CHECK(Win32LstrcpyW(g, 0, kA) == 0 && Win32LstrcpyW(g, kB, 0) == 0 && Win32LstrcatW(g, 0, kA) == 0 &&
        Win32LstrcatW(g, kB, 0) == 0 && Win32LstrcpynW(g, 0, kA, 4) == 0 && Win32LstrcpynW(g, kB, 0, 4) == 0 &&
        Filled(kB, 8));
  CHECK(Error() == kSentinel);
}

void Events() {
  const Guest g = G();
  Clear();
  const uint32_t manual = Win32CreateEvent(g, kThread, 1, 1, 0, kScratch);
  CHECK(manual != 0 && Error() == 0);
  uint32_t object = Objects().Lookup(manual);
  CHECK(g.Load8(object) == kNotificationEvent && g.Load32(object + 4) == 1);
  Reset();
  CHECK(Win32ResetEvent(g, kThread, manual) == 1 && g.Load32(object + 4) == 0 && Error() == kSentinel);
  CHECK(Win32SetEvent(g, kThread, manual) == 1 && g.Load32(object + 4) == 1 && Error() == kSentinel);
  const uint32_t automatic = Win32CreateEvent(g, kThread, 0, 0, 0, kScratch);
  object = Objects().Lookup(automatic);
  CHECK(g.Load8(object) == kSynchronizationEvent && g.Load32(object + 4) == 0);

  Narrow(kName, "xam_win32_event_with_a_long_name");
  const uint32_t named = Win32CreateEvent(g, kThread, 1, 0, kName, kScratch);
  CHECK(named != 0 && Error() == 0);
  Reset();
  const uint32_t again = Win32CreateEvent(g, kThread, 0, 1, kName, kScratch);
  CHECK(again != 0 && again != named && Objects().Lookup(again) == Objects().Lookup(named) && Error() == 183);
  CHECK(g.Load32(Objects().Lookup(named) + 4) == 0);
  CHECK(Win32CreateMutex(g, kThread, 0, kName, kScratch) == 0 && Error() == 6);
  CHECK(Win32CreateWaitableTimer(g, kThread, 0, kName, kScratch) == 0 && Error() == 6);
  Reset();
  CHECK(Win32OpenMutex(g, kThread, kName, kScratch) == 0 && Error() == 6);

  std::string long_name(kWin32NameLimit + 1, 'n');
  Narrow(kName2, long_name.c_str());
  CHECK(Win32CreateEvent(g, kThread, 0, 0, kName2, kScratch) == 0 && Error() == 87);
  long_name.resize(kWin32NameLimit);
  Narrow(kName2, long_name.c_str());
  const uint32_t longest = Win32CreateEvent(g, kThread, 0, 0, kName2, kScratch);
  CHECK(longest != 0 && Error() == 0);

  Reset();
  CHECK(Win32SetEvent(g, kThread, 0) == 0 && Error() == 6);
  CHECK(Win32ResetEvent(g, kThread, 0) == 0 && Error() == 6);
  const uint32_t mutex = Win32CreateMutex(g, kThread, 0, 0, kScratch);
  CHECK(Win32SetEvent(g, kThread, mutex) == 0 && Error() == 6);
  CHECK(Win32ResetEvent(g, kThread, mutex) == 0 && Error() == 6);
  CHECK(g.Load32(Objects().Lookup(mutex) + 4) == 1);
  for (const uint32_t handle : {manual, automatic, named, again, longest, mutex}) CHECK(Objects().Close(handle) == 0);
  Reset();
  CHECK(Win32SetEvent(g, kThread, manual) == 0 && Error() == 6);
}

void Mutexes() {
  const Guest g = G();
  Clear();
  const uint32_t owned = Win32CreateMutex(g, kThread, 1, 0, kScratch);
  CHECK(owned != 0 && Error() == 0 && g.Load32(Objects().Lookup(owned) + kMutantOwner) == kThread);
  Reset();
  CHECK(Win32ReleaseMutex(g, kThread, owned) == 1 && Error() == kSentinel);
  CHECK(Win32ReleaseMutex(g, kThread, owned) == 0 && Error() == 288);
  const uint32_t theirs = Win32CreateMutex(g, kOtherThread, 1, 0, kScratch);
  Reset();
  CHECK(Win32ReleaseMutex(g, kThread, theirs) == 0 && Error() == 288);
  CHECK(Win32ReleaseMutex(g, kThread, 0) == 0 && Error() == 6);

  Narrow(kName, "xam_win32_mutex");
  Reset();
  CHECK(Win32OpenMutex(g, kThread, kName, kScratch) == 0 && Error() == 2);
  CHECK(Win32OpenMutex(g, kThread, 0, kScratch) == 0 && Error() == 87);
  const uint32_t named = Win32CreateMutex(g, kThread, 0, kName, kScratch);
  Reset();
  const uint32_t opened = Win32OpenMutex(g, kThread, kName, kScratch);
  CHECK(opened != 0 && Objects().Lookup(opened) == Objects().Lookup(named) && Error() == kSentinel);
  const uint32_t again = Win32CreateMutex(g, kThread, 1, kName, kScratch);
  CHECK(again != 0 && Error() == 183 && g.Load32(Objects().Lookup(named) + kMutantOwner) == 0);
  for (const uint32_t handle : {owned, theirs, named, opened, again}) CHECK(Objects().Close(handle) == 0);
}

void Timers() {
  const Guest g = G();
  Clear();
  const uint32_t manual = Win32CreateWaitableTimer(g, kThread, 1, 0, kScratch);
  CHECK(manual != 0 && Error() == 0 && g.Load8(Objects().Lookup(manual)) == kNotificationTimer);
  const uint32_t automatic = Win32CreateWaitableTimer(g, kThread, 0, 0, kScratch);
  CHECK(g.Load8(Objects().Lookup(automatic)) == kSynchronizationTimer);
  g.Store64(kOut, uint64_t(-600'000'000ll));
  Reset();
  CHECK(Win32SetWaitableTimer(g, kThread, manual, kOut, 0, 0, 0, 0) == 1 && Error() == kSentinel);
  CHECK(Win32SetWaitableTimer(g, kThread, manual, kOut, 1000, 0, 0, 1) == 1 && Error() == 50);
  Reset();
  CHECK(Win32CancelWaitableTimer(g, kThread, manual) == 1 && Error() == kSentinel);
  CHECK(Win32SetWaitableTimer(g, kThread, manual, 0, 0, 0, 0, 0) == 0 && Error() == 87);
  Reset();
  CHECK(Win32SetWaitableTimer(g, kThread, manual, kOut, 0xFFFFFFFFu, 0, 0, 0) == 0 && Error() == 87);
  CHECK(Win32SetWaitableTimer(g, kThread, 0, kOut, 0, 0, 0, 0) == 0 && Error() == 6);
  Reset();
  CHECK(Win32CancelWaitableTimer(g, kThread, 0) == 0 && Error() == 6);
  const uint32_t event = Win32CreateEvent(g, kThread, 1, 0, 0, kScratch);
  Reset();
  CHECK(Win32CancelWaitableTimer(g, kThread, event) == 0 && Error() == 6);
  Reset();
  CHECK(Win32SetWaitableTimer(g, kThread, event, kOut, 0, 0, 0, 0) == 0 && Error() == 6);

  g.Store64(kOut, uint64_t(-1ll));
  CHECK(Win32SetWaitableTimer(g, kThread, manual, kOut, 0, 0, 0, 0) == 1);
  const int64_t second = -10'000'000;
  CHECK(Objects().WaitForHandle(g, manual, kThread, &second) == 0);
  for (const uint32_t handle : {manual, automatic, event}) CHECK(Objects().Close(handle) == 0);
}

void Duplicates() {
  const Guest g = G();
  Clear();
  const uint32_t event = Win32CreateEvent(g, kThread, 1, 0, 0, kScratch);
  const uint32_t object = Objects().Lookup(event);
  Reset();
  CHECK(Win32DuplicateHandle(g, kThread, event, 0xFFFFFFFF, kOut, 2) == 1 && Error() == kSentinel);
  const uint32_t copy = g.Load32(kOut);
  CHECK(copy != event && Objects().Lookup(copy) == object && Filled(kOut + 4, 4));
  CHECK(Win32DuplicateHandle(g, kThread, copy, 0xFFFFFFFF, kOut, 1) == 1);
  const uint32_t moved = g.Load32(kOut);
  CHECK(Objects().Lookup(moved) == object && Objects().Lookup(copy) == 0);
  CHECK(Win32DuplicateHandle(g, kThread, moved, 0, kOut, 0) == 0 && Error() == 87);
  CHECK(Objects().Lookup(moved) == object);
  Reset();
  CHECK(Win32DuplicateHandle(g, kThread, moved, 0, 0, 1) == 1 && Objects().Lookup(moved) == 0);
  CHECK(Error() == kSentinel);
  CHECK(Win32DuplicateHandle(g, kThread, moved, 0, 0, 1) == 0 && Error() == 6);
  Reset();
  CHECK(Win32DuplicateHandle(g, kThread, moved, 0xFFFFFFFF, kOut, 0) == 0 && Error() == 6);
  const uint32_t thread_object = Objects().AllocateObject(32);
  CHECK(Win32DuplicateHandle(g, thread_object, kCurrentThreadHandle, 0xFFFFFFFF, kOut, 0) == 1);
  CHECK(Objects().Lookup(g.Load32(kOut)) == thread_object);
  CHECK(Objects().Close(g.Load32(kOut)) == 0 && Objects().Close(event) == 0);
  Reset();
  CHECK(Win32DuplicateHandle(g, 0, kCurrentThreadHandle, 0xFFFFFFFF, kOut, 0) == 0);
}

uint32_t g_waited_handle = 0;
uint32_t g_completion = 0;

uint32_t Complete(Guest g, uint32_t handle, uint32_t) {
  g_waited_handle = handle;
  if (g_completion != 0x103) {
    g.Store32(kOverlapped, g_completion);
    g.Store32(kOverlapped + 4, 77);
  }
  return 0;
}
uint32_t BadHandle(Guest, uint32_t, uint32_t) { return kStatusInvalidHandle; }

void Overlapped() {
  const Guest g = G();
  auto pending = [&](uint32_t event) {
    Clear();
    g.Store32(kOverlapped, 0x103);
    g.Store32(kOverlapped + 4, 0);
    g.Store32(kOverlapped + 16, event);
  };
  pending(0x1234);
  g_completion = 0;
  g_waited_handle = 0;
  CHECK(Win32GetOverlappedResult(g, kThread, 9, kOverlapped, kOut, 0, &Complete) == 0 && Error() == 996);
  CHECK(Filled(kOut, 4) && g_waited_handle == 0);
  Reset();
  CHECK(Win32GetOverlappedResult(g, kThread, 9, kOverlapped, kOut, 1, &Complete) == 1 && Error() == kSentinel);
  CHECK(g_waited_handle == 0x1234 && g.Load32(kOut) == 77 && Filled(kOut + 4, 4));
  CHECK(Win32GetOverlappedResult(g, kThread, 9, kOverlapped, kOut, 0, &Complete) == 1);
  pending(0);
  CHECK(Win32GetOverlappedResult(g, kThread, 9, kOverlapped, kOut, 1, &Complete) == 1 && g_waited_handle == 9);
  pending(0);
  g_completion = 0x103;
  CHECK(Win32GetOverlappedResult(g, kThread, 9, kOverlapped, kOut, 1, &Complete) == 0 && Error() == 996);
  CHECK(Filled(kOut, 4));
  pending(0);
  CHECK(Win32GetOverlappedResult(g, kThread, 9, kOverlapped, kOut, 1, &BadHandle) == 0 && Error() == 6);
  pending(0);
  g_completion = 0xC0000011;  // STATUS_END_OF_FILE: ERROR_HANDLE_EOF
  CHECK(Win32GetOverlappedResult(g, kThread, 9, kOverlapped, kOut, 1, &Complete) == 0 && Error() == 38);
  CHECK(g.Load32(kOut) == 77);
  Reset();
  CHECK(Win32GetOverlappedResult(g, kThread, 9, 0, kOut, 0, &Complete) == 0 && Error() == 87);
  CHECK(Win32GetOverlappedResult(g, kThread, 9, kOverlapped, 0, 0, &Complete) == 0 && Error() == 87);
}

void SystemTimeAt(const Guest g, uint32_t at, const uint16_t (&fields)[8]) {
  for (uint32_t i = 0; i < 8; ++i) g.Store16(at + 2 * i, fields[i]);
}

bool SystemTimeIs(uint32_t at, const uint16_t (&fields)[8]) {
  for (uint32_t i = 0; i < 8; ++i) {
    if (G().Load16(at + 2 * i) != fields[i]) return false;
  }
  return true;
}

void Times() {
  const Guest g = G();
  Clear();
  // 1601-01-01 (a Monday) is 0; 1970-01-01 (a Thursday) is 116444736000000000 (FILETIME's definition).
  SystemTimeAt(g, kA, {1970, 1, 0, 1, 0, 0, 0, 0});
  CHECK(Win32SystemTimeToFileTime(g, kThread, kA, kOut) == 1 && g.Load64(kOut) == 116444736000000000ull);
  CHECK(g.Load32(kOut) == 0x019DB1DE && g.Load32(kOut + 4) == 0xD53E8000 && Filled(kOut + 8, 8));
  CHECK(Win32FileTimeToSystemTime(g, kThread, kOut, kB) == 1 && SystemTimeIs(kB, {1970, 1, 4, 1, 0, 0, 0, 0}));
  CHECK(Filled(kB + 16, 8));
  g.Store64(kOut, 0);
  CHECK(Win32FileTimeToSystemTime(g, kThread, kOut, kB) == 1 && SystemTimeIs(kB, {1601, 1, 1, 1, 0, 0, 0, 0}));
  SystemTimeAt(g, kA, {2024, 2, 6, 29, 23, 59, 59, 999});
  CHECK(Win32SystemTimeToFileTime(g, kThread, kA, kOut) == 1);
  CHECK(Win32FileTimeToSystemTime(g, kThread, kOut, kB) == 1 && SystemTimeIs(kB, {2024, 2, 4, 29, 23, 59, 59, 999}));
  CHECK(Error() == kSentinel);

  const uint16_t bad[][8] = {{1600, 1, 0, 1, 0, 0, 0, 0},   {30828, 1, 0, 1, 0, 0, 0, 0}, {2023, 2, 0, 29, 0, 0, 0, 0},
                             {2023, 0, 0, 1, 0, 0, 0, 0},   {2023, 13, 0, 1, 0, 0, 0, 0}, {2023, 1, 0, 0, 0, 0, 0, 0},
                             {2023, 1, 0, 32, 0, 0, 0, 0},  {2023, 1, 0, 1, 24, 0, 0, 0}, {2023, 1, 0, 1, 0, 60, 0, 0},
                             {2023, 1, 0, 1, 0, 0, 60, 0},  {2023, 1, 0, 1, 0, 0, 0, 1000}};
  for (const auto& fields : bad) {
    Clear();
    SystemTimeAt(g, kA, fields);
    CHECK(Win32SystemTimeToFileTime(g, kThread, kA, kOut) == 0 && Error() == 87 && Filled(kOut, 8));
  }
  SystemTimeAt(g, kA, {30827, 12, 0, 31, 23, 59, 59, 999});
  CHECK(Win32SystemTimeToFileTime(g, kThread, kA, kOut) == 1);
  Clear();
  g.Store64(kOut, 0x8000000000000000ull);
  CHECK(Win32FileTimeToSystemTime(g, kThread, kOut, kB) == 0 && Error() == 87 && Filled(kB, 16));
  Reset();
  CHECK(Win32FileTimeToSystemTime(g, kThread, 0, kB) == 0 && Error() == 87);
  CHECK(Win32FileTimeToSystemTime(g, kThread, kOut, 0) == 0);
  CHECK(Win32SystemTimeToFileTime(g, kThread, 0, kOut) == 0 && Win32SystemTimeToFileTime(g, kThread, kA, 0) == 0);

  Clear();
  const uint64_t before = SystemTime();
  Win32GetSystemTime(g, kB);
  const uint64_t after = SystemTime();
  CHECK(Win32SystemTimeToFileTime(g, kThread, kB, kOut) == 1);
  CHECK(g.Load64(kOut) + 10'000 > before && g.Load64(kOut) <= after && Filled(kB + 16, 8));
  Win32GetSystemTime(g, 0);

  Clear();
  const uint64_t first = TimeBase();
  CHECK(Win32QueryPerformanceCounter(g, kOut) == 1);
  const uint64_t counter = g.Load64(kOut);
  CHECK(counter >= first && counter <= TimeBase() && Filled(kOut + 8, 8));
  CHECK(Win32QueryPerformanceCounter(g, 0) == 0 && Error() == kSentinel);
}

// Once the tables have their working size, the calls on unnamed objects touch no host heap.
void Allocations() {
  const Guest g = G();
  Clear();
  Narrow(kA, "abcdef");
  Wide(kName2, u"abcdef");
  SystemTimeAt(g, kName, {2024, 1, 0, 1, 0, 0, 0, 0});
  auto round = [&] {
    Win32LstrcpyA(g, kB, kA), Win32LstrcatA(g, kB, kA), Win32LstrcpynA(g, kB, kA, 4), Win32LstrlenA(g, kA);
    Win32LstrcpyW(g, kB, kName2), Win32LstrcatW(g, kB, kName2), Win32LstrcpynW(g, kB, kName2, 4);
    const uint32_t event = Win32CreateEvent(g, kThread, 0, 0, 0, kScratch);
    Win32SetEvent(g, kThread, event), Win32ResetEvent(g, kThread, event);
    Win32DuplicateHandle(g, kThread, event, 0xFFFFFFFF, kOut, 0);
    Objects().Close(g.Load32(kOut)), Objects().Close(event);
    const uint32_t mutex = Win32CreateMutex(g, kThread, 1, 0, kScratch);
    Win32ReleaseMutex(g, kThread, mutex), Objects().Close(mutex);
    const uint32_t timer = Win32CreateWaitableTimer(g, kThread, 0, 0, kScratch);
    g.Store64(kOut, uint64_t(-600'000'000ll));
    Win32SetWaitableTimer(g, kThread, timer, kOut, 0, 0, 0, 0), Win32CancelWaitableTimer(g, kThread, timer);
    Objects().Close(timer);
    Win32GetSystemTime(g, kB);
    Win32SystemTimeToFileTime(g, kThread, kName, kOut), Win32FileTimeToSystemTime(g, kThread, kOut, kB);
    Win32QueryPerformanceCounter(g, kOut);
  };
  for (int i = 0; i < 4; ++i) round();
  const AllocCounts before = ThreadAllocations();
  for (int i = 0; i < 1000; ++i) round();
  const AllocCounts spent = ThreadAllocations() - before;
  CHECK(spent.count == 0 && spent.bytes == 0);
}

// Every handle the tests made is closed: a new one takes the table's first slot.
void HandlesLeft() { CHECK(Win32CreateEvent(G(), kThread, 0, 0, 0, kScratch) == kHandleBase); }

}  // namespace

int main() {
  const Guest g = G();
  Objects().SetKernelHeap(kHeap, 0x100000);
  Objects().SetGuest(g);
  Objects().Reset();
  Strings();
  Events();
  Mutexes();
  Timers();
  Duplicates();
  Overlapped();
  Times();
  Allocations();
  HandlesLeft();
  std::printf("sys_xam_win32_tests: %d failure(s)\n", g_failures);
  return g_failures ? 1 : 0;
}
