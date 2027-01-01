// XMemDecompressStream's stream on Any360's LZX decoder (any360/sys/xmem_stream.h). Everywhere: hand-built streams of
// uncompressed LZX blocks framed as XMemCompress frames them, cut into calls at every byte and given out in blocks of
// every size; corrupt chunks; the contexts' registry. On Windows: streams of every kind of data compressed by
// cabinet.dll's LZX encoder (xmem_stream_data.h), cut at every byte around each chunk header and at random elsewhere,
// output blocks of random sizes (0 and 1 byte among them), two streams interleaved on one thread and on two threads,
// a reset between streams, no host allocation once warm. GTA IV's own code is the reference in
// xdk_xmem_stream_builds_tests (layer/xdk).
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/xmem_stream.h"

#include "xmem_stream_data.h"

namespace {

using namespace any360::sys;
using namespace any360::test::xmem;

int g_failures = 0;

#define CHECK(condition)                                                          \
  do {                                                                            \
    if (!(condition)) {                                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);                 \
      ++g_failures;                                                               \
    }                                                                             \
  } while (0)

// The stream given in calls of `pieces` bytes, the output taken in blocks of `blocks` bytes in turn (the last one
// repeated); a call with input left but no output possible moves to the next block. Every call's sizes are checked to
// stay within what it was given.
struct Run {
  Bytes out;
  uint64_t calls = 0;
  bool bounded = true;
};

Run Decode(XMemStream& s, const Bytes& stream, const std::vector<uint32_t>& pieces, const std::vector<uint32_t>& blocks,
           size_t expected) {
  Run r;
  r.out.resize(expected + 0x10000);
  size_t at = 0, written = 0, block = 0;
  auto next_room = [&]() { return blocks[std::min(block++, blocks.size() - 1)]; };
  for (uint32_t piece : pieces) {
    uint32_t left = piece;
    for (int guard = 0; guard < 100000; ++guard) {
      uint32_t room = std::min<uint32_t>(next_room(), uint32_t(r.out.size() - written));
      uint32_t got = room, used = left;
      s.Decompress(r.out.data() + written, got, stream.data() + at, used);
      ++r.calls;
      if (got > room || used > left) r.bounded = false;
      written += got;
      at += used;
      left -= used;
      if (!left && !got) break;
      if (!left && got < room) break;
    }
  }
  for (int guard = 0; guard < 1000; ++guard) {
    uint32_t room = std::min<uint32_t>(0x8000, uint32_t(r.out.size() - written)), none = 0;
    uint32_t got = room;
    s.Decompress(r.out.data() + written, got, stream.data() + at, none);
    ++r.calls;
    written += got;
    if (!got) break;
  }
  r.out.resize(written);
  return r;
}

// --- hand-built streams (every platform) ---

struct BitWriter {
  Bytes out;
  uint32_t word = 0;
  int bits = 0;
  void Put(uint32_t value, int n) {
    for (int i = n - 1; i >= 0; --i) {
      word = word << 1 | ((value >> i) & 1);
      if (++bits == 16) Flush();
    }
  }
  void Flush() {
    out.push_back(uint8_t(word));
    out.push_back(uint8_t(word >> 8));
    word = 0;
    bits = 0;
  }
  void AlignForBytes() {
    if (!bits) Put(0, 16);
    else Put(0, 16 - bits);
  }
};

void Frame(Bytes& stream, const Bytes& chunk, uint32_t frame) {
  if (frame != 0x8000) {
    stream.push_back(0xFF);
    stream.push_back(uint8_t(frame >> 8));
    stream.push_back(uint8_t(frame));
  }
  stream.push_back(uint8_t(chunk.size() >> 8));
  stream.push_back(uint8_t(chunk.size()));
  stream.insert(stream.end(), chunk.begin(), chunk.end());
}

