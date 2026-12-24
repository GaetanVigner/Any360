#include "any360/sys/spin_pacer.h"
#include <cstdio>
#include <algorithm>
using namespace any360::sys; using namespace std::chrono;
int main(){ for(int per:{8333,16129,33333}) for(int every:{0,3,7,30}) for(int back:{200,600,3000}) { double w=0,s=0,worst=0; int late=0,n=0; unsigned long long uns=0,calls=0;
 for(unsigned sd=1;sd<=20;++sd){ unsigned r=sd*7919; auto R=[&](unsigned b){r=r*1664525u+1013904223u;return (r>>8)%b;}; SpinPacer p(true); auto t=SpinPacer::Clock::time_point{}+seconds(10),d=t;
  for(int f=0;f<1500;++f){ d+=microseconds(per); t+=microseconds(per/3+R(per/8)); auto ws=t; bool pend=every&&f%every==0; auto at=d-microseconds(R(back)); 
   while(t<d){ if(pend&&t>=at){t+=microseconds(60+R(300));pend=false;} auto q=p.Delay(t),b=nanoseconds(0); auto x=t; t+= q>b? nanoseconds(q)+nanoseconds(microseconds(R(300))):nanoseconds(microseconds(2)); if(q>b)s+=(t-x).count(); p.Returned(t);} 
   w+=(t-ws).count(); double o=(t-std::max(d,ws)).count()/1e6; if(o>0.4)++late; worst=std::max(worst,o); ++n; } uns+=p.stats().unsafe_ends; calls+=p.stats().calls; }
 std::printf("%5d us, 1 in %2d cut within %4d us: late %5d of %d, worst %7.3f ms, slept %3.0f%%, unsafe %llu\n",per,every,back,late,n,worst,100*s/w,uns);} }
