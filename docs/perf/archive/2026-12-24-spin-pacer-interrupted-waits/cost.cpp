#include "any360/sys/spin_pacer.h"
#include <cstdio>
using namespace any360::sys; using namespace std::chrono;
#ifdef PLACES
struct Pacer { SpinPacers p{true}; auto Delay(SpinPacer::Clock::time_point t) { return p.Delay(t, 0x82001000); } void Returned(SpinPacer::Clock::time_point t) { p.Returned(t); } };
#else
struct Pacer : SpinPacer { Pacer() : SpinPacer(true) {} };
#endif
int main(){ double best=1e9; volatile long long sink=0; for(int k=0;k<15;++k){ Pacer p; auto t=SpinPacer::Clock::time_point{}+seconds(10); auto a=steady_clock::now(); long long z=0;
 for(int i=0;i<4000000;++i){ if(i%4000==0) t+=microseconds(9000); z+=p.Delay(t).count(); t+=microseconds(1); p.Returned(t);} sink=sink+z; best=std::min(best,duration<double,std::nano>(steady_clock::now()-a).count()/4e6);} std::printf("%.2f ns\n",best);}
