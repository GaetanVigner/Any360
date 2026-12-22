// The renderer's per-draw bookkeeping functions against reference models of their earlier code, on a real device
// (skipped without a Vulkan 1.3 device):
// - MarkWritten: random surfaces of a few pitches, formats and bases (colour 32 and 64 bpp, depth), random writes
//   over them, the over-rows of every other surface reset at random as the Sync* functions do: after each write the
//   EDRAM versions, writers, each surface's rows held and its depth/colour/format over-rows equal the reference's
//   (every surface of the map walked for each write).
// - System constants: random registers and draw states; BuildSystemConstants(SystemInputsOf(...)) equals, byte for
//   byte, the constants Draw built inline before (the reference model below); draws differing in one input alone
//   give different inputs whenever the reference's constants differ (nothing read outside the inputs).
// - The batch's shader pairs (stall report): random draws' pairs from pools of 4 to 600 shaders, batches reset at
//   random: the list equals the reference's (each pair once, in first-draw order, the first 256).
//
// --bench: ns and allocations a call of each function against its reference model, on the same state, and the cost of
// handing a chunk to a sleeping recording thread against one awake.
#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <iterator>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <utility>
#include <random>
#include <vector>

#include "any360/gfx/vulkan/renderer.h"
#include "any360/gfx/vulkan/system_constants.h"
#include "any360/sys/alloc_meter.h"

namespace any360::gfx::vk {

struct RendererProbe {
  using Surface = VulkanRenderer::Surface;
  VulkanRenderer& r;
  Surface* GetSurface(const SurfaceKey& key) { return r.GetSurface(key); }
  void MarkWritten(Surface* s, int32_t top, int32_t bottom) { r.MarkWritten(s, top, bottom); }
  auto& surfaces() { return r.surfaces_; }
  auto& groups() { return r.edram_groups_; }
  uint64_t& version() { return r.edram_version_; }
  uint32_t scale() const { return r.scale_; }
  using Batch = VulkanRenderer::Batch;
  void NoteShaderPair(Batch& b, uint64_t vs, uint64_t ps) { r.NoteShaderPair(b, vs, ps); }
  static void NoteShaderPairReference(Batch& b, uint64_t vs, uint64_t ps) {  // as of Any360 0.1.983
    const std::pair<uint64_t, uint64_t> pair{vs, ps};
    auto& shaders = b.shader_pairs;
    if (shaders.size() < 256 && std::find(shaders.begin(), shaders.end(), pair) == shaders.end()) shaders.push_back(pair);
  }

  static bool Is64bpp(uint32_t f) { return f == 5 || f == 7 || f == 15; }
  // MarkWritten as of Any360 0.1.983: every surface of the map walked for each write.
  void MarkWrittenReference(Surface* s, int32_t top, int32_t bottom) {
    auto& g = *s->group;
    const int32_t row_height = 16 * int32_t(r.scale_);
    const int32_t first = std::max(top, 0) / row_height;
    const int32_t last = std::min((std::max(bottom, 0) + row_height - 1) / row_height, int32_t(s->have.size()));
    if (first < last) {
      const uint64_t version = ++r.edram_version_;
      const size_t row = s->row0 + size_t(first), rows = size_t(last - first);
      std::fill_n(g.version.begin() + ptrdiff_t(row), rows, version);
      std::fill_n(g.writer.begin() + ptrdiff_t(row), rows, s);
      std::fill_n(s->have.begin() + first, rows, version);
    }
    if (s->key.depth && first < last) {
      const uint32_t tiles_per_row = (s->key.pitch + 79) / 80;
      for (auto& [key, other] : r.surfaces_) {
        if (!other || key.depth || key.pitch != s->key.pitch || key.base % tiles_per_row != s->key.base % tiles_per_row) continue;
        const int64_t from = int64_t(s->row0) + first - other->row0, to = int64_t(s->row0) + last - other->row0;
        if (to > 0 && from < int64_t(other->have.size())) other->depth_over_row = std::min(other->depth_over_row, size_t(std::max<int64_t>(from, 0)));
      }
    } else if (first < last && !Is64bpp(s->key.format)) {
      const uint32_t tiles_per_row = (s->key.pitch + 79) / 80;
      for (auto& [key, other] : r.surfaces_) {
        if (!other || !key.depth || key.pitch != s->key.pitch || key.base % tiles_per_row != s->key.base % tiles_per_row) continue;
        const int64_t from = int64_t(s->row0) + first - other->row0, to = int64_t(s->row0) + last - other->row0;
        if (to > 0 && from < int64_t(other->have.size())) other->colour_over_row = std::min(other->colour_over_row, size_t(std::max<int64_t>(from, 0)));
      }
    }
    if (first < last && !s->key.depth && !Is64bpp(s->key.format)) {
      const uint32_t tiles_per_row = (s->key.pitch + 79) / 80;
      for (auto& [key, other] : r.surfaces_) {
        if (!other || key.depth || other->group == s->group || Is64bpp(key.format) || key.pitch != s->key.pitch ||
            key.base % tiles_per_row != s->key.base % tiles_per_row) {
          continue;
        }
        const int64_t from = int64_t(s->row0) + first - other->row0, to = int64_t(s->row0) + last - other->row0;
        if (to > 0 && from < int64_t(other->have.size())) other->format_over_row = std::min(other->format_over_row, size_t(std::max<int64_t>(from, 0)));
      }
    }
  }

