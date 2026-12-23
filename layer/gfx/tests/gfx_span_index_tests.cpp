// The texture cache's index of spans (any360/gfx/span_index.h) against the walk over every texture it replaces, on a
// model of the cache's map (std::map by a 5-word key to a heap-allocated texture, as TextureCache::textures_):
// - Random: inserts, moves (rebasing, the same span again), removals, evictions (30-90% of the items removed in a row)
//   and queries in random order (at most 4,000 items), the items' spans and
//   the queries anywhere in 32 bits, empty, reversed, touching each other's edges, at 0 and 0xFFFFFFFF, query ends past
//   4 GB (CachedOver's 64-bit bounds): the same items found, once each; the most recently used compressed texture
//   (CompressedOver) the same one, ties included; whether any overlaps (CachedOver) the same.
// - Ranges: several ranges merged as MemoryChanged merges them, looked up one at a time, against the one pass that
//   finds each texture's first range ending after its start, for well-formed ranges (empty ones included).
// - Allocations: none a query; none a change once the index has grown to the item count.
// - Bench (--bench): ns a call for 100, 1,000 and 10,000 textures, walk against index: one page changed (a CPU write),
//   a 720p resolve's range, a range no texture covers (CachedOver's miss), and 4 / 64 page ranges at once.
// Run: gfx_span_index_tests [--bench]
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <random>
#include <vector>

#include "any360/gfx/span_index.h"

namespace {

std::atomic<uint64_t> g_allocations{0};

}  // namespace

