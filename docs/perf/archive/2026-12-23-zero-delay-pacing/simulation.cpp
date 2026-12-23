// The pacer on a simulated clock: main (idle back-off), zero-delay pacing, zero-delay pacing holding its cadence.
#include <cstdio>
#include "spin_pacer_sim.h"
using namespace any360::sys; using namespace std::chrono; using P = SpinPacer; using ns = nanoseconds;
int main() {
  const char* names[] = {"main", "zero-delay", "zero-delay, held"};
  std::printf("%-34s %-18s %7s %7s %9s %9s %7s\n", "scenario", "variant", "slept%", "late%", "mean us", "worst us", "loose%");
  for (int sc = 0; sc < 7; ++sc) for (int v = 0; v < 3; ++v) {
    const int jit[] = {-1, 500, 1000, 1500, 2000, 1000, 0};
    double idle = 0, slept = 0, late_sum = 0; uint64_t late = 0, frames = 0; ns worst{0};
    g_hold = v == 2, g_ends = g_loose_ends = 0;
    for (uint32_t seed = 1; seed <= 8; ++seed) {
      uint32_t s = seed * 7919;
      auto rnd = [&](uint32_t b) { return s = s * 1664525u + 1013904223u, (s >> 8) % b; };
      auto over = [&](ns a) { const int64_t st = 500000, n = (a.count() + 13000 + st - 1) / st;
        return ns(n * st + 13000 + (rnd(100) == 0 ? st : 0)); };
      P p(true); p.set_zero_delay_pacing(v > 0);
      auto t = P::Clock::time_point{} + seconds(10), frame = t;
      for (int f = 0; f < 1500; ++f) {
        P::Clock::time_point post;
        if (sc == 6) post = t + microseconds(rnd(100) < 70 ? 100 + rnd(1400) : 2000 + rnd(6000));
        else { frame += microseconds(16129); post = frame;
          if (jit[sc] > 0) post += microseconds(int(rnd(2 * jit[sc])) - jit[sc]);
          if (sc == 5 && rnd(50) == 0) post += milliseconds(8), frame += milliseconds(8);  // now and then a slow frame
          if (sc == 0) t += microseconds(10000 + rnd(2000)); }
        const auto from = t; double sl = 0;
        while (t < post) { const ns d = p.Delay(t); const auto b = t; t += d > ns::zero() ? over(d) : ns(1000);
          if (d > ns::zero()) sl += double((t - b).count()); p.Returned(t); }
        if (f >= 60) { ++frames; idle += double((t - from).count()), slept += sl; const ns l = t - std::max(post, from);
          if (l > microseconds(1)) ++late, late_sum += double(l.count()), worst = std::max(worst, l); }
        if (sc == 6) t += microseconds(200); else if (sc) t += microseconds(4000 + rnd(1000));
      }
    }
    const char* sn[] = {"frame limiter", "render +-0.5 ms", "render +-1 ms", "render +-1.5 ms", "render +-2 ms",
                        "render +-1 ms, 2% slow frames", "polling, no cadence"};
    std::printf("%-34s %-18s %7.1f %7.2f %9.0f %9.0f %7.1f\n", sn[sc], names[v], 100 * slept / idle, 100. * late / frames,
                late ? late_sum / late / 1e3 : 0, worst.count() / 1e3, g_ends ? 100. * g_loose_ends / g_ends : 0);
  }
}