// One uncompressed block of `data` (32768 + tail bytes) in two chunks: a full frame, then the tail's frame.
Bytes HandBuilt(const Bytes& data) {
  const uint32_t length = uint32_t(data.size());
  BitWriter w;
  w.Put(0, 1);
  w.Put(3, 3);
  w.Put(length >> 8, 16);
  w.Put(length & 0xFF, 8);
  w.AlignForBytes();
  for (int r = 0; r < 3; ++r) {
    for (int i = 0; i < 4; ++i) w.out.push_back(i == 0 ? 1 : 0);
  }
  Bytes first = w.out;
  first.insert(first.end(), data.begin(), data.begin() + 0x8000);
  Bytes second(data.begin() + 0x8000, data.end());
  Bytes stream;
  Frame(stream, first, 0x8000);
  Frame(stream, second, length - 0x8000);
  return stream;
}

// Two uncompressed blocks in one chunk of a 32 KiB frame, the first `odd` bytes long and followed by the second with
// no padding byte, as XMemCompress writes them.
Bytes OddBlocks(const Bytes& data, uint32_t odd) {
  Bytes chunk;
  for (const uint32_t length : {odd, uint32_t(data.size()) - odd}) {
    BitWriter w;
    w.Put(3, 3);
    w.Put(length >> 8, 16);
    w.Put(length & 0xFF, 8);
    if (chunk.empty()) {
      BitWriter first;
      first.Put(0, 1);
      first.Put(3, 3);
      first.Put(length >> 8, 16);
      first.Put(length & 0xFF, 8);
      w = first;
    }
    w.AlignForBytes();
    for (int r = 0; r < 3; ++r) {
      for (int i = 0; i < 4; ++i) w.out.push_back(i == 0 ? 1 : 0);
    }
    chunk.insert(chunk.end(), w.out.begin(), w.out.end());
    const size_t from = chunk.size() == w.out.size() ? 0 : odd;
    chunk.insert(chunk.end(), data.begin() + ptrdiff_t(from), data.begin() + ptrdiff_t(from + length));
  }
  Bytes stream;
  Frame(stream, chunk, 0x8000);
  return stream;
}

void OddBlockTests() {
  Bytes data(0x8000);
  std::mt19937 rng(9);
  for (auto& b : data) b = uint8_t(rng());
  XMemStream s;
  CHECK(s.Init(0x20000));
  for (const uint32_t odd : {1u, 3u, 301u, 0x4001u, 0x7FFFu}) {
    const Bytes stream = OddBlocks(data, odd);
    for (size_t cut : {size_t(0), size_t(1), size_t(2), size_t(odd), stream.size() / 2}) {
      s.Reset();
      const Run r = Decode(s, stream, Pieces(stream.size(), {cut}), {0x1000}, data.size());
      CHECK(r.bounded && r.out == data);
    }
  }
  std::printf("  odd uncompressed blocks: no padding byte read\n");
}

void HandBuiltTests() {
  Bytes data(0x8000 + 301);
  std::mt19937 rng(5);
  for (auto& b : data) b = uint8_t(rng());
  const Bytes stream = HandBuilt(data);
  XMemStream s;
  CHECK(!s.Init(0x30000) && !s.Init(0x4000) && !s.Init(0x400000));
  CHECK(s.Init(0x20000));
  // Every cut of the input into two calls, the output whole.
  for (size_t cut = 0; cut <= stream.size(); ++cut) {
    s.Reset();
    const Run r = Decode(s, stream, Pieces(stream.size(), {cut}), {0x10000}, data.size());
    CHECK(r.bounded && r.out == data);
    if (r.out != data) {
      std::printf("  cut at %zu\n", cut);
      break;
    }
  }
  // Every output block size from 0 to 600 bytes, then a few larger, the input whole.
  std::vector<uint32_t> sizes;
  for (uint32_t block = 1; block <= 600; ++block) sizes.push_back(block);
  for (uint32_t block : {0x7FFFu, 0x8000u, 0x8001u, 0x812Du, 0x812Eu}) sizes.push_back(block);
  for (uint32_t block : sizes) {
    s.Reset();
    const Run r = Decode(s, stream, {uint32_t(stream.size())}, {0, block}, data.size());
    CHECK(r.bounded && r.out == data);
  }
  // The input a byte a call and the output a byte a call.
  s.Reset();
  std::vector<uint32_t> ones(stream.size(), 1);
  CHECK(Decode(s, stream, ones, {1}, data.size()).out == data);
}

