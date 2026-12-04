// The stream scene's pack file: what a title streams from disc while it renders. kStreamCycle frames' worth of
// entries, four a frame: an 8888 texture stored raw (read straight into the texture), a DXT5 texture stored as LZX
// chunks (read into a staging buffer, decompressed into the texture with LDIDecompress), and two blobs a title keeps
// beside its textures (mesh data, a sound bank). All of it generated from seeds; the LZX chunks by the host's encoder.
//
// Layout (little-endian): a header of kPackHeaderBytes (magic, version, cycle, entry count, then the entries), the
// entries' data, each at a 4 KB boundary, and a trailer last (magic, the pack's size): a pack cut short has no
// trailer and is made again. An LZX entry's data is its chunks, each a 16-bit compressed size, a 16-bit decompressed
// size and the chunk.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace any360::bench {

constexpr uint32_t kStreamCycle = 64, kStreamPerFrame = 4;
constexpr uint32_t kStreamEntries = kStreamCycle * kStreamPerFrame;
constexpr uint32_t kPackMagic = 0x4B503641u /* "A6PK" */, kPackVersion = 1, kPackTrailerMagic = 0x444E4541u;
constexpr uint32_t kPackHeaderBytes = 0x2000, kPackTrailerBytes = 16;
constexpr uint32_t kLzxWindowBits = 15, kLzxFrameBytes = 0x8000;
constexpr uint32_t kLevelFiles = 16, kLevelFileBytes = 512;
constexpr uint32_t kStreamBlobMaxBytes = 0x40000;  // the largest blob (a pool's size)

enum StreamKind : uint32_t { kStreamRawTexture = 0, kStreamLzxTexture = 1, kStreamBlob = 2 };

struct StreamEntry {
  uint32_t offset = 0;  // in the pack
  uint32_t stored = 0;  // bytes in the pack (a read's length)
  uint32_t raw = 0;     // bytes delivered (decompressed)
  uint32_t kind = 0;
  uint32_t target = 0;  // a texture's index, or the blob's pool (0 mesh, 1 sound bank)
  uint32_t chunks = 0;  // LZX chunks
};
static_assert(sizeof(StreamEntry) == 24);

// Entry `slot` (0 to kStreamPerFrame - 1) of `frame`.
inline uint32_t StreamEntryIndex(uint32_t frame, uint32_t slot) { return (frame % kStreamCycle) * kStreamPerFrame + slot; }

// The whole pack; empty (and `error` set) when the host's LZX encoder fails.
// `uncompressed`: the LZX texture stored decompressed, read straight into its texture (assets decompressed ahead of time).
std::vector<uint8_t> BuildPack(std::string& error, bool uncompressed = false);
// The entries of a pack's header and trailer; false when they are not a whole pack of this version.
bool ParsePack(const uint8_t* header, const uint8_t* trailer, uint64_t file_bytes, std::vector<StreamEntry>& entries);
// A level file's bytes (the attribute and open churn's files).
std::vector<uint8_t> LevelFile(uint32_t index);

}  // namespace any360::bench
