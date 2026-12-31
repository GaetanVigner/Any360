// crypt_more.h's calls: digests against FIPS 180-4 and RFC 2202 (values from Python's hashlib and hmac), every byte of
// guest memory a call may or may not write, and no host allocation a call.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/crypt.h"
#include "any360/sys/crypt_more.h"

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

std::vector<uint8_t> g_memory(0x10000);
const Guest g{g_memory.data()};
constexpr uint32_t kState = 0x1000, kIn = 0x2000, kKey = 0x3000, kOut = 0x4000, kSource = 0x5000, kDest = 0x6000;

// Guest memory refilled: a sentinel everywhere, the pattern (i * 7 + 3) at kIn and at kSource.
void Reset() {
  std::memset(g_memory.data(), 0xCD, g_memory.size());
  for (uint32_t i = 0; i < 0x800; ++i) g_memory[kIn + i] = g_memory[kSource + i] = uint8_t(i * 7 + 3);
}

std::vector<uint8_t> Hex(const std::string& text) {
  std::vector<uint8_t> bytes;
  for (size_t i = 0; i + 1 < text.size(); i += 2) bytes.push_back(uint8_t(std::stoul(text.substr(i, 2), nullptr, 16)));
  return bytes;
}

void Put(std::vector<uint8_t>& memory, uint32_t at, const std::vector<uint8_t>& bytes) {
  std::memcpy(memory.data() + at, bytes.data(), bytes.size());
}

template <class Call>
void NoAllocation(Call call) {
  const AllocCounts before = ThreadAllocations();
  call();
  CHECK((ThreadAllocations() - before).count == 0);
}

// Whether memory is `before` with `bytes` at kOut and anything in [kState, kState + state_size).
bool OnlyWrote(std::vector<uint8_t> before, const std::vector<uint8_t>& bytes, uint32_t state_size) {
  Put(before, kOut, bytes);
  std::memcpy(before.data() + kState, g_memory.data() + kState, state_size);
  return before == g_memory;
}

// Whether guest memory at `at` holds `size` bytes equal to the host's `bytes`.
bool Holds(uint32_t at, const void* bytes, size_t size) { return std::memcmp(g.host(at), bytes, size) == 0; }

// An XECRYPT_SHA512_STATE after Final: the byte count, the state words (the digest's 64 bytes) and the last padded
// block of a `size`-byte message of the input pattern.
void CheckSha512Final(uint32_t size) {
  CHECK(g.Load32(kState) == size);
  CHECK(g.Load32(kState + 4) == 0);
  uint8_t block[128] = {};
  const uint32_t tail = size % 128;
  if (tail < 112) {
    for (uint32_t i = 0; i < tail; ++i) block[i] = uint8_t((size - tail + i) * 7 + 3);
    block[tail] = 0x80;
  }
  for (int i = 0; i < 4; ++i) block[124 + i] = uint8_t((size << 3) >> (24 - 8 * i));
  CHECK(Holds(kState + 0x48, block, sizeof block));
}

