// A colour resolve done on the CPU (VulkanRenderer::Copy when no GPU path has the conversion): the render target's
// samples, read back linear, converted to the destination format (samples averaged, exponent bias, red/blue swap,
// k_8 / k_1_5_5_5 / k_2_10_10_10 / k_8_8_8_8 / k_16_16_16_16 / k_16_16_16_16_FLOAT packing), byte-swapped and tiled
// into guest memory at the destination's 32x32-block tiling.
#pragma once

#include <cstdint>
#include <vector>

namespace any360::gfx::vk {

// The host format the render target is held in.
enum class ResolveHost : uint8_t { kOther, kRgba8, kRgb10A2, kRgba16Float, kRgba16Snorm };

struct CpuResolve {
  const uint8_t* samples = nullptr;  // the read-back rectangle: (width * host_x) x (height * host_y) host texels
  ResolveHost host = ResolveHost::kOther;
  uint32_t dest_format = 0, dest_endian = 0;
  int32_t dest_bias = 0;
  bool dest_swap = false;
  uint32_t dest_base = 0, dest_pitch = 0;
  uint32_t x0 = 0, y0 = 0, width = 0, height = 0;  // the destination rectangle, in texels (x0 a multiple of 8)
  uint32_t host_x = 1, host_y = 1;                 // host texels a guest pixel (samples times the scale)
  uint32_t scale = 1;
  uint32_t first_sample = 0, sample_count = 1;
};

// Bytes a destination and a source element, and whether the conversion goes through unorm components; false when
// the CPU path has no such conversion.
bool CpuResolveSizes(ResolveHost host, uint32_t dest_format, uint32_t& dest_bytes, uint32_t& source_bytes,
                     bool* unorm_convert = nullptr);

// Converts and writes the resolve into `physical` (guest physical memory, `mirror_bytes` long). `scratch` is grown
// as needed (two destination rows) and kept by the caller between calls.
void CpuResolveToGuest(uint8_t* physical, uint32_t mirror_bytes, const CpuResolve& r, std::vector<uint8_t>& scratch);
// The renderer's code as of Any360 0.1.1116, kept as the model the tests compare CpuResolveToGuest with: a tiled
// offset and the float conversion per texel, 32-bit copies on up to `max_threads` threads started for the call (8 as
// shipped; rows of a rectangle wider than its pitch overlap, so only 1 gives one result).
void CpuResolveToGuestReference(uint8_t* physical, uint32_t mirror_bytes, const CpuResolve& r, uint32_t max_threads = 8);

uint16_t FloatToHalf(float f);
float HalfToFloat(uint16_t h);
// `count` A2B10G10R10 words (red in the low bits) to one R8G8B8A8 texel: each component as 0...1 (10 bits, the
// alpha 2), summed, times `factor` (2^bias / count), clamped to 0...1 and rounded to nearest 8-bit value.
void TenBitToUnorm8(const uint32_t* words, uint32_t count, float factor, uint8_t* out);

}  // namespace any360::gfx::vk
