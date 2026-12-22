// The pipeline recipes kept between launches (VulkanRenderer::WarmUpPipelines): every pipeline a title drew with, as
// the guest state and shaders it was made from, so a later launch compiles it before the title draws with it.
//
// Each entry carries the settings of the launches it was drawn in (a signature of the host settings that change the
// pipelines made from it: host MSAA, resolution scale, 2x drawn as views, the depth format) and the last launch it was
// drawn in. A launch warms only the entries of its own settings, or, with none of its own, those of the settings drawn
// most recently (one set, compiled for the new settings). Entries not drawn for kUnusedLaunches launches are
// dropped, and past kMaxEntries the least recently drawn go first: a store fed by many settings or many places of a
// title neither grows without end nor makes every launch compile pipelines it will not draw.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace any360::gfx::vk {

// A pipeline as the guest asked for it: plain dwords, compared as bytes.
struct PipelineRecipe {
  uint64_t vs_hash, vs_modification, ps_hash, ps_modification;  // ps_hash 0: no pixel shader
  uint32_t vs_type, ps_type;
  uint32_t layout[4];  // the pipeline layout's counts: vertex textures and samplers, pixel textures and samplers
  uint32_t topology, cull_mode, front_face_clockwise, polygon_mode, depth_control, depth_format;
  uint32_t color_formats[4], blend_controls[4], color_masks, primitive_restart;
  uint32_t samples;    // 0 one sample with host MSAA on, 1 the host MSAA, 2 not known (recorded without host MSAA)
  uint32_t view_mask;  // PipelineKey::view_mask
  uint32_t ps_texture_signs[8];  // PipelineKey::ps_texture_signs to ps_textures_point
  uint32_t ps_textures_3d, ps_textures_scaled, ps_textures_whole, ps_textures_point;
};
// PipelineRecipe::polygon_mode's top bit: PipelineKey::depth_clamp (stores of earlier versions read as no clamp).
inline constexpr uint32_t kRecipeDepthClamp = 1u << 31;

class PipelineRecipeStore {
 public:
  static constexpr uint32_t kUnusedLaunches = 20;
  static constexpr size_t kMaxEntries = 4096;

  struct Entry {
    PipelineRecipe recipe;
    uint64_t settings;     // the launch settings it was drawn with
    uint32_t last_launch;  // the last launch it was drawn in
    uint32_t pad;
  };
  using ShaderId = std::pair<uint32_t, uint64_t>;  // type, hash

  // Opens a launch with `settings`: reads `path` (none: an empty store), then drops what kUnusedLaunches and
  // kMaxEntries say. A store of the first format (no settings, no launches) is taken as drawn last launch with these
  // settings. Returns false when the file was there but unreadable (the store is then empty).
  bool Load(const std::string& path, uint64_t settings);
  // Writes the store when something changed since the last write, with only the shaders its entries name.
  bool Save(const std::string& path);

  // A recipe drawn in this launch: added for this launch's settings, or its entry marked drawn now. `vs` and `ps`:
  // the shaders' microcode (ps null without a pixel shader). Returns the entry's index.
  size_t Record(const PipelineRecipe& recipe, const std::vector<uint32_t>& vs, const std::vector<uint32_t>* ps);
  // The entry `index` (from warm() or Record) drawn in this launch.
  void MarkDrawn(size_t index);

  // What the launch warms, oldest first: the entries of its settings found when it opened, or, with none, those of the
  // settings drawn most recently.
  const std::vector<size_t>& warm() const { return warm_; }
  const Entry& entry(size_t index) const { return entries_[index]; }
  const std::vector<uint32_t>* shader(uint32_t type, uint64_t hash) const;
  size_t size() const { return entries_.size(); }
  uint32_t launch() const { return launch_; }
  size_t dropped() const { return dropped_; }  // when the launch opened

 private:
  struct Key {
    PipelineRecipe recipe;
    uint64_t settings;
    bool operator==(const Key& o) const;
  };
  struct KeyHash {
    size_t operator()(const Key& k) const;
  };
  void Index();
  std::vector<Entry> entries_;
  std::unordered_map<Key, size_t, KeyHash> index_;
  std::map<ShaderId, std::vector<uint32_t>> shaders_;
  std::vector<size_t> warm_;
  uint64_t settings_ = 0;
  uint32_t launch_ = 1;
  size_t dropped_ = 0;
  bool dirty_ = false;
};

}  // namespace any360::gfx::vk
