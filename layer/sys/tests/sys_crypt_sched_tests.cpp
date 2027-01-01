// crypt_sched.h's calls: AES against the FIPS 197 and SP 800-38A vectors, Parve against a separate Python model of the
// same algorithm; every byte of guest memory a call may or may not write, and no host allocation a call.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/crypt.h"
#include "any360/sys/crypt_sched.h"
#include "any360/sys/xam_messages.h"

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
constexpr uint32_t kKey = 0x1000, kState = 0x2000, kIn = 0x3000, kOut = 0x4000, kFeed = 0x5000, kBox = 0x6000,
                   kKey2 = 0x7000, kState2 = 0x8000;
constexpr uint32_t kStateSize = 0x1D4;

std::vector<uint8_t> Hex(const std::string& text) {
  std::vector<uint8_t> bytes;
  for (size_t i = 0; i + 1 < text.size(); i += 2) bytes.push_back(uint8_t(std::stoul(text.substr(i, 2), nullptr, 16)));
  return bytes;
}

void Put(std::vector<uint8_t>& memory, uint32_t at, const std::vector<uint8_t>& bytes) {
  std::memcpy(memory.data() + at, bytes.data(), bytes.size());
}
void Put(uint32_t at, const std::vector<uint8_t>& bytes) { Put(g_memory, at, bytes); }

// Guest memory refilled: a sentinel everywhere, the pattern (i * 7 + 3) at kIn.
void Reset() {
  std::memset(g_memory.data(), 0xCD, g_memory.size());
  for (uint32_t i = 0; i < 0x100; ++i) g_memory[kIn + i] = uint8_t(i * 7 + 3);
}

template <class Call>
void NoAllocation(Call call) {
  const AllocCounts before = ThreadAllocations();
  call();
  CHECK((ThreadAllocations() - before).count == 0);
}

const char* const kPlain =
    "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
    "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710";
const char* const kIv = "000102030405060708090a0b0c0d0e0f";

struct Cipher {
  const char* key;
  const char* cbc;    // SP 800-38A F.2
  const char* block;  // FIPS 197 C's ciphertext, under key 00 01 02...
};
const Cipher kCiphers[] = {
    {"2b7e151628aed2a6abf7158809cf4f3c",
     "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"
     "73bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7",
     "69c4e0d86a7b0430d8cdb78070b4c55a"},
    {"8e73b0f7da0e6452c810f32b809079e562f8ead2522c6b7b",
     "4f021db243bc633d7178183a9fa071e8b4d9ada9ad7dedf4e5e738763f69145a"
     "571b242012fb7ae07fa9baac3df102e008b0e27988598881d920a9e64f5615cd",
     "dda97ca4864cdfe06eaf70a0ec0d7191"},
    {"603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4",
     "f58c4c04d6e5f1ba779eabfb5f7bfbd69cfc4e967edb808d679f777bc6702c7d"
     "39f23369a9d9bacfa530e26304231461b2eb05e2c39be9fcda6c19078c6a9d1b",
     "8ea2b7ca516745bfeafc49904b496089"},
};

void TestSchedule() {
  for (const Cipher& c : kCiphers) {
    const auto key = Hex(c.key);
    const uint32_t rounds = uint32_t(key.size() / 4 + 6);
    Reset();
    Put(kKey, key);
    const auto before = g_memory;
    NoAllocation([&] { XeCryptAesCreateKeySchedule(g, kKey, uint32_t(key.size()), kState); });
    CHECK(g.Load32(kState + 0x1D0) == rounds - 1);
    // Encryption keys from 0, the last one shared with the decryption keys, whose own last is the key's first block.
    CHECK(std::memcmp(g.host(kState), key.data(), key.size()) == 0);
    CHECK(std::memcmp(g.host(kState + 32 * rounds), key.data(), 16) == 0);
    for (uint32_t at = 0; at < g_memory.size(); ++at) {
      const bool written = (at >= kState && at < kState + 16 * (2 * rounds + 1)) ||
                           (at >= kState + 0x1D0 && at < kState + kStateSize);
      if (!written && g_memory[at] != before[at]) {
        CHECK(!"a byte outside the schedule changed");
        break;
      }
    }
  }
  // For a 128-bit key, the keys XeCryptAesKey stores.
  Reset();
  Put(kKey, Hex(kCiphers[0].key));
  XeCryptAesCreateKeySchedule(g, kKey, 16, kState);
  XeCryptAesKey(g, kState2, kKey);
  CHECK(std::memcmp(g.host(kState), g.host(kState2), 176) == 0);
  CHECK(std::memcmp(g.host(kState + 160), g.host(kState2 + 176), 176) == 0);
  for (const uint32_t size : {0u, 15u, 17u, 31u, 33u, 0xFFFFFFFFu}) {
    Reset();
    const auto before = g_memory;
    XeCryptAesCreateKeySchedule(g, kKey, size, kState);
    CHECK(g_memory == before);
  }
}