void* operator new(size_t size) {
  g_allocations.fetch_add(1, std::memory_order_relaxed);
  if (void* p = std::malloc(size ? size : 1)) return p;
  throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {

int g_failures = 0;
uint64_t g_checks = 0;
#define CHECK(condition)                                                                                  \
  do {                                                                                                    \
    ++g_checks;                                                                                           \
    if (!(condition) && ++g_failures <= 20) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)

using Key = std::array<uint32_t, 5>;

// The cache's texture as far as the walks see it, about its size.
struct Item {
  uint32_t begin = 0, end = 0;
  uint32_t slot = UINT32_MAX;
  const Key* key = nullptr;
  uint64_t used = 0;
  uint64_t validated = 1;
  uint32_t id = 0;
  uint8_t rest[200] = {};
};
using Index = any360::gfx::SpanIndex<Item, &Item::slot>;
using Map = std::map<Key, std::unique_ptr<Item>>;

bool Compressed(const Key& key) {
  const uint32_t f = key[1] & 0x3F;
  return f == 4 || (f >= 18 && f <= 20) || f == 49 || (f >= 51 && f <= 53) || (f >= 58 && f <= 60);
}

// The walks as TextureCache had them.
void WalkFind(const Map& map, uint64_t begin, uint64_t end, std::vector<uint32_t>& out) {
  out.clear();
  for (const auto& [key, t] : map) {
    if (t && t->begin < end && begin < t->end) out.push_back(t->id);
  }
}
bool WalkCompressed(const Map& map, uint64_t epoch, uint32_t begin, uint32_t end, uint32_t& base, uint64_t& age) {
  bool found = false;
  for (const auto& [key, t] : map) {
    if (Compressed(key) && t && t->begin < end && begin < t->end && (!found || epoch - t->used < age)) {
      base = key[1] & 0xFFFFF000, age = epoch - t->used;
      found = true;
    }
  }
  return found;
}
bool IndexCompressed(const Index& index, uint64_t epoch, uint32_t begin, uint32_t end, uint32_t& base, uint64_t& age) {
  const Key* found = nullptr;
  index.Visit(begin, end, [&](Item* t) {
    const uint64_t t_age = epoch - t->used;
    if (Compressed(*t->key) && (!found || t_age < age || (t_age == age && *t->key < *found))) {
      base = (*t->key)[1] & 0xFFFFF000, age = t_age;
      found = t->key;
    }
    return false;
  });
  return found != nullptr;
}

void Merge(std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  std::sort(ranges.begin(), ranges.end());
  size_t merged = 0;
  for (size_t i = 1; i < ranges.size(); ++i) {
    if (ranges[i].first <= ranges[merged].second) {
      ranges[merged].second = std::max(ranges[merged].second, ranges[i].second);
    } else {
      ranges[++merged] = ranges[i];
    }
  }
  ranges.resize(merged + 1);
}
void WalkRanges(const Map& map, const std::vector<std::pair<uint32_t, uint32_t>>& ranges, std::vector<uint32_t>& out) {
  out.clear();
  for (const auto& [key, t] : map) {
    if (!t) continue;
    const auto it = std::upper_bound(ranges.begin(), ranges.end(), t->begin,
                                     [](uint32_t at, const std::pair<uint32_t, uint32_t>& r) { return at < r.second; });
    if (it != ranges.end() && it->first < t->end) out.push_back(t->id);
  }
}

struct Model {
  Map map;
  Index index;
  std::vector<Item*> live;
  uint32_t next_id = 0;

  void Set(Item* item, uint32_t begin, uint32_t end) {
    item->begin = begin, item->end = end;
    index.Set(item, begin, end);
  }
  Item* Insert(const Key& key, uint32_t begin, uint32_t end) {
    const auto entry = map.try_emplace(key).first;
    if (entry->second) return nullptr;
    entry->second = std::make_unique<Item>();
    Item* item = entry->second.get();
    item->id = next_id++;
    item->key = &entry->first;
    live.push_back(item);
    Set(item, begin, end);
    return item;
  }
  void Remove(size_t i) {
    Item* item = live[i];
    index.Remove(item);
    live[i] = live.back();
    live.pop_back();
    const Key key = *item->key;
    map.erase(key);
  }
};

void IndexFind(const Index& index, uint64_t begin, uint64_t end, std::vector<uint32_t>& out) {
  out.clear();
  index.Visit(begin, end, [&](Item* t) { return out.push_back(t->id), false; });
}

uint32_t Edge(std::mt19937_64& rng, const Model& m) {
  // Values that sit on items' edges, the ends of 32 bits, or anywhere.
  switch (rng() % 6) {
    case 0: return 0;
    case 1: return 0xFFFFFFFFu;
    case 2:
    case 3:
      if (!m.live.empty()) {
        const Item* item = m.live[rng() % m.live.size()];
        const uint32_t v = (rng() & 1) ? item->begin : item->end;
        return v + uint32_t(int32_t(rng() % 3) - 1);
      }
      [[fallthrough]];
    default: return uint32_t(rng());
  }
}

void Span(std::mt19937_64& rng, const Model& m, uint32_t& begin, uint32_t& end) {
  switch (rng() % 8) {
    case 0:  // anywhere, either order
      begin = Edge(rng, m), end = Edge(rng, m);
      break;
    case 1:  // empty
      begin = end = Edge(rng, m);
      break;
    case 2:  // never set (the cache's default)
      begin = end = 0;
      break;
    default: {  // a texture: a page-aligned base in 64 MB, 256 B to 1 MB
      begin = uint32_t(rng() % (64u << 20)) & ~0xFFFu;
      const uint64_t e = uint64_t(begin) + (256u << (rng() % 13));
      end = uint32_t(std::min<uint64_t>(e, 0xFFFFFFFFu));
    }
  }
}

void Random() {
  std::mt19937_64 rng(0xC3C3);
  Model m;
  std::vector<uint32_t> walk, index;
  uint64_t queries = 0, found = 0, picks = 0, ties = 0, bursts = 0, burst_removed = 0;
  for (int op = 0; op < 160000; ++op) {
    if (op % 8000 == 7999) {
      // An eviction: 30-90% of the items removed in a row (holes, then a merge once they are half the sorted part).
      const size_t remove = m.live.size() * (30 + rng() % 61) / 100;
      for (size_t i = 0; i < remove; ++i) m.Remove(rng() % m.live.size());
      ++bursts, burst_removed += remove;
    }
    const uint32_t kind = uint32_t(rng() % 100);
    if (m.live.size() < 8 || (kind < 25 && m.live.size() < 4000)) {
      uint32_t b, e;
      Span(rng, m, b, e);
      const Key key = {uint32_t(rng() % 4096), (uint32_t(rng() % 64) & 0x3F) | (uint32_t(rng()) & 0xFFFFF000u),
                       uint32_t(rng() % 8), 0, 0};
      if (Item* item = m.Insert(key, b, e)) item->used = rng() % 4;
    } else if (kind < 25) {
      m.Remove(rng() % m.live.size());  // full: an insert becomes a removal
    } else if (kind < 45) {
      Item* item = m.live[rng() % m.live.size()];
      uint32_t b = item->begin, e = item->end;
      if (rng() % 4) Span(rng, m, b, e);
      m.Set(item, b, e);
    } else if (kind < 58 && m.live.size() > 16) {
      m.Remove(rng() % m.live.size());
    } else {
      uint64_t b = Edge(rng, m), e = Edge(rng, m);
      if (rng() % 10 == 0) e += uint64_t(1 + rng() % 3) << 32;  // CachedOver's 64-bit end
      if (rng() % 10 == 0) e = b;
      WalkFind(m.map, b, e, walk);
      IndexFind(m.index, b, e, index);
      std::sort(walk.begin(), walk.end());
      std::sort(index.begin(), index.end());
      CHECK(walk == index);
      CHECK(m.index.Any(b, e) == !walk.empty());
      ++queries, found += walk.size();
      uint32_t base_w = 0, base_i = 0;
      uint64_t age_w = 0, age_i = 0;
      const uint64_t epoch = 3;
      const bool fw = WalkCompressed(m.map, epoch, uint32_t(b), uint32_t(e), base_w, age_w);
      const bool fi = IndexCompressed(m.index, epoch, uint32_t(b), uint32_t(e), base_i, age_i);
      CHECK(fw == fi && (!fw || (base_w == base_i && age_w == age_i)));
      if (fw) {
        ++picks;
        uint32_t same = 0;
        for (const auto& [key, t] : m.map) same += Compressed(key) && t->begin < uint32_t(e) && uint32_t(b) < t->end && epoch - t->used == age_w;
        ties += same > 1;
      }
    }
    CHECK(m.index.size() == m.live.size());
  }
  std::printf("gfx_span_index_tests: random: %llu queries (%llu items found), %llu most-recent picks (%llu among ties), "
              "%llu evictions of %llu items, %zu items left\n",
              (unsigned long long)queries, (unsigned long long)found, (unsigned long long)picks, (unsigned long long)ties,
              (unsigned long long)bursts, (unsigned long long)burst_removed, m.live.size());
  // Everything removed: nothing found.
  while (!m.live.empty()) m.Remove(m.live.size() - 1);
  CHECK(m.index.size() == 0 && !m.index.Any(0, ~0ull));
}

void Ranges() {
  std::mt19937_64 rng(0x5A5A);
  Model m;
  for (int i = 0; i < 3000; ++i) {
    uint32_t b, e;
    Span(rng, m, b, e);
    m.Insert({uint32_t(i), 0, 0, 0, 0}, b, e);
  }
  std::vector<uint32_t> walk, index, one;
  std::vector<std::pair<uint32_t, uint32_t>> ranges;
  uint64_t calls = 0, found = 0;
  for (int call = 0; call < 3000; ++call) {
    ranges.clear();
    const size_t count = 1 + rng() % 64;
    for (size_t r = 0; r < count; ++r) {
      uint32_t b = Edge(rng, m), e = Edge(rng, m);
      if (rng() % 3 == 0) b = uint32_t(rng() % (64u << 20)) & ~0xFFFu, e = b + 4096 * uint32_t(rng() % 3);  // pages, empty ones
      if (b > e) std::swap(b, e);  // well-formed (MemoryChanged walks when one is reversed)
      ranges.emplace_back(b, e);
    }
    Merge(ranges);
    WalkRanges(m.map, ranges, walk);
    index.clear();
    for (const auto& [b, e] : ranges) {
      IndexFind(m.index, b, e, one);
      index.insert(index.end(), one.begin(), one.end());
    }
    std::sort(walk.begin(), walk.end());
    std::sort(index.begin(), index.end());
    index.erase(std::unique(index.begin(), index.end()), index.end());
    CHECK(walk == index);
    ++calls, found += walk.size();
  }
  std::printf("gfx_span_index_tests: ranges: %llu calls of 1-64 ranges, %llu items found, same as the one pass\n",
              (unsigned long long)calls, (unsigned long long)found);
}

void Allocations() {
  std::mt19937_64 rng(0xA110);
  Model m;
  for (int i = 0; i < 5000; ++i) {
    uint32_t b, e;
    Span(rng, m, b, e);
    m.Insert({uint32_t(i), 0, 0, 0, 0}, b, e);
  }
  // Moves until the index's arrays have grown as far as they go for 5,000 items.
  for (int round = 0; round < 2; ++round) {
    for (Item* item : m.live) {
      uint32_t b, e;
      Span(rng, m, b, e);
      m.Set(item, b, e);
    }
  }
  uint64_t hits = 0;
  const uint64_t before = g_allocations.load();
  for (int q = 0; q < 20000; ++q) {
    const uint32_t b = uint32_t(rng() % (64u << 20));
    m.index.Visit(b, b + 4096, [&](Item* t) { return t->validated = 0, ++hits, false; });
    hits += m.index.Any(b, uint64_t(b) + (1ull << 33));
  }
  const uint64_t queries = g_allocations.load() - before;
  const uint64_t before_moves = g_allocations.load();
  for (int round = 0; round < 3; ++round) {
    for (Item* item : m.live) {
      uint32_t b, e;
      Span(rng, m, b, e);
      m.Set(item, b, e);
    }
  }
  const size_t n = m.live.size();
  for (size_t i = 0; i < 2000; ++i) m.index.Remove(m.live[i]);
  for (size_t i = 0; i < 2000; ++i) m.Set(m.live[i], m.live[i]->begin, m.live[i]->end ^ 1);
  const uint64_t moves = g_allocations.load() - before_moves;
  std::printf("gfx_span_index_tests: allocations: %llu over 40,000 queries (%llu hits), %llu over %zu moves and 2,000 "
              "removals put back\n",
              (unsigned long long)queries, (unsigned long long)hits, (unsigned long long)moves, 3 * n + 2000);
  CHECK(queries == 0);
  CHECK(moves == 0);
}

// The bench: textures as a title's cache holds them, over 512 MB of guest memory.
struct BenchSet {
  Model m;
  explicit BenchSet(size_t n) {
    std::mt19937_64 rng(0xBE0C + n);
    for (size_t i = 0; i < n; ++i) {
      const uint32_t base = uint32_t(rng() % (512u << 20)) & ~0xFFFu;
      uint64_t end = uint64_t(base) + (4096u << (rng() % 11));  // 4 KB to 4 MB
      if (rng() % 50 == 0) end = uint64_t(base) + (1u << 20) + (rng() % (64u << 20));  // mips far from the base
      m.Insert({uint32_t(i) * 0x1000u, uint32_t(rng()), uint32_t(rng()), 0, 0}, base,
               uint32_t(std::min<uint64_t>(end, 512u << 20)));
    }
  }
};

template <typename F>
double NsPerCall(F&& f, uint32_t calls) {
  double best = 1e300;
  for (int rep = 0; rep < 7; ++rep) {
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < calls; ++i) f(i);
    const double ns = double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
    best = std::min(best, ns / calls);
  }
  return best;
}

void Bench() {
  std::printf("gfx_span_index_tests: bench (ns a call, best of 7; CPU only)\n");
  std::printf("%-8s %-28s %12s %12s %9s %8s\n", "textures", "case", "walk", "index", "speed", "allocs");
  for (const size_t n : {size_t(100), size_t(1000), size_t(10000)}) {
    BenchSet set(n);
    Model& m = set.m;
    std::mt19937_64 rng(42);
    std::vector<uint32_t> pages(4096);
    for (uint32_t& p : pages) p = uint32_t(rng() % (512u << 20)) & ~0xFFFu;
    const uint32_t calls = uint32_t(std::max<size_t>(200, 2000000 / n));
    uint64_t sink = 0;
    auto mark_walk = [&](uint32_t b, uint32_t e) {
      bool changed = false;
      for (auto& [key, t] : m.map) {
        if (t && t->begin < e && b < t->end) t->validated = 0, changed = true;
      }
      sink += changed;
    };
    auto mark_index = [&](uint32_t b, uint32_t e) {
      bool changed = false;
      m.index.Visit(b, e, [&](Item* t) { return t->validated = 0, changed = true, false; });
      sink += changed;
    };
    auto row = [&](const char* name, double walk, double index, uint64_t allocs) {
      std::printf("%-8zu %-28s %12.1f %12.1f %8.1fx %8llu\n", n, name, walk, index, walk / index, (unsigned long long)allocs);
    };
    {
      const double w = NsPerCall([&](uint32_t i) { const uint32_t p = pages[i & 4095]; mark_walk(p, p + 4096); }, calls);
      const uint64_t a = g_allocations.load();
      const double x = NsPerCall([&](uint32_t i) { const uint32_t p = pages[i & 4095]; mark_index(p, p + 4096); }, calls * 10);
      row("MemoryChanged one page", w, x, g_allocations.load() - a);
    }
    {
      const uint32_t bytes = 1280 * 720 * 4;
      const double w = NsPerCall([&](uint32_t i) { const uint32_t p = pages[i & 4095]; mark_walk(p, p + bytes); }, calls);
      const uint64_t a = g_allocations.load();
      const double x = NsPerCall([&](uint32_t i) { const uint32_t p = pages[i & 4095]; mark_index(p, p + bytes); }, calls * 10);
      row("MemoryChanged 720p resolve", w, x, g_allocations.load() - a);
    }
    {
      const uint64_t b = 0xFFFFFFF0u, e = 0xFFFFFFFFu;  // past every texture: the walk visits them all
      const double w = NsPerCall([&](uint32_t) {
        bool any = false;
        for (const auto& [key, t] : m.map) {
          if (t && t->begin < e && b < t->end) { any = true; break; }
        }
        sink += any;
      }, calls);
      const uint64_t a = g_allocations.load();
      const double x = NsPerCall([&](uint32_t) { sink += m.index.Any(b, e); }, calls * 10);
      row("CachedOver, none there", w, x, g_allocations.load() - a);
    }
    for (const size_t count : {size_t(4), size_t(64)}) {
      std::vector<std::vector<std::pair<uint32_t, uint32_t>>> sets(64);
      for (auto& s : sets) {
        for (size_t r = 0; r < count; ++r) {
          const uint32_t p = pages[rng() & 4095];
          s.emplace_back(p, p + 4096);
        }
        Merge(s);
      }
      const double w = NsPerCall([&](uint32_t i) {
        const auto& ranges = sets[i & 63];
        bool changed = false;
        for (auto& [key, t] : m.map) {
          if (!t) continue;
          const auto it = std::upper_bound(ranges.begin(), ranges.end(), t->begin,
                                           [](uint32_t at, const std::pair<uint32_t, uint32_t>& r) { return at < r.second; });
          if (it != ranges.end() && it->first < t->end) t->validated = 0, changed = true;
        }
        sink += changed;
      }, calls);
      const uint64_t a = g_allocations.load();
      const double x = NsPerCall([&](uint32_t i) {
        for (const auto& [b, e] : sets[i & 63]) mark_index(b, e);
      }, calls * 2);
      char name[64];
      std::snprintf(name, sizeof(name), "MemoryChanged %zu pages", count);
      row(name, w, x, g_allocations.load() - a);
    }
    {
      // Changes: a texture moved to another span and back (rebasing), and one removed and put back.
      const uint64_t a = g_allocations.load();
      const double x = NsPerCall([&](uint32_t i) {
        Item* item = m.live[i % m.live.size()];
        const uint32_t b = item->begin, e = item->end;
        m.index.Set(item, b + 4096, e + 4096);
        m.index.Set(item, b, e);
        m.index.Remove(item);
        m.index.Set(item, b, e);
      }, calls * 10);
      std::printf("%-8zu %-28s %12s %12.1f %9s %8llu\n", n, "4 changes (move, remove, add)", "-", x, "",
                  (unsigned long long)(g_allocations.load() - a));
    }
    if (sink == 0x123456789) std::printf(" ");
  }
}

}  // namespace

int main(int argc, char** argv) {
  const bool bench = argc > 1 && std::strcmp(argv[1], "--bench") == 0;
  Random();
  Ranges();
  Allocations();
  if (bench) Bench();
  std::printf("gfx_span_index_tests: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