  // Everything MarkWritten may change.
  struct State {
    uint64_t version = 0;
    std::vector<std::vector<uint64_t>> group_versions;
    std::vector<std::vector<Surface*>> group_writers;
    std::vector<std::vector<uint64_t>> have;
    std::vector<size_t> over;  // depth, colour, format over-rows a surface
    bool operator==(const State&) const = default;
  };
  State Save() {
    State st;
    st.version = r.edram_version_;
    for (auto& [k, g] : r.edram_groups_) st.group_versions.push_back(g->version), st.group_writers.push_back(g->writer);
    for (Surface* s : Ordered()) {
      st.have.push_back(s->have);
      st.over.insert(st.over.end(), {s->depth_over_row, s->colour_over_row, s->format_over_row});
    }
    return st;
  }
  void Restore(const State& st) {
    r.edram_version_ = st.version;
    size_t i = 0;
    for (auto& [k, g] : r.edram_groups_) g->version = st.group_versions[i], g->writer = st.group_writers[i], ++i;
    i = 0;
    for (Surface* s : Ordered()) {
      s->have = st.have[i];
      s->depth_over_row = st.over[3 * i], s->colour_over_row = st.over[3 * i + 1], s->format_over_row = st.over[3 * i + 2];
      ++i;
    }
  }
  // The state with each version replaced by its rank among the versions of the same EDRAM tile row (same pitch and
  // base alignment, the rows MarkWritten and the Sync* functions compare): equal when every comparison the renderer
  // makes between them comes out the same.
  State Canonical() {
    State st = Save();
    st.version = 0;
    std::map<std::array<uint64_t, 3>, std::vector<uint64_t>> pools;
    auto pool_key = [](const std::array<uint32_t, 4>& group, size_t row) {
      return std::array<uint64_t, 3>{group[0], group[3], row};
    };
    std::vector<std::array<uint32_t, 4>> group_keys;
    for (auto& [k, g] : r.edram_groups_) group_keys.push_back(k);
    auto key_of = [&](const VulkanRenderer::EdramGroup* group) {
      for (auto& [k, g] : r.edram_groups_) {
        if (g.get() == group) return k;
      }
      return std::array<uint32_t, 4>{};
    };
    const std::vector<Surface*> ordered = Ordered();
    for (size_t gi = 0; gi < group_keys.size(); ++gi) {
      for (size_t row = 0; row < st.group_versions[gi].size(); ++row) pools[pool_key(group_keys[gi], row)].push_back(st.group_versions[gi][row]);
    }
    for (size_t si = 0; si < ordered.size(); ++si) {
      if (!ordered[si]->group) continue;
      const auto k = key_of(ordered[si]->group);
      for (size_t i = 0; i < st.have[si].size(); ++i) pools[pool_key(k, ordered[si]->row0 + i)].push_back(st.have[si][i]);
    }
    for (auto& [k, v] : pools) std::sort(v.begin(), v.end()), v.erase(std::unique(v.begin(), v.end()), v.end());
    auto rank = [&](const std::array<uint64_t, 3>& k, uint64_t value) {
      const auto& v = pools[k];
      return uint64_t(std::lower_bound(v.begin(), v.end(), value) - v.begin());
    };
    for (size_t gi = 0; gi < group_keys.size(); ++gi) {
      for (size_t row = 0; row < st.group_versions[gi].size(); ++row) {
        st.group_versions[gi][row] = rank(pool_key(group_keys[gi], row), st.group_versions[gi][row]);
      }
    }
    for (size_t si = 0; si < ordered.size(); ++si) {
      if (!ordered[si]->group) continue;
      const auto k = key_of(ordered[si]->group);
      for (size_t i = 0; i < st.have[si].size(); ++i) st.have[si][i] = rank(pool_key(k, ordered[si]->row0 + i), st.have[si][i]);
    }
    return st;
  }
  // What the Sync* functions, clears and new surfaces tell MarkWritten: the EDRAM state changed under it.
  void Touched() { ++r.edram_epoch_; }
  std::vector<Surface*> Ordered() {
    std::vector<std::pair<SurfaceKey, Surface*>> all;
    for (auto& [k, s] : r.surfaces_) all.push_back({k, s.get()});
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Surface*> out;
    for (auto& [k, s] : all) out.push_back(s);
    return out;
  }
};

}  // namespace any360::gfx::vk

