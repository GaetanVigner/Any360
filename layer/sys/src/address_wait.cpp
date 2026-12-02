#include "any360/sys/address_wait.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#pragma comment(lib, "synchronization.lib")
#else
#include <climits>
#include <ctime>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace any360::sys {

namespace {

void* Address(const std::atomic<uint32_t>& word) { return const_cast<std::atomic<uint32_t>*>(&word); }

}  // namespace

void WaitWord(const std::atomic<uint32_t>& word, uint32_t expected, std::chrono::nanoseconds timeout) {
#ifdef _WIN32
  DWORD ms = INFINITE;
  if (timeout != std::chrono::nanoseconds::max()) {
    if (timeout.count() <= 0) return;
    const auto rounded = std::chrono::ceil<std::chrono::milliseconds>(timeout).count();
    ms = rounded >= INFINITE ? INFINITE - 1 : DWORD(rounded);
  }
  WaitOnAddress(Address(word), &expected, sizeof expected, ms);
#else
  timespec ts{}, *limit = nullptr;
  if (timeout != std::chrono::nanoseconds::max()) {
    if (timeout.count() <= 0) return;
    ts.tv_sec = time_t(timeout.count() / 1'000'000'000), ts.tv_nsec = long(timeout.count() % 1'000'000'000);
    limit = &ts;
  }
  syscall(SYS_futex, Address(word), FUTEX_WAIT_PRIVATE, expected, limit, nullptr, 0);
#endif
}

void WakeWordOne(const std::atomic<uint32_t>& word) {
#ifdef _WIN32
  WakeByAddressSingle(Address(word));
#else
  syscall(SYS_futex, Address(word), FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
#endif
}

void WakeWordAll(const std::atomic<uint32_t>& word) {
#ifdef _WIN32
  WakeByAddressAll(Address(word));
#else
  syscall(SYS_futex, Address(word), FUTEX_WAKE_PRIVATE, INT_MAX, nullptr, nullptr, 0);
#endif
}

}  // namespace any360::sys
