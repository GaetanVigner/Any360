#include "any360/assets/pack.h"

#include <algorithm>
#include <bit>
#include <cstring>

#include "any360/gfx/vulkan/textures.h"

namespace any360::assets {

static_assert(std::endian::native == std::endian::little);

namespace {

constexpr char kMagic[8] = {'A', '3', '6', '0', 'P', 'A', 'C', 'K'};

uint64_t Hash(const void* data, size_t bytes) { return gfx::vk::TextureMemoryHash(static_cast<const uint8_t*>(data), bytes); }

char Fold(char c) { return c == '\\' ? '/' : c >= 'A' && c <= 'Z' ? char(c + 32) : c; }
bool SamePath(std::string_view a, std::string_view b) {
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return Fold(x) == Fold(y); });
}

}  // namespace

uint64_t UnitKey(std::string_view archive, std::string_view name) {
  uint64_t h = 0xCBF29CE484222325ull;
  auto add = [&](std::string_view s) {
    for (char c : s) h = (h ^ uint8_t(Fold(c))) * 0x100000001B3ull;
  };
  add(archive), add(std::string_view("\n", 1)), add(name);
  return h;
}

PackWriter::~PackWriter() {
  if (temporary_.empty()) return;
  file_.close();
  std::error_code ignored;
  std::filesystem::remove(temporary_, ignored);
}

bool PackWriter::Open(const std::filesystem::path& path, std::string& error) {
  path_ = path;
  std::filesystem::path temporary = path;
  temporary += ".tmp";
  file_.open(temporary, std::ios::binary | std::ios::trunc);
  if (!file_) return error = "cannot write the pack", false;
  temporary_ = temporary;
  const PackHeader empty{};
  file_.write(reinterpret_cast<const char*>(&empty), sizeof(empty));
  at_ = sizeof(empty);
  return true;
}

uint32_t PackWriter::AddString(std::string_view s) {
  const uint32_t at = uint32_t(strings_.size());
  strings_.push_back(uint8_t(s.size())), strings_.push_back(uint8_t(s.size() >> 8));
  strings_.insert(strings_.end(), s.begin(), s.end());
  return at;
}

bool PackWriter::AddSource(std::string_view path, uint64_t file_bytes, uint64_t index_hash, std::string& error) {
  if (sources_.size() >= 0xFFFF || path.size() > 0xFFFF) return error = "too many archives", false;
  sources_.push_back({AddString(path), 0, file_bytes, index_hash});
  source_paths_.emplace_back(path);
  return true;
}

bool PackWriter::Add(std::string_view name, UnitType type, const UnitSource& source, std::span<const uint8_t> recipe,
                     std::span<const uint8_t> packed, uint32_t clean_bytes, const Codec& codec, std::string& error) {
  if (sources_.empty() || name.size() > 0xFFFF || recipe.size() % 16 || uint64_t(recipe.size()) + packed.size() > UINT32_MAX ||
      strings_.size() > UINT32_MAX - 0x20000) {
    return error = "unit out of the format's limits", false;
  }
  static constexpr char kZeros[kUnitAlignment] = {};
  if (const uint32_t past = at_ % kUnitAlignment) {
    file_.write(kZeros, kUnitAlignment - past);
    at_ += kUnitAlignment - past;
  }
  PackEntry e{};
  e.key = UnitKey(source_paths_.back(), name);
  e.at = at_;
  // The recipe's hash and the clean bytes' hash, folded.
  e.stored_hash = Hash(recipe.data(), recipe.size()) * 0x100000001B3ull ^ Hash(packed.data(), packed.size());
  e.source_at = source.at, e.source_packed = source.packed_bytes;
  e.stored_bytes = uint32_t(recipe.size() + packed.size()), e.recipe_bytes = uint32_t(recipe.size());
  e.clean_bytes = clean_bytes, e.unit_bytes = source.unpacked_bytes, e.unit_crc = source.crc;
  e.name_at = AddString(name);
  e.source = uint16_t(sources_.size() - 1);
  e.type = type, e.codec = codec.id();
  entries_.push_back(e);
  file_.write(reinterpret_cast<const char*>(recipe.data()), std::streamsize(recipe.size()));
  file_.write(reinterpret_cast<const char*>(packed.data()), std::streamsize(packed.size()));
  at_ += e.stored_bytes;
  if (!file_) return error = "cannot write the pack (disk full?)", false;
  return true;
}