struct Digests {
  uint32_t size;
  const char* sha224;
  const char* sha384;
  const char* sha512;
};
constexpr Digests kDigests[] = {
    {0, "d14a028c2a3a2bc9476102bb288234c415a2b01f828ea62ac5b3e42f",
     "38b060a751ac96384cd9327eb1b1e36a21fdb71114be07434c0cc7bf63f6e1da274edebfe76f65fbd51ad2f14898b95b",
     "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e"},
    {111, "5d5ba2469a7db3e3d5b622bdefbb8fef5582222b0f3dd41db4b62075",
     "341388a9dc2275074e90cf394323761919761c805fd9e370977c9966a0e8c81a52135f02577670b0071638a4a26dbc31",
     "68cffa6d0d76f309c9ce0d35280939f8e25990c43b7b086ccdf709be35b07d4ddba599541ff2b1c19d34ea49aeafb9659adb7ac3c0b078bb30a22d57fc6687ef"},
    {112, "df564afcb13bf4a0b08d0d3132418ad63f523107e6003f3506167a5b",
     "619cc5d06138526d70659eccf602d197e63e1050e22039a7feb40a30a5b2b08fb03729e291df12f8c576e6f1cd8af22a",
     "d0865c524d1dddf7c23b799c413f5adcd7caefd3f66a9b49750ec81066012c25a8bcf94ddea6dc525691673097ca40e0101e897fc97218cfdb0704084e2bef4b"},
    {1000, "23729dacbd480285c5c68439e2fe22ca5611a63cd6c14d2ec5ae2c85",
     "94c38db521ca733b8904c2d14b6e82d33dcfcc26e1318c579dbee1fc2f472019034e792263b9d46e90e700de2f6e7e91",
     "00e36fccf193e59697a92b5ab24666ce6326d7fa16bf10832d0991ddc591112e9dfa6a636950ed9c4d67344a760654c2ff7785e1d60094d651038735b5dccabd"},
};

void TestSha224() {
  Reset();
  auto expected = g_memory;
  std::memset(expected.data() + kState, 0, 0x64);
  Put(expected, kState + 4, Hex("c1059ed8367cd5073070dd17f70e5939ffc00b316858151164f98fa7befa4fa4"));
  NoAllocation([] { XeCryptSha224Init(g, kState); });
  CHECK(g_memory == expected);
  for (const Digests& d : kDigests) {
    Reset();
    XeCryptSha224Init(g, kState);
    XeCryptSha256Update(g, kState, kIn, d.size);
    XeCryptSha256Final(g, kState, kOut, 28);
    const auto digest = Hex(d.sha224);
    CHECK(std::memcmp(g.host(kOut), digest.data(), 28) == 0);
    CHECK(g.Load8(kOut + 28) == 0xCD);
  }
}

void TestSha384And512() {
  Reset();
  auto expected = g_memory;
  std::memset(expected.data() + kState, 0, 0xC8);
  Put(expected, kState + 8,
      Hex("cbbb9d5dc1059ed8629a292a367cd5079159015a3070dd17152fecd8f70e593967332667ffc00b318eb44a8768581511"
          "db0c2e0d64f98fa747b5481dbefa4fa4"));
  NoAllocation([] { XeCryptSha384Init(g, kState); });
  CHECK(g_memory == expected);

  for (const Digests& d : kDigests) {
    for (const uint32_t first : {0u, 1u, 100u, 128u}) {
      if (first > d.size) continue;
      Reset();
      auto before = g_memory;
      XeCryptSha384Init(g, kState);
      NoAllocation([&] { XeCryptSha384Update(g, kState, kIn, first); });
      NoAllocation([&] { XeCryptSha384Update(g, kState, kIn + first, d.size - first); });
      NoAllocation([] { XeCryptSha384Final(g, kState, kOut, 48); });
      CHECK(OnlyWrote(before, Hex(d.sha384), 0xC8));
      CheckSha512Final(d.size);
      CHECK(Holds(kState + 8, g.host(kOut), 48));

      const uint32_t second = (d.size - first) / 2, third = d.size - first - second;
      Reset();
      before = g_memory;
      NoAllocation([&] { XeCryptSha384(g, kIn, first, kIn + first, second, kIn + first + second, third, kOut, 48); });
      CHECK(OnlyWrote(before, Hex(d.sha384), 0));
      Reset();
      before = g_memory;
      NoAllocation([&] { XeCryptSha512(g, kIn, first, kIn + first, second, kIn + first + second, third, kOut, 64); });
      CHECK(OnlyWrote(before, Hex(d.sha512), 0));
    }
  }

  // Sizes above the digest are cut to 64 bytes, smaller ones truncate, a null output writes nothing.
  for (auto* call : {&XeCryptSha384, &XeCryptSha512}) {
    Reset();
    call(g, kIn, 111, 0, 5, kIn, 0, kOut, 100);
    const auto full = Hex(call == &XeCryptSha384 ? kDigests[1].sha384 : kDigests[1].sha512);
    CHECK(Holds(kOut, full.data(), full.size()));
    if (call == &XeCryptSha384) {
      // Bytes 48 to 63 are the last two state words, which the streamed form leaves in its state.
      XeCryptSha384Init(g, kState);
      XeCryptSha384Update(g, kState, kIn, 111);
      XeCryptSha384Final(g, kState, 0, 0);
      CHECK(Holds(kOut + 48, g.host(kState + 8 + 48), 16));
    }
    CHECK(g.Load8(kOut + 64) == 0xCD);
    Reset();
    auto before = g_memory;
    call(g, kIn, 111, 0, 0, 0, 0, 0, 64);
    call(g, kIn, 111, 0, 0, 0, 0, kOut, 0);
    CHECK(g_memory == before);
    call(g, kIn, 111, 0, 0, 0, 0, kOut, 5);
    CHECK(g.Load8(kOut + 5) == 0xCD);
  }
}

