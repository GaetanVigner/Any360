#include "kernel_calls.h"

#include "call_table.h"

#include <chrono>
#include <cstdio>
#include <cstring>

namespace any360::bench {

const char* const KernelCalls::kImportNames[kImportCount] = {
    "KeRaiseIrqlToDpcLevel", "KfLowerIrql", "KfAcquireSpinLock", "KfReleaseSpinLock", "XamAlloc", "XamFree",
    "ObReferenceObjectByHandle", "ObDereferenceObject", "NtDuplicateObject", "NtClose", "RtlInitAnsiString",
    "RtlFillMemoryUlong", "RtlCompareMemoryUlong", "RtlMultiByteToUnicodeN", "RtlUnicodeToMultiByteN", "sprintf", "_vsnprintf",
    "KeQuerySystemTime", "RtlTimeToTimeFields", "RtlTimeFieldsToTime", "KeQueryPerformanceFrequency", "KeGetCurrentProcessType",
    "NtCreateEvent", "NtSetEvent", "NtClearEvent", "KeResetEvent", "NtWaitForSingleObjectEx", "NtCreateMutant", "NtReleaseMutant",
    "NtCreateTimer", "NtSetTimerEx", "NtCancelTimer", "KeEnterCriticalRegion", "KeLeaveCriticalRegion", "KeTlsAlloc", "KeTlsFree",
    "NtQueryVirtualMemory", "MmQueryAddressProtect", "MmAllocatePhysicalMemoryEx", "MmFreePhysicalMemory", "XamInputGetState",
    "XamInputGetCapabilities", "XamInputSetState",
};

const char* const KernelCalls::kGroupNames[kGroupCount] = {
    "IRQL raise/lower", "spin locks", "Xam heap", "object references", "Rtl strings and memory", "sprintf/_vsnprintf",
    "time", "events, mutant, timer, critical region", "memory queries and physical churn", "controller input",
};

namespace {


// The scratch block's layout.
enum : uint32_t {
  kLock = 0x000,
  kEventHandle = 0x010, kMutantHandle = 0x014, kTimerHandle = 0x018, kDupHandle = 0x01C,
  kObject = 0x020, kOut = 0x024,
  kTime = 0x030, kFields = 0x040, kTimeBack = 0x050,
  kAnsi = 0x060, kWritten = 0x070,
  kAllocs = 0x080,
  kZero = 0x100, kDue = 0x108,
  kInputState = 0x110, kCaps = 0x130, kVibration = 0x160,
  kMemoryInfo = 0x180,
  kText = 0x200, kFormatString = 0x240, kPrinted = 0x280, kVaList = 0x2C0,
  kWide = 0x300, kNarrowBack = 0x380,
  kFill = 0x1000, kFillBytes = 0x1000,
};

constexpr uint32_t kStatusTimeout = 0x102, kDeviceNotConnected = 0x48F;
constexpr const char* kTextValue = "Any360 kernel scene: the titles' calls";
constexpr const char* kFormatValue = "%d:%s:%08X";
constexpr uint32_t kPrintfHex = 0xC0FFEE;

struct Timed {
  KernelCalls::Stats& s;
  KernelCalls::Group group;
  uint64_t calls;
  CallMeter meter{};
  ~Timed() {
    const CallMeter::Spent spent = meter.Stop();
    s.ns[group] += spent.ns, s.bytes[group] += spent.bytes, s.allocations[group] += spent.allocations;
    s.calls[group] += calls;
  }
};

}  // namespace

void KernelCalls::Check(bool ok, const char* what) {
  ++stats_.checks;
  if (ok) return;
  if (!stats_.wrong++) stats_.first_wrong = std::string(what) + " (frame " + std::to_string(frame_) + ")";
  if (stats_.first_wrong.find(what) == std::string::npos && stats_.first_wrong.size() < 600) {
    stats_.first_wrong += "; " + std::string(what);
  }
}

bool KernelCalls::Setup(sys::Guest g, const Call& call, uint32_t scratch) {
  s_ = scratch;
  std::memset(g.host(s_), 0, 0x10000);
  std::memcpy(g.host(s_ + kText), kTextValue, std::strlen(kTextValue) + 1);
  std::memcpy(g.host(s_ + kFormatString), kFormatValue, std::strlen(kFormatValue) + 1);
  g.Store64(s_ + kZero, 0);
  g.Store64(s_ + kDue, uint64_t(-100000000ll));  // 10 s from now, relative
  if (call(kNtCreateEvent, {s_ + kEventHandle, 0, 1 /* synchronization */, 0}) != 0) return false;
  if (call(kNtCreateMutant, {s_ + kMutantHandle, 0, 0}) != 0) return false;
  if (call(kNtCreateTimer, {s_ + kTimerHandle, 0, 1 /* synchronization */}) != 0) return false;
  event_ = g.Load32(s_ + kEventHandle), mutant_ = g.Load32(s_ + kMutantHandle), timer_ = g.Load32(s_ + kTimerHandle);
  tls_ = call(kKeTlsAlloc, {});
  input_status_ = call(kXamInputGetState, {0, 0, s_ + kInputState});
  return event_ && mutant_ && timer_ && tls_ != 0xFFFFFFFF &&
         (input_status_ == 0 || input_status_ == kDeviceNotConnected);
}

void KernelCalls::Frame(sys::Guest g, const Call& call, uint32_t frame) {
  frame_ = frame;
  ++stats_.frames;
  {
    Timed t{stats_, kIrql, 64};
    for (uint32_t i = 0; i < 32; ++i) {
      const uint32_t old = call(kKeRaiseIrqlToDpcLevel, {});
      call(kKfLowerIrql, {old});
      Check(old == 0, "KeRaiseIrqlToDpcLevel returns passive level");
    }
  }
  {
    Timed t{stats_, kSpin, 32};
    for (uint32_t i = 0; i < 16; ++i) {
      const uint32_t old = call(kKfAcquireSpinLock, {s_ + kLock});
      const bool held = g.Load32(s_ + kLock) != 0;
      call(kKfReleaseSpinLock, {s_ + kLock, old});
      Check(held && g.Load32(s_ + kLock) == 0, "KfAcquireSpinLock holds the lock word, KfReleaseSpinLock frees it");
    }
  }
  {
    Timed t{stats_, kXamHeap, 16};
    for (uint32_t i = 0; i < 8; ++i) {
      const uint32_t size = 64u << i;
      const uint32_t status = call(kXamAlloc, {0, size, s_ + kAllocs + 4 * i});
      const uint32_t block = g.Load32(s_ + kAllocs + 4 * i);
      const bool ok = status == 0 && block && g.Load32(block) == 0 && g.Load32(block + size - 4) == 0;
      if (ok) g.Store32(block + size - 4, frame);
      Check(ok, "XamAlloc gives a zeroed block");
    }
    for (uint32_t i = 0; i < 8; ++i) {
      const uint32_t block = g.Load32(s_ + kAllocs + 4 * i);
      Check(g.Load32(block + (64u << i) - 4) == frame && call(kXamFree, {block}) == 0, "XamFree takes the block back intact");
    }
  }
  {
    Timed t{stats_, kObjects, 18};
    uint32_t first = 0;
    for (uint32_t i = 0; i < 8; ++i) {
      const uint32_t status = call(kObReferenceObjectByHandle, {event_, 0, s_ + kObject});
      const uint32_t object = g.Load32(s_ + kObject);
      if (!i) first = object;
      Check(status == 0 && object && object == first, "ObReferenceObjectByHandle gives the event's object");
      call(kObDereferenceObject, {object});
    }
    const uint32_t status = call(kNtDuplicateObject, {event_, s_ + kDupHandle, 2 /* same access */});
    const uint32_t dup = g.Load32(s_ + kDupHandle);
    Check(status == 0 && dup && dup != event_ && call(kNtClose, {dup}) == 0, "NtDuplicateObject gives a second handle that closes");
  }
  {
    const uint32_t len = uint32_t(std::strlen(kTextValue));
    Timed t{stats_, kStrings, 16};
    for (uint32_t i = 0; i < 8; ++i) {
      call(kRtlInitAnsiString, {s_ + kAnsi, s_ + kText});
      Check(g.Load16(s_ + kAnsi) == len && g.Load16(s_ + kAnsi + 2) == len + 1 && g.Load32(s_ + kAnsi + 4) == s_ + kText,
            "RtlInitAnsiString fills length, maximum and buffer");
    }
    for (uint32_t i = 0; i < 2; ++i) {
      const uint32_t pattern = 0xA5000000u | (frame & 0xFFFF) << 8 | i;
      call(kRtlFillMemoryUlong, {s_ + kFill, kFillBytes, pattern});
      Check(call(kRtlCompareMemoryUlong, {s_ + kFill, kFillBytes, pattern}) == kFillBytes,
            "RtlCompareMemoryUlong counts every byte of the fill");
      g.Store32(s_ + kFill + 0x800, ~pattern);
      Check(call(kRtlCompareMemoryUlong, {s_ + kFill, kFillBytes, pattern}) == 0x800,
            "RtlCompareMemoryUlong stops at the first word that differs");
    }
    for (uint32_t i = 0; i < 2; ++i) {
      bool ok = call(kRtlMultiByteToUnicodeN, {s_ + kWide, 128, s_ + kWritten, s_ + kText, len}) == 0 &&
                g.Load32(s_ + kWritten) == 2 * len;
      for (uint32_t c = 0; ok && c < len; ++c) ok = g.Load16(s_ + kWide + 2 * c) == uint8_t(kTextValue[c]);
      Check(ok, "RtlMultiByteToUnicodeN widens the text");
      ok = call(kRtlUnicodeToMultiByteN, {s_ + kNarrowBack, 64, s_ + kWritten, s_ + kWide, 2 * len}) == 0 &&
           g.Load32(s_ + kWritten) == len && std::memcmp(g.host(s_ + kNarrowBack), kTextValue, len) == 0;
      Check(ok, "RtlUnicodeToMultiByteN narrows it back");
    }
  }
  {
    char expected[64];
    Timed t{stats_, kFormat, 5};
    for (uint32_t i = 0; i < 4; ++i) {
      const int value = int(1234 + frame * 4 + i);
      const uint32_t n = call(kSprintf, {s_ + kPrinted, s_ + kFormatString, uint32_t(value), s_ + kText, kPrintfHex});
      const int want = std::snprintf(expected, sizeof expected, kFormatValue, value, kTextValue, kPrintfHex);
      Check(int(n) == want && std::strcmp(reinterpret_cast<const char*>(g.host(s_ + kPrinted)), expected) == 0,
            "sprintf prints what the host prints");
    }
    g.Store64(s_ + kVaList, uint64_t(int64_t(-int(frame))));
    g.Store64(s_ + kVaList + 8, s_ + kText);
    g.Store64(s_ + kVaList + 16, kPrintfHex);
    const uint32_t n = call(kVsnprintf, {s_ + kPrinted, 64, s_ + kFormatString, s_ + kVaList});
    std::snprintf(expected, sizeof expected, kFormatValue, -int(frame), kTextValue, kPrintfHex);
    Check(n == std::strlen(expected) && std::memcmp(g.host(s_ + kPrinted), expected, n) == 0, "_vsnprintf prints what the host prints");
  }
  {
    Timed t{stats_, kTime, 10};
    uint64_t last = 0;
    for (uint32_t i = 0; i < 4; ++i) {
      call(kKeQuerySystemTime, {s_ + kTime});
      const uint64_t now = g.Load64(s_ + kTime);
      Check(now >= last && now > 132000000000000000ull, "KeQuerySystemTime goes forward from after 2019");
      last = now;
    }
    for (uint32_t i = 0; i < 2; ++i) {
      call(kRtlTimeToTimeFields, {s_ + kTime, s_ + kFields});
      const uint32_t ok = call(kRtlTimeFieldsToTime, {s_ + kFields, s_ + kTimeBack});
      Check(ok && g.Load64(s_ + kTimeBack) == last - last % 10000, "RtlTimeFieldsToTime gives back the time to the millisecond");
    }
    Check(call(kKeQueryPerformanceFrequency, {}) == 50000000, "KeQueryPerformanceFrequency is 50 MHz");
    const uint32_t a = call(kKeGetCurrentProcessType, {}), b = call(kKeGetCurrentProcessType, {});
    Check(a == b && a != 0, "KeGetCurrentProcessType is the title's");
  }
  {
    auto wait0 = [&](uint32_t handle) { return call(kNtWaitForSingleObjectEx, {handle, 1, 0, s_ + kZero}); };
    Timed t{stats_, kSync, 0};
    uint32_t calls = 0;
    auto c = [&](uint32_t r) { ++calls; return r; };
    Check(c(call(kNtSetEvent, {event_, s_ + kOut})) == 0 && c(wait0(event_)) == 0 && c(wait0(event_)) == kStatusTimeout,
          "a set synchronization event wakes one wait, then waits time out");
    Check(c(call(kNtSetEvent, {event_, 0})) == 0 && c(call(kNtClearEvent, {event_})) == 0 && c(wait0(event_)) == kStatusTimeout,
          "NtClearEvent clears it");
    c(call(kNtSetEvent, {event_, 0}));
    c(call(kObReferenceObjectByHandle, {event_, 0, s_ + kObject}));
    const uint32_t object = g.Load32(s_ + kObject);
    Check(c(call(kKeResetEvent, {object})) == 1 && c(wait0(event_)) == kStatusTimeout, "KeResetEvent returns the set state and clears it");
    c(call(kObDereferenceObject, {object}));
    Check(c(wait0(mutant_)) == 0 && c(wait0(mutant_)) == 0, "the mutant is taken, then taken again by its owner");
    Check(c(call(kNtReleaseMutant, {mutant_, 0})) == 0 && c(call(kNtReleaseMutant, {mutant_, 0})) == 0 &&
              c(call(kNtReleaseMutant, {mutant_, 0})) != 0,
          "NtReleaseMutant releases twice, then refuses: not owned");
    g.Store8(s_ + kOut, 0xFF);
    Check(c(call(kNtSetTimerEx, {timer_, s_ + kDue, 0, 1, 0, 0, 0, 0})) == 0 && c(call(kNtCancelTimer, {timer_, s_ + kOut})) == 0 &&
              g.Load8(s_ + kOut) == 0 && c(wait0(timer_)) == kStatusTimeout,
          "NtCancelTimer stops a timer before it is due (and says it was not signalled)");
    for (uint32_t i = 0; i < 8; ++i) {
      c(call(kKeEnterCriticalRegion, {}));
      c(call(kKeLeaveCriticalRegion, {}));
    }
    t.calls = calls;
  }
  {
    Timed t{stats_, kMemory, 4};
    const uint32_t status = call(kNtQueryVirtualMemory, {s_, s_ + kMemoryInfo, 0});
    const uint32_t region = g.Load32(s_ + kMemoryInfo), size = g.Load32(s_ + kMemoryInfo + 12);
    Check(status == 0 && region <= s_ && s_ < region + size && g.Load32(s_ + kMemoryInfo + 16) == 0x1000,
          "NtQueryVirtualMemory finds the scratch block committed");
    Check(call(kMmQueryAddressProtect, {s_}) != 0, "MmQueryAddressProtect gives the block's protection");
    const uint32_t block = call(kMmAllocatePhysicalMemoryEx, {0, 0x10000, 0x20000004u, 0, 0xFFFFFFFF, 0x10000});
    Check(block != 0, "MmAllocatePhysicalMemoryEx gives 64 KB");
    if (block) {
      g.Store32(block + 0xFFFC, frame);
      call(kMmFreePhysicalMemory, {0, block});
    }
  }
  {
    Timed t{stats_, kInput, 3};
    const uint32_t state = call(kXamInputGetState, {0, 0, s_ + kInputState});
    const uint32_t caps = call(kXamInputGetCapabilities, {0, 0, s_ + kCaps});
    const uint32_t rumble = call(kXamInputSetState, {0, 0, s_ + kVibration});
    Check(state == input_status_ && caps == input_status_ && (rumble == 0 || rumble == input_status_ || rumble == 0x3E5),
          "the controller answers as at the start (connected or not)");
  }
}

void KernelCalls::Release(sys::Guest, const Call& call) {
  Check(call(kKeTlsFree, {tls_}) == 1, "KeTlsFree frees the slot");
  for (uint32_t handle : {event_, mutant_, timer_}) Check(call(kNtClose, {handle}) == 0, "the handles close");
}

}  // namespace any360::bench
