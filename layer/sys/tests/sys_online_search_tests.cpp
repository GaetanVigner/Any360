// The session search messages (online_search.h): XSessionSearchByID (0xB001B) and XSessionSearchEx (0xB001C), each
// buffer as the XDK wrapper builds it, every byte written checked against the model.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "any360/sys/online_search.h"
#include "any360/sys/xam_messages.h"

// The messages go through the XGI table, so a row routed back to Accept fails these tests.

namespace {

using namespace any360::sys;

int g_failures = 0;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint8_t kGarbage = 0xCD;
constexpr uint32_t kBuffer = 0x100, kResults = 0x1000, kMemory = 0x8000;

uint32_t ById(Guest g, uint32_t buffer, uint32_t length) { return xmsg::Dispatch(g, xmsg::kAppXgi, 0xB001B, buffer, length); }
uint32_t Ex(Guest g, uint32_t buffer, uint32_t length) { return xmsg::Dispatch(g, xmsg::kAppXgi, 0xB001C, buffer, length); }

struct Memory {
  std::vector<uint8_t> bytes = std::vector<uint8_t>(kMemory, kGarbage);
  Guest g{bytes.data()};
};

// XSessionSearchByID's buffer: user, XNKID, results' size, results' address.
void BuildById(Guest g, uint32_t size, uint32_t results) {
  g.Store32(kBuffer, 0);
  g.Store64(kBuffer + 4, 0x0102030405060708ull);
  g.Store32(kBuffer + 12, size);
  g.Store32(kBuffer + 16, results);
}

// XSessionSearchEx's buffer: procedure, user, result count, properties and contexts counts, their addresses, results'
// size and address, users.
void BuildEx(Guest g, uint32_t count, uint32_t size, uint32_t results) {
  const uint32_t words[] = {1, 0, count};
  for (uint32_t i = 0; i < 3; ++i) g.Store32(kBuffer + 4 * i, words[i]);
  g.Store16(kBuffer + 12, 0);
  g.Store16(kBuffer + 14, 0);
  g.Store32(kBuffer + 16, 0);
  g.Store32(kBuffer + 20, 0);
  g.Store32(kBuffer + 24, size);
  g.Store32(kBuffer + 28, results);
  g.Store32(kBuffer + 32, 1);
}

// `m` differs from `before` only in the 8 zero bytes of the header.
bool OnlyHeader(const Memory& m, std::vector<uint8_t> before) {
  std::memset(before.data() + kResults, 0, 8);
  return before == m.bytes;
}

void EmptyById() {
  for (const uint32_t size : {8u, 1334u}) {
    Memory m;
    BuildById(m.g, size, kResults);
    const auto before = m.bytes;
    CHECK(ById(m.g, kBuffer, 20) == xmsg::kHrSuccess);
    CHECK(OnlyHeader(m, before));
  }
}

void EmptyEx() {
  Memory m;
  BuildEx(m.g, 2, 2 * 1326 + 8, kResults);
  const auto before = m.bytes;
  CHECK(Ex(m.g, kBuffer, 36) == xmsg::kHrSuccess);
  CHECK(OnlyHeader(m, before));
}

void Refused() {
  Memory m;
  const auto unchanged = [&](auto call, uint32_t buffer, uint32_t length) {
    const auto before = m.bytes;
    CHECK(call(m.g, buffer, length) == xmsg::kHrSuccess);
    CHECK(before == m.bytes);
  };
  BuildById(m.g, 1334, kResults);
  unchanged(ById, 0, 20);
  unchanged(ById, kBuffer, 36);
  BuildById(m.g, 7, kResults);
  unchanged(ById, kBuffer, 20);
  BuildById(m.g, 1334, 0);
  unchanged(ById, kBuffer, 20);
  BuildEx(m.g, 1, 1334, kResults);
  unchanged(Ex, 0, 36);
  unchanged(Ex, kBuffer, 20);
  BuildEx(m.g, 1, 7, kResults);
  unchanged(Ex, kBuffer, 36);
  BuildEx(m.g, 1, 1334, 0);
  unchanged(Ex, kBuffer, 36);
}

// A header the title did not zero is written: no count or pointer left as it was.
void HeaderNotLeftAsItWas() {
  Memory a, b;
  BuildById(a.g, 1334, kResults);
  BuildEx(b.g, 1, 1334, kResults);
  ById(a.g, kBuffer, 20);
  Ex(b.g, kBuffer, 36);
  CHECK(a.g.Load32(kResults) == 0 && a.g.Load32(kResults + 4) == 0);
  CHECK(b.g.Load32(kResults) == 0 && b.g.Load32(kResults + 4) == 0);
}

}  // namespace

int main() {
  EmptyById();
  EmptyEx();
  Refused();
  HeaderNotLeftAsItWas();
  if (g_failures) std::printf("%d check(s) failed\n", g_failures);
  return g_failures != 0;
}
