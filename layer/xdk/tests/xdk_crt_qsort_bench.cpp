// The C runtime's qsort: the title's own function against the native, nanoseconds a sort, the fastest of the runs, the
// two alternating on the same arrays. Both call the comparator through the PowerPC ABI (two 32-bit keys loaded and
// compared); the title's code finds it in a table of functions at each call, as its bctrl does, the native once a sort.
// "comparator alone": the same number of calls with nothing around them, what no version of the function can save.
// Run: xdk_crt_qsort_bench [title] [runs]
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/xdk/crt_sort.h"
#include "any360/xdk/ppc_model.h"

namespace {
using Ctx = any360::xdk::ppc_model::Ctx;
using Guest = void (*)(Ctx&, const any360::xdk::Memory&);
constexpr uint32_t kCode = 0x82000000, kCodeSize = 0x1000, kCompare = 0x82000400;
Guest g_functions[kCodeSize / 4];

inline void Dispatch(Ctx& ctx, const any360::xdk::Memory& memory, uint32_t target) {
  Guest const function = target - kCode < kCodeSize ? g_functions[(target - kCode) / 4] : nullptr;
  if (!function) std::abort();
  function(ctx, memory);
}
}  // namespace
#define ANY360_CPU_CALL_INDIRECT(ctx, base, target) ::Dispatch(ctx, base, target)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) std::abort()

#include "xdk_crt_qsort_models.h"

namespace {

constexpr uint32_t kArena = 4u << 20, kStack = kArena - 4096, kArray = 65536;
uint64_t g_calls = 0;

__attribute__((noinline)) void CompareWords(Ctx& __restrict ctx, const any360::xdk::Memory& memory) {
  ++g_calls;
  uint32_t a, b;
  std::memcpy(&a, memory.Host(ctx.r3.u32), 4);
  std::memcpy(&b, memory.Host(ctx.r4.u32), 4);
  ctx.r11.u64 = __builtin_bswap32(a), ctx.r10.u64 = __builtin_bswap32(b);
  ctx.r3.s64 = ctx.r11.s32 < ctx.r10.s32 ? -1 : ctx.r11.s32 > ctx.r10.s32;
}

__attribute__((noinline)) void Native(Ctx& __restrict ctx, const any360::xdk::Memory& memory) {
  const uint32_t array = ctx.r3.u32, count = ctx.r4.u32, width = ctx.r5.u32, compare = ctx.r6.u32;
  if (!any360::xdk::CrtQsortAccepts(array, count, width, compare)) std::abort();
  const uint64_t r1 = ctx.r1.u64;
  ctx.r1.u64 = ctx.r1.u32 - any360::xdk::kCrtQsortFrame;
  Guest const function = g_functions[(compare - kCode) / 4];
  any360::xdk::CrtQsort(memory, array, count, width, [&](uint32_t a, uint32_t b) {
    ctx.r3.u64 = a, ctx.r4.u64 = b, ctx.ctr.u64 = compare;
    function(ctx, memory);
    return ctx.r3.s32;
  });
  ctx.r1.u64 = r1;
}

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "tdu";
  const int runs = argc > 2 ? std::max(1, std::atoi(argv[2])) : 15;
  const TitleModel* model = kTitleModels;
  while (model->title && std::strcmp(title, model->title)) ++model;
  if (!model->title) {
    std::printf("xdk_crt_qsort_bench: no function of %s here\n", title);
    return 77;
  }
  g_functions[(kCompare - kCode) / 4] = CompareWords;
  std::vector<uint8_t> arena(kArena);
  const any360::xdk::Memory memory{arena.data(), 0};
  std::printf("xdk_crt_qsort_bench: %s %08X, %d runs\n", model->title, model->address, runs);
  std::printf("  %5s x %4s bytes %-8s | %10s | %12s %12s %6s | %12s %7s | %s\n", "count", "", "", "calls", "title ns",
              "native ns", "x", "comparator", "bound x", "allocated");
  static Ctx ctx;
  for (const uint32_t width : {4u, 8u, 16u, 32u, 64u}) {
    for (const uint32_t count : {8u, 32u, 128u, 1024u}) {
      for (const bool sorted : {false, true}) {
        const uint32_t size = count * width, sorts = std::max(1u, 20'000u / count);
        std::mt19937 rng(count * width);
        constexpr uint32_t kInputs = 32;
        std::vector<uint8_t> inputs(size_t(size) * kInputs);
        for (uint8_t& b : inputs) b = uint8_t(rng());
        for (uint32_t n = 0; n < kInputs && sorted; ++n) {
          for (uint32_t i = 0; i < count; ++i) {
            const uint32_t key = __builtin_bswap32(i);
            std::memcpy(&inputs[size_t(n) * size + i * width], &key, 4);
          }
        }
        const auto time = [&](Guest sort) {
          double ns = 0;
          for (uint32_t s = 0; s < sorts; ++s) {
            std::memcpy(memory.Host(kArray), &inputs[size_t(s % kInputs) * size], size);
            ctx.r1.u64 = kStack, ctx.r3.u64 = kArray, ctx.r4.u64 = count, ctx.r5.u64 = width, ctx.r6.u64 = kCompare;
            const auto start = std::chrono::steady_clock::now();
            sort(ctx, memory);
            ns += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
          }
          return ns / sorts;
        };
        Guest volatile sides[2] = {model->run, Native};
        double best[2] = {1e30, 1e30}, alone = 1e30;
        uint64_t calls = 0, bytes = 0;
        for (int r = 0; r < runs; ++r) {
          best[0] = std::min(best[0], time(sides[0]));
          const auto before = any360::sys::ThreadAllocations();
          g_calls = 0;
          best[1] = std::min(best[1], time(sides[1]));
          calls = g_calls / sorts;
          bytes += (any360::sys::ThreadAllocations() - before).bytes;
          Guest volatile compare = CompareWords;
          Guest const function = compare;
          const auto start = std::chrono::steady_clock::now();
          for (uint64_t c = 0; c < calls * sorts; ++c) {
            ctx.r3.u64 = kArray + uint32_t(c % count) * width, ctx.r4.u64 = kArray;
            function(ctx, memory);
          }
          alone = std::min(alone, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / sorts);
        }
        std::printf("  %5u x %4u bytes %-8s | %10llu | %12.1f %12.1f %6.2f | %12.1f %7.2f | %llu bytes\n", count, width,
                    sorted ? "sorted" : "random", (unsigned long long)calls, best[0], best[1], best[0] / best[1], alone,
                    best[0] / alone, (unsigned long long)bytes);
      }
    }
  }
  return 0;
}
