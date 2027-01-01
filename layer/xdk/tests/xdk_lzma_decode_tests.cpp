// The LZMA SDK's LzmaDec_DecodeReal (any360/xdk/lzma.h) against the title's own function (tools/xdk_title_models.py, from
// its generated code): the same r3 and every byte of the structure, the probabilities, the dictionary and the input, on
//   streams made symbol by symbol (every kind of symbol, every literal and position setting), whole, stopped at a limit,
//   cut, corrupted, with the end marker; whole ones must also give the bytes that were encoded;
//   the input at the end of the dictionary (in place), clear of the output or overtaken by it;
//   states and probabilities at random.
// The title's frame: r14-r31 and the return address below r1, the limit at r1 + 28.
// Control: the native stopped one byte before.
// Run: xdk_lzma_decode_tests <title>   (77: the title has none here)
#define NOMINMAX
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <random>

#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) std::abort()
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "xdk_lzma_decode_models.h"
#include "xdk_lzma_streams.h"
#include "xdk_test.h"

namespace {

namespace lz = any360::xdk::lzma;
using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
using xdk_lzma::Encoder;

constexpr uint32_t kDecoder = 0x40001000, kProbs = 0x40010000, kProbsSize = 0x620000, kDic = 0x41000000,
                   kDicSize = 0x100000, kInput = 0x42000000, kInputSize = 0x200000, kStackLow = 0x43000000,
                   kStackSize = 0x10000, kTop = kStackLow + 0x8000;
constexpr uint32_t kStatesTable = 0x83E1BB4C;  // Far Cry 3's literal states, which its code reads

Memory g_title, g_native;
std::mt19937_64 g_rng(29);
uint32_t Random(uint32_t n) { return uint32_t(g_rng() % n); }

void Put(const Memory& m, uint32_t at, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(m.Host(at), &v, 4);
}
uint32_t Get(const Memory& m, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, m.Host(at), 4);
  return __builtin_bswap32(v);
}
bool Reserve(Memory& m) {
  m.base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100000000ull, MEM_RESERVE, PAGE_NOACCESS));
  if (!m.base) return false;
  const uint32_t ranges[][2] = {{0x40000000, 0x2000}, {kProbs, kProbsSize}, {kDic, kDicSize}, {kInput, kInputSize},
                                {kStackLow, kStackSize}, {kStatesTable & ~0xFFFu, 0x1000}};
  for (const auto& r : ranges)
    if (!VirtualAlloc(m.Host(r[0]), r[1], MEM_COMMIT, PAGE_READWRITE)) return false;
  std::memcpy(m.Host(kStatesTable), lz::kLiteralNext, lz::kStates);
  return true;
}

struct Case {
  uint32_t lc = 3, lp = 0, pb = 2, dic_size = 0, limit = 0, probs_filled = 0;
  std::vector<uint8_t> input;  // from the byte before the code
  bool in_place = false;       // the input ends where the dictionary ends
};
// Both sides as LzmaDecode leaves them for its one call.
void SetUp(const Case& c) {
  const uint32_t count = lz::Probs(c.lc, c.lp), bytes = uint32_t(c.input.size());
  const uint32_t in = c.in_place ? kDic + c.dic_size - bytes : kInput + Random(16);
  const uint32_t code = bytes >= 5 ? c.input[1] << 24 | c.input[2] << 16 | c.input[3] << 8 | c.input[4] : 0;
  const uint32_t words[][2] = {{lz::kLc, c.lc}, {lz::kLp, c.lp}, {lz::kPb, c.pb}, {12, uint32_t(g_rng())},
                               {lz::kProbs, kProbs}, {lz::kDic, kDic}, {lz::kBuf, in + (bytes < 5 ? bytes : 5)},
                               {lz::kRange, 0xFFFFFFFF}, {lz::kCode, code}, {lz::kDicPos, 0}, {lz::kDicSize, c.dic_size},
                               {lz::kProcessed, 0}, {lz::kCheckDicSize, 0}, {lz::kState, 0}, {lz::kReps, 1},
                               {lz::kReps + 4, 1}, {lz::kReps + 8, 1}, {lz::kReps + 12, 1}, {72, uint32_t(g_rng())},
                               {lz::kBufEnd, in + bytes}};
  const uint64_t fill = g_rng();
  for (const Memory* m : {&g_title, &g_native}) {
    for (const auto& w : words) Put(*m, kDecoder + w[0], w[1]);
    for (uint32_t i = 0; i < count; ++i) m->Host(kProbs)[2 * i] = 4, m->Host(kProbs)[2 * i + 1] = 0;
    std::memset(m->Host(kDic), int(fill & 0xFF), c.dic_size + 64);
    std::memcpy(m->Host(in), c.input.data(), bytes);
  }
}

