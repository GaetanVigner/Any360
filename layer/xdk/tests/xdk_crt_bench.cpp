// Benchmark of the C runtime replacements (any360/xdk/crt.h): nanoseconds a call for
//   model    the reference model (crt_reference.h): the function's work one byte at a time, the slowest sane way;
//   first    the replacement as first written (the host's memmove / memset behind the same checks), kept here as
//            the fixed point later versions are measured against;
//   now      the library as it is.
// Size by size first (every call of a case the same size: the branches of a version all predicted), then the
// titles' mixes: for each title measured in game with any360_xdk_bench, calls whose sizes follow, in random order,
// the sizes that title really passes. The functions are every title's, so a change to crt.h is judged on all the
// mixes (kTitles): it is an improvement when `now` gets faster on them, none getting slower, with xdk_crt_tests
// still passing. docs/NATIVE_FUNCTIONS.md is the rule. A title measured adds its mix here.
//
//   xdk_crt_bench [repeats]     (the fastest of `repeats` runs of each case, default 9)
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

#include "any360/xdk/crt.h"
#include "any360/xdk/crt_reference.h"
#include "xdk_bench.h"
#include "xdk_crt_mixes.h"

namespace {

using namespace xdk_bench;

using any360::xdk::Memory;
namespace xdk = any360::xdk;

// The replacements as first written (timing only: the register's high half is not saved here).
NOINLINE bool FirstMemcpy(const Memory& m, uint32_t dest, uint32_t source, uint32_t size, uint32_t stack_pointer) {
  if (!xdk::IsPlainForwardCopy(dest, source, size) || !xdk::IsPlainMemory(dest, size) || !xdk::IsPlainMemory(source, size)) {
    return false;
  }
  const uint64_t saved = xdk::detail::ByteSwap64(dest);
  std::memcpy(m.Host(stack_pointer - 8), &saved, sizeof(saved));
  std::memmove(m.Host(dest), m.Host(source), size);
  return true;
}
NOINLINE bool FirstMemset(const Memory& m, uint32_t dest, uint32_t value, uint32_t size) {
  if (!xdk::IsPlainMemory(dest, size)) return false;
  std::memset(m.Host(dest), int(value & 0xFF), size);
  return true;
}

NOINLINE bool NowMemcpy(const Memory& m, uint32_t dest, uint32_t source, uint32_t size, uint32_t stack_pointer) {
  return xdk::CrtMemcpy(m, dest, source, size, stack_pointer);
}
NOINLINE bool NowMemset(const Memory& m, uint32_t dest, uint32_t value, uint32_t size) {
  return xdk::CrtMemset(m, dest, value, size);
}
NOINLINE bool FirstMemmove(const Memory& m, uint32_t dest, uint32_t source, uint32_t size, uint32_t stack_pointer) {
  if (dest == source) return true;
  if (int32_t(dest) < int32_t(source)) return FirstMemcpy(m, dest, source, size, stack_pointer);
  if (!xdk::IsPlainMemory(dest, size) || !xdk::IsPlainMemory(source, size)) return false;
  std::memmove(m.Host(dest), m.Host(source), size);
  return true;
}
NOINLINE bool NowMemmove(const Memory& m, uint32_t dest, uint32_t source, uint32_t size, uint32_t stack_pointer) {
  return xdk::CrtMemmove(m, dest, source, size, stack_pointer);
}

}  // namespace

