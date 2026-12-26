// any360/sys/time_base.h, the guest's time base.
// On clocks of the test's own (a processor's counter and a host's clock it moves by hand): the rate, the drift against
// the host's clock with a counter that is off or changes its rate, a counter that restarts, cores read apart, a counter
// not to be trusted, a long time without a read; at 50 MHz and at 49.875 MHz, each value beside what the runtime's clock
// gave before on the same machine.
// On the host's clocks: every value at least the last one, on one thread and handed from thread to thread over the
// cores; the low bits; the rate and the origin KeQueryPerformanceFrequency, KeQueryInterruptTime, GetTickCount and
// KeTimeStampBundle share; the drift over `seconds` (10).
// The rates, set before the first read only.
// The clocks of a title without the processor's counter, each against its own form before any360/sys/time_base.h: mftb
// against the runtime's guest clock, segments and origin included; the interrupt time and the tick count against
// variables.cpp's. The comparison a running title makes (time_base_check.h), on counters that are right and wrong.
// Run: sys_time_base_tests [seconds [rate [processor]]]: the host's clocks through the processor's counter with the last
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <random>
#include <string_view>
#include <thread>
#include <vector>

#include "any360/sys/threading.h"
#include "any360/sys/time_base.h"
#include "any360/sys/time_base_check.h"
#include "any360/sys/variables.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#endif

using namespace any360::sys;

