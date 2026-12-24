// A thread waits 1000 times on a periodic timer, on a simulated clock. A wait ends as the host's do: the time left rounded
// up to whole milliseconds, then the next 1 ms tick, plus `busy` us of a busy host. Old rule: due again a period after
// the time it is seen; new rule: NextTimerDue.
#include "any360/sys/objects.h"
#include <algorithm>
#include <cstdio>
#include <vector>
int main() {
  constexpr uint64_t kMs = 10'000;
  for (const uint64_t busy : {0u, 300u, 3000u})
    for (const uint64_t period : {1u, 5u, 10u, 16u, 33u})
      for (const bool fixed : {false, true}) {
        unsigned r = 7919;
        uint64_t now = 1'000'003'210, due = now + period * kMs, start = now, last = now;
        std::vector<double> gaps;
        for (int i = 0; i < 1000; ++i) {
          while (now < due) {
            const uint64_t ms = (due - now + kMs - 1) / kMs;
            now = (now + ms * kMs + kMs - 1) / kMs * kMs + 150;
            r = r * 1664525u + 1013904223u;
            if (busy) now += (r >> 8) % (busy * 10);
          }
          due = fixed ? any360::sys::NextTimerDue(due, period * kMs, now) : now + period * kMs;
          gaps.push_back((now - last) / 1e4), last = now;
        }
        std::sort(gaps.begin(), gaps.end());
        std::printf("busy %4llu us, period %2llu ms, %s: %6.3f ms a period, 99%% of gaps under %6.3f ms, longest %6.3f ms\n",
                    (unsigned long long)busy, (unsigned long long)period, fixed ? "new" : "old", (now - start) / 1e7, gaps[989], gaps[999]);
      }
}
