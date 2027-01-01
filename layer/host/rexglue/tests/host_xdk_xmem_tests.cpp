// The XDK's XMemDecompressStream group through its bindings (any360/host/xdk_natives.h: XMemCreateDecompressionContext,
// XMemResetDecompressionContext, XMemDestroyDecompressionContext, XMemDecompressStream) on a guest arena. The title's
// code is a stand-in: create lays a context out (its codec word +4, its window +24) and gives its address, reset and
// destroy count their calls, and decompress decodes with an any360::sys::XMemStream of its own (the same work, checked
// against GTA IV's code in xdk_xmem_stream_builds_tests), or a wrong variant (a byte, the bytes written, the bytes
// read); each leaves r4-r12 clobbered, as the title's code may. The stream: two chunks of an uncompressed LZX block,
// framed as XMemCompress frames them.
//
//   - create: a stream made for a stream context of codec 1 whose window the decoder covers, none otherwise;
//   - native mode with any360_xdk_unchecked: the native decodes (the title's code not called), r3 0, the two sizes
//     written back, the output whole across calls cut anywhere; without it, the title's code; a codec word that is not
//     1 gives 0x80004005 with nothing written;
//   - reset restarts the stream; destroy forgets it (the title's code runs after);
//   - memory that is not plain: the stream's first call goes to the title's code for the rest of the stream, a later
//     one fails with 0x80004005 and both sizes 0;
//   - verify mode: 0 different when the title's code does the same, 1 for each wrong variant; the title's result stands.
// Run: host_xdk_xmem_tests
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <vector>

#include "any360/host/xdk_natives.h"
#include "any360/sys/xmem_stream.h"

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
using Bytes = std::vector<uint8_t>;

constexpr uint32_t kArena = 0x40000000u, kSize = 0x200000u;
constexpr uint32_t kContextA = kArena + 0x1000, kContextB = kArena + 0x2000, kOut = kArena + 0x100;
constexpr uint32_t kWords = kArena + 0x200, kParams = kArena + 0x300, kSource = kArena + 0x10000,
                   kDest = kArena + 0x40000;
constexpr uint32_t kFailed = 0x80004005u;
Bytes g_arena(kSize);

uint8_t* At(uint32_t address) { return g_arena.data() + (address - kArena); }
void Put32(uint32_t address, uint32_t v) {
  v = std::byteswap(v);
  std::memcpy(At(address), &v, 4);
}
uint32_t Get32(uint32_t address) {
  uint32_t v;
  std::memcpy(&v, At(address), 4);
  return std::byteswap(v);
}

// --- the title's code, standing in ---

enum class Wrong { kNone, kByte, kWritten, kRead };
Wrong g_wrong = Wrong::kNone;
uint32_t g_next_context = kContextA, g_next_window = 0x20000;
int g_create_calls = 0, g_reset_calls = 0, g_destroy_calls = 0, g_decompress_calls = 0;
std::map<uint32_t, std::unique_ptr<any360::sys::XMemStream>> g_own;

// What the title's code leaves in the volatile registers past r3: nothing a handler may read after it.
void Clobber(PPCContext& ctx) {
  for (auto* r : {&ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12}) {
    r->u64 = 0xDEADBEEFDEADBEEFull;
  }
}

void CreateWork(PPCContext& ctx) {
  ++g_create_calls;
  const uint32_t context = g_next_context;
  Put32(context, 0x76C3F251);
  Put32(context + 4, ctx.r3.u32);
  Put32(context + 8, ctx.r5.u32 | 0x40000000);
  Put32(context + 24, g_next_window);
  auto& own = g_own[context];
  own = std::make_unique<any360::sys::XMemStream>();
  own->Init(g_next_window);
  Put32(ctx.r6.u32, context);
  ctx.r3.u64 = 0;
}
void CreateOwn(PPCContext& ctx, uint8_t*) {
  CreateWork(ctx);
  Clobber(ctx);
}
void ResetOwn(PPCContext& ctx, uint8_t*) {
  ++g_reset_calls;
  if (g_own.count(ctx.r3.u32)) g_own[ctx.r3.u32]->Reset();
  ctx.r3.u64 = 0;
  Clobber(ctx);
}
void DestroyOwn(PPCContext& ctx, uint8_t*) {
  ++g_destroy_calls;
  g_own.erase(ctx.r3.u32);
  Clobber(ctx);
}
void DecompressWork(PPCContext& ctx) {
  ++g_decompress_calls;
  const auto own = g_own.find(ctx.r3.u32);
  if (own == g_own.end()) {
    ctx.r3.u64 = kFailed;
    return;
  }
  if (Get32(ctx.r3.u32 + 4) != 1) {
    ctx.r3.u64 = kFailed;
    return;
  }
  uint32_t written = Get32(ctx.r5.u32), read = Get32(ctx.r7.u32);
  if (written > 0x100000 || read > 0x100000 || ctx.r4.u32 < kArena || ctx.r4.u32 + written > kArena + kSize) {
    ctx.r3.u64 = 0;
    return;
  }
  own->second->Decompress(At(ctx.r4.u32), written, At(ctx.r6.u32), read);
  if (g_wrong == Wrong::kByte && written) *At(ctx.r4.u32) ^= 1;
  if (g_wrong == Wrong::kWritten) written += 1;
  if (g_wrong == Wrong::kRead && read) read -= 1;
  Put32(ctx.r5.u32, written);
  Put32(ctx.r7.u32, read);
  ctx.r3.u64 = 0;
}
void DecompressOwn(PPCContext& ctx, uint8_t*) {
  DecompressWork(ctx);
  Clobber(ctx);
}

