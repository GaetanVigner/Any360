// The C runtime's natives (any360/xdk/crt.h, xapi.h) against the title's own recompiled code, and against what the
// host cannot go below: nanoseconds a call for the reference (the title's function as the recompiler writes it, made
// into a model by tools/crt_reference_models.py), the native, the call floor (an empty function taking the same
// call) and the bandwidth floor (hand-written AVX2 or rep movs/stos kernels moving the same bytes on host pointers,
// with no guest address checks; the faster of the two). Bound = the larger of the two floors. Speedup = reference /
// native; reachable = reference / bound: below 100x, no native can reach 100x on that call. A line with a work kernel
// (the strtol core's, _wcsicmp's) also times the least its call must do with nothing checked, on the same calls: the
// frame its handler writes, then the body's reads and arithmetic ("work floor", a bound of its own for the line's
// LIMITS.md row).
// Before timing, each size's first calls run on both sides from the same memory and are compared: r3 (or f1) and
// every byte of the destination, the stack below r1 and the caller's home words. A difference fails the run.
// Run: xdk_crt_limit_bench <image.bin of the title> [repeats] [check | math | host | <part of a line's name>]
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <thread>
#include <tuple>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include <immintrin.h>
#if defined(_WIN32)
#include <intrin.h>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef small
#undef near
#undef far
#else
#include <sys/mman.h>
#endif

#include "xdk_bench.h"

#include "any360/xdk/crt.h"
#include "any360/xdk/crt_reference.h"
#include "any360/xdk/crt_math.h"
#include "any360/xdk/xapi.h"
// A trap of a recompiled function (strtol's divide by a zero base) stops the bench.
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "any360/xdk/ppc_model.h"
// memmove_s's reports (its model's external calls, tools/crt_reference_models.py): counted, not run.
static void CrtReport(any360::xdk::ppc_model::Ctx& ctx, uint32_t address);
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) CrtReport(ctx, address)
#include "crt_reference_models.h"

