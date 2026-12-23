// End to end, one build a binary: zlib 1.2.3's inflate_fast as Any360 has it (any360/xdk/zlib_123.h) against a title's
// own (its recompiled statements made into a model by tools/ppc_model.py at build time, run through the PowerPC ABI),
// every byte of the memory compared, the stack below r1 included:
// - the function alone: calls as inflate() makes them, distances too far back, tables with corrupted entries;
// - inside the title's own inflate(), after each of its calls: streams of stored, fixed and dynamic blocks taken whole
//   and in parts as the titles do (one call with Z_FINISH, input or output a few bytes at a time, one output buffer used
//   again, decoding in front of its own input), and corrupted streams. The return codes, the callee-saved registers and
//   the bytes decoded too.
//
//   xdk_zlib_123_builds_tests_<title>_<address> <image> [bench [runs]]
// With `bench`: a call's time on three mixes of symbols and seven sizes (0: the end of the block at once), the title's, the native's and the lower bound
// (xdk_zlib_123_floor.h).
#include <immintrin.h>

#include <chrono>
#include <string>

#include "any360/xdk/zlib_123_reference.h"
#include "xdk_bench.h"
#include "xdk_test.h"
#include "xdk_zlib_123_floor.h"
#include "xdk_zlib_123_inflate.h"

namespace {

using namespace xdk_zlib123;

uint64_t g_alone = 0, g_streams = 0, g_calls = 0;

bool Inside(uint32_t address, uint32_t size) { return address < kArena && kArena - address >= size; }

void Fill(Side& a, Side& b, uint32_t at, uint32_t size, uint32_t seed) {
  std::mt19937 rng(seed);
  for (uint32_t i = 0; i < size; i += 4) {
    const uint32_t v = rng();
    std::memcpy(a.m.Host(at + i), &v, 4);
  }
  std::memcpy(b.m.Host(at), a.m.Host(at), size);
}

void Alone(Side& native, Side& own, Side& model, const Call& c, bool valid) {
  for (Side* s : {&native, &own, &model}) Place(s->m, c, kBuild.value_first);
  // The model says whether the call ends inside the memory.
  if (!xdk::reference::InflateFast123(model.m, kStream, Start(c), kStackPointer, kBuild, Inside)) {
    CHECK(!valid);
    // Bring the model's memory back.
    std::memcpy(model.m.Host(0), native.m.Host(0), kArena);
    return;
  }
  Stream n(native, true), o(own, false);
  for (Stream* s : {&n, &o}) {
    s->Registers();
    s->ctx.r1.u64 = kStackPointer, s->ctx.r3.u64 = kStream, s->ctx.r4.u64 = Start(c);
  }
  const uint64_t declined = g_fast_declined;
  BoundFast(n.ctx, native.m);
  XDK_ZLIB_WHOLE::XDK_ZLIB_FAST(o.ctx, own.m);
  if (valid) CHECK(g_fast_declined == declined);
  ++g_alone;
  const bool same = std::memcmp(native.m.Host(0), own.m.Host(0), kArena) == 0;
  CHECK(same);
  CHECK(n.ctx.r12.u32 == o.ctx.r12.u32);
  // The model against the title's, but for the registers below r1.
  CHECK(std::memcmp(model.m.Host(0), own.m.Host(0), kStackPointer - 144) == 0);
  std::memcpy(model.m.Host(0), own.m.Host(0), kArena);
  if (!same) std::memcpy(native.m.Host(0), own.m.Host(0), kArena);
}

enum class Way { kWhole, kParts, kOneBuffer, kInPlace };

void Whole(Side& native, Side& own, const std::vector<uint8_t>& stream, const std::vector<uint8_t>& plain, bool raw,
           Way way, bool valid, std::mt19937& rng) {
  ++g_streams;
  Side* const sides[] = {&native, &own};
  Stream n(native, true), o(own, false);
  Stream* const both[] = {&n, &o};
  const uint32_t room = uint32_t(plain.size()) + 300, size = uint32_t(stream.size());
  const uint32_t in_place = kOut + 65536;
  for (Side* s : sides) {
    std::memset(s->m.Host(kOut), 0xA5, std::min(kMost, room + 65536 + size));
    std::memcpy(s->m.Host(way == Way::kInPlace ? in_place : kIn), stream.data(), size);
  }
  for (Stream* s : both) CHECK(s->Init(raw) == 0);
  const uint32_t in_part = rng() % 3 ? 1 + rng() % 5000 : 1 + rng() % 20;
  const uint32_t out_part = rng() % 4 ? 258 + rng() % 9000 : 1 + rng() % 600;
  const uint32_t flush = way == Way::kWhole ? 4 : rng() % 3;
  uint32_t given = 0, stuck = 0;
  std::vector<uint8_t> got;
  int32_t code = 0;
  for (uint32_t calls = 0; calls < 100000; ++calls) {
    uint32_t out = kOut, out_room = room;
    if (way == Way::kWhole) {
      for (Stream* s : both) s->Set(0, kIn), s->Set(4, size), s->Set(12, kOut), s->Set(16, room);
    } else if (way == Way::kInPlace) {
      // The output runs up to the input's next byte (Crackdown's loader).
      if (!calls) {
        for (Stream* s : both) s->Set(0, in_place), s->Set(4, size), s->Set(12, kOut);
      }
      out = o.Field(12), out_room = o.Field(0) - out;
      for (Stream* s : both) s->Set(16, out_room);
    } else {
      if (o.Field(4) == 0 && given < size) {
        const uint32_t part = std::min(size - given, in_part);
        for (Stream* s : both) s->Set(0, kIn + given), s->Set(4, part);
        given += part;
      }
      out = way == Way::kOneBuffer ? kOut : kOut + uint32_t(got.size());
      out_room = way == Way::kOneBuffer ? out_part : std::min(out_part, room - uint32_t(got.size()));
      for (Stream* s : both) s->Set(12, out), s->Set(16, out_room);
    }
    const uint32_t in_before = o.Field(4);
    const int32_t a = n.Inflate(flush);
    code = o.Inflate(flush);
    ++g_calls;
    CHECK(a == code);
    CHECK(n.RegistersKept() && o.RegistersKept());
    const bool same = std::memcmp(native.m.Host(kRegion), own.m.Host(kRegion), kSmall) == 0 &&
                      std::memcmp(native.m.Host(out), own.m.Host(out), std::min(out_room, 1u << 20)) == 0;
    CHECK(same);
    if (!same) return;
    const uint32_t wrote = out_room - o.Field(16);
    got.insert(got.end(), own.m.Host(out), own.m.Host(out) + wrote);
    stuck = wrote || in_before != o.Field(4) ? 0 : stuck + 1;
    if (code == 1 || (code != 0 && code != -5) || way == Way::kWhole || stuck > 2 || got.size() > plain.size() + 200) break;
  }
  if (valid) {
    CHECK(code == 1);
    CHECK(got == plain);
  }
}

struct Mix {
  const char* name;
  uint32_t literals;
};

// Nanoseconds a tick of the processor's counter, which steady_clock's 100 ns are too coarse beside.
double TickNs() {
  const auto start = std::chrono::steady_clock::now();
  const uint64_t ticks = __rdtsc();
  while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(50)) {
  }
  const uint64_t spent = __rdtsc() - ticks;
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / double(spent);
}
uint64_t Tick() {
  unsigned aux;
  _mm_lfence();
  const uint64_t t = __rdtscp(&aux);
  _mm_lfence();
  return t;
}

