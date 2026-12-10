// The CPU write watch's spans (any360/gfx/watch_spans.h), then the watch as the hosts run it: one memory section seen
// through three views (as guest physical memory is), pages armed read-only in every view, a vectored handler that
// opens what WatchSpans says at a write fault and reports it.
// - Table: a span opens whole at its first write; exact pages open alone; a span stops at the nearest page armed
//   exactly (a resolve destination inside a texture's span is never opened unreported); the host's limits; pages
//   armed by nobody open alone and go to every consumer; arming returns the runs newly armed only.
// - Watch: every page written since it was armed is reported, through any view, from 4 threads at once, over
//   random arms of both kinds, rounds of re-arming in between (no write lost, none reported to the wrong consumer).
// - Bench (--bench): a 256 KB texture the CPU rewrites every frame, re-armed every frame (bench city's streamed
//   texture), with per-page arms (the watch before spans) and with a span; plus the floor of the mechanism: one fault
//   round trip and one VirtualProtect call (the limit proof's figures, docs/perf/archive/2026-12-10-gpu-fn-writeback).
// Run: gfx_watch_spans_tests [--bench]
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

#include "any360/gfx/watch_spans.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

using any360::gfx::WatchSpans;
constexpr uint32_t kPage = WatchSpans::kPage;

int g_failures = 0;
uint64_t g_checks = 0;
#define CHECK(condition)                                                                                  \
  do {                                                                                                    \
    ++g_checks;                                                                                           \
    if (!(condition) && ++g_failures <= 20) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)

struct Runs {
  std::vector<std::pair<uint32_t, uint32_t>> runs;
  void operator()(uint32_t b, uint32_t e) { runs.emplace_back(b, e); }
};

void Table() {
  WatchSpans w(64 * kPage);
  Runs runs;
  // A span of pages 4-12 armed: one run; armed again: nothing new.
  CHECK(w.ArmSpan(4 * kPage + 10, 12 * kPage - 3, runs) == 8);
  CHECK(runs.runs.size() == 1 && runs.runs[0] == std::make_pair(4 * kPage, 12 * kPage));
  runs.runs.clear();
  CHECK(w.ArmSpan(4 * kPage, 12 * kPage, runs) == 0 && runs.runs.empty());
  // A write to page 7 opens the whole span, and only the span consumers are told.
  WatchSpans::Opened o = w.Write(7 * kPage + 5);
  CHECK(o.watched && !o.exact && o.begin == 4 * kPage && o.end == 12 * kPage);
  for (uint32_t p = 0; p < 64; ++p) CHECK(!w.armed(p * kPage));
  // A second write in the span: not armed any more.
  CHECK(!w.Write(9 * kPage).watched);
  // Exact pages: one page each.
  w.ArmExact(20 * kPage, 24 * kPage, runs);
  o = w.Write(21 * kPage);
  CHECK(o.watched && o.exact && o.begin == 21 * kPage && o.end == 22 * kPage);
  CHECK(w.armed(20 * kPage) && !w.armed(21 * kPage) && w.armed(22 * kPage));
  // A resolve destination (exact, pages 34-35) inside a texture's span (30-40): a write at 31 opens 30-34 only, one at
  // 38 opens 36-40; the destination stays armed until written, then goes to the exact consumers.
  w.Disarm(0, 64 * kPage);
  w.ArmSpan(30 * kPage, 40 * kPage, runs);
  w.ArmExact(34 * kPage, 36 * kPage, runs);
  o = w.Write(31 * kPage);
  CHECK(o.watched && !o.exact && o.begin == 30 * kPage && o.end == 34 * kPage);
  CHECK(w.armed(34 * kPage) && w.armed(35 * kPage) && w.armed(36 * kPage));
  o = w.Write(38 * kPage);
  CHECK(o.watched && !o.exact && o.begin == 36 * kPage && o.end == 40 * kPage);
  // Armed both ways: the exact consumers are told; the span's open part (30-34) is passed over up to the next exact page.
  o = w.Write(34 * kPage);
  CHECK(o.watched && o.exact && o.begin == 30 * kPage && o.end == 35 * kPage);
  CHECK(w.armed(35 * kPage));
  // Limits: a span of 16 pages opened within [8, 12) pages only.
  w.Disarm(0, 64 * kPage);
  w.ArmSpan(0, 16 * kPage, runs);
  o = w.Write(10 * kPage, 8 * kPage, 12 * kPage);
  CHECK(o.begin == 8 * kPage && o.end == 12 * kPage);
  CHECK(w.armed(7 * kPage) && w.armed(12 * kPage) && !w.armed(8 * kPage));
  // A page armed by nobody (a foreign watch): itself, to every consumer.
  o = w.Write(50 * kPage);
  CHECK(!o.watched && o.exact && o.begin == 50 * kPage && o.end == 51 * kPage);
  // Arming over partly armed memory protects the new runs only.
  w.Disarm(0, 64 * kPage);
  w.ArmExact(2 * kPage, 3 * kPage, runs);
  w.ArmExact(5 * kPage, 6 * kPage, runs);
  runs.runs.clear();
  CHECK(w.ArmSpan(0, 8 * kPage, runs) == 6);
  CHECK(runs.runs.size() == 3 && runs.runs[0] == std::make_pair(0u, 2 * kPage) &&
        runs.runs[1] == std::make_pair(3 * kPage, 5 * kPage) && runs.runs[2] == std::make_pair(6 * kPage, 8 * kPage));
  // The last page of memory, and past it.
  w.ArmSpan(60 * kPage, 70 * kPage, runs);
  o = w.Write(63 * kPage);
  CHECK(o.end == 64 * kPage);
  CHECK(!w.Write(80 * kPage).watched);
}

