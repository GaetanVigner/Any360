// The XDK's one-shot XMemDecompress as a title's own code does it (Fable II's 82CBD490 and every function it calls, its
// context made by its own 82CC8A90, their recompiled statements made into a model by tools/ppc_model.py at build time,
// run through the PowerPC ABI on the title's image) against any360/sys/xmem_stream.h's XMemDecompressedSize and
// XMemDecompressWhole: r3, the size written back and every byte of the destination block compared, call after call on one
// context. The streams: generated data compressed by cabinet.dll's LZX encoder with windows of 2^15 and 2^17 (one
// context each), framed as XMemCompress frames them, with 5 bytes more at the end (zero and at random), at random
// alignments; sizes of 0 to 5; bytes past a 0xFF chunk. Chunks cut short are refused by the native.
//
//   xdk_xmem_whole_builds_tests_<title> <the title's image.bin> [bench]
// With `bench`: each stream timed on the title's code and on the native (ns a stream, the median of 7; host allocations
// a stream), beside the host's own LZX decoder (cabinet.dll's FDI) on the same data.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/xmem_stream.h"
#include "any360/xdk/crt.h"
#include "any360/xdk/ppc_model.h"
#include "xdk_test.h"
#include "xdk_xaudio_reverb_state.h"
#include "xmem_stream_data.h"

namespace xmem_whole_test {
inline void Import(any360::xdk::ppc_model::Ctx& ctx, uint32_t ordinal) {
  if (ordinal != 196) std::abort();  // MmQueryAddressProtect
  ctx.r3.u64 = 4;
}
}  // namespace xmem_whole_test

#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) xmem_whole_test::Import(ctx, ordinal)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) std::abort()
#include XDK_XMEM_HEADER

