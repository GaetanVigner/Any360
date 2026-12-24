// End to end: the XDK's XMemDecompressStream as a title's own code does it (GTA IV's 829A4418 and every function it
// calls, its context made by its own 829B0130 at the size its 829B0D98 gives and reset by its 829A43F0, their
// recompiled statements made into a model by tools/ppc_model.py at build time, run through the PowerPC ABI on the
// title's image) against Any360's stream (any360/sys/xmem_stream.h), call by call in lockstep: the result, the two
// sizes written back and every byte of the call's destination block compared. The streams: generated data compressed
// by cabinet.dll's LZX encoder with GTA IV's window (2^17) and framed as XMemCompress frames them
// (layer/sys/tests/xmem_stream_data.h). Cut at every byte within 8 of each chunk header, at every byte of the small
// streams, in 32 KiB reads with random cuts; output in blocks of random sizes at a new address each call, the blocks
// already written overwritten after each call (history is never read back from the destination); MmQueryAddressProtect
// giving cached and write-combined memory; two contexts interleaved, then on two threads; a reset between streams
// (cut off partway); a corrupt chunk (both decoders refuse it: the call's sizes compared, then both reset).
//
//   xdk_xmem_stream_builds_tests_<title> <the title's image.bin> [bench | every]
// With `every`: every cut of every stream into two calls, not only those near the chunk headers (minutes).
// With `bench`: a stream of each kind in 32 KiB reads, timed on the title's code and on the native (ns a stream,
// MB/s, host allocations a stream), beside the host's own LZX decoder (cabinet.dll's FDI) on the same data.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/xmem_stream.h"
#include "any360/xdk/crt.h"
#include "any360/xdk/ppc_model.h"
#include "xdk_test.h"
#include "xdk_xaudio_reverb_state.h"
#include "xmem_stream_data.h"

namespace xmem_stream_test {
thread_local uint32_t t_protect = 0;
inline void Import(any360::xdk::ppc_model::Ctx& ctx, uint32_t ordinal) {
  if (ordinal != 196) std::abort();  // MmQueryAddressProtect
  ctx.r3.u64 = t_protect;
}
}  // namespace xmem_stream_test

#define ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal) xmem_stream_test::Import(ctx, ordinal)
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) std::abort()
#include XDK_XMEM_HEADER

namespace {

namespace xdk = any360::xdk;
using any360::sys::XMemStream;
using namespace any360::test::xmem;
using xaudio_reverb_test::SparseGuest;

constexpr uint32_t kImageBase = 0x82000000u;
constexpr uint32_t kWindow = 0x20000;
// One lane a context: its context, its stack, its two size words, its source and its destination.
constexpr uint32_t kLaneBase = 0x40000000u, kLaneSize = 0x01000000u;
constexpr uint32_t kContext = 0, kContextRoom = 0x80000, kStack = 0x90000, kWords = 0x90100, kParams = 0x90200,
                   kSource = 0xA0000, kSourceRoom = 0x20000, kDest = 0x100000, kDestRoom = 0x800000;

std::vector<uint8_t> g_image;
SparseGuest* g_guest = nullptr;
xdk::Memory g_m;

uint32_t Load32(uint32_t a) { return __builtin_bswap32(xdk::detail::Load32(g_m.Host(a))); }
void Store32(uint32_t a, uint32_t v) { xdk::detail::Store32(g_m.Host(a), __builtin_bswap32(v)); }

xdk::ppc_model::Ctx Regs(uint32_t lane) {
  xdk::ppc_model::Ctx ctx;
  ctx.r1.u64 = lane + kStack - 0x100;
  ctx.r13.u64 = lane + kStack;
  return ctx;
}

// A context made and reset by the title's code, and the native stream beside it.
struct Lane {
  uint32_t base;
  XMemStream native;
  Bytes native_dest, output;
  uint32_t written = 0;
  bool same = true;
  uint64_t calls = 0;

