#include "any360/sys/crypt_more.h"

#include <algorithm>
#include <bit>
#include <cstring>

#include "any360/sys/crypt.h"
#include "crypt_blocks.h"

namespace any360::sys {
namespace {

constexpr uint32_t kSha256StateSize = 0x64, kSha256Hash = 4;
constexpr uint32_t kSha512StateSize = 0xC8, kSha512Words = 8, kSha512Block = 128;
constexpr uint32_t kMd5Words = 4, kMd5Count = 0, kMd5Buffer = 0x14, kMd5StateSize = 0x54;

constexpr uint32_t kSha224Initial[8] = {0xc1059ed8, 0x367cd507, 0x3070dd17, 0xf70e5939,
                                        0xffc00b31, 0x68581511, 0x64f98fa7, 0xbefa4fa4};
constexpr uint64_t kSha384Initial[8] = {0xcbbb9d5dc1059ed8, 0x629a292a367cd507, 0x9159015a3070dd17, 0x152fecd8f70e5939,
                                        0x67332667ffc00b31, 0x8eb44a8768581511, 0xdb0c2e0d64f98fa7, 0x47b5481dbefa4fa4};
constexpr uint64_t kSha512Initial[8] = {0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
                                        0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};

struct Parts {
  uint32_t at[3], size[3];
};

void OneCall(Guest g, const uint64_t (&initial)[8], const Parts& parts, uint32_t out, uint32_t out_size) {
  uint64_t h[8];
  std::memcpy(h, initial, sizeof h);
  uint8_t block[2 * kSha512Block];
  uint32_t buffered = 0, count = 0;
  for (int i = 0; i < 3; ++i) {
    if (!parts.at[i] || !parts.size[i]) continue;
    const uint8_t* data = g.host(parts.at[i]);
    uint32_t size = parts.size[i];
    count += size;
    if (buffered) {
      const uint32_t n = std::min(kSha512Block - buffered, size);
      std::memcpy(block + buffered, data, n);
      buffered += n, data += n, size -= n;
      if (buffered < kSha512Block) continue;
      crypt_blocks::Sha512(h, block, 1);
    }
    crypt_blocks::Sha512(h, data, size / kSha512Block);
    buffered = size % kSha512Block;
    std::memcpy(block, data + (size - buffered), buffered);
  }
  const uint32_t length = buffered < 112 ? kSha512Block : 2 * kSha512Block;
  block[buffered] = 0x80;
  std::memset(block + buffered + 1, 0, length - buffered - 1);
  const uint32_t bits = count << 3;
  for (int i = 0; i < 4; ++i) block[length - 4 + i] = uint8_t(bits >> (24 - 8 * i));
  crypt_blocks::Sha512(h, block, length / kSha512Block);
  uint8_t digest[64];
  for (int i = 0; i < 64; ++i) digest[i] = uint8_t(h[i / 8] >> (56 - 8 * (i % 8)));
  if (out && out_size) std::memcpy(g.host(out), digest, std::min<uint32_t>(64, out_size));
}

Md5 LoadMd5(Guest g, uint32_t state) {
  uint32_t abcd[4];
  for (int i = 0; i < 4; ++i) abcd[i] = g.Load32(state + kMd5Words + 4 * i);
  return Md5(abcd, g.host(state + kMd5Buffer), g.Load32(state + kMd5Count));
}

}  // namespace

void XeCryptSha224Init(Guest g, uint32_t state) {
  std::memset(g.host(state), 0, kSha256StateSize);
  for (uint32_t i = 0; i < 8; ++i) g.Store32(state + kSha256Hash + 4 * i, kSha224Initial[i]);
}

void XeCryptSha384Init(Guest g, uint32_t state) {
  std::memset(g.host(state), 0, kSha512StateSize);
  for (uint32_t i = 0; i < 8; ++i) g.Store64(state + kSha512Words + 8 * i, kSha384Initial[i]);
}

void XeCryptSha384Update(Guest g, uint32_t state, uint32_t input, uint32_t size) {
  XeCryptSha512Update(g, state, input, size);
}

void XeCryptSha384Final(Guest g, uint32_t state, uint32_t out, uint32_t out_size) {
  XeCryptSha512Final(g, state, out, out_size);
}

void XeCryptSha384(Guest g, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2, uint32_t in3, uint32_t size3,
                   uint32_t out, uint32_t out_size) {
  OneCall(g, kSha384Initial, {{in1, in2, in3}, {size1, size2, size3}}, out, out_size);
}

void XeCryptSha512(Guest g, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2, uint32_t in3, uint32_t size3,
                   uint32_t out, uint32_t out_size) {
  OneCall(g, kSha512Initial, {{in1, in2, in3}, {size1, size2, size3}}, out, out_size);
}

void XeCryptHmacMd5Init(Guest g, uint32_t state, uint32_t key, uint32_t key_size) {
  uint8_t inner[64], outer[64];
  std::memset(inner, 0x36, sizeof inner);
  std::memset(outer, 0x5C, sizeof outer);
  for (uint32_t i = 0; i < std::min<uint32_t>(key_size, 64); ++i) {
    const uint8_t byte = g.Load8(key + i);
    inner[i] ^= byte, outer[i] ^= byte;
  }
  std::memset(g.host(state), 0, 2 * kMd5StateSize);
  const uint8_t* pads[2] = {inner, outer};
  for (uint32_t half = 0; half < 2; ++half) {
    Md5 md5;
    md5.Update(pads[half], 64);
    const uint32_t at = state + half * kMd5StateSize;
    for (uint32_t i = 0; i < 4; ++i) g.Store32(at + kMd5Words + 4 * i, md5.words()[i]);
    g.Store32(at + kMd5Count, 64);
  }
}

void XeCryptHmacMd5Update(Guest g, uint32_t state, uint32_t input, uint32_t size) {
  XeCryptMd5Update(g, state, input, size);
}

void XeCryptHmacMd5Final(Guest g, uint32_t state, uint32_t out, uint32_t out_size) {
  Md5 inner = LoadMd5(g, state);
  const auto digest = inner.Final();
  std::memcpy(g.host(state + kMd5Words), digest.data(), 16);
  Md5 outer = LoadMd5(g, state + kMd5StateSize);
  outer.Update(digest.data(), 16);
  const auto result = outer.Final();
  std::memcpy(g.host(state + kMd5StateSize + kMd5Words), result.data(), 16);
  if (out && out_size) std::memcpy(g.host(out), result.data(), std::min<uint32_t>(16, out_size));
}

void XeCryptBnDw_Zero(Guest g, uint32_t data, uint32_t count) {
  if (count) std::memset(g.host(data), 0, size_t(count) * 4);
}

void XeCryptBnDw_Copy(Guest g, uint32_t source, uint32_t dest, uint32_t count) {
  if (count) std::memmove(g.host(dest), g.host(source), size_t(count) * 4);
}

void XeCryptBnDw_SwapLeBe(Guest g, uint32_t source, uint32_t dest, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t v;
    std::memcpy(&v, g.host(source + 4 * i), 4);
    v = std::byteswap(v);
    std::memcpy(g.host(dest + 4 * i), &v, 4);
  }
}

void XeCryptBnQw_Zero(Guest g, uint32_t data, uint32_t count) {
  if (count) std::memset(g.host(data), 0, size_t(count) * 8);
}

void XeCryptBnQw_SwapLeBe(Guest g, uint32_t source, uint32_t dest, uint32_t count) {
  XeCryptBnDw_SwapLeBe(g, source, dest, count * 2);
}

void XeCryptBnQw_SwapDwQw(Guest g, uint32_t source, uint32_t dest, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
    uint64_t v;
    std::memcpy(&v, g.host(source + 8 * i), 8);
    v = std::rotl(v, 32);
    std::memcpy(g.host(dest + 8 * i), &v, 8);
  }
}

}  // namespace any360::sys