namespace {

using namespace any360::gfx;

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kMemory = 0x200000;
uint8_t* const g_memory = [] {
  auto* p = static_cast<uint8_t*>(::operator new(kMemory, std::align_val_t(65536)));
  std::memset(p, 0, kMemory);
  return p;
}();

// Surfaces as titles make them: a few pitches, colour targets of 32 and 64 bpp and depth over the same EDRAM.
std::vector<vk::RendererProbe::Surface*> MakeSurfaces(vk::RendererProbe& p, std::mt19937& rng, uint32_t count) {
  static constexpr uint32_t kPitches[] = {1280, 640, 320};
  static constexpr uint32_t kColour[] = {0, 2, 3, 4, 5, 6, 7};
  std::vector<vk::RendererProbe::Surface*> out;
  for (uint32_t i = 0; out.size() < count && i < 20 * count; ++i) {
    const uint32_t pitch = kPitches[rng() % 3], depth = rng() % 3 == 0;
    const uint32_t tiles = (pitch + 79) / 80;
    // Bases mostly whole tile rows apart (one group), some not (the over-rows of other phases must stay).
    const uint32_t base = (rng() % 4 ? tiles * (rng() % 40) : rng() % 2000) % 2048;
    const vk::SurfaceKey key{base, pitch, depth ? uint32_t(rng() % 2) : kColour[rng() % 7], depth};
    if (vk::RendererProbe::Surface* s = p.GetSurface(key)) {
      if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
    }
  }
  return out;
}

void MarkWrittenMatchesReference(vk::VulkanRenderer& renderer) {
  vk::RendererProbe p{renderer};
  std::mt19937 rng(0xD7A3);
  auto surfaces = MakeSurfaces(p, rng, 28);
  CHECK(surfaces.size() >= 20);
  // Two states of the same renderer, swapped in and out: the reference's writes and MarkWritten's, from the same start.
  uint32_t mismatches = 0, writes = 0, repeats = 0;
  auto reference = p.Save(), mine = reference;
  vk::RendererProbe::Surface* last = nullptr;
  int32_t last_top = 0, last_bottom = 0;
  for (uint32_t i = 0; i < 20000; ++i) {
    if (i % 2500 == 1200) {
      // Surfaces made between writes: the neighbours known so far are no longer all of them. Made on MarkWritten's
      // state (equal to the reference's up to the versions' numbering), which both continue from.
      p.Restore(mine);
      auto more = MakeSurfaces(p, rng, 2);
      for (auto* s : more) {
        if (std::find(surfaces.begin(), surfaces.end(), s) == surfaces.end()) surfaces.push_back(s);
      }
      reference = mine = p.Save();
    }
    if (rng() % 8 == 0) {
      // The Sync* functions take what is over a surface and reset its over-row.
      auto* s = surfaces[rng() % surfaces.size()];
      const uint32_t which = rng() % 3;
      const size_t value = rng() % 2 ? SIZE_MAX : rng() % (s->have.size() + 1);
      for (auto* st : {&reference, &mine}) {
        p.Restore(*st);
        (which == 0 ? s->depth_over_row : which == 1 ? s->colour_over_row : s->format_over_row) = value;
        *st = p.Save();
      }
      p.Touched();
    }
    // Draws as titles issue them: mostly the last target again, over the same rows or fewer; else any surface.
    auto* s = surfaces[rng() % surfaces.size()];
    const int32_t height = int32_t(s->image.height);
    int32_t top = int32_t(rng() % uint32_t(height + 64)) - 32, bottom = top + int32_t(rng() % uint32_t(height / 2 + 1));
    if (last && rng() % 3) {
      s = last;
      top = last_top + (rng() % 2 ? 0 : int32_t(rng() % 64));
      bottom = last_bottom - (rng() % 2 ? 0 : int32_t(rng() % 64));
      ++repeats;
    }
    last = s, last_top = top, last_bottom = bottom;
    p.Restore(reference);
    p.MarkWrittenReference(s, top, bottom);
    reference = p.Save();
    p.Restore(mine);
    p.MarkWritten(s, top, bottom);
    mine = p.Save();
    ++writes;
    p.Restore(reference);
    const auto expected = p.Canonical();
    p.Restore(mine);
    const auto got = p.Canonical();
    if (!(got == expected)) {
      if (!mismatches) std::printf("gfx_draw_path_tests: MarkWritten differs at write %u (surface pitch %u base %u depth %u)\n", i, s->key.pitch, s->key.base, s->key.depth);
      ++mismatches;
    }
  }
  CHECK(mismatches == 0);
  std::printf("gfx_draw_path_tests: MarkWritten: %u random writes (%u to the last target again) over %zu surfaces, %u "
              "differ from the reference\n", writes, repeats, surfaces.size(), mismatches);
}

template <class F>
double NsPerCall(uint32_t calls, F&& f) {
  double best = 1e30;
  for (int pass = 0; pass < 7; ++pass) {
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < calls; ++i) f(i);
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / calls);
  }
  return best;
}

