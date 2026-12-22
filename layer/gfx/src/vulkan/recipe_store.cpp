#include "any360/gfx/vulkan/recipe_store.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>

namespace any360::gfx::vk {

namespace {
constexpr char kMagicV1[8] = {'A', '3', '6', '0', 'R', 'C', 'P', '1'};
constexpr char kMagicV2[8] = {'A', '3', '6', '0', 'R', 'C', 'P', '2'};
static_assert(sizeof(PipelineRecipe) == 176 && sizeof(PipelineRecipeStore::Entry) == 192);
// Recipes before the texture specialization (PipelineRecipe up to view_mask): read with the rest zero.
constexpr uint32_t kRecipeBytesBeforeSpecialization = 128;
}  // namespace

bool PipelineRecipeStore::Key::operator==(const Key& o) const { return std::memcmp(this, &o, sizeof(*this)) == 0; }

size_t PipelineRecipeStore::KeyHash::operator()(const Key& k) const {
  const auto* p = reinterpret_cast<const unsigned char*>(&k);
  uint64_t h = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < sizeof(k); ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return size_t(h ^ (h >> 29));
}

void PipelineRecipeStore::Index() {
  index_.clear();
  for (size_t i = 0; i < entries_.size(); ++i) index_.emplace(Key{entries_[i].recipe, entries_[i].settings}, i);
}

bool PipelineRecipeStore::Load(const std::string& path, uint64_t settings) {
  entries_.clear(), index_.clear(), shaders_.clear(), warm_.clear();
  settings_ = settings, launch_ = 1, dropped_ = 0, dirty_ = false;
  std::FILE* file = std::fopen(path.c_str(), "rb");
  if (!file) return true;
  auto read = [&](void* to, size_t bytes) { return std::fread(to, 1, bytes, file) == bytes; };
  char magic[8];
  uint32_t recipe_bytes = 0, stored_launch = 0, shader_count = 0;
  bool ok = read(magic, 8);
  const bool v2 = ok && !std::memcmp(magic, kMagicV2, 8), v1 = ok && !std::memcmp(magic, kMagicV1, 8);
  ok = (v1 || v2) && read(&recipe_bytes, 4) && (recipe_bytes == sizeof(PipelineRecipe) || recipe_bytes == kRecipeBytesBeforeSpecialization) && (!v2 || read(&stored_launch, 4)) &&
       read(&shader_count, 4);
  launch_ = stored_launch + 1;
  for (uint32_t i = 0; ok && i < shader_count; ++i) {
    uint32_t type = 0, words = 0;
    uint64_t hash = 0;
    ok = read(&type, 4) && read(&hash, 8) && read(&words, 4) && words < (1u << 20);
    std::vector<uint32_t> microcode(ok ? words : 0);
    ok = ok && read(microcode.data(), size_t(words) * 4);
    if (ok) shaders_.try_emplace({type, hash}, std::move(microcode));
  }
  uint32_t count = 0;
  ok = ok && read(&count, 4);
  for (uint32_t i = 0; ok && i < count; ++i) {
    Entry e{};
    ok = read(&e.recipe, recipe_bytes);
    if (v2) {
      ok = ok && read(&e.settings, 8) && read(&e.last_launch, 4) && read(&e.pad, 4);
    } else {
      e.settings = settings, e.last_launch = launch_ - 1;
    }
    if (ok && index_.emplace(Key{e.recipe, e.settings}, entries_.size()).second) entries_.push_back(e);
  }
  std::fclose(file);
  if (!ok) {
    entries_.clear(), index_.clear(), shaders_.clear();
    return false;
  }
  // Not drawn for kUnusedLaunches launches: dropped. Past kMaxEntries: the least recently drawn dropped.
  const size_t before = entries_.size();
  std::erase_if(entries_, [&](const Entry& e) { return e.last_launch + kUnusedLaunches < launch_; });
  if (entries_.size() > kMaxEntries) {
    std::vector<uint32_t> launches;
    launches.reserve(entries_.size());
    for (const Entry& e : entries_) launches.push_back(e.last_launch);
    std::nth_element(launches.begin(), launches.begin() + (launches.size() - kMaxEntries), launches.end());
    const uint32_t cut = launches[launches.size() - kMaxEntries];
    size_t at_cut = 0;
    for (const Entry& e : entries_) at_cut += e.last_launch > cut ? 1 : 0;
    size_t room_at_cut = kMaxEntries - at_cut;
    std::erase_if(entries_, [&](const Entry& e) {
      if (e.last_launch > cut) return false;
      if (e.last_launch == cut && room_at_cut) return --room_at_cut, false;
      return true;
    });
  }
  dropped_ = before - entries_.size();
  dirty_ = dropped_ > 0 || v1;
  Index();
  // This launch's settings; without any of its own, the settings drawn most recently (another MSAA: the pipelines of
  // the last launches, compiled for this one).
  uint64_t warm_settings = settings_;
  if (std::none_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.settings == settings_; })) {
    uint32_t newest = 0;
    for (const Entry& e : entries_) {
      if (e.last_launch >= newest) newest = e.last_launch, warm_settings = e.settings;
    }
  }
  for (size_t i = 0; i < entries_.size(); ++i) {
    if (entries_[i].settings == warm_settings) warm_.push_back(i);
  }
  return true;
}

