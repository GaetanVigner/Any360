// The runtime's guest clock as titles read it (REX_QUERY_TIMEBASE: rex::chrono::Clock::QueryGuestTickCount) at the
// console's 49.875 MHz time base, read back to back: the guest ticks between the first and the last read match the
// host ticks between them at the clock's ratio (no tick lost a read), and the count never goes back.
// Run: host_clock_tests
#include <rex/chrono/clock.h>

#include <cstdint>
#include <cstdio>

int main() {
  int failures = 0;
  rex::chrono::Clock::set_guest_tick_frequency(49875000);
  const auto ratio = rex::chrono::Clock::guest_tick_ratio();
  constexpr uint32_t kReads = 2000000;
  const uint64_t host0 = rex::chrono::Clock::QueryHostTickCount();
  const uint64_t first = rex::chrono::Clock::QueryGuestTickCount();
  uint64_t previous = first;
  bool monotonic = true;
  for (uint32_t i = 0; i < kReads; ++i) {
    const uint64_t now = rex::chrono::Clock::QueryGuestTickCount();
    monotonic = monotonic && now >= previous;
    previous = now;
  }
  const uint64_t host1 = rex::chrono::Clock::QueryHostTickCount();
  const uint64_t guest = previous - first, expected = (host1 - host0) * ratio.first / ratio.second;
  const uint64_t gap = guest > expected ? guest - expected : expected - guest;
  const uint64_t slack = 4 * ratio.first / ratio.second + 4;
  std::printf("host_clock_tests: host %llu Hz, guest/host %llu/%llu, %u reads: %llu guest ticks of %llu (off by %llu)\n",
              (unsigned long long)rex::chrono::Clock::QueryHostTickFrequency(), (unsigned long long)ratio.first,
              (unsigned long long)ratio.second, kReads, (unsigned long long)guest, (unsigned long long)expected,
              (unsigned long long)gap);
  if (!monotonic) {
    std::printf("FAILED: the count went back between reads\n");
    ++failures;
  }
  if (gap > slack) {
    std::printf("FAILED: the guest clock is off by %llu ticks (at most %llu)\n", (unsigned long long)gap,
                (unsigned long long)slack);
    ++failures;
  }
  std::printf("host_clock_tests: %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
