// QueryPerformanceCounter and mftb: nanoseconds a call, the fastest of the runs, the runs of the rows alternating.
//   mftb   the runtime's guest clock (what a title's mftb calls without the override); Any360's time base as a title has it
//          by default, with the processor's counter (any360_time_base_processor), and with that counter not trusted
//   KeQueryInterruptTime  as variables.cpp had it before the time base, and now
//   QPC    TDU's function 82692D38 (mr r11,r3; mftb r10; li r3,1; std r10,0(r11); blr) through the PowerPC ABI on each
//          of the two clocks, the native, and the host's own QueryPerformanceCounter
// Run: host_clock_bench [runs]
#include <rex/chrono/clock.h>
#include <rex/ppc.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "any360/host/rexglue.h"
#include "any360/sys/alloc_meter.h"
#include "any360/sys/time_base.h"
#include "any360/sys/variables.h"
#include "any360/xdk/xapi.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

using Function = void (*)(PPCContext&, uint8_t*);
using Clock = uint64_t (*)();

template <Clock Read>
__attribute__((noinline)) void TitleCode(PPCContext& __restrict ctx, uint8_t* base) {
  ctx.r11.u64 = ctx.r3.u64;
  ctx.r10.u64 = Read();
  ctx.r3.s64 = 1;
  const uint64_t big = __builtin_bswap64(ctx.r10.u64);
  *reinterpret_cast<volatile uint64_t*>(base + ctx.r11.u32) = big;
}
__attribute__((noinline)) void Native(PPCContext& __restrict ctx, uint8_t* base) {
  any360::xdk::XapiQueryPerformanceCounter(any360::xdk::Memory{base, 0}, ctx.r3.u32, false, ctx.r3.u64,
                                           [] { return any360::host::rexglue::GuestTimeBase(); });
}
template <Clock Read>
__attribute__((noinline)) void Mftb(PPCContext& __restrict ctx, uint8_t*) {
  ctx.r10.u64 = Read();
}
struct Untrusted : any360::sys::time_base::HostSource {
  static bool Steady() { return false; }
};
template <class Source>
uint64_t WithCounter() {
  static any360::sys::TimeBaseClock<Source> clock;
  return clock.Read();
}
#if defined(_WIN32)
int64_t Counter() {
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  return now.QuadPart;
}
const int64_t kBootCounter = Counter();
const int64_t kCounterRate = [] {
  LARGE_INTEGER rate;
  QueryPerformanceFrequency(&rate);
  return rate.QuadPart;
}();
__attribute__((noinline)) uint64_t InterruptTimeBefore() {
  const int64_t ticks = Counter() - kBootCounter;
  if (kCounterRate == 10000000) return uint64_t(ticks);
  return uint64_t(ticks / kCounterRate * 10000000 + ticks % kCounterRate * 10000000 / kCounterRate);
}
#endif
__attribute__((noinline)) void Nothing(PPCContext& __restrict ctx, uint8_t*) { ctx.r3.s64 = 1; }
#if defined(_WIN32)
__attribute__((noinline)) void HostCounter(PPCContext& __restrict ctx, uint8_t* base) {
  QueryPerformanceCounter(reinterpret_cast<LARGE_INTEGER*>(base + ctx.r3.u32));
}
#endif

struct Row {
  const char* name;
  Function run;
  double best = 1e30;
  uint64_t bytes = 0, count = 0;
};

}  // namespace

int main(int argc, char** argv) {
  const int runs = argc > 1 ? std::max(1, std::atoi(argv[1])) : 21;
  rex::chrono::Clock::set_guest_tick_frequency(any360::sys::kTimeBaseHz);  // as the runtime's setup does
  const std::string chosen = any360::host::rexglue::StartGuestTimeBase(false, false);
  constexpr Clock kRuntime = &rex::chrono::Clock::QueryGuestTickCount, kAny360 = &any360::host::rexglue::GuestTimeBase;
  std::vector<Row> rows = {{"a call that reads no clock", Nothing},
                           {"mftb: the runtime's guest clock", Mftb<kRuntime>},
                           {"mftb: Any360's time base", Mftb<kAny360>},
                           {"mftb: with the processor's counter", Mftb<&WithCounter<any360::sys::time_base::HostSource>>},
                           {"mftb: that counter not trusted", Mftb<&WithCounter<Untrusted>>},
                           {"QPC: the title's code, runtime's clock", TitleCode<kRuntime>},
                           {"QPC: the title's code, Any360's time base", TitleCode<kAny360>},
                           {"QPC: the native", Native}};
#if defined(_WIN32)
  rows.push_back({"QPC: the host's own", HostCounter});
  rows.push_back({"KeQueryInterruptTime before", Mftb<&InterruptTimeBefore>});
#endif
  rows.push_back({"KeQueryInterruptTime", Mftb<&any360::sys::InterruptTime>});
  alignas(64) static uint8_t memory[256];
  static PPCContext ctx;
  constexpr uint32_t kCalls = 200'000;
  for (int r = 0; r < runs; ++r) {
    for (Row& row : rows) {
      Function volatile target = row.run;
      const Function run = target;
      const auto before = any360::sys::ThreadAllocations();
      const auto start = std::chrono::steady_clock::now();
      for (uint32_t i = 0; i < kCalls; ++i) {
        ctx.r3.u64 = 64;
        run(ctx, memory);
      }
      const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
      const auto spent = any360::sys::ThreadAllocations() - before;
      row.bytes += spent.bytes, row.count += spent.count;
      row.best = std::min(row.best, ns / kCalls);
    }
  }
  std::printf("host_clock_bench: %d runs of %u calls; Any360's time base: %s\n", runs, kCalls, chosen.c_str());
  for (const Row& row : rows) {
    std::printf("  %-42s | %7.2f ns | %llu bytes, %llu allocations\n", row.name, row.best, (unsigned long long)row.bytes,
                (unsigned long long)row.count);
  }
  return 0;
}
