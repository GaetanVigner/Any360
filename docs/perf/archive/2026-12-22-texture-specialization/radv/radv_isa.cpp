// Compiles a vertex + fragment SPIR-V pair into a graphics pipeline on whatever Vulkan device comes first
// (RADV_FORCE_FAMILY=<chip> gives RADV's null device for that chip) and prints the fragment executable's
// statistics and internal representations (ISA). Descriptor set layouts are built from the modules' decorations.
#include <dlfcn.h>
#include <vulkan/vulkan.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

static PFN_vkGetInstanceProcAddr gipa;
#define IFN(name) auto name = (PFN_##name)gipa(instance, #name)

static std::vector<uint32_t> ReadSpv(const char* path) {
  std::vector<uint32_t> words;
  FILE* f = std::fopen(path, "rb");
  if (!f) { std::fprintf(stderr, "cannot open %s\n", path); std::exit(1); }
  std::fseek(f, 0, SEEK_END);
  long size = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  words.resize(size / 4);
  if (std::fread(words.data(), 4, words.size(), f) != words.size()) std::exit(1);
  std::fclose(f);
  return words;
}

struct Binding { VkDescriptorType type; uint32_t count; };

// set -> binding -> descriptor
static void Reflect(const std::vector<uint32_t>& w, std::map<uint32_t, std::map<uint32_t, Binding>>& sets,
                    uint32_t& push_bytes, uint32_t& outputs) {
  std::map<uint32_t, uint32_t> set_of, binding_of, location_of;
  std::set<uint32_t> block, buffer_block;
  std::map<uint32_t, std::vector<uint32_t>> types;  // id -> instruction
  std::map<uint32_t, uint32_t> constants;
  std::vector<std::pair<uint32_t, uint32_t>> variables;  // (pointer type, id), storage class in types
  std::map<uint32_t, uint32_t> var_storage, var_type;
  for (size_t i = 5; i < w.size();) {
    uint32_t op = w[i] & 0xFFFF, n = w[i] >> 16;
    const uint32_t* a = &w[i + 1];
    switch (op) {
      case 71:  // OpDecorate
        if (a[1] == 34) set_of[a[0]] = a[2];
        if (a[1] == 33) binding_of[a[0]] = a[2];
        if (a[1] == 30) location_of[a[0]] = a[2];
        if (a[1] == 2) block.insert(a[0]);
        if (a[1] == 3) buffer_block.insert(a[0]);
        break;
      case 43: constants[a[1]] = a[2]; break;  // OpConstant
      case 59: var_type[a[1]] = a[0]; var_storage[a[1]] = a[2]; break;  // OpVariable
      default:
        if (op >= 19 && op <= 39) types[a[0]] = std::vector<uint32_t>(a, a + n - 1);
    }
    i += n;
  }
  auto pointee = [&](uint32_t ptr) { return types[ptr][2]; };  // OpTypePointer: id, storage, type
  for (auto& [id, storage] : var_storage) {
    uint32_t t = pointee(var_type[id]);
    if (storage == 9) { push_bytes = 256; continue; }  // PushConstant
    if (storage == 3 && location_of.count(id)) outputs = std::max(outputs, location_of[id] + 1);  // Output
    if (!set_of.count(id)) continue;
    uint32_t count = 1;
    uint32_t op = 0;
    for (;;) {
      auto& ti = types[t];
      // types map lost opcode; recover from instruction lengths is not possible, so detect by shape below
      (void)ti;
      break;
    }
    // Find the opcode of t by scanning again.
    auto opcode_of = [&](uint32_t id2) -> uint32_t {
      for (size_t i = 5; i < w.size();) {
        uint32_t o = w[i] & 0xFFFF, n = w[i] >> 16;
        if (o >= 19 && o <= 39 && w[i + 1] == id2) return o;
        i += n;
      }
      return 0;
    };
    op = opcode_of(t);
    if (op == 28 || op == 29) {  // OpTypeArray / RuntimeArray
      if (op == 28) count = constants[types[t][2]];
      t = types[t][1];
      op = opcode_of(t);
    }
    VkDescriptorType dt = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    if (op == 25) dt = types[t][6] == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                     : types[t][2] == 5 ? VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    else if (op == 26) dt = VK_DESCRIPTOR_TYPE_SAMPLER;
    else if (op == 27) dt = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    else if (storage == 12 || buffer_block.count(t)) dt = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    sets[set_of[id]][binding_of[id]] = {dt, count};
  }
}

