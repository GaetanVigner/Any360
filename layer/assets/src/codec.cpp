#include "any360/assets/codec.h"

#include <cstring>

namespace any360::assets {

namespace {
class Stored final : public Codec {
 public:
  uint8_t id() const override { return kStored; }
  const char* name() const override { return "stored"; }
  void Compress(std::span<const uint8_t> in, std::vector<uint8_t>& out) const override {
    out.insert(out.end(), in.begin(), in.end());
  }
  bool Decompress(std::span<const uint8_t> in, std::span<uint8_t> out) const override {
    if (in.size() != out.size()) return false;
    if (!in.empty()) std::memcpy(out.data(), in.data(), in.size());
    return true;
  }
};
}  // namespace

const Codec* FindCodec(uint8_t id) {
  static const Stored stored;
  return id == kStored ? &stored : nullptr;
}

}  // namespace any360::assets