namespace {

using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
using xdk_bench::Call;
using xdk_bench::kStack;
namespace xdk = any360::xdk;

#ifndef ANY360_CRT_REF_IMAGE_BASE
#define ANY360_CRT_REF_IMAGE_BASE 0x82000000u
#endif
constexpr uint32_t kImageBase = ANY360_CRT_REF_IMAGE_BASE;
Memory g_memory;

bool MapGuest(const char* image_path) {
  const uint64_t span = 1ull << 32;
#if defined(_WIN32)
  auto* base = static_cast<uint8_t*>(VirtualAlloc(nullptr, span, MEM_RESERVE, PAGE_NOACCESS));
  if (!base || !VirtualAlloc(base, xdk_bench::kArena, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
  auto* base = static_cast<uint8_t*>(
      mmap(nullptr, span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  if (base == MAP_FAILED || mprotect(base, xdk_bench::kArena, PROT_READ | PROT_WRITE)) return false;
#endif
  g_memory.base = base;
  std::ifstream f(image_path, std::ios::binary | std::ios::ate);
  if (!f) return false;
  const std::streamsize size = f.tellg();
  f.seekg(0);
  const uint32_t pages = (uint32_t(size) + 0xFFFFu) & ~0xFFFFu;
#if defined(_WIN32)
  if (!VirtualAlloc(base + kImageBase, pages, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
  if (mprotect(base + kImageBase, pages, PROT_READ | PROT_WRITE)) return false;
#endif
  return bool(f.read(reinterpret_cast<char*>(base + kImageBase), size));
}

uint8_t* H(uint32_t address) { return g_memory.Host(address); }

#define AVX2 __attribute__((target("avx2")))

// The host's floors: kernels on host pointers that move the bytes a call must move and nothing else.
AVX2 NOINLINE void CopyAvx2(uint8_t* d, const uint8_t* s, size_t n) {
  if (n >= 32) {
    size_t i = 0;
    for (; i + 128 <= n; i += 128) {
      const __m256i a = _mm256_loadu_si256((const __m256i*)(s + i)), b = _mm256_loadu_si256((const __m256i*)(s + i + 32));
      const __m256i c = _mm256_loadu_si256((const __m256i*)(s + i + 64)), e = _mm256_loadu_si256((const __m256i*)(s + i + 96));
      _mm256_storeu_si256((__m256i*)(d + i), a), _mm256_storeu_si256((__m256i*)(d + i + 32), b);
      _mm256_storeu_si256((__m256i*)(d + i + 64), c), _mm256_storeu_si256((__m256i*)(d + i + 96), e);
    }
    for (; i + 32 <= n; i += 32) _mm256_storeu_si256((__m256i*)(d + i), _mm256_loadu_si256((const __m256i*)(s + i)));
    if (i < n) _mm256_storeu_si256((__m256i*)(d + n - 32), _mm256_loadu_si256((const __m256i*)(s + n - 32)));
  } else if (n >= 16) {
    const __m128i a = _mm_loadu_si128((const __m128i*)s), b = _mm_loadu_si128((const __m128i*)(s + n - 16));
    _mm_storeu_si128((__m128i*)d, a), _mm_storeu_si128((__m128i*)(d + n - 16), b);
  } else if (n >= 8) {
    uint64_t a, b;
    std::memcpy(&a, s, 8), std::memcpy(&b, s + n - 8, 8), std::memcpy(d, &a, 8), std::memcpy(d + n - 8, &b, 8);
  } else if (n >= 4) {
    uint32_t a, b;
    std::memcpy(&a, s, 4), std::memcpy(&b, s + n - 4, 4), std::memcpy(d, &a, 4), std::memcpy(d + n - 4, &b, 4);
  } else {
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
  }
}
AVX2 NOINLINE void FillAvx2(uint8_t* d, uint8_t v, size_t n) {
  if (n >= 32) {
    const __m256i x = _mm256_set1_epi8(char(v));
    size_t i = 0;
    for (; i + 128 <= n; i += 128) {
      _mm256_storeu_si256((__m256i*)(d + i), x), _mm256_storeu_si256((__m256i*)(d + i + 32), x);
      _mm256_storeu_si256((__m256i*)(d + i + 64), x), _mm256_storeu_si256((__m256i*)(d + i + 96), x);
    }
    for (; i + 32 <= n; i += 32) _mm256_storeu_si256((__m256i*)(d + i), x);
    if (i < n) _mm256_storeu_si256((__m256i*)(d + n - 32), x);
  } else if (n >= 16) {
    const __m128i x = _mm_set1_epi8(char(v));
    _mm_storeu_si128((__m128i*)d, x), _mm_storeu_si128((__m128i*)(d + n - 16), x);
  } else {
    const uint64_t x = 0x0101010101010101ull * v;
    if (n >= 8) std::memcpy(d, &x, 8), std::memcpy(d + n - 8, &x, 8);
    else if (n >= 4) std::memcpy(d, &x, 4), std::memcpy(d + n - 4, &x, 4);
    else for (size_t i = 0; i < n; ++i) d[i] = v;
  }
}
// Reads n bytes (every one reaches the result).
AVX2 NOINLINE uint32_t ReadAvx2(const uint8_t* s, size_t n) {
  if (n >= 32) {
    __m256i acc = _mm256_setzero_si256();
    size_t i = 0;
    for (; i + 128 <= n; i += 128) {
      acc = _mm256_or_si256(acc, _mm256_or_si256(_mm256_loadu_si256((const __m256i*)(s + i)),
                                                 _mm256_loadu_si256((const __m256i*)(s + i + 32))));
      acc = _mm256_or_si256(acc, _mm256_or_si256(_mm256_loadu_si256((const __m256i*)(s + i + 64)),
                                                 _mm256_loadu_si256((const __m256i*)(s + i + 96))));
    }
    for (; i + 32 <= n; i += 32) acc = _mm256_or_si256(acc, _mm256_loadu_si256((const __m256i*)(s + i)));
    if (i < n) acc = _mm256_or_si256(acc, _mm256_loadu_si256((const __m256i*)(s + n - 32)));
    return uint32_t(_mm256_movemask_epi8(_mm256_cmpeq_epi8(acc, _mm256_setzero_si256())));
  }
  uint32_t r = 0;
  for (size_t i = 0; i < n; ++i) r |= s[i];
  return r;
}
// The least a scan for a terminator can read when it reads no cache line past the one that stops it: the 64-byte
// lines from the one holding s to the one holding the terminator, each tested (bytes, or 16-bit elements for
// width 2; for kStop also against that byte or element, as strchr and wcschr test their character) before the
// next is read; a wide string at an odd address in the lines read one byte on, whose lanes are its elements. Gives
// the offset of the stopping line.
template <uint32_t kWidth, uint16_t kStop>
AVX2 __attribute__((always_inline)) inline __m256i ZeroHits(const uint8_t* p) {
  const __m256i v = _mm256_loadu_si256((const __m256i*)p);
  if (kWidth == 2) {
    const __m256i zero = _mm256_cmpeq_epi16(v, _mm256_setzero_si256());
    return kStop ? _mm256_or_si256(zero, _mm256_cmpeq_epi16(v, _mm256_set1_epi16(short(kStop >> 8 | (kStop & 0xFF) << 8))))
                 : zero;
  }
  const __m256i zero = _mm256_cmpeq_epi8(v, _mm256_setzero_si256());
  return kStop ? _mm256_or_si256(zero, _mm256_cmpeq_epi8(v, _mm256_set1_epi8(char(kStop)))) : zero;
}
template <uint32_t kWidth, uint16_t kStop = 0>
AVX2 NOINLINE uint32_t LinesFloor(const uint8_t* s) {
  const uint32_t shift = kWidth == 2 ? uint32_t(reinterpret_cast<uintptr_t>(s) & 1u) : 0u;
  const uint32_t skew = uint32_t((reinterpret_cast<uintptr_t>(s) - shift) & 63u);
  const uint8_t* line = s - skew;
  const uint64_t first = (uint64_t(uint32_t(_mm256_movemask_epi8(ZeroHits<kWidth, kStop>(line)))) |
                          uint64_t(uint32_t(_mm256_movemask_epi8(ZeroHits<kWidth, kStop>(line + 32)))) << 32) >> skew;
  if (first) return 0;
  for (line += 64;; line += 64) {
    const __m256i hit = _mm256_or_si256(ZeroHits<kWidth, kStop>(line), ZeroHits<kWidth, kStop>(line + 32));
    if (!_mm256_testz_si256(hit, hit)) return uint32_t(line - s);
  }
}
NOINLINE void CopyRep(uint8_t* d, const uint8_t* s, size_t n) {
#if defined(_WIN32)
  __movsb(d, s, n);
#else
  asm volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
#endif
}
NOINLINE void FillRep(uint8_t* d, uint8_t v, size_t n) {
#if defined(_WIN32)
  __stosb(d, v, n);
#else
  asm volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(v) : "memory");
#endif
}
NOINLINE uint64_t Empty(const Call& c) { return c.size; }

// What a call must move at least: bytes read alone, bytes copied (read and written), bytes written alone.
struct Moved {
  uint32_t read = 0, copied = 0, written = 0;
};

struct Case {
  std::string name;
  std::vector<uint32_t> sizes;        // the size each line is timed at (bytes or elements, as `unit` says)
  const char* unit;
  std::function<std::vector<Call>(uint32_t)> calls;
  std::function<void(const Call&)> prepare;      // memory a call needs, set before timing (not timed)
  std::function<uint64_t(const Call&)> reference;  // r3 (f1's bits for the doubles)
  std::function<uint64_t(const Call&)> native;
  std::function<Moved(const Call&)> moved;
  std::function<void(const Call&)> reset;        // what a timed call must find again (timed on every side)
  uint32_t compare_span = 0;                     // destination bytes compared (0: the call's size)
  bool own_frame = false;                        // a frame below r1 no caller sees: not compared
  uint32_t frame_span = 64;                      // the bytes below r1 compared (unless own_frame)
  std::function<uint64_t(const Call&)> work = nullptr;  // the least a call must do, without its checks (see WorkFloor)
};

uint64_t RunReference(void (*f)(Ctx&, const Memory&), Ctx& ctx) {
  f(ctx, g_memory);
  return ctx.r3.u64;
}

std::vector<Call> SpreadCalls(uint32_t bytes, uint32_t seed) { return xdk_bench::CallsOfSize(bytes, seed); }

// What a native leaves in r3 (or f1), ~0 when it declines.
template <typename F>
uint64_t Returned(F&& f) {
  uint64_t value = 0;
  return f(value) ? value : ~0ull;
}

int g_failures = 0;
int g_declined = 0;

// Every case (a line's sizes, a math case, the host's rows, a check) names itself as it starts and runs under a
// watchdog: a case still running after kCaseSeconds stops the bench (exit 3), so a run never holds a lane for long.
constexpr int64_t kCaseSeconds = 60;
constexpr uint32_t kMaxRepeats = 50;
std::atomic<int64_t> g_case_started{0};
std::atomic<const char*> g_case_name{""};
int64_t NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void StartWatchdog() {
  std::thread([] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      const int64_t started = g_case_started.load();
      if (started && NowNs() - started > kCaseSeconds * 1000000000ll) {
        std::printf("ABORTED: case \"%s\" ran past %lld s\n", g_case_name.load(), static_cast<long long>(kCaseSeconds));
        std::fflush(stdout);
        std::_Exit(3);
      }
    }
  }).detach();
}
struct CaseClock {
  explicit CaseClock(const std::string& name) : name_(name) {
    std::printf("[case] %s\n", name_.c_str());
    std::fflush(stdout);
    g_case_name = name_.c_str();
    g_case_started = NowNs();
  }
  ~CaseClock() {
    g_case_started = 0;
    std::fflush(stdout);
  }
  std::string name_;
};

// Both sides from the same memory: r3 and the bytes a call may write.
void Check(const Case& c, const std::vector<Call>& calls, uint32_t size) {
  const uint32_t n = std::min<uint32_t>(64, uint32_t(calls.size()));
  for (uint32_t i = 0; i < n; ++i) {
    const Call& call = calls[i];
    c.prepare(call);
    const uint32_t span = (c.compare_span ? c.compare_span : call.size) + 64, below = c.frame_span;
    std::vector<uint8_t> dest0(H(call.dest), H(call.dest) + span), stack0(H(kStack - below), H(kStack + 64));
    if (c.reset) c.reset(call);
    const uint64_t r_ref = c.reference(call);
    std::vector<uint8_t> dest1(H(call.dest), H(call.dest) + span), stack1(H(kStack - below), H(kStack + 64));
    std::memcpy(H(call.dest), dest0.data(), span), std::memcpy(H(kStack - below), stack0.data(), below + 64);
    if (c.reset) c.reset(call);
    const uint64_t r_nat = c.native(call);
    const bool same = r_ref == r_nat && std::memcmp(dest1.data(), H(call.dest), span) == 0 &&
                      std::memcmp(stack1.data() + (c.own_frame ? below : 0), H(kStack - (c.own_frame ? 0 : below)),
                                  c.own_frame ? 64 : below + 64) == 0;
    if (!same) {
      if (g_failures < 20 || i == 0)
        std::printf("DIFFERENT: %s size %u call %u: r3 %llx / %llx\n", c.name.c_str(), size, i,
                    (unsigned long long)r_ref, (unsigned long long)r_nat);
      ++g_failures;
    }
  }
}

// The fastest of three host kernels for each part (AVX2 loops, rep movsb / stosb, the host C library's memmove and
// memset, which also copy backwards where the ranges overlap), called as the natives are, through a std::function,
// with the bytes to move worked out before timing.
double FloorBandwidth(const std::vector<Call>& calls, uint32_t repeats, const Case& c) {
  const uint32_t rounds = xdk_bench::Rounds(calls);
  std::vector<Moved> moved(calls.size());
  for (size_t i = 0; i < calls.size(); ++i) moved[i] = c.moved(calls[i]);
  double best = 1e30;
  for (int kernel = 0; kernel < 3; ++kernel) {
    const std::function<uint64_t(const Call&)> floor = [&, kernel](const Call& call) -> uint64_t {
      const Moved& m = moved[size_t(&call - calls.data())];
      uint8_t* d = H(call.dest);
      const uint8_t* s = H(call.source);
      uint32_t v = 0;
      if (m.read) v += ReadAvx2(s, m.read);
      if (m.copied) kernel == 0 ? CopyAvx2(d, s, m.copied) : kernel == 1 ? CopyRep(d, s, m.copied) : (void)std::memmove(d, s, m.copied);
      if (m.written) kernel == 0 ? FillAvx2(d, 0x5A, m.written) : kernel == 1 ? FillRep(d, 0x5A, m.written) : (void)std::memset(d, 0x5A, m.written);
      return v;
    };
    for (uint32_t r = 0; r < repeats; ++r) {
      best = std::min(best, xdk_bench::Run(calls, rounds, [&](const Call& call) -> uint32_t {
        if (c.reset) c.reset(call);
        return uint32_t(floor(call));
      }));
    }
  }
  return best;
}

// The process's processor time (user and kernel), ns.
double ProcessCpuNs() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user;
  GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
  const auto ns = [](FILETIME t) { return double((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 100.0; };
  return ns(kernel) + ns(user);
#else
  timespec t{};
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
  return double(t.tv_sec) * 1e9 + double(t.tv_nsec);
#endif
}

// Every pass over the calls of every run of one side (ns a call), and the processor time over the wall time of its
// runs.
struct Samples {
  std::vector<double> ns;
  double cpu_ns = 0, wall_ns = 0;
  double Percentile(double p) const {
    std::vector<double> sorted = ns;
    std::sort(sorted.begin(), sorted.end());
    return sorted.empty() ? 0.0 : sorted[std::min(sorted.size() - 1, size_t(p * double(sorted.size() - 1) + 0.5))];
  }
  double Average() const {
    double sum = 0;
    for (double v : ns) sum += v;
    return ns.empty() ? 0.0 : sum / double(ns.size());
  }
};

// xdk_bench::Run, each pass over the calls timed on its own into `samples` (reserved before the run, so the
// allocations it counts are the calls').
template <typename F>
double RunSampled(const std::vector<Call>& calls, uint32_t rounds, F&& f, Samples& samples) {
  uint32_t done = 0;
  samples.ns.reserve(samples.ns.size() + rounds);
  const double cpu0 = ProcessCpuNs();
  const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
  const auto start = std::chrono::steady_clock::now();
  auto pass_start = start;
  for (uint32_t round = 0; round < rounds; ++round) {
    for (const Call& c : calls) done += f(c);
    const auto pass_end = std::chrono::steady_clock::now();
    samples.ns.push_back(std::chrono::duration<double, std::nano>(pass_end - pass_start).count() / double(calls.size()));
    pass_start = pass_end;
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
  const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
  samples.cpu_ns += ProcessCpuNs() - cpu0, samples.wall_ns += ns;
  const uint64_t n = uint64_t(rounds) * calls.size();
  auto& a = xdk_bench::g_allocated;
  a.calls += n, a.bytes += spent.bytes, a.count += spent.count;
  a.max_bytes_a_call = std::max(a.max_bytes_a_call, n ? double(spent.bytes) / double(n) : 0.0);
  xdk_bench::g_sink = xdk_bench::g_sink + done;
  return ns / (double(rounds) * double(calls.size()));
}

void PrintSamples(const char* side, const Samples& s) {
  std::printf("    %s: avg %.2f, median %.2f, 10%% low %.2f, 1%% low %.2f ns over %zu passes, cpu %.1f%%\n", side,
              s.Average(), s.Percentile(0.5), s.Percentile(0.9), s.Percentile(0.99), s.ns.size(),
              s.wall_ns > 0 ? 100.0 * s.cpu_ns / s.wall_ns : 0.0);
}

void Measure(const Case& c, uint32_t repeats) {
  const CaseClock clock(c.name);
  if (std::string(c.unit) == "check") {
    for (uint32_t size : c.sizes) Check(c, c.calls(size), size);
    return;
  }
  std::printf("%s (%s), ns a call: reference -> native (speed), call floor, bandwidth floor, bound, native / bound, reachable\n",
              c.name.c_str(), c.unit);
  for (uint32_t size : c.sizes) {
    std::vector<Call> calls = c.calls(size);
    Check(c, calls, size);
    for (const Call& call : calls) c.prepare(call);
    auto ref = [&](const Call& call) -> uint32_t {
      if (c.reset) c.reset(call);
      return uint32_t(c.reference(call));
    };
    auto nat = [&](const Call& call) -> uint32_t {
      if (c.reset) c.reset(call);
      return uint32_t(c.native(call));
    };
    Samples s_ref, s_nat;
    double t_ref = 1e30, t_nat = 1e30;
    {
      const uint32_t rounds = xdk_bench::Rounds(calls);
      for (uint32_t r = 0; r < repeats; ++r) {
        t_ref = std::min(t_ref, RunSampled(calls, rounds, ref, s_ref));
        t_nat = std::min(t_nat, RunSampled(calls, rounds, nat, s_nat));
      }
    }
    const std::function<uint64_t(const Call&)> empty = Empty;
    const double t_call = xdk_bench::Fastest(calls, repeats, [&](const Call& call) -> uint32_t {
      if (c.reset) c.reset(call);
      return uint32_t(empty(call));
    });
    const double t_bw = c.moved ? FloorBandwidth(calls, repeats, c) : 0.0;
    const double bound = std::max(t_call, t_bw);
    std::printf("  %8u | %10.2f -> %9.2f (%7.2fx) | %7.2f | %9.2f | %9.2f | %5.0f%% | %8.2fx\n", size, t_ref, t_nat,
                t_ref / t_nat, t_call, t_bw, bound, 100.0 * bound / t_nat, t_ref / bound);
    PrintSamples("reference", s_ref);
    PrintSamples("native   ", s_nat);
    if (c.work) {
      const double t_work = xdk_bench::Fastest(calls, repeats, [&](const Call& call) -> uint32_t { return uint32_t(c.work(call)); });
      std::printf("    work floor %u: %.2f ns, native / work floor %.0f%%, reference / work floor %.2fx\n", size, t_work,
                  100.0 * t_work / t_nat, t_ref / t_work);
    }
  }
}

// Strings of `length` elements of `width` bytes at a call's addresses: letters, then the terminator.
void PutString(uint32_t address, uint32_t length, uint32_t width, uint32_t salt = 0) {
  uint8_t* p = H(address);
  for (uint32_t i = 0; i < length; ++i) {
    const uint8_t ch = uint8_t('a' + (i + salt) % 26);
    if (width == 1) p[i] = ch;
    else p[2 * i] = 0, p[2 * i + 1] = ch;
  }
  std::memset(p + size_t(length) * width, 0, width);
}

// Strings that keep their contents while every call is prepared before timing: each call its own slot on each side
// (at a random offset below 16 bytes), as many calls as fill 256 KB a side, from 16 to 1024.
std::vector<Call> StringCalls(uint32_t length, uint32_t width, uint32_t seed) {
  const uint32_t stride = ((length + 1) * width + 16 + 63) & ~63u;
  const uint32_t count = std::clamp((256u << 10) / stride, 16u, 1024u);
  std::vector<Call> calls(count);
  xdk_bench::Random random(seed);
  for (uint32_t i = 0; i < count; ++i) {
    calls[i].size = length;
    calls[i].dest = 4096 + i * stride + random.Next() % 16;
    calls[i].source = (8u << 20) + i * stride + random.Next() % 16;
  }
  return calls;
}

// Strings spread over 44 MB, one every 128 bytes (or every whole number of lines a longer string takes), each one's
// first byte in the last 16 bytes of a cache line (an even byte for wide strings), called in a shuffled order: the
// lines the calls read do not stay in the caches from one pass over the calls to the next, and the processor's
// prefetch cannot guess the next one.
std::vector<Call> ColdStringCalls(uint32_t length, uint32_t width = 1) {
  const uint32_t stride = std::max<uint32_t>(128, ((length + 1) * width + 64 + 63) & ~63u);
  const uint32_t count = (44u << 20) / stride;
  std::vector<Call> calls(count);
  for (uint32_t i = 0; i < count; ++i) {
    calls[i].size = length;
    calls[i].dest = 4096;
    calls[i].source = (16u << 20) + i * stride + 48 + ((i * 7) % 16) / width * width;
  }
  xdk_bench::Random random(length * 131 + 7);
  for (uint32_t i = count - 1; i > 0; --i) std::swap(calls[i], calls[random.Next() % (i + 1)]);
  return calls;
}

// The batch-1 CrtStrchr (unaligned blocks from the first byte), kept to time against the aligned one.
namespace previous {
[[gnu::noinline]] inline bool StrchrBlocks(const Memory& memory, uint64_t string_register, uint32_t character,
                                           uint64_t& r3) {
  const uint32_t string = uint32_t(string_register), span = xdk::PlainSpan(string);
  uint32_t i = span < xdk::detail::kScalarHead ? span : xdk::detail::kScalarHead;
  const uint8_t* bytes = memory.Host(string);
  const __m128i wanted = _mm_set1_epi8(char(character));
  const uint32_t can_match = character - 1u < 255u ? 0xFFFFu : 0u;
  while (i < span) {
    i = xdk::detail::SkipBlocks(bytes, bytes, i, span, [&](uint32_t at) {
      const __m128i v = xdk::detail::Block(bytes + at);
      return xdk::detail::ZeroBytes(v) | (xdk::detail::Mask(_mm_cmpeq_epi8(v, wanted)) & can_match);
    });
    if (i >= span) break;
    const uint8_t byte = bytes[i];
    if (character ? byte == character : byte == 0) {
      r3 = (string_register & 0xFFFFFFFF00000000ull) | (string + i);
      return true;
    }
    if (!byte) {
      r3 = 0;
      return true;
    }
    ++i;
  }
  return false;
}
[[gnu::always_inline]] inline bool CrtStrchr(const Memory& memory, uint64_t string_register, uint32_t character,
                                             uint64_t& r3) {
  const uint32_t string = uint32_t(string_register), span = xdk::PlainSpan(string);
  if (!span) return false;
  const uint8_t* bytes = memory.Host(string);
  constexpr uint32_t kHead = xdk::detail::kScalarHead;
  if (span >= kHead && xdk::detail::PageRoom(bytes) >= kHead) {
    const __m128i wanted = _mm_set1_epi8(char(character));
    const uint32_t can_match = character - 1u < 255u ? 0xFFFFu : 0u;
    for (uint32_t at = 0; at < kHead; at += 16) {
      const __m128i v = xdk::detail::Block(bytes + at);
      if (const uint32_t stop = xdk::detail::ZeroBytes(v) | (xdk::detail::Mask(_mm_cmpeq_epi8(v, wanted)) & can_match)) {
        const uint32_t i = at + uint32_t(__builtin_ctz(stop));
        const uint8_t byte = bytes[i];
        r3 = (character ? byte == character : byte == 0) ? (string_register & 0xFFFFFFFF00000000ull) | (string + i) : 0;
        return true;
      }
    }
    return StrchrBlocks(memory, string_register, character, r3);
  }
  const uint32_t head = span < kHead ? span : kHead;
  for (uint32_t i = 0; i < head; ++i) {
    const uint8_t byte = bytes[i];
    if (character ? byte == character : byte == 0) {
      r3 = (string_register & 0xFFFFFFFF00000000ull) | (string + i);
      return true;
    }
    if (!byte) {
      r3 = 0;
      return true;
    }
  }
  return StrchrBlocks(memory, string_register, character, r3);
}
}  // namespace previous

// The batch-2 natives of the scans this batch changed (16-byte aligned blocks; strlen by the host's memchr; wcsstr
// after both terminators), kept to time against the new ones on the same calls.
namespace batch2 {
inline bool CrtStrlen(const Memory& memory, uint32_t string, uint64_t& r3) {
  const uint32_t span = xdk::PlainSpan(string);
  if (!span) return false;
  const uint8_t* bytes = memory.Host(string);
  const void* end = std::memchr(bytes, 0, span);
  if (!end) return false;
  r3 = uint32_t(static_cast<const uint8_t*>(end) - bytes);
  return true;
}
[[gnu::always_inline]] inline bool CrtStrchr(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3) {
  const uint32_t string = uint32_t(string_register), span = xdk::PlainSpan(string);
  if (!span) return false;
  const uint8_t* bytes = memory.Host(string);
  const __m128i wanted = _mm_set1_epi8(char(character));
  const uint32_t can_match = character - 1u < 255u ? 0xFFFFu : 0u;
  const auto stops = [&](const uint8_t* block) {
    const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(block));
    return xdk::detail::ZeroBytes(v) | (xdk::detail::Mask(_mm_cmpeq_epi8(v, wanted)) & can_match);
  };
  const uint32_t skew = string & 15u;
  uint32_t at = 0, stop = stops(bytes - skew) >> skew;
  if (!stop) {
    for (at = 16 - skew; at < span; at += 16) {
      if ((stop = stops(bytes + at))) break;
    }
    if (!stop) return false;
  }
  const uint32_t i = at + uint32_t(__builtin_ctz(stop));
  const uint8_t byte = bytes[i];
  r3 = (character ? byte == character : byte == 0) ? (string_register & 0xFFFFFFFF00000000ull) | (string + i) : 0;
  return true;
}
inline bool CrtWcschr(const Memory& memory, uint64_t string_register, uint32_t character, uint64_t& r3) {
  const uint32_t string = uint32_t(string_register), count = xdk::PlainSpan(string) / 2;
  if (!count) return false;
  const uint8_t* p = memory.Host(string);
  const uint32_t wanted = character & 0xFFFFu;
  const __m128i w = _mm_set1_epi16(short(((wanted & 0xFF) << 8) | (wanted >> 8)));
  if (string & 1u) {
    for (uint32_t i = 0; i < count; ++i) {
      if (2 * i >= xdk::detail::kWideHead) {
        i = xdk::detail::SkipBlocks(p, p, 2 * i, 2 * count, [&](uint32_t at) {
              const __m128i v = xdk::detail::Block(p + at);
              return xdk::detail::ZeroElements(v) | xdk::detail::Mask(_mm_cmpeq_epi16(v, w));
            }) / 2;
        if (i >= count) break;
      }
      const uint32_t element = uint32_t(p[2 * i]) << 8 | p[2 * i + 1];
      if (element == wanted || !element) {
        r3 = element == wanted ? string_register + 2 * uint64_t(i) : 0;
        return true;
      }
    }
    return false;
  }
  const auto stops = [&](const uint8_t* block) {
    const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(block));
    return xdk::detail::ZeroElements(v) | xdk::detail::Mask(_mm_cmpeq_epi16(v, w));
  };
  const uint32_t skew = string & 15u;
  uint32_t at = 0, stop = stops(p - skew) >> skew;
  if (!stop) {
    for (at = 16 - skew; at < 2 * count; at += 16) {
      if ((stop = stops(p + at))) break;
    }
    if (!stop) return false;
  }
  const uint32_t i = (at + uint32_t(__builtin_ctz(stop))) / 2;
  const uint32_t element = uint32_t(p[2 * i]) << 8 | p[2 * i + 1];
  r3 = element == wanted ? string_register + 2 * uint64_t(i) : 0;
  return true;
}
inline bool CrtWcsstr(const Memory& memory, uint64_t string_register, uint32_t needle, uint64_t& r3) {
  const uint32_t needle_count = xdk::PlainSpan(needle) / 2;
  if (!needle_count) return false;
  const uint8_t* wanted = memory.Host(needle);
  if (!(wanted[0] | wanted[1])) {
    r3 = string_register;
    return true;
  }
  const uint32_t string = uint32_t(string_register), string_count = xdk::PlainSpan(string) / 2;
  if (!string_count) return false;
  const uint8_t* bytes = memory.Host(string);
  if (!(bytes[0] | bytes[1])) {
    r3 = 0;
    return true;
  }
  const uint32_t n = xdk::detail::ZeroElementIndex(wanted, needle_count);
  if (n == needle_count) return false;
  const uint32_t m = xdk::detail::ZeroElementIndex(bytes, string_count);
  if (m == string_count) return false;
  if (n > m) {
    r3 = 0;
    return true;
  }
  const uint32_t last = m - n;
  const __m128i first = _mm_set1_epi16(short(wanted[1] << 8 | wanted[0]));
  const __m128i second = n > 1 ? _mm_set1_epi16(short(wanted[3] << 8 | wanted[2])) : first;
  const uint32_t step = n > 1 ? 2 : 0;
  for (uint32_t at = 0; at <= last; ++at) {
    if (last - at >= 8) {
      at = xdk::detail::SkipBlocks(bytes, bytes + step, 2 * at, 2 * (last + 1), [&](uint32_t i) {
             return xdk::detail::Mask(_mm_and_si128(_mm_cmpeq_epi16(xdk::detail::Block(bytes + i), first),
                                                    _mm_cmpeq_epi16(xdk::detail::Block(bytes + step + i), second)));
           }) / 2;
      if (at > last) break;
    }
    if (bytes[2 * at] == wanted[0] && bytes[2 * at + 1] == wanted[1] &&
        std::memcmp(bytes + 2 * at, wanted, 2 * size_t(n)) == 0) {
      r3 = string_register + 2 * uint64_t(at);
      return true;
    }
  }
  r3 = 0;
  return true;
}
}  // namespace batch2

Ctx& Fresh() {
  static Ctx ctx;
  ctx.r1.u64 = kStack;
  return ctx;
}

#ifdef ANY360_CRT_REF_ERRNO
// The two reports of a title's checked copies, for its model: _errno gives a word of the arena, _invalid_parameter
// returns, as a title's own handler may.
constexpr uint32_t kErrno = 0x800;
struct Reports {
  uint32_t errno_calls, invalid_calls;
} g_reports;
}  // namespace
static void CrtReport(Ctx& ctx, uint32_t address) {
  if (address == ANY360_CRT_REF_ERRNO) ++g_reports.errno_calls, ctx.r3.u64 = kErrno;
  else ++g_reports.invalid_calls;
}
namespace {
#endif

// Crackdown's C runtime: the word holding the current locale's info (strtol's; another title's from its strtol core,
// ANY360_CRT_REF_LOCALE_POINTER) and the static locale info with isdigit's bits (read from their code).
#ifdef ANY360_CRT_REF_LOCALE_POINTER
constexpr uint32_t kLocalePointer = ANY360_CRT_REF_LOCALE_POINTER;
#else
constexpr uint32_t kLocalePointer = 0x82BA44C8;
#endif
const xdk::CrtCtypeBuild kIsdigit{0x82BA43E8, 4};
// What the strtol core leaves below r1 before it reads anything: __savegprlr_23 (r23-r31, lr through r12) and its
// 160-byte frame's back chain, stored by the handler's code (any360/host/xdk_natives.h: SaveGprLr), `save_first` a
// value the compiler cannot fold, as the handler's build gives it.
void CoreFrame(uint32_t save_first = 23) {
  const Ctx& x = Fresh();
  const uint64_t gpr[10] = {x.r22.u64, x.r23.u64, x.r24.u64, x.r25.u64, x.r26.u64,
                            x.r27.u64, x.r28.u64, x.r29.u64, x.r30.u64, x.r31.u64};
  asm volatile("" : "+r"(save_first));
  xdk::detail::StoreGprSave(g_memory, kStack, gpr, save_first, uint32_t(x.lr));
  const uint32_t chain = __builtin_bswap32(kStack);
  std::memcpy(H(kStack - 160), &chain, 4);
}
// The least a strtol core call does whatever its code, with nothing checked: the registers it keeps, lr and its back
// chain stored below r1 (big-endian, as the core leaves them), the locale's info, byte width and table words read in
// turn, then the string: spaces and a sign by the table's classes, base 0's and base 16's prefix, each digit's value
// from its class with the multiply and add checked for overflow, the end pointer stored when there is one.
template <uint32_t kSaveFirst, typename Value>
uint64_t ParseWork(const Call& c, uint32_t base, uint32_t end_pointer) {
  uint8_t* frame = H(kStack);
  const Ctx& x = Fresh();
  const uint64_t gpr[10] = {x.r22.u64, x.r23.u64, x.r24.u64, x.r25.u64, x.r26.u64,
                            x.r27.u64, x.r28.u64, x.r29.u64, x.r30.u64, x.r31.u64};
  for (uint32_t n = kSaveFirst; n < 32; ++n) {
    const uint64_t v = __builtin_bswap64(gpr[n - 22]);
    std::memcpy(frame - 8 * (33 - n), &v, 8);
  }
  const uint32_t lr = __builtin_bswap32(uint32_t(x.lr)), chain = __builtin_bswap32(kStack);
  std::memcpy(frame - 8, &lr, 4);
  std::memcpy(frame - 160, &chain, 4);
  const auto word = [](uint32_t at) {
    uint32_t v;
    std::memcpy(&v, H(at), 4);
    return __builtin_bswap32(v);
  };
  const uint32_t info = word(kLocalePointer);
  const uint32_t width = word(info + 172);
  const uint8_t* table = H(word(info + 200));
  const auto cls = [table](uint32_t ch) { return uint32_t(table[2 * ch]) << 8 | table[2 * ch + 1]; };
  const uint8_t* s = H(c.source);
  const uint8_t* p = s;
  while (cls(*p) & 8) ++p;
  const bool minus = *p == '-';
  if (*p == '-' || *p == '+') ++p;
  if (base == 0) base = *p != '0' ? 10 : (p[1] | 32) == 'x' ? 16 : 8;
  if (base == 16 && *p == '0' && (p[1] | 32) == 'x') p += 2;
  const uint8_t* digits = p;
  Value value = 0;
  bool overflow = false;
  for (;; ++p) {
    const uint32_t k = cls(*p);
    const uint32_t d = k & 4 ? *p - uint32_t('0') : k & 0x103 ? (*p | 32u) - uint32_t('a') + 10 : 99;
    if (d >= base) break;
    overflow |= __builtin_mul_overflow(value, Value(base), &value);
    overflow |= __builtin_add_overflow(value, Value(d), &value);
  }
  if (end_pointer) {
    const uint32_t end = __builtin_bswap32(p == digits ? c.source : c.source + uint32_t(p - s));
    std::memcpy(H(end_pointer), &end, 4);
  }
  return (overflow ? ~0ull : minus ? 0 - uint64_t(value) : uint64_t(value)) + width;
}
// What memcpy_s, memmove_s and _wcsicmp leave below r1 besides their callee's writes, as their handlers write it
// (any360/host/xdk_natives.h): memcpy_s __savegprlr_29 and its 112-byte frame; memmove_s lr, r31 and its 96-byte
// frame; _wcsicmp lr and its 96-byte frame.
void MemcpySFrame() {
  Ctx& x = Fresh();
  any360::xdk::ppc_model::SaveGprLr(x, g_memory, 29);
  any360::xdk::ppc_model::Store32(g_memory, kStack - 112, kStack);
}
void MemmoveSFrame() {
  Ctx& x = Fresh();
  any360::xdk::ppc_model::Store32(g_memory, kStack - 8, uint32_t(x.lr));
  any360::xdk::ppc_model::Store64(g_memory, kStack - 16, x.r31.u64);
  any360::xdk::ppc_model::Store32(g_memory, kStack - 96, kStack);
}
void WcsicmpFrame() {
  Ctx& x = Fresh();
  const uint32_t lr = __builtin_bswap32(uint32_t(x.lr)), chain = __builtin_bswap32(kStack);
  std::memcpy(H(kStack - 8), &lr, 4);
  std::memcpy(H(kStack - 96), &chain, 4);
}
// _wcsicmp's work with nothing checked: the frame, then both strings (from 32 elements on an AVX2 host first by
// 64-byte blocks of equal nonzero elements) 16 bytes a step, each block's elements compared raw and lowered, the
// result from the first element that ends the work.
uint64_t WcsicmpWork(const Call& c) {
  WcsicmpFrame();
  const uint8_t* a = H(c.dest);
  const uint8_t* b = H(c.source);
  uint32_t from = 0;
  if (c.size >= 32 && xdk::HostHasAvx2()) from = xdk::detail::SkipEqualElements64(a, b, 0, 1u << 30);
  for (uint32_t at = from;; at += 16) {
    if (const uint32_t stop = xdk::detail::WcsicmpStops(xdk::detail::Block(a + at), xdk::detail::Block(b + at))) {
      const uint32_t i = at + uint32_t(__builtin_ctz(stop));
      const uint32_t x = xdk::detail::LowerElement(uint32_t(a[i]) << 8 | a[i + 1]);
      const uint32_t y = xdk::detail::LowerElement(uint32_t(b[i]) << 8 | b[i + 1]);
      return uint64_t(int64_t(x) - int64_t(y));
    }
  }
}
const std::vector<uint32_t> kDigits = {1, 2, 4, 6, 9};
// Numbers of `digits` digits, each call its own string (spaces and a sign in front of some), the end pointer's
// word at the call's destination.
std::vector<Call> NumberCalls(uint32_t digits) { return StringCalls(digits + 8, 1, digits * 11 + 5); }
void PutNumber(const Call& c, bool hex) {
  uint8_t* p = H(c.source);
  const uint32_t digits = c.size - 8;
  uint32_t n = 0, salt = c.source * 2654435761u;
  for (uint32_t i = 0; i < salt % 3; ++i) p[n++] = ' ';
  if (salt & 8) p[n++] = (salt & 16) ? '-' : '+';
  if (hex) p[n++] = '0', p[n++] = 'x';
  for (uint32_t i = 0; i < digits; ++i) {
    const uint32_t d = (salt >> (i % 24)) % (hex ? 16 : 10);
    p[n++] = uint8_t(d < 10 ? '0' + d : 'a' + d - 10);
  }
  if (hex && digits >= 8) {
    for (uint32_t i = 0; i + 7 < digits; ++i) p[n - digits + i] = '0';
    p[n - 7] = uint8_t('0' + (salt >> 5) % 8);
  }
  p[n] = 0;
}
// Edge strings, one a call by its slot, and the base each is read in.
const char* const kEdges[] = {"0x", "0xg", "0X1F", "08", "077", "0", "-0", "+0x7fffffff", "-0x80000000", "2147483647",
                              "-2147483648", "  \t\n-1", "z", "Z9", "zz", "-", "+", "", " ", "1z", "0x0x1", "0b101",
                              "00000000000000000000000000000001", "\xB2", "\x80\x31", "1\xFF", "+-1", "--1"};
constexpr uint32_t kEdgeBases[] = {0, 2, 8, 10, 16, 36};
uint32_t EdgeIndex(const Call& c) { return (c.source / 64) % uint32_t(std::size(kEdges)); }
// The first base from the call's own on that reads the string without overflow (the original's errno and invalid
// parameter calls are not in the model), the string put first.
uint32_t EdgeBase(const Call& c) {
  const uint32_t first = (c.source / 64 / std::size(kEdges)) % std::size(kEdgeBases);
  for (uint32_t i = 0; i < std::size(kEdgeBases); ++i) {
    const uint32_t base = kEdgeBases[(first + i) % std::size(kEdgeBases)];
    if (xdk::reference::Strtol(g_memory, kLocalePointer, c.source, 0, base, 0).path == xdk::reference::StrtolResult::kDone) {
      return base;
    }
  }
  return 10;
}
void PutEdge(const Call& c) {
  const char* text = kEdges[EdgeIndex(c)];
  std::memcpy(H(c.source), text, std::strlen(text) + 1);
}
const std::vector<uint32_t> kBytes = {1, 4, 8, 16, 32, 64, 128, 256, 1024, 4096, 16384, 65536, 262144, 1048576};
const std::vector<uint32_t> kLengths = {0, 1, 4, 7, 8, 15, 16, 31, 33, 64, 128, 256, 512, 1024, 2048};



std::vector<Call> ScalarCalls(uint32_t) {
  std::vector<Call> calls(1024);
  xdk_bench::Random random(17);
  for (Call& c : calls) c.dest = 0x1000 + (random.Next() & 0xFF0), c.source = random.Next(), c.size = 1;
  return calls;
}

std::vector<Case> Cases() {
  std::vector<Case> cases;
  auto bytes_calls = [](uint32_t size) { return SpreadCalls(size, size * 7 + 1); };
  auto nothing = [](const Call&) {};
  auto number_calls = [](uint32_t digits) { return NumberCalls(digits); };
  auto decimal_string = [](const Call& c) { PutNumber(c, false); };
  auto hex_string = [](const Call& c) { PutNumber(c, true); };
#if defined(ANY360_CRT_REF_MEMCPY)
  cases.push_back({"memcpy", kBytes, "bytes", bytes_calls, nothing,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_MEMCPY, x);
                   },
                   [](const Call& c) -> uint64_t { return xdk::CrtMemcpy(g_memory, c.dest, c.source, c.size, kStack) ? c.dest : ~0ull; },
                   [](const Call& c) { return Moved{0, c.size, 0}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_COPY_FORWARD)
  cases.push_back({"memcpy (plain forward copy)", kBytes, "bytes", bytes_calls, nothing,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_COPY_FORWARD, x);
                   },
                   [](const Call& c) -> uint64_t { return xdk::CrtCopyForward(g_memory, c.dest, c.source, c.size) ? c.dest : ~0ull; },
                   [](const Call& c) { return Moved{0, c.size, 0}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_MEMMOVE)
  cases.push_back({"memmove (destination above)", kBytes, "bytes",
                   [](uint32_t size) {
                     std::vector<Call> calls = SpreadCalls(size + 8, size * 5 + 3);
                     for (Call& c : calls) c.dest = c.source + 8, c.size = size;
                     return calls;
                   },
                   nothing,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_MEMMOVE, x);
                   },
                   [](const Call& c) -> uint64_t {
                     return Returned([&](uint64_t& r3) { return xdk::CrtMemmove(g_memory, c.dest, c.source, c.size, kStack, r3); });
                   },
                   [](const Call& c) { return Moved{0, c.size, 0}; }, nullptr});
  cases.push_back({"memmove (destination below)", kBytes, "bytes",
                   [](uint32_t size) {
                     std::vector<Call> calls = SpreadCalls(size + 8, size * 5 + 3);
                     for (Call& c : calls) c.dest = c.source, c.source += 8, c.size = size;
                     return calls;
                   },
                   nothing,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_MEMMOVE, x);
                   },
                   [](const Call& c) -> uint64_t {
                     return Returned([&](uint64_t& r3) { return xdk::CrtMemmove(g_memory, c.dest, c.source, c.size, kStack, r3); });
                   },
                   [](const Call& c) { return Moved{0, c.size, 0}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_MEMCPY_S)
  cases.push_back({"memcpy_s", kBytes, "bytes", bytes_calls, nothing,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.size, x.r5.u64 = c.source, x.r6.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_MEMCPY_S, x);
                   },
                   [](const Call& c) {
                     MemcpySFrame();
                     return Returned([&](uint64_t& r3) { return xdk::CrtMemcpyS(g_memory, c.dest, c.size, c.source, c.size, kStack, r3); });
                   },
                   [](const Call& c) { return Moved{0, c.size, 0}; }, nullptr, 0, false, 128});
#endif
#if defined(ANY360_CRT_REF_MEMMOVE_S)
  cases.push_back({"memmove_s (destination above)", kBytes, "bytes",
                   [](uint32_t size) {
                     std::vector<Call> calls = SpreadCalls(size + 8, size * 5 + 3);
                     for (Call& c : calls) c.dest = c.source + 8, c.size = size;
                     return calls;
                   },
                   nothing,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.size, x.r5.u64 = c.source, x.r6.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_MEMMOVE_S, x);
                   },
                   [](const Call& c) {
                     MemmoveSFrame();
                     return Returned([&](uint64_t& r3) { return xdk::CrtMemmoveS(g_memory, c.dest, c.size, c.source, c.size, kStack, r3); });
                   },
                   [](const Call& c) { return Moved{0, c.size, 0}; }, nullptr, 0, false, 128});
  cases.push_back({"memmove_s (separate buffers)", kBytes, "bytes", bytes_calls, nothing,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.size, x.r5.u64 = c.source, x.r6.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_MEMMOVE_S, x);
                   },
                   [](const Call& c) {
                     MemmoveSFrame();
                     return Returned([&](uint64_t& r3) { return xdk::CrtMemmoveS(g_memory, c.dest, c.size, c.source, c.size, kStack, r3); });
                   },
                   [](const Call& c) { return Moved{0, c.size, 0}; }, nullptr, 0, false, 128});
