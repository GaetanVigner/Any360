// What binding a draw's resources costs on the CPU, by binding model, on the device the arguments name. Every variant
// records the same frame: per draw, the changed constant bytes written into a mapped ring, the resources bound by the
// variant's model, the index buffer and an indexed draw, inside one render pass; textures and samplers change every
// draw (a pool of kTextures views and kSamplers samplers). Prints ns a draw for each model and the cost of writing one
// heap slot, checks every pixel of each variant's last frame. As a test it runs a short frame count; --frames and
// --draws make it a benchmark.
//
//   sets-hit   the renderer's model, the texture set found in the batch's cache: three sets bound with five offsets
//   sets-miss  the renderer's model, the texture set made for the draw: allocated, written, bound
//   push       the texture set pushed (VK_KHR_push_descriptor), the constants' set bound with its offsets
//   heap       one set of every view and sampler bound once a frame, the draw's indices pushed, the constants' set
//              bound with its offsets
//   heap-bda   the heap, and the constants' addresses pushed with the indices (no set bound a draw)
//   descbuf    VK_EXT_descriptor_buffer: the constants' descriptors written into a descriptor ring, the texture's
//              descriptors at fixed offsets, two set offsets a draw
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include "any360/gfx/vulkan/device.h"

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

constexpr uint32_t kSize = 64, kConstantBuffers = 5, kSets = 4, kTextures = 64, kSamplers = 4, kRingBytes = 4u << 20;
constexpr uint32_t kDescriptorRingBytes = 4u << 20;

// A position-only quad, white (gfx_draw_bench's floor shaders): the bind cost does not depend on what a shader reads.
constexpr uint32_t kVs[] = {
    0x07230203, 0x00010000, 0x000d000b, 0x00000015, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0007000f, 0x00000000, 0x00000004, 0x6e69616d, 0x00000000, 0x0000000d, 0x00000011, 0x00030047,
    0x0000000b, 0x00000002, 0x00050048, 0x0000000b, 0x00000000, 0x0000000b, 0x00000000, 0x00050048,
    0x0000000b, 0x00000001, 0x0000000b, 0x00000001, 0x00050048, 0x0000000b, 0x00000002, 0x0000000b,
    0x00000003, 0x00050048, 0x0000000b, 0x00000003, 0x0000000b, 0x00000004, 0x00040047, 0x00000011,
    0x0000001e, 0x00000000, 0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00030016,
    0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006, 0x00000004, 0x00040015, 0x00000008,
    0x00000020, 0x00000000, 0x0004002b, 0x00000008, 0x00000009, 0x00000001, 0x0004001c, 0x0000000a,
    0x00000006, 0x00000009, 0x0006001e, 0x0000000b, 0x00000007, 0x00000006, 0x0000000a, 0x0000000a,
    0x00040020, 0x0000000c, 0x00000003, 0x0000000b, 0x0004003b, 0x0000000c, 0x0000000d, 0x00000003,
    0x00040015, 0x0000000e, 0x00000020, 0x00000001, 0x0004002b, 0x0000000e, 0x0000000f, 0x00000000,
    0x00040020, 0x00000010, 0x00000001, 0x00000007, 0x0004003b, 0x00000010, 0x00000011, 0x00000001,
    0x00040020, 0x00000013, 0x00000003, 0x00000007, 0x00050036, 0x00000002, 0x00000004, 0x00000000,
    0x00000003, 0x000200f8, 0x00000005, 0x0004003d, 0x00000007, 0x00000012, 0x00000011, 0x00050041,
    0x00000013, 0x00000014, 0x0000000d, 0x0000000f, 0x0003003e, 0x00000014, 0x00000012, 0x000100fd,
    0x00010038,
};
constexpr uint32_t kPs[] = {
    0x07230203, 0x00010000, 0x000d000b, 0x0000000c, 0x00000000, 0x00020011, 0x00000001, 0x0006000b,
    0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001,
    0x0006000f, 0x00000004, 0x00000004, 0x6e69616d, 0x00000000, 0x00000009, 0x00030010, 0x00000004,
    0x00000007, 0x00040047, 0x00000009, 0x0000001e, 0x00000000, 0x00020013, 0x00000002, 0x00030021,
    0x00000003, 0x00000002, 0x00030016, 0x00000006, 0x00000020, 0x00040017, 0x00000007, 0x00000006,
    0x00000004, 0x00040020, 0x00000008, 0x00000003, 0x00000007, 0x0004003b, 0x00000008, 0x00000009,
    0x00000003, 0x0004002b, 0x00000006, 0x0000000a, 0x3f800000, 0x0007002c, 0x00000007, 0x0000000b,
    0x0000000a, 0x0000000a, 0x0000000a, 0x0000000a, 0x00050036, 0x00000002, 0x00000004, 0x00000000,
    0x00000003, 0x000200f8, 0x00000005, 0x0003003e, 0x00000009, 0x0000000b, 0x000100fd, 0x00010038,
};

