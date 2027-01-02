// The Vulkan device of any360::gfx: the loader opened at run time (vulkan-1.dll, libvulkan.so.1, libMoltenVK /
// libvulkan.1.dylib), so nothing links against a Vulkan SDK; an instance, one physical device and a device with a
// graphics queue, Vulkan 1.3 (dynamic rendering, synchronization2) as the Steam Deck's RADV and every current
// desktop driver offer. Headless: a window's swapchain is the platform layer's.
#pragma once

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <source_location>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace any360::gfx::vk {

// The entry points the renderer calls, loaded once the instance and the device exist.
struct Functions {
#define ANY360_VK_FN(name) PFN_##name name = nullptr;
#include "functions.inc"
#undef ANY360_VK_FN
};

struct DeviceOptions {
  bool validation = false;     // VK_LAYER_KHRONOS_validation when installed
  std::string prefer;          // a substring of the device name to choose ("Radeon", "NVIDIA"); else discrete first
  // Presenting to a window: the instance extensions the platform layer needs (VK_KHR_surface and the window
  // system's), and the surface it makes once the instance exists. The device then has a queue that presents to it
  // and VK_KHR_swapchain.
  std::vector<const char*> instance_extensions;
  std::function<VkSurfaceKHR(VkInstance)> make_surface;
  // Tests: the binding models' features where the device has them (descriptor indexing with update after bind,
  // buffer device addresses, VK_KHR_push_descriptor, VK_EXT_descriptor_buffer).
  bool binding_models = false;
};

// The destroy and free calls of buffers, images and views, and the waits for the locks taken around them.
enum class DestroyCall : uint8_t { kNone, kBindingLogLock, kBuffer, kView, kImage, kHeldLock, kMemory };
// A call and the bytes of its object in one value, 0 when none.
inline uint64_t PackDestroy(DestroyCall call, uint64_t bytes) { return uint64_t(call) << 56 | (bytes & ~(0xFFull << 56)); }
// The call a thread is in (WatchDestroys), for another thread to read.
struct DestroyProbe {
  std::atomic<uint64_t> call{0};  // PackDestroy
  std::atomic<int64_t> since{0};  // steady_clock, ns
};
// The calling thread's destructions are shown in `probe` from now on (null: nowhere).
void WatchDestroys(DestroyProbe* probe);
// "vkDestroyImage (8192 KB)"; without the size when it is 0.
std::string DestroyText(uint64_t call);
// The log's line for a destruction of more than kSlowDestroy, and "" for a shorter one.
inline constexpr std::chrono::milliseconds kSlowDestroy{100};
std::string SlowDestroyLine(uint64_t call, std::chrono::nanoseconds took);

class Device {
 public:
  Device() = default;
  ~Device();
  Device(const Device&) = delete;
  Device& operator=(const Device&) = delete;

  // False with error() set when no loader, no 1.3 device or no graphics queue.
  bool Create(const DeviceOptions& options = {});
  void Destroy();

  const Functions& fn() const { return fn_; }
  // Where a destruction of more than kSlowDestroy on any thread is logged (null: nowhere).
  void SetSlowDestroyLog(std::function<void(const std::string&)> log);
  void NoteDestroy(uint64_t call, std::chrono::nanoseconds took) const;
  // Tests only: the next `call` takes `delay` longer.
  void DelayNextDestroyForTests(DestroyCall call, std::chrono::milliseconds delay);
  void DelayDestroyIfAsked(DestroyCall call) const;
  // Tests only: the table, to wrap calls (gfx_submit_tests logs every vkCmd* through it).
  Functions& mutable_fn_for_tests() { return fn_; }
  VkInstance instance() const { return instance_; }
  VkPhysicalDevice physical() const { return physical_; }
  VkDevice device() const { return device_; }
  VkQueue queue() const { return queue_; }
  // Held around every use of the queue (vkQueueSubmit, vkQueuePresentKHR, vkQueueWaitIdle, vkDeviceWaitIdle): the
  // renderer's submitter thread, the presenter and one-time submits use it from different threads, and Vulkan wants
  // a queue used by one thread at a time (two at once lost the device now and then at a title's start, when the
  // window's resize waited for the device while a frame's batches were being submitted).
  std::mutex& queue_mutex() const { return queue_mutex_; }
  VkSurfaceKHR surface() const { return surface_; }
  // VK_EXT_external_memory_host: the alignment a host allocation must have to be imported (0: not available).
  VkDeviceSize host_pointer_alignment() const { return host_pointer_alignment_; }
  uint32_t queue_family() const { return queue_family_; }
  const VkPhysicalDeviceProperties& properties() const { return properties_; }
  bool occlusion_query_precise() const { return occlusion_query_precise_; }  // exact sample counts
  bool storage_image_extended_formats() const { return storage_image_extended_formats_; }  // rgba16 storage images
  bool storage_write_without_format() const { return storage_write_without_format_; }  // stores into any storage format
  // VK_EXT_depth_range_unrestricted: depth clear values outside [0, 1] (a float24 clear word above 1.0, kept to the
  // bit in a float depth image); without it the renderer clamps them (VUID-VkClearDepthStencilValue-depth-00022).
  bool depth_unrestricted() const { return depth_unrestricted_; }
  bool stencil_export() const { return stencil_export_; }  // VK_EXT_shader_stencil_export: fragment shaders write stencil
  bool fill_mode_non_solid() const { return fill_mode_non_solid_; }  // line and point polygon modes (wireframe)
  bool depth_clamp() const { return depth_clamp_; }  // depth clamped instead of clipped (depthClampEnable)
  bool tessellation() const { return tessellation_; }                    // tessellation control and evaluation stages
  bool multiview_tessellation() const { return multiview_tessellation_; }  // tessellation inside a multiview pass
  bool full_draw_index_uint32() const { return full_draw_index_uint32_; }  // every 32-bit index value drawn as is
  // Sampled images and samplers in runtime arrays written while bound (update after bind, partially bound,
  // unused while pending), with at least `bindless_images()` images and `bindless_samplers()` samplers a set.
  bool bindless() const { return bindless_images_ != 0; }
  uint32_t bindless_images() const { return bindless_images_; }
  uint32_t bindless_samplers() const { return bindless_samplers_; }
  bool buffer_device_address() const { return buffer_device_address_; }
  bool push_descriptor() const { return push_descriptor_; }      // VK_KHR_push_descriptor
  bool descriptor_buffer() const { return descriptor_buffer_; }  // VK_EXT_descriptor_buffer
  // After VK_ERROR_DEVICE_LOST: what the driver says faulted (VK_EXT_device_fault), or why it cannot say.
  std::string DescribeFault() const;
  // Diagnostics (ANY360_GPU_CHECKPOINTS=1): a marker the GPU passes in `cb`, and after a lost device or a stalled
  // batch the last marker each pipeline stage passed (stage flags, marker). VK_NV_device_diagnostic_checkpoints where
  // the device has it; else VK_AMD_buffer_marker, the marker written at the top and the bottom of the pipe into
  // uncached host memory (VK_AMD_device_coherent_memory where offered), readable while the GPU hangs. A marker keeps
  // its high 32 bits' low 8 bits and its low 24 bits with AMD's 32-bit markers.
  bool checkpoints() const { return set_checkpoint_ != nullptr || write_marker_ != nullptr; }
  bool buffer_markers() const { return write_marker_ != nullptr; }
  // Diagnostics (ANY360_GPU_CHECKPOINTS=1, VK_EXT_device_address_binding_report): the GPU address ranges the driver
  // bound and unbound, each with the label of the allocation that was being made on that thread (BindingLabel), so a
  // fault's address names what it was in (DescribeFault) or that it was freed. Every range still bound is kept, and
  // the last 65536 events.
  struct AddressBinding {
    uint64_t base = 0, size = 0, handle = 0, serial = 0;
    VkObjectType type = VK_OBJECT_TYPE_UNKNOWN;
    uint32_t flags = 0;  // VkDeviceAddressBindingFlagsEXT
    bool bound = false;
    char label[80] = {};
  };
  // Labels the bindings the calling thread's allocations make while it lives (formatted only when the device reports
  // bindings).
  class BindingLabel {
   public:
    BindingLabel(const Device& d, const char* format, ...);
    ~BindingLabel();
    BindingLabel(const BindingLabel&) = delete;
    BindingLabel& operator=(const BindingLabel&) = delete;

   private:
    bool set_ = false;
  };
  bool address_bindings() const { return binding_log_ != nullptr; }
  // Buffers then carry a device address, recorded at creation and destruction (drivers that report only their own
  // bindings).
  bool records_buffer_addresses() const { return record_buffer_addresses_; }
  void RecordBuffer(VkBuffer buffer, VkDeviceSize size) const;
  void ForgetBuffer(VkBuffer buffer) const;
  uint64_t binding_events() const;
  // The ranges still bound, then the latest events (at most `count` in all, newest first), that meet
  // [address - precision, address + precision].
  std::vector<AddressBinding> BindingsAt(uint64_t address, uint64_t precision, size_t count) const;
  // The still-bound ranges nearest below and above `address` (size 0 when none).
  void NearestBindings(uint64_t address, AddressBinding& below, AddressBinding& above) const;
  // The events since serial `first`, oldest first.
  std::vector<AddressBinding> BindingsSince(uint64_t first) const;
  static std::string DescribeBinding(const AddressBinding& b);
  // Diagnostics: every range still bound, by address, one line each (DescribeBinding) into `path`; false when the
  // device reports no bindings or the file cannot be written. DescribeFault writes it too, to the file named by
  // ANY360_GPU_BINDINGS_DUMP, so a lost device's fault address can be matched against the whole map.
  bool DumpBindings(const char* path) const;
  // Diagnostics: with ANY360_PIPELINE_STATS=<file> (VK_KHR_pipeline_executable_properties), what the driver made of
  // each pipeline's shaders (registers, instructions, spills...) can be asked for (renderer: one line a pipeline).
  bool pipeline_stats() const { return get_executables_ != nullptr; }
  PFN_vkGetPipelineExecutablePropertiesKHR get_executables_ = nullptr;
  PFN_vkGetPipelineExecutableStatisticsKHR get_executable_statistics_ = nullptr;
  PFN_vkGetPipelineExecutableInternalRepresentationsKHR get_executable_representations_ = nullptr;
  PFN_vkGetShaderInfoAMD get_shader_info_amd_ = nullptr;  // VK_AMD_shader_info: the disassembly AMD's driver gives
  // Diagnostics: with the validation layer (or ANY360_GPU_NAMES=1), images and buffers carry the place that created
  // them (file:line, size, format) as their debug name, so a validation message says which one it is.
  bool naming() const { return set_name_ != nullptr; }
  void Name(VkObjectType type, uint64_t handle, const char* name) const {
    if (!set_name_ || !handle) return;
    VkDebugUtilsObjectNameInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
    info.objectType = type;
    info.objectHandle = handle;
    info.pObjectName = name;
    set_name_(device_, &info);
  }
  void SetCheckpoint(VkCommandBuffer cb, uint64_t marker) const {
    if (set_checkpoint_) {
      set_checkpoint_(cb, reinterpret_cast<const void*>(uintptr_t(marker)));
    } else if (write_marker_) {
      const uint32_t packed = uint32_t((marker >> 32) & 0xFF) << 24 | uint32_t(marker & 0xFFFFFF);
      write_marker_(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, marker_buffer_, 0, packed);
      write_marker_(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, marker_buffer_, 4, packed);
    }
  }
  std::vector<std::pair<VkPipelineStageFlags, uint64_t>> QueueCheckpoints() const;
  const std::string& error() const { return error_; }

  // A memory type with the bits of `type_bits` and all of `flags`, or UINT32_MAX.
  uint32_t MemoryType(uint32_t type_bits, VkMemoryPropertyFlags flags) const;

  // Records commands into a one-time command buffer, submits it and waits until it and everything submitted before
  // it has run. Callable from several threads at once: each submit in flight records into a command pool of its own.
  template <typename Record>
  bool Submit(Record&& record) {
    OneTime* one = BeginOneTime();
    if (!one) return false;
    record(one->cb);
    return EndOneTime(one);
  }

 private:
  void CreateMarkers(bool coherent_memory);
  // A command pool, its command buffer and the fence its submit signals. Vulkan wants a pool, and every command
  // buffer recorded from it, used by one thread at a time: one shared pool, allocated from, recorded and freed by a
  // renderer's read-back and another thread's one-time submit at once, crashed in the driver now and then; and a
  // lock around a shared pool let a thread submitting in a loop starve the other (std::mutex is not fair). So each
  // submit takes an idle one (or makes one) and gives it back, and holds the queue only for vkQueueSubmit.
  struct OneTime {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
  };
  OneTime* BeginOneTime();
  bool EndOneTime(OneTime* one);

  void* library_ = nullptr;
  Functions fn_;
  VkInstance instance_ = VK_NULL_HANDLE;
  VkPhysicalDevice physical_ = VK_NULL_HANDLE;
  VkDevice device_ = VK_NULL_HANDLE;
  VkQueue queue_ = VK_NULL_HANDLE;
  mutable std::mutex queue_mutex_;
  mutable std::mutex slow_destroy_mutex_;
  std::function<void(const std::string&)> slow_destroy_log_;
  mutable std::atomic<DestroyCall> delayed_call_{DestroyCall::kNone};
  std::chrono::milliseconds destroy_delay_{0};
  VkSurfaceKHR surface_ = VK_NULL_HANDLE;
  VkDeviceSize host_pointer_alignment_ = 0;
  uint32_t bindless_images_ = 0, bindless_samplers_ = 0;
  bool buffer_device_address_ = false, push_descriptor_ = false, descriptor_buffer_ = false;
  uint32_t queue_family_ = 0;
  bool occlusion_query_precise_ = false;
  bool storage_write_without_format_ = false;
  bool stencil_export_ = false;
  bool depth_unrestricted_ = false;
  bool storage_image_extended_formats_ = false;
  bool fill_mode_non_solid_ = false;
  bool depth_clamp_ = false;
  bool tessellation_ = false;
  bool multiview_tessellation_ = false;
  bool full_draw_index_uint32_ = false;
  bool device_fault_ = false;
  PFN_vkGetDeviceFaultInfoEXT get_fault_ = nullptr;
  PFN_vkCmdSetCheckpointNV set_checkpoint_ = nullptr;
  PFN_vkSetDebugUtilsObjectNameEXT set_name_ = nullptr;
  PFN_vkGetQueueCheckpointDataNV get_checkpoints_ = nullptr;
  PFN_vkCmdWriteBufferMarkerAMD write_marker_ = nullptr;
  VkBuffer marker_buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory marker_memory_ = VK_NULL_HANDLE;
  const volatile uint32_t* markers_ = nullptr;  // top of pipe, bottom of pipe
  struct BindingLog {
    std::mutex mutex;
    std::vector<AddressBinding> ring;
    std::map<std::pair<uint64_t, uint64_t>, AddressBinding> live;  // by base, then object
    std::map<uint64_t, uint64_t> recorded;                          // recorded buffer -> its base
    uint64_t next = 0;
  };
  std::unique_ptr<BindingLog> binding_log_;
  bool record_buffer_addresses_ = false;
  static void Log(BindingLog& log, AddressBinding b);
  VkDebugUtilsMessengerEXT binding_messenger_ = VK_NULL_HANDLE;
  PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger_ = nullptr;
  static VKAPI_ATTR VkBool32 VKAPI_CALL OnAddressBinding(VkDebugUtilsMessageSeverityFlagBitsEXT,
                                                         VkDebugUtilsMessageTypeFlagsEXT,
                                                         const VkDebugUtilsMessengerCallbackDataEXT* data, void* user);
  std::mutex one_time_mutex_;                         // guards the two lists below (not held while recording)
  std::vector<std::unique_ptr<OneTime>> one_times_;  // every one made, destroyed with the device
  std::vector<OneTime*> idle_one_times_;              // those no submit is using
  VkPhysicalDeviceProperties properties_{};
  VkPhysicalDeviceMemoryProperties memory_{};
  std::string error_;
};

// A buffer or image with its own memory (tests and readbacks; the renderer suballocates).
struct Buffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  void* mapped = nullptr;
  VkDeviceSize size = 0;
};
// `where`: the caller, for the allocation log (SetAllocationLog).
bool CreateBuffer(const Device& d, VkDeviceSize size, VkBufferUsageFlags usage, bool host_visible, Buffer& out,
                  std::source_location where = std::source_location::current());
