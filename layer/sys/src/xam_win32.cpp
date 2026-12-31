#include "any360/sys/xam_win32.h"

#include <cstring>

#include "any360/sys/objects.h"
#include "any360/sys/rtl.h"
#include "any360/sys/time_base.h"
#include "any360/sys/win32.h"

#if defined(_WIN32)
#undef CreateMutant
#undef CreateSemaphore
#endif

namespace any360::sys {

namespace {

constexpr uint32_t kErrorFileNotFound = 2, kErrorInvalidHandle = 6, kErrorNotSupported = 50,
                   kErrorInvalidParameter = 87, kErrorAlreadyExists = 183, kErrorNotOwner = 288,
                   kErrorIoIncomplete = 996;
constexpr uint32_t kPending = 0x103;
constexpr uint32_t kDuplicateCloseSource = 1;
constexpr uint32_t kSystemTimeYearLast = 30827;

uint32_t Fail(Guest g, uint32_t thread, uint32_t error) {
  SetWin32LastError(g, thread, error);
  return 0;
}

uint32_t FailStatus(Guest g, uint32_t thread, uint32_t status) {
  SetWin32LastNtError(g, thread, status);
  return 0;
}

// Whether `handle` names an object of this manager whose dispatcher type is `first` or `second`.
bool IsA(Guest g, uint32_t handle, uint8_t first, uint8_t second) {
  const uint32_t object = Objects().Lookup(handle);
  if (!object) return false;
  const uint8_t type = g.Load8(object + kHeaderType);
  return type == first || type == second;
}

// The OBJECT_ATTRIBUTES for `name` in the scratch (after the handle's word): 0 for no name, false past the limit.
bool Attributes(Guest g, uint32_t name, uint32_t scratch, uint32_t& attributes) {
  attributes = 0;
  if (!name) return true;
  const void* end = std::memchr(g.host(name), 0, kWin32NameLimit + 1);
  if (!end) return false;
  const uint16_t length = uint16_t(static_cast<const uint8_t*>(end) - g.host(name));
  attributes = scratch + 4;
  const uint32_t string = scratch + 16;
  g.Store32(attributes, 0);
  g.Store32(attributes + 4, string);
  g.Store32(attributes + 8, 0);
  g.Store16(string, length);
  g.Store16(string + 2, length);
  g.Store32(string + 4, name);
  return true;
}

template <class Create>
uint32_t CreateNamed(Guest g, uint32_t thread, uint32_t name, uint32_t scratch, Create create) {
  uint32_t attributes;
  if (!Attributes(g, name, scratch, attributes)) return Fail(g, thread, kErrorInvalidParameter);
  const uint32_t status = create(scratch, attributes);
  if (status != kStatusObjectNameExists && status >= 0x80000000u) {
    return status == kStatusInvalidHandle ? Fail(g, thread, kErrorInvalidHandle) : FailStatus(g, thread, status);
  }
  SetWin32LastError(g, thread, status == kStatusObjectNameExists ? kErrorAlreadyExists : 0);
  return g.Load32(scratch);
}

uint32_t Result(Guest g, uint32_t thread, uint32_t status) {
  return status == 0 ? 1 : FailStatus(g, thread, status);
}

uint32_t Copy(Guest g, uint32_t destination, uint32_t source, uint32_t bytes) {
  std::memmove(g.host(destination), g.host(source), bytes);
  return destination;
}

void StoreSystemTime(Guest g, uint32_t at, const TimeFields& f) {
  const uint16_t fields[] = {f.year, f.month, f.weekday, f.day, f.hour, f.minute, f.second, f.milliseconds};
  for (uint32_t i = 0; i < 8; ++i) g.Store16(at + 2 * i, fields[i]);
}

}  // namespace

uint32_t Win32LstrlenA(Guest g, uint32_t string) { return string ? g.StringLength(string) : 0; }

uint32_t Win32LstrcpyA(Guest g, uint32_t destination, uint32_t source) {
  if (!destination || !source) return 0;
  return Copy(g, destination, source, g.StringLength(source) + 1);
}

uint32_t Win32LstrcpyW(Guest g, uint32_t destination, uint32_t source) {
  if (!destination || !source) return 0;
  return Copy(g, destination, source, 2 * (LstrlenW(g, source) + 1));
}

uint32_t Win32LstrcpynA(Guest g, uint32_t destination, uint32_t source, uint32_t maximum) {
  if (!destination || !source) return 0;
  if (int32_t(maximum) <= 0) return destination;
  const uint32_t room = maximum - 1;
  const void* end = std::memchr(g.host(source), 0, room);
  const uint32_t length = end ? uint32_t(static_cast<const uint8_t*>(end) - g.host(source)) : room;
  Copy(g, destination, source, length);
  g.Store8(destination + length, 0);
  return destination;
}

uint32_t Win32LstrcpynW(Guest g, uint32_t destination, uint32_t source, uint32_t maximum) {
  if (!destination || !source) return 0;
  if (int32_t(maximum) <= 0) return destination;
  uint32_t length = 0;
  while (length < maximum - 1 && g.Load16(source + 2 * length) != 0) ++length;
  Copy(g, destination, source, 2 * length);
  g.Store16(destination + 2 * length, 0);
  return destination;
}

uint32_t Win32LstrcatA(Guest g, uint32_t destination, uint32_t source) {
  if (!destination || !source) return 0;
  Copy(g, destination + g.StringLength(destination), source, g.StringLength(source) + 1);
  return destination;
}

uint32_t Win32LstrcatW(Guest g, uint32_t destination, uint32_t source) {
  if (!destination || !source) return 0;
  Copy(g, destination + 2 * LstrlenW(g, destination), source, 2 * (LstrlenW(g, source) + 1));
  return destination;
}

uint32_t Win32CreateEvent(Guest g, uint32_t thread, uint32_t manual_reset, uint32_t initial_state, uint32_t name,
                          uint32_t scratch) {
  return CreateNamed(g, thread, name, scratch, [&](uint32_t out, uint32_t attributes) {
    return Objects().CreateEvent(g, out, attributes, manual_reset ? 0 : 1, initial_state ? 1 : 0);
  });
}

uint32_t Win32CreateMutex(Guest g, uint32_t thread, uint32_t initial_owner, uint32_t name, uint32_t scratch) {
  return CreateNamed(g, thread, name, scratch, [&](uint32_t out, uint32_t attributes) {
    return Objects().CreateMutant(g, out, attributes, initial_owner, thread);
  });
}

uint32_t Win32CreateWaitableTimer(Guest g, uint32_t thread, uint32_t manual_reset, uint32_t name, uint32_t scratch) {
  return CreateNamed(g, thread, name, scratch, [&](uint32_t out, uint32_t attributes) {
    return Objects().CreateTimer(g, out, attributes, manual_reset ? 0 : 1);
  });
}

uint32_t Win32OpenMutex(Guest g, uint32_t thread, uint32_t name, uint32_t scratch) {
  uint32_t attributes;
  if (!name || !Attributes(g, name, scratch, attributes)) return Fail(g, thread, kErrorInvalidParameter);
  const uint32_t status = Objects().OpenObjectByName(g, attributes, scratch);
  if (status == 0xC0000034u) return Fail(g, thread, kErrorFileNotFound);
  if (status != 0) return FailStatus(g, thread, status);
  const uint32_t handle = g.Load32(scratch);
  if (!IsA(g, handle, kMutant, kMutant)) {
    Objects().Close(handle);
    return Fail(g, thread, kErrorInvalidHandle);
  }
  return handle;
}

uint32_t Win32SetEvent(Guest g, uint32_t thread, uint32_t handle) {
  if (Objects().OwnsHandle(handle) && !IsA(g, handle, kNotificationEvent, kSynchronizationEvent)) {
    return Fail(g, thread, kErrorInvalidHandle);
  }
  return Result(g, thread, Objects().NtSetEvent(g, handle, 0));
}

uint32_t Win32ResetEvent(Guest g, uint32_t thread, uint32_t handle) {
  if (!IsA(g, handle, kNotificationEvent, kSynchronizationEvent)) return Fail(g, thread, kErrorInvalidHandle);
  return Result(g, thread, Objects().NtClearEvent(g, handle));
}

uint32_t Win32ReleaseMutex(Guest g, uint32_t thread, uint32_t handle) {
  if (!IsA(g, handle, kMutant, kMutant)) return Fail(g, thread, kErrorInvalidHandle);
  const uint32_t status = Objects().NtReleaseMutant(g, handle, thread);
  return status == kStatusMutantNotOwned ? Fail(g, thread, kErrorNotOwner) : Result(g, thread, status);
}

uint32_t Win32SetWaitableTimer(Guest g, uint32_t thread, uint32_t handle, uint32_t due_time, uint32_t period,
                               uint32_t routine, uint32_t argument, uint32_t resume) {
  if (!IsA(g, handle, kNotificationTimer, kSynchronizationTimer)) return Fail(g, thread, kErrorInvalidHandle);
  if (!due_time || int32_t(period) < 0) return Fail(g, thread, kErrorInvalidParameter);
  const uint32_t status = Objects().NtSetTimerEx(g, handle, due_time, routine, argument, thread, period, 0);
  if (status != 0) return FailStatus(g, thread, status);
  if (resume) SetWin32LastError(g, thread, kErrorNotSupported);
  return 1;
}

uint32_t Win32CancelWaitableTimer(Guest g, uint32_t thread, uint32_t handle) {
  if (!IsA(g, handle, kNotificationTimer, kSynchronizationTimer)) return Fail(g, thread, kErrorInvalidHandle);
  return Result(g, thread, Objects().NtCancelTimer(g, handle, 0));
}

uint32_t Win32DuplicateHandle(Guest g, uint32_t thread, uint32_t source, uint32_t target_process, uint32_t target_out,
                              uint32_t options) {
  if (!target_process) {
    if (!(options & kDuplicateCloseSource)) return Fail(g, thread, kErrorInvalidParameter);
    return Result(g, thread, Objects().Close(source));
  }
  if (source == kCurrentThreadHandle) {
    if (!thread) return Fail(g, thread, kErrorInvalidHandle);
    if (target_out) g.Store32(target_out, Objects().OpenHandle(thread));
    return 1;
  }
  return Result(g, thread, Objects().Duplicate(g, source, target_out, options & kDuplicateCloseSource));
}

uint32_t Win32GetOverlappedResult(Guest g, uint32_t thread, uint32_t file, uint32_t overlapped, uint32_t transferred,
                                  uint32_t wait, Win32Waiter waiter) {
  if (!overlapped || !transferred) return Fail(g, thread, kErrorInvalidParameter);
  uint32_t status = g.Load32(overlapped);
  if (status == kPending) {
    if (!wait) return Fail(g, thread, kErrorIoIncomplete);
    const uint32_t event = g.Load32(overlapped + 16);
    const uint32_t waited = waiter(g, event ? event : file, thread);
    if (waited >= 0x80000000u) return FailStatus(g, thread, waited);
    status = g.Load32(overlapped);
    if (status == kPending) return Fail(g, thread, kErrorIoIncomplete);
  }
  g.Store32(transferred, g.Load32(overlapped + 4));
  return status >= 0x80000000u ? FailStatus(g, thread, status) : 1;
}

void Win32GetSystemTime(Guest g, uint32_t system_time) {
  if (system_time) StoreSystemTime(g, system_time, TimeToTimeFields(SystemTime()));
}

uint32_t Win32SystemTimeToFileTime(Guest g, uint32_t thread, uint32_t system_time, uint32_t file_time) {
  if (!system_time || !file_time) return Fail(g, thread, kErrorInvalidParameter);
  TimeFields f{};
  f.year = g.Load16(system_time);
  f.month = g.Load16(system_time + 2);
  f.day = g.Load16(system_time + 6);
  f.hour = g.Load16(system_time + 8);
  f.minute = g.Load16(system_time + 10);
  f.second = g.Load16(system_time + 12);
  f.milliseconds = g.Load16(system_time + 14);
  uint64_t time;
  if (f.year > kSystemTimeYearLast || !TimeFieldsToTime(f, time)) return Fail(g, thread, kErrorInvalidParameter);
  g.Store64(file_time, time);
  return 1;
}

uint32_t Win32FileTimeToSystemTime(Guest g, uint32_t thread, uint32_t file_time, uint32_t system_time) {
  if (!file_time || !system_time) return Fail(g, thread, kErrorInvalidParameter);
  const uint64_t time = g.Load64(file_time);
  if (time >> 63) return Fail(g, thread, kErrorInvalidParameter);
  StoreSystemTime(g, system_time, TimeToTimeFields(time));
  return 1;
}

uint32_t Win32QueryPerformanceCounter(Guest g, uint32_t counter) {
  if (!counter) return 0;
  g.Store64(counter, TimeBase());
  return 1;
}

}  // namespace any360::sys
