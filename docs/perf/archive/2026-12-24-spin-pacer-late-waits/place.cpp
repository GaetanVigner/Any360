#include "any360/sys/guest.h"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <vector>
using namespace any360::sys;
int g_bad=0;
#define CHECK(x) do{if(!(x)){++g_bad;std::printf("FAIL line %d: %s\n",__LINE__,#x);}}while(0)
constexpr uint32_t kPcrStackBase=0x70,kPcrStackEnd=0x74,kScratch=0x10000;
struct Scheduler{static uint32_t WaitingPlace(Guest,uint32_t,uint32_t,uint32_t);};
std::vector<uint8_t> mem(0x40000); Guest g{mem.data()};
__attribute__((noinline)) uint32_t Scheduler::WaitingPlace(Guest g, uint32_t pcr, uint32_t sp, uint32_t lr) {
  const uint32_t base = g.Load32(pcr + kPcrStackBase), limit = g.Load32(pcr + kPcrStackEnd);
  uint32_t place = lr;
  for (int level = 0; level < 2; ++level) {
    if (sp < limit || sp >= base || base - sp < 4 || (sp & 3)) break;
    const uint32_t caller = g.Load32(sp);
    if (caller <= sp || caller - sp < 8 || caller >= base) break;
    place = std::rotl(place, 11) ^ g.Load32(caller - 8);
    sp = caller;
  }
  return place;
}
void WaitingPlaceTests() {
  const uint32_t pcr = kScratch + 0x100, limit = kScratch + 0x1000, base = kScratch + 0x2000;
  g.Store32(pcr + 0x70, base);
  g.Store32(pcr + 0x74, limit);
  const uint32_t frame = limit + 0x100, caller = frame + 0x70, above = caller + 0x80;
  g.Store32(frame, caller);
  g.Store32(caller, above);
  g.Store32(above, 0);
  g.Store32(caller - 8, 0x82001000);
  g.Store32(above - 8, 0x82002000);
  const auto place = [&](uint32_t sp, uint32_t lr) { return Scheduler::WaitingPlace(g, pcr, sp, lr); };
  const uint32_t whole = place(frame, 0x82003000);
  CHECK(whole == place(frame, 0x82003000) && whole != place(frame, 0x82003004));
  g.Store32(caller - 8, 0x82001004);
  CHECK(place(frame, 0x82003000) != whole);
  g.Store32(caller - 8, 0x82001000);
  g.Store32(above - 8, 0x82002004);
  CHECK(place(frame, 0x82003000) != whole);
  for (const uint32_t bad : {0u, frame, frame - 4, frame + 4, base, base + 0x100, 0xFFFFFFFCu}) {
    g.Store32(frame, bad);
    CHECK(place(frame, 0x82003000) == 0x82003000);
  }
  for (const uint32_t sp : {0u, limit - 4, frame + 1, base, base + 4, 0xFFFFFFFCu}) CHECK(place(sp, 0x82003000) == 0x82003000);
}

int main(){WaitingPlaceTests();std::printf("%d failed checks\n",g_bad);
 const uint32_t pcr=kScratch+0x100,f=kScratch+0x1100;g.Store32(f,f+0x70);g.Store32(f+0x70,f+0xF0);
 double best=1e9;volatile uint32_t sink=0;for(int k=0;k<15;++k){auto a=std::chrono::steady_clock::now();uint32_t z=0;for(int i=0;i<4000000;++i)z+=Scheduler::WaitingPlace(g,pcr,f,0x82000000u+z%2*4);sink=sink+z;
 best=std::min(best,std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-a).count()/4e6);}std::printf("waiting place %.2f ns\n",best);}