enum class Model { kSetsHit, kSetsMiss, kPush, kHeap, kHeapBda, kDescriptorBuffer, kCount };
const char* const kModelNames[] = {"sets-hit", "sets-miss", "push", "heap", "heap-bda", "descbuf"};

struct Bench {
  vk::Device& device;
  const vk::Functions& f;
  VkDevice d;
  uint32_t align = 16;

  VkImage target = VK_NULL_HANDLE, textures[kTextures] = {};
  VkDeviceMemory target_memory = VK_NULL_HANDLE, texture_memory = VK_NULL_HANDLE;
  VkImageView target_view = VK_NULL_HANDLE, views[kTextures] = {};
  VkSampler samplers[kSamplers] = {};
  VkBuffer buffer = VK_NULL_HANDLE, descriptor_ring = VK_NULL_HANDLE;
  VkDeviceMemory buffer_memory = VK_NULL_HANDLE, descriptor_memory = VK_NULL_HANDLE;
  uint8_t* mapped = nullptr;
  uint8_t* descriptors = nullptr;
  VkDeviceAddress buffer_address = 0, descriptor_address = 0;
  VkShaderModule modules[2] = {};
  VkCommandPool command_pool = VK_NULL_HANDLE;
  VkCommandBuffer cb = VK_NULL_HANDLE;

  explicit Bench(vk::Device& dev) : device(dev), f(dev.fn()), d(dev.device()) {
    align = std::max<uint32_t>(16, uint32_t(device.properties().limits.minUniformBufferOffsetAlignment));
  }

