// The schedule's layout and Parve's loop follow ExCrypt (https://github.com/emoose/ExCrypt), copyright (c) 2020 emoose,
// BSD 3-Clause License: the terms in LICENSE, under its copyright line.
#include "any360/sys/crypt_sched.h"

#include <array>
#include <bit>
#include <cstring>

#include "any360/sys/xam_messages.h"

#if defined(__x86_64__) || defined(_M_X64)
#include <wmmintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#define ANY360_AES_NI 1
#endif

namespace any360::sys {
namespace {

constexpr uint32_t kScheduleRounds = 0x1D0;

struct Tables {
  std::array<uint8_t, 256> s{}, inv{};
};

// The S-box from the multiplicative inverse in GF(2^8) and the affine map (FIPS 197).
constexpr Tables kBox = [] {
  Tables t;
  uint8_t p = 1, q = 1;
  do {
    p = uint8_t(p ^ (p << 1) ^ (p & 0x80 ? 0x1B : 0));
    q ^= uint8_t(q << 1), q ^= uint8_t(q << 2), q ^= uint8_t(q << 4);
    if (q & 0x80) q ^= 0x09;
    t.s[p] = uint8_t(q ^ std::rotl(q, 1) ^ std::rotl(q, 2) ^ std::rotl(q, 3) ^ std::rotl(q, 4) ^ 0x63);
  } while (p != 1);
  t.s[0] = 0x63;
  for (int i = 0; i < 256; ++i) t.inv[t.s[i]] = uint8_t(i);
  return t;
}();

constexpr uint8_t Twice(uint8_t a) { return uint8_t((a << 1) ^ (a & 0x80 ? 0x1B : 0)); }

void MixColumns(uint8_t* block) {
  for (int c = 0; c < 16; c += 4) {
    const uint8_t a0 = block[c], a1 = block[c + 1], a2 = block[c + 2], a3 = block[c + 3];
    const uint8_t all = uint8_t(a0 ^ a1 ^ a2 ^ a3);
    block[c] = uint8_t(a0 ^ all ^ Twice(uint8_t(a0 ^ a1)));
    block[c + 1] = uint8_t(a1 ^ all ^ Twice(uint8_t(a1 ^ a2)));
    block[c + 2] = uint8_t(a2 ^ all ^ Twice(uint8_t(a2 ^ a3)));
    block[c + 3] = uint8_t(a3 ^ all ^ Twice(uint8_t(a3 ^ a0)));
  }
}

// InvMixColumns is MixColumns after adding 4 * (a0 ^ a2) to the even rows and 4 * (a1 ^ a3) to the odd ones.
void InvMixColumns(uint8_t* block) {
  for (int c = 0; c < 16; c += 4) {
    const uint8_t u = Twice(Twice(uint8_t(block[c] ^ block[c + 2])));
    const uint8_t v = Twice(Twice(uint8_t(block[c + 1] ^ block[c + 3])));
    block[c] ^= u, block[c + 1] ^= v, block[c + 2] ^= u, block[c + 3] ^= v;
  }
  MixColumns(block);
}

void AddKey(uint8_t* block, const uint8_t* key) {
  for (int i = 0; i < 16; ++i) block[i] ^= key[i];
}

void EncryptPortable(const uint8_t* keys, int rounds, uint8_t* block) {
  AddKey(block, keys);
  for (int round = 1; round <= rounds; ++round) {
    uint8_t t[16];
    for (int i = 0; i < 16; ++i) t[i] = kBox.s[block[(i + 4 * (i % 4)) % 16]];
    if (round != rounds) MixColumns(t);
    AddKey(t, keys + 16 * round);
    std::memcpy(block, t, 16);
  }
}

void DecryptPortable(const uint8_t* keys, int rounds, uint8_t* block) {
  AddKey(block, keys);
  for (int round = 1; round <= rounds; ++round) {
    uint8_t t[16];
    for (int i = 0; i < 16; ++i) t[i] = kBox.inv[block[(i + 16 - 4 * (i % 4)) % 16]];
    if (round != rounds) InvMixColumns(t);
    AddKey(t, keys + 16 * round);
    std::memcpy(block, t, 16);
  }
}

#ifdef ANY360_AES_NI
bool HasAes() {
  // CPUID leaf 1, ECX bit 25.
#if defined(_MSC_VER)
  int leaf[4];
  __cpuid(leaf, 1);
  return leaf[2] >> 25 & 1;
#else
  unsigned a, b, c, d;
  return __get_cpuid(1, &a, &b, &c, &d) && (c >> 25 & 1);
#endif
}

__attribute__((target("aes"))) void CbcNi(const uint8_t* keys, int rounds, const uint8_t* in, uint8_t* out, uint64_t blocks,
                                          uint8_t* feed, bool encrypt) {
  __m128i chain = _mm_loadu_si128(reinterpret_cast<const __m128i*>(feed));
  __m128i key[15];
  for (int i = 0; i <= rounds; ++i) key[i] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(keys + 16 * i));
  for (uint64_t n = 0; n < blocks; ++n) {
    const __m128i input = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + 16 * n));
    __m128i x = _mm_xor_si128(encrypt ? _mm_xor_si128(input, chain) : input, key[0]);
    if (encrypt) {
      for (int i = 1; i < rounds; ++i) x = _mm_aesenc_si128(x, key[i]);
      x = _mm_aesenclast_si128(x, key[rounds]);
      chain = x;
    } else {
      for (int i = 1; i < rounds; ++i) x = _mm_aesdec_si128(x, key[i]);
      x = _mm_xor_si128(_mm_aesdeclast_si128(x, key[rounds]), chain);
      chain = input;
    }
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 16 * n), x);
  }
  _mm_storeu_si128(reinterpret_cast<__m128i*>(feed), chain);
}
#else
bool HasAes() { return false; }
#endif