// --- a stream ---

struct BitWriter {
  Bytes out;
  uint32_t word = 0;
  int bits = 0;
  void Put(uint32_t value, int n) {
    for (int i = n - 1; i >= 0; --i) {
      word = word << 1 | ((value >> i) & 1);
      if (++bits == 16) {
        out.push_back(uint8_t(word));
        out.push_back(uint8_t(word >> 8));
        word = 0;
        bits = 0;
      }
    }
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

Bytes Stream(const Bytes& data) {
  const uint32_t length = uint32_t(data.size());
  BitWriter w;
  w.Put(0, 1);
  w.Put(3, 3);
  w.Put(length >> 8, 16);
  w.Put(length & 0xFF, 8);
  w.Put(0, 16 - w.bits);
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

// --- calls through the bindings ---

uint32_t Create(uint32_t codec, uint32_t flags) {
  PPCContext ctx{};
  ctx.r3.u64 = codec, ctx.r4.u64 = kParams, ctx.r5.u64 = flags, ctx.r6.u64 = kOut;
  XMemCreateDecompressionContext(ctx, nullptr, &CreateOwn);
  CHECK(ctx.r3.u64 == 0);
  return Get32(kOut);
}
void Reset(uint32_t context) {
  PPCContext ctx{};
  ctx.r3.u64 = context;
  XMemResetDecompressionContext(ctx, nullptr, &ResetOwn);
}
struct Result {
  uint32_t r3, written, read;
};
Result Decompress(uint32_t context, uint32_t dest, uint32_t room, uint32_t source, uint32_t available) {
  Put32(kWords, room);
  Put32(kWords + 4, available);
  PPCContext ctx{};
  ctx.r3.u64 = context, ctx.r4.u64 = dest, ctx.r5.u64 = kWords, ctx.r6.u64 = source, ctx.r7.u64 = kWords + 4;
  XMemDecompressStream(ctx, nullptr, &DecompressOwn);
  return {ctx.r3.u32, Get32(kWords), Get32(kWords + 4)};
}

// The stream at kSource given `piece` bytes a call, the output taken `room` bytes a call; the output decoded.
Bytes DecodeAll(uint32_t context, const Bytes& stream, uint32_t piece, uint32_t room) {
  std::memcpy(At(kSource), stream.data(), stream.size());
  uint32_t at = 0, written = 0;
  for (int guard = 0; guard < 100000; ++guard) {
    const uint32_t offered = std::min<uint32_t>(piece, uint32_t(stream.size()) - at);
    const Result r = Decompress(context, kDest + written, room, kSource + at, offered);
    CHECK(r.r3 == 0 && r.written <= room && r.read <= offered);
    at += r.read;
    written += r.written;
    if (at == stream.size() && !r.written) break;
  }
  return Bytes(At(kDest), At(kDest) + written);
}

void Tests() {
  Bytes data(0x8000 + 999);
  std::mt19937 rng(3);
  for (auto& b : data) b = uint8_t(rng());
  const Bytes stream = Stream(data);
  auto& streams = any360::sys::XMemDecompressStreams();

  std::printf("  create\n");
  std::fflush(stdout);
  // Create.
  g_mode = Mode::kNative;
  g_unchecked = true;
  g_next_context = kContextA, g_next_window = 0x20000;
  const uint32_t a = Create(1, 1);
  CHECK(a == kContextA && streams.Find(a));
  g_next_context = kContextB, g_next_window = 0x30000;
  CHECK(Create(1, 1) == kContextB && !streams.Find(kContextB));
  g_next_window = 0x20000;
  Create(2, 1);
  CHECK(!streams.Find(kContextB));
  Create(1, 0);
  CHECK(!streams.Find(kContextB));
  CHECK(g_create_calls == 4);

  std::printf("  native mode\n");
  std::fflush(stdout);
  // Native mode.
  for (uint32_t piece : {1u, 7u, 0x3000u, 0x8001u, 0x20000u}) {
    for (uint32_t room : {1u, 0x100u, 0x8000u, 0x20000u}) {
      if (piece == 1 && room == 1) continue;
      Reset(a);
      g_decompress_calls = 0;
      CHECK(DecodeAll(a, stream, piece, room) == data);
      CHECK(g_decompress_calls == 0);
    }
  }
  Put32(a + 4, 2);
  Put32(kDest, 0x12345678);
  const Result failed = Decompress(a, kDest, 0x1000, kSource, 0x100);
  CHECK(failed.r3 == kFailed && failed.written == 0x1000 && failed.read == 0x100 && Get32(kDest) == 0x12345678);
  Put32(a + 4, 1);
  g_unchecked = false;
  g_decompress_calls = 0;
  Reset(a);
  Reset(kContextB);
  g_own[a]->Reset();
  CHECK(DecodeAll(a, stream, 0x8000, 0x8000) == data);
  CHECK(g_decompress_calls > 0);
  g_unchecked = true;

  std::printf("  not plain\n");
  std::fflush(stdout);
  // Memory that is not plain: at the stream's first call, the title's code for the rest of the stream.
  Reset(a);
  g_decompress_calls = 0;
  const Result own = Decompress(a, 0x7F000000u, 0x100, kSource, 0x80000);
  CHECK(g_decompress_calls == 1 && own.r3 == 0);
  Decompress(a, kDest, 0x100, kSource, 0x10);
  CHECK(g_decompress_calls == 2);
  Reset(a);
  CHECK(!streams.Find(a)->own_code());
  // Later in a stream: fails.
  std::memcpy(At(kSource), stream.data(), stream.size());
  Decompress(a, kDest, 0x100, kSource, 0x100);
  g_decompress_calls = 0;
  const Result late = Decompress(a, 0x7F000000u, 0x100, kSource + 0x100, 0x100);
  CHECK(late.r3 == kFailed && late.written == 0 && late.read == 0 && g_decompress_calls == 0);

  std::printf("  verify mode\n");
  std::fflush(stdout);
  // Verify mode.
  g_mode = Mode::kVerify;
  for (const Wrong wrong : {Wrong::kNone, Wrong::kByte, Wrong::kWritten, Wrong::kRead}) {
    Reset(a);
    g_wrong = wrong;
    std::memcpy(At(kSource), stream.data(), stream.size());
    const Counters before = GetCounters();
    const Result r = Decompress(a, kDest, 0x10000, kSource, uint32_t(stream.size()));
    const Counters after = GetCounters();
    CHECK(after.verified == before.verified + 1);
    CHECK(after.different == before.different + (wrong == Wrong::kNone ? 0 : 1));
    CHECK(r.r3 == 0);
    if (wrong == Wrong::kNone) CHECK(Bytes(At(kDest), At(kDest) + data.size()) == data && r.written == data.size());
    if (wrong == Wrong::kWritten) CHECK(r.written == data.size() + 1);
  }
  g_wrong = Wrong::kNone;
  g_mode = Mode::kNative;

  std::printf("  destroy\n");
  std::fflush(stdout);
  // Destroy.
  PPCContext ctx{};
  ctx.r3.u64 = a;
  XMemDestroyDecompressionContext(ctx, nullptr, &DestroyOwn);
  CHECK(!streams.Find(a) && g_destroy_calls == 1);
  g_decompress_calls = 0;
  Decompress(a, kDest, 0x100, kSource, 0);
  CHECK(g_decompress_calls == 1);
}

// --- the one-shot XMemDecompress ---

// The title's one-shot form: a codec word other than 1 fails, the chunks decoded, or a variant the verify must see.
int g_whole_calls = 0;
void WholeOwn(PPCContext& ctx, uint8_t*) {
  ++g_whole_calls;
  const uint32_t context = ctx.r3.u32, dest = ctx.r4.u32, written_at = ctx.r5.u32, source = ctx.r6.u32,
                 bytes = ctx.r7.u32;
  ctx.r3.u64 = kFailed;
  if (Get32(context + 4) == 1) {
    ctx.r3.u64 = 0;
    uint32_t size = 0;
    if (dest >= kArena && dest < kArena + kSize && any360::sys::XMemDecompressedSize(At(source), bytes, size) &&
        any360::sys::XMemDecompressWhole(Get32(context + 24), At(dest), At(source), bytes)) {
      if (g_wrong == Wrong::kByte && size) *At(dest) ^= 1;
      Put32(written_at, g_wrong == Wrong::kWritten ? size + 1 : size);
    }
    if (g_wrong == Wrong::kRead) ctx.r3.u64 = 1;
  }
  Clobber(ctx);
}

struct Whole {
  uint32_t r3, written;
};
Whole DecompressWhole(uint32_t context, uint32_t dest, uint32_t source, uint32_t bytes) {
  Put32(kWords, 0xABCD1234);
  PPCContext ctx{};
  ctx.r3.u64 = context, ctx.r4.u64 = dest, ctx.r5.u64 = kWords, ctx.r6.u64 = source, ctx.r7.u64 = bytes;
  XMemDecompress(ctx, nullptr, &WholeOwn);
  return {ctx.r3.u32, Get32(kWords)};
}

void WholeTests() {
  std::printf("  one-shot\n");
  std::fflush(stdout);
  Bytes data(0x8000 + 999);
  std::mt19937 rng(4);
  for (auto& b : data) b = uint8_t(rng());
  Bytes stream = Stream(data);
  stream.insert(stream.end(), 5, 0);
  const uint32_t bytes = uint32_t(stream.size()), context = kContextA;
  Put32(context + 4, 1), Put32(context + 8, 0x40000000), Put32(context + 24, 0x20000);
  std::memcpy(At(kSource), stream.data(), stream.size());
  g_mode = Mode::kNative;
  const auto run = [&](uint32_t dest, uint32_t size) {
    std::memset(At(kDest), 0, data.size() + 16);
    g_whole_calls = 0;
    return DecompressWhole(context, dest, kSource, size);
  };
  Whole r = run(kDest, bytes);
  CHECK(r.r3 == 0 && r.written == data.size() && g_whole_calls == 0);
  CHECK(Bytes(At(kDest), At(kDest) + data.size()) == data);
  for (uint32_t size = 0; size <= 5; ++size) {
    r = run(kDest, size);
    CHECK(r.r3 == 0 && r.written == 0 && g_whole_calls == 0);
  }
  Put32(context + 4, 2);
  r = run(kDest, bytes);
  CHECK(r.r3 == kFailed && r.written == 0xABCD1234 && g_whole_calls == 0);
  Put32(context + 4, 1);
  // The title's code runs: a stream context, a window the decoder does not cover, ranges that meet or are not plain, a
  // chunk cut short, a corrupt chunk.
  Put32(context + 8, 0x40000001);
  run(kDest, bytes);
  CHECK(g_whole_calls == 1);
  Put32(context + 8, 0x40000000);
  Put32(context + 24, 0x30000);
  run(kDest, bytes);
  CHECK(g_whole_calls == 1);
  Put32(context + 24, 0x20000);
  g_whole_calls = 0;
  DecompressWhole(context, kSource + 16, kSource, bytes);
  CHECK(g_whole_calls == 1);
  std::memcpy(At(kSource), stream.data(), stream.size());
  run(0x7F000000u, bytes);
  CHECK(g_whole_calls == 1);
  run(kDest, bytes - 100);
  CHECK(g_whole_calls == 1);
  At(kSource)[3] = 0;
  run(kDest, bytes);
  CHECK(g_whole_calls == 1);
  std::memcpy(At(kSource), stream.data(), stream.size());

  g_mode = Mode::kVerify;
  for (const Wrong wrong : {Wrong::kNone, Wrong::kByte, Wrong::kWritten, Wrong::kRead}) {
    g_wrong = wrong;
    const Counters before = GetCounters();
    r = run(kDest, bytes);
    const Counters after = GetCounters();
    CHECK(g_whole_calls == 1);
    CHECK(after.verified == before.verified + 1);
    CHECK(after.different == before.different + (wrong == Wrong::kNone ? 0 : 1));
  }
  g_wrong = Wrong::kNone;
  g_mode = Mode::kNative;
}

}  // namespace

int main() {
  g_memory.base = g_arena.data() - kArena;
  g_memory.physical_offset = 0;
  Tests();
  WholeTests();
  std::printf("host_xdk_xmem_tests: %ld checks, %d failing\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
