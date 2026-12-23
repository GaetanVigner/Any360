// A game archive read without the title's code: its units, and each one's unpacked bytes.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace any360::assets {

struct ContainerUnit {
  std::string name;
  uint32_t crc = 0;  // CRC-32 of the unpacked bytes, as the archive gives it
  uint32_t packed_bytes = 0, unpacked_bytes = 0;
  uint64_t at = 0;  // where the archive puts it
  uint32_t method = 0;
};

class Container {
 public:
  virtual ~Container() = default;
  const std::vector<ContainerUnit>& units() const { return units_; }
  // The unit of that name, or -1.
  int64_t Find(std::string_view name) const;
  uint64_t file_bytes() const { return file_bytes_; }
  // A hash of the archive's own index: another archive, or the same one updated, gives another.
  uint64_t index_hash() const { return index_hash_; }
  // The unit's unpacked bytes into `out` (replaced; `packed` is reused), their size and CRC checked. Not for two threads
  // at once: each opens its own.
  virtual bool Unpack(size_t unit, std::vector<uint8_t>& packed, std::vector<uint8_t>& out, std::string& error) = 0;

 protected:
  std::vector<ContainerUnit> units_;
  std::unordered_map<std::string, size_t> names_;
  uint64_t file_bytes_ = 0, index_hash_ = 0;
};

// A zip file: entries stored or deflated. Refused, with a message: ZIP64, several disks, a damaged directory. An
// encrypted entry or another method is refused when it is unpacked.
std::unique_ptr<Container> OpenZip(const std::filesystem::path& path, std::string& error);

uint32_t Crc32(const uint8_t* data, size_t size);

}  // namespace any360::assets