void TestHmacMd5() {
  struct Case {
    std::vector<uint8_t> key, data;
    const char* mac;
  };
  std::vector<uint8_t> long_key, long_data;
  for (uint32_t i = 0; i < 100; ++i) long_key.push_back(uint8_t(i * 7 + 3));
  for (uint32_t i = 0; i < 200; ++i) long_data.push_back(uint8_t(i * 7 + 3));
  const std::string hi = "Hi There", jefe = "Jefe", what = "what do ya want for nothing?";
  const Case cases[] = {{std::vector<uint8_t>(16, 0x0B), {hi.begin(), hi.end()}, "9294727a3638bb1c13f48ef8158bfc9d"},
                        {{jefe.begin(), jefe.end()}, {what.begin(), what.end()}, "750c783e6ab0b503eaa86e310a5db738"},
                        // a key over 64 bytes: the first 64 count
                        {long_key, long_data, "64e1ab4fb67285f0f6520533bd587457"}};
  for (const Case& c : cases) {
    Reset();
    Put(g_memory, kKey, c.key);
    Put(g_memory, kIn, c.data);
    auto before = g_memory;
    NoAllocation([&] { XeCryptHmacMd5Init(g, kState, kKey, uint32_t(c.key.size())); });
    CHECK(OnlyWrote(before, {}, 0xA8));
    // Each half is an XECRYPT_MD5_STATE that has taken its 64-byte pad, the key cut to 64 bytes.
    constexpr uint32_t kPadBlock = 0x7000, kOtherState = 0x7100;
    for (uint32_t half = 0; half < 2; ++half) {
      const uint32_t at = kState + half * 0x54;
      for (uint32_t i = 0; i < 64; ++i) {
        g.Store8(kPadBlock + i, uint8_t((i < c.key.size() ? c.key[i] : 0) ^ (half ? 0x5C : 0x36)));
      }
      XeCryptMd5Init(g, kOtherState);
      XeCryptMd5Update(g, kOtherState, kPadBlock, 64);
      CHECK(Holds(at, g.host(kOtherState), 0x14));
      for (uint32_t i = 0x14; i < 0x54; ++i) CHECK(g.Load8(at + i) == 0);
    }
    std::memcpy(before.data() + kPadBlock, g_memory.data() + kPadBlock, 0x200);  // the check's own blocks
    const uint32_t first = uint32_t(c.data.size()) / 3;
    NoAllocation([&] { XeCryptHmacMd5Update(g, kState, kIn, first); });
    NoAllocation([&] { XeCryptHmacMd5Update(g, kState, kIn + first, uint32_t(c.data.size()) - first); });
    NoAllocation([] { XeCryptHmacMd5Final(g, kState, kOut, 100); });
    CHECK(OnlyWrote(before, Hex(c.mac), 0xA8));
    const auto mac = Hex(c.mac);
    CHECK(Holds(kState + 0x54 + 4, mac.data(), 16));
    // The inner words hold MD5(inner pad, data); counts and buffers are as Update left them.
    Md5 inner;
    std::vector<uint8_t> message(64, 0x36);
    for (size_t i = 0; i < c.key.size() && i < 64; ++i) message[i] ^= c.key[i];
    message.insert(message.end(), c.data.begin(), c.data.end());
    inner.Update(message.data(), message.size());
    const auto inner_digest = inner.Final();
    CHECK(Holds(kState + 4, inner_digest.data(), 16));
    CHECK(g.Load32(kState) == 64 + c.data.size());
    CHECK(Holds(kState + 0x14, message.data() + message.size() / 64 * 64, message.size() % 64));
    CHECK(g.Load32(kState + 0x54) == 64);
    for (uint32_t i = 0x14; i < 0x54; ++i) CHECK(g.Load8(kState + 0x54 + i) == 0);
    // The same result as the one-call form.
    XeCryptHmacMd5(g, kKey, uint32_t(c.key.size()), kIn, uint32_t(c.data.size()), 0, 0, 0, 0, kDest, 16);
    CHECK(Holds(kDest, mac.data(), 16));

    Reset();
    Put(g_memory, kKey, c.key);
    Put(g_memory, kIn, c.data);
    XeCryptHmacMd5Init(g, kState, kKey, uint32_t(c.key.size()));
    XeCryptHmacMd5Update(g, kState, kIn, uint32_t(c.data.size()));
    XeCryptHmacMd5Final(g, kState, kOut, 5);
    CHECK(std::memcmp(g.host(kOut), mac.data(), 5) == 0);
    CHECK(g.Load8(kOut + 5) == 0xCD);
  }
}