struct Seen {
  bool same = false, declined = false;
  uint32_t r3 = 0, reached = 0;
};
Seen Run(const TitleModel& model, const Case& c, uint32_t native_limit) {
  Ctx title;
  title.r1.u64 = kTop, title.r3.u64 = kDecoder, title.r4.u64 = c.limit;
  uint64_t r3 = 0;
  Seen seen;
  seen.declined = any360::xdk::LzmaDecodeReal(g_native, {kDecoder, native_limit}, r3) == any360::xdk::LzmaOutcome::kDeclined;
  if (seen.declined) return seen;
  for (int n = 14; n <= 31; ++n) title.Gpr(n).u64 = 0x0101010100000000ull + uint32_t(n);
  title.lr = 0x82001234;
  model.run(title, g_title);
  CHECK(Get(g_title, kTop + 28) == c.limit && Get(g_title, kTop - 8) == 0x82001234 && title.r12.u32 == 0x82001234);
  for (int n = 14; n <= 31; ++n) {
    const uint32_t at = kTop - 8 * (33 - n);
    CHECK(Get(g_title, at) == 0x01010101 && Get(g_title, at + 4) == uint32_t(n));
  }
  const uint32_t probs = 2 * lz::Probs(c.lc, c.lp) + 64;
  seen.r3 = title.r3.u32, seen.reached = Get(g_title, kDecoder + lz::kDicPos);
  seen.same = title.r3.u64 == r3 && !std::memcmp(g_title.Host(kDecoder), g_native.Host(kDecoder), 0x100) &&
              !std::memcmp(g_title.Host(kProbs), g_native.Host(kProbs), probs) &&
              !std::memcmp(g_title.Host(kDic), g_native.Host(kDic), c.dic_size + 64) &&
              !std::memcmp(g_title.Host(kInput), g_native.Host(kInput), c.input.size() + 64);
  if (!seen.same) std::memcpy(g_native.Host(kProbs), g_title.Host(kProbs), probs);
  return seen;
}

void Symbols(Encoder& e, uint32_t size, uint32_t kinds) {
  while (e.data.size() < size) {
    const uint32_t have = uint32_t(e.data.size()), room = size - have, kind = Random(8);
    const uint32_t length = Random(4) ? 2 + Random(8) : Random(2) ? 10 + Random(8) : 18 + Random(256);
    if (!have || kind < 3 || !(kinds >> kind & 1)) {
      e.Literal(uint8_t(Random(3) ? 'a' + Random(6) : Random(256)));
    } else if (kind == 3) {
      e.ShortRepeat();
    } else if (length > room) {
      e.Literal(uint8_t(Random(256)));
    } else if (kind < 6) {
      const uint32_t bits = Random(32 - uint32_t(__builtin_clz(have)));
      const uint32_t distance = 1 + Random(have < (2u << bits) ? have : 2u << bits);
      e.Match(distance, length);
    } else {
      const uint32_t which = Random(4);
      if (e.reps[which] <= have) e.Repeat(which, length);
    }
  }
}

struct Count {
  uint32_t calls = 0, declined = 0, different = 0, wrong_bytes = 0, r3 = 0;
};
void Print(const TitleModel& m, const char* what, const Count& c) {
  std::printf("RESULT|%s|%08X|LzmaDec_DecodeReal, %s|%u|%u declined|%u different|%u refused as bad data\n", m.title,
              m.address, what, c.calls, c.declined, c.different, c.r3);
}

void Streams(const TitleModel& model) {
  Count whole, stopped, cut, corrupted, marked, in_place, controls;
  for (uint32_t i = 0; i < 3000; ++i) {
    Case c;
    c.lc = Random(3) ? 3 : Random(9), c.lp = Random(3) ? 0 : Random(5), c.pb = Random(5);
    Encoder e(c.lc, c.lp, c.pb);
    const uint32_t size = i % 40 == 0 ? 60'000 + Random(40'000) : 1 + Random(3000);
    Symbols(e, size, Random(4) ? 0xFF : uint32_t(g_rng()));
    const bool marker = i % 5 == 0;
    if (marker) e.Marker();
    e.Finish();
    c.input = e.out, c.dic_size = c.limit = size + (marker ? 1 + Random(100) : 0);
    const auto run = [&](Count& count, const Case& of, uint32_t native_limit) {
      const Seen seen = Run(model, of, native_limit);
      ++count.calls, count.declined += seen.declined, count.different += !seen.declined && !seen.same;
      count.r3 += seen.r3 == 1;
      return seen;
    };
    SetUp(c);
    const Seen seen = run(marker ? marked : whole, c, c.limit);
    CHECK(seen.r3 == 0 && seen.reached == size && !std::memcmp(g_native.Host(kDic), e.data.data(), size));
    Case part = c;
    part.in_place = true;
    const uint32_t bytes = uint32_t(c.input.size()), margin = i % 2 ? Random(64) : bytes;
    part.dic_size = (size > bytes ? size : bytes) + margin;
    part.limit = size;
    SetUp(part);
    const Seen placed = run(in_place, part, part.limit);
    if (margin == bytes) CHECK(placed.reached == size && !std::memcmp(g_native.Host(kDic), e.data.data(), size));
    part = c;
    part.limit = 1 + Random(size);
    SetUp(part), run(stopped, part, part.limit);
    part = c;
    part.input.resize(Random(uint32_t(c.input.size()) + 1));
    SetUp(part), run(cut, part, part.limit);
    part = c;
    for (uint32_t n = 1 + Random(3); n; --n) part.input[1 + Random(uint32_t(part.input.size()) - 1)] = uint8_t(g_rng());
    SetUp(part), run(corrupted, part, part.limit);
    if (size < 64) continue;
    SetUp(c);
    const Seen control = Run(model, c, size - 1);
    ++controls.calls, controls.different += !control.same;
  }
  Print(model, "whole streams", whole);
  Print(model, "streams with the end marker", marked);
  Print(model, "stopped at a limit", stopped);
  Print(model, "input cut", cut);
  Print(model, "input corrupted", corrupted);
  Print(model, "input in the dictionary", in_place);
  Print(model, "control: one byte less", controls);
  for (const Count* c : {&whole, &marked, &stopped, &cut, &corrupted, &in_place}) CHECK(c->calls > 500 && !c->different && !c->declined);
  CHECK(controls.different == controls.calls);
}