double Median(std::vector<double>& v) {
  std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
  return v[v.size() / 2];
}

// Sixteen calls a shape, so that no branch predictor learns one by heart; each side's best median over the runs.
int Bench(Side& native, Side& own, int runs) {
  uint64_t sink = 0;
  const double tick = TickNs();
  for (const Mix& mix : {Mix{"mostly literals", 90}, Mix{"half matches", 50}, Mix{"mostly matches", 15}}) {
    std::printf("zlib 1.2.3 inflate_fast, %s (symbols), ns a call: %s, recompiled -> native | the chain of lookups alone\n",
                mix.name, XDK_ZLIB_TITLE);
    for (uint32_t symbols : {0u, 1u, 2u, 8u, 64u, 512u, 4096u}) {
      std::mt19937 rng(0x2026 + mix.literals);
      CallShape shape;
      shape.symbols = symbols, shape.literal_share = mix.literals;
      std::vector<Call> calls;
      while (calls.size() < 16) calls.push_back(MakeCall(rng, shape));
      double best[4] = {1e30, 1e30, 1e30, 1e30}, bytes = 0, lookups = 0;
      const int batches = int(std::clamp(20000u / std::max(symbols, 1u), 8u, 2500u));
      for (int r = 0; r < runs; ++r) {
        for (int side = 0; side < 4; ++side) {  // the native, the title's, a call alone, the chain of lookups
          Side& s = side == 1 ? own : native;
          std::vector<double> ns;
          for (int k = 0; k < batches; ++k) {
            double total = 0, wrote = 0, looked = 0;
            for (const Call& c : calls) {
              Place(s.m, c, kBuild.value_first);
              const uint32_t from = Get32(s.m, kStream + 12);
              const Chain chain = side == 3 ? PlanChain(s.m, kBuild.value_first) : Chain{};
              Stream t(s, side == 0);
              t.Registers();
              t.ctx.r1.u64 = kStackPointer, t.ctx.r3.u64 = kStream, t.ctx.r4.u64 = Start(c);
              const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
              const uint64_t start = Tick();
              if (side == 0) {
                BoundFast(t.ctx, s.m);
              } else if (side == 1) {
                XDK_ZLIB_WHOLE::XDK_ZLIB_FAST(t.ctx, s.m);
              } else if (side == 3) {
                sink += RunChain<kBuild.value_first>(chain);
              }
              total += double(Tick() - start) * tick;
              if (side == 0) {
                const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
                xdk_bench::Allocated& a = xdk_bench::g_allocated;
                ++a.calls, a.bytes += spent.bytes, a.count += spent.count;
                a.max_bytes_a_call = std::max(a.max_bytes_a_call, double(spent.bytes));
                wrote += Get32(s.m, kStream + 12) - from;
              }
              looked += double(chain.lookups.size());
            }
            ns.push_back(total / double(calls.size()));
            if (side == 0) bytes = wrote / double(calls.size());
            if (side == 3) lookups = looked / double(calls.size());
          }
          best[side] = std::min(best[side], Median(ns));
        }
      }
      // The clock's own time is in every side: off all of them.
      const double clock = best[2], ours = best[0] - clock, title = best[1] - clock, chain = best[3] - clock;
      std::printf("%8u | %8.1f -> %8.1f (%5.2fx) | %8.1f | %.3f -> %.3f ns a byte, %.0f bytes, %.0f lookups\n",
                  symbols, title, ours, title / ours, chain, bytes ? title / bytes : 0, bytes ? ours / bytes : 0, bytes, lookups);
    }
  }
  xdk_bench::g_sink = uint32_t(sink);
  std::printf("clock and loop taken off every time\n");
  xdk_bench::PrintAllocated("xdk_zlib_123_bench");
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  Side native, own;
  if (argc < 2 || !native.Load(argv[1]) || !own.Load(argv[1])) {
    std::printf("no image\n");
    return 1;
  }
  if (argc > 2 && std::string(argv[2]) == "bench") return Bench(native, own, argc > 3 ? std::atoi(argv[3]) : 3);
  std::mt19937 rng(0x1231);
  {
    Side model;
    Fill(native, own, 0, kArena, 5);
    std::memcpy(model.m.Host(0), own.m.Host(0), kArena);
    for (int i = 0; i < 1500; ++i) Alone(native, own, model, MakeCall(rng, RandomShape(rng, i % 6 == 0)), true);
    for (int i = 0; i < 1500; ++i) {
      Call c = MakeCall(rng, RandomShape(rng, false));
      Corrupt(rng, c);
      Alone(native, own, model, c, false);
    }
  }
  CHECK(g_alone > 2300);
  Fill(native, own, kRegion, kSmall, 6);
  g_fast_calls = g_fast_declined = 0;
  for (int i = 0; i < 260; ++i) {
    const uint32_t size = i % 10 == 0 ? 60000 + rng() % 90000 : 1 + rng() % 12000;
    const std::vector<Token> tokens = i % 3 == 0 ? RandomTokens(rng, 1 + size / 30, rng() % 101)
                                                 : Tokens(Text(rng, size), rng() % 2 ? 32768 : 1 + rng() % 5000);
    const std::vector<uint8_t> plain = Expand(tokens);
    const bool raw = rng() % 2 == 0;
    std::vector<uint8_t> stream = Deflate(tokens, rng, Blocks(rng() % 5), rng() % 2 ? 16384 : 1 + rng() % 3000, !raw);
    const bool corrupted = i % 5 == 4;
    if (corrupted) {
      for (uint32_t k = 1 + rng() % 3; k; --k) stream[rng() % stream.size()] ^= uint8_t(1u << (rng() % 8));
    }
    Way way = Way(rng() % 4);
    if (way == Way::kInPlace && (plain.size() > 60000 || corrupted)) way = Way::kParts;
    Whole(native, own, stream, plain, raw, way, !corrupted, rng);
    if (xdk_test::g_failures > 20) break;
  }
  CHECK(g_fast_calls > 500 && g_fast_declined == 0);
  std::printf("%s: inflate_fast: %llu calls alone, %llu inside inflate() (%llu declined); %llu streams in %llu calls of "
              "inflate()\n",
              XDK_ZLIB_TITLE, (unsigned long long)g_alone, (unsigned long long)g_fast_calls,
              (unsigned long long)g_fast_declined, (unsigned long long)g_streams, (unsigned long long)g_calls);
  return xdk_test::Finish("xdk_zlib_123_builds_tests " XDK_ZLIB_TITLE);
}