void TestBlocks() {
  for (const Cipher& c : kCiphers) {
    const uint32_t key_size = uint32_t(std::strlen(c.key) / 2);
    std::vector<uint8_t> counting(key_size);
    for (uint32_t i = 0; i < key_size; ++i) counting[i] = uint8_t(i);
    const auto plain = Hex("00112233445566778899aabbccddeeff"), cipher = Hex(c.block);
    Reset();
    Put(kKey, counting);
    Put(kIn, plain);
    XeCryptAesCreateKeySchedule(g, kKey, key_size, kState);
    auto expected = g_memory;
    Put(expected, kOut, cipher);
    NoAllocation([] { XeCryptAesEncryptOne(g, kState, kIn, kOut); });
    CHECK(g_memory == expected);
    Put(expected, kOut, plain);
    Put(kFeed, cipher);
    Put(expected, kFeed, cipher);
    NoAllocation([] { XeCryptAesDecryptOne(g, kState, kFeed, kOut); });
    CHECK(g_memory == expected);
    // In place.
    XeCryptAesEncryptOne(g, kState, kOut, kOut);
    CHECK(std::memcmp(g.host(kOut), cipher.data(), 16) == 0);
    XeCryptAesDecryptOne(g, kState, kOut, kOut);
    CHECK(std::memcmp(g.host(kOut), plain.data(), 16) == 0);
  }
}

void TestCbc() {
  const auto plain = Hex(kPlain), iv = Hex(kIv);
  for (const Cipher& c : kCiphers) {
    const auto key = Hex(c.key), cipher = Hex(c.cbc);
    Reset();
    Put(kKey, key);
    Put(kIn, plain);
    Put(kFeed, iv);
    XeCryptAesCreateKeySchedule(g, kKey, uint32_t(key.size()), kState);
    auto expected = g_memory;
    Put(expected, kOut, cipher);
    Put(expected, kFeed, {cipher.end() - 16, cipher.end()});
    NoAllocation([] { XeCryptAesCbcEncrypt(g, kState, kIn, 64, kOut, kFeed); });
    CHECK(g_memory == expected);
    Put(kFeed, iv);
    NoAllocation([] { XeCryptAesCbcDecrypt(g, kState, kIn, 0, kOut, kFeed); });
    CHECK(std::memcmp(g.host(kFeed), iv.data(), 16) == 0);
    Put(kIn, cipher);
    Put(expected, kIn, cipher);
    Put(expected, kOut, plain);
    NoAllocation([] { XeCryptAesCbcDecrypt(g, kState, kIn, 64, kOut, kFeed); });
    CHECK(g_memory == expected);
    // In place, chained across two calls; a partial last block counts as a whole one.
    Put(kOut, plain);
    Put(kFeed, iv);
    XeCryptAesCbcEncrypt(g, kState, kOut, 16, kOut, kFeed);
    XeCryptAesCbcEncrypt(g, kState, kOut + 16, 33, kOut + 16, kFeed);
    CHECK(std::memcmp(g.host(kOut), cipher.data(), 64) == 0);
    CHECK(g.Load8(kOut + 64) == 0xCD);
    Put(kFeed, iv);
    XeCryptAesCbcDecrypt(g, kState, kOut, 64, kOut, kFeed);
    CHECK(std::memcmp(g.host(kOut), plain.data(), 64) == 0);
    CHECK(std::memcmp(g.host(kFeed), cipher.data() + 48, 16) == 0);
  }
  // A state that holds no AES round count writes nothing.
  Reset();
  const auto before = g_memory;
  XeCryptAesCbcEncrypt(g, kState, kIn, 64, kOut, kFeed);
  XeCryptAesCbcDecrypt(g, kState, kIn, 64, kOut, kFeed);
  XeCryptAesEncryptOne(g, kState, kIn, kOut);
  XeCryptAesDecryptOne(g, kState, kIn, kOut);
  CHECK(g_memory == before);
}

// Key 10..17, box (i * 167 + 13), the message and the chaining value from the pattern at kIn.
void ResetParve() {
  Reset();
  for (uint32_t i = 0; i < 256; ++i) g_memory[kBox + i] = uint8_t(i * 167 + 13);
  for (uint32_t i = 0; i < 8; ++i) g_memory[kKey + i] = uint8_t(0x10 + i);
}

