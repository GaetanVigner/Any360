// The catch-up of a fixed simulation rate (any360/sys/fixed_steps.h), on a clock of the test's own.
#include "any360/sys/fixed_steps.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

using any360::sys::FixedSteps;
using Duration = FixedSteps::Duration;
constexpr Duration ms(double v) { return Duration(int64_t(v * 1e6)); }
const FixedSteps::Clock::time_point kOrigin{std::chrono::hours(5)};

void Tests() {
  {  // Any steady frame rate gives the same game time: 30 steps a second, drawn from 7 to 500 frames a second.
    for (const int fps : {7, 20, 24, 30, 47, 60, 144, 500}) {
      FixedSteps steps(30);
      int64_t run = steps.Due(kOrigin);
      const int frames = fps * 20;
      int most = 0;
      for (int i = 1; i <= frames; ++i) {
        const int now = steps.Due(kOrigin + Duration(int64_t(i) * 1'000'000'000 / fps));
        CHECK(now >= 0);
        run += now;
        if (now > most) most = now;
      }
      CHECK(run == 1 + 30 * 20 || run == 30 * 20);  // the last boundary may round just under
      CHECK(most <= 30 / fps + 1 && steps.totals().dropped == 0 && steps.totals().stalls == 0);
      CHECK(steps.totals().steps == run && steps.totals().frames == frames + 1);
    }
  }
  {  // One slow frame: its steps are all run in the next, none lost.
    FixedSteps steps(60);
    CHECK(steps.Due(kOrigin) == 1);
    CHECK(steps.Due(kOrigin + ms(17)) == 1);
    CHECK(steps.Due(kOrigin + ms(117)) == 6);
    CHECK(steps.Due(kOrigin + ms(118)) == 0 && steps.LastDropped() == Duration(0));
    CHECK(steps.totals().caught_up == 5 && steps.totals().most == 6);
  }
  {  // A stall over the cap: the cap's steps, the rest dropped and said, the rate kept after it.
    FixedSteps steps(60, ms(250));
    CHECK(steps.Due(kOrigin) == 1);
    CHECK(steps.Due(kOrigin + ms(3000)) == 15);
    CHECK(steps.LastDropped() == Duration(165 * int64_t(1'000'000'000) / 60) && steps.totals().stalls == 1 && steps.totals().dropped == 165);
    int run = 0;
    for (int i = 1; i <= 100; ++i) run += steps.Due(kOrigin + ms(3000) + ms(10) * i);
    CHECK(run == 60 && steps.LastDropped() == Duration(0) && steps.totals().dropped == 165);
  }
  {  // 59.94 steps a second: 60000 in 1001 seconds exactly, where 60 a second would run 60 more.
    FixedSteps steps(60000, 1001);
    int64_t run = steps.Due(kOrigin) - 1;
    for (int i = 1; i <= 1001 * 40; ++i) run += steps.Due(kOrigin + ms(25) * i);
    CHECK(run == 60000 && steps.totals().most == 2 && steps.totals().dropped == 0);
    CHECK(steps.Due(kOrigin + std::chrono::seconds(1001) + ms(1000)) == 14);  // 59 due, 250 ms run
    CHECK(steps.LastDropped() == Duration(45 * int64_t(1'001'000'000'000) / 60000));
    FixedSteps whole(60, 1);
    CHECK(whole.Due(kOrigin) == 1 && whole.Due(kOrigin + ms(1000)) == 15);
  }
  {  // Restart: the time of a load is not the game's.
    FixedSteps steps(30);
    steps.Due(kOrigin);
    steps.Restart();
    CHECK(steps.Due(kOrigin + ms(9000)) == 1 && steps.totals().stalls == 0);
    CHECK(steps.Due(kOrigin + ms(9000 + 34)) == 1);
  }
  {  // No drift over a day of uneven frames, at a rate whose step is no whole number of nanoseconds.
    FixedSteps steps(60);
    std::srand(11);
    int64_t run = steps.Due(kOrigin), at = 0;
    const int64_t day = 86'400ll * 1'000'000'000;
    while (at < day) {
      at += 1'000'000 + int64_t(std::rand() % 32768) * 6000;  // 1 to 198 ms
      run += steps.Due(kOrigin + Duration(at));
    }
    CHECK(run == 1 + at / 1'000'000'000 * 60 + at % 1'000'000'000 * 60 / 1'000'000'000 && steps.totals().dropped == 0);
  }
  {  // A clock that does not advance, or a step back: no step, none run twice after.
    FixedSteps steps(60);
    steps.Due(kOrigin);
    CHECK(steps.Due(kOrigin) == 0 && steps.Due(kOrigin - ms(5)) == 0);
    CHECK(steps.Due(kOrigin + ms(17)) == 1 && steps.Due(kOrigin + ms(10)) == 0 && steps.Due(kOrigin + ms(18)) == 0);
  }
  {  // A cap shorter than a step still runs one.
    FixedSteps steps(30, ms(1));
    steps.Due(kOrigin);
    CHECK(steps.Due(kOrigin + ms(100)) == 1 && steps.totals().dropped == 2);
  }
}

void Bench() {
  constexpr int kCalls = 20'000'000;
  double best = 1e9;
  int64_t sum = 0;
  for (int pass = 0; pass < 7; ++pass) {
    FixedSteps steps(60);
    auto now = kOrigin;
    const auto start = FixedSteps::Clock::now();
    for (int i = 0; i < kCalls; ++i) sum += steps.Due(now += Duration(7'000'000));
    const double ns = std::chrono::duration<double, std::nano>(FixedSteps::Clock::now() - start).count() / kCalls;
    if (ns < best) best = ns;
  }
  std::printf("sys_fixed_steps_tests: Due: %.1f ns a call, no allocation (%lld)\n", best, (long long)sum);
}
}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && !std::strcmp(argv[1], "--bench")) return Bench(), 0;
  Tests();
  std::printf("sys_fixed_steps_tests: %d failing checks\n", g_failures);
  return g_failures != 0;
}