#endif
#if defined(ANY360_CRT_REF_MEMSET)
  cases.push_back({"memset", kBytes, "bytes", bytes_calls, nothing,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = 0x5A, x.r5.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_MEMSET, x);
                   },
                   [](const Call& c) -> uint64_t { return xdk::CrtMemset(g_memory, c.dest, 0x5A, c.size) ? c.dest : ~0ull; },
                   [](const Call& c) { return Moved{0, 0, c.size}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_XMEMCPY)
  cases.push_back({"XMemCpy", {16, 32, 64, 128, 256, 1024, 1440, 4096, 16384, 65536, 262144, 1048576}, "bytes",
                   [](uint32_t size) {  // a whole number of words apart: the calls the native takes
                     std::vector<Call> calls = SpreadCalls(size, size * 7 + 1);
                     for (Call& c : calls) c.dest = (c.dest & ~3u) | (c.source & 3u);
                     return calls;
                   },
                   nothing,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_XMEMCPY, x);
                   },
                   [](const Call& c) -> uint64_t { return xdk::XMemCpy(g_memory, c.dest, c.source, c.size, true) ? c.dest : ~0ull; },
                   [](const Call& c) { return Moved{0, c.size, 0}; }, nullptr, 0, true});

#endif
#if defined(ANY360_CRT_REF_XMEMSET)
  cases.push_back({"XMemSet", {1, 3, 8, 16, 64, 128, 256, 1024, 1440, 4096, 16384, 65536, 262144, 1048576}, "bytes",
                   bytes_calls, nothing,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = 0x5A, x.r5.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_XMEMSET, x);
                   },
                   [](const Call& c) -> uint64_t { return xdk::XMemSet(g_memory, c.dest, 0x5A, c.size, true) ? c.dest : ~0ull; },
                   [](const Call& c) { return Moved{0, 0, c.size}; }, nullptr, 0, true});

#endif
  // Read-only string functions over equal strings (they read to the end), a character that is not there.
  auto one_string = [](uint32_t width) {
    return [width](const Call& c) { PutString(c.source, c.size, width); };
  };
  auto two_strings = [](uint32_t width) {
    return [width](const Call& c) {
      PutString(c.source, c.size, width);
      PutString(c.dest, c.size, width);
    };
  };
  auto string_calls = [](uint32_t width) {
    return [width](uint32_t length) { return StringCalls(length, width, length * 3 + width); };
  };
#if defined(ANY360_CRT_REF_WCSCMP)
  cases.push_back({"wcscmp", kLengths, "elements", string_calls(2), two_strings(2),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source;
                     return RunReference(ANY360_CRT_REF_WCSCMP, x);
                   },
                   [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtWcscmp(g_memory, c.dest, c.source, r3); }); },
                   [](const Call& c) { return Moved{2 * 2 * (c.size + 1), 0, 0}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_WCSICMP)
  cases.push_back({"_wcsicmp", kLengths, "elements", string_calls(2), two_strings(2),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source;
                     return RunReference(ANY360_CRT_REF_WCSICMP, x);
                   },
                   [](const Call& c) {
                     WcsicmpFrame();
                     return Returned([&](uint64_t& r3) { return xdk::CrtWcsicmp(g_memory, c.dest, c.source, r3); });
                   },
                   [](const Call& c) { return Moved{2 * 2 * (c.size + 1), 0, 0}; }, nullptr, 0, false, 128});
  cases.back().work = WcsicmpWork;
#endif
#if defined(ANY360_CRT_REF_STRICMP)
  cases.push_back({"_stricmp", kLengths, "bytes", string_calls(1), two_strings(1),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source;
                     return RunReference(ANY360_CRT_REF_STRICMP, x);
                   },
                   [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtStricmp(g_memory, c.dest, c.source, r3); }); },
                   [](const Call& c) { return Moved{2 * (c.size + 1), 0, 0}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_WCSLEN)
  cases.push_back({"wcslen", kLengths, "elements", string_calls(2), one_string(2),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.source;
                     return RunReference(ANY360_CRT_REF_WCSLEN, x);
                   },
                   [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtWcslen(g_memory, c.source, r3); }); },
                   [](const Call& c) { return Moved{2 * (c.size + 1), 0, 0}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_STRLEN)
  cases.push_back({"strlen (loop of bytes)", kLengths, "bytes", string_calls(1), one_string(1),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.source;
                     return RunReference(ANY360_CRT_REF_STRLEN, x);
                   },
                   [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtStrlen(g_memory, c.source, r3); }); },
                   [](const Call& c) { return Moved{c.size + 1, 0, 0}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_STRCMP)
  cases.push_back({"strcmp (loop of bytes)", kLengths, "bytes", string_calls(1), two_strings(1),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source;
                     return RunReference(ANY360_CRT_REF_STRCMP, x);
                   },
                   [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtStrcmp(g_memory, c.dest, c.source, r3); }); },
                   [](const Call& c) { return Moved{2 * (c.size + 1), 0, 0}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_STRCHR)
  cases.push_back({"strchr (not found)", kLengths, "bytes", string_calls(1), one_string(1),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.source, x.r4.u64 = '!';
                     return RunReference(ANY360_CRT_REF_STRCHR, x);
                   },
                   [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtStrchr(g_memory, c.source, '!', r3); }); },
                   [](const Call& c) { return Moved{c.size + 1, 0, 0}; }, nullptr});
  cases.back().work = [](const Call& c) { return uint64_t(LinesFloor<1, '!'>(H(c.source))); };
#endif
  // strchr as the titles call it most: found at the first byte, short strings, cold memory; each also with the
  // batch-1 native.
#if defined(ANY360_CRT_REF_STRCHR)
  auto strchr_case = [&](std::string name, std::vector<uint32_t> sizes, std::function<std::vector<Call>(uint32_t)> calls,
                         uint32_t character, int native) {
    cases.push_back({name, sizes, "bytes", calls, one_string(1),
                     [character](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = c.source, x.r4.u64 = character;
                       return RunReference(ANY360_CRT_REF_STRCHR, x);
                     },
                     [character, native](const Call& c) {
                       return Returned([&](uint64_t& r3) {
                         return native == 1   ? previous::CrtStrchr(g_memory, c.source, character, r3)
                                : native == 2 ? batch2::CrtStrchr(g_memory, c.source, character, r3)
                                              : xdk::CrtStrchr(g_memory, c.source, character, r3);
                       });
                     },
                     [](const Call& c) { return Moved{c.size + 1, 0, 0}; }, nullptr});
    if (character == '!') cases.back().work = [](const Call& c) { return uint64_t(LinesFloor<1, '!'>(H(c.source))); };
  };
#endif
  const std::vector<uint32_t> kShort = {0, 1, 4, 10, 16}, kAb = {0, 16, 64, 256, 2048}, kColdLong = {64, 256, 2048};
  const auto cold_calls = [](uint32_t width) {
    return [width](uint32_t length) { return ColdStringCalls(length, width); };
  };
#if defined(ANY360_CRT_REF_STRCHR)
  strchr_case("strchr (not found, the batch-1 native)", kLengths, string_calls(1), '!', 1);
  strchr_case("strchr (not found, the batch-2 native)", kAb, string_calls(1), '!', 2);
  strchr_case("strchr (found at the first byte)", {1, 10, 64}, string_calls(1), 'a', 0);
  strchr_case("strchr (found at the first byte, the batch-1 native)", {1, 10, 64}, string_calls(1), 'a', 1);
  strchr_case("strchr (cold, not found)", kShort, cold_calls(1), '!', 0);
  strchr_case("strchr (cold, not found, the batch-1 native)", kShort, cold_calls(1), '!', 1);
  strchr_case("strchr (cold, not found, long)", kColdLong, cold_calls(1), '!', 0);
  strchr_case("strchr (cold, not found, long, the batch-2 native)", kColdLong, cold_calls(1), '!', 2);
  strchr_case("strchr (cold, found at the first byte)", {1, 10}, cold_calls(1), 'a', 0);
  strchr_case("strchr (cold, found at the first byte, the batch-1 native)", {1, 10}, cold_calls(1), 'a', 1);
#endif
#if defined(ANY360_CRT_REF_STRRCHR)
  cases.push_back({"strrchr (not found)", kLengths, "bytes", string_calls(1), one_string(1),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.source, x.r4.u64 = '!';
                     return RunReference(ANY360_CRT_REF_STRRCHR, x);
                   },
                   [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtStrrchr(g_memory, c.source, '!', r3); }); },
                   [](const Call& c) { return Moved{c.size + 1, 0, 0}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_STRNCMP)
  cases.push_back({"strncmp (equal, count past the end)", kLengths, "bytes", string_calls(1), two_strings(1),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size + 1;
                     return RunReference(ANY360_CRT_REF_STRNCMP, x);
                   },
                   [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtStrncmp(g_memory, c.dest, c.source, c.size + 1, r3); }); },
                   [](const Call& c) { return Moved{2 * (c.size + 1), 0, 0}; }, nullptr});
