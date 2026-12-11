// The benchmark of indirect-call dispatch (`bctrl` / `bctr` through ctr): the recompilation's dispatch
// (REX_CALL_INDIRECT_FUNC, which Any360's binding expands to in a title: a range check, a load from the function table
// at IMAGE_BASE + IMAGE_SIZE, 8 bytes a 4-byte code slot, a null check, the call) beside:
// - an inline cache at the call site: the last guest target and its host function, called directly when the target
//   matches, the recompiled dispatch otherwise (one site here, so with N > 1 targets it misses as a polymorphic site);
// - a compact table: the same slots at 4 bytes (the host function's 32-bit offset from an anchor function), the same
//   range and null checks, half the table's bytes;
// - a load from the same table and the call, without the two checks;
// - a call through a host pointer already in a register (no table);
// - a direct call (the target known at translation time).
// Each runs on empty callees, over a rotation of N distinct targets spread over the title's code range in a random
// order (N = 1: the branch predictor knows the target; larger N: it does not, and the table's slots leave the caches),
// then the same with the target read the way the titles' sites read it: a big-endian vtable pointer from a guest object,
// then the slot from the vtable. Prints ns and core cycles a call (cycles from a dependent-multiply chain measured on
// the same core), allocations and bytes a call.
//
//   cpu_dispatch_bench [calls a run] [title: crackdown | mirrorsedge]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"

