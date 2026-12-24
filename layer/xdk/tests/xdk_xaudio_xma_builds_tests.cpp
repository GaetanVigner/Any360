// End to end, one build a binary: XAudio's submit of its XMA contexts as a title's own code does it (its recompiled
// statements made into a model by tools/ppc_model.py at build time, run through the PowerPC ABI) against the native
// (any360/xdk/xaudio_xma.h) with the build's stack slots (XDK_XMA_STACK), on random lists: counts from 0 to 40, the copy
// flag set or not, entries and contexts anywhere (aligned or not), indexes over the 16 bits. Every byte of the memory
// (the stack below r1 included), r3 and the XMA register writes (addresses, values and order) compared; the calls the
// native declines (contexts over the list or the entries, more entries than it takes) write nothing.
//
//   xdk_xaudio_xma_builds_tests_<title>_<address> [bench [runs]]
// With `bench`: a list of 16 entries with the copy flag timed on the native and on the title's code
// (xdk_xaudio_builds_bench.h), the register writes kept in a reused log on both sides, the flags set again before
// each call on both sides.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "any360/xdk/xaudio_xma.h"
#include "xdk_test.h"
#include "xdk_xaudio_builds_bench.h"
#include "xdk_xaudio_reverb_state.h"

namespace xaudio_xma_test {
struct Log {
  std::vector<std::pair<uint32_t, uint32_t>> stores;
  size_t used = 0;
  void Store32(uint32_t address, uint32_t value) {
    if (used < stores.size()) {
      stores[used] = {address, value};
    } else {
      stores.emplace_back(address, value);
    }
    ++used;
  }
};
Log* g_log = nullptr;
}  // namespace xaudio_xma_test

#define ANY360_CPU_MM_STORE32(base, address, value) xaudio_xma_test::g_log->Store32(address, value)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include XDK_XMA_HEADER

namespace {

namespace xdk = any360::xdk;
using namespace xaudio_xma_test;
using xaudio_reverb_test::SparseGuest;

constexpr uint32_t kWork = 0x100000, kWorkEnd = 0x140000;
constexpr uint32_t kList = 0x100000, kEntries = 0x101000, kContexts = 0x110000, kStack = 0x130000;
constexpr xdk::XAudioXmaSubmitStack kStackForm = xdk::XAudioXmaSubmitStack::XDK_XMA_STACK;

struct Side {
  SparseGuest guest;
  xdk::Memory m;
  Side() {
    guest.Commit(kWork, kWorkEnd - kWork);
    m = guest.Memory();
  }
};
void Put32(const xdk::Memory& m, uint32_t at, uint32_t v) { xdk::detail::StoreBE32(m, at, v); }

struct Call {
  uint32_t list = kList, r1 = kStack;
  bool decline = false;  // drawn to be declined
};

Call NewCall(Side& a, Side& b, std::mt19937_64& rng) {
  Call c;
  std::vector<uint8_t> work(kWorkEnd - kWork);
  for (auto& byte : work) byte = uint8_t(rng());
  const uint32_t count = rng() % 8 == 0 ? 0 : uint32_t(rng() % 41);
  const uint32_t entries = kEntries + 16 * uint32_t(rng() % 32) + (rng() % 4 == 0 ? 4 * uint32_t(rng() % 4) : 0);
  const auto put = [&](uint32_t at, uint32_t v) {
    work[at - kWork] = uint8_t(v >> 24), work[at - kWork + 1] = uint8_t(v >> 16);
    work[at - kWork + 2] = uint8_t(v >> 8), work[at - kWork + 3] = uint8_t(v);
  };
  c.list = kList + 16 * uint32_t(rng() % 16);
  put(c.list, count);
  uint32_t flags = uint32_t(rng());
  if (rng() % 3 == 0) flags &= ~xdk::kXAudioXmaSubmitCopy;
  put(c.list + 4, flags);
  put(c.list + 8, entries);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t e = entries + xdk::kXAudioXmaSubmitEntry * i;
    uint32_t context = kContexts + 64 * i + (rng() % 4 == 0 ? uint32_t(rng() % 16) : 0);
    if (rng() % 64 == 0) {
      context = e + 16;  // over the entries: declined
      c.decline = (flags & xdk::kXAudioXmaSubmitCopy) != 0;
    }
    put(e + 64, context);
    work[e + 80 - kWork] = uint8_t(rng()), work[e + 81 - kWork] = uint8_t(rng());
  }
  c.r1 = kStack - 16 * uint32_t(rng() % 32);
  for (Side* s : {&a, &b}) std::memcpy(s->m.Host(kWork), work.data(), work.size());
  return c;
}

