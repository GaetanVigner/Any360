// The D3D device's layout as a self-test case's inputs and comparison read it (d3d_cases.h): the title's own
// (xdk::g_d3d_layout), each word checked where it is used. A word the title's layout lacks (any360::xdk::kD3dUnread)
// is noted in the call's MissingFields and reads as 0, so that an address made from it stays inside the self-test's
// copy of the device; the self-test then does not run the case (d3d_selftest_call.h).
#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

#include "any360/xdk/d3d_state.h"
#include "image_local.h"

// Every word of any360::xdk::D3dLayout, in its order: X(field, how many words).
#define ANY360_D3D_LAYOUT_WORDS(X)                                                                                     \
  X(device_bytes, 1) X(variant, 1) X(dirty_word, 11) X(dirty_top, 11) X(state_dirty, 1) X(constant_dirty, 1)          \
  X(blend_control, 1) X(blend_flags, 1) X(target_blend, 4) X(bool_constants, 2) X(int_constants, 2)                   \
  X(float_constant_base, 2) X(float_dirty, 2) X(blend_extent, 1) X(fetch_constants, 1) X(vertex_fetch_last, 1)        \
  X(fetch_dirty, 1) X(texture_bound, 1) X(stream_bound, 1) X(texture_mip_floor, 1) X(texture_mip_ceiling, 1)          \
  X(stream_stride, 1) X(shader_stream_stride, 1) X(resource_fence, 1) X(resource_busy_mask, 1) X(release_cursor, 1)   \
  X(release_end, 1) X(texture_record, 1) X(stream_record, 1) X(stream_offset, 1) X(sampler_filter_table, 1)           \
  X(stage_filter_index, 1) X(stage_lod_limit, 1) X(vertex_declaration, 1) X(pixel_shader, 1) X(vertex_shader, 1)      \
  X(shader_flags, 1) X(clip_control, 1) X(mode_control, 1) X(vte_control, 1) X(poly_offset, 1) X(zero_float, 1)       \
  X(surfaces, 1) X(tiled_surfaces, 1) X(surface_info, 1) X(color_info, 1) X(color_mask, 1) X(depth_control, 1)        \
  X(depth_word, 1) X(color_mask_set, 1) X(depth_enable_set, 1) X(stencil_enable_set, 1) X(target_as_wide, 1)          \
  X(bin_mask_set, 1) X(tiling_flags, 1) X(depth_flags, 1) X(tiling_options, 1) X(tiling_pending, 2)                   \
  X(tiling_hiz_pitch, 1) X(tiled_mask, 1) X(tiled_match_mask, 1) X(recording_mask, 1) X(query_mask, 1)                \
  X(no_query_mask, 1) X(query_options_mask, 1) X(query_pending, 1) X(tiling_options_mask, 1) X(tiling_whole_mask, 1)  \
  X(target_format_mask, 1) X(depth_word_mask, 1) X(shader_flag_mask, 1) X(command_cursor, 1) X(command_end, 1)        \
  X(command_limit, 1) X(begin_end, 1) X(segment, 1) X(segment_top, 1) X(color_control, 1) X(blend_color, 1)           \
  X(clip_planes, 1) X(clip_plane_flag, 1) X(index_buffer, 1) X(blend_byte_scale, 1) X(blend_float_scale, 1)           \
  X(blend_rounding, 1) X(slope_scale_factor, 1) X(viewport_set, 1) X(scissor_set, 1) X(window_scissor, 1)             \
  X(viewport_scale, 1) X(scissor_enable, 1) X(tiled_size, 1) X(tile_count, 1) X(tile_rects, 1) X(tile_offsets, 1)     \
  X(tile_bins, 1) X(sample_control, 1) X(reset_index, 1) X(wrapping, 1) X(stencil_ref_mask, 1)                        \
  X(stencil_ref_mask_back, 1) X(surface_viewport, 1) X(surface_scissor, 1) X(query_device, 1) X(query_type, 1)        \
  X(query_state, 1) X(query_frame, 1) X(query_blocks, 1) X(query_block_count, 1) X(query_bytes, 1)                    \
  X(gpu_done_frame, 1) X(query_flags, 1) X(depth_info, 1) X(viz_ids, 1) X(viz_depth, 1) X(viz_used, 1)                \
  X(viz_control, 1) X(segment_counter, 1) X(segment_start, 1) X(segment_word, 1) X(segment_saved, 1)                  \
  X(tiled_recording, 1) X(pending_segments, 1) X(segment_chain, 1) X(ring_write, 1) X(capture_interface, 1)           \
  X(ring_callback, 1) X(direct_scratch_mask, 1) X(no_segment_mask, 1) X(top_round_mask, 1) X(segment_tag_mask, 1)     \
  X(state_busy, 1) X(mirror_2100, 1) X(mirror_2180, 1) X(mirror_2280, 1) X(mirror_2300, 1)                            \
  X(shader_interpolation, 1) X(owner_thread, 1) X(pending_range, 1) X(fence_scratch, 1) X(fence_shift, 1)             \
  X(begin_counts, 1) X(present_mode, 1) X(mark_ring, 1) X(mark_mode, 1) X(mark_read, 1) X(mark_write, 1)              \
  X(ring_base, 1) X(ring_wrap, 1) X(tiling_bins_set, 1) X(tile_values, 1) X(tiling_hiz_height, 1)                     \
  X(tiling_begin_flags, 1) X(clear_color, 1) X(clear_depth, 1) X(clear_stencil, 1) X(tiled_depth, 1)                  \
  X(tiled_depth_state, 1) X(tile_lists, 2) X(saved_chain, 1) X(saved_command, 1)