#ifdef _WIN32

// Guest physical memory as the hosts map it: a section, three views, a watch over them.
struct Space {
  static constexpr uint32_t kBytes = 16u << 20;
  HANDLE section = nullptr;
  uint8_t* views[3] = {};
  WatchSpans watch{kBytes};
  std::mutex mutex;
  // What the consumers were told: a byte a page, 1 the span consumer, 2 the exact consumer.
  std::vector<std::atomic<uint8_t>> told = std::vector<std::atomic<uint8_t>>(kBytes / kPage);
  std::atomic<uint64_t> faults{0};
  void* handler = nullptr;

  bool Create() {
    section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_COMMIT, 0, kBytes, nullptr);
    if (!section) return false;
    for (uint8_t*& v : views) {
      v = static_cast<uint8_t*>(MapViewOfFile(section, FILE_MAP_ALL_ACCESS, 0, 0, kBytes));
      if (!v) return false;
    }
    return true;
  }
  ~Space() {
    for (uint8_t* v : views) {
      if (v) UnmapViewOfFile(v);
    }
    if (section) CloseHandle(section);
  }
  void Protect(uint32_t begin, uint32_t end, DWORD protection) {
    DWORD old;
    for (uint8_t* v : views) VirtualProtect(v + begin, end - begin, protection, &old);
  }
  void Arm(uint32_t begin, uint32_t end, bool span) {
    auto protect = [&](uint32_t b, uint32_t e) { Protect(b, e, PAGE_READONLY); };
    std::lock_guard lock(mutex);
    if (span) {
      watch.ArmSpan(begin, end, protect);
    } else {
      watch.ArmExact(begin, end, protect);
    }
  }
  // As GuestSpace::OnFault (bench/src/guest_space.cpp).
  bool OnWrite(uint8_t* address) {
    for (uint8_t* v : views) {
      if (address < v || address >= v + kBytes) continue;
      const uint32_t at = uint32_t(address - v);
      WatchSpans::Opened o;
      {
        std::lock_guard lock(mutex);
        o = watch.Write(at);
        if (o.watched) Protect(o.begin, o.end, PAGE_READWRITE);
      }
      if (o.watched) {
        faults.fetch_add(1, std::memory_order_relaxed);
        for (uint32_t p = o.begin; p < o.end; p += kPage) told[p / kPage].fetch_or(1);
        if (o.exact) told[at / kPage].fetch_or(2);
        return true;
      }
      MEMORY_BASIC_INFORMATION info{};
      return VirtualQuery(address, &info, sizeof(info)) && info.Protect == PAGE_READWRITE;
    }
    return false;
  }
};