  VkDeviceMemory Memory(VkMemoryRequirements req, VkMemoryPropertyFlags flags, bool address) {
    VkMemoryAllocateFlagsInfo flags_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    flags_info.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, address ? &flags_info : nullptr};
    info.allocationSize = req.size;
    info.memoryTypeIndex = device.MemoryType(req.memoryTypeBits, flags);
    VkDeviceMemory m = VK_NULL_HANDLE;
    CHECK(f.vkAllocateMemory(d, &info, nullptr, &m) == VK_SUCCESS);
    return m;
  }

  void Create() {
    auto image_info = [](VkImageUsageFlags usage) {
      VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
      info.imageType = VK_IMAGE_TYPE_2D;
      info.format = VK_FORMAT_R8G8B8A8_UNORM;
      info.extent = {kSize, kSize, 1};
      info.mipLevels = info.arrayLayers = 1;
      info.samples = VK_SAMPLE_COUNT_1_BIT;
      info.usage = usage;
      return info;
    };
    auto view = [&](VkImage img) {
      VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
      v.image = img;
      v.viewType = VK_IMAGE_VIEW_TYPE_2D;
      v.format = VK_FORMAT_R8G8B8A8_UNORM;
      v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      VkImageView out = VK_NULL_HANDLE;
      CHECK(f.vkCreateImageView(d, &v, nullptr, &out) == VK_SUCCESS);
      return out;
    };
    VkImageCreateInfo tinfo = image_info(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    CHECK(f.vkCreateImage(d, &tinfo, nullptr, &target) == VK_SUCCESS);
    VkMemoryRequirements req;
    f.vkGetImageMemoryRequirements(d, target, &req);
    target_memory = Memory(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
    CHECK(f.vkBindImageMemory(d, target, target_memory, 0) == VK_SUCCESS);
    target_view = view(target);
    VkImageCreateInfo sinfo = image_info(VK_IMAGE_USAGE_SAMPLED_BIT);
    VkDeviceSize stride = 0;
    for (uint32_t k = 0; k < kTextures; ++k) {
      CHECK(f.vkCreateImage(d, &sinfo, nullptr, &textures[k]) == VK_SUCCESS);
      f.vkGetImageMemoryRequirements(d, textures[k], &req);
      stride = (req.size + req.alignment - 1) / req.alignment * req.alignment;
    }
    req.size = stride * kTextures;
    texture_memory = Memory(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
    for (uint32_t k = 0; k < kTextures; ++k) {
      CHECK(f.vkBindImageMemory(d, textures[k], texture_memory, stride * k) == VK_SUCCESS);
      views[k] = view(textures[k]);
    }
    for (uint32_t s = 0; s < kSamplers; ++s) {
      VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
      info.magFilter = s & 1 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
      info.addressModeU = s & 2 ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
      CHECK(f.vkCreateSampler(d, &info, nullptr, &samplers[s]) == VK_SUCCESS);
    }

    // Vertices at 0, indices at 256, the constants' ring from 4096, the read-back at its end.
    const bool address = device.buffer_device_address();
    VkBufferCreateInfo binfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    binfo.size = 4096 + kRingBytes;
    binfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                  (address ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0);
    CHECK(f.vkCreateBuffer(d, &binfo, nullptr, &buffer) == VK_SUCCESS);
    f.vkGetBufferMemoryRequirements(d, buffer, &req);
    buffer_memory = Memory(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, address);
    CHECK(f.vkBindBufferMemory(d, buffer, buffer_memory, 0) == VK_SUCCESS);
    CHECK(f.vkMapMemory(d, buffer_memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&mapped)) == VK_SUCCESS);
    if (address) {
      VkBufferDeviceAddressInfo ainfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, buffer};
      buffer_address = f.vkGetBufferDeviceAddress(d, &ainfo);
    }
    const float quad[4][4] = {{-1, -1, 0.5f, 1}, {1, -1, 0.5f, 1}, {-1, 1, 0.5f, 1}, {1, 1, 0.5f, 1}};
    std::memcpy(mapped, quad, sizeof(quad));
    const uint16_t quad_indices[6] = {0, 1, 2, 1, 3, 2};
    std::memcpy(mapped + 256, quad_indices, sizeof(quad_indices));
    std::memset(mapped + 4096, 0, 64 * 1024);

    if (device.descriptor_buffer()) {
      VkBufferCreateInfo dinfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
      dinfo.size = kDescriptorRingBytes;
      dinfo.usage = VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT | VK_BUFFER_USAGE_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT |
                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
      CHECK(f.vkCreateBuffer(d, &dinfo, nullptr, &descriptor_ring) == VK_SUCCESS);
      f.vkGetBufferMemoryRequirements(d, descriptor_ring, &req);
      descriptor_memory = Memory(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
      CHECK(f.vkBindBufferMemory(d, descriptor_ring, descriptor_memory, 0) == VK_SUCCESS);
      CHECK(f.vkMapMemory(d, descriptor_memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&descriptors)) == VK_SUCCESS);
      VkBufferDeviceAddressInfo ainfo{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, descriptor_ring};
      descriptor_address = f.vkGetBufferDeviceAddress(d, &ainfo);
    }

    for (uint32_t i = 0; i < 2; ++i) {
      VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      info.codeSize = i ? sizeof(kPs) : sizeof(kVs);
      info.pCode = i ? kPs : kVs;
      CHECK(f.vkCreateShaderModule(d, &info, nullptr, &modules[i]) == VK_SUCCESS);
    }
    VkCommandPoolCreateInfo cinfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cinfo.queueFamilyIndex = device.queue_family();
    CHECK(f.vkCreateCommandPool(d, &cinfo, nullptr, &command_pool) == VK_SUCCESS);
    VkCommandBufferAllocateInfo cbinfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbinfo.commandPool = command_pool;
    cbinfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbinfo.commandBufferCount = 1;
    CHECK(f.vkAllocateCommandBuffers(d, &cbinfo, &cb) == VK_SUCCESS);
  }

  void Destroy() {
    f.vkDestroyCommandPool(d, command_pool, nullptr);
    for (VkShaderModule m : modules) f.vkDestroyShaderModule(d, m, nullptr);
    if (descriptor_ring) {
      f.vkUnmapMemory(d, descriptor_memory);
      f.vkDestroyBuffer(d, descriptor_ring, nullptr);
      f.vkFreeMemory(d, descriptor_memory, nullptr);
    }
    f.vkUnmapMemory(d, buffer_memory);
    f.vkDestroyBuffer(d, buffer, nullptr);
    f.vkFreeMemory(d, buffer_memory, nullptr);
    for (VkSampler s : samplers) f.vkDestroySampler(d, s, nullptr);
    for (uint32_t k = 0; k < kTextures; ++k) {
      f.vkDestroyImageView(d, views[k], nullptr);
      f.vkDestroyImage(d, textures[k], nullptr);
    }
    f.vkFreeMemory(d, texture_memory, nullptr);
    f.vkDestroyImageView(d, target_view, nullptr);
    f.vkDestroyImage(d, target, nullptr);
    f.vkFreeMemory(d, target_memory, nullptr);
  }

  VkDescriptorSetLayout SetLayout(const VkDescriptorSetLayoutBinding* bindings, uint32_t count, VkDescriptorSetLayoutCreateFlags flags,
                                  const void* next = nullptr) {
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, next, flags};
    info.bindingCount = count;
    info.pBindings = bindings;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    CHECK(f.vkCreateDescriptorSetLayout(d, &info, nullptr, &layout) == VK_SUCCESS);
    return layout;
  }

  VkPipeline Pipeline(VkPipelineLayout layout, VkPipelineCreateFlags flags) {
    VkPipelineShaderStageCreateInfo stage_infos[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, modules[0], "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, modules[1], "main", nullptr}};
    VkVertexInputBindingDescription vb{0, 16, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription va{0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &vb, 1, &va};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport_state{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport_state.viewportCount = viewport_state.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dynamic_states};
    const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo rendering_info{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering_info.colorAttachmentCount = 1;
    rendering_info.pColorAttachmentFormats = &format;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering_info, flags};
    gp.stageCount = 2;
    gp.pStages = stage_infos;
    gp.pVertexInputState = &vertex_input;
    gp.pInputAssemblyState = &assembly;
    gp.pViewportState = &viewport_state;
    gp.pRasterizationState = &raster;
    gp.pMultisampleState = &multisample;
    gp.pColorBlendState = &blend;
    gp.pDynamicState = &dynamic;
    gp.layout = layout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    CHECK(f.vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &gp, nullptr, &pipeline) == VK_SUCCESS);
    return pipeline;
  }

  void Barrier(VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src, VkAccessFlags2 src_access,
               VkPipelineStageFlags2 dst, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = src, b.srcAccessMask = src_access, b.dstStageMask = dst, b.dstAccessMask = dst_access;
    b.oldLayout = from, b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    f.vkCmdPipelineBarrier2(cb, &dep);
  }

  void Submit() {
    VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    s.commandBufferCount = 1;
    s.pCommandBuffers = &cb;
    std::lock_guard lock(device.queue_mutex());
    CHECK(f.vkQueueSubmit(device.queue(), 1, &s, VK_NULL_HANDLE) == VK_SUCCESS);
    CHECK(f.vkQueueWaitIdle(device.queue()) == VK_SUCCESS);
  }

  struct Result {
    double ns = 0;
    uint32_t wrong = 0;
    bool ran = false;
  };

  Result Run(Model model, uint32_t frames, uint32_t draws);
  double SlotWriteNs(uint32_t writes);
};

