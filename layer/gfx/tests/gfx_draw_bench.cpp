// The renderer's draw path measured alone: frames of many draws through the command processor into
// VulkanRenderer::Draw, as a title's frame sends them (a constant or two, then a DMA-indexed draw), on the device the
// arguments name. Prints ns a draw in all and by Draw's sections, the allocations a draw, and checks every pixel of the
// last frame. As a test (no arguments but the device) it runs a short frame count; --frames and --draws make it a
// benchmark. Variants: flat (one colour constant a draw), textured (a texture fetch constant and a colour a draw, the
// texture changing each draw) and same (the same fetch constant written again each draw); then the mixed check and
// the floor (the Vulkan calls and constant bytes alone).
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "any360/gfx/command_processor.h"
#include "any360/gfx/diagnostics.h"
#include "any360/gfx/vulkan/renderer.h"
#include "any360/sys/alloc_meter.h"
#include "ucode_encode.h"

namespace {

using namespace any360::gfx;
using pm4::Type0;
using pm4::Type3;
namespace t = any360::gfx::test;
namespace uc = rex::graphics::ucode;

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kMemory = 0x200000, kRing = 0x10000, kRingDwords = 8192, kVertices = 0x40000, kIndices = 0x48000,
                   kTexture = 0x80000, kSize = 64;
uint8_t* const g_memory = [] {
  auto* p = static_cast<uint8_t*>(::operator new(kMemory, std::align_val_t(65536)));
  std::memset(p, 0, kMemory);
  return p;
}();

void SetBig(uint32_t address, uint32_t value) {
  value = std::byteswap(value);
  std::memcpy(g_memory + address, &value, 4);
}
uint32_t Bits(float f) { return std::bit_cast<uint32_t>(f); }
uint32_t Rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return a << 24 | b << 16 | g << 8 | r; }

struct Ring {
  CommandProcessor& cp;
  uint32_t write = 0, pending = 0;
  void Put(uint32_t dword) {
    SetBig(kRing + 4 * write, dword);
    write = (write + 1) % kRingDwords;
    ++pending;
  }
  void Put(std::initializer_list<uint32_t> dwords) {
    for (uint32_t d : dwords) Put(d);
  }
  void Reg(uint32_t index, uint32_t value) { Put({Type0(index, 1), value}); }
  void Shader(uint32_t type, const std::vector<uint32_t>& words) {
    Put({Type3(pm4::IM_LOAD_IMMEDIATE, 2 + uint32_t(words.size())), type, uint32_t(words.size())});
    for (uint32_t w : words) Put(w);
  }
  double run_ns = 0;  // in Execute (the command processor and the renderer's Draw on this thread)
  void Run() {
    const auto start = std::chrono::steady_clock::now();
    cp.WriteRegister(reg::CP_RB_WPTR, write);
    CHECK(cp.Execute());
    run_ns += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    pending = 0;
  }
  // Runs what is queued before the ring would wrap onto unread dwords.
  void Room(uint32_t dwords) {
    if (pending + dwords > kRingDwords / 2) Run();
  }
};

// Colour + depth at pitch 64, a D3D viewport over the target, full scissors, no depth test, no blending.
void Defaults(Ring& r) {
  r.Put({Type0(0x2000, 3), kSize, 0u << 16 | 0, 0u << 16 | 1024});
  r.Reg(0x2208, 4);
  r.Put({Type0(0x2100, 4), 0xFFFFFF, 0, 0, 0});
  r.Reg(0x2206, 0x3F | 1u << 10);
  r.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(kSize) / 2.0f), Bits(kSize / 2.0f), Bits(1), Bits(0)});
  r.Put({Type0(0x200E, 2), 0, kSize << 16 | kSize});
  r.Put({Type0(0x2080, 3), 0, 0, kSize << 16 | kSize});
  r.Reg(0x2200, 0);
  r.Reg(0x2201, 0x00010001);
  r.Put({Type0(0x2209, 3), 0x00010001, 0x00010001, 0x00010001});
  r.Reg(0x2104, 0xF);
  r.Reg(0x2205, 0);
}