void CorruptTests() {
  Bytes data(0x8000 + 64, 0x5A);
  const Bytes stream = HandBuilt(data);
  XMemStream s;
  s.Init(0x20000);
  // A block type the format does not have: the chunk read whole, nothing written, the decoder reset.
  Bytes bad = stream;
  bad[2] = 0x80;
  bad[3] = 0x00;
  uint8_t out[0x10000];
  uint32_t got = sizeof(out), used = uint32_t(bad.size());
  const uint64_t failed = s.failed_chunks();
  s.Decompress(out, got, bad.data(), used);
  CHECK(used == bad.size());
  CHECK(got <= sizeof(out));
  CHECK(s.failed_chunks() > failed);
  // A frame over 32 KiB: no output, read whole.
  s.Reset();
  Bytes big = {0xFF, 0x90, 0x00, 0x00, 0x04, 1, 2, 3, 4};
  got = sizeof(out), used = uint32_t(big.size());
  s.Decompress(out, got, big.data(), used);
  CHECK(got == 0 && used == big.size());
  // A frame of 0 bytes: no output, read whole.
  Bytes zero = {0xFF, 0x00, 0x00, 0x00, 0x02, 0, 0};
  got = sizeof(out), used = uint32_t(zero.size());
  s.Decompress(out, got, zero.data(), used);
  CHECK(got == 0 && used == zero.size());
  // Random bytes as a stream, cut and given out at random: never past what each call was given.
  std::mt19937 rng(9);
  for (int round = 0; round < 200; ++round) {
    Bytes junk = stream;
    for (int i = 0; i < 1 + round % 8; ++i) junk[rng() % junk.size()] = uint8_t(rng());
    s.Reset();
    std::vector<size_t> cuts;
    for (int i = 0; i < 4; ++i) cuts.push_back(rng() % junk.size());
    std::sort(cuts.begin(), cuts.end());
    const Run r = Decode(s, junk, Pieces(junk.size(), cuts), {uint32_t(rng() % 0x9000), 0x3000}, data.size() + 0x10000);
    CHECK(r.bounded);
  }
  // Clean again after a reset.
  s.Reset();
  CHECK(Decode(s, stream, {uint32_t(stream.size())}, {0x10000}, data.size()).out == data);
}

// The one-shot form: the chunks of a stream and 5 bytes more, whole; chunks the title's walk would leave refused.
void WholeTests() {
  Bytes data(0x8000 + 64, 0x5A);
  for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(i * 7 + (i >> 9));
  Bytes stream = HandBuilt(data);
  stream.insert(stream.end(), 5, 0);
  const uint32_t n = uint32_t(stream.size());
  uint32_t size = 1;
  CHECK(XMemDecompressedSize(stream.data(), n, size) && size == data.size());
  Bytes out(data.size() + 1, 0xEE);
  CHECK(XMemDecompressWhole(0x20000, out.data(), stream.data(), n));
  CHECK(Bytes(out.begin(), out.end() - 1) == data && out.back() == 0xEE);
  const AllocCounts before = ThreadAllocations();
  CHECK(XMemDecompressWhole(0x20000, out.data(), stream.data(), n));
  CHECK((ThreadAllocations() - before).count == 0);
  for (uint32_t small = 0; small <= 5; ++small) CHECK(XMemDecompressedSize(stream.data(), small, size) && size == 0);
  CHECK(!XMemDecompressedSize(stream.data(), n - 1, size) && size == 0);
  CHECK(!XMemDecompressedSize(stream.data(), 6, size));
  CHECK(!XMemDecompressWhole(0x30000, out.data(), stream.data(), n));
  CHECK(!XMemDecompressWhole(0x4000, out.data(), stream.data(), n));
  Bytes bad = stream;
  bad[2] = 0x80;
  bad[3] = 0x00;
  CHECK(!XMemDecompressWhole(0x20000, out.data(), bad.data(), n));
  CHECK(XMemDecompressWhole(0x20000, out.data(), stream.data(), n));
}

