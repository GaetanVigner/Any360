// The FSR 1 window path's GPU cost against the linear blit it replaces, on a real driver and without a window:
// a 1280x720 RGBA8 frame (a pattern of edges and gradients) scaled to each output size by a linear vkCmdBlitImage,
// and by EASU + RCAS (the renderer's SPIR-V and constants) followed by the 1:1 blit into the target. Each frame is a
// submission of its own, as presented frames are; GPU time a frame from its timestamps (median and mean over the
// frames after a few warm-up ones; the FSR passes apart, medians), and the device memory FSR's two images take.
//
//   gfx_fsr_bench [--gpu NAME] [--frames N]
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "any360/gfx/vulkan/device.h"
#include "any360/gfx/vulkan/renderer.h"
#include "fsr1_harness.h"

using namespace any360::gfx;
using fsr1_harness::Barrier;

namespace {

struct Size {
  uint32_t w, h;
};

constexpr uint32_t kWarmup = 5;

double Median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v.empty() ? 0.0 : v[v.size() / 2];
}

double Mean(const std::vector<double>& v) {
  double sum = 0.0;
  for (const double x : v) sum += x;
  return v.empty() ? 0.0 : sum / double(v.size());
}

}  // namespace

int main(int argc, char** argv) {
  vk::DeviceOptions options;
  uint32_t frames = 200;
  for (int i = 1; i + 1 < argc; ++i) {
    if (!std::strcmp(argv[i], "--gpu")) options.prefer = argv[++i];
    else if (!std::strcmp(argv[i], "--frames")) frames = uint32_t(std::strtoul(argv[++i], nullptr, 10));
  }
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  vk::Device device;
  if (!device.Create(options)) {
    std::printf("gfx_fsr_bench: no Vulkan 1.3 device: %s\n", device.error().c_str());
    return 0;
  }
  const vk::Functions& f = device.fn();
  const VkDevice d = device.device();
  std::printf("gfx_fsr_bench: %s, %u frames a case\n", device.properties().deviceName, frames);

  const Size in{1280, 720};
  vk::Image source;
  vk::Buffer upload;
  if (!vk::CreateImage2D(device, in.w, in.h, VK_FORMAT_R8G8B8A8_UNORM,
                         VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT, source) ||
      !vk::CreateBuffer(device, in.w * in.h * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, upload)) {
    std::printf("gfx_fsr_bench: no source image\n");
    return 1;
  }
  uint32_t* texels = static_cast<uint32_t*>(upload.mapped);
  for (uint32_t y = 0; y < in.h; ++y) {
    for (uint32_t x = 0; x < in.w; ++x) {
      const uint32_t r = ((x / 16 + y / 16) & 1) ? 230 : 25, g = x * 255 / in.w, b = uint32_t(127.5 + 127.5 * std::sin(x * 0.05 + y * 0.03));
      texels[y * in.w + x] = r | g << 8 | b << 16 | 0xFFu << 24;
    }
  }
  device.Submit([&](VkCommandBuffer cb) {
    Barrier(f, cb, source.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {in.w, in.h, 1};
    f.vkCmdCopyBufferToImage(cb, upload.buffer, source.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    Barrier(f, cb, source.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  });

  fsr1_harness::Passes passes(device);
  if (!passes.Create()) {
    std::printf("gfx_fsr_bench: FSR 1 pipelines not made\n");
    return 1;
  }
  VkQueryPool queries = VK_NULL_HANDLE;
  VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
  qi.queryCount = 6;
  f.vkCreateQueryPool(d, &qi, nullptr, &queries);
  const double period = device.properties().limits.timestampPeriod;

  std::printf("| Output | Linear blit ms (median) | (mean) | FSR 1 EASU + RCAS + 1:1 blit ms (median) | (mean) | Extra (median) | "
              "EASU | RCAS | 1:1 blit | FSR images (MB) |\n");
  std::printf("|---|---|---|---|---|---|---|---|---|---|\n");
  for (const Size out : {Size{1280, 800}, Size{1920, 1080}, Size{2560, 1440}, Size{3840, 2160}}) {
    vk::Image target, easu_image, rcas_image;
    vk::CreateImage2D(device, out.w, out.h, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                      target);
    vk::CreateImage2D(device, out.w, out.h, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT, easu_image);
    vk::CreateImage2D(device, out.w, out.h, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT, rcas_image);
    passes.Bind(passes.sets[0], source.view, easu_image.view);
    passes.Bind(passes.sets[1], easu_image.view, rcas_image.view);
    const vk::Fsr1Constants c = vk::Fsr1Setup(in.w, in.h, in.w, in.h, out.w, out.h, 0.2f);
    VkImageBlit scaled{};
    scaled.srcSubresource = scaled.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    scaled.srcOffsets[1] = {int32_t(in.w), int32_t(in.h), 1};
    scaled.dstOffsets[1] = {int32_t(out.w), int32_t(out.h), 1};
    VkImageBlit same = scaled;
    same.srcOffsets[1] = scaled.dstOffsets[1];
    std::vector<double> linear_ms, fsr_ms, easu_ms, rcas_ms, blit_ms;
    VkImageLayout target_layout = VK_IMAGE_LAYOUT_UNDEFINED, easu_layout = VK_IMAGE_LAYOUT_UNDEFINED,
                  rcas_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    for (uint32_t i = 0; i < frames + kWarmup; ++i) {
      const bool submitted = device.Submit([&](VkCommandBuffer cb) {
        f.vkCmdResetQueryPool(cb, queries, 0, 6);
        Barrier(f, cb, target.image, target_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        Barrier(f, cb, source.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries, 0);
        f.vkCmdBlitImage(cb, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         1, &scaled, VK_FILTER_LINEAR);
        f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries, 1);
        Barrier(f, cb, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        Barrier(f, cb, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries, 2);
        Barrier(f, cb, easu_image.image, easu_layout, VK_IMAGE_LAYOUT_GENERAL);
        passes.Dispatch(cb, passes.easu, passes.sets[0], c.easu, sizeof(c.easu), out.w, out.h);
        f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries, 4);
        Barrier(f, cb, easu_image.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        Barrier(f, cb, rcas_image.image, rcas_layout, VK_IMAGE_LAYOUT_GENERAL);
        passes.Dispatch(cb, passes.rcas, passes.sets[1], c.rcas, sizeof(c.rcas), out.w, out.h);
        f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries, 5);
        Barrier(f, cb, rcas_image.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        f.vkCmdBlitImage(cb, rcas_image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &same, VK_FILTER_NEAREST);
        f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries, 3);
      });
      uint64_t t[6] = {};
      if (!submitted || f.vkGetQueryPoolResults(d, queries, 0, 6, sizeof(t), t, sizeof(uint64_t),
                                                VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) != VK_SUCCESS) {
        std::printf("gfx_fsr_bench: frame %u at %ux%u not run (device lost?)\n", i, out.w, out.h);
        return 1;
      }
      target_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      easu_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      rcas_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      if (i < kWarmup) continue;
      linear_ms.push_back(double(t[1] - t[0]) * period / 1e6);
      fsr_ms.push_back(double(t[3] - t[2]) * period / 1e6);
      easu_ms.push_back(double(t[4] - t[2]) * period / 1e6);
      rcas_ms.push_back(double(t[5] - t[4]) * period / 1e6);
      blit_ms.push_back(double(t[3] - t[5]) * period / 1e6);
    }
    const double linear = Median(linear_ms), fsr = Median(fsr_ms);
    std::printf("| %ux%u | %.3f | %.3f | %.3f | %.3f | +%.3f | %.3f | %.3f | %.3f | %.1f |\n", out.w, out.h, linear,
                Mean(linear_ms), fsr, Mean(fsr_ms), fsr - linear, Median(easu_ms), Median(rcas_ms), Median(blit_ms),
                2.0 * out.w * out.h * 4 / (1024.0 * 1024.0));
    vk::DestroyImage(device, target);
    vk::DestroyImage(device, easu_image);
    vk::DestroyImage(device, rcas_image);
  }
  f.vkDestroyQueryPool(d, queries, nullptr);
  vk::DestroyImage(device, source);
  vk::DestroyBuffer(device, upload);
  return 0;
}