Space* g_space = nullptr;

LONG CALLBACK Handler(EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD* r = info->ExceptionRecord;
  if (!g_space || r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2 || r->ExceptionInformation[0] != 1) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  return g_space->OnWrite(reinterpret_cast<uint8_t*>(r->ExceptionInformation[1])) ? EXCEPTION_CONTINUE_EXECUTION
                                                                                  : EXCEPTION_CONTINUE_SEARCH;
}

// Rounds of random arms (spans and exact runs, overlapping), then 4 threads writing random pages through random
// views. Every written page must have been told to the span consumer if a span armed it and to the exact consumer
// if an exact arm did (the model keeps what each page was armed with since its last write).
void Watch(Space& s) {
  constexpr uint32_t kPages = 1024;  // the first 4 MB
  std::mt19937 rng(7);
  std::vector<uint8_t> model(kPages);  // 1 armed by a span, 2 exactly, since the page was last written
  uint64_t written_pages = 0;
  for (int round = 0; round < 60; ++round) {
    for (int a = 0; a < 40; ++a) {
      const uint32_t first = rng() % kPages, count = 1 + rng() % (rng() % 4 == 0 ? 128 : 16);
      const uint32_t last = std::min(kPages, first + count);
      const bool span = rng() % 3 != 0;
      s.Arm(first * kPage, last * kPage, span);
      for (uint32_t p = first; p < last; ++p) model[p] |= span ? 1 : 2;
    }
    for (auto& t : s.told) t.store(0);
    std::vector<uint32_t> pages[4];
    std::vector<uint8_t> hit(kPages);
    for (auto& list : pages) {
      for (int i = 0; i < 300; ++i) {
        const uint32_t p = rng() % kPages;
        list.push_back(p);
        hit[p] = 1;
      }
    }
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
      threads.emplace_back([&s, &list = pages[t], t] {
        uint32_t i = 0;
        for (uint32_t p : list) s.views[(p + t + i++) % 3][p * kPage + (i * 64) % kPage] = uint8_t(p + i);
      });
    }
    for (std::thread& t : threads) t.join();
    for (uint32_t p = 0; p < kPages; ++p) {
      if (!hit[p]) continue;
      ++written_pages;
      const uint8_t told = s.told[p].load();
      if (model[p] & 1) CHECK(told & 1);  // its span was opened and reported
      if (model[p] & 2) CHECK(told & 2);  // the page itself went to the exact consumer
      CHECK(!s.watch.armed(p * kPage));
      model[p] = 0;
    }
    // A page told to a consumer was armed for it (nothing reported to the exact consumer it did not arm).
    for (uint32_t p = 0; p < kPages; ++p) {
      if (s.told[p].load() & 2) CHECK(hit[p]);
    }
    // Pages opened without being written (the rest of a span): their model is clear, as the consumer was told.
    for (uint32_t p = 0; p < kPages; ++p) {
      if (!s.watch.armed(p * kPage)) model[p] = 0;
    }
  }
  CHECK(written_pages > 10000);
}

double Microseconds(std::chrono::steady_clock::time_point start, int n) {
  return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / n;
}

