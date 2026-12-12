// FSR 1's two compute passes as the renderer makes them (its SPIR-V, set layout, push constants and sampler), on
// images of the caller's: for gfx_fsr_tests (the passes against fsr1_reference.h) and gfx_fsr_bench (their cost).
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "any360/gfx/vulkan/device.h"
#include "any360/gfx/vulkan/renderer.h"
#include "../src/vulkan/fsr1_shaders.h"

namespace any360::gfx::fsr1_harness {

inline void Barrier(const vk::Functions& f, VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to) {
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
}

class Passes {
 public:
  explicit Passes(vk::Device& device) : device_(device) {}
  ~Passes() {
    const vk::Functions& f = device_.fn();
    const VkDevice d = device_.device();
    if (pool) f.vkDestroyDescriptorPool(d, pool, nullptr);
    if (sampler) f.vkDestroySampler(d, sampler, nullptr);
    if (easu) f.vkDestroyPipeline(d, easu, nullptr);
    if (rcas) f.vkDestroyPipeline(d, rcas, nullptr);
    if (pipeline_layout) f.vkDestroyPipelineLayout(d, pipeline_layout, nullptr);
    if (set_layout) f.vkDestroyDescriptorSetLayout(d, set_layout, nullptr);
  }

  // The pipelines, the sampler and two sets (EASU's, RCAS's).
  bool Create() {
    const vk::Functions& f = device_.fn();
    const VkDevice d = device_.device();
    const VkDescriptorSetLayoutBinding bindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout_info.bindingCount = 3;
    layout_info.pBindings = bindings;
    if (f.vkCreateDescriptorSetLayout(d, &layout_info, nullptr, &set_layout) != VK_SUCCESS) return false;
    const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
    VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &set_layout;
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges = &push;
    if (f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &pipeline_layout) != VK_SUCCESS) return false;
    const auto make = [&](const uint32_t* code, size_t bytes, VkPipeline& pipeline) {
      VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      module_info.codeSize = bytes;
      module_info.pCode = code;
      VkShaderModule module = VK_NULL_HANDLE;
      if (f.vkCreateShaderModule(d, &module_info, nullptr, &module) != VK_SUCCESS) return false;
      VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
      pipeline_info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
      pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
      pipeline_info.stage.module = module;
      pipeline_info.stage.pName = "main";
      pipeline_info.layout = pipeline_layout;
      const VkResult made = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
      f.vkDestroyShaderModule(d, module, nullptr);
      return made == VK_SUCCESS;
    };
    if (!make(vk::kFsr1EasuSpirv, sizeof(vk::kFsr1EasuSpirv), easu) ||
        !make(vk::kFsr1RcasSpirv, sizeof(vk::kFsr1RcasSpirv), rcas)) {
      return false;
    }
    VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_LINEAR;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (f.vkCreateSampler(d, &sampler_info, nullptr, &sampler) != VK_SUCCESS) return false;
    const VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2}, {VK_DESCRIPTOR_TYPE_SAMPLER, 2},
                                           {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2}};
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 2;
    pool_info.poolSizeCount = 3;
    pool_info.pPoolSizes = sizes;
    if (f.vkCreateDescriptorPool(d, &pool_info, nullptr, &pool) != VK_SUCCESS) return false;
    const VkDescriptorSetLayout layouts[2] = {set_layout, set_layout};
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 2;
    alloc.pSetLayouts = layouts;
    return f.vkAllocateDescriptorSets(d, &alloc, sets) == VK_SUCCESS;
  }

  // Set `set` to read `source` (SHADER_READ_ONLY) and write `dest` (GENERAL).
  void Bind(VkDescriptorSet set, VkImageView source, VkImageView dest) {
    const VkDescriptorImageInfo a{VK_NULL_HANDLE, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo s{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    const VkDescriptorImageInfo b{VK_NULL_HANDLE, dest, VK_IMAGE_LAYOUT_GENERAL};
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
    device_.fn().vkUpdateDescriptorSets(device_.device(), 3, w, 0, nullptr);
  }

  // Records one pass (`pipeline` with `set` and `constants`, `bytes` of them) over a width x height output.
  void Dispatch(VkCommandBuffer cb, VkPipeline pipeline, VkDescriptorSet set, const uint32_t* constants, uint32_t bytes,
                uint32_t width, uint32_t height) {
    const vk::Functions& f = device_.fn();
    f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, nullptr);
    f.vkCmdPushConstants(cb, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, bytes, constants);
    f.vkCmdDispatch(cb, (width + 15) / 16, (height + 15) / 16, 1);
  }

  // EASU of `in` (width x height RGBA8) to out_width x out_height, then RCAS by `sharpness` stops: both outputs read
  // back. `rcas_in`, when given (out_width x out_height), is what RCAS reads instead of EASU's output.
  bool Run(const uint32_t* in, uint32_t width, uint32_t height, uint32_t out_width, uint32_t out_height, float sharpness,
           std::vector<uint32_t>& easu_out, std::vector<uint32_t>& rcas_out, const uint32_t* rcas_in = nullptr) {
    const vk::Functions& f = device_.fn();
    vk::Image source, easu_image, rcas_image;
    vk::Buffer upload, rcas_upload, readback;
    const VkDeviceSize in_bytes = VkDeviceSize(width) * height * 4, out_bytes = VkDeviceSize(out_width) * out_height * 4;
    bool ok = vk::CreateImage2D(device_, width, height, VK_FORMAT_R8G8B8A8_UNORM,
                                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, source) &&
              vk::CreateImage2D(device_, out_width, out_height, VK_FORMAT_R8G8B8A8_UNORM,
                                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                    VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                VK_IMAGE_ASPECT_COLOR_BIT, easu_image) &&
              vk::CreateImage2D(device_, out_width, out_height, VK_FORMAT_R8G8B8A8_UNORM,
                                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                                rcas_image) &&
              vk::CreateBuffer(device_, in_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, upload) &&
              vk::CreateBuffer(device_, out_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, rcas_upload) &&
              vk::CreateBuffer(device_, 2 * out_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, readback);
    if (ok) {
      std::memcpy(upload.mapped, in, size_t(in_bytes));
      if (rcas_in) std::memcpy(rcas_upload.mapped, rcas_in, size_t(out_bytes));
      Bind(sets[0], source.view, easu_image.view);
      Bind(sets[1], easu_image.view, rcas_image.view);
      const vk::Fsr1Constants c = vk::Fsr1Setup(width, height, width, height, out_width, out_height, sharpness);
      ok = device_.Submit([&](VkCommandBuffer cb) {
        Barrier(f, cb, source.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {width, height, 1};
        f.vkCmdCopyBufferToImage(cb, upload.buffer, source.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        Barrier(f, cb, source.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        Barrier(f, cb, easu_image.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        Dispatch(cb, easu, sets[0], c.easu, sizeof(c.easu), out_width, out_height);
        Barrier(f, cb, easu_image.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy out{};
        out.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        out.imageExtent = {out_width, out_height, 1};
        f.vkCmdCopyImageToBuffer(cb, easu_image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &out);
        if (rcas_in) {
          Barrier(f, cb, easu_image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
          f.vkCmdCopyBufferToImage(cb, rcas_upload.buffer, easu_image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &out);
          Barrier(f, cb, easu_image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        } else {
          Barrier(f, cb, easu_image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        Barrier(f, cb, rcas_image.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        Dispatch(cb, rcas, sets[1], c.rcas, sizeof(c.rcas), out_width, out_height);
        Barrier(f, cb, rcas_image.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        out.bufferOffset = out_bytes;
        f.vkCmdCopyImageToBuffer(cb, rcas_image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &out);
      });
    }
    if (ok) {
      const uint32_t* words = static_cast<const uint32_t*>(readback.mapped);
      const size_t count = size_t(out_width) * out_height;
      easu_out.assign(words, words + count);
      rcas_out.assign(words + count, words + 2 * count);
    }
    vk::DestroyImage(device_, source);
    vk::DestroyImage(device_, easu_image);
    vk::DestroyImage(device_, rcas_image);
    vk::DestroyBuffer(device_, upload);
    vk::DestroyBuffer(device_, rcas_upload);
    vk::DestroyBuffer(device_, readback);
    return ok;
  }

  VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  VkPipeline easu = VK_NULL_HANDLE, rcas = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2] = {};

 private:
  vk::Device& device_;
};

}  // namespace any360::gfx::fsr1_harness