namespace {

struct Ctx {
  uint64_t r3 = 0;
  uint64_t lr = 0;
  uint32_t last_indirect_target = 0;
};
using PPCFunc = void(Ctx&, uint8_t*);

struct Layout {
  const char* title;
  uint64_t image_base, image_size, code_base, code_size, thunk_reserve;
};
constexpr Layout kLayouts[] = {
    {"crackdown", 0x82000000ull, 0x1670000ull, 0x82130000ull, 0xA485F4ull, 0x10000ull},
    {"mirrorsedge", 0x82000000ull, 0x1170000ull, 0x82230000ull, 0xC96BCCull, 0x10000ull},
};

Layout g_layout;

template <int I>
__attribute__((noinline)) void Callee(Ctx& ctx, uint8_t*) {
  ctx.r3 += I;
  asm volatile("" ::: "memory");
}

constexpr int kCallees = 64;
template <int... I>
struct Table {
  static constexpr PPCFunc* funcs[] = {&Callee<I>...};
};
template <int N, int... I>
struct Make : Make<N - 1, N - 1, I...> {};
template <int... I>
struct Make<0, I...> {
  using type = Table<I...>;
};
using Callees = Make<kCallees>::type;

__attribute__((noinline)) PPCFunc* ResolveIndirectFunction(uint32_t) {
  std::fprintf(stderr, "cpu_dispatch_bench: a target without a slot\n");
  std::abort();
}

// REX_CALL_INDIRECT_FUNC as the recompiler's template writes it (resources/templates/codegen/_indirect_call.inja), on
// this layout's constants.
#define BENCH_LOOKUP_FUNC(x, y)                                                                                       \
  (*(PPCFunc**)(x + g_layout.image_base + g_layout.image_size + (uint64_t(uint32_t(y) - g_layout.code_base) * 2)))
#define BENCH_CALL_INDIRECT_FUNC(x)                                                                                   \
  do {                                                                                                                \
    uint32_t rex_indirect_target_ = (uint32_t)(x);                                                                    \
    PPCFunc* rex_indirect_func_;                                                                                      \
    if ((uint32_t)(rex_indirect_target_ - uint32_t(g_layout.code_base)) <                                             \
        uint32_t(g_layout.code_size + g_layout.thunk_reserve)) [[likely]] {                                           \
      rex_indirect_func_ = BENCH_LOOKUP_FUNC(base, rex_indirect_target_);                                             \
    } else {                                                                                                          \
      rex_indirect_func_ = nullptr;                                                                                   \
    }                                                                                                                 \
    if (!rex_indirect_func_) [[unlikely]] {                                                                           \
      ctx.last_indirect_target = rex_indirect_target_;                                                                \
      rex_indirect_func_ = ResolveIndirectFunction(rex_indirect_target_);                                             \
    }                                                                                                                 \
    rex_indirect_func_(ctx, base);                                                                                    \
  } while (0)

enum class Kind { kRecompiled, kCompact, kInlineCache, kTableOnly, kPointer, kDirect };
const char* Name(Kind k) {
  switch (k) {
    case Kind::kRecompiled: return "recompiled dispatch (= Any360's binding)";
    case Kind::kCompact: return "compact table: 4-byte offset, same checks";
    case Kind::kInlineCache: return "inline cache at the site, then dispatch";
    case Kind::kTableOnly: return "table load + call, no checks";
    case Kind::kPointer: return "host pointer call (no table)";
    case Kind::kDirect: return "direct call (target known)";
  }
  return "";
}

uint32_t Swap(uint32_t v) { return __builtin_bswap32(v); }

struct Setup {
  std::vector<uint8_t> table;    // the function table: 2 * (code size + thunk reserve) bytes
  std::vector<uint8_t> guest;    // objects and vtables, big-endian, as guest memory
  uint8_t* base = nullptr;       // the guest base the macros add addresses to
  std::vector<uint32_t> targets; // the rotation of guest targets
  std::vector<PPCFunc*> hosts;   // the same targets' host functions
  std::vector<uint32_t> objects; // a guest object a call, its vtable's slot 0 = that call's target
  std::vector<int32_t> compact;  // the same slots at 4 bytes: the host function's offset from Anchor, 0 = none
  uint8_t* compact_base = nullptr; // the guest base when the compact table sits where the runtime puts it
};

constexpr uint32_t kGuestBase = 0x40000000;

// The title's real function entries (one hex address a line), when given: targets are drawn from them instead of
// uniform slots, so table lines and pages are shared as in the title.
std::vector<uint32_t> g_entries;

__attribute__((noinline)) void Anchor(Ctx&, uint8_t*) {}

Setup Prepare(int distinct, size_t calls, uint32_t seed) {
  Setup s;
  const uint64_t span = g_layout.code_size + g_layout.thunk_reserve;
  s.table.assign(size_t(span * 2), 0);
  s.base = s.table.data() - (g_layout.image_base + g_layout.image_size);
  s.compact.assign(size_t(span / 4), 0);
  s.compact_base = (uint8_t*)s.compact.data() - (g_layout.image_base + g_layout.image_size);
  std::mt19937 rng(seed);
  std::vector<uint32_t> distinct_targets;
  std::uniform_int_distribution<uint32_t> slot(0, uint32_t(g_layout.code_size / 4) - 1);
  size_t next_entry = 0;
  while (int(distinct_targets.size()) < distinct) {
    const uint32_t t = g_entries.empty() ? uint32_t(g_layout.code_base) + slot(rng) * 4 : g_entries[next_entry++];
    PPCFunc** entry = (PPCFunc**)(s.base + g_layout.image_base + g_layout.image_size + uint64_t(t - g_layout.code_base) * 2);
    if (*entry) continue;
    *entry = Callees::funcs[distinct_targets.size() % kCallees];
    s.compact[(t - g_layout.code_base) / 4] = int32_t(intptr_t(*entry) - intptr_t(&Anchor));
    distinct_targets.push_back(t);
  }
  // Objects: one per distinct target, each with its own vtable, spread over a guest window.
  const size_t object_bytes = 64, vtable_bytes = 64;
  s.guest.assign(size_t(distinct) * (object_bytes + vtable_bytes) + 64, 0);
  std::vector<uint32_t> object_of(distinct);
  for (int i = 0; i < distinct; ++i) {
    const uint32_t object = kGuestBase + uint32_t(i * (object_bytes + vtable_bytes));
    const uint32_t vtable = object + uint32_t(object_bytes);
    uint32_t w = Swap(vtable);
    std::memcpy(&s.guest[object - kGuestBase], &w, 4);
    w = Swap(distinct_targets[i]);
    std::memcpy(&s.guest[vtable - kGuestBase], &w, 4);
    object_of[i] = object;
  }
  std::uniform_int_distribution<int> pick(0, distinct - 1);
  s.targets.resize(calls);
  s.hosts.resize(calls);
  s.objects.resize(calls);
  for (size_t i = 0; i < calls; ++i) {
    const int k = distinct == 1 ? 0 : pick(rng);
    s.targets[i] = distinct_targets[k];
    s.hosts[i] = Callees::funcs[k % kCallees];
    s.objects[i] = object_of[k];
  }
  return s;
}

struct Result {
  double ns = 0, allocations = 0, bytes = 0;
  uint64_t check = 0;
};

template <Kind K, bool Vtable>
__attribute__((noinline)) Result Run(Setup& s, int repeats) {
  Ctx ctx;
  uint8_t* base = K == Kind::kCompact ? s.compact_base : s.base;
  const uint8_t* guest = s.guest.data();
  const size_t n = s.targets.size();
  const uint32_t* targets = s.targets.data();
  PPCFunc* const* hosts = s.hosts.data();
  const uint32_t* objects = s.objects.data();
 uint32_t cached_target = 0;
  PPCFunc* cached_func = nullptr;
  const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
  const auto start = std::chrono::steady_clock::now();
  for (int r = 0; r < repeats; ++r) {
    for (size_t i = 0; i < n; ++i) {
      uint32_t target;
      if constexpr (Vtable) {
        uint32_t vtable, slot;
        std::memcpy(&vtable, guest + (objects[i] - kGuestBase), 4);
        vtable = Swap(vtable);
        std::memcpy(&slot, guest + (vtable - kGuestBase), 4);
        target = Swap(slot);
      } else {
        target = targets[i];
      }
      asm volatile("" : "+r"(target));
      ctx.lr = 0x82000004 + i;
      if constexpr (K == Kind::kRecompiled) {
        BENCH_CALL_INDIRECT_FUNC(target);
      } else if constexpr (K == Kind::kCompact) {
        const uint32_t off = target - uint32_t(g_layout.code_base);
        int32_t rel = off < uint32_t(g_layout.code_size + g_layout.thunk_reserve)
                          ? *(const int32_t*)(base + g_layout.image_base + g_layout.image_size + off)
                          : 0;
        intptr_t anchor;
        asm("{leaq %P1(%%rip), %0|lea %0, [rip + %P1]}" : "=r"(anchor) : "i"(&Anchor), "r"(rel));
        PPCFunc* f = (PPCFunc*)(anchor + rel);
        if (!rel) [[unlikely]] f = ResolveIndirectFunction(target);
        f(ctx, base);
      } else if constexpr (K == Kind::kInlineCache) {
        if (target == cached_target) [[likely]] {
          cached_func(ctx, base);
        } else {
          BENCH_CALL_INDIRECT_FUNC(target);
          cached_target = target;
          cached_func = BENCH_LOOKUP_FUNC(base, target);
        }
      } else if constexpr (K == Kind::kTableOnly) {
        BENCH_LOOKUP_FUNC(base, target)(ctx, base);
      } else if constexpr (K == Kind::kPointer) {
        (void)target;
        hosts[i](ctx, base);
      } else {
        (void)target;
        Callee<1>(ctx, base);
      }
    }
  }
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
  const double calls = double(n) * repeats;
  return {seconds * 1e9 / calls, double(spent.count) / calls, double(spent.bytes) / calls, ctx.r3};
}

// Core cycles a nanosecond: a chain of dependent 64-bit multiplies (3 cycles each on this core family).
double CyclesPerNs() {
  volatile uint64_t seed = 3;
  uint64_t x = seed, k = seed | 1;
  const uint64_t steps = 400'000'000;
  const auto start = std::chrono::steady_clock::now();
  for (uint64_t i = 0; i < steps; ++i) {
    x *= k;
    asm volatile("" : "+r"(x));
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
  seed = x;
  return 3.0 * double(steps) / ns;
}

// Cold mode: before each timed batch, a read of a buffer larger than the last-level cache, so the batch's table
// slots, vtables and objects come from DRAM (a small-cache host's case with a table it cannot hold).
bool g_cold = false;
bool g_pairs = false;
std::vector<uint64_t> g_sweep;
volatile uint64_t g_sweep_sum = 0;
void Sweep() {
  uint64_t sum = 0;
  for (size_t i = 0; i < g_sweep.size(); i += 8) sum += g_sweep[i];
  g_sweep_sum = sum;
}

template <bool Vtable>
void Row(Setup& s, int repeats, double cpn, Kind k, Result (*run)(Setup&, int)) {
  run(s, 1);
  std::vector<double> ns;
  Result last;
  for (int i = 0; i < (g_cold ? 64 : 5); ++i) {
    if (g_cold) Sweep();
    last = run(s, g_cold ? 1 : repeats);
    ns.push_back(last.ns);
  }
  std::sort(ns.begin(), ns.end());
  std::printf("cpu_dispatch_bench:   %-42s %7.3f ns  %6.2f cycles  %.0f allocations  %.0f bytes a call\n", Name(k),
              ns[ns.size() / 2], ns[ns.size() / 2] * cpn, last.allocations, last.bytes);
}

// Cold, paired: each pair sweeps then times one batch on the 8-byte table and one on the 4-byte table, in alternating
// order, so drift from other load lands on both sides. Reports the per-pair difference (8-byte minus 4-byte).
template <bool Vtable>
void Paired(Setup& s, double cpn) {
  constexpr int kPairs = 256;
  std::vector<double> wide, narrow, diff;
  double allocations = 0, bytes = 0;
  Run<Kind::kRecompiled, Vtable>(s, 1);
  Run<Kind::kCompact, Vtable>(s, 1);
  for (int i = 0; i < kPairs; ++i) {
    double a, b;
    if (i & 1) {
      Sweep();
      const Result r = Run<Kind::kCompact, Vtable>(s, 1);
      b = r.ns;
      allocations += r.allocations;
      bytes += r.bytes;
      Sweep();
      a = Run<Kind::kRecompiled, Vtable>(s, 1).ns;
    } else {
      Sweep();
      a = Run<Kind::kRecompiled, Vtable>(s, 1).ns;
      Sweep();
      const Result r = Run<Kind::kCompact, Vtable>(s, 1);
      b = r.ns;
      allocations += r.allocations;
      bytes += r.bytes;
    }
    wide.push_back(a);
    narrow.push_back(b);
    diff.push_back(a - b);
  }
  std::sort(wide.begin(), wide.end());
  std::sort(narrow.begin(), narrow.end());
  std::sort(diff.begin(), diff.end());
  const double w = wide[kPairs / 2], n = narrow[kPairs / 2];
  std::printf("cpu_dispatch_bench:   8-byte table %7.3f ns %6.2f cycles | 4-byte table %7.3f ns %6.2f cycles | %.0f allocations  %.0f bytes a call\n",
              w, w * cpn, n, n * cpn, allocations / kPairs, bytes / kPairs);
  std::printf("cpu_dispatch_bench:   8-byte minus 4-byte, %d pairs: median %+.3f ns (%+.1f%%), quartiles %+.3f .. %+.3f ns\n",
              kPairs, diff[kPairs / 2], 100.0 * diff[kPairs / 2] / w, diff[kPairs / 4], diff[3 * kPairs / 4]);
}

}  // namespace

int main(int argc, char** argv) {
  const size_t calls = argc > 1 ? size_t(std::strtoull(argv[1], nullptr, 10)) : 1u << 16;
  const std::string title = argc > 2 ? argv[2] : "crackdown";
  g_pairs = argc > 3 && std::string(argv[3]) == "cold";
  g_cold = g_pairs || (argc > 3 && std::string(argv[3]) == "coldrows");
  if (g_cold) g_sweep.assign((size_t(192) << 20) / 8, 1);
  bool found = false;
  for (const Layout& l : kLayouts) {
    if (title == l.title) {
      g_layout = l;
      found = true;
    }
  }
  if (!found) {
    std::fprintf(stderr, "cpu_dispatch_bench: unknown title %s\n", title.c_str());
    return 2;
  }
  const double cpn = CyclesPerNs();
  std::printf("cpu_dispatch_bench: %s layout, code 0x%llX bytes, table %.1f MB; %.3f core cycles a ns\n", g_layout.title,
              (unsigned long long)g_layout.code_size,
              double((g_layout.code_size + g_layout.thunk_reserve) * 2) / 1048576.0, cpn);
  if (argc > 4) {
    FILE* f = std::fopen(argv[4], "r");
    if (!f) {
      std::fprintf(stderr, "cpu_dispatch_bench: cannot read %s\n", argv[4]);
      return 2;
    }
    unsigned a;
    while (std::fscanf(f, "%x", &a) == 1) g_entries.push_back(a);
    std::fclose(f);
    std::printf("cpu_dispatch_bench: targets = the title's %zu function entries\n", g_entries.size());
  }
  const int repeats = int(std::max<size_t>(1, (size_t(1) << 24) / calls));
  const int cold_distinct = g_entries.empty() ? 65536 : int(g_entries.size());
  const std::vector<int> counts = g_cold ? std::vector<int>{cold_distinct} : std::vector<int>{1, 16, 1024, 65536};
  if (g_pairs) std::printf("cpu_dispatch_bench: cold: a 192 MB read before each batch of %zu calls, 256 alternating pairs\n", calls);
  else if (g_cold) std::printf("cpu_dispatch_bench: cold: a 192 MB read before each batch of %zu calls, median of 64 batches\n", calls);
  for (int distinct : counts) {
    for (bool vtable : {false, true}) {
      Setup s = Prepare(distinct, calls, 1234u + uint32_t(distinct));
      std::printf("cpu_dispatch_bench: %d distinct target%s, %s\n", distinct, distinct == 1 ? "" : "s",
                  vtable ? "target read from a guest object's vtable" : "target in a register");
      if (g_pairs) {
        if (vtable) Paired<true>(s, cpn);
        else Paired<false>(s, cpn);
      } else if (vtable) {
        Row<true>(s, repeats, cpn, Kind::kRecompiled, &Run<Kind::kRecompiled, true>);
        Row<true>(s, repeats, cpn, Kind::kCompact, &Run<Kind::kCompact, true>);
        Row<true>(s, repeats, cpn, Kind::kInlineCache, &Run<Kind::kInlineCache, true>);
        Row<true>(s, repeats, cpn, Kind::kTableOnly, &Run<Kind::kTableOnly, true>);
        Row<true>(s, repeats, cpn, Kind::kPointer, &Run<Kind::kPointer, true>);
        Row<true>(s, repeats, cpn, Kind::kDirect, &Run<Kind::kDirect, true>);
      } else {
        Row<false>(s, repeats, cpn, Kind::kRecompiled, &Run<Kind::kRecompiled, false>);
        Row<false>(s, repeats, cpn, Kind::kCompact, &Run<Kind::kCompact, false>);
        Row<false>(s, repeats, cpn, Kind::kInlineCache, &Run<Kind::kInlineCache, false>);
        Row<false>(s, repeats, cpn, Kind::kTableOnly, &Run<Kind::kTableOnly, false>);
        Row<false>(s, repeats, cpn, Kind::kPointer, &Run<Kind::kPointer, false>);
        Row<false>(s, repeats, cpn, Kind::kDirect, &Run<Kind::kDirect, false>);
      }
    }
  }
  return 0;
}