const bool kHasAes = HasAes();
bool g_aes_accelerated = kHasAes;

// Chained blocks under the `rounds + 1` keys at `keys`, `feed` updated in place.
void Cbc(const uint8_t* keys, int rounds, const uint8_t* in, uint8_t* out, uint64_t blocks, uint8_t* feed, bool encrypt) {
#ifdef ANY360_AES_NI
  if (g_aes_accelerated) return CbcNi(keys, rounds, in, out, blocks, feed, encrypt);
#endif
  for (uint64_t n = 0; n < blocks; ++n) {
    uint8_t input[16], block[16];
    std::memcpy(input, in + 16 * n, 16);
    std::memcpy(block, input, 16);
    if (encrypt) {
      AddKey(block, feed);
      EncryptPortable(keys, rounds, block);
      std::memcpy(feed, block, 16);
    } else {
      DecryptPortable(keys, rounds, block);
      AddKey(block, feed);
      std::memcpy(feed, input, 16);
    }
    std::memcpy(out + 16 * n, block, 16);
  }
}

// The guest schedule's keys for one direction, or 0 rounds when its round count is not AES's.
int LoadKeys(Guest g, uint32_t state, bool encrypt, uint8_t (&keys)[240]) {
  const uint32_t stored = g.Load32(state + kScheduleRounds);
  if (stored != 9 && stored != 11 && stored != 13) {
    xmsg::LogLineOnce("xboxkrnl: XeCryptAes call with a key schedule of no AES round count");
    return 0;
  }
  const int rounds = int(stored) + 1;
  std::memcpy(keys, g.host(state + (encrypt ? 0 : 16 * rounds)), size_t(16 * (rounds + 1)));
  return rounds;
}

void GuestCbc(Guest g, uint32_t state, uint32_t input, uint32_t size, uint32_t out, uint32_t feed, bool encrypt) {
  uint8_t keys[240];
  const int rounds = LoadKeys(g, state, encrypt, keys);
  const uint64_t blocks = (uint64_t(size) + 15) / 16;
  if (!rounds || !blocks) return;
  uint8_t chain[16];
  std::memcpy(chain, g.host(feed), 16);
  Cbc(keys, rounds, g.host(input), g.host(out), blocks, chain, encrypt);
  std::memcpy(g.host(feed), chain, 16);
}

void GuestOne(Guest g, uint32_t state, uint32_t input, uint32_t out, bool encrypt) {
  uint8_t keys[240];
  const int rounds = LoadKeys(g, state, encrypt, keys);
  if (!rounds) return;
  uint8_t zero[16] = {};
  Cbc(keys, rounds, g.host(input), g.host(out), 1, zero, encrypt);
}

