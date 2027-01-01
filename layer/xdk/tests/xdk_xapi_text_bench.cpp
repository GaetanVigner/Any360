// MultiByteToWideChar: the title's own code against the native, nanoseconds a call, the median of the runs, the two in
// turn. The kernel call is empty on both sides. "least": the loads and stores no converter of the format can leave out
// (each lead byte read and looked up before the next one's place is known, each byte read, each unit stored).
// Run: xdk_xapi_text_bench [title] [runs]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "xdk_xapi_text_calls.h"

__attribute__((noinline)) void Import(Ctx& ctx, const Memory&, Call) { ctx.r3.u64 = 0; }

namespace {

constexpr uint32_t kPcr = 0x1000, kThread = 0x2000, kString = 0x10000, kWide = 0x20000, kTop = 0x38000, kEnd = 0x40000;

__attribute__((noinline)) void Least(const Memory& m, uint32_t table, uint32_t bytes) {
  uint32_t at = 0, wide = kWide;
  while (at < bytes) {
    const uint32_t extra = *m.Host(table + *m.Host(kString + at));
    uint32_t value = 0;
    for (uint32_t i = 0; i <= extra; ++i) value += *m.Host(kString + at + i);
    __asm__ volatile("" : "+r"(value));
    uint8_t* const to = m.Host(wide);
    to[0] = uint8_t(value >> 8), to[1] = uint8_t(value);
    wide += 2;
    at += extra + 1;
  }
}

template <class F>
double Time(uint32_t calls, const F& run) {
  const auto start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < calls; ++i) run();
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / calls;
}

struct Input {
  const char* name;
  uint32_t page;
  std::string text;
  uint32_t room;
};

std::string Repeat(const char* unit, size_t bytes) {
  std::string out;
  while (out.size() < bytes) out += unit;
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "fable2";
  const int runs = argc > 2 ? std::max(1, std::atoi(argv[2])) : 31;
  const Input inputs[] = {
      {"UTF-8, 16 ASCII", any360::xdk::kCodePageUtf8, Repeat("a", 16), 256},
      {"UTF-8, 256 ASCII", any360::xdk::kCodePageUtf8, Repeat("a", 256), 1024},
      {"UTF-8, 4096 ASCII", any360::xdk::kCodePageUtf8, Repeat("a", 4096), 8192},
      {"UTF-8, 258 bytes of 2", any360::xdk::kCodePageUtf8, Repeat("\xC3\xA9", 258), 1024},
      {"UTF-8, 258 bytes of 3", any360::xdk::kCodePageUtf8, Repeat("\xE2\x82\xAC", 258), 1024},
      {"UTF-8, count only, 256", any360::xdk::kCodePageUtf8, Repeat("a", 256), 0},
      {"kernel path, 64 bytes", 0, Repeat("a", 64), 256},
  };
  Memory memory;
  if (!leaf_space::Reserve(memory) || !leaf_space::Commit(memory, 0, kEnd)) return 1;
  static Ctx ctx;
  std::printf("xdk_xapi_text_bench: %s, %d runs\n", title, runs);
  int found = 0;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if (std::strcmp(title, m->title)) continue;
    ++found;
    const uint32_t table = uint32_t(m->flag);
    if (!leaf_space::Commit(memory, (table - 64) & ~0xFFFu, 0x2000)) return 1;
    PutStandardTables(memory, table);
    any360::xdk::detail::StoreBig32(memory, kPcr + 256, kThread);
    for (const Input& in : inputs) {
      std::memset(memory.Host(kString), 0, in.text.size() + 16);
      std::memcpy(memory.Host(kString), in.text.data(), in.text.size());
      const auto set = [&] {
        ctx.r1.u64 = kTop, ctx.r13.u64 = kPcr, ctx.r3.u64 = in.page, ctx.r4.u64 = 0, ctx.r5.u64 = kString;
        ctx.r6.u64 = ~0ull, ctx.r7.u64 = kWide, ctx.r8.u64 = in.room;
      };
      auto* volatile hidden = m->run;
      auto* const original = hidden;
      const uint32_t calls = uint32_t(std::max<size_t>(1000, 4'000'000 / (in.text.size() + 16)));
      std::vector<double> times[3];
      for (auto& t : times) t.reserve(runs);
      uint64_t bytes = 0, allocations = 0;
      for (int r = 0; r < runs; ++r) {
        times[0].push_back(Time(calls, [&] { set(), original(ctx, memory); }));
        const auto before = any360::sys::ThreadAllocations();
        times[1].push_back(Time(calls, [&] { set(), Native(ctx, memory, table); }));
        const auto spent = any360::sys::ThreadAllocations() - before;
        bytes += spent.bytes, allocations += spent.count;
        if (in.page && in.room) times[2].push_back(Time(calls, [&] { Least(memory, table, uint32_t(in.text.size()) + 1); }));
      }
      for (auto& t : times) std::sort(t.begin(), t.end());
      const double title_ns = times[0][runs / 2], native_ns = times[1][runs / 2];
      const double least = times[2].empty() ? 0 : times[2][runs / 2];
      std::printf("  MultiByteToWideChar (%s, %s) | %.1f | %.1f %llu %llu | %.2fx\n", m->title, in.name, title_ns,
                  native_ns, (unsigned long long)bytes, (unsigned long long)allocations, title_ns / native_ns);
      if (least) std::printf("    %s: least %.1f\n", in.name, least);
    }
  }
  return found ? 0 : 77;
}