#endif
#if defined(ANY360_CRT_REF_STRSTR)
  cases.push_back({"strstr (not found)", kLengths, "bytes", string_calls(1),
                   [](const Call& c) {
                     PutString(c.source, c.size, 1);
                     std::memcpy(H(c.dest), "a!", 3);
                   },
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.source, x.r4.u64 = c.dest;
                     return RunReference(ANY360_CRT_REF_STRSTR, x);
                   },
                   [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtStrstr(g_memory, c.source, c.dest, r3); }); },
                   [](const Call& c) { return Moved{c.size + 1, 0, 0}; }, nullptr, 4});
#endif
  // Copies: the destination is written; it holds nothing a call needs.
#if defined(ANY360_CRT_REF_WCSCPY)
  cases.push_back({"wcscpy", kLengths, "elements", string_calls(2), one_string(2),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source;
                     return RunReference(ANY360_CRT_REF_WCSCPY, x);
                   },
                   [](const Call& c) -> uint64_t { return xdk::CrtWcscpy(g_memory, c.dest, c.source) ? c.dest : ~0ull; },
                   [](const Call& c) { return Moved{0, 2 * (c.size + 1), 0}; }, nullptr, 0});
  cases.back().compare_span = 2 * 2048 + 2;
#endif
#if defined(ANY360_CRT_REF_WCSNCPY)
  cases.push_back({"wcsncpy (count past the end)", kLengths, "elements", string_calls(2), one_string(2),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size + 1;
                     return RunReference(ANY360_CRT_REF_WCSNCPY, x);
                   },
                   [](const Call& c) -> uint64_t { return xdk::CrtWcsncpy(g_memory, c.dest, c.source, c.size + 1) ? c.dest : ~0ull; },
                   [](const Call& c) { return Moved{0, 2 * (c.size + 1), 0}; }, nullptr, 2 * 2048 + 2});
#endif
#if defined(ANY360_CRT_REF_STRNCPY)
  cases.push_back({"strncpy (count past the end)", kLengths, "bytes", string_calls(1), one_string(1),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size + 1;
                     return RunReference(ANY360_CRT_REF_STRNCPY, x);
                   },
                   [](const Call& c) -> uint64_t { return xdk::CrtStrncpy(g_memory, c.dest, c.source, c.size + 1) ? c.dest : ~0ull; },
                   [](const Call& c) { return Moved{0, c.size + 1, 0}; }, nullptr, 2048 + 1});
#endif
#if defined(ANY360_CRT_REF_STRNCAT)
  cases.push_back({"strncat (onto an empty string)", kLengths, "bytes", string_calls(1), one_string(1),
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_STRNCAT, x);
                   },
                   [](const Call& c) -> uint64_t { return xdk::CrtStrncat(g_memory, c.dest, c.source, c.size) ? c.dest : ~0ull; },
                   [](const Call& c) { return Moved{1, c.size + 1, 0}; }, [](const Call& c) { *H(c.dest) = 0; }, 2048 + 1});

#endif
  // One-value functions: a call reads its argument and writes a few words; the floor is the call.
  auto scalar_calls = [](uint32_t) {
    std::vector<Call> calls(1024);
    xdk_bench::Random random(17);
    for (Call& c : calls) c.dest = 0x1000 + (random.Next() & 0xFF0), c.source = random.Next(), c.size = 1;
    return calls;
  };
  auto scalar = [&](const char* name, auto reference, auto native) {
    cases.push_back({name, {1}, "call", scalar_calls, nothing, reference, native, nullptr, nullptr, 16});
  };
#if defined(ANY360_CRT_REF_TOLOWER)
  scalar("tolower", [](const Call& c) {
           Ctx& x = Fresh();
           x.r3.u64 = 64 + (c.source & 63);
           return RunReference(ANY360_CRT_REF_TOLOWER, x);
         },
         [](const Call& c) { return xdk::CrtTolower(64 + (c.source & 63)); });
#endif
#if defined(ANY360_CRT_REF_TOUPPER)
  scalar("toupper", [](const Call& c) {
           Ctx& x = Fresh();
           x.r3.u64 = 64 + (c.source & 63);
           return RunReference(ANY360_CRT_REF_TOUPPER, x);
         },
         [](const Call& c) { return xdk::CrtToupper(64 + (c.source & 63)); });
#endif
#if defined(ANY360_CRT_REF_MBTOWC)
  scalar("mbtowc", [](const Call& c) {
           Ctx& x = Fresh();
           x.r3.u64 = c.dest, x.r4.u64 = c.dest + 0x2000 + (c.source & 255), x.r5.u64 = 1;
           return RunReference(ANY360_CRT_REF_MBTOWC, x);
         },
         [](const Call& c) {
           return Returned([&](uint64_t& r3) {
             return xdk::CrtMbtowc(g_memory, c.dest, c.dest + 0x2000 + (c.source & 255), 1, r3);
           });
         });
#endif
  auto dbl = [](const Call& c) {
    const uint32_t k = c.source % 8;
    const double values[8] = {1.5, -3.25e10, 0.0, 1e-310, INFINITY, -INFINITY, NAN, 123456.789};
    return std::bit_cast<uint64_t>(values[k]);
  };
  auto dbl_ref = [dbl](void (*f)(Ctx&, const Memory&), const Call& c, bool f1_result) {
    Ctx& x = Fresh();
    x.f1.u64 = dbl(c), x.r4.u64 = int32_t(c.source >> 8) % 64;
    f(x, g_memory);
    return f1_result ? x.f1.u64 : x.r3.u64;
  };
#if defined(ANY360_CRT_REF_FINITE)
  scalar("_finite", [=](const Call& c) { return dbl_ref(ANY360_CRT_REF_FINITE, c, false); },
         [=](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtFinite(g_memory, kStack, dbl(c), r3); }); });
#endif
#if defined(ANY360_CRT_REF_ISNAN)
  scalar("_isnan", [=](const Call& c) { return dbl_ref(ANY360_CRT_REF_ISNAN, c, false); },
         [=](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtIsnan(g_memory, kStack, dbl(c), r3); }); });
#endif
#if defined(ANY360_CRT_REF_SPTYPE)
  scalar("_sptype", [=](const Call& c) { return dbl_ref(ANY360_CRT_REF_SPTYPE, c, false); },
         [=](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtSptype(g_memory, kStack, dbl(c), r3); }); });
#endif
#if defined(ANY360_CRT_REF_GET_EXP)
  scalar("_get_exp", [=](const Call& c) { return dbl_ref(ANY360_CRT_REF_GET_EXP, c, false); },
         [=](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtGetExp(g_memory, kStack, dbl(c), r3); }); });
#endif
#if defined(ANY360_CRT_REF_SET_EXP)
  scalar("_set_exp", [=](const Call& c) { return dbl_ref(ANY360_CRT_REF_SET_EXP, c, true); },
         [=](const Call& c) {
           return Returned([&](uint64_t& f1) {
             return xdk::CrtSetExp(g_memory, kStack, dbl(c), uint32_t(int32_t(c.source >> 8) % 64), f1);
           });
         });
#endif
#if defined(ANY360_CRT_REF_ADD_EXP)
  scalar("_add_exp", [=](const Call& c) { return dbl_ref(ANY360_CRT_REF_ADD_EXP, c, true); },
         [=](const Call& c) {
           return Returned([&](uint64_t& f1) {
             return xdk::CrtAddExp(g_memory, kStack, dbl(c), uint32_t(int32_t(c.source >> 8) % 64), f1);
           });
         });
#endif
  auto mixed = [](const Call& c) {
    const double values[8] = {1.5, -2.25, 0.3, -0.7, 123456.789, -1e17 + 0.5, 3e18, -0.0};
    return std::bit_cast<uint64_t>(values[c.source % 8]);
  };
  auto mixed_ref = [mixed](void (*f)(Ctx&, const Memory&), const Call& c) {
    Ctx& x = Fresh();
    x.f1.u64 = mixed(c);
    f(x, g_memory);
    return x.f1.u64;
  };
#if defined(ANY360_CRT_REF_FLOOR)
  scalar("floor", [=](const Call& c) { return mixed_ref(ANY360_CRT_REF_FLOOR, c); },
         [=](const Call& c) { return xdk::CrtFloor(mixed(c)); });
#endif
#if defined(ANY360_CRT_REF_CEIL)
  scalar("ceil", [=](const Call& c) { return mixed_ref(ANY360_CRT_REF_CEIL, c); },
         [=](const Call& c) { return xdk::CrtCeil(mixed(c)); });
#endif
  auto wide = [](const Call& c) { return (uint64_t(c.source) << 32 | c.dest * 2654435761u) >> (c.source % 64); };
#if defined(ANY360_CRT_REF_ULTOD)
  scalar("unsigned 64-bit to double",
         [=](const Call& c) {
           Ctx& x = Fresh();
           x.r3.u64 = wide(c);
           ANY360_CRT_REF_ULTOD(x, g_memory);
           return x.f1.u64;
         },
         [=](const Call& c) { return Returned([&](uint64_t& f1) { return xdk::CrtUint64ToDouble(g_memory, kStack, wide(c), f1); }); });
#endif
  // The strtol core (atoi and strtol of Crackdown's build reach it by tail branches): decimal and hexadecimal
  // numbers of 1 to 9 digits after spaces and a sign, read from the guest's own locale; the native side leaves what
  // the core leaves below r1 (r23-r31 and lr, its frame's back chain) before its own work.
#if defined(ANY360_CRT_REF_ATOI)
  cases.push_back({"atoi", kDigits, "digits", number_calls, decimal_string,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.source;
                     return RunReference(ANY360_CRT_REF_ATOI, x);
                   },
                   [](const Call& c) {
                     CoreFrame();
                     return Returned([&](uint64_t& r3) { return xdk::CrtStrtol(g_memory, kLocalePointer, c.source, 0, 10, 0, kStack, r3); });
                   },
                   nullptr, nullptr, 16});
  cases.back().work = [](const Call& c) { return ParseWork<23, uint32_t>(c, 10, 0); };
  cases.back().frame_span = 192;
#endif
#if defined(ANY360_CRT_REF_ATOI64)
  cases.push_back({"_atoi64", kDigits, "digits", number_calls, decimal_string,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.source;
                     return RunReference(ANY360_CRT_REF_ATOI64, x);
                   },
                   [](const Call& c) {
                     CoreFrame(24);
                     return Returned([&](uint64_t& r3) { return xdk::CrtStrtoi64(g_memory, kLocalePointer, c.source, 0, 10, 0, kStack, r3); });
                   },
                   nullptr, nullptr, 16});
  cases.back().work = [](const Call& c) { return ParseWork<24, uint64_t>(c, 10, 0); };
  cases.back().frame_span = 192;
#endif
#if defined(ANY360_CRT_REF_STRTOL)
  cases.push_back({"strtol (base 16, end pointer)", kDigits, "digits", number_calls, hex_string,
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.source, x.r4.u64 = c.dest, x.r5.u64 = 16;
                     return RunReference(ANY360_CRT_REF_STRTOL, x);
                   },
                   [](const Call& c) {
                     CoreFrame();
                     return Returned([&](uint64_t& r3) { return xdk::CrtStrtol(g_memory, kLocalePointer, c.source, c.dest, 16, 0, kStack, r3); });
                   },
                   nullptr, nullptr, 16});
  cases.back().work = [](const Call& c) { return ParseWork<23, uint32_t>(c, 16, c.dest); };
  cases.back().frame_span = 192;
#endif
  // The edge cases against the title's code: prefixes with nothing after them, digits at and past the base, the
  // ends of the ranges, every base the core takes, the end pointer (timed too, as one mix).
#if defined(ANY360_CRT_REF_STRTOL)
  cases.push_back({"strtol (edge strings, bases 0-36)", {1}, "call",
                   [](uint32_t) { return StringCalls(64, 1, 977); },
                   [](const Call& c) { PutEdge(c); },
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.source, x.r4.u64 = c.dest, x.r5.u64 = EdgeBase(c);
                     return RunReference(ANY360_CRT_REF_STRTOL, x);
                   },
                   [](const Call& c) {
                     CoreFrame();
                     return Returned([&](uint64_t& r3) { return xdk::CrtStrtol(g_memory, kLocalePointer, c.source, c.dest, EdgeBase(c), 0, kStack, r3); });
                   },
                   nullptr, nullptr, 16});
  cases.back().frame_span = 192;
  cases.back().work = [](const Call& c) { return ParseWork<23, uint32_t>(c, EdgeBase(c), c.dest); };
#endif
  // Edge inputs, compared only (not timed): 64 seeds of 64 calls each.
  std::vector<uint32_t> edge_seeds(64);
  for (uint32_t i = 0; i < 64; ++i) edge_seeds[i] = i + 1;
  (void)edge_seeds;
#if defined(ANY360_CRT_REF_FINITE) || defined(ANY360_CRT_REF_ISNAN) || defined(ANY360_CRT_REF_GET_EXP)
  // Doubles of every class: a fixed list (zeros, denormals, normals, infinities, quiet NaNs, signaling NaNs with their
  // payload in the high word only or the low word only, either sign), random bits with the exponent all ones, random
  // bits with the exponent zero, random bits.
  auto edge_double = [](const Call& c) -> uint64_t {
    static constexpr uint64_t kFixed[] = {
        0, 0x8000000000000000ull, 1, 0x800FFFFFFFFFFFFFull, 0x0010000000000000ull, 0x3FF0000000000000ull,
        0xBFF8000000000000ull, 0x7FEFFFFFFFFFFFFFull, 0x7FF0000000000000ull, 0xFFF0000000000000ull,
        0x7FF8000000000000ull, 0xFFF8000000000000ull, 0x7FF8000000000001ull, 0x7FF0000000000001ull,
        0xFFF0000000000001ull, 0x7FF0000080000000ull, 0x7FF0000100000000ull, 0x7FF4000000000000ull,
        0x7FF7FFFFFFFFFFFFull, 0x7FFFFFFFFFFFFFFFull, 0xFFFFFFFFFFFFFFFFull, 0x7FE0000000000000ull};
    const uint64_t bits = uint64_t(c.source) << 32 | c.size;
    switch (c.size % 4) {
      case 0: return kFixed[c.source % std::size(kFixed)];
      case 1: return bits | 0x7FF0000000000000ull;
      case 2: return bits & 0x800FFFFFFFFFFFFFull;
      default: return bits;
    }
  };
  auto edge_double_calls = [](uint32_t seed) {
    std::vector<Call> calls(64);
    xdk_bench::Random random(seed * 7919u + 3);
    for (Call& c : calls) c.dest = 0x1000 + (random.Next() & 0xFF0), c.source = random.Next(), c.size = random.Next();
    return calls;
  };
  auto double_edges = [&](const char* name, void (*reference)(Ctx&, const Memory&),
                          bool (*native)(const Memory&, uint32_t, uint64_t, uint64_t&)) {
    cases.push_back({std::string(name) + " (edge doubles)", edge_seeds, "check", edge_double_calls, nothing,
                     [=](const Call& c) {
                       Ctx& x = Fresh();
                       x.f1.u64 = edge_double(c);
                       reference(x, g_memory);
                       return x.r3.u64;
                     },
                     [=](const Call& c) {
                       return Returned([&](uint64_t& r3) { return native(g_memory, kStack, edge_double(c), r3); });
                     },
                     nullptr, nullptr, 16});
  };
#endif
#if defined(ANY360_CRT_REF_FINITE)
  double_edges("_finite", ANY360_CRT_REF_FINITE, xdk::CrtFinite);
#endif
#if defined(ANY360_CRT_REF_ISNAN)
  double_edges("_isnan", ANY360_CRT_REF_ISNAN, xdk::CrtIsnan);
#endif
#if defined(ANY360_CRT_REF_GET_EXP)
  double_edges("_get_exp", ANY360_CRT_REF_GET_EXP, xdk::CrtGetExp);
#endif
#if defined(ANY360_CRT_REF_STRNCPY)
  // strncpy's count against the string's length: 0, below it (no terminator written), at it, one past it, far past
  // it (the padding loop); the destination's bytes past what the call writes compared too.
  cases.push_back({"strncpy (edge counts)", edge_seeds, "check",
                   [](uint32_t seed) {
                     static constexpr uint32_t kLengthsOf[] = {0, 1, 3, 15, 16, 40, 200};
                     std::vector<Call> calls(64);
                     xdk_bench::Random random(seed * 31u + 7);
                     for (uint32_t i = 0; i < 64; ++i) {
                       const uint32_t length = kLengthsOf[random.Next() % std::size(kLengthsOf)];
                       const uint32_t counts[] = {0, 1, length / 2, length, length + 1, length + 2, length + 37, 300};
                       const uint32_t count = counts[random.Next() % std::size(counts)];
                       calls[i] = {0x100000 + i * 1024 + random.Next() % 16, 0x200000 + i * 1024 + random.Next() % 16,
                                   length | count << 16};
                     }
                     return calls;
                   },
                   [](const Call& c) {
                     std::memset(H(c.dest), 0xCC, 400);
                     PutString(c.source, c.size & 0xFFFF, 1);
                   },
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size >> 16;
                     return RunReference(ANY360_CRT_REF_STRNCPY, x);
                   },
                   [](const Call& c) -> uint64_t { return xdk::CrtStrncpy(g_memory, c.dest, c.source, c.size >> 16) ? c.dest : ~0ull; },
                   nullptr, nullptr, 400});