bool PackWriter::Finish(std::string& error) {
  std::sort(entries_.begin(), entries_.end(), [](const PackEntry& a, const PackEntry& b) { return a.key < b.key; });
  for (size_t i = 1; i < entries_.size(); ++i) {
    if (entries_[i].key == entries_[i - 1].key) return error = "two units with one key", false;
  }
  PackHeader h{};
  std::memcpy(h.magic, kMagic, sizeof(kMagic));
  h.version = kPackVersion, h.header_bytes = sizeof(PackHeader);
  h.units = uint32_t(entries_.size()), h.sources = uint32_t(sources_.size());
  std::vector<uint8_t> tables;
  tables.reserve(entries_.size() * sizeof(PackEntry) + sources_.size() * sizeof(PackSource) + strings_.size());
  auto add = [&](const void* data, size_t bytes) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    tables.insert(tables.end(), p, p + bytes);
  };
  h.index_at = at_;
  add(entries_.data(), entries_.size() * sizeof(PackEntry));
  h.sources_at = at_ + tables.size();
  add(sources_.data(), sources_.size() * sizeof(PackSource));
  h.strings_at = at_ + tables.size();
  add(strings_.data(), strings_.size());
  h.strings_bytes = strings_.size();
  h.tables_hash = Hash(tables.data(), tables.size());
  file_.write(reinterpret_cast<const char*>(tables.data()), std::streamsize(tables.size()));
  file_.seekp(0);
  file_.write(reinterpret_cast<const char*>(&h), sizeof(h));
  file_.close();
  if (!file_) return error = "cannot write the pack (disk full?)", false;
  at_ += tables.size();
  std::error_code failed;
  std::filesystem::rename(temporary_, path_, failed);
  if (failed) return error = "cannot rename the pack: " + failed.message(), false;
  temporary_.clear();
  return true;
}

bool PackUnit::Read(uint32_t offset, std::span<uint8_t> out) const {
  if (offset > bytes || out.size() > bytes - offset) return false;
  if (out.empty()) return true;
  if (type == UnitType::kTexture) {
    RebuildTexture(recipe, clean.data(), offset, out);
  } else {
    std::memcpy(out.data(), clean.data() + offset, out.size());
  }
  return true;
}

bool PackReader::Open(const std::filesystem::path& path, std::string& error) {
  entries_.clear(), sources_.clear(), strings_.clear();
  file_.close();
  file_.clear();
  file_.open(path, std::ios::binary);
  if (!file_) return error = "no pack", false;
  file_.seekg(0, std::ios::end);
  const uint64_t file_bytes = uint64_t(file_.tellg());
  file_.seekg(0);
  PackHeader h;
  if (file_bytes < sizeof(h) || !file_.read(reinterpret_cast<char*>(&h), sizeof(h))) return error = "cut short", false;
  if (std::memcmp(h.magic, kMagic, sizeof(kMagic))) return error = "not a pack", false;
  if (h.version != kPackVersion || h.header_bytes != sizeof(h)) return error = "version " + std::to_string(h.version), false;
  const uint64_t index_bytes = uint64_t(h.units) * sizeof(PackEntry), source_bytes = uint64_t(h.sources) * sizeof(PackSource);
  if (h.index_at < sizeof(h) || h.index_at > file_bytes || file_bytes - h.index_at < index_bytes + source_bytes ||
      h.sources_at != h.index_at + index_bytes || h.strings_at != h.sources_at + source_bytes ||
      h.strings_bytes != file_bytes - h.strings_at) {
    return error = "cut short or damaged", false;
  }
  std::vector<uint8_t> tables(size_t(file_bytes - h.index_at));
  file_.seekg(std::streamoff(h.index_at));
  if (!file_.read(reinterpret_cast<char*>(tables.data()), std::streamsize(tables.size()))) return error = "cannot read", false;
  if (Hash(tables.data(), tables.size()) != h.tables_hash) return error = "damaged tables", false;
  std::vector<PackEntry> entries(h.units);
  std::vector<PackSource> sources(h.sources);
  if (h.units) std::memcpy(entries.data(), tables.data(), size_t(index_bytes));
  if (h.sources) std::memcpy(sources.data(), tables.data() + index_bytes, size_t(source_bytes));
  strings_.assign(tables.begin() + std::ptrdiff_t(index_bytes + source_bytes), tables.end());
  auto string_fits = [&](uint32_t at) {
    return uint64_t(at) + 2 <= strings_.size() && uint64_t(at) + 2 + strings_[at] + strings_[at + 1] * 256u <= strings_.size();
  };
  for (size_t i = 0; i < entries.size(); ++i) {
    const PackEntry& e = entries[i];
    if ((i && e.key <= entries[i - 1].key) || e.at < sizeof(h) || e.at % kUnitAlignment || e.at > h.index_at ||
        h.index_at - e.at < e.stored_bytes || e.recipe_bytes > e.stored_bytes || e.source >= h.sources || !string_fits(e.name_at)) {
      return error = "damaged index", false;
    }
  }
  for (const PackSource& s : sources) {
    if (!string_fits(s.path_at)) return error = "damaged sources", false;
  }
  entries_ = std::move(entries), sources_ = std::move(sources);
  return true;
}