Bench::Result Bench::Run(Model model, uint32_t frames, uint32_t draws) {
  Result res;
  const bool heap = model == Model::kHeap || model == Model::kHeapBda, db = model == Model::kDescriptorBuffer;
  if (model == Model::kPush && !device.push_descriptor()) return res;
  if (heap && !device.bindless()) return res;
  if (model == Model::kHeapBda && !device.buffer_device_address()) return res;
  if (db && !device.descriptor_buffer()) return res;
  res.ran = true;

  const VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  const VkDescriptorSetLayoutCreateFlags db_flag = db ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT : 0;
  const VkDescriptorSetLayoutBinding shared_binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr};
  VkDescriptorSetLayoutBinding constant_bindings[kConstantBuffers];
  for (uint32_t i = 0; i < kConstantBuffers; ++i) {
    constant_bindings[i] = {i, db ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, stages, nullptr};
  }
  const VkDescriptorSetLayoutBinding texture_bindings[2] = {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                            {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
  const uint32_t heap_images = std::min<uint32_t>(device.bindless_images(), 65536), heap_samplers = std::min<uint32_t>(device.bindless_samplers(), 2048);
  const VkDescriptorSetLayoutBinding heap_bindings[2] = {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, heap_images, stages, nullptr},
                                                         {1, VK_DESCRIPTOR_TYPE_SAMPLER, heap_samplers, stages, nullptr}};
  const VkDescriptorBindingFlags heap_flags[2] = {
      VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT,
      VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT};
  const VkDescriptorSetLayoutBindingFlagsCreateInfo heap_flags_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, nullptr, 2,
                                                                    heap_flags};

  VkDescriptorSetLayout layouts[kSets];
  layouts[0] = SetLayout(&shared_binding, 1, db_flag);
  layouts[1] = model == Model::kHeapBda ? SetLayout(nullptr, 0, 0) : SetLayout(constant_bindings, kConstantBuffers, db_flag);
  layouts[2] = SetLayout(nullptr, 0, db_flag);
  if (heap) {
    layouts[3] = SetLayout(heap_bindings, 2, VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT, &heap_flags_info);
  } else {
    layouts[3] = SetLayout(texture_bindings, 2, model == Model::kPush ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR : db_flag);
  }
  const uint32_t push_bytes = model == Model::kHeap ? 8 : model == Model::kHeapBda ? 8 + 8 * kConstantBuffers : 0;
  const VkPushConstantRange push_range{stages, 0, push_bytes};
  VkPipelineLayoutCreateInfo plinfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  plinfo.setLayoutCount = kSets;
  plinfo.pSetLayouts = layouts;
  plinfo.pushConstantRangeCount = push_bytes ? 1 : 0;
  plinfo.pPushConstantRanges = &push_range;
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  CHECK(f.vkCreatePipelineLayout(d, &plinfo, nullptr, &pipeline_layout) == VK_SUCCESS);
  const VkPipeline pipeline = Pipeline(pipeline_layout, db ? VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT : 0);

  // Descriptor sets (all models but descbuf): shared, constants, empty, and the textures' sets or the heap.
  VkDescriptorPool pool = VK_NULL_HANDLE, miss_pool = VK_NULL_HANDLE;
  VkDescriptorSet shared_set = VK_NULL_HANDLE, constants_set = VK_NULL_HANDLE, empty_set = VK_NULL_HANDLE, heap_set = VK_NULL_HANDLE;
  std::vector<VkDescriptorSet> texture_sets;
  auto allocate = [&](VkDescriptorPool from, VkDescriptorSetLayout layout) {
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = from;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    CHECK(f.vkAllocateDescriptorSets(d, &info, &set) == VK_SUCCESS);
    return set;
  };
  auto texture_writes = [&](VkDescriptorSet set, uint32_t k, VkDescriptorImageInfo infos[2], VkWriteDescriptorSet writes[2]) {
    infos[0] = {VK_NULL_HANDLE, views[k % kTextures], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    infos[1] = {samplers[k % kSamplers], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &infos[0], nullptr, nullptr};
    writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &infos[1], nullptr, nullptr};
  };
  if (!db) {
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
                                          {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kConstantBuffers},
                                          {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, heap ? heap_images : kTextures * kSamplers},
                                          {VK_DESCRIPTOR_TYPE_SAMPLER, heap ? heap_samplers : kTextures * kSamplers}};
    VkDescriptorPoolCreateInfo pinfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pinfo.flags = heap ? VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT : 0;
    pinfo.maxSets = 3 + kTextures * kSamplers;
    pinfo.poolSizeCount = 4;
    pinfo.pPoolSizes = sizes;
    CHECK(f.vkCreateDescriptorPool(d, &pinfo, nullptr, &pool) == VK_SUCCESS);
    shared_set = allocate(pool, layouts[0]);
    constants_set = allocate(pool, layouts[1]);
    empty_set = allocate(pool, layouts[2]);
    std::vector<VkWriteDescriptorSet> writes;
    const VkDescriptorBufferInfo shared_info{buffer, 0, 4096};
    writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, shared_set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &shared_info, nullptr});
    VkDescriptorBufferInfo constant_infos[kConstantBuffers];
    for (uint32_t i = 0; i < kConstantBuffers && model != Model::kHeapBda; ++i) {
      constant_infos[i] = {buffer, 4096, 4096};
      writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, constants_set, i, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr,
                        &constant_infos[i], nullptr});
    }
    f.vkUpdateDescriptorSets(d, uint32_t(writes.size()), writes.data(), 0, nullptr);
    if (model == Model::kSetsHit) {
      for (uint32_t k = 0; k < kTextures * kSamplers; ++k) {
        const VkDescriptorSet set = allocate(pool, layouts[3]);
        VkDescriptorImageInfo infos[2];
        VkWriteDescriptorSet tw[2];
        texture_writes(set, k, infos, tw);
        f.vkUpdateDescriptorSets(d, 2, tw, 0, nullptr);
        texture_sets.push_back(set);
      }
    }
    if (heap) {
      heap_set = allocate(pool, layouts[3]);
      std::vector<VkDescriptorImageInfo> infos;
      for (uint32_t k = 0; k < kTextures; ++k) infos.push_back({VK_NULL_HANDLE, views[k], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
      for (uint32_t s = 0; s < kSamplers; ++s) infos.push_back({samplers[s], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
      const VkWriteDescriptorSet hw[2] = {
          {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, heap_set, 0, 0, kTextures, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, infos.data(), nullptr, nullptr},
          {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, heap_set, 1, 0, kSamplers, VK_DESCRIPTOR_TYPE_SAMPLER, infos.data() + kTextures, nullptr,
           nullptr}};
      f.vkUpdateDescriptorSets(d, 2, hw, 0, nullptr);
    }
    if (model == Model::kSetsMiss) {
      const VkDescriptorPoolSize miss_sizes[] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, draws}, {VK_DESCRIPTOR_TYPE_SAMPLER, draws}};
      VkDescriptorPoolCreateInfo minfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
      minfo.maxSets = draws;
      minfo.poolSizeCount = 2;
      minfo.pPoolSizes = miss_sizes;
      CHECK(f.vkCreateDescriptorPool(d, &minfo, nullptr, &miss_pool) == VK_SUCCESS);
    }
  }

  // Descriptor buffer: the textures' sets at fixed offsets, the shared and empty sets, then a ring of constants' sets.
  VkDeviceSize set_size[kSets] = {}, binding_offset[kConstantBuffers] = {}, texture_base = 0, constants_base = 0;
  VkDeviceSize ubo_size = 0, db_align = 1;
  if (db) {
    VkPhysicalDeviceDescriptorBufferPropertiesEXT props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &props};
    f.vkGetPhysicalDeviceProperties2(device.physical(), &props2);
    db_align = props.descriptorBufferOffsetAlignment;
    ubo_size = props.uniformBufferDescriptorSize;
    auto up = [&](VkDeviceSize v) { return (v + db_align - 1) / db_align * db_align; };
    for (uint32_t s = 0; s < kSets; ++s) {
      f.vkGetDescriptorSetLayoutSizeEXT(d, layouts[s], &set_size[s]);
      set_size[s] = up(std::max<VkDeviceSize>(set_size[s], 1));
    }
    for (uint32_t i = 0; i < kConstantBuffers; ++i) f.vkGetDescriptorSetLayoutBindingOffsetEXT(d, layouts[1], i, &binding_offset[i]);
    VkDeviceSize at = 0;
    {
      VkDescriptorAddressInfoEXT shared{VK_STRUCTURE_TYPE_DESCRIPTOR_ADDRESS_INFO_EXT, nullptr, buffer_address, 4096, VK_FORMAT_UNDEFINED};
      VkDescriptorGetInfoEXT get{VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT, nullptr, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
      get.data.pStorageBuffer = &shared;
      f.vkGetDescriptorEXT(d, &get, props.storageBufferDescriptorSize, descriptors + at);
      at += set_size[0];
    }
    at += set_size[2];
    texture_base = at;
    for (uint32_t k = 0; k < kTextures * kSamplers; ++k) {
      VkDeviceSize image_offset, sampler_offset;
      f.vkGetDescriptorSetLayoutBindingOffsetEXT(d, layouts[3], 0, &image_offset);
      f.vkGetDescriptorSetLayoutBindingOffsetEXT(d, layouts[3], 1, &sampler_offset);
      const VkDescriptorImageInfo image_info{VK_NULL_HANDLE, views[k % kTextures], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      VkDescriptorGetInfoEXT get{VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT, nullptr, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE};
      get.data.pSampledImage = &image_info;
      f.vkGetDescriptorEXT(d, &get, props.sampledImageDescriptorSize, descriptors + at + image_offset);
      VkDescriptorGetInfoEXT sget{VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT, nullptr, VK_DESCRIPTOR_TYPE_SAMPLER};
      sget.data.pSampler = &samplers[k % kSamplers];
      f.vkGetDescriptorEXT(d, &sget, props.samplerDescriptorSize, descriptors + at + sampler_offset);
      at += set_size[3];
    }
    constants_base = at;
  }

  const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  double recording_ns = 0;
  for (uint32_t frame = 0; frame < frames; ++frame) {
    CHECK(f.vkResetCommandPool(d, command_pool, 0) == VK_SUCCESS);
    if (miss_pool) CHECK(f.vkResetDescriptorPool(d, miss_pool, 0) == VK_SUCCESS);
    CHECK(f.vkBeginCommandBuffer(cb, &begin) == VK_SUCCESS);
    for (uint32_t k = 0; k < kTextures && frame == 0; ++k) {
      Barrier(textures[k], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    Barrier(target, frame ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = target_view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = {{0, 0}, {kSize, kSize}};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    f.vkCmdBeginRendering(cb, &rendering);
    const VkViewport viewport{0, 0, float(kSize), float(kSize), 0, 1};
    const VkRect2D scissor{{0, 0}, {kSize, kSize}};
    f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    f.vkCmdSetViewport(cb, 0, 1, &viewport);
    f.vkCmdSetScissor(cb, 0, 1, &scissor);
    const VkDeviceSize vertex_offset = 0;
    f.vkCmdBindVertexBuffers(cb, 0, 1, &buffer, &vertex_offset);
    if (db) {
      const VkDescriptorBufferBindingInfoEXT binding{VK_STRUCTURE_TYPE_DESCRIPTOR_BUFFER_BINDING_INFO_EXT, nullptr, descriptor_address,
                                                     VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT | VK_BUFFER_USAGE_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT};
      f.vkCmdBindDescriptorBuffersEXT(cb, 1, &binding);
      const uint32_t indices[3] = {0, 0, 0};
      const VkDeviceSize offsets[3] = {0, 0, set_size[0]};
      f.vkCmdSetDescriptorBufferOffsetsEXT(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0, 1, indices, offsets);
      f.vkCmdSetDescriptorBufferOffsetsEXT(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 2, 1, indices + 2, offsets + 2);
    } else {
      f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0, 1, &shared_set, 0, nullptr);
    }
    if (heap) {
      const VkDescriptorSet sets[3] = {constants_set, empty_set, heap_set};
      const uint32_t zero[kConstantBuffers] = {};
      f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 1, 3, sets, model == Model::kHeap ? kConstantBuffers : 0, zero);
    }
    uint32_t at = 0, offsets[kConstantBuffers] = {};
    VkDeviceSize constants_at = 0;
    VkDescriptorImageInfo infos[2];
    VkWriteDescriptorSet writes[2];
    VkDeviceAddress addresses[kConstantBuffers] = {};
    for (uint32_t i = 0; i < kConstantBuffers; ++i) addresses[i] = buffer_address + 4096;
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < draws; ++i) {
      const uint32_t value[6] = {i, frame, i ^ frame, 1, 2, 3};
      std::memcpy(mapped + 4096 + at, value, 24);
      offsets[4] = at;
      const uint32_t texture = i % kTextures, sampler = (i / kTextures + i) % kSamplers;
      switch (model) {
        case Model::kSetsHit: {
          const VkDescriptorSet sets[3] = {constants_set, empty_set, texture_sets[sampler * kTextures + texture]};
          f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 1, 3, sets, kConstantBuffers, offsets);
          break;
        }
        case Model::kSetsMiss: {
          const VkDescriptorSet set = allocate(miss_pool, layouts[3]);
          texture_writes(set, sampler * kTextures + texture, infos, writes);
          f.vkUpdateDescriptorSets(d, 2, writes, 0, nullptr);
          const VkDescriptorSet sets[3] = {constants_set, empty_set, set};
          f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 1, 3, sets, kConstantBuffers, offsets);
          break;
        }
        case Model::kPush: {
          const VkDescriptorSet sets[2] = {constants_set, empty_set};
          f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 1, 2, sets, kConstantBuffers, offsets);
          texture_writes(VK_NULL_HANDLE, sampler * kTextures + texture, infos, writes);
          f.vkCmdPushDescriptorSetKHR(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 3, 2, writes);
          break;
        }
        case Model::kHeap: {
          f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 1, 1, &constants_set, kConstantBuffers, offsets);
          const uint32_t push[2] = {texture, sampler};
          f.vkCmdPushConstants(cb, pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), push);
          break;
        }
        case Model::kHeapBda: {
          addresses[4] = buffer_address + 4096 + at;
          uint32_t push[2 + 2 * kConstantBuffers] = {texture, sampler};
          std::memcpy(push + 2, addresses, sizeof(addresses));
          f.vkCmdPushConstants(cb, pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), push);
          break;
        }
        case Model::kDescriptorBuffer: {
          uint8_t* set = descriptors + constants_base + constants_at;
          for (uint32_t b = 0; b < kConstantBuffers; ++b) {
            const VkDescriptorAddressInfoEXT ubo{VK_STRUCTURE_TYPE_DESCRIPTOR_ADDRESS_INFO_EXT, nullptr, buffer_address + 4096 + (b == 4 ? at : 0),
                                                 4096, VK_FORMAT_UNDEFINED};
            VkDescriptorGetInfoEXT get{VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT, nullptr, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER};
            get.data.pUniformBuffer = &ubo;
            f.vkGetDescriptorEXT(d, &get, ubo_size, set + binding_offset[b]);
          }
          const uint32_t indices[2] = {0, 0};
          const VkDeviceSize set_offsets[1] = {constants_base + constants_at};
          f.vkCmdSetDescriptorBufferOffsetsEXT(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 1, 1, indices, set_offsets);
          const VkDeviceSize texture_offset[1] = {texture_base + set_size[3] * (sampler * kTextures + texture)};
          f.vkCmdSetDescriptorBufferOffsetsEXT(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 3, 1, indices + 1, texture_offset);
          constants_at = (constants_at + set_size[1]) % (kDescriptorRingBytes - constants_base - set_size[1]);
          break;
        }
        case Model::kCount:
          break;
      }
      at = (at + align) % (kRingBytes - 4096 - 4096);
      f.vkCmdBindIndexBuffer(cb, buffer, 256, VK_INDEX_TYPE_UINT16);
      f.vkCmdDrawIndexed(cb, 6, 1, 0, 0, 0);
    }
    if (frame) recording_ns += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    f.vkCmdEndRendering(cb);
    Barrier(target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT);
    if (frame + 1 == frames) {
      std::memset(mapped + 4096 + kRingBytes - kSize * kSize * 4, 0, kSize * kSize * 4);
      VkBufferImageCopy copy{};
      copy.bufferOffset = 4096 + kRingBytes - kSize * kSize * 4;
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {kSize, kSize, 1};
      f.vkCmdCopyImageToBuffer(cb, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
    }
    CHECK(f.vkEndCommandBuffer(cb) == VK_SUCCESS);
    Submit();
  }
  res.ns = recording_ns / double(frames - 1) / draws;
  const uint8_t* pixels = mapped + 4096 + kRingBytes - kSize * kSize * 4;
  for (uint32_t i = 0; i < kSize * kSize; ++i) {
    uint32_t p;
    std::memcpy(&p, pixels + 4 * i, 4);
    res.wrong += p != 0xFFFFFFFFu;
  }

  f.vkDestroyPipeline(d, pipeline, nullptr);
  if (miss_pool) f.vkDestroyDescriptorPool(d, miss_pool, nullptr);
  if (pool) f.vkDestroyDescriptorPool(d, pool, nullptr);
  f.vkDestroyPipelineLayout(d, pipeline_layout, nullptr);
  for (VkDescriptorSetLayout l : layouts) f.vkDestroyDescriptorSetLayout(d, l, nullptr);
  return res;
}