#endif
#if defined(ANY360_CRT_REF_XMEMCPY) && defined(ANY360_CRT_REF_XMEMSET)
  // The vector copy and fill on every size from 0 to 639 at random alignments (then random sizes to 8 KB): the 256
  // bytes on each side of the destination compared too (the call's dest is 256 below the one the function gets, its
  // size in the high half). The fill's value 0 (the code's zeroing path) one call in three.
  {
    auto edge_calls = [](uint32_t seed) {
      std::vector<Call> calls(64);
      xdk_bench::Random random(seed * 4241u + 11);
      for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t size = seed <= 40 ? (seed - 1) * 16 + i % 16 : random.Next() % 8192;
        calls[i] = {0x100000 + random.Next() % 1024, 0x200000 + random.Next() % 1024, size};
      }
      return calls;
    };
    auto put = [](const Call& c) {
      for (uint32_t i = 0; i < 8192 + 512; ++i) *H(c.dest + i) = uint8_t(i * 7 + 1);
      for (uint32_t i = 0; i < c.size; ++i) *H(c.source + i) = uint8_t(i * 31 + (i >> 8) + c.size);
    };
    auto value = [](const Call& c) -> uint32_t { return c.source % 3 ? 0xFFFFFF00u | (c.source & 0xFF) : 0; };
    // A call XMemCpyAccepts declines runs the title's code, as its binding does (from 16 bytes, a destination and a
    // source 1 to 3 apart mod 4).
    const auto own_xmemcpy = [](const Call& c) {
      Ctx& x = Fresh();
      x.r3.u64 = c.dest + 256, x.r4.u64 = c.source, x.r5.u64 = c.size;
      return RunReference(ANY360_CRT_REF_XMEMCPY, x);
    };
    cases.push_back({"XMemCpy (edge sizes)", edge_seeds, "check", edge_calls, put, own_xmemcpy,
                     [=](const Call& c) -> uint64_t {
                       if (!xdk::XMemCpyAccepts(c.dest + 256, c.source, c.size, true)) return own_xmemcpy(c);
                       return xdk::XMemCpy(g_memory, c.dest + 256, c.source, c.size, true) ? c.dest + 256 : ~0ull;
                     },
                     nullptr, nullptr, 8192 + 448, true});
    cases.push_back({"XMemSet (edge sizes)", edge_seeds, "check", edge_calls, put,
                     [=](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = c.dest + 256, x.r4.u64 = value(c), x.r5.u64 = c.size;
                       return RunReference(ANY360_CRT_REF_XMEMSET, x);
                     },
                     [=](const Call& c) -> uint64_t {
                       return xdk::XMemSet(g_memory, c.dest + 256, value(c), c.size, true) ? c.dest + 256 : ~0ull;
                     },
                     nullptr, nullptr, 8192 + 448, true});
  }
#endif
#if defined(ANY360_CRT_REF_TOLOWER)
  // tolower on the whole register: every byte value, the same negative, with the upper half set, random bits.
  {
    auto argument = [](const Call& c) -> uint64_t {
      const uint64_t low = c.source & 0xFF;
      switch (c.source >> 8 & 3) {
        case 0: return low;
        case 1: return uint64_t(int64_t(int8_t(low)));
        case 2: return low | uint64_t(c.size) << 32;
        default: return uint64_t(c.size) << 32 | c.source;
      }
    };
    const auto tolower_edges = [&](const char* name, void (*reference)(Ctx&, const Memory&)) {
      cases.push_back({name, edge_seeds, "check",
                       [](uint32_t seed) {
                         std::vector<Call> calls(64);
                         xdk_bench::Random random(seed * 131u + 17);
                         // The first sixteen seeds: every byte value of each of the first four kinds in turn.
                         for (uint32_t i = 0; i < 64; ++i)
                           calls[i] = {0x1000, seed <= 16 ? (seed - 1) * 64 + i : random.Next(), random.Next()};
                         return calls;
                       },
                       nothing,
                       [=](const Call& c) {
                         Ctx& x = Fresh();
                         x.r3.u64 = argument(c);
                         return RunReference(reference, x);
                       },
                       [=](const Call& c) { return xdk::CrtTolower(argument(c)); }, nullptr, nullptr, 16});
    };
    tolower_edges("tolower (whole register)", ANY360_CRT_REF_TOLOWER);
#if defined(ANY360_CRT_REF_TOLOWER_SECOND)
    tolower_edges("tolower (whole register, the title's second copy)", ANY360_CRT_REF_TOLOWER_SECOND);
#endif
  }
#endif
#if defined(ANY360_CRT_REF_GET_LAST_ERROR) || defined(ANY360_CRT_REF_SET_LAST_ERROR)
  // XAPI's last error: each call its own control region (r13, at the call's destination) naming its own thread 512
  // bytes on, the error at the thread's +352; a call of size 1 finds the region's +336 set (a DPC runs: GetLastError
  // gives 0, SetLastError stores nothing). Timed on the common path, compared on both.
  auto pcr_calls = [](bool dpc) {
    return [dpc](uint32_t seed) {
      std::vector<Call> calls(1024);
      xdk_bench::Random random(seed * 977u + 5);
      for (uint32_t i = 0; i < 1024; ++i) calls[i] = {0x100000 + i * 1024, random.Next(), dpc && (random.Next() & 1) ? 1u : 0u};
      return calls;
    };
  };
  auto put_pcr = [](const Call& c) {
    std::memset(H(c.dest), 0, 1024);
    any360::xdk::ppc_model::Store32(g_memory, c.dest + 256, c.dest + 512);
    any360::xdk::ppc_model::Store32(g_memory, c.dest + 336, c.size ? c.source | 1 : 0);
    any360::xdk::ppc_model::Store32(g_memory, c.dest + 512 + 352, c.source);
  };
  (void)pcr_calls, (void)put_pcr;
#endif
#if defined(ANY360_CRT_REF_GET_LAST_ERROR)
  {
    auto reference = [](const Call& c) {
      Ctx& x = Fresh();
      x.r13.u64 = c.dest;
      return RunReference(ANY360_CRT_REF_GET_LAST_ERROR, x);
    };
    auto native = [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::XapiGetLastError(g_memory, c.dest, r3); }); };
    cases.push_back({"GetLastError", {1}, "call", pcr_calls(false), put_pcr, reference, native, nullptr, nullptr, 1024});
    cases.push_back({"GetLastError (a DPC running or not)", edge_seeds, "check", pcr_calls(true), put_pcr, reference, native,
                     nullptr, nullptr, 1024});
  }
#endif
#if defined(ANY360_CRT_REF_SET_LAST_ERROR)
  {
    auto reference = [](const Call& c) {
      Ctx& x = Fresh();
      x.r13.u64 = c.dest, x.r3.u64 = c.source ^ 0x5A5A5A5Au;
      return RunReference(ANY360_CRT_REF_SET_LAST_ERROR, x);
    };
    auto native = [](const Call& c) -> uint64_t {
      const uint32_t error = c.source ^ 0x5A5A5A5Au;
      return xdk::XapiSetLastError(g_memory, c.dest, error) ? error : ~0ull;
    };
    cases.push_back({"SetLastError", {1}, "call", pcr_calls(false), put_pcr, reference, native, nullptr, nullptr, 1024});
    cases.push_back({"SetLastError (a DPC running or not)", edge_seeds, "check", pcr_calls(true), put_pcr, reference, native,
                     nullptr, nullptr, 1024});
  }
#endif
#if defined(ANY360_CRT_REF_ISDIGIT)
  scalar("isdigit", [](const Call& c) {
           Ctx& x = Fresh();
           x.r3.u64 = c.source & 0xFF;
           return RunReference(ANY360_CRT_REF_ISDIGIT, x);
         },
         [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtCtype(g_memory, kIsdigit, c.source & 0xFF, r3); }); });
#endif
#if defined(ANY360_CRT_REF_WCSICMP_UNCHECKED)
  // Another title's _wcsicmp build (Mirror's Edge's): equal strings, the second with its letters upper case at every
  // other place.
  cases.push_back({"_wcsicmp (Mirror's Edge's build)", kLengths, "elements",
                   [](uint32_t length) { return StringCalls(length, 2, length * 3 + 2); },
                   [](const Call& c) {
                     PutString(c.source, c.size, 2);
                     PutString(c.dest, c.size, 2);
                     for (uint32_t i = 1; i < c.size; i += 2) *H(c.dest + 2 * i + 1) -= 32;
                   },
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.dest, x.r4.u64 = c.source;
                     return RunReference(ANY360_CRT_REF_WCSICMP_UNCHECKED, x);
                   },
                   [](const Call& c) {
                     WcsicmpFrame();
                     return Returned([&](uint64_t& r3) { return xdk::CrtWcsicmp(g_memory, c.dest, c.source, r3); });
                   },
                   [](const Call& c) { return Moved{2 * 2 * (c.size + 1), 0, 0}; }, nullptr, 0, false, 128});
#endif
  // The scans of this batch: each warm (kLengths), in cold memory, and the batch-2 native beside the new one.
  const std::vector<uint32_t> kScanAb = {0, 16, 64, 256, 2048}, kScanCold = {0, 16, 64, 256, 2048};
  // The wide strings warm at even addresses, or at odd ones (`odd`); cold, at even ones.
  const auto scan_calls = [](uint32_t width, bool cold, uint32_t odd = 0) -> std::function<std::vector<Call>(uint32_t)> {
    if (cold) return [width](uint32_t length) { return ColdStringCalls(length, width); };
    return [width, odd](uint32_t length) {
      std::vector<Call> calls = StringCalls(length, width, length * 3 + width);
      if (width == 2) {
        for (Call& c : calls) c.source = (c.source & ~1u) | odd;
      }
      return calls;
    };
  };
  const auto scan_string = [](uint32_t width) {
    return [width](const Call& c) { PutString(c.source, c.size, width); };
  };
  (void)kScanAb, (void)kScanCold, (void)scan_calls, (void)scan_string;
#ifdef ANY360_CRT_REF_STRLEN_WORDS
  for (const auto& [suffix, sizes, cold, old_native] :
       {std::tuple{"", kLengths, false, false}, std::tuple{", the batch-2 native", kScanAb, false, true},
        std::tuple{", cold", kScanCold, true, false}, std::tuple{", cold, the batch-2 native", kScanCold, true, true}}) {
    cases.push_back({std::string("strlen (words") + suffix + ")", sizes, "bytes", scan_calls(1, cold),
                     scan_string(1),
                     [](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = c.source;
                       return RunReference(ANY360_CRT_REF_STRLEN_WORDS, x);
                     },
                     [old = old_native](const Call& c) {
                       return Returned([&](uint64_t& r3) {
                         return old ? batch2::CrtStrlen(g_memory, c.source, r3) : xdk::CrtStrlen(g_memory, c.source, r3);
                       });
                     },
                     [](const Call& c) { return Moved{c.size + 1, 0, 0}; }, nullptr});
    cases.back().work = [](const Call& c) { return uint64_t(LinesFloor<1>(H(c.source))); };
  }
#endif
#ifdef ANY360_CRT_REF_WCSCHR
  for (const auto& [suffix, sizes, cold, old_native, odd] :
       {std::tuple{"", kLengths, false, false, 0u}, std::tuple{", the batch-2 native", kScanAb, false, true, 0u},
        std::tuple{", odd address", kScanAb, false, false, 1u}, std::tuple{", odd address, the batch-2 native", kScanAb, false, true, 1u},
        std::tuple{", cold", kScanCold, true, false, 0u}, std::tuple{", cold, the batch-2 native", kScanCold, true, true, 0u}}) {
    cases.push_back({std::string("wcschr (not found") + suffix + ")", sizes, "elements", scan_calls(2, cold, odd),
                     scan_string(2),
                     [](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = c.source, x.r4.u64 = '!';
                       return RunReference(ANY360_CRT_REF_WCSCHR, x);
                     },
                     [old = old_native](const Call& c) {
                       return Returned([&](uint64_t& r3) {
                         return old ? batch2::CrtWcschr(g_memory, c.source, '!', r3) : xdk::CrtWcschr(g_memory, c.source, '!', r3);
                       });
                     },
                     [](const Call& c) { return Moved{2 * (c.size + 1), 0, 0}; }, nullptr});
    cases.back().work = [](const Call& c) { return uint64_t(LinesFloor<2, '!'>(H(c.source))); };
  }
#endif
#ifdef ANY360_CRT_REF_WCSSTR
  for (const auto& [suffix, sizes, cold, old_native, odd] :
       {std::tuple{"", kLengths, false, false, 0u}, std::tuple{", the batch-2 native", kScanAb, false, true, 0u},
        std::tuple{", odd address", kScanAb, false, false, 1u}, std::tuple{", odd address, the batch-2 native", kScanAb, false, true, 1u},
        std::tuple{", cold", kScanCold, true, false, 0u}, std::tuple{", cold, the batch-2 native", kScanCold, true, true, 0u}}) {
    cases.push_back({std::string("wcsstr (not found") + suffix + ")", sizes, "elements", scan_calls(2, cold, odd),
                     [](const Call& c) {
                       PutString(c.source, c.size, 2);
                       const uint8_t needle[6] = {0, 'a', 0, '!', 0, 0};
                       std::memcpy(H(c.dest), needle, 6);
                     },
                     [](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = c.source, x.r4.u64 = c.dest;
                       return RunReference(ANY360_CRT_REF_WCSSTR, x);
                     },
                     [old = old_native](const Call& c) {
                       return Returned([&](uint64_t& r3) {
                         return old ? batch2::CrtWcsstr(g_memory, c.source, c.dest, r3)
                                    : xdk::CrtWcsstr(g_memory, c.source, c.dest, r3);
                       });
                     },
                     [](const Call& c) { return Moved{2 * (c.size + 1), 0, 0}; }, nullptr, 8});
    cases.back().work = [](const Call& c) {
      const xdk::detail::WcsstrSearch w{H(c.source), 1u << 20, H(c.dest), 1u << 20};
      uint32_t found = 0;
      return uint64_t(uint32_t(xdk::detail::WcsstrFind(w, c.source, c.dest, found)) + found);
    };
  }
  // A needle found: in the string's middle (the first places' first element also the needle's, second not).
  cases.push_back({"wcsstr (found in the middle)", {16, 256, 2048}, "elements", scan_calls(2, false),
                   [](const Call& c) {
                     PutString(c.source, c.size, 2);
                     const uint32_t at = c.source + 2 * (c.size / 2);
                     const uint8_t needle[8] = {0, '#', 0, '!', 0, '?', 0, 0};
                     std::memcpy(H(at), needle, 6);
                     std::memcpy(H(c.dest), needle, 8);
                   },
                   [](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = c.source, x.r4.u64 = c.dest;
                     return RunReference(ANY360_CRT_REF_WCSSTR, x);
                   },
                   [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtWcsstr(g_memory, c.source, c.dest, r3); }); },
                   [](const Call& c) { return Moved{2 * (c.size / 2 + 3), 0, 0}; }, nullptr, 8});
#endif
#if defined(ANY360_CRT_REF_FLOOR_FSEL) && defined(ANY360_CRT_REF_CEIL_FSEL)
  auto mixed_value = [](const Call& c) {
    const double values[8] = {1.5, -2.25, 0.3, -0.7, 123456.789, -1e17 + 0.5, 3e18, -0.0};
    return std::bit_cast<uint64_t>(values[c.source % 8]);
  };
  auto rounded = [mixed_value](void (*f)(Ctx&, const Memory&), const Call& c) {
    Ctx& x = Fresh();
    x.f1.u64 = mixed_value(c);
    f(x, g_memory);
    return x.f1.u64;
  };
  cases.push_back({"floor (Mirror's Edge's build)", {1}, "call", ScalarCalls, [](const Call&) {},
                   [=](const Call& c) { return rounded(ANY360_CRT_REF_FLOOR_FSEL, c); },
                   [=](const Call& c) { return xdk::CrtFloor(mixed_value(c)); }, nullptr, nullptr, 16});
  cases.push_back({"ceil (Mirror's Edge's build)", {1}, "call", ScalarCalls, [](const Call&) {},
                   [=](const Call& c) { return rounded(ANY360_CRT_REF_CEIL_FSEL, c); },
                   [=](const Call& c) { return xdk::CrtCeil(mixed_value(c)); }, nullptr, nullptr, 16});
  // Every exponent and sign (NaNs included: floor and ceil take them), compared only.
  std::vector<uint32_t> seeds(256);
  for (uint32_t i = 0; i < 256; ++i) seeds[i] = i + 1;
  auto seeded_calls = [](uint32_t seed) {
    std::vector<Call> calls(64);
    xdk_bench::Random random(seed * 7919u);
    for (Call& c : calls) c.dest = 0x1000 + (random.Next() & 0xFF0), c.source = random.Next(), c.size = random.Next();
    return calls;
  };
  cases.push_back({"floor and ceil (Mirror's Edge's builds), every bit pattern", seeds, "check", seeded_calls, [](const Call&) {},
                   [=](const Call& c) {
                     Ctx& x = Fresh();
                     const uint64_t v = uint64_t(c.source) << 32 | c.size;
                     x.f1.u64 = v;
                     ANY360_CRT_REF_FLOOR_FSEL(x, g_memory);
                     const uint64_t f = x.f1.u64;
                     x.f1.u64 = v;
                     ANY360_CRT_REF_CEIL_FSEL(x, g_memory);
                     return f ^ (x.f1.u64 * 3);
                   },
                   [=](const Call& c) {
                     const uint64_t v = uint64_t(c.source) << 32 | c.size;
                     return xdk::CrtFloor(v) ^ (xdk::CrtCeil(v) * 3);
                   },
                   nullptr, nullptr, 16});
#endif
#ifdef ANY360_CRT_REF_ULTOD_SHORT
  auto wide_value = [](const Call& c) { return (uint64_t(c.source) << 32 | c.dest * 2654435761u) >> (c.source % 64); };
  cases.push_back({"unsigned 64-bit to double (10 instructions)", {1}, "call", ScalarCalls, [](const Call&) {},
                   [=](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = wide_value(c);
                     ANY360_CRT_REF_ULTOD_SHORT(x, g_memory);
                     return x.f1.u64;
                   },
                   [=](const Call& c) { return Returned([&](uint64_t& f1) { return xdk::CrtUint64ToDouble(g_memory, kStack, wide_value(c), f1); }); },
                   nullptr, nullptr, 16});
#endif
  // The copies on every size from 0 to 639 (then random sizes to 8 KB), each size with the ranges apart, the destination
  // below the source and overlapping it, at the source, and (`above`) above the source and overlapping it: the call's
  // dest is 256 below the one the function gets, so the bytes on each side of it are compared too. One destination
  // register in two has an upper half.
  const auto move_calls = [](bool above) {
    return [above](uint32_t seed) {
      std::vector<Call> calls(64);
      xdk_bench::Random random(seed * 5113u + 29);
      for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t size = seed <= 40 ? (seed - 1) * 16 + i % 16 : random.Next() % 8192;
        const uint32_t source = 0x200000 + random.Next() % 1024, apart = 0x100000 + random.Next() % 1024;
        const uint32_t most = std::max(random.Next() & 1 ? size : std::min(size, 19u), 1u);
        const uint32_t shift = 1 + random.Next() % most;
        const uint32_t dest[4] = {apart, source - shift, source, above ? source + shift : apart};
        calls[i] = {dest[i / 16] - 256, source, size};
      }
      return calls;
    };
  };
  const auto put_move = [](const Call& c) {
    for (uint32_t i = 0; i < 8192 + 512; ++i) *H(c.dest + i) = uint8_t(i * 7 + 1);
    for (uint32_t i = 0; i < c.size; ++i) *H(c.source + i) = uint8_t(i * 31 + (i >> 8) + c.size);
  };
  const auto move_register = [](const Call& c) -> uint64_t {
    return (c.source & 4 ? 0x1234567800000000ull : 0) | (c.dest + 256);
  };
  // The size's register, its upper half not 0 in half the calls.
  const auto size_register = [](const Call& c) -> uint64_t { return (c.source & 8 ? 0x9ABCDEF000000000ull : 0) | c.size; };
  (void)move_calls, (void)put_move, (void)move_register, (void)size_register;