using SystemConstants = rex::graphics::SpirvShaderTranslator::SystemConstants;
using T = rex::graphics::SpirvShaderTranslator;
float AsFloat(uint32_t bits) { return std::bit_cast<float>(bits); }
constexpr uint32_t kRbAlphaRef = 0x210E, kPaClUcp0X = 0x2388, kPaSuPointSize = 0x2280, kPaSuPointMinmax = 0x2281,
                   kPaClVportXScale = 0x210F, kRbColorControl = 0x2202, kPaSuScModeCntl = 0x2205, kPaClVteCntl = 0x2206,
                   kPaSuVtxCntl = 0x2302, kRbSurfaceInfo = 0x2000, kVgtMaxVtxIndx = 0x2100, kVgtMinVtxIndx = 0x2101,
                   kVgtIndxOffset = 0x2102, kVgtHosMaxTessLevel = 0x2286, kVgtHosMinTessLevel = 0x2287;
constexpr uint32_t kRbColorInfo[4] = {0x2001, 0x2003, 0x2004, 0x2005};

// The system constants as VulkanRenderer::Draw built them inline as of Any360 0.1.983 (`d` its locals).
void SystemConstantsReference(const uint32_t* regs, const vk::SystemDraw& d, SystemConstants& out) {
  out = {};
  auto* system = &out;
  const uint32_t vte = regs[kPaClVteCntl], mode_cntl = regs[kPaSuScModeCntl];
  if (vte & (1u << 8)) system->flags |= T::kSysFlag_XYDividedByW;
  if (vte & (1u << 9)) system->flags |= T::kSysFlag_ZDividedByW;
  if (vte & (1u << 10)) system->flags |= T::kSysFlag_WNotReciprocal;
  if (d.polygonal) system->flags |= T::kSysFlag_PrimitivePolygonal;
  if (d.line) system->flags |= T::kSysFlag_PrimitiveLine;
  const float* size = d.size;
  if (d.point_list) {
    const uint32_t point_size = regs[kPaSuPointSize], point_minmax = regs[kPaSuPointMinmax];
    system->point_constant_diameter[0] = float(point_size >> 16) * 0.125f;
    system->point_constant_diameter[1] = float(point_size & 0xFFFF) * 0.125f;
    system->point_vertex_diameter_min = float(point_minmax & 0xFFFF) * 0.125f;
    system->point_vertex_diameter_max = float(point_minmax >> 16) * 0.125f;
    system->point_screen_diameter_to_ndc_radius[0] = float(d.sample_x) / size[0];
    system->point_screen_diameter_to_ndc_radius[1] = float(d.pass_sample_y) / size[1];
  }
  const float half_pixel = (regs[kPaSuVtxCntl] & 1) ? 0.0f : 0.5f;
  const float window_shift[2] = {(mode_cntl >> 16) & 1 ? float(d.offset_x) : 0.0f, (mode_cntl >> 16) & 1 ? float(d.offset_y) : 0.0f};
  for (int i = 0; i < 3; ++i) {
    const float scale = (vte & (1u << (2 * i))) ? AsFloat(regs[kPaClVportXScale + 2 * i]) : 1.0f;
    const float offset = (vte & (1u << (2 * i + 1))) ? AsFloat(regs[kPaClVportXScale + 2 * i + 1]) : 0.0f;
    if (i < 2) {
      const float samples = float(i ? d.pass_sample_y : d.sample_x);
      system->ndc_scale[i] = scale * samples * 2.0f / size[i];
      if (d.as_views) {
        constexpr float kSample[2][2] = {{-0.25f, 0.25f}, {0.25f, -0.25f}};
        system->ndc_offset[i] = (offset + window_shift[i] + half_pixel - kSample[0][i]) * samples * 2.0f / size[i] - 1.0f;
        system->ndc_offset_view1[i] = (offset + window_shift[i] + half_pixel - kSample[1][i]) * samples * 2.0f / size[i] - 1.0f;
      } else {
        system->ndc_offset[i] = (offset + window_shift[i] + half_pixel) * samples * 2.0f / size[i] - 1.0f;
      }
    } else {
      system->ndc_scale[i] = scale;
      system->ndc_offset[i] = system->ndc_offset_view1[i] = offset;
    }
  }
  system->vertex_base_index = int32_t(regs[kVgtIndxOffset]);
  system->vertex_index_min = regs[kVgtMinVtxIndx];
  system->vertex_index_max = regs[kVgtMaxVtxIndx];
  if (d.tessellated) {
    system->tessellation_factor_range_min = AsFloat(regs[kVgtHosMinTessLevel]) + 1.0f;
    system->tessellation_factor_range_max = AsFloat(regs[kVgtHosMaxTessLevel]) + 1.0f;
  }
  if (d.index_load) {
    system->flags |= T::kSysFlag_ComputeOrPrimitiveVertexIndexLoad;
    if (d.index_32) system->flags |= T::kSysFlag_ComputeOrPrimitiveVertexIndexLoad32Bit;
    system->vertex_index_load_address = d.index_base;
    Endian endian = Endian(d.index_endian);
    if (!d.index_32) endian = endian == Endian::k8in32 ? Endian::k8in16 : endian == Endian::k16in32 ? Endian::kNone : endian;
    system->vertex_index_endian = decltype(system->vertex_index_endian)(uint32_t(endian));
  }
  std::memcpy(system->texture_swizzled_signs, d.swizzled_signs, sizeof(d.swizzled_signs));
  system->textures_resolution_scaled = d.textures_scaled;
  system->textures_whole_target = d.textures_whole_target;
  const uint32_t color_control = regs[kRbColorControl];
  const uint32_t alpha_func = (color_control & (1u << 3)) ? (color_control & 7) : 7;
  system->flags |= alpha_func << T::kSysFlag_AlphaPassIfLess_Shift;
  system->alpha_test_reference = AsFloat(regs[kRbAlphaRef]);
  system->alpha_to_mask = (color_control & (1u << 4)) ? (color_control >> 24) | (1u << 8) : 0;
  system->flags |= ((regs[kRbSurfaceInfo] >> 16) & 3) << T::kSysFlag_MsaaSamples_Shift;
  if (d.as_views) system->flags |= T::kSysFlag_MsaaSamplesAsViews;
  for (uint32_t bits = d.clip_planes, n = 0; bits; bits &= bits - 1, ++n) {
    std::memcpy(system->user_clip_planes[n], regs + kPaClUcp0X + 4 * std::countr_zero(bits), 16);
  }
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t color_info = regs[kRbColorInfo[i]];
    int32_t bias = int32_t(color_info << 6) >> 26;
    const uint32_t format = (color_info >> 16) & 0xF;
    if (format == 4 || format == 5) bias -= 5;
    system->color_exp_bias[i] = std::bit_cast<float>(uint32_t(int32_t(0x3F800000) + bias * (1 << 23)));
    if (((d.colors >> i) & 1) && format == 1) system->flags |= T::kSysFlag_ConvertColor0ToGamma << i;
  }
}