void TestParve() {
  ResetParve();
  auto expected = g_memory;
  Put(expected, kOut, Hex("670e4b70405021c8"));
  NoAllocation([] { XeCryptParveEcb(g, kKey, kBox, kIn, kOut); });
  CHECK(g_memory == expected);
  std::memcpy(g.host(kKey2), g.host(kIn), 8);
  XeCryptParveEcb(g, kKey, kBox, kKey2, kKey2);
  CHECK(std::memcmp(g.host(kKey2), g.host(kOut), 8) == 0);
  const struct {
    uint32_t size;
    const char* mac;
  } macs[] = {{0, "bfc6cdd4dbe2e9f0"}, {7, "bfc6cdd4dbe2e9f0"}, {8, "946aa15eea6cfc3f"},
              {23, "24978a381884eee1"}, {128, "ced4a5eda59f9049"}};
  for (const auto& m : macs) {
    ResetParve();
    auto after = g_memory;
    Put(after, kOut, Hex(m.mac));
    NoAllocation([&] { XeCryptParveCbcMac(g, kKey, kBox, kIn + 100, kIn, m.size, kOut); });
    CHECK(g_memory == after);
  }
}

// A key size or schedule AES does not have writes nothing and says so once.
void TestRefusalsLogged() {
  std::vector<std::string> lines;
  xmsg::SetLog([&](const std::string& line) { lines.push_back(line); });
  Reset();
  g.Store32(kState + 0x1D0, 0);
  const auto before = g_memory;
  for (int i = 0; i < 2; ++i) {
    XeCryptAesCreateKeySchedule(g, kKey, 5, kState);
    XeCryptAesEncryptOne(g, kState, kIn, kOut);
  }
  CHECK(g_memory == before);
  CHECK(lines.size() == 2);
  xmsg::SetLog(nullptr);
}

// XeCryptAesKey's 0x160 bytes: the FIPS 197 appendix A.1 schedule and appendix C.1 ciphers, on whichever path is on.
void TestAesKeyVectors() {
  Reset();
  Put(kKey, Hex("2b7e151628aed2a6abf7158809cf4f3c"));
  const auto before = g_memory;
  NoAllocation([] { XeCryptAesKey(g, kState, kKey); });
  const char* const schedule[] = {
      "2b7e151628aed2a6abf7158809cf4f3c", "a0fafe1788542cb123a339392a6c7605", "f2c295f27a96b9435935807a7359f67f",
      "3d80477d4716fe3e1e237e446d7a883b", "ef44a541a8525b7fb671253bdb0bad00", "d4d1c6f87c839d87caf2b8bc11f915bc",
      "6d88a37a110b3efddbf98641ca0093fd", "4e54f70e5f5fc9f384a64fb24ea6dc4f", "ead27321b58dbad2312bf5607f8d292f",
      "ac7766f319fadc2128d12941575c006e", "d014f9a8c9ee2589e13f0cc8b6630ca6"};
  for (uint32_t i = 0; i < 11; ++i) CHECK(std::memcmp(g.host(kState + 16 * i), Hex(schedule[i]).data(), 16) == 0);
  for (uint32_t at = 0; at < g_memory.size(); ++at) {
    if ((at < kState || at >= kState + 0x160) && g_memory[at] != before[at]) {
      CHECK(!"a byte outside the state changed");
      break;
    }
  }
  Reset();
  Put(kKey, Hex("000102030405060708090a0b0c0d0e0f"));
  Put(kIn, Hex("00112233445566778899aabbccddeeff"));
  XeCryptAesKey(g, kState, kKey);
  XeCryptAesEcb(g, kState, kIn, kOut, 1);
  CHECK(std::memcmp(g.host(kOut), Hex("69c4e0d86a7b0430d8cdb78070b4c55a").data(), 16) == 0);
  XeCryptAesEcb(g, kState, kOut, kFeed, 0);
  CHECK(std::memcmp(g.host(kFeed), g.host(kIn), 16) == 0);
}

// The processor's path against the portable one: all of guest memory, for random keys, unaligned addresses and a key
// inside the state.
void TestAesKeyPaths() {
  std::mt19937 rng(197);
  Reset();
  for (uint32_t run = 0; run < 4000; ++run) {
    const uint32_t state = kState + rng() % 16;
    const uint32_t key = run % 4 == 0 ? state + rng() % (0x160 - 16) : kKey + rng() % 16;
    for (uint32_t i = 0; i < 16; ++i) g.Store8(key + i, uint8_t(rng()));
    const auto before = g_memory;
    SetAesAccelerated(false);
    XeCryptAesKey(g, state, key);
    const auto portable = g_memory;
    g_memory = before;
    SetAesAccelerated(true);
    XeCryptAesKey(g, state, key);
    if (g_memory != portable) {
      CHECK(!"the two paths differ");
      break;
    }
  }
}

}  // namespace

int main() {
  TestAesKeyPaths();
  TestRefusalsLogged();
  for (const bool accelerated : {true, false}) {
    SetAesAccelerated(accelerated);
    std::printf("AES instructions: %s\n", AesAccelerated() ? "yes" : "no");
    TestAesKeyVectors();
    TestSchedule();
    TestBlocks();
    TestCbc();
  }
  TestParve();
  std::printf(g_failures ? "sys_crypt_sched_tests: %d failures\n" : "sys_crypt_sched_tests: passed\n", g_failures);
  return g_failures ? 1 : 0;
}