// A 256 KB texture rewritten by the CPU every frame and armed again for the next (the texture cache arms before it
// reads), with per-page arms against a span; the floor: a fault's round trip and VirtualProtect calls.
void Bench(Space& s) {
  constexpr uint32_t kTexture = 256 << 10, kBase = 8u << 20;
  constexpr int kFrames = 2000;
  for (int repeat = 0; repeat < 3; ++repeat) {
    double us[2];
    uint64_t faults[2];
    for (int span = 0; span < 2; ++span) {
      const uint64_t before = s.faults.load();
      const auto start = std::chrono::steady_clock::now();
      for (int f = 0; f < kFrames; ++f) {
        s.Arm(kBase, kBase + kTexture, span != 0);
        for (uint32_t o = 0; o < kTexture; o += 64) std::memset(s.views[0] + kBase + o, f, 64);
      }
      us[span] = Microseconds(start, kFrames);
      faults[span] = (s.faults.load() - before) / kFrames;
    }
    // The same frame unwatched: the rewrite's own cost, which the watch adds to.
    const auto start = std::chrono::steady_clock::now();
    for (int f = 0; f < kFrames; ++f) {
      for (uint32_t o = 0; o < kTexture; o += 64) std::memset(s.views[0] + kBase + o, f, 64);
    }
    const double plain = Microseconds(start, kFrames);
    // The floor of a watch by page protection: the texture made read-only in the 3 views and writable again each
    // frame, with no fault taken (the system's own work: protection changes and the first write to each page after).
    const auto cycle_start = std::chrono::steady_clock::now();
    for (int f = 0; f < kFrames; ++f) {
      s.Protect(kBase, kBase + kTexture, PAGE_READONLY);
      s.Protect(kBase, kBase + kTexture, PAGE_READWRITE);
      for (uint32_t o = 0; o < kTexture; o += 64) std::memset(s.views[0] + kBase + o, f, 64);
    }
    const double cycle = Microseconds(cycle_start, kFrames);
    std::printf("watch: 256 KB rewritten a frame: per-page %.2f us (%llu faults), span %.2f us (%llu fault), unwatched %.2f us; "
                "watch cost %.2f -> %.2f us a frame (%.1fx); floor (protect RO + RW in 3 views, no fault) %.2f us, span "
                "%.2fx the floor\n",
                us[0], (unsigned long long)faults[0], us[1], (unsigned long long)faults[1], plain, us[0] - plain,
                us[1] - plain, (us[0] - plain) / std::max(0.01, us[1] - plain), cycle - plain,
                (us[1] - plain) / std::max(0.01, cycle - plain));
  }
  // The floor's parts.
  constexpr int kN = 20000;
  DWORD old;
  auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < kN; ++i) VirtualProtect(s.views[0] + kBase, kPage, (i & 1) ? PAGE_READWRITE : PAGE_READONLY, &old);
  const double protect_1 = Microseconds(start, kN);
  start = std::chrono::steady_clock::now();
  for (int i = 0; i < kN / 10; ++i) VirtualProtect(s.views[0] + kBase, kTexture, (i & 1) ? PAGE_READWRITE : PAGE_READONLY, &old);
  const double protect_64 = Microseconds(start, kN / 10);
  // A fault: one page, one view, opened by the handler (one exact page, a VirtualProtect a view: 3).
  start = std::chrono::steady_clock::now();
  for (int i = 0; i < kN; ++i) {
    s.Arm(kBase, kBase + kPage, false);
    s.views[0][kBase] = uint8_t(i);
  }
  const double fault_cycle = Microseconds(start, kN);
  std::printf("watch floor: VirtualProtect 1 page %.3f us, 64 pages %.3f us; arm + fault + open of one page in 3 views %.3f us "
              "(6 VirtualProtect calls: %.3f us; the exception round trip ~%.3f us)\n",
              protect_1, protect_64, fault_cycle, 6 * protect_1, fault_cycle - 6 * protect_1);
}

#endif

}  // namespace

int main(int argc, char** argv) {
  Table();
#ifdef _WIN32
  {
    Space space;
    CHECK(space.Create());
    g_space = &space;
    void* handler = AddVectoredExceptionHandler(1, &Handler);
    Watch(space);
    if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) Bench(space);
    RemoveVectoredExceptionHandler(handler);
    g_space = nullptr;
  }
#else
  (void)argc, (void)argv;
#endif
  std::printf("gfx_watch_spans_tests: %llu checks, %d failing\n", static_cast<unsigned long long>(g_checks), g_failures);
  return g_failures ? 1 : 0;
}