// A random draw: registers as titles set them (viewport floats, flags), occasionally garbage, and the draw's state.
struct RandomDraw {
  std::vector<uint32_t> regs = std::vector<uint32_t>(0x5000);
  vk::SystemDraw d;
};
uint32_t RandomFloat(std::mt19937& rng) {
  static constexpr float kCommon[] = {0.0f, -0.0f, 1.0f, 0.5f, 640.0f, -360.0f, 1280.0f, 720.0f, 0.25f, 1e-7f};
  return rng() % 4 ? std::bit_cast<uint32_t>(kCommon[rng() % 10]) : uint32_t(rng());
}
RandomDraw MakeRandomDraw(std::mt19937& rng) {
  RandomDraw r;
  auto& g = r.regs;
  g[kPaClVteCntl] = rng() % 3 ? 0x43F : uint32_t(rng());
  for (uint32_t i = 0; i < 6; ++i) g[kPaClVportXScale + i] = RandomFloat(rng);
  g[kPaSuScModeCntl] = uint32_t(rng());
  g[kPaSuVtxCntl] = uint32_t(rng());
  g[kPaSuPointSize] = uint32_t(rng()), g[kPaSuPointMinmax] = uint32_t(rng());
  g[kVgtIndxOffset] = rng() % 2 ? 0 : uint32_t(rng()), g[kVgtMinVtxIndx] = rng() % 2 ? 0 : uint32_t(rng());
  g[kVgtMaxVtxIndx] = rng() % 2 ? 0xFFFFFF : uint32_t(rng());
  g[kVgtHosMinTessLevel] = RandomFloat(rng), g[kVgtHosMaxTessLevel] = RandomFloat(rng);
  g[kRbColorControl] = uint32_t(rng()), g[kRbAlphaRef] = RandomFloat(rng), g[kRbSurfaceInfo] = uint32_t(rng());
  for (uint32_t i = 0; i < 24; ++i) g[kPaClUcp0X + i] = RandomFloat(rng);
  for (uint32_t i = 0; i < 4; ++i) g[kRbColorInfo[i]] = uint32_t(rng());
  auto& d = r.d;
  d.polygonal = rng() & 1, d.line = rng() & 1, d.point_list = rng() % 4 == 0, d.as_views = rng() % 4 == 0;
  d.tessellated = rng() % 8 == 0, d.index_load = rng() % 4 == 0, d.index_32 = rng() & 1;
  d.index_base = uint32_t(rng()), d.index_endian = rng() % 4;
  d.sample_x = 1 + int32_t(rng() % 8), d.pass_sample_y = 1 + int32_t(rng() % 8);
  d.offset_x = int32_t(rng() % 64) - 32, d.offset_y = int32_t(rng() % 64) - 32;
  d.size[0] = float(1u << (8 + rng() % 6)), d.size[1] = float(1u << (8 + rng() % 6));
  for (uint32_t& s : d.swizzled_signs) s = rng() % 2 ? 0 : uint32_t(rng());
  d.textures_scaled = rng() % 2 ? 0 : uint32_t(rng()), d.textures_whole_target = rng() % 2 ? 0 : uint32_t(rng());
  d.clip_planes = rng() % 2 ? 0 : rng() % 64;
  d.colors = rng() % 16;
  return r;
}

