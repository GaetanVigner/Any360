// Timings of XAudio's I3DL2 reverb as C++ (any360/xdk/xaudio_i3dl2.h) against its model (Fable II's recompiled
// sub_82CD6010 and its stages, any360/xdk/xaudio_i3dl2_reference.h): each frame (256 samples, two channels in, four
// out) timed on its own, the two versions' runs alternating, on a state made as in xdk_xaudio_i3dl2_tests; per run the
// average, median and the frames at the 10% and 1% lows (the slowest tenth and hundredth), the process's processor
// share over the run, and what it allocates. Then two floors of the frame on this host: a recurrence of 256
// multiply-adds of the recompiled form (float to double, fma, to float), and the frame's floating-point operations
// (counted from the model) at the host's vector throughput for independent ones; and the row tools/perf_index.py
// reads.
// Run: xdk_xaudio_i3dl2_bench [runs]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <sys/resource.h>
#endif

#include "xdk_bench.h"
#include "xdk_xaudio_i3dl2_state.h"

#include "any360/xdk/xaudio_i3dl2.h"
#include "any360/xdk/xaudio_i3dl2_reference.h"

namespace {

namespace xdk = any360::xdk;
using namespace xaudio_i3dl2_test;

double ProcessSeconds() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  const auto seconds = [](FILETIME t) { return double((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 1e-7; };
  return seconds(kernel) + seconds(user);
#else
  rusage u;
  getrusage(RUSAGE_SELF, &u);
  return double(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + 1e-6 * double(u.ru_utime.tv_usec + u.ru_stime.tv_usec);
#endif
}

struct Stats {
  double average, median, low10, low1, cpu;
};

Stats Summary(std::vector<double> ns, double cpu) {
  std::sort(ns.begin(), ns.end());
  double sum = 0;
  for (double v : ns) sum += v;
  const auto at = [&](double share) { return ns[std::min(ns.size() - 1, size_t(share * double(ns.size())))]; };
  return {sum / double(ns.size()), at(0.5), at(0.9), at(0.99), cpu};
}

// A chain of recompiled multiply-adds (float to double, fma, to float), each on the last: ns a link.
[[gnu::always_inline]] inline double FmaChain() {
  constexpr int kLinks = 1 << 22;
  volatile float seed = 0.999f;
  float x = seed;
  const float b = 0.5f, c = 0.25f;
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < kLinks; ++i) x = xdk::i3dl2::Fma(x, b, c);
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
  seed = x;
  return ns / kLinks;
}

// Eight independent chains of an operation: ns one at the host's throughput. `fma` a recompiled multiply-add, else a
// float multiply.
[[gnu::always_inline]] inline double Throughput(bool fma) {
  constexpr int kRounds = 1 << 20;
  volatile float seed = 0.999f, step = 1.0000001f;
  float x[8];
  for (int k = 0; k < 8; ++k) x[k] = seed + float(k);
  const float b = fma ? 0.5f : step, c = 0.25f;
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < kRounds; ++i) {
    for (int k = 0; k < 8; ++k) x[k] = fma ? xdk::i3dl2::Fma(x[k], b, c) : x[k] * b;
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
  float sum = 0;
  for (float v : x) sum += v;
  seed = sum;
  return ns / (8.0 * kRounds);
}

// Eight independent chains of 8-float vectors: ns one float's operation at the host's vector throughput. `fma` the
// recompiled multiply-add on 8 floats at once (to double in two halves, fma, back to float), else a float multiply.
__attribute__((target("avx2,fma"), noinline)) double VectorThroughput(bool fma) {
  constexpr int kRounds = 1 << 18;
  volatile float seed = 0.999f, step = 1.0000001f;
  __m256 x[8];
  for (int k = 0; k < 8; ++k) x[k] = _mm256_set1_ps(seed + float(k));
  const __m256d b = _mm256_set1_pd(0.5), c = _mm256_set1_pd(0.25);
  const __m256 m = _mm256_set1_ps(step);
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < kRounds; ++i) {
    for (int k = 0; k < 8; ++k) {
      if (fma) {
        const __m256d lo = _mm256_fmadd_pd(_mm256_cvtps_pd(_mm256_castps256_ps128(x[k])), b, c);
        const __m256d hi = _mm256_fmadd_pd(_mm256_cvtps_pd(_mm256_extractf128_ps(x[k], 1)), b, c);
        x[k] = _mm256_set_m128(_mm256_cvtpd_ps(hi), _mm256_cvtpd_ps(lo));
      } else {
        x[k] = _mm256_mul_ps(x[k], m);
      }
    }
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
  float sum = 0;
  for (const __m256& v : x) {
    alignas(32) float lanes[8];
    _mm256_store_ps(lanes, v);
    for (float l : lanes) sum += l;
  }
  seed = sum;
  return ns / (64.0 * kRounds);
}

// Both compiled as the frame is (FrameFma, FramePlain).
__attribute__((target("avx2,fma,movbe"), noinline)) double FmaChainUnit() { return FmaChain(); }
NOINLINE double FmaChainPlain() { return FmaChain(); }
__attribute__((target("avx2,fma,movbe"), noinline)) double ThroughputUnit(bool fma) { return Throughput(fma); }
NOINLINE double ThroughputPlain(bool fma) { return Throughput(fma); }

}  // namespace

int main(int argc, char** argv) {
  const int runs = argc > 1 ? std::atoi(argv[1]) : 5;
  const int frames = 2000;
  Side side;
  std::mt19937 rng(5);
  NewState(side, side, rng, 0, 1.0f, true, true, true);
  NewInputs(side, side, rng);
  std::vector<uint8_t> start(side.At(kState), side.At(kState) + xdk::kXAudioI3dl2StateSize);
  const uint32_t plain = _mm_getcsr() & ~xdk::kXAudioI3dl2FlushMask;
  xdk::XAudioI3dl2Plan plan;
  if (!xdk::XAudioI3dl2Planned(side.m, kStack, kState, kPointers, kPointers + 0x40, plan)) {
    std::printf("xdk_xaudio_i3dl2_bench: the plan declined the bench's state\n");
    return 1;
  }
  const auto run = [&](auto&& frame) {
    std::memcpy(side.At(kState), start.data(), start.size());
    std::vector<double> ns(frames);
    const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
    const double cpu0 = ProcessSeconds();
    const auto t0 = std::chrono::steady_clock::now();
    for (int f = 0; f < frames; ++f) {
      const auto a = std::chrono::steady_clock::now();
      frame();
      ns[f] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count();
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const double cpu = 100.0 * (ProcessSeconds() - cpu0) / wall;
    const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
    xdk_bench::Allocated& al = xdk_bench::g_allocated;
    al.calls += frames, al.bytes += spent.bytes, al.count += spent.count;
    al.max_bytes_a_call = std::max(al.max_bytes_a_call, double(spent.bytes) / frames);
    return Summary(std::move(ns), cpu);
  };
  const auto native_frame = [&] {
    _mm_setcsr(plain);
    uint32_t csr = plain;
    xdk::XAudioI3dl2Reverb(side.m, kStack, kState, plan, csr);
  };
  const auto model_frame = [&] {
    _mm_setcsr(plain);
    xdk::reference::xaudio_i3dl2::Ctx ctx;
    ctx.r1.u64 = kStack;
    ctx.r3.u64 = kState;
    ctx.r4.u64 = kPointers;
    ctx.r5.u64 = kPointers + 0x40;
    xdk::reference::xaudio_i3dl2::sub_82CD6010(ctx, side.m);
  };
  // The bench allocates its per-frame times before timing: only the frames' own allocations are counted.
  xdk_bench::g_allocated = {};
  std::printf("ns a frame        |  average   median  10%% low   1%% low |  CPU%%\n");
  double best_native = 1e30, best_model = 1e30;
  std::vector<double> native_averages, model_averages;
  for (int r = 0; r < runs; ++r) {
    const Stats n = run(native_frame);
    const Stats m = run(model_frame);
    std::printf("run %d native      | %8.0f %8.0f %8.0f %8.0f | %5.1f\n", r + 1, n.average, n.median, n.low10, n.low1,
                n.cpu);
    std::printf("run %d recompiled  | %8.0f %8.0f %8.0f %8.0f | %5.1f   (%.2fx on the median)\n", r + 1, m.average,
                m.median, m.low10, m.low1, m.cpu, m.median / n.median);
    best_native = std::min(best_native, n.median);
    best_model = std::min(best_model, m.median);
    native_averages.push_back(n.average);
    model_averages.push_back(m.average);
  }
  // The native again with late lines' taps under a frame back (those lines run sample by sample in the guest's
  // memory).
  {
    std::mt19937 near_rng(5);
    NewState(side, side, near_rng, 0, 1.0f, true, true, false);
    NewInputs(side, side, near_rng);
    start.assign(side.At(kState), side.At(kState) + xdk::kXAudioI3dl2StateSize);
    const bool planned = xdk::XAudioI3dl2Planned(side.m, kStack, kState, kPointers, kPointers + 0x40, plan);
    const bool blocks = xdk::i3dl2::LateLinesInBlocks(xdk::i3dl2::Guest{side.At(kState)});
    const Stats n = run(native_frame);
    std::printf("native, late lines sample by sample (planned %d, in blocks %d) | %8.0f %8.0f %8.0f %8.0f | %5.1f\n",
                planned, blocks, n.average, n.median, n.low10, n.low1, n.cpu);
  }
  _mm_setcsr(plain);
  const bool fma = xdk::i3dl2::kHostRunsFrameFma;
  const double chain = fma ? FmaChainUnit() : FmaChainPlain();
  const double fma_rate = fma ? ThroughputUnit(true) : ThroughputPlain(true);
  const double float_rate = fma ? ThroughputUnit(false) : ThroughputPlain(false);
  // The frame's floating-point operations, counted from the model's statements on the bench's state (NOTES.md):
  // multiply-adds, the other scalar ones (multiplies, adds, subtracts), and the vector ones (4 floats each). Its
  // longest recurrence: a multiply-add a sample (a late-reverb filter's history), 256 of them.
  // The operations floor takes every operation at the vector units' throughput (8 floats an instruction, as if all
  // of them could be vectorized), with AVX2; the scalar one at the scalar units' throughput is printed beside it.
  constexpr double kMultiplyAdds = 17184, kOthers = 19020 + 386, kLinks = 256;
  const double vector_fma_rate = fma ? VectorThroughput(true) : fma_rate;
  const double vector_float_rate = fma ? VectorThroughput(false) : float_rate;
  const double chain_floor = kLinks * chain;
  const double scalar_floor = kMultiplyAdds * fma_rate + kOthers * float_rate;
  const double ops_floor = kMultiplyAdds * vector_fma_rate + kOthers * vector_float_rate;
  const double bound = std::max(chain_floor, ops_floor);
  std::printf("floors on this host (FMA unit %s): a recompiled multiply-add %.2f ns in a chain, %.3f ns at scalar "
              "throughput, %.4f ns at vector throughput; a float operation %.3f ns scalar, %.4f ns vector; chain %.0f "
              "ns (%.0f links), operations %.0f ns scalar, %.0f ns vector (%.0f multiply-adds, %.0f others); "
              "most possible: %.1fx\n",
              fma ? "used" : "not used", chain, fma_rate, vector_fma_rate, float_rate, vector_float_rate, chain_floor,
              kLinks, scalar_floor, ops_floor, kMultiplyAdds, kOthers, best_model / bound);
  std::printf("XAudio I3DL2 reverb (call), ns a call:\n");
  std::printf("       1 | %8.1f -> %8.1f (%5.2fx) | %8.1f | %8.1f | %8.1f |\n", best_model, best_native,
              best_model / best_native, chain_floor, ops_floor, bound);
  xdk_bench::PrintAllocated("xdk_xaudio_i3dl2_bench");
  return 0;
}
