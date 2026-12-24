// XAudio's XMA submit through its binding (any360/host/xdk_natives.h, XAudioXmaSubmit) with the runtime's MMIO
// handler and a stand-in decoder on the XMA registers that, like the runtime's (XmaDecoder::WriteRegister), decodes a
// kicked context there and then: the context's first byte moves on by one at each kick. The title's own function is a
// stand-in that runs the model (any360/xdk/xaudio_xma.h) and makes its register writes through the MMIO handler, as
// the recompiled code does (CheckStore).
//
// Native mode: each context kicked once, its bytes the entry's moved on once. Verify mode: 0 different when the title's
// code does what the native does; 1 when it writes another byte, another register value, its writes in another order
// or one write fewer; in every case each context the title's code kicks reaches the decoder once, after both sides,
// and the title's result stands (the contexts as its code left them, moved on once by the decoder).
// Run: host_xdk_xaudio_xma_verify_tests
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <utility>
#include <vector>

#include <rex/system/mmio_handler.h>

#include "any360/host/xdk_natives.h"

namespace {

int g_failures = 0;
long g_checks = 0;
#define CHECK(condition)                                                              \
  do {                                                                                \
    ++g_checks;                                                                       \
    if (!(condition)) {                                                               \
      if (g_failures < 20) std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                                                   \
    }                                                                                 \
  } while (0)

using namespace any360::host::rexglue::xdk;
namespace ax = any360::xdk;

constexpr uint32_t kArena = 0x40000000u, kSize = 0x40000u;
constexpr uint32_t kList = kArena, kEntries = kArena + 0x100, kContexts = kArena + 0x10000, kStack = kArena + 0x30000;
constexpr uint32_t kMaxEntries = 40;
std::vector<uint8_t> g_arena(kSize);

uint8_t* At(uint32_t address) { return g_arena.data() + (address - kArena); }
void Put32(uint32_t address, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(At(address), &v, 4);
}
void Put16(uint32_t address, uint16_t v) {
  v = std::byteswap(v);
  std::memcpy(At(address), &v, 2);
}

// The stand-in decoder: a kick moves the kicked context's first byte on by one (the context index -> its address).
uint32_t g_context_of[128] = {};
std::vector<uint32_t> g_kicked;  // context indexes, in the order they reached the decoder
uint32_t DecoderRead(void*, void*, uint32_t) { return 0; }
void DecoderWrite(void*, void*, uint32_t address, uint32_t value) {
  const uint32_t r = (address & 0xFFFF) / 4;
  constexpr uint32_t kKick0 = (ax::kXAudioXmaKickRegister & 0xFFFF) / 4;
  if (r < kKick0 || r >= kKick0 + 4) return;
  uint32_t bits = std::byteswap(value);  // the runtime's register file takes the store byte-swapped
  for (uint32_t i = 0; bits; ++i, bits >>= 1) {
    if (!(bits & 1)) continue;
    const uint32_t index = (r - kKick0) * 32 + i;
    g_kicked.push_back(index);
    if (g_context_of[index]) ++*At(g_context_of[index]);
  }
}

// How the title's stand-in departs from the native.
enum class Wrong { kNone, kByte, kValue, kOrder, kMissing };
Wrong g_wrong = Wrong::kNone;
int g_original_calls = 0;

struct Kept {
  std::vector<std::pair<uint32_t, uint32_t>> stores;
  void Store32(uint32_t address, uint32_t value) { stores.emplace_back(address, value); }
};

// The title's own function, standing in: the model, its register writes made through the MMIO handler.
void Original(PPCContext& ctx, uint8_t*) {
  ++g_original_calls;
  Kept kept;
  if (!ax::XAudioXmaSubmit(g_memory, ctx.r3.u32, ctx.r1.u32, ax::XAudioXmaSubmitStack::kNone, kept)) {
    std::printf("the model declined the list\n");
    ++g_failures;
    return;
  }
  auto& s = kept.stores;
  if (g_wrong == Wrong::kByte) ++*At(g_context_of[0] + 7);
  if (g_wrong == Wrong::kValue) s[0].second ^= std::byteswap(1u << 31);
  if (g_wrong == Wrong::kOrder) std::swap(s[0], s[1]);
  if (g_wrong == Wrong::kMissing) s.pop_back();
  for (const auto& [address, value] : s) rex::runtime::MMIOHandler::global_handler()->CheckStore(address, value);
  ctx.r3.u64 = 0;
}

// A list of `count` entries (with the copy flag): entry i's context i, index i * 3 % 128.
void Layout(std::mt19937& rng, uint32_t count) {
  for (uint8_t& b : g_arena) b = uint8_t(rng());
  std::memset(g_context_of, 0, sizeof(g_context_of));
  Put32(kList, count);
  Put32(kList + 4, ax::kXAudioXmaSubmitCopy | 0x10000u);
  Put32(kList + 8, kEntries);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t e = kEntries + ax::kXAudioXmaSubmitEntry * i, context = kContexts + 64 * i, index = i * 3 % 128;
    Put32(e + 64, context);
    Put16(e + 80, uint16_t(index));
    g_context_of[index] = context;
  }
}

