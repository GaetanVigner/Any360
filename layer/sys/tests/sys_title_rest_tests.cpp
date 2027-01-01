// Imported calls whose console contract is not known, called through any360::sys::kExports as a title calls them:
// the answer, every register and guest byte they leave alone, the one log line and the host heap.
#include <rex/ppc.h>

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/exports.h"
#include "any360/sys/xam_messages.h"
#include "guest_memory.h"

namespace {

using namespace any360::sys;
using Function = void (*)(PPCContext& ctx, uint8_t* base);

uint8_t* g_base = nullptr;
int g_failures = 0;
std::vector<std::string> g_log;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kArea = 0x40010000, kAreaSize = 0x2000, kIn = kArea + 0x100, kOut = kArea + 0x800;
constexpr uint8_t kFill = 0xEE;

Function Export(const char* name) {
  for (unsigned i = 0; i < kExportCount; ++i) {
    if (!std::strcmp(kExports[i].name, name)) return kExports[i].function;
  }
  std::printf("sys_title_rest_tests: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

struct Registers {
  uint64_t r[8];
};

// The registers of a call: r3..r10 as given, f1 and f2 seeded.
PPCContext Context(const Registers& in, uint64_t f1_bits) {
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  PPCRegister* r[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (int i = 0; i < 8; ++i) r[i]->u64 = in.r[i];
  ctx.f1.u64 = f1_bits;
  ctx.f2.u64 = ~f1_bits;
  return ctx;
}

bool ArgumentsKept(PPCContext& ctx, const Registers& in, int first) {
  PPCRegister* r[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (int i = first; i < 8; ++i) {
    if (r[i]->u64 != in.r[i]) return false;
  }
  return true;
}

bool Untouched() {
  for (uint32_t i = 0; i < kAreaSize; ++i) {
    if (g_base[kArea + i] != kFill) return false;
  }
  return true;
}

size_t Lines(const char* text) {
  size_t count = 0;
  for (const std::string& line : g_log) count += line.find(text) != std::string::npos;
  return count;
}

// A float getter: 1.0 in f1 whatever f1 held; r3..r10, f2 and guest memory as they were.
void Getter(const char* name) {
  const Function f = Export(name);
  const Registers in{{0x1122334455667788ull, kOut, 0, 0xFFFFFFFFull, kIn, 5, 6, 7}};
  const uint64_t seeds[] = {std::bit_cast<uint64_t>(-3.5), 0x7FF8DEADBEEF0001ull, 0};
  for (const uint64_t seed : seeds) {
    PPCContext ctx = Context(in, seed);
    const AllocCounts before = ThreadAllocations();
    f(ctx, g_base);
    const uint64_t allocations = ThreadAllocations().count - before.count;
    CHECK(ctx.f1.u64 == 0x3FF0000000000000ull);
    CHECK(ctx.f2.u64 == ~seed);
    CHECK(ArgumentsKept(ctx, in, 0));
    CHECK(Untouched());
    if (seed == 0) CHECK(allocations == 0);
  }
}

// A call that does nothing else: `status` in r3, r4..r10, f1 and guest memory as they were.
void Refusal(const char* name, uint32_t status, const Registers& in) {
  const Function f = Export(name);
  PPCContext first = Context(in, 7);
  f(first, g_base);
  PPCContext ctx = Context(in, 7);
  const AllocCounts before = ThreadAllocations();
  f(ctx, g_base);
  CHECK(ThreadAllocations().count == before.count);
  CHECK(ctx.r3.u64 == status && first.r3.u64 == status);
  CHECK(ctx.f1.u64 == 7);
  CHECK(ArgumentsKept(ctx, in, 1));
  CHECK(Untouched());
}

// The call that writes the log line allocates, which shows the meter counting the calls after it.
void MeterSeesTheLogLine() {
  PPCContext ctx = Context(Registers{}, 0);
  const AllocCounts before = ThreadAllocations();
  Export("XAudioGetDuckerLevel")(ctx, g_base);
  CHECK(ThreadAllocations().count > before.count);
}

void DuckerGetters() {
  MeterSeesTheLogLine();
  Getter("XAudioGetDuckerAttackTime");
  Getter("XAudioGetDuckerHoldTime");
  Getter("XAudioGetDuckerLevel");
  Getter("XAudioGetDuckerReleaseTime");
  Getter("XAudioGetDuckerThreshold");
  CHECK(Lines("XAudioGetDucker") == 1);
}

// ERROR_FUNCTION_FAILED for no arguments, output pointers and the largest values.
void PlayerEnumerator() {
  for (const Registers& in : {Registers{{0, 0, 0, 0, 0, 0, 0, 0}}, Registers{{0, 0, 0, 100, kOut, kOut + 4, 0, 0}},
                              Registers{{~0ull, ~0ull, ~0ull, ~0ull, ~0ull, ~0ull, ~0ull, ~0ull}}}) {
    Refusal("XamUserCreatePlayerEnumerator", 0x65B, in);
  }
  CHECK(Lines("XamUserCreatePlayerEnumerator") == 1);
}

// STATUS_UNSUCCESSFUL, an NTSTATUS of error severity, as NFS MW's caller tests it (r3 & 0xC0000000 == 0xC0000000),
// for its key 0x35 and others, with and without the 128-byte buffers, and in place.
void ConsoleKeys() {
  for (const uint64_t key : {0x35ull, 0ull, 0x44ull, 0xFFFFFFFFull}) {
    for (const auto& [in, out] : {std::pair<uint64_t, uint64_t>{kIn, kOut}, {0, 0}, {kIn, 0}, {0, kOut}, {kOut, kOut},
                                  {0xFFFFFFFF, 0xFFFFFFFF}}) {
      Refusal("XeKeysQwNeRsaPrvCrypt", 0xC0000001u, Registers{{key, in, out, 0, 0, 0, 0, 0}});
    }
  }
  CHECK(Lines("XeKeysQwNeRsaPrvCrypt") == 1);
}

// XeKeysAesCbc as Black Ops' multiplayer module calls it (key 0x17, 480 bytes in place, a 16-byte vector, both
// directions) and with other keys, sizes and null pointers; XAudioSetSpeakerConfig with the low-latency flag Uplay's
// browser sets, XGetAudioFlags' value that it restores, and others: XGetAudioFlags answers as before.
void ConsoleKeyCipher() {
  for (const uint64_t key : {0x17ull, 0ull, 0x44ull, 0xFFFFFFFFull}) {
    for (const uint64_t size : {0ull, 15ull, 16ull, 480ull, 0xFFFFFFFFull}) {
      for (const uint64_t encrypt : {0ull, 1ull}) {
        Refusal("XeKeysAesCbc", uint32_t(key), Registers{{key, kOut, size, kOut, kIn, encrypt, 0, 0}});
      }
    }
    Refusal("XeKeysAesCbc", uint32_t(key), Registers{{key, 0, 480, 0, 0, 1, 0, 0}});
  }
  CHECK(Lines("XeKeysAesCbc") == 1);
}

void SpeakerConfig() {
  for (const uint64_t flags : {0x80000000ull, 0x10001ull, 0ull, 0xFFFFFFFFull}) {
    Refusal("XAudioSetSpeakerConfig", uint32_t(flags), Registers{{flags, kOut, 0, 0, 0, 0, 0, 0}});
    PPCContext flags_after = Context(Registers{}, 0);
    Export("XGetAudioFlags")(flags_after, g_base);
    CHECK(flags_after.r3.u64 == 0x10001);
  }
  CHECK(Lines("XAudioSetSpeakerConfig") == 1);
}

}  // namespace

int main() {
  g_base = any360::test::GuestMemory::Get().base();
  any360::test::GuestMemory::Get().Fill(kArea, kAreaSize, kFill);
  xmsg::SetLog([](const std::string& line) { g_log.push_back(line); });
  DuckerGetters();
  PlayerEnumerator();
  ConsoleKeys();
  ConsoleKeyCipher();
  SpeakerConfig();
  std::printf("sys_title_rest_tests: %s (%d failures)\n", g_failures ? "FAILED" : "passed", g_failures);
  return g_failures ? 1 : 0;
}
