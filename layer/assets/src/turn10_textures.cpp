#include "any360/assets/turn10_textures.h"

#include <algorithm>
#include <bit>

namespace any360::assets {

namespace {

constexpr uint32_t kXdsHead = 52, kXdsFetch = 28, kBixHead = 28, kBixMagic = 0x42495830;  // "BIX0"
constexpr uint32_t kBase = 0x1000;  // the address given to a file's first level
constexpr std::string_view kBaseSuffix = "_B.bix", kBix = ".bix", kXds = ".xds";

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

const char* ReadXds(std::span<const uint8_t> file, TextureRecipe& r) {
  if (file.size() <= kXdsHead || Be32(file.data()) != 3) return "not a D3DTexture";
  r.head = kXdsHead, r.origin = kBase;
  for (uint32_t i = 0; i < 6; ++i) r.fetch[i] = Be32(&file[kXdsFetch + 4 * i]);
  if (r.fetch[1] >> 12) return "base address not 0";
  r.fetch[1] += kBase;
  const uint32_t size_levels = 31 - std::countl_zero(std::max((r.fetch[2] & 0x1FFF) + 1, (r.fetch[2] >> 13 & 0x1FFF) + 1));
  r.first = 0, r.last = 0;
  if (r.fetch[5] >> 12) {
    r.fetch[5] += kBase;
    if (r.fetch[4] >> 2 & 15) return "first level not 0";
    r.last = std::min(r.fetch[4] >> 6 & 15, size_levels);
  }
  return nullptr;
}

const char* ReadBix(std::span<const uint8_t> head, bool base, size_t file_bytes, TextureRecipe& r) {
  if (head.size() < kBixHead || Be32(head.data()) != kBixMagic) return "no BIX0 header";
  const uint32_t width = Be32(&head[4]), height = Be32(&head[8]), levels = Be32(&head[12]), format = Be32(&head[16]);
  const uint32_t all_bytes = Be32(&head[20]), base_bytes = Be32(&head[24]);
  if (!width || width > 8192 || !height || height > 8192 || !levels || levels > 14) return "size";
  if (all_bytes < base_bytes || all_bytes > 0x10000000) return "byte counts";
  if (file_bytes != (base ? base_bytes : all_bytes - base_bytes + kBixHead)) return "file size";
  if (!base && levels < 2) return "a header alone";
  const uint32_t mips = kBase + ((base_bytes + 4095) & ~4095u);
  // D3DFORMAT: format 6 bits, byte order 2, tiled 1, the components' signs 8, number format 1, swizzle 12.
  r.fetch[0] = 2u | (format >> 9 & 0xFF) << 2 | ((width + 31) / 32) << 22 | (format >> 8 & 1) << 31;
  r.fetch[1] = (format & 0xFF) | kBase;
  r.fetch[2] = (width - 1) | (height - 1) << 13;
  r.fetch[3] = (format >> 18 & 0xFFF) << 1;
  r.fetch[4] = (levels - 1) << 6;
  r.fetch[5] = (levels > 1 ? mips : 0) | 1u << 11 | 1u << 9;  // packed mips, 2D
  r.head = base ? 0 : kBixHead;
  r.origin = base ? kBase : mips;
  r.first = base ? 0 : 1, r.last = base ? 0 : levels - 1;
  return nullptr;
}

}  // namespace

bool IsTurn10Texture(std::string_view name) { return name.ends_with(kXds) || name.ends_with(kBix); }

TextureKind ReadTurn10Texture(Container& archive, size_t unit, std::span<const uint8_t> file, TextureRecipe& recipe,
                              std::vector<uint8_t>& packed, std::vector<uint8_t>& partner, std::string& why) {
  const std::string& name = archive.units()[unit].name;
  const char* refused = nullptr;
  if (name.ends_with(kXds)) {
    refused = ReadXds(file, recipe);
  } else if (name.ends_with(kBaseSuffix)) {
    const int64_t head = archive.Find(name.substr(0, name.size() - kBaseSuffix.size()) + std::string(kBix));
    if (head < 0) return why = "its header file is missing", TextureKind::kRefused;
    std::string error;
    if (!archive.Unpack(size_t(head), packed, partner, error)) return why = "its header file: " + error, TextureKind::kRefused;
    refused = ReadBix(partner, true, file.size(), recipe);
  } else if (name.ends_with(kBix)) {
    refused = ReadBix(file, false, file.size(), recipe);
  } else {
    return TextureKind::kNotTexture;
  }
  if (refused) return why = refused, TextureKind::kRefused;
  return TextureKind::kTexture;
}

}  // namespace any360::assets
