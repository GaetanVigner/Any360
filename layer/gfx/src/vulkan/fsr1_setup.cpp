// Fsr1Setup: FSR 1's push constants from AMD's own FsrEasuCon and FsrRcasCon (third_party/fsr1, built for the CPU).
#include "any360/gfx/vulkan/renderer.h"

#include <math.h>
#include <stdlib.h>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wignored-qualifiers"
#define A_CPU 1
#include "ffx_a.h"
#include "ffx_fsr1.h"
#pragma clang diagnostic pop

namespace any360::gfx::vk {

Fsr1Constants Fsr1Setup(uint32_t frame_width, uint32_t frame_height, uint32_t image_width, uint32_t image_height,
                        uint32_t out_width, uint32_t out_height, float sharpness) {
  Fsr1Constants c{};
  FsrEasuCon(&c.easu[0], &c.easu[4], &c.easu[8], &c.easu[12], AF1(frame_width), AF1(frame_height), AF1(image_width),
             AF1(image_height), AF1(out_width), AF1(out_height));
  c.easu[16] = out_width;
  c.easu[17] = out_height;
  FsrRcasCon(&c.rcas[0], sharpness);
  c.rcas[4] = out_width;
  c.rcas[5] = out_height;
  return c;
}

}  // namespace any360::gfx::vk
