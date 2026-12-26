// The C runtime's qsort (any360/xdk/crt_sort.h) against the title's own function (tools/xdk_title_models.py, from its
// generated code): every call of the comparator compared with the title's, one by one (both arguments, the bytes of the
// array at that moment), then the array and the bytes around it. The title's calls are checked for the r1, the back
// chain and the ctr the binding gives the comparator. The control takes equal elements in another order and must be
// caught.
// Run: xdk_crt_qsort_tests <title>   (77: the title has none here)
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "any360/xdk/crt_sort.h"
#include "any360/xdk/ppc_model.h"

namespace {
void Comparator(any360::xdk::ppc_model::Ctx& ctx, const any360::xdk::Memory& memory, uint32_t target);
}  // namespace
#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) ::Comparator(ctx, base, target)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) std::abort()

#include "xdk_crt_qsort_models.h"
#include "xdk_test.h"

using namespace xdk_test;

namespace {

constexpr uint32_t kCompare = 0x82001234;

enum class Order { kSigned, kDescending, kDifference, kFewKeys, kEqual, kBytes, kInconsistent, kCount };

struct Sort {
  uint32_t array, count, width;
  Order order;
  bool hashed;
};
struct Seen {
  uint32_t a, b;
  uint64_t bytes;
  bool operator==(const Seen&) const = default;
};

Sort g_sort;
std::vector<Seen> g_seen;
uint32_t g_wrong_frames = 0;

uint64_t Hash(const uint8_t* p, size_t size) {
  uint64_t h = 0xCBF29CE484222325ull;
  for (; size >= 8; p += 8, size -= 8) {
    uint64_t v;
    std::memcpy(&v, p, 8);
    h = (h ^ v) * 0x9E3779B97F4A7C15ull, h ^= h >> 29;
  }
  for (; size; ++p, --size) h = (h ^ *p) * 0x100000001B3ull;
  return h;
}

// The first bytes of an element, as many as it has up to 4, big-endian.
uint32_t Key(const uint8_t* p, uint32_t width) {
  uint32_t key = 0;
  for (uint32_t i = 0; i < std::min(width, 4u); ++i) key = key << 8 | p[i];
  return key;
}

int32_t Compared(const any360::xdk::Memory& memory, uint32_t a, uint32_t b) {
  const uint32_t width = g_sort.width;
  const uint8_t* const x = memory.Host(a);
  const uint8_t* const y = memory.Host(b);
  const uint32_t p = Key(x, width), q = Key(y, width);
  switch (g_sort.order) {
    case Order::kSigned: return int32_t(p) < int32_t(q) ? -1 : int32_t(p) > int32_t(q);
    case Order::kDescending: return p < q ? 1 : p > q ? -1 : 0;
    case Order::kDifference: return int32_t(p - q);
    case Order::kFewKeys: return int32_t(p & 3) - int32_t(q & 3);
    case Order::kEqual: return 0;
    case Order::kBytes: return std::memcmp(x, y, width) < 0 ? int32_t(0x80000000) : std::memcmp(x, y, width) ? 0x7FFFFFFF : 0;
    default: return int32_t((p * 0x9E3779B1u ^ q * 0x85EBCA6Bu) >> 7) % 3 - 1;
  }
}

int32_t Record(const any360::xdk::Memory& memory, uint32_t a, uint32_t b) {
  g_seen.push_back({a, b, g_sort.hashed ? Hash(memory.Host(g_sort.array), size_t(g_sort.count) * g_sort.width) : 0});
  return Compared(memory, a, b);
}

void Comparator(any360::xdk::ppc_model::Ctx& ctx, const any360::xdk::Memory& memory, uint32_t target) {
  uint32_t back;
  std::memcpy(&back, memory.Host(ctx.r1.u32), 4);
  if (target != kCompare || ctx.ctr.u32 != kCompare || ctx.r1.u32 != kStack - any360::xdk::kCrtQsortFrame ||
      __builtin_bswap32(back) != kStack) {
    ++g_wrong_frames;
  }
  const int32_t result = Record(memory, ctx.r3.u32, ctx.r4.u32);
  // What a comparator may leave in the registers it does not keep.
  ctx.r0.u64 = ctx.r5.u64 = ctx.r6.u64 = ctx.r7.u64 = ctx.r8.u64 = ctx.r9.u64 = ctx.r10.u64 = ctx.r11.u64 = ctx.r12.u64 =
      0xDEADBEEFDEADBEEFull;
  ctx.r4.u64 = 0x123456789ull;
  ctx.r3.u64 = 0xA5A5A5A500000000ull | uint32_t(result);
}

// The array's elements before the sort.
void Fill(Pair& memory, const Sort& sort, uint32_t shape, std::mt19937& rng) {
  const uint32_t keys = 1 + rng() % (2 * sort.count + 1);
  for (uint32_t i = 0; i < sort.count; ++i) {
    uint32_t key = 0;
    switch (shape) {
      case 0: key = rng(); break;
      case 1: key = i; break;
      case 2: key = sort.count - i; break;
      case 3: key = rng() % keys; break;
      case 4: key = std::min(i, sort.count - i); break;
      default: key = rng() % 16 ? i : rng() % sort.count; break;
    }
    uint8_t* const at = memory.a.Host(sort.array + i * sort.width);
    for (uint32_t b = 0; b < sort.width; ++b) at[b] = uint8_t(rng());
    if (sort.width >= 4) {
      key = __builtin_bswap32(key);
      std::memcpy(at, &key, 4);
    } else if (shape) {
      for (uint32_t b = 0; b < sort.width; ++b) at[b] = uint8_t(key >> 8 * (sort.width - 1 - b));
    }
  }
  std::memcpy(memory.b.Host(sort.array), memory.a.Host(sort.array), size_t(sort.count) * sort.width);
}

struct Totals {
  uint32_t sorts = 0, order = 0, bytes = 0, caught = 0, controls = 0;
  uint64_t calls = 0;
};

Totals Compare(const TitleModel& model) {
  Pair memory(7);
  std::mt19937 rng(1);
  Totals t;
  static constexpr uint32_t kWidths[] = {1, 2, 3, 4, 5, 7, 8, 12, 15, 16, 20, 24, 31, 32, 40, 48, 64, 100, 260};
  for (uint32_t i = 0; i < 6000; ++i) {
    Sort& sort = g_sort;
    sort.width = kWidths[rng() % 19];
    sort.count = i % 50 == 0 ? 200 + rng() % 1800 : i % 3 == 0 ? rng() % 12 : rng() % 130;
    sort.array = 4096 + rng() % 4096;
    if (rng() % 4) sort.array &= ~15u;
    sort.order = Order(rng() % uint32_t(Order::kCount));
    sort.hashed = sort.count < 200;
    Fill(memory, sort, rng() % 6, rng);
    const uint32_t size = sort.count * sort.width;
    const std::vector<uint8_t> given(memory.a.Host(sort.array), memory.a.Host(sort.array) + size);

    any360::xdk::ppc_model::Ctx ctx;
    ctx.r1.u64 = kStack;
    ctx.r3.u64 = sort.array, ctx.r4.u64 = sort.count, ctx.r5.u64 = sort.width, ctx.r6.u64 = kCompare;
    g_seen.clear();
    model.run(ctx, memory.b);
    const std::vector<Seen> title = g_seen;
    CHECK(ctx.r1.u32 == kStack);

    g_seen.clear();
    CHECK(any360::xdk::CrtQsortAccepts(sort.array, sort.count, sort.width, kCompare));
    any360::xdk::CrtQsort(memory.a, sort.array, sort.count, sort.width,
                          [&](uint32_t a, uint32_t b) { return Record(memory.a, a, b); });
    ++t.sorts, t.calls += title.size();
    t.order += g_seen != title;
    const uint32_t from = sort.array - 512, whole = size + 1024;
    if (std::memcmp(memory.a.Host(from), memory.b.Host(from), whole)) {
      ++t.bytes;
      std::memcpy(memory.a.Host(from), memory.b.Host(from), whole);
    }

    // An equal pair taken as the greater first.
    if (sort.count > 8 && sort.order == Order::kFewKeys) {
      std::memcpy(memory.a.Host(sort.array), given.data(), size);
      g_seen.clear();
      any360::xdk::CrtQsort(memory.a, sort.array, sort.count, sort.width, [&](uint32_t a, uint32_t b) {
        const int32_t result = Record(memory.a, a, b);
        return result ? result : 1;
      });
      ++t.controls;
      t.caught += g_seen != title;
      std::memcpy(memory.a.Host(sort.array), memory.b.Host(sort.array), size);
    }
  }
  return t;
}

void Declines() {
  using any360::xdk::CrtQsortAccepts;
  CHECK(!CrtQsortAccepts(0, 5, 4, kCompare));
  CHECK(!CrtQsortAccepts(0x40000000, 5, 0, kCompare));
  CHECK(!CrtQsortAccepts(0x40000000, 5, 4, 0));
  CHECK(!CrtQsortAccepts(0x40000000, 0x40000000, 4, kCompare));
  CHECK(!CrtQsortAccepts(0x7EFFFFF0, 5, 4, kCompare));
  CHECK(!CrtQsortAccepts(0xDFFFFFF0, 5, 4, kCompare));
  CHECK(!CrtQsortAccepts(0xFFFFFFE0, 7, 4, kCompare));
  CHECK(CrtQsortAccepts(0x40000000, 0, 4, kCompare));
  CHECK(CrtQsortAccepts(0xE0000000, 1000, 4, kCompare));
}

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "";
  uint32_t found = 0;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if (*title && std::strcmp(title, m->title)) continue;
    ++found;
    g_wrong_frames = 0;
    const Totals t = Compare(*m);
    std::printf("%s %s %08X: %u sorts, %llu comparator calls; %u with other calls, %u with other bytes, %u calls with "
                "another frame; control: %u of %u caught\n",
                m->title, m->module, m->address, t.sorts, (unsigned long long)t.calls, t.order, t.bytes, g_wrong_frames,
                t.caught, t.controls);
    CHECK(t.order == 0 && t.bytes == 0 && g_wrong_frames == 0);
    CHECK(t.controls > 100 && t.caught * 10 > t.controls * 9);
  }
  if (!found) {
    std::printf("xdk_crt_qsort_tests: no function of %s here\n", title);
    return 77;
  }
  Declines();
  return Finish("xdk_crt_qsort_tests");
}
