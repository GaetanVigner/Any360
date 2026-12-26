// How the passes that copy a 2x surface's depth and stencil between its rows and its layers write the stencil.
#pragma once

namespace any360::gfx::vk {

enum class ViewsStencil {
  kExport,  // the fragment's own reference (VK_EXT_shader_stencil_export), with the depth
  // Without the extension (NVIDIA): a draw writes the depth and a stencil of 0, then a draw a stencil bit writes that
  // bit where the source has it (the fragments without it discarded, the pass's write mask the bit).
  kZero,
  kBit,     // push constant 2: the bit
};

}  // namespace any360::gfx::vk
