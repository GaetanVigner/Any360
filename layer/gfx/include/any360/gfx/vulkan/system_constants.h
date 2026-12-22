// A draw's system constants (the translated shaders' viewport transform, index load, alpha test, clip planes, colour
// target biases): built by BuildSystemConstants from SystemInputs alone, and SystemInputs from the registers and the
// draw's state alone, so that a draw whose inputs equal the last draw's reuses its constants.
#pragma once

#include <cstdint>

#include <rex/graphics/pipeline/shader/spirv_translator.h>

namespace any360::gfx::vk {

// The draw's state the system constants depend on besides the registers (VulkanRenderer::Draw's).
struct SystemDraw {
  bool polygonal = false, line = false, point_list = false, as_views = false, tessellated = false;
  // A rectangle or point list of DMA indices: its vertex shader loads the guest indices itself.
  bool index_load = false, index_32 = false;
  uint32_t index_base = 0, index_endian = 0;  // as the draw gives them (index_endian: the guest's Endian)
  int32_t sample_x = 1, pass_sample_y = 1, offset_x = 0, offset_y = 0;  // offset: PA_SC_WINDOW_OFFSET's
  float size[2] = {};                                                    // the host viewport
  uint32_t swizzled_signs[8] = {}, textures_scaled = 0, textures_whole_target = 0;
  uint32_t clip_planes = 0;  // PA_CL_CLIP_CNTL ucp_ena_0-5, unless clip_disable
  uint32_t colors = 0;       // the colour targets bound, a bit each
};

// Everything BuildSystemConstants reads, zero where it reads nothing (equal inputs, equal constants).
struct SystemInputs {
  uint32_t flags;  // SystemDraw's bools (polygonal, line, point_list, as_views, tessellated, index_load, index_32)
  uint32_t vte;
  uint32_t vport[6];  // PA_CL_VPORT_* where PA_CL_VTE_CNTL enables it
  int32_t window_shift[2];
  uint32_t half_pixel;
  int32_t sample_x, pass_sample_y;
  float size[2];
  uint32_t point_size, point_minmax;
  uint32_t index_offset, index_min, index_max;
  uint32_t tess_min, tess_max;
  uint32_t index_base, index_endian;
  uint32_t swizzled_signs[8];
  uint32_t textures_scaled, textures_whole_target;
  uint32_t alpha_func, alpha_ref, alpha_to_mask, msaa;
  uint32_t user_clip_planes[6][4];  // the enabled planes, packed in order
  uint32_t color_infos[4];
  uint32_t colors;
};

SystemInputs SystemInputsOf(const uint32_t* registers, const SystemDraw& draw);
void BuildSystemConstants(const SystemInputs& in, rex::graphics::SpirvShaderTranslator::SystemConstants& out);

}  // namespace any360::gfx::vk
