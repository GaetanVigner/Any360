// XMemDecompressStream's input for the tests and benches: generated data compressed by the host's LZX encoder
// (lzx_cab.h, cabinet.dll's FCI on Windows) and framed as the XDK's XMemCompress frames a stream: each CAB block a
// chunk, its compressed size in two big-endian bytes when its frame is 32 KiB, else 0xFF, the frame's size and the
// compressed size in big-endian bytes. CAB follows an uncompressed block of odd length with a padding byte, which
// XMemCompress does not write: Compress takes those bytes out. Ways to cut a stream into calls and its output into
// blocks.
#pragma once

#include <cstdint>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <unordered_map>
#include <vector>

#include "any360/sys/ldi.h"
#include "any360/sys/xmem_stream.h"
#include "lzx_cab.h"

namespace any360::test::xmem {

using Bytes = std::vector<uint8_t>;

inline Bytes Text(size_t size, uint32_t seed) {
  static const char* kWords[] = {"the ", "stream ", "frame ", "window ", "of ", "LZX ", "decoder ", "block ", "\n",
                                 "tree ", "match ", "offset ", "length ", "and ", "a ", "resource ", "chunk ", ", "};
  std::mt19937 rng(seed);
  Bytes out;
  while (out.size() < size) {
    const char* w = kWords[rng() % (sizeof(kWords) / sizeof(kWords[0]))];
    out.insert(out.end(), w, w + std::strlen(w));
  }
  out.resize(size);
  return out;
}

inline Bytes Random(size_t size, uint32_t seed) {
  std::mt19937 rng(seed);
  Bytes out(size);
  for (auto& b : out) b = uint8_t(rng());
  return out;
}

// x86-like code with E8 calls (the encoder's E8 translation is used).
inline Bytes Code(size_t size, uint32_t seed) {
  std::mt19937 rng(seed);
  Bytes out;
  static const uint8_t kOps[][3] = {{0x8B, 0x45, 0xF8}, {0x89, 0x4D, 0xFC}, {0x83, 0xC4, 0x08}, {0x55, 0x8B, 0xEC}};
  while (out.size() < size) {
    if (rng() % 4 == 0) {
      out.push_back(0xE8);
      const uint32_t target = rng() % 0x60000;
      for (int i = 0; i < 4; ++i) out.push_back(uint8_t(target >> (8 * i)));
    } else {
      const auto& op = kOps[rng() % 4];
      out.insert(out.end(), op, op + 3);
    }
  }
  out.resize(size);
  return out;
}

// A random block repeated with edits: matches reaching back across frames and output blocks.
inline Bytes Repeats(size_t size, size_t period, uint32_t seed) {
  std::mt19937 rng(seed);
  const Bytes block = Random(period, seed + 1);
  Bytes out;
  while (out.size() < size) {
    out.insert(out.end(), block.begin(), block.end());
    for (int i = 0; i < 16; ++i) out[out.size() - 1 - rng() % period] = uint8_t(rng());
  }
  out.resize(size);
  return out;
}

// Texture-like blocks (DXT5): mostly literals.
inline Bytes Dxt(size_t size, uint32_t seed) {
  std::mt19937 rng(seed);
  Bytes out(size);
  for (size_t i = 0; i + 16 <= size; i += 16) {
    const uint32_t block = uint32_t(i / 16), x = block % 64, y = block / 64;
    out[i] = uint8_t(255 - (y & 63) * 3), out[i + 1] = uint8_t(rng() & 0x7F);
    for (int k = 2; k < 8; ++k) out[i + k] = uint8_t(rng());
    const uint16_t c0 = uint16_t((x * 31 / 64) << 11 | (y * 63 / 64) << 5 | ((x + y) & 31));
    out[i + 8] = uint8_t(c0), out[i + 9] = uint8_t(c0 >> 8), out[i + 10] = uint8_t(c0 >> 3), out[i + 11] = 0;
    for (int k = 12; k < 16; ++k) out[i + k] = uint8_t(rng());
  }
  return out;
}

// A stream of chunks; `offsets` where each chunk's header starts (and the stream's end last).
struct Stream {
  Bytes bytes;
  std::vector<size_t> offsets;
  size_t pads = 0;  // CAB padding bytes taken out
};

// The output of `stream` decoded in one call by a stream with a window of 2^bits.
inline Bytes DecodeWhole(const Stream& stream, size_t size, uint32_t bits) {
  any360::sys::XMemStream x;
  x.Init(1u << bits);
  Bytes out(size + 1);
  uint32_t written = uint32_t(out.size()), read = uint32_t(stream.bytes.size());
  x.Decompress(out.data(), written, stream.bytes.data(), read);
  out.resize(written);
  return out;
}

// Each chunk of `s`: where its bytes start, how many, its frame.
struct ChunkAt {
  size_t at;
  uint32_t size, frame;
};
inline std::vector<ChunkAt> Chunks(const Stream& s) {
  std::vector<ChunkAt> chunks;
  for (size_t i = 0; i + 1 < s.offsets.size(); ++i) {
    size_t at = s.offsets[i];
    uint32_t frame = 0x8000;
    if (s.bytes[at] == 0xFF) {
      frame = uint32_t(s.bytes[at + 1] << 8 | s.bytes[at + 2]);
      at += 3;
    }
    chunks.push_back({at + 2, uint32_t(s.bytes[at] << 8 | s.bytes[at + 1]), frame});
  }
  return chunks;
}

// `s` decoded a chunk at a time by the CAB decoder (which skips the padding bytes); empty when a chunk fails.
inline Bytes DecodeCab(const Stream& s, uint32_t bits) {
  any360::sys::LzxDecoder lzx;
  lzx.Init(bits);
  Bytes out;
  for (const ChunkAt& c : Chunks(s)) {
    out.resize(out.size() + c.frame);
    if (!lzx.Decompress(s.bytes.data() + c.at, c.size, out.data() + out.size() - c.frame, c.frame)) return {};
  }
  return out;
}

// `stream` without the padding bytes after its uncompressed blocks of odd length. An uncompressed block's bytes are
// its frame's bytes as they are: where such a run of the chunk ends (or at the next chunk's first byte when it ends its
// chunk) a byte the CAB decoder gives the same output for whichever of its bits is flipped is a padding byte, taken
// out of its chunk. Empty when the result does not decode to `data` without padding.
inline Stream WithoutPadding(Stream s, const Bytes& data, uint32_t bits) {
  if (s.bytes.empty()) return {};
  if (DecodeCab(s, bits) != data) {
    std::printf("  the CAB decoder does not give the data back\n");
    return {};
  }
  const std::vector<ChunkAt> chunks = Chunks(s);
  std::vector<size_t> candidates;
  size_t frame_start = 0;
  for (size_t k = 0; k < chunks.size(); ++k) {
    const ChunkAt& c = chunks[k];
    std::unordered_map<uint64_t, uint32_t> where;
    for (uint32_t p = 8; p <= c.frame && frame_start + p <= data.size(); ++p) {
      uint64_t key;
      std::memcpy(&key, data.data() + frame_start + p - 8, 8);
      where.emplace(key, p);
    }
    const auto run_end = [&](size_t i) -> int64_t {
      uint64_t key;
      std::memcpy(&key, s.bytes.data() + i - 8, 8);
      const auto f = where.find(key);
      return f == where.end() ? -1 : int64_t(f->second);
    };
    for (size_t i = c.at + 8; i <= c.at + c.size; ++i) {
      const int64_t p = run_end(i);
      if (p < 0) continue;
      const bool continues = i < c.at + c.size && uint32_t(p) < c.frame && run_end(i + 1) == p + 1;
      if (continues) continue;
      if (i < c.at + c.size) candidates.push_back(i);
      else if (k + 1 < chunks.size() && chunks[k + 1].size) candidates.push_back(chunks[k + 1].at);
    }
    frame_start += c.frame;
  }
  std::sort(candidates.begin(), candidates.end());
  candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
  std::vector<size_t> pads;
  for (const size_t q : candidates) {
    bool ignored = true;
    for (int bit = 0; bit < 8 && ignored; ++bit) {
      s.bytes[q] ^= uint8_t(1u << bit);
      ignored = DecodeCab(s, bits) == data;
      s.bytes[q] ^= uint8_t(1u << bit);
    }
    if (ignored) pads.push_back(q);
  }
  for (auto q = pads.rbegin(); q != pads.rend(); ++q) {
    const size_t chunk = size_t(std::upper_bound(s.offsets.begin(), s.offsets.end(), *q) - s.offsets.begin()) - 1;
    const size_t field = s.offsets[chunk] + (s.bytes[s.offsets[chunk]] == 0xFF ? 3 : 0);
    const uint32_t size = uint32_t(s.bytes[field] << 8 | s.bytes[field + 1]) - 1;
    s.bytes[field] = uint8_t(size >> 8);
    s.bytes[field + 1] = uint8_t(size);
    s.bytes.erase(s.bytes.begin() + ptrdiff_t(*q));
    for (size_t i = chunk + 1; i < s.offsets.size(); ++i) --s.offsets[i];
  }
  const Bytes out = DecodeWhole(s, data.size(), bits);
  if (out != data) {
    const size_t d = size_t(std::mismatch(out.begin(), out.begin() + ptrdiff_t(std::min(out.size(), data.size())),
                                          data.begin()).first - out.begin());
    std::printf("  without padding: %zu candidates, %zu padding bytes, %zu of %zu bytes out, first different %zu\n",
                candidates.size(), pads.size(), out.size(), data.size(), d);
    return {};
  }
  s.pads = pads.size();
  return s;
}

#if defined(_WIN32)
// `data` compressed with a window of 2^bits and framed; empty when the encoder failed.
inline Stream Compress(const Bytes& data, uint32_t bits) {
  Stream s;
  for (const cab::Chunk& c : cab::CabChunks(data, bits)) {
    s.offsets.push_back(s.bytes.size());
    const uint32_t size = uint32_t(c.data.size());
    if (c.frame != 0x8000) {
      s.bytes.push_back(0xFF);
      s.bytes.push_back(uint8_t(c.frame >> 8));
      s.bytes.push_back(uint8_t(c.frame));
    }
    s.bytes.push_back(uint8_t(size >> 8));
    s.bytes.push_back(uint8_t(size));
    s.bytes.insert(s.bytes.end(), c.data.begin(), c.data.end());
  }
  if (!s.bytes.empty()) s.offsets.push_back(s.bytes.size());
  return WithoutPadding(std::move(s), data, bits);
}
#endif

// Cuts of a stream of `size` bytes into calls: every cut the list gives, then the end.
inline std::vector<uint32_t> Pieces(size_t size, const std::vector<size_t>& cuts) {
  std::vector<uint32_t> pieces;
  size_t at = 0;
  for (size_t c : cuts) {
    if (c <= at || c >= size) continue;
    pieces.push_back(uint32_t(c - at));
    at = c;
  }
  pieces.push_back(uint32_t(size - at));
  return pieces;
}

}  // namespace any360::test::xmem