void TestArrays() {
  for (const uint32_t count : {0u, 1u, 2u, 17u, 64u}) {
    Reset();
    auto expected = g_memory;
    std::memset(expected.data() + kDest, 0, 4 * count);
    NoAllocation([&] { XeCryptBnDw_Zero(g, kDest, count); });
    CHECK(g_memory == expected);

    Reset();
    expected = g_memory;
    std::memset(expected.data() + kDest, 0, 8 * count);
    NoAllocation([&] { XeCryptBnQw_Zero(g, kDest, count); });
    CHECK(g_memory == expected);

    Reset();
    expected = g_memory;
    std::memcpy(expected.data() + kDest, expected.data() + kSource, 4 * count);
    NoAllocation([&] { XeCryptBnDw_Copy(g, kSource, kDest, count); });
    CHECK(g_memory == expected);

    // Where each destination byte comes from within its word of `width` bytes.
    struct Swap {
      void (*call)(Guest, uint32_t, uint32_t, uint32_t);
      uint32_t width, from[8];
    };
    const Swap swaps[] = {{&XeCryptBnDw_SwapLeBe, 4, {3, 2, 1, 0}},
                          {&XeCryptBnQw_SwapLeBe, 8, {3, 2, 1, 0, 7, 6, 5, 4}},
                          {&XeCryptBnQw_SwapDwQw, 8, {4, 5, 6, 7, 0, 1, 2, 3}}};
    for (const Swap& s : swaps) {
      for (const uint32_t dest : {kDest, kSource}) {  // apart, then in place
        Reset();
        expected = g_memory;
        const auto original = g_memory;
        for (uint32_t i = 0; i < count * s.width; ++i) {
          expected[dest + i] = original[kSource + i / s.width * s.width + s.from[i % s.width]];
        }
        NoAllocation([&] { s.call(g, kSource, dest, count); });
        CHECK(g_memory == expected);
      }
    }
  }
}

}  // namespace

int main() {
  TestSha224();
  TestSha384And512();
  TestHmacMd5();
  TestArrays();
  std::printf("sys_crypt_more_tests: %d failures\n", g_failures);
  return g_failures ? 1 : 0;
}