std::string_view PackReader::String(uint32_t at) const {
  return {reinterpret_cast<const char*>(strings_.data()) + at + 2, size_t(strings_[at] | strings_[at + 1] << 8)};
}

PackReader::Result PackReader::CheckSource(std::string_view archive, uint64_t file_bytes, uint64_t index_hash) const {
  for (const PackSource& s : sources_) {
    if (!SamePath(String(s.path_at), archive)) continue;
    return s.file_bytes == file_bytes && s.index_hash == index_hash ? Result::kOk : Result::kStale;
  }
  return Result::kMissing;
}

const PackEntry* PackReader::Find(std::string_view archive, std::string_view name, const UnitSource* source, Result& result) const {
  result = Result::kMissing;
  const uint64_t key = UnitKey(archive, name);
  const auto it = std::lower_bound(entries_.begin(), entries_.end(), key, [](const PackEntry& e, uint64_t k) { return e.key < k; });
  if (it == entries_.end() || it->key != key || !SamePath(String(it->name_at), name) ||
      !SamePath(String(sources_[it->source].path_at), archive)) {
    return nullptr;
  }
  if (source && (source->at != it->source_at || source->packed_bytes != it->source_packed || source->crc != it->unit_crc ||
                 source->unpacked_bytes != it->unit_bytes)) {
    return result = Result::kStale, nullptr;
  }
  result = Result::kOk;
  return &*it;
}

PackReader::Result PackReader::Load(const PackEntry& e, PackUnit& out) {
  out.stored.resize(e.stored_bytes);
  file_.clear();
  file_.seekg(std::streamoff(e.at));
  if (!file_.read(reinterpret_cast<char*>(out.stored.data()), e.stored_bytes)) return Result::kCorrupt;
  const std::span<const uint8_t> stored(out.stored), recipe = stored.first(e.recipe_bytes), packed = stored.subspan(e.recipe_bytes);
  if ((Hash(recipe.data(), recipe.size()) * 0x100000001B3ull ^ Hash(packed.data(), packed.size())) != e.stored_hash) return Result::kCorrupt;
  out.type = e.type, out.bytes = e.unit_bytes;
  if (e.type == UnitType::kTexture) {
    if (!LoadRecipe(recipe, out.recipe) || out.recipe.clean_bytes != e.clean_bytes ||
        uint64_t(out.recipe.head) + out.recipe.payload != e.unit_bytes) {
      return Result::kCorrupt;
    }
  } else if (e.type != UnitType::kOpaque || e.recipe_bytes || e.clean_bytes != e.unit_bytes) {
    return Result::kCorrupt;
  }
  const Codec* codec = FindCodec(e.codec);
  if (!codec) return Result::kCorrupt;
  out.clean.resize(e.clean_bytes);
  return codec->Decompress(packed, out.clean) ? Result::kOk : Result::kCorrupt;
}

const char* ResultName(PackReader::Result result) {
  switch (result) {
    case PackReader::Result::kOk: return "ok";
    case PackReader::Result::kMissing: return "missing";
    case PackReader::Result::kStale: return "stale";
    default: return "corrupt";
  }
}

}  // namespace any360::assets
