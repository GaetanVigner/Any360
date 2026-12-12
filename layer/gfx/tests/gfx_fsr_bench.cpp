// The FSR 1 window path's GPU cost against the linear blit it replaces, on a real driver and without a window:
// a 1280x720 RGBA8 frame (a pattern of edges and gradients) scaled to each output size by a linear vkCmdBlitImage,
// and by EASU + RCAS (the renderer's SPIR-V and constants) followed by the 1:1 blit into the target. GPU time a
// frame from timestamps over many frames, and the device memory FSR's two images take.
//
//   gfx_fsr_bench [--gpu NAME] [--frames N]
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "any360/gfx/vulkan/device.h"
#include "any360/gfx/vulkan/renderer.h"
#include "../src/vulkan/fsr1_shaders.h"

using namespace any360::gfx;

namespace {

struct Size {
  uint32_t w, h;
};

bool Barrier(const vk::Functions& f, VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to) {
  VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
  b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dep.imageMemoryBarrierCount = 1;
  dep.pImageMemoryBarriers = &b;
  f.vkCmdPipelineBarrier2(cb, &dep);
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  vk::DeviceOptions options;
  uint32_t frames = 200;
  for (int i = 1; i + 1 < argc; ++i) {
    if (!std::strcmp(argv[i], "--gpu")) options.prefer = argv[++i];
    else if (!std::strcmp(argv[i], "--frames")) frames = uint32_t(std::strtoul(argv[++i], nullptr, 10));
  }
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

  // The FSR 1 pipelines, as the renderer makes them.
  const VkDescriptorSetLayoutBinding bindings[3] = {
      {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
      {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
      {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
  VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  layout_info.bindingCount = 3;
  layout_info.pBindings = bindings;
  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  f.vkCreateDescriptorSetLayout(d, &layout_info, nullptr, &set_layout);
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
  VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pipeline_layout_info.setLayoutCount = 1;
  pipeline_layout_info.pSetLayouts = &set_layout;
  pipeline_layout_info.pushConstantRangeCount = 1;
  pipeline_layout_info.pPushConstantRanges = &push;
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &pipeline_layout);
  const auto make = [&](const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module_info.codeSize = bytes;
    module_info.pCode = code;
    VkShaderModule module = VK_NULL_HANDLE;
    f.vkCreateShaderModule(d, &module_info, nullptr, &module);
    VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline_info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline_info.stage.module = module;
    pipeline_info.stage.pName = "main";
    pipeline_info.layout = pipeline_layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
    f.vkDestroyShaderModule(d, module, nullptr);
    return pipeline;
  };
  const VkPipeline easu = make(vk::kFsr1EasuSpirv, sizeof(vk::kFsr1EasuSpirv));
  const VkPipeline rcas = make(vk::kFsr1RcasSpirv, sizeof(vk::kFsr1RcasSpirv));
  VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_LINEAR;
  sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  VkSampler sampler = VK_NULL_HANDLE;
  f.vkCreateSampler(d, &sampler_info, nullptr, &sampler);
  const VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2}, {VK_DESCRIPTOR_TYPE_SAMPLER, 2},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 2;
  pool_info.poolSizeCount = 3;
  pool_info.pPoolSizes = sizes;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  f.vkCreateDescriptorPool(d, &pool_info, nullptr, &pool);
  VkDescriptorSet sets[2] = {};
  const VkDescriptorSetLayout layouts[2] = {set_layout, set_layout};
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = pool;
  alloc.descriptorSetCount = 2;
  alloc.pSetLayouts = layouts;
  f.vkAllocateDescriptorSets(d, &alloc, sets);
  if (!easu || !rcas || !sampler || !pool) {
    std::printf("gfx_fsr_bench: FSR 1 pipelines not made\n");
    return 1;
  }
  VkQueryPool queries = VK_NULL_HANDLE;
  VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
  qi.queryCount = 4;
  f.vkCreateQueryPool(d, &qi, nullptr, &queries);
  const double period = device.properties().limits.timestampPeriod;

  std::printf("| Output | Linear blit (ms a frame) | FSR 1 EASU + RCAS + 1:1 blit (ms a frame) | Extra | FSR images (MB) |\n");
  std::printf("|---|---|---|---|---|\n");
  for (const Size out : {Size{1280, 800}, Size{1920, 1080}, Size{2560, 1440}, Size{3840, 2160}}) {
    vk::Image target, easu_image, rcas_image;
    vk::CreateImage2D(device, out.w, out.h, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                      target);
    vk::CreateImage2D(device, out.w, out.h, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT, easu_image);
    vk::CreateImage2D(device, out.w, out.h, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT, rcas_image);
    const auto bind = [&](VkDescriptorSet set, VkImageView src, VkImageView dst) {
      const VkDescriptorImageInfo a{VK_NULL_HANDLE, src, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      const VkDescriptorImageInfo s{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
      const VkDescriptorImageInfo b{VK_NULL_HANDLE, dst, VK_IMAGE_LAYOUT_GENERAL};
      VkWriteDescriptorSet w[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                   {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
      const VkDescriptorType t[3] = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
      const VkDescriptorImageInfo* infos[3] = {&a, &s, &b};
      for (uint32_t i = 0; i < 3; ++i) {
        w[i].dstSet = set;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = t[i];
        w[i].pImageInfo = infos[i];
      }
      f.vkUpdateDescriptorSets(d, 3, w, 0, nullptr);
    };
    bind(sets[0], source.view, easu_image.view);
    bind(sets[1], easu_image.view, rcas_image.view);
    const vk::Fsr1Constants c = vk::Fsr1Setup(in.w, in.h, in.w, in.h, out.w, out.h, 0.2f);
    VkImageBlit scaled{};
    scaled.srcSubresource = scaled.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    scaled.srcOffsets[1] = {int32_t(in.w), int32_t(in.h), 1};
    scaled.dstOffsets[1] = {int32_t(out.w), int32_t(out.h), 1};
    VkImageBlit same = scaled;
    same.srcOffsets[1] = scaled.dstOffsets[1];
    uint64_t t[4] = {};
    device.Submit([&](VkCommandBuffer cb) {
      f.vkCmdResetQueryPool(cb, queries, 0, 4);
      Barrier(f, cb, target.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      Barrier(f, cb, source.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries, 0);
      for (uint32_t i = 0; i < frames; ++i) {
        f.vkCmdBlitImage(cb, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         1, &scaled, VK_FILTER_LINEAR);
        Barrier(f, cb, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      }
      f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries, 1);
      Barrier(f, cb, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
      VkImageLayout easu_layout = VK_IMAGE_LAYOUT_UNDEFINED, rcas_layout = VK_IMAGE_LAYOUT_UNDEFINED;
      f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries, 2);
      for (uint32_t i = 0; i < frames; ++i) {
        Barrier(f, cb, easu_image.image, easu_layout, VK_IMAGE_LAYOUT_GENERAL);
        f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, easu);
        f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &sets[0], 0, nullptr);
        f.vkCmdPushConstants(cb, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c.easu), c.easu);
        f.vkCmdDispatch(cb, (out.w + 15) / 16, (out.h + 15) / 16, 1);
        Barrier(f, cb, easu_image.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        Barrier(f, cb, rcas_image.image, rcas_layout, VK_IMAGE_LAYOUT_GENERAL);
        f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, rcas);
        f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &sets[1], 0, nullptr);
        f.vkCmdPushConstants(cb, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c.rcas), c.rcas);
        f.vkCmdDispatch(cb, (out.w + 15) / 16, (out.h + 15) / 16, 1);
        Barrier(f, cb, rcas_image.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        f.vkCmdBlitImage(cb, rcas_image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &same, VK_FILTER_NEAREST);
        Barrier(f, cb, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        easu_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        rcas_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      }
      f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, queries, 3);
    });
    f.vkGetQueryPoolResults(d, queries, 0, 4, sizeof(t), t, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    const double linear_ms = double(t[1] - t[0]) * period / 1e6 / frames, fsr_ms = double(t[3] - t[2]) * period / 1e6 / frames;
    std::printf("| %ux%u | %.3f | %.3f | +%.3f | %.1f |\n", out.w, out.h, linear_ms, fsr_ms, fsr_ms - linear_ms,
                2.0 * out.w * out.h * 4 / (1024.0 * 1024.0));
    vk::DestroyImage(device, target);
    vk::DestroyImage(device, easu_image);
    vk::DestroyImage(device, rcas_image);
  }
  f.vkDestroyQueryPool(d, queries, nullptr);
  f.vkDestroyDescriptorPool(d, pool, nullptr);
  f.vkDestroySampler(d, sampler, nullptr);
  f.vkDestroyPipeline(d, easu, nullptr);
  f.vkDestroyPipeline(d, rcas, nullptr);
  f.vkDestroyPipelineLayout(d, pipeline_layout, nullptr);
  f.vkDestroyDescriptorSetLayout(d, set_layout, nullptr);
  vk::DestroyImage(device, source);
  vk::DestroyBuffer(device, upload);
  return 0;
}
