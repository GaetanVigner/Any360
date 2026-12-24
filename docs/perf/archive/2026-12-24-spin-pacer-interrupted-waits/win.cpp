#include "any360/sys/spin_pacer.h"
#include <cstdio>
#include <functional>
#include <vector>
using namespace any360::sys;
int bad=0; unsigned g_seed=1; int N,L,P,B,S; double worst; unsigned long long U;
#define CHECK(x) do{if(!(x)){++bad;std::printf("FAIL line %d: %s\n",__LINE__,#x);}}while(0)
void SpinPacerTests() {
  using namespace std::chrono;
  using Pacer = SpinPacer;
  struct Run {
    uint32_t frames = 0, late = 0;      // frames whose wait ended more than one yield past the deadline
    nanoseconds worst_late{0};
    double waited_ns = 0, slept_ns = 0;  // over the frames counted
  };
  const nanoseconds yield_cost = microseconds(1);
  uint32_t seed = g_seed;
  auto random = [&](uint32_t below) { return seed = seed * 1664525u + 1013904223u, (seed >> 8) % below; };
  // One limiter: `frames` frames of `work` then a wait to `period` after the last deadline; `overshoot` the host's
  // extra time a sleep takes; frames from `count_from` counted.
  auto limiter = [&](Pacer& pacer, Pacer::Clock::time_point& t, Pacer::Clock::time_point& deadline, uint32_t frames,
                     nanoseconds period, const std::function<nanoseconds(uint32_t)>& work,
                     const std::function<nanoseconds()>& overshoot, uint32_t count_from, Run& run) {
    for (uint32_t f = 0; f < frames; ++f) {
      t += work(f);
      deadline += period;
      const auto wait_start = t;
      double slept = 0;
      while (t < deadline) {
        const nanoseconds d = pacer.Delay(t);
        const auto before = t;
        t += d > nanoseconds::zero() ? d + overshoot() : yield_cost;
        if (d > nanoseconds::zero()) slept += double((t - before).count());
        pacer.Returned(t);
      }
      if (f < count_from) continue;
      ++run.frames;
      // Late by the pacer: past the deadline or, when the work itself ran past it, past the wait's start.
      const nanoseconds late = t - std::max(deadline, wait_start);
      if (late > yield_cost) ++run.late, run.worst_late = std::max(run.worst_late, late);
      run.waited_ns += double((t - wait_start).count());
      run.slept_ns += slept;
    }
  };
  const auto start = Pacer::Clock::time_point{} + seconds(10);
  // Windows' high-resolution timer sleeps in 0.5 ms steps (sys_abi_bench: 50-200 us asked take ~513 us, 500 us
  // ~1004 us, 1 ms ~1517 us), now and then a step more.
  auto windows_sleep = [&](nanoseconds asked) {
    const int64_t step = 500000, steps = (asked.count() + 13000 + step - 1) / step;
    return nanoseconds(steps * step + 13000 + (random(100) == 0 ? step : 0)) - asked;  // the overshoot
  };
  // The frame limiter with the idle back-off on and Windows' sleeps: its cadence is still learnt (its waits are
  // roughly periodic from the start, so the back-off leaves them to yield), and no frame is late after.
  {
    Pacer pacer(true);
    auto t = start, deadline = start;
    Run run;
    Pacer::Duration asked{};
    limiter(pacer, t, deadline, 300, microseconds(16129), [&](uint32_t) { return microseconds(10000 + random(2000)); },
            [&] { return windows_sleep(pacer.margin()); }, 40, run);
    ++N; if(run.late)++L; worst=std::max(worst,run.worst_late.count()/1e6); if(!pacer.predicting())++P; if(pacer.backing_off())++B; if(run.slept_ns/run.waited_ns<=0.5)++S; U+=pacer.stats().unsafe_ends;
  }
}
int main(){for(g_seed=1;g_seed<=4000;++g_seed)SpinPacerTests();std::printf("runs %d: late %d (worst %.3f ms), not predicting at the end %d, backing off %d, little slept %d, unsafe ends %llu\n",N,L,worst,P,B,S,U);}
