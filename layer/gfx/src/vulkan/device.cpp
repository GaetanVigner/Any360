#include "any360/gfx/vulkan/device.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>

#include "any360/sys/exit_trace.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace any360::gfx::vk {

namespace {

void* OpenLoader() {
#if defined(_WIN32)
  return reinterpret_cast<void*>(LoadLibraryA("vulkan-1.dll"));
#elif defined(__APPLE__)
  for (const char* name : {"libvulkan.1.dylib", "libMoltenVK.dylib"}) {
    if (void* lib = dlopen(name, RTLD_NOW | RTLD_LOCAL)) return lib;
  }
  return nullptr;
#else
  for (const char* name : {"libvulkan.so.1", "libvulkan.so"}) {
    if (void* lib = dlopen(name, RTLD_NOW | RTLD_LOCAL)) return lib;
  }
  return nullptr;
#endif
}

void CloseLoader(void* library) {
  if (!library) return;
#if defined(_WIN32)
  FreeLibrary(reinterpret_cast<HMODULE>(library));
#else
  dlclose(library);
#endif
}

PFN_vkGetInstanceProcAddr LoaderEntry(void* library) {
#if defined(_WIN32)
  return reinterpret_cast<PFN_vkGetInstanceProcAddr>(
      reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(library), "vkGetInstanceProcAddr")));
#else
  return reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
#endif
}

}  // namespace

Device::~Device() { Destroy(); }