// Eight rounds counting down, each passing through the eight bytes and the copy of byte 0 kept past them.
void Parve(const uint8_t* key, const uint8_t* sbox, uint8_t (&block)[9]) {
  block[8] = block[0];
  for (int round = 8; round > 0; --round) {
    for (int j = 0; j < 8; ++j) {
      const uint8_t y = uint8_t(sbox[uint8_t(key[j] + block[j] + round)] + block[j + 1]);
      block[j + 1] = std::rotl(y, 1);
    }
    block[0] = block[8];
  }
}

}  // namespace

bool AesAccelerated() { return g_aes_accelerated; }
void SetAesAccelerated(bool on) { g_aes_accelerated = on && kHasAes; }

void XeCryptAesCreateKeySchedule(Guest g, uint32_t key, uint32_t key_size, uint32_t state) {
  if (key_size != 16 && key_size != 24 && key_size != 32) {
    xmsg::LogLineOnce("xboxkrnl: XeCryptAesCreateKeySchedule of a key size AES does not have");
    return;
  }
  const int words = int(key_size / 4), rounds = words + 6;
  uint8_t enc[240], dec[240];
  std::memcpy(enc, g.host(key), key_size);
  uint8_t rcon = 1;
  for (int i = words; i < 4 * (rounds + 1); ++i) {
    uint8_t t[4];
    std::memcpy(t, enc + 4 * (i - 1), 4);
    if (i % words == 0) {
      const uint8_t first = t[0];
      t[0] = uint8_t(kBox.s[t[1]] ^ rcon), t[1] = kBox.s[t[2]], t[2] = kBox.s[t[3]], t[3] = kBox.s[first];
      rcon = Twice(rcon);
    } else if (words == 8 && i % words == 4) {
      for (uint8_t& b : t) b = kBox.s[b];
    }
    for (int j = 0; j < 4; ++j) enc[4 * i + j] = uint8_t(enc[4 * (i - words) + j] ^ t[j]);
  }
  for (int round = 0; round <= rounds; ++round) {
    std::memcpy(dec + 16 * round, enc + 16 * (rounds - round), 16);
    if (round != 0 && round != rounds) InvMixColumns(dec + 16 * round);
  }
  std::memcpy(g.host(state), enc, size_t(16 * rounds));
  std::memcpy(g.host(state + 16 * rounds), dec, size_t(16 * (rounds + 1)));
  g.Store32(state + kScheduleRounds, uint32_t(rounds - 1));
}

void XeCryptAesEncryptOne(Guest g, uint32_t state, uint32_t input, uint32_t out) { GuestOne(g, state, input, out, true); }
void XeCryptAesDecryptOne(Guest g, uint32_t state, uint32_t input, uint32_t out) { GuestOne(g, state, input, out, false); }

void XeCryptAesCbcEncrypt(Guest g, uint32_t state, uint32_t input, uint32_t size, uint32_t out, uint32_t feed) {
  GuestCbc(g, state, input, size, out, feed, true);
}
void XeCryptAesCbcDecrypt(Guest g, uint32_t state, uint32_t input, uint32_t size, uint32_t out, uint32_t feed) {
  GuestCbc(g, state, input, size, out, feed, false);
}

void XeCryptParveEcb(Guest g, uint32_t key, uint32_t sbox, uint32_t input, uint32_t out) {
  uint8_t block[9];
  std::memcpy(block, g.host(input), 8);
  Parve(g.host(key), g.host(sbox), block);
  std::memcpy(g.host(out), block, 8);
}

void XeCryptParveCbcMac(Guest g, uint32_t key, uint32_t sbox, uint32_t iv, uint32_t input, uint32_t size, uint32_t out) {
  uint8_t block[9];
  std::memcpy(block, g.host(iv), 8);
  for (uint32_t n = 0; n < size / 8; ++n) {
    for (int i = 0; i < 8; ++i) block[i] ^= g.Load8(input + 8 * n + i);
    Parve(g.host(key), g.host(sbox), block);
  }
  std::memcpy(g.host(out), block, 8);
}

}  // namespace any360::sys
