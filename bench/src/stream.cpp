#include "stream.h"

#include <cstring>

#include "city.h"
#include "lzx_cab.h"

namespace any360::bench {

namespace {

uint32_t Mix32(uint32_t x) {
  x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
  return x;
}

void Put32(std::vector<uint8_t>& out, size_t at, uint32_t v) { std::memcpy(out.data() + at, &v, 4); }
uint32_t Get32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

// A mesh blob: vertices of a lumpy grid (big-endian floats, as a title keeps them); a sound bank: a few tones.
std::vector<uint8_t> Blob(uint32_t pool, uint32_t cycle) {
  const uint32_t bytes = pool == 0 ? 0x10000 + (cycle * 7 % 16) * 0x1000 : 0x30000 + (cycle % 4) * 0x4000;
  std::vector<uint8_t> out(bytes);
  for (uint32_t i = 0; i + 4 <= bytes; i += 4) {
    float v;
    if (pool == 0) {
      const uint32_t vertex = i / 24, component = i / 4 % 6;
      const float x = float(vertex % 64), z = float(vertex / 64 % 64);
      v = component == 0 ? x : component == 2 ? z : component == 1 ? float(Mix32(vertex + cycle * 4099) % 1000) / 250.0f
                                                                    : float(component) * 0.25f;
    } else {
      const uint32_t sample = i / 4;
      v = float(int32_t(Mix32(sample / 64 + cycle * 31) % 2001) - 1000) / 1000.0f * float(sample % 64) / 64.0f;
    }
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    bits = (bits >> 24) | (bits >> 8 & 0xFF00) | (bits << 8 & 0xFF0000) | (bits << 24);
    std::memcpy(out.data() + i, &bits, 4);
  }
  return out;
}

}  // namespace

std::vector<uint8_t> BuildPack(std::string& error, bool uncompressed) {
  std::vector<uint8_t> pack(kPackHeaderBytes);
  std::vector<StreamEntry> entries(kStreamEntries);
  auto align = [&] { pack.resize((pack.size() + 0xFFF) & ~size_t(0xFFF)); };
  for (uint32_t cycle = 0; cycle < kStreamCycle; ++cycle) {
    for (uint32_t slot = 0; slot < kStreamPerFrame; ++slot) {
      StreamEntry& e = entries[cycle * kStreamPerFrame + slot];
      align();
      e.offset = uint32_t(pack.size());
      std::vector<uint8_t> data;
      if (slot < 2) {
        e.target = slot == 0 ? 12 + cycle % 4 : 8 + cycle % 4;
        data.resize(TextureBytes(e.target));
        City::TextureContent(e.target, e.target * 1013 + 7 + cycle + (slot == 0 ? 5000 : 9000), data.data());
      } else {
        e.target = slot - 2;
        data = Blob(e.target, cycle);
      }
      e.raw = uint32_t(data.size());
      if (slot == 1 && !uncompressed) {
        e.kind = kStreamLzxTexture;
        const std::vector<test::cab::Chunk> chunks = test::cab::CabChunks(data, kLzxWindowBits);
        uint32_t delivered = 0;
        for (const test::cab::Chunk& c : chunks) delivered += c.frame;
        if (chunks.empty() || delivered != e.raw) {
          error = "the host's LZX encoder (cabinet.dll) failed";
          return {};
        }
        e.chunks = uint32_t(chunks.size());
        for (const test::cab::Chunk& c : chunks) {
          const uint16_t sizes[2] = {uint16_t(c.data.size()), uint16_t(c.frame)};
          const uint8_t* p = reinterpret_cast<const uint8_t*>(sizes);
          pack.insert(pack.end(), p, p + 4);
          pack.insert(pack.end(), c.data.begin(), c.data.end());
        }
      } else {
        e.kind = slot <= 1 ? kStreamRawTexture : kStreamBlob;
        pack.insert(pack.end(), data.begin(), data.end());
      }
      e.stored = uint32_t(pack.size() - e.offset);
    }
  }
  align();
  const uint32_t header[4] = {kPackMagic, kPackVersion, kStreamCycle, kStreamEntries};
  std::memcpy(pack.data(), header, sizeof(header));
  std::memcpy(pack.data() + sizeof(header), entries.data(), entries.size() * sizeof(StreamEntry));
  const size_t trailer = pack.size();
  pack.resize(trailer + kPackTrailerBytes);
  Put32(pack, trailer, kPackTrailerMagic);
  Put32(pack, trailer + 4, kPackVersion);
  Put32(pack, trailer + 8, uint32_t(pack.size()));
  return pack;
}

bool ParsePack(const uint8_t* header, const uint8_t* trailer, uint64_t file_bytes, std::vector<StreamEntry>& entries) {
  if (file_bytes < kPackHeaderBytes + kPackTrailerBytes || file_bytes > 0xFFFFFFFFu) return false;
  if (Get32(header) != kPackMagic || Get32(header + 4) != kPackVersion || Get32(header + 8) != kStreamCycle ||
      Get32(header + 12) != kStreamEntries) {
    return false;
  }
  if (Get32(trailer) != kPackTrailerMagic || Get32(trailer + 4) != kPackVersion || Get32(trailer + 8) != file_bytes) return false;
  entries.resize(kStreamEntries);
  std::memcpy(entries.data(), header + 16, kStreamEntries * sizeof(StreamEntry));
  for (const StreamEntry& e : entries) {
    if (e.offset < kPackHeaderBytes || uint64_t(e.offset) + e.stored > file_bytes - kPackTrailerBytes) return false;
    if (e.raw > kStreamBlobMaxBytes || (e.kind == kStreamLzxTexture && (e.chunks == 0 || e.stored > kStreamBlobMaxBytes))) return false;
  }
  return true;
}

std::vector<uint8_t> LevelFile(uint32_t index) {
  std::vector<uint8_t> out(kLevelFileBytes);
  for (uint32_t i = 0; i < kLevelFileBytes; ++i) out[i] = uint8_t(Mix32(index * 977 + i));
  return out;
}

}  // namespace any360::bench