// States no stream leads to, but which the native takes: probabilities, code, range, repeats, positions at random.
void States(const TitleModel& model) {
  Count count;
  for (uint32_t i = 0; i < 20000; ++i) {
    Case c;
    c.lc = Random(5), c.lp = Random(3), c.pb = Random(5);
    c.dic_size = 300 + Random(4000);
    c.input.resize(Random(1200));
    for (uint8_t& b : c.input) b = uint8_t(g_rng());
    SetUp(c);
    const uint32_t at = Random(c.dic_size);
    c.limit = at + 1 + Random(c.dic_size - at);
    const bool checked = Random(2);
    const uint32_t words[][2] = {
        {lz::kDicPos, at}, {lz::kCheckDicSize, checked ? 1 + Random(c.dic_size) : 0},
        {lz::kProcessed, checked ? uint32_t(g_rng()) : Random(at + 1)}, {lz::kState, Random(12)},
        {lz::kReps, 1 + Random(c.dic_size)}, {lz::kReps + 4, 1 + Random(c.dic_size)}, {lz::kReps + 8, 1 + Random(30)},
        {lz::kReps + 12, 1 + Random(3)}, {lz::kCode, uint32_t(g_rng())}, {lz::kRange, uint32_t(g_rng() >> Random(33))}};
    for (const Memory* m : {&g_title, &g_native})
      for (const auto& w : words) Put(*m, kDecoder + w[0], w[1]);
    if (Random(2)) {
      const uint32_t any = Random(2);
      for (uint32_t n = 0; n < lz::Probs(c.lc, c.lp); ++n) {
        const uint32_t p = any ? uint32_t(g_rng()) & 0xFFFF : 31 + Random(1987);
        for (const Memory* m : {&g_title, &g_native})
          m->Host(kProbs)[2 * n] = uint8_t(p >> 8), m->Host(kProbs)[2 * n + 1] = uint8_t(p);
      }
    }
    for (uint32_t n = 0; n < c.dic_size; ++n) g_title.Host(kDic)[n] = g_native.Host(kDic)[n] = uint8_t(g_rng());
    const Seen seen = Run(model, c, c.limit);
    ++count.calls, count.declined += seen.declined, count.different += !seen.declined && !seen.same, count.r3 += seen.r3 == 1;
  }
  Print(model, "states at random", count);
  CHECK(!count.different && !count.declined);
}

void Declines() {
  Case c;
  c.input.assign(64, 0), c.dic_size = c.limit = 100;
  const uint32_t words[][2] = {{lz::kLc, 9}, {lz::kLp, 5}, {lz::kPb, 5}, {lz::kState, 12}, {lz::kReps, 0},
                               {lz::kReps + 12, 101}, {lz::kDicPos, 100}, {lz::kDicSize, 99}, {lz::kCheckDicSize, 101},
                               {lz::kProcessed, 1}, {lz::kBufEnd, kInput}, {lz::kProbs, kDic + 50},
                               {lz::kProbs, 0x7F000000}, {lz::kDic, 0xFFFFFFF0}, {lz::kDic, kDecoder},
                               {lz::kProbs, kProbs + 1}};
  for (const auto& w : words) {
    SetUp(c);
    Put(g_native, kDecoder + w[0], w[1]);
    const std::vector<uint8_t> before(g_native.Host(kDecoder), g_native.Host(kDecoder) + 0x100);
    uint64_t r3 = 7;
    CHECK(any360::xdk::LzmaDecodeReal(g_native, {kDecoder, c.limit}, r3) == any360::xdk::LzmaOutcome::kDeclined && r3 == 7);
    CHECK(!std::memcmp(before.data(), g_native.Host(kDecoder), 0x100) &&
          !std::memcmp(g_title.Host(kDic), g_native.Host(kDic), 164));
  }
}

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "";
  uint32_t found = 0;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if (*title && std::strcmp(title, m->title)) continue;
    if (!found++ && (!Reserve(g_title) || !Reserve(g_native))) return 1;
    Streams(*m);
    States(*m);
  }
  if (!found) {
    std::printf("xdk_lzma_decode_tests: no function of %s here\n", title);
    return 77;
  }
  Declines();
  return xdk_test::Finish("xdk_lzma_decode_tests");
}
