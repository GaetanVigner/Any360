// gpu_rates: the texture-tap and ALU throughput of a GPU, measured by full-screen passes.
//
//   gpu_rates [device substring] [width height]
//
// Draws a full-screen triangle into a width x height R8G8B8A8 target (default 2560x1440, the scale-2 frame) with
// fragment shaders that do N texture samples (bilinear or point, of a 1024x1024 RGBA8, RGBA16F or R32F texture,
// neighbouring pixels reading neighbouring texels: the cache-friendly pattern of post-processing taps) or N
// independent fused multiply-adds, and times each pass with time stamps (median of 15). Prints ns a pass, taps or
// FMAs a second, and per pixel the slope between two N (the fixed cost of the pass cancels out).
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { std::fprintf(stderr, "%s: %d (line %d)\n", #x, r_, __LINE__); std::exit(1); } } while (0)

static std::vector<uint32_t> ReadFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  if (!f) { std::fprintf(stderr, "missing %s\n", path.c_str()); std::exit(1); }
  size_t n = size_t(f.tellg());
  std::vector<uint32_t> w(n / 4);
  f.seekg(0);
  f.read(reinterpret_cast<char*>(w.data()), std::streamsize(n));
  return w;
}

int main(int argc, char** argv) {
  const char* want = argc > 1 ? argv[1] : "";
  uint32_t width = argc > 3 ? uint32_t(std::atoi(argv[2])) : 2560, height = argc > 3 ? uint32_t(std::atoi(argv[3])) : 1440;
  std::string dir = argv[0];
  dir = dir.substr(0, dir.find_last_of("/\\") + 1);

  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ici.pApplicationInfo = &app;
  VkInstance instance;
  CHECK(vkCreateInstance(&ici, nullptr, &instance));
  uint32_t n = 0;
  vkEnumeratePhysicalDevices(instance, &n, nullptr);
  std::vector<VkPhysicalDevice> pds(n);
  vkEnumeratePhysicalDevices(instance, &n, pds.data());
  VkPhysicalDevice pd = VK_NULL_HANDLE;
  VkPhysicalDeviceProperties props{};
  for (VkPhysicalDevice p : pds) {
    vkGetPhysicalDeviceProperties(p, &props);
    if (std::strstr(props.deviceName, want)) { pd = p; break; }
  }
  if (!pd) { std::fprintf(stderr, "no device matching '%s'\n", want); return 1; }
  std::printf("gpu_rates: %s, %ux%u\n", props.deviceName, width, height);
  const double tick_ns = props.limits.timestampPeriod;
  float prio = 1;
  VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  qci.queueFamilyIndex = 0, qci.queueCount = 1, qci.pQueuePriorities = &prio;
  VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  v13.dynamicRendering = VK_TRUE, v13.synchronization2 = VK_TRUE;
  VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  dci.pNext = &v13, dci.queueCreateInfoCount = 1, dci.pQueueCreateInfos = &qci;
  VkDevice device;
  CHECK(vkCreateDevice(pd, &dci, nullptr, &device));
  VkQueue queue;
  vkGetDeviceQueue(device, 0, 0, &queue);
  VkPhysicalDeviceMemoryProperties mem;
  vkGetPhysicalDeviceMemoryProperties(pd, &mem);
  auto memory_type = [&](uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < mem.memoryTypeCount; ++i) {
      if ((bits >> i & 1) && (mem.memoryTypes[i].propertyFlags & flags) == flags) return i;
    }
    std::exit(2);
  };
  auto make_image = [&](VkFormat format, uint32_t w, uint32_t h, VkImageUsageFlags usage, VkImage& image, VkImageView& view) {
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D, ii.format = format, ii.extent = {w, h, 1}, ii.mipLevels = 1, ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT, ii.tiling = VK_IMAGE_TILING_OPTIMAL, ii.usage = usage;
    CHECK(vkCreateImage(device, &ii, nullptr, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size, ai.memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkDeviceMemory m;
    CHECK(vkAllocateMemory(device, &ai, nullptr, &m));
    CHECK(vkBindImageMemory(device, image, m, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = image, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    CHECK(vkCreateImageView(device, &vi, nullptr, &view));
  };
  VkImage target;
  VkImageView target_view;
  make_image(VK_FORMAT_R8G8B8A8_UNORM, width, height, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, target, target_view);
  const VkFormat tex_formats[3] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32_SFLOAT};
  const char* tex_names[3] = {"RGBA8", "RGBA16F", "R32F"};
  VkImage tex[3];
  VkImageView tex_view[3];
  for (int i = 0; i < 3; ++i) {
    make_image(tex_formats[i], 1024, 1024, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, tex[i], tex_view[i]);
  }
  VkSampler samplers[2];
  for (int i = 0; i < 2; ++i) {
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = i ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.maxLod = 0;
    CHECK(vkCreateSampler(device, &si, nullptr, &samplers[i]));
  }
  VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  lci.bindingCount = 1, lci.pBindings = &b;
  VkDescriptorSetLayout set_layout;
  CHECK(vkCreateDescriptorSetLayout(device, &lci, nullptr, &set_layout));
  VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
  VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  plci.setLayoutCount = 1, plci.pSetLayouts = &set_layout, plci.pushConstantRangeCount = 1, plci.pPushConstantRanges = &pcr;
  VkPipelineLayout layout;
  CHECK(vkCreatePipelineLayout(device, &plci, nullptr, &layout));
  VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 6};
  VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  dpci.maxSets = 6, dpci.poolSizeCount = 1, dpci.pPoolSizes = &ps;
  VkDescriptorPool pool;
  CHECK(vkCreateDescriptorPool(device, &dpci, nullptr, &pool));
  VkDescriptorSet sets[6];
  for (int i = 0; i < 6; ++i) {
    VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dai.descriptorPool = pool, dai.descriptorSetCount = 1, dai.pSetLayouts = &set_layout;
    CHECK(vkAllocateDescriptorSets(device, &dai, &sets[i]));
    VkDescriptorImageInfo ii{samplers[i & 1], tex_view[i >> 1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = sets[i], w.descriptorCount = 1, w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w.pImageInfo = &ii;
    vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
  }
  auto module = [&](const std::string& name) {
    std::vector<uint32_t> code = ReadFile(dir + name);
    VkShaderModuleCreateInfo mci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mci.codeSize = code.size() * 4, mci.pCode = code.data();
    VkShaderModule m;
    CHECK(vkCreateShaderModule(device, &mci, nullptr, &m));
    return m;
  };
  VkShaderModule vs = module("fullscreen.vert.spv");
  auto pipeline = [&](VkShaderModule fs) {
    VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT, st[0].module = vs, st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, st[1].module = fs, st[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport viewport{0, 0, float(width), float(height), 0, 1};
    VkRect2D scissor{{0, 0}, {width, height}};
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1, vp.pViewports = &viewport, vp.scissorCount = 1, vp.pScissors = &scissor;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba{};
    ba.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1, cb.pAttachments = &ba;
    VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ri.colorAttachmentCount = 1, ri.pColorAttachmentFormats = &fmt;
    VkGraphicsPipelineCreateInfo gci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gci.pNext = &ri, gci.stageCount = 2, gci.pStages = st, gci.pVertexInputState = &vi, gci.pInputAssemblyState = &ia;
    gci.pViewportState = &vp, gci.pRasterizationState = &rs, gci.pMultisampleState = &ms, gci.pColorBlendState = &cb;
    gci.layout = layout;
    VkPipeline p;
    CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gci, nullptr, &p));
    return p;
  };
  VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  VkCommandPool cpool;
  CHECK(vkCreateCommandPool(device, &cpci, nullptr, &cpool));
  VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  cbai.commandPool = cpool, cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, cbai.commandBufferCount = 1;
  VkCommandBuffer cmd;
  CHECK(vkAllocateCommandBuffers(device, &cbai, &cmd));
  VkQueryPoolCreateInfo qpci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  qpci.queryType = VK_QUERY_TYPE_TIMESTAMP, qpci.queryCount = 64;
  VkQueryPool qpool;
  CHECK(vkCreateQueryPool(device, &qpci, nullptr, &qpool));
  auto barrier = [&](VkImage image, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    ib.srcStageMask = ib.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    ib.srcAccessMask = ib.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    ib.oldLayout = from, ib.newLayout = to, ib.image = image, ib.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1, di.pImageMemoryBarriers = &ib;
    vkCmdPipelineBarrier2(cmd, &di);
  };
  auto submit = [&] {
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1, si.pCommandBuffers = &cmd;
    CHECK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
  };
  // Textures cleared to a constant colour, ready to sample.
  VkCommandBufferBeginInfo cbbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  CHECK(vkBeginCommandBuffer(cmd, &cbbi));
  for (int i = 0; i < 3; ++i) {
    barrier(tex[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue c{{0.25f, 0.5f, 0.75f, 1.0f}};
    VkImageSubresourceRange r{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, tex[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &r);
    barrier(tex[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  barrier(target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  CHECK(vkEndCommandBuffer(cmd));
  submit();

  auto time_pass = [&](VkPipeline p, VkDescriptorSet set) {
    std::vector<double> ns;
    for (int rep = 0; rep < 15; ++rep) {
      CHECK(vkResetCommandBuffer(cmd, 0));
      CHECK(vkBeginCommandBuffer(cmd, &cbbi));
      vkCmdResetQueryPool(cmd, qpool, 0, 2);
      VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      ca.imageView = target_view, ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      ca.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      VkRenderingInfo rinfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
      rinfo.renderArea = {{0, 0}, {width, height}}, rinfo.layerCount = 1, rinfo.colorAttachmentCount = 1, rinfo.pColorAttachments = &ca;
      vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, qpool, 0);
      vkCmdBeginRendering(cmd, &rinfo);
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
      vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
      float pc[4] = {1.0f / 1024, 1.0f / 1024, 0.5f, 1.0001f};
      vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, pc);
      vkCmdDraw(cmd, 3, 1, 0, 0);
      vkCmdEndRendering(cmd);
      vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, qpool, 1);
      CHECK(vkEndCommandBuffer(cmd));
      submit();
      uint64_t t[2];
      CHECK(vkGetQueryPoolResults(device, qpool, 0, 2, sizeof(t), t, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
      ns.push_back(double(t[1] - t[0]) * tick_ns);
    }
    std::sort(ns.begin(), ns.end());
    return ns[ns.size() / 2];
  };
  const double pixels = double(width) * height;
  const int counts[2] = {8, 32};
  for (int f = 0; f < 3; ++f) {
    for (int filter = 0; filter < 2; ++filter) {
      double t[2];
      for (int c = 0; c < 2; ++c) {
        VkPipeline p = pipeline(module("taps" + std::to_string(counts[c]) + ".frag.spv"));
        t[c] = time_pass(p, sets[f * 2 + filter]);
        vkDestroyPipeline(device, p, nullptr);
      }
      const double slope_ns = (t[1] - t[0]) / (counts[1] - counts[0]) / pixels;  // a tap of a pixel
      std::printf("taps %-7s %-8s: %2d taps %8.3f ms, %2d taps %8.3f ms; %.3f ns a megatap -> %.2f Gtaps/s (%.2f taps a clock at 1 GHz)\n",
                  tex_names[f], filter ? "bilinear" : "point", counts[0], t[0] / 1e6, counts[1], t[1] / 1e6,
                  slope_ns * 1e6, 1.0 / slope_ns, 1.0 / slope_ns);
    }
  }
  {
    const int fma[2] = {64, 256};
    double t[2];
    for (int c = 0; c < 2; ++c) {
      VkPipeline p = pipeline(module("alu" + std::to_string(fma[c]) + ".frag.spv"));
      t[c] = time_pass(p, sets[0]);
      vkDestroyPipeline(device, p, nullptr);
    }
    const double slope_ns = (t[1] - t[0]) / (fma[1] - fma[0]) / pixels;
    std::printf("alu fma      : %3d fma %8.3f ms, %3d fma %8.3f ms; %.2f G fma/s (%.1f GFLOPS)\n", fma[0], t[0] / 1e6, fma[1],
                t[1] / 1e6, 1.0 / slope_ns, 2.0 / slope_ns);
  }
  {
    VkPipeline p = pipeline(module("taps0.frag.spv"));
    std::printf("empty pass   : %.3f ms (writes only)\n", time_pass(p, sets[0]) / 1e6);
    vkDestroyPipeline(device, p, nullptr);
  }
  vkDeviceWaitIdle(device);
  return 0;
}