void DestroyBuffer(const Device& d, Buffer& b);
// `bytes`: the size of the view's image, for the log (0: not known).
void DestroyImageView(const Device& d, VkImageView view, uint64_t bytes = 0);

struct Image {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0;
  uint32_t layers = 1;  // array layers (the view covers them all: a 2D array view when more than one)
  VkImageUsageFlags usage = 0;
};
// `alias`: another format of the same size views of the image may take (VK_FORMAT_UNDEFINED: none).
bool CreateImage2D(const Device& d, uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage,
                   VkImageAspectFlags aspect, Image& out, VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT,
                   VkFormat alias = VK_FORMAT_UNDEFINED, std::source_location where = std::source_location::current());
// An array of layers single-sample 2D images, its view a 2D array of them all.
bool CreateImage2DArray(const Device& d, uint32_t width, uint32_t height, uint32_t layers, VkFormat format,
                        VkImageUsageFlags usage, VkImageAspectFlags aspect, Image& out,
                        std::source_location where = std::source_location::current());
void DestroyImage(const Device& d, Image& i);

// Buffers and images created since the start, and their bytes: a renderer that creates some every frame pays the
// driver and the kernel twice (the allocation, then its release on another thread).
struct GpuObjectCounts {
  uint64_t buffers = 0, images = 0, bytes = 0;
};
GpuObjectCounts CreatedGpuObjects();