// The contexts as one run of the title's code and one kick of each leave them: the entry's 48 bytes, moved on once.
bool ContextsMovedOnOnce(uint32_t count, const std::vector<uint8_t>& entries_before) {
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* entry = entries_before.data() + ax::kXAudioXmaSubmitEntry * i;
    const uint8_t* context = At(kContexts + 64 * i);
    uint8_t expected[48];
    std::memcpy(expected, entry, 48);
    ++expected[0];
    if (g_wrong == Wrong::kByte && i == 0) ++expected[7];
    if (std::memcmp(context, expected, 48) != 0) return false;
  }
  return true;
}

PPCContext Entry() {
  PPCContext ctx{};
  ctx.r1.u64 = kStack;
  ctx.r3.u64 = kList;
  return ctx;
}

void NativePath() {
  std::mt19937 rng(7);
  g_mode = Mode::kNative;
  for (uint32_t count : {1u, 2u, 17u, kMaxEntries}) {
    Layout(rng, count);
    const std::vector<uint8_t> entries(At(kEntries), At(kEntries) + ax::kXAudioXmaSubmitEntry * count);
    g_kicked.clear();
    g_original_calls = 0;
    PPCContext ctx = Entry();
    XAudioXmaSubmit(ctx, nullptr, &Original);
    CHECK(g_original_calls == 0);
    CHECK(g_kicked.size() == count);
    CHECK(ctx.r3.u64 == 0);
    CHECK(ContextsMovedOnOnce(count, entries));
  }
}

void Verify() {
  std::mt19937 rng(11);
  g_mode = Mode::kVerify;
  int calls = 0;
  for (const Wrong wrong : {Wrong::kNone, Wrong::kByte, Wrong::kValue, Wrong::kOrder, Wrong::kMissing}) {
    for (uint32_t count : {2u, 5u, kMaxEntries}) {
      Layout(rng, count);
      const std::vector<uint8_t> entries(At(kEntries), At(kEntries) + ax::kXAudioXmaSubmitEntry * count);
      // What the title's code kicks, in order: each context of the list once (one fewer, or two swapped, when wrong).
      std::vector<uint32_t> kicks;
      for (uint32_t i = 0; i < count; ++i) kicks.push_back(i * 3 % 128);
      g_wrong = wrong;
      g_kicked.clear();
      g_original_calls = 0;
      PPCContext ctx = Entry();
      const Counters before = GetCounters();
      XAudioXmaSubmit(ctx, nullptr, &Original);
      const Counters after = GetCounters();
      const uint64_t different = wrong == Wrong::kNone ? 0 : 1;
      CHECK(after.verified == before.verified + 1);
      CHECK(after.different == before.different + different);
      if (after.different != before.different + different) {
        std::printf("  verify, wrong %d, %u entries: %llu different (expected %llu)\n", int(wrong), count,
                    static_cast<unsigned long long>(after.different - before.different),
                    static_cast<unsigned long long>(different));
      }
      CHECK(g_original_calls >= 1);
      // The decoder kicked once per context the title's code kicked, as its code ordered them.
      // (kValue: bit 31 of the first register's value flipped, context 31 kicked too: none of the list's indexes.)
      uint32_t expected_kicks = count;
      if (wrong == Wrong::kMissing) --expected_kicks;
      if (wrong == Wrong::kValue) ++expected_kicks;
      CHECK(g_kicked.size() == expected_kicks);
      if (g_kicked.size() != expected_kicks) {
        std::printf("  verify, wrong %d, %u entries: %zu kicks reached the decoder (expected %u)\n", int(wrong), count,
                    g_kicked.size(), expected_kicks);
      }
      if (wrong == Wrong::kNone) CHECK(g_kicked == kicks);
      // The title's result stands, the decoder's step on it once.
      if (wrong == Wrong::kNone || wrong == Wrong::kByte || wrong == Wrong::kOrder) {
        CHECK(ContextsMovedOnOnce(count, entries));
      }
      CHECK(ctx.r3.u64 == 0);
      ++calls;
    }
  }
  g_wrong = Wrong::kNone;
  g_mode = Mode::kNative;
  std::printf("  verify: %d calls\n", calls);
}

}  // namespace

int main() {
  g_memory.base = g_arena.data() - kArena;
  g_memory.physical_offset = 0;
  auto mmio = rex::runtime::MMIOHandler::Install(g_arena.data(), g_arena.data(), g_arena.data() + kSize, nullptr,
                                                 nullptr, nullptr, nullptr);
  if (!mmio) {
    std::printf("host_xdk_xaudio_xma_verify_tests: no MMIO handler\n");
    return 1;
  }
  mmio->RegisterRange(0x7FEA0000u, 0xFFFF0000u, 0xFFFFu, nullptr, &DecoderRead, &DecoderWrite);
  NativePath();
  Verify();
  std::printf("host_xdk_xaudio_xma_verify_tests: %ld checks, %d failing\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
