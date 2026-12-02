// Waiting on a 32-bit word's value, as the host's own primitive does it (WaitOnAddress on Windows, a futex on Linux).
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace any360::sys {

// Sleeps while `word` holds `expected`, at most `timeout` (nanoseconds::max(): no limit). It may return early.
void WaitWord(const std::atomic<uint32_t>& word, uint32_t expected, std::chrono::nanoseconds timeout);
// Wakes one thread sleeping on `word`, or all of them.
void WakeWordOne(const std::atomic<uint32_t>& word);
void WakeWordAll(const std::atomic<uint32_t>& word);

}  // namespace any360::sys