bool Device::Create(const DeviceOptions& options) {
  Destroy();
  library_ = OpenLoader();
  if (!library_) {
    error_ = "no Vulkan loader";
    return false;
  }
  const PFN_vkGetInstanceProcAddr get = LoaderEntry(library_);
  if (!get) {
    error_ = "the Vulkan loader has no vkGetInstanceProcAddr";
    return false;
  }
  auto load_global = [&](const char* name) { return get(VK_NULL_HANDLE, name); };
  fn_.vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(load_global("vkCreateInstance"));
  fn_.vkEnumerateInstanceLayerProperties =
      reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(load_global("vkEnumerateInstanceLayerProperties"));
  fn_.vkEnumerateInstanceVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(load_global("vkEnumerateInstanceVersion"));
  uint32_t version = VK_API_VERSION_1_0;
  if (fn_.vkEnumerateInstanceVersion) fn_.vkEnumerateInstanceVersion(&version);
  if (version < VK_API_VERSION_1_3) {
    error_ = "the Vulkan loader is older than 1.3";
    return false;
  }

  std::vector<const char*> layers;
  if (options.validation && fn_.vkEnumerateInstanceLayerProperties) {
    uint32_t count = 0;
    fn_.vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> available(count);
    fn_.vkEnumerateInstanceLayerProperties(&count, available.data());
    for (const VkLayerProperties& layer : available) {
      if (std::strcmp(layer.layerName, "VK_LAYER_KHRONOS_validation") == 0) layers.push_back("VK_LAYER_KHRONOS_validation");
    }
  }
  std::vector<const char*> extensions = options.instance_extensions;
  // Object names for validation messages (Device::Name): with the validation layer, asked for here or through the
  // loader's VK_INSTANCE_LAYERS, or with ANY360_GPU_NAMES=1.
  bool names = options.validation;
  if (const char* env = std::getenv("ANY360_GPU_NAMES"); env && *env == '1') names = true;
  if (const char* env = std::getenv("VK_INSTANCE_LAYERS"); env && std::strstr(env, "validation")) names = true;
  const char* bindings_env = std::getenv("ANY360_GPU_CHECKPOINTS");
  const bool bindings_wanted = bindings_env && *bindings_env == '1';
  if (bindings_wanted) names = true;
  if (names) {
    names = false;
    if (auto enumerate = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
            load_global("vkEnumerateInstanceExtensionProperties"))) {
      uint32_t count = 0;
      enumerate(nullptr, &count, nullptr);
      std::vector<VkExtensionProperties> available(count);
      enumerate(nullptr, &count, available.data());
      for (const VkExtensionProperties& e : available) {
        if (std::strcmp(e.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0) names = true;
      }
    }
    if (names) extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
  }
  VkInstanceCreateFlags instance_flags = 0;
#if defined(__APPLE__)
  // MoltenVK is a portability implementation: listed only when asked for.
  extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
  instance_flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#endif
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "any360";
  app.pEngineName = "any360::gfx";
  app.apiVersion = VK_API_VERSION_1_3;
  VkInstanceCreateInfo instance_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  instance_info.flags = instance_flags;
  instance_info.pApplicationInfo = &app;
  instance_info.enabledLayerCount = uint32_t(layers.size());
  instance_info.ppEnabledLayerNames = layers.data();
  instance_info.enabledExtensionCount = uint32_t(extensions.size());
  instance_info.ppEnabledExtensionNames = extensions.data();
  if (fn_.vkCreateInstance(&instance_info, nullptr, &instance_) != VK_SUCCESS) {
    error_ = "vkCreateInstance failed";
    return false;
  }
#define ANY360_VK_FN(name)                                                       \
  if (!fn_.name) fn_.name = reinterpret_cast<PFN_##name>(get(instance_, #name));
#include "any360/gfx/vulkan/functions.inc"
#undef ANY360_VK_FN
  if (options.make_surface) {
    surface_ = options.make_surface(instance_);
    if (!surface_) {
      error_ = "the platform layer made no surface";
      return false;
    }
  }

  // The physical device: Vulkan 1.3 with a graphics queue (that presents to the surface, when there is one); the
  // preferred name, else a discrete GPU, else the first.
  uint32_t count = 0;
  fn_.vkEnumeratePhysicalDevices(instance_, &count, nullptr);
  std::vector<VkPhysicalDevice> devices(count);
  fn_.vkEnumeratePhysicalDevices(instance_, &count, devices.data());
  int best_score = -1;
  for (VkPhysicalDevice candidate : devices) {
    VkPhysicalDeviceProperties props;
    fn_.vkGetPhysicalDeviceProperties(candidate, &props);
    if (props.apiVersion < VK_API_VERSION_1_3) continue;
    uint32_t family_count = 0;
    fn_.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, nullptr);
    std::vector<VkQueueFamilyProperties> families(family_count);
    fn_.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, families.data());
    uint32_t family = UINT32_MAX;
    for (uint32_t i = 0; i < family_count; ++i) {
      VkBool32 presents = VK_TRUE;
      if (surface_) fn_.vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface_, &presents);
      if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && presents) {
        family = i;
        break;
      }
    }
    if (family == UINT32_MAX) continue;
    VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13};
    fn_.vkGetPhysicalDeviceFeatures2(candidate, &features);
    if (!v13.dynamicRendering || !v13.synchronization2) continue;
    int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
    if (!options.prefer.empty() && std::strstr(props.deviceName, options.prefer.c_str())) score = 3;
    if (score > best_score) {
      best_score = score;
      physical_ = candidate;
      queue_family_ = family;
      properties_ = props;
    }
  }
  if (!physical_) {
    error_ = "no Vulkan 1.3 device with dynamic rendering, synchronization2 and a graphics queue";
    return false;
  }
  fn_.vkGetPhysicalDeviceMemoryProperties(physical_, &memory_);

  const float priority = 1.0f;
  VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  queue_info.queueFamilyIndex = queue_family_;
  queue_info.queueCount = 1;
  queue_info.pQueuePriorities = &priority;
  VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  v13.dynamicRendering = VK_TRUE;
  v13.synchronization2 = VK_TRUE;
  // What the translated shaders use where the device has it (every desktop driver and RADV do).
  VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  fn_.vkGetPhysicalDeviceFeatures2(physical_, &supported);
  // Uniform blocks laid out as the translated shaders declare them (std430-like offsets), where the device has it.
  VkPhysicalDeviceVulkan13Features v13_supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  VkPhysicalDeviceVulkan12Features v12_supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v13_supported};
  {
    VkPhysicalDeviceFeatures2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12_supported};
    fn_.vkGetPhysicalDeviceFeatures2(physical_, &query);
  }
  VkPhysicalDeviceVulkan11Features v11_supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
  {
    VkPhysicalDeviceFeatures2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v11_supported};
    fn_.vkGetPhysicalDeviceFeatures2(physical_, &query);
  }
  // Multiview (every Vulkan 1.1 device has it): a 2x MSAA target drawn one layer a sample, a view each.
  VkPhysicalDeviceVulkan11Features v11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &v13};
  v11.multiview = VK_TRUE;
  v11.multiviewTessellationShader = supported.features.tessellationShader && v11_supported.multiviewTessellationShader;
  multiview_tessellation_ = v11.multiviewTessellationShader;
  VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v11};
  v12.uniformBufferStandardLayout = v12_supported.uniformBufferStandardLayout;
  v12.scalarBlockLayout = v12_supported.scalarBlockLayout;  // the system constants' vec3 + float members
  v13.shaderDemoteToHelperInvocation = v13_supported.shaderDemoteToHelperInvocation;
  if (options.binding_models && v12_supported.runtimeDescriptorArray && v12_supported.descriptorBindingPartiallyBound &&
      v12_supported.descriptorBindingSampledImageUpdateAfterBind && v12_supported.descriptorBindingUpdateUnusedWhilePending) {
    VkPhysicalDeviceVulkan12Properties v12_props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
    VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &v12_props};
    fn_.vkGetPhysicalDeviceProperties2(physical_, &props2);
    v12.runtimeDescriptorArray = VK_TRUE;
    v12.descriptorBindingPartiallyBound = VK_TRUE;
    v12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    v12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
    bindless_images_ = std::min(v12_props.maxDescriptorSetUpdateAfterBindSampledImages,
                                v12_props.maxPerStageDescriptorUpdateAfterBindSampledImages);
    bindless_samplers_ = std::min(v12_props.maxDescriptorSetUpdateAfterBindSamplers,
                                  v12_props.maxPerStageDescriptorUpdateAfterBindSamplers);
    if (!bindless_samplers_) bindless_images_ = 0;
  }
  v12.bufferDeviceAddress = options.binding_models && v12_supported.bufferDeviceAddress;
  buffer_device_address_ = v12.bufferDeviceAddress;
  VkPhysicalDeviceDescriptorBufferFeaturesEXT descriptor_buffer{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_FEATURES_EXT};
  VkPhysicalDeviceFeatures2 enabled{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12};
  enabled.features.shaderClipDistance = supported.features.shaderClipDistance;
  enabled.features.shaderCullDistance = supported.features.shaderCullDistance;
  enabled.features.fragmentStoresAndAtomics = supported.features.fragmentStoresAndAtomics;
  enabled.features.vertexPipelineStoresAndAtomics = supported.features.vertexPipelineStoresAndAtomics;
  enabled.features.samplerAnisotropy = supported.features.samplerAnisotropy;
  enabled.features.occlusionQueryPrecise = supported.features.occlusionQueryPrecise;
  enabled.features.fillModeNonSolid = supported.features.fillModeNonSolid;  // wireframe (line polygon mode)
  fill_mode_non_solid_ = supported.features.fillModeNonSolid;
  enabled.features.tessellationShader = supported.features.tessellationShader;
  tessellation_ = supported.features.tessellationShader;
  occlusion_query_precise_ = supported.features.occlusionQueryPrecise;
  enabled.features.shaderStorageImageExtendedFormats = supported.features.shaderStorageImageExtendedFormats;
  storage_image_extended_formats_ = supported.features.shaderStorageImageExtendedFormats;
  enabled.features.fullDrawIndexUint32 = supported.features.fullDrawIndexUint32;
  full_draw_index_uint32_ = supported.features.fullDrawIndexUint32;
  enabled.features.independentBlend = supported.features.independentBlend;
  enabled.features.depthClamp = supported.features.depthClamp;
  depth_clamp_ = supported.features.depthClamp;
  enabled.features.imageCubeArray = supported.features.imageCubeArray;
  enabled.features.shaderStorageImageWriteWithoutFormat = supported.features.shaderStorageImageWriteWithoutFormat;
  storage_write_without_format_ = supported.features.shaderStorageImageWriteWithoutFormat;
  enabled.features.sampleRateShading = supported.features.sampleRateShading;
  // Diagnostics: ANY360_GPU_ROBUST=1 makes out-of-bounds buffer accesses defined (a lost device that this cures was
  // a shader reading or writing past a buffer).
  if (const char* robust = std::getenv("ANY360_GPU_ROBUST"); robust && *robust == '1') {
    enabled.features.robustBufferAccess = supported.features.robustBufferAccess;
  }
  // A lost device's fault (address, vendor data) when the driver reports it (VK_EXT_device_fault).
  VkPhysicalDeviceFaultFeaturesEXT fault{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
  VkPhysicalDevicePipelineExecutablePropertiesFeaturesKHR executables{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_EXECUTABLE_PROPERTIES_FEATURES_KHR};
  const char* stats_env = std::getenv("ANY360_PIPELINE_STATS");
  bool pipeline_stats = false;
  VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &enabled};
  device_info.queueCreateInfoCount = 1;
  device_info.pQueueCreateInfos = &queue_info;
  std::vector<const char*> device_extensions;
  if (surface_) device_extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
  // Diagnostics: ANY360_GPU_CHECKPOINTS=1 marks every draw for the GPU, so a lost device says which it stopped in.
  const char* checkpoints_env = std::getenv("ANY360_GPU_CHECKPOINTS");
  bool checkpoints = false, buffer_marker = false, coherent_memory = false;
  VkPhysicalDeviceCoherentMemoryFeaturesAMD coherent{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COHERENT_MEMORY_FEATURES_AMD};
  // Importing host memory: the renderer then reads guest memory in place instead of copying it.
  {
    uint32_t count = 0;
    fn_.vkEnumerateDeviceExtensionProperties(physical_, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> available(count);
    fn_.vkEnumerateDeviceExtensionProperties(physical_, nullptr, &count, available.data());
    for (const VkExtensionProperties& e : available) {
      if (std::strcmp(e.extensionName, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME) == 0) {
        device_extensions.push_back(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
        VkPhysicalDeviceExternalMemoryHostPropertiesEXT host{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &host};
        fn_.vkGetPhysicalDeviceProperties2(physical_, &props2);
        host_pointer_alignment_ = host.minImportedHostPointerAlignment;
      }
      if (checkpoints_env && *checkpoints_env == '1' &&
          std::strcmp(e.extensionName, VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME) == 0) {
        device_extensions.push_back(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
        checkpoints = true;
      }
      if (checkpoints_env && *checkpoints_env == '1' &&
          std::strcmp(e.extensionName, VK_AMD_BUFFER_MARKER_EXTENSION_NAME) == 0) {
        buffer_marker = true;
      }
      if (checkpoints_env && *checkpoints_env == '1' &&
          std::strcmp(e.extensionName, VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME) == 0) {
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &coherent};
        fn_.vkGetPhysicalDeviceFeatures2(physical_, &features);
        coherent_memory = coherent.deviceCoherentMemory;
      }
      if (stats_env && *stats_env &&
          std::strcmp(e.extensionName, VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME) == 0) {
        device_extensions.push_back(VK_KHR_PIPELINE_EXECUTABLE_PROPERTIES_EXTENSION_NAME);
        executables.pipelineExecutableInfo = VK_TRUE;
        executables.pNext = enabled.pNext;
        enabled.pNext = &executables;
        pipeline_stats = true;
      }
      if (stats_env && *stats_env && std::getenv("ANY360_PIPELINE_ISA") &&
          std::strcmp(e.extensionName, VK_AMD_SHADER_INFO_EXTENSION_NAME) == 0) {
        device_extensions.push_back(VK_AMD_SHADER_INFO_EXTENSION_NAME);
      }
      // ANY360_NO_DEPTH_UNRESTRICTED=1 leaves it off (the clamp path, as on a device without it).
      if (std::strcmp(e.extensionName, VK_EXT_DEPTH_RANGE_UNRESTRICTED_EXTENSION_NAME) == 0 &&
          !(std::getenv("ANY360_NO_DEPTH_UNRESTRICTED") && *std::getenv("ANY360_NO_DEPTH_UNRESTRICTED") == '1')) {
        device_extensions.push_back(VK_EXT_DEPTH_RANGE_UNRESTRICTED_EXTENSION_NAME);
        depth_unrestricted_ = true;
      }
      // ANY360_NO_STENCIL_EXPORT=1 leaves it off (the copies of a device without it, NVIDIA's).
      if (std::strcmp(e.extensionName, VK_EXT_SHADER_STENCIL_EXPORT_EXTENSION_NAME) == 0 &&
          !(std::getenv("ANY360_NO_STENCIL_EXPORT") && *std::getenv("ANY360_NO_STENCIL_EXPORT") == '1')) {
        device_extensions.push_back(VK_EXT_SHADER_STENCIL_EXPORT_EXTENSION_NAME);
        stencil_export_ = true;
      }
      if (options.binding_models && std::strcmp(e.extensionName, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME) == 0) {
        device_extensions.push_back(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
        push_descriptor_ = true;
      }
      if (options.binding_models && buffer_device_address_ &&
          std::strcmp(e.extensionName, VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME) == 0) {
        VkPhysicalDeviceDescriptorBufferFeaturesEXT has{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_FEATURES_EXT};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &has};
        fn_.vkGetPhysicalDeviceFeatures2(physical_, &features);
        if (has.descriptorBuffer) {
          device_extensions.push_back(VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME);
          descriptor_buffer.descriptorBuffer = VK_TRUE;
          descriptor_buffer.pNext = enabled.pNext;
          enabled.pNext = &descriptor_buffer;
          descriptor_buffer_ = true;
        }
      }
      if (std::strcmp(e.extensionName, VK_EXT_DEVICE_FAULT_EXTENSION_NAME) == 0) {
        VkPhysicalDeviceFaultFeaturesEXT has{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &has};
        fn_.vkGetPhysicalDeviceFeatures2(physical_, &features);
        if (has.deviceFault) {
          device_extensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
          fault.deviceFault = VK_TRUE;
          fault.deviceFaultVendorBinary = VK_FALSE;
          fault.pNext = enabled.pNext;
          enabled.pNext = &fault;
          device_fault_ = true;
        }
      }
    }
  }
  bool address_binding = false;
  VkPhysicalDeviceAddressBindingReportFeaturesEXT binding_report{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ADDRESS_BINDING_REPORT_FEATURES_EXT};
  if (bindings_wanted && names) {
    uint32_t count = 0;
    fn_.vkEnumerateDeviceExtensionProperties(physical_, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> available(count);
    fn_.vkEnumerateDeviceExtensionProperties(physical_, nullptr, &count, available.data());
    for (const VkExtensionProperties& e : available) {
      if (std::strcmp(e.extensionName, VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME) != 0) continue;
      VkPhysicalDeviceAddressBindingReportFeaturesEXT has{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ADDRESS_BINDING_REPORT_FEATURES_EXT};
      VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &has};
      fn_.vkGetPhysicalDeviceFeatures2(physical_, &features);
      address_binding = has.reportAddressBinding;
    }
  }
  if (address_binding) {
    auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(get(instance_, "vkCreateDebugUtilsMessengerEXT"));
    destroy_messenger_ = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(get(instance_, "vkDestroyDebugUtilsMessengerEXT"));
    binding_log_ = std::make_unique<BindingLog>();
    binding_log_->ring.resize(65536);
    VkDebugUtilsMessengerCreateInfoEXT messenger{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    messenger.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT;
    messenger.pfnUserCallback = &Device::OnAddressBinding;
    messenger.pUserData = binding_log_.get();
    if (!create || create(instance_, &messenger, nullptr, &binding_messenger_) != VK_SUCCESS) {
      binding_log_.reset();
      address_binding = false;
    } else {
      device_extensions.push_back(VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME);
      binding_report.reportAddressBinding = VK_TRUE;
      record_buffer_addresses_ = v12_supported.bufferDeviceAddress;
      v12.bufferDeviceAddress = v12.bufferDeviceAddress || record_buffer_addresses_;
      binding_report.pNext = enabled.pNext;
      enabled.pNext = &binding_report;
    }
  }
  buffer_marker = buffer_marker && !checkpoints;
  coherent_memory = coherent_memory && buffer_marker;
  if (buffer_marker) device_extensions.push_back(VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
  if (coherent_memory) {
    device_extensions.push_back(VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME);
    coherent.deviceCoherentMemory = VK_TRUE;
    coherent.pNext = enabled.pNext;
    enabled.pNext = &coherent;
  }
  device_info.enabledExtensionCount = uint32_t(device_extensions.size());
  device_info.ppEnabledExtensionNames = device_extensions.data();
  if (fn_.vkCreateDevice(physical_, &device_info, nullptr, &device_) != VK_SUCCESS) {
    error_ = "vkCreateDevice failed";
    return false;
  }
  // Device functions straight from the driver, past the loader's trampolines.
#define ANY360_VK_FN(name)                                                                              \
  if (PFN_vkVoidFunction direct = fn_.vkGetDeviceProcAddr(device_, #name)) {                            \
    fn_.name = reinterpret_cast<PFN_##name>(direct);                                                    \
  }
#include "any360/gfx/vulkan/functions.inc"
#undef ANY360_VK_FN
  fn_.vkGetDeviceQueue(device_, queue_family_, 0, &queue_);
  if (pipeline_stats) {
    get_executables_ = reinterpret_cast<PFN_vkGetPipelineExecutablePropertiesKHR>(
        fn_.vkGetDeviceProcAddr(device_, "vkGetPipelineExecutablePropertiesKHR"));
    get_executable_statistics_ = reinterpret_cast<PFN_vkGetPipelineExecutableStatisticsKHR>(
        fn_.vkGetDeviceProcAddr(device_, "vkGetPipelineExecutableStatisticsKHR"));
    get_executable_representations_ = reinterpret_cast<PFN_vkGetPipelineExecutableInternalRepresentationsKHR>(
        fn_.vkGetDeviceProcAddr(device_, "vkGetPipelineExecutableInternalRepresentationsKHR"));
    if (!get_executable_statistics_) get_executables_ = nullptr;
    get_shader_info_amd_ = reinterpret_cast<PFN_vkGetShaderInfoAMD>(fn_.vkGetDeviceProcAddr(device_, "vkGetShaderInfoAMD"));
  }
  if (names) set_name_ = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(get(instance_, "vkSetDebugUtilsObjectNameEXT"));
  if (device_fault_) {
    get_fault_ = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(fn_.vkGetDeviceProcAddr(device_, "vkGetDeviceFaultInfoEXT"));
  }
  if (checkpoints) {
    set_checkpoint_ = reinterpret_cast<PFN_vkCmdSetCheckpointNV>(fn_.vkGetDeviceProcAddr(device_, "vkCmdSetCheckpointNV"));
    get_checkpoints_ =
        reinterpret_cast<PFN_vkGetQueueCheckpointDataNV>(fn_.vkGetDeviceProcAddr(device_, "vkGetQueueCheckpointDataNV"));
    if (!set_checkpoint_ || !get_checkpoints_) set_checkpoint_ = nullptr, get_checkpoints_ = nullptr;
  }
  if (buffer_marker) CreateMarkers(coherent_memory);
  return true;
}

void Device::CreateMarkers(bool coherent_memory) {
  auto write = reinterpret_cast<PFN_vkCmdWriteBufferMarkerAMD>(fn_.vkGetDeviceProcAddr(device_, "vkCmdWriteBufferMarkerAMD"));
  if (!write) return;
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = 8;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  if (fn_.vkCreateBuffer(device_, &info, nullptr, &marker_buffer_) != VK_SUCCESS) return;
  VkMemoryRequirements req;
  fn_.vkGetBufferMemoryRequirements(device_, marker_buffer_, &req);
  const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = coherent_memory ? MemoryType(req.memoryTypeBits, host | VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD |
                                                                              VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD)
                                          : UINT32_MAX;
  if (alloc.memoryTypeIndex == UINT32_MAX) alloc.memoryTypeIndex = MemoryType(req.memoryTypeBits, host);
  void* mapped = nullptr;
  if (alloc.memoryTypeIndex == UINT32_MAX || fn_.vkAllocateMemory(device_, &alloc, nullptr, &marker_memory_) != VK_SUCCESS ||
      fn_.vkBindBufferMemory(device_, marker_buffer_, marker_memory_, 0) != VK_SUCCESS ||
      fn_.vkMapMemory(device_, marker_memory_, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
    return;
  }
  std::memset(mapped, 0, 8);
  markers_ = static_cast<const volatile uint32_t*>(mapped);
  write_marker_ = write;
}

std::vector<std::pair<VkPipelineStageFlags, uint64_t>> Device::QueueCheckpoints() const {
  std::vector<std::pair<VkPipelineStageFlags, uint64_t>> passed;
  if (markers_) {
    for (const auto [stage, slot] : {std::pair{VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0}, std::pair{VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 1}}) {
      const uint32_t packed = markers_[slot];
      if (packed) passed.push_back({VkPipelineStageFlags(stage), uint64_t(packed >> 24) << 32 | (packed & 0xFFFFFF)});
    }
    return passed;
  }
  if (!get_checkpoints_) return passed;
  uint32_t count = 0;
  get_checkpoints_(queue_, &count, nullptr);
  std::vector<VkCheckpointDataNV> data(count, VkCheckpointDataNV{VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV});
  get_checkpoints_(queue_, &count, data.data());
  for (uint32_t i = 0; i < count; ++i) passed.push_back({data[i].stage, uint64_t(uintptr_t(data[i].pCheckpointMarker))});
  return passed;
}

std::string Device::DescribeFault() const {
  if (!get_fault_) return "no fault information (VK_EXT_device_fault unavailable)";
  VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
  if (get_fault_(device_, &counts, nullptr) != VK_SUCCESS) return "no fault information";
  std::vector<VkDeviceFaultAddressInfoEXT> addresses(counts.addressInfoCount);
  std::vector<VkDeviceFaultVendorInfoEXT> vendor(counts.vendorInfoCount);
  counts.vendorBinarySize = 0;
  VkDeviceFaultInfoEXT info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
  info.pAddressInfos = addresses.data();
  info.pVendorInfos = vendor.data();
  if (get_fault_(device_, &counts, &info) != VK_SUCCESS) return "no fault information";
  std::string text = std::string("fault: ") + info.description;
  static const char* const kTypes[] = {"none", "read invalid", "write invalid", "execute invalid",
                                       "instruction pointer unknown", "instruction pointer invalid",
                                       "instruction pointer fault"};
  for (const VkDeviceFaultAddressInfoEXT& a : addresses) {
    char line[128];
    std::snprintf(line, sizeof(line), "; %s at 0x%llX (+-0x%llX)", a.addressType < 7 ? kTypes[a.addressType] : "?",
                  (unsigned long long)a.reportedAddress, (unsigned long long)a.addressPrecision);
    text += line;
    for (const AddressBinding& b : BindingsAt(a.reportedAddress, a.addressPrecision, 4)) text += " [" + DescribeBinding(b) + "]";
    if (binding_log_ && BindingsAt(a.reportedAddress, a.addressPrecision, 1).empty()) {
      text += " [no binding recorded there]";
      AddressBinding below, above;
      NearestBindings(a.reportedAddress, below, above);
      if (below.size) {
        std::snprintf(line, sizeof(line), " [0x%llX past the end of: ", (unsigned long long)(a.reportedAddress - below.base - below.size));
        text += line + DescribeBinding(below) + "]";
      }
      if (above.size) {
        std::snprintf(line, sizeof(line), " [0x%llX before: ", (unsigned long long)(above.base - a.reportedAddress));
        text += line + DescribeBinding(above) + "]";
      }
    }
  }
  if (const char* dump = std::getenv("ANY360_GPU_BINDINGS_DUMP"); dump && *dump && DumpBindings(dump)) {
    text += std::string("; bindings in ") + dump;
  }
  for (const VkDeviceFaultVendorInfoEXT& v : vendor) {
    char line[320];
    std::snprintf(line, sizeof(line), "; %s (code 0x%llX, data 0x%llX)", v.description,
                  (unsigned long long)v.vendorFaultCode, (unsigned long long)v.vendorFaultData);
    text += line;
  }
  return text;
}

namespace {
thread_local char t_binding_label[80];
}  // namespace

VKAPI_ATTR VkBool32 VKAPI_CALL Device::OnAddressBinding(VkDebugUtilsMessageSeverityFlagBitsEXT,
                                                         VkDebugUtilsMessageTypeFlagsEXT type,
                                                         const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
  if (!(type & VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT) || !data || !user) return VK_FALSE;
  const VkDeviceAddressBindingCallbackDataEXT* binding = nullptr;
  for (auto* next = static_cast<const VkBaseInStructure*>(data->pNext); next; next = next->pNext) {
    if (next->sType == VK_STRUCTURE_TYPE_DEVICE_ADDRESS_BINDING_CALLBACK_DATA_EXT) {
      binding = reinterpret_cast<const VkDeviceAddressBindingCallbackDataEXT*>(next);
    }
  }
  if (!binding) return VK_FALSE;
  AddressBinding b;
  b.base = binding->baseAddress, b.size = binding->size, b.flags = binding->flags;
  b.bound = binding->bindingType == VK_DEVICE_ADDRESS_BINDING_TYPE_BIND_EXT;
  if (data->objectCount && data->pObjects) b.type = data->pObjects[0].objectType, b.handle = data->pObjects[0].objectHandle;
  Log(*static_cast<BindingLog*>(user), b);
  return VK_FALSE;
}

void Device::Log(BindingLog& log, AddressBinding b) {
  std::memcpy(b.label, t_binding_label, sizeof(b.label));
  std::lock_guard lock(log.mutex);
  b.serial = log.next;
  if (b.bound) {
    log.live[{b.base, b.handle}] = b;
  } else if (auto it = log.live.find({b.base, b.handle}); it != log.live.end()) {
    if (!b.label[0]) std::memcpy(b.label, it->second.label, sizeof(b.label));
    log.live.erase(it);
  } else if (!b.label[0]) {
    const uint64_t kept = std::min<uint64_t>({log.next, log.ring.size(), 4096});
    for (uint64_t i = 0; i < kept; ++i) {
      const AddressBinding& e = log.ring[(log.next - 1 - i) % log.ring.size()];
      if (e.handle != b.handle || e.base != b.base) continue;
      std::memcpy(b.label, e.label, sizeof(b.label));
      break;
    }
  }
  log.ring[log.next++ % log.ring.size()] = b;
}

void Device::RecordBuffer(VkBuffer buffer, VkDeviceSize size) const {
  if (!record_buffer_addresses_ || !buffer) return;
  VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
  info.buffer = buffer;
  AddressBinding b;
  b.base = fn_.vkGetBufferDeviceAddress(device_, &info), b.size = size, b.handle = uint64_t(buffer);
  b.type = VK_OBJECT_TYPE_BUFFER, b.bound = true;
  {
    std::lock_guard lock(binding_log_->mutex);
    binding_log_->recorded[b.handle] = b.base;
  }
  Log(*binding_log_, b);
}

void Device::ForgetBuffer(VkBuffer buffer) const {
  if (!record_buffer_addresses_ || !buffer) return;
  AddressBinding b;
  b.handle = uint64_t(buffer), b.type = VK_OBJECT_TYPE_BUFFER;
  {
    std::lock_guard lock(binding_log_->mutex);
    const auto it = binding_log_->recorded.find(b.handle);
    if (it == binding_log_->recorded.end()) return;
    b.base = it->second;
    binding_log_->recorded.erase(it);
    if (const auto live = binding_log_->live.find({b.base, b.handle}); live != binding_log_->live.end()) b.size = live->second.size;
  }
  Log(*binding_log_, b);
}

Device::BindingLabel::BindingLabel(const Device& d, const char* format, ...) {
  if (!d.address_bindings()) return;
  va_list args;
  va_start(args, format);
  std::vsnprintf(t_binding_label, sizeof(t_binding_label), format, args);
  va_end(args);
  set_ = true;
}

Device::BindingLabel::~BindingLabel() {
  if (set_) t_binding_label[0] = 0;
}

void Device::NearestBindings(uint64_t address, AddressBinding& below, AddressBinding& above) const {
  below = above = {};
  if (!binding_log_) return;
  std::lock_guard lock(binding_log_->mutex);
  const auto& live = binding_log_->live;
  const auto it = live.upper_bound({address, UINT64_MAX});
  if (it != live.end()) above = it->second;
  for (auto back = it; back != live.begin();) {
    const AddressBinding& b = (--back)->second;
    if (b.base + b.size <= address && (!below.size || b.base + b.size > below.base + below.size)) below = b;
    if (b.base + (uint64_t(1) << 32) < address) break;
  }
}

uint64_t Device::binding_events() const {
  if (!binding_log_) return 0;
  std::lock_guard lock(binding_log_->mutex);
  return binding_log_->next;
}

std::vector<Device::AddressBinding> Device::BindingsSince(uint64_t first) const {
  std::vector<AddressBinding> found;
  if (!binding_log_) return found;
  std::lock_guard lock(binding_log_->mutex);
  const std::vector<AddressBinding>& ring = binding_log_->ring;
  const uint64_t next = binding_log_->next;
  for (uint64_t i = std::max(first, next > ring.size() ? next - ring.size() : 0); i < next; ++i) found.push_back(ring[i % ring.size()]);
  return found;
}

std::vector<Device::AddressBinding> Device::BindingsAt(uint64_t address, uint64_t precision, size_t count) const {
  std::vector<AddressBinding> found;
  if (!binding_log_) return found;
  const uint64_t low = address > precision ? address - precision : 0, high = address + precision;
  std::lock_guard lock(binding_log_->mutex);
  const auto& live = binding_log_->live;
  for (auto it = live.upper_bound({high, UINT64_MAX}); it != live.begin() && found.size() < count;) {
    const AddressBinding& b = (--it)->second;
    if (low < b.base + b.size) found.push_back(b);
    if (b.base + (uint64_t(1) << 32) < low) break;
  }
  const std::vector<AddressBinding>& ring = binding_log_->ring;
  const uint64_t next = binding_log_->next, kept = std::min<uint64_t>(next, ring.size());
  for (uint64_t i = 0; i < kept && found.size() < count; ++i) {
    const AddressBinding& b = ring[(next - 1 - i) % ring.size()];
    if (b.bound || b.base > high || b.base + b.size <= low) continue;
    found.push_back(b);
  }
  return found;
}

bool Device::DumpBindings(const char* path) const {
  if (!binding_log_ || !path) return false;
  std::vector<AddressBinding> live;
  {
    std::lock_guard lock(binding_log_->mutex);
    live.reserve(binding_log_->live.size());
    for (const auto& entry : binding_log_->live) live.push_back(entry.second);
  }
  FILE* file = std::fopen(path, "w");
  if (!file) return false;
  for (const AddressBinding& b : live) {
    std::fprintf(file, "0x%llX-0x%llX %s\n", (unsigned long long)b.base, (unsigned long long)(b.base + b.size),
                 DescribeBinding(b).c_str());
  }
  return std::fclose(file) == 0;
}

std::string Device::DescribeBinding(const AddressBinding& b) {
  const char* type = b.type == VK_OBJECT_TYPE_BUFFER         ? "buffer"
                     : b.type == VK_OBJECT_TYPE_IMAGE        ? "image"
                     : b.type == VK_OBJECT_TYPE_DEVICE_MEMORY ? "memory"
                                                              : "object";
  char text[256];
  std::snprintf(text, sizeof(text), "%s %s%s 0x%llX: 0x%llX bytes at 0x%llX (event %llu)%s%s", b.bound ? "still bound" : "unbound",
                b.flags & VK_DEVICE_ADDRESS_BINDING_INTERNAL_OBJECT_BIT_EXT ? "driver-internal " : "", type,
                (unsigned long long)b.handle, (unsigned long long)b.size, (unsigned long long)b.base,
                (unsigned long long)b.serial, b.label[0] ? ", made during " : "", b.label);
  return text;
}

void Device::Destroy() {
  if (device_) {
    {
      std::lock_guard queue_lock(queue_mutex_);
      fn_.vkDeviceWaitIdle(device_);
    }
    for (const std::unique_ptr<OneTime>& one : one_times_) {
      if (one->fence) fn_.vkDestroyFence(device_, one->fence, nullptr);
      if (one->pool) fn_.vkDestroyCommandPool(device_, one->pool, nullptr);
    }
    one_times_.clear();
    idle_one_times_.clear();
    if (marker_buffer_) fn_.vkDestroyBuffer(device_, marker_buffer_, nullptr);
    if (marker_memory_) fn_.vkFreeMemory(device_, marker_memory_, nullptr);
    marker_buffer_ = VK_NULL_HANDLE, marker_memory_ = VK_NULL_HANDLE, markers_ = nullptr, write_marker_ = nullptr;
    fn_.vkDestroyDevice(device_, nullptr);
  }
  if (binding_messenger_ && instance_ && destroy_messenger_) destroy_messenger_(instance_, binding_messenger_, nullptr);
  binding_messenger_ = VK_NULL_HANDLE;
  binding_log_.reset();
  if (surface_ && instance_) fn_.vkDestroySurfaceKHR(instance_, surface_, nullptr);
  surface_ = VK_NULL_HANDLE;
  if (instance_) fn_.vkDestroyInstance(instance_, nullptr);
  CloseLoader(library_);
  library_ = nullptr;
  fn_ = {};
  instance_ = VK_NULL_HANDLE;
  physical_ = VK_NULL_HANDLE;
  device_ = VK_NULL_HANDLE;
  queue_ = VK_NULL_HANDLE;
}

uint32_t Device::MemoryType(uint32_t type_bits, VkMemoryPropertyFlags flags) const {
  for (uint32_t i = 0; i < memory_.memoryTypeCount; ++i) {
    if ((type_bits & (1u << i)) && (memory_.memoryTypes[i].propertyFlags & flags) == flags) return i;
  }
  return UINT32_MAX;
}

Device::OneTime* Device::BeginOneTime() {
  OneTime* one = nullptr;
  {
    std::lock_guard lock(one_time_mutex_);
    if (!idle_one_times_.empty()) {
      one = idle_one_times_.back();
      idle_one_times_.pop_back();
    }
  }
  if (one) {
    fn_.vkResetCommandPool(device_, one->pool, 0);
  } else {
    auto made = std::make_unique<OneTime>();
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = queue_family_;
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    bool made_ok = fn_.vkCreateCommandPool(device_, &pool_info, nullptr, &made->pool) == VK_SUCCESS;
    if (made_ok) {
      VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
      info.commandPool = made->pool;
      info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
      info.commandBufferCount = 1;
      made_ok = fn_.vkAllocateCommandBuffers(device_, &info, &made->cb) == VK_SUCCESS &&
                fn_.vkCreateFence(device_, &fence_info, nullptr, &made->fence) == VK_SUCCESS;
    }
    if (!made_ok) {
      if (made->fence) fn_.vkDestroyFence(device_, made->fence, nullptr);
      if (made->pool) fn_.vkDestroyCommandPool(device_, made->pool, nullptr);
      return nullptr;
    }
    one = made.get();
    std::lock_guard lock(one_time_mutex_);
    one_times_.push_back(std::move(made));
  }
  VkCommandBuffer cb = one->cb;
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  fn_.vkBeginCommandBuffer(cb, &begin);
  // After everything submitted before it (a renderer's batches may still be running).
  VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &barrier;
  fn_.vkCmdPipelineBarrier2(cb, &dependency);
  return one;
}

bool Device::EndOneTime(OneTime* one) {
  fn_.vkEndCommandBuffer(one->cb);
  fn_.vkResetFences(device_, 1, &one->fence);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &one->cb;
  VkResult submitted;
  {
    std::lock_guard queue_lock(queue_mutex_);
    submitted = fn_.vkQueueSubmit(queue_, 1, &submit, one->fence);
  }
  NoteGpuFailure("vkQueueSubmit", submitted);
  const bool ok = submitted == VK_SUCCESS;
  // The fence of a vkQueueSubmit covers every command submitted before it too (and the barrier BeginOneTime records
  // orders them): once signalled, the queue has run everything up to this submit, as vkQueueWaitIdle did, without
  // holding the queue from other threads while it waits.
  if (const VkResult waited = ok ? fn_.vkWaitForFences(device_, 1, &one->fence, VK_TRUE, UINT64_MAX) : VK_SUCCESS;
      waited != VK_SUCCESS) {
    NoteGpuFailure("vkWaitForFences", waited);
    return false;  // the command buffer may still be pending (a lost device): not given back, freed with the device
  }
  std::lock_guard lock(one_time_mutex_);
  idle_one_times_.push_back(one);
  return ok;
}

namespace {
thread_local DestroyProbe* t_destroys = nullptr;

// One destroy or free call, or a wait for a lock around them: shown in the thread's probe while it runs and logged
// when it takes more than kSlowDestroy.
class Destroying {
 public:
  Destroying(const Device& d, DestroyCall call, uint64_t bytes)
      : d_(d), call_(PackDestroy(call, bytes)), start_(std::chrono::steady_clock::now()) {
    if (t_destroys) {
      t_destroys->since.store(std::chrono::duration_cast<std::chrono::nanoseconds>(start_.time_since_epoch()).count(),
                              std::memory_order_relaxed);
      t_destroys->call.store(call_, std::memory_order_release);
    }
    d_.DelayDestroyIfAsked(call);
  }
  ~Destroying() {
    const auto took = std::chrono::steady_clock::now() - start_;
    if (t_destroys) t_destroys->call.store(0, std::memory_order_release);
    if (took > kSlowDestroy) d_.NoteDestroy(call_, took);
  }
  Destroying(const Destroying&) = delete;
  Destroying& operator=(const Destroying&) = delete;

 private:
  const Device& d_;
  const uint64_t call_;
  const std::chrono::steady_clock::time_point start_;
};
}  // namespace

void WatchDestroys(DestroyProbe* probe) { t_destroys = probe; }

std::string DestroyText(uint64_t call) {
  static const char* const kNames[] = {"no destruction call",
                                       "the buffer binding log's lock",
                                       "vkDestroyBuffer",
                                       "vkDestroyImageView",
                                       "vkDestroyImage",
                                       "the allocation table's lock",
                                       "vkFreeMemory"};
  const uint32_t name = uint32_t(call >> 56);
  std::string text = name < std::size(kNames) ? kNames[name] : "?";
  if (const uint64_t bytes = call & ~(0xFFull << 56)) text += " (" + std::to_string(bytes >> 10) + " KB)";
  return text;
}

std::string SlowDestroyLine(uint64_t call, std::chrono::nanoseconds took) {
  if (took <= kSlowDestroy) return {};
  return "Any360: slow destruction: " + DestroyText(call) + " took " +
         std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(took).count()) + " ms";
}

void Device::SetSlowDestroyLog(std::function<void(const std::string&)> log) {
  std::lock_guard lock(slow_destroy_mutex_);
  slow_destroy_log_ = std::move(log);
}

void Device::NoteDestroy(uint64_t call, std::chrono::nanoseconds took) const {
  const std::string line = SlowDestroyLine(call, took);
  if (line.empty()) return;
  std::lock_guard lock(slow_destroy_mutex_);
  if (slow_destroy_log_) slow_destroy_log_(line);
}

void Device::DelayNextDestroyForTests(DestroyCall call, std::chrono::milliseconds delay) {
  destroy_delay_ = delay;
  delayed_call_.store(call, std::memory_order_release);
}

void Device::DelayDestroyIfAsked(DestroyCall call) const {
  if (delayed_call_.load(std::memory_order_acquire) != call) return;
  DestroyCall expected = call;
  if (delayed_call_.compare_exchange_strong(expected, DestroyCall::kNone)) std::this_thread::sleep_for(destroy_delay_);
}

namespace {
std::atomic<uint64_t> g_buffers{0}, g_images{0}, g_bytes{0};
std::mutex g_allocation_log_mutex;
std::function<void(const std::string&)> g_allocation_log;
std::atomic<bool> g_allocation_logging{false};

void Created(const char* what, uint64_t bytes, uint32_t width, uint32_t height, uint32_t format, uint32_t usage,
             const std::source_location& where) {
  g_bytes.fetch_add(bytes, std::memory_order_relaxed);
  if (!g_allocation_logging.load(std::memory_order_relaxed)) return;
  std::string file = where.file_name();
  file = file.substr(file.find_last_of("/\\") + 1);
  char text[200];
  std::snprintf(text, sizeof text, "Any360: created %s %ux%u format %u usage 0x%X, %llu KB, at %s:%u", what, width,
                height, format, usage, static_cast<unsigned long long>(bytes >> 10), file.c_str(), unsigned(where.line()));
  std::lock_guard lock(g_allocation_log_mutex);
  if (g_allocation_log) g_allocation_log(text);
}
}  // namespace

GpuObjectCounts CreatedGpuObjects() {
  return {g_buffers.load(std::memory_order_relaxed), g_images.load(std::memory_order_relaxed),
          g_bytes.load(std::memory_order_relaxed)};
}

namespace {
struct HeldMemory {
  const char* file;
  uint32_t line;
  bool host_visible;
  uint64_t bytes;
};
std::mutex g_held_mutex;
std::unordered_map<uint64_t, HeldMemory> g_held;
uint64_t g_held_bytes = 0, g_held_limit = 0, g_refused = 0;
std::string g_last_refused;

std::string PlaceName(const char* file, uint32_t line) {
  std::string name = file;
  return name.substr(name.find_last_of("/\\") + 1) + ":" + std::to_string(line);
}
}  // namespace

VkResult AllocateGpuMemory(const Device& d, const VkMemoryAllocateInfo& info, bool host_visible, VkDeviceMemory& out,
                           std::source_location where) {
  std::unique_lock lock(g_held_mutex);
  const bool over = g_held_limit && g_held_bytes + info.allocationSize > g_held_limit;
  lock.unlock();
  out = VK_NULL_HANDLE;
  const VkResult result = over ? VK_ERROR_OUT_OF_DEVICE_MEMORY : d.fn().vkAllocateMemory(d.device(), &info, nullptr, &out);
  lock.lock();
  if (result != VK_SUCCESS) {
    out = VK_NULL_HANDLE;
    ++g_refused;
    g_last_refused = PlaceName(where.file_name(), where.line()) + ", " + std::to_string(info.allocationSize >> 10) +
                     " KB, result " + std::to_string(int(result));
    return result;
  }
  g_held[uint64_t(out)] = {where.file_name(), where.line(), host_visible, info.allocationSize};
  g_held_bytes += info.allocationSize;
  return result;
}

void FreeGpuMemory(const Device& d, VkDeviceMemory memory) {
  if (!memory) return;
  uint64_t bytes = 0;
  {
    const Destroying waiting(d, DestroyCall::kHeldLock, 0);
    std::lock_guard lock(g_held_mutex);
    if (const auto it = g_held.find(uint64_t(memory)); it != g_held.end()) {
      bytes = it->second.bytes;
      g_held_bytes -= bytes;
      g_held.erase(it);
    }
  }
  const Destroying freeing(d, DestroyCall::kMemory, bytes);
  d.fn().vkFreeMemory(d.device(), memory, nullptr);
}

GpuMemoryHeld HeldGpuMemory() {
  GpuMemoryHeld held;
  std::map<std::tuple<std::string_view, uint32_t, bool>, std::pair<uint64_t, uint64_t>> places;
  {
    std::lock_guard lock(g_held_mutex);
    for (const auto& [memory, one] : g_held) {
      (one.host_visible ? held.host_bytes : held.video_bytes) += one.bytes;
      ++(one.host_visible ? held.host_count : held.video_count);
      auto& place = places[{one.file, one.line, one.host_visible}];
      place.first += one.bytes;
      ++place.second;
    }
    held.refused = g_refused;
    held.last_refused = g_last_refused;
  }
  for (const auto& [key, sum] : places) {
    const auto& [file, line, host_visible] = key;
    held.places.push_back({PlaceName(std::string(file).c_str(), line), host_visible, sum.first, sum.second});
  }
  std::sort(held.places.begin(), held.places.end(), [](const auto& a, const auto& b) { return a.bytes > b.bytes; });
  return held;
}

void SetGpuMemoryLimit(uint64_t bytes) {
  std::lock_guard lock(g_held_mutex);
  g_held_limit = bytes;
}

void SetAllocationLog(std::function<void(const std::string&)> log) {
  std::lock_guard lock(g_allocation_log_mutex);
  g_allocation_log = std::move(log);
  g_allocation_logging.store(bool(g_allocation_log), std::memory_order_relaxed);
}

bool CreateBuffer(const Device& d, VkDeviceSize size, VkBufferUsageFlags usage, bool host_visible, Buffer& out,
                  std::source_location where) {
  g_buffers.fetch_add(1, std::memory_order_relaxed);
  Created(host_visible ? "host-visible buffer" : "buffer", size, 0, 0, 0, usage, where);
  const Functions& f = d.fn();
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = size;
  info.usage = usage | (d.records_buffer_addresses() ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0);
  if (f.vkCreateBuffer(d.device(), &info, nullptr, &out.buffer) != VK_SUCCESS) return false;
  VkMemoryRequirements req;
  f.vkGetBufferMemoryRequirements(d.device(), out.buffer, &req);
  const VkMemoryPropertyFlags flags = host_visible ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                                   : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  VkMemoryAllocateFlagsInfo address{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
  address.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, d.records_buffer_addresses() ? &address : nullptr};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = UINT32_MAX;
  // Readbacks (the CPU reads what the GPU wrote) want cached memory: reading write-combined memory is orders of
  // magnitude slower (a 1280x720 resolve read back took ~100 ms).
  if (host_visible && usage == VK_BUFFER_USAGE_TRANSFER_DST_BIT) {
    alloc.memoryTypeIndex = d.MemoryType(req.memoryTypeBits, flags | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
  }
  if (alloc.memoryTypeIndex == UINT32_MAX) alloc.memoryTypeIndex = d.MemoryType(req.memoryTypeBits, flags);
  const std::string_view source = where.file_name();
  const Device::BindingLabel label(d, "buffer %llu B usage 0x%X at %s:%u", static_cast<unsigned long long>(size), usage,
                                   source.substr(source.find_last_of("/\\") + 1).data(), unsigned(where.line()));
  if (alloc.memoryTypeIndex == UINT32_MAX || AllocateGpuMemory(d, alloc, host_visible, out.memory, where) != VK_SUCCESS) {
    DestroyBuffer(d, out);
    return false;
  }
  f.vkBindBufferMemory(d.device(), out.buffer, out.memory, 0);
  d.RecordBuffer(out.buffer, size);
  if (d.naming()) {
    std::string file = where.file_name();
    char name[160];
    std::snprintf(name, sizeof name, "buffer %llu B usage 0x%X at %s:%u", static_cast<unsigned long long>(size), usage,
                  file.substr(file.find_last_of("/\\") + 1).c_str(), unsigned(where.line()));
    d.Name(VK_OBJECT_TYPE_BUFFER, uint64_t(out.buffer), name);
  }
  if (host_visible) f.vkMapMemory(d.device(), out.memory, 0, VK_WHOLE_SIZE, 0, &out.mapped);
  out.size = size;
  return true;
}

void DestroyBuffer(const Device& d, Buffer& b) {
  {
    const Destroying waiting(d, DestroyCall::kBindingLogLock, b.size);
    d.ForgetBuffer(b.buffer);
  }
  if (b.buffer) {
    const Destroying destroying(d, DestroyCall::kBuffer, b.size);
    d.fn().vkDestroyBuffer(d.device(), b.buffer, nullptr);
  }
  FreeGpuMemory(d, b.memory);
  b = {};
}

namespace {
bool CreateImageLayers(const Device& d, uint32_t width, uint32_t height, uint32_t layers, VkFormat format,
                       VkImageUsageFlags usage, VkImageAspectFlags aspect, Image& out, VkSampleCountFlagBits samples,
                       VkFormat alias, std::source_location where) {
  g_images.fetch_add(1, std::memory_order_relaxed);
  const Functions& f = d.fn();
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  const VkFormat formats[2] = {format, alias};
  VkImageFormatListCreateInfo format_list{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
  if (alias != VK_FORMAT_UNDEFINED) {
    // Listed, so that the driver can keep the image compressed.
    info.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    format_list.viewFormatCount = 2;
    format_list.pViewFormats = formats;
    info.pNext = &format_list;
  }
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {width, height, 1};
  info.mipLevels = 1;
  info.arrayLayers = layers;
  info.samples = samples;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = usage;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (f.vkCreateImage(d.device(), &info, nullptr, &out.image) != VK_SUCCESS) return false;
  VkMemoryRequirements req;
  f.vkGetImageMemoryRequirements(d.device(), out.image, &req);
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = req.size;
  alloc.memoryTypeIndex = d.MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  const std::string_view source = where.file_name();
  const Device::BindingLabel label(d, "image %ux%u format %u samples %u at %s:%u", width, height, unsigned(format), unsigned(samples),
                                   source.substr(source.find_last_of("/\\") + 1).data(), unsigned(where.line()));
  if (alloc.memoryTypeIndex == UINT32_MAX || AllocateGpuMemory(d, alloc, false, out.memory, where) != VK_SUCCESS) {
    DestroyImage(d, out);
    return false;
  }
  f.vkBindImageMemory(d.device(), out.image, out.memory, 0);
  Created("image", req.size, width, height, uint32_t(format), usage, where);
  if (d.naming()) {
    std::string file = where.file_name();
    char name[160];
    std::snprintf(name, sizeof name, "image %ux%u format %u samples %u usage 0x%X at %s:%u", width, height, unsigned(format),
                  unsigned(samples), usage, file.substr(file.find_last_of("/\\") + 1).c_str(), unsigned(where.line()));
    d.Name(VK_OBJECT_TYPE_IMAGE, uint64_t(out.image), name);
  }
  out.format = format;
  out.usage = usage;
  out.width = width;
  out.height = height;
  out.layers = layers;
  // A view only for an image that can have one (a transfer-only image, a resolve's staging, has none).
  constexpr VkImageUsageFlags kViewUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                                           VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                           VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
  if (!(usage & kViewUsage)) return true;
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.image = out.image;
  view.viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
  view.format = format;
  view.subresourceRange = {aspect, 0, 1, 0, layers};
  return f.vkCreateImageView(d.device(), &view, nullptr, &out.view) == VK_SUCCESS;
}
}  // namespace

bool CreateImage2D(const Device& d, uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage,
                   VkImageAspectFlags aspect, Image& out, VkSampleCountFlagBits samples, VkFormat alias,
                   std::source_location where) {
  return CreateImageLayers(d, width, height, 1, format, usage, aspect, out, samples, alias, where);
}

bool CreateImage2DArray(const Device& d, uint32_t width, uint32_t height, uint32_t layers, VkFormat format,
                        VkImageUsageFlags usage, VkImageAspectFlags aspect, Image& out, std::source_location where) {
  return CreateImageLayers(d, width, height, layers, format, usage, aspect, out, VK_SAMPLE_COUNT_1_BIT,
                           VK_FORMAT_UNDEFINED, where);
}

void DestroyImageView(const Device& d, VkImageView view, uint64_t bytes) {
  if (!view) return;
  const Destroying destroying(d, DestroyCall::kView, bytes);
  d.fn().vkDestroyImageView(d.device(), view, nullptr);
}

void DestroyImage(const Device& d, Image& i) {
  uint64_t bytes = 0;
  if (i.memory) {
    const Destroying waiting(d, DestroyCall::kHeldLock, 0);
    std::lock_guard lock(g_held_mutex);
    if (const auto it = g_held.find(uint64_t(i.memory)); it != g_held.end()) bytes = it->second.bytes;
  }
  DestroyImageView(d, i.view, bytes);
  if (i.image) {
    const Destroying destroying(d, DestroyCall::kImage, bytes);
    d.fn().vkDestroyImage(d.device(), i.image, nullptr);
  }
  FreeGpuMemory(d, i.memory);
  i = {};
}

bool NoteGpuFailure(const char* call, VkResult result) {
  if (result >= 0 || result == VK_ERROR_OUT_OF_DATE_KHR) return false;
  static std::mutex mutex;
  static std::set<std::pair<std::string, int>> noted;
  {
    std::lock_guard lock(mutex);
    if (!noted.emplace(call, int(result)).second) return false;
  }
  std::string what = std::string(call) + " returned ";
  switch (result) {
    case VK_ERROR_DEVICE_LOST: what += "VK_ERROR_DEVICE_LOST"; break;
    case VK_ERROR_SURFACE_LOST_KHR: what += "VK_ERROR_SURFACE_LOST_KHR"; break;
    case VK_ERROR_OUT_OF_HOST_MEMORY: what += "VK_ERROR_OUT_OF_HOST_MEMORY"; break;
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: what += "VK_ERROR_OUT_OF_DEVICE_MEMORY"; break;
    case VK_ERROR_INITIALIZATION_FAILED: what += "VK_ERROR_INITIALIZATION_FAILED"; break;
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: what += "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR"; break;
    case VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT: what += "VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT"; break;
    default: what += "VkResult " + std::to_string(int(result)); break;
  }
  any360::sys::NoteGpuFailure(what);
  return true;
}

}  // namespace any360::gfx::vk