int main(int argc, char** argv) {
  if (argc < 3) { std::fprintf(stderr, "radv_isa VS.spv FS.spv [spec id=value ...]\n"); return 1; }
  void* lib = dlopen("libvulkan.so.1", RTLD_NOW);
  gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
  VkInstance instance = VK_NULL_HANDLE;
  IFN(vkCreateInstance);
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ici.pApplicationInfo = &app;
  if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) { std::fprintf(stderr, "no instance\n"); return 1; }
  IFN(vkEnumeratePhysicalDevices); IFN(vkGetPhysicalDeviceProperties); IFN(vkCreateDevice);
  IFN(vkGetDeviceProcAddr);
  uint32_t n = 0;
  vkEnumeratePhysicalDevices(instance, &n, nullptr);
  std::vector<VkPhysicalDevice> pds(n);
  vkEnumeratePhysicalDevices(instance, &n, pds.data());
  if (!n) { std::fprintf(stderr, "no device\n"); return 1; }
  VkPhysicalDeviceProperties props;
  vkGetPhysicalDeviceProperties(pds[0], &props);
  std::printf("device: %s\n", props.deviceName);
  float prio = 1;
  VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  qci.queueCount = 1; qci.pQueuePriorities = &prio;
  const char* exts[] = {"VK_KHR_pipeline_executable_properties"};
  VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR pe{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
  pe.pipelineExecutableInfo = VK_TRUE;
  VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  v13.dynamicRendering = VK_TRUE; v13.pNext = &pe;
  VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  v12.pNext = &v13; v12.shaderFloat16 = VK_FALSE;
  VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  f2.pNext = &v12;
  f2.features.fragmentStoresAndAtomics = VK_TRUE; f2.features.vertexPipelineStoresAndAtomics = VK_TRUE;
  f2.features.shaderClipDistance = VK_TRUE; f2.features.shaderCullDistance = VK_TRUE;
  f2.features.sampleRateShading = VK_TRUE; f2.features.imageCubeArray = VK_TRUE;
  VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  dci.pNext = &f2; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
  dci.enabledExtensionCount = 1; dci.ppEnabledExtensionNames = exts;
  VkDevice device;
  if (VkResult r = vkCreateDevice(pds[0], &dci, nullptr, &device); r != VK_SUCCESS) { std::fprintf(stderr, "no device %d\n", r); return 1; }
#define DFN(name) auto name = (PFN_##name)vkGetDeviceProcAddr(device, #name)
  DFN(vkCreateShaderModule); DFN(vkCreateDescriptorSetLayout); DFN(vkCreatePipelineLayout);
  DFN(vkCreateGraphicsPipelines); DFN(vkGetPipelineExecutablePropertiesKHR);
  DFN(vkGetPipelineExecutableStatisticsKHR); DFN(vkGetPipelineExecutableInternalRepresentationsKHR);

  std::vector<uint32_t> spv[2] = {ReadSpv(argv[1]), ReadSpv(argv[2])};
  std::map<uint32_t, std::map<uint32_t, Binding>> sets;
  uint32_t push_bytes = 0, outputs = 0, vs_outputs = 0;
  Reflect(spv[0], sets, push_bytes, vs_outputs);
  Reflect(spv[1], sets, push_bytes, outputs);
  if (!outputs) outputs = 1;
  uint32_t max_set = sets.empty() ? 0 : sets.rbegin()->first + 1;
  std::vector<VkDescriptorSetLayout> layouts(max_set);
  for (uint32_t s = 0; s < max_set; ++s) {
    std::vector<VkDescriptorSetLayoutBinding> b;
    for (auto& [i, d] : sets[s]) b.push_back({i, d.type, d.count, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr});
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = uint32_t(b.size()); lci.pBindings = b.data();
    vkCreateDescriptorSetLayout(device, &lci, nullptr, &layouts[s]);
  }
  VkPushConstantRange pcr{VK_SHADER_STAGE_ALL_GRAPHICS, 0, 128};
  VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  plci.setLayoutCount = max_set; plci.pSetLayouts = layouts.data();
  plci.pushConstantRangeCount = push_bytes ? 1 : 0; plci.pPushConstantRanges = &pcr;
  VkPipelineLayout layout;
  vkCreatePipelineLayout(device, &plci, nullptr, &layout);

  std::vector<VkSpecializationMapEntry> entries;
  std::vector<uint32_t> values;
  for (int i = 3; i < argc; ++i) {
    uint32_t id, v;
    if (std::sscanf(argv[i], "%u=%i", &id, (int*)&v) == 2) {
      entries.push_back({id, uint32_t(values.size() * 4), 4});
      values.push_back(v);
    }
  }
  VkSpecializationInfo spec{uint32_t(entries.size()), entries.data(), values.size() * 4, values.data()};

  VkShaderModule modules[2];
  VkPipelineShaderStageCreateInfo stages[2];
  for (int s = 0; s < 2; ++s) {
    VkShaderModuleCreateInfo mci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mci.codeSize = spv[s].size() * 4; mci.pCode = spv[s].data();
    vkCreateShaderModule(device, &mci, nullptr, &modules[s]);
    stages[s] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stages[s].stage = s ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
    stages[s].module = modules[s]; stages[s].pName = "main";
    stages[s].pSpecializationInfo = entries.empty() ? nullptr : &spec;
  }
  VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vp.viewportCount = 1; vp.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.lineWidth = 1;
  VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  std::vector<VkPipelineColorBlendAttachmentState> blend(outputs);
  std::vector<VkFormat> formats(outputs, VK_FORMAT_R16G16B16A16_SFLOAT);
  for (auto& b : blend) b = {}, b.colorWriteMask = 0xF;
  VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  cb.attachmentCount = outputs; cb.pAttachments = blend.data();
  VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;
  VkPipelineDepthStencilStateCreateInfo dss{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  ri.colorAttachmentCount = outputs; ri.pColorAttachmentFormats = formats.data();
  ri.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;
  VkGraphicsPipelineCreateInfo gci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  gci.pNext = &ri;
  gci.flags = VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR | VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR;
  gci.stageCount = 2; gci.pStages = stages; gci.pVertexInputState = &vi; gci.pInputAssemblyState = &ia;
  gci.pViewportState = &vp; gci.pRasterizationState = &rs; gci.pMultisampleState = &ms; gci.pColorBlendState = &cb;
  gci.pDynamicState = &ds; gci.pDepthStencilState = &dss; gci.layout = layout;
  VkPipeline pipeline;
  if (VkResult r = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gci, nullptr, &pipeline); r != VK_SUCCESS) {
    std::fprintf(stderr, "pipeline failed %d\n", r);
    return 1;
  }
  VkPipelineInfoKHR pi{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
  pi.pipeline = pipeline;
  uint32_t count = 0;
  vkGetPipelineExecutablePropertiesKHR(device, &pi, &count, nullptr);
  std::vector<VkPipelineExecutablePropertiesKHR> ex(count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
  vkGetPipelineExecutablePropertiesKHR(device, &pi, &count, ex.data());
  for (uint32_t i = 0; i < count; ++i) {
    if (!(ex[i].stages & VK_SHADER_STAGE_FRAGMENT_BIT)) continue;
    VkPipelineExecutableInfoKHR ei{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR};
    ei.pipeline = pipeline; ei.executableIndex = i;
    uint32_t sc = 0;
    vkGetPipelineExecutableStatisticsKHR(device, &ei, &sc, nullptr);
    std::vector<VkPipelineExecutableStatisticKHR> st(sc, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
    vkGetPipelineExecutableStatisticsKHR(device, &ei, &sc, st.data());
    std::printf("== %s stats:", ex[i].name);
    for (auto& s : st) std::printf(" %s=%llu;", s.name, (unsigned long long)s.value.u64);
    std::printf("\n");
    uint32_t rc = 0;
    vkGetPipelineExecutableInternalRepresentationsKHR(device, &ei, &rc, nullptr);
    std::vector<VkPipelineExecutableInternalRepresentationKHR> ir(rc, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR});
    vkGetPipelineExecutableInternalRepresentationsKHR(device, &ei, &rc, ir.data());
    std::vector<std::vector<char>> data(rc);
    for (uint32_t r = 0; r < rc; ++r) data[r].resize(ir[r].dataSize + 1), ir[r].pData = data[r].data();
    vkGetPipelineExecutableInternalRepresentationsKHR(device, &ei, &rc, ir.data());
    for (uint32_t r = 0; r < rc; ++r) {
      if (argc > 3 && std::strcmp(argv[argc - 1], "--all") != 0 && std::strstr(ir[r].name, "NIR")) continue;
      std::printf("== %s: %s\n%s\n", ir[r].name, ir[r].description, data[r].data());
    }
  }
  return 0;
}
