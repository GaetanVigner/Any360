#include "any360/sys/spin_pacer.h"
#include <cstdio>
#include <algorithm>
using namespace any360::sys; using namespace std::chrono;
void interrupted(){ for(int per:{8333,16129,33333}) for(int every:{0,3,7,30}) for(int back:{200,600,3000}) { double w=0,s=0,worst=0; int late=0,n=0; unsigned long long uns=0,calls=0;
 for(unsigned sd=1;sd<=20;++sd){ unsigned r=sd*7919; auto R=[&](unsigned b){r=r*1664525u+1013904223u;return (r>>8)%b;}; SpinPacer p(true); auto t=SpinPacer::Clock::time_point{}+seconds(10),d=t;
  for(int f=0;f<1500;++f){ d+=microseconds(per); t+=microseconds(per/3+R(per/8)); auto ws=t; bool pend=every&&f%every==0; auto at=d-microseconds(R(back)); 
   while(t<d){ if(pend&&t>=at){t+=microseconds(60+R(300));pend=false;} auto q=p.Delay(t),b=nanoseconds(0); auto x=t; t+= q>b? nanoseconds(q)+nanoseconds(microseconds(R(300))):nanoseconds(microseconds(2)); if(q>b)s+=(t-x).count(); p.Returned(t);} 
   w+=(t-ws).count(); double o=(t-std::max(d,ws)).count()/1e6; if(o>0.4)++late; worst=std::max(worst,o); ++n; } uns+=p.stats().unsafe_ends; calls+=p.stats().calls; }
 std::printf("%5d us, 1 in %2d cut within %4d us: late %5d of %d, worst %7.3f ms, slept %3.0f%%, unsafe %llu\n",per,every,back,late,n,worst,100*s/w,uns);} }

// Deadlines moved later than the cadence with a cut just before the usual one, and another wait on the same thread.
// Built with -DPLACES against a header that has SpinPacers (one pacer a waiting place), without it against the ones before.
#include <initializer_list>
struct Pacers {
#ifdef PLACES
  SpinPacers p{true};
  nanoseconds Delay(SpinPacer::Clock::time_point t, unsigned place) { return p.Delay(t, place); }
  unsigned long long unsafe() const { return p.stats().unsafe_ends; }
#else
  SpinPacer p{true};
  nanoseconds Delay(SpinPacer::Clock::time_point t, unsigned) { return p.Delay(t); }
  unsigned long long unsafe() const { return p.stats().unsafe_ends; }
#endif
  void Returned(SpinPacer::Clock::time_point t) { p.Returned(t); }
};
struct Case { const char* name; int work, vary, cut, lo, hi, other, length, at; bool same; };  // percents; 1 in `cut`, `other`; us
void late_waits() {
  for (const Case& c : std::initializer_list<Case>{
           {"steady", 40, 10, 0, 0, 0, 0, 0, 0, false}, {"work 1%", 1, 10, 0, 0, 0, 0, 0, 0, false},
           {"work 5%", 5, 10, 0, 0, 0, 0, 0, 0, false}, {"work 10 to 70%", 40, 75, 0, 0, 0, 0, 0, 0, false},
           {"work 80%", 80, 10, 0, 0, 0, 0, 0, 0, false}, {"cut", 40, 10, 60, 0, 1, 0, 0, 0, false},
           {"cut, deadline +0.6 to 2 ms", 40, 10, 60, 600, 2000, 0, 0, 0, false},
           {"cut, deadline +2 to 6 ms", 40, 10, 60, 2000, 6000, 0, 0, 0, false},
           {"work 1%, cut, +0.6 to 2 ms", 1, 10, 60, 600, 2000, 0, 0, 0, false},
           {"work 1%, cut, +2 to 6 ms", 1, 10, 60, 2000, 6000, 0, 0, 0, false},
           {"other 5 us, 1 in 60", 40, 10, 0, 0, 1, 60, 5, 50, false}, {"other 1 ms, 1 in 3", 40, 10, 0, 0, 1, 3, 1000, 80, false},
           {"other 5 us, every frame", 40, 1, 0, 0, 1, 1, 5, 50, false}, {"other 1 ms, every frame", 40, 1, 0, 0, 1, 1, 1000, 50, false},
           {"same place, 5 us, 1 in 60", 40, 10, 0, 0, 1, 60, 5, 50, true},
           {"same place, 1 ms at the start", 40, 10, 0, 0, 1, 60, 1000, 10, true},
           {"same place, 1 ms near the end", 40, 10, 0, 0, 1, 60, 1000, 90, true}})
    for (int per : {2000, 4167, 8333, 16667, 33333}) {
      double waited = 0, slept = 0, worst = 0, other_worst = 0;
      int late = 0, n = 0, other_late = 0, others = 0;
      unsigned long long unsafe = 0;
      for (unsigned seed = 1; seed <= 10; ++seed) {
        unsigned r = seed * 7919;
        auto R = [&](unsigned b) { r = r * 1664525u + 1013904223u; return (r >> 8) % b; };
        Pacers p;
        auto t = SpinPacer::Clock::time_point{} + seconds(10), d = t;
        auto call = [&](unsigned place) {
          const nanoseconds q = p.Delay(t, place);
          const auto x = t;
          const int64_t step = 500000;
          t += q.count() > 0 ? nanoseconds((q.count() + 13000 + step - 1) / step * step + 13000 + (R(100) == 0 ? step : 0))
                             : nanoseconds(2000);
          p.Returned(t);
          return q.count() > 0 ? double((t - x).count()) : 0.0;
        };
        for (int f = 0; f < 3000; ++f) {
          const int work = per * c.work / 100, w = work - work * c.vary / 100 + int(R(work * c.vary / 50 + 1));
          t = std::max(t, d);
          d += microseconds(per);
          if (c.other && f % c.other == c.other - 1) {
            const auto start = t + microseconds(w * c.at / 100), end = start + microseconds(c.length);
            t = start;
            while (t < end) call(c.same ? 1 : 2);
            const double o = (t - end).count() / 1e6;
            other_worst = std::max(other_worst, o), other_late += o > 0.1, ++others;
            t = std::max(t, end + microseconds(w - w * c.at / 100));
          } else {
            t += microseconds(w);
          }
          const auto begin = t, at = d - microseconds(20 + R(180));
          bool pending = c.cut && f % c.cut == c.cut - 1;
          if (pending) d += microseconds(c.lo + R(c.hi - c.lo));
          while (t < d) {
            if (pending && t >= at) t += microseconds(60 + R(100)), pending = false;
            slept += call(1);
          }
          waited += double((t - begin).count());
          const double o = (t - std::max(d, begin)).count() / 1e6;
          late += o > std::min(0.4, per / 20e3), worst = std::max(worst, o), ++n;
        }
        unsafe += p.unsafe();
      }
      std::printf("%-30s %5d us: late %4d of %d, worst %6.3f ms; other wait late %4d of %d, worst %6.3f ms; slept %3.0f%%, spins %4.1f%% of a core, unsafe %llu\n",
                  c.name, per, late, n, worst, other_late, others, other_worst, 100 * slept / waited, 100 * (waited - slept) / (1e3 * per * n), unsafe);
    }
}
int main() {
  interrupted();
  late_waits();
}