#if defined(ANY360_CRT_REF_MEMCPY)
  // The long copy on the same sizes, then on long ones at any alignment: random to 300,000 bytes, 14,864 and 262,160 (the
  // copies onto a stack that --any360_xdk_verify found different in two titles) among them.
  {
    const auto long_calls = [](uint32_t seed) {
      std::vector<Call> calls(16);
      xdk_bench::Random random(seed * 2711u + 37);
      for (uint32_t i = 0; i < 16; ++i) {
        const uint32_t size = i < 4 ? 14864 : i < 8 ? 262160 : 8192 + random.Next() % 291808;
        calls[i] = {0x100000 + random.Next() % 1024, 0x200000 + random.Next() % 1024, size};
      }
      return calls;
    };
    const auto put_long = [](const Call& c) {
      std::memset(H(c.dest), 0xCC, size_t(c.size) + 64);
      for (uint32_t i = 0; i < c.size; ++i) *H(c.source + i) = uint8_t(i * 31 + (i >> 8) + (i >> 16) + c.size);
    };
    cases.push_back({"memcpy (edge sizes)", edge_seeds, "check", move_calls(false), put_move,
                     [=](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = move_register(c), x.r4.u64 = c.source, x.r5.u64 = c.size;
                       return RunReference(ANY360_CRT_REF_MEMCPY, x);
                     },
                     [=](const Call& c) -> uint64_t {
                       return xdk::CrtMemcpy(g_memory, move_register(c), c.source, c.size, kStack) ? move_register(c) : ~0ull;
                     },
                     nullptr, nullptr, 8192 + 448});
    cases.push_back({"memcpy (long copies)", std::vector<uint32_t>{1, 2, 3, 4, 5, 6, 7, 8}, "check", long_calls, put_long,
                     [](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = c.size;
                       return RunReference(ANY360_CRT_REF_MEMCPY, x);
                     },
                     [](const Call& c) -> uint64_t {
                       return xdk::CrtMemcpy(g_memory, c.dest, c.source, c.size, kStack) ? c.dest : ~0ull;
                     },
                     nullptr, nullptr});
  }
#endif
#if defined(ANY360_CRT_REF_COPY_FORWARD)
  cases.push_back({"memcpy (plain forward copy, edge sizes)", edge_seeds, "check", move_calls(false), put_move,
                   [=](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = move_register(c), x.r4.u64 = c.source, x.r5.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_COPY_FORWARD, x);
                   },
                   [=](const Call& c) -> uint64_t {
                     return xdk::CrtCopyForward(g_memory, c.dest + 256, c.source, c.size) ? move_register(c) : ~0ull;
                   },
                   nullptr, nullptr, 8192 + 448});
#endif
#if defined(ANY360_CRT_REF_MEMMOVE)
  cases.push_back({"memmove (both directions, edge sizes)", edge_seeds, "check", move_calls(true), put_move,
                   [=](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = move_register(c), x.r4.u64 = c.source, x.r5.u64 = size_register(c);
                     return RunReference(ANY360_CRT_REF_MEMMOVE, x);
                   },
                   [=](const Call& c) -> uint64_t {
                     return Returned([&](uint64_t& r3) {
                       return xdk::CrtMemmove(g_memory, move_register(c), c.source, size_register(c), kStack, r3);
                     });
                   },
                   nullptr, nullptr, 8192 + 448});
#endif
#if defined(ANY360_CRT_REF_MEMSET)
  // memset on the same sizes and alignments, the value a whole word whose low byte alone counts.
  {
    const auto value = [](const Call& c) -> uint32_t { return c.source * 2654435761u; };
    cases.push_back({"memset (edge sizes)", edge_seeds, "check", move_calls(false), put_move,
                     [=](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = c.dest + 256, x.r4.u64 = value(c), x.r5.u64 = c.size;
                       return RunReference(ANY360_CRT_REF_MEMSET, x);
                     },
                     [=](const Call& c) -> uint64_t {
                       return xdk::CrtMemset(g_memory, c.dest + 256, value(c), c.size) ? c.dest + 256 : ~0ull;
                     },
                     nullptr, nullptr, 8192 + 448});
  }
#endif
#if defined(ANY360_CRT_REF_MEMMOVE_S)
  // memmove_s in both directions, the destination's size at the count or up to three bytes past it.
  cases.push_back({"memmove_s (both directions, edge sizes)", edge_seeds, "check", move_calls(true), put_move,
                   [=](const Call& c) {
                     Ctx& x = Fresh();
                     x.r3.u64 = move_register(c), x.r4.u64 = c.size + (c.source & 3), x.r5.u64 = c.source, x.r6.u64 = c.size;
                     return RunReference(ANY360_CRT_REF_MEMMOVE_S, x);
                   },
                   [=](const Call& c) {
                     MemmoveSFrame();
                     return Returned([&](uint64_t& r3) {
                       return xdk::CrtMemmoveS(g_memory, move_register(c), c.size + (c.source & 3), c.source, c.size, kStack, r3);
                     });
                   },
                   nullptr, nullptr, 8192 + 448, false, 128});
  // What memmove_s reports: the title's code sets errno and calls _invalid_parameter once each and gives the error;
  // the native declines exactly those calls and writes nothing. The accepted calls next to them (a count of 0
  // whatever the rest, the largest size) give 0 on both sides. Below r1 a declined call is the original's: not compared.
  {
    struct Arguments {
      uint32_t dest, size, source, count;
      uint32_t error;  // what the function's code reports, 0 for a call it accepts
    };
    const auto arguments = [](const Call& c) -> Arguments {
      const uint32_t n = 1 + c.size / 16 % 600, dest = c.dest + 256;
      switch (c.size % 16) {
        case 0: return {0, n, c.source, n, 22};
        case 1: return {dest, n, 0, n, 22};
        case 2: return {0, n, 0, n, 22};
        case 3: return {0, n - 1, c.source, n, 22};
        case 4: return {dest, n - 1, 0, n, 22};
        case 5: return {dest, n - 1, c.source, n, 34};
        case 6: return {dest, 0, c.source, n, 34};
        case 7: return {dest, 0x7FFFFFFFu, c.source, 0x80000000u + n, 34};
        case 8: return {dest, 0xFFFFFFFEu, c.source, 0xFFFFFFFFu, 34};
        case 9: return {0, 0, 0, 0, 0};
        case 10: return {dest, 0, c.source, 0, 0};
        case 11: return {0, n, c.source, 0, 0};
        case 12: return {dest, n, 0, 0, 0};
        case 13: return {dest, 0xFFFFFFFFu, c.source, n, 0};
        case 14: return {dest, 0x80000000u, c.source, n, 0};
        default: return {dest, n, c.source, n, 0};
      }
    };
    constexpr uint64_t kRefused = 1ull << 32;  // with the error: a refused call's result
    cases.push_back({"memmove_s (refused calls)", edge_seeds, "check",
                     [](uint32_t seed) {
                       std::vector<Call> calls(64);
                       xdk_bench::Random random(seed * 877u + 41);
                       for (uint32_t i = 0; i < 64; ++i) {
                         calls[i].dest = 0x100000 + random.Next() % 1024, calls[i].source = 0x200000 + random.Next() % 1024;
                         calls[i].size = (random.Next() & 0xFFFF0u) | i % 16;
                       }
                       return calls;
                     },
                     [](const Call& c) {
                       for (uint32_t i = 0; i < 1024; ++i) *H(c.dest + i) = uint8_t(i * 7 + 1), *H(c.source + i) = uint8_t(i * 31 + 5);
                     },
                     [=](const Call& c) -> uint64_t {
                       const Arguments a = arguments(c);
                       g_reports = {};
                       any360::xdk::ppc_model::Store32(g_memory, kErrno, 0);
                       Ctx& x = Fresh();
                       x.r3.u64 = a.dest, x.r4.u64 = a.size, x.r5.u64 = a.source, x.r6.u64 = a.count;
                       const uint64_t r3 = RunReference(ANY360_CRT_REF_MEMMOVE_S, x);
                       if (!g_reports.errno_calls && !g_reports.invalid_calls) return r3;
                       const bool reported = g_reports.errno_calls == 1 && g_reports.invalid_calls == 1 &&
                                             any360::xdk::ppc_model::Load32(g_memory, kErrno) == uint32_t(r3);
                       return reported ? kRefused | r3 : ~1ull;
                     },
                     [=](const Call& c) -> uint64_t {
                       const Arguments a = arguments(c);
                       uint64_t r3 = 0;
                       if (!xdk::CrtMemmoveS(g_memory, a.dest, a.size, a.source, a.count, kStack, r3)) return kRefused | a.error;
                       return a.error ? ~2ull : r3;
                     },
                     nullptr, nullptr, 1024 - 64, true});
  }
#endif
#if defined(ANY360_CRT_REF_STRSTR)
  // strstr on strings of 1 to 200 bytes of two letters (partial matches everywhere): the needle at the start, in the
  // middle and at the end, its last byte (above 0x7F) nowhere else in the string; the same needle with another last
  // byte; an empty needle; a needle that is the whole string and one byte more, the byte that follows the string's
  // terminator; short needles of the two letters; an empty string. One string register in two has an upper half.
  {
    const auto string_register = [](const Call& c) -> uint64_t {
      return (c.size & 8 ? 0x1234567800000000ull : 0) | c.source;
    };
    cases.push_back({"strstr (found, near misses, empty)", edge_seeds, "check",
                     [](uint32_t seed) {
                       std::vector<Call> calls(64);
                       xdk_bench::Random random(seed * 613u + 19);
                       for (uint32_t i = 0; i < 64; ++i) {
                         calls[i].dest = 0x100000 + i * 1024 + random.Next() % 16;
                         calls[i].source = 0x200000 + i * 1024 + random.Next() % 16;
                         calls[i].size = (random.Next() & ~7u) | i % 8;
                       }
                       return calls;
                     },
                     [](const Call& c) {
                       xdk_bench::Random random(c.size);
                       const auto letter = [&] { return uint8_t('a' + (random.Next() >> 9 & 1)); };
                       uint8_t *string = H(c.source), *needle = H(c.dest);
                       const uint32_t length = 1 + random.Next() % 200;
                       for (uint32_t i = 0; i < length; ++i) string[i] = letter();
                       string[length] = 0;
                       std::memset(string + length + 1, 'a', 16);
                       uint32_t n = 1 + random.Next() % std::min(length, 40u);
                       const uint32_t kind = c.size % 8;
                       const uint32_t places[4] = {0, (length - n) / 2, length - n, random.Next() % (length - n + 1)};
                       if (kind < 4) {
                         string[places[kind] + n - 1] = 0xE9;
                         std::memcpy(needle, string + places[kind], n);
                         if (kind == 3) needle[n - 1] = 0xE8;
                       } else if (kind == 4) {
                         n = 0;
                       } else if (kind == 5) {
                         std::memcpy(needle, string, length);
                         needle[length] = 'a';
                         n = length + 1;
                       } else {
                         if (kind == 7) string[0] = 0;
                         n = 1 + random.Next() % 6;
                         for (uint32_t i = 0; i < n; ++i) needle[i] = letter();
                       }
                       needle[n] = 0;
                     },
                     [=](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = string_register(c), x.r4.u64 = c.dest;
                       return RunReference(ANY360_CRT_REF_STRSTR, x);
                     },
                     [=](const Call& c) {
                       return Returned([&](uint64_t& r3) { return xdk::CrtStrstr(g_memory, string_register(c), c.dest, r3); });
                     },
                     nullptr, nullptr, 256});
  }
#endif
#if defined(ANY360_CRT_REF_STRNCMP)
  // strncmp with the first difference at each position from 0 to 63 (one a seed): eight pairs of bytes there, bytes
  // above 0x7F and a terminator on either side among them, by eight counts: 0, up to the difference, just past it, on,
  // the largest, and two that are negative. After the pair the strings go on and differ.
  {
    const auto count = [](const Call& c) -> uint32_t {
      const uint32_t at = c.size & 0xFF;
      const uint32_t counts[8] = {0, at, at + 1, at + 2, at + 40, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu};
      return counts[c.size >> 16];
    };
    cases.push_back({"strncmp (a difference at each position)", edge_seeds, "check",
                     [](uint32_t seed) {
                       std::vector<Call> calls(64);
                       xdk_bench::Random random(seed * 389u + 23);
                       for (uint32_t i = 0; i < 64; ++i) {
                         calls[i].dest = 0x100000 + i * 1024 + random.Next() % 16;
                         calls[i].source = 0x200000 + i * 1024 + random.Next() % 16;
                         calls[i].size = (seed - 1) | i % 8 << 8 | i / 8 << 16;
                       }
                       return calls;
                     },
                     [](const Call& c) {
                       static constexpr uint8_t kPairs[8][2] = {{'a', 'b'}, {'b', 'a'}, {0x80, 'a'}, {'a', 0xFF},
                                                                {0xFF, 0x7F}, {0, 'a'}, {'a', 0}, {0, 0}};
                       const uint32_t at = c.size & 0xFF, pair = c.size >> 8 & 0xFF;
                       uint8_t *left = H(c.dest), *right = H(c.source);
                       for (uint32_t i = 0; i < 128; ++i) {
                         left[i] = right[i] = uint8_t(1 + i * 53 % 255);
                         if (i > at) left[i] = 'x', right[i] = 'y';
                       }
                       left[at] = kPairs[pair][0], right[at] = kPairs[pair][1];
                       left[128] = right[128] = 0;
                     },
                     [=](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = c.dest, x.r4.u64 = c.source, x.r5.u64 = count(c);
                       return RunReference(ANY360_CRT_REF_STRNCMP, x);
                     },
                     [=](const Call& c) {
                       return Returned([&](uint64_t& r3) { return xdk::CrtStrncmp(g_memory, c.dest, c.source, count(c), r3); });
                     },
                     nullptr, nullptr, 128});
  }
#endif
#if defined(ANY360_CRT_REF_STRICMP)
  // _stricmp on all 65,536 pairs of bytes (every pair of letters, the bytes above 0x7F, a terminator on one side:
  // strings of different lengths), after a prefix that differs in case alone: of 0 to 3 bytes, then of 32 to 71 (the
  // native's block path). After the pair two bytes that differ in case, then the end of both.
  {
    std::vector<uint32_t> blocks(2048);
    for (uint32_t i = 0; i < 2048; ++i) blocks[i] = i;
    cases.push_back({"_stricmp (every pair of bytes)", blocks, "check",
                     [](uint32_t block) {
                       std::vector<Call> calls(64);
                       xdk_bench::Random random(block * 211u + 13);
                       for (uint32_t i = 0; i < 64; ++i) {
                         calls[i].dest = 0x100000 + i * 256 + random.Next() % 16;
                         calls[i].source = 0x200000 + i * 256 + random.Next() % 16;
                         calls[i].size = block * 64 + i;
                       }
                       return calls;
                     },
                     [](const Call& c) {
                       const uint32_t pair = c.size & 0xFFFF, mixed = pair * 2654435761u >> 16;
                       const uint32_t at = c.size >> 16 ? 32 + mixed % 40 : mixed % 4;
                       uint8_t *left = H(c.dest), *right = H(c.source);
                       for (uint32_t i = 0; i < at; ++i) {
                         const uint8_t ch = uint8_t('a' + (i + mixed) % 26);
                         left[i] = i & 1 ? ch : uint8_t(ch - 32), right[i] = i & 2 ? ch : uint8_t(ch - 32);
                       }
                       left[at] = uint8_t(pair >> 8), right[at] = uint8_t(pair);
                       left[at + 1] = 'z', left[at + 2] = 'A', left[at + 3] = 0;
                       right[at + 1] = 'Z', right[at + 2] = 'a', right[at + 3] = 0;
                     },
                     [](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = c.dest, x.r4.u64 = c.source;
                       return RunReference(ANY360_CRT_REF_STRICMP, x);
                     },
                     [](const Call& c) { return Returned([&](uint64_t& r3) { return xdk::CrtStricmp(g_memory, c.dest, c.source, r3); }); },
                     nullptr, nullptr, 128});
  }
#endif
  // The character class functions on the title's own table: every character from -512 to 511 (the 256 of a byte, -1
  // and what lies past either end, which the code reads the same way) with the register's upper half zero, the sign's
  // or random, then random characters of 16 bits with the word's top bit set or not (the index loses it).
  const auto ctype_edges = [&](const char* name, void (*reference)(Ctx&, const Memory&), xdk::CrtCtypeBuild build) {
    const auto character = [](const Call& c) -> uint64_t { return uint64_t(c.size) << 32 | c.source; };
    cases.push_back({std::string(name) + " (every character)", edge_seeds, "check",
                     [](uint32_t seed) {
                       std::vector<Call> calls(64);
                       xdk_bench::Random random(seed * 149u + 31);
                       for (uint32_t i = 0; i < 64; ++i) {
                         const uint32_t pass = (seed - 1) / 16, low = (seed - 1) % 16 * 64 + i - 512;
                         const uint32_t upper[4] = {0, low >> 31 ? ~0u : 0, random.Next(), random.Next()};
                         calls[i] = {0x1000, pass < 3 ? low : random.Next() & 0x8000FFFFu, upper[pass]};
                       }
                       return calls;
                     },
                     nothing,
                     [=](const Call& c) {
                       Ctx& x = Fresh();
                       x.r3.u64 = character(c);
                       return RunReference(reference, x);
                     },
                     [=](const Call& c) {
                       return Returned([&](uint64_t& r3) { return xdk::CrtCtype(g_memory, build, uint32_t(character(c)), r3); });
                     },
                     nullptr, nullptr, 16});
  };
  (void)ctype_edges;
#if defined(ANY360_CRT_REF_ISDIGIT)
  ctype_edges("isdigit", ANY360_CRT_REF_ISDIGIT, kIsdigit);
#endif
#if defined(ANY360_CRT_REF_CTYPE_LOCALE)
  ctype_edges("character class 0x103", ANY360_CRT_REF_CTYPE_103, {ANY360_CRT_REF_CTYPE_LOCALE, 0x103});
  ctype_edges("character class 0x2", ANY360_CRT_REF_CTYPE_2, {ANY360_CRT_REF_CTYPE_LOCALE, 0x2});
  ctype_edges("character class 0x4", ANY360_CRT_REF_CTYPE_4, {ANY360_CRT_REF_CTYPE_LOCALE, 0x4});
  ctype_edges("character class 0x80", ANY360_CRT_REF_CTYPE_80, {ANY360_CRT_REF_CTYPE_LOCALE, 0x80});
  ctype_edges("character class 0x8", ANY360_CRT_REF_CTYPE_8, {ANY360_CRT_REF_CTYPE_LOCALE, 0x8});
#endif
#if defined(ANY360_CRT_REF_CTYPES)
#define ANY360_CTYPE_EDGES(model, locale, mask, address)                                           \
  {                                                                                              \
    char name[64];                                                                               \
    std::snprintf(name, sizeof name, "character class 0x%X at %s", unsigned(mask), address);      \
    ctype_edges(name, model, {locale, mask});                                                    \
  }
  ANY360_CRT_REF_CTYPES(ANY360_CTYPE_EDGES)
