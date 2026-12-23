// The asset pack: a title's units in their clean form, beside its own files, which stay the fallback. Little-endian.
//
//   header   64 bytes
//   units    each on 64 bytes: its recipe (textures), then its clean bytes through the codec
//   index    64 bytes a unit, sorted by key
//   sources  24 bytes an archive: its path, size and index hash when the pack was made
//   strings  u16 length + bytes: archives' paths, units' names
//
// The index, the sources and the strings are one block to the file's end, hashed by the header. Any difference (another
// version, a cut or damaged file, an archive or a unit that changed, a codec this build has not) means no unit: the
// title reads its original file.
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "codec.h"
#include "texture_recipe.h"

namespace any360::assets {

constexpr uint32_t kPackVersion = 1;
constexpr uint32_t kUnitAlignment = 64;

struct PackHeader {
  char magic[8];  // "A360PACK"
  uint32_t version, header_bytes;
  uint32_t units, sources;
  uint64_t index_at, sources_at, strings_at, strings_bytes;
  uint64_t tables_hash;  // of [index_at, end of file)
};
static_assert(sizeof(PackHeader) == 64);

enum class UnitType : uint8_t { kOpaque = 0, kTexture = 1 };

struct PackEntry {
  uint64_t key;          // UnitKey of the archive's path and the unit's name
  uint64_t at;           // in the pack
  uint64_t stored_hash;  // of the stored bytes (recipe and codec's output)
  uint64_t source_at;    // the unit in its archive: offset, packed size
  uint32_t source_packed;
  uint32_t stored_bytes, recipe_bytes;  // recipe_bytes of stored_bytes come first
  uint32_t clean_bytes;                 // what the codec gives back
  uint32_t unit_bytes, unit_crc;        // the original unpacked unit
  uint32_t name_at;                     // in the strings
  uint16_t source;                      // its archive
  UnitType type;
  uint8_t codec;
};
static_assert(sizeof(PackEntry) == 64);

struct PackSource {
  uint32_t path_at, reserved;
  uint64_t file_bytes, index_hash;
};
static_assert(sizeof(PackSource) == 24);

// The key of a unit: its archive's path from the game's root and its name, ASCII case and slash direction ignored.
uint64_t UnitKey(std::string_view archive, std::string_view name);

// What the archive says of a unit when the title opens it: a pack made from another one does not match.
struct UnitSource {
  uint64_t at = 0;
  uint32_t packed_bytes = 0, unpacked_bytes = 0, crc = 0;
};

// Writes a pack to `path`.tmp, renamed to `path` by Finish; without Finish nothing is left.
class PackWriter {
 public:
  ~PackWriter();
  bool Open(const std::filesystem::path& path, std::string& error);
  // The archive the next units come from.
  bool AddSource(std::string_view path, uint64_t file_bytes, uint64_t index_hash, std::string& error);
  // `recipe`: SaveRecipe's bytes, a multiple of 16 (textures), or empty. `packed`: `clean_bytes` through `codec`.
  bool Add(std::string_view name, UnitType type, const UnitSource& source, std::span<const uint8_t> recipe,
           std::span<const uint8_t> packed, uint32_t clean_bytes, const Codec& codec, std::string& error);
  bool Finish(std::string& error);
  uint64_t bytes() const { return at_; }

 private:
  uint32_t AddString(std::string_view s);
  std::filesystem::path path_, temporary_;
  std::ofstream file_;
  uint64_t at_ = 0;
  std::vector<PackEntry> entries_;
  std::vector<PackSource> sources_;
  std::vector<std::string> source_paths_;
  std::vector<uint8_t> strings_;
};

// A unit taken from a pack, its buffers reused from one Load to the next.
struct PackUnit {
  UnitType type = UnitType::kOpaque;
  uint32_t bytes = 0;  // the original's
  TextureRecipe recipe;
  std::vector<uint8_t> clean;
  std::vector<uint8_t> stored;
  // The original bytes [offset, offset + out.size()); false past its end.
  bool Read(uint32_t offset, std::span<uint8_t> out) const;
};

class PackReader {
 public:
  enum class Result { kOk, kMissing, kStale, kCorrupt };

  // Reads and checks the tables. False with `error`: no unit is served.
  bool Open(const std::filesystem::path& path, std::string& error);
  // Whether the pack was made from this archive as it is now: a unit is served only from one that was.
  Result CheckSource(std::string_view archive, uint64_t file_bytes, uint64_t index_hash) const;
  // The entry of a unit; null when it is missing (or, with `source`, stale), `result` saying which.
  const PackEntry* Find(std::string_view archive, std::string_view name, const UnitSource* source, Result& result) const;
  // The entry's unit into `out`, checked. Not for two threads at once: each opens its own.
  Result Load(const PackEntry& entry, PackUnit& out);

  std::span<const PackEntry> entries() const { return entries_; }
  std::span<const PackSource> sources() const { return sources_; }
  std::string_view String(uint32_t at) const;

 private:
  std::ifstream file_;
  std::vector<PackEntry> entries_;
  std::vector<PackSource> sources_;
  std::vector<uint8_t> strings_;
};

const char* ResultName(PackReader::Result result);

}  // namespace any360::assets
