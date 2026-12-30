// The frame rate limit (any360/sys/frame_pacer.h) on a clock of the test's own, then WaitForFrame on the host's clock.
#include "any360/sys/frame_pacer.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "any360/sys/alloc_meter.h"

namespace {
int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

using any360::sys::FramePacer;
using Duration = FramePacer::Duration;
constexpr Duration ms(double v) { return Duration(int64_t(v * 1e6)); }

// Frames of `work` each, the wait `overshoot` late when there is one: the time each frame took.
std::vector<Duration> Run(FramePacer& pacer, FramePacer::Clock::time_point& now, int32_t rate, const std::vector<Duration>& work,
                          Duration overshoot = {}) {
  std::vector<Duration> frames;
  for (const Duration w : work) {
    const auto start = now;
    now += w;
    const auto due = pacer.Due(now, rate);
    CHECK(due >= now);
    if (due > now) now = due + overshoot;
    frames.push_back(now - start);
  }
  return frames;
}
Duration Sum(const std::vector<Duration>& v, size_t from = 0) {
  Duration s{};
  for (size_t i = from; i < v.size(); ++i) s += v[i];
  return s;
}

void PacerTests() {
  const FramePacer::Clock::time_point origin{std::chrono::hours(5)};
  const auto period = Duration(1'000'000'000 / 60);
  {  // No limit: never a wait.
    FramePacer pacer;
    auto now = origin;
    for (const Duration d : Run(pacer, now, 0, std::vector<Duration>(100, ms(1)))) CHECK(d == ms(1));
  }
  {  // Short frames: one period each after the first; an overshooting sleep does not lower the rate.
    FramePacer pacer;
    auto now = origin;
    const auto exact = Run(pacer, now, 60, std::vector<Duration>(601, ms(3)));
    CHECK(exact[0] == ms(3));
    for (size_t i = 1; i < exact.size(); ++i) CHECK(exact[i] == period);
    FramePacer late;
    now = origin;
    const auto over = Run(late, now, 60, std::vector<Duration>(601, ms(3)), ms(0.4));
    CHECK(Sum(over, 1) <= 600 * period + ms(0.4) && Sum(over, 1) >= 600 * period);
  }
  {  // Frames longer than the period (a title at 47 FPS under a limit of 60): no wait, every frame its own length.
    FramePacer pacer;
    auto now = origin;
    for (const Duration d : Run(pacer, now, 60, std::vector<Duration>(300, ms(21.3)))) CHECK(d == ms(21.3));
  }
  {  // A frame a little late: made up on the next, never shorter than three quarters of a period.
    FramePacer pacer;
    auto now = origin;
    const auto frames = Run(pacer, now, 60, {ms(3), ms(3), period + ms(2), ms(3), ms(3)});
    CHECK(frames[2] == period + ms(2) && frames[3] == period - ms(2) && frames[4] == period);
  }
  {  // A stall: the frames after it are whole periods, not a run of short ones.
    FramePacer pacer;
    auto now = origin;
    const auto frames = Run(pacer, now, 60, {ms(3), ms(3), ms(500), ms(3), ms(3), ms(3)});
    CHECK(frames[2] == ms(500));
    for (size_t i = 3; i < frames.size(); ++i) CHECK(frames[i] == period);
  }
  {  // Whatever the work, a frame is never held past one period, and is never shorter than its work.
    FramePacer pacer;
    auto now = origin;
    std::srand(7);
    std::vector<Duration> work;
    for (int i = 0; i < 20000; ++i) work.push_back(Duration(std::rand() % 40000 * 1000));
    const auto frames = Run(pacer, now, 60, work);
    for (size_t i = 1; i < work.size(); ++i) {
      CHECK(frames[i] >= work[i] && (frames[i] == work[i] || frames[i] <= period));
      CHECK(frames[i] >= period * 3 / 4 - Duration(1));
    }
  }
  {  // The rate changed while playing: counted from the frame it changes at.
    FramePacer pacer;
    auto now = origin;
    Run(pacer, now, 30, std::vector<Duration>(10, ms(1)));
    const auto faster = Run(pacer, now, 120, std::vector<Duration>(4, ms(1)));
    CHECK(faster[0] == ms(1) && faster[1] == Duration(1'000'000'000 / 120) && faster[3] == faster[1]);
    CHECK(Run(pacer, now, 0, {ms(1)})[0] == ms(1));
    CHECK(Run(pacer, now, 30, {ms(1)})[0] == ms(1));
  }
}

// The host's clock: never faster than the rate; how close, printed.
void HostTests() {
  using any360::sys::WaitForFrame;
  CHECK(WaitForFrame(0) == 0);
  for (const int32_t rate : {60, 144, 500}) {
    WaitForFrame(0);
    WaitForFrame(rate);
    constexpr int kFrames = 60;
    const auto before = any360::sys::ThreadAllocations();
    const auto start = FramePacer::Clock::now();
    for (int i = 0; i < kFrames; ++i) WaitForFrame(rate);
    const double took = std::chrono::duration<double>(FramePacer::Clock::now() - start).count();
    const auto spent = any360::sys::ThreadAllocations() - before;
    CHECK(took >= double(kFrames) / rate - 0.25 / rate - 1e-4);
    CHECK(spent.count == 0);
    std::printf("sys_frame_pacer_tests: limit %d: %.1f FPS\n", rate, kFrames / took);
  }
  CHECK(WaitForFrame(0) == 0);
}

// Time a call: no limit, and a limit the frame is already past (the clock read and the lock).
void Bench() {
  using any360::sys::WaitForFrame;
  for (const int32_t rate : {0, 1'000'000'000}) {
    constexpr int kCalls = 5'000'000;
    double best = 1e9;
    for (int pass = 0; pass < 7; ++pass) {
      const auto start = FramePacer::Clock::now();
      for (int i = 0; i < kCalls; ++i) WaitForFrame(rate);
      const double ns = std::chrono::duration<double, std::nano>(FramePacer::Clock::now() - start).count() / kCalls;
      if (ns < best) best = ns;
    }
    std::printf("sys_frame_pacer_tests: WaitForFrame, %s: %.1f ns a call\n", rate ? "a frame past its limit" : "no limit", best);
  }
}
}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && !std::strcmp(argv[1], "--bench")) return Bench(), 0;
  PacerTests();
  HostTests();
  std::printf("sys_frame_pacer_tests: %d failing checks\n", g_failures);
  return g_failures != 0;
}