void SystemConstantsMatchReference() {
  std::mt19937 rng(0x5C5C);
  uint32_t differ = 0, leaks = 0;
  constexpr uint32_t kDraws = 200000;
  for (uint32_t i = 0; i < kDraws; ++i) {
    RandomDraw a = MakeRandomDraw(rng);
    SystemConstants expected, got;
    SystemConstantsReference(a.regs.data(), a.d, expected);
    vk::BuildSystemConstants(vk::SystemInputsOf(a.regs.data(), a.d), got);
    if (std::memcmp(&expected, &got, sizeof(got))) {
      if (!differ) std::printf("gfx_draw_path_tests: system constants differ from the reference at draw %u\n", i);
      ++differ;
    }
    // One input changed alone: whenever the reference's constants change, the inputs do (a memo keyed by them is exact).
    RandomDraw b = a;
    const RandomDraw c = MakeRandomDraw(rng);
    const uint32_t pick = rng() % 40;
    const uint32_t kRegs[] = {kPaClVteCntl, kPaClVportXScale, kPaClVportXScale + 1, kPaClVportXScale + 2,
                                         kPaClVportXScale + 3, kPaClVportXScale + 4, kPaClVportXScale + 5, kPaSuScModeCntl,
                                         kPaSuVtxCntl, kPaSuPointSize, kPaSuPointMinmax, kVgtIndxOffset, kVgtMinVtxIndx,
                                         kVgtMaxVtxIndx, kVgtHosMinTessLevel, kVgtHosMaxTessLevel, kRbColorControl,
                                         kRbAlphaRef, kRbSurfaceInfo, kRbColorInfo[0], kRbColorInfo[1], kRbColorInfo[2],
                                         kRbColorInfo[3], kPaClUcp0X + uint32_t(rng() % 24)};
    if (pick < std::size(kRegs)) {
      b.regs[kRegs[pick]] = c.regs[kRegs[pick]];
    } else {
      switch (pick - std::size(kRegs)) {
        case 0: b.d.polygonal = c.d.polygonal; break;
        case 1: b.d.line = c.d.line; break;
        case 2: b.d.point_list = c.d.point_list; break;
        case 3: b.d.as_views = c.d.as_views; break;
        case 4: b.d.tessellated = c.d.tessellated; break;
        case 5: b.d.index_load = c.d.index_load; break;
        case 6: b.d.index_32 = c.d.index_32; break;
        case 7: b.d.index_base = c.d.index_base, b.d.index_endian = c.d.index_endian; break;
        case 8: b.d.sample_x = c.d.sample_x, b.d.pass_sample_y = c.d.pass_sample_y; break;
        case 9: b.d.offset_x = c.d.offset_x, b.d.offset_y = c.d.offset_y; break;
        case 10: b.d.size[0] = c.d.size[0], b.d.size[1] = c.d.size[1]; break;
        case 11: std::memcpy(b.d.swizzled_signs, c.d.swizzled_signs, sizeof(c.d.swizzled_signs)); break;
        case 12: b.d.textures_scaled = c.d.textures_scaled, b.d.textures_whole_target = c.d.textures_whole_target; break;
        case 13: b.d.clip_planes = c.d.clip_planes; break;
        case 14: b.d.colors = c.d.colors; break;
        default: break;
      }
    }
    SystemConstants expected_b;
    SystemConstantsReference(b.regs.data(), b.d, expected_b);
    const vk::SystemInputs in_a = vk::SystemInputsOf(a.regs.data(), a.d), in_b = vk::SystemInputsOf(b.regs.data(), b.d);
    if (std::memcmp(&in_a, &in_b, sizeof(in_a)) == 0 && std::memcmp(&expected, &expected_b, sizeof(expected))) {
      if (!leaks) std::printf("gfx_draw_path_tests: system inputs equal but constants differ (input %u) at draw %u\n", pick, i);
      ++leaks;
    }
  }
  CHECK(differ == 0);
  CHECK(leaks == 0);
  std::printf("gfx_draw_path_tests: system constants: %u random draws, %u differ from the reference, %u memo misses missed\n",
              kDraws, differ, leaks);
}

