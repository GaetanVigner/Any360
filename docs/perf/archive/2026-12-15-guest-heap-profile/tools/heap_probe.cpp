// Scratch probe (not for landing): counts and times a title's heap entry points, one line per entry per second.
// Output file: environment variable ANY360_HEAP_PROBE.
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>

#include "any360/host/xdk_natives.h"

namespace {
using any360::host::rexglue::GuestFunction;

constexpr int kKinds = 16;
struct Stats {
  const char* name = nullptr;
  std::atomic<uint64_t> calls{0}, ns{0}, overlaps{0}, slow{0}, bytes{0};
  std::atomic<uint64_t> size_class[33] = {};
  std::atomic<uint64_t> ns_class[24] = {};
  std::atomic<int> in_flight{0};
  std::atomic<uint32_t> threads[32] = {};
  std::atomic<uint32_t> heaps[8] = {};
  std::atomic<uint64_t> heap_calls[8] = {};
  std::atomic<uint64_t> total_calls{0};
};
Stats g_stats[kKinds];
std::atomic<int64_t> g_next_dump{0};
std::mutex g_dump_mutex;
FILE* g_file = nullptr;
int64_t g_start = 0;

int64_t Now() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

int Log2(uint64_t v) { return v ? 64 - __builtin_clzll(v) : 0; }

void Remember(std::atomic<uint32_t>* set, int n, uint32_t value) {
  for (int i = 0; i < n; ++i) {
    uint32_t cur = set[i].load(std::memory_order_relaxed);
    if (cur == value) return;
    if (cur == 0 && set[i].compare_exchange_strong(cur, value)) return;
    if (cur == value) return;
  }
}

void Dump(int64_t now) {
  std::lock_guard<std::mutex> lock(g_dump_mutex);
  if (!g_file) {
    const char* path = std::getenv("ANY360_HEAP_PROBE");
    if (!path) return;
    g_file = std::fopen(path, "w");
    if (!g_file) return;
    std::fprintf(g_file, "t_s\tentry\tcalls\tns\toverlaps\tslow_gt20us\tbytes\tsize_log2_hist\tns_log2_hist\tthreads\theaps\n");
  }
  const double t = (now - g_start) / 1e9;
  for (Stats& s : g_stats) {
    if (!s.name) continue;
    const uint64_t calls = s.calls.exchange(0);
    if (!calls) continue;
    std::fprintf(g_file, "%.1f\t%s\t%llu\t%llu\t%llu\t%llu\t%llu\t", t, s.name, (unsigned long long)calls,
                 (unsigned long long)s.ns.exchange(0), (unsigned long long)s.overlaps.exchange(0),
                 (unsigned long long)s.slow.exchange(0), (unsigned long long)s.bytes.exchange(0));
    for (int i = 0; i < 33; ++i) {
      const uint64_t v = s.size_class[i].exchange(0);
      if (v) std::fprintf(g_file, "%d:%llu,", i, (unsigned long long)v);
    }
    std::fprintf(g_file, "\t");
    for (int i = 0; i < 24; ++i) {
      const uint64_t v = s.ns_class[i].exchange(0);
      if (v) std::fprintf(g_file, "%d:%llu,", i, (unsigned long long)v);
    }
    std::fprintf(g_file, "\t");
    for (auto& th : s.threads)
      if (uint32_t v = th.load()) std::fprintf(g_file, "%u,", v);
    std::fprintf(g_file, "\t");
    for (int i = 0; i < 8; ++i)
      if (uint32_t v = s.heaps[i].load()) std::fprintf(g_file, "%08X:%llu,", v, (unsigned long long)s.heap_calls[i].load());
    std::fprintf(g_file, "\n");
  }
  std::fflush(g_file);
}

// size_reg: 3..6 (the register holding the size), 0 none. heap_reg: register holding the heap handle, 0 none.
void Probe(int kind, const char* name, int size_reg, int heap_reg, PPCContext& ctx, uint8_t* base, GuestFunction original) {
  Stats& s = g_stats[kind];
  if (!s.name) s.name = name;
  const uint64_t regs[7] = {0, 0, 0, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32};
  const uint64_t size = size_reg ? regs[size_reg] : 0;
  if (s.in_flight.fetch_add(1, std::memory_order_relaxed) > 0) s.overlaps.fetch_add(1, std::memory_order_relaxed);
  const int64_t t0 = Now();
  original(ctx, base);
  const int64_t t1 = Now();
  s.in_flight.fetch_sub(1, std::memory_order_relaxed);
  const uint64_t ns = uint64_t(t1 - t0);
  s.calls.fetch_add(1, std::memory_order_relaxed);
  s.ns.fetch_add(ns, std::memory_order_relaxed);
  if (ns > 20000) s.slow.fetch_add(1, std::memory_order_relaxed);
  s.ns_class[Log2(ns) < 24 ? Log2(ns) : 23].fetch_add(1, std::memory_order_relaxed);
  if (size_reg) {
    s.bytes.fetch_add(size, std::memory_order_relaxed);
    s.size_class[Log2(size) < 33 ? Log2(size) : 32].fetch_add(1, std::memory_order_relaxed);
  }
  Remember(s.threads, 32, GetCurrentThreadId());
  if (heap_reg) {
    const uint32_t heap = uint32_t(regs[heap_reg]);
    for (int i = 0; i < 8; ++i) {
      uint32_t cur = s.heaps[i].load(std::memory_order_relaxed);
      if (cur == 0 && s.heaps[i].compare_exchange_strong(cur, heap)) cur = heap;
      if (cur == heap) {
        s.heap_calls[i].fetch_add(1, std::memory_order_relaxed);
        break;
      }
    }
  }
  int64_t next = g_next_dump.load(std::memory_order_relaxed);
  if (next == 0) {
    if (g_next_dump.compare_exchange_strong(next, t1 + 1000000000)) g_start = t1;
  } else if (t1 >= next && g_next_dump.compare_exchange_strong(next, next + 1000000000)) {
    Dump(t1);
  }
}

}  // namespace

#ifndef HEAP_PROBE
#define HEAP_PROBE(address, kind, name, size_reg, heap_reg)                                         \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                      \
    Probe(kind, name, size_reg, heap_reg, ctx, base, &__imp__sub_##address);                      \
  }
#endif

#include HEAP_PROBE_TABLE