ANY360_IMAGE_LOCAL_BEGIN
namespace any360::host::rexglue::d3d {

inline constexpr uint32_t kLayoutWords = sizeof(any360::xdk::D3dLayout) / 4;
#define ANY360_D3D_COUNT_WORDS(name, count) +count
static_assert(kLayoutWords == 0 ANY360_D3D_LAYOUT_WORDS(ANY360_D3D_COUNT_WORDS),
              "a field of D3dLayout is not in ANY360_D3D_LAYOUT_WORDS");
#undef ANY360_D3D_COUNT_WORDS

// The layout's words a case used and the title's layout lacks.
struct MissingFields {
  std::bitset<kLayoutWords> words;
  bool moved_dirty = false;  // the inputs give dirty bits at the reference's places, and the title keeps some elsewhere
  bool allocator = false;  // the runtime takes room through a pair of the device whose function was not read
  bool Any() const { return words.any() || moved_dirty || allocator; }
  // Their names ("command_limit, tile_lists[1]").
  std::string Names() const {
    std::string out;
    uint32_t at = 0;
    const auto add = [&](const char* name, uint32_t count) {
      for (uint32_t i = 0; i < count; ++i, ++at) {
        if (!words[at]) continue;
        if (!out.empty()) out += ", ";
        out += name;
        if (count > 1) out += '[' + std::to_string(i) + ']';
      }
    };
#define ANY360_D3D_ADD_NAME(name, count) add(#name, count);
    ANY360_D3D_LAYOUT_WORDS(ANY360_D3D_ADD_NAME)
#undef ANY360_D3D_ADD_NAME
    if (moved_dirty) out += std::string(out.empty() ? "" : ", ") + "the dirty groups at the reference's places";
    if (allocator) out += std::string(out.empty() ? "" : ", ") + "the allocator's function for a segment";
    return out;
  }
};

// One word of the layout: its value, or 0 and noted when the title's layout lacks it.
class LayoutWord {
 public:
  constexpr LayoutWord() = default;
  constexpr LayoutWord(uint32_t value, uint32_t word, bool read, MissingFields* missing)
      : value_(value), word_(uint16_t(word)), read_(read), missing_(missing) {}
  // Whether the title's layout has it, for inputs that vary a field only when it does.
  bool Known() const { return read_; }
  operator uint32_t() const {
    if (read_) [[likely]] return value_;
    if (missing_) missing_->words.set(word_);
    return 0;
  }

 private:
  uint32_t value_ = 0;
  uint16_t word_ = 0;
  bool read_ = true;
  MissingFields* missing_ = nullptr;
};

struct CaseLayout {
  template <uint32_t kCount>
  using Words = std::conditional_t<kCount == 1, LayoutWord, std::array<LayoutWord, kCount>>;
#define ANY360_D3D_DECLARE_WORD(name, count) Words<count> name;
  ANY360_D3D_LAYOUT_WORDS(ANY360_D3D_DECLARE_WORD)
#undef ANY360_D3D_DECLARE_WORD

  CaseLayout(const any360::xdk::D3dLayout& l, MissingFields& missing) : layout_(&l), missing_(&missing) {
#define ANY360_D3D_FILL_WORD(name, count) Fill(name, l.name);
    ANY360_D3D_LAYOUT_WORDS(ANY360_D3D_FILL_WORD)
#undef ANY360_D3D_FILL_WORD
  }
  // The word a pointer to a field of D3dLayout names.
  template <class Member>
  LayoutWord At(Member any360::xdk::D3dLayout::* field) const { return Word(layout_->*field); }
  // For inputs that hold dirty bits as the reference has them.
  void NeedReferenceDirty() const {
    if (!any360::xdk::D3dReferenceDirty(*layout_)) missing_->moved_dirty = true;
  }
  // The layout itself, for what the layout's own functions tell (its dirty groups' places).
  const any360::xdk::D3dLayout& Layout() const { return *layout_; }
  MissingFields& Missing() const { return *missing_; }

 private:
  LayoutWord Word(const uint32_t& value) const {
    const uint32_t word = uint32_t((reinterpret_cast<const uint8_t*>(&value) - reinterpret_cast<const uint8_t*>(layout_)) / 4);
    return {value, word, value != any360::xdk::kD3dUnread && !(FlagBitsUnread() && IsFlagBits(word)), missing_};
  }
  // A title's layout that does not give the flag bytes' bits: their words are the reference's, not the title's.
  bool FlagBitsUnread() const { return layout_->variant != 0 && !(layout_->variant & any360::xdk::kD3dVariantBits); }
  static bool IsFlagBits(uint32_t word) {
    static const std::bitset<kLayoutWords> bits = [] {
      std::bitset<kLayoutWords> out;
      const any360::xdk::D3dLayout& l = any360::xdk::kD3dReferenceLayout;
      for (const auto field : any360::xdk::kD3dFlagBits)
        out.set(size_t(reinterpret_cast<const uint8_t*>(&(l.*field)) - reinterpret_cast<const uint8_t*>(&l)) / 4);
      return out;
    }();
    return bits[word];
  }
  void Fill(LayoutWord& to, const uint32_t& from) { to = Word(from); }
  template <size_t kCount>
  void Fill(std::array<LayoutWord, kCount>& to, const uint32_t (&from)[kCount]) {
    for (size_t i = 0; i < kCount; ++i) to[i] = Word(from[i]);
  }
  const any360::xdk::D3dLayout* layout_;
  MissingFields* missing_;
};

}  // namespace any360::host::rexglue::d3d
ANY360_IMAGE_LOCAL_END