namespace {

int g_failures = 0;
#define CHECK(condition)                                         \
  do {                                                           \
    if (!(condition)) {                                          \
      std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                              \
    }                                                            \
  } while (0)

// The clocks of one simulated machine: `ns` the time, the counter at `hz` from `offset`. Each read of the counter takes
// a nanosecond.
struct Machine {
  double ns = 0;
  uint64_t host_hz = 10'000'000;  // Windows' performance counter
  double hz = 4.2e9;
  double cycles = 1e12;
  uint64_t apart = 0;  // cycles this core's counter is behind
  bool steady = true;
  uint64_t reads = 0;
  void Pass(double by) { ns += by, cycles += by * hz * 1e-9; }
};
struct Simulated {
  Machine* m;
  uint64_t Cycles() {
    ++m->reads;
    m->Pass(1);
    return uint64_t(m->cycles) - m->apart;
  }
  uint64_t Host() { return uint64_t(m->ns * 1e-9 * double(m->host_hz)); }
  uint64_t HostHz() const { return m->host_hz; }
  bool Steady() { return m->steady; }
};
using Clock = TimeBaseClock<Simulated>;

uint64_t g_rate = kTimeBaseHz;  // the simulated clocks'
double TicksAt(const Machine& m) { return m.ns * 1e-9 * double(g_rate); }
double Microseconds(double ticks) { return ticks * 1e6 / double(g_rate); }

// Reads `clock` every `step` ns for `seconds`: the largest distance to the machine's time after `settle` seconds, in
// microseconds; every value at least the last.
double Follow(Clock& clock, Machine& m, double seconds, double step, uint64_t& last, double settle = 0) {
  const double start = m.ns;
  double worst = 0;
  while (m.ns - start < seconds * 1e9) {
    m.Pass(step);
    const uint64_t now = clock.Read();
    CHECK(now >= last);
    last = now;
    if (m.ns - start >= settle * 1e9) worst = std::max(worst, std::abs(Microseconds(double(now) - TicksAt(m))));
  }
  return worst;
}

// What the clock before this one gave (rex/chrono: the host's clock at each read, times the reduced ratio of the rates,
// rounded down), on the same machine: the difference of each value.
uint64_t Before(uint64_t host, uint64_t host_hz) {
  const uint64_t divisor = std::gcd(g_rate, host_hz), numerator = g_rate / divisor, denominator = host_hz / divisor;
  return host / denominator * numerator + host % denominator * numerator / denominator;
}
void AgainstTheClockBefore() {
  for (const uint64_t host_hz : {10'000'000ull, 3'579'545ull, 14'318'180ull, 24'000'000ull, 1'000'000'000ull}) {
    // The host's clock at every read.
    Machine m;
    m.host_hz = host_hz, m.steady = false;
    Machine first = m;
    first.Pass(1);
    const uint64_t boot = Simulated{&first}.Host();
    Clock clock(Simulated{&m}, g_rate);
    std::mt19937_64 rng(host_hz);
    uint32_t different = 0;
    constexpr uint32_t kReads = 1'000'000;
    for (uint32_t i = 0; i < kReads; ++i) {
      m.Pass(double(rng() % (i % 1000 ? 5'000 : 100'000'000)));
      const uint64_t now = clock.Read();
      different += now != Before(Simulated{&m}.Host() - boot, host_hz);
    }
    std::printf("host's clock at %llu Hz, time base at %llu: %u of %u reads differ from the clock before\n",
                (unsigned long long)host_hz, (unsigned long long)g_rate, different, kReads);
    CHECK(different == 0);
  }
  // The processor's counter: between two steps of the host's clock where the one before stood still.
  Machine m;
  Clock clock(Simulated{&m}, g_rate);
  std::mt19937_64 rng(5);
  int64_t least = 1 << 30, most = -(1 << 30);
  uint32_t same = 0;
  constexpr uint32_t kReads = 5'000'000;
  for (uint32_t i = 0; i < kReads; ++i) {
    m.Pass(double(rng() % 20'000));
    const int64_t apart = int64_t(clock.Read() - Before(Simulated{&m}.Host(), m.host_hz));
    least = std::min(least, apart), most = std::max(most, apart), same += apart == 0;
  }
  std::printf("processor's counter, time base at %llu: %u reads over %.0f s, %+lld to %+lld ticks from the clock before, %u the "
              "same\n", (unsigned long long)g_rate, kReads, m.ns * 1e-9, (long long)least, (long long)most, same);
  CHECK(clock.FromProcessor() && least >= -10 && most <= 15);
}

// The runtime's guest clock (rex/chrono/clock.cpp): segments, one a change of the ratio, each from the host's count and
// the guest's at its start.
struct RuntimeClock {
  Machine* m;
  uint64_t host_base, guest_base = 0, numerator = 1, denominator = 1;
  explicit RuntimeClock(Machine* machine) : m(machine), host_base(Simulated{machine}.Host()) {}
  uint64_t Read() const {
    const uint64_t host = Simulated{m}.Host(), delta = host > host_base ? host - host_base : 0;
    const uint64_t whole = delta / denominator, rest = delta % denominator;
    return guest_base + whole * numerator + rest * numerator / denominator;
  }
  void SetFrequency(uint64_t rate) {
    uint64_t n = rate * 10, d = m->host_hz * 10;
    const uint64_t divisor = std::gcd(n, d);
    guest_base = Read(), host_base = Simulated{m}.Host(), numerator = n / divisor, denominator = d / divisor;
  }
};
RuntimeClock* g_runtime = nullptr;
uint64_t g_runtime_calls = 0;
uint64_t ReadRuntime() { return ++g_runtime_calls, g_runtime->Read(); }

// variables.cpp's interrupt time before the time base, on Windows.
uint64_t InterruptTimeBefore(int64_t counter, int64_t boot, int64_t rate) {
  const int64_t ticks = counter - boot;
  if (rate == 10000000) return uint64_t(ticks);
  return uint64_t(ticks / rate * 10000000 + ticks % rate * 10000000 / rate);
}

void AsBefore() {
  for (const uint64_t host_hz : {10'000'000ull, 3'579'545ull, 14'318'180ull, 24'000'000ull, 1'000'000'000ull, 25'000'000ull}) {
    std::mt19937_64 rng(host_hz + g_rate);
    Machine m;
    m.host_hz = host_hz, m.ns = double(rng() % 1'000'000'000'000);
    RuntimeClock runtime(&m);
    g_runtime = &runtime, g_runtime_calls = 0;
    m.Pass(double(rng() % 50'000'000));
    const uint64_t boot = Simulated{&m}.Host();
    Clock clock(Simulated{&m}, g_rate, false);
    m.Pass(double(rng() % 900'000'000));
    runtime.SetFrequency(g_rate);
    m.Pass(12'345), runtime.SetFrequency(g_rate);
    m.Pass(double(rng() % 70'000'000));
    const bool whole = g_rate % host_hz == 0;
    CHECK(clock.Adopt(&ReadRuntime, runtime.numerator, runtime.denominator) ==
          (whole ? Clock::Adopted::kComputed : Clock::Adopted::kCalled));
    CHECK(clock.Adopt(&ReadRuntime, 1, 1) == Clock::Adopted::kTooLate && !clock.SetProcessor(true) && clock.SetProcessor(false));
    const uint64_t cycles = m.reads, calls = g_runtime_calls;
    uint32_t count = 0, interrupt = 0, milliseconds = 0;
    constexpr uint32_t kReads = 1'000'000;
    for (uint32_t i = 0; i < kReads; ++i) {
      m.Pass(double(rng() % (i % 1000 ? 5'000 : 100'000'000)));
      count += clock.Read() != runtime.Read();
      const uint64_t host = Simulated{&m}.Host();
      const uint64_t now = time_base::HundredNanoseconds(host - boot, host_hz);
      const uint64_t old = InterruptTimeBefore(int64_t(host), int64_t(boot), int64_t(host_hz));
      interrupt += now != old, milliseconds += uint32_t(now / 10000) != uint32_t(old / 10000);
    }
    std::printf("as before, host's clock at %llu Hz, %llu: of %u reads differ: mftb %u (%s), interrupt time %u, tick count %u\n",
                (unsigned long long)host_hz, (unsigned long long)g_rate, kReads, count,
                whole ? "computed" : "the runtime's function", interrupt, milliseconds);
    CHECK(count == 0 && interrupt == 0 && milliseconds == 0 && m.reads == cycles);
    CHECK(g_runtime_calls - calls == (whole ? 0 : kReads));
  }
  {
    // A clock that is not the ratio it says: read itself, never computed.
    Machine m;
    RuntimeClock runtime(&m);
    g_runtime = &runtime;
    Clock clock(Simulated{&m}, g_rate, false);
    runtime.SetFrequency(g_rate * 2);
    CHECK(clock.Adopt(&ReadRuntime, runtime.numerator, runtime.denominator) == Clock::Adopted::kCalled);
    m.Pass(1e9);
    CHECK(clock.Read() == runtime.Read());
  }
  {
    // Without a clock to adopt: from its own origin, the processor's counter read no more once the first read has
    // settled the mode.
    Machine m;
    Clock clock(Simulated{&m}, g_rate, false);
    clock.Read();
    const uint64_t cycles = m.reads;
    m.Pass(1e9);
    const uint64_t now = clock.Read();
    CHECK(!clock.FromProcessor() && m.reads == cycles && std::abs(Microseconds(double(now) - double(g_rate))) < 0.2);
  }
}

void ComparedInATitle() {
  const auto run = [](Machine& m, TimeBaseCheck<Simulated>& check, double seconds) {
    const double start = m.ns;
    while (m.ns - start < seconds * 1e9) m.Pass(20'000), check.Sample();
  };
  const auto print = [](const char* what, const TimeBaseChecked& r) {
    std::printf("compared in a title, %s: %llu reads, at most %llu ahead, %llu behind (a step is %llu), %llu back\n", what,
                (unsigned long long)r.compared, (unsigned long long)r.ahead, (unsigned long long)r.behind,
                (unsigned long long)r.step, (unsigned long long)r.back);
  };
  {
    Machine m;
    Clock clock(Simulated{&m}, g_rate);
    TimeBaseCheck<Simulated> check(clock);
    CHECK(check.Start());
    run(m, check, 10);
    const TimeBaseChecked r = check.Result();
    print("a right counter", r);
    CHECK(r.compared > 400'000 && r.ahead <= 15 && r.behind <= 10 && r.back == 0 && r.title_back == 0 && r.step == 5);
    m.cycles += 0.0005 * m.hz;
    run(m, check, 0.01);
    print("one 500 us ahead", check.Result());
    CHECK(check.Result().ahead > g_rate / 2100 && check.Result().back == 0);
  }
  {
    Machine m;
    Clock clock(Simulated{&m}, g_rate);
    TimeBaseCheck<Simulated> check(clock);
    CHECK(check.Start());
    run(m, check, 2.3);
    m.cycles -= 0.0005 * m.hz;
    run(m, check, 0.01);
    print("one that went back 500 us", check.Result());
    CHECK(check.Result().behind > g_rate / 2100 && check.Result().back > 0);
    CHECK(check.Title([] { return uint64_t(100); }) == 100 && check.Title([] { return uint64_t(99); }) == 99);
    CHECK(check.Result().title_back == 1);
  }
  {
    Machine m;
    m.steady = false;
    Clock clock(Simulated{&m}, g_rate);
    CHECK(!TimeBaseCheck<Simulated>(clock).Start());
  }
}

void SimulatedTests() {
  static_assert(time_base::Fraction(1, 2) == uint64_t(1) << 63);
  static_assert(time_base::Fraction(1, 3) == 0x5555555555555555ull);
  static_assert(time_base::ToTicks(10'000'000, 10'000'000, 49'875'000) == 49'875'000);
  static_assert(time_base::ToTicks(1'000'000'000ull * 86400 * 365, 1'000'000'000, 50'000'000) == 50'000'000ull * 86400 * 365);
  {
    // The rate, at several of the counter's.
    for (const double hz : {1.0e9, 2.1e9, 3.8e9, 4.2e9, 6.0e9}) {
      Machine m;
      m.hz = hz;
      Clock clock(Simulated{&m}, g_rate);
      uint64_t last = 0;
      const double worst = Follow(clock, m, 12, 20'000, last);
      std::printf("counter at %.1f GHz: at most %.3f us from the host's clock over 12 s, %llu segments\n", hz * 1e-9,
                  worst, (unsigned long long)clock.segments());
      CHECK(clock.FromProcessor() && worst < 2 && clock.jumps() == 0 && clock.segments() < 40);
    }
  }
  {
    // A counter whose rate drifts by 50 millionths: the segments follow the host's clock.
    Machine m;
    Clock clock(Simulated{&m}, g_rate);
    uint64_t last = 0;
    Follow(clock, m, 5, 50'000, last);
    m.hz *= 1 + 50e-6;
    const double worst = Follow(clock, m, 60, 50'000, last);
    std::printf("a counter 50 ppm faster after 5 s: at most %.3f us off over 60 s\n", worst);
    CHECK(worst < 200 && clock.jumps() == 0);
  }
  {
    // The computer slept: the counter starts again at 0, the host's clock stood still, then ran 30 s without a read.
    Machine m;
    Clock clock(Simulated{&m}, g_rate);
    uint64_t last = 0;
    Follow(clock, m, 3, 50'000, last);
    m.cycles = 1000;
    double worst = Follow(clock, m, 0.001, 50'000, last);
    CHECK(clock.jumps() == 1 && worst < 1100);
    worst = Follow(clock, m, 5, 50'000, last, 3);
    CHECK(clock.jumps() == 1 && worst < 20);
    m.Pass(30e9);
    worst = Follow(clock, m, 5, 50'000, last);
    CHECK(clock.jumps() == 1 && worst < 200);
    // It counted through a sleep, and the host's clock did not.
    m.cycles += 100 * m.hz;
    worst = Follow(clock, m, 20, 50'000, last, 3);
    std::printf("after a restart and a sleep: at most %.3f us off, %llu jumps\n", worst, (unsigned long long)clock.jumps());
    CHECK(clock.jumps() == 2 && worst < 200);
    // The same for a sleep shorter than the segment: values up to its end may have been given, none is taken back.
    m.cycles += 0.4 * m.hz;
    Follow(clock, m, 5, 50'000, last);
    CHECK(clock.jumps() == 3);
  }
  {
    // Another core's counter a few cycles behind, just after a segment starts.
    Machine m;
    Clock clock(Simulated{&m}, g_rate);
    uint64_t last = 0;
    Follow(clock, m, 2, 50'000, last);
    const uint64_t segments = clock.segments();
    while (clock.segments() == segments) m.Pass(10'000), last = clock.Read();
    m.apart = 90'000;
    const uint64_t behind = clock.Read();
    CHECK(behind == last && clock.segments() == segments + 1 && clock.jumps() == 0);
  }
  {
    // A counter not to be trusted: the host's clock at every read, asked once.
    Machine m;
    m.steady = false;
    Clock clock(Simulated{&m}, g_rate);
    uint64_t last = 0;
    clock.Read();
    const uint64_t cycles = m.reads;
    const double worst = Follow(clock, m, 1, 50'000, last);
    CHECK(!clock.FromProcessor() && worst < 0.2 && clock.segments() == 0 && m.reads == cycles);
    m.steady = true;
    Follow(clock, m, 1, 50'000, last);
    CHECK(!clock.FromProcessor());
  }
  {
    // A counter slower than the time base fits no rate.
    Machine m;
    m.hz = 10e6;
    Clock clock(Simulated{&m}, g_rate);
    uint64_t last = 0;
    Follow(clock, m, 1, 50'000, last);
    CHECK(!clock.FromProcessor());
  }
}

std::vector<int> Processors() {
  std::vector<int> out;
#if defined(_WIN32)
  DWORD_PTR process = 0, system = 0;
  GetProcessAffinityMask(GetCurrentProcess(), &process, &system);
  for (int i = 0; i < 64; ++i) {
    if (process >> i & 1) out.push_back(i);
  }
#else
  cpu_set_t set;
  CPU_ZERO(&set);
  sched_getaffinity(0, sizeof(set), &set);
  for (int i = 0; i < CPU_SETSIZE; ++i) {
    if (CPU_ISSET(i, &set)) out.push_back(i);
  }
#endif
  return out;
}
void RunOn(int processor) {
#if defined(_WIN32)
  SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << processor);
#else
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(processor, &set);
  pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
#endif
}

void OneThread() {
  constexpr uint32_t kReads = 5'000'000;
  uint64_t last = TimeBase(), same = 0, backwards = 0;
  uint32_t low_bits = 0;
  for (uint32_t i = 0; i < kReads; ++i) {
    const uint64_t now = TimeBase();
    backwards += now < last;
    same += now == last;
    low_bits |= uint32_t(now ^ last);
    last = now;
  }
  std::printf("one thread: %u reads, %llu backwards, %.1f%% equal to the one before, bits changed %08X\n", kReads,
              (unsigned long long)backwards, 100.0 * double(same) / kReads, low_bits);
  CHECK(backwards == 0);
  CHECK(!TimeBaseFromProcessor() || (low_bits & 0xFF) == 0xFF);
}

// Pairs of threads on two processors hand the last value over: each reads after it has seen the other's.
void AcrossCores() {
  const std::vector<int> processors = Processors();
  uint64_t backwards = 0, handed = 0;
  for (size_t i = 0; i < processors.size(); ++i) {
    const int pair[2] = {processors[i], processors[(i + 1 + i % 3) % processors.size()]};
    if (pair[0] == pair[1]) continue;
    constexpr uint32_t kTurns = 40'000;
    std::atomic<uint32_t> turn{0};
    uint64_t value = 0;
    std::atomic<uint64_t> wrong{0};
    const auto run = [&](uint32_t side) {
      RunOn(pair[side]);
      for (uint32_t t = side; t < kTurns; t += 2) {
        while (turn.load(std::memory_order_acquire) != t) {
          std::this_thread::yield();
        }
        const uint64_t now = TimeBase();
        if (now < value) wrong.fetch_add(1);
        value = now;
        turn.store(t + 1, std::memory_order_release);
      }
    };
    std::thread a(run, 0), b(run, 1);
    a.join(), b.join();
    backwards += wrong.load(), handed += kTurns;
  }
  std::printf("across %zu processors: %llu values handed over, %llu backwards\n", processors.size(),
              (unsigned long long)handed, (unsigned long long)backwards);
  CHECK(backwards == 0);
}

// Every thread at once, over several segments: each keeps the largest value any has published.
void AllTogether() {
  std::atomic<uint64_t> newest{0}, backwards{0};
  std::atomic<bool> stop{false};
  std::vector<std::thread> threads;
  const size_t count = std::min<size_t>(8, std::max<size_t>(2, Processors().size()));
  for (size_t i = 0; i < count; ++i) {
    threads.emplace_back([&] {
      while (!stop.load(std::memory_order_relaxed)) {
        const uint64_t seen = newest.load(std::memory_order_acquire), now = TimeBase();
        if (now < seen) backwards.fetch_add(1);
        uint64_t old = newest.load(std::memory_order_relaxed);
        while (old < now && !newest.compare_exchange_weak(old, now, std::memory_order_acq_rel)) {
        }
      }
    });
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(3500));
  stop = true;
  for (std::thread& t : threads) t.join();
  std::printf("%zu threads for 3.5 s: %llu backwards\n", count, (unsigned long long)backwards.load());
  CHECK(backwards.load() == 0);
}

// The guest's other clocks between two reads of the time base.
void OtherClocks() {
  CHECK(KeQueryPerformanceFrequency() == TimeBaseHz());
  static uint32_t reports = 0, reported = 0;
  OnFrequencyAsked([](uint32_t rate) { ++reports, reported = rate; });
  KeQueryPerformanceFrequency(), KeQueryPerformanceFrequency();
  CHECK(reports == 1 && reported == TimeBaseHz());
  const uint64_t other = TimeBaseHz() == kTimeBaseHz ? kTimeBaseHzInTitles : kTimeBaseHz;
  CHECK(!SetTimeBaseHz(other) && SetTimeBaseHz(TimeBaseHz()) && KeQueryPerformanceFrequency() == TimeBaseHz());
  const bool fifths = TimeBaseHz() == kTimeBaseHz;
  const auto units = [&](uint64_t ticks) { return fifths ? ticks / 5 : ticks * 80 / 399; };
  // The interrupt time is the time base in its units, from one origin with the processor's counter, else a constant apart.
  int64_t least = INT64_MIN, most = INT64_MAX;
  for (int i = 0; i < 1000; ++i) {
    const uint64_t before = TimeBase(), interrupt = InterruptTime(), after = TimeBase();
    least = std::max(least, int64_t(interrupt - units(after))), most = std::min(most, int64_t(interrupt - units(before)));
    const uint32_t milliseconds = UptimeMilliseconds();
    CHECK(milliseconds >= interrupt / 10000 && milliseconds <= InterruptTime() / 10000);
  }
  std::printf("the interrupt time against the time base: %lld to %lld units apart\n", (long long)least, (long long)most);
  CHECK(least <= most + 1);
  if (ProcessorTimeBaseAsked()) CHECK(least <= 0 && most >= 0);
}

struct Reading {
  double host_ns, ticks, apart_ns;
};
Reading Both() {
  Reading best{0, 0, 1e30};
  for (int i = 0; i < 50; ++i) {
    const auto a = std::chrono::steady_clock::now();
    const uint64_t ticks = TimeBase();
    const auto b = std::chrono::steady_clock::now();
    const double from = double(std::chrono::duration_cast<std::chrono::nanoseconds>(a.time_since_epoch()).count());
    const double gap = double(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count());
    if (gap < best.apart_ns) best = {from + gap / 2, double(ticks), gap};
  }
  return best;
}

void Drift(int seconds) {
  const Reading start = Both();
  double worst = 0, last = 0;
  for (int i = 0; i < seconds * 10; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const Reading now = Both();
    last = (now.ticks - start.ticks) * 1e9 / double(TimeBaseHz()) - (now.host_ns - start.host_ns);
    worst = std::max(worst, std::abs(last));
  }
  std::printf("against the host's clock over %d s: at most %.0f ns apart, %.0f ns at the end (%.3f ppm); from the %s\n",
              seconds, worst, last, last / (double(seconds) * 1000), TimeBaseFromProcessor() ? "processor's counter" : "host's clock");
  CHECK(worst < 10'000);
}

}  // namespace

int main(int argc, char** argv) {
  const uint64_t rate = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : kTimeBaseHz;
  const bool processor = argc > 3 && std::string_view(argv[3]) == "processor";
  if (processor) CHECK(UseProcessorTimeBase());
  CHECK(!SetTimeBaseHz(48'000'000) && SetTimeBaseHz(rate) && TimeBaseHz() == rate);
  for (const uint64_t rate : {50'000'000ull, 49'875'000ull}) {
    g_rate = rate;
    SimulatedTests();
    AgainstTheClockBefore();
    AsBefore();
    ComparedInATitle();
  }
  CHECK(!TimeBaseFromProcessor() || processor);
  CHECK(ProcessorTimeBaseAsked() == processor && UseProcessorTimeBase() == processor);
  OneThread();
  AcrossCores();
  AllTogether();
  OtherClocks();
  Drift(argc > 1 ? std::max(1, std::atoi(argv[1])) : 10);
  std::printf("sys_time_base_tests: %s\n", g_failures ? "FAILED" : "passed");
  return g_failures ? 1 : 0;
}