void BenchSystemConstants() {
  // A draw of the bench scenes: a D3D viewport, no points, no clip planes, one colour target; the same draw again (the
  // memo's hit: inputs gathered and compared) and the reference (built and compared with the last block, as before).
  std::mt19937 rng(7);
  RandomDraw a = MakeRandomDraw(rng);
  a.regs[kPaClVteCntl] = 0x43F;
  a.d.point_list = a.d.tessellated = a.d.index_load = a.d.as_views = false;
  a.d.clip_planes = 0;
  constexpr uint32_t kCalls = 1000000;
  SystemConstants last{}, built{};
  SystemConstantsReference(a.regs.data(), a.d, last);
  volatile uint32_t sink = 0;
  const double reference = NsPerCall(kCalls, [&](uint32_t) {
    SystemConstantsReference(a.regs.data(), a.d, built);
    sink = sink + uint32_t(std::memcmp(&built, &last, sizeof(built)) == 0);
  });
  vk::SystemInputs memo = vk::SystemInputsOf(a.regs.data(), a.d);
  const double hit = NsPerCall(kCalls, [&](uint32_t) {
    const vk::SystemInputs in = vk::SystemInputsOf(a.regs.data(), a.d);
    sink = sink + uint32_t(std::memcmp(&in, &memo, sizeof(in)) == 0);
  });
  const double miss = NsPerCall(kCalls, [&](uint32_t i) {
    a.regs[kVgtIndxOffset] = i;
    const vk::SystemInputs in = vk::SystemInputsOf(a.regs.data(), a.d);
    if (std::memcmp(&in, &memo, sizeof(in))) memo = in, vk::BuildSystemConstants(in, built);
    sink = sink + uint32_t(std::memcmp(&built, &last, sizeof(built)) == 0);
  });
  std::printf("gfx_draw_path_tests --bench: system constants: reference (build + compare) %.2f ns, memo hit %.2f ns, "
              "memo miss (inputs + build + compare) %.2f ns a draw; %zu bytes of inputs, %zu of constants; no allocations\n",
              reference, hit, miss, sizeof(vk::SystemInputs), sizeof(SystemConstants));
}

void ShaderPairsMatchReference(vk::VulkanRenderer& renderer) {
  vk::RendererProbe p{renderer};
  auto mine = std::make_unique<vk::RendererProbe::Batch>(), ref = std::make_unique<vk::RendererProbe::Batch>();
  std::mt19937 rng(0x5AA5);
  uint32_t differ = 0, notes = 0;
  for (uint32_t round = 0; round < 60; ++round) {
    mine->shader_pairs.clear(), mine->shader_pair_slots.fill(0), ref->shader_pairs.clear();
    const uint32_t pool = 4u << (round % 8);  // 4 to 512 shaders a stage
    for (uint32_t i = 0; i < 3000; ++i, ++notes) {
      const uint64_t vs = (rng() % pool) * 0x100000001B3ull + 7, ps = rng() % 5 == 0 ? 0 : (rng() % pool) * 0xCBF29CE484222325ull;
      p.NoteShaderPair(*mine, vs, ps);
      vk::RendererProbe::NoteShaderPairReference(*ref, vs, ps);
    }
    differ += mine->shader_pairs != ref->shader_pairs;
  }
  CHECK(differ == 0);
  std::printf("gfx_draw_path_tests: shader pairs: %u notes in 60 batches, %u batches differ from the reference\n", notes, differ);
}

void BenchShaderPairs(vk::VulkanRenderer& renderer) {
  vk::RendererProbe p{renderer};
  auto b = std::make_unique<vk::RendererProbe::Batch>();
  for (uint32_t distinct : {8u, 64u, 200u}) {
    std::vector<std::pair<uint64_t, uint64_t>> draws;
    std::mt19937 rng(distinct);
    for (uint32_t i = 0; i < 2500; ++i) {
      const uint64_t k = rng() % distinct;
      draws.push_back({k * 0x100000001B3ull + 1, k * 0xCBF29CE484222325ull});
    }
    for (bool reference : {true, false}) {
      const double ns = NsPerCall(uint32_t(draws.size()) * 40, [&](uint32_t i) {
        if (i % draws.size() == 0) b->shader_pairs.clear(), b->shader_pair_slots.fill(0);  // a batch of 2500 draws
        const auto& d = draws[i % draws.size()];
        if (reference) vk::RendererProbe::NoteShaderPairReference(*b, d.first, d.second);
        else p.NoteShaderPair(*b, d.first, d.second);
      });
      std::printf("gfx_draw_path_tests --bench: shader pairs %-9s %3u pairs a batch: %6.2f ns a draw (batch reset included)\n",
                  reference ? "reference" : "now", distinct, ns);
    }
  }
}