#undef ANY360_CTYPE_EDGES
#endif
#ifdef ANY360_CRT_REF_NAME_SUFFIX
  for (Case& c : cases) c.name += ANY360_CRT_REF_NAME_SUFFIX;
#endif
  return cases;
}

// The math functions, timed as a chain: each call's argument waits for the previous call's result (x + (r - r)), so
// a side's time is its latency, the measure the bound below is in. The bound: the call floor of the same chain (an
// empty function in its place) plus the latency of the operations the function must do in their order (the order
// is the bits: the reference's), each operation's latency measured here as a chain of it alone.
struct Latency {
  double fma, mul, add, div, sqrt, convert, bits;
};

__attribute__((target("fma"))) NOINLINE double ChainFma(double x, int n) {
  for (int i = 0; i < n; ++i) x = std::fma(x, 0.9999999, 1e-9);
  return x;
}
NOINLINE double ChainMul(double x, int n) {
  for (int i = 0; i < n; ++i) x = x * 0.9999999;
  return x;
}
NOINLINE double ChainAdd(double x, int n) {
  for (int i = 0; i < n; ++i) x = x + 1e-9;
  return x;
}
NOINLINE double ChainDiv(double x, int n) {
  for (int i = 0; i < n; ++i) x = x / 1.0000001;
  return x;
}
NOINLINE double ChainSqrt(double x, int n) {
  for (int i = 0; i < n; ++i) x = std::sqrt(x);
  return x;
}
NOINLINE double ChainConvert(double x, int n) {
  for (int i = 0; i < n; ++i) x = double(_mm_cvtsd_si64(_mm_set_sd(x)));
  return x;
}
NOINLINE double ChainBits(double x, int n) {
  __m128d v = _mm_set_sd(x);
  const __m128d m = _mm_castsi128_pd(_mm_set1_epi64x(0x7FFFFFFFFFFFFFFFll));
  for (int i = 0; i < n; ++i) {
    v = _mm_and_pd(v, m);
    __asm__ volatile("" : "+x"(v));
  }
  return _mm_cvtsd_f64(v);
}

template <typename F>
double PerOp(F f, double x) {
  constexpr int kOps = 1 << 20;
  double best = 1e30;
  for (int r = 0; r < 7; ++r) {
    const auto start = std::chrono::steady_clock::now();
    xdk_bench::g_sink = xdk_bench::g_sink + uint32_t(f(x, kOps));
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kOps);
  }
  return best;
}

Latency MeasureLatency() {
  Latency l{PerOp(ChainFma, 1.5), PerOp(ChainMul, 1.5), PerOp(ChainAdd, 1.5), PerOp(ChainDiv, 1.5), PerOp(ChainSqrt, 1e300),
            PerOp(ChainConvert, 12345.0), PerOp(ChainBits, 1.5)};
  std::printf("operation latencies, ns: fma %.3f, mul %.3f, add %.3f, div %.3f, sqrt %.3f, convert (to integer and "
              "back) %.3f, bit operation %.3f\n", l.fma, l.mul, l.add, l.div, l.sqrt, l.convert, l.bits);
  return l;
}

// Where Crackdown's build keeps the tables (db/xdk_seed.json's notes) and pow's constants (read from its code).
const xdk::CrtTrigBuild kTrig{0x82BA3AF0, 0x820ED510, 0x82BA4308};
const xdk::CrtAsinBuild kAsin{0x82BA3C20};
const xdk::CrtAtan2Build kAtan2{0x82BA3B68};
const xdk::CrtPowBuild kPow{0x82063B38, 0x820ED4C0, 0x820ED510, 0x820EDA50, 0x820ED868, 0x820EE230,
                            0x820ED708, 0x820ED4F0, 0x82BA3AE8, 0x82BA4300, 0x82BA4308};

// pow: the calls its native leaves to the function's own code (x = 0 with y not 0, an infinite or NaN argument), the
// host's pow, and arguments that reach every path of the function, those included.
bool PowDeclines(double x, double y) { return y != 0.0 && (x == 0.0 || !std::isfinite(x) || !std::isfinite(y)); }
NOINLINE double HostPow(double x, double y) { return std::pow(x, y); }
std::vector<std::pair<double, double>> PowSpecials() {
  const double inf = INFINITY;
  const double v[] = {0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 2.0, -2.0, 3.0, -3.0, 0.25, 10.0, -10.0, 1.5, -1.5, 7.0, 64.0,
                      127.0, 128.0, 129.0, -127.0, -128.0, -129.0, 0.1, -0.1, 1023.0, 1024.0, 1025.0, -1074.0, -1075.0,
                      1e20, -1e20, 1.0000000000000002e20, 1e300, -1e300, 1e-300, 2.2250738585072014e-308,
                      2.2250738585072009e-308, 4.9406564584124654e-324, -4.9406564584124654e-324, 1e-310, -1e-310,
                      1.7976931348623157e308, -1.7976931348623157e308, 0.9999999999999999, 1.0000000000000002,
                      4503599627370496.0, 4503599627370497.0, 9007199254740992.0, 9007199254740994.0,
                      9.2233720368547758e18, -9.2233720368547758e18, 3.0e19, inf, -inf,
                      std::bit_cast<double>(0x7FF8000000000001ull), std::bit_cast<double>(0xFFF4000000000123ull),
                      std::bit_cast<double>(0x7FF0000000000001ull)};
  std::vector<std::pair<double, double>> out;
  for (double x : v)
    for (double y : v) out.push_back({x, y});
  return out;
}
std::vector<std::pair<double, double>> PowRandomBits() {
  std::vector<std::pair<double, double>> out;
  xdk_bench::Random random(31);
  for (int i = 0; i < 20000; ++i) {
    const uint64_t a = uint64_t(random.Next()) << 32 | random.Next(), b = uint64_t(random.Next()) << 32 | random.Next();
    out.push_back({std::bit_cast<double>(a), std::bit_cast<double>(b)});
    out.push_back({std::bit_cast<double>(a), std::bit_cast<double>((b & 0x800FFFFFFFFFFFFFull) | (uint64_t(1016 + b % 16) << 52))});
  }
  return out;
}
std::vector<std::pair<double, double>> PowPaths() {
  std::vector<std::pair<double, double>> out;
  xdk_bench::Random random(37);
  const auto u = [&](double lo, double hi) { return lo + (hi - lo) * (random.Next() / 4294967296.0); };
  for (int i = 0; i < 4000; ++i) {
    out.push_back({-u(1e-3, 100.0), std::floor(u(-40, 40))});        // negative x, integer y
    out.push_back({-u(1e-3, 100.0), u(-40, 40)});                    // negative x, y not an integer
    out.push_back({u(1e-3, 100.0), std::floor(u(-40, 40)) + 0.5});   // halves
    out.push_back({std::floor(u(-50, 50)), std::floor(u(1, 140))});  // integer powers, past 128 too
    out.push_back({u(0.5, 2.0), u(-1100, 1100)});                    // overflow, underflow, subnormal results
    out.push_back({u(-2.0, 2.0) * 1e-308, u(-1.5, 1.5)});            // subnormal and smallest x
    out.push_back({u(1.0, 1e300), u(-3, 3) * 1e20});                 // |y| past its limit
    out.push_back({u(0.999, 1.001), u(-1e6, 1e6)});                  // x near 1, large y
    out.push_back({std::bit_cast<double>(0x7FF0000000000001ull | (uint64_t(random.Next()) << 20)), u(-4, 4)});  // NaN payloads
    out.push_back({u(-8, 8), std::bit_cast<double>(0xFFF0000000000001ull | uint64_t(random.Next()))});
  }
  return out;
}
std::vector<std::pair<double, double>> PowNearOne() {
  std::vector<std::pair<double, double>> out(1024);
  xdk_bench::Random random(13);
  for (auto& [a, b] : out) {
    a = 0.9 + 0.2 * (random.Next() / 4294967296.0);
    b = -4.0 + 8.0 * (random.Next() / 4294967296.0);
  }
  return out;
}
std::vector<std::pair<double, double>> PowIntegers() {
  std::vector<std::pair<double, double>> out(1024);
  xdk_bench::Random random(14);
  for (auto& [a, b] : out) {
    a = double(int32_t(random.Next() % 2000u) - 999) + (random.Next() & 1 ? 0.0 : 0.25);
    if (a == 0.0) a = 1000.0;
    b = double(1 + random.Next() % 8u);
  }
  return out;
}

struct MathCase {
  const char* name;
  const char* path;  // the path the arguments take, whose operations the bound counts
  std::vector<std::pair<double, double>> args;
  double (*reference)(double, double);
  double (*native)(double, double, bool&);
  double (*ops)(const Latency&);
  bool (*may_decline)(double, double) = nullptr;  // the calls the native leaves to the function's own code
  double (*host)(double, double) = nullptr;       // the host C library's function, timed and compared beside
  uint32_t below = 16;                            // the bytes below r1 compared (with the 48 above)
};

uint64_t g_stack_ref[16], g_stack_nat[16];
// What the caller has in f30 and f31, which a build of sin and cos saves below r1.
const xdk::CrtTrigSaved kSaved{0x3FE123456789ABCDull, 0xC00FEDCBA9876543ull};

double RefMath(void (*f)(Ctx&, const Memory&), double x, double y) {
  Ctx& c = Fresh();
  c.f1.f64 = x, c.f2.f64 = y;
  c.f30.u64 = kSaved.f30, c.f31.u64 = kSaved.f31;
  f(c, g_memory);
  return c.f1.f64;
}

#ifdef ANY360_CRT_REF_SIN
NOINLINE double RefSin(double x, double) { return RefMath(ANY360_CRT_REF_SIN, x, 0); }
NOINLINE double RefCos(double x, double) { return RefMath(ANY360_CRT_REF_COS, x, 0); }
#endif
#ifdef ANY360_CRT_REF_ASIN
NOINLINE double RefAsin(double x, double) { return RefMath(ANY360_CRT_REF_ASIN, x, 0); }
NOINLINE double RefAtan2(double y, double x) { return RefMath(ANY360_CRT_REF_ATAN2, y, x); }
NOINLINE double RefPow(double x, double y) { return RefMath(ANY360_CRT_REF_POW, x, y); }
#endif
#ifdef ANY360_CRT_REF_ASIN_ACOS
template <uint32_t kR4>
NOINLINE double RefCore(double x, double) {
  Ctx& c = Fresh();
  c.f1.f64 = x, c.r4.u64 = kR4;
  ANY360_CRT_REF_ASIN_ACOS(c, g_memory);
  return c.f1.f64;
}
template <uint32_t kR4>
NOINLINE double NatCore(double x, double, bool& ok) {
  double r = 0;
  ok = xdk::CrtAsinAcos(g_memory, {ANY360_CRT_REF_ASIN_ACOS_TABLE}, x, kR4, r);
  return r;
}
NOINLINE double RefAcos(double x, double y) { return RefCore<1>(x, y); }
NOINLINE double NatAcos(double x, double y, bool& ok) { return NatCore<1>(x, y, ok); }
#endif
#ifdef ANY360_CRT_REF_EXP
NOINLINE double RefExp(double x, double) { return RefMath(ANY360_CRT_REF_EXP, x, 0); }
NOINLINE double NatExp(double x, double, bool& ok) {
  double r = 0;
  ok = xdk::CrtExp(g_memory, {ANY360_CRT_REF_EXP_TABLE}, kStack, x, r);
  return r;
}
#endif
#ifdef ANY360_CRT_REF_POW_BUILD
// Another title's pow: its build read from its code by tools/xdk_crt.py's pow_build.
const xdk::CrtPowBuild kTitlePow{ANY360_CRT_REF_POW_BUILD};
NOINLINE double RefTitlePow(double x, double y) { return RefMath(ANY360_CRT_REF_POW, x, y); }
NOINLINE double NatTitlePow(double x, double y, bool& ok) {
  double r = 0;
  ok = xdk::CrtPow(g_memory, kTitlePow, kStack, x, y, r);
  return r;
}
// pow's arguments that take each path: integer powers (small and past the integer path's limit), negative x with
// integer y, y near and past the build's limit, results past the double's range; none the native declines.
std::vector<std::pair<double, double>> PowEdges() {
  std::vector<std::pair<double, double>> edges;
  const double xs[] = {0.5, -0.5, 1.0, -1.0, 2.0, -2.0, 3.0, -3.0, 10.0, -7.0, 0.999, 1.0000000000000002, 1e-300, 1e300,
                       -1e300, 1e-310, 123.456, -123.0, 4096.0, 0.0625};
  const double ys[] = {0.0, -0.0, 1.0, -1.0, 2.0, 3.0, -3.0, 0.5, -0.5, 127.0, 128.0, 129.0, 255.0, -128.0, 1e20,
                       1.1e20, -1e21, 300.0, -300.0, 1023.5, 1e-5, 2.5, -2.5};
  for (double x : xs) {
    for (double y : ys) edges.push_back({x, y});
  }
  xdk_bench::Random random(29);
  for (int i = 0; i < 8192; ++i) {
    const double x = (double(random.Next()) / 4294967296.0) * 64.0 + 1e-9;
    const double y = (double(random.Next()) / 4294967296.0 - 0.5) * 200.0;
    edges.push_back({x, y});
    edges.push_back({-std::floor(x) - 1.0, std::floor(y)});
    edges.push_back({std::floor(x) + 1.0, double(random.Next() % 200)});
  }
  return edges;
}
#endif
#ifdef ANY360_CRT_REF_TRIG_BUILD
// Another title's sin and cos: their build read from their code by tools/crt_reference_models.py.
const xdk::CrtTrigBuild kTitleTrig{ANY360_CRT_REF_TRIG_BUILD};
NOINLINE double NatTitleSin(double x, double, bool& ok) {
  double r = 0;
  ok = xdk::CrtSin(g_memory, kTitleTrig, kStack, x, r, &kSaved);
  return r;
}
NOINLINE double NatTitleCos(double x, double, bool& ok) {
  double r = 0;
  ok = xdk::CrtCos(g_memory, kTitleTrig, kStack, x, r, &kSaved);
  return r;
}
// Arguments of every exponent and sign, the special values, the ranges the functions are used on; NaNs too, which the
// native declines.
bool TrigDeclines(double x, double) { return std::isnan(x); }
std::vector<std::pair<double, double>> TrigEdges() {
  std::vector<std::pair<double, double>> out;
  for (double x : {0.0, -0.0, double(INFINITY), -double(INFINITY), double(NAN), 0.5, -0.5, 1.0, -1.0, 1.5707963267948966,
                   3.141592653589793, 6.283185307179586, 4.9406564584124654e-324, -4.9406564584124654e-324,
                   2.2250738585072014e-308, 1.7976931348623157e308, 9.3e18, -9.3e18})
    out.push_back({x, 0.0});
  // Around the largest |x| the reduction takes (the table's + 16; cos adds the table's + 0 to |x| first).
  const auto at = [](uint32_t offset) {
    uint64_t v;
    std::memcpy(&v, H(kTitleTrig.table + offset), 8);
    return std::bit_cast<double>(std::byteswap(v));
  };
  for (double limit : {at(16), at(16) - at(0)}) {
    double low = limit, high = limit;
    for (int i = 0; i < 8; ++i) {
      out.push_back({low, 0.0}), out.push_back({-low, 0.0}), out.push_back({high, 0.0}), out.push_back({-high, 0.0});
      low = std::nextafter(low, 0.0), high = std::nextafter(high, double(INFINITY));
    }
  }
  xdk_bench::Random random(41);
  const auto u = [&](double lo, double hi) { return lo + (hi - lo) * (random.Next() / 4294967296.0); };
  for (int i = 0; i < 20000; ++i) {
    out.push_back({std::bit_cast<double>(uint64_t(random.Next()) << 32 | random.Next()), 0.0});
    out.push_back({u(-10, 10), 0.0});
    out.push_back({u(-1e6, 1e6), 0.0});
    out.push_back({(int32_t(random.Next() % 4001) - 2000) * 0.7853981633974483, 0.0});  // the quadrants' ends
  }
  return out;
}
#endif
NOINLINE double NatSin(double x, double, bool& ok) {
  double r = 0;
  ok = xdk::CrtSin(g_memory, kTrig, kStack, x, r);
  return r;
}
NOINLINE double NatCos(double x, double, bool& ok) {
  double r = 0;
  ok = xdk::CrtCos(g_memory, kTrig, kStack, x, r);
  return r;
}
NOINLINE double NatAsin(double x, double, bool& ok) {
  double r = 0;
  ok = xdk::CrtAsin(g_memory, kAsin, x, r);
  return r;
}
NOINLINE double NatAtan2(double y, double x, bool& ok) {
  double r = 0;
  ok = xdk::CrtAtan2(g_memory, kAtan2, kStack, y, x, r);
  return r;
}
NOINLINE double NatPow(double x, double y, bool& ok) {
  double r = 0;
  ok = xdk::CrtPow(g_memory, kPow, kStack, x, y, r);
  return r;
}
NOINLINE double Identity(double x, double) { return x; }

std::vector<std::pair<double, double>> Uniform(double lo, double hi, double lo2, double hi2, uint32_t seed) {
  std::vector<std::pair<double, double>> v(1024);
  xdk_bench::Random random(seed);
  for (auto& [a, b] : v) {
    a = lo + (hi - lo) * (random.Next() / 4294967296.0);
    b = lo2 + (hi2 - lo2) * (random.Next() / 4294967296.0);
  }
  return v;
}