struct Result {
  double ns_draw = 0, wall_ns_draw = 0, quiet_ns_draw = 0, setup = 0, targets = 0, constants = 0, record = 0;
  double allocs = 0, bytes = 0;
  uint32_t wrong = 0;
};

// The floor under Draw: what a draw whose state did not change still costs on the CPU. Per draw, the constant bytes
// that changed (16 for a colour, 24 for a texture's fetch constant) written into a mapped ring, the constants' set
// bound again with its new dynamic offsets (and the pixel stage's texture set for the textured draws), the index buffer
// and the indexed draw, recorded inside one render pass a frame as the renderer records them; no translation, no
// state checks. Minimal shaders that read no descriptor (the cost of a bind does not depend on what the shader reads).
constexpr uint32_t kFloorVs[] = {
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
constexpr uint32_t kFloorPs[] = {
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

struct FloorResult {
  double ns = 0;  // recording, a draw
  uint32_t wrong = 0;
};

FloorResult Floor(vk::Device& device, uint32_t frames, uint32_t draws, bool textured) {
  const vk::Functions& f = device.fn();
  const VkDevice d = device.device();
  FloorResult res;
  constexpr uint32_t kConstantBuffers = 5, kSets = 4, kFloorTextures = 4, kRingBytes = 4u << 20;
  const uint32_t align = std::max<uint32_t>(16, uint32_t(device.properties().limits.minUniformBufferOffsetAlignment));

  auto memory = [&](VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
    VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    info.allocationSize = req.size;
    info.memoryTypeIndex = device.MemoryType(req.memoryTypeBits, flags);
    VkDeviceMemory m = VK_NULL_HANDLE;
    CHECK(f.vkAllocateMemory(d, &info, nullptr, &m) == VK_SUCCESS);
    return m;
  };
  auto image = [&](VkImageUsageFlags usage, VkImage& img, VkDeviceMemory& mem, VkImageView& view) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R8G8B8A8_UNORM;
    info.extent = {kSize, kSize, 1};
    info.mipLevels = info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.usage = usage;
    CHECK(f.vkCreateImage(d, &info, nullptr, &img) == VK_SUCCESS);
    VkMemoryRequirements req;
    f.vkGetImageMemoryRequirements(d, img, &req);
    mem = memory(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    CHECK(f.vkBindImageMemory(d, img, mem, 0) == VK_SUCCESS);
    VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    v.image = img;
    v.viewType = VK_IMAGE_VIEW_TYPE_2D;
    v.format = info.format;
    v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    CHECK(f.vkCreateImageView(d, &v, nullptr, &view) == VK_SUCCESS);
  };

  // The target, the textures, and one host-visible buffer: vertices at 0, indices at 256, the constants' ring after.
  VkImage target, textures[kFloorTextures];
  VkDeviceMemory target_memory, texture_memory[kFloorTextures];
  VkImageView target_view, texture_views[kFloorTextures];
  image(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, target, target_memory, target_view);
  for (uint32_t k = 0; k < kFloorTextures; ++k) image(VK_IMAGE_USAGE_SAMPLED_BIT, textures[k], texture_memory[k], texture_views[k]);
  VkBuffer buffer;
  VkBufferCreateInfo binfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  binfo.size = 4096 + kRingBytes;
  binfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  CHECK(f.vkCreateBuffer(d, &binfo, nullptr, &buffer) == VK_SUCCESS);
  VkMemoryRequirements breq;
  f.vkGetBufferMemoryRequirements(d, buffer, &breq);
  VkDeviceMemory buffer_memory = memory(breq, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  CHECK(f.vkBindBufferMemory(d, buffer, buffer_memory, 0) == VK_SUCCESS);
  uint8_t* mapped = nullptr;
  CHECK(f.vkMapMemory(d, buffer_memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&mapped)) == VK_SUCCESS);
  const float quad[4][4] = {{-1, -1, 0.5f, 1}, {1, -1, 0.5f, 1}, {-1, 1, 0.5f, 1}, {1, 1, 0.5f, 1}};
  std::memcpy(mapped, quad, sizeof(quad));
  const uint16_t quad_indices[6] = {0, 1, 2, 1, 3, 2};
  std::memcpy(mapped + 256, quad_indices, sizeof(quad_indices));
  std::memset(mapped + 4096, 0, 64 * 1024);

  // The renderer's set shapes: shared memory (a storage buffer), five dynamic constant buffers, a texture set a stage.
  VkDescriptorSetLayout layouts[kSets];
  const VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  VkDescriptorSetLayoutBinding shared_binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr};
  VkDescriptorSetLayoutBinding constant_bindings[kConstantBuffers];
  for (uint32_t i = 0; i < kConstantBuffers; ++i) constant_bindings[i] = {i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, stages, nullptr};
  VkDescriptorSetLayoutBinding texture_bindings[2] = {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                      {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
  const VkDescriptorSetLayoutBinding* bindings[kSets] = {&shared_binding, constant_bindings, nullptr, texture_bindings};
  const uint32_t binding_counts[kSets] = {1, kConstantBuffers, 0, textured ? 2u : 0u};
  for (uint32_t s = 0; s < kSets; ++s) {
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = binding_counts[s];
    info.pBindings = bindings[s];
    CHECK(f.vkCreateDescriptorSetLayout(d, &info, nullptr, &layouts[s]) == VK_SUCCESS);
  }
  VkPipelineLayout pipeline_layout;
  VkPipelineLayoutCreateInfo plinfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  plinfo.setLayoutCount = kSets;
  plinfo.pSetLayouts = layouts;
  CHECK(f.vkCreatePipelineLayout(d, &plinfo, nullptr, &pipeline_layout) == VK_SUCCESS);
  VkDescriptorPool pool;
  const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kConstantBuffers},
                                        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kFloorTextures}, {VK_DESCRIPTOR_TYPE_SAMPLER, kFloorTextures}};
  VkDescriptorPoolCreateInfo pinfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pinfo.maxSets = 3 + kFloorTextures;
  pinfo.poolSizeCount = 4;
  pinfo.pPoolSizes = sizes;
  CHECK(f.vkCreateDescriptorPool(d, &pinfo, nullptr, &pool) == VK_SUCCESS);
  auto allocate = [&](VkDescriptorSetLayout layout) {
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = pool;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    CHECK(f.vkAllocateDescriptorSets(d, &info, &set) == VK_SUCCESS);
    return set;
  };
  const VkDescriptorSet shared_set = allocate(layouts[0]), constants_set = allocate(layouts[1]), empty_set = allocate(layouts[2]);
  VkDescriptorSet texture_sets[kFloorTextures] = {};
  VkSampler sampler = VK_NULL_HANDLE;
  VkSamplerCreateInfo sinfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  CHECK(f.vkCreateSampler(d, &sinfo, nullptr, &sampler) == VK_SUCCESS);
  {
    std::vector<VkWriteDescriptorSet> writes;
    VkDescriptorBufferInfo shared_info{buffer, 0, 4096};
    writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, shared_set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &shared_info, nullptr});
    VkDescriptorBufferInfo constant_infos[kConstantBuffers];
    for (uint32_t i = 0; i < kConstantBuffers; ++i) {
      constant_infos[i] = {buffer, 4096, 4096};
      writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, constants_set, i, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &constant_infos[i], nullptr});
    }
    VkDescriptorImageInfo image_infos[kFloorTextures], sampler_info{sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    for (uint32_t k = 0; k < kFloorTextures && textured; ++k) {
      texture_sets[k] = allocate(layouts[3]);
      image_infos[k] = {VK_NULL_HANDLE, texture_views[k], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, texture_sets[k], 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &image_infos[k], nullptr, nullptr});
      writes.push_back({VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, texture_sets[k], 1, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &sampler_info, nullptr, nullptr});
    }
    f.vkUpdateDescriptorSets(d, uint32_t(writes.size()), writes.data(), 0, nullptr);
  }

  // The pipeline: a position-only quad, white, dynamic viewport and scissor, rendering into the target's format.
  VkShaderModule modules[2];
  for (uint32_t i = 0; i < 2; ++i) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = i ? sizeof(kFloorPs) : sizeof(kFloorVs);
    info.pCode = i ? kFloorPs : kFloorVs;
    CHECK(f.vkCreateShaderModule(d, &info, nullptr, &modules[i]) == VK_SUCCESS);
  }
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
  VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  gp.pNext = &rendering_info;
  gp.stageCount = 2;
  gp.pStages = stage_infos;
  gp.pVertexInputState = &vertex_input;
  gp.pInputAssemblyState = &assembly;
  gp.pViewportState = &viewport_state;
  gp.pRasterizationState = &raster;
  gp.pMultisampleState = &multisample;
  gp.pColorBlendState = &blend;
  gp.pDynamicState = &dynamic;
  gp.layout = pipeline_layout;
  VkPipeline pipeline;
  CHECK(f.vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &gp, nullptr, &pipeline) == VK_SUCCESS);

  VkCommandPool command_pool;
  VkCommandPoolCreateInfo cinfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  cinfo.queueFamilyIndex = device.queue_family();
  CHECK(f.vkCreateCommandPool(d, &cinfo, nullptr, &command_pool) == VK_SUCCESS);
  VkCommandBuffer cb;
  VkCommandBufferAllocateInfo cbinfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  cbinfo.commandPool = command_pool;
  cbinfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cbinfo.commandBufferCount = 1;
  CHECK(f.vkAllocateCommandBuffers(d, &cbinfo, &cb) == VK_SUCCESS);
  auto barrier = [&](VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src, VkAccessFlags2 src_access,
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
  };
  auto submit = [&] {
    VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    s.commandBufferCount = 1;
    s.pCommandBuffers = &cb;
    std::lock_guard lock(device.queue_mutex());
    CHECK(f.vkQueueSubmit(device.queue(), 1, &s, VK_NULL_HANDLE) == VK_SUCCESS);
    CHECK(f.vkQueueWaitIdle(device.queue()) == VK_SUCCESS);
  };

  const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  double recording_ns = 0;
  for (uint32_t frame = 0; frame < frames; ++frame) {
    CHECK(f.vkResetCommandPool(d, command_pool, 0) == VK_SUCCESS);
    CHECK(f.vkBeginCommandBuffer(cb, &begin) == VK_SUCCESS);
    for (uint32_t k = 0; k < kFloorTextures && textured && frame == 0; ++k) {
      barrier(textures[k], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    barrier(target, frame ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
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
    f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0, 1, &shared_set, 0, nullptr);
    uint32_t at = 0, offsets[kConstantBuffers] = {};
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < draws; ++i) {
      const uint32_t bytes = textured ? 24 : 16, slot = textured ? 4 : 2;
      const uint32_t value[6] = {i, frame, i ^ frame, 1, 2, 3};
      std::memcpy(mapped + 4096 + at, value, bytes);
      offsets[slot] = at;
      at = (at + align) % (kRingBytes - 4096);
      const VkDescriptorSet sets[3] = {constants_set, empty_set, textured ? texture_sets[i % kFloorTextures] : empty_set};
      f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 1, 3, sets, kConstantBuffers, offsets);
      f.vkCmdBindIndexBuffer(cb, buffer, 256, VK_INDEX_TYPE_UINT16);
      f.vkCmdDrawIndexed(cb, 6, 1, 0, 0, 0);
    }
    if (frame) recording_ns += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    f.vkCmdEndRendering(cb);
    barrier(target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT);
    if (frame + 1 == frames) {
      VkBufferImageCopy copy{};
      copy.bufferOffset = 4096 + kRingBytes - kSize * kSize * 4;
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {kSize, kSize, 1};
      f.vkCmdCopyImageToBuffer(cb, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
    }
    CHECK(f.vkEndCommandBuffer(cb) == VK_SUCCESS);
    submit();
  }
  res.ns = recording_ns / double(frames - 1) / draws;
  const uint8_t* pixels = mapped + 4096 + kRingBytes - kSize * kSize * 4;
  for (uint32_t i = 0; i < kSize * kSize; ++i) {
    uint32_t p;
    std::memcpy(&p, pixels + 4 * i, 4);
    res.wrong += p != 0xFFFFFFFFu;
  }

  f.vkDestroyPipeline(d, pipeline, nullptr);
  for (VkShaderModule m : modules) f.vkDestroyShaderModule(d, m, nullptr);
  f.vkDestroyCommandPool(d, command_pool, nullptr);
  f.vkDestroyDescriptorPool(d, pool, nullptr);
  f.vkDestroySampler(d, sampler, nullptr);
  f.vkDestroyPipelineLayout(d, pipeline_layout, nullptr);
  for (VkDescriptorSetLayout l : layouts) f.vkDestroyDescriptorSetLayout(d, l, nullptr);
  f.vkUnmapMemory(d, buffer_memory);
  f.vkDestroyBuffer(d, buffer, nullptr);
  f.vkFreeMemory(d, buffer_memory, nullptr);
  for (uint32_t k = 0; k < kFloorTextures; ++k) {
    f.vkDestroyImageView(d, texture_views[k], nullptr);
    f.vkDestroyImage(d, textures[k], nullptr);
    f.vkFreeMemory(d, texture_memory[k], nullptr);
  }
  f.vkDestroyImageView(d, target_view, nullptr);
  f.vkDestroyImage(d, target, nullptr);
  f.vkFreeMemory(d, target_memory, nullptr);
  return res;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  uint32_t frames = 4, draws = 2000;
  vk::DeviceOptions options;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = uint32_t(std::max(2, std::atoi(argv[++i])));
    else if (!std::strcmp(argv[i], "--draws") && i + 1 < argc) draws = uint32_t(std::max(1, std::atoi(argv[++i])));
    else options.prefer = argv[i];
  }
  vk::Device device;
  if (!device.Create(options)) {
    std::printf("gfx_draw_bench: skipped (%s)\n", device.error().c_str());
    return 0;
  }
  vk::VulkanRenderer renderer(device, g_memory, kMemory);
  CHECK(renderer.Initialize());
  CommandProcessor cp(g_memory);
  cp.SetRenderer(&renderer);
  cp.InitializeRingBuffer({}, kRing, 12);
  Ring r{cp};

  // A full-target quad as a triangle list of 16-bit DMA indices (two triangles): position float4 + texcoord float2 for
  // the textured shaders, position only at kVertices + 0x200 for the flat ones.
  const float v[4][6] = {{-1, -1, 0.5f, 1, 0, 1}, {1, -1, 0.5f, 1, 1, 1}, {-1, 1, 0.5f, 1, 0, 0}, {1, 1, 0.5f, 1, 1, 0}};
  for (uint32_t i = 0; i < 4; ++i) {
    for (uint32_t c = 0; c < 6; ++c) SetBig(kVertices + 24 * i + 4 * c, Bits(v[i][c]));
    for (uint32_t c = 0; c < 4; ++c) SetBig(kVertices + 0x200 + 16 * i + 4 * c, Bits(v[i][c]));  // position only
  }
  const uint16_t indices[6] = {0, 1, 2, 1, 3, 2};
  for (uint32_t i = 0; i < 6; ++i) {
    const uint16_t big = uint16_t(indices[i] << 8 | indices[i] >> 8);
    std::memcpy(g_memory + kIndices + 2 * i, &big, 2);
  }
  // Textures: 64x64 k_8_8_8_8, one colour each (tiling moves nothing then), at kTexture + 0x4000 * k.
  constexpr uint32_t kTextures = 4;
  auto texel = [](uint32_t k) { return Rgba(40 * k + 20, 255 - 50 * k, 7 * k + 100, 255); };
  for (uint32_t k = 0; k < kTextures; ++k) {
    for (uint32_t i = 0; i < kSize * kSize; ++i) {
      const uint32_t c = texel(k);
      std::memcpy(g_memory + kTexture + 0x4000 * k + 4 * i, &c, 4);
    }
  }
  const vk::SurfaceKey color0{0, kSize, 0, 0};

  auto run = [&](const char* name, bool textured, bool quiet, bool same_texture = false) {
    g_diagnostics = !quiet;
    Result res;
    const float black[4] = {0, 0, 0, 1};
    CHECK(renderer.ClearColor(color0, black));
    Defaults(r);
    if (textured) {
      r.Shader(0, t::BuildTexturedVertexShader());
      r.Shader(1, t::BuildTexturedPixelShader(1));
    } else {
      r.Shader(0, t::BuildFetchPositionShader());
      r.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
    }
    if (textured) r.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kVertices | 3, 2u | 24u << 2});
    else r.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0x200) | 3, 2u | 16u << 2});
    r.Run();
    uint32_t last = 0;
    vk::RendererStats before{};
    any360::sys::AllocCounts alloc_before{};
    auto wall_start = std::chrono::steady_clock::now();
    for (uint32_t frame = 0; frame < frames; ++frame) {
      if (frame == 1) {  // the first frame warms the caches (shaders, pipelines, textures)
        renderer.WaitIdle();
        before = renderer.stats();
        alloc_before = any360::sys::ThreadAllocations();
        wall_start = std::chrono::steady_clock::now();
        r.run_ns = 0;
      }
      for (uint32_t d = 0; d < draws; ++d) {
        r.Room(16);
        if (textured) {
          const uint32_t k = same_texture ? 1 : d % kTextures;
          r.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 22, (kTexture + 0x4000 * k) | 6u,
                 (kSize - 1) | (kSize - 1) << 13, 0x688u << 1, 0, 1u << 9});
          last = texel(k);
        } else {
          const uint32_t red = (d * 37 + frame) & 0xFF, green = (d * 11) & 0xFF;
          r.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(red / 255.0f), Bits(green / 255.0f), Bits(128 / 255.0f), Bits(1)});
          last = Rgba(red, green, 128, 255);
        }
        r.Put({Type3(pm4::DRAW_INDX, 4), 0, 6u << 16 | 0u << 6 | 4u, kIndices, 1u << 30 | 6u});
      }
      r.Run();
      renderer.Flush();
    }
    const auto spent = any360::sys::ThreadAllocations() - alloc_before;
    renderer.WaitIdle();
    const double wall_ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - wall_start).count();
    const vk::RendererStats& a = renderer.stats();
    const double n = double(a.draws - before.draws);
    res.ns_draw = double(a.ns_draws - before.ns_draws) / n;
    res.wall_ns_draw = wall_ns / n;
    res.quiet_ns_draw = r.run_ns / double(frames - 1) / draws;
    res.setup = double(a.ns_draw_setup - before.ns_draw_setup) / n;
    res.targets = double(a.ns_draw_targets - before.ns_draw_targets) / n;
    res.constants = double(a.ns_draw_constants - before.ns_draw_constants) / n;
    res.record = double(a.ns_draw_record - before.ns_draw_record) / n;
    res.allocs = double(spent.count) / n, res.bytes = double(spent.bytes) / n;
    std::vector<uint8_t> bytes;
    CHECK(renderer.ReadBack(color0, kSize, kSize, bytes));
    CHECK(bytes.size() == kSize * kSize * 4);
    for (uint32_t i = 0; i + 4 <= bytes.size(); i += 4) {
      uint32_t p;
      std::memcpy(&p, bytes.data() + i, 4);
      if (p != last && !res.wrong) std::printf("gfx_draw_bench: %s: pixel %u is %08X, expected %08X\n", name, i / 4, p, last);
      res.wrong += p != last;
    }
    CHECK(res.wrong == 0);
    g_diagnostics = true;
    CHECK(quiet || (n == double(frames - 1) * draws && a.failed == 0));
    if (quiet) {
      std::printf("gfx_draw_bench: %-8s %u draws x %u frames, timers off: %.0f ns a draw in the command processor and Draw; "
                  "%.3f allocations (%.1f bytes) a draw; %u wrong pixels of %u\n",
                  name, draws, frames - 1, res.quiet_ns_draw, res.allocs, res.bytes, res.wrong, kSize * kSize);
      return res;
    }
    std::printf("gfx_draw_bench: %-8s %u draws x %u frames: Draw %.0f ns a draw (setup %.0f, targets %.0f, constants %.0f, "
                "record %.0f), %.0f ns a draw from the ring to the GPU's end; %.3f allocations (%.1f bytes) a draw; "
                "%u wrong pixels of %u\n",
                name, draws, frames - 1, res.ns_draw, res.setup, res.targets, res.constants, res.record, res.wall_ns_draw,
                res.allocs, res.bytes, res.wrong, kSize * kSize);
    if (a.failed) std::printf("gfx_draw_bench: %s: %s\n", name, renderer.last_error().c_str());
    return res;
  };
  run("flat", false, false);
  run("textured", true, false);
  run("same", true, false, true);
  run("flat", false, true);
  run("textured", true, true);
  run("same", true, true, true);
  // Fetch constants the next draw's shaders use and the last draw's do not: a textured draw, a flat draw that changes
  // the texture's fetch constant (which its shaders do not read), then a textured draw that must sample the new texture.
  {
    g_diagnostics = true;
    const auto tvs = t::BuildTexturedVertexShader(), tps = t::BuildTexturedPixelShader(1), fvs = t::BuildFetchPositionShader();
    const auto fps = t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false});
    auto texture = [&](uint32_t k) {
      r.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 22, (kTexture + 0x4000 * k) | 6u,
             (kSize - 1) | (kSize - 1) << 13, 0x688u << 1, 0, 1u << 9});
    };
    auto draw = [&] { r.Put({Type3(pm4::DRAW_INDX, 4), 0, 6u << 16 | 0u << 6 | 4u, kIndices, 1u << 30 | 6u}); };
    auto textured = [&] {
      r.Shader(0, tvs);
      r.Shader(1, tps);
      r.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kVertices | 3, 2u | 24u << 2});
    };
    auto flat = [&] {
      r.Shader(0, fvs);
      r.Shader(1, fps);
      r.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0x200) | 3, 2u | 16u << 2});
      r.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(0.25f), Bits(0.75f), Bits(0.5f), Bits(1)});
    };
    const uint32_t room = 2 * uint32_t(tvs.size() + tps.size() + fvs.size() + fps.size()) + 128;
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < 2 * kTextures; ++i) {
      const float black[4] = {0, 0, 0, 1};
      CHECK(renderer.ClearColor(color0, black));
      Defaults(r);
      const uint32_t first = i % kTextures, second = (i + 1 + i / kTextures) % kTextures;
      r.Room(room);
      textured();
      texture(first);
      draw();
      flat();
      texture(second);
      draw();
      textured();
      draw();
      r.Run();
      renderer.Flush();
      renderer.WaitIdle();
      std::vector<uint8_t> bytes;
      CHECK(renderer.ReadBack(color0, kSize, kSize, bytes));
      CHECK(bytes.size() == kSize * kSize * 4);
      for (uint32_t j = 0; j + 4 <= bytes.size(); j += 4) {
        uint32_t p;
        std::memcpy(&p, bytes.data() + j, 4);
        if (p != texel(second) && !wrong) {
          std::printf("gfx_draw_bench: mixed: pixel %u is %08X, expected %08X (texture %u after %u)\n", j / 4, p, texel(second),
                      second, first);
        }
        wrong += p != texel(second);
      }
    }
    CHECK(wrong == 0);
    std::printf("gfx_draw_bench: mixed    textured, flat, textured draws: %u wrong pixels of %u\n", wrong, 2 * kTextures * kSize * kSize);
  }
  for (const bool textured : {false, true}) {
    const FloorResult floor = Floor(device, frames, draws, textured);
    CHECK(floor.wrong == 0);
    std::printf("gfx_draw_bench: %-8s %u draws x %u frames, floor (the Vulkan calls and constant bytes of an unchanged draw): "
                "%.0f ns a draw; %u wrong pixels of %u\n",
                textured ? "textured" : "flat", draws, frames - 1, floor.ns, floor.wrong, kSize * kSize);
  }
  std::printf("gfx_draw_bench: %d failures\n", g_failures);
  return g_failures ? 1 : 0;
}