void BenchMarkWritten(vk::VulkanRenderer& renderer, uint32_t surface_count) {
  vk::RendererProbe p{renderer};
  std::mt19937 rng(0xBE7C + surface_count);
  while (p.surfaces().size() < surface_count) MakeSurfaces(p, rng, 1);
  // A frame's targets: a 1280-pitch colour target and its depth, written over their top 720 guest rows; the depth
  // either after the colour in EDRAM (45 tile rows on), as titles place it, or over the same EDRAM.
  auto* colour = p.GetSurface({0, 1280, 0, 0});
  const int32_t bottom = 720 * int32_t(p.scale());
  constexpr uint32_t kCalls = 200000;
  for (const uint32_t depth_base : {720u, 0u}) {
  auto* depth = p.GetSurface({depth_base, 1280, 0, 1});
  auto run = [&](bool reference) {
    const auto alloc_before = any360::sys::ThreadAllocations();
    const double ns = NsPerCall(kCalls, [&](uint32_t i) {
      auto* s = i & 1 ? depth : colour;
      if (reference) p.MarkWrittenReference(s, 0, bottom);
      else p.MarkWritten(s, 0, bottom);
    });
    const auto spent = any360::sys::ThreadAllocations() - alloc_before;
    std::printf("gfx_draw_path_tests --bench: MarkWritten %-9s %3zu surfaces, depth %s: %7.2f ns a call, %.4f allocations "
                "(%.2f bytes) a call\n", reference ? "reference" : "now", p.surfaces().size(),
                depth_base ? "after the colour" : "over the colour", ns, double(spent.count) / (7.0 * kCalls),
                double(spent.bytes) / (7.0 * kCalls));
  };
  run(true);
  run(false);
  run(true);
  run(false);
  }
}

// The hand-off of a chunk to a recording thread (DispatchChunk's shape: a mutex-guarded queue, a condition variable
// notified when a thread is idle), producer side only: to a thread asleep in the wait (the kernel wake) and to one
// not waiting (no notify). The waiter is let fall asleep before each timed hand-off.
void BenchWake() {
  std::mutex mutex;
  std::condition_variable cv;
  std::vector<int> queue;
  queue.reserve(16);
  int idle = 0;
  std::atomic<bool> stop{false};
  std::atomic<uint32_t> taken{0};
  std::thread waiter([&] {
    std::unique_lock lock(mutex);
    while (!stop.load()) {
      ++idle;
      cv.wait(lock, [&] { return !queue.empty() || stop.load(); });
      --idle;
      queue.clear();
      taken.fetch_add(1);
    }
  });
  constexpr uint32_t kHandOffs = 4000;
  for (bool asleep : {true, false}) {
    double total_ns = 0;
    for (uint32_t i = 0; i < kHandOffs; ++i) {
      const uint32_t before = taken.load();
      if (asleep) {
        for (;;) {
          std::this_thread::sleep_for(std::chrono::microseconds(50));
          std::lock_guard lock(mutex);
          if (idle) break;
        }
      }
      const auto start = std::chrono::steady_clock::now();
      bool wake;
      {
        std::lock_guard lock(mutex);
        queue.push_back(int(i));
        wake = asleep && idle > 0;
      }
      if (wake) cv.notify_one();
      total_ns += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
      if (!asleep) {
        std::lock_guard lock(mutex);
        queue.clear();
      } else {
        while (taken.load() == before) std::this_thread::yield();
      }
    }
    std::printf("gfx_draw_path_tests --bench: chunk hand-off, recording thread %-9s %8.1f ns a hand-off (producer side)\n",
                asleep ? "asleep:" : "awake:", total_ns / kHandOffs);
  }
  stop.store(true);
  {
    std::lock_guard lock(mutex);
    queue.push_back(0);
  }
  cv.notify_one();
  waiter.join();
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  bool bench = false;
  vk::DeviceOptions options;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--bench")) bench = true;
    else options.prefer = argv[i];
  }
  vk::Device device;
  if (!device.Create(options)) {
    std::printf("gfx_draw_path_tests: skipped (%s)\n", device.error().c_str());
    return 0;
  }
  if (bench) BenchSystemConstants(), BenchWake();
  else SystemConstantsMatchReference();
  for (uint32_t scale : {1u, 2u}) {
    vk::VulkanRenderer renderer(device, g_memory, kMemory, scale);
    CHECK(renderer.Initialize());
    if (bench) {
      for (uint32_t count : {8u, 32u}) BenchMarkWritten(renderer, count);
      if (scale == 1) BenchShaderPairs(renderer);
    } else {
      if (scale == 1) ShaderPairsMatchReference(renderer);
      MarkWrittenMatchesReference(renderer);
    }
    renderer.WaitIdle();
  }
  if (g_failures) {
    std::printf("gfx_draw_path_tests: %d failures\n", g_failures);
    return 1;
  }
  std::printf("gfx_draw_path_tests: ok\n");
  return 0;
}