namespace {

namespace xdk = any360::xdk;
using namespace any360::test::xmem;
using xaudio_reverb_test::SparseGuest;

constexpr uint32_t kImageBase = 0x82000000u, kBase = 0x40000000u;
constexpr uint32_t kContext = 0, kStack = 0x90000, kWords = 0x90100, kParams = 0x90200, kSource = 0xA0000,
                   kSourceRoom = 0x100000, kDest = 0x200000, kDestRoom = 0x100000;

xdk::Memory g_m;

uint32_t Load32(uint32_t a) { return __builtin_bswap32(xdk::detail::Load32(g_m.Host(a))); }
void Store32(uint32_t a, uint32_t v) { xdk::detail::Store32(g_m.Host(a), __builtin_bswap32(v)); }

xdk::ppc_model::Ctx Regs(uint32_t lane) {
  xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = lane + kStack - 0x100;
  ctx.r13.u64 = lane + kStack;
  return ctx;
}

struct Lane {
  uint32_t base, window;
  explicit Lane(uint32_t index, uint32_t bits) : base(kBase + index * 0x01000000u), window(1u << bits) {
    Store32(base + kParams, 0), Store32(base + kParams + 4, window), Store32(base + kParams + 8, 0x80000);
    xdk::ppc_model::Ctx ctx = Regs(base);
    ctx.r3.u64 = base + kParams;
    ctx.r4.u64 = 0;
    ctx.r5.u64 = base + kContext;
    XDK_XMEM_INIT(ctx, g_m);
    CHECK(Load32(base + kContext + 4) == 1);
    CHECK((Load32(base + kContext + 8) & 1) == 0);
    CHECK(Load32(base + kContext + 24) == window);
  }
  // The title's call: r3, and the bytes written.
  std::pair<uint32_t, uint32_t> Title(uint32_t dest, uint32_t source, uint32_t size) {
    Store32(base + kWords, 0x7777);
    xdk::ppc_model::Ctx ctx = Regs(base);
    ctx.r3.u64 = base + kContext;
    ctx.r4.u64 = dest;
    ctx.r5.u64 = base + kWords;
    ctx.r6.u64 = source;
    ctx.r7.u64 = size;
    XDK_XMEM_DECOMPRESS(ctx, g_m);
    return {ctx.r3.u32, Load32(base + kWords)};
  }
};

struct Case {
  const char* name;
  uint32_t bits;
  Bytes data, stream;
};

std::vector<Case> Cases() {
  std::vector<Case> cases;
  const auto add = [&](const char* name, uint32_t bits, Bytes data) {
    Bytes stream = Compress(data, bits).bytes;
    CHECK(!stream.empty());
    stream.insert(stream.end(), 5, 0);
    cases.push_back({name, bits, std::move(data), std::move(stream)});
  };
  for (uint32_t bits : {17u, 15u}) {
    add("text", bits, Text(200000, 1));
    add("code", bits, Code(150000, 2));
    add("repeats", bits, Repeats(300000, 20000, 3));
    add("texture blocks", bits, Dxt(131072 + 777, 4));
    add("random", bits, Random(70000, 5));
    add("one frame", bits, Text(0x8000, 6));
    add("two frames", bits, Code(0x10000, 8));
    add("small", bits, Text(1000, 7));
    add("tiny", bits, Text(3, 9));
  }
  return cases;
}

void Compare(Lane& lane, const uint8_t* stream, uint32_t size, const Bytes* data, std::mt19937& rng) {
  const uint32_t source = lane.base + kSource + rng() % 16, dest = lane.base + kDest + rng() % 16;
  std::memcpy(g_m.Host(source), stream, size);
  uint32_t expected = 0;
  CHECK(any360::sys::XMemDecompressedSize(g_m.Host(source), size, expected));
  Bytes native(size_t(expected) + 64, 0xA5);
  std::memset(g_m.Host(dest), 0xA5, native.size());
  const auto [r3, written] = lane.Title(dest, source, size);
  CHECK(any360::sys::XMemDecompressWhole(lane.window, native.data(), g_m.Host(source), size));
  CHECK(r3 == 0 && written == expected);
  CHECK(std::memcmp(g_m.Host(dest), native.data(), native.size()) == 0);
  if (data) CHECK(expected == data->size() && std::equal(data->begin(), data->end(), native.begin()));
}

void Tests(const std::vector<Case>& cases) {
  std::mt19937 rng(11);
  Lane wide(0, 17), narrow(1, 15);
  for (int round = 0; round < 6; ++round) {
    for (const Case& c : cases) {
      Lane& lane = c.bits == 17 ? wide : narrow;
      Bytes stream = c.stream;
      if (round & 1)
        for (size_t i = stream.size() - 5; i < stream.size(); ++i) stream[i] = uint8_t(rng());
      Compare(lane, stream.data(), uint32_t(stream.size()), &c.data, rng);
      // A 0xFF chunk is the last: what follows it is not read as chunks.
      if (c.data.size() % 0x8000) {
        stream.insert(stream.end() - 5, 40, uint8_t(rng()));
        Compare(lane, stream.data(), uint32_t(stream.size()), &c.data, rng);
      }
      for (uint32_t small = 0; small <= 5; ++small) Compare(lane, c.stream.data(), small, nullptr, rng);
    }
  }
  for (const Case& c : cases) {
    uint32_t size = 0;
    CHECK(!any360::sys::XMemDecompressedSize(c.stream.data(), uint32_t(c.stream.size()) - 1, size));
  }
}

void Bench(const std::vector<Case>& cases) {
  using Clock = std::chrono::steady_clock;
  std::printf("XMemDecompress, ns a stream (median of 7), host allocations a stream\n");
  Lane lane(2, 17);
  for (const Case& c : cases) {
    if (c.bits != 17 || c.data.size() < 16) continue;
    const uint32_t source = lane.base + kSource, dest = lane.base + kDest, size = uint32_t(c.stream.size());
    std::memcpy(g_m.Host(source), c.stream.data(), size);
    const Bytes cab = any360::test::cab::MakeCab(c.data, 17);
    any360::test::cab::Fdi fdi;
    Bytes host_out(c.data.size());
    std::vector<double> times[4];
    for (auto& t : times) t.reserve(7);
    // The decoder alone on the same chunks, into one frame: what no form of the function can leave out.
    any360::sys::LzxDecoder alone;
    alone.set_odd_block_padding(false);
    CHECK(alone.Init(17));
    Bytes frame(any360::sys::LzxDecoder::kFrameSize);
    const auto decode_alone = [&] {
      alone.Reset();
      const uint8_t* at = g_m.Host(source);
      for (size_t left = size - 5; left;) {
        const bool last = at[0] == 0xFF;
        const uint32_t header = last ? 5 : 2, out = last ? uint32_t(at[1]) << 8 | at[2] : 0x8000u;
        const uint32_t chunk = uint32_t(at[last ? 3 : 0]) << 8 | at[last ? 4 : 1];
        CHECK(alone.Decompress(at + header, chunk, frame.data(), out));
        at += header + chunk;
        left -= header + chunk;
      }
    };
    any360::sys::AllocCounts spent{};
    const int reps = int(std::max<size_t>(1, (4u << 20) / c.data.size()));
    any360::sys::XMemDecompressWhole(lane.window, g_m.Host(dest), g_m.Host(source), size);
    for (int pass = 0; pass < 7; ++pass) {
      auto start = Clock::now();
      for (int r = 0; r < reps; ++r) lane.Title(dest, source, size);
      times[0].push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count() / reps);
      const auto before = any360::sys::ThreadAllocations();
      start = Clock::now();
      for (int r = 0; r < reps; ++r) {
        uint32_t total = 0;
        any360::sys::XMemDecompressedSize(g_m.Host(source), size, total);
        any360::sys::XMemDecompressWhole(lane.window, g_m.Host(dest), g_m.Host(source), size);
      }
      times[1].push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count() / reps);
      spent = any360::sys::ThreadAllocations() - before;
      start = Clock::now();
      for (int r = 0; r < reps; ++r) fdi.Decode(cab, host_out);
      times[2].push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count() / reps);
      start = Clock::now();
      for (int r = 0; r < reps; ++r) decode_alone();
      times[3].push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count() / reps);
    }
    for (auto& t : times) std::sort(t.begin(), t.end());
    std::printf("  XMemDecompress (%s, %s, %zu bytes) | %.0f | %.0f %.1f %.2f | %.2fx\n", XDK_XMEM_TITLE, c.name,
                c.data.size(), times[0][3], times[1][3], double(spent.bytes) / reps, double(spent.count) / reps,
                times[0][3] / times[1][3]);
    std::printf("    %s, %zu bytes: host FDI %.0f, the decoder alone %.0f\n", c.name, c.data.size(), times[2][3],
                times[3][3]);
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: %s <image.bin> [bench]\n", argv[0]);
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  const std::vector<uint8_t> image((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (image.size() < 0x100000) {
    std::printf("%s: not an image (%zu bytes)\n", argv[1], image.size());
    return 2;
  }
  SparseGuest guest;
  guest.Commit(kImageBase, uint32_t(image.size()));
  for (uint32_t i = 0; i < 3; ++i) guest.Commit(kBase + i * 0x01000000u, kDest + kDestRoom);
  g_m = guest.Memory();
  std::memcpy(g_m.Host(kImageBase), image.data(), image.size());
  const std::vector<Case> cases = Cases();
  if (argc > 2 && std::strcmp(argv[2], "bench") == 0) {
    Bench(cases);
    return 0;
  }
  Tests(cases);
  std::printf("xdk_xmem_whole_builds_tests (%s): %llu checks, %d failures\n", XDK_XMEM_TITLE,
              (unsigned long long)xdk_test::g_checks, xdk_test::g_failures);
  return xdk_test::g_failures ? 1 : 0;
}
