// The title's mftb on Any360's time base: with ANY360_REXGLUE_BIND_TIME_BASE in the program, as system_exports.inc puts
// it in a title, a call of the runtime's guest clock (REX_QUERY_TIMEBASE) reads any360::sys::TimeBase, in order with it
// and with the kernel's interrupt time, and the frequency the kernel reports is its rate. Without the processor's
// counter: the count is the runtime's own guest clock's, its origin included (both read here, one inside the other).
// The comparison made in a title under any360_xdk_verify, and its line.
// Run: host_time_base_tests [rate [processor]]
#include "any360/host/system.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "any360/host/rexglue.h"
#include "any360/sys/threading.h"
#include "any360/sys/time_base.h"
#include "any360/sys/time_base_check.h"
#include "any360/sys/variables.h"

ANY360_REXGLUE_BIND_TIME_BASE()

namespace {
int g_failures = 0;
#define CHECK(condition)                                         \
  do {                                                           \
    if (!(condition)) {                                          \
      std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                              \
    }                                                            \
  } while (0)
}  // namespace

int main(int argc, char** argv) {
  const uint64_t hz = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : any360::sys::kTimeBaseHz;
  const bool processor = argc > 2;
  CHECK(any360::sys::SetTimeBaseHz(hz));
  using rex::chrono::Clock;
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  Clock::set_guest_tick_frequency(hz);
  Clock::set_guest_time_scalar(1.0);
  std::printf("the time base: %s\n", any360::host::rexglue::StartGuestTimeBase(processor, true).c_str());
  CHECK(!processor || any360::sys::TimeBaseFromProcessor());
  if (!processor) {
#ifdef _MSC_VER
    const auto found = any360::host::rexglue::ReferenceExport("?QueryGuestTickCount@Clock@chrono@rex@@SA_KXZ");
#else
    const auto found = any360::host::rexglue::ReferenceExport("_ZN3rex6chrono5Clock19QueryGuestTickCountEv");
#endif
    CHECK(found != nullptr);
    if (!found) return 1;
    const auto runtime = reinterpret_cast<uint64_t (*)()>(reinterpret_cast<void*>(found));
    CHECK(runtime != &Clock::QueryGuestTickCount);
    uint32_t outside = 0, held = 0;
    constexpr uint32_t kReads = 5'000'000;
    for (uint32_t i = 0; i < kReads; ++i) {
      const uint64_t a = Clock::QueryGuestTickCount(), own = runtime(), b = Clock::QueryGuestTickCount();
      outside += own < a || own > b;
      held += a == b;
    }
    std::printf("against the runtime's guest clock: %u of %u reads outside the two around them (%u of them equal, where any "
                "difference shows)\n", outside, kReads, held);
    CHECK(outside == 0 && held > kReads / 100);
  }
  uint64_t last = any360::sys::TimeBase();
  for (int i = 0; i < 1'000'000; ++i) {
    const uint64_t title = Clock::QueryGuestTickCount(), native = any360::sys::TimeBase();
    if (title < last || native < title) {
      std::printf("FAILED: read %d: %llu, %llu, %llu\n", i, (unsigned long long)last, (unsigned long long)title,
                  (unsigned long long)native);
      ++g_failures;
      break;
    }
    last = native;
  }
  const uint64_t before = Clock::QueryGuestTickCount(), interrupt = any360::sys::InterruptTime(),
                 after = Clock::QueryGuestTickCount();
  CHECK(!processor || (interrupt >= before * 10 / (hz / 1'000'000.0) - 1 && interrupt <= after * 10 / (hz / 1'000'000.0) + 1));

  CHECK(any360::sys::KeQueryPerformanceFrequency() == hz);
  const auto host = std::chrono::steady_clock::now();
  const uint64_t start = Clock::QueryGuestTickCount();
  std::this_thread::sleep_for(std::chrono::seconds(1));
  const uint64_t ticks = Clock::QueryGuestTickCount() - start;
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - host).count();
  const double rate = double(ticks) / seconds / double(hz);
  std::printf("the title's mftb over %.3f s: %.6f of %llu Hz\n", seconds, rate, (unsigned long long)hz);
  CHECK(rate > 0.9999 && rate < 1.0001);
  const std::string line = any360::host::rexglue::TimeBaseCheckLine();
  std::printf("%s\n", line.c_str());
  const any360::sys::TimeBaseChecked checked = any360::sys::TimeBaseCheckResult();
  if (any360::sys::time_base::HostSource::Steady()) {
    CHECK(!line.empty() && checked.compared > 1000 && checked.back == 0 && checked.title_back == 0);
    CHECK(checked.ahead < hz / 100'000 && checked.behind < hz / 100'000);
  }
  std::printf("host_time_base_tests: %s\n", g_failures ? "FAILED" : "passed");
  return g_failures ? 1 : 0;
}