// One heap slot written (a view entering the heap), as the renderer would write it once a view is made.
double Bench::SlotWriteNs(uint32_t writes) {
  if (!device.bindless()) return 0;
  const uint32_t heap_images = std::min<uint32_t>(device.bindless_images(), 65536);
  const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, heap_images, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr};
  const VkDescriptorBindingFlags flags =
      VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
  const VkDescriptorSetLayoutBindingFlagsCreateInfo flags_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, nullptr, 1, &flags};
  const VkDescriptorSetLayout layout = SetLayout(&binding, 1, VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT, &flags_info);
  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, heap_images};
  VkDescriptorPoolCreateInfo pinfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pinfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
  pinfo.maxSets = 1;
  pinfo.poolSizeCount = 1;
  pinfo.pPoolSizes = &size;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  CHECK(f.vkCreateDescriptorPool(d, &pinfo, nullptr, &pool) == VK_SUCCESS);
  VkDescriptorSetAllocateInfo ainfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  ainfo.descriptorPool = pool;
  ainfo.descriptorSetCount = 1;
  ainfo.pSetLayouts = &layout;
  VkDescriptorSet set = VK_NULL_HANDLE;
  CHECK(f.vkAllocateDescriptorSets(d, &ainfo, &set) == VK_SUCCESS);
  const auto start = std::chrono::steady_clock::now();
  for (uint32_t i = 0; i < writes; ++i) {
    const VkDescriptorImageInfo info{VK_NULL_HANDLE, views[i % kTextures], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, i % heap_images, 1,
                                     VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &info, nullptr, nullptr};
    f.vkUpdateDescriptorSets(d, 1, &write, 0, nullptr);
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / writes;
  f.vkDestroyDescriptorPool(d, pool, nullptr);
  f.vkDestroyDescriptorSetLayout(d, layout, nullptr);
  return ns;
}

}  // namespace