// The operations on each function's path, in the order the reference does them (the native's code, crt_math.h,
// is that order; operations that do not wait on one another are counted once, the longer of the two chains).
std::vector<MathCase> MathCases() {
  std::vector<MathCase> cases;
#ifdef ANY360_CRT_REF_TRIG_BUILD
  cases.push_back({"sin", "|x| below the reduction's limit", Uniform(-10, 10, 0, 0, 1), RefSin, NatTitleSin,
                   [](const Latency& l) { return 2 * l.bits + 4 * l.mul + 10 * l.fma + l.convert; }, TrigDeclines, nullptr, 64});
  cases.push_back({"cos", "|x| below the reduction's limit", Uniform(-10, 10, 0, 0, 2), RefCos, NatTitleCos,
                   [](const Latency& l) { return 2 * l.bits + 2 * l.add + 3 * l.mul + 10 * l.fma + l.convert; }, TrigDeclines,
                   nullptr, 64});
#endif
#ifdef ANY360_CRT_REF_ASIN
  cases = {
      {"sin", "|x| below the reduction's limit", Uniform(-10, 10, 0, 0, 1), RefSin,
       [](double x, double y, bool& ok) { return NatSin(x, y, ok); },
       [](const Latency& l) { return 2 * l.bits + 4 * l.mul + 10 * l.fma + l.convert; }},
      {"cos", "|x| below the reduction's limit", Uniform(-10, 10, 0, 0, 2), RefCos,
       [](double x, double y, bool& ok) { return NatCos(x, y, ok); },
       [](const Latency& l) { return 2 * l.bits + 2 * l.add + 3 * l.mul + 10 * l.fma + l.convert; }},
      {"asin", "|x| at most 0.5", Uniform(-0.5, 0.5, 0, 0, 3), RefAsin,
       [](double x, double y, bool& ok) { return NatAsin(x, y, ok); },
       [](const Latency& l) { return 2 * l.bits + 3 * l.mul + 4 * l.fma + l.div + 2 * l.add; }},
      {"asin", "|x| above 0.5 (the square root)", Uniform(0.5, 1, 0, 0, 4), RefAsin,
       [](double x, double y, bool& ok) { return NatAsin(x, y, ok); },
       [](const Latency& l) { return 3 * l.bits + 3 * l.mul + l.sqrt + l.div + 3 * l.add; }},
      {"atan2", "y, x of either sign", Uniform(-100, 100, -100, 100, 5), RefAtan2,
       [](double x, double y, bool& ok) { return NatAtan2(x, y, ok); },
       [](const Latency& l) { return 3 * l.bits + 3 * l.mul + 4 * l.fma + 2 * l.div + 3 * l.add; }},
      {"pow", "x in (0, 8], y in [-4, 4] (log2 in sixteenths, exp2)", Uniform(1e-3, 8, -4, 4, 6), RefPow,
       [](double x, double y, bool& ok) { return NatPow(x, y, ok); },
       [](const Latency& l) { return 8 * l.bits + 7 * l.add + 13 * l.mul + 13 * l.fma + l.div + 3 * l.convert; }},
  };
#endif
#ifdef ANY360_CRT_REF_ASIN_ACOS
  cases.push_back({"acos", "|x| at most 0.5", Uniform(-0.5, 0.5, 0, 0, 10), RefAcos, NatAcos,
                   [](const Latency& l) { return 2 * l.bits + 3 * l.mul + 4 * l.fma + l.div + 2 * l.add; }});
  cases.push_back({"acos", "|x| above 0.5 (the square root)", Uniform(0.5, 1, 0, 0, 11), RefAcos, NatAcos,
                   [](const Latency& l) { return 3 * l.bits + 3 * l.mul + l.sqrt + l.div + 3 * l.add; }});
#endif
#ifdef ANY360_CRT_REF_EXP
  cases.push_back({"exp", "x in [-20, 20]", Uniform(-20, 20, 0, 0, 12), RefExp, NatExp,
                   [](const Latency& l) { return 3 * l.bits + 3 * l.mul + l.convert + 4 * l.fma + 2 * l.add + l.div; }});
#endif
#ifdef ANY360_CRT_REF_POW_BUILD
  const auto pow_ops = [](const Latency& l) { return 8 * l.bits + 7 * l.add + 13 * l.mul + 13 * l.fma + l.div + 3 * l.convert; };
  cases.push_back({"pow", "x in (0, 8], y in [-4, 4] (log2 in sixteenths, exp2)", Uniform(1e-3, 8, -4, 4, 6),
                   RefTitlePow, NatTitlePow, pow_ops, PowDeclines, HostPow});
  cases.push_back({"pow", "x in [0.9, 1.1], y in [-4, 4] (x near 1: its log)", PowNearOne(), RefTitlePow, NatTitlePow,
                   pow_ops, PowDeclines, HostPow});
  cases.push_back({"pow", "x in [-999, 1000], y in 1..8 (integer powers)", PowIntegers(), RefTitlePow, NatTitlePow,
                   [](const Latency& l) { return 4 * l.bits + 6 * l.mul + 2 * l.convert; }, PowDeclines, HostPow});
#endif
  return cases;
}

template <typename F>
double Chain(const std::vector<std::pair<double, double>>& args, F&& f) {
  constexpr int kRounds = 400;
  double best = 1e30;
  for (int r = 0; r < 7; ++r) {
    double previous = 0;
    const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
    const auto start = std::chrono::steady_clock::now();
    for (int round = 0; round < kRounds; ++round) {
      for (const auto& [x, y] : args) previous = f(x + (previous - previous), y);
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
    xdk_bench::g_allocated.calls += uint64_t(kRounds) * args.size();
    xdk_bench::g_allocated.bytes += spent.bytes, xdk_bench::g_allocated.count += spent.count;
    xdk_bench::g_sink = xdk_bench::g_sink + uint32_t(previous != 0);
    best = std::min(best, ns / (double(kRounds) * double(args.size())));
  }
  return best;
}

// pow's own code entered with the flush-to-zero and denormals-are-zero bits set (in the host's MXCSR and the
// context's copy), as a title's vector code can leave them: what it leaves in the MXCSR on return, and its result
// against a run entered with the bits clear. CrtPowNative clears them before anything else and leaves them clear
// (host_xdk_crt_tests), so each title's code must too, with the same result.
void CheckPowFlush(const char* name, void (*f)(Ctx&, const Memory&), const std::vector<std::pair<double, double>>& args) {
  constexpr uint32_t kFlush = 0x8040;
  const uint32_t csr = _mm_getcsr() & ~kFlush;
  for (const auto& [x, y] : args) {
    _mm_setcsr(csr);
    Ctx& clear = Fresh();
    clear.fpscr.csr = csr;
    clear.f1.f64 = x, clear.f2.f64 = y;
    f(clear, g_memory);
    const uint64_t want = clear.f1.u64;
    _mm_setcsr(csr | kFlush);
    Ctx& flushed = Fresh();
    flushed.fpscr.csr = csr | kFlush;
    flushed.f1.f64 = x, flushed.f2.f64 = y;
    f(flushed, g_memory);
    const uint32_t left = _mm_getcsr();
    _mm_setcsr(csr);
    if ((left & kFlush) != 0 || flushed.f1.u64 != want) {
      if (g_failures < 20) {
        std::printf("DIFFERENT: %s(%.17g, %.17g) entered with flush set: MXCSR %04X on return, %016llX / %016llX\n", name,
                    x, y, left, (unsigned long long)flushed.f1.u64, (unsigned long long)want);
      }
      ++g_failures;
    }
  }
}

void CheckMath(const MathCase& m) {
  for (const auto& [x, y] : m.args) {
    std::memset(H(kStack - 64), 0, 128);
    const double r = m.reference(x, y);
    const uint32_t span = m.below + 48;
    std::memcpy(g_stack_ref, H(kStack - m.below), span);
    std::memset(H(kStack - 64), 0, 128);
    bool ok = false;
    const double n = m.native(x, y, ok);
    std::memcpy(g_stack_nat, H(kStack - m.below), span);
    if (!ok && m.may_decline && m.may_decline(x, y)) {
      ++g_declined;
      continue;
    }
    if (!ok || std::bit_cast<uint64_t>(r) != std::bit_cast<uint64_t>(n) ||
        std::memcmp(g_stack_ref, g_stack_nat, span)) {
      if (g_failures < 20) std::printf("DIFFERENT: %s(%.17g, %.17g): %.17g / %.17g%s\n", m.name, x, y, r, n, ok ? "" : " (declined)");
      ++g_failures;
    }
  }
}

// Arguments compared only (not timed): each function's special values and the ends of its ranges, so that every
// path of the native meets the title's own code (NaNs are declined: the title's code runs them).
std::vector<MathCase> MathEdges() {
  std::vector<std::pair<double, double>> edges;
  const double inf = INFINITY, specials[] = {0.0, -0.0, inf, -inf, 1.0, -1.0, 0.5, -0.5, 0.49999999999999994,
                                             0.5000000000000001, 1.0000000000000002, -1.0000000000000002, 2.0,
                                             1e-310, -1e-310, 1e300, -1e300, 709.782712893384, 709.79, -708.39,
                                             -708.4, -745.2, -746.0, 700.0, -700.0, 1023.0, -1100.0};
  for (double x : specials) edges.push_back({x, 0.0});
  xdk_bench::Random random(23);
  for (int i = 0; i < 4096; ++i) {
    const uint64_t bits = uint64_t(random.Next()) << 32 | random.Next();
    if (!std::isnan(std::bit_cast<double>(bits))) edges.push_back({std::bit_cast<double>(bits), 0.0});
    edges.push_back({(double(random.Next()) / 4294967296.0 - 0.5) * 1500.0, 0.0});
  }
  std::vector<MathCase> cases;
#ifdef ANY360_CRT_REF_ASIN_ACOS
  cases.push_back({"acos", "edges", edges, RefAcos, NatAcos, nullptr});
  cases.push_back({"asin (the core, r4 0)", "edges", edges, RefCore<0>, NatCore<0>, nullptr});
  std::vector<std::pair<double, double>> unit;
  for (int i = -2000; i <= 2000; ++i) unit.push_back({i / 2000.0, 0.0});
  cases.push_back({"acos", "[-1, 1] in steps of 1/2000", unit, RefAcos, NatAcos, nullptr});
  cases.push_back({"asin (the core, r4 0)", "[-1, 1] in steps of 1/2000", unit, RefCore<0>, NatCore<0>, nullptr});
#endif
#ifdef ANY360_CRT_REF_TRIG_BUILD
  cases.push_back({"sin", "edges", TrigEdges(), RefSin, NatTitleSin, nullptr, TrigDeclines, nullptr, 64});
  cases.push_back({"cos", "edges", TrigEdges(), RefCos, NatTitleCos, nullptr, TrigDeclines, nullptr, 64});
#endif
#ifdef ANY360_CRT_REF_EXP
  cases.push_back({"exp", "edges", edges, RefExp, NatExp, nullptr});
#endif
#ifdef ANY360_CRT_REF_POW_BUILD
  cases.push_back({"pow", "edges", PowEdges(), RefTitlePow, NatTitlePow, nullptr});
  cases.push_back({"pow", "special values against each other", PowSpecials(), RefTitlePow, NatTitlePow, nullptr, PowDeclines});
  cases.push_back({"pow", "random bits", PowRandomBits(), RefTitlePow, NatTitlePow, nullptr, PowDeclines});
  cases.push_back({"pow", "paths (negative x, subnormals, overflow, underflow, |y| past its limit)", PowPaths(),
                   RefTitlePow, NatTitlePow, nullptr, PowDeclines});
#elif defined(ANY360_CRT_REF_ASIN)
  cases.push_back({"pow", "special values against each other", PowSpecials(), RefPow,
                   [](double x, double y, bool& ok) { return NatPow(x, y, ok); }, nullptr, PowDeclines});
  cases.push_back({"pow", "random bits", PowRandomBits(), RefPow, [](double x, double y, bool& ok) { return NatPow(x, y, ok); },
                   nullptr, PowDeclines});
  cases.push_back({"pow", "paths (negative x, subnormals, overflow, underflow, |y| past its limit)", PowPaths(), RefPow,
                   [](double x, double y, bool& ok) { return NatPow(x, y, ok); }, nullptr, PowDeclines});
#endif
  return cases;
}

void MeasureMath(const Latency& l, const std::string& only) {
  for (const MathCase& m : MathEdges()) {
    if (!only.empty() && only != m.name) continue;
    const CaseClock clock(std::string("check ") + m.name + ", " + m.path);
    CheckMath(m);
  }
  std::printf("math, a chain of calls, ns a call: reference -> native (speed), call floor, operations, bound, native / "
              "bound, reachable\n");
  double floor = 0;
  {
    const CaseClock clock("math call floor");
    floor = Chain(Uniform(-1, 1, 0, 0, 9), Identity);
  }
  for (const MathCase& m : MathCases()) {
    if (!only.empty() && only != m.name) continue;
    const CaseClock clock(std::string("math ") + m.name + ", " + m.path);
    CheckMath(m);
    const double t_ref = Chain(m.args, m.reference);
    const double t_nat = Chain(m.args, [&](double x, double y) {
      bool ok;
      return m.native(x, y, ok);
    });
    const double ops = m.ops(l), bound = floor + ops;
    const std::string title = ANY360_CRT_REF_TITLE;
    const std::string path = title == "crackdown" ? std::string(m.path) : std::string(m.path) + ", " + title + "'s build";
    std::printf("  %-6s %-52s | %7.2f -> %7.2f (%5.2fx) | %5.2f | %6.2f | %6.2f | %4.0f%% | %6.2fx\n", m.name, path.c_str(),
                t_ref, t_nat, t_ref / t_nat, floor, ops, bound, 100.0 * bound / t_nat, t_ref / bound);
    if (m.host) {
      const double t_host = Chain(m.args, m.host);
      size_t differ = 0;
      for (const auto& [x, y] : m.args) differ += std::bit_cast<uint64_t>(m.host(x, y)) != std::bit_cast<uint64_t>(m.reference(x, y));
      std::printf("  %-6s %-52s | host C library %7.2f ns (%5.2fx the native), %.1f%% of its results not the title's\n",
                  m.name, "", t_host, t_nat / t_host, 100.0 * double(differ) / double(m.args.size()));
    }
  }
}


}  // namespace

// The host C library on the same strings (its atoi, strtol and isdigit, "C" locale): the work a host routine does
// when it is handed a host pointer, with the bytes and allocations of its runs.
void MeasureHostParsers(uint32_t repeats) {
  std::printf("host C library, ns a call (bytes, allocations a call)\n");
  const auto row = [&](const char* name, uint32_t size, const std::vector<Call>& calls, auto&& f) {
    const xdk_bench::Allocated before = xdk_bench::g_allocated;
    const double t = xdk_bench::Fastest(calls, repeats, f);
    const xdk_bench::Allocated& after = xdk_bench::g_allocated;
    const double n = double(after.calls - before.calls);
    std::printf("  %-32s %4u | %8.2f | %.2f B | %.4f\n", name, size, t, n ? double(after.bytes - before.bytes) / n : 0.0,
                n ? double(after.count - before.count) / n : 0.0);
  };
  for (uint32_t digits : kDigits) {
    std::vector<Call> calls = NumberCalls(digits);
    for (const Call& c : calls) PutNumber(c, false);
    row("atoi", digits, calls, [](const Call& c) { return uint32_t(std::atoi(reinterpret_cast<const char*>(H(c.source)))); });
    for (const Call& c : calls) PutNumber(c, true);
    row("strtol (base 16, end pointer)", digits, calls, [](const Call& c) {
      char* end = nullptr;
      const long v = std::strtol(reinterpret_cast<const char*>(H(c.source)), &end, 16);
      return uint32_t(v) + uint32_t(reinterpret_cast<uintptr_t>(end));
    });
  }
  std::vector<Call> scalars(1024);
  xdk_bench::Random random(17);
  for (Call& c : scalars) c.dest = 0x1000 + (random.Next() & 0xFF0), c.source = random.Next(), c.size = 1;
  row("isdigit", 1, scalars, [](const Call& c) { return uint32_t(std::isdigit(int(c.source & 0xFF)) != 0); });
  // strlen, wcschr and wcsstr on host strings (wchar_t in the host's order), the not-found searches of the bench's
  // lines; acos and exp of the host's math library on the arguments of the chains (here not chained).
  for (uint32_t length : {16u, 256u, 2048u}) {
    std::vector<Call> calls = StringCalls(length, 2, length * 3 + 2);
    for (const Call& c : calls) {
      PutString(c.source, length, 1);
      auto* w = reinterpret_cast<wchar_t*>(H(c.dest & ~1u));
      for (uint32_t i = 0; i < length; ++i) w[i] = wchar_t('a' + i % 26);
      w[length] = 0;
    }
    row("strlen", length, calls, [](const Call& c) { return uint32_t(std::strlen(reinterpret_cast<const char*>(H(c.source)))); });
    row("wcschr (not found)", length, calls, [](const Call& c) {
      return uint32_t(reinterpret_cast<uintptr_t>(std::wcschr(reinterpret_cast<const wchar_t*>(H(c.dest & ~1u)), L'!')));
    });
    row("wcsstr (not found)", length, calls, [](const Call& c) {
      return uint32_t(reinterpret_cast<uintptr_t>(std::wcsstr(reinterpret_cast<const wchar_t*>(H(c.dest & ~1u)), L"a!")));
    });
  }
  row("acos", 1, scalars, [](const Call& c) { return uint32_t(std::acos(double(c.source) / 4294967296.0) * 1000.0); });
  row("exp", 1, scalars, [](const Call& c) { return uint32_t(std::exp(double(c.source) / 107374182.4 - 20.0) * 1000.0); });
}

int main(int argc, char** argv) {
  if (argc < 2 || !MapGuest(argv[1])) {
    std::printf("usage: xdk_crt_limit_bench <image.bin of %s> [repeats] [check | math [name] | host | <part of a name>]\n",
                ANY360_CRT_REF_TITLE);
    return 2;
  }
  const uint32_t repeats = std::clamp<uint32_t>(argc > 2 ? uint32_t(std::atoi(argv[2])) : 7, 1, kMaxRepeats);
  std::printf("xdk_crt_limit_bench: %s's recompiled functions against the natives, fastest of %u runs\n",
              ANY360_CRT_REF_TITLE, repeats);
  StartWatchdog();
  const bool math_only = argc > 3 && std::string(argv[3]) == "math";
  if (argc > 3 && std::string(argv[3]) == "check") {
    for (const Case& c : Cases()) {
      const CaseClock clock("check " + c.name);
      for (uint32_t size : c.sizes) Check(c, c.calls(size), size);
    }
    for (const MathCase& m : MathCases()) {
      const CaseClock clock(std::string("check ") + m.name + ", " + m.path);
      CheckMath(m);
    }
    for (const MathCase& m : MathEdges()) {
      const CaseClock clock(std::string("check ") + m.name + ", " + m.path);
      CheckMath(m);
    }
#ifdef ANY360_CRT_REF_POW
    {
      const CaseClock clock("check pow entered with flush set");
      CheckPowFlush("pow", ANY360_CRT_REF_POW, PowSpecials());
      CheckPowFlush("pow", ANY360_CRT_REF_POW, PowPaths());
      Fresh().fpscr.csr = _mm_getcsr();
    }
#endif
    std::printf("compared: %d different, %d declined as documented\n", g_failures, g_declined);
    return g_failures ? 1 : 0;
  }
  const std::string only = argc > 3 && !math_only ? argv[3] : "";
  if (!only.empty()) {
    if (only == "host") {
      const CaseClock clock("host C library");
      MeasureHostParsers(repeats);
    } else {
      for (const Case& c : Cases())
        if (c.name.find(only) != std::string::npos) Measure(c, repeats);
    }
    xdk_bench::PrintAllocated("xdk_crt_limit_bench");
    std::printf("compared: %d different, %d declined as documented\n", g_failures, g_declined);
    return g_failures ? 1 : 0;
  }
  if (!math_only) {
    for (const Case& c : Cases()) Measure(c, repeats);
    const CaseClock clock("host C library");
    MeasureHostParsers(repeats);
  }
  if (!MathCases().empty()) {
    Latency latency;
    {
      const CaseClock clock("operation latencies");
      latency = MeasureLatency();
    }
    MeasureMath(latency, math_only && argc > 4 ? argv[4] : "");
  }
  xdk_bench::PrintAllocated("xdk_crt_limit_bench");
  std::printf("compared: %d different, %d declined as documented\n", g_failures, g_declined);
  return g_failures ? 1 : 0;
}