size_t PipelineRecipeStore::Record(const PipelineRecipe& recipe, const std::vector<uint32_t>& vs,
                                   const std::vector<uint32_t>* ps) {
  const auto [it, added] = index_.emplace(Key{recipe, settings_}, entries_.size());
  if (added) {
    entries_.push_back(Entry{recipe, settings_, launch_, 0});
    shaders_.try_emplace({recipe.vs_type, recipe.vs_hash}, vs);
    if (ps) shaders_.try_emplace({recipe.ps_type, recipe.ps_hash}, *ps);
    dirty_ = true;
  } else {
    MarkDrawn(it->second);
  }
  return it->second;
}

void PipelineRecipeStore::MarkDrawn(size_t index) {
  if (index >= entries_.size() || entries_[index].last_launch == launch_) return;
  entries_[index].last_launch = launch_;
  dirty_ = true;
}

const std::vector<uint32_t>* PipelineRecipeStore::shader(uint32_t type, uint64_t hash) const {
  const auto it = shaders_.find({type, hash});
  return it == shaders_.end() ? nullptr : &it->second;
}

bool PipelineRecipeStore::Save(const std::string& path) {
  if (!dirty_) return true;
  std::set<ShaderId> named;
  for (const Entry& e : entries_) {
    named.insert({e.recipe.vs_type, e.recipe.vs_hash});
    if (e.recipe.ps_hash) named.insert({e.recipe.ps_type, e.recipe.ps_hash});
  }
  const std::string temp = path + ".tmp";
  std::FILE* file = std::fopen(temp.c_str(), "wb");
  if (!file) return false;
  uint32_t shader_count = 0;
  for (const ShaderId& id : named) shader_count += shaders_.count(id) ? 1 : 0;
  const uint32_t recipe_bytes = sizeof(PipelineRecipe), count = uint32_t(entries_.size());
  bool ok = std::fwrite(kMagicV2, 1, 8, file) == 8 && std::fwrite(&recipe_bytes, 4, 1, file) == 1 &&
            std::fwrite(&launch_, 4, 1, file) == 1 && std::fwrite(&shader_count, 4, 1, file) == 1;
  for (const ShaderId& id : named) {
    const auto it = shaders_.find(id);
    if (it == shaders_.end()) continue;
    const uint32_t words = uint32_t(it->second.size());
    ok = ok && std::fwrite(&id.first, 4, 1, file) == 1 && std::fwrite(&id.second, 8, 1, file) == 1 &&
         std::fwrite(&words, 4, 1, file) == 1 && std::fwrite(it->second.data(), 4, words, file) == words;
  }
  ok = ok && std::fwrite(&count, 4, 1, file) == 1 && std::fwrite(entries_.data(), sizeof(Entry), count, file) == count;
  if (std::fclose(file) != 0 || !ok) return false;
  std::error_code ec;
  std::filesystem::rename(temp, path, ec);
  if (ec) return false;
  dirty_ = false;
  return true;
}

}  // namespace any360::gfx::vk