// vkAllocateMemory and vkFreeMemory for the renderer's buffers and images, what is held counted by the place in the
// code that asked for it.
VkResult AllocateGpuMemory(const Device& d, const VkMemoryAllocateInfo& info, bool host_visible, VkDeviceMemory& out,
                           std::source_location where = std::source_location::current());
void FreeGpuMemory(const Device& d, VkDeviceMemory memory);
struct GpuMemoryPlace {
  std::string where;  // "file:line"
  bool host_visible = false;
  uint64_t bytes = 0, count = 0;
};
struct GpuMemoryHeld {
  uint64_t host_bytes = 0, host_count = 0, video_bytes = 0, video_count = 0;
  uint64_t refused = 0;       // allocations refused since the start
  std::string last_refused;   // the last one's place and size
  std::vector<GpuMemoryPlace> places;  // the most bytes first
};
GpuMemoryHeld HeldGpuMemory();
// Tests: an allocation that would take what is held over `bytes` is refused (0: no limit).
void SetGpuMemoryLimit(uint64_t bytes);
// Each creation from now on logged with its size, format and caller (null: none). For finding what a renderer
// creates in a steady scene.
void SetAllocationLog(std::function<void(const std::string&)> log);

// After a Vulkan call fails in a way the renderer cannot go on from (any error result but VK_ERROR_OUT_OF_DATE_KHR,
// which a new swapchain answers): any360::sys::NoteGpuFailure("<call> returned <result>"), once per call and result.
// True when it was noted.
bool NoteGpuFailure(const char* call, VkResult result);

}  // namespace any360::gfx::vk