void RegistryTests() {
  XMemStreams streams;
  CHECK(!streams.Create(0x1000, 0x30000));
  XMemStream* a = streams.Create(0x1000, 0x20000);
  XMemStream* b = streams.Create(0x2000, 0x8000);
  CHECK(a && b && a != b && streams.size() == 2);
  CHECK(streams.Find(0x1000) == a && streams.Find(0x2000) == b && !streams.Find(0x3000));
  streams.Destroy(0x1000);
  CHECK(!streams.Find(0x1000) && streams.size() == 1);
  // A new context reuses the forgotten stream: no allocation.
  const AllocCounts before = ThreadAllocations();
  XMemStream* c = streams.Create(0x3000, 0x20000);
  CHECK(c == a);
  streams.Destroy(0x3000);
  CHECK(streams.Create(0x3000, 0x20000) == a);
  CHECK((ThreadAllocations() - before).count == 0);
  // The same context made again: its stream restarts.
  CHECK(streams.Create(0x3000, 0x20000) == a && streams.size() == 2);
  streams.Reset();
  CHECK(streams.size() == 0 && !streams.Find(0x2000));
}

#if defined(_WIN32)
struct Case {
  const char* name;
  Bytes data;
  Stream stream;
};

std::vector<Case> Cases() {
  std::vector<Case> cases;
  const auto add = [&](const char* name, Bytes data) {
    Stream stream = Compress(data, 17);
    if (stream.bytes.empty()) {
      std::printf("  %s: the host encoder failed\n", name);
      ++g_failures;
      return;
    }
    std::printf("  %s: %zu bytes, %zu chunks, %zu CAB padding bytes taken out\n", name, stream.bytes.size(),
                stream.offsets.size() - 1, stream.pads);
    cases.push_back({name, std::move(data), std::move(stream)});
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

void CabTests() {
  const std::vector<Case> cases = Cases();
  XMemStream s;
  s.Init(0x20000);
  std::mt19937 rng(11);
  for (const Case& c : cases) {
    const size_t n = c.stream.bytes.size();
    s.Reset();
    CHECK(Decode(s, c.stream.bytes, {uint32_t(n)}, {uint32_t(c.data.size() + 1)}, c.data.size()).out == c.data);
    // Every cut within 8 bytes of each chunk header (inside the 2- or 5-byte header among them).
    std::vector<size_t> cuts;
    for (size_t o : c.stream.offsets) {
      for (size_t d = 0; d <= 16; ++d) {
        if (o + d >= 8) cuts.push_back(o + d - 8);
      }
    }
    for (size_t cut : cuts) {
      s.Reset();
      const Run r = Decode(s, c.stream.bytes, Pieces(n, {cut}), {0x20000}, c.data.size());
      CHECK(r.bounded && r.out == c.data);
      if (r.out != c.data) {
        std::printf("  %s: cut at %zu\n", c.name, cut);
        break;
      }
    }
    // 32 KiB reads as the title makes them, output blocks of random sizes.
    for (int round = 0; round < 40; ++round) {
      std::vector<size_t> reads;
      for (size_t at = 0x8000; at < n; at += 0x8000) reads.push_back(at);
      for (int i = 0; i < round % 6; ++i) reads.push_back(rng() % n);
      std::sort(reads.begin(), reads.end());
      std::vector<uint32_t> blocks;
      for (int i = 0; i < 64; ++i) {
        const uint32_t kind = rng() % 6;
        blocks.push_back(kind == 0 ? 0 : kind == 1 ? 1 : kind == 2 ? 0x8000 : kind == 3 ? rng() % 64 : rng() % 0x30000);
      }
      blocks.push_back(0x10000);
      s.Reset();
      const Run r = Decode(s, c.stream.bytes, Pieces(n, reads), blocks, c.data.size());
      CHECK(r.bounded && r.out == c.data);
      if (r.out != c.data) {
        std::printf("  %s: round %d\n", c.name, round);
        break;
      }
    }
  }
  // Every cut of the small streams.
  for (const Case& c : cases) {
    if (c.stream.bytes.size() > 4000) continue;
    for (size_t cut = 0; cut <= c.stream.bytes.size(); ++cut) {
      s.Reset();
      CHECK(Decode(s, c.stream.bytes, Pieces(c.stream.bytes.size(), {cut}), {7, 0x9000}, c.data.size()).out == c.data);
    }
  }
}

// Two streams through two contexts, their calls interleaved on one thread, then each on its own thread at once.
void TwoContextTests() {
  const std::vector<Case> cases = Cases();
  const Case& a = cases[0];
  const Case& b = cases[2];
  {
    XMemStream sa, sb;
    sa.Init(0x20000), sb.Init(0x20000);
    Bytes oa(a.data.size()), ob(b.data.size());
    size_t ia = 0, ib = 0, wa = 0, wb = 0;
    std::mt19937 rng(3);
    while (ia < a.stream.bytes.size() || ib < b.stream.bytes.size() || wa < oa.size() || wb < ob.size()) {
      const auto step = [&](XMemStream& s, const Bytes& in, size_t& i, Bytes& out, size_t& w) {
        uint32_t used = std::min<uint32_t>(uint32_t(in.size() - i), 1 + rng() % 0x9000);
        uint32_t got = std::min<uint32_t>(uint32_t(out.size() - w), rng() % 0x6000);
        s.Decompress(out.data() + w, got, in.data() + i, used);
        i += used, w += got;
      };
      step(sa, a.stream.bytes, ia, oa, wa);
      step(sb, b.stream.bytes, ib, ob, wb);
    }
    CHECK(oa == a.data && ob == b.data);
  }
  for (int round = 0; round < 4; ++round) {
    bool same_a = true, same_b = true;
    const auto work = [](const Case& c, bool& same, uint32_t seed) {
      XMemStream s;
      s.Init(0x20000);
      std::mt19937 rng(seed);
      for (int i = 0; i < 20; ++i) {
        std::vector<size_t> reads;
        for (size_t at = 0x8000; at < c.stream.bytes.size(); at += 0x8000) reads.push_back(at - rng() % 64);
        s.Reset();
        same = same && Decode(s, c.stream.bytes, Pieces(c.stream.bytes.size(), reads), {uint32_t(rng() % 0x20000), 0x8000},
                              c.data.size()).out == c.data;
      }
    };
    std::thread ta(work, std::cref(a), std::ref(same_a), 100 + round);
    std::thread tb(work, std::cref(b), std::ref(same_b), 200 + round);
    ta.join(), tb.join();
    CHECK(same_a && same_b);
  }
}

// A stream cut off partway, reset, then another stream whole: the second as if first; and no allocation once warm.
void ResetTests() {
  const std::vector<Case> cases = Cases();
  XMemStream s;
  s.Init(0x20000);
  Bytes out(0x40000);
  for (size_t i = 0; i < cases.size(); ++i) {
    const Case& first = cases[i];
    const Case& second = cases[(i + 1) % cases.size()];
    s.Reset();
    uint32_t got = 777, used = uint32_t(first.stream.bytes.size() / 2 + 3);
    s.Decompress(out.data(), got, first.stream.bytes.data(), used);
    s.Reset();
    CHECK(s.fresh());
    CHECK(Decode(s, second.stream.bytes, {uint32_t(second.stream.bytes.size())}, {0x8000}, second.data.size()).out ==
          second.data);
  }
  const Case& c = cases[0];
  const AllocCounts before = ThreadAllocations();
  for (int i = 0; i < 3; ++i) {
    s.Reset();
    size_t at = 0, w = 0;
    while (at < c.stream.bytes.size()) {
      uint32_t used = std::min<uint32_t>(0x8000, uint32_t(c.stream.bytes.size() - at)), got = 0x8000;
      if (w + got > out.size()) w = 0;
      s.Decompress(out.data() + w, got, c.stream.bytes.data() + at, used);
      at += used, w += got;
    }
  }
  CHECK((ThreadAllocations() - before).count == 0);
}

// sys_xmem_stream_tests --bench: the stream's speed by kind of data, 32 KiB reads into one destination (as a title
// streams a resource), a reset before each stream, and the host allocations a stream; beside it the decoder alone on
// the same chunks (LDIDecompress's work), so the stream's own cost shows.
void Bench() {
  using Clock = std::chrono::steady_clock;
  const std::vector<Case> cases = Cases();
  std::printf("XMemDecompressStream by stream: kind, bytes, MB/s (median of 7), the decoder alone, allocations a stream\n");
  Bytes out(0x50000), frame(0x8000);
  for (const Case& c : cases) {
    XMemStream s;
    s.Init(0x20000);
    LzxDecoder decoder;
    decoder.Init(17);
    decoder.set_odd_block_padding(false);
    uint32_t alone_failed = 0;
    const uint32_t streams = uint32_t(std::max<size_t>(1, (16u << 20) / c.data.size()));
    std::vector<double> rates, alone;
    rates.reserve(7), alone.reserve(7);
    AllocCounts spent{};
    for (int pass = 0; pass < 7; ++pass) {
      const AllocCounts before = ThreadAllocations();
      auto start = Clock::now();
      for (uint32_t k = 0; k < streams; ++k) {
        s.Reset();
        size_t at = 0, w = 0;
        while (at < c.stream.bytes.size()) {
          uint32_t used = std::min<uint32_t>(0x8000, uint32_t(c.stream.bytes.size() - at));
          uint32_t got = uint32_t(out.size() - w);
          s.Decompress(out.data() + w, got, c.stream.bytes.data() + at, used);
          at += used, w += got;
          if (w > out.size() - 0x10000) w = 0;
        }
      }
      rates.push_back(double(c.data.size()) * streams / std::chrono::duration<double>(Clock::now() - start).count() / 1e6);
      spent = ThreadAllocations() - before;
      start = Clock::now();
      for (uint32_t k = 0; k < streams; ++k) {
        decoder.Reset();
        for (size_t i = 0; i + 1 < c.stream.offsets.size(); ++i) {
          const uint8_t* p = c.stream.bytes.data() + c.stream.offsets[i];
          const uint32_t header = p[0] == 0xFF ? 5 : 2;
          const uint32_t f = header == 5 ? uint32_t(p[1]) << 8 | p[2] : 0x8000;
          const uint32_t size = uint32_t(c.stream.offsets[i + 1] - c.stream.offsets[i]) - header;
          alone_failed += !decoder.Decompress(p + header, size, frame.data(), f);
        }
      }
      alone.push_back(double(c.data.size()) * streams / std::chrono::duration<double>(Clock::now() - start).count() / 1e6);
    }
    std::sort(rates.begin(), rates.end());
    std::sort(alone.begin(), alone.end());
    std::printf("  %-15s %8zu  %7.1f MB/s  alone %7.1f MB/s  %.2f allocations, %.0f bytes a stream\n", c.name,
                c.data.size(), rates[3], alone[3], double(spent.count) / streams, double(spent.bytes) / streams);
    CHECK(alone_failed == 0);
  }
}
#endif

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
  if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) {
    Bench();
    return 0;
  }
#else
  (void)argc, (void)argv;
#endif
  HandBuiltTests();
  OddBlockTests();
  CorruptTests();
  WholeTests();
  RegistryTests();
#if defined(_WIN32)
  CabTests();
  TwoContextTests();
  ResetTests();
#endif
  if (g_failures) {
    std::printf("sys_xmem_stream_tests: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("sys_xmem_stream_tests: all passed\n");
  return 0;
}
