#include "any360/sys/title_name.h"

#include <cstdio>
#include <cstring>
#include <utility>

namespace any360::sys {

namespace {

constexpr uint32_t kXdbfMagic = 0x58444246;  // "XDBF"
constexpr uint32_t kXstrMagic = 0x58535452;  // "XSTR"
constexpr uint64_t kXstcId = 0x58535443;     // "XSTC": the default language
constexpr uint16_t kMetadata = 1, kImages = 2, kStrings = 3;
constexpr uint64_t kTitleImage = 0x8000;
constexpr uint16_t kTitleString = 0x8000;
constexpr uint32_t kEnglish = 1;

uint16_t Be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t Be64(const uint8_t* p) { return uint64_t(Be32(p)) << 32 | Be32(p + 4); }

// An entry's bytes, bounds checked: (offset into data, size), or size 0.
struct Span {
  size_t at = 0, size = 0;
};

Span Entry(const uint8_t* data, size_t size, uint16_t section, uint64_t id) {
  const uint32_t entry_count = Be32(data + 8), used = Be32(data + 12), free_count = Be32(data + 16);
  const uint64_t content = 24 + uint64_t(entry_count) * 18 + uint64_t(free_count) * 8;
  if (used > entry_count || content > size) return {};
  for (uint32_t i = 0; i < used; ++i) {
    const uint8_t* entry = data + 24 + size_t(i) * 18;
    if (Be16(entry) != section || Be64(entry + 2) != id) continue;
    const uint64_t at = content + Be32(entry + 10), length = Be32(entry + 14);
    if (at + length > size) return {};
    return {size_t(at), size_t(length)};
  }
  return {};
}

}  // namespace

std::string XdbfTitleName(const uint8_t* data, size_t size) {
  if (!data || size < 24 || Be32(data) != kXdbfMagic) return {};
  uint32_t language = kEnglish;
  if (const Span xstc = Entry(data, size, kMetadata, kXstcId); xstc.size >= 16) language = Be32(data + xstc.at + 12);
  const Span table = Entry(data, size, kStrings, language);
  if (table.size < 14 || Be32(data + table.at) != kXstrMagic) return {};
  const uint8_t* const end = data + table.at + table.size;
  const uint8_t* at = data + table.at + 14;
  for (uint16_t count = Be16(data + table.at + 12); count; --count) {
    if (end - at < 4) return {};
    const uint16_t id = Be16(at), length = Be16(at + 2);
    at += 4;
    if (end - at < length) return {};
    if (id == kTitleString) return std::string(reinterpret_cast<const char*>(at), length);
    at += length;
  }
  return {};
}

std::vector<uint8_t> XdbfTitleImage(const uint8_t* data, size_t size) {
  static constexpr uint8_t kPng[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  if (!data || size < 24 || Be32(data) != kXdbfMagic) return {};
  const Span image = Entry(data, size, kImages, kTitleImage);
  if (image.size < sizeof kPng || std::memcmp(data + image.at, kPng, sizeof kPng) != 0) return {};
  return std::vector<uint8_t>(data + image.at, data + image.at + image.size);
}

namespace {

// The SPA of the executable loaded at `xex_header`: the resource named after `title_id` (address, size), or {0, 0}.
std::pair<uint32_t, uint32_t> XexSpa(Guest g, uint32_t xex_header, uint32_t title_id) {
  if (!g.base || !xex_header || !title_id) return {};
  // XEX2: the optional headers at +0x18 as (key, value) pairs, their count at +0x14; XEX_HEADER_RESOURCE_INFO
  // (0x000002FF) sits at an offset from the header: its total size, then (8-character name, address, size) a resource.
  uint32_t info = 0;
  const uint32_t count = g.Load32(xex_header + 0x14);
  for (uint32_t i = 0; i < count && i < 0x400; ++i) {
    const uint32_t at = xex_header + 0x18 + 8 * i;
    if (g.Load32(at) == 0x000002FF) {
      info = xex_header + g.Load32(at + 4);
      break;
    }
  }
  if (!info) return {};
  char wanted[9];
  std::snprintf(wanted, sizeof wanted, "%08X", title_id);
  const uint32_t resources = (g.Load32(info) - 4) / 16;
  for (uint32_t i = 0; i < resources && i < 256; ++i) {
    const uint32_t entry = info + 4 + 16 * i;
    char name[9] = {};
    std::memcpy(name, g.host(entry), 8);
    for (char& c : name) {
      if (c >= 'a' && c <= 'f') c = char(c - 'a' + 'A');
    }
    if (std::strcmp(name, wanted) != 0) continue;
    const uint32_t address = g.Load32(entry + 8), size = g.Load32(entry + 12);
    if (!address || size < 24 || size > (16u << 20)) return {};
    return {address, size};
  }
  return {};
}

}  // namespace

std::string XexTitleName(Guest g, uint32_t xex_header, uint32_t title_id) {
  const auto [address, size] = XexSpa(g, xex_header, title_id);
  return size ? XdbfTitleName(g.host(address), size) : std::string();
}

std::vector<uint8_t> XexTitleImage(Guest g, uint32_t xex_header, uint32_t title_id) {
  const auto [address, size] = XexSpa(g, xex_header, title_id);
  return size ? XdbfTitleImage(g.host(address), size) : std::vector<uint8_t>();
}

}  // namespace any360::sys
