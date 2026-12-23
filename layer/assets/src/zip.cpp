#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

#include "any360/assets/container.h"
#include "any360/gfx/vulkan/textures.h"
#include "any360/sys/png.h"

namespace any360::assets {

int64_t Container::Find(std::string_view name) const {
  const auto it = names_.find(std::string(name));
  return it == names_.end() ? -1 : int64_t(it->second);
}

uint32_t Crc32(const uint8_t* p, size_t n) {
  static const auto table = [] {
    std::array<std::array<uint32_t, 256>, 8> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
      t[0][i] = c;
    }
    for (uint32_t i = 0; i < 256; ++i) {
      for (int k = 1; k < 8; ++k) t[k][i] = t[k - 1][i] >> 8 ^ t[0][t[k - 1][i] & 255];
    }
    return t;
  }();
  uint32_t c = ~0u;
  for (; n >= 8; n -= 8, p += 8) {
    uint32_t a, b;
    std::memcpy(&a, p, 4), std::memcpy(&b, p + 4, 4);
    a ^= c;
    c = table[7][a & 255] ^ table[6][a >> 8 & 255] ^ table[5][a >> 16 & 255] ^ table[4][a >> 24] ^ table[3][b & 255] ^
        table[2][b >> 8 & 255] ^ table[1][b >> 16 & 255] ^ table[0][b >> 24];
  }
  for (; n; --n) c = c >> 8 ^ table[0][(c ^ *p++) & 255];
  return ~c;
}

namespace {

uint32_t Get16(const uint8_t* p) { return p[0] | p[1] << 8; }
uint32_t Get32(const uint8_t* p) { return Get16(p) | Get16(p + 2) << 16; }

constexpr uint32_t kEndRecord = 0x06054B50, kDirectoryEntry = 0x02014B50, kLocalHeader = 0x04034B50;
constexpr uint32_t kEndBytes = 22, kDirectoryBytes = 46, kLocalBytes = 30, kMaxComment = 65535;

class Zip final : public Container {
 public:
  bool Open(const std::filesystem::path& path, std::string& error) {
    file_.open(path, std::ios::binary);
    if (!file_) return error = "cannot open", false;
    file_.seekg(0, std::ios::end);
    file_bytes_ = uint64_t(file_.tellg());
    if (file_bytes_ < kEndBytes) return error = "not a zip file", false;
    std::vector<uint8_t> tail(size_t(std::min<uint64_t>(file_bytes_, kEndBytes + kMaxComment)));
    if (!Read(file_bytes_ - tail.size(), tail.data(), tail.size())) return error = "cannot read", false;
    size_t end = tail.size() - kEndBytes;
    while (Get32(&tail[end]) != kEndRecord || end + kEndBytes + Get16(&tail[end + 20]) > tail.size()) {
      if (!end--) return error = "not a zip file", false;
    }
    const uint8_t* e = &tail[end];
    const uint32_t count = Get16(e + 10), directory_bytes = Get32(e + 12), directory_at = Get32(e + 16);
    if (count == 0xFFFF || directory_bytes == 0xFFFFFFFF || directory_at == 0xFFFFFFFF) return error = "ZIP64", false;
    if (Get16(e + 4) || Get16(e + 6) || Get16(e + 8) != count) return error = "several disks", false;
    if (uint64_t(directory_at) + directory_bytes > file_bytes_) return error = "damaged directory", false;
    std::vector<uint8_t> directory(directory_bytes);
    if (!Read(directory_at, directory.data(), directory.size())) return error = "cannot read", false;
    index_hash_ = gfx::vk::TextureMemoryHash(directory.data(), directory.size());
    units_.reserve(count), flags_.reserve(count);
    size_t at = 0;
    for (uint32_t i = 0; i < count; ++i) {
      if (at + kDirectoryBytes > directory.size() || Get32(&directory[at]) != kDirectoryEntry) return error = "damaged directory", false;
      const uint8_t* h = &directory[at];
      const uint32_t name_bytes = Get16(h + 28);
      const size_t next = at + kDirectoryBytes + name_bytes + Get16(h + 30) + Get16(h + 32);
      if (next > directory.size()) return error = "damaged directory", false;
      ContainerUnit u;
      u.name.assign(reinterpret_cast<const char*>(h + kDirectoryBytes), name_bytes);
      u.method = Get16(h + 10), u.crc = Get32(h + 16), u.packed_bytes = Get32(h + 20), u.unpacked_bytes = Get32(h + 24);
      u.at = Get32(h + 42);
      flags_.push_back(uint16_t(Get16(h + 8)));
      if (!names_.emplace(u.name, units_.size()).second) return error = "two entries named " + u.name, false;
      units_.push_back(std::move(u));
      at = next;
    }
    return true;
  }

  bool Unpack(size_t unit, std::vector<uint8_t>& packed, std::vector<uint8_t>& out, std::string& error) override {
    const ContainerUnit& u = units_[unit];
    if (flags_[unit] & 1) return error = "encrypted", false;
    if (u.method != 0 && u.method != 8) return error = "zip method " + std::to_string(u.method), false;
    uint8_t h[kLocalBytes];
    if (!Read(u.at, h, sizeof(h)) || Get32(h) != kLocalHeader) return error = "damaged entry", false;
    const uint64_t data = u.at + kLocalBytes + Get16(h + 26) + Get16(h + 28);
    if (data + u.packed_bytes > file_bytes_) return error = "damaged entry", false;
    std::vector<uint8_t>& raw = u.method ? packed : out;
    raw.resize(u.packed_bytes);
    if (!Read(data, raw.data(), raw.size())) return error = "cannot read", false;
    if (u.method) {
      out.clear();
      if (!sys::Inflate(packed, out, &error)) return false;
    }
    if (out.size() != u.unpacked_bytes) return error = "unpacked size", false;
    if (Crc32(out.data(), out.size()) != u.crc) return error = "CRC", false;
    return true;
  }

 private:
  bool Read(uint64_t at, void* to, size_t bytes) {
    file_.clear();
    file_.seekg(std::streamoff(at));
    file_.read(static_cast<char*>(to), std::streamsize(bytes));
    return size_t(file_.gcount()) == bytes;
  }
  std::ifstream file_;
  std::vector<uint16_t> flags_;
};

}  // namespace

std::unique_ptr<Container> OpenZip(const std::filesystem::path& path, std::string& error) {
  auto zip = std::make_unique<Zip>();
  if (!zip->Open(path, error)) return nullptr;
  return zip;
}

}  // namespace any360::assets
