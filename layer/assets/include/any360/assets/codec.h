// How a pack's units are compressed. A pack names a codec by its id; one it does not know is an unreadable unit, and
// the title gets the original file.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace any360::assets {

class Codec {
 public:
  virtual ~Codec() = default;
  virtual uint8_t id() const = 0;
  virtual const char* name() const = 0;
  // `in` compressed, appended to `out`.
  virtual void Compress(std::span<const uint8_t> in, std::vector<uint8_t>& out) const = 0;
  // Exactly out.size() bytes from `in`; false when it does not hold them.
  virtual bool Decompress(std::span<const uint8_t> in, std::span<uint8_t> out) const = 0;
};

constexpr uint8_t kStored = 0;  // the bytes as they are

// The codec of a pack's id, or null.
const Codec* FindCodec(uint8_t id);

}  // namespace any360::assets