uint64_t Model(Side& s, const Call& c, Log& log) {
  any360::xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = c.r1;
  ctx.r3.u64 = c.list;
  g_log = &log;
  XDK_XMA_FUNCTION(ctx, s.m);
  return ctx.r3.u64;
}

}  // namespace

int main(int argc, char** argv) {
  Side original, native;
  if (argc > 1 && std::string(argv[1]) == "bench") {
    std::mt19937_64 rng(3);
    std::vector<uint8_t> work(kWorkEnd - kWork, 0);
    std::memcpy(native.m.Host(kWork), work.data(), work.size());
    Put32(native.m, kList, 16);
    Put32(native.m, kList + 4, xdk::kXAudioXmaSubmitCopy | 0x10000u);
    Put32(native.m, kList + 8, kEntries);
    for (uint32_t i = 0; i < 16; ++i) {
      const uint32_t e = kEntries + xdk::kXAudioXmaSubmitEntry * i;
      Put32(native.m, e, 0x00400000u);
      Put32(native.m, e + 64, kContexts + 64 * i);
      Put32(native.m, e + 68, 0x40000000u + 0x800 * i);
      native.m.Host(e + 80)[1] = uint8_t(3 * i);
      for (uint32_t b = 0; b < 48; ++b) native.m.Host(e)[b] = uint8_t(rng());
    }
    const std::vector<uint8_t> start(native.m.Host(kWork), native.m.Host(kWorkEnd));
    std::memcpy(original.m.Host(kWork), start.data(), start.size());
    Log native_log, original_log;
    native_log.stores.reserve(64), original_log.stores.reserve(64);
    const auto reset = [&](int) {};
    const Call call;
    const int runs = argc > 2 ? std::atoi(argv[2]) : 5;
    return xaudio_builds_bench::Bench(
        "XAudio XMA submit", XDK_XMA_TITLE, runs, 4000, reset,
        [&](int) {
          Put32(native.m, kList + 4, xdk::kXAudioXmaSubmitCopy | 0x10000u);
          native_log.used = 0;
          xdk::XAudioXmaSubmit(native.m, kList, kStack, kStackForm, native_log);
        },
        [&](int) {
          Put32(original.m, kList + 4, xdk::kXAudioXmaSubmitCopy | 0x10000u);
          original_log.used = 0;
          Model(original, call, original_log);
        },
        32);
  }
  std::mt19937_64 rng(0x58A);
  uint64_t compared = 0, declined = 0, kicks = 0;
  for (int i = 0; i < 4000; ++i) {
    const Call c = NewCall(original, native, rng);
    Log native_log, original_log;
    const std::vector<uint8_t> before(native.m.Host(kWork), native.m.Host(kWorkEnd));
    const bool accepted = xdk::XAudioXmaSubmit(native.m, c.list, c.r1, kStackForm, native_log);
    CHECK(accepted == xdk::XAudioXmaSubmitAccepts(original.m, c.list, c.r1, kStackForm));
    if (!accepted) {
      ++declined;
      CHECK(c.decline);
      CHECK(native_log.used == 0);
      CHECK(std::memcmp(before.data(), native.m.Host(kWork), before.size()) == 0);
      continue;
    }
    CHECK(!c.decline);
    const uint64_t r3 = Model(original, c, original_log);
    ++compared;
    kicks += original_log.used;
    CHECK(r3 == 0);
    const bool memory = std::memcmp(original.m.Host(kWork), native.m.Host(kWork), kWorkEnd - kWork) == 0;
    const bool stores = native_log.used == original_log.used &&
                        std::equal(native_log.stores.begin(), native_log.stores.begin() + native_log.used,
                                   original_log.stores.begin());
    CHECK(memory && stores);
    if ((!memory || !stores) && xdk_test::g_failures < 4) {
      for (uint32_t at = kWork; at < kWorkEnd; at += 4) {
        if (std::memcmp(original.m.Host(at), native.m.Host(at), 4) != 0) {
          std::printf("  call %d: first byte different near %08X (list %08X, r1 %08X): %08X / %08X\n", i, at, c.list,
                      c.r1, xdk::detail::LoadBE32(original.m, at), xdk::detail::LoadBE32(native.m, at));
          break;
        }
      }
      if (!stores) std::printf("  call %d: register writes %zu / %zu\n", i, original_log.used, native_log.used);
    }
  }
  std::printf("  %s (stack %d): %llu calls against the title's code (%llu register writes), %llu declined\n",
              XDK_XMA_TITLE, int(kStackForm), (unsigned long long)compared, (unsigned long long)kicks,
              (unsigned long long)declined);
  CHECK(compared > 3000 && declined > 0);
  return xdk_test::Finish("xdk_xaudio_xma_builds_tests_" XDK_XMA_TITLE);
}
