// A draw's guest indices (DMA) made host indices: copied into the batch's index buffer in the host's byte order, and
// with primitive reset on, the guest's reset index replaced by the host's (all ones). The renderer's recording runs it
// for each indexed draw (VulkanRenderer::RecordJob).
#pragma once

#include <cstdint>
#include <vector>

#include "any360/gfx/command_processor.h"

namespace any360::gfx::vk {

struct GuestIndices {
  const uint8_t* src = nullptr;  // the guest's indices
  uint8_t* dst = nullptr;        // the host's (often write-combined memory: written in order, never read)
  uint32_t bytes = 0;
  bool index_32 = false;
  Endian endian = Endian::kNone;
  bool restart = false;
  uint32_t reset_index = 0;
};

// scratch: ordinary memory for 16-bit indices with reset on (converted there, then copied at once).
void ConvertGuestIndices(const GuestIndices& in, std::vector<uint16_t>& scratch);

}  // namespace any360::gfx::vk