int main(int argc, char** argv) {
  const uint32_t repeats = argc > 1 ? uint32_t(std::atoi(argv[1])) : 9;
  std::vector<uint8_t> arena(kArena, 1);
  Memory m;
  m.base = arena.data();

  const auto copy_model = [&](const Call& c) {
    xdk::reference::Memcpy(m, c.dest, c.source, c.size, kStack);
    return 1u;
  };
  const auto copy_first = [&](const Call& c) { return uint32_t(FirstMemcpy(m, c.dest, c.source, c.size, kStack)); };
  const auto copy_now = [&](const Call& c) { return uint32_t(NowMemcpy(m, c.dest, c.source, c.size, kStack)); };
  const auto set_model = [&](const Call& c) {
    xdk::reference::Memset(m, c.dest, c.size, c.size);
    return 1u;
  };
  const auto set_first = [&](const Call& c) { return uint32_t(FirstMemset(m, c.dest, c.size, c.size)); };
  const auto set_now = [&](const Call& c) { return uint32_t(NowMemset(m, c.dest, c.size, c.size)); };

  std::printf("xdk_crt_bench: ns a call (fastest of %u runs)\n", repeats);
  std::printf("%9s | %9s %9s %9s %7s | %9s %9s %9s %7s\n", "size", "cpy model", "cpy first", "cpy now", "gain", "set model",
              "set first", "set now", "gain");
  const uint32_t sizes[] = {0,  1,  3,   4,   7,   8,    12,   16,   24,    32,    48,     64,
                            96, 128, 192, 256, 512, 1024, 4096, 16384, 65536, 1u << 20};
  for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
    const uint32_t size = sizes[i];
    const std::vector<Call> calls = CallsOfSize(size, uint32_t(i) + 1);
    const double copy_slow = size > 65536 ? 0 : Fastest(calls, std::min(repeats, 3u), copy_model);
    const double set_slow = size > 65536 ? 0 : Fastest(calls, std::min(repeats, 3u), set_model);
    const auto [copy_a, copy_b] = FastestOfBoth(calls, repeats, copy_first, copy_now);
    const auto [set_a, set_b] = FastestOfBoth(calls, repeats, set_first, set_now);
    std::printf("%9u | %9.2f %9.2f %9.2f %6.2fx | %9.2f %9.2f %9.2f %6.2fx\n", size, copy_slow, copy_a, copy_b,
                copy_a / copy_b, set_slow, set_a, set_b, set_a / set_b);
  }

  // memmove's own side: the destination above the source it overlaps, copied from the end (its other side is
  // memcpy, above).
  std::printf("memmove, the destination 8 bytes above its source:\n%9s | %9s %9s %9s %7s\n", "size", "model", "first",
              "now", "gain");
  for (uint32_t size : {8u, 16u, 32u, 64u, 128u, 256u, 1024u, 4096u, 65536u}) {
    std::vector<Call> calls = CallsOfSize(size, 50 + size);
    for (Call& c : calls) c.source = c.dest - 8;
    const double slow = Fastest(calls, std::min(repeats, 3u), [&](const Call& c) {
      xdk::reference::Memmove(m, c.dest, c.source, c.size, kStack);
      return 1u;
    });
    const auto [a, b] = FastestOfBoth(
        calls, repeats, [&](const Call& c) { return uint32_t(FirstMemmove(m, c.dest, c.source, c.size, kStack)); },
        [&](const Call& c) { return uint32_t(NowMemmove(m, c.dest, c.source, c.size, kStack)); });
    std::printf("%9u | %9.2f %9.2f %9.2f %6.2fx\n", size, slow, a, b, a / b);
  }

  // The string functions, by length of the strings: the model against the function as it is (their first
  // version). No title's mix yet: any360_xdk_bench gives it once they have run in game.
  std::printf("string functions, ns a call (model -> now):\n%9s | %19s | %19s | %19s | %19s\n", "length", "wcslen", "strchr",
              "strncmp", "strncpy");
  for (uint32_t length : {4u, 16u, 64u, 256u, 2048u}) {
    std::vector<Call> calls = CallsOfSize(2 * length + 2, 70 + length);
    for (const Call& c : calls) {
      // At dest: a 16-bit string of `length` elements; at source: the same bytes, so the two compare equal.
      for (uint32_t i = 0; i < 2 * length; ++i) arena[c.dest + i] = arena[c.source + i] = uint8_t(1 + (i * 7 + c.dest) % 250);
      arena[c.dest + 2 * length] = arena[c.dest + 2 * length + 1] = 0;
      arena[c.source + 2 * length] = arena[c.source + 2 * length + 1] = 0;
    }
    const uint32_t scratch = kStack - (1u << 20);
    const auto pair = [&](auto&& model, auto&& now) {
      const double slow = Fastest(calls, std::min(repeats, 3u), model), fast = Fastest(calls, repeats, now);
      std::printf(" %8.2f -> %7.2f |", slow, fast);
    };
    std::printf("%9u |", length);
    pair([&](const Call& c) { return uint32_t(xdk::reference::Wcslen(m, c.dest)); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtWcslen(m, c.dest, r3); return uint32_t(r3); });
    pair([&](const Call& c) { return uint32_t(xdk::reference::Strchr(m, c.dest, 0)); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtStrchr(m, c.dest, 0, r3); return uint32_t(r3); });
    pair([&](const Call& c) { return uint32_t(xdk::reference::Strncmp(m, c.dest, c.source, 2 * length)); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtStrncmp(m, c.dest, c.source, 2 * length, r3); return uint32_t(r3); });
    pair([&](const Call& c) { xdk::reference::Strncpy(m, scratch + (c.dest & 0xFFFF), c.source, 2 * length + 16); return 1u; },
         [&](const Call& c) { return uint32_t(xdk::CrtStrncpy(m, scratch + (c.dest & 0xFFFF), c.source, 2 * length + 16)); });
    std::printf("\n");
  }
  // The string functions bound after those, the same way (tolower, toupper and mbtowc take no time that a length
  // changes).
  std::printf("more string functions, ns a call (model -> now):\n%9s | %19s | %19s | %19s | %19s | %19s | %19s | %19s | %19s | %19s\n",
              "length", "strrchr", "strlen", "strcmp", "wcscmp", "wcscpy", "wcsncpy", "strncat", "_stricmp", "strstr");
  for (uint32_t length : {4u, 16u, 64u, 256u, 2048u}) {
    std::vector<Call> calls = CallsOfSize(2 * length + 2, 90 + length);
    for (const Call& c : calls) {
      for (uint32_t i = 0; i < 2 * length; ++i) arena[c.dest + i] = arena[c.source + i] = uint8_t(1 + (i * 7 + c.dest) % 250);
      arena[c.dest + 2 * length] = arena[c.dest + 2 * length + 1] = 0;
      arena[c.source + 2 * length] = arena[c.source + 2 * length + 1] = 0;
    }
    const uint32_t scratch = kStack - (1u << 20);
    const auto pair = [&](auto&& model, auto&& now) {
      const double slow = Fastest(calls, std::min(repeats, 3u), model), fast = Fastest(calls, repeats, now);
      std::printf(" %8.2f -> %7.2f |", slow, fast);
    };
    std::printf("%9u |", length);
    pair([&](const Call& c) { return uint32_t(xdk::reference::Strrchr(m, c.dest, 0xFB)); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtStrrchr(m, c.dest, 0xFB, r3); return uint32_t(r3); });
    pair([&](const Call& c) { return uint32_t(xdk::reference::Strlen(m, c.dest)); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtStrlen(m, c.dest, r3); return uint32_t(r3); });
    pair([&](const Call& c) { return uint32_t(xdk::reference::Strcmp(m, c.dest, c.source)); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtStrcmp(m, c.dest, c.source, r3); return uint32_t(r3); });
    pair([&](const Call& c) { return uint32_t(xdk::reference::Wcscmp(m, c.dest, c.source)); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtWcscmp(m, c.dest, c.source, r3); return uint32_t(r3); });
    pair([&](const Call& c) { xdk::reference::Wcscpy(m, scratch + (c.dest & 0xFFFE), c.source); return 1u; },
         [&](const Call& c) { return uint32_t(xdk::CrtWcscpy(m, scratch + (c.dest & 0xFFFE), c.source)); });
    pair([&](const Call& c) { xdk::reference::Wcsncpy(m, scratch + (c.dest & 0xFFFE), c.source, length + 8); return 1u; },
         [&](const Call& c) { return uint32_t(xdk::CrtWcsncpy(m, scratch + (c.dest & 0xFFFE), c.source, length + 8)); });
    pair([&](const Call& c) { arena[scratch + (c.dest & 0xFFFF)] = 0; xdk::reference::Strncat(m, scratch + (c.dest & 0xFFFF), c.source, 2 * length); return 1u; },
         [&](const Call& c) { arena[scratch + (c.dest & 0xFFFF)] = 0; return uint32_t(xdk::CrtStrncat(m, scratch + (c.dest & 0xFFFF), c.source, 2 * length)); });
    // _stricmp of two equal strings (the whole length compared); strstr of two bytes that are not in the string
    // (every place tried).
    pair([&](const Call& c) { return uint32_t(xdk::reference::Stricmp(m, c.dest, c.source)); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtStricmp(m, c.dest, c.source, r3); return uint32_t(r3); });
    arena[scratch] = 1, arena[scratch + 1] = 0xFE, arena[scratch + 2] = 0;
    pair([&](const Call& c) { return uint32_t(xdk::reference::Strstr(m, c.dest, scratch)); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtStrstr(m, c.dest, scratch, r3); return uint32_t(r3); });
    std::printf("\n");
  }

  // The helpers on a double's bits take the same time whatever the double: one line.
  {
    std::vector<Call> calls = CallsOfSize(64, 977);
    const auto pair = [&](const char* name, auto&& model, auto&& now) {
      const double slow = Fastest(calls, std::min(repeats, 3u), model), fast = Fastest(calls, repeats, now);
      std::printf(" %s %.2f -> %.2f |", name, slow, fast);
    };
    std::printf("the helpers on a double's bits, ns a call (model -> now):\n");
    const auto bits = [](const Call& c) { return 0x3FF0000000000000ull + uint64_t(c.dest) * 0x9E3779B97F4A7C15ull; };
    pair("_finite", [&](const Call& c) { return uint32_t(xdk::reference::Finite(m, kStack - 64, bits(c))); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtFinite(m, kStack - 64, bits(c), r3); return uint32_t(r3); });
    pair("_isnan", [&](const Call& c) { return uint32_t(xdk::reference::Isnan(m, kStack - 64, bits(c))); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtIsnan(m, kStack - 64, bits(c), r3); return uint32_t(r3); });
    pair("_sptype", [&](const Call& c) { return uint32_t(xdk::reference::Sptype(m, kStack - 64, bits(c))); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtSptype(m, kStack - 64, bits(c), r3); return uint32_t(r3); });
    pair("_get_exp", [&](const Call& c) { return uint32_t(xdk::reference::GetExp(m, kStack - 64, bits(c))); },
         [&](const Call& c) { uint64_t r3 = 0; xdk::CrtGetExp(m, kStack - 64, bits(c), r3); return uint32_t(r3); });
    pair("_set_exp", [&](const Call& c) { return uint32_t(xdk::reference::SetExp(m, kStack - 64, bits(c), c.size)); },
         [&](const Call& c) { uint64_t out = 0; xdk::CrtSetExp(m, kStack - 64, bits(c), c.size, out); return uint32_t(out); });
    pair("_add_exp", [&](const Call& c) { return uint32_t(xdk::reference::AddExp(m, kStack - 64, bits(c), c.size)); },
         [&](const Call& c) { uint64_t out = 0; xdk::CrtAddExp(m, kStack - 64, bits(c), c.size, out); return uint32_t(out); });
    std::printf("\n");
  }

  // Each title's mix, three different draws of it; then all of them together (what a change is judged on).
  std::printf("the titles' mixes, sizes in random order (ns a call):\n");
  double all[2][3] = {};
  for (const Title& title : kTitles) {
    double sum[2][3] = {};
    for (uint32_t draw = 0; draw < 3; ++draw) {
      const std::vector<Call> copies = CallsOfMix(title, false, 16384, 100 + draw);
      const std::vector<Call> fills = CallsOfMix(title, true, 16384, 200 + draw);
      const double copy_slow = Fastest(copies, 2, copy_model), set_slow = Fastest(fills, 2, set_model);
      const auto [copy_a, copy_b] = FastestOfBoth(copies, repeats, copy_first, copy_now);
      const auto [set_a, set_b] = FastestOfBoth(fills, repeats, set_first, set_now);
      sum[0][0] += copy_slow / 3, sum[0][1] += copy_a / 3, sum[0][2] += copy_b / 3;
      sum[1][0] += set_slow / 3, sum[1][1] += set_a / 3, sum[1][2] += set_b / 3;
    }
    for (int f = 0; f < 2; ++f) {
      std::printf("  %-22s %s: model %.2f, first %.2f, now %.2f (%.2fx the first, %.1fx the model)\n", title.name,
                  f ? "memset" : "memcpy", sum[f][0], sum[f][1], sum[f][2], sum[f][1] / sum[f][2], sum[f][0] / sum[f][2]);
      for (int v = 0; v < 3; ++v) all[f][v] += sum[f][v];
    }
  }
  const size_t titles = sizeof(kTitles) / sizeof(kTitles[0]);
  for (int f = 0; f < 2; ++f) {
    std::printf("  all %zu title%s measured,  %s: first %.2f, now %.2f (%.2fx the first)\n", titles, titles == 1 ? "" : "s",
                f ? "memset" : "memcpy", all[f][1] / double(titles), all[f][2] / double(titles), all[f][1] / all[f][2]);
  }
  xdk_bench::PrintAllocated("xdk_crt_bench");
  return int(g_sink & 0);
}