  explicit Lane(uint32_t index) : base(kLaneBase + index * kLaneSize), native_dest(kDestRoom) {
    Store32(base + kParams, 0), Store32(base + kParams + 4, kWindow), Store32(base + kParams + 8, 0x80000);
    xdk::ppc_model::Ctx ctx = Regs(base);
    ctx.r3.u64 = base + kParams;
    ctx.r4.u64 = 1;
    XDK_XMEM_SIZE(ctx, g_m);
    const uint32_t size = ctx.r3.u32;
    CHECK(size > kWindow && size <= kContextRoom - 0x10000);
    ctx = Regs(base);
    ctx.r3.u64 = base + kParams;
    ctx.r4.u64 = 1;
    ctx.r5.u64 = base + kContext;
    XDK_XMEM_INIT(ctx, g_m);
    CHECK(Load32(base + kContext + 4) == 1);
    CHECK(native.Init(kWindow));
    Reset();
  }
  void Reset() {
    xdk::ppc_model::Ctx ctx = Regs(base);
    ctx.r3.u64 = base + kContext;
    XDK_XMEM_RESET(ctx, g_m);
    CHECK(ctx.r3.u32 == 0);
    native.Reset();
    output.clear();
    written = 0;
  }
  // One call on both sides: `in` the input offered, `room` the destination's room at the next address. Returns the
  // bytes read.
  uint32_t Step(const uint8_t* in, uint32_t offered, uint32_t room) {
    offered = std::min(offered, kSourceRoom);
    room = std::min(room, kDestRoom - written);
    std::memcpy(g_m.Host(base + kSource), in, offered);
    const uint32_t dest = base + kDest + written;
    std::memset(g_m.Host(dest), 0xA5, room);
    std::memset(native_dest.data() + written, 0xA5, room);
    Store32(base + kWords, room);
    Store32(base + kWords + 4, offered);
    xdk::ppc_model::Ctx ctx = Regs(base);
    ctx.r3.u64 = base + kContext;
    ctx.r4.u64 = dest;
    ctx.r5.u64 = base + kWords;
    ctx.r6.u64 = base + kSource;
    ctx.r7.u64 = base + kWords + 4;
    XDK_XMEM_DECOMPRESS(ctx, g_m);
    const uint32_t title_written = Load32(base + kWords), title_read = Load32(base + kWords + 4);
    uint32_t got = room, used = offered;
    native.Decompress(native_dest.data() + written, got, in, used);
    ++calls;
    const bool call_same = ctx.r3.u32 == 0 && got == title_written && used == title_read &&
                           std::memcmp(g_m.Host(dest), native_dest.data() + written, room) == 0;
    if (!call_same && same) {
      std::printf("  call %llu: room %u, offered %u: title r3 %08X wrote %u read %u, native wrote %u read %u%s\n",
                  (unsigned long long)calls, room, offered, ctx.r3.u32, title_written, title_read, got, used,
                  std::memcmp(g_m.Host(dest), native_dest.data() + written, room) ? ", bytes differ" : "");
      for (uint32_t i = 0; i < room; ++i) {
        if (*g_m.Host(dest + i) != native_dest[written + i]) {
          std::printf("  first different byte at output %u (block %u): title %02X, native %02X\n", written + i, i,
                      *g_m.Host(dest + i), native_dest[written + i]);
          uint32_t count = 0;
          for (uint32_t k = i; k < room; ++k) count += *g_m.Host(dest + k) != native_dest[written + k];
          std::printf("  %u bytes differ in the block; from 8 before:\n  title ", count);
          for (uint32_t k = i < 8 ? 0 : i - 8; k < std::min(room, i + 40); ++k) std::printf("%02X", *g_m.Host(dest + k));
          std::printf("\n  nativ ");
          for (uint32_t k = i < 8 ? 0 : i - 8; k < std::min(room, i + 40); ++k) std::printf("%02X", native_dest[written + k]);
          std::printf("\n");
          break;
        }
      }
    }
    same = same && call_same;
    output.insert(output.end(), native_dest.begin() + written, native_dest.begin() + written + got);
    std::memset(g_m.Host(base + kDest), 0xCD, written + got);
    std::memset(native_dest.data(), 0xCD, written + got);
    written += got;
    return used;
  }
};

// The stream in calls of `pieces` bytes (each offered until read), the output in blocks of `blocks` bytes in turn.
bool Drive(Lane& lane, const Stream& stream, const std::vector<uint32_t>& pieces, const std::vector<uint32_t>& blocks,
           const Bytes& data) {
  lane.Reset();
  size_t at = 0, block = 0;
  for (uint32_t piece : pieces) {
    uint32_t left = piece;
    for (int guard = 0; guard < 100000 && lane.same; ++guard) {
      const uint32_t room = blocks[std::min(block++, blocks.size() - 1)];
      const uint32_t before = lane.written;
      const uint32_t used = lane.Step(stream.bytes.data() + at, left, room);
      at += used;
      left -= used;
      if (!left && lane.written - before < room) break;
    }
  }
  for (int guard = 0; guard < 100 && lane.same; ++guard) {
    const uint32_t before = lane.written;
    lane.Step(stream.bytes.data() + at, 0, 0x8000);
    if (lane.written == before) break;
  }
  return lane.same && lane.output == data;
}

struct Case {
  const char* name;
  Bytes data;
  Stream stream;
};

std::vector<Case> Cases() {
  std::vector<Case> cases;
  const auto add = [&](const char* name, Bytes data) {
    Stream stream = Compress(data, 17);
    CHECK(!stream.bytes.empty());
    if (!stream.bytes.empty()) cases.push_back({name, std::move(data), std::move(stream)});
  };
  add("text", Text(200000, 1));
  add("code", Code(150000, 2));
  add("repeats", Repeats(300000, 70000, 3));
  add("texture blocks", Dxt(131072 + 777, 4));
  add("random", Random(70000, 5));
  add("one frame", Text(0x8000, 6));
  add("small", Text(1000, 7));
  return cases;
}

bool g_every = false;

void CutTests(const std::vector<Case>& cases) {
  Lane lane(0);
  std::mt19937 rng(1);
  for (const Case& c : cases) {
    const size_t n = c.stream.bytes.size();
    for (uint32_t protect : {0x04u, 0x404u}) {
      xmem_stream_test::t_protect = protect;
      lane.same = true;
      CHECK(Drive(lane, c.stream, {uint32_t(n)}, {uint32_t(c.data.size() + 16)}, c.data));
    }
    xmem_stream_test::t_protect = 0x04;
    std::vector<size_t> cuts;
    for (size_t o : c.stream.offsets) {
      for (size_t d = 0; d <= 16; ++d) {
        if (o + d >= 8) cuts.push_back(o + d - 8);
      }
    }
    if (n <= 4000 || g_every) {
      cuts.clear();
      for (size_t cut = 0; cut <= n; ++cut) cuts.push_back(cut);
    }
    for (size_t cut : cuts) {
      lane.same = true;
      const bool ok = Drive(lane, c.stream, Pieces(n, {cut}), {uint32_t(rng() % 0x9000), 0x40000}, c.data);
      CHECK(ok);
      if (!ok) {
        std::printf("  %s: cut at %zu\n", c.name, cut);
        break;
      }
    }
    for (int round = 0; round < 12; ++round) {
      std::vector<size_t> reads;
      for (size_t at = 0x8000; at < n; at += 0x8000) reads.push_back(at);
      for (int i = 0; i < round % 5; ++i) reads.push_back(rng() % n);
      std::sort(reads.begin(), reads.end());
      std::vector<uint32_t> blocks;
      for (int i = 0; i < 48; ++i) {
        const uint32_t kind = rng() % 6;
        blocks.push_back(kind == 0 ? 0 : kind == 1 ? 1 : kind == 2 ? 0x8000 : kind == 3 ? rng() % 64 : rng() % 0x30000);
      }
      blocks.push_back(0x10000);
      xmem_stream_test::t_protect = round & 1 ? 0x404 : 0x04;
      lane.same = true;
      const bool ok = Drive(lane, c.stream, Pieces(n, reads), blocks, c.data);
      CHECK(ok);
      if (!ok) {
        std::printf("  %s: round %d\n", c.name, round);
        break;
      }
    }
  }
}

// Two contexts' calls interleaved on one thread, then each lane on its own thread.
void TwoContextTests(const std::vector<Case>& cases) {
  const Case& a = cases[0];
  const Case& b = cases[2];
  {
    Lane la(1), lb(2);
    std::mt19937 rng(2);
    size_t ia = 0, ib = 0;
    for (int guard = 0; guard < 100000; ++guard) {
      const bool a_done = ia == a.stream.bytes.size() && la.output.size() == a.data.size();
      const bool b_done = ib == b.stream.bytes.size() && lb.output.size() == b.data.size();
      if (a_done && b_done) break;
      ia += la.Step(a.stream.bytes.data() + ia, std::min<uint32_t>(uint32_t(a.stream.bytes.size() - ia), 1 + rng() % 0x9000),
                    rng() % 0x6000);
      ib += lb.Step(b.stream.bytes.data() + ib, std::min<uint32_t>(uint32_t(b.stream.bytes.size() - ib), 1 + rng() % 0x9000),
                    rng() % 0x6000);
    }
    CHECK(la.same && lb.same && la.output == a.data && lb.output == b.data);
  }
  Lane la(3), lb(4);
  bool same_a = true, same_b = true;
  const auto work = [](Lane& lane, const Case& c, bool& same, uint32_t seed) {
    std::mt19937 rng(seed);
    xmem_stream_test::t_protect = seed & 1 ? 0x404 : 0x04;
    for (int i = 0; i < 6 && same; ++i) {
      std::vector<size_t> reads;
      for (size_t at = 0x8000; at < c.stream.bytes.size(); at += 0x8000) reads.push_back(at - rng() % 64);
      same = Drive(lane, c.stream, Pieces(c.stream.bytes.size(), reads), {uint32_t(rng() % 0x20000), 0x8000}, c.data);
    }
  };
  std::thread ta(work, std::ref(la), std::cref(a), std::ref(same_a), 11u);
  std::thread tb(work, std::ref(lb), std::cref(b), std::ref(same_b), 12u);
  ta.join(), tb.join();
  CHECK(same_a && same_b);
}

// A stream cut off partway, the context reset, then the next stream: the same as from a fresh context.
void ResetTests(const std::vector<Case>& cases) {
  Lane lane(5);
  for (size_t i = 0; i < cases.size(); ++i) {
    const Case& first = cases[i];
    const Case& second = cases[(i + 1) % cases.size()];
    lane.same = true;
    lane.Reset();
    lane.Step(first.stream.bytes.data(), uint32_t(first.stream.bytes.size() / 2 + 3), 777);
    CHECK(Drive(lane, second.stream, {uint32_t(second.stream.bytes.size())}, {0x8000}, second.data));
  }
}

// A chunk whose block type is none of LZX's: both decoders refuse it; the call's sizes and bytes compared; both clean
// after a reset.
void CorruptTests(const std::vector<Case>& cases) {
  Lane lane(6);
  const Case& c = cases[0];
  Bytes bad(c.stream.bytes.begin(), c.stream.bytes.begin() + long(c.stream.offsets[1]));
  bad[2] = 0x80;
  bad[3] = 0x00;
  lane.same = true;
  lane.Reset();
  lane.Step(bad.data(), uint32_t(bad.size()), 0x10000);
  CHECK(lane.same);
  CHECK(lane.native.failed_chunks() == 1);
  lane.same = true;
  CHECK(Drive(lane, c.stream, {uint32_t(c.stream.bytes.size())}, {0x8000}, c.data));
}

void Bench(const std::vector<Case>& cases) {
  using Clock = std::chrono::steady_clock;
  std::printf("XMemDecompressStream, 32 KiB reads, one destination; ns a stream (median of 7), MB/s, host allocations "
              "a stream\n");
  std::printf("  %-15s %8s %14s %14s %8s %14s %10s\n", "data", "bytes", "title (ns)", "native (ns)", "speed", "host FDI (ns)",
              "allocs");
  Lane lane(7);
  struct Row {
    const char* name;
    size_t size;
    double title, native, bytes, allocs;
  };
  std::vector<Row> rows;
  for (const Case& c : cases) {
    const size_t n = c.stream.bytes.size();
    const auto title_stream = [&]() {
      xdk::ppc_model::Ctx ctx = Regs(lane.base);
      ctx.r3.u64 = lane.base + kContext;
      XDK_XMEM_RESET(ctx, g_m);
      size_t at = 0;
      uint32_t w = 0;
      while (at < n) {
        const uint32_t offered = std::min<uint32_t>(0x8000, uint32_t(n - at));
        std::memcpy(g_m.Host(lane.base + kSource), c.stream.bytes.data() + at, offered);
        Store32(lane.base + kWords, kDestRoom - w);
        Store32(lane.base + kWords + 4, offered);
        ctx = Regs(lane.base);
        ctx.r3.u64 = lane.base + kContext;
        ctx.r4.u64 = lane.base + kDest + w;
        ctx.r5.u64 = lane.base + kWords;
        ctx.r6.u64 = lane.base + kSource;
        ctx.r7.u64 = lane.base + kWords + 4;
        XDK_XMEM_DECOMPRESS(ctx, g_m);
        w += Load32(lane.base + kWords);
        at += Load32(lane.base + kWords + 4);
      }
    };
    const auto native_stream = [&]() {
      lane.native.Reset();
      size_t at = 0;
      uint32_t w = 0;
      while (at < n) {
        uint32_t used = std::min<uint32_t>(0x8000, uint32_t(n - at));
        std::memcpy(g_m.Host(lane.base + kSource), c.stream.bytes.data() + at, used);
        uint32_t got = kDestRoom - w;
        lane.native.Decompress(lane.native_dest.data() + w, got, g_m.Host(lane.base + kSource), used);
        w += got;
        at += used;
      }
    };
    const Bytes cab = any360::test::cab::MakeCab(c.data, 17);
    any360::test::cab::Fdi fdi;
    Bytes host_out(c.data.size());
    std::vector<double> t_title, t_native, t_host;
    t_title.reserve(7), t_native.reserve(7), t_host.reserve(7);
    any360::sys::AllocCounts spent{};
    const int reps = int(std::max<size_t>(1, (4u << 20) / c.data.size()));
    for (int pass = 0; pass < 7; ++pass) {
      auto start = Clock::now();
      for (int r = 0; r < reps; ++r) title_stream();
      t_title.push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count() / reps);
      const auto before = any360::sys::ThreadAllocations();
      start = Clock::now();
      for (int r = 0; r < reps; ++r) native_stream();
      t_native.push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count() / reps);
      spent = any360::sys::ThreadAllocations() - before;
      start = Clock::now();
      for (int r = 0; r < reps; ++r) fdi.Decode(cab, host_out);
      t_host.push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count() / reps);
    }
    std::sort(t_title.begin(), t_title.end());
    std::sort(t_native.begin(), t_native.end());
    std::sort(t_host.begin(), t_host.end());
    std::printf("  %-15s %8zu %14.0f %14.0f %7.2fx %14.0f %10.2f   (title %.1f MB/s, native %.1f MB/s, host %.1f MB/s)\n",
                c.name, c.data.size(), t_title[3], t_native[3], t_title[3] / t_native[3], t_host[3],
                double(spent.count) / reps, c.data.size() / t_title[3] * 1e3, c.data.size() / t_native[3] * 1e3,
                c.data.size() / t_host[3] * 1e3);
    rows.push_back({c.name, c.data.size(), t_title[3], t_native[3], double(spent.bytes) / reps,
                    double(spent.count) / reps});
  }
  std::printf("A stream through the PowerPC ABI | the title's code (ns) | native: ns, bytes, allocations | speed\n");
  for (const Row& r : rows) {
    std::printf("  XMemDecompressStream (%s, %s, %zu bytes) | %.0f | %.0f %.1f %.2f | %.2fx\n", XDK_XMEM_TITLE, r.name,
                r.size, r.title, r.native, r.bytes, r.allocs, r.title / r.native);
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: %s <image.bin> [bench | every]\n", argv[0]);
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  g_image.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  if (g_image.size() < 0x100000) {
    std::printf("%s: not an image (%zu bytes)\n", argv[1], g_image.size());
    return 2;
  }
  SparseGuest guest;
  g_guest = &guest;
  guest.Commit(kImageBase, uint32_t(g_image.size()));
  for (uint32_t i = 0; i < 8; ++i) guest.Commit(kLaneBase + i * kLaneSize, kDest + kDestRoom);
  g_m = guest.Memory();
  std::memcpy(g_m.Host(kImageBase), g_image.data(), g_image.size());
  const std::vector<Case> cases = Cases();
  g_every = argc > 2 && std::strcmp(argv[2], "every") == 0;
  if (argc > 2 && std::strcmp(argv[2], "bench") == 0) {
    Bench(cases);
    return 0;
  }
  CutTests(cases);
  TwoContextTests(cases);
  ResetTests(cases);
  CorruptTests(cases);
  std::printf("xdk_xmem_stream_builds_tests (%s): %llu checks, %d failures\n", XDK_XMEM_TITLE,
              (unsigned long long)xdk_test::g_checks, xdk_test::g_failures);
  return xdk_test::g_failures ? 1 : 0;
}