int main(int argc, char** argv) {
  uint32_t frames = 4, draws = 500;
  vk::DeviceOptions options;
  options.descriptor_buffer = true;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = uint32_t(std::max(2, std::atoi(argv[++i])));
    else if (!std::strcmp(argv[i], "--draws") && i + 1 < argc) draws = uint32_t(std::max(1, std::atoi(argv[++i])));
    else if (!std::strcmp(argv[i], "--validation")) options.validation = true;
    else options.prefer = argv[i];
  }
  vk::Device device;
  if (!device.Create(options)) {
    std::printf("gfx_bind_bench: no Vulkan device (%s), skipped\n", device.error().c_str());
    return 0;
  }
  std::printf("gfx_bind_bench: %s; heap %u images, %u samplers; push descriptors %s; buffer device address %s; descriptor buffer %s\n",
              device.properties().deviceName, device.bindless_images(), device.bindless_samplers(), device.push_descriptor() ? "yes" : "no",
              device.buffer_device_address() ? "yes" : "no", device.descriptor_buffer() ? "yes" : "no");
  Bench bench(device);
  bench.Create();
  for (uint32_t m = 0; m < uint32_t(Model::kCount); ++m) {
    const Bench::Result r = bench.Run(Model(m), frames, draws);
    if (!r.ran) {
      std::printf("gfx_bind_bench: %-9s not supported by the device\n", kModelNames[m]);
      continue;
    }
    CHECK(r.wrong == 0);
    std::printf("gfx_bind_bench: %-9s %u draws x %u frames: %.1f ns a draw; %u wrong pixels of %u\n", kModelNames[m], draws, frames - 1, r.ns,
                r.wrong, kSize * kSize);
  }
  if (device.bindless()) std::printf("gfx_bind_bench: heap slot write: %.1f ns\n", bench.SlotWriteNs(std::max(draws, 1000u)));
  bench.Destroy();
  std::printf("gfx_bind_bench: %d failures\n", g_failures);
  return g_failures ? 1 : 0;
}
