#include "views_stencil.h"
#include "any360/gfx/vulkan/renderer.h"
#include "any360/gfx/vulkan/guest_indices.h"
#include "any360/gfx/vulkan/resolve_cpu.h"
#include "any360/gfx/vulkan/write_back.h"
#include "any360/gfx/vulkan/draw_extent.h"
#include "any360/gfx/vulkan/system_constants.h"
#include "any360/sys/graphics.h"
#include "fsr1_shaders.h"

#include <algorithm>
#include <cmath>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <optional>
#include <thread>
#include <utility>

#include <immintrin.h>

#include <rex/graphics/pipeline/shader/spirv.h>
#include <rex/graphics/pipeline/shader/spirv_translator.h>
#include <rex/string/buffer.h>

namespace any360::gfx::vk {
namespace {
// The texture formats a colour resolve writes (the reference's kResolvable formats).
bool ResolvableFormat(uint32_t format) {
  switch (format) {
    case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 14: case 15: case 16: case 17:
    case 24: case 25: case 26: case 30: case 31: case 32: case 36: case 37: case 38: case 50: case 54: case 55:
    case 56:
      return true;
    default:
      return false;
  }
}
}  // namespace

namespace rg = rex::graphics;
using rg::SpirvShaderTranslator;

namespace {
// The diagnostics' clock: the time-stamp counter, a few nanoseconds a read where steady_clock's
// QueryPerformanceCounter costs tens (1.25% of Crackdown's cycles in the city, with each draw's sections timed
// every other period); in nanoseconds by a rate measured once (MeasureTickRate, at Initialize). Elsewhere
// steady_clock.
#if defined(_M_X64) || defined(__x86_64__)
double g_ns_per_tick = 0;
void MeasureTickRate() {
  if (g_ns_per_tick) return;
  const auto t0 = std::chrono::steady_clock::now();
  const uint64_t c0 = __rdtsc();
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  const uint64_t c1 = __rdtsc();
  const auto t1 = std::chrono::steady_clock::now();
  g_ns_per_tick = double(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()) / double(std::max<uint64_t>(c1 - c0, 1));
}
inline uint64_t ClockNow() { return __rdtsc(); }
inline uint64_t ClockNs(uint64_t ticks) { return uint64_t(double(ticks) * g_ns_per_tick); }
#else
void MeasureTickRate() {}
inline uint64_t ClockNow() {
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline uint64_t ClockNs(uint64_t ticks) { return ticks; }
#endif
// Adds the time from construction to destruction to a counter.
// A Timer for counters other threads add to (the submitter, the recording threads).
struct SharedTimer {
  uint64_t& total;
  const bool on = Diagnosing();
  uint64_t start = on ? ClockNow() : 0;
  explicit SharedTimer(uint64_t& t) : total(t) {}
  ~SharedTimer() {
    if (on) std::atomic_ref<uint64_t>(total).fetch_add(ClockNs(ClockNow() - start), std::memory_order_relaxed);
  }
};
struct Timer {
  uint64_t& total;
  const bool on = Diagnosing();
  uint64_t start = on ? ClockNow() : 0;
  explicit Timer(uint64_t& t) : total(t) {}
  ~Timer() {
    if (on) total += ClockNs(ClockNow() - start);
  }
};
// Register file indices the renderer reads.
constexpr uint32_t kRbDepthInfo = 0x2002, kPaScScreenScissorTl = 0x200E, kPaScScreenScissorBr = 0x200F,
                   kPaScWindowOffset = 0x2080, kPaScWindowScissorTl = 0x2081, kPaScWindowScissorBr = 0x2082,
                   kRbColorMask = 0x2104, kRbBlendRed = 0x2105, kRbStencilRefMaskBf = 0x210C, kRbAlphaRef = 0x210E,
                   kPaClClipCntl = 0x2204, kPaClUcp0X = 0x2388, kPaSuPointSize = 0x2280, kPaSuPointMinmax = 0x2281,
                   kRbStencilRefMask = 0x210D, kPaClVportXScale = 0x210F, kRbDepthControl = 0x2200,
                   kRbColorControl = 0x2202, kPaSuScModeCntl = 0x2205, kPaClVteCntl = 0x2206, kPaSuVtxCntl = 0x2302,
                   kRbModeControl = 0x2208, kPaSuPolyOffsetFrontScale = 0x2380, kRbSurfaceInfo = 0x2000,
                   kSqProgramCntl = 0x2180, kSqContextMisc = 0x2181, kSqInterpolatorCntl = 0x2182, kVgtMaxVtxIndx = 0x2100, kVgtMinVtxIndx = 0x2101,
                   kVgtIndxOffset = 0x2102, kVgtMultiPrimIbResetIndx = 0x2103, kVgtOutputPathCntl = 0x2284,
                   kVgtHosCntl = 0x2285, kVgtHosMaxTessLevel = 0x2286, kVgtHosMinTessLevel = 0x2287;
constexpr uint32_t kRbColorInfo[4] = {0x2001, 0x2003, 0x2004, 0x2005};
constexpr uint32_t kRbBlendControl[4] = {0x2201, 0x2209, 0x220A, 0x220B};
// Bytes each constant buffer can hold (the most a shader can address).
constexpr uint32_t kFloatBufferBytes = 256 * 16, kBoolLoopBytes = (8 + 32) * 4, kFetchBytes = 32 * 6 * 4;
// RB_BLENDCONTROL with 1 * source + 0 * destination for colour and alpha: no blending.
constexpr uint32_t kNoBlending = 0x00010001;
// The polygon offset unit of a 24-bit normalized depth buffer (D3D10 rules, as the reference uses).
constexpr float kPolygonOffsetUnorm24 = float((1u << 24) - 1), kPolygonOffsetFloat24 = float(1u << (21 + 3));

uint32_t AlignUp(uint32_t value, uint32_t alignment) { return (value + alignment - 1) / alignment * alignment; }

float AsFloat(uint32_t bits) { return std::bit_cast<float>(bits); }

// The topology of a Xenos primitive type the host draws as is; MAX_ENUM for those that need expansion.
VkPrimitiveTopology Topology(uint32_t primitive_type) {
  switch (primitive_type) {
    case 0x01: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    case 0x02: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case 0x03: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case 0x04: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case 0x05: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    case 0x06: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case 0x0E: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;  // a quad strip: its quads are the strip's triangle pairs
    case 0x0F: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;    // a polygon (convex): a fan from its first vertex
    default: return VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
  }
}

// The bytes of a memory export element of a ColorFormat, as the translator packs them (0: one it does not write).
uint32_t MemExportElementBytes(uint32_t format) {
  using F = rg::xenos::ColorFormat;
  switch (F(format)) {
    case F::k_8: case F::k_8_A: case F::k_8_B: return 1;
    case F::k_1_5_5_5: case F::k_5_6_5: case F::k_6_5_5: case F::k_8_8: case F::k_4_4_4_4: case F::k_16:
    case F::k_16_FLOAT: return 2;
    case F::k_8_8_8_8: case F::k_8_8_8_8_A: case F::k_8_8_8_8_AS_16_16_16_16: case F::k_2_10_10_10:
    case F::k_2_10_10_10_AS_16_16_16_16: case F::k_10_11_11: case F::k_10_11_11_AS_16_16_16_16: case F::k_11_11_10:
    case F::k_11_11_10_AS_16_16_16_16: case F::k_16_16: case F::k_16_16_FLOAT: case F::k_32_FLOAT: return 4;
    case F::k_16_16_16_16: case F::k_16_16_16_16_FLOAT: case F::k_32_32_FLOAT: return 8;
    case F::k_32_32_32_32_FLOAT: return 16;
    default: return 0;
  }
}

bool IsPolygonal(VkPrimitiveTopology topology) {
  return topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST || topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN ||
         topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
}

// Xenos blend factors (5 bits) and operations (3 bits); unknown values read as zero / add, as the reference does.
VkBlendFactor BlendFactor(uint32_t factor) {
  static const VkBlendFactor kMap[17] = {
      VK_BLEND_FACTOR_ZERO,      VK_BLEND_FACTOR_ONE,           VK_BLEND_FACTOR_ZERO,
      VK_BLEND_FACTOR_ZERO,      VK_BLEND_FACTOR_SRC_COLOR,     VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
      VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_COLOR,
      VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
      VK_BLEND_FACTOR_CONSTANT_COLOR, VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR, VK_BLEND_FACTOR_CONSTANT_ALPHA,
      VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA, VK_BLEND_FACTOR_SRC_ALPHA_SATURATE};
  return factor < 17 ? kMap[factor] : VK_BLEND_FACTOR_ZERO;
}
VkBlendOp BlendOp(uint32_t op) {
  static const VkBlendOp kMap[8] = {VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_MIN, VK_BLEND_OP_MAX,
                                    VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_ADD, VK_BLEND_OP_ADD, VK_BLEND_OP_ADD};
  return kMap[op & 7];
}
// Xenos compare functions and stencil operations number the same as Vulkan's.
VkStencilOpState StencilState(uint32_t func, uint32_t fail, uint32_t pass, uint32_t depth_fail) {
  VkStencilOpState s{};
  s.failOp = VkStencilOp(fail);
  s.passOp = VkStencilOp(pass);
  s.depthFailOp = VkStencilOp(depth_fail);
  s.compareOp = VkCompareOp(func);
  return s;
}
}  // namespace

struct VulkanRenderer::TranslatedShader {
  std::unique_ptr<rg::SpirvShader> shader;
  uint32_t type = 0;  // 0 vertex, 1 pixel
  uint64_t hash = 0;  // the command processor's (the cache key)
  std::vector<uint32_t> microcode;  // kept for the pipeline recipes
  std::map<uint64_t, VkShaderModule> modules;  // by modification (VK_NULL_HANDLE: translation failed)
};

struct VulkanRenderer::SystemMemo {
  SystemInputs in{};
  SpirvShaderTranslator::SystemConstants constants{};
  bool valid = false;
};

VulkanRenderer::VulkanRenderer(Device& device, uint8_t* physical, uint32_t mirror_bytes, uint32_t resolution_scale)
    : device_(device), physical_(physical), mirror_bytes_(mirror_bytes), scale_(std::clamp(resolution_scale, 1u, 4u)) {
  system_memo_ = std::make_unique<SystemMemo>();
  // Every translator feature on (what desktop Vulkan 1.3 drivers and RADV offer), but the float controls, as the
  // device reports them: a shader declaring a mode the device lacks is invalid (NVIDIA has no 32-bit denormal flush).
  SpirvShaderTranslator::Features features(true);
  bool radv = false;
  if (device_.fn().vkGetPhysicalDeviceProperties2) {
    VkPhysicalDeviceVulkan12Properties v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &v12};
    device_.fn().vkGetPhysicalDeviceProperties2(device_.physical(), &props);
    features.denorm_flush_to_zero_float32 = v12.shaderDenormFlushToZeroFloat32;
    features.signed_zero_inf_nan_preserve_float32 = v12.shaderSignedZeroInfNanPreserveFloat32;
    features.rounding_mode_rte_float32 = v12.shaderRoundingModeRTEFloat32;
    // The Xenos multiply rule written as the driver runs it fastest: Mesa's compilers fold the reference's pattern
    // into one native instruction (RADV, Turnip, NVK); elsewhere the comparisons form costs fewer instructions.
    const bool folds_zero_multiply = v12.driverID == VK_DRIVER_ID_MESA_RADV || v12.driverID == VK_DRIVER_ID_MESA_TURNIP ||
                                     v12.driverID == VK_DRIVER_ID_MESA_NVK;
    features.zero_multiply_by_comparisons = !folds_zero_multiply;
    radv = v12.driverID == VK_DRIVER_ID_MESA_RADV;
    // Dot products plain, the rule only where their sum is zero or NaN: where the rule is not one instruction.
    features.dot_product_rule_on_zero_or_nan = !folds_zero_multiply;
  }
  if (const char* dot = std::getenv("ANY360_DOT_RULE")) features.dot_product_rule_on_zero_or_nan = *dot == '1';  // A/B
  if (const char* form = std::getenv("ANY360_ZERO_MULTIPLY")) {  // "min" or "compare": a form forced, for A/B runs
    if (std::strcmp(form, "min") == 0) features.zero_multiply_by_comparisons = false;
    if (std::strcmp(form, "compare") == 0) features.zero_multiply_by_comparisons = true;
  }
  // Computed-LOD fetches as implicit-LOD samples (fewer texture address cycles than explicit gradients);
  // ANY360_EXPLICIT_GRADIENTS=1 goes back to the gradients, for A/B runs and image comparisons.
  const char* explicit_gradients = std::getenv("ANY360_EXPLICIT_GRADIENTS");
  features.implicit_lod_sampling = !(explicit_gradients && *explicit_gradients == '1');
  // Guest loops as structured loops where the shader allows it; ANY360_STRUCTURED_LOOPS=0 keeps the program counter
  // switch, for A/B runs and image comparisons.
  const char* structured_loops = std::getenv("ANY360_STRUCTURED_LOOPS");
  features.structured_loops = !(structured_loops && *structured_loops == '0');
  // Forward jumps as guards on the pending target where the shader allows it: on RADV, elsewhere the program counter
  // switch; ANY360_STRUCTURED_JUMPS=0 or 1 forces either, for A/B runs and image comparisons.
  const char* structured_jumps = std::getenv("ANY360_STRUCTURED_JUMPS");
  features.structured_jumps = structured_jumps ? *structured_jumps == '1' : radv;
  translator_ = std::make_unique<SpirvShaderTranslator>(features, true, true, false, scale_, scale_);
  translator_->SetSamplesAsPixels(true);  // guest samples are pixels of the host targets
  UpscaleFromEnvironment(upscale_, fsr_sharpness_);
}

void VulkanRenderer::UpscaleFromEnvironment(Upscale& upscale, float& sharpness) {
  if (const char* mode = std::getenv("ANY360_UPSCALE")) {
    if (std::strcmp(mode, "fsr1") == 0) upscale = Upscale::kFsr1;
    if (std::strcmp(mode, "linear") == 0) upscale = Upscale::kLinear;
  }
  if (const char* stops = std::getenv("ANY360_FSR_SHARPNESS"); stops && *stops) {
    char* end = nullptr;
    const float value = std::strtof(stops, &end);
    if (end != stops && std::isfinite(value) && value >= 0.0f) sharpness = value;
  }
}

uint32_t CentroidInterpolators(uint32_t interpolators, uint32_t surface_info, uint32_t context_misc,
                               uint32_t interpolator_cntl) {
  // The interpolators sampled at their centroid, as the reference picks them: with guest MSAA, SQ_CONTEXT_MISC
  // sc_sample_cntl centroids only, or centroids and centres by SQ_INTERPOLATOR_CNTL's per-interpolator pattern (a set
  // bit a centre). Guest samples being host pixels, the decoration matters to the host's own MSAA.
  rg::reg::SQ_CONTEXT_MISC misc;
  misc.value = context_misc;
  return interpolators & ~rg::xenos::GetInterpolatorSamplingPattern(rg::xenos::MsaaSamples((surface_info >> 16) & 3),
                                                                    misc.sc_sample_cntl, interpolator_cntl >> 16);
}

VulkanRenderer::~VulkanRenderer() {
  const Functions& f = device_.fn();
  VkDevice d = device_.device();
  if (!d) return;
  if (batches_[0].cb) {
    Flush();
    WaitIdle();
  }
  if (submitter_.joinable()) {
    {
      std::lock_guard lock(submit_mutex_);
      submit_stopping_ = true;
    }
    submit_cv_.notify_all();
    submitter_.join();
  }
  {
    std::lock_guard lock(record_mutex_);
    record_stopping_ = true;
  }
  record_cv_.notify_all();
  for (auto& w : workers_) {
    if (w->thread.joinable()) w->thread.join();
    for (VkCommandPool pool : w->pools) {
      if (pool) f.vkDestroyCommandPool(d, pool, nullptr);
    }
    for (VkDescriptorPool pool : w->set_pools) f.vkDestroyDescriptorPool(d, pool, nullptr);
    for (uint32_t i = 0; i < kBatches; ++i) {
      for (VkDescriptorPool pool : w->retired_set_pools[i]) f.vkDestroyDescriptorPool(d, pool, nullptr);
      for (VkDescriptorPool pool : w->spare_set_pools[i]) f.vkDestroyDescriptorPool(d, pool, nullptr);
    }
  }
  {
    std::lock_guard lock(done_mutex_);
    stopping_ = true;
  }
  work_cv_.notify_all();
  if (completer_.joinable()) completer_.join();
  {
    std::lock_guard lock(compile_mutex_);
    compile_stop_ = true;
    compile_queue_.clear();
  }
  compile_cv_.notify_all();
  for (std::thread& t : compilers_) t.join();
  TakeCompiledPipelines();
  SavePipelineCache();
  {
    std::lock_guard queue_lock(device_.queue_mutex());
    f.vkDeviceWaitIdle(d);
  }
  for (Batch& b : batches_) {
    // What a batch still holds for after its run (the GPU is idle now): textures dropped from the cache, staging
    // buffers, write-backs' read-back buffers.
    for (Image& image : b.retired) DestroyImage(device_, image);
    b.retired.clear();
    for (VkImageView view : b.retired_views) f.vkDestroyImageView(d, view, nullptr);
    b.retired_views.clear();
    for (Buffer& staging : b.staging) DestroyBuffer(device_, staging);
    b.staging.clear();
    {
      std::lock_guard lock(sample_pool_mutex_);
      sample_pool_.insert(sample_pool_.end(), b.spare_samples.begin(), b.spare_samples.end());
    }
    b.spare_samples.clear();
    for (PendingWriteBack& w : b.write_backs) DestroyBuffer(device_, w.buffer);
    b.write_backs.clear();
    DestroyBuffer(device_, b.memexport_log_readback);
    if (b.fence) f.vkDestroyFence(d, b.fence, nullptr);
    if (timestamps_ && &b == &batches_[0]) f.vkDestroyQueryPool(d, timestamps_, nullptr);
    if (query_pool_ && &b == &batches_[0]) f.vkDestroyQueryPool(d, query_pool_, nullptr);
    if (gpu_marks_ && &b == &batches_[0]) f.vkDestroyQueryPool(d, gpu_marks_, nullptr);
    if (draw_timing_ && &b == &batches_[0]) f.vkDestroyQueryPool(d, draw_timing_, nullptr);
    if (b.draw_pool) f.vkDestroyDescriptorPool(d, b.draw_pool, nullptr);
    if (b.depth_pool) f.vkDestroyDescriptorPool(d, b.depth_pool, nullptr);
    DestroyBuffer(device_, b.constants);
    DestroyBuffer(device_, b.indices);
    DestroyBuffer(device_, b.guest_staging);
  }
  FreeSpareSamples(true);
  for (Buffer& b : free_readbacks_) DestroyBuffer(device_, b);
  free_readbacks_.clear();
  if (gamma_pipeline_) f.vkDestroyPipeline(d, gamma_pipeline_, nullptr);
  if (gamma_pipeline_layout_) f.vkDestroyPipelineLayout(d, gamma_pipeline_layout_, nullptr);
  if (gamma_pool_) f.vkDestroyDescriptorPool(d, gamma_pool_, nullptr);
  if (depth_pipeline_) f.vkDestroyPipeline(d, depth_pipeline_, nullptr);
  if (depth_fused_pipeline_) f.vkDestroyPipeline(d, depth_fused_pipeline_, nullptr);
  if (depth_stencil_pipeline_) f.vkDestroyPipeline(d, depth_stencil_pipeline_, nullptr);
  if (depth_stencil_fused_pipeline_) f.vkDestroyPipeline(d, depth_stencil_fused_pipeline_, nullptr);
  if (depth_stencil_pipeline_layout_) f.vkDestroyPipelineLayout(d, depth_stencil_pipeline_layout_, nullptr);
  if (depth_stencil_layout_) f.vkDestroyDescriptorSetLayout(d, depth_stencil_layout_, nullptr);
  if (depth_fused_pipeline_layout_) f.vkDestroyPipelineLayout(d, depth_fused_pipeline_layout_, nullptr);
  if (depth_fused_layout_) f.vkDestroyDescriptorSetLayout(d, depth_fused_layout_, nullptr);
  if (depth_pipeline_layout_) f.vkDestroyPipelineLayout(d, depth_pipeline_layout_, nullptr);
  if (depth_layout_) f.vkDestroyDescriptorSetLayout(d, depth_layout_, nullptr);
  for (auto& [format, pipeline] : depth_copy_pipelines_) {
    if (pipeline) f.vkDestroyPipeline(d, pipeline, nullptr);
  }
  if (depth_copy_pipeline_layout_) f.vkDestroyPipelineLayout(d, depth_copy_pipeline_layout_, nullptr);
  for (auto& [format, pipeline] : depth_words_pipelines_) {
    if (pipeline) f.vkDestroyPipeline(d, pipeline, nullptr);
  }
  for (auto& [key, pipeline] : colour_words_pipelines_) {
    if (pipeline) f.vkDestroyPipeline(d, pipeline, nullptr);
  }
  if (colour_words_pipeline_layout_) f.vkDestroyPipelineLayout(d, colour_words_pipeline_layout_, nullptr);
  for (auto& [key, pipeline] : views_copy_pipelines_) {
    if (pipeline) f.vkDestroyPipeline(d, pipeline, nullptr);
  }
  for (auto& [format, pipeline] : rows_copy_pipelines_) {
    if (pipeline) f.vkDestroyPipeline(d, pipeline, nullptr);
  }
  for (auto& [format, pipeline] : clear_pipelines_) {
    if (pipeline) f.vkDestroyPipeline(d, pipeline, nullptr);
  }
  if (clear_pipeline_layout_) f.vkDestroyPipelineLayout(d, clear_pipeline_layout_, nullptr);
  if (depth_words_pipeline_layout_) f.vkDestroyPipelineLayout(d, depth_words_pipeline_layout_, nullptr);
  if (depth_copy_layout_) f.vkDestroyDescriptorSetLayout(d, depth_copy_layout_, nullptr);
  if (memexport_apply_pipeline_) f.vkDestroyPipeline(d, memexport_apply_pipeline_, nullptr);
  if (memexport_apply_pipeline_layout_) f.vkDestroyPipelineLayout(d, memexport_apply_pipeline_layout_, nullptr);
  if (memexport_apply_layout_) f.vkDestroyDescriptorSetLayout(d, memexport_apply_layout_, nullptr);
  if (memexport_apply_pool_) f.vkDestroyDescriptorPool(d, memexport_apply_pool_, nullptr);
  if (depth_word_pipeline_) f.vkDestroyPipeline(d, depth_word_pipeline_, nullptr);
  if (depth_word_pipeline_layout_) f.vkDestroyPipelineLayout(d, depth_word_pipeline_layout_, nullptr);
  if (depth_word_layout_) f.vkDestroyDescriptorSetLayout(d, depth_word_layout_, nullptr);
  if (depth_word_pool_) f.vkDestroyDescriptorPool(d, depth_word_pool_, nullptr);
  DestroyBuffer(device_, depth_word_buffer_);
  if (view_rows_pipeline_) f.vkDestroyPipeline(d, view_rows_pipeline_, nullptr);
  if (view_rows_pipeline_layout_) f.vkDestroyPipelineLayout(d, view_rows_pipeline_layout_, nullptr);
  if (view_rows_layout_) f.vkDestroyDescriptorSetLayout(d, view_rows_layout_, nullptr);
  if (view_rows_pool_) f.vkDestroyDescriptorPool(d, view_rows_pool_, nullptr);
  DestroyBuffer(device_, view_rows_buffer_);
  if (scale_pipeline_) f.vkDestroyPipeline(d, scale_pipeline_, nullptr);
  for (VkPipeline pipeline : fixed16_pipelines_) {
    if (pipeline) f.vkDestroyPipeline(d, pipeline, nullptr);
  }
  if (views_resolve_pipeline_) f.vkDestroyPipeline(d, views_resolve_pipeline_, nullptr);
  if (views_resolve_any_pipeline_) f.vkDestroyPipeline(d, views_resolve_any_pipeline_, nullptr);
  if (fixed16_pipeline_layout_) f.vkDestroyPipelineLayout(d, fixed16_pipeline_layout_, nullptr);
  if (scale_pipeline_layout_) f.vkDestroyPipelineLayout(d, scale_pipeline_layout_, nullptr);
  if (scale_layout_) f.vkDestroyDescriptorSetLayout(d, scale_layout_, nullptr);
  if (gamma_layout_) f.vkDestroyDescriptorSetLayout(d, gamma_layout_, nullptr);
  for (GammaFrame& g : gamma_frames_) {
    DestroyBuffer(device_, g.lut);
    DestroyBuffer(device_, g.upload);
    DestroyImage(device_, g.image);
  }
  DestroyImage(device_, fsr_easu_);
  DestroyImage(device_, fsr_rcas_);
  if (fsr_easu_pipeline_) f.vkDestroyPipeline(d, fsr_easu_pipeline_, nullptr);
  if (fsr_rcas_pipeline_) f.vkDestroyPipeline(d, fsr_rcas_pipeline_, nullptr);
  if (fsr_pipeline_layout_) f.vkDestroyPipelineLayout(d, fsr_pipeline_layout_, nullptr);
  if (fsr_layout_) f.vkDestroyDescriptorSetLayout(d, fsr_layout_, nullptr);
  if (fsr_pool_) f.vkDestroyDescriptorPool(d, fsr_pool_, nullptr);
  if (fsr_sampler_) f.vkDestroySampler(d, fsr_sampler_, nullptr);
  if (batch_pool_) f.vkDestroyCommandPool(d, batch_pool_, nullptr);
  if (submit_pool_) f.vkDestroyCommandPool(d, submit_pool_, nullptr);
  for (auto& [module, pipeline] : memexport_pipelines_) {
    if (pipeline) f.vkDestroyPipeline(d, pipeline, nullptr);
  }
  for (auto& [key, pipeline] : pipelines_) {
    if (pipeline) f.vkDestroyPipeline(d, pipeline, nullptr);
  }
  if (pipeline_cache_) f.vkDestroyPipelineCache(d, pipeline_cache_, nullptr);
  for (auto& [key, shader] : shaders_) {
    for (auto& [modification, module] : shader->modules) {
      if (module) f.vkDestroyShaderModule(d, module, nullptr);
    }
  }
  for (VkShaderModule module : tess_vertex_modules_) {
    if (module) f.vkDestroyShaderModule(d, module, nullptr);
  }
  for (VkShaderModule module : tess_control_modules_) {
    if (module) f.vkDestroyShaderModule(d, module, nullptr);
  }
  if (pool_) f.vkDestroyDescriptorPool(d, pool_, nullptr);
  for (auto& [key, layout] : pipeline_layouts_) f.vkDestroyPipelineLayout(d, layout, nullptr);
  for (auto& [key, layout] : texture_layouts_) f.vkDestroyDescriptorSetLayout(d, layout, nullptr);
  for (VkDescriptorSetLayout l : {shared_layout_, constants_layout_, empty_layout_}) {
    if (l) f.vkDestroyDescriptorSetLayout(d, l, nullptr);
  }
  textures_.reset();
  DestroyBuffer(device_, shared_memory_);
  DestroyBuffer(device_, vram_guest_);
  DestroyBuffer(device_, memexport_readback_);
  DestroyBuffer(device_, memexport_log_);
  for (auto& [key, surface] : surfaces_) {
    if (surface->depth_view) f.vkDestroyImageView(d, surface->depth_view, nullptr);
    if (surface->stencil_view) f.vkDestroyImageView(d, surface->stencil_view, nullptr);
    for (VkImageView v : surface->views_stencil) {
      if (v) f.vkDestroyImageView(d, v, nullptr);
    }
    if (surface->ms_bits) f.vkDestroyImageView(d, surface->ms_bits, nullptr);
    if (surface->image_bits) f.vkDestroyImageView(d, surface->image_bits, nullptr);
    DestroyImage(device_, surface->image);
    DestroyImage(device_, surface->ms);
    for (VkImageView v : surface->views_depth) {
      if (v) f.vkDestroyImageView(d, v, nullptr);
    }
    for (VkImageView v : surface->views_copy) {
      if (v) f.vkDestroyImageView(d, v, nullptr);
    }
    DestroyImage(device_, surface->views);
  }
  for (auto& [image, views] : source_views_) {
    for (auto& [key, view] : views) f.vkDestroyImageView(d, view, nullptr);
  }
  source_views_.clear();
  for (auto& [base, r] : resolved_) {
    DestroyImage(device_, r.image);
    DestroyImage(device_, r.small);
    DestroyImage(device_, r.stencil);
    for (Resolved::Spare& s : r.spares) {
      DestroyImage(device_, s.image);
      DestroyImage(device_, s.small);
    }
  }
  device_.SetSlowDestroyLog({});
}

bool VulkanRenderer::Fail(const std::string& why) {
  last_error_ = why;
  ++failures_[why];
  ++stats_.failed;
  return false;
}

bool VulkanRenderer::Initialize() {
  MeasureTickRate();  // the diagnostics' clock rate, once
  if (const char* rows = std::getenv("ANY360_2X_AS_ROWS"); rows && *rows == '1') views_2x_ = false;  // A/B
  if (const char* one = std::getenv("ANY360_GUEST_MSAA_ONE_SAMPLE"); one && *one == '1') one_sample_2x_ = true;
  if (const char* dynamic = std::getenv("ANY360_TEXTURE_SIGNS_DYNAMIC"); dynamic && *dynamic == '1') texture_signs_dynamic_ = true;  // A/B
  if (one_sample_2x_) views_2x_ = true;
  if (const char* rows = std::getenv("ANY360_VIEWS_RESOLVE_ROWS"); rows && *rows == '1') views_resolve_ = false;  // A/B
  if (const char* image = std::getenv("ANY360_DEPTH_COPY_IMAGE"); image && *image == '1') depth_copy_draw_ = false;  // A/B
  if (const char* passes = std::getenv("ANY360_COLOUR_WORDS_PASSES"); passes && (*passes == '2' || *passes == '3')) {  // A/B
    colour_words_layers_ = false;
    colour_words_fused_ = *passes == '2';
  }
  if (const char* load = std::getenv("ANY360_VIEWS_LOAD_COPY"); load && *load == '1') views_load_draw_ = false;  // A/B
  if (const char* clears = std::getenv("ANY360_CLEAR_ATTACHMENTS"); clears && *clears == '1') clear_draw_ = false;  // A/B
  if (const char* rows = std::getenv("ANY360_ROWS_COPY_IMAGE"); rows && *rows == '1') rows_copy_draw_ = false;  // A/B
  if (const char* two = std::getenv("ANY360_HALF_BIAS_TWO_PASSES"); two && *two == '1') half_bias_one_pass_ = false;  // A/B
  const Functions& f = device_.fn();
  VkDevice d = device_.device();
  // Compute too: a memory-exporting vertex shader without rasterization runs as a compute dispatch.
  // Tessellated draws: the translated vertex shader runs as the evaluation stage, the helper stages read the system
  // constants.
  const VkShaderStageFlags tess_stages =
      device_.tessellation() ? VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT : 0;
  const VkShaderStageFlags stages =
      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT | tess_stages;
  constant_alignment_ = std::max<uint32_t>(16, uint32_t(device_.properties().limits.minUniformBufferOffsetAlignment));

  // The translated shaders' layout (as the reference Vulkan backend builds it): shared memory, the five constant
  // buffers as dynamic uniform buffers, vertex and pixel textures (none yet).
  VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  if (f.vkCreateDescriptorSetLayout(d, &info, nullptr, &empty_layout_) != VK_SUCCESS) return Fail("empty set layout");
  VkDescriptorSetLayoutBinding constant_bindings[SpirvShaderTranslator::kConstantBufferCount] = {};
  for (uint32_t i = 0; i < SpirvShaderTranslator::kConstantBufferCount; ++i) {
    constant_bindings[i] = {i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, stages, nullptr};
  }
  constant_bindings[SpirvShaderTranslator::kConstantBufferFloatVertex].stageFlags =
      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_COMPUTE_BIT | (tess_stages & VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT);
  constant_bindings[SpirvShaderTranslator::kConstantBufferFloatPixel].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  info.bindingCount = SpirvShaderTranslator::kConstantBufferCount;
  info.pBindings = constant_bindings;
  if (f.vkCreateDescriptorSetLayout(d, &info, nullptr, &constants_layout_) != VK_SUCCESS) return Fail("constants set layout");
  const uint32_t shared_count_log2 =
      SpirvShaderTranslator::GetSharedMemoryStorageBufferCountLog2(device_.properties().limits.maxStorageBufferRange);
  if (shared_count_log2 != 0) return Fail("devices with a storage buffer range under 512 MB are not handled yet");
  const VkDescriptorSetLayoutBinding shared_bindings[] = {
      {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr},
      {SpirvShaderTranslator::kMemExportLogBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
  info.bindingCount = 2;
  info.pBindings = shared_bindings;
  if (f.vkCreateDescriptorSetLayout(d, &info, nullptr, &shared_layout_) != VK_SUCCESS) return Fail("shared set layout");
  textures_ = std::make_unique<TextureCache>(device_, physical_, mirror_bytes_);
  textures_->SetBeforeMemoryRead([this](uint32_t begin, uint32_t end) {
    ApplyCpuWrites();  // a resolve the title has since written over is not written back
    LandMemExports(begin, end);
    for (auto& [base, r] : resolved_) {
      if (!r.stale && !r.write_back->pending) continue;
      const uint32_t element = ResolveTexelBytes(r.image.format);
      const uint64_t bytes = uint64_t(r.pitch) * ((r.y + r.height + 31) & ~31u) * element;
      if (base < end && begin < base + bytes) {
        // Late: the texture reads what memory holds, this resolve of a frame or so before, while its new write lands
        // once its batch has run. Only when memory holds this resolve: else it waits as below.
        if (late_resolve_reads_ && r.write_back->landed.load(std::memory_order_acquire) == r.Signature()) {
          if (r.stale) QueueWriteBack(base, r);
          continue;
        }
        ++stats_.resolve_read_waits;
        const uint64_t start = Diagnosing() ? ClockNow() : 0;
        const bool flushes = !r.stale && r.write_back->pending.load(std::memory_order_acquire) &&
                             r.pending_batch == current_ && batch_open_;
        if (r.stale) {
          WriteBackResolved(base, r);
        } else {
          WaitPendingWriteBack(r);
        }
        if (Diagnosing()) {
          ReadWait& wait = read_waits_[{base, begin}];
          ++wait.count, wait.flushes += flushes, wait.ns += ClockNs(ClockNow() - start);
        }
      }
    }
  });
  // For diagnostics (a texture's miss over a GPU source): what guest memory holds of the resolve there.
  textures_->SetSourceState([this](uint32_t base) -> uint32_t {
    const auto it = resolved_.find(base);
    if (it == resolved_.end()) return 0;
    const Resolved& r = it->second;
    if (r.stale) return 1;
    if (r.write_back->pending.load(std::memory_order_acquire)) return 2;
    return r.write_back->landed.load(std::memory_order_acquire) == r.Signature() ? 3 : 4;
  });
  textures_->SetRecorder([this] {
    VkCommandBuffer cb = Record();
    EndRendering();  // transfers and barriers are recorded outside rendering
    cb = Record();
    GpuMark(batch(), cb, kGpuTextureCopies);
    return cb;
  });
  // Textures of a resolve's exact size sample its image in place (no copy); copies out of it find it in
  // TRANSFER_SRC_OPTIMAL whatever sampled it before.
  textures_->SetSourceView([this](const TextureCache::GpuSource& s, VkFormat format, VkComponentMapping components) {
    return SourceView(s.base, s.image, format, components);
  });
  textures_->SetSourceForCopy([this](const TextureCache::GpuSource& s) {
    SourceLayout(s.base, s.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  });
  textures_->SetDepthWords(
      [this](const TextureCache::GpuSource& s, uint32_t width, uint32_t height) { return PrepareDepthWords(s, width, height); },
      [this](VkCommandBuffer cb, const TextureCache::GpuSource& s, VkImage image, uint32_t width, uint32_t height) {
        RecordDepthWords(cb, s, image, width, height);
      });
  // Texture sets: allocated per draw, each batch's pool reset once the batch has run.
  VkDescriptorPoolSize draw_sizes[] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kDrawDescriptors}, {VK_DESCRIPTOR_TYPE_SAMPLER, kDrawDescriptors}};
  VkDescriptorPoolCreateInfo draw_pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  draw_pool_info.maxSets = kDrawSets;
  draw_pool_info.poolSizeCount = 2;
  draw_pool_info.pPoolSizes = draw_sizes;
  for (Batch& b : batches_) {
    if (f.vkCreateDescriptorPool(d, &draw_pool_info, nullptr, &b.draw_pool) != VK_SUCCESS) return Fail("texture descriptor pool");
  }

  // Guest memory for the shaders: a copy in video memory, its pages filled from each batch's staging buffer (copied
  // on the CPU at the flush) as draws fetch them. Not imported into the device (VK_EXT_external_memory_host): the
  // title's own code ran ~1.4x slower on imported memory (measured in game on the same route). Without video memory
  // for it: imported in place, or else a mirror copied before each draw.
  vram_guest_on_ = CreateBuffer(device_, mirror_bytes_, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, vram_guest_);
  shared_memory_imported_ = !vram_guest_on_ && ImportGuestMemory();
  if (!shared_memory_imported_ && !vram_guest_on_ && !CreateBuffer(device_, mirror_bytes_, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, shared_memory_)) {
    return Fail("guest memory buffer");
  }
  // Descriptor sets, written once: dynamic offsets select each draw's constants.
  VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2},
                                  {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, SpirvShaderTranslator::kConstantBufferCount * kBatches}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 2 + kBatches;
  pool_info.poolSizeCount = 2;
  pool_info.pPoolSizes = sizes;
  if (f.vkCreateDescriptorPool(d, &pool_info, nullptr, &pool_) != VK_SUCCESS) return Fail("descriptor pool");
  VkDescriptorSetLayout to_allocate[2 + kBatches] = {shared_layout_, empty_layout_};
  for (uint32_t i = 0; i < kBatches; ++i) to_allocate[2 + i] = constants_layout_;
  VkDescriptorSet allocated[2 + kBatches];
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = pool_;
  alloc.descriptorSetCount = 2 + kBatches;
  alloc.pSetLayouts = to_allocate;
  if (f.vkAllocateDescriptorSets(d, &alloc, allocated) != VK_SUCCESS) return Fail("descriptor sets");
  shared_set_ = allocated[0];
  empty_set_ = allocated[1];
  for (uint32_t i = 0; i < kBatches; ++i) batches_[i].constants_set = allocated[2 + i];
  VkDescriptorBufferInfo shared_info{vram_guest_on_ ? vram_guest_.buffer : shared_memory_.buffer, 0, VK_WHOLE_SIZE};
  const VkWriteDescriptorSet shared_write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, shared_set_, 0, 0, 1,
                                          VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &shared_info, nullptr};
  f.vkUpdateDescriptorSets(d, 1, &shared_write, 0, nullptr);
  // The memexport store logs: a region a batch, in video memory (read back at each batch's end).
  if (!CreateMemExportLog(kMemExportLogFirstDwords)) return Fail("memexport log buffer");
  if (vram_guest_on_ && !MemExportApplyPass()) return false;
  // Each batch's rings: constants and indices of every draw until the next flush, small at first (see GrowRing).
  for (Batch& b : batches_) {
    if (!SizeBatchRings(b)) return Fail("buffers");
  }

  // The batches: a command buffer and a fence each; the completion thread that waits for them.
  VkCommandPoolCreateInfo batch_pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  batch_pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  batch_pool.queueFamilyIndex = device_.queue_family();
  VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  if (f.vkCreateCommandPool(d, &batch_pool, nullptr, &batch_pool_) != VK_SUCCESS) return Fail("batch objects");
  VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
  queries.queryCount = 4 * kBatches;  // a batch's start and end, its upload's start and end
  if (f.vkCreateQueryPool(d, &queries, nullptr, &timestamps_) != VK_SUCCESS) timestamps_ = VK_NULL_HANDLE;
  queries.queryCount = kGpuMarks * kBatches;
  if (f.vkCreateQueryPool(d, &queries, nullptr, &gpu_marks_) != VK_SUCCESS) gpu_marks_ = VK_NULL_HANDLE;
  if (std::getenv("ANY360_DRAW_TIMING")) {
    queries.queryCount = kDrawTimings * kBatches;
    if (f.vkCreateQueryPool(d, &queries, nullptr, &draw_timing_) != VK_SUCCESS) draw_timing_ = VK_NULL_HANDLE;
  }
  VkQueryPoolCreateInfo occlusion{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  occlusion.queryType = VK_QUERY_TYPE_OCCLUSION;
  occlusion.queryCount = kQueriesPerBatch * kBatches;
  if (f.vkCreateQueryPool(d, &occlusion, nullptr, &query_pool_) != VK_SUCCESS) query_pool_ = VK_NULL_HANDLE;
  for (Batch& b : batches_) {
    if (f.vkCreateFence(d, &fence, nullptr, &b.fence) != VK_SUCCESS) return Fail("batch objects");
    VkCommandBufferAllocateInfo batch_alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    batch_alloc.commandPool = batch_pool_;
    batch_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    batch_alloc.commandBufferCount = 1;
    if (f.vkAllocateCommandBuffers(d, &batch_alloc, &b.cb) != VK_SUCCESS ||
        f.vkAllocateCommandBuffers(d, &batch_alloc, &b.upload_cb) != VK_SUCCESS) {
      return Fail("batch command buffer");
    }
  }
  completer_ = std::thread([this] { Complete(); });
  // Depth/stencil surfaces: D24S8 where the device can attach it (NVIDIA), else D32S8 (AMD); D32S8 when asked for
  // (SetDepthFormat, ANY360_DEPTH_D32S8=1).
  depth_format_ = VK_FORMAT_D32_SFLOAT_S8_UINT;
  const char* forced_d32s8 = std::getenv("ANY360_DEPTH_D32S8");
  if (depth_format_request_ != VK_FORMAT_D32_SFLOAT_S8_UINT && !(forced_d32s8 && *forced_d32s8 == '1')) {
    VkFormatProperties props;
    f.vkGetPhysicalDeviceFormatProperties(device_.physical(), VK_FORMAT_D24_UNORM_S8_UINT, &props);
    if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) depth_format_ = VK_FORMAT_D24_UNORM_S8_UINT;
  }
  // The host viewport's size (Draw): the largest power of two the device's viewports take, at most 16384.
  {
    const VkPhysicalDeviceLimits& limits = device_.properties().limits;
    const uint32_t most = std::min({limits.maxViewportDimensions[0], limits.maxViewportDimensions[1], 16384u});
    viewport_extent_ = most ? 1u << (31 - std::countl_zero(most)) : 4096u;
  }
  {
    VkFormatProperties unorm16{};
    f.vkGetPhysicalDeviceFormatProperties(device_.physical(), VK_FORMAT_R16G16B16A16_UNORM, &unorm16);
    fixed16_storage_ = (unorm16.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) &&
                       device_.storage_image_extended_formats();
    VkFormatProperties uint16{};
    f.vkGetPhysicalDeviceFormatProperties(device_.physical(), VK_FORMAT_R16_UINT, &uint16);
    const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                        VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    storage_1555_ = (uint16.optimalTilingFeatures & needed) == needed && device_.storage_image_extended_formats();
    VkFormatProperties unorm10{};
    f.vkGetPhysicalDeviceFormatProperties(device_.physical(), VK_FORMAT_A2B10G10R10_UNORM_PACK32, &unorm10);
    storage_10_ = (unorm10.optimalTilingFeatures & needed) == needed && device_.storage_image_extended_formats();
  }
  // Host MSAA: the most samples up to the asked count that colour, depth and stencil targets all have.
  {
    const VkPhysicalDeviceLimits& limits = device_.properties().limits;
    const VkSampleCountFlags counts =
        limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts & limits.framebufferStencilSampleCounts;
    uint32_t n = std::bit_floor(std::clamp(msaa_, 1u, 8u));
    while (n > 1 && !(counts & n)) n >>= 1;
    samples_ = VkSampleCountFlagBits(n);
  }
  // The pipeline cache, from the file of an earlier run when it is this device's and driver's (its header says).
  std::vector<uint8_t> cache_data;
  if (!pipeline_cache_path_.empty()) {
    if (FILE* file = std::fopen(pipeline_cache_path_.c_str(), "rb")) {
      std::fseek(file, 0, SEEK_END);
      const long bytes = std::ftell(file);
      std::fseek(file, 0, SEEK_SET);
      if (bytes > 0) {
        cache_data.resize(size_t(bytes));
        if (std::fread(cache_data.data(), 1, cache_data.size(), file) != cache_data.size()) cache_data.clear();
      }
      std::fclose(file);
    }
    VkPipelineCacheHeaderVersionOne header{};
    const VkPhysicalDeviceProperties& p = device_.properties();
    if (cache_data.size() < sizeof(header)) {
      cache_data.clear();
    } else {
      std::memcpy(&header, cache_data.data(), sizeof(header));
      if (header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE || header.vendorID != p.vendorID ||
          header.deviceID != p.deviceID || std::memcmp(header.pipelineCacheUUID, p.pipelineCacheUUID, VK_UUID_SIZE)) {
        cache_data.clear();
      }
    }
  }
  VkPipelineCacheCreateInfo cache_info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
  cache_info.initialDataSize = cache_data.size();
  cache_info.pInitialData = cache_data.data();
  if (f.vkCreatePipelineCache(d, &cache_info, nullptr, &pipeline_cache_) != VK_SUCCESS) {
    cache_info.initialDataSize = 0;
    if (f.vkCreatePipelineCache(d, &cache_info, nullptr, &pipeline_cache_) != VK_SUCCESS) pipeline_cache_ = VK_NULL_HANDLE;
  }
  ProbeHalfCopy();
  LoadRecipes();
  if (async_pipelines_) {
    // A few threads: pipelines come in bursts (a new area), and the title's own threads keep the rest busy.
    const uint32_t threads = std::clamp(std::thread::hardware_concurrency() / 4, 1u, 3u);
    for (uint32_t i = 0; i < threads; ++i) compilers_.emplace_back([this] { CompilePipelines(); });
  }
  return true;
}

void VulkanRenderer::ReadsGuestMemory(uint32_t address, uint32_t bytes) {
  if ((shared_memory_imported_ && !vram_guest_on_) || !bytes || address >= mirror_bytes_) return;
  batch_ranges_.emplace_back(address, uint32_t(std::min<uint64_t>(uint64_t(address) + bytes, mirror_bytes_)));
}

bool VulkanRenderer::ImportGuestMemory() {
  const Functions& f = device_.fn();
  const VkDeviceSize alignment = device_.host_pointer_alignment();
  if (!alignment || !f.vkGetMemoryHostPointerPropertiesEXT || reinterpret_cast<uintptr_t>(physical_) % alignment ||
      mirror_bytes_ % alignment) {
    return false;
  }
  VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
  external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &external};
  info.size = mirror_bytes_;
  info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
               (device_.records_buffer_addresses() ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0);
  if (f.vkCreateBuffer(device_.device(), &info, nullptr, &shared_memory_.buffer) != VK_SUCCESS) return false;
  VkMemoryRequirements req;
  f.vkGetBufferMemoryRequirements(device_.device(), shared_memory_.buffer, &req);
  VkMemoryHostPointerPropertiesEXT host{VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
  if (f.vkGetMemoryHostPointerPropertiesEXT(device_.device(), VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, physical_,
                                            &host) != VK_SUCCESS) {
    DestroyBuffer(device_, shared_memory_);
    return false;
  }
  const uint32_t types = host.memoryTypeBits & req.memoryTypeBits;
  VkImportMemoryHostPointerInfoEXT import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT};
  import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
  import.pHostPointer = physical_;
  VkMemoryAllocateFlagsInfo address{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
  address.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
  if (device_.records_buffer_addresses()) import.pNext = &address;
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import};
  alloc.allocationSize = mirror_bytes_;
  alloc.memoryTypeIndex = types ? uint32_t(std::countr_zero(types)) : UINT32_MAX;
  const Device::BindingLabel label(device_, "guest memory mirror %llu B", static_cast<unsigned long long>(mirror_bytes_));
  if (alloc.memoryTypeIndex == UINT32_MAX ||
      f.vkAllocateMemory(device_.device(), &alloc, nullptr, &shared_memory_.memory) != VK_SUCCESS ||
      f.vkBindBufferMemory(device_.device(), shared_memory_.buffer, shared_memory_.memory, 0) != VK_SUCCESS) {
    DestroyBuffer(device_, shared_memory_);
    return false;
  }
  device_.RecordBuffer(shared_memory_.buffer, mirror_bytes_);
  shared_memory_.size = mirror_bytes_;
  return true;
}

namespace {
thread_local bool t_writing_guest_memory = false;
// Marks the calling thread as the renderer writing guest memory for its lifetime (its watched writes are not the CPU's).
struct WritingGuestMemoryScope {
  bool was = t_writing_guest_memory;
  WritingGuestMemoryScope() { t_writing_guest_memory = true; }
  ~WritingGuestMemoryScope() { t_writing_guest_memory = was; }
};
}  // namespace

VkFormat ColorTargetFormat(uint32_t color_format) {
  switch (color_format) {
    case 0: return VK_FORMAT_R8G8B8A8_UNORM;            // k_8_8_8_8
    case 1: return VK_FORMAT_R8G8B8A8_UNORM;            // k_8_8_8_8_GAMMA (gamma applied in the shader)
    case 2: case 10: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;  // k_2_10_10_10 (and AS_10_10_10_10)
    case 3: case 12: return VK_FORMAT_R16G16B16A16_SFLOAT;   // k_2_10_10_10_FLOAT (and AS_16_16_16_16)
    case 4: return VK_FORMAT_R16G16_SNORM;              // k_16_16: -32...32 scaled to -1...1 by the exponent bias
    case 5: return VK_FORMAT_R16G16B16A16_SNORM;        // k_16_16_16_16: likewise
    case 6: return VK_FORMAT_R16G16_SFLOAT;             // k_16_16_FLOAT
    case 7: return VK_FORMAT_R16G16B16A16_SFLOAT;       // k_16_16_16_16_FLOAT
    case 14: return VK_FORMAT_R32_SFLOAT;               // k_32_FLOAT
    case 15: return VK_FORMAT_R32G32_SFLOAT;            // k_32_32_FLOAT
    default: return VK_FORMAT_UNDEFINED;
  }
}

namespace {
bool Is64bpp(uint32_t color_format) { return color_format == 5 || color_format == 7 || color_format == 15; }
// The unsigned integer format of a colour target format's size (views of either alias the same texels).
VkFormat BitsFormat(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_R16G16_SNORM:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R32_SFLOAT:
      return VK_FORMAT_R32_UINT;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R16G16B16A16_SNORM:
    case VK_FORMAT_R32G32_SFLOAT:
      return VK_FORMAT_R32G32_UINT;
    default:
      return VK_FORMAT_UNDEFINED;
  }
}
}  // namespace

VulkanRenderer::Surface* VulkanRenderer::GetSurface(const SurfaceKey& requested) {
  // The AS_ formats are the same EDRAM data as their base format (the reference's GetBaseColorFormat):
  // k_2_10_10_10_AS_10_10_10_10 is k_2_10_10_10, k_2_10_10_10_FLOAT_AS_16_16_16_16 is k_2_10_10_10_FLOAT. One
  // surface for both, or what a title draws as one is not there when it resolves or draws as the other.
  // k_8_8_8_8_GAMMA is k_8_8_8_8's bytes too (the shader applies the gamma): Call of Duty: Black Ops draws its scene
  // as one and resolves it as the other, which read an empty surface (a black screen).
  SurfaceKey key = requested;
  if (!key.depth && key.format == 1) key.format = 0;
  if (!key.depth && key.format == 10) key.format = 2;
  if (!key.depth && key.format == 12) key.format = 3;
  auto& slot = surfaces_[key];
  if (slot) return slot->image.image ? slot.get() : nullptr;
  slot = std::make_unique<Surface>();
  slot->key = key;
  EdramChanged();
  // A colour surface made over EDRAM that depth was written to holds the depth words (SyncDepthIntoColour).
  slot->depth_over_row = key.depth ? SIZE_MAX : 0;
  // A depth surface made over EDRAM a colour surface wrote holds its words (SyncColourIntoDepth).
  slot->colour_over_row = key.depth ? 0 : SIZE_MAX;
  // A 32-bit colour surface made over EDRAM a colour surface of another format wrote holds its words
  // (SyncFormatsIntoColour).
  slot->format_over_row = key.depth || Is64bpp(key.format) ? SIZE_MAX : 0;
  const VkFormat format = key.depth ? depth_format_ : ColorTargetFormat(key.format);
  if (format == VK_FORMAT_UNDEFINED || key.pitch == 0 || key.base >= 2048) return nullptr;
  // The rows the surface can span: all of EDRAM's (2048 tiles of 80x16 samples at 32 bpp), whatever its base. A
  // surface whose rows run past tile 2048 still has them (the console wraps its addressing back to tile 0); here they
  // are the surface's own, aliasing no other surface. Fable II draws its depth pre-pass at tile 1008 of a 2X 1120x720
  // target (1260 tiles, colour masked off): cut at the end of EDRAM, its depth stopped at row 592 and the shadow
  // mask built from it was flat below.
  const uint32_t tiles_per_row = (key.pitch + 79) / 80 * (!key.depth && Is64bpp(key.format) ? 2 : 1);
  const uint32_t height = std::min<uint32_t>(4096, 2048 / tiles_per_row * 16);
  if (!height) return nullptr;
  // Host pixels: the resolution scale's along each axis (the key stays in guest samples).
  // Colour surfaces are also sampled: the gamma pass reads the presented frame from its surface.
  // Depth surfaces too: depth resolves read them on the GPU.
  const VkImageUsageFlags usage = (key.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                             : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) | VK_IMAGE_USAGE_SAMPLED_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const VkImageAspectFlags aspect =
      key.depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  // With host MSAA, a colour surface also takes an integer view (resolves of one sample).
  const VkFormat alias = !key.depth && samples_ > VK_SAMPLE_COUNT_1_BIT ? BitsFormat(format) : VK_FORMAT_UNDEFINED;
  if (!CreateImage2D(device_, key.pitch * scale_, height * scale_, format, usage, aspect, slot->image,
                     VK_SAMPLE_COUNT_1_BIT, alias)) {
    DestroyImage(device_, slot->image);
    return nullptr;
  }
  slot->bits_alias = alias != VK_FORMAT_UNDEFINED;
  // Host MSAA: draws render into a multisampled image, resolved into this one when it is read.
  if (samples_ > VK_SAMPLE_COUNT_1_BIT && !CreateSamples(*slot)) {
    DestroyImage(device_, slot->image);
    return nullptr;
  }
  ++stats_.render_targets;
  // Zeros, as the console's EDRAM holds before anything is drawn there, rather than what video memory held before:
  // a title that blends over a target, or reads it, before its first clear showed that as flickering colours.
  {
    EndRendering();
    const VkCommandBuffer cb = Record();
    const Functions& f = device_.fn();
    VkImageSubresourceRange range{aspect, 0, 1, 0, 1};
    for (const bool samples : {false, true}) {
      Image& image = samples ? slot->ms : slot->image;
      VkImageLayout& layout = samples ? slot->ms_layout : slot->layout;
      if (!image.image) continue;
      Transition(cb, image, layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, aspect);
      if (key.depth) {
        const VkClearDepthStencilValue zero{0.0f, 0};
        f.vkCmdClearDepthStencilImage(cb, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
      } else {
        const VkClearColorValue zero{};
        f.vkCmdClearColorImage(cb, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
      }
    }
    // The clears before whatever writes or reads the image next (a copy into it in the same layout gets no
    // transition, so no barrier of its own).
    {
      VkMemoryBarrier2 cleared{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
      cleared.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
      cleared.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      cleared.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      cleared.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
      VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      dependency.memoryBarrierCount = 1;
      dependency.pMemoryBarriers = &cleared;
      f.vkCmdPipelineBarrier2(cb, &dependency);
    }
  }
  // Its EDRAM group: same pitch, format and kind, bases a whole number of tile rows apart.
  {
    const std::array<uint32_t, 4> group_key = {key.pitch, key.format, key.depth, key.base % tiles_per_row};
    std::unique_ptr<EdramGroup>& group = edram_groups_[group_key];
    if (!group) {
      group = std::make_unique<EdramGroup>();
      const size_t rows = 2048 / tiles_per_row + 2;
      group->version.assign(rows, 0);
      group->writer.assign(rows, nullptr);
    }
    slot->group = group.get();
    slot->row0 = key.base / tiles_per_row;
    slot->have.assign(std::min<size_t>(height / 16, group->version.size() - slot->row0), 0);
    if (++group->members == 2) {
      // Shared from now on: what each surface already holds is the EDRAM's (the first to hold a row has it).
      for (auto& [other_key, other] : surfaces_) {
        if (!other || other.get() == slot.get() || other->group != group.get()) continue;
        for (size_t i = 0; i < other->have.size(); ++i) {
          const size_t row = other->row0 + i;
          if (group->writer[row]) continue;
          group->writer[row] = other.get();
          group->version[row] = ++edram_version_;
          other->have[i] = group->version[row];
        }
      }
    }
  }
  return slot.get();
}

void VulkanRenderer::MarkWritten(Surface* s, int32_t top, int32_t bottom, uint64_t version) {
  EdramGroup& g = *s->group;
  const int32_t row_height = 16 * int32_t(scale_);
  const int32_t first = std::max(top, 0) / row_height;
  const int32_t last = std::min((std::max(bottom, 0) + row_height - 1) / row_height, int32_t(s->have.size()));
  if (first >= last) return;
  ++stats_.edram_marks;
  if (s->marked_epoch == edram_epoch_ && s->marked_changes == g.changes && first >= s->marked_first && last <= s->marked_last) {
    ++stats_.edram_marks_skipped;
    return;
  }
  {
    // One write: every row it covers gets the same new version.
    if (!version) version = ++edram_version_;
    const size_t row = s->row0 + size_t(first), rows = size_t(last - first);
    std::fill_n(g.version.begin() + ptrdiff_t(row), rows, version);
    std::fill_n(g.writer.begin() + ptrdiff_t(row), rows, s);
    std::fill_n(s->have.begin() + first, rows, version);
    ++g.changes;
  }
  s->marked_first = first, s->marked_last = last;
  if (!s->key.depth && Is64bpp(s->key.format)) {
    EdramChanged();
    s->marked_epoch = edram_epoch_, s->marked_changes = g.changes;
    return;
  }
  if (s->neighbours_of != surfaces_.size()) {
    const uint32_t tiles_per_row = (s->key.pitch + 79) / 80;
    s->neighbours.clear();
    for (auto& [key, other] : surfaces_) {
      if (other && other.get() != s && key.pitch == s->key.pitch && key.base % tiles_per_row == s->key.base % tiles_per_row) {
        s->neighbours.push_back(other.get());
      }
    }
    s->neighbours_of = surfaces_.size();
  }
  for (Surface* other : s->neighbours) {
    const int64_t from = int64_t(s->row0) + first - other->row0, to = int64_t(s->row0) + last - other->row0;
    if (to <= 0 || from >= int64_t(other->have.size())) continue;
    if (other->group) ++other->group->changes;
    const size_t row = size_t(std::max<int64_t>(from, 0));
    if (s->key.depth) {
      // The colour surfaces of this pitch over these tile rows read the depth words from now on (SyncDepthIntoColour).
      if (!other->key.depth) other->depth_over_row = std::min(other->depth_over_row, row);
    } else if (other->key.depth) {
      // The depth surfaces of this pitch over these tile rows read the colour words from now on (SyncColourIntoDepth).
      other->colour_over_row = std::min(other->colour_over_row, row);
    } else if (other->group != s->group && !Is64bpp(other->key.format)) {
      // The 32-bit colour surfaces of other formats (or of depth words) over these tile rows read these words from now
      // on (SyncFormatsIntoColour).
      other->format_over_row = std::min(other->format_over_row, row);
    }
  }
  s->marked_epoch = edram_epoch_, s->marked_changes = g.changes;
}

bool VulkanRenderer::ClearRects(VkCommandBuffer cb, const Surface& d, const float value[4], uint32_t stencil,
                                const std::vector<VkClearRect>& rects) {
  const VkPipeline pipeline = clear_draw_ && rects.size() >= clear_draw_min_rects_ ? ClearPipeline(d.image.format) : VK_NULL_HANDLE;
  if (!pipeline) return false;
  const Functions& f = device_.fn();
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  f.vkCmdPushConstants(cb, clear_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, value);
  if (d.key.depth) f.vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, stencil);
  const float depth = d.key.depth ? value[0] : 0.0f;
  const VkViewport vp{0, 0, float(d.image.width), float(d.image.height), depth, depth};
  f.vkCmdSetViewport(cb, 0, 1, &vp);
  for (const VkClearRect& r : rects) {
    f.vkCmdSetScissor(cb, 0, 1, &r.rect);
    f.vkCmdDraw(cb, 3, 1, 0, 0);
  }
  recorded_.valid = false;  // its pipeline and static state replaced what the draws had bound
  stats_.edram_clear_draws += rects.size();
  return true;
}

void VulkanRenderer::ClearColourOverDepth(Surface& colour, int32_t left, int32_t top, int32_t right, int32_t bottom,
                                          uint32_t word, const Surface* skip) {
  if (colour.key.depth || Is64bpp(colour.key.format)) return;
  EdramChanged();
  // The EDRAM tiles (80 x 16 samples at 32 bpp) the clear covers whole: columns [c0, c1) of tile rows [r0, r1), the
  // last column whole when the clear reaches the end of the row.
  const int32_t pitch = int32_t(colour.key.pitch), colour_tiles = (pitch + 79) / 80;
  const int32_t c0 = (std::max(left, 0) + 79) / 80, c1 = right >= pitch ? colour_tiles : right / 80;
  const int32_t r0 = (std::max(top, 0) + 15) / 16, r1 = bottom / 16;
  if (c0 >= c1 || r0 >= r1) return;
  const int64_t colour_base = colour.key.base;
  const int64_t first_tile = colour_base + int64_t(r0) * colour_tiles + c0;
  const int64_t last_tile = colour_base + int64_t(r1 - 1) * colour_tiles + c1;  // one past
  const int32_t sc = int32_t(scale_), row_height = 16 * sc;
  const size_t colour_depth_over = colour.depth_over_row;
  bool carried = false;
  std::vector<std::pair<Surface*, int32_t>> taken;  // (surface, the first host row of a tile row it holds after the clear)
  // Whether nothing over an EDRAM tile row was newer than what `s` held of it before the clear.
  auto held_newest = [&](const Surface& s, size_t i) {
    const size_t row = s.row0 + i;
    const uint32_t tiles = (s.key.pitch + 79) / 80;
    for (const auto& [key, other] : surfaces_) {
      if (!other || !other->group || key.pitch != s.key.pitch || key.base % tiles != s.key.base % tiles) continue;
      if (row < other->group->version.size() && other->group->version[row] > s.have[i]) return false;
    }
    return true;
  };
  struct Run {
    int64_t row, rows, column0, column1;
  };
  std::vector<Run> runs;
  std::vector<VkClearRect> rects;
  for (auto& [key, d] : surfaces_) {
    if (!d || d.get() == skip || d.get() == &colour || !d->image.image) continue;
    // Colour surfaces of other pitches or formats (their own groups) too, where a host texel is the EDRAM word's
    // bytes (k_8_8_8_8: R in the low byte; k_2_10_10_10: R in the low bits) and drawn as one image.
    const bool into_colour = !key.depth;
    if (into_colour && (d->group == colour.group || d->use_views || d->views.image ||
                        (d->image.format != VK_FORMAT_R8G8B8A8_UNORM && d->image.format != VK_FORMAT_A2B10G10R10_UNORM_PACK32))) {
      continue;
    }
    const int64_t depth_tiles = (int64_t(key.pitch) + 79) / 80;
    const int64_t depth_rows = int64_t(d->image.height) / row_height;
    const int64_t depth_base = key.base, depth_end = depth_base + depth_rows * depth_tiles;
    if (depth_end <= first_tile || depth_base >= last_tile) continue;
    // Its tile rows' runs of columns the clear covers, as rectangles (tile rows with the same run joined).
    runs.clear();
    auto add = [&](int64_t tile0, int64_t tile1) {  // tiles [tile0, tile1) of EDRAM, all of them the clear's
      tile0 = std::max(tile0, depth_base), tile1 = std::min(tile1, depth_end);
      while (tile0 < tile1) {
        const int64_t row = (tile0 - depth_base) / depth_tiles, column0 = (tile0 - depth_base) % depth_tiles;
        const int64_t column1 = std::min(depth_tiles, column0 + (tile1 - tile0));
        if (!runs.empty() && runs.back().row + runs.back().rows == row && runs.back().column0 == column0 &&
            runs.back().column1 == column1) {
          ++runs.back().rows;
        } else {
          runs.push_back({row, 1, column0, column1});
        }
        tile0 += column1 - column0;
      }
    };
    // A clear across the colour's whole width covers one run of EDRAM tiles: at most three rectangles here (a part of
    // a tile row, whole rows, a part of a row) whatever the two pitches; one narrower, a run each of its tile rows.
    if (c0 == 0 && c1 == colour_tiles) {
      add(first_tile, last_tile);
    } else {
      for (int64_t r = r0; r < r1; ++r) add(colour_base + r * colour_tiles + c0, colour_base + r * colour_tiles + c1);
    }
    // The rectangles in host pixels, and the box around them.
    rects.clear();
    int32_t box[4] = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
    for (const Run& run : runs) {
      const int32_t x = int32_t(run.column0) * 80 * sc;
      const int32_t x_end = std::min({int32_t(run.column1) * 80 * sc, int32_t(key.pitch) * sc, int32_t(d->image.width)});
      const int32_t y = int32_t(run.row) * row_height;
      const int32_t y_end = std::min(int32_t(run.row + run.rows) * row_height, int32_t(d->image.height));
      if (x_end <= x || y_end <= y) continue;
      rects.push_back({{{x, y}, {uint32_t(x_end - x), uint32_t(y_end - y)}}, 0, 1});
      box[0] = std::min(box[0], x), box[1] = std::min(box[1], y), box[2] = std::max(box[2], x_end), box[3] = std::max(box[3], y_end);
    }
    if (rects.empty()) continue;
    // Its samples into its rows (none kept for rows a rectangle covers whole: nothing of them is left), then one pass
    // over the box that keeps what it holds and clears the rectangles in it. Not synced with its group first: an idle
    // surface would copy every row others wrote since it was last used. A rectangle over whole rows needs nothing it
    // held; one over part of a row is cleared in its own rows but not marked written below (the rest of such a row is
    // what this surface held, not EDRAM's: its group keeps its own newer rows there, a clear's edge at most).
    auto whole = [&](const VkClearRect& r) {
      return r.rect.offset.x == 0 && int32_t(r.rect.extent.width) >= std::min(int32_t(key.pitch) * sc, int32_t(d->image.width));
    };
    for (const VkClearRect& r : rects) {
      DropSamples(*d, r.rect.offset.y, r.rect.offset.y + int32_t(r.rect.extent.height), whole(r));
    }
    EndRendering();
    const VkCommandBuffer cb = Record();
    if (into_colour) {
      // The word as this surface's channels: exact (k / 255 and k / 1023 round back to k).
      VkClearAttachment clear{};
      clear.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
      float* c = clear.clearValue.color.float32;
      if (d->image.format == VK_FORMAT_R8G8B8A8_UNORM) {
        for (uint32_t i = 0; i < 4; ++i) c[i] = float((word >> (8 * i)) & 0xFF) / 255.0f;
      } else {
        for (uint32_t i = 0; i < 3; ++i) c[i] = float((word >> (10 * i)) & 0x3FF) / 1023.0f;
        c[3] = float(word >> 30) / 3.0f;
      }
      Transition(cb, d->image, d->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      attachment.imageView = d->image.view;
      attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
      rendering.renderArea = {{box[0], box[1]}, {uint32_t(box[2] - box[0]), uint32_t(box[3] - box[1])}};
      rendering.layerCount = 1;
      rendering.colorAttachmentCount = 1;
      rendering.pColorAttachments = &attachment;
      device_.fn().vkCmdBeginRendering(cb, &rendering);
      if (!ClearRects(cb, *d, c, 0, rects)) {
        device_.fn().vkCmdClearAttachments(cb, 1, &clear, uint32_t(rects.size()), rects.data());
      }
      device_.fn().vkCmdEndRendering(cb);
      ++stats_.edram_colour_clears_into_colour;
    }
    if (!into_colour) {
      const VkImageAspectFlags aspects = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
      Transition(cb, d->image, d->layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, aspects);
      VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      attachment.imageView = d->image.view;
      attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
      attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
      rendering.renderArea = {{box[0], box[1]}, {uint32_t(box[2] - box[0]), uint32_t(box[3] - box[1])}};
      rendering.layerCount = 1;
      rendering.pDepthAttachment = rendering.pStencilAttachment = &attachment;
      // The word as this surface's depth and stencil (as RB_DEPTH_CLEAR is read: D24FS8 holds float24).
      VkClearAttachment clear{};
      clear.aspectMask = aspects;
      clear.clearValue.depthStencil = {ClearDepth(key.format ? Float20e4ToFloat(word >> 8) : float(word >> 8) / float(0xFFFFFF)),
                                       word & 0xFF};
      device_.fn().vkCmdBeginRendering(cb, &rendering);
      const float value[4] = {clear.clearValue.depthStencil.depth, 0, 0, 0};
      if (!ClearRects(cb, *d, value, clear.clearValue.depthStencil.stencil, rects)) {
        device_.fn().vkCmdClearAttachments(cb, 1, &clear, uint32_t(rects.size()), rects.data());
      }
      device_.fn().vkCmdEndRendering(cb);
      ++stats_.edram_colour_clears_into_depth;
    }
    int32_t* w = d->written;
    w[0] = std::min(w[0], box[0]), w[1] = std::min(w[1], box[1]), w[2] = std::max(w[2], box[2]), w[3] = std::max(w[3], box[3]);
    stats_.edram_colour_clear_rects += uint32_t(rects.size());
    carried = true;
    // Rows it took whole (all its tiles) it holds; rows it took in part too when it held the rest of them as they are.
    if (d->group) {
      for (const VkClearRect& r : rects) {
        const bool all = whole(r);
        for (int32_t y = r.rect.offset.y; y < r.rect.offset.y + int32_t(r.rect.extent.height); y += row_height) {
          const size_t i = size_t(y / row_height);
          if (i >= d->have.size()) break;
          if (all || held_newest(*d, i)) taken.push_back({d.get(), y});
        }
      }
    }
  }
  if (!carried) return;
  // One write of one word: every surface that took it holds it at the same version, the cleared colour too, whatever
  // order they were visited in. None is converted from another, whose host format may not hold the word (a float24
  // depth in D24).
  const uint64_t version = ++edram_version_;
  for (const auto& [s, y] : taken) MarkWritten(s, y, y + row_height, version);
  if (colour.group && c0 == 0 && c1 == colour_tiles) {
    for (int32_t r = r0; r < r1 && size_t(r) < colour.have.size(); ++r) {
      if (colour.group->writer[colour.row0 + size_t(r)] == &colour) MarkWritten(&colour, r * row_height, (r + 1) * row_height, version);
    }
  }
  // The cleared colour holds the same word: a depth surface of its pitch marked over it above has nothing to convert.
  colour.depth_over_row = colour_depth_over;
  EdramChanged();
  target_memo_.valid = false;
}

bool VulkanRenderer::SyncAliases(Surface& s, int32_t skip_top, int32_t skip_bottom, int32_t need_bottom) {
  const bool from_depth = (DepthOver(&s, need_bottom) && SyncDepthIntoColour(s, need_bottom, skip_top, skip_bottom)) |
                          (ColourOver(&s, need_bottom) && SyncColourIntoDepth(s, need_bottom, skip_top, skip_bottom)) |
                          (FormatOver(&s, need_bottom) && SyncFormatsIntoColour(s, need_bottom, skip_top, skip_bottom));
  if (!GroupNewer(&s, need_bottom)) return from_depth;
  EdramChanged();
  EdramGroup& g = *s.group;
  const Functions& f = device_.fn();
  const VkImageAspectFlags aspect =
      s.key.depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  const int32_t row_height = 16 * int32_t(scale_);
  bool copied = false;
  // Runs of tile rows another surface wrote last above `need_bottom`, each copied whole from it (it held the rest of
  // each row when it wrote: every write is preceded by this). The rows below stay older here until a draw or a read
  // reaches them.
  const size_t needed = RowsAbove(s, need_bottom);
  for (size_t i = 0; i < needed;) {
    const size_t row = s.row0 + i;
    Surface* writer = g.writer[row];
    const bool overwritten = int32_t(i) * row_height >= skip_top && int32_t(i + 1) * row_height <= skip_bottom;
    if (!(g.version[row] > s.have[i] && writer && writer != &s) || overwritten) {
      ++i;
      continue;
    }
    size_t end = i + 1;
    while (end < needed && g.writer[s.row0 + end] == writer && g.version[s.row0 + end] > s.have[end] &&
           !(int32_t(end) * row_height >= skip_top && int32_t(end + 1) * row_height <= skip_bottom)) {
      ++end;
    }
    const int32_t top = int32_t(i) * row_height, rows = int32_t(end - i) * row_height;
    const int32_t source_top = int32_t(row - writer->row0) * row_height;
    const int32_t height = std::min({rows, int32_t(s.image.height) - top, int32_t(writer->image.height) - source_top});
    const int32_t width = int32_t(std::min(s.image.width, writer->image.width));
    if (height > 0 && width > 0 && AliasLayers(s, *writer, top, source_top, width, height)) {
      ++stats_.edram_alias_copies;
      copied = true;
    } else if (height > 0 && width > 0) {
      // Between single-sample images: the writer's samples resolved over the rows (it keeps them), this one's dropped
      // (resolved first: nothing lost) when it has any.
      DropSamples(s, top, top + height, width >= int32_t(s.image.width));
      EndRendering();
      const VkCommandBuffer cb = Record();
      ResolveSamples(cb, *writer, 0, source_top, width, source_top + height);
      if (!(s.key.depth && RowsCopyDraw(cb, s, *writer, top, source_top, uint32_t(width), uint32_t(height)))) {
        Transition(cb, writer->image, writer->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, aspect);
        Transition(cb, s.image, s.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, aspect);
        VkImageCopy region{};
        region.srcSubresource = region.dstSubresource = {aspect, 0, 0, 1};
        region.srcOffset = {0, source_top, 0};
        region.dstOffset = {0, top, 0};
        region.extent = {uint32_t(width), uint32_t(height), 1};
        f.vkCmdCopyImage(cb, writer->image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.image.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      }
      int32_t* w = s.written;
      w[0] = std::min(w[0], 0), w[1] = std::min(w[1], top), w[2] = std::max(w[2], width), w[3] = std::max(w[3], top + height);
      ++stats_.edram_alias_copies;
      copied = true;
    }
    for (size_t j = i; j < end; ++j) s.have[j] = g.version[s.row0 + j];
    i = end;
  }
  if (copied) target_memo_.valid = false;
  return copied || from_depth;
}

bool VulkanRenderer::AliasLayers(Surface& s, Surface& writer, int32_t top, int32_t source_top, int32_t width,
                                 int32_t height) {
  if (!s.views.image || !writer.views.image || s.views.format != writer.views.format) return false;
  const int32_t sc = int32_t(scale_), pixel_rows = 2 * sc;
  if (width < int32_t(s.image.width) || width > int32_t(writer.image.width) || top % pixel_rows || source_top % pixel_rows ||
      height % pixel_rows) {
    return false;
  }
  if (writer.StaleViews() && writer.views_stale[0] < source_top + height && writer.views_stale[1] > source_top) return false;
  // What this one's layers hold newer after the copy: none of it newer in its rows.
  const int32_t drawn[4] = {std::min(s.drawn[0], 0), std::min(s.drawn[1], top), std::max(s.drawn[2], width),
                            std::max(s.drawn[3], top + height)};
  if (s.StaleViews() && s.views_stale[0] < drawn[3] && s.views_stale[1] > drawn[1]) return false;
  EndRendering();
  const VkCommandBuffer cb = Record();
  GpuMark(batch(), cb, kGpuSampleResolves);
  const Functions& f = device_.fn();
  VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &barrier;
  f.vkCmdPipelineBarrier2(cb, &dependency);
  const VkImageAspectFlags aspect =
      s.key.depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  if (!(s.key.depth && DepthStencilCopy(cb, s, writer, top / pixel_rows * sc, source_top / pixel_rows * sc, uint32_t(width),
                                         uint32_t(height / pixel_rows * sc)))) {
  Transition(cb, writer.views, writer.views_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, aspect);
  Transition(cb, s.views, s.views_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, aspect);
  // A layer's host rows are the pixel rows times the scale; both layers in one region.
  VkImageCopy region{};
  region.srcSubresource = region.dstSubresource = {aspect, 0, 0, 2};
  region.srcOffset = {0, source_top / pixel_rows * sc, 0};
  region.dstOffset = {0, top / pixel_rows * sc, 0};
  region.extent = {uint32_t(width), uint32_t(height / pixel_rows * sc), 1};
  f.vkCmdCopyImage(cb, writer.views.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.views.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  }
  f.vkCmdPipelineBarrier2(cb, &dependency);
  std::copy(drawn, drawn + 4, s.drawn);
  int32_t* w = s.written;
  w[0] = std::min(w[0], 0), w[1] = std::min(w[1], top), w[2] = std::max(w[2], width), w[3] = std::max(w[3], top + height);
  ++stats_.view_alias_copies;
  return true;
}

std::vector<uint32_t> BuildDepthStencilCopyVertexShader();    // depth_stencil_copy_shader.cpp
std::vector<uint32_t> BuildDepthStencilCopyFragmentShader(bool layers);  // depth_stencil_copy_shader.cpp
std::vector<uint32_t> BuildDepthWordsFragmentShader();        // depth_stencil_copy_shader.cpp
std::vector<uint32_t> BuildColourWordsFragmentShader(bool layers);  // depth_stencil_copy_shader.cpp
std::vector<uint32_t> BuildClearFragmentShader(bool depth);   // depth_stencil_copy_shader.cpp
std::vector<uint32_t> BuildDepthStencilViewsLoadFragmentShader(ViewsStencil out);  // depth_stencil_copy_shader.cpp
std::vector<uint32_t> BuildDepthStencilViewsBackFragmentShader(ViewsStencil out);  // depth_stencil_copy_shader.cpp
std::vector<uint32_t> BuildColourViewsCopyFragmentShader(bool into_views);  // depth_stencil_copy_shader.cpp

bool VulkanRenderer::DepthCopyLayouts() {
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  if (!depth_copy_layout_) {
    const VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                      {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout_info.bindingCount = 2;
    layout_info.pBindings = bindings;
    if (f.vkCreateDescriptorSetLayout(d, &layout_info, nullptr, &depth_copy_layout_) != VK_SUCCESS) return false;
    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 12};
    VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &depth_copy_layout_;
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges = &push;
    if (f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &depth_copy_pipeline_layout_) != VK_SUCCESS) return false;
  }
  return true;
}

VkPipeline VulkanRenderer::DepthStencilCopyPipeline(VkFormat format) {
  if (const auto known = depth_copy_pipelines_.find(format); known != depth_copy_pipelines_.end()) return known->second;
  VkPipeline& pipeline = depth_copy_pipelines_[format];
  if (!device_.stencil_export() || !DepthCopyLayouts()) return VK_NULL_HANDLE;
  pipeline = DepthReplacePipeline(format, depth_copy_pipeline_layout_, BuildDepthStencilCopyFragmentShader(true), 0b11);
  return pipeline;
}

VkPipeline VulkanRenderer::DepthWordsPipeline(VkFormat format) {
  if (const auto known = depth_words_pipelines_.find(format); known != depth_words_pipelines_.end()) return known->second;
  VkPipeline& pipeline = depth_words_pipelines_[format];
  if (!depth_words_pipeline_layout_) {
    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 20};
    VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &depth_word_layout_;
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges = &push;
    if (device_.fn().vkCreatePipelineLayout(device_.device(), &pipeline_layout_info, nullptr, &depth_words_pipeline_layout_) !=
        VK_SUCCESS) {
      return VK_NULL_HANDLE;
    }
  }
  pipeline = DepthReplacePipeline(format, depth_words_pipeline_layout_, BuildDepthWordsFragmentShader(), 0);
  return pipeline;
}

VkPipeline VulkanRenderer::ClearPipeline(VkFormat format) {
  if (const auto known = clear_pipelines_.find(format); known != clear_pipelines_.end()) return known->second;
  VkPipeline& pipeline = clear_pipelines_[format];
  if (!clear_pipeline_layout_) {
    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
    VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges = &push;
    if (device_.fn().vkCreatePipelineLayout(device_.device(), &pipeline_layout_info, nullptr, &clear_pipeline_layout_) !=
        VK_SUCCESS) {
      return VK_NULL_HANDLE;
    }
  }
  const bool depth = format == VK_FORMAT_D32_SFLOAT_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT;
  pipeline = DepthReplacePipeline(format, clear_pipeline_layout_, BuildClearFragmentShader(depth), 0, true);
  return pipeline;
}

VkPipeline VulkanRenderer::DepthReplacePipeline(VkFormat format, VkPipelineLayout layout, const std::vector<uint32_t>& fragment,
                                                uint32_t view_mask, bool stencil_reference, bool stencil_bit) {
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  VkShaderModule modules[2] = {};
  const std::vector<uint32_t> code[2] = {BuildDepthStencilCopyVertexShader(), fragment};
  for (uint32_t i = 0; i < 2; ++i) {
    VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module_info.codeSize = code[i].size() * 4;
    module_info.pCode = code[i].data();
    if (f.vkCreateShaderModule(d, &module_info, nullptr, &modules[i]) != VK_SUCCESS) {
      if (modules[0]) f.vkDestroyShaderModule(d, modules[0], nullptr);
      return VK_NULL_HANDLE;
    }
  }
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT, stages[0].module = modules[0], stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, stages[1].module = modules[1], stages[1].pName = "main";
  VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = viewport.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  depth.depthTestEnable = VK_TRUE;
  depth.depthWriteEnable = VK_TRUE;
  depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
  depth.stencilTestEnable = VK_TRUE;
  depth.front = {VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_COMPARE_OP_ALWAYS, 0xFF, 0xFF, 0};
  if (stencil_bit) {  // ViewsStencil::kBit: the stencil alone, under the write mask set with the draw
    depth.depthTestEnable = depth.depthWriteEnable = VK_FALSE;
    depth.front.reference = 0xFF;
  }
  depth.back = depth.front;
  // A colour format: the fragment's colour written as it is, no depth or stencil.
  const bool colour = format != VK_FORMAT_D32_SFLOAT_S8_UINT && format != VK_FORMAT_D24_UNORM_S8_UINT;
  if (colour) depth = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  VkPipelineColorBlendAttachmentState write_all{};
  write_all.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  if (colour) blend.attachmentCount = 1, blend.pAttachments = &write_all;
  const VkDynamicState dynamic[3] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                     stencil_bit ? VK_DYNAMIC_STATE_STENCIL_WRITE_MASK : VK_DYNAMIC_STATE_STENCIL_REFERENCE};
  VkPipelineDynamicStateCreateInfo dynamic_state{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic_state.dynamicStateCount = (stencil_reference || stencil_bit) && !colour ? 3 : 2;
  dynamic_state.pDynamicStates = dynamic;
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering.viewMask = view_mask;
  if (colour) {
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;
  } else {
    rendering.depthAttachmentFormat = rendering.stencilAttachmentFormat = format;
  }
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &vertex_input;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &depth;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamic_state;
  info.layout = layout;
  VkPipeline pipeline = VK_NULL_HANDLE;
  if (f.vkCreateGraphicsPipelines(d, pipeline_cache_, 1, &info, nullptr, &pipeline) != VK_SUCCESS) pipeline = VK_NULL_HANDLE;
  for (VkShaderModule m : modules) f.vkDestroyShaderModule(d, m, nullptr);
  return pipeline;
}

bool VulkanRenderer::DepthStencilCopy(VkCommandBuffer cb, Surface& s, Surface& from, int32_t dest_row, int32_t source_row,
                                      uint32_t width, uint32_t rows) {
  if (!depth_copy_draw_ || !device_.stencil_export() || !rows || !width || !(from.views.usage & VK_IMAGE_USAGE_SAMPLED_BIT)) {
    return false;
  }
  if (!DepthPass()) return false;  // the batch's pool its set comes from
  const VkPipeline pipeline = DepthStencilCopyPipeline(s.views.format);
  if (!pipeline) return false;
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  for (uint32_t i = 0; i < 2; ++i) {
    if (from.views_copy[i]) continue;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = from.views.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = from.views.format;
    vi.subresourceRange = {VkImageAspectFlags(i ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT), 0, 1, 0, 2};
    if (f.vkCreateImageView(d, &vi, nullptr, &from.views_copy[i]) != VK_SUCCESS) return false;
  }
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = batch().depth_pool;
  alloc.descriptorSetCount = 1;
  alloc.pSetLayouts = &depth_copy_layout_;
  if (depth_sets_ + 2 > kDepthSets || f.vkAllocateDescriptorSets(d, &alloc, &set) != VK_SUCCESS) return false;
  depth_sets_ += 2;
  const VkImageAspectFlags aspect = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
  Transition(cb, from.views, from.views_layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, aspect);
  Transition(cb, s.views, s.views_layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, aspect);
  const VkDescriptorImageInfo infos[2] = {{VK_NULL_HANDLE, from.views_copy[0], VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
                                          {VK_NULL_HANDLE, from.views_copy[1], VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}};
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; ++i) {
    writes[i].dstSet = set;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[i].pImageInfo = &infos[i];
  }
  f.vkUpdateDescriptorSets(d, 2, writes, 0, nullptr);
  VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  a.imageView = s.views.view;
  a.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{0, dest_row}, {width, rows}};
  rendering.layerCount = 1;
  rendering.viewMask = 0b11;
  rendering.pDepthAttachment = rendering.pStencilAttachment = &a;
  f.vkCmdBeginRendering(cb, &rendering);
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_copy_pipeline_layout_, 0, 1, &set, 0, nullptr);
  const int32_t shift[2] = {0, source_row - dest_row};
  f.vkCmdPushConstants(cb, depth_copy_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(shift), shift);
  const VkViewport vp{0, 0, float(s.views.width), float(s.views.height), 0, 1};
  f.vkCmdSetViewport(cb, 0, 1, &vp);
  f.vkCmdSetScissor(cb, 0, 1, &rendering.renderArea);
  f.vkCmdDraw(cb, 3, 1, 0, 0);
  f.vkCmdEndRendering(cb);
  recorded_.valid = false;  // its pipeline, set and static state replaced what the draws had bound
  ++stats_.depth_copy_draws;
  return true;
}

bool VulkanRenderer::RowsCopyDraw(VkCommandBuffer cb, Surface& s, Surface& from, int32_t top, int32_t source_top, uint32_t width,
                                  uint32_t height) {
  if (!rows_copy_draw_ || !depth_copy_draw_ || !device_.stencil_export() || !width || !height || s.image.format != from.image.format ||
      !(from.image.usage & VK_IMAGE_USAGE_SAMPLED_BIT)) {
    return false;
  }
  if (!DepthCopyLayouts()) return false;
  VkPipeline& pipeline = rows_copy_pipelines_[s.image.format];
  if (!pipeline) {
    pipeline = DepthReplacePipeline(s.image.format, depth_copy_pipeline_layout_, BuildDepthStencilCopyFragmentShader(false), 0);
    if (!pipeline) return false;
  }
  if (!DepthPass()) return false;
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  for (uint32_t i = 0; i < 2; ++i) {
    VkImageView& view = i ? from.stencil_view : from.depth_view;
    if (view) continue;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = from.image.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = from.image.format;
    vi.subresourceRange = {VkImageAspectFlags(i ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT), 0, 1, 0, 1};
    if (f.vkCreateImageView(d, &vi, nullptr, &view) != VK_SUCCESS) return false;
  }
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = batch().depth_pool;
  alloc.descriptorSetCount = 1;
  alloc.pSetLayouts = &depth_copy_layout_;
  if (depth_sets_ + 2 > kDepthSets || f.vkAllocateDescriptorSets(d, &alloc, &set) != VK_SUCCESS) return false;
  depth_sets_ += 2;
  const VkImageAspectFlags aspect = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
  Transition(cb, from.image, from.layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, aspect);
  Transition(cb, s.image, s.layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, aspect);
  const VkDescriptorImageInfo infos[2] = {{VK_NULL_HANDLE, from.depth_view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
                                          {VK_NULL_HANDLE, from.stencil_view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}};
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; ++i) {
    writes[i].dstSet = set;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[i].pImageInfo = &infos[i];
  }
  f.vkUpdateDescriptorSets(d, 2, writes, 0, nullptr);
  VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  a.imageView = s.image.view;
  a.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{0, top}, {width, height}};
  rendering.layerCount = 1;
  rendering.pDepthAttachment = rendering.pStencilAttachment = &a;
  f.vkCmdBeginRendering(cb, &rendering);
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_copy_pipeline_layout_, 0, 1, &set, 0, nullptr);
  const int32_t shift[2] = {0, source_top - top};
  f.vkCmdPushConstants(cb, depth_copy_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(shift), shift);
  const VkViewport vp{0, 0, float(s.image.width), float(s.image.height), 0, 1};
  f.vkCmdSetViewport(cb, 0, 1, &vp);
  f.vkCmdSetScissor(cb, 0, 1, &rendering.renderArea);
  f.vkCmdDraw(cb, 3, 1, 0, 0);
  f.vkCmdEndRendering(cb);
  recorded_.valid = false;
  ++stats_.depth_copy_draws;
  return true;
}

bool VulkanRenderer::ViewsCopyDraw(VkCommandBuffer cb, Surface& s, int32_t left, int32_t top, int32_t right, int32_t bottom,
                                   bool into_views) {
  const bool depth = s.key.depth != 0;
  if (!depth_copy_draw_ || right <= left || bottom <= top) return false;
  // Half floats too where they hold the console's 10-bit floats (formats 3 and 12), not a title's own half floats, and
  // where the draws keep every bit (ProbeHalfCopy): a pixel shader or a blend leaves NaNs in these images.
  const bool ten_bit_floats =
      half_copy_.exact && s.image.format == VK_FORMAT_R16G16B16A16_SFLOAT && (s.key.format == 3 || s.key.format == 12);
  if (!depth && s.image.format != VK_FORMAT_R8G8B8A8_UNORM && s.image.format != VK_FORMAT_A2B10G10R10_UNORM_PACK32 && !ten_bit_floats) {
    return false;
  }
  if (!(s.views.usage & VK_IMAGE_USAGE_SAMPLED_BIT) || !(s.image.usage & VK_IMAGE_USAGE_SAMPLED_BIT)) return false;
  if (!DepthCopyLayouts()) return false;
  const uint32_t mask = into_views ? (one_sample_2x_ ? 0b01 : 0b11) : 0;
  const uint32_t key = uint32_t(s.views.format) << 3 | (into_views ? 0u : 4u) | mask;
  const bool stencil_bits = depth && !device_.stencil_export();
  const ViewsStencil stencil_out = stencil_bits ? ViewsStencil::kZero : ViewsStencil::kExport;
  VkPipeline& pipeline = views_copy_pipelines_[key];
  if (!pipeline) {
    pipeline = DepthReplacePipeline(s.views.format, depth_copy_pipeline_layout_,
                                    !depth       ? BuildColourViewsCopyFragmentShader(into_views)
                                    : into_views ? BuildDepthStencilViewsLoadFragmentShader(stencil_out)
                                                 : BuildDepthStencilViewsBackFragmentShader(stencil_out),
                                    mask);
    if (!pipeline) return false;
  }
  VkPipeline bit_pipeline = VK_NULL_HANDLE;
  if (stencil_bits) {
    VkPipeline& known = views_copy_pipelines_[key | 1u << 31];
    if (!known) {
      known = DepthReplacePipeline(s.views.format, depth_copy_pipeline_layout_,
                                   into_views ? BuildDepthStencilViewsLoadFragmentShader(ViewsStencil::kBit)
                                              : BuildDepthStencilViewsBackFragmentShader(ViewsStencil::kBit),
                                   mask, false, true);
      if (!known) return false;
    }
    bit_pipeline = known;
  }
  if (!DepthPass()) return false;
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  for (uint32_t i = 0; i < 2 && depth; ++i) {
    VkImageView& view = into_views ? (i ? s.stencil_view : s.depth_view) : s.views_copy[i];
    if (view) continue;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = into_views ? s.image.image : s.views.image;
    vi.viewType = into_views ? VK_IMAGE_VIEW_TYPE_2D : VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = s.image.format;
    vi.subresourceRange = {VkImageAspectFlags(i ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT), 0, 1, 0,
                           into_views ? 1u : 2u};
    if (f.vkCreateImageView(d, &vi, nullptr, &view) != VK_SUCCESS) return false;
  }
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = batch().depth_pool;
  alloc.descriptorSetCount = 1;
  alloc.pSetLayouts = &depth_copy_layout_;
  if (depth_sets_ + 2 > kDepthSets || f.vkAllocateDescriptorSets(d, &alloc, &set) != VK_SUCCESS) return false;
  depth_sets_ += 2;
  const VkImageAspectFlags aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  const VkImageLayout read = depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  const VkImageLayout write = depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  Image& from = into_views ? s.image : s.views;
  Image& to = into_views ? s.views : s.image;
  Transition(cb, from, into_views ? s.layout : s.views_layout, read, aspect);
  Transition(cb, to, into_views ? s.views_layout : s.layout, write, aspect);
  VkImageView sources[2] = {from.view, from.view};
  if (depth) {
    sources[0] = into_views ? s.depth_view : s.views_copy[0];
    sources[1] = into_views ? s.stencil_view : s.views_copy[1];
  }
  const VkDescriptorImageInfo infos[2] = {{VK_NULL_HANDLE, sources[0], read}, {VK_NULL_HANDLE, sources[1], read}};
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; ++i) {
    writes[i].dstSet = set;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[i].pImageInfo = &infos[i];
  }
  f.vkUpdateDescriptorSets(d, 2, writes, 0, nullptr);
  const int32_t sc = int32_t(scale_), dest_rows = into_views ? sc : 2 * sc;
  const int32_t row0 = top * dest_rows, row1 = std::min(bottom * dest_rows, int32_t(to.height));
  if (row1 <= row0) return false;
  VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  a.imageView = to.view;
  a.imageLayout = write;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{left, row0}, {uint32_t(right - left), uint32_t(row1 - row0)}};
  rendering.layerCount = 1;
  rendering.viewMask = mask;
  if (depth) {
    rendering.pDepthAttachment = rendering.pStencilAttachment = &a;
  } else {
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &a;
  }
  f.vkCmdBeginRendering(cb, &rendering);
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_copy_pipeline_layout_, 0, 1, &set, 0, nullptr);
  int32_t push[3] = {sc, one_sample_2x_ ? 0 : 1, 0};
  f.vkCmdPushConstants(cb, depth_copy_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), push);
  const VkViewport vp{0, 0, float(to.width), float(to.height), 0, 1};
  f.vkCmdSetViewport(cb, 0, 1, &vp);
  f.vkCmdSetScissor(cb, 0, 1, &rendering.renderArea);
  f.vkCmdDraw(cb, 3, 1, 0, 0);
  if (bit_pipeline) {
    f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, bit_pipeline);
    for (uint32_t bit = 1; bit <= 0x80; bit <<= 1) {
      push[2] = int32_t(bit);
      f.vkCmdPushConstants(cb, depth_copy_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), push);
      f.vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, bit);
      f.vkCmdDraw(cb, 3, 1, 0, 0);
    }
  }
  f.vkCmdEndRendering(cb);
  recorded_.valid = false;
  ++(depth ? stats_.depth_copy_draws : stats_.colour_copy_draws);
  return true;
}

std::string VulkanRenderer::HalfCopy::Describe() const {
  char text[224];
  if (measured) {
    std::snprintf(text, sizeof text, "2x half-float copies by %s: %u halves changed into the layers, %u back, of 262144 (probe %.2f ms)",
                  exact ? "a draw" : "the buffer", changed[0], changed[1], ms);
    if (changed[0] || changed[1]) {
      std::snprintf(text + std::strlen(text), sizeof text - std::strlen(text), ", the first %04X to %04X", first[0], first[1]);
    }
  } else {
    std::snprintf(text, sizeof text, "2x half-float copies by %s (not probed)", exact ? "a draw" : "the buffer");
  }
  return text;
}

void VulkanRenderer::ProbeHalfCopy() {
  half_copy_ = {};
  const char* forced = std::getenv("ANY360_HALF_COPY_DRAW");
  if (!depth_copy_draw_ || !views_load_draw_) return;
  const auto start = std::chrono::steady_clock::now();
  constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
  constexpr uint32_t kSide = 256, kHalves = kSide * kSide * 4, kBytes = kHalves * 2;
  constexpr VkImageUsageFlags kUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                       VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  Image rows, layers, back;
  Buffer upload, readback;  // the rows written; the layers read, then the rows (cached memory: a transfer destination alone)
  VkDescriptorPool pool = VK_NULL_HANDLE;
  VkDescriptorSet sets[2] = {};
  VkPipeline pipelines[2] = {};
  bool ready = DepthCopyLayouts() && CreateImage2D(device_, kSide, kSide, kFormat, kUsage, VK_IMAGE_ASPECT_COLOR_BIT, rows) &&
               CreateImage2D(device_, kSide, kSide, kFormat, kUsage, VK_IMAGE_ASPECT_COLOR_BIT, back) &&
               CreateImage2DArray(device_, kSide, kSide / 2, 2, kFormat, kUsage, VK_IMAGE_ASPECT_COLOR_BIT, layers) &&
               CreateBuffer(device_, kBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, upload) &&
               CreateBuffer(device_, 2 * kBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, readback);
  const auto pattern = [](uint32_t i) { return uint16_t(i / 4 + (i % 4) * 0x4000); };  // each half in each channel
  for (uint32_t i = 0; i < 2 && ready; ++i) {  // ViewsCopyDraw's own pipelines, both samples
    VkPipeline& pipeline = views_copy_pipelines_[uint32_t(kFormat) << 3 | (i ? 4u : 3u)];
    if (!pipeline) {
      pipeline = DepthReplacePipeline(kFormat, depth_copy_pipeline_layout_, BuildColourViewsCopyFragmentShader(!i), i ? 0 : 0b11);
    }
    pipelines[i] = pipeline;
    ready = pipeline != VK_NULL_HANDLE;
  }
  if (ready) {
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4};
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 2;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes = &size;
    ready = f.vkCreateDescriptorPool(d, &pool_info, nullptr, &pool) == VK_SUCCESS;
  }
  if (ready) {
    const VkDescriptorSetLayout set_layouts[2] = {depth_copy_layout_, depth_copy_layout_};
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = pool;
    alloc.descriptorSetCount = 2;
    alloc.pSetLayouts = set_layouts;
    ready = f.vkAllocateDescriptorSets(d, &alloc, sets) == VK_SUCCESS;
  }
  if (ready) {
    VkDescriptorImageInfo infos[2] = {{VK_NULL_HANDLE, rows.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                      {VK_NULL_HANDLE, layers.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet writes[4];
    for (uint32_t i = 0; i < 4; ++i) {
      writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
      writes[i].dstSet = sets[i / 2];
      writes[i].dstBinding = i % 2;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      writes[i].pImageInfo = &infos[i / 2];
    }
    f.vkUpdateDescriptorSets(d, 4, writes, 0, nullptr);
    uint16_t* halves = static_cast<uint16_t*>(upload.mapped);
    for (uint32_t i = 0; i < kHalves; ++i) halves[i] = pattern(i);
    ready = device_.Submit([&](VkCommandBuffer cb) {
      VkImageLayout layouts[3] = {VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_UNDEFINED};
      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageExtent = {kSide, kSide, 1};
      Transition(cb, rows, layouts[0], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      f.vkCmdCopyBufferToImage(cb, upload.buffer, rows.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
      for (uint32_t i = 0; i < 2; ++i) {
        Image& to = i ? back : layers;
        Transition(cb, i ? layers : rows, layouts[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        Transition(cb, to, layouts[i + 1], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        a.imageView = to.view;
        a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea = {{0, 0}, {to.width, to.height}};
        rendering.layerCount = 1;
        rendering.viewMask = i ? 0 : 0b11;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &a;
        f.vkCmdBeginRendering(cb, &rendering);
        f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[i]);
        f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_copy_pipeline_layout_, 0, 1, &sets[i], 0, nullptr);
        const int32_t push[3] = {1, 1, 0};  // scale 1, both layers
        f.vkCmdPushConstants(cb, depth_copy_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), push);
        const VkViewport vp{0, 0, float(to.width), float(to.height), 0, 1};
        f.vkCmdSetViewport(cb, 0, 1, &vp);
        f.vkCmdSetScissor(cb, 0, 1, &rendering.renderArea);
        f.vkCmdDraw(cb, 3, 1, 0, 0);
        f.vkCmdEndRendering(cb);
      }
      Transition(cb, layers, layouts[1], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      Transition(cb, back, layouts[2], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      region.bufferOffset = kBytes;
      f.vkCmdCopyImageToBuffer(cb, back.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
      region.bufferOffset = 0;
      region.imageSubresource.layerCount = 2;
      region.imageExtent.height = kSide / 2;
      f.vkCmdCopyImageToBuffer(cb, layers.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
      VkMemoryBarrier2 host{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
      host.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
      VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      dependency.memoryBarrierCount = 1;
      dependency.pMemoryBarriers = &host;
      f.vkCmdPipelineBarrier2(cb, &dependency);
    });
  }
  if (ready) {
    const uint16_t *in_layers = static_cast<const uint16_t*>(readback.mapped), *in_rows = in_layers + kHalves;
    for (uint32_t row = 0; row < kSide; ++row) {
      const uint32_t layer_row = row / 2 + (row % 2) * (kSide / 2);  // sample 0's layer, then sample 1's
      for (uint32_t i = 0; i < kSide * 4; ++i) {
        const uint16_t from[3] = {pattern(row * kSide * 4 + i), in_layers[layer_row * kSide * 4 + i], in_rows[row * kSide * 4 + i]};
        for (uint32_t way = 0; way < 2; ++way) {
          if (from[way] == from[way + 1]) continue;
          if (!half_copy_.changed[0] && !half_copy_.changed[1]) half_copy_.first[0] = from[way], half_copy_.first[1] = from[way + 1];
          ++half_copy_.changed[way];
        }
      }
    }
    half_copy_.measured = true;
    half_copy_.exact = !half_copy_.changed[0] && !half_copy_.changed[1];
  }
  if (pool) f.vkDestroyDescriptorPool(d, pool, nullptr);
  DestroyBuffer(device_, upload);
  DestroyBuffer(device_, readback);
  for (Image* image : {&rows, &layers, &back}) DestroyImage(device_, *image);
  if (forced && (*forced == '0' || *forced == '1')) half_copy_.exact = *forced == '1';
  half_copy_.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

bool VulkanRenderer::SyncDepthIntoColour(Surface& s, int32_t need_bottom, int32_t skip_top, int32_t skip_bottom) {
  EdramChanged();
  s.depth_over_row = SIZE_MAX;
  if (s.key.depth || !s.group) return false;
  // Host texels whose bytes are the EDRAM word: k_8_8_8_8 (R in the low byte) and k_2_10_10_10 (R in the low bits).
  if (s.image.format != VK_FORMAT_R8G8B8A8_UNORM && s.image.format != VK_FORMAT_A2B10G10R10_UNORM_PACK32) return false;
  const uint32_t tiles_per_row = (s.key.pitch + 79) / 80;
  EdramGroup& own = *s.group;
  // The depth surfaces over this EDRAM: same pitch, bases a whole number of tile rows from this one's. Of different
  // formats (D24S8, D24FS8) they are in different groups, so the newest writer of a row is found across them.
  // The colour surfaces of other formats over it are in groups of their own: a row one of them wrote after the depth
  // holds colour, not depth words.
  std::vector<Surface*> depths;
  std::vector<const EdramGroup*> colours;
  for (auto& [key, other] : surfaces_) {
    if (!other || !other->group || key.pitch != s.key.pitch || key.base % tiles_per_row != s.key.base % tiles_per_row) continue;
    if (key.depth) {
      if (other->image.image) depths.push_back(other.get());
    } else if (other->group != &own && std::find(colours.begin(), colours.end(), other->group) == colours.end()) {
      colours.push_back(other->group);
    }
  }
  if (depths.empty()) return false;
  // Each row's newest depth writer, when it wrote after anything a colour surface did there.
  auto newest = [&](size_t i) -> Surface* {
    const size_t row = s.row0 + i;
    Surface* best = nullptr;
    uint64_t best_version = std::max<uint64_t>(s.have[i], own.version[row]);
    for (const EdramGroup* group : colours) {
      if (row < group->version.size()) best_version = std::max(best_version, group->version[row]);
    }
    for (Surface* depth : depths) {
      const EdramGroup& dg = *depth->group;
      if (row < dg.version.size() && dg.writer[row] == depth && dg.version[row] > best_version && row >= depth->row0 &&
          row - depth->row0 < depth->have.size()) {
        best = depth;
        best_version = dg.version[row];
      }
    }
    return best;
  };
  // Only the rows the caller is about to use (a draw's scissor, a resolve's rectangle): a surface spans to the end of
  // EDRAM, and depth under its unused rows is converted when something reaches them (Call of Duty's targets sit over
  // its depth there, a conversion every draw otherwise).
  const int32_t row_height = 16 * int32_t(scale_);
  const size_t needed = RowsAbove(s, need_bottom);
  for (size_t i = needed; i < s.have.size() && s.depth_over_row == SIZE_MAX; ++i) {
    if (newest(i)) s.depth_over_row = i;
  }
  // Rows the caller overwrites whole are not needed either (they are its own once it has drawn).
  auto overwritten = [&](size_t i) {
    return int32_t(i) * row_height >= skip_top && int32_t(i + 1) * row_height <= skip_bottom;
  };
  bool copied = false;
  for (size_t i = 0; i < needed;) {
    Surface* depth = overwritten(i) ? nullptr : newest(i);
    if (!depth) {
      ++i;
      continue;
    }
    size_t end = i + 1;
    while (end < needed && !overwritten(end) && newest(end) == depth) ++end;
    const uint32_t depth_row = uint32_t(s.row0 + i - depth->row0);
    if (!CopyDepthWords(*depth, s, depth_row, uint32_t(i), uint32_t(end - i))) break;
    copied = true;
    // This surface holds the row's newest content now: other colour surfaces over it copy from here. At the depth's
    // version: the depth still holds the same words, so not newer than it (nothing to convert back into it).
    for (size_t j = i; j < end; ++j) {
      own.version[s.row0 + j] = depth->group->version[s.row0 + j];
      own.writer[s.row0 + j] = &s;
      s.have[j] = own.version[s.row0 + j];
    }
    i = end;
  }
  if (copied) target_memo_.valid = false;
  return copied;
}

namespace {
// A depth tile holds its two 40x16-sample halves swapped against a colour tile (xenos.h; titles restoring depth through
// a colour alias draw them so): a word at column x of a colour surface is at x with its tile half swapped in a depth
// surface over the same EDRAM. Surfaces are laid out in samples (an MSAA surface's pitch counts its samples), so a half
// is 40 host texels at scale 1 at any MSAA mode. The columns of [0, width) as runs (from x, to x, width) a copy between
// the two takes, `half` host texels a half. A column whose other half is past the surface's width (a pitch not a whole
// number of tiles: the tile's last samples are in EDRAM, not in the host image) keeps its own column: right where the
// tile holds one value (a clear), as it was before the swap.
using HalfRun = VulkanRenderer::HalfRun;
size_t SwappedHalves(uint32_t width, uint32_t half, std::vector<HalfRun>& runs) {
  runs.clear();
  for (uint32_t x = 0; x < width; x += half) {
    const uint32_t tile = x / (2 * half), within = x % (2 * half);
    const uint32_t to = tile * 2 * half + (within < half ? within + half : within - half);
    const uint32_t columns = std::min(half, width - x);
    const uint32_t paired = to < width ? std::min(columns, width - to) : 0;
    if (paired) runs.push_back({x, to, paired});
    if (paired < columns) runs.push_back({x + paired, x + paired, columns - paired});
  }
  return runs.size();
}
}  // namespace

bool VulkanRenderer::CopyDepthWords(Surface& depth, Surface& colour, uint32_t depth_row, uint32_t colour_row,
                                    uint32_t rows) {
  if (!DepthWordPass()) return false;
  const Functions& f = device_.fn();
  const int32_t row_height = 16 * int32_t(scale_);
  const int32_t depth_top = int32_t(depth_row) * row_height, colour_top = int32_t(colour_row) * row_height;
  const int32_t height = std::min({int32_t(rows) * row_height, int32_t(colour.image.height) - colour_top,
                                   int32_t(depth.image.height) - depth_top});
  const uint32_t width = std::min(colour.image.width, depth.image.width);
  if (height <= 0 || !width) return false;
  const VkDeviceSize texels = VkDeviceSize(width) * uint32_t(height);
  const VkDeviceSize depth_bytes = texels * 4, stencil_bytes = (texels + 15) & ~VkDeviceSize(15);
  const VkDeviceSize total = depth_bytes * 2 + stencil_bytes;
  if (!EnsureDepthWordBuffer(total)) return false;
  // Its samples resolved first (nothing lost), as SyncAliases does.
  DropSamples(colour, colour_top, colour_top + height, width >= colour.image.width);
  EndRendering();
  const VkCommandBuffer cb = Record();
  // The depth surface's samples into its single-sample image (sample zero), then its depth and stencil copied out.
  ResolveSamples(cb, depth, 0, depth_top, int32_t(width), depth_top + height);
  const VkImageAspectFlags depth_aspects = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
  Transition(cb, depth.image, depth.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depth_aspects);
  auto barrier = [&](VkPipelineStageFlags2 src, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst, VkAccessFlags2 dst_access) {
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = src, b.srcAccessMask = src_access, b.dstStageMask = dst, b.dstAccessMask = dst_access;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &b;
    f.vkCmdPipelineBarrier2(cb, &dependency);
  };
  // After whatever read or wrote the buffer before (an earlier copy of this batch).
  barrier(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
          VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  VkBufferImageCopy regions[2]{};
  regions[0].imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
  regions[0].imageOffset = {0, depth_top, 0};
  regions[0].imageExtent = {width, uint32_t(height), 1};
  regions[1] = regions[0];
  regions[1].bufferOffset = depth_bytes;
  regions[1].imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
  f.vkCmdCopyImageToBuffer(cb, depth.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depth_word_buffer_.buffer, 2, regions);
  barrier(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
          VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  // Mode: the host's D24 unorm as it is (0) or to float24 (3); a host float to unorm24 (1) or to float24 (2).
  const bool host_unorm = depth.image.format == VK_FORMAT_D24_UNORM_S8_UINT, float24 = depth.key.format == 1;
  const uint32_t push[5] = {uint32_t(texels), host_unorm ? (float24 ? 3u : 0u) : (float24 ? 2u : 1u), 0u,
                            uint32_t(depth_bytes / 4), uint32_t((depth_bytes + stencil_bytes) / 4)};
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_word_pipeline_);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_word_pipeline_layout_, 0, 1, &depth_word_set_, 0, nullptr);
  f.vkCmdPushConstants(cb, depth_word_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
  f.vkCmdDispatch(cb, uint32_t((texels + 63) / 64), 1, 1);
  barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
          VK_ACCESS_2_TRANSFER_READ_BIT);
  // The words as the colour surface's texels (its bytes are the EDRAM word), each tile's halves swapped back.
  Transition(cb, colour.image, colour.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  std::vector<HalfRun>& runs = half_runs_;  // reused: no allocation a copy
  std::vector<VkBufferImageCopy>& words = half_regions_;
  words.resize(SwappedHalves(width, 40 * scale_, runs));
  for (size_t i = 0; i < runs.size(); ++i) {
    words[i] = {};
    words[i].bufferOffset = depth_bytes + stencil_bytes + VkDeviceSize(runs[i].from) * 4;
    words[i].bufferRowLength = width;
    words[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    words[i].imageOffset = {int32_t(runs[i].to), colour_top, 0};
    words[i].imageExtent = {runs[i].width, uint32_t(height), 1};
  }
  if (!words.empty()) {
    f.vkCmdCopyBufferToImage(cb, depth_word_buffer_.buffer, colour.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                             uint32_t(words.size()), words.data());
  }
  int32_t* w = colour.written;
  w[0] = std::min(w[0], 0), w[1] = std::min(w[1], colour_top), w[2] = std::max(w[2], int32_t(width));
  w[3] = std::max(w[3], colour_top + height);
  ++stats_.edram_alias_copies;
  ++stats_.edram_depth_to_colour;
  return true;
}

bool VulkanRenderer::SyncColourIntoDepth(Surface& s, int32_t need_bottom, int32_t skip_top, int32_t skip_bottom) {
  EdramChanged();
  s.colour_over_row = SIZE_MAX;
  if (!s.key.depth || !s.group || !s.image.image) return false;
  const uint32_t tiles_per_row = (s.key.pitch + 79) / 80;
  EdramGroup& own = *s.group;
  // The colour surfaces over this EDRAM whose host texels are the EDRAM word (k_8_8_8_8, k_2_10_10_10), and the
  // groups of every other surface over it: a row a colour surface of another format, or another depth format, wrote
  // last holds no words this one can take.
  std::vector<Surface*> colours;
  std::vector<const EdramGroup*> others;
  for (auto& [key, other] : surfaces_) {
    if (!other || !other->group || other->group == &own || key.pitch != s.key.pitch ||
        key.base % tiles_per_row != s.key.base % tiles_per_row) {
      continue;
    }
    if (std::find(others.begin(), others.end(), other->group) == others.end()) others.push_back(other->group);
    if (!key.depth && other->image.image &&
        (other->image.format == VK_FORMAT_R8G8B8A8_UNORM || other->image.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32)) {
      colours.push_back(other.get());
    }
  }
  if (colours.empty()) return false;
  // Each row's newest writer, when it is such a colour surface (its version above this group's and every other's).
  auto newest = [&](size_t i) -> Surface* {
    const size_t row = s.row0 + i;
    uint64_t newest_version = std::max<uint64_t>(s.have[i], own.version[row]);
    const EdramGroup* newest_group = &own;
    for (const EdramGroup* group : others) {
      if (row < group->version.size() && group->version[row] > newest_version) {
        newest_version = group->version[row];
        newest_group = group;
      }
    }
    if (newest_group == &own) return nullptr;
    Surface* writer = newest_group->writer[row];
    if (!writer || std::find(colours.begin(), colours.end(), writer) == colours.end() || row < writer->row0 ||
        row - writer->row0 >= writer->have.size()) {
      return nullptr;
    }
    return writer;
  };
  const int32_t row_height = 16 * int32_t(scale_);
  const size_t needed = RowsAbove(s, need_bottom);
  for (size_t i = needed; i < s.have.size() && s.colour_over_row == SIZE_MAX; ++i) {
    if (newest(i)) s.colour_over_row = i;
  }
  auto overwritten = [&](size_t i) {
    return int32_t(i) * row_height >= skip_top && int32_t(i + 1) * row_height <= skip_bottom;
  };
  bool copied = false;
  for (size_t i = 0; i < needed;) {
    Surface* colour = overwritten(i) ? nullptr : newest(i);
    if (!colour) {
      ++i;
      continue;
    }
    size_t end = i + 1;
    while (end < needed && !overwritten(end) && newest(end) == colour) ++end;
    const uint32_t colour_row = uint32_t(s.row0 + i - colour->row0);
    if (!CopyColourWords(*colour, s, colour_row, uint32_t(i), uint32_t(end - i))) break;
    copied = true;
    // This surface holds the row's newest content now, at the colour's version (the colour surface holds the same
    // words: nothing to convert back into it); the other depth surfaces of its group copy from here.
    for (size_t j = i; j < end; ++j) {
      own.version[s.row0 + j] = colour->group->version[s.row0 + j];
      own.writer[s.row0 + j] = &s;
      s.have[j] = own.version[s.row0 + j];
    }
    i = end;
  }
  if (copied) target_memo_.valid = false;
  return copied;
}

bool VulkanRenderer::CopyColourWords(Surface& colour, Surface& depth, uint32_t colour_row, uint32_t depth_row,
                                     uint32_t rows) {
  if (!DepthWordPass()) return false;
  const Functions& f = device_.fn();
  const int32_t row_height = 16 * int32_t(scale_);
  const int32_t colour_top = int32_t(colour_row) * row_height, depth_top = int32_t(depth_row) * row_height;
  const int32_t height = std::min({int32_t(rows) * row_height, int32_t(colour.image.height) - colour_top,
                                   int32_t(depth.image.height) - depth_top});
  const uint32_t width = std::min(colour.image.width, depth.image.width);
  if (height <= 0 || !width) return false;
  const VkDeviceSize texels = VkDeviceSize(width) * uint32_t(height);
  const VkDeviceSize depth_bytes = texels * 4, stencil_bytes = (texels + 15) & ~VkDeviceSize(15);
  const VkDeviceSize total = depth_bytes * 2 + stencil_bytes;
  const bool try_fused = colour_words_fused_ && depth_copy_draw_ && device_.stencil_export() &&
                         (colour.image.usage & VK_IMAGE_USAGE_SAMPLED_BIT) &&
                         (colour.image.format == VK_FORMAT_R8G8B8A8_UNORM || colour.image.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32);
  if (!try_fused && !EnsureDepthWordBuffer(total)) return false;
  // The layers written too when they hold what the rows do (nothing stale) and the rows are whole pixel rows.
  const int32_t pixel_rows = 2 * int32_t(scale_);
  const bool try_layers = try_fused && colour_words_layers_ && views_load_draw_ && depth.views.image && !depth.StaleViews() &&
                          depth_top % pixel_rows == 0 && height % pixel_rows == 0;
  // The depth surface's samples and layers first (what they hold newer kept, then loaded again from the rows).
  DropSamples(depth, depth_top, depth_top + height, width >= depth.image.width);
  EndRendering();
  VkCommandBuffer cb = Record();
  ColourWordsDraw fused;
  if (try_fused && !PrepareColourWordsDraw(colour, depth, try_layers, fused)) {
    fused = {};
    if (!EnsureDepthWordBuffer(total)) return false;
    cb = Record();  // the buffer's growth may have submitted the batch
  }
  // With resolve timing: each step timed apart (as other work), under a name of its own.
  const uint16_t outer_tag = gpu_tag_;
  const std::string words_tag = resolve_timing_ ? "colour words into depth " + std::to_string(depth.key.base) + "/" +
                                                      std::to_string(depth.key.format) + " rows " + std::to_string(depth_row) +
                                                      "-" + std::to_string(depth_row + rows) +
                                                      (gpu_tag_path_ ? " (a resolve's clear)" : "") + " |"
                                                : std::string();
  auto part = [&](const char* name) {
    if (!resolve_timing_) return;
    gpu_tag_ = GpuTag(words_tag + name);
    GpuMark(batch(), cb, kGpuOther);
  };
  const bool host_unorm = depth.image.format == VK_FORMAT_D24_UNORM_S8_UINT, float24 = depth.key.format == 1;
  if (fused.rows) {
    part("one pass");
    ResolveSamples(cb, colour, 0, colour_top, int32_t(width), colour_top + height);
    // After what wrote either surface, before what draws them next (passes in the same layout have no barrier between
    // them otherwise).
    VkMemoryBarrier2 all{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    all.srcStageMask = all.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    all.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    all.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &all;
    f.vkCmdPipelineBarrier2(cb, &dependency);
    Transition(cb, colour.image, colour.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    part("one pass");  // again: the sample resolve may have marked its own kind
    RecordColourWordsDraw(cb, fused, colour, depth, colour_top, depth_top, width, uint32_t(height), false);
    if (fused.layers) {
      part("one pass into layers");
      RecordColourWordsDraw(cb, fused, colour, depth, colour_top, depth_top, width, uint32_t(height), true);
      depth.FreshViews();  // stale were only these rows (DropSamples), written into the layers too
      ++stats_.colour_words_layers;
    }
    f.vkCmdPipelineBarrier2(cb, &dependency);
    ++stats_.colour_words_fused;
  } else {
    part("colour out");
    // The colour surface's samples into its single-sample image, then its words copied out.
    ResolveSamples(cb, colour, 0, colour_top, int32_t(width), colour_top + height);
    Transition(cb, colour.image, colour.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    auto barrier = [&](VkPipelineStageFlags2 src, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst, VkAccessFlags2 dst_access) {
      VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
      b.srcStageMask = src, b.srcAccessMask = src_access, b.dstStageMask = dst, b.dstAccessMask = dst_access;
      VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      dependency.memoryBarrierCount = 1;
      dependency.pMemoryBarriers = &b;
      f.vkCmdPipelineBarrier2(cb, &dependency);
    };
    barrier(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy words{};
    words.bufferOffset = depth_bytes + stencil_bytes;
    words.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    words.imageOffset = {0, colour_top, 0};
    words.imageExtent = {width, uint32_t(height), 1};
    f.vkCmdCopyImageToBuffer(cb, colour.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depth_word_buffer_.buffer, 1, &words);
    barrier(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    // Mode (depth_word_shader.cpp): to the host's D24 unorm (4) or a float (5) from unorm24; from float24 (D24FS8) to a
    // float (6) or the host's D24 unorm (7).
    const uint32_t push[5] = {uint32_t(texels), host_unorm ? (float24 ? 7u : 4u) : (float24 ? 6u : 5u), 0u,
                              uint32_t(depth_bytes / 4), uint32_t((depth_bytes + stencil_bytes) / 4)};
    part("compute");
    f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_word_pipeline_);
    f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_word_pipeline_layout_, 0, 1, &depth_word_set_, 0, nullptr);
    f.vkCmdPushConstants(cb, depth_word_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
    f.vkCmdDispatch(cb, uint32_t((texels + 63) / 64), 1, 1);
    // The depth and stencil into the depth surface's rows, each tile's halves swapped (a depth tile's layout): by a draw
    // where the device exports stencil, else copied.
    part("into depth");
    const VkPipeline words_pipeline = depth_copy_draw_ && device_.stencil_export() ? DepthWordsPipeline(depth.image.format) : VK_NULL_HANDLE;
    if (words_pipeline) {
      barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
              VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
      DepthWordsDraw(cb, depth, words_pipeline, depth_top, width, uint32_t(height), uint32_t(depth_bytes / 4), host_unorm);
    } else {
      barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
              VK_ACCESS_2_TRANSFER_READ_BIT);
      const VkImageAspectFlags depth_aspects = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
      Transition(cb, depth.image, depth.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, depth_aspects);
      std::vector<HalfRun>& runs = half_runs_;  // reused: no allocation a copy
      SwappedHalves(width, 40 * scale_, runs);
      std::vector<VkBufferImageCopy>& regions = half_regions_;
      regions.resize(runs.size() * 2);
      for (size_t i = 0; i < runs.size(); ++i) {
        VkBufferImageCopy& d = regions[2 * i] = {};
        d.bufferOffset = VkDeviceSize(runs[i].from) * 4;
        d.bufferRowLength = width;
        d.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
        d.imageOffset = {int32_t(runs[i].to), depth_top, 0};
        d.imageExtent = {runs[i].width, uint32_t(height), 1};
        VkBufferImageCopy& st = regions[2 * i + 1] = d;
        st.bufferOffset = depth_bytes + runs[i].from;
        st.imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
      }
      if (!regions.empty()) {
        f.vkCmdCopyBufferToImage(cb, depth_word_buffer_.buffer, depth.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 uint32_t(regions.size()), regions.data());
      }
    }
  }
  recorded_.valid = false;  // the compute pipeline replaced what the draws had bound
  int32_t* w = depth.written;
  w[0] = std::min(w[0], 0), w[1] = std::min(w[1], depth_top), w[2] = std::max(w[2], int32_t(width));
  w[3] = std::max(w[3], depth_top + height);
  ++stats_.edram_alias_copies;
  ++stats_.edram_colour_to_depth;
  gpu_tag_ = outer_tag;
  return true;
}

void VulkanRenderer::DepthWordsDraw(VkCommandBuffer cb, Surface& depth, VkPipeline pipeline, int32_t top, uint32_t width,
                                    uint32_t height, uint32_t stencil_word, bool unorm) {
  const Functions& f = device_.fn();
  Transition(cb, depth.image, depth.layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
             VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  a.imageView = depth.image.view;
  a.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{0, top}, {width, height}};
  rendering.layerCount = 1;
  rendering.pDepthAttachment = rendering.pStencilAttachment = &a;
  f.vkCmdBeginRendering(cb, &rendering);
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_words_pipeline_layout_, 0, 1, &depth_word_set_, 0, nullptr);
  const uint32_t push[5] = {width, uint32_t(top), 40 * scale_, stencil_word, unorm ? 1u : 0u};
  f.vkCmdPushConstants(cb, depth_words_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), push);
  const VkViewport vp{0, 0, float(depth.image.width), float(depth.image.height), 0, 1};
  f.vkCmdSetViewport(cb, 0, 1, &vp);
  f.vkCmdSetScissor(cb, 0, 1, &rendering.renderArea);
  f.vkCmdDraw(cb, 3, 1, 0, 0);
  f.vkCmdEndRendering(cb);
  ++stats_.depth_word_draws;
}

bool VulkanRenderer::PrepareColourWordsDraw(Surface& colour, Surface& depth, bool layers, ColourWordsDraw& out) {
  out = {};
  if (!DepthCopyLayouts() || !DepthPass()) return false;  // DepthPass: the batch's pool the set comes from
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  if (!colour_words_pipeline_layout_) {
    const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 20};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 1;
    info.pSetLayouts = &depth_copy_layout_;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &push;
    if (f.vkCreatePipelineLayout(d, &info, nullptr, &colour_words_pipeline_layout_) != VK_SUCCESS) {
      colour_words_pipeline_layout_ = VK_NULL_HANDLE;
      return false;
    }
  }
  auto pipeline = [&](VkFormat format, bool into_layers) {
    const uint32_t key = uint32_t(format) << 1 | (into_layers ? 1u : 0u);
    auto known = colour_words_pipelines_.find(key);
    if (known == colour_words_pipelines_.end()) {
      known = colour_words_pipelines_
                  .emplace(key, DepthReplacePipeline(format, colour_words_pipeline_layout_, BuildColourWordsFragmentShader(into_layers),
                                                     into_layers ? ViewMask() : 0))
                  .first;
    }
    return known->second;
  };
  out.rows = pipeline(depth.image.format, false);
  if (!out.rows) return false;
  if (layers) out.layers = pipeline(depth.views.format, true);
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = batch().depth_pool;
  alloc.descriptorSetCount = 1;
  alloc.pSetLayouts = &depth_copy_layout_;
  if (depth_sets_ + 2 > kDepthSets || f.vkAllocateDescriptorSets(d, &alloc, &out.set) != VK_SUCCESS) {
    out = {};
    return false;
  }
  depth_sets_ += 2;
  // The colour image at both bindings (the shader reads binding 0).
  const VkDescriptorImageInfo info{VK_NULL_HANDLE, colour.image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; ++i) {
    writes[i].dstSet = out.set;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[i].pImageInfo = &info;
  }
  f.vkUpdateDescriptorSets(d, 2, writes, 0, nullptr);
  return true;
}

void VulkanRenderer::RecordColourWordsDraw(VkCommandBuffer cb, const ColourWordsDraw& draw, Surface& colour, Surface& depth,
                                           int32_t colour_top, int32_t depth_top, uint32_t width, uint32_t height, bool layers) {
  const Functions& f = device_.fn();
  Image& target = layers ? depth.views : depth.image;
  VkImageLayout& layout = layers ? depth.views_layout : depth.layout;
  Transition(cb, target, layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
             VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  a.imageView = target.view;
  a.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  // A layer's row is a pixel row's sample: half the rows image's.
  rendering.renderArea = layers ? VkRect2D{{0, depth_top / 2}, {width, height / 2}} : VkRect2D{{0, depth_top}, {width, height}};
  rendering.layerCount = 1;
  rendering.viewMask = layers ? ViewMask() : 0;
  rendering.pDepthAttachment = rendering.pStencilAttachment = &a;
  f.vkCmdBeginRendering(cb, &rendering);
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layers ? draw.layers : draw.rows);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, colour_words_pipeline_layout_, 0, 1, &draw.set, 0, nullptr);
  const bool float24 = depth.key.format == 1, unorm = depth.image.format == VK_FORMAT_D24_UNORM_S8_UINT;
  const bool ten = colour.image.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
  const uint32_t push[5] = {width, 40 * scale_, uint32_t(colour_top - depth_top),
                            (float24 ? 1u : 0u) | (unorm ? 2u : 0u) | (ten ? 4u : 0u), scale_};
  f.vkCmdPushConstants(cb, colour_words_pipeline_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), push);
  const VkViewport vp{0, 0, float(target.width), float(target.height), 0, 1};
  f.vkCmdSetViewport(cb, 0, 1, &vp);
  f.vkCmdSetScissor(cb, 0, 1, &rendering.renderArea);
  f.vkCmdDraw(cb, 3, 1, 0, 0);
  f.vkCmdEndRendering(cb);
  if (!layers) ++stats_.depth_word_draws;
}

bool VulkanRenderer::SyncFormatsIntoColour(Surface& s, int32_t need_bottom, int32_t skip_top, int32_t skip_bottom) {
  EdramChanged();
  s.format_over_row = SIZE_MAX;
  if (s.key.depth || Is64bpp(s.key.format) || !s.group || !s.image.image) return false;
  const uint32_t tiles_per_row = (s.key.pitch + 79) / 80;
  EdramGroup& own = *s.group;
  // The 32-bit colour surfaces of other formats over this EDRAM (same pitch, bases a whole number of tile rows from
  // this one's), and the groups of every other surface over it: a row depth wrote last holds depth words
  // (SyncDepthIntoColour's).
  std::vector<Surface*> colours;
  std::vector<const EdramGroup*> others;
  for (auto& [key, other] : surfaces_) {
    if (!other || !other->group || other->group == &own || key.pitch != s.key.pitch ||
        key.base % tiles_per_row != s.key.base % tiles_per_row) {
      continue;
    }
    if (std::find(others.begin(), others.end(), other->group) == others.end()) others.push_back(other->group);
    if (!key.depth && !Is64bpp(key.format) && other->image.image) colours.push_back(other.get());
  }
  if (colours.empty()) return false;
  // Each row's newest writer, when it is such a colour surface (its version above this group's and every other's).
  auto newest = [&](size_t i) -> Surface* {
    const size_t row = s.row0 + i;
    uint64_t newest_version = std::max<uint64_t>(s.have[i], own.version[row]);
    const EdramGroup* newest_group = &own;
    for (const EdramGroup* group : others) {
      if (row < group->version.size() && group->version[row] > newest_version) {
        newest_version = group->version[row];
        newest_group = group;
      }
    }
    if (newest_group == &own) return nullptr;
    Surface* writer = newest_group->writer[row];
    if (!writer || std::find(colours.begin(), colours.end(), writer) == colours.end() || row < writer->row0 ||
        row - writer->row0 >= writer->have.size()) {
      return nullptr;
    }
    return writer;
  };
  // Only the rows the caller is about to use; those below are converted when something reaches them.
  const int32_t row_height = 16 * int32_t(scale_);
  const size_t needed = RowsAbove(s, need_bottom);
  for (size_t i = needed; i < s.have.size() && s.format_over_row == SIZE_MAX; ++i) {
    if (newest(i)) s.format_over_row = i;
  }
  auto overwritten = [&](size_t i) {
    return int32_t(i) * row_height >= skip_top && int32_t(i + 1) * row_height <= skip_bottom;
  };
  bool copied = false;
  for (size_t i = 0; i < needed;) {
    Surface* colour = overwritten(i) ? nullptr : newest(i);
    if (!colour) {
      ++i;
      continue;
    }
    size_t end = i + 1;
    while (end < needed && !overwritten(end) && newest(end) == colour) ++end;
    const uint32_t colour_row = uint32_t(s.row0 + i - colour->row0);
    if (!CopyFormatWords(*colour, s, colour_row, uint32_t(i), uint32_t(end - i))) break;
    copied = true;
    // This surface holds the row's newest words now, at the writer's version; its group's other surfaces copy from
    // here, and the writer has nothing newer to take back.
    for (size_t j = i; j < end; ++j) {
      own.version[s.row0 + j] = colour->group->version[s.row0 + j];
      own.writer[s.row0 + j] = &s;
      s.have[j] = own.version[s.row0 + j];
    }
    i = end;
  }
  if (copied) target_memo_.valid = false;
  return copied;
}

bool VulkanRenderer::CopyFormatWords(Surface& from, Surface& to, uint32_t from_row, uint32_t to_row, uint32_t rows) {
  const Functions& f = device_.fn();
  const int32_t row_height = 16 * int32_t(scale_);
  const int32_t from_top = int32_t(from_row) * row_height, to_top = int32_t(to_row) * row_height;
  const int32_t height = std::min({int32_t(rows) * row_height, int32_t(from.image.height) - from_top,
                                   int32_t(to.image.height) - to_top});
  const uint32_t width = std::min(from.image.width, to.image.width);
  if (height <= 0 || !width) return false;
  // k_2_10_10_10_FLOAT's host texels are four halves (its 7e3 components and alpha); every other 32-bit colour
  // format's are the EDRAM word's bits.
  const bool from_halves = from.image.format == VK_FORMAT_R16G16B16A16_SFLOAT;
  const bool to_halves = to.image.format == VK_FORMAT_R16G16B16A16_SFLOAT;
  const VkDeviceSize texels = VkDeviceSize(width) * uint32_t(height);
  const VkDeviceSize half_bytes = texels * 8, word_bytes = texels * 4;
  if (from_halves != to_halves && !(DepthWordPass() && EnsureDepthWordBuffer(half_bytes + word_bytes))) return false;
  // The destination's samples and layers first (what they hold newer kept, then loaded again from the rows), the
  // source's samples into its single-sample image.
  DropSamples(to, to_top, to_top + height, width >= to.image.width);
  EndRendering();
  const VkCommandBuffer cb = Record();
  ResolveSamples(cb, from, 0, from_top, int32_t(width), from_top + height);
  Transition(cb, from.image, from.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  if (from_halves == to_halves) {
    // The same bits in another format of the same size.
    Transition(cb, to.image, to.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.srcOffset = {0, from_top, 0};
    region.dstOffset = {0, to_top, 0};
    region.extent = {width, uint32_t(height), 1};
    f.vkCmdCopyImage(cb, from.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image.image,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  } else {
    auto barrier = [&](VkPipelineStageFlags2 src, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst, VkAccessFlags2 dst_access) {
      VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
      b.srcStageMask = src, b.srcAccessMask = src_access, b.dstStageMask = dst, b.dstAccessMask = dst_access;
      VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      dependency.memoryBarrierCount = 1;
      dependency.pMemoryBarriers = &b;
      f.vkCmdPipelineBarrier2(cb, &dependency);
    };
    // The buffer: the halves (8 bytes a texel), then the words.
    barrier(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset = from_halves ? 0 : half_bytes;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {0, from_top, 0};
    copy.imageExtent = {width, uint32_t(height), 1};
    f.vkCmdCopyImageToBuffer(cb, from.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depth_word_buffer_.buffer, 1, &copy);
    barrier(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    // Mode (depth_word_shader.cpp): halves to 7e3 words (8), words to halves (9).
    const uint32_t push[5] = {uint32_t(texels), from_halves ? 8u : 9u, 0u, 0u, uint32_t(half_bytes / 4)};
    f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_word_pipeline_);
    f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_word_pipeline_layout_, 0, 1, &depth_word_set_, 0, nullptr);
    f.vkCmdPushConstants(cb, depth_word_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
    f.vkCmdDispatch(cb, uint32_t((texels + 63) / 64), 1, 1);
    barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT);
    Transition(cb, to.image, to.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    copy.bufferOffset = to_halves ? 0 : half_bytes;
    copy.imageOffset = {0, to_top, 0};
    f.vkCmdCopyBufferToImage(cb, depth_word_buffer_.buffer, to.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    recorded_.valid = false;  // the compute pipeline replaced what the draws had bound
  }
  int32_t* w = to.written;
  w[0] = std::min(w[0], 0), w[1] = std::min(w[1], to_top), w[2] = std::max(w[2], int32_t(width));
  w[3] = std::max(w[3], to_top + height);
  ++stats_.edram_alias_copies;
  ++stats_.edram_colour_formats;
  return true;
}

bool VulkanRenderer::EnsureDepthWordBuffer(VkDeviceSize total) {
  if (depth_word_buffer_.size >= total) return true;
  // Grown (rarely): the batches that use the old one run first.
  Flush();
  WaitIdle();
  DestroyBuffer(device_, depth_word_buffer_);
  if (!CreateBuffer(device_, std::max<VkDeviceSize>(total, 4u << 20),
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                    false, depth_word_buffer_)) {
    depth_word_buffer_ = {};
    return Fail("depth word buffer");
  }
  const VkDescriptorBufferInfo info{depth_word_buffer_.buffer, 0, VK_WHOLE_SIZE};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = depth_word_set_;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  write.pBufferInfo = &info;
  device_.fn().vkUpdateDescriptorSets(device_.device(), 1, &write, 0, nullptr);
  return true;
}

// The buffer's parts for `texels` depth words: the source's floats, a zero stencil byte each, then the words.
namespace {
struct DepthWordParts {
  VkDeviceSize depth_bytes, stencil_bytes, total;
};
DepthWordParts DepthWordLayout(VkDeviceSize texels) {
  const VkDeviceSize depth_bytes = texels * 4, stencil_bytes = (texels + 15) & ~VkDeviceSize(15);
  return {depth_bytes, stencil_bytes, depth_bytes * 2 + stencil_bytes};
}
}  // namespace

bool VulkanRenderer::PrepareDepthWords(const TextureCache::GpuSource& source, uint32_t width, uint32_t height) {
  const auto it = resolved_.find(source.base);
  if (it == resolved_.end() || it->second.image.image != source.image || !it->second.depth || it->second.scale != 1 ||
      width > source.width || height > source.height) {
    return false;
  }
  return DepthWordPass() && EnsureDepthWordBuffer(DepthWordLayout(VkDeviceSize(width) * height).total);
}

void VulkanRenderer::RecordDepthWords(VkCommandBuffer cb, const TextureCache::GpuSource& source, VkImage image,
                                      uint32_t width, uint32_t height) {
  const Functions& f = device_.fn();
  const auto it = resolved_.find(source.base);
  const bool float24 = it != resolved_.end() && it->second.float24;
  const DepthWordParts parts = DepthWordLayout(VkDeviceSize(width) * height);
  auto barrier = [&](VkPipelineStageFlags2 src, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst, VkAccessFlags2 dst_access) {
    VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = src, b.srcAccessMask = src_access, b.dstStageMask = dst, b.dstAccessMask = dst_access;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &b;
    f.vkCmdPipelineBarrier2(cb, &dependency);
  };
  // After whatever read or wrote the buffer before (an earlier copy of this batch).
  barrier(VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
          VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  // The resolve's floats (its first `height` rows, `width` texels each), and zero stencil bytes.
  VkBufferImageCopy floats{};
  floats.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  floats.imageExtent = {width, height, 1};
  f.vkCmdCopyImageToBuffer(cb, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depth_word_buffer_.buffer, 1, &floats);
  // The resolve's stencil below the depth when it kept one (else 0).
  if (it != resolved_.end() && it->second.stencil_valid && it->second.stencil.width >= width &&
      it->second.stencil.height >= height) {
    Resolved& r = it->second;
    Transition(cb, r.stencil, r.stencil_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy stencil{};
    stencil.bufferOffset = parts.depth_bytes;
    stencil.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    stencil.imageExtent = {width, height, 1};
    f.vkCmdCopyImageToBuffer(cb, r.stencil.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depth_word_buffer_.buffer, 1, &stencil);
  } else {
    f.vkCmdFillBuffer(cb, depth_word_buffer_.buffer, parts.depth_bytes, parts.stencil_bytes, 0);
  }
  barrier(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
          VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  // A float to unorm24 (1) or to float24 (2), as the write-back converts it (DepthWord).
  const uint32_t texels = width * height;
  const uint32_t push[5] = {texels, float24 ? 2u : 1u, 0u, uint32_t(parts.depth_bytes / 4),
                            uint32_t((parts.depth_bytes + parts.stencil_bytes) / 4)};
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_word_pipeline_);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_word_pipeline_layout_, 0, 1, &depth_word_set_, 0, nullptr);
  f.vkCmdPushConstants(cb, depth_word_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
  f.vkCmdDispatch(cb, (texels + 63) / 64, 1, 1);
  barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
          VK_ACCESS_2_TRANSFER_READ_BIT);
  // Each word's bytes as the texel's (red the low byte: the stencil), as the memory the write-back leaves reads.
  VkBufferImageCopy words{};
  words.bufferOffset = parts.depth_bytes + parts.stencil_bytes;
  words.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  words.imageExtent = {width, height, 1};
  f.vkCmdCopyBufferToImage(cb, depth_word_buffer_.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &words);
  ++stats_.depth_word_textures;
}

bool VulkanRenderer::SampleBitsViews(Surface& s) {
  if (s.ms_bits && s.image_bits) return true;
  const VkFormat bits = s.key.depth ? VK_FORMAT_UNDEFINED : BitsFormat(s.image.format);
  if (bits == VK_FORMAT_UNDEFINED || !s.ms.image) return false;
  const Functions& f = device_.fn();
  for (Image* image : {&s.ms, &s.image}) {
    VkImageView& view = image == &s.ms ? s.ms_bits : s.image_bits;
    if (view) continue;
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image->image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = bits;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // Both images were made to take it (MUTABLE_FORMAT); a surface made before host MSAA was on was not.
    VkImageViewUsageCreateInfo usage{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
    usage.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.pNext = &usage;
    if (f.vkCreateImageView(device_.device(), &info, nullptr, &view) != VK_SUCCESS) {
      view = VK_NULL_HANDLE;
      return false;
    }
  }
  return true;
}

void VulkanRenderer::ResolveSamples(VkCommandBuffer cb, Surface& s, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                    bool one_sample) {
  // What was drawn within what is read (a draw's scissor usually spans the whole surface, far more than it covers).
  const int32_t left = std::max({s.drawn[0], x0, 0}), top = std::max({s.drawn[1], y0, 0});
  const int32_t right = std::min({s.drawn[2], x1, int32_t(s.image.width)});
  const int32_t bottom = std::min({s.drawn[3], y1, int32_t(s.image.height)});
  const bool views = s.views.image != VK_NULL_HANDLE;  // what the layers hold newer, drawn as views or not now
  if ((!s.ms.image && !views) || right <= left || bottom <= top) return;
  one_sample = !views && one_sample && s.key.depth == 0 && s.bits_alias && SampleBitsViews(s);
  // What stays to resolve: nothing once the read covers all that was drawn; less when it covers a band across it
  // (the rows or columns it spans); else all of it (resolved again when read).
  int32_t* d = s.drawn;
  if (one_sample) {
    // The samples stay to resolve: what reads the surface next (the presented frame) averages them.
  } else if (x0 <= d[0] && x1 >= d[2]) {
    if (y0 <= d[1]) d[1] = std::max(d[1], y1);
    if (y1 >= d[3]) d[3] = std::min(d[3], y0);
  } else if (y0 <= d[1] && y1 >= d[3]) {
    if (x0 <= d[0]) d[0] = std::max(d[0], x1);
    if (x1 >= d[2]) d[2] = std::min(d[2], x0);
  }
  if (d[2] <= d[0] || d[3] <= d[1]) d[0] = d[1] = INT32_MAX, d[2] = d[3] = INT32_MIN;
  if (views) {
    // The layers' pixels into the rows (a copy each sample's rows: nothing averaged, nothing lost).
    CopyViews(cb, s, left, top, right, bottom, false);
    return;
  }
  ++stats_.sample_resolves;
  stats_.sample_resolve_pixels += uint64_t(right - left) * uint64_t(bottom - top);
  const bool in_batch = batch_open_ && cb == current_piece_;  // not the presenter's command buffer
  if (in_batch) GpuMark(batch(), cb, kGpuSampleResolves);
  const Functions& f = device_.fn();
  const bool depth = s.key.depth != 0;
  const VkImageLayout attachment =
      depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  const VkImageAspectFlags aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  // After the passes that drew the samples (a pass reads and writes its attachments: nothing orders two passes).
  VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &barrier;
  f.vkCmdPipelineBarrier2(cb, &dependency);
  Transition(cb, s.ms, s.ms_layout, attachment, aspect);
  Transition(cb, s.image, s.layout, attachment, aspect);
  // An empty pass whose attachment resolves at its end: colour averaged, depth and stencil sample 0.
  VkRenderingAttachmentInfo a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  // One sample through the integer views (only integer formats resolve one sample of a colour).
  a.imageView = one_sample ? s.ms_bits : s.ms.view;
  a.imageLayout = attachment;
  a.resolveMode = depth || one_sample ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT : VK_RESOLVE_MODE_AVERAGE_BIT;
  a.resolveImageView = one_sample ? s.image_bits : s.image.view;
  a.resolveImageLayout = attachment;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  // The samples are read, never written: not stored back (STORE would write the whole area again, as much traffic
  // as the load). The resolve attachment is written whatever the store op.
  a.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{left, top}, {uint32_t(right - left), uint32_t(bottom - top)}};
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = depth ? 0 : 1;
  rendering.pColorAttachments = depth ? nullptr : &a;
  rendering.pDepthAttachment = depth ? &a : nullptr;
  rendering.pStencilAttachment = depth ? &a : nullptr;
  f.vkCmdBeginRendering(cb, &rendering);
  f.vkCmdEndRendering(cb);
  f.vkCmdPipelineBarrier2(cb, &dependency);  // the passes after it may draw the samples again
}

bool VulkanRenderer::CreateSamples(Surface& s) {
  const VkImageUsageFlags usage =
      (s.key.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
      VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const VkImageAspectFlags aspect =
      s.key.depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  const VkFormat alias = s.key.depth ? VK_FORMAT_UNDEFINED : BitsFormat(s.image.format);
  // ANY360_NO_SAMPLE_POOL=1: every surface's samples created anew (the A/B of the pool).
  static const bool pooled = std::getenv("ANY360_NO_SAMPLE_POOL") == nullptr;
  if (pooled) {
    // Samples another surface of the same size and format dropped, once their batch has run: the same usage and
    // alias (both follow from the format), so the image is the one CreateImage2D would make.
    std::lock_guard lock(sample_pool_mutex_);
    for (size_t i = 0; i < sample_pool_.size(); ++i) {
      SpareSamples& spare = sample_pool_[i];
      if (spare.samples != samples_ || spare.ms.format != s.image.format || spare.ms.width != s.image.width ||
          spare.ms.height != s.image.height) {
        continue;
      }
      s.ms = spare.ms;
      s.ms_bits = spare.bits;
      sample_pool_[i] = sample_pool_.back();
      sample_pool_.pop_back();
      ++stats_.samples_reused;
      s.ms_layout = VK_IMAGE_LAYOUT_UNDEFINED;  // its content is not this surface's: discarded at its first use
      s.drawn[0] = s.drawn[1] = INT32_MAX, s.drawn[2] = s.drawn[3] = INT32_MIN;
      return true;
    }
  }
  if (!CreateImage2D(device_, s.image.width, s.image.height, s.image.format, usage, aspect, s.ms, samples_, alias)) {
    DestroyImage(device_, s.ms);
    return false;
  }
  s.ms_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  s.drawn[0] = s.drawn[1] = INT32_MAX, s.drawn[2] = s.drawn[3] = INT32_MIN;
  return true;
}

void VulkanRenderer::GiveSamplesBack(Surface* s, const int32_t area[4]) {
  if (!s || s->ms.image || s->use_views || !s->paired || samples_ == VK_SAMPLE_COUNT_1_BIT) return;
  const int32_t* w = s->written;
  if (w[2] > w[0] && w[3] > w[1] && (area[0] > w[0] || area[1] > w[1] || area[2] < w[2] || area[3] < w[3])) return;
  if (!CreateSamples(*s)) return;
  target_memo_.valid = false;  // its pipeline had one sample
  ++stats_.samples_given_back;
}

void VulkanRenderer::FreeSpareSamples(bool all) {
  // Only samples of finished batches are in the pool: nothing on the GPU uses them, freed at once.
  const auto oldest = std::chrono::steady_clock::now() - std::chrono::seconds(2);
  std::lock_guard lock(sample_pool_mutex_);
  for (size_t i = 0; i < sample_pool_.size();) {
    SpareSamples& spare = sample_pool_[i];
    if (!all && spare.since > oldest) {
      ++i;
      continue;
    }
    DestroyImageView(device_, spare.bits);
    DestroyImage(device_, spare.ms);
    sample_pool_[i] = sample_pool_.back();
    sample_pool_.pop_back();
  }
}

void VulkanRenderer::DropSamples(Surface& s, int32_t top, int32_t bottom, bool whole_rows) {
  if (s.views.image) {
    // The rows are about to be written outside the layers, and loaded into them again before the next pass draws
    // them. Rows the write replaces whole need nothing from the layers. What the layers hold newer goes into the rows
    // first when the rows newer in the rows (those written, with any stale already) would reach it: the two sides
    // never both hold newer rows. Apart, it stays in the layers, copied when something reads it (ResolveSamples).
    if (whole_rows) ShrinkDrawn(s, INT32_MIN, top, INT32_MAX, bottom);
    const int32_t stale_top = std::min(s.views_stale[0], top), stale_bottom = std::max(s.views_stale[1], bottom);
    if (s.drawn[2] > s.drawn[0] && stale_bottom > s.drawn[1] && stale_top < s.drawn[3]) {
      EndRendering();
      ResolveSamples(Record(), s, INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX);
    }
    s.StaleRows(top, bottom);
  }
  if (!s.ms.image) return;
  EndRendering();
  ResolveSamples(Record(), s, INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX);
  // The batch may still draw into it: pooled after it has run (with its integer view), for the next surface of its
  // size and format; freed if none takes it.
  batch().spare_samples.push_back({s.ms, s.ms_bits, samples_, {}});
  s.ms_bits = VK_NULL_HANDLE;
  s.ms = Image{};
  s.ms_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  target_memo_.valid = false;  // its pipeline had the samples
  ++stats_.samples_dropped;
}

bool VulkanRenderer::UseViews(Surface& s, bool views) {
  if (!views) {
    if (!s.use_views) return true;
    // Drawn as rows from now on. What the layers hold newer stays there until something needs it in the rows (a
    // draw over those rows, a read: ResolveSamples), often never (a clear over it first).
    s.use_views = false;  // what is drawn in its rows from now on is loaded into the layers again (GrowDrawn)
    target_memo_.valid = false;
    return true;
  }
  if (s.ms.image) DropSamples(s);  // a 2x pass draws its two samples: no host MSAA over them
  const VkImageAspectFlags aspect =
      s.key.depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  if (!s.views.image) {
    // A layer a sample, each half the rows (the rows hold a pixel's two samples one under the other).
    const VkImageUsageFlags usage = (s.key.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                                 : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
                                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                    VK_IMAGE_USAGE_SAMPLED_BIT;  // depth resolves read a layer
    if (!CreateImage2DArray(device_, s.image.width, s.image.height / 2, 2, s.image.format, usage, aspect, s.views)) {
      DestroyImage(device_, s.views);
      return Fail("2x MSAA layers");
    }
    s.views_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    s.StaleRows(0, INT32_MAX);  // all of it, once
    // The copies' buffer large enough for all its rows, both orders (depth: the stencil's bytes too).
    const VkDeviceSize texels = VkDeviceSize(s.image.height) * ((s.image.width + 15) & ~15u);
    const VkDeviceSize need = 2 * ((texels * ViewTexelBytes(s) + 15) & ~VkDeviceSize(15)) +
                              (s.key.depth ? 2 * ((texels + 15) & ~VkDeviceSize(15)) : 0);
    if (!ViewRowsPass(need)) return false;
  }
  if (s.StaleViews()) {
    // The rows written outside the layers since they matched, into the layers.
    EndRendering();
    CopyViews(Record(), s, 0, s.views_stale[0], int32_t(s.image.width), s.views_stale[1], true);
    s.FreshViews();
    s.drawn[0] = s.drawn[1] = INT32_MAX, s.drawn[2] = s.drawn[3] = INT32_MIN;
  }
  if (!s.use_views) {
    s.use_views = true;
    target_memo_.valid = false;
  }
  return true;
}

void VulkanRenderer::CopyViews(VkCommandBuffer cb, Surface& s, int32_t left, int32_t top, int32_t right, int32_t bottom,
                               bool into_views) {
  // Host rows of the rows image: a pixel row is 2 x scale of them, sample 0's scale rows then sample 1's; a layer's
  // pixel row is scale rows.
  const int32_t sc = int32_t(scale_), pixel_rows = 2 * sc;
  left = std::max(left, 0), right = std::min(right, int32_t(s.image.width));
  top = std::max(top, 0) / pixel_rows, bottom = (std::min(bottom, int32_t(s.image.height)) + pixel_rows - 1) / pixel_rows;
  if (right <= left || bottom <= top) return;
  const Functions& f = device_.fn();
  const VkImageAspectFlags aspect =
      s.key.depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  // Timed as layer copies (not in the presenter's command buffer).
  if (batch_open_ && cb == current_piece_) GpuMark(batch(), cb, kGpuLayerCopies);
  // After what wrote either image (a pass reads and writes its attachments: nothing orders it with a copy).
  VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &barrier;
  f.vkCmdPipelineBarrier2(cb, &dependency);
  if (batch_open_ && cb == current_piece_ && views_load_draw_ && ViewsCopyDraw(cb, s, left, top, right, bottom, into_views)) {
    ++(into_views ? stats_.view_loads : stats_.view_resolves);
    stats_.view_resolve_pixels += uint64_t(right - left) * uint64_t(bottom - top) * uint64_t(pixel_rows);
    f.vkCmdPipelineBarrier2(cb, &dependency);
    return;
  }
  if (batch_open_ && cb == current_piece_ && views_load_draw_ && depth_sets_ + 2 > kDepthSets) ++stats_.view_copies_pool_full;
  if (into_views && s.key.depth) {
    // Copied: all its rows, what its layers hold newer copied into them first.
    const int32_t* d = s.drawn;
    if (d[2] > d[0] && d[3] > d[1]) {
      CopyViews(cb, s, d[0], d[1], d[2], d[3], false);
      s.drawn[0] = s.drawn[1] = INT32_MAX, s.drawn[2] = s.drawn[3] = INT32_MIN;
    }
    left = 0, right = int32_t(s.image.width), top = 0, bottom = (int32_t(s.image.height) + pixel_rows - 1) / pixel_rows;
  }
  Image& from = into_views ? s.image : s.views;
  Image& to = into_views ? s.views : s.image;
  Transition(cb, from, into_views ? s.layout : s.views_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, aspect);
  Transition(cb, to, into_views ? s.views_layout : s.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, aspect);
  ++(into_views ? stats_.view_loads : stats_.view_resolves);
  stats_.view_resolve_pixels += uint64_t(right - left) * uint64_t(bottom - top) * uint64_t(pixel_rows);
  // In a batch: the rows through the buffer, each order a single copy and a compute pass between (a copy a row band
  // of a pixel's sample cost the GPU far more than the bytes: thousands of regions a frame).
  const uint32_t width = uint32_t(right - left), row_texels = (width + 15) & ~15u;  // rows of 16-byte words
  const uint32_t pixels = uint32_t(bottom - top), rows = pixels * uint32_t(pixel_rows), layer_rows = pixels * uint32_t(sc);
  struct Part {
    VkImageAspectFlags aspect;
    uint32_t bytes;  // a texel's in the buffer
  };
  const Part parts[2] = {{VkImageAspectFlags(s.key.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), ViewTexelBytes(s)},
                         {VK_IMAGE_ASPECT_STENCIL_BIT, 1}};
  const uint32_t part_count = s.key.depth ? 2 : 1;
  VkDeviceSize need = 0;
  for (uint32_t p = 0; p < part_count; ++p) need += 2 * ((VkDeviceSize(rows) * row_texels * parts[p].bytes + 15) & ~VkDeviceSize(15));
  if (batch_open_ && cb == current_piece_ && view_rows_pipeline_ && view_rows_buffer_.size >= need) {
    ++stats_.view_copies_buffer;
    auto memory = [&](VkPipelineStageFlags2 src, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst, VkAccessFlags2 dst_access) {
      VkMemoryBarrier2 b{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
      b.srcStageMask = src, b.srcAccessMask = src_access, b.dstStageMask = dst, b.dstAccessMask = dst_access;
      VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      d.memoryBarrierCount = 1;
      d.pMemoryBarriers = &b;
      f.vkCmdPipelineBarrier2(cb, &d);
    };
    VkDeviceSize at = 0;
    VkDeviceSize rows_at[2], layers_at[2];
    for (uint32_t p = 0; p < part_count; ++p) {
      const VkDeviceSize block = (VkDeviceSize(rows) * row_texels * parts[p].bytes + 15) & ~VkDeviceSize(15);
      rows_at[p] = at, layers_at[p] = at + block;
      at += 2 * block;
    }
    VkBufferImageCopy copies[4]{};
    uint32_t count = 0;
    if (sc == 1) {
      // A layer's pixel rows are every other row of the rows image: the buffer holds the rows image's order, each
      // layer copied with a row length of two rows from its first row (no reordering pass).
      VkBufferImageCopy rows_copies[2]{}, layer_copies[4]{};
      for (uint32_t p = 0; p < part_count; ++p) {
        VkBufferImageCopy& r = rows_copies[p];
        r.bufferOffset = rows_at[p];
        r.bufferRowLength = row_texels;
        r.imageSubresource = {parts[p].aspect, 0, 0, 1};
        r.imageOffset = {left, top * pixel_rows, 0};
        r.imageExtent = {width, rows, 1};
        for (uint32_t layer = 0; layer < 2; ++layer) {
          VkBufferImageCopy& l = layer_copies[2 * p + layer];
          l.bufferOffset = rows_at[p] + VkDeviceSize(layer) * row_texels * parts[p].bytes;
          l.bufferRowLength = 2 * row_texels;
          l.imageSubresource = {parts[p].aspect, 0, into_views ? layer : SampleLayer(layer), 1};
          l.imageOffset = {left, top, 0};
          l.imageExtent = {width, layer_rows, 1};
        }
      }
      if (into_views) {
        f.vkCmdCopyImageToBuffer(cb, from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, view_rows_buffer_.buffer, part_count, rows_copies);
      } else {
        f.vkCmdCopyImageToBuffer(cb, from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, view_rows_buffer_.buffer, 2 * part_count, layer_copies);
      }
      memory(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
             VK_ACCESS_2_TRANSFER_READ_BIT);
      if (into_views && one_sample_2x_) {
        const VkBufferImageCopy sample0[2] = {layer_copies[0], layer_copies[2]};  // each part's layer 0 alone
        f.vkCmdCopyBufferToImage(cb, view_rows_buffer_.buffer, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, part_count, sample0);
      } else if (into_views) {
        f.vkCmdCopyBufferToImage(cb, view_rows_buffer_.buffer, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2 * part_count, layer_copies);
      } else {
        f.vkCmdCopyBufferToImage(cb, view_rows_buffer_.buffer, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, part_count, rows_copies);
      }
      f.vkCmdPipelineBarrier2(cb, &dependency);
      return;
    }
    // The source's copy: the rows image's band, or each layer's.
    for (uint32_t p = 0; p < part_count; ++p) {
      for (uint32_t layer = 0; layer < (into_views ? 1u : 2u); ++layer) {
        VkBufferImageCopy& c = copies[count++];
        c.bufferRowLength = row_texels;
        c.imageSubresource = {parts[p].aspect, 0, into_views ? layer : SampleLayer(layer), 1};
        if (into_views) {
          c.bufferOffset = rows_at[p];
          c.imageOffset = {left, top * pixel_rows, 0};
          c.imageExtent = {width, rows, 1};
        } else {
          c.bufferOffset = layers_at[p] + VkDeviceSize(layer) * layer_rows * row_texels * parts[p].bytes;
          c.imageOffset = {left, top * sc, 0};
          c.imageExtent = {width, layer_rows, 1};
        }
      }
    }
    f.vkCmdCopyImageToBuffer(cb, from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, view_rows_buffer_.buffer, count, copies);
    memory(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
           VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, view_rows_pipeline_);
    f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, view_rows_pipeline_layout_, 0, 1, &view_rows_set_, 0, nullptr);
    for (uint32_t p = 0; p < part_count; ++p) {
      const uint32_t row_words = row_texels * parts[p].bytes / 16;
      const uint32_t push[6] = {row_words, rows, uint32_t(sc), uint32_t(rows_at[p] / 16), uint32_t(layers_at[p] / 16),
                                into_views ? 1u : 0u};
      // The parts' ranges of the buffer are apart, but the set binds all of it: ordered, so that the synchronization
      // validation the tests run under has no write after write to report.
      if (p) {
        memory(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
               VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
      }
      f.vkCmdPushConstants(cb, view_rows_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push);
      f.vkCmdDispatch(cb, (row_words + 63) / 64, rows, 1);
    }
    memory(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
           VK_ACCESS_2_TRANSFER_READ_BIT);
    // The destination's copy, from the other order.
    count = 0;
    for (uint32_t p = 0; p < part_count; ++p) {
      for (uint32_t layer = 0; layer < (into_views && !one_sample_2x_ ? 2u : 1u); ++layer) {
        VkBufferImageCopy& c = copies[count++];
        c.bufferRowLength = row_texels;
        c.imageSubresource = {parts[p].aspect, 0, layer, 1};
        if (into_views) {
          c.bufferOffset = layers_at[p] + VkDeviceSize(layer) * layer_rows * row_texels * parts[p].bytes;
          c.imageOffset = {left, top * sc, 0};
          c.imageExtent = {width, layer_rows, 1};
        } else {
          c.bufferOffset = rows_at[p];
          c.imageOffset = {left, top * pixel_rows, 0};
          c.imageExtent = {width, rows, 1};
        }
      }
    }
    f.vkCmdCopyBufferToImage(cb, view_rows_buffer_.buffer, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, copies);
    f.vkCmdPipelineBarrier2(cb, &dependency);  // before what draws or reads either image (or the buffer) next
    return;
  }
  // Elsewhere (a one-time command buffer: a read-back, the presenter): a copy a pixel row's sample.
  ++stats_.view_copies_by_rows;
  view_regions_.clear();
  for (int32_t row = top; row < bottom; ++row) {
    for (uint32_t sample = 0; sample < (into_views && one_sample_2x_ ? 1u : 2u); ++sample) {
      VkImageCopy region{};
      region.srcSubresource = region.dstSubresource = {aspect, 0, 0, 1};
      (into_views ? region.dstSubresource : region.srcSubresource).baseArrayLayer = into_views ? sample : SampleLayer(sample);
      const VkOffset3D rows{left, (2 * row + int32_t(sample)) * sc, 0}, layer{left, row * sc, 0};
      region.srcOffset = into_views ? rows : layer;
      region.dstOffset = into_views ? layer : rows;
      region.extent = {uint32_t(right - left), uint32_t(sc), 1};
      view_regions_.push_back(region);
    }
  }
  f.vkCmdCopyImage(cb, from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   uint32_t(view_regions_.size()), view_regions_.data());
  f.vkCmdPipelineBarrier2(cb, &dependency);  // before what draws or reads either image next
}

uint32_t VulkanRenderer::ViewTexelBytes(const Surface& s) const {
  if (s.key.depth) return 4;  // the depth aspect copied out: 4 bytes a texel (D24 in a word, or a float)
  const VkFormat format = s.image.format;
  return format == VK_FORMAT_R16G16B16A16_SFLOAT || format == VK_FORMAT_R16G16B16A16_SNORM ||
                 format == VK_FORMAT_R32G32_SFLOAT
             ? 8
             : 4;
}

std::vector<uint32_t> BuildViewRowsShader();  // view_rows_shader.cpp

bool VulkanRenderer::ViewRowsPass(VkDeviceSize need) {
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  if (!view_rows_pipeline_) {
    const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout_info.bindingCount = 1;
    layout_info.pBindings = &binding;
    if (f.vkCreateDescriptorSetLayout(d, &layout_info, nullptr, &view_rows_layout_) != VK_SUCCESS) return Fail("view rows set layout");
    const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 24};
    VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &view_rows_layout_;
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges = &push;
    if (f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &view_rows_pipeline_layout_) != VK_SUCCESS) {
      return Fail("view rows pipeline layout");
    }
    const std::vector<uint32_t> code = BuildViewRowsShader();
    VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module_info.codeSize = code.size() * 4;
    module_info.pCode = code.data();
    VkShaderModule module = VK_NULL_HANDLE;
    if (f.vkCreateShaderModule(d, &module_info, nullptr, &module) != VK_SUCCESS) return Fail("view rows shader");
    VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline_info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline_info.stage.module = module;
    pipeline_info.stage.pName = "main";
    pipeline_info.layout = view_rows_pipeline_layout_;
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult created = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
    f.vkDestroyShaderModule(d, module, nullptr);
    if (created != VK_SUCCESS) return Fail("view rows pipeline");
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool_info.maxSets = 1;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes = &size;
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &view_rows_layout_;
    if (f.vkCreateDescriptorPool(d, &pool_info, nullptr, &view_rows_pool_) != VK_SUCCESS ||
        (alloc.descriptorPool = view_rows_pool_, f.vkAllocateDescriptorSets(d, &alloc, &view_rows_set_)) != VK_SUCCESS) {
      f.vkDestroyPipeline(d, pipeline, nullptr);
      return Fail("view rows set");
    }
    view_rows_pipeline_ = pipeline;
  }
  if (view_rows_buffer_.size >= need) return true;
  // Grown (when a larger surface takes layers): the batches that use the old one run first.
  Flush();
  WaitIdle();
  DestroyBuffer(device_, view_rows_buffer_);
  if (!CreateBuffer(device_, std::max<VkDeviceSize>(need, 8u << 20),
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                    false, view_rows_buffer_)) {
    view_rows_buffer_ = {};
    return Fail("view rows buffer");
  }
  const VkDescriptorBufferInfo info{view_rows_buffer_.buffer, 0, VK_WHOLE_SIZE};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = view_rows_set_;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  write.pBufferInfo = &info;
  f.vkUpdateDescriptorSets(d, 1, &write, 0, nullptr);
  return true;
}

void VulkanRenderer::Transition(VkCommandBuffer cb, Image& image, VkImageLayout& layout, VkImageLayout to,
                                VkImageAspectFlags aspect) {
  if (layout == to) return;
  VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
  // The stages and accesses an image in `layout` is used by: waited for (their writes made available), and those of
  // `to` made to wait. Not every stage of the GPU: a resolve, a copy or a write-back between two render passes no
  // longer drains all the work before it. GENERAL and anything else stays a full barrier.
  const auto scope = [](VkImageLayout l, VkPipelineStageFlags2& stages, VkAccessFlags2& reads, VkAccessFlags2& writes) {
    switch (l) {
      case VK_IMAGE_LAYOUT_UNDEFINED:
        stages = VK_PIPELINE_STAGE_2_NONE, reads = writes = VK_ACCESS_2_NONE;
        return;
      case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        stages = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        reads = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT, writes = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        return;
      case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        // Depth and stencil resolves (a pass's resolve attachment) run at the colour output stage, as colour writes.
        stages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        reads = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
        writes = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        return;
      case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
        stages = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, reads = VK_ACCESS_2_TRANSFER_READ_BIT, writes = VK_ACCESS_2_NONE;
        return;
      case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        stages = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, reads = VK_ACCESS_2_NONE, writes = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        return;
      case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
        stages = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        reads = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, writes = VK_ACCESS_2_NONE;
        return;
      default:
        stages = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        reads = VK_ACCESS_2_MEMORY_READ_BIT, writes = VK_ACCESS_2_MEMORY_WRITE_BIT;
        return;
    }
  };
  VkAccessFlags2 old_reads, old_writes, new_reads, new_writes;
  scope(layout, barrier.srcStageMask, old_reads, old_writes);
  scope(to, barrier.dstStageMask, new_reads, new_writes);
  barrier.srcAccessMask = old_writes;  // reads before need only the execution dependency
  barrier.dstAccessMask = new_reads | new_writes;
  if (barrier.dstStageMask == VK_PIPELINE_STAGE_2_NONE) barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.oldLayout = layout;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image.image;
  barrier.subresourceRange = {aspect, 0, 1, 0, image.layers};
  VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dependency.imageMemoryBarrierCount = 1;
  dependency.pImageMemoryBarriers = &barrier;
  device_.fn().vkCmdPipelineBarrier2(cb, &dependency);
  layout = to;
}

bool VulkanRenderer::ClearColor(const SurfaceKey& key, const float rgba[4]) {
  Surface* s = GetSurface(key);  // first: a new surface's zeros are recorded in the batch the flush submits
  Flush();     // what was drawn before comes first
  WaitIdle();  // and the submitter thread is done with the queue the one-time submit below uses
  if (!s || key.depth) return false;
  if (s->group) MarkWritten(s, 0, int32_t(s->image.height));
  s->depth_over_row = s->format_over_row = SIZE_MAX;
  EdramChanged();
  const Functions& f = device_.fn();
  return device_.Submit([&](VkCommandBuffer cb) {
    Transition(cb, s->image, s->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkClearColorValue color;
    std::memcpy(color.float32, rgba, sizeof(color.float32));
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    f.vkCmdClearColorImage(cb, s->image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    if (s->ms.image) {
      Transition(cb, s->ms, s->ms_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      f.vkCmdClearColorImage(cb, s->ms.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
      s->drawn[0] = s->drawn[1] = INT32_MAX, s->drawn[2] = s->drawn[3] = INT32_MIN;
    }
    if (s->views.image) {
      Transition(cb, s->views, s->views_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      const VkImageSubresourceRange layers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, s->views.layers};
      f.vkCmdClearColorImage(cb, s->views.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &layers);
      s->drawn[0] = s->drawn[1] = INT32_MAX, s->drawn[2] = s->drawn[3] = INT32_MIN;
      s->FreshViews();
    }
  });
}

bool VulkanRenderer::ClearDepthStencil(const SurfaceKey& key, float depth, uint32_t stencil) {
  Surface* s = GetSurface(key);  // first: a new surface's zeros are recorded in the batch the flush submits
  Flush();     // what was drawn before comes first
  WaitIdle();  // and the submitter thread is done with the queue the one-time submit below uses
  if (!s || !key.depth) return false;
  if (s->group) MarkWritten(s, 0, int32_t(s->image.height));
  EdramChanged();
  const Functions& f = device_.fn();
  return device_.Submit([&](VkCommandBuffer cb) {
    const VkImageAspectFlags aspects = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    Transition(cb, s->image, s->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, aspects);
    const VkClearDepthStencilValue value{ClearDepth(depth), stencil};
    VkImageSubresourceRange range{aspects, 0, 1, 0, 1};
    f.vkCmdClearDepthStencilImage(cb, s->image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
    if (s->ms.image) {
      Transition(cb, s->ms, s->ms_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, aspects);
      f.vkCmdClearDepthStencilImage(cb, s->ms.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
      s->drawn[0] = s->drawn[1] = INT32_MAX, s->drawn[2] = s->drawn[3] = INT32_MIN;
    }
    if (s->views.image) {
      Transition(cb, s->views, s->views_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, aspects);
      const VkImageSubresourceRange layers{aspects, 0, 1, 0, s->views.layers};
      f.vkCmdClearDepthStencilImage(cb, s->views.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &layers);
      s->drawn[0] = s->drawn[1] = INT32_MAX, s->drawn[2] = s->drawn[3] = INT32_MIN;
      s->FreshViews();
    }
  });
}

bool VulkanRenderer::ReadBack(const SurfaceKey& key, uint32_t width, uint32_t height, std::vector<uint8_t>& bytes) {
  // A surface made here is cleared in the open batch: made before the flush, so that its clear runs before the
  // copy below (a separate submission).
  Surface* s = GetSurface(key);
  Flush();  // what was drawn before comes first
  WaitIdle();  // and guest memory has what the batches write into it
  if (!s || key.depth || width > s->image.width || height > s->image.height) return false;
  if (SyncAliases(*s, 0, 0, int32_t(height))) {  // what was drawn over the same EDRAM at another base, in it before it is read
    Flush();
    WaitIdle();
  }
  const Functions& f = device_.fn();
  // Every host colour format is 4 bytes a texel but the four-component 16-bit and two-component 32-bit ones.
  const VkFormat format = ColorTargetFormat(key.format);
  const uint32_t texel_bytes = format == VK_FORMAT_R16G16B16A16_SFLOAT || format == VK_FORMAT_R16G16B16A16_SNORM ||
                                       format == VK_FORMAT_R32G32_SFLOAT
                                   ? 8
                                   : 4;
  Buffer readback;
  const VkDeviceSize size = VkDeviceSize(width) * height * texel_bytes;
  if (!CreateBuffer(device_, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, readback)) return false;
  const bool ok = device_.Submit([&](VkCommandBuffer cb) {
    ResolveSamples(cb, *s, 0, 0, int32_t(width), int32_t(height));
    Transition(cb, s->image, s->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {width, height, 1};
    f.vkCmdCopyImageToBuffer(cb, s->image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
  });
  if (ok) {
    bytes.resize(size_t(size));
    std::memcpy(bytes.data(), readback.mapped, size_t(size));
  }
  DestroyBuffer(device_, readback);
  return ok;
}

bool VulkanRenderer::WriteRowsForTests(const SurfaceKey& key, uint32_t top, uint32_t width, uint32_t height,
                                       const std::vector<uint8_t>& bytes) {
  Surface* s = GetSurface(key);
  Flush();
  WaitIdle();
  if (!s || key.depth || s->ms.image || s->views.image || width > s->image.width || top + height > s->image.height ||
      bytes.size() != size_t(width) * height * 4) {
    return false;
  }
  Buffer upload;
  if (!CreateBuffer(device_, bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, upload)) return false;
  std::memcpy(upload.mapped, bytes.data(), bytes.size());
  const Functions& f = device_.fn();
  const bool ok = device_.Submit([&](VkCommandBuffer cb) {
    Transition(cb, s->image, s->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageOffset = {0, int32_t(top), 0};
    region.imageExtent = {width, height, 1};
    f.vkCmdCopyBufferToImage(cb, upload.buffer, s->image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  });
  DestroyBuffer(device_, upload);
  return ok;
}

bool VulkanRenderer::TransferViewsForTests(const SurfaceKey& key, bool layers, bool write, std::vector<uint8_t>& texels,
                                           std::vector<uint8_t>& stencil) {
  Surface* s = GetSurface(key);
  if (!s || s->ms.image || (!s->views.image && (!UseViews(*s, true) || !UseViews(*s, false)))) return false;
  Flush();
  WaitIdle();
  Image& image = layers ? s->views : s->image;
  VkImageLayout& layout = layers ? s->views_layout : s->layout;
  const uint32_t count = layers ? 2 : 1;
  const VkDeviceSize pixels = VkDeviceSize(image.width) * image.height * count, bytes = pixels * ViewTexelBytes(*s);
  const VkDeviceSize stencil_offset = (bytes + 15) & ~VkDeviceSize(15);
  if (write && (texels.size() != bytes || (key.depth && stencil.size() != pixels))) return false;
  Buffer buffer;
  if (!CreateBuffer(device_, stencil_offset + pixels, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true,
                    buffer)) {
    return false;
  }
  if (write) {
    std::memcpy(buffer.mapped, texels.data(), size_t(bytes));
    if (key.depth) std::memcpy(static_cast<uint8_t*>(buffer.mapped) + stencil_offset, stencil.data(), size_t(pixels));
  }
  const Functions& f = device_.fn();
  const VkImageAspectFlags first = key.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  const bool ok = device_.Submit([&](VkCommandBuffer cb) {
    const VkImageLayout to = write ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    Transition(cb, image, layout, to, key.depth ? first | VK_IMAGE_ASPECT_STENCIL_BIT : first);
    VkBufferImageCopy regions[2] = {};
    regions[0].imageSubresource = {first, 0, 0, count};
    regions[0].imageExtent = {image.width, image.height, 1};
    regions[1] = regions[0];
    regions[1].bufferOffset = stencil_offset;
    regions[1].imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
    const uint32_t parts = key.depth ? 2 : 1;
    if (write) f.vkCmdCopyBufferToImage(cb, buffer.buffer, image.image, to, parts, regions);
    else f.vkCmdCopyImageToBuffer(cb, image.image, to, buffer.buffer, parts, regions);
  });
  if (ok && write) {
    s->FreshViews();
    s->drawn[0] = s->drawn[1] = INT32_MAX, s->drawn[2] = s->drawn[3] = INT32_MIN;
  } else if (ok) {
    texels.resize(size_t(bytes));
    std::memcpy(texels.data(), buffer.mapped, size_t(bytes));
    stencil.assign(key.depth ? size_t(pixels) : 0, 0);
    if (key.depth) std::memcpy(stencil.data(), static_cast<const uint8_t*>(buffer.mapped) + stencil_offset, size_t(pixels));
    if (image.format == VK_FORMAT_D24_UNORM_S8_UINT) {
      for (size_t i = 3; i < texels.size(); i += 4) texels[i] = 0;
    }
  }
  DestroyBuffer(device_, buffer);
  return ok;
}

bool VulkanRenderer::CopyViewsForTests(const SurfaceKey& key, const int32_t rect[4], bool into_views) {
  Surface* s = GetSurface(key);
  if (!s || !s->views.image) return false;
  EndRendering();
  CopyViews(Record(), *s, rect[0], rect[1], rect[2], rect[3], into_views);
  Flush();
  WaitIdle();
  return true;
}

bool VulkanRenderer::MakeViewsForTests(const SurfaceKey& key) {
  Surface* s = GetSurface(key);
  if (!s || !key.depth || !UseViews(*s, true) || !UseViews(*s, false)) return false;
  Flush();
  WaitIdle();
  return !s->StaleViews();
}

bool VulkanRenderer::CopyColourWordsForTests(const SurfaceKey& colour, const SurfaceKey& depth, uint32_t colour_row,
                                             uint32_t depth_row, uint32_t rows, bool load_views) {
  Surface* c = GetSurface(colour);
  Surface* d = GetSurface(depth);
  if (!c || !d || colour.depth || !depth.depth) return false;
  bool ok = CopyColourWords(*c, *d, colour_row, depth_row, rows);
  if (ok && load_views && d->views.image) ok = UseViews(*d, true) && UseViews(*d, false);
  Flush();
  WaitIdle();
  return ok && stats_.failed == 0;
}

bool VulkanRenderer::ReadDepthStencilForTests(const SurfaceKey& key, bool layers, std::vector<uint32_t>& depth,
                                              std::vector<uint8_t>& stencil) {
  Surface* s = GetSurface(key);
  Flush();
  WaitIdle();
  if (!s || !key.depth || (layers && !s->views.image)) return false;
  Image& image = layers ? s->views : s->image;
  VkImageLayout& layout = layers ? s->views_layout : s->layout;
  const uint32_t count = layers ? 2 : 1;
  const VkDeviceSize texels = VkDeviceSize(image.width) * image.height * count;
  const VkDeviceSize stencil_offset = (texels * 4 + 15) & ~VkDeviceSize(15);
  Buffer readback;
  if (!CreateBuffer(device_, stencil_offset + texels, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, readback)) return false;
  const Functions& f = device_.fn();
  const bool ok = device_.Submit([&](VkCommandBuffer cb) {
    Transition(cb, image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    VkBufferImageCopy regions[2] = {};
    regions[0].imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, count};
    regions[0].imageExtent = {image.width, image.height, 1};
    regions[1] = regions[0];
    regions[1].bufferOffset = stencil_offset;
    regions[1].imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
    f.vkCmdCopyImageToBuffer(cb, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 2, regions);
  });
  if (ok) {
    depth.resize(size_t(texels));
    stencil.resize(size_t(texels));
    std::memcpy(depth.data(), readback.mapped, size_t(texels) * 4);
    std::memcpy(stencil.data(), static_cast<const uint8_t*>(readback.mapped) + stencil_offset, size_t(texels));
    if (image.format == VK_FORMAT_D24_UNORM_S8_UINT) {
      for (uint32_t& word : depth) word &= 0xFFFFFF;
    }
  }
  DestroyBuffer(device_, readback);
  return ok;
}

VulkanRenderer::TranslatedShader* VulkanRenderer::GetShader(const gfx::Shader& source) {
  const uint32_t stage = source.type & 1;
  if (last_shader_[stage] && last_shader_hash_[stage] == source.hash) return last_shader_[stage];
  auto& slot = shaders_[{source.type, source.hash}];
  last_shader_hash_[stage] = source.hash;
  if (slot) return last_shader_[stage] = slot.get();
  slot = std::make_unique<TranslatedShader>();
  slot->type = source.type, slot->hash = source.hash, slot->microcode = source.microcode;
  const rg::xenos::ShaderType type = source.type ? rg::xenos::ShaderType::kPixel : rg::xenos::ShaderType::kVertex;
  slot->shader = std::make_unique<rg::SpirvShader>(type, source.hash, source.microcode.data(), source.microcode.size(),
                                                   std::endian::native);
  rex::string::StringBuffer disassembly;
  slot->shader->AnalyzeUcode(disassembly);
  // Diagnostics: ANY360_DUMP_SHADERS=<directory> writes each shader's microcode disassembly there (<hash>.txt).
  static const char* const dump = std::getenv("ANY360_DUMP_SHADERS");
  if (dump && *dump) {
    char name[64];
    std::snprintf(name, sizeof name, "/%016llX.txt", (unsigned long long)source.hash);
    if (std::FILE* file = std::fopen((std::string(dump) + name).c_str(), "wb")) {
      const std::string& text = slot->shader->ucode_disassembly();
      std::fwrite(text.data(), 1, text.size(), file);
      std::fclose(file);
    }
  }
  return last_shader_[stage] = slot.get();
}

VkShaderModule VulkanRenderer::GetModule(TranslatedShader& shader, uint64_t modification) {
  auto it = shader.modules.find(modification);
  if (it != shader.modules.end()) return it->second;
  Timer shader_timer(stats_.ns_shaders);
  const sys::WaitScope waits(sys::WaitCause::kPipeline);
  VkShaderModule& module = shader.modules[modification];
  rg::Shader::Translation& translation = *shader.shader->GetOrCreateTranslation(modification);
  if (!translator_->TranslateAnalyzedShader(translation) || !translation.is_valid()) return module = VK_NULL_HANDLE;
  const std::vector<uint8_t>& binary = translation.translated_binary();
  // ANY360_DUMP_SHADERS=<dir>: each translation's SPIR-V as <dir>/<hash>_<modification>.spv (for spirv-dis).
  if (const char* dir = std::getenv("ANY360_DUMP_SHADERS")) {
    char name[512];
    std::snprintf(name, sizeof(name), "%s/%016llX_%016llX.spv", dir, (unsigned long long)shader.shader->ucode_data_hash(),
                  (unsigned long long)modification);
    if (std::FILE* f = std::fopen(name, "wb")) std::fwrite(binary.data(), 1, binary.size(), f), std::fclose(f);
  }
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  info.codeSize = binary.size();
  info.pCode = reinterpret_cast<const uint32_t*>(binary.data());
  if (device_.fn().vkCreateShaderModule(device_.device(), &info, nullptr, &module) != VK_SUCCESS) return module = VK_NULL_HANDLE;
  module_sources_[uint64_t(module)] = {&shader, modification};
  memexport_log_strides_[module] = translator_->memexport_log_stores();
  if (device_.pipeline_stats()) {
    char name[64];
    std::snprintf(name, sizeof(name), "%s %016llX_%016llX", shader.shader->type() == rg::xenos::ShaderType::kPixel ? "ps" : "vs",
                  (unsigned long long)shader.shader->ucode_data_hash(), (unsigned long long)modification);
    std::lock_guard lock(module_names_mutex_);
    module_names_[uint64_t(module)] = name;
  }
  ++stats_.translations;
  return module;
}

VkDescriptorSetLayout VulkanRenderer::TextureSetLayout(bool vertex, uint32_t textures, uint32_t samplers) {
  if (!textures && !samplers) return empty_layout_;
  VkDescriptorSetLayout* const cached = textures <= 16 && samplers <= 16 ? &texture_layout_table_[vertex][textures][samplers] : nullptr;
  if (cached && *cached) return *cached;
  VkDescriptorSetLayout& layout = texture_layouts_[{uint32_t(vertex), textures, samplers}];
  if (layout) return cached ? *cached = layout : layout;
  std::vector<VkDescriptorSetLayoutBinding> bindings;
  const VkShaderStageFlags stage =
      vertex ? VK_SHADER_STAGE_VERTEX_BIT | (device_.tessellation() ? VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT : 0)
             : VK_SHADER_STAGE_FRAGMENT_BIT;
  for (uint32_t i = 0; i < textures; ++i) bindings.push_back({i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, stage, nullptr});
  for (uint32_t i = 0; i < samplers; ++i) bindings.push_back({textures + i, VK_DESCRIPTOR_TYPE_SAMPLER, 1, stage, nullptr});
  VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  info.bindingCount = uint32_t(bindings.size());
  info.pBindings = bindings.data();
  if (device_.fn().vkCreateDescriptorSetLayout(device_.device(), &info, nullptr, &layout) != VK_SUCCESS) layout = VK_NULL_HANDLE;
  if (cached) *cached = layout;
  return layout;
}

VkPipelineLayout VulkanRenderer::PipelineLayout(uint32_t vs_textures, uint32_t vs_samplers, uint32_t ps_textures,
                                                uint32_t ps_samplers) {
  VkPipelineLayout& layout = pipeline_layouts_[{vs_textures, vs_samplers, ps_textures, ps_samplers}];
  if (layout) return layout;
  VkDescriptorSetLayout sets[SpirvShaderTranslator::kDescriptorSetCount];
  sets[SpirvShaderTranslator::kDescriptorSetSharedMemoryAndEdram] = shared_layout_;
  sets[SpirvShaderTranslator::kDescriptorSetConstants] = constants_layout_;
  sets[SpirvShaderTranslator::kDescriptorSetTexturesVertex] = TextureSetLayout(true, vs_textures, vs_samplers);
  sets[SpirvShaderTranslator::kDescriptorSetTexturesPixel] = TextureSetLayout(false, ps_textures, ps_samplers);
  VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  info.setLayoutCount = SpirvShaderTranslator::kDescriptorSetCount;
  info.pSetLayouts = sets;
  if (device_.fn().vkCreatePipelineLayout(device_.device(), &info, nullptr, &layout) != VK_SUCCESS) layout = VK_NULL_HANDLE;
  if (layout) layout_counts_[uint64_t(layout)] = {vs_textures, vs_samplers, ps_textures, ps_samplers};
  return layout;
}

VkPipeline VulkanRenderer::GetPipeline(const PipelineKey& key, bool& pending) {
  pending = false;
  auto it = pipelines_.find(key);
  if (it != pipelines_.end()) {
    if (!warmed_keys_.empty()) {
      // A warmed pipeline's first draw: its recipe drawn in this launch, with this launch's settings.
      if (const auto warmed = warmed_keys_.find(key); warmed != warmed_keys_.end()) {
        warmed_keys_.erase(warmed);
        RecordRecipe(key);
      }
    }
    return it->second;
  }
  RecordRecipe(key);
  if (compilers_.empty()) {
    const sys::WaitScope waits(sys::WaitCause::kPipeline);
    const VkPipeline pipeline = CreatePipeline(key);
    if (pipeline) {
      ++stats_.pipelines;
      pipelines_[key] = pipeline;
    }
    return pipeline;
  }
  // Queued unless it already is. Waited for a moment when just queued (a pipeline the driver has in its caches takes
  // far less), twice a frame at most: the draws after it, and a burst of new pipelines, are left out instead.
  std::unique_lock lock(compile_mutex_);
  TakeCompiledPipelines();
  it = pipelines_.find(key);
  if (it != pipelines_.end()) return it->second;
  if (compiling_.insert(key).second) {
    compile_queue_.push_back(key);
    compile_cv_.notify_one();
    if (pipeline_waits_this_frame_ < 2) {
      ++pipeline_waits_this_frame_;
      const sys::WaitScope waits(sys::WaitCause::kPipeline);
      compiled_cv_.wait_for(lock, std::chrono::milliseconds(1), [&] {
        return std::any_of(compiled_.begin(), compiled_.end(), [&](const auto& c) { return c.first == key; });
      });
    }
  }
  TakeCompiledPipelines();
  it = pipelines_.find(key);
  if (it != pipelines_.end()) return it->second;
  pending = true;
  ++stats_.pipeline_waits;
  return VK_NULL_HANDLE;
}

void VulkanRenderer::TakeCompiledPipelines() {
  for (const auto& [key, pipeline] : compiled_) {
    compiling_.erase(key);
    pipelines_[key] = pipeline;
    if (pipeline) ++stats_.pipelines;
  }
  compiled_.clear();
}

void VulkanRenderer::CompilePipelines() {
  std::unique_lock lock(compile_mutex_);
  for (;;) {
    compile_cv_.wait(lock, [this] { return compile_stop_ || !compile_queue_.empty(); });
    if (compile_stop_) return;
    const PipelineKey key = compile_queue_.front();
    compile_queue_.pop_front();
    lock.unlock();
    const VkPipeline pipeline = CreatePipeline(key);
    lock.lock();
    compiled_.emplace_back(key, pipeline);
    ++compiled_total_;
    compiled_cv_.notify_all();
    // The file written once a burst is over (the title may end without the renderer's destructor).
    if (compile_queue_.empty() && compiled_total_ >= compiled_saved_ + 16) {
      compiled_saved_ = compiled_total_;
      lock.unlock();
      SavePipelineCache();
      lock.lock();
    }
  }
}

void VulkanRenderer::SavePipelineCache() {
  if (!pipeline_cache_ || pipeline_cache_path_.empty()) return;
  SaveRecipes();
  std::lock_guard lock(save_mutex_);
  const Functions& f = device_.fn();
  size_t bytes = 0;
  if (f.vkGetPipelineCacheData(device_.device(), pipeline_cache_, &bytes, nullptr) != VK_SUCCESS || !bytes) return;
  std::vector<uint8_t> data(bytes);
  const VkResult result = f.vkGetPipelineCacheData(device_.device(), pipeline_cache_, &bytes, data.data());
  if (result != VK_SUCCESS && result != VK_INCOMPLETE) return;  // incomplete: what fits, still valid
  // Written beside the file, then moved over it: a run cut short leaves the previous file whole.
  std::error_code ec;
  const std::filesystem::path path(pipeline_cache_path_);
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
  const std::string temp = pipeline_cache_path_ + ".tmp";
  FILE* file = std::fopen(temp.c_str(), "wb");
  if (!file) return;
  const bool written = std::fwrite(data.data(), 1, bytes, file) == bytes;
  if (std::fclose(file) == 0 && written) std::filesystem::rename(temp, path, ec);
}

// ---- Pipeline recipes (WarmUpPipelines) ----

uint64_t VulkanRenderer::RecipeSettings() const {
  return uint64_t(samples_) | uint64_t(scale_) << 8 | uint64_t(views_2x_ ? 1 : 0) << 16 |
         uint64_t(one_sample_2x_ ? 1 : 0) << 17 | uint64_t(depth_format_) << 32;
}

void VulkanRenderer::RecordRecipe(const PipelineKey& key) {
  if (pipeline_cache_path_.empty() || key.patch_control_points) return;
  const auto vs = module_sources_.find(key.vs_module);
  const auto ps = key.ps_module ? module_sources_.find(key.ps_module) : module_sources_.end();
  const auto layout = layout_counts_.find(key.layout);
  if (vs == module_sources_.end() || (key.ps_module && ps == module_sources_.end()) || layout == layout_counts_.end()) {
    return;
  }
  PipelineRecipe r{};
  r.vs_hash = vs->second.first->hash, r.vs_type = vs->second.first->type, r.vs_modification = vs->second.second;
  if (key.ps_module) {
    r.ps_hash = ps->second.first->hash, r.ps_type = ps->second.first->type, r.ps_modification = ps->second.second;
  }
  std::memcpy(r.layout, layout->second.data(), sizeof(r.layout));
  r.topology = key.topology, r.cull_mode = key.cull_mode, r.front_face_clockwise = key.front_face_clockwise;
  r.polygon_mode = key.polygon_mode, r.depth_control = key.depth_control, r.depth_format = key.depth_format;
  std::memcpy(r.color_formats, key.color_formats, sizeof(r.color_formats));
  std::memcpy(r.blend_controls, key.blend_controls, sizeof(r.blend_controls));
  r.color_masks = key.color_masks, r.primitive_restart = key.primitive_restart;
  r.samples = samples_ == VK_SAMPLE_COUNT_1_BIT ? 2 : key.samples > 1 ? 1 : 0;
  r.view_mask = key.view_mask;
  std::memcpy(r.ps_texture_signs, key.ps_texture_signs, sizeof(r.ps_texture_signs));
  r.ps_textures_3d = key.ps_textures_3d, r.ps_textures_scaled = key.ps_textures_scaled;
  r.ps_textures_whole = key.ps_textures_whole, r.ps_textures_point = key.ps_textures_point;
  if (key.depth_clamp) r.polygon_mode |= kRecipeDepthClamp;
  std::lock_guard lock(recipes_mutex_);
  recipes_.Record(r, vs->second.first->microcode, key.ps_module ? &ps->second.first->microcode : nullptr);
}

void VulkanRenderer::LoadRecipes() {
  if (pipeline_cache_path_.empty()) return;
  std::lock_guard lock(recipes_mutex_);
  recipes_.Load(pipeline_cache_path_ + ".recipes", RecipeSettings());
  recipes_loaded_ = recipes_.warm().size();
  warm_next_ = 0;
}

void VulkanRenderer::SaveRecipes() {
  std::lock_guard lock(recipes_mutex_);
  if (!pipeline_cache_path_.empty()) recipes_.Save(pipeline_cache_path_ + ".recipes");
}

void VulkanRenderer::FinishPipelines() {
  std::unique_lock lock(compile_mutex_);
  compiled_cv_.wait(lock, [this] { return compile_stop_ || (compile_queue_.empty() && compiled_.size() == compiling_.size()); });
  TakeCompiledPipelines();
}

size_t VulkanRenderer::WarmUpPipelines(std::chrono::microseconds budget) {
  if (compilers_.empty()) return 0;  // pipelines made at the draw: nothing to gain ahead of it
  const auto end = std::chrono::steady_clock::now() + budget;
  const std::vector<size_t>& warm = recipes_.warm();
  while (warm_next_ < warm.size() && std::chrono::steady_clock::now() < end) {
    const size_t index = warm[warm_next_++];
    PipelineRecipe r;
    {
      std::lock_guard lock(recipes_mutex_);
      r = recipes_.entry(index).recipe;
    }
    auto translate = [&](uint32_t type, uint64_t hash, uint64_t modification) -> VkShaderModule {
      gfx::Shader source;
      {
        std::lock_guard lock(recipes_mutex_);
        const std::vector<uint32_t>* microcode = recipes_.shader(type, hash);
        if (!microcode) return VK_NULL_HANDLE;
        source.microcode = *microcode;
      }
      source.type = type, source.hash = hash;
      TranslatedShader* shader = GetShader(source);
      return shader ? GetModule(*shader, modification) : VK_NULL_HANDLE;
    };
    const VkShaderModule vs = translate(r.vs_type, r.vs_hash, r.vs_modification);
    const VkShaderModule ps = r.ps_hash ? translate(r.ps_type, r.ps_hash, r.ps_modification) : VK_NULL_HANDLE;
    const VkPipelineLayout layout = PipelineLayout(r.layout[0], r.layout[1], r.layout[2], r.layout[3]);
    if (!vs || (r.ps_hash && !ps) || !layout) continue;
    PipelineKey key{};
    key.vs_module = uint64_t(vs), key.ps_module = uint64_t(ps), key.layout = uint64_t(layout);
    key.topology = r.topology, key.cull_mode = r.cull_mode, key.front_face_clockwise = r.front_face_clockwise;
    key.polygon_mode = r.polygon_mode, key.depth_control = r.depth_control;
    key.depth_format = r.depth_format != VK_FORMAT_UNDEFINED ? uint32_t(depth_format_) : uint32_t(VK_FORMAT_UNDEFINED);
    std::memcpy(key.color_formats, r.color_formats, sizeof(key.color_formats));
    std::memcpy(key.blend_controls, r.blend_controls, sizeof(key.blend_controls));
    key.color_masks = r.color_masks, key.primitive_restart = r.primitive_restart;
    key.view_mask = r.view_mask;
    std::memcpy(key.ps_texture_signs, r.ps_texture_signs, sizeof(key.ps_texture_signs));
    key.ps_textures_3d = r.ps_textures_3d, key.ps_textures_scaled = r.ps_textures_scaled;
    key.ps_textures_whole = r.ps_textures_whole, key.ps_textures_point = r.ps_textures_point;
    key.polygon_mode = r.polygon_mode & ~kRecipeDepthClamp;
    key.depth_clamp = (r.polygon_mode & kRecipeDepthClamp) && device_.depth_clamp() ? 1u : 0u;
    // The sample counts this run draws the recipe with: one recorded without host MSAA may be either now.
    uint32_t counts[2] = {1, 0};
    if (samples_ > VK_SAMPLE_COUNT_1_BIT) {
      if (r.samples == 1) counts[0] = uint32_t(samples_);
      if (r.samples == 2 && !key.view_mask) counts[1] = uint32_t(samples_);
    }
    for (uint32_t samples : counts) {
      if (!samples) continue;
      key.samples = samples;
      std::lock_guard lock(compile_mutex_);
      TakeCompiledPipelines();
      if (pipelines_.count(key) || !compiling_.insert(key).second) continue;
      compile_queue_.push_back(key);
      compile_cv_.notify_one();
      warmed_keys_.insert(key);
      ++stats_.pipelines_warmed;
    }
  }
  return warm.size() - warm_next_;
}

VkPipeline VulkanRenderer::CreatePipeline(const PipelineKey& key) {
  VkPipelineShaderStageCreateInfo stages[4];
  uint32_t stage_count = 0;
  auto add_stage = [&](VkShaderStageFlagBits stage, uint64_t module) {
    stages[stage_count] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stages[stage_count].stage = stage;
    stages[stage_count].module = VkShaderModule(module);
    stages[stage_count++].pName = "main";
  };
  const bool tessellated = key.patch_control_points != 0;
  if (tessellated) {
    add_stage(VK_SHADER_STAGE_VERTEX_BIT, key.tess_vertex_module);
    add_stage(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, key.tess_control_module);
    add_stage(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, key.vs_module);
  } else {
    add_stage(VK_SHADER_STAGE_VERTEX_BIT, key.vs_module);
  }
  // The pixel shader's texture specialization constants: one a fetch constant, ids ignored where the shader has none.
  VkSpecializationMapEntry specialization_entries[32];
  uint32_t specialization_values[32];
  VkSpecializationInfo specialization{32, specialization_entries, sizeof(specialization_values), specialization_values};
  if (key.ps_module) {
    for (uint32_t i = 0; i < 32; ++i) {
      specialization_entries[i] = {SpirvShaderTranslator::kTextureSpecializationId + i, 4 * i, 4};
      specialization_values[i] =
          ((key.ps_texture_signs[i / 4] >> (8 * (i % 4))) & 0xFF) |
          ((key.ps_textures_3d >> i) & 1 ? SpirvShaderTranslator::kTextureSpecialization3D : 0) |
          ((key.ps_textures_scaled >> i) & 1 ? SpirvShaderTranslator::kTextureSpecializationResolutionScaled : 0) |
          ((key.ps_textures_whole >> i) & 1 ? SpirvShaderTranslator::kTextureSpecializationWholeTarget : 0) |
          ((key.ps_textures_point >> i) & 1 ? SpirvShaderTranslator::kTextureSpecializationMagPoint : 0);
    }
    add_stage(VK_SHADER_STAGE_FRAGMENT_BIT, key.ps_module);
    stages[stage_count - 1].pSpecializationInfo = &specialization;
  }
  VkPipelineTessellationStateCreateInfo tessellation{VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO};
  tessellation.patchControlPoints = key.patch_control_points;
  VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = VkPrimitiveTopology(key.topology);
  assembly.primitiveRestartEnable = key.primitive_restart ? VK_TRUE : VK_FALSE;
  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.polygonMode = VkPolygonMode(key.polygon_mode);
  raster.cullMode = key.cull_mode;
  raster.frontFace = key.front_face_clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
  raster.depthBiasEnable = VK_TRUE;  // the bias itself is dynamic
  raster.depthClampEnable = key.depth_clamp ? VK_TRUE : VK_FALSE;
  raster.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = VkSampleCountFlagBits(key.samples ? key.samples : 1);
  // Depth and stencil from RB_DEPTHCONTROL (masks and references dynamic).
  const uint32_t dc = key.depth_control;
  VkPipelineDepthStencilStateCreateInfo depth_stencil{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  depth_stencil.depthTestEnable = (dc >> 1) & 1;
  depth_stencil.depthWriteEnable = ((dc >> 1) & 1) && ((dc >> 2) & 1);
  depth_stencil.depthCompareOp = VkCompareOp((dc >> 4) & 7);
  depth_stencil.stencilTestEnable = dc & 1;
  depth_stencil.front = StencilState((dc >> 8) & 7, (dc >> 11) & 7, (dc >> 14) & 7, (dc >> 17) & 7);
  depth_stencil.back = ((dc >> 7) & 1) ? StencilState((dc >> 20) & 7, (dc >> 23) & 7, (dc >> 26) & 7, (dc >> 29) & 7)
                                       : depth_stencil.front;
  // Colour targets 0-3: blending (none when it is 1 * source + 0 * destination) and write mask of each.
  VkPipelineColorBlendAttachmentState blend_attachments[4] = {};
  VkFormat color_formats[4];
  for (uint32_t i = 0; i < 4; ++i) {
    color_formats[i] = VkFormat(key.color_formats[i]);
    VkPipelineColorBlendAttachmentState& a = blend_attachments[i];
    a.colorWriteMask = (key.color_masks >> (4 * i)) & 0xF;
    const uint32_t bc = key.blend_controls[i];
    if (bc != kNoBlending && color_formats[i] != VK_FORMAT_UNDEFINED) {
      a.blendEnable = VK_TRUE;
      a.srcColorBlendFactor = BlendFactor(bc & 0x1F);
      a.colorBlendOp = BlendOp((bc >> 5) & 7);
      a.dstColorBlendFactor = BlendFactor((bc >> 8) & 0x1F);
      a.srcAlphaBlendFactor = BlendFactor((bc >> 16) & 0x1F);
      a.alphaBlendOp = BlendOp((bc >> 21) & 7);
      a.dstAlphaBlendFactor = BlendFactor((bc >> 24) & 0x1F);
    }
  }
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 4;
  blend.pAttachments = blend_attachments;
  const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                           VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
                                           VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
                                           VK_DYNAMIC_STATE_STENCIL_REFERENCE};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = uint32_t(std::size(dynamic_states));
  dynamic.pDynamicStates = dynamic_states;
  // Unbound locations are VK_FORMAT_UNDEFINED: the shader's writes to them go nowhere.
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering.colorAttachmentCount = 4;
  rendering.pColorAttachmentFormats = color_formats;
  rendering.depthAttachmentFormat = VkFormat(key.depth_format);
  rendering.stencilAttachmentFormat = VkFormat(key.depth_format);
  rendering.viewMask = key.view_mask;
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
  info.stageCount = stage_count;
  info.pStages = stages;
  info.pTessellationState = tessellated ? &tessellation : nullptr;
  info.pVertexInputState = &vertex_input;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &depth_stencil;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamic;
  info.layout = VkPipelineLayout(key.layout);
  if (device_.pipeline_stats()) {
    info.flags |= VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR;
    if (std::getenv("ANY360_PIPELINE_ISA")) info.flags |= VK_PIPELINE_CREATE_CAPTURE_INTERNAL_REPRESENTATIONS_BIT_KHR;
  }
  VkPipeline pipeline = VK_NULL_HANDLE;
  if (device_.fn().vkCreateGraphicsPipelines(device_.device(), pipeline_cache_, 1, &info, nullptr, &pipeline) != VK_SUCCESS) {
    return VK_NULL_HANDLE;
  }
  if (device_.pipeline_stats()) PipelineStats(key, pipeline);
  return pipeline;
}

void VulkanRenderer::PipelineStats(const PipelineKey& key, VkPipeline pipeline) {
  const VkDevice d = device_.device();
  std::string names;
  {
    std::lock_guard lock(module_names_mutex_);
    for (uint64_t module : {key.vs_module, key.ps_module}) {
      const auto it = module_names_.find(module);
      if (it != module_names_.end()) names += (names.empty() ? "" : " + ") + it->second;
    }
  }
  VkPipelineInfoKHR pipeline_info{VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR};
  pipeline_info.pipeline = pipeline;
  uint32_t count = 0;
  device_.get_executables_(d, &pipeline_info, &count, nullptr);
  std::vector<VkPipelineExecutablePropertiesKHR> executables(count, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR});
  device_.get_executables_(d, &pipeline_info, &count, executables.data());
  std::string line = names;
  const char* isa_dir = std::getenv("ANY360_PIPELINE_ISA");
  for (uint32_t i = 0; i < count; ++i) {
    VkPipelineExecutableInfoKHR executable{VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR};
    executable.pipeline = pipeline;
    executable.executableIndex = i;
    uint32_t stats = 0;
    device_.get_executable_statistics_(d, &executable, &stats, nullptr);
    std::vector<VkPipelineExecutableStatisticKHR> values(stats, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR});
    device_.get_executable_statistics_(d, &executable, &stats, values.data());
    line += std::string(" | ") + executables[i].name + " (subgroup " + std::to_string(executables[i].subgroupSize) + "):";
    for (const VkPipelineExecutableStatisticKHR& v : values) {
      char value[96];
      switch (v.format) {
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR: std::snprintf(value, sizeof(value), "%u", v.value.b32); break;
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_INT64_KHR: std::snprintf(value, sizeof(value), "%lld", (long long)v.value.i64); break;
        case VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_UINT64_KHR: std::snprintf(value, sizeof(value), "%llu", (unsigned long long)v.value.u64); break;
        default: std::snprintf(value, sizeof(value), "%g", v.value.f64); break;
      }
      line += std::string(" ") + v.name + "=" + value + ";";
    }
    if (isa_dir && device_.get_executable_representations_) {
      uint32_t representations = 0;
      device_.get_executable_representations_(d, &executable, &representations, nullptr);
      std::vector<VkPipelineExecutableInternalRepresentationKHR> irs(
          representations, {VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INTERNAL_REPRESENTATION_KHR});
      device_.get_executable_representations_(d, &executable, &representations, irs.data());
      std::vector<std::vector<char>> data(representations);
      for (uint32_t r = 0; r < representations; ++r) {
        data[r].resize(irs[r].dataSize + 1);
        irs[r].pData = data[r].data();
      }
      device_.get_executable_representations_(d, &executable, &representations, irs.data());
      std::string file = std::string(isa_dir) + "/" + names + " " + std::to_string(uint64_t(pipeline)) + " " +
                         executables[i].name + ".txt";
      for (char& c : file) {
        if (c == '+' || c == ':') c = '_';
      }
      if (FILE* out = std::fopen(file.c_str(), "w")) {
        for (uint32_t r = 0; r < representations; ++r) {
          std::fprintf(out, "== %s: %s\n", irs[r].name, irs[r].description);
          if (irs[r].isText) std::fwrite(data[r].data(), 1, irs[r].dataSize ? irs[r].dataSize - 1 : 0, out);
          std::fprintf(out, "\n");
        }
        std::fclose(out);
      }
    }
  }
  if (isa_dir && device_.get_shader_info_amd_) {
    // AMD: each stage's disassembly.
    for (VkShaderStageFlagBits stage : {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT}) {
      size_t size = 0;
      if (device_.get_shader_info_amd_(d, pipeline, stage, VK_SHADER_INFO_TYPE_DISASSEMBLY_AMD, &size, nullptr) != VK_SUCCESS ||
          !size) {
        continue;
      }
      std::vector<char> text(size);
      if (device_.get_shader_info_amd_(d, pipeline, stage, VK_SHADER_INFO_TYPE_DISASSEMBLY_AMD, &size, text.data()) != VK_SUCCESS) continue;
      std::string file = std::string(isa_dir) + "/" + names + (stage == VK_SHADER_STAGE_VERTEX_BIT ? " vs " : " ps ") +
                         std::to_string(uint64_t(pipeline)) + ".txt";
      for (char& c : file) {
        if (c == '+') c = '_';
      }
      if (FILE* out = std::fopen(file.c_str(), "w")) {
        std::fwrite(text.data(), 1, size, out);
        std::fclose(out);
      }
    }
  }
  static std::mutex file_mutex;
  std::lock_guard lock(file_mutex);
  if (FILE* out = std::fopen(std::getenv("ANY360_PIPELINE_STATS"), "a")) {
    std::fprintf(out, "%s\n", line.c_str());
    std::fclose(out);
  }
}

void VulkanRenderer::NoteShaderPair(Batch& b, uint64_t vs, uint64_t ps) {
  static_assert(sizeof(b.shader_pair_slots) / sizeof(b.shader_pair_slots[0]) >= 2 * 256);
  if (b.shader_pairs.size() >= 256) return;
  constexpr uint32_t kMask = uint32_t(sizeof(b.shader_pair_slots) / sizeof(b.shader_pair_slots[0])) - 1;
  for (uint32_t slot = uint32_t(((vs * 0x9E3779B97F4A7C15ull) ^ ps) * 0xC2B2AE3D27D4EB4Full >> 40) & kMask;;
       slot = (slot + 1) & kMask) {
    const uint16_t at = b.shader_pair_slots[slot];
    if (!at) {
      b.shader_pairs.push_back({vs, ps});
      b.shader_pair_slots[slot] = uint16_t(b.shader_pairs.size());
      return;
    }
    if (b.shader_pairs[at - 1].first == vs && b.shader_pairs[at - 1].second == ps) return;
  }
}

SystemInputs SystemInputsOf(const uint32_t* regs, const SystemDraw& d) {
  SystemInputs in{};
  in.flags = uint32_t(d.polygonal) | uint32_t(d.line) << 1 | uint32_t(d.point_list) << 2 | uint32_t(d.as_views) << 3 |
             uint32_t(d.tessellated) << 4 | uint32_t(d.index_load) << 5 | uint32_t(d.index_load && d.index_32) << 6;
  const uint32_t vte = regs[kPaClVteCntl];
  in.vte = vte & 0x73F;
  for (uint32_t i = 0; i < 6; ++i) in.vport[i] = vte & (1u << i) ? regs[kPaClVportXScale + i] : 0;
  if ((regs[kPaSuScModeCntl] >> 16) & 1) in.window_shift[0] = d.offset_x, in.window_shift[1] = d.offset_y;
  in.half_pixel = (regs[kPaSuVtxCntl] & 1) ^ 1;
  in.sample_x = d.sample_x, in.pass_sample_y = d.pass_sample_y;
  in.size[0] = d.size[0], in.size[1] = d.size[1];
  if (d.point_list) in.point_size = regs[kPaSuPointSize], in.point_minmax = regs[kPaSuPointMinmax];
  in.index_offset = regs[kVgtIndxOffset], in.index_min = regs[kVgtMinVtxIndx], in.index_max = regs[kVgtMaxVtxIndx];
  if (d.tessellated) in.tess_min = regs[kVgtHosMinTessLevel], in.tess_max = regs[kVgtHosMaxTessLevel];
  if (d.index_load) {
    // 16-bit indices swap within 16 bits (as the reference normalizes 32-bit swap modes for them).
    Endian endian = Endian(d.index_endian);
    if (!d.index_32) endian = endian == Endian::k8in32 ? Endian::k8in16 : endian == Endian::k16in32 ? Endian::kNone : endian;
    in.index_base = d.index_base, in.index_endian = uint32_t(endian);
  }
  std::memcpy(in.swizzled_signs, d.swizzled_signs, sizeof(in.swizzled_signs));
  in.textures_scaled = d.textures_scaled, in.textures_whole_target = d.textures_whole_target;
  const uint32_t color_control = regs[kRbColorControl];
  in.alpha_func = (color_control & (1u << 3)) ? (color_control & 7) : 7;
  in.alpha_ref = regs[kRbAlphaRef];
  in.alpha_to_mask = (color_control & (1u << 4)) ? (color_control >> 24) | (1u << 8) : 0;
  in.msaa = (regs[kRbSurfaceInfo] >> 16) & 3;
  for (uint32_t bits = d.clip_planes, n = 0; bits; bits &= bits - 1, ++n) {
    std::memcpy(in.user_clip_planes[n], regs + kPaClUcp0X + 4 * std::countr_zero(bits), 16);
  }
  for (uint32_t i = 0; i < 4; ++i) in.color_infos[i] = (regs[kRbColorInfo[i]] >> 16) & 0x3FF;  // format, exponent bias
  in.colors = d.colors & 0xF;
  return in;
}

void BuildSystemConstants(const SystemInputs& in, SpirvShaderTranslator::SystemConstants& out) {
  using T = SpirvShaderTranslator;
  out = {};
  auto* system = &out;
  const uint32_t vte = in.vte;
  const bool polygonal = in.flags & 1, line = (in.flags >> 1) & 1, point_list = (in.flags >> 2) & 1,
             as_views = (in.flags >> 3) & 1, tessellated = (in.flags >> 4) & 1, index_load = (in.flags >> 5) & 1,
             index_32 = (in.flags >> 6) & 1;
  if (vte & (1u << 8)) system->flags |= T::kSysFlag_XYDividedByW;
  if (vte & (1u << 9)) system->flags |= T::kSysFlag_ZDividedByW;
  if (vte & (1u << 10)) system->flags |= T::kSysFlag_WNotReciprocal;
  // The primitive class, for pixel parameter generation (back-facing only means something for polygons).
  if (polygonal) system->flags |= T::kSysFlag_PrimitivePolygonal;
  if (line) system->flags |= T::kSysFlag_PrimitiveLine;
  // Points: PA_SU_POINT_SIZE (half width and height) and PA_SU_POINT_MINMAX (the radius a vertex shader's size is
  // clamped to), both 12.4 fixed point, as diameters in guest pixels; and how a guest pixel diameter becomes a
  // radius in host normalized device coordinates (a guest pixel is `sample` host pixels).
  if (point_list) {
    system->point_constant_diameter[0] = float(in.point_size >> 16) * 0.125f;
    system->point_constant_diameter[1] = float(in.point_size & 0xFFFF) * 0.125f;
    system->point_vertex_diameter_min = float(in.point_minmax & 0xFFFF) * 0.125f;
    system->point_vertex_diameter_max = float(in.point_minmax >> 16) * 0.125f;
    system->point_screen_diameter_to_ndc_radius[0] = float(in.sample_x) / in.size[0];
    system->point_screen_diameter_to_ndc_radius[1] = float(in.pass_sample_y) / in.size[1];
  }
  // The window offset moves vertices too when PA_SU_SC_MODE_CNTL asks for it.
  // D3D's pixel centres (PA_SU_VTX_CNTL pix_center 0) are at integer window coordinates, the host's at .5: the
  // reference moves the window coordinates by half a pixel then.
  const float half_pixel = in.half_pixel ? 0.5f : 0.0f;
  const float window_shift[2] = {float(in.window_shift[0]), float(in.window_shift[1])};
  for (int i = 0; i < 3; ++i) {
    // Guest window coordinate = position * scale + offset (pixels for x and y, depth for z).
    const float scale = (vte & (1u << (2 * i))) ? AsFloat(in.vport[2 * i]) : 1.0f;
    const float offset = (vte & (1u << (2 * i + 1))) ? AsFloat(in.vport[2 * i + 1]) : 0.0f;
    if (i < 2) {
      const float samples = float(i ? in.pass_sample_y : in.sample_x);  // guest pixels to surface samples
      system->ndc_scale[i] = scale * samples * 2.0f / in.size[i];
      if (as_views) {
        // Each view (sample) sees the scene at its position in the pixel: the geometry moved the other way. The
        // console's samples of a 2x pixel lie at (-0.25, +0.25) and (+0.25, -0.25) from its centre (window
        // coordinates, y down); a title that moves its viewport by a sample's offset sees there what a 1x pass sees
        // at the pixel's centre, to the bit (quarters: exact sums).
        constexpr float kSample[2][2] = {{-0.25f, 0.25f}, {0.25f, -0.25f}};
        system->ndc_offset[i] = (offset + window_shift[i] + half_pixel - kSample[0][i]) * samples * 2.0f / in.size[i] - 1.0f;
        system->ndc_offset_view1[i] = (offset + window_shift[i] + half_pixel - kSample[1][i]) * samples * 2.0f / in.size[i] - 1.0f;
      } else {
        system->ndc_offset[i] = (offset + window_shift[i] + half_pixel) * samples * 2.0f / in.size[i] - 1.0f;
      }
    } else {
      system->ndc_scale[i] = scale;
      system->ndc_offset[i] = system->ndc_offset_view1[i] = offset;
    }
  }
  // Index offset and clamp (VGT_INDX_OFFSET, VGT_MIN_VTX_INDX, VGT_MAX_VTX_INDX), applied by the vertex shader.
  system->vertex_base_index = int32_t(in.index_offset);
  system->vertex_index_min = in.index_min;
  system->vertex_index_max = in.index_max;
  // Tessellation factors: VGT_HOS_MIN_TESS_LEVEL / VGT_HOS_MAX_TESS_LEVEL + 1.
  if (tessellated) {
    system->tessellation_factor_range_min = AsFloat(in.tess_min) + 1.0f;
    system->tessellation_factor_range_max = AsFloat(in.tess_max) + 1.0f;
  }
  // A rectangle or point list's vertex shader loads its guest indices itself (from the strip vertex it runs for).
  if (index_load) {
    system->flags |= T::kSysFlag_ComputeOrPrimitiveVertexIndexLoad;
    if (index_32) system->flags |= T::kSysFlag_ComputeOrPrimitiveVertexIndexLoad32Bit;
    system->vertex_index_load_address = in.index_base;
    system->vertex_index_endian = decltype(system->vertex_index_endian)(in.index_endian);
  }
  std::memcpy(system->texture_swizzled_signs, in.swizzled_signs, sizeof(in.swizzled_signs));
  system->textures_resolution_scaled = in.textures_scaled;
  system->textures_whole_target = in.textures_whole_target;
  // Alpha test (RB_COLORCONTROL): the compare function's less / equal / greater bits are the pass flags; a disabled
  // test is "always" (with none of them set, every pixel would be discarded).
  system->flags |= in.alpha_func << T::kSysFlag_AlphaPassIfLess_Shift;
  system->alpha_test_reference = AsFloat(in.alpha_ref);
  // Alpha to coverage (RB_COLORCONTROL alpha_to_mask_enable, the dither offsets in bits 24-31) as the reference
  // passes it, with the guest MSAA mode that places each fragment's guest sample.
  system->alpha_to_mask = in.alpha_to_mask;
  system->flags |= in.msaa << T::kSysFlag_MsaaSamples_Shift;
  if (as_views) system->flags |= T::kSysFlag_MsaaSamplesAsViews;
  // The enabled user clip planes (PA_CL_UCP_n), packed in order.
  std::memcpy(system->user_clip_planes, in.user_clip_planes, sizeof(in.user_clip_planes));
  // Per colour target: the exponent bias of RB_COLOR_INFO as a 2^bias multiplier (the fixed-point 16-bit formats'
  // -32...32 range scaled into the host's -1...1 by 2^-5 more, as the reference does), and the gamma conversion
  // of k_8_8_8_8_GAMMA targets.
  for (uint32_t i = 0; i < 4; ++i) {
    int32_t bias = int32_t(in.color_infos[i] << 22) >> 26;  // bits 20-25 of RB_COLOR_INFO, signed
    const uint32_t format = in.color_infos[i] & 0xF;
    if (format == 4 || format == 5) bias -= 5;
    system->color_exp_bias[i] = std::bit_cast<float>(uint32_t(int32_t(0x3F800000) + bias * (1 << 23)));
    if (((in.colors >> i) & 1) && format == 1) system->flags |= T::kSysFlag_ConvertColor0ToGamma << i;
  }
}

void VulkanRenderer::Draw(const DrawCall& draw) {
  Timer draw_timer(stats_.ns_draws);
  const bool timing = draw_timer.on;
  uint64_t section = draw_timer.start;
  auto mark = [&](uint64_t& total) {
    if (!timing) return;
    const uint64_t now = ClockNow();
    total += ClockNs(now - section);
    section = now;
  };
  const Functions& f = device_.fn();
  const uint32_t* regs = draw.registers;
  // EDRAM mode: 4 colour and depth, 5 depth only; anything else leaves the targets alone.
  const uint32_t edram_mode = regs[kRbModeControl] & 7;
  if (edram_mode != 4 && edram_mode != 5) {
    if (MemExportWithoutRasterization(draw)) return;  // a vertex shader exporting to memory runs anyway
    ++stats_.skipped;
    return;
  }
  if (!draw.vertex_shader || draw.vertex_shader->microcode.empty()) {
    Fail("no vertex shader");
    return;
  }
  // Rectangle lists are drawn as two-triangle strips whose fourth corner the vertex shader makes, quad lists as
  // triangle lists (a, b, c, a, c, d), as the reference does without geometry shaders; line loops as line strips
  // back to their first vertex; point lists as two-triangle strips too, each the point's square of
  // PA_SU_POINT_SIZE (or the size the vertex shader writes), as the reference does without geometry shaders.
  // Tessellation (explicit major mode, VGT_OUTPUT_PATH_CNTL path_select 1): the patches go through a helper vertex
  // shader and a control shader, the translated vertex shader runs as the evaluation stage on each domain point
  // (VGT_HOS_CNTL tess_mode: 0 discrete, 1 continuous, 2 adaptive). Triangle and quad lists are lists of patches of
  // their 3 or 4 control points' indices; triangle and quad patches (0x11, 0x12) give a patch index, or with adaptive
  // tessellation a patch's edge factors (32-bit floats in the index buffer).
  const bool tessellated = (draw.major_mode_explicit || draw.primitive_type >= 0x10) && (regs[kVgtOutputPathCntl] & 3) == 1;
  const uint32_t tess_mode = regs[kVgtHosCntl] & 3;
  rg::Shader::HostVertexShaderType tess_type = rg::Shader::HostVertexShaderType::kVertex;
  uint32_t patch_points = 0;
  if (tessellated) {
    if (tess_mode < 2 && draw.primitive_type == 0x04) {
      tess_type = rg::Shader::HostVertexShaderType::kTriangleDomainCPIndexed, patch_points = 3;
    } else if (tess_mode < 2 && draw.primitive_type == 0x0D) {
      tess_type = rg::Shader::HostVertexShaderType::kQuadDomainCPIndexed, patch_points = 4;
    } else if (tess_mode < 3 && draw.primitive_type == 0x11) {
      tess_type = rg::Shader::HostVertexShaderType::kTriangleDomainPatchIndexed, patch_points = tess_mode == 2 ? 3 : 1;
    } else if (tess_mode < 3 && draw.primitive_type == 0x12) {
      tess_type = rg::Shader::HostVertexShaderType::kQuadDomainPatchIndexed, patch_points = tess_mode == 2 ? 4 : 1;
    } else {
      Fail("tessellation mode " + std::to_string(tess_mode) + " of primitive type " + std::to_string(draw.primitive_type));
      return;
    }
    if (!device_.tessellation()) {
      Fail("tessellation: no tessellation shaders on this device");
      return;
    }
    if (tess_mode == 2 && (draw.source == DrawSource::kAuto || !draw.index_32 || !device_.full_draw_index_uint32())) {
      Fail("adaptive tessellation without 32-bit edge factors");
      return;
    }
  }
  const bool tess_quads = tess_type == rg::Shader::HostVertexShaderType::kQuadDomainCPIndexed ||
                          tess_type == rg::Shader::HostVertexShaderType::kQuadDomainPatchIndexed;
  const bool tess_patch_indexed = tess_type == rg::Shader::HostVertexShaderType::kTriangleDomainPatchIndexed ||
                                  tess_type == rg::Shader::HostVertexShaderType::kQuadDomainPatchIndexed;
  const bool rectangle_list = draw.primitive_type == 0x08, quad_list = draw.primitive_type == 0x0D && !tessellated,
             line_loop = draw.primitive_type == 0x0C, point_list = draw.primitive_type == 0x01;
  const VkPrimitiveTopology topology = tessellated ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST
                                       : rectangle_list || point_list ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP
                                       : quad_list    ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
                                       : line_loop    ? VK_PRIMITIVE_TOPOLOGY_LINE_STRIP
                                                      : Topology(draw.primitive_type);
  const uint32_t primitives = rectangle_list ? draw.index_count / 3
                              : quad_list    ? draw.index_count / 4
                              : line_loop || point_list ? draw.index_count
                                                        : 0;
  const uint32_t host_index_count = rectangle_list || point_list ? (primitives ? 5 * primitives - 1 : 0)
                                    : quad_list    ? 6 * primitives
                                    : line_loop    ? (primitives ? primitives + 1 : 0)
                                                   : draw.index_count;
  if (topology == VK_PRIMITIVE_TOPOLOGY_MAX_ENUM) {
    Fail("primitive type " + std::to_string(draw.primitive_type) + " needs expansion (not yet)");
    return;
  }
  // Immediate indices (source 1: the packet's own dwords after the initiator) are drawn as DMA indices staged in the
  // batch's index buffer: two 16-bit indices a dword, the first in its low half, as an R6xx-family VGT takes them
  // (Mesa's r600 driver copies little-endian user indices straight into its DRAW_INDEX_IMMD packets). The reference
  // does not draw them. Rectangle and point lists, whose vertex shader loads the guest indices from memory, refuse
  // them.
  const bool immediate = draw.source == DrawSource::kImmediate, indexed = immediate || draw.source == DrawSource::kDma;
  const uint32_t index_bytes = immediate ? draw.index_count * (draw.index_32 ? 4 : 2) : draw.index_bytes;
  if (immediate && (rectangle_list || point_list)) {
    Fail("immediate indices for a rectangle or point list");
    return;
  }
  if (immediate && size_t(index_bytes) > draw.immediate.size() * 4) {
    Fail("immediate indices past the packet");
    return;
  }
  // Rectangle lists are not polygons (the reference's draw_util): never culled, always front-facing. Culled as the
  // triangles they are drawn as, a clockwise one vanished (Mirror's Edge's depth restore before its light volumes).
  const bool polygonal = tessellated || (IsPolygonal(topology) && !point_list && !rectangle_list);
  // Primitive reset (PA_SU_SC_MODE_CNTL multi_prim_ib_ena, VGT_MULTI_PRIM_IB_RESET_INDX): strips of DMA indices are
  // cut at the reset index, as the reference does (16-bit indices only when the reset index fits in 16 bits).
  const uint32_t reset_index = regs[kVgtMultiPrimIbResetIndx];
  const bool strip = topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP || topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ||
                     topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
  const bool restart = rectangle_list || point_list || (indexed && strip && ((regs[kPaSuScModeCntl] >> 21) & 1) &&
                                          (draw.index_32 || reset_index <= UINT16_MAX));

  const bool wants_ps = edram_mode == 4 && draw.pixel_shader && !draw.pixel_shader->microcode.empty();
  // User clip planes (PA_CL_CLIP_CNTL ucp_ena_0-5, unless clip_disable): the vertex shader writes a clip (or, with
  // ucp_cull_only_ena, cull) distance for each enabled one, as the reference translates them.
  const uint32_t clip_cntl = regs[kPaClClipCntl];
  const uint32_t clip_planes = (clip_cntl >> 16) & 1 ? 0 : clip_cntl & 0x3F, clip_cull = (clip_cntl >> 17) & 1;
  // The guest MSAA mode and SQ_INTERPOLATOR_CNTL's sampling pattern choose the centroid interpolators.
  const uint32_t guest_msaa = (regs[kRbSurfaceInfo] >> 16) & 3;
  // Alpha test and alpha to coverage (RB_COLORCONTROL): their code only in the pixel shaders of draws that have them
  // (a shader that may discard loses the early depth test).
  const bool alpha_tested = (regs[kRbColorControl] & (1u << 3)) && (regs[kRbColorControl] & 7) != 7;
  const bool alpha_to_coverage = (regs[kRbColorControl] >> 4) & 1;
  // The pixel shader's texture signs, data dimensions, resolution scale, whole-target and point magnification bits
  // as specialization constants of the pipeline (PipelineKey::ps_texture_signs to ps_textures_point), unless
  // ANY360_TEXTURE_SIGNS_DYNAMIC=1 (read at run time).
  const bool textures_specialized = wants_ps && !texture_signs_dynamic_;
  const uint64_t shader_key[4] = {draw.vertex_shader->hash, wants_ps ? draw.pixel_shader->hash : 0,
                                  uint64_t(regs[kSqProgramCntl]) << 32 | regs[kSqContextMisc],
                                  uint64_t(wants_ps) | uint64_t(rectangle_list) << 1 |
                                      uint64_t(point_list) << 2 |
                                      uint64_t(clip_planes) << 3 | uint64_t(clip_cull) << 9 |
                                      uint64_t(guest_msaa) << 10 | uint64_t(regs[kSqInterpolatorCntl] >> 16) << 12 |
                                      uint64_t(alpha_tested) << 28 | uint64_t(alpha_to_coverage) << 29 |
                                      uint64_t(textures_specialized) << 30 | uint64_t(tess_type) << 31 |
                                      uint64_t(tessellated ? tess_mode : 0) << 36};
  const bool shaders_known = shader_memo_.valid && std::memcmp(shader_memo_.key, shader_key, sizeof(shader_key)) == 0;
  TranslatedShader* vs = shaders_known ? shader_memo_.vs : GetShader(*draw.vertex_shader);
  TranslatedShader* ps = shaders_known ? shader_memo_.ps : wants_ps ? GetShader(*draw.pixel_shader) : nullptr;
  if (!vs || (wants_ps && !ps)) {
    Fail("shader analysis");
    return;
  }
  std::vector<MemExport> exports;
  MemExportRanges(regs, vs, ps, exports);
  // The vertex buffers the vertex shader fetches from (vertex fetch constants: address in dword 0, size in words in
  // dword 1, and as far again as VGT_INDX_OFFSET moves the indices), for the copy into the mirror when guest memory
  // is not read in place.
  if (!shared_memory_imported_ || vram_guest_on_) {
    const uint64_t index_offset = regs[kVgtIndxOffset] & 0xFFFFFF;
    for (const auto& binding : vs->shader->vertex_bindings()) {
      const uint32_t* fetch = regs + reg::kFetchConstants + 2 * binding.fetch_constant;
      const uint64_t bytes = uint64_t((fetch[1] >> 2) & 0xFFFFFF) * 4 + index_offset * binding.stride_words * 4;
      ReadsGuestMemory(fetch[0] & 0x1FFFFFFC, uint32_t(std::min<uint64_t>(bytes, mirror_bytes_)));
    }
  }
  // The translations for this draw: the interpolators the vertex shader writes and the pixel shader reads
  // (SQ_PROGRAM_CNTL, SQ_CONTEXT_MISC), and the register counts dynamic addressing may reach.
  VkShaderModule vs_module = shader_memo_.vs_module, ps_module = shader_memo_.ps_module;
  if (!shaders_known) {
  rg::reg::SQ_PROGRAM_CNTL program_cntl;
  program_cntl.value = regs[kSqProgramCntl];
  rg::reg::SQ_CONTEXT_MISC context_misc;
  context_misc.value = regs[kSqContextMisc];
  uint32_t interpolators = 0;
  // Pixel parameter generation (SQ_PROGRAM_CNTL gen_index_pix): the pixel shader reads, in one of its interpolators,
  // the pixel position, whether the primitive is back-facing, a line or a point, and the point coordinates. The
  // translator makes it from the fragment coordinates and the primitive flags of the system constants; on points, the
  // point sprite coordinates come from the vertex shader's point expansion (0 to 1 across the square), as the
  // reference passes them.
  uint32_t param_gen = UINT32_MAX;
  if (ps) {
    interpolators = vs->shader->writes_interpolators() & ps->shader->GetInterpolatorInputMask(program_cntl, context_misc, param_gen);
  }
  SpirvShaderTranslator::Modification vs_modification(translator_->GetDefaultVertexShaderModification(
      vs->shader->GetDynamicAddressableRegisterCount(program_cntl.vs_num_reg),
      tessellated      ? tess_type
      : rectangle_list ? rg::Shader::HostVertexShaderType::kRectangleListAsTriangleStrip
      : point_list     ? rg::Shader::HostVertexShaderType::kPointListAsTriangleStrip
                       : rg::Shader::HostVertexShaderType::kVertex));
  if (tessellated) vs_modification.vertex.tessellation_mode = tess_mode;
  vs_modification.vertex.interpolator_mask = interpolators;
  vs_modification.vertex.user_clip_plane_count = uint32_t(std::popcount(clip_planes));
  vs_modification.vertex.user_clip_plane_cull = clip_planes ? clip_cull : 0;
  vs_modification.vertex.output_point_parameters = uint32_t(point_list && param_gen < 16);
  vs_module = GetModule(*vs, vs_modification.value);
  ps_module = VK_NULL_HANDLE;
  if (ps) {
    SpirvShaderTranslator::Modification ps_modification(
        translator_->GetDefaultPixelShaderModification(ps->shader->GetDynamicAddressableRegisterCount(program_cntl.ps_num_reg)));
    ps_modification.pixel.interpolator_mask = interpolators;
    ps_modification.pixel.no_alpha_test = !alpha_tested;
    ps_modification.pixel.no_alpha_to_coverage = !alpha_to_coverage;
    ps_modification.pixel.textures_specialized = textures_specialized;
    ps_modification.pixel.interpolators_centroid =
        CentroidInterpolators(interpolators, regs[kRbSurfaceInfo], regs[kSqContextMisc], regs[kSqInterpolatorCntl]);
    if (param_gen < 16) {
      ps_modification.pixel.param_gen_enable = 1;
      ps_modification.pixel.param_gen_interpolator = param_gen;
      ps_modification.pixel.param_gen_point = uint32_t(point_list);
    }
    ps_module = GetModule(*ps, ps_modification.value);
  }
  if (!vs_module || (ps && !ps_module)) {
    Fail("shader translation");
    return;
  }
  uint32_t fetch_slots = 0;
  for (const TranslatedShader* shader : {vs, ps}) {
    if (!shader) continue;
    const auto& map = shader->shader->constant_register_map();
    for (uint32_t word = 0; word < 3; ++word) {
      for (uint32_t bits = map.vertex_fetch_bitmap[word]; bits; bits &= bits - 1) {
        fetch_slots |= 1u << ((32 * word + uint32_t(std::countr_zero(bits))) / 3);
      }
    }
    for (const auto& binding : shader->shader->texture_bindings()) fetch_slots |= 1u << (binding.fetch_constant & 31);
  }
  shader_memo_.fetch_slots = fetch_slots;
  std::memcpy(shader_memo_.key, shader_key, sizeof(shader_key));
  shader_memo_.vs = vs, shader_memo_.ps = ps;
  shader_memo_.vs_module = vs_module, shader_memo_.ps_module = ps_module;
  shader_memo_.valid = true;
  }

  // Textures and samplers of each stage, in the order the translated shader binds them.
  StageTextures (&stage_textures)[2] = stage_textures_;
  for (StageTextures& st : stage_textures) st.views.clear(), st.samplers.clear();
  uint32_t swizzled_signs[8] = {};
  // The pixel shader's specialization (textures_specialized).
  uint32_t ps_texture_signs[8] = {}, ps_textures_3d = 0, ps_textures_scaled = 0, ps_textures_point = 0;
  uint32_t textures_scaled = 0;  // fetch constants bound to resolution-scaled textures
  // Fetch constants bound to textures at the guest's resolution with no detail of their own (neither scaled nor
  // patched): those the size of the draw's scissor are passes over the whole target (textures_whole_target).
  uint32_t textures_guest = 0;
  for (uint32_t stage = 0; stage < 2; ++stage) {
    TranslatedShader* shader = stage ? ps : vs;
    if (!shader) continue;
    for (const auto& binding : shader->shader->GetTextureBindingsAfterTranslation()) {
      // The translator declares an unsigned and a signed binding for a fetch and picks one per component by the
      // fetch constant's signs at run time: the signed binding gets the texture's signed view when a component is
      // signed (sign 1), else the unsigned view (never sampled then).
      const uint32_t* fetch = regs + reg::kFetchConstants + 6 * binding.fetch_constant;
      const uint32_t fetch_signs = (fetch[0] >> 2) & 0xFF;
      const bool signed_view = binding.is_signed && ((fetch_signs & 0x55) & ~(fetch_signs >> 1)) != 0;
      std::string error;
      const TextureCache::ViewType view_type =
          binding.dimension == rg::xenos::FetchOpDimension::kCube           ? TextureCache::ViewType::kCube
          : binding.dimension == rg::xenos::FetchOpDimension::k3DOrStacked ? TextureCache::ViewType::k3D
                                                                           : TextureCache::ViewType::k2DArray;
      VkImageView view;
      uint32_t signs = 0;
      bool scaled = false, patched = false;
      TextureMemo* memo =
          binding.fetch_constant < 32 ? &texture_memo_[(binding.fetch_constant * 3 + uint32_t(view_type)) * 2 + signed_view] : nullptr;
      if (memo && memo->view && !textures_->changes_queued() && memo->version == textures_->version() &&
          (textures_->watching() || memo->epoch == textures_->epoch()) && std::memcmp(memo->fetch, fetch, sizeof(memo->fetch)) == 0) {
        view = memo->view;
        signs = memo->signs;
        if (memo->used) *memo->used = textures_->epoch();
        scaled = memo->scaled;
        patched = memo->patched;
      } else {
        {
          Timer texture_timer(stats_.ns_textures);
          view = textures_->View(fetch, view_type, error, signed_view);
          scaled = textures_->last_view_scaled();
          patched = textures_->last_view_patched();
        }
        if (!view) {
          Fail("texture " + std::to_string(binding.fetch_constant) + ": " + error);
          return;
        }
        // The signs the shader applies after the swizzle (unsigned is 0), a byte per fetch constant.
        const TextureFetch t = TextureFetch::Parse(fetch);
        for (uint32_t i = 0; i < 4; ++i) {
          const uint32_t component = (t.swizzle >> (3 * i)) & 7;
          if (component < 4) signs |= ((t.signs >> (2 * component)) & 3) << (2 * i);
        }
        if (memo && textures_->last_view_direct()) {
          memo->view = VK_NULL_HANDLE;  // a resolve's image sampled in place: View again for each draw (its layout)
        } else if (memo) {
          std::memcpy(memo->fetch, fetch, sizeof(memo->fetch));
          memo->version = textures_->version(), memo->epoch = textures_->epoch();
          memo->view = view, memo->signs = signs, memo->scaled = scaled, memo->patched = patched;
          memo->used = textures_->last_used();
        }
      }
      stage_textures[stage].views.push_back(view);
      swizzled_signs[binding.fetch_constant / 4] |= signs << (8 * (binding.fetch_constant % 4));
      if (stage && textures_specialized && binding.fetch_constant < 32) {
        ps_texture_signs[binding.fetch_constant / 4] |= signs << (8 * (binding.fetch_constant % 4));
        if (((fetch[5] >> 9) & 3) == uint32_t(rg::xenos::DataDimension::k3D)) ps_textures_3d |= 1u << binding.fetch_constant;
        if (scaled) {
          ps_textures_scaled |= 1u << binding.fetch_constant;
          if (((fetch[3] >> 19) & 3) == uint32_t(rg::xenos::TextureFilter::kPoint)) ps_textures_point |= 1u << binding.fetch_constant;
        }
      }
      if (scaled && binding.fetch_constant < 32) textures_scaled |= 1u << binding.fetch_constant;
      if (!scaled && !patched && stage && binding.fetch_constant < 32) textures_guest |= 1u << binding.fetch_constant;
    }
    for (const auto& binding : shader->shader->GetSamplerBindingsAfterTranslation()) {
      const uint32_t* fetch = regs + reg::kFetchConstants + 6 * binding.fetch_constant;
      // Without texture patches the sampler reads the base and mip addresses only as present or not (the levels):
      // textures that differ only in where they are share the memo.
      const uint64_t patches = textures_->patches_generation();
      const auto address = [&](uint32_t dword) { return patches ? dword : (dword & 0xFFF) | uint32_t((dword & 0xFFFFF000) != 0) << 12; };
      const uint32_t key[10] = {fetch[0], address(fetch[1]), fetch[2], fetch[3], fetch[4], address(fetch[5]),
                                uint32_t(binding.mag_filter), uint32_t(binding.min_filter), uint32_t(binding.mip_filter),
                                uint32_t(binding.aniso_filter)};
      SamplerMemo* memo = binding.fetch_constant < 32 ? &sampler_memo_[binding.fetch_constant] : nullptr;
      VkSampler sampler;
      if (memo && memo->sampler && memo->patches == patches && std::memcmp(memo->key, key, sizeof(key)) == 0) {
        sampler = memo->sampler;
      } else {
        sampler = textures_->Sampler(fetch, key[6], key[7], key[8], key[9]);
        if (memo && sampler) std::memcpy(memo->key, key, sizeof(key)), memo->patches = patches, memo->sampler = sampler;
      }
      if (!sampler) {
        Fail("sampler");
        return;
      }
      stage_textures[stage].samplers.push_back(sampler);
    }
  }
  stats_.texture_uploads = textures_->uploads();
  stats_.texture_gpu_copies = textures_->gpu_copies();
  stats_.texture_direct_views = textures_->direct_views();
  stats_.ns_texture_hash = textures_->ns_hash();
  stats_.ns_texture_load = textures_->ns_load();
  stats_.ns_texture_staging = textures_->ns_upload_copy();
  const uint32_t layout_counts[4] = {uint32_t(stage_textures[0].views.size()), uint32_t(stage_textures[0].samplers.size()),
                                     uint32_t(stage_textures[1].views.size()), uint32_t(stage_textures[1].samplers.size())};
  if (!layout_memo_.layout || std::memcmp(layout_memo_.counts, layout_counts, sizeof(layout_counts))) {
    layout_memo_.layout = PipelineLayout(layout_counts[0], layout_counts[1], layout_counts[2], layout_counts[3]);
    std::memcpy(layout_memo_.counts, layout_counts, sizeof(layout_counts));
  }
  const VkPipelineLayout pipeline_layout = layout_memo_.layout;
  if (!pipeline_layout) {
    Fail("pipeline layout");
    return;
  }

  mark(stats_.ns_draw_setup);
  // The surfaces: colour targets the pixel shader writes and RB_COLOR_MASK enables, the depth/stencil target when
  // the depth or stencil test is on; all at the pitch of RB_SURFACE_INFO.
  // An MSAA surface is drawn as its samples: EDRAM holds a 4x surface of pitch P like a 1x surface of pitch 2P
  // with twice the rows (2x: the same pitch, twice the rows), so the title's MSAA draws (its fast clears among them)
  // reach the same host image as its 1x draws to that EDRAM. Coordinates are scaled to samples; resolves pick or
  // average a pixel's samples.
  const uint32_t surface_info = regs[kRbSurfaceInfo];
  const uint32_t mode_cntl = regs[kPaSuScModeCntl];
  // Everything the targets, the scissor and the pipeline come from (the surfaces stay while the renderer does).
  uint32_t target_key[TargetMemo::kWords] = {
      surface_info, regs[kRbDepthControl], regs[kRbColorMask], regs[kRbColorInfo[0]], regs[kRbColorInfo[1]],
      regs[kRbColorInfo[2]], regs[kRbColorInfo[3]], regs[kRbDepthInfo], regs[kPaScWindowOffset],
      regs[kPaScWindowScissorTl], regs[kPaScWindowScissorBr], regs[kPaScScreenScissorTl], regs[kPaScScreenScissorBr],
      mode_cntl, regs[kRbBlendControl[0]], regs[kRbBlendControl[1]], regs[kRbBlendControl[2]], regs[kRbBlendControl[3]],
      uint32_t(topology), uint32_t(restart)};
  std::memcpy(target_key + 20, &vs_module, 8);
  std::memcpy(target_key + 22, &ps_module, 8);
  std::memcpy(target_key + 24, &pipeline_layout, 8);
  std::memcpy(target_key + 26, &ps, sizeof(ps));
  std::memcpy(target_key + 28, ps_texture_signs, sizeof(ps_texture_signs));
  target_key[36] = ps_textures_3d;
  target_key[37] = ps_textures_scaled;
  target_key[38] = ps_textures_point;
  static_assert(sizeof(ps) <= 8 && 39 <= TargetMemo::kWords);
  Surface* colors[4] = {};
  uint32_t color_infos[4] = {};
  Surface* depth_surface = nullptr;
  uint32_t width = UINT32_MAX, height = UINT32_MAX;
  int32_t left, top, right, bottom;
  uint32_t depth_control;
  VkPipeline pipeline;
  const int32_t msaa_x = ((surface_info >> 16) & 3) == 2 ? 2 : 1, msaa_y = ((surface_info >> 16) & 3) ? 2 : 1;
  // Host pixels a guest pixel: its samples, each scale x scale pixels (the scale is the renderer's: not in the key).
  const int32_t sample_x = msaa_x * int32_t(scale_), sample_y = msaa_y * int32_t(scale_);
  // Guest 2x MSAA drawn as views (UseViews): a layer a sample, a pixel's samples at the console's positions. The
  // rows image's coordinates (above: a pixel is sample_y host rows) stay those of everything the surfaces track; the
  // pass's own rows are halved (a pixel is scale rows of a layer).
  const bool as_views = views_2x_ && ((surface_info >> 16) & 3) == 1;
  const int32_t pass_sample_y = as_views ? int32_t(scale_) : sample_y;
  const uint32_t window_offset = regs[kPaScWindowOffset];
  const int32_t offset_x = int32_t(window_offset << 17) >> 17, offset_y = int32_t(window_offset << 1) >> 17;
  for (uint32_t i = 0; i < 4; ++i) color_infos[i] = regs[kRbColorInfo[i]];
  // A draw without clipping under the scissor Direct3D 9 sets for its screen-space rectangles (8192 both ways, the
  // window offset in) reaches only as low as its vertices, run on the CPU as the reference does
  // (EstimateVertexMaxY): the rows it writes in EDRAM (MarkWritten) and the rows its targets need first
  // (SyncAliases) stop there; a single rectangle also gives the area it surely covers (`cover`).
  bool extent_known = false;
  int32_t extent_bottom = INT32_MAX;
  DrawCover cover;
  if (((regs[kPaClClipCntl] >> 16) & 1) && !tessellated) {
    const uint32_t window_br = regs[kPaScWindowScissorBr], screen_br = regs[kPaScScreenScissorBr];
    const bool offset = !(regs[kPaScWindowScissorTl] >> 31);
    const int32_t scissor_right = std::min(int32_t(window_br & 0x3FFF) + (offset ? offset_x : 0), int32_t(screen_br & 0x7FFF));
    const int32_t scissor_bottom =
        std::min(int32_t((window_br >> 16) & 0x3FFF) + (offset ? offset_y : 0), int32_t((screen_br >> 16) & 0x7FFF));
    uint32_t max_y = 0;
    if (scissor_right >= 8192 && scissor_bottom >= 8192) {
      Timer extent_timer(stats_.ns_extents);
      extent_known = EstimateVertexMaxY(regs, physical_, *vs->shader, draw, max_y, &cover);
    }
    if (extent_known) {
      extent_bottom = int32_t(std::min<uint32_t>(max_y, 16384)) * sample_y;
      ++stats_.extents_estimated;
    } else {
      cover.valid = false;
    }
  }
  // What the surfaces over the same EDRAM wrote since, in the targets before the draw tests or blends against them:
  // the rows down to the scissor's bottom (the depth under the rows below is converted when a draw reaches them).
  const int32_t scissor_rows = std::min(
      extent_bottom,
      std::min(int32_t((regs[kPaScWindowScissorBr] >> 16) & 0x3FFF) + (regs[kPaScWindowScissorTl] >> 31 ? 0 : offset_y),
               int32_t((regs[kPaScScreenScissorBr] >> 16) & 0x7FFF)) * sample_y);
  // A texture the size of the scissor (in guest pixels): a pass over the whole target (a colour grading table built
  // from an identity table), whose reads of one texel a guest pixel are data, made at the guest pixel's centre. Text,
  // sprites and patched pages drawn 1:1 over part of a target keep the host's resolution (spirv_translator_fetch.cpp).
  const auto whole_target_textures = [&](int32_t l, int32_t t, int32_t r, int32_t b) {
    uint32_t whole = 0;
    if (scale_ > 1) {
      const uint32_t scissor_w = uint32_t((r - l) / sample_x), scissor_h = uint32_t((b - t) / sample_y);
      for (uint32_t bits = textures_guest; bits;) {
        const uint32_t i = uint32_t(std::countr_zero(bits));
        bits &= bits - 1;
        const TextureFetch fetch = TextureFetch::Parse(regs + reg::kFetchConstants + 6 * i);
        if (fetch.width == scissor_w && fetch.height == scissor_h) whole |= 1u << i;
      }
    }
    return whole;
  };
  uint32_t textures_whole = 0;
  bool memo_ok = target_memo_.valid && std::memcmp(target_memo_.key, target_key, sizeof(target_key)) == 0;
  if (memo_ok) {
    for (uint32_t i = 0; i < 4 && memo_ok; ++i) memo_ok = !AliasesNewer(static_cast<Surface*>(target_memo_.colors[i]), scissor_rows);
    memo_ok = memo_ok && !AliasesNewer(static_cast<Surface*>(target_memo_.depth), scissor_rows);
  }
  if (memo_ok) {
    textures_whole = whole_target_textures(target_memo_.left, target_memo_.top, target_memo_.right, target_memo_.bottom);
    memo_ok = !textures_specialized || textures_whole == target_memo_.textures_whole;
  }
  if (memo_ok) {
    ++stats_.targets_reused;
    for (uint32_t i = 0; i < 4; ++i) colors[i] = static_cast<Surface*>(target_memo_.colors[i]);
    depth_surface = static_cast<Surface*>(target_memo_.depth);
    width = target_memo_.width, height = target_memo_.height, depth_control = target_memo_.depth_control;
    left = target_memo_.left, top = target_memo_.top, right = target_memo_.right, bottom = target_memo_.bottom;
    pipeline = target_memo_.pipeline;
  } else {
  const uint32_t msaa = (surface_info >> 16) & 3;
  if (msaa > 2) {
    Fail("MSAA mode 3");
    return;
  }
  const uint32_t pitch = (surface_info & 0x3FFF) * uint32_t(msaa_x);
  depth_control = regs[kRbDepthControl];
  // Depth tested always without writes does nothing (the reference drops it the same way).
  if ((depth_control & 2) && !(depth_control & 4) && ((depth_control >> 4) & 7) == 7) depth_control &= ~2u;
  if (!polygonal) depth_control &= ~(1u << 7);  // back-face stencil only for polygons
  const uint32_t color_mask_register = regs[kRbColorMask];
  for (uint32_t i = 0; i < 4; ++i) {
    if (!ps || !ps->shader->writes_color_target(i) || !((color_mask_register >> (4 * i)) & 0xF)) continue;
    colors[i] = GetSurface({color_infos[i] & 0xFFF, pitch, (color_infos[i] >> 16) & 0xF, 0});
    if (!colors[i]) {
      Fail("colour target " + std::to_string(i) + " format " + std::to_string((color_infos[i] >> 16) & 0xF));
      return;
    }
    width = std::min(width, colors[i]->image.width);
    height = std::min(height, colors[i]->image.height);
  }
  if (depth_control & 3) {
    const uint32_t depth_info = regs[kRbDepthInfo];
    depth_surface = GetSurface({depth_info & 0xFFF, pitch, (depth_info >> 16) & 1, 1});
    if (!depth_surface) {
      Fail("depth target");
      return;
    }
    width = std::min(width, depth_surface->image.width);
    height = std::min(height, depth_surface->image.height);
  } else {
    depth_control = 0;
  }
  if (width == UINT32_MAX) {
    if (MemExportWithoutRasterization(draw)) return;
    ++stats_.skipped;  // nothing bound: no target this draw could change
    return;
  }
  // A colour target a single rectangle overwrites whole (its rows across the full pitch, all channels written, no
  // blending, no alpha test: a Direct3D 9 clear) does not need the rows other surfaces wrote first.
  const bool covers_rows = cover.valid && cover.left <= 0 && cover.right >= int32_t(surface_info & 0x3FFF) && !alpha_tested;
  for (uint32_t i = 0; i < 4; ++i) {
    if (!colors[i]) continue;
    const bool overwritten = covers_rows && ((color_mask_register >> (4 * i)) & 0xF) == 0xF &&
                             (regs[kRbBlendControl[i]] & 0x1FFF1FFF) == kNoBlending;
    SyncAliases(*colors[i], overwritten ? cover.top * sample_y : 0, overwritten ? cover.bottom * sample_y : 0, scissor_rows);
  }
  if (depth_surface) SyncAliases(*depth_surface, 0, 0, scissor_rows);
  // Host MSAA where it smooths edges. A depth target drawn without colour targets through a whole frame (a shadow
  // map; a depth pre-pass is drawn with them in the same frame) goes back to one sample at the swap, as do the
  // multisampled targets of a pass that mixes both kinds (their samples resolved first: nothing lost).
  VkSampleCountFlagBits pass_samples = VK_SAMPLE_COUNT_1_BIT;
  if (samples_ > VK_SAMPLE_COUNT_1_BIT && !as_views) {  // a 2x pass drawn as views has its two samples
    Surface* const targets[5] = {colors[0], colors[1], colors[2], colors[3], depth_surface};
    const bool paired = depth_surface && (colors[0] || colors[1] || colors[2] || colors[3]);
    bool multisampled = false, single = false;
    for (Surface* t : targets) {
      if (!t) continue;
      if (paired) {
        t->paired = true;
      } else if (t == depth_surface) {
        t->unpaired_this_frame = true;
      }
      (t->ms.image ? multisampled : single) = true;
    }
    if (multisampled && single) {
      for (Surface* t : targets) {
        if (t && t->ms.image) DropSamples(*t);
      }
      multisampled = false;
    }
    if (multisampled) pass_samples = samples_;
  }

  // The scissor: the window scissor (moved by the window offset unless it says not to) within the screen scissor
  // and the targets.
  const uint32_t window_tl = regs[kPaScWindowScissorTl], window_br = regs[kPaScWindowScissorBr];
  const bool offset_scissor = !(window_tl >> 31);
  left = int32_t(window_tl & 0x3FFF) + (offset_scissor ? offset_x : 0);
  top = int32_t((window_tl >> 16) & 0x3FFF) + (offset_scissor ? offset_y : 0);
  right = int32_t(window_br & 0x3FFF) + (offset_scissor ? offset_x : 0);
  bottom = int32_t((window_br >> 16) & 0x3FFF) + (offset_scissor ? offset_y : 0);
  left = std::max({left, int32_t(regs[kPaScScreenScissorTl] & 0x7FFF), 0}) * sample_x;
  top = std::max({top, int32_t((regs[kPaScScreenScissorTl] >> 16) & 0x7FFF), 0}) * sample_y;
  right = std::min(std::min(right, int32_t(regs[kPaScScreenScissorBr] & 0x7FFF)) * sample_x, int32_t(width));
  bottom = std::min(std::min(bottom, int32_t((regs[kPaScScreenScissorBr] >> 16) & 0x7FFF)) * sample_y, int32_t(height));
  if (right <= left || bottom <= top) {
    if (MemExportWithoutRasterization(draw)) return;
    ++stats_.skipped;
    return;
  }
  textures_whole = whole_target_textures(left, top, right, bottom);

  // The pipeline state from the registers.
  PipelineKey key{};
  key.vs_module = uint64_t(vs_module);
  key.layout = uint64_t(pipeline_layout);
  key.ps_module = uint64_t(ps_module);
  key.topology = topology;
  key.primitive_restart = restart ? 1 : 0;
  key.polygon_mode = VK_POLYGON_MODE_FILL;
  if (polygonal) {
    key.cull_mode = (mode_cntl & 1 ? VK_CULL_MODE_FRONT_BIT : 0) | (mode_cntl & 2 ? VK_CULL_MODE_BACK_BIT : 0);
    key.front_face_clockwise = (mode_cntl >> 2) & 1;
    // Dual mode with a point or line fill on a face that is drawn: wireframe (as the reference does for both).
    if (((mode_cntl >> 3) & 3) == 1) {
      uint32_t type = 2;
      if (!(mode_cntl & 1)) type = std::min(type, (mode_cntl >> 5) & 7);
      if (!(mode_cntl & 2)) type = std::min(type, (mode_cntl >> 8) & 7);
      if (type < 2 && device_.fill_mode_non_solid()) key.polygon_mode = VK_POLYGON_MODE_LINE;  // else filled
    }
  }
  key.depth_control = depth_control;
  key.depth_format = depth_surface ? depth_format_ : VK_FORMAT_UNDEFINED;
  // Without clipping (clip_disable: Direct3D 9's screen-space rectangles, its clears among them) nothing is cut at
  // the near and far planes either, with or without a depth target: the depth is clamped, as the reference does (no
  // depth clip). A clear's z a hair below 0 is drawn at depth 0, not dropped.
  key.depth_clamp = ((regs[kPaClClipCntl] >> 16) & 1) && device_.depth_clamp() ? 1u : 0u;
  key.samples = uint32_t(pass_samples);
  key.view_mask = as_views ? ViewMask() : 0u;
  std::memcpy(key.ps_texture_signs, ps_texture_signs, sizeof(key.ps_texture_signs));
  key.ps_textures_3d = ps_textures_3d;
  key.ps_textures_scaled = ps_textures_scaled;
  key.ps_textures_whole = textures_specialized ? textures_whole : 0;
  key.ps_textures_point = ps_textures_point;
  if (tessellated) {
    if (as_views && !device_.multiview_tessellation()) {
      Fail("tessellation in a 2x MSAA pass drawn as views: no multiview tessellation on this device");
      return;
    }
    key.patch_control_points = patch_points;
    key.tess_vertex_module = uint64_t(TessellationModule(false, false, false, tess_mode == 2));
    key.tess_control_module = uint64_t(TessellationModule(true, tess_quads, tess_patch_indexed, tess_mode == 2));
    if (!key.tess_vertex_module || !key.tess_control_module) {
      Fail("tessellation shaders");
      return;
    }
  }
  for (uint32_t i = 0; i < 4; ++i) {
    key.color_formats[i] = colors[i] ? colors[i]->image.format : VK_FORMAT_UNDEFINED;
    key.blend_controls[i] = colors[i] ? (regs[kRbBlendControl[i]] & 0x1FFF1FFF) : kNoBlending;
    if (colors[i]) key.color_masks |= color_mask_register & (0xFu << (4 * i));
  }
  bool pending;
  {
    Timer pipeline_timer(stats_.ns_pipelines);
    pipeline = GetPipeline(key, pending);
  }
  if (pending) return;  // drawn once its pipeline is ready
  if (!pipeline) {
    Fail("pipeline creation");
    return;
  }
  std::memcpy(target_memo_.key, target_key, sizeof(target_key));
  for (uint32_t i = 0; i < 4; ++i) target_memo_.colors[i] = colors[i];
  target_memo_.depth = depth_surface;
  target_memo_.width = width, target_memo_.height = height, target_memo_.depth_control = depth_control;
  target_memo_.left = left, target_memo_.top = top, target_memo_.right = right, target_memo_.bottom = bottom;
  target_memo_.textures_whole = textures_whole;
  target_memo_.pipeline = pipeline;
  target_memo_.valid = true;
  }
  // The targets drawn as views or as rows (their layers loaded or copied back first when that changes).
  for (Surface* t : {colors[0], colors[1], colors[2], colors[3], depth_surface}) {
    if (t && !UseViews(*t, as_views)) return;
    // Drawn as rows: what its layers hold newer over the rows this draw reaches, into them first.
    // A band through the middle of it would leave both sides newer over the same rows: all of it then.
    if (t && !as_views && t->views.image && t->drawn[2] > t->drawn[0] && t->drawn[1] < bottom && t->drawn[3] > top) {
      const bool edge = top <= t->drawn[1] || bottom >= t->drawn[3];
      EndRendering();
      ResolveSamples(Record(), *t, 0, edge ? top : INT32_MIN, int32_t(t->image.width), edge ? bottom : INT32_MAX);
    }
  }
  // The pass's rows: a layer's for views.
  const uint32_t pass_height = as_views ? height / 2 : height;
  const int32_t pass_top = as_views ? top / 2 : top, pass_bottom = as_views ? (bottom + 1) / 2 : bottom;

  // Constants, each at an aligned offset of the batch's ring: system, VS floats, PS floats, bool/loop, fetch. A draw
  // takes at most this much, and every range the descriptors read (up to 4 KB) must stay inside the buffer.
  const uint32_t most = uint32_t(sizeof(SpirvShaderTranslator::SystemConstants)) + 2 * kFloatBufferBytes + kBoolLoopBytes +
                        kFetchBytes + 5 * constant_alignment_ + kFloatBufferBytes;
  // Everything this draw takes from the batch, checked up front: a flush once its constants are written would let
  // later draws overwrite them.
  const uint32_t index_need = rectangle_list || quad_list || line_loop || point_list ? host_index_count * 4 + 4
                              : indexed ? index_bytes + 4
                                        : 0;
  const uint32_t immediate_need = immediate ? index_bytes + 4 : 0;  // the packet's indices staged too
  const uint32_t images_need = uint32_t(stage_textures[0].views.size() + stage_textures[1].views.size());
  const uint32_t samplers_need = uint32_t(stage_textures[0].samplers.size() + stage_textures[1].samplers.size());
  const bool constants_full = constant_head_ + most > batch().constants.size;
  const bool indices_full = index_head_ + index_need + immediate_need > batch().indices.size;
  if (constants_full || indices_full || draw_sets_ + 2 > kDrawSets || (query_open_ && queries_used_ + kMaxViews > kQueriesPerBatch) ||
      draw_images_ + images_need > kDrawDescriptors || draw_samplers_ + samplers_need > kDrawDescriptors) {
    // A ring too small for the frames drawn: the batches grow (each when it is next free), up to their ceiling.
    if (constants_full) GrowRing(constants_capacity_, most, kConstantRingMost);
    if (indices_full) GrowRing(indices_capacity_, index_need + immediate_need, kIndexRingMost);
    Flush();
  }
  if (!batch_open_) SizeBatchRings(batch());  // nothing recorded in it yet, and the GPU is done with it
  draw_images_ += images_need;
  draw_samplers_ += samplers_need;
  mark(stats_.ns_draw_targets);
  uint8_t* base = static_cast<uint8_t*>(batch().constants.mapped);
  uint32_t offsets[SpirvShaderTranslator::kConstantBufferCount];
  uint32_t& at = constant_head_;
  // Each buffer: built in ordinary memory, then written into the batch's buffer unless it is the block the last
  // draw of the batch wrote (that one is bound again).
  static_assert(SpirvShaderTranslator::kConstantBufferCount <= 8);
  auto put = [&](uint32_t index, const void* data, uint32_t bytes) {
    LastConstants& last = last_constants_[index];
    if (last.valid && last.bytes.size() == bytes && std::memcmp(last.bytes.data(), data, bytes) == 0) {
      offsets[index] = last.offset;
      return;
    }
    offsets[index] = at;
    std::memcpy(base + at, data, bytes);
    at = AlignUp(at + bytes, constant_alignment_);
    if (data == float_scratch_.data() && bytes == float_scratch_.size()) {
      std::swap(last.bytes, float_scratch_);  // packed for this draw only: kept without a copy
    } else {
      last.bytes.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + bytes);
    }
    last.offset = offsets[index];
    last.valid = true;
  };
  // The host viewport the guest's window coordinates are mapped through: one size for every draw, a power of two,
  // not the bound targets' (which differ between passes over the same geometry: a depth-only pass on a depth surface
  // of 2048 rows, its colour pass with a 1024-row colour target too). Window y -> y * 2 / size - 1 -> back rounds by
  // the size, so the two passes' depths differed in their last bits: Mirror's Edge's and Call of Duty's colour passes
  // over their depth pre-pass (GEQUAL) failed in flickering horizontal stripes on large flat surfaces.
  const float size[2] = {width <= viewport_extent_ ? float(viewport_extent_) : float(width),
                         pass_height <= viewport_extent_ ? float(viewport_extent_) : float(pass_height)};
  // System constants (the guest viewport transform folded into the NDC scale and offset for a host viewport covering
  // the target, and the rest of what the translated shaders read): built again only when their inputs changed.
  {
    SystemDraw sd;
    sd.polygonal = polygonal;
    sd.line = topology == VK_PRIMITIVE_TOPOLOGY_LINE_LIST || topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    sd.point_list = point_list, sd.as_views = as_views, sd.tessellated = tessellated;
    sd.index_load = (rectangle_list || point_list) && draw.source == DrawSource::kDma;
    sd.index_32 = draw.index_32, sd.index_base = draw.index_base, sd.index_endian = uint32_t(draw.index_endian);
    sd.sample_x = sample_x, sd.pass_sample_y = pass_sample_y, sd.offset_x = offset_x, sd.offset_y = offset_y;
    sd.size[0] = size[0], sd.size[1] = size[1];
    std::memcpy(sd.swizzled_signs, swizzled_signs, sizeof(swizzled_signs));
    sd.textures_scaled = textures_scaled;
    sd.textures_whole_target = textures_whole;
    sd.clip_planes = clip_planes;
    for (uint32_t i = 0; i < 4; ++i) sd.colors |= uint32_t(colors[i] != nullptr) << i;
    if (sd.index_load) ReadsGuestMemory(draw.index_base, draw.index_count * (draw.index_32 ? 4 : 2));
    const SystemInputs in = SystemInputsOf(regs, sd);
    SystemMemo& memo = *system_memo_;
    const LastConstants& last = last_constants_[SpirvShaderTranslator::kConstantBufferSystem];
    if (memo.valid && std::memcmp(&memo.in, &in, sizeof(in)) == 0) {
      ++stats_.system_constants_reused;
      if (last.valid) {
        offsets[SpirvShaderTranslator::kConstantBufferSystem] = last.offset;
      } else {
        put(SpirvShaderTranslator::kConstantBufferSystem, &memo.constants, sizeof(memo.constants));
      }
    } else {
      memo.in = in;
      BuildSystemConstants(in, memo.constants);
      memo.valid = true;
      put(SpirvShaderTranslator::kConstantBufferSystem, &memo.constants, sizeof(memo.constants));
    }
  }
  // Float constants, packed as each shader uses them (all 256 when it addresses them dynamically).
  auto pack_floats = [&](uint32_t index, const TranslatedShader* shader, uint32_t first_register) {
    // Only the constants the shader uses take room (the descriptor's 4 KB range reads past them harmlessly).
    const auto& map = shader ? shader->shader->constant_register_map() : vs->shader->constant_register_map();
    const uint32_t count = !shader ? 1 : map.float_dynamic_addressing ? 256 : std::max(1u, map.float_count);
    if (!shader) {
      static constexpr uint8_t kZero[16] = {};
      put(index, kZero, 16);
      return;
    }
    if (map.float_dynamic_addressing) {
      put(index, regs + first_register, 256 * 16);
      return;
    }
    float_scratch_.resize(16 * size_t(count));
    uint8_t* out = float_scratch_.data();
    // The registers the shader uses, set bit by set bit.
    uint32_t packed = 0;
    for (uint32_t word = 0; word < 4; ++word) {
      for (uint64_t bits = map.float_bitmap[word]; bits; bits &= bits - 1) {
        const uint32_t c = 64 * word + uint32_t(std::countr_zero(bits));
        std::memcpy(out + 16 * packed++, regs + first_register + 4 * c, 16);
      }
    }
    if (!packed) std::memset(out, 0, 16);
    put(index, out, 16 * count);
  };
  pack_floats(SpirvShaderTranslator::kConstantBufferFloatVertex, vs, 0x4000);
  pack_floats(SpirvShaderTranslator::kConstantBufferFloatPixel, ps, 0x4000 + 256 * 4);
  put(SpirvShaderTranslator::kConstantBufferBoolLoop, regs + 0x4900, kBoolLoopBytes);
  {
    // Fetch constants: only those the shaders read are compared and written (6 dwords each); the block keeps
    // whatever the ring held in the others.
    const uint32_t slots = shader_memo_.fetch_slots;
    const uint8_t* fetch = reinterpret_cast<const uint8_t*>(regs + 0x4800);
    LastConstants& last = last_constants_[SpirvShaderTranslator::kConstantBufferFetch];
    bool same = last.valid && last.bytes.size() == kFetchBytes && (slots & ~last_fetch_slots_) == 0;
    for (uint32_t bits = slots; bits && same; bits &= bits - 1) {
      const uint32_t at_slot = 24 * uint32_t(std::countr_zero(bits));
      same = std::memcmp(last.bytes.data() + at_slot, fetch + at_slot, 24) == 0;
    }
    if (same) {
      offsets[SpirvShaderTranslator::kConstantBufferFetch] = last.offset;
    } else {
      offsets[SpirvShaderTranslator::kConstantBufferFetch] = at;
      last.bytes.resize(kFetchBytes);
      for (uint32_t bits = slots; bits; bits &= bits - 1) {
        const uint32_t at_slot = 24 * uint32_t(std::countr_zero(bits));
        std::memcpy(base + at + at_slot, fetch + at_slot, 24);
        std::memcpy(last.bytes.data() + at_slot, fetch + at_slot, 24);
      }
      last.offset = at;
      last.valid = true;
      last_fetch_slots_ = slots;
      at = AlignUp(at + kFetchBytes, constant_alignment_);
    }
  }

  // Dynamic state: polygon offset (scaled to the depth format's unit), blend constants, stencil masks and refs.
  float bias_scale = 0.0f, bias_offset = 0.0f;
  const float* poly_offset = reinterpret_cast<const float*>(regs + kPaSuPolyOffsetFrontScale);
  if (polygonal) {
    if (((mode_cntl >> 11) & 1) && !(mode_cntl & 1)) bias_scale = poly_offset[0], bias_offset = poly_offset[1];
    if (((mode_cntl >> 12) & 1) && !(mode_cntl & 2) && !bias_scale && !bias_offset) {
      bias_scale = poly_offset[2], bias_offset = poly_offset[3];
    }
  } else if ((mode_cntl >> 13) & 1) {
    bias_scale = poly_offset[0], bias_offset = poly_offset[1];
  }
  bias_offset *= ((regs[kRbDepthInfo] >> 16) & 1) ? kPolygonOffsetFloat24 : kPolygonOffsetUnorm24;
  // Guest slope unit: 1/16 of a pixel; a host pixel is 1/scale of a guest one, so the slope per host pixel is that
  // much smaller: scaled back up as the reference does.
  bias_scale *= float(scale_) / 16.0f;
  const float* blend_constants = reinterpret_cast<const float*>(regs + kRbBlendRed);
  const uint32_t stencil_front = regs[kRbStencilRefMask];
  const uint32_t stencil_back = (depth_control >> 7) & 1 ? regs[kRbStencilRefMaskBf] : stencil_front;

  // The indices: room in the batch's ring, reserved here; converted (endian-swapped to host order) where the draw
  // is recorded.
  DrawJob job;
  job.Clear();
  job.query = UINT32_MAX;
  job.timing = UINT32_MAX;
  {
    // For the stall report: the shaders the batch draws with, once each.
    NoteShaderPair(batch(), draw.vertex_shader->hash, draw.pixel_shader ? draw.pixel_shader->hash : 0);
  }
  if (draw_timing_ && batch().timing_keys.size() < kDrawTimings) {
    job.timing = kDrawTimings * current_ + uint32_t(batch().timing_keys.size());
    batch().timing_keys.push_back({draw.pixel_shader ? draw.pixel_shader->hash : 0, draw.vertex_shader->hash});
    batch().timing_indices.push_back(draw.index_count);
  }
  job.index_type = VK_INDEX_TYPE_NONE_KHR;
  job.host_index_count = host_index_count;
  job.index_buffer = batch().indices.buffer;
  job.source = indexed ? DrawSource::kDma : draw.source;
  job.index_32 = draw.index_32;
  job.endian = immediate ? Endian::kNone : draw.index_endian;
  // The immediate indices staged where the batch keeps them until it completes (jobs may be recorded later).
  if (!immediate) LandMemExports(draw.index_base, draw.index_base + index_bytes);
  const uint8_t* index_src = physical_ + draw.index_base;
  if (immediate) {
    uint8_t* staged = static_cast<uint8_t*>(batch().indices.mapped) + index_head_;
    std::memcpy(staged, draw.immediate.data(), index_bytes);
    index_src = staged;
    index_head_ = AlignUp(index_head_ + index_bytes, 4);
  }
  job.restart = restart;
  job.reset_index = reset_index;
  job.primitives = primitives;
  if (rectangle_list || quad_list || line_loop || point_list) {
    if (draw.source == DrawSource::kDma && uint64_t(draw.index_base) + draw.index_bytes > mirror_bytes_) {
      Fail("index buffer outside the mirrored memory");
      return;
    }
    job.indices = rectangle_list || point_list ? DrawJob::Indices::kRectangles
                  : quad_list    ? DrawJob::Indices::kQuads
                                 : DrawJob::Indices::kLineLoop;
    job.index_type = VK_INDEX_TYPE_UINT32;
    job.index_offset = index_head_;
    index_head_ = AlignUp(index_head_ + host_index_count * 4, 4);
  } else if (indexed) {
    if ((!immediate && uint64_t(draw.index_base) + draw.index_bytes > mirror_bytes_) || index_bytes > batch().indices.size) {
      Fail("index buffer outside the mirrored memory");
      return;
    }
    job.indices = DrawJob::Indices::kDma;
    job.index_type = draw.index_32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
    job.index_offset = index_head_;
    index_head_ = AlignUp(index_head_ + index_bytes, 4);
  } else {
    job.indices = DrawJob::Indices::kNone;
  }
  job.index_src = index_src;
  job.index_bytes = index_bytes;
  job.index_dst = static_cast<uint8_t*>(batch().indices.mapped) + job.index_offset;
  if (draw.source == DrawSource::kDma && !rectangle_list && !point_list && draw.index_endian != Endian::kNone) {
    CountSwapped(g_swapped.indices, draw.index_bytes);
  }
  mark(stats_.ns_draw_constants);
  // The texture sets of both stages: sampled images, then samplers (empty sets for a stage without textures).
  VkDescriptorSet texture_sets[2] = {empty_set_, empty_set_};
  // With recording threads, they make the sets (the bindings in the job).
  bool sets_on_threads = !workers_.empty();
  for (uint32_t stage = 0; stage < 2; ++stage) {
    sets_on_threads &= stage_textures[stage].views.size() <= DrawJob::kMaxBindings &&
                       stage_textures[stage].samplers.size() <= DrawJob::kMaxBindings;
  }
  for (uint32_t stage = 0; stage < 2 && sets_on_threads; ++stage) {
    const StageTextures& st = stage_textures[stage];
    job.texture_layouts[stage] = VK_NULL_HANDLE;
    if (st.views.empty() && st.samplers.empty()) continue;
    job.texture_layouts[stage] = TextureSetLayout(stage == 0, uint32_t(st.views.size()), uint32_t(st.samplers.size()));
    job.view_count[stage] = uint8_t(st.views.size());
    job.sampler_count[stage] = uint8_t(st.samplers.size());
    std::copy(st.views.begin(), st.views.end(), job.views[stage]);
    std::copy(st.samplers.begin(), st.samplers.end(), job.samplers[stage]);
  }
  for (uint32_t stage = 0; stage < 2 && !sets_on_threads; ++stage) {
    const StageTextures& st = stage_textures[stage];
    if (st.views.empty() && st.samplers.empty()) continue;
    VkDescriptorSetLayout layout = TextureSetLayout(stage == 0, uint32_t(st.views.size()), uint32_t(st.samplers.size()));
    std::vector<uint64_t>& set_key = set_key_;
    set_key.clear();
    set_key.push_back(uint64_t(layout));
    for (VkImageView v : st.views) set_key.push_back(uint64_t(v));
    for (VkSampler s : st.samplers) set_key.push_back(uint64_t(s));
    ++stats_.texture_sets;
    if (const uint64_t* known = batch_sets_.Find(set_key.data(), uint32_t(set_key.size()))) {
      texture_sets[stage] = VkDescriptorSet(*known);
      continue;
    }
    ++stats_.texture_sets_made;
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = batch().draw_pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &layout;
    if (f.vkAllocateDescriptorSets(device_.device(), &alloc, &texture_sets[stage]) != VK_SUCCESS) {
      Fail("texture descriptor set");
      return;
    }
    ++draw_sets_;
    std::vector<VkDescriptorImageInfo>& infos = set_infos_;
    std::vector<VkWriteDescriptorSet>& writes = set_writes_;
    infos.resize(st.views.size() + st.samplers.size());
    writes.resize(infos.size());
    for (size_t i = 0; i < infos.size(); ++i) {
      const bool is_image = i < st.views.size();
      infos[i] = is_image ? VkDescriptorImageInfo{VK_NULL_HANDLE, st.views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
                          : VkDescriptorImageInfo{st.samplers[i - st.views.size()], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
      writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, texture_sets[stage], uint32_t(i), 0, 1,
                   is_image ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLER, &infos[i], nullptr, nullptr};
    }
    f.vkUpdateDescriptorSets(device_.device(), uint32_t(writes.size()), writes.data(), 0, nullptr);
    batch_sets_.Insert(set_key.data(), uint32_t(set_key.size()), uint64_t(texture_sets[stage]));
  }

  job.pipeline = pipeline;
  job.layout = pipeline_layout;
  job.sets[SpirvShaderTranslator::kDescriptorSetSharedMemoryAndEdram] = shared_set_;
  job.sets[SpirvShaderTranslator::kDescriptorSetConstants] = batch().constants_set;
  job.sets[SpirvShaderTranslator::kDescriptorSetTexturesVertex] = texture_sets[0];
  job.sets[SpirvShaderTranslator::kDescriptorSetTexturesPixel] = texture_sets[1];
  std::memcpy(job.offsets, offsets, sizeof(offsets[0]) * SpirvShaderTranslator::kConstantBufferCount);
  job.viewport = {0, 0, size[0], size[1], 0, 1};
  job.scissor = {{left, pass_top}, {uint32_t(right - left), uint32_t(pass_bottom - pass_top)}};
  job.depth_bias[0] = bias_offset, job.depth_bias[1] = bias_scale;
  std::memcpy(job.blend, blend_constants, sizeof(job.blend));
  job.stencil[0] = stencil_front, job.stencil[1] = stencil_back;

  const uint64_t submit_start = timing ? ClockNow() : 0;
  {
    const VkCommandBuffer cb = Record();
    // The render pass: kept open while this draw's targets are the open pass's; otherwise ended, the targets moved
    // to attachment layouts (outside any pass) and a new one begun.
    const std::array<uint64_t, 7> key = {
        colors[0] ? uint64_t(colors[0]->target().view) : 0, colors[1] ? uint64_t(colors[1]->target().view) : 0,
        colors[2] ? uint64_t(colors[2]->target().view) : 0, colors[3] ? uint64_t(colors[3]->target().view) : 0,
        depth_surface ? uint64_t(depth_surface->target().view) : 0, width, pass_height};
    // The rows the draw writes in EDRAM, for the surfaces over it (MarkWritten): its scissor's, or as low as its
    // vertices reach when that is known (extent_bottom).
    const int32_t mark_bottom = extent_known ? std::min(bottom, extent_bottom) : bottom;
    for (uint32_t i = 0; i < 4; ++i) GrowDrawn(colors[i], left, top, right, mark_bottom);
    // A depth target only tested (no depth write, stencil off or keeping every value) keeps its rows: not something
    // a surface's layers then need to load again.
    const bool stencil_writes = (depth_control & 1) && (((depth_control >> 11) & 0x1FF) != 0 ||
                                                        ((depth_control & 0x80) && ((depth_control >> 23) & 0x1FF) != 0));
    GrowDrawn(depth_surface, left, top, right, mark_bottom, (depth_control & 4) || stencil_writes);
    bool layouts_ready = true;
    for (uint32_t i = 0; i < 4; ++i) layouts_ready &= !colors[i] || colors[i]->target_layout() == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    layouts_ready &= !depth_surface || depth_surface->target_layout() == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    if (rendering_open_ && (key != rendering_key_ || !layouts_ready)) EndRendering();
    if (!rendering_open_) {
      VkRenderingAttachmentInfo color[4];
      for (uint32_t i = 0; i < 4; ++i) {
        color[i] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        segment_formats_[i] = colors[i] ? colors[i]->image.format : VK_FORMAT_UNDEFINED;
        if (!colors[i]) continue;  // no view: the location is unused
        Transition(cb, colors[i]->target(), colors[i]->target_layout(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_IMAGE_ASPECT_COLOR_BIT);
        color[i].imageView = colors[i]->target().view;
        color[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        color[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      }
      VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      segment_depth_ = depth_surface ? depth_surface->image.format : VK_FORMAT_UNDEFINED;
      Surface* first = depth_surface;
      for (uint32_t i = 0; i < 4 && !first; ++i) first = colors[i];
      segment_samples_ = first->ms.image ? samples_ : VK_SAMPLE_COUNT_1_BIT;  // the pass's targets all alike
      segment_view_mask_ = as_views ? ViewMask() : 0u;
      if (depth_surface) {
        Transition(cb, depth_surface->target(), depth_surface->target_layout(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                   VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
        depth.imageView = depth_surface->target().view;
        depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      }
      VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
      // With recording threads, the pass's draws come in secondary command buffers.
      segment_secondary_ = !workers_.empty();
      rendering.flags = segment_secondary_ ? VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT : 0;
      rendering.renderArea = {{0, 0}, {width, pass_height}};
      rendering.layerCount = 1;
      rendering.viewMask = segment_view_mask_;
      rendering.colorAttachmentCount = 4;
      rendering.pColorAttachments = color;
      rendering.pDepthAttachment = depth_surface ? &depth : nullptr;
      rendering.pStencilAttachment = depth_surface ? &depth : nullptr;
      if (segment_secondary_) {
        // Recorded at the flush, around the chunks: this piece ends here, the next serial commands go after the pass.
        f.vkEndCommandBuffer(cb);
        piece_open_ = false;
        if (segment_count_ == segments_.size()) segments_.emplace_back();
        Segment& s = segments_[segment_count_];
        std::memcpy(s.color, color, sizeof(color));
        s.depth = depth;
        s.has_depth = depth_surface != nullptr;
        s.area = rendering.renderArea;
        s.view_mask = segment_view_mask_;
        s.tasks.clear();
        segment_entry_ = order_.size();
        order_.push_back({VK_NULL_HANDLE, int32_t(segment_count_++)});
        segment_reads_.clear();
        segment_read_hit_ = 0;
        segment_tracked_ = export_frames_ != 0;
      } else {
        GpuMark(batch(), cb, kGpuDraws);
        f.vkCmdBeginRendering(cb, &rendering);
      }
      rendering_open_ = true;
      rendering_key_ = key;
    }
    if (segment_secondary_ && segment_tracked_) {
      const uint64_t index_offset = regs[kVgtIndxOffset] & 0xFFFFFF;
      for (const auto& binding : vs->shader->vertex_bindings()) {
        const uint32_t* fetch = regs + reg::kFetchConstants + 2 * binding.fetch_constant;
        const uint64_t bytes = uint64_t((fetch[1] >> 2) & 0xFFFFFF) * 4 + index_offset * binding.stride_words * 4;
        const uint32_t begin = fetch[0] & 0x1FFFFFFC;
        SegmentReads(begin, uint32_t(std::min<uint64_t>(uint64_t(begin) + bytes, 0x20000000ull)));
      }
      if (draw.source == DrawSource::kDma) {
        const uint64_t begin = draw.index_base & 0x1FFFFFFF;
        SegmentReads(uint32_t(begin), uint32_t(std::min<uint64_t>(begin + uint64_t(draw.index_count) * (draw.index_32 ? 4 : 2), 0x20000000ull)));
      }
    }
    if (device_.checkpoints()) {
      // ANY360_GPU_CHECKPOINTS: the draw marked for the GPU, described for the report of a lost device.
      std::vector<std::string>& marks = batch().checkpoints;
      std::unique_lock marks_lock(checkpoints_mutex_);
      job.checkpoint = (uint64_t(current_ + 1) << 32) | uint64_t(marks.size() + 1);
      marks_lock.unlock();
      char text[320];
      std::snprintf(text, sizeof text,
                    "checkpoint %zu, a draw: shaders %016llX/%016llX, primitive %u, %u indices (host %u, %s%s), %u primitives, "
                    "viewport %.0fx%.0f at %.0f,%.0f, scissor %ux%u, %s pass",
                    marks.size(), (unsigned long long)draw.vertex_shader->hash,
                    (unsigned long long)(draw.pixel_shader ? draw.pixel_shader->hash : 0), draw.primitive_type,
                    draw.index_count, job.host_index_count,
                    job.index_type == VK_INDEX_TYPE_NONE_KHR ? "no index buffer" : "indexed",
                    job.index_32 ? " 32-bit" : "", job.primitives, job.viewport.width, job.viewport.height,
                    job.viewport.x, job.viewport.y, job.scissor.extent.width, job.scissor.extent.height,
                    segment_secondary_ ? "threaded" : "inline");
      std::string described = text;
      // Its indices' range (as the guest wrote them, reset index left out) and its vertex buffers: an index past a
      // buffer's size fetches whatever lies beyond it.
      if (job.index_src && job.index_bytes) {
        const uint32_t width = job.index_32 ? 4 : 2, count = job.index_bytes / width;
        uint32_t low = UINT32_MAX, high = 0;
        for (uint32_t i = 0; i < count; ++i) {
          uint32_t v = 0;
          std::memcpy(&v, job.index_src + i * width, width);
          if (job.endian == Endian::k8in16) {
            v = width == 2 ? uint32_t(uint16_t(v << 8 | v >> 8)) : ((v & 0x00FF00FFu) << 8 | (v & 0xFF00FF00u) >> 8);
          } else if (job.endian == Endian::k8in32) {
            v = std::byteswap(v);
          } else if (job.endian == Endian::k16in32) {
            v = v << 16 | v >> 16;
          }
          if (job.restart && v == (job.index_32 ? job.reset_index : (job.reset_index & 0xFFFF))) continue;
          low = std::min(low, v), high = std::max(high, v);
        }
        char range[96];
        std::snprintf(range, sizeof range, "; indices %u-%u (offset %u)", low, high, regs[0x2102]);
        described += range;
      }
      for (const auto& binding : vs->shader->vertex_bindings()) {
        const uint32_t* vf = regs + reg::kFetchConstants + 2 * binding.fetch_constant;
        char buffer[128];
        std::snprintf(buffer, sizeof buffer, "; vf%u at %08X, %u dwords, stride %u", binding.fetch_constant,
                      vf[0] & ~3u, (vf[1] >> 2) & 0xFFFFFF, binding.stride_words);
        described += buffer;
      }
      // Its textures as their fetch constants describe them: vertex stage first.
      for (uint32_t stage = 0; stage < 2; ++stage) {
        const TranslatedShader* shader = stage ? ps : vs;
        if (!shader) continue;
        for (const auto& binding : shader->shader->GetTextureBindingsAfterTranslation()) {
          const TextureFetch t = TextureFetch::Parse(regs + reg::kFetchConstants + 6 * binding.fetch_constant);
          uint32_t first = 0, last = 0;
          t.Levels(first, last);
          char texture[160];
          std::snprintf(texture, sizeof texture, "; %s tf%u%s: type %u dim %u fmt %u %ux%ux%u levels %u-%u at %08X aniso %u",
                        stage ? "ps" : "vs", binding.fetch_constant, binding.is_signed ? " signed" : "", t.type,
                        t.dimension, t.format, t.width, t.height, t.depth, first, last, t.base, t.aniso);
          described += texture;
        }
      }
      marks_lock.lock();
      marks.push_back(std::move(described));
    }
    if (query_open_) {
      // The guest query's consecutive draws in one command buffer and render pass share a host query, open from the
      // first to the last (RecordJob, EndQuery). Inside a multiview pass (2x drawn as views) it takes one index per
      // view, consecutive from job.query. Taken here, once the draw's pass is settled: a draw that ends the open pass
      // (EndRendering above) starts a new chain, never reusing the ended pass's index (begun twice without a reset:
      // VUID-vkCmdBeginQuery-None-00807, and the first pass's samples lost).
      if (query_chain_ == UINT32_MAX) {
        const uint32_t views = as_views ? 2 : 1;
        query_chain_ = kQueriesPerBatch * current_ + queries_used_;
        queries_used_ += views;
        for (uint32_t view = 0; view < views; ++view) query_parts_.push_back(query_chain_ + view);
        ++stats_.host_queries;
      }
      job.query = query_chain_;
    }
    if (segment_secondary_) {
      if (!open_task_) {
        if (!spare_tasks_.empty()) {
          open_task_ = std::move(spare_tasks_.back());
          spare_tasks_.pop_back();
        } else {
          open_task_ = std::make_unique<RecordTask>();
        }
        open_task_->jobs.clear();
        open_task_->bindings.clear();
        open_task_->batch = current_;
        open_task_->done = false;
        std::memcpy(open_task_->formats, segment_formats_, sizeof(segment_formats_));
        open_task_->depth = segment_depth_;
        open_task_->samples = segment_samples_;
        open_task_->view_mask = segment_view_mask_;
      }
      // The core, and beside it only the texture handles the draw has (a recording thread makes its sets).
      DrawJobCore& queued = open_task_->jobs.emplace_back(job);
      if (job.texture_layouts[0] || job.texture_layouts[1]) {
        std::vector<uint64_t>& bindings = open_task_->bindings;
        queued.bindings = uint32_t(bindings.size());
        for (uint32_t stage = 0; stage < 2; ++stage) {
          if (!job.texture_layouts[stage]) continue;
          for (uint32_t i = 0; i < job.view_count[stage]; ++i) bindings.push_back(uint64_t(job.views[stage][i]));
          for (uint32_t i = 0; i < job.sampler_count[stage]; ++i) bindings.push_back(uint64_t(job.samplers[stage][i]));
        }
      }
      if (open_task_->jobs.size() >= kChunkDraws) DispatchChunk();
    } else {
      RecordJob(cb, job, recorded_, index_scratch_);
    }
  }
  if (timing) {
    const uint64_t now = ClockNow();
    stats_.ns_submit += ClockNs(now - submit_start);
    stats_.ns_draw_record += ClockNs(now - section);
    section = now;
  }
  ++stats_.draws;
  stats_.draws_guest_2x += ((surface_info >> 16) & 3) == 1, stats_.draws_guest_4x += ((surface_info >> 16) & 3) == 2;
  if (!exports.empty()) {
    ++stats_.memexport_sync_drawn;
    if (ps && ps->shader->memexport_eM_written()) ++stats_.memexport_sync_drawn_pixel;
    if (vs->shader->memexport_eM_written() && !vs->shader->texture_bindings().empty()) ++stats_.memexport_sync_drawn_textured;
    for (const MemExport& e : exports) stats_.memexport_sync_drawn_bytes += e.bytes;
    const uint64_t start = ClockNow();
    MemExported(std::move(exports));
    stats_.ns_memexport_sync_drawn += ClockNs(ClockNow() - start);
  }
}

void VulkanRenderer::MemExportRanges(const uint32_t* regs, const TranslatedShader* vs, const TranslatedShader* ps,
                                     std::vector<MemExport>& exports) const {
  // Memory exports (memexport): the streams the shaders' eA writes name (`mad eA, r#, const0100, c#`: the stream
  // constant c# of the stage's float constants), as the reference gathers them, a range each (several exports to one
  // base address: the largest), checked as the hardware checks eA (the 0b01, 0x4B0 and 0x96 marks, a count).
  exports.clear();
  for (const TranslatedShader* t : {vs, ps}) {

    if (!t || !t->shader->memexport_eM_written()) continue;
    const uint32_t* floats = regs + 0x4000 + (t == ps ? 256 * 4 : 0);
    for (uint32_t c : t->shader->memexport_stream_constants()) {
      if (c >= 256) continue;
      const uint32_t* stream = floats + 4 * c;
      const uint32_t count = stream[3] & 0x7FFFFF, bytes = MemExportElementBytes((stream[2] >> 8) & 0x3F);
      if ((stream[0] >> 30) != 1 || (stream[2] >> 20) != 0x4B0 || (stream[3] >> 23) != 0x96 || !count || !bytes) continue;
      const uint32_t base = (stream[0] & 0x3FFFFFFF) << 2;
      if (base >= mirror_bytes_) continue;
      const uint32_t size = uint32_t(std::min<uint64_t>(uint64_t(count) * bytes, mirror_bytes_ - base));
      bool merged = false;
      for (MemExport& e : exports) {
        if (e.base == base) e.bytes = std::max(e.bytes, size), merged = true;
      }
      if (!merged) exports.push_back({base, size, 0});
    }
  }
}

bool VulkanRenderer::MemExportWithoutRasterization(const DrawCall& draw) {
  if (!draw.vertex_shader || draw.vertex_shader->microcode.empty()) return false;
  TranslatedShader* vs = GetShader(*draw.vertex_shader);
  if (!vs || !vs->shader->memexport_eM_written()) return false;
  Timer call_timer(stats_.ns_memexport_calls);
  const uint32_t* regs = draw.registers;
  std::vector<MemExport>& exports = memexport_ranges_;
  MemExportRanges(regs, vs, nullptr, exports);
  if (exports.empty() || !draw.index_count) return true;  // nothing it could write: as skipped
  if (draw.source == DrawSource::kImmediate) {
    Fail("memexport without rasterization from immediate indices (not yet)");
    return true;
  }
  if (!vs->shader->texture_bindings().empty()) {
    Fail("memexport without rasterization from a vertex shader with textures (not yet)");
    return true;
  }
  const Functions& f = device_.fn();
  rg::reg::SQ_PROGRAM_CNTL program_cntl;
  program_cntl.value = regs[kSqProgramCntl];
  SpirvShaderTranslator::Modification modification(translator_->GetDefaultVertexShaderModification(
      vs->shader->GetDynamicAddressableRegisterCount(program_cntl.vs_num_reg),
      rg::Shader::HostVertexShaderType::kMemExportCompute));
  const VkShaderModule module = GetModule(*vs, modification.value);
  const VkPipelineLayout layout = PipelineLayout(0, 0, 0, 0);
  VkPipeline& pipeline = memexport_pipelines_[module];
  if (module && layout && !pipeline) {
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main"};
    info.layout = layout;
    if (f.vkCreateComputePipelines(device_.device(), pipeline_cache_, 1, &info, nullptr, &pipeline) != VK_SUCCESS) {
      pipeline = VK_NULL_HANDLE;
    }
  }
  if (!pipeline) {
    Fail("memexport compute pipeline");
    return true;
  }
  // Its stores logged: when its translation bounds them and the log of one batch holds them (a batch whose region
  // they do not fit in any more is submitted first).
  const auto stride_it = memexport_log_strides_.find(module);
  const uint64_t log_dwords =
      stride_it == memexport_log_strides_.end() ? 0 : uint64_t(draw.index_count) * stride_it->second * 3;
  bool logged = vram_guest_on_ && log_dwords && log_dwords <= kMemExportLogMostDwords;
  if (logged && memexport_log_dwords_ + log_dwords > memexport_log_batch_dwords_) {
    const uint64_t want = std::min<uint64_t>(memexport_log_dwords_ + log_dwords, kMemExportLogMostDwords);
    if (want > memexport_log_batch_dwords_) {
      logged = GrowMemExportLog(want);
    } else {
      Flush();
    }
  }
  // The guest memory it reads: its vertex buffers and DMA indices.
  const uint64_t index_offset = regs[kVgtIndxOffset] & 0xFFFFFF;
  for (const auto& binding : vs->shader->vertex_bindings()) {
    const uint32_t* fetch = regs + reg::kFetchConstants + 2 * binding.fetch_constant;
    const uint64_t bytes = uint64_t((fetch[1] >> 2) & 0xFFFFFF) * 4 + index_offset * binding.stride_words * 4;
    ReadsGuestMemory(fetch[0] & 0x1FFFFFFC, uint32_t(std::min<uint64_t>(bytes, mirror_bytes_)));
  }
  // Constants, as a draw's: the system ones (the vertex index source, the vertex count), the vertex shader's floats
  // packed as it uses them, a pixel float block, bool/loop and fetch constants.
  const auto& map = vs->shader->constant_register_map();
  const uint32_t float_bytes = map.float_dynamic_addressing ? 256 * 16 : 16 * std::max(1u, map.float_count);
  const uint32_t need = uint32_t(sizeof(SpirvShaderTranslator::SystemConstants)) + float_bytes + 16 + kBoolLoopBytes +
                        kFetchBytes + 6 * constant_alignment_ + kFloatBufferBytes;
  if (constant_head_ + need > batch().constants.size) {
    GrowRing(constants_capacity_, need, kConstantRingMost);
    Flush();
  }
  if (!batch_open_) SizeBatchRings(batch());
  uint8_t* base = static_cast<uint8_t*>(batch().constants.mapped);
  uint32_t offsets[SpirvShaderTranslator::kConstantBufferCount] = {};
  auto place = [&](uint32_t index, uint32_t bytes) {
    offsets[index] = constant_head_;
    uint8_t* at = base + constant_head_;
    constant_head_ = AlignUp(constant_head_ + bytes, constant_alignment_);
    last_constants_[index].valid = false;
    return at;
  };
  auto put = [&](uint32_t index, const void* data, uint32_t bytes) { std::memcpy(place(index, bytes), data, bytes); };
  SpirvShaderTranslator::SystemConstants system{};
  if (draw.source == DrawSource::kDma) {
    system.flags |= SpirvShaderTranslator::kSysFlag_ComputeOrPrimitiveVertexIndexLoad;
    if (draw.index_32) system.flags |= SpirvShaderTranslator::kSysFlag_ComputeOrPrimitiveVertexIndexLoad32Bit;
    system.vertex_index_load_address = draw.index_base;
    ReadsGuestMemory(draw.index_base, draw.index_count * (draw.index_32 ? 4 : 2));
    Endian endian = draw.index_endian;
    if (!draw.index_32) endian = endian == Endian::k8in32 ? Endian::k8in16 : endian == Endian::k16in32 ? Endian::kNone : endian;
    system.vertex_index_endian = decltype(system.vertex_index_endian)(uint32_t(endian));
  }
  system.vertex_base_index = int32_t(regs[kVgtIndxOffset]);
  system.vertex_index_min = regs[kVgtMinVtxIndx];
  system.vertex_index_max = regs[kVgtMaxVtxIndx];
  system.compute_memexport_vertex_count = draw.index_count;
  const uint32_t log_first = current_ * memexport_log_batch_dwords_ + memexport_log_dwords_;
  if (logged) {
    system.compute_memexport_log_base = log_first;
    system.compute_memexport_log_stride = stride_it->second;
  }
  put(SpirvShaderTranslator::kConstantBufferSystem, &system, sizeof(system));
  if (map.float_dynamic_addressing) {
    put(SpirvShaderTranslator::kConstantBufferFloatVertex, regs + 0x4000, 256 * 16);
  } else {
    uint8_t* floats = place(SpirvShaderTranslator::kConstantBufferFloatVertex, float_bytes);
    uint32_t packed = 0;
    for (uint32_t word = 0; word < 4; ++word) {
      for (uint64_t bits = map.float_bitmap[word]; bits; bits &= bits - 1) {
        const uint32_t c = 64 * word + uint32_t(std::countr_zero(bits));
        std::memcpy(floats + 16 * packed++, regs + 0x4000 + 4 * c, 16);
      }
    }
    std::memset(floats + 16 * packed, 0, float_bytes - 16 * packed);
  }
  static constexpr uint8_t kZero[16] = {};
  put(SpirvShaderTranslator::kConstantBufferFloatPixel, kZero, 16);
  put(SpirvShaderTranslator::kConstantBufferBoolLoop, regs + 0x4900, kBoolLoopBytes);
  put(SpirvShaderTranslator::kConstantBufferFetch, regs + 0x4800, kFetchBytes);
  // Outside any render pass: after the batch's draws so far, or before the open pass on the recording threads when
  // none of its draws reads what this writes (its prologue). One invocation a guest vertex, in rows of the
  // translation's dispatch width.
  export_frames_ = 2;
  bool hoisted = rendering_open_ && segment_secondary_ && segment_tracked_ && segment_entry_ < order_.size() &&
                 order_[segment_entry_].segment == int32_t(segment_count_ - 1);
  for (size_t i = 0; hoisted && i < exports.size(); ++i) {
    hoisted = !Overlaps(segment_reads_, exports[i].base, exports[i].base + exports[i].bytes);
  }
  const bool after_prologue = hoisted && prologue_;  // after the prologue's earlier dispatches
  if (!hoisted) EndRendering();
  if (hoisted && !prologue_) {
    prologue_ = NextPiece(batch());
    order_.insert(order_.begin() + ptrdiff_t(segment_entry_), Entry{prologue_, -1});
    ++segment_entry_;
  }
  const VkCommandBuffer cb = hoisted ? prologue_ : Record();
  GpuMark(batch(), cb, kGpuMemExports);
  if (!after_prologue) {
    // After the batch's earlier draws, which may read guest memory it writes.
    VkMemoryBarrier2 drawn{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    drawn.srcStageMask = VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT;
    drawn.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &drawn;
    f.vkCmdPipelineBarrier2(cb, &dependency);
  }
  if (after_prologue) {
    VkMemoryBarrier2 earlier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    earlier.srcStageMask = earlier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    earlier.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    earlier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &earlier;
    f.vkCmdPipelineBarrier2(cb, &dependency);
  }
  if (hoisted) ++stats_.memexports_before_pass;
  VkDescriptorSet sets[SpirvShaderTranslator::kDescriptorSetCount];
  sets[SpirvShaderTranslator::kDescriptorSetSharedMemoryAndEdram] = shared_set_;
  sets[SpirvShaderTranslator::kDescriptorSetConstants] = batch().constants_set;
  sets[SpirvShaderTranslator::kDescriptorSetTexturesVertex] = empty_set_;
  sets[SpirvShaderTranslator::kDescriptorSetTexturesPixel] = empty_set_;
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, SpirvShaderTranslator::kDescriptorSetCount, sets,
                            SpirvShaderTranslator::kConstantBufferCount, offsets);
  const uint32_t width = SpirvShaderTranslator::kMemExportComputeDispatchX;
  f.vkCmdDispatch(cb, std::min(draw.index_count, width), (draw.index_count + width - 1) / width, 1);
  if (logged && !hoisted) {
    // What it wrote, visible to the batch's later work (draws fetching it, other dispatches, the log's readback).
    VkMemoryBarrier2 written{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    written.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    written.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
    written.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    written.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &written;
    f.vkCmdPipelineBarrier2(cb, &dependency);
  }
  if (!hoisted) GpuMark(batch(), cb, kGpuOther);
  ++memexport_dispatches_;
  ++batch().memexport_dispatches;
  {
    NoteShaderPair(batch(), draw.vertex_shader->hash, 0);
  }
  if (logged) {
    ++stats_.memexports;
    ++stats_.memexports_logged;
    stats_.memexport_bytes += uint64_t(log_dwords) * 4;  // the log read back
    memexport_logs_.push_back({log_first, uint32_t(log_dwords / 3), stride_it->second});
    memexport_log_ranges_.insert(memexport_log_ranges_.end(), exports.begin(), exports.end());
    memexport_log_dwords_ += uint32_t(log_dwords);
    return true;
  }
  if (!log_dwords) ++stats_.memexport_sync_unbounded;
  else if (vram_guest_on_) {
    ++stats_.memexport_sync_oversized;
    if (log_dwords > stats_.memexport_oversized_log_dwords) {
      stats_.memexport_oversized_log_dwords = log_dwords;
      stats_.memexport_oversized_vertices = draw.index_count;
      stats_.memexport_oversized_stride = stride_it->second;
    }
  }
  for (const MemExport& e : exports) stats_.memexport_sync_compute_bytes += e.bytes;
  const uint64_t start = ClockNow();
  MemExported(std::move(exports));
  stats_.ns_memexport_sync_compute += ClockNs(ClockNow() - start);
  return true;
}

void VulkanRenderer::MemExported(std::vector<MemExport> exports) {
  // The draw's writes reach guest memory before anything else runs: the batch is submitted with them and awaited
  // (memexport is rare; later draws and the title's code may read what it wrote). Guest memory in video memory: the
  // ranges copied into the readback buffer at the flush, then into guest memory; a mirror: copied back from it;
  // imported: written in place. The texture cache forgets what it held there.
  ++stats_.memexports;
  uint64_t phase = ClockNow();
  auto phase_done = [&](uint64_t& total) {
    const uint64_t now = ClockNow();
    total += ClockNs(now - phase);
    phase = now;
  };
  // The ranges are read back whole, but only the words the shaders changed are written into guest memory: a stream's
  // range (its element count) is often far larger than what a draw exports, and Call of Duty: Black Ops streams
  // textures into the rest meanwhile, which a whole copy turned to noise. The GPU's copy of the ranges is made current
  // first (every page uploaded with the batch, not only those known stale), and what it was given is kept to compare.
  std::vector<std::vector<uint8_t>> given(exports.size());
  for (size_t i = 0; i < exports.size(); ++i) {
    const MemExport& e = exports[i];
    GuestMemoryWritten(e.base, e.base + e.bytes);  // uploaded again whole, from guest memory as it is now
    ReadsGuestMemory(e.base, e.bytes);
    given[i].assign(physical_ + e.base, physical_ + e.base + e.bytes);
  }
  uint32_t readback_bytes = 0;
  for (MemExport& e : exports) e.readback = readback_bytes, readback_bytes += (e.bytes + 15) & ~15u;
  stats_.memexport_bytes += 2ull * readback_bytes;
  if (vram_guest_on_ && memexport_readback_.size < readback_bytes) {
    WaitIdle(sys::WaitCause::kMemExport);  // the buffer may still be read by an earlier batch's completion
    DestroyBuffer(device_, memexport_readback_);
    if (!CreateBuffer(device_, std::max<VkDeviceSize>(readback_bytes, 1u << 20), VK_BUFFER_USAGE_TRANSFER_DST_BIT, true,
                      memexport_readback_)) {
      Fail("memexport readback buffer");
      return;
    }
  }
  memexports_ = exports;
  // The batch submitted and run, then the copy, here on the renderer's thread: what the command processor does after
  // this draw (the fences the title waits on to reuse the memory) comes after it. Attached to the batch as an action
  // instead, it ran when the batch was released at submission (fences_when_captured), before the GPU had filled the
  // readback buffer: it copied an earlier export's data, and Call of Duty: Black Ops's textures, which it copies into
  // place with memexport, turned to noise.
  phase_done(stats_.ns_memexport_sync_prepare);
  Flush();  // the batch with the draw and the ranges' upload, submitted
  phase_done(stats_.ns_memexport_sync_flush);
  WaitIdle(sys::WaitCause::kMemExport);
  phase_done(stats_.ns_memexport_sync_wait);
  WritingGuestMemoryScope writing;
  for (size_t i = 0; i < exports.size(); ++i) {
    const MemExport& e = exports[i];
    const uint8_t* after = vram_guest_on_ ? static_cast<const uint8_t*>(memexport_readback_.mapped) + e.readback
                           : !shared_memory_imported_ ? static_cast<const uint8_t*>(shared_memory_.mapped) + e.base
                                                      : nullptr;
    if (!after) continue;  // imported: written in place
    // The words the shaders changed, from what they were given; the rest is left as the title has it now.
    const uint8_t* before = given[i].data();
    uint32_t first = UINT32_MAX, last = 0;
    for (uint32_t at = 0; at + 4 <= e.bytes; at += 4) {
      if (std::memcmp(after + at, before + at, 4) == 0) continue;
      std::memcpy(physical_ + e.base + at, after + at, 4);
      first = std::min(first, at), last = at + 4;
    }
    if (first == UINT32_MAX) continue;
    AuditWrite("memexport", e.base + first, e.base + last);
    if (textures_) textures_->MemoryChanged(e.base + first, e.base + last);
  }
  phase_done(stats_.ns_memexport_sync_writeback);
}

void VulkanRenderer::RecordJob(VkCommandBuffer cb, const DrawJobCore& job, RecordedState& rs, std::vector<uint16_t>& scratch) const {
  const Functions& f = device_.fn();
  // The indices, into the room reserved for them.
  if (job.indices == DrawJob::Indices::kRectangles) {
    // Four strip vertices a rectangle, a restart between rectangles.
    uint32_t* dst = reinterpret_cast<uint32_t*>(job.index_dst);
    for (uint32_t r = 0; r < job.primitives; ++r) {
      if (r) *dst++ = UINT32_MAX;
      for (uint32_t i = 0; i < 4; ++i) *dst++ = 4 * r + i;
    }
  } else if (job.indices == DrawJob::Indices::kQuads || job.indices == DrawJob::Indices::kLineLoop) {
    uint32_t* dst = reinterpret_cast<uint32_t*>(job.index_dst);
    auto guest_index = [&](uint32_t i) -> uint32_t {
      if (job.source != DrawSource::kDma) return i;
      if (job.index_32) {
        uint32_t v;
        std::memcpy(&v, job.index_src + 4 * i, 4);
        return GpuSwap(v, job.endian);
      }
      uint16_t v;
      std::memcpy(&v, job.index_src + 2 * i, 2);
      if (job.endian == Endian::k8in16 || job.endian == Endian::k8in32) v = uint16_t(v << 8 | v >> 8);
      return v;
    };
    if (job.indices == DrawJob::Indices::kLineLoop) {
      for (uint32_t i = 0; i < job.primitives; ++i) *dst++ = guest_index(i);
      if (job.primitives) *dst = guest_index(0);
    } else for (uint32_t q = 0; q < job.primitives; ++q) {
      const uint32_t a = guest_index(4 * q), b = guest_index(4 * q + 1), cc = guest_index(4 * q + 2), d = guest_index(4 * q + 3);
      const uint32_t six[6] = {a, b, cc, a, cc, d};
      std::memcpy(dst, six, sizeof(six));
      dst += 6;
    }
  } else if (job.indices == DrawJob::Indices::kDma) {
    const bool timed = Diagnosing();
    const uint64_t begin = timed ? ClockNow() : 0;
    ConvertGuestIndices({job.index_src, job.index_dst, job.index_bytes, job.index_32, job.endian, job.restart, job.reset_index},
                        scratch);
    if (timed) {
      ns_record_indices_.fetch_add(ClockNs(ClockNow() - begin), std::memory_order_relaxed);
      record_index_bytes_.fetch_add(job.index_bytes, std::memory_order_relaxed);
      record_index_draws_.fetch_add(1, std::memory_order_relaxed);
    }
  }

  // Only what changed since the last draw recorded into `cb` (the state stays across render passes).
  if (!rs.valid || rs.pipeline != job.pipeline) f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, job.pipeline);
  // From the first set that changed (all with another layout); the constants' set when its offsets changed.
  static_assert(SpirvShaderTranslator::kDescriptorSetConstants == 1 && SpirvShaderTranslator::kDescriptorSetCount == 4);
  uint32_t first_set = 0;
  if (rs.valid && rs.layout == job.layout) {
    first_set = SpirvShaderTranslator::kDescriptorSetCount;
    for (uint32_t i = 0; i < SpirvShaderTranslator::kDescriptorSetCount; ++i) {
      if (rs.sets[i] != job.sets[i]) {
        first_set = i;
        break;
      }
    }
    if (first_set > SpirvShaderTranslator::kDescriptorSetConstants &&
        std::memcmp(rs.offsets, job.offsets, sizeof(job.offsets[0]) * SpirvShaderTranslator::kConstantBufferCount)) {
      first_set = SpirvShaderTranslator::kDescriptorSetConstants;
    }
  }
  if (first_set < SpirvShaderTranslator::kDescriptorSetCount) {
    const bool with_constants = first_set <= SpirvShaderTranslator::kDescriptorSetConstants;
    f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, job.layout, first_set,
                              SpirvShaderTranslator::kDescriptorSetCount - first_set, job.sets + first_set,
                              with_constants ? SpirvShaderTranslator::kConstantBufferCount : 0,
                              with_constants ? job.offsets : nullptr);
    rs.layout = job.layout;
    std::memcpy(rs.sets, job.sets, sizeof(job.sets));
    std::memcpy(rs.offsets, job.offsets, sizeof(job.offsets[0]) * SpirvShaderTranslator::kConstantBufferCount);
  }
  if (!rs.valid || std::memcmp(&rs.viewport, &job.viewport, sizeof(job.viewport))) f.vkCmdSetViewport(cb, 0, 1, &job.viewport);
  if (!rs.valid || std::memcmp(&rs.scissor, &job.scissor, sizeof(job.scissor))) f.vkCmdSetScissor(cb, 0, 1, &job.scissor);
  if (!rs.valid || rs.depth_bias[0] != job.depth_bias[0] || rs.depth_bias[1] != job.depth_bias[1]) {
    f.vkCmdSetDepthBias(cb, job.depth_bias[0], 0.0f, job.depth_bias[1]);
  }
  if (!rs.valid || std::memcmp(rs.blend, job.blend, sizeof(rs.blend))) f.vkCmdSetBlendConstants(cb, job.blend);
  if (!rs.valid || rs.stencil[0] != job.stencil[0]) {
    f.vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_FRONT_BIT, (job.stencil[0] >> 8) & 0xFF);
    f.vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_FRONT_BIT, (job.stencil[0] >> 16) & 0xFF);
    f.vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_BIT, job.stencil[0] & 0xFF);
  }
  if (!rs.valid || rs.stencil[1] != job.stencil[1]) {
    f.vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_BACK_BIT, (job.stencil[1] >> 8) & 0xFF);
    f.vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_BACK_BIT, (job.stencil[1] >> 16) & 0xFF);
    f.vkCmdSetStencilReference(cb, VK_STENCIL_FACE_BACK_BIT, job.stencil[1] & 0xFF);
  }
  rs.pipeline = job.pipeline;
  rs.viewport = job.viewport;
  rs.scissor = job.scissor;
  rs.depth_bias[0] = job.depth_bias[0], rs.depth_bias[1] = job.depth_bias[1];
  std::memcpy(rs.blend, job.blend, sizeof(rs.blend));
  rs.stencil[0] = job.stencil[0], rs.stencil[1] = job.stencil[1];
  rs.valid = true;
  if (job.timing != UINT32_MAX) f.vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, draw_timing_, job.timing);
  if (rs.query != job.query) {
    EndQuery(cb, rs);
    if (job.query != UINT32_MAX) {
      f.vkCmdBeginQuery(cb, query_pool_, job.query, device_.occlusion_query_precise() ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
      rs.query = job.query;
    }
  }
  if (job.checkpoint) device_.SetCheckpoint(cb, job.checkpoint);
  if (job.index_type != VK_INDEX_TYPE_NONE_KHR) {
    f.vkCmdBindIndexBuffer(cb, job.index_buffer, job.index_offset, job.index_type);
    f.vkCmdDrawIndexed(cb, job.host_index_count, 1, 0, 0, 0);
  } else {
    f.vkCmdDraw(cb, job.host_index_count, 1, 0, 0);
  }
}

void VulkanRenderer::EndQuery(VkCommandBuffer cb, RecordedState& rs) const {
  if (rs.query == UINT32_MAX) return;
  device_.fn().vkCmdEndQuery(cb, query_pool_, rs.query);
  rs.query = UINT32_MAX;
}

void VulkanRenderer::MakeTextureSets(RecordWorker& w, uint32_t batch, DrawJobCore& job, const uint64_t* bindings) const {
  const Functions& f = device_.fn();
  if (w.sets.size() + 2 > kept_texture_sets_) FlushTextureSets(w, batch);
  for (uint32_t stage = 0; stage < 2; ++stage) {
    const VkDescriptorSetLayout layout = job.texture_layouts[stage];
    if (!layout) continue;
    const uint32_t views = job.view_count[stage], samplers = job.sampler_count[stage];
    const uint64_t* const stage_views = bindings;
    const uint64_t* const stage_samplers = bindings + views;
    bindings += views + samplers;
    std::vector<uint64_t>& key = w.key;
    key.clear();
    key.push_back(uint64_t(layout));
    key.insert(key.end(), stage_views, stage_views + views + samplers);
    ++w.texture_sets;
    if (const uint64_t* known = w.sets.Find(key.data(), uint32_t(key.size()))) {
      job.sets[SpirvShaderTranslator::kDescriptorSetTexturesVertex + stage] = VkDescriptorSet(*known);
      continue;
    }
    ++w.texture_sets_made;
    VkDescriptorSet set = VK_NULL_HANDLE;
    for (;;) {
      if (w.set_pool == w.set_pools.size()) {
        // Another pool: a spare of this batch's slot, else a new one.
        VkDescriptorPool pool = VK_NULL_HANDLE;
        if (!w.spare_set_pools[batch].empty()) {
          pool = w.spare_set_pools[batch].back();
          w.spare_set_pools[batch].pop_back();
        } else {
          VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 8192}, {VK_DESCRIPTOR_TYPE_SAMPLER, 8192}};
          VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
          info.maxSets = 2048;
          info.poolSizeCount = 2;
          info.pPoolSizes = sizes;
          if (f.vkCreateDescriptorPool(device_.device(), &info, nullptr, &pool) != VK_SUCCESS) return;
        }
        w.set_pools.push_back(pool);
      }
      VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
      alloc.descriptorPool = w.set_pools[w.set_pool];
      alloc.descriptorSetCount = 1;
      alloc.pSetLayouts = &layout;
      if (f.vkAllocateDescriptorSets(device_.device(), &alloc, &set) == VK_SUCCESS) break;
      ++w.set_pool;  // full: the next one
    }
    w.infos.resize(views + samplers);
    w.writes.resize(views + samplers);
    for (uint32_t i = 0; i < views + samplers; ++i) {
      const bool is_image = i < views;
      w.infos[i] = is_image ? VkDescriptorImageInfo{VK_NULL_HANDLE, VkImageView(stage_views[i]), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
                            : VkDescriptorImageInfo{VkSampler(stage_samplers[i - views]), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
      w.writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1,
                     is_image ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLER, &w.infos[i], nullptr, nullptr};
    }
    f.vkUpdateDescriptorSets(device_.device(), views + samplers, w.writes.data(), 0, nullptr);
    w.sets.Insert(key.data(), uint32_t(key.size()), uint64_t(set));
    job.sets[SpirvShaderTranslator::kDescriptorSetTexturesVertex + stage] = set;
  }
}

void VulkanRenderer::FlushTextureSets(RecordWorker& w, uint32_t batch) const {
  if (w.sets.size()) ++w.texture_set_flushes;
  w.sets.Clear();
  // Batches up to this one may still bind its sets: the pools are reset when its slot is next used.
  std::vector<VkDescriptorPool>& retired = w.retired_set_pools[batch];
  retired.insert(retired.end(), w.set_pools.begin(), w.set_pools.end());
  w.set_pools.clear();
  w.set_pool = 0;
}

void VulkanRenderer::EvictTextures(uint64_t unused_frames) {
  if (!textures_) return;
  Batch& b = batch();
  const size_t retired_views = b.retired_views.size();
  textures_->Evict(unused_frames, b.retired, b.retired_views);
  for (TextureMemo& memo : texture_memo_) memo.view = VK_NULL_HANDLE;
  if (b.retired_views.size() != retired_views) NewSetGeneration();
}

void VulkanRenderer::NewSetGeneration() {
  if (open_task_ && !open_task_->jobs.empty()) DispatchChunk();
  ++set_generation_;
}

void VulkanRenderer::DispatchChunk() {
  query_chain_ = UINT32_MAX;
  if (!open_task_ || open_task_->jobs.empty()) return;
  RecordTask* task = open_task_.get();
  task->set_generation = set_generation_;
  segment_tasks_.push_back(std::move(open_task_));
  bool idle;
  {
    std::lock_guard lock(record_mutex_);
    record_queue_.push_back(task);
    idle = record_idle_ > 0;
  }
  if (idle) record_cv_.notify_one();  // busy threads take it from the queue when they are done
}

void VulkanRenderer::RecordLoop(uint32_t index) {
  RecordWorker& w = *workers_[index];
  const Functions& f = device_.fn();
  for (;;) {
    RecordTask* task;
    {
      std::unique_lock lock(record_mutex_);
      while (!record_stopping_ && record_queue_.empty()) {
        ++record_idle_;
        record_cv_.wait(lock);
        --record_idle_;
      }
      if (record_queue_.empty()) return;
      task = record_queue_.front();
      record_queue_.pop_front();
    }
    // A secondary command buffer of this thread's pool for the task's batch (reused once that batch has run).
    const uint32_t b = task->batch;
    if (w.used[b] == w.buffers[b].size()) {
      VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
      alloc.commandPool = w.pools[b];
      alloc.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
      alloc.commandBufferCount = 1;
      VkCommandBuffer cb = VK_NULL_HANDLE;
      f.vkAllocateCommandBuffers(device_.device(), &alloc, &cb);
      w.buffers[b].push_back(cb);
    }
    const VkCommandBuffer cb = w.buffers[b][w.used[b]++];
    if (task->set_generation != w.set_generation) {
      // Views retired before this task was handed over: none of the kept sets is bound again.
      FlushTextureSets(w, b);
      w.set_generation = task->set_generation;
    }
    // Inside the render pass the thread that prepares draws began, with its attachments' formats.
    VkCommandBufferInheritanceRenderingInfo rendering{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO};
    rendering.colorAttachmentCount = 4;
    rendering.pColorAttachmentFormats = task->formats;
    rendering.depthAttachmentFormat = task->depth;
    rendering.stencilAttachmentFormat = task->depth;
    rendering.rasterizationSamples = task->samples;
    rendering.viewMask = task->view_mask;
    VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, &rendering};
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
    begin.pInheritanceInfo = &inheritance;
    {
    SharedTimer record_timer(stats_.ns_record_threads);
    f.vkBeginCommandBuffer(cb, &begin);
    RecordedState rs;  // a secondary command buffer starts with no state
    for (DrawJobCore& job : task->jobs) {
      // Its texture sets made in place: the task is this thread's until it is marked done.
      if (job.texture_layouts[0] || job.texture_layouts[1]) MakeTextureSets(w, b, job, task->bindings.data() + job.bindings);
      RecordJob(cb, job, rs, w.scratch);
    }
    EndQuery(cb, rs);
    f.vkEndCommandBuffer(cb);
    }
    std::atomic_ref<uint64_t>(stats_.record_tasks).fetch_add(1, std::memory_order_relaxed);
    std::atomic_ref<uint64_t>(stats_.texture_sets).fetch_add(std::exchange(w.texture_sets, 0), std::memory_order_relaxed);
    std::atomic_ref<uint64_t>(stats_.texture_sets_made).fetch_add(std::exchange(w.texture_sets_made, 0), std::memory_order_relaxed);
    std::atomic_ref<uint64_t>(stats_.texture_set_flushes).fetch_add(std::exchange(w.texture_set_flushes, 0), std::memory_order_relaxed);
    task->cb = cb;
    {
      std::lock_guard lock(record_mutex_);
      task->done.store(true, std::memory_order_release);
    }
    record_done_cv_.notify_all();
  }
}

VkCommandBuffer VulkanRenderer::Record() {
  Batch& b = batch();
  if (!batch_open_) {
    const Functions& f = device_.fn();
    f.vkResetCommandBuffer(b.cb, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    f.vkBeginCommandBuffer(b.cb, &begin);
    // After everything submitted before (batches overlap on the queue otherwise).
    VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    f.vkCmdPipelineBarrier2(b.cb, &dependency);
    if (query_pool_) f.vkCmdResetQueryPool(b.cb, query_pool_, kQueriesPerBatch * uint32_t(&b - batches_.data()), kQueriesPerBatch);
    if (timestamps_) {
      const uint32_t index = uint32_t(&b - batches_.data());
      f.vkCmdResetQueryPool(b.cb, timestamps_, 4 * index, 2);
      f.vkCmdWriteTimestamp2(b.cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, timestamps_, 4 * index);
    }
    if (b.memexport_log_used) {
      // Its log region as zeros again (an entry no store fills has no bits to replace), before its dispatches.
      f.vkCmdFillBuffer(b.cb, memexport_log_.buffer, VkDeviceSize(uint32_t(&b - batches_.data())) * memexport_log_batch_dwords_ * 4,
                        VkDeviceSize(b.memexport_log_used) * 4, 0);
      VkMemoryBarrier2 cleared{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
      cleared.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
      cleared.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      cleared.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
      cleared.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
      VkDependencyInfo cleared_dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      cleared_dependency.memoryBarrierCount = 1;
      cleared_dependency.pMemoryBarriers = &cleared;
      f.vkCmdPipelineBarrier2(b.cb, &cleared_dependency);
      b.memexport_log_used = 0;
    }
    b.shader_pairs.clear();
    b.shader_pair_slots.fill(0);
    b.memexport_dispatches = 0;
    {
      std::lock_guard marks_lock(checkpoints_mutex_);
      b.checkpoints.clear();
    }
    if (gpu_marks_) {
      f.vkCmdResetQueryPool(b.cb, gpu_marks_, kGpuMarks * uint32_t(&b - batches_.data()), kGpuMarks);
      b.marks = 0;
      GpuMark(b, b.cb, kGpuOther);
    }
    if (draw_timing_) {
      f.vkCmdResetQueryPool(b.cb, draw_timing_, kDrawTimings * uint32_t(&b - batches_.data()), kDrawTimings);
      b.timing_keys.clear();
      b.timing_indices.clear();
    }
    recorded_.valid = false;  // a new command buffer has no state
    recorded_.query = UINT32_MAX;
    batch_open_ = true;
    b.serial = ++batch_serial_;
    b.pieces_used = 0;
    order_.clear();
    order_.push_back({b.cb, -1});
    segment_count_ = 0;
    current_piece_ = b.cb;
    piece_open_ = true;
  } else if (!piece_open_) {
    // After a render pass recorded on the recording threads: a new piece.
    current_piece_ = NextPiece(b);
    order_.push_back({current_piece_, -1});
    piece_open_ = true;
  }
  return current_piece_;
}

VkCommandBuffer VulkanRenderer::NextPiece(Batch& b) {
  const Functions& f = device_.fn();
  if (b.pieces_used == b.pieces.size()) {
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = batch_pool_;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    f.vkAllocateCommandBuffers(device_.device(), &alloc, &cb);
    b.pieces.push_back(cb);
  }
  const VkCommandBuffer cb = b.pieces[b.pieces_used++];
  f.vkResetCommandBuffer(cb, 0);
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  f.vkBeginCommandBuffer(cb, &begin);
  return cb;
}

void VulkanRenderer::SegmentReads(uint32_t begin, uint32_t end) {
  if (begin >= end) return;
  if (segment_read_hit_ < segment_reads_.size()) {
    GuestRange& hit = segment_reads_[segment_read_hit_];
    if (begin >= hit.begin && end <= hit.end) return;
  }
  size_t nearest = 0;
  uint64_t gap = UINT64_MAX;
  for (size_t i = 0; i < segment_reads_.size(); ++i) {
    GuestRange& r = segment_reads_[i];
    if (begin <= r.end && end >= r.begin) {
      r.begin = std::min(r.begin, begin), r.end = std::max(r.end, end);
      segment_read_hit_ = uint32_t(i);
      return;
    }
    const uint64_t d = end < r.begin ? r.begin - end : begin - r.end;
    if (d < gap) gap = d, nearest = i;
  }
  if (segment_reads_.size() < kSegmentReadRanges) {
    segment_read_hit_ = uint32_t(segment_reads_.size());
    segment_reads_.push_back({begin, end});
    return;
  }
  GuestRange& r = segment_reads_[nearest];
  r.begin = std::min(r.begin, begin), r.end = std::max(r.end, end);
  segment_read_hit_ = uint32_t(nearest);
}

bool VulkanRenderer::Overlaps(const std::vector<GuestRange>& ranges, uint32_t begin, uint32_t end) {
  for (const GuestRange& r : ranges) {
    if (begin < r.end && end > r.begin) return true;
  }
  return false;
}

void VulkanRenderer::ClosePrologue() {
  if (!prologue_) return;
  // What its dispatches wrote, visible to the pass after it and the batch's later work.
  VkMemoryBarrier2 written{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  written.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  written.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
  written.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  written.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &written;
  const Functions& f = device_.fn();
  f.vkCmdPipelineBarrier2(prologue_, &dependency);
  GpuMark(batch(), prologue_, kGpuOther);
  f.vkEndCommandBuffer(prologue_);
  prologue_ = VK_NULL_HANDLE;
}

void VulkanRenderer::EndRendering() {
  if (!rendering_open_) return;
  rendering_open_ = false;
  query_chain_ = UINT32_MAX;
  if (segment_secondary_) {
    ClosePrologue();
    // The pass's chunks: the last dispatched; the pass is recorded around them at the flush (no wait here).
    DispatchChunk();
    Segment& s = segments_[segment_count_ - 1];
    for (auto& task : segment_tasks_) s.tasks.push_back(std::move(task));
    segment_tasks_.clear();
    segment_secondary_ = false;
    return;
  }
  EndQuery(current_piece_, recorded_);
  device_.fn().vkCmdEndRendering(current_piece_);
  GpuMark(batch(), current_piece_, kGpuOther);
}

uint32_t VulkanRenderer::AutoRecordThreads(uint32_t allowed) {
  // Four recording threads from 12 processors on, two below (one processor: none), counted on the processors the
  // process may run on when the caller knows them, else on the machine's.
  const uint32_t processors = allowed ? allowed : std::max(1u, std::thread::hardware_concurrency());
  return processors >= 12 ? 4u : processors >= 2 ? 2u : 0u;
}

void VulkanRenderer::SetRecordThreads(uint32_t count) {
  if (!workers_.empty() || !count) return;
  const Functions& f = device_.fn();
  for (uint32_t i = 0; i < count; ++i) {
    auto w = std::make_unique<RecordWorker>();
    VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    info.queueFamilyIndex = device_.queue_family();
    for (uint32_t b = 0; b < kBatches; ++b) {
      if (f.vkCreateCommandPool(device_.device(), &info, nullptr, &w->pools[b]) != VK_SUCCESS) return;
    }
    workers_.push_back(std::move(w));
  }
  record_threads_ = count;
  for (uint32_t i = 0; i < count; ++i) workers_[i]->thread = std::thread([this, i] { RecordLoop(i); });
  VkCommandPoolCreateInfo submit_pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  submit_pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  submit_pool.queueFamilyIndex = device_.queue_family();
  if (f.vkCreateCommandPool(device_.device(), &submit_pool, nullptr, &submit_pool_) == VK_SUCCESS) {
    submitter_ = std::thread([this] { SubmitLoop(); });
  }
}

void VulkanRenderer::SubmitLoop() {
  for (;;) {
    uint32_t index;
    {
      submit_phase_ = 1;
      std::unique_lock lock(submit_mutex_);
      submit_cv_.wait(lock, [&] { return submit_stopping_ || !to_submit_.empty(); });
      if (to_submit_.empty()) return;
      index = to_submit_.front();
      to_submit_.pop_front();
      submitting_ = true;
      submitting_index_ = index;
    }
    submit_batch_ = index;
    submit_phase_ = 2;
    Submit(index);
    submit_phase_ = 0;
    {
      std::lock_guard lock(submit_mutex_);
      submitting_ = false;
    }
    submitted_cv_.notify_all();
  }
}

void VulkanRenderer::WaitSubmitted() {
  if (!submitter_.joinable()) return;
  std::unique_lock lock(submit_mutex_);
  const auto submitted = [&] { return to_submit_.empty() && !submitting_; };
  if (submitted()) return;
  const sys::WaitScope waits(sys::WaitCause::kSubmit);
  submitted_cv_.wait(lock, submitted);
}

void VulkanRenderer::Submit(uint32_t index) {
  SharedTimer submit_thread_timer(stats_.ns_submit_thread);
  const Functions& f = device_.fn();
  Batch& b = batches_[index];
  Submission& s = submissions_[index];
  if (s.segment_count) {
    // The render passes the recording threads drew: their chunks recorded, each pass a buffer around them.
    {
      SharedTimer record_wait_timer(stats_.ns_submit_record_wait);
      std::unique_lock lock(record_mutex_);
      record_done_cv_.wait(lock, [&] {
        for (uint32_t i = 0; i < s.segment_count; ++i) {
          for (const auto& task : s.segments[i].tasks) {
            if (!task->done.load(std::memory_order_acquire)) return false;
          }
        }
        return true;
      });
    }
    s.pieces_used = 0;
    for (Entry& entry : s.order) {
      if (entry.segment < 0) continue;
      Segment& seg = s.segments[entry.segment];
      if (s.pieces_used == s.pieces.size()) {
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = submit_pool_;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        VkCommandBuffer cb = VK_NULL_HANDLE;
        f.vkAllocateCommandBuffers(device_.device(), &alloc, &cb);
        s.pieces.push_back(cb);
      }
      entry.cb = s.pieces[s.pieces_used++];
      f.vkResetCommandBuffer(entry.cb, 0);
      VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      f.vkBeginCommandBuffer(entry.cb, &begin);
      GpuMark(b, entry.cb, kGpuDraws);
      VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
      rendering.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
      rendering.renderArea = seg.area;
      rendering.layerCount = 1;
      rendering.viewMask = seg.view_mask;
      rendering.colorAttachmentCount = 4;
      rendering.pColorAttachments = seg.color;
      rendering.pDepthAttachment = seg.has_depth ? &seg.depth : nullptr;
      rendering.pStencilAttachment = seg.has_depth ? &seg.depth : nullptr;
      f.vkCmdBeginRendering(entry.cb, &rendering);
      s.segment_cbs.clear();
      for (auto& task : seg.tasks) {
        s.segment_cbs.push_back(task->cb);
        s.spent.push_back(std::move(task));
      }
      seg.tasks.clear();
      if (!s.segment_cbs.empty()) f.vkCmdExecuteCommands(entry.cb, uint32_t(s.segment_cbs.size()), s.segment_cbs.data());
      f.vkCmdEndRendering(entry.cb);
      GpuMark(b, entry.cb, kGpuOther);
      f.vkEndCommandBuffer(entry.cb);
    }
    s.segment_count = 0;
  }
  s.cbs.clear();
  if (s.upload) s.cbs.push_back(b.upload_cb);
  for (const Entry& entry : s.order) s.cbs.push_back(entry.cb);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = uint32_t(s.cbs.size());
  submit.pCommandBuffers = s.cbs.data();
  if (submit_phase_ == 2) submit_phase_ = 3;
  VkResult submitted;
  {
    SharedTimer queue_timer(stats_.ns_queue_submit);
    std::lock_guard queue_lock(device_.queue_mutex());
    submitted = f.vkQueueSubmit(device_.queue(), 1, &submit, b.fence);
    std::atomic_ref<uint64_t>(stats_.queue_submits).fetch_add(1, std::memory_order_relaxed);
  }
  if (const VkResult result = submitted; result != VK_SUCCESS) {
    NoteGpuFailure("vkQueueSubmit", result);
    // The first failure with its result (and the driver's fault description when the device is lost).
    static bool told = false;
    if (!told) {
      told = true;
      const std::string first = "batch submission failed first with VkResult " + std::to_string(int(result)) +
                                (result == VK_ERROR_DEVICE_LOST ? " (device lost; " + device_.DescribeFault() + ")" : std::string());
      Fail(first);
      if (stall_log_) {
        stall_log_("Any360: " + first);
        if (result == VK_ERROR_DEVICE_LOST) ReportCheckpoints();
      }
    } else {
      Fail("batch submission");
    }
  }
  {
    std::lock_guard lock(done_mutex_);
    b.submitted = true;
    TakeReleased();
  }
  RunActions(false);
}

namespace {
int64_t SteadyNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

void VulkanRenderer::CompleteAt(uint32_t phase, uint32_t step, size_t items) {
  finish_item_ = 0;
  finish_items_ = uint32_t(items);
  finish_step_ = step;
  complete_phase_ = phase;
  complete_since_ = SteadyNs();
}

void VulkanRenderer::WatchGuest(uint32_t begin, uint32_t end) {
  const int64_t start = SteadyNs();
  watching_since_ = start;
  guest_watch_(begin, end);
  watching_since_ = 0;
  watched_ns_ += SteadyNs() - start;
}

void VulkanRenderer::QueueActions(std::vector<std::function<void()>>& actions) {
  for (auto& action : actions) ready_actions_.push_back(std::move(action));
  actions_queued_ += actions.size();
  actions.clear();
}

void VulkanRenderer::RunActions(bool wait) {
  std::unique_lock lock(done_mutex_);
  const uint64_t due = actions_queued_;
  while (actions_run_ < due) {
    if (running_actions_) {
      if (!wait) return;  // the thread running them runs these next, in order
      actions_waiting_ = true;
      actions_cv_.wait(lock, [&] { return actions_run_ >= due || !running_actions_; });
      actions_waiting_ = false;
      continue;
    }
    running_actions_ = true;
    while (!ready_actions_.empty()) {
      std::function<void()> action = std::move(ready_actions_.front());
      ready_actions_.pop_front();
      lock.unlock();
      action();
      action = nullptr;  // what it holds released outside the lock too
      lock.lock();
      ++actions_run_;
      actions_cv_.notify_all();
    }
    running_actions_ = false;
    actions_cv_.notify_all();
  }
}

void VulkanRenderer::TakeReleased() {
  if (!fences_when_captured_) return;
  // In submission order: those in flight, then the one being submitted if Flush has not listed it yet.
  auto release = [&](uint32_t i) {
    Batch& b = batches_[i];
    if (b.done) return true;
    if (b.held) return false;
    if (b.released) return true;
    // Colour resolves it reads back into guest memory do not hold it (they land when the batch has run; the runtime
    // never writes them back at all). Depth resolves do: a title reading depth on the CPU must see this frame's.
    if (!b.submitted || !b.captured) return false;
    for (const PendingWriteBack& w : b.write_backs) {
      if (w.depth) return false;
    }
    if (!b.memexport_logs.empty()) return false;  // what it exports is in guest memory once it has run
    b.released = true;
    std::atomic_ref<uint32_t>(stats_.batches_released).fetch_add(1, std::memory_order_relaxed);
    QueueActions(b.actions);
    return true;
  };
  for (uint32_t i : in_flight_) {
    if (!release(i)) return;
  }
  if (submitted_unlisted_ >= 0) release(uint32_t(submitted_unlisted_));
}

void VulkanRenderer::GrowRing(VkDeviceSize& capacity, VkDeviceSize need, VkDeviceSize most) {
  const VkDeviceSize grown = std::max(capacity * 2, std::bit_ceil(need));
  if (grown > capacity && capacity < most) {
    capacity = std::min(grown, most);
    ++stats_.ring_growths;
  }
}

bool VulkanRenderer::SizeBatchRings(Batch& b) {
  // Called only while the batch is free: no recorded work reads its rings, so they are replaced in place.
  bool ok = true;
  if (b.constants.size < constants_capacity_) {
    DestroyBuffer(device_, b.constants);
    ok = CreateBuffer(device_, constants_capacity_, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, b.constants);
    if (ok) {
      // The constant set reads the ring at dynamic offsets: rewritten for the new buffer.
      const uint32_t ranges[SpirvShaderTranslator::kConstantBufferCount] = {
          uint32_t(sizeof(SpirvShaderTranslator::SystemConstants)), kFloatBufferBytes, kFloatBufferBytes, kBoolLoopBytes,
          kFetchBytes};
      VkDescriptorBufferInfo infos[SpirvShaderTranslator::kConstantBufferCount];
      VkWriteDescriptorSet writes[SpirvShaderTranslator::kConstantBufferCount] = {};
      for (uint32_t i = 0; i < SpirvShaderTranslator::kConstantBufferCount; ++i) {
        infos[i] = {b.constants.buffer, 0, ranges[i]};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, b.constants_set, i, 0, 1,
                     VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &infos[i], nullptr};
      }
      device_.fn().vkUpdateDescriptorSets(device_.device(), SpirvShaderTranslator::kConstantBufferCount, writes, 0, nullptr);
    }
  }
  if (ok && b.indices.size < indices_capacity_) {
    DestroyBuffer(device_, b.indices);
    ok = CreateBuffer(device_, indices_capacity_, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, true, b.indices);
  }
  if (!ok) Fail("batch rings");
  return ok;
}

void VulkanRenderer::Flush() {
  if (!batch_open_) return;
  struct SiteTimer {
    FlushSite* site = nullptr;
    uint64_t start = 0;
    ~SiteTimer() {
      if (site) ++site->count, site->ns += ClockNs(ClockNow() - start);
    }
  } site_timer;
  if (Diagnosing()) {
    site_timer.site = &flush_sites_[reinterpret_cast<uintptr_t>(__builtin_return_address(0))];
    site_timer.start = ClockNow();
  }
  Timer submit_timer(stats_.ns_submit);
  Timer flush_timer(stats_.ns_flush);
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  Batch& b = batch();
  const uint64_t end_rendering_start = Diagnosing() ? ClockNow() : 0;
  EndRendering();
  if (Diagnosing()) stats_.ns_flush_end_rendering += ClockNs(ClockNow() - end_rendering_start);
  const VkCommandBuffer last = Record();  // after the last render pass
  b.memexport_logs.clear();
  b.memexport_ranges.clear();
  if (!memexport_logs_.empty()) {
    const VkDeviceSize bytes = VkDeviceSize(memexport_log_dwords_) * 4;
    if (b.memexport_log_readback.size < bytes) {
      DestroyBuffer(device_, b.memexport_log_readback);  // the batch has run: nothing reads it
      if (!CreateBuffer(device_, std::max<VkDeviceSize>(std::bit_ceil(bytes), 1u << 20), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        true, b.memexport_log_readback)) {
        b.memexport_log_readback = {};
        Fail("memexport log readback buffer");
      }
    }
    if (b.memexport_log_readback.buffer) {
      VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
      barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
      barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
      barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
      barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
      VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      dependency.memoryBarrierCount = 1;
      dependency.pMemoryBarriers = &barrier;
      f.vkCmdPipelineBarrier2(last, &dependency);
      const VkBufferCopy region{VkDeviceSize(memexport_logs_.front().first_dword) * 4, 0, bytes};
      f.vkCmdCopyBuffer(last, memexport_log_.buffer, b.memexport_log_readback.buffer, 1, &region);
      barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
      barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
      barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
      f.vkCmdPipelineBarrier2(last, &dependency);
      b.memexport_logs = memexport_logs_;
      b.memexport_ranges = memexport_log_ranges_;
      b.memexport_log_used = memexport_log_dwords_;
      b.memexport_landed = false;
      memexport_unlanded_.fetch_add(1, std::memory_order_relaxed);
    }
    memexport_logs_.clear();
    memexport_log_ranges_.clear();
    memexport_log_dwords_ = 0;
  }
  if (!memexports_.empty()) {
    // A draw's memory exports: its shader writes visible to the copy into the readback buffer (guest memory in
    // video memory) and to the host.
    VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_HOST_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    f.vkCmdPipelineBarrier2(last, &dependency);
    if (vram_guest_on_) {
      std::vector<VkBufferCopy> regions;
      for (const MemExport& e : memexports_) regions.push_back({e.base, e.readback, e.bytes});
      f.vkCmdCopyBuffer(last, vram_guest_.buffer, memexport_readback_.buffer, uint32_t(regions.size()), regions.data());
      barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
      barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
      barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
      f.vkCmdPipelineBarrier2(last, &dependency);
    }
    memexports_.clear();
  }
  if (timestamps_) {
    f.vkCmdWriteTimestamp2(last, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, timestamps_, 4 * uint32_t(&b - batches_.data()) + 1);
  }
  f.vkEndCommandBuffer(last);
  piece_open_ = false;
  const uint32_t submitted = current_;
  Submission& submission = submissions_[submitted];
  queries_used_ = 0;
  query_chain_ = UINT32_MAX;
  std::swap(submission.order, order_);
  std::swap(submission.segments, segments_);
  submission.segment_count = segment_count_;
  segment_count_ = 0;
  submitted_at_[uint32_t(&b - batches_.data())] = std::chrono::steady_clock::now();
  // Guest memory the batch's shaders fetch from: read in place, or copied once here (the draws run now, so they
  // see memory as it is now either way).
  if (!shared_memory_imported_ && !vram_guest_on_) {
    // Only what the batch reads: copying all of guest memory at every submission (several a frame: each resolve
    // submits) costs far more than the draws.
    Timer memory_timer(stats_.ns_memory);
    std::sort(batch_ranges_.begin(), batch_ranges_.end());
    uint32_t copied_to = 0;
    for (auto [begin, end] : batch_ranges_) {
      begin = std::max(begin, copied_to);
      if (begin >= end) continue;
      std::memcpy(static_cast<uint8_t*>(shared_memory_.mapped) + begin, physical_ + begin, end - begin);
      copied_to = end;
    }
    batch_ranges_.clear();
  }
  // Into video memory: the ranges the batch's shaders read, merged (gaps under 64 KB copied along), copied from the
  // imported guest memory by a command buffer that runs just before the batch.
  const uint64_t flush_upload_start = Diagnosing() ? ClockNow() : 0;
  bool upload = false;
  if (vram_guest_on_ && !batch_ranges_.empty()) {
    Timer pages_timer(stats_.ns_guest_upload_pages);
    std::sort(batch_ranges_.begin(), batch_ranges_.end());
    upload_regions_.clear();
    for (auto [begin, end] : batch_ranges_) {
      begin &= ~3u, end = (end + 3) & ~3u;
      if (!upload_regions_.empty() && begin <= upload_regions_.back().srcOffset + upload_regions_.back().size + (64u << 10)) {
        VkBufferCopy& last = upload_regions_.back();
        last.size = std::max<VkDeviceSize>(last.size, end - last.srcOffset);
      } else {
        upload_regions_.push_back({begin, begin, end - begin});
      }
    }
    batch_ranges_.clear();
    if (vram_valid_) {
      // Only the pages not already current in video memory: marked current, then watched (a write before the watch
      // is armed still lands before the copy runs), copied in runs.
      std::vector<VkBufferCopy>& regions = upload_regions_scratch_;
      regions.swap(upload_regions_);
      upload_regions_.clear();
      for (const VkBufferCopy& region : regions) {
        const uint32_t first = uint32_t(region.srcOffset) >> kGuestPageShift;
        const uint32_t last = uint32_t((region.srcOffset + region.size - 1) >> kGuestPageShift);
        for (uint32_t page = first; page <= last; ++page) {
          std::atomic<uint64_t>& word = vram_valid_[page / 64];
          const uint64_t bit = uint64_t(1) << (page % 64);
          if (word.load(std::memory_order_acquire) & bit) continue;
          const VkDeviceSize at = VkDeviceSize(page) << kGuestPageShift;
          const VkDeviceSize size = std::min<VkDeviceSize>(VkDeviceSize(1) << kGuestPageShift, mirror_bytes_ - at);
          if (!upload_regions_.empty() && upload_regions_.back().srcOffset + upload_regions_.back().size == at) {
            upload_regions_.back().size += size;
          } else {
            upload_regions_.push_back({at, at, size});
          }
          // A page the CPU keeps writing stays stale (copied again by the next batch that reads it), unwatched.
          if (vram_writes_[page].load(std::memory_order_relaxed) >= kHotPageWrites) continue;
          word.fetch_or(bit, std::memory_order_acq_rel);
          if (!watch_runs_.empty() && watch_runs_.back().srcOffset + watch_runs_.back().size == at) {
            watch_runs_.back().size += size;
          } else {
            watch_runs_.push_back({at, at, size});
          }
        }
      }
      // Only the copied runs are watched: the pages already current still are, and protecting a range is a system
      // call for each of the runtime's views of physical memory.
      if (guest_watch_ && !watch_runs_.empty()) {
        const int64_t start = SteadyNs();
        watching_since_ = start;
        for (const VkBufferCopy& run : watch_runs_) guest_watch_(uint32_t(run.srcOffset), uint32_t(run.srcOffset + run.size));
        watching_since_ = 0;
        watched_ns_ += SteadyNs() - start;
      }
      watch_runs_.clear();
    }
  }
  // Draws read video memory only (or nothing new to copy): captured, unless the upload below cannot stage.
  b.captured = vram_guest_on_;
  if (vram_guest_on_ && !upload_regions_.empty()) {
    VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    f.vkBeginCommandBuffer(b.upload_cb, &begin_info);
    // After the batches before (they may still read these ranges); the batch's own barrier orders its draws after.
    VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT | VK_ACCESS_2_MEMORY_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    const uint32_t stamp = 4 * uint32_t(&b - batches_.data()) + 2;
    if (timestamps_) {
      f.vkCmdResetQueryPool(b.upload_cb, timestamps_, stamp, 2);
      f.vkCmdWriteTimestamp2(b.upload_cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, timestamps_, stamp);
    }
    f.vkCmdPipelineBarrier2(b.upload_cb, &dependency);
    // Copied from guest memory now, into the batch's staging buffer (the GPU copies from it): the batch reads no guest
    // memory once submitted. Too much for the buffer: copied from guest memory when the batch runs.
    VkDeviceSize total = 0;
    for (const VkBufferCopy& region : upload_regions_) total += region.size;
    if (b.guest_staging.size < total) {
      DestroyBuffer(device_, b.guest_staging);
      if (!CreateBuffer(device_, std::max<VkDeviceSize>(std::bit_ceil(total), 4u << 20), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        true, b.guest_staging)) {
        b.guest_staging = {};
      }
    }
    const bool staged = b.guest_staging.size >= total;
    // Batches in flight whose logged exports into these pages have not landed: staged, the pages get their stores
    // again after the copy (in submission order, an entry of each invocation a dispatch); otherwise, or too many
    // dispatches, awaited.
    std::unique_lock land(memexport_land_mutex_, std::defer_lock);
    std::vector<uint32_t> reapply;
    auto over_upload = [&](const MemExport& e) {
      for (const VkBufferCopy& region : upload_regions_) {
        if (e.base < region.dstOffset + region.size && region.dstOffset < uint64_t(e.base) + e.bytes) return true;
      }
      return false;
    };
    if (staged && memexport_apply_pipeline_ && memexport_unlanded_.load(std::memory_order_acquire)) {
      land.lock();
      uint64_t dispatches = 0;
      std::lock_guard lock(done_mutex_);
      for (uint32_t i : in_flight_) {
        const Batch& other = batches_[i];
        if (other.memexport_landed || other.memexport_logs.empty()) continue;
        if (std::none_of(other.memexport_ranges.begin(), other.memexport_ranges.end(), over_upload)) continue;
        reapply.push_back(i);
        for (const LoggedExport& e : other.memexport_logs) dispatches += uint64_t(e.stride) * upload_regions_.size();
      }
      if (dispatches > 1024) reapply.clear(), land.unlock();
    }
    if (!land.owns_lock()) {
      for (const VkBufferCopy& region : upload_regions_) {
        LandMemExports(uint32_t(region.dstOffset), uint32_t(region.dstOffset + region.size));
      }
    }
    if (!staged && !shared_memory_imported_) {
      Fail("guest memory staging buffer");  // nothing else to copy from: these pages stay as they were
      upload_regions_.clear();
    }
    if (staged) {
      Timer staging_timer(stats_.ns_guest_upload_staging);
      VkDeviceSize at = 0;
      for (VkBufferCopy& region : upload_regions_) {
        std::memcpy(static_cast<uint8_t*>(b.guest_staging.mapped) + at, physical_ + region.srcOffset, region.size);
        region.srcOffset = at;
        at += region.size;
      }
    }
    if (land.owns_lock()) land.unlock();
    b.captured = staged;
    if (!upload_regions_.empty()) {
      f.vkCmdCopyBuffer(b.upload_cb, staged ? b.guest_staging.buffer : shared_memory_.buffer, vram_guest_.buffer,
                        uint32_t(upload_regions_.size()), upload_regions_.data());
    }
    if (!reapply.empty() && !upload_regions_.empty()) ApplyMemExportLogs(b.upload_cb, reapply);
    if (timestamps_) f.vkCmdWriteTimestamp2(b.upload_cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, timestamps_, stamp + 1);
    f.vkEndCommandBuffer(b.upload_cb);
    for (const VkBufferCopy& region : upload_regions_) stats_.guest_upload_bytes += region.size;
    upload = true;
  }
  // This batch's copies are recorded: none of them is the next batch's. A batch that reads no guest memory skips
  // building the list above, and it copied this one again, its sources by then offsets into this batch's staging
  // buffer: the first megabytes of guest memory (zeros) landed over pages marked current, which were never copied
  // again (Mirror's Edge's skyline drawn black and without its sky, 4 MB of its level meshes zero in video memory).
  upload_regions_.clear();
  if (Diagnosing()) stats_.ns_flush_upload += ClockNs(ClockNow() - flush_upload_start);
  if (textures_) textures_->TakeStaging(b.staging);  // the batch's uploads read them
  b.uploaded = upload;
  submission.upload = upload;
  b.frame = card_frames_.Submitted();
  {
    // Not done from its last use: the submission thread may look at it (TakeReleased) before it is listed below.
    std::lock_guard lock(done_mutex_);
    b.submitted = b.released = b.done = false;
    submitted_unlisted_ = int32_t(submitted);
  }
  if (submitter_.joinable()) {
    // Submitted by its thread, once its render passes' chunks are recorded: no wait for them here.
    {
      std::lock_guard lock(submit_mutex_);
      to_submit_.push_back(submitted);
    }
    submit_cv_.notify_one();
  } else {
    Submit(submitted);
  }
  batch_open_ = false;
  {
    std::lock_guard lock(done_mutex_);
    in_flight_.push_back(submitted);
    last_submitted_ = int32_t(submitted);
    if (submitted_unlisted_ == int32_t(submitted)) submitted_unlisted_ = -1;
  }
  work_cv_.notify_one();
  if (!shared_memory_imported_ && !vram_guest_on_) WaitBatch(submitted);  // the mirror is rewritten for the next batch
  // The next batch: the oldest of the ring, once the GPU has run it; what it used is free again.
  current_ = (current_ + 1) % kBatches;
  {
    Timer wait_timer(stats_.ns_flush_wait);
    WaitBatch(current_, sys::WaitCause::kFreeBatch);
  }
  Batch& next = batch();
  Timer reset_timer(stats_.ns_flush_reset);
  SizeBatchRings(next);
  f.vkResetFences(d, 1, &next.fence);
  for (auto& task : submissions_[current_].spent) spare_tasks_.push_back(std::move(task));
  submissions_[current_].spent.clear();
  // The recording threads' command buffers for this batch are free again (every chunk of it was recorded before its
  // submission).
  for (auto& w : workers_) {
    if (w->used[current_]) f.vkResetCommandPool(d, w->pools[current_], 0);
    w->used[current_] = 0;
    for (VkDescriptorPool pool : w->retired_set_pools[current_]) {
      f.vkResetDescriptorPool(d, pool, 0);
      w->spare_set_pools[current_].push_back(pool);
    }
    w->retired_set_pools[current_].clear();
  }
  f.vkResetDescriptorPool(d, next.draw_pool, 0);
  batch_sets_.Clear();
  if (next.depth_pool) f.vkResetDescriptorPool(d, next.depth_pool, 0);
  depth_sets_ = 0;
  constant_head_ = index_head_ = 0;
  for (LastConstants& last : last_constants_) last.valid = false;  // the next batch has its own buffer
  draw_sets_ = draw_images_ = draw_samplers_ = 0;
  ++stats_.flushes;
  stats_.ns_draw_indices += ns_record_indices_.exchange(0, std::memory_order_relaxed);
  stats_.draw_index_bytes += record_index_bytes_.exchange(0, std::memory_order_relaxed);
  stats_.draw_index_draws += record_index_draws_.exchange(0, std::memory_order_relaxed);
}

void VulkanRenderer::WhenDone(std::function<void()> action) {
  if (batch_open_) {
    // After the draws recorded so far: with the batch that holds them.
    batch().actions.push_back(std::move(action));
    Flush();
    return;
  }
  {
    // Nothing recorded since the last submission: after that one, or now if it has run (after what is still running of
    // the batches before: a later fence lands after an earlier one).
    std::lock_guard lock(done_mutex_);
    if (last_submitted_ >= 0 && !batches_[last_submitted_].done &&
        (!batches_[last_submitted_].released || batches_[last_submitted_].held)) {
      batches_[last_submitted_].actions.push_back(std::move(action));
      return;
    }
    ready_actions_.push_back(std::move(action));
    ++actions_queued_;
  }
  RunActions(false);
}

void VulkanRenderer::WaitUntilSeen(uint32_t value) {
  uint32_t i = 0;
  while (i + 1 < RendererStats::kWaitUntilValues && stats_.wait_until[i].count && stats_.wait_until[i].value != value) ++i;
  RendererStats::WaitUntil& w = stats_.wait_until[i];
  if (!w.count) w.value = value;
  const bool on_its_way = small_copy_serial_ > written_serial_.load(std::memory_order_acquire);
  ++w.count;
  w.on_its_way += on_its_way;
  w.kept += small_copy_kept_;
  asked_serial_ = on_its_way ? small_copy_serial_ : 0;
  asked_kept_ = small_copy_kept_ || (asked_kept_ && !asked_signals_);  // two writes in a row: the signal is both's
  asked_signals_ = 0;
  small_copy_kept_ = false;
}

void VulkanRenderer::SignalSeen(Signal signal, bool after_draws) {
  const uint32_t kind = uint32_t(signal);
  if (asked_signals_ & (1u << kind)) return;
  asked_signals_ |= 1u << kind;
  if (asked_kept_) ++stats_.kept_signals[kind];
  if (!asked_serial_) return;
  auto count = [this, kind, serial = asked_serial_] {
    if (serial > written_serial_.load(std::memory_order_acquire)) {
      std::atomic_ref<uint32_t>(stats_.early_signals[kind]).fetch_add(1, std::memory_order_relaxed);
    }
  };
  if (after_draws) {
    WhenDone(count);  // where the signal itself runs
  } else {
    count();
  }
}

std::string WaitUntilReport(const RendererStats& now, const RendererStats& before, double frames) {
  std::string line = "Any360: waits asked of the GPU (WAIT_UNTIL) per frame:";
  char text[200];
  bool any = false;
  for (uint32_t i = 0; i < RendererStats::kWaitUntilValues; ++i) {
    const RendererStats::WaitUntil& w = now.wait_until[i];
    const RendererStats::WaitUntil& b = before.wait_until[i];
    if (w.count == b.count) continue;
    const bool others = i + 1 == RendererStats::kWaitUntilValues;
    std::snprintf(text, sizeof(text), "%s %s%08X %.2f (small resolve on its way %.2f, kept on the GPU %.2f)", any ? "," : "",
                  others ? "others, the first " : "", w.value, (w.count - b.count) / frames,
                  (w.on_its_way - b.on_its_way) / frames, (w.kept - b.kept) / frames);
    line += text;
    any = true;
  }
  if (!any) return line + " none";
  line += "; then the CPU told before that resolve is in guest memory (a risk, not a read seen), on its way / kept:";
  static const char* const kKinds[] = {"interrupt", "memory write", "fence"};
  for (uint32_t k = 0; k < 3; ++k) {
    std::snprintf(text, sizeof(text), "%s %s %.2f / %.2f", k ? "," : "", kKinds[k],
                  (now.early_signals[k] - before.early_signals[k]) / frames, (now.kept_signals[k] - before.kept_signals[k]) / frames);
    line += text;
  }
  return line;
}

void VulkanRenderer::HoldBatch(Batch& b) {
  std::atomic_ref<uint32_t>(stats_.signals_held).fetch_add(1, std::memory_order_relaxed);
  if (b.held) return;
  b.held = true;
  b.held_since = SteadyNs();
  std::atomic_ref<uint32_t>(stats_.batches_held).fetch_add(1, std::memory_order_relaxed);
}

void VulkanRenderer::WhenCopied(std::function<void()> action, bool after_draws) {
  if (copy_serial_ > landed_serial_.load(std::memory_order_acquire)) {
    if (batch_open_) {
      Batch& b = batch();
      {
        std::lock_guard lock(done_mutex_);
        HoldBatch(b);
      }
      b.actions.push_back(std::move(action));
      copy_serial_ = b.serial;
      Flush();
      return;
    }
    std::lock_guard lock(done_mutex_);
    if (last_submitted_ >= 0 && !batches_[last_submitted_].done) {
      Batch& b = batches_[last_submitted_];
      HoldBatch(b);
      b.actions.push_back(std::move(action));
      copy_serial_ = b.serial;
      return;
    }
  }
  if (after_draws) return WhenDone(std::move(action));
  action();
}

void VulkanRenderer::SignalGiven(Signal signal, bool held) {
  const uint64_t landed = landed_serial_.load(std::memory_order_acquire);
  static const char* const kSignals[] = {"interrupt", "memory write", "fence"};
  std::erase_if(small_copies_, [&](const SmallCopy& c) {
    if (c.written && c.serial <= landed) return true;
    // A fence waits for a depth resolve's write-back, and for every one unless it follows the batch's submission.
    if (c.written && (held || (signal == Signal::kFence && (c.depth || !fences_when_captured_)))) return false;
    if (small_copies_noted_.size() < kSmallCopiesNoted) {
      small_copies_noted_.push_back(c.base);
      char line[192];
      std::snprintf(line, sizeof(line), "Any360: small resolve %ux%u format %u at %08X: %s when the CPU may see the %s after it",
                    c.width, c.height, c.format, c.base,
                    c.written ? "not in guest memory yet" : "kept on the GPU, not written into guest memory,",
                    kSignals[uint32_t(signal)]);
      Note(line);
    }
    return true;
  });
}

std::string FinishStepText(uint32_t step, uint32_t item, uint32_t items, uint64_t call, std::chrono::nanoseconds in_call) {
  static const char* const kSteps[] = {"", "queries", "time stamps", "memexport logs", "write-backs", "staging",
                                       "progress listener", "fences and interrupts", "retired images", "retired views",
                                       "sample pool", "actions' queue"};
  if (!step || step >= std::size(kSteps)) return {};
  std::string text = std::string(" (") + kSteps[step];
  if (step == 5) text += "; " + std::to_string(items) + " buffers";
  if ((step == 8 || step == 9) && items) {
    text += std::string(step == 8 ? "; image " : "; view ") + std::to_string(std::min(item + 1, items)) + " of " +
            std::to_string(items);
  }
  if (call) {
    char age[32];
    std::snprintf(age, sizeof age, " for %.1f s", double(in_call.count()) / 1e9);
    text += "; in " + DestroyText(call) + age;
  } else if (step == 5 || step >= 8) {
    text += "; no destruction call in progress";
  }
  return text + ")";
}

void VulkanRenderer::WaitBatch(uint32_t index, sys::WaitCause cause) {
  std::unique_lock lock(done_mutex_);
  if (batches_[index].done) return;
  const uint64_t ago = card_frames_.current() - batches_[index].frame;
  const sys::WaitScope waits(cause, uint8_t(std::min<uint64_t>(ago, sys::WaitLane::kNoTag)));
  // A wait of more than 5 s is a stall: where the renderer's threads are is reported once (StallLog).
  bool reported = false;
  uint64_t finished = batches_finished_.load();
  int64_t watched = watched_ns_.load();
  while (!done_cv_.wait_for(lock, std::chrono::seconds(5), [&] { return batches_[index].done; })) {
    const uint64_t finished_since = batches_finished_.load() - std::exchange(finished, batches_finished_.load());
    const int64_t watched_since = watched_ns_.load() - std::exchange(watched, watched_ns_.load());
    if (reported || !stall_log_) continue;
    reported = true;
    std::string in_flight;
    for (uint32_t i : in_flight_) {
      const Batch& b = batches_[i];
      in_flight += " " + std::to_string(i) + (b.submitted ? "s" : "") + (b.released ? "r" : "") + (b.done ? "d" : "") +
                   "(" + std::to_string(b.actions.size()) + " actions)";
    }
    static const char* const kCompletePhases[] = {"idle", "waiting for work", "waiting for the submitter",
                                                  "waiting for the fence", "finishing the batch", "running actions",
                                                  "running released actions"};
    static const char* const kSubmitPhases[] = {"idle", "waiting for work", "waiting for recording threads", "submitting"};
    const uint32_t cp = complete_phase_.load(), sp = submit_phase_.load(), step = finish_step_.load();
    const int64_t now = SteadyNs(), watching = watching_since_.load();
    const uint64_t destroying = destroys_.call.load(std::memory_order_acquire);
    const std::string step_text =
        FinishStepText(step, finish_item_.load(), finish_items_.load(), destroying,
                       std::chrono::nanoseconds(destroying ? now - destroys_.since.load() : 0));
    char times[160];
    std::snprintf(times, sizeof times,
                  "; %.1f s in it, %llu batches finished in the last 5 s; page watches %.0f ms of them, a loop or call running for %.1f s",
                  double(now - complete_since_.load()) / 1e9, (unsigned long long)finished_since, double(watched_since) / 1e6,
                  watching ? double(now - watching) / 1e9 : 0.0);
    stall_log_("Any360: renderer stalled 5 s waiting for batch " + std::to_string(index) + "; in flight:" + in_flight +
               "; completion thread " + (cp < 7 ? kCompletePhases[cp] : "?") + step_text +
               " (batch " + std::to_string(complete_batch_.load()) + ")" + times + "; submitter " + (sp < 4 ? kSubmitPhases[sp] : "?") + " (batch " +
               std::to_string(submit_batch_.load()) + ")" +
               (actions_waiting_ ? "; waiting for actions another thread runs" : running_actions_ ? "; an action running" : "") +
               sys::Graphics().DescribeInterrupt());
  }
}

void VulkanRenderer::WaitIdle(sys::WaitCause cause) {
  ++stats_.idle_waits;
  const uint64_t start = Diagnosing() ? ClockNow() : 0;
  for (uint32_t i = 0; i < kBatches; ++i) WaitBatch(i, cause);
  if (start) {
    FlushSite& site = idle_wait_sites_[reinterpret_cast<uintptr_t>(__builtin_return_address(0))];
    ++site.count, site.ns += ClockNs(ClockNow() - start);
  }
}

size_t VulkanRenderer::batches_in_flight() {
  std::lock_guard lock(done_mutex_);
  return in_flight_.size();
}

void VulkanRenderer::ReportCheckpoints() const {
  // The last marker each stage passed: the draw after the earliest of them is where the GPU stopped.
  if (!device_.checkpoints()) {
    stall_log_("Any360: no GPU checkpoints (ANY360_GPU_CHECKPOINTS=1 with VK_NV_device_diagnostic_checkpoints or "
               "VK_AMD_buffer_marker)");
    return;
  }
  const auto passed = device_.QueueCheckpoints();
  if (passed.empty()) stall_log_("Any360: the queue reports no checkpoint passed");
  std::lock_guard marks_lock(checkpoints_mutex_);
  for (const auto& [stage, marker] : passed) {
    const uint32_t batch = uint32_t(marker >> 32), ordinal = uint32_t(marker);
    std::string what = "marker " + std::to_string(marker);
    if (batch >= 1 && batch <= kBatches && ordinal >= 1 && ordinal <= batches_[batch - 1].checkpoints.size()) {
      what = "batch " + std::to_string(batch - 1) + " " + batches_[batch - 1].checkpoints[ordinal - 1] + " (of " +
             std::to_string(batches_[batch - 1].checkpoints.size()) + ")";
    }
    char flags[32];
    std::snprintf(flags, sizeof flags, "stage %08X", unsigned(stage));
    stall_log_("Any360: last GPU checkpoint passed at " + std::string(flags) + ": " + what);
  }
}

void VulkanRenderer::Complete() {
  WatchDestroys(&destroys_);
  for (;;) {
    uint32_t index;
    {
      CompleteAt(1);
      std::unique_lock lock(done_mutex_);
      work_cv_.wait(lock, [&] { return stopping_ || !in_flight_.empty(); });
      if (in_flight_.empty()) return;
      index = in_flight_.front();
    }
    complete_batch_ = index;
    Batch& b = batches_[index];
    // Not before the submitter thread has submitted it: a fence must not be waited on while vkQueueSubmit uses it.
    if (submitter_.joinable()) {
      CompleteAt(2);
      std::unique_lock lock(submit_mutex_);
      submitted_cv_.wait(lock, [&] {
        return !(submitting_ && submitting_index_ == index) &&
               std::find(to_submit_.begin(), to_submit_.end(), index) == to_submit_.end();
      });
    }
    CompleteAt(3);
    // SetCompletionDelay: held until that long after its submission, as a GPU that far behind would be.
    if (completion_delay_.count()) std::this_thread::sleep_until(submitted_at_[index] + completion_delay_);
    // A batch the GPU has not finished after a second (the driver resets the GPU at two): its shaders are reported.
    const VkResult first_wait = device_.fn().vkWaitForFences(device_.device(), 1, &b.fence, VK_TRUE, 1000000000ull);
    NoteGpuFailure("vkWaitForFences", first_wait);
    if (first_wait == VK_TIMEOUT) {
      if (stall_log_) {
        std::string shaders;
        for (const auto& [vs, ps] : b.shader_pairs) {
          char pair[48];
          std::snprintf(pair, sizeof pair, " %016llX/%016llX", (unsigned long long)vs, (unsigned long long)ps);
          shaders += pair;
        }
        stall_log_("Any360: batch " + std::to_string(index) + " not finished by the GPU after 1 s; " +
                   std::to_string(b.memexport_dispatches) + " memexport dispatches; its shaders (vertex/pixel):" + shaders);
        if (device_.buffer_markers()) ReportCheckpoints();
      }
      // A driver may report a lost device's fences as signalled: the checkpoints are read whatever the wait says.
      const VkResult waited = device_.fn().vkWaitForFences(device_.device(), 1, &b.fence, VK_TRUE, UINT64_MAX);
      NoteGpuFailure("vkWaitForFences", waited);
      if (stall_log_) {
        stall_log_("Any360: batch " + std::to_string(index) + " ended its wait with VkResult " + std::to_string(int(waited)));
        ReportCheckpoints();
      }
    }
    b.signalled = std::chrono::steady_clock::now();
    CompleteAt(4, 1);
    FinishBatch(b);
    ++batches_finished_;
    CompleteAt(5);
    // Queries ended after its submission, and actions WhenDone attached while these ran, until none is left: then the
    // batch is done.
    std::vector<Batch::Query> late;
    for (;;) {
      {
        std::lock_guard lock(done_mutex_);
        if (b.actions.empty() && b.late_queries.empty()) {
          b.done = true;
          if (b.held) std::atomic_ref<uint64_t>(stats_.held_ns).fetch_add(uint64_t(SteadyNs() - b.held_since), std::memory_order_relaxed);
          b.held = false;
          landed_serial_.store(b.serial, std::memory_order_release);
          in_flight_.pop_front();
          TakeReleased();  // the captured batches that waited behind this one
          break;
        }
        late.swap(b.late_queries);
        QueueActions(b.actions);
      }
      for (const Batch::Query& query : late) WriteQuery(query, submitted_at_[index], b.signalled);
      if (!late.empty() && progress_listener_) progress_listener_();
      late.clear();
      RunActions(true);
    }
    CompleteAt(6);
    RunActions(true);  // the batches released after it
    CompleteAt(0);
    done_cv_.notify_all();
  }
}

void VulkanRenderer::OcclusionQuery(bool end, uint32_t address) {
  query_chain_ = UINT32_MAX;
  if (!end) {
    query_open_ = true;  // a begin without an end replaces the open query
    query_parts_.clear();
    return;
  }
  Batch::Query query{address, {}, std::chrono::steady_clock::now()};
  if (query_open_) query.parts.swap(query_parts_);
  query_open_ = false;
  if (batch_open_) {
    batch().queries.push_back(std::move(query));  // with the batch that holds its last draws
  } else {
    // Its draws, if any, are in batches submitted already: once the last of them has run. Not through WhenDone, whose
    // actions run at a captured batch's submission (fences_when_captured): the counts read there were not ready yet
    // and a visible object was answered with 0 samples.
    {
      std::lock_guard lock(done_mutex_);
      if (last_submitted_ >= 0 && !batches_[last_submitted_].done) {
        batches_[last_submitted_].late_queries.push_back(std::move(query));
        return;
      }
    }
    const auto now = std::chrono::steady_clock::now();
    WriteQuery(query, now, now);
    if (progress_listener_) progress_listener_();
  }
}

void VulkanRenderer::WriteQuery(const Batch::Query& query, std::chrono::steady_clock::time_point submitted,
                                std::chrono::steady_clock::time_point signalled) {
  uint64_t samples = 0;
  for (uint32_t part : query.parts) {
    uint64_t count = 0;
    if (device_.fn().vkGetQueryPoolResults(device_.device(), query_pool_, part, 1, sizeof(count), &count, sizeof(count),
                                           VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
      samples += count;
    }
  }
  // Guest samples: the host draws scale x scale pixels a guest pixel, and its MSAA counts each sample.
  samples /= uint64_t(scale_) * scale_ * std::max(1u, msaa_);
  // The counts as D3D lays them out (Total, ZFail, ZPass, StencilFail; A and B each), in host order as the
  // reference writes them; ZFail and the rest zero.
  uint32_t counts[8] = {};
  counts[0] = counts[4] = uint32_t(std::min<uint64_t>(samples, UINT32_MAX));
  if (uint64_t(query.address) + sizeof(counts) <= mirror_bytes_) {
    AuditWrite("occlusion query", query.address, uint32_t(query.address + sizeof(counts)));
    std::memcpy(physical_ + query.address, counts, sizeof(counts));
    GuestMemoryWritten(query.address, query.address + uint32_t(sizeof(counts)));
  }
  const auto written = std::chrono::steady_clock::now();
  const auto us = [](std::chrono::steady_clock::duration d) {
    return uint32_t(std::clamp<int64_t>(std::chrono::duration_cast<std::chrono::microseconds>(d).count(), 0, UINT32_MAX));
  };
  const QueryTiming timing{us(written - query.ended), us(submitted - query.ended), us(signalled - submitted),
                           us(written - signalled)};
  std::lock_guard lock(query_latency_mutex_);
  if (query_latency_us_.size() < kQueryLatencies) {
    query_latency_us_.push_back(timing);
  } else {
    ++query_latency_dropped_;
  }
}

void VulkanRenderer::TakeQueryTimings(std::vector<QueryTiming>& out, uint64_t& dropped) {
  out.clear();
  std::lock_guard lock(query_latency_mutex_);
  out.swap(query_latency_us_);
  dropped = query_latency_dropped_;
  query_latency_dropped_ = 0;
}

void VulkanRenderer::TakeQueryLatencies(std::vector<uint32_t>& out, uint64_t& dropped) {
  std::vector<QueryTiming> timings;
  TakeQueryTimings(timings, dropped);
  out.resize(timings.size());
  for (size_t i = 0; i < timings.size(); ++i) out[i] = timings[i].total;
}

void VulkanRenderer::GpuMark(Batch& b, VkCommandBuffer cb, GpuKind kind) {
  if (device_.checkpoints()) {
    // ANY360_GPU_CHECKPOINTS: the batch's other work (resolves, copies, write-backs, memexports, the passes' ends)
    // marked too, so a lost device that stopped after a batch's last draw says in which of it.
    static constexpr const char* kKindNames[kGpuKinds] = {"other work", "draws", "a resolve", "a sample resolve",
                                                          "a depth resolve", "texture copies", "a write-back",
                                                          "2x layer copies", "a memexport"};
    std::lock_guard marks_lock(checkpoints_mutex_);
    b.checkpoints.push_back("checkpoint " + std::to_string(b.checkpoints.size()) + ", before " + kKindNames[kind]);
    device_.SetCheckpoint(cb, (uint64_t(&b - batches_.data() + 1) << 32) | uint64_t(b.checkpoints.size()));
  }
  if (!gpu_marks_) return;
  const uint32_t n = b.marks.fetch_add(1, std::memory_order_relaxed);
  if (n >= kGpuMarks) return;  // the rest of the batch counted with the last kind
  b.mark_kinds[n] = kind;
  b.mark_tags[n] = kind == kGpuDraws ? 0 : gpu_tag_;
  device_.fn().vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, gpu_marks_,
                                    kGpuMarks * uint32_t(&b - batches_.data()) + n);
}

void VulkanRenderer::FinishBatch(Batch& b) {
  const uint32_t index = uint32_t(&b - batches_.data());
  for (const Batch::Query& query : b.queries) WriteQuery(query, submitted_at_[index], b.signalled);
  // A batch released at its submission has already run its fences' actions: what waits on the counts wakes here.
  if (!b.queries.empty() && progress_listener_) {
    CompleteAt(4, 6);
    progress_listener_();
  }
  b.queries.clear();
  stats_.ns_gpu_latency += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                        std::chrono::steady_clock::now() - submitted_at_[index]).count());
  CardFrames::Times card;
  bool timed = false;
  CompleteAt(4, 2);
  if (timestamps_) {
    const double period = device_.properties().limits.timestampPeriod;
    uint64_t stamps[4] = {};
    if (device_.fn().vkGetQueryPoolResults(device_.device(), timestamps_, 4 * index, 2, 16, stamps, 8,
                                           VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && stamps[1] > stamps[0]) {
      card.total = int64_t(double(stamps[1] - stamps[0]) * period), timed = true;
      stats_.ns_gpu += uint64_t(card.total);
    }
    // The batch's time by kind: its marks in the order they ran (by time stamp), each interval to the kind that
    // started it, the last until the batch's end.
    const uint32_t marks = std::min(b.marks.load(), kGpuMarks);
    if (gpu_marks_ && marks && stamps[1] > stamps[0]) {
      std::vector<uint64_t> values(marks);
      if (device_.fn().vkGetQueryPoolResults(device_.device(), gpu_marks_, kGpuMarks * index, marks, marks * 8,
                                             values.data(), 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        std::vector<std::pair<uint64_t, uint8_t>> order(marks);
        std::vector<std::pair<uint64_t, uint16_t>> tagged;
        for (uint32_t i = 0; i < marks; ++i) {
          order[i] = {values[i], b.mark_kinds[i]};
          if (resolve_timing_) tagged.push_back({values[i], b.mark_tags[i]});
        }
        std::sort(order.begin(), order.end());
        for (uint32_t i = 0; i < marks; ++i) {
          const uint64_t end = i + 1 < marks ? order[i + 1].first : stamps[1];
          if (end <= order[i].first) continue;
          const uint64_t ns = uint64_t(double(end - order[i].first) * period);
          stats_.ns_gpu_kind[order[i].second] += ns;
          card.kind[order[i].second] += int64_t(ns);
        }
        if (!tagged.empty()) {
          std::sort(tagged.begin(), tagged.end());
          std::lock_guard lock(gpu_tag_mutex_);
          for (size_t i = 0; i < tagged.size(); ++i) {
            const uint64_t end = i + 1 < tagged.size() ? tagged[i + 1].first : stamps[1];
            if (!tagged[i].second || end <= tagged[i].first) continue;
            if (gpu_tag_ns_.size() <= tagged[i].second) gpu_tag_ns_.resize(tagged[i].second + 1);
            gpu_tag_ns_[tagged[i].second] += uint64_t(double(end - tagged[i].first) * period);
          }
        }
        // ANY360_DRAW_TIMING: each draw's interval, to the next time stamp of any kind, by its pixel shader.
        const uint32_t draws = uint32_t(b.timing_keys.size());
        std::vector<uint64_t> draw_stamps(draws);
        if (draw_timing_ && draws &&
            device_.fn().vkGetQueryPoolResults(device_.device(), draw_timing_, kDrawTimings * index, draws, draws * 8,
                                               draw_stamps.data(), 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
          // (time, draw index or UINT32_MAX for a mark of other work)
          std::vector<std::pair<uint64_t, uint32_t>> line;
          line.reserve(draws + marks);
          for (uint32_t i = 0; i < draws; ++i) line.push_back({draw_stamps[i], i});
          for (uint32_t i = 0; i < marks; ++i) {
            if (order[i].second != kGpuDraws) line.push_back({order[i].first, UINT32_MAX});
          }
          std::sort(line.begin(), line.end());
          std::lock_guard lock(shader_times_mutex_);
          for (size_t i = 0; i < line.size(); ++i) {
            if (line[i].second == UINT32_MAX) continue;
            const uint64_t end = i + 1 < line.size() ? line[i + 1].first : stamps[1];
            ShaderTime& st = shader_times_[b.timing_keys[line[i].second].first];
            st.vertex_hash = b.timing_keys[line[i].second].second;
            ++st.draws;
            st.indices += b.timing_indices[line[i].second];
            if (end > line[i].first) st.ns += uint64_t(double(end - line[i].first) * period);
          }
        }
      }
    }
    // The upload's time when its stamps are valid: both set, in order, before the batch's start.
    if (b.uploaded) {
      ++stats_.gpu_uploads;
      if (device_.fn().vkGetQueryPoolResults(device_.device(), timestamps_, 4 * index + 2, 2, 16, stamps + 2, 8,
                                             VK_QUERY_RESULT_64_BIT) == VK_SUCCESS &&
          stamps[2] && stamps[3] > stamps[2] && stamps[3] <= stamps[0]) {
        card.upload = int64_t(double(stamps[3] - stamps[2]) * period);
        stats_.ns_gpu_upload += uint64_t(card.upload);
      } else {
        ++stats_.gpu_uploads_untimed;
      }
    }
  }
  card_frames_.Finished(b.frame, timed ? &card : nullptr);
  ++stats_.gpu_batches;
  CompleteAt(4, 3);
  FinishMemExportLogs(b);
  CompleteAt(4, 4);
  FinishWriteBacks(b);
  CompleteAt(4, 5, b.staging.size());
  written_serial_.store(b.serial, std::memory_order_release);
  if (textures_) {
    textures_->RecycleStaging(b.staging);  // for later uploads
  } else {
    for (Buffer& staging : b.staging) DestroyBuffer(device_, staging);
    b.staging.clear();
  }
  CompleteAt(4, 8, b.retired.size());
  for (Image& image : b.retired) {
    DestroyImage(device_, image);
    finish_item_.fetch_add(1, std::memory_order_relaxed);
  }
  b.retired.clear();
  CompleteAt(4, 9, b.retired_views.size());
  for (VkImageView view : b.retired_views) {
    DestroyImageView(device_, view);
    finish_item_.fetch_add(1, std::memory_order_relaxed);
  }
  b.retired_views.clear();
  CompleteAt(4, 10);
  if (!b.spare_samples.empty()) {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard lock(sample_pool_mutex_);
    for (SpareSamples& spare : b.spare_samples) {
      spare.since = now;
      sample_pool_.push_back(spare);
    }
    b.spare_samples.clear();
  }
  CompleteAt(4, 11);
  {
    std::lock_guard lock(done_mutex_);
    QueueActions(b.actions);
  }
  CompleteAt(4, 7);
  RunActions(true);
}

namespace {
// Resolve registers.
constexpr uint32_t kRbCopyControl = 0x2318, kRbCopyDestBase = 0x2319, kRbCopyDestPitch = 0x231A, kRbCopyDestInfo = 0x231B,
                   kRbDepthClear = 0x231D, kRbColorClear = 0x231E, kRbColorClearLo = 0x231F;

}  // namespace

bool VulkanRenderer::ResolveDepth(Surface& surface, bool float24, int32_t x0, int32_t y0, uint32_t width, uint32_t height,
                                  uint32_t sample_x, uint32_t sample_y, uint32_t sample, uint32_t dest_base,
                                  uint32_t dest_pitch, uint32_t dest_endian, uint32_t dest_format, bool d3d_centres) {
  // The EDRAM depth word as the title reads it back: depth (24-bit unorm, or float24 for D24FS8) << 8 | stencil,
  // into a 32-bit destination format (k_8_8_8_8, k_24_8, k_24_8_FLOAT, k_32_FLOAT), endian-swapped and tiled.
  if (dest_format != 6 && dest_format != 22 && dest_format != 23 && dest_format != 36) {
    return Fail("depth resolve to format " + std::to_string(dest_format) + " (not yet)");
  }
  const Functions& f = device_.fn();
  // The samples of the rectangle are read back; the sample's position in its pixel: bit 0 down, bit 1 right.
  const uint32_t samples_wide = width * sample_x, samples_high = height * sample_y;
  // `sample_x` / `sample_y`: host pixels a guest pixel; a sample is scale x scale of them (its top-left one taken,
  // or with D3D's pixel centres the one `scale / 2` down and right: ResolveDepthOnGpu).
  const uint32_t centre = d3d_centres ? scale_ / 2 : 0;
  const uint32_t offset_x = (sample_x > scale_ ? sample >> 1 : 0) * scale_ + centre,
                 offset_y = (sample_y > scale_ ? sample & 1 : 0) * scale_ + centre;
  const VkDeviceSize depth_bytes = VkDeviceSize(samples_wide) * samples_high * 4;
  Buffer readback;
  if (!AcquireReadback(depth_bytes + VkDeviceSize(samples_wide) * samples_high, readback)) {
    return Fail("resolve readback buffer");
  }
  const bool ok = device_.Submit([&](VkCommandBuffer cb) {
    ResolveSamples(cb, surface, x0 * int32_t(sample_x), y0 * int32_t(sample_y),
                   (x0 + int32_t(width)) * int32_t(sample_x), (y0 + int32_t(height)) * int32_t(sample_y));
    Transition(cb, surface.image, surface.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
               VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    VkBufferImageCopy regions[2]{};
    regions[0].imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    regions[0].imageOffset = {x0 * int32_t(sample_x), y0 * int32_t(sample_y), 0};
    regions[0].imageExtent = {samples_wide, samples_high, 1};
    regions[1] = regions[0];
    regions[1].bufferOffset = depth_bytes;
    regions[1].imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
    f.vkCmdCopyImageToBuffer(cb, surface.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 2, regions);
  });
  if (ok) {
    const uint8_t* depth = static_cast<const uint8_t*>(readback.mapped);
    const uint8_t* stencil = depth + depth_bytes;
    // D24_UNORM_S8_UINT reads back as 32-bit words with the depth in the low 24 bits; D32_SFLOAT_S8_UINT as floats.
    const bool unorm24 = surface.image.format == VK_FORMAT_D24_UNORM_S8_UINT;
    for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
        const size_t i = size_t(y * sample_y + offset_y) * samples_wide + x * sample_x + offset_x;
        uint32_t raw;
        std::memcpy(&raw, depth + i * 4, 4);
        const float value = unorm24 ? float(raw & 0xFFFFFF) / float(0xFFFFFF) : std::bit_cast<float>(raw);
        const uint32_t guest = float24 ? FloatTo20e4(value)
                                       : (unorm24 ? raw & 0xFFFFFF
                                                  : uint32_t(std::lround(std::clamp(value, 0.0f, 1.0f) * float(0xFFFFFF))));
        const uint32_t word = GpuSwap(guest << 8 | stencil[i], Endian(dest_endian <= 3 ? dest_endian : 0));
        const uint32_t address =
            dest_base + uint32_t(TiledOffset2D(int32_t(uint32_t(x0) + x), int32_t(uint32_t(y0) + y), dest_pitch, 2));
        if (address + 4 <= mirror_bytes_) std::memcpy(physical_ + address, &word, 4);
      }
    }
  }
  ReleaseReadback(readback);
  return ok ? true : Fail("depth resolve copy");
}

bool VulkanRenderer::ResolveOnGpu(Surface& surface, int32_t x0, int32_t y0, uint32_t width, uint32_t height,
                                  uint32_t sample_x, uint32_t sample_y, uint32_t dest_base, uint32_t dest_pitch,
                                  uint32_t dest_endian, VkFormat format, int32_t dest_dx, int32_t dest_dy,
                                  bool fill_half_pixel, int32_t bias, bool swap_red_blue, int32_t one_sample) {
  const Functions& f = device_.fn();
  // The destination's texels: the source's coordinates, moved by dest_dx/dest_dy within a containing resolve.
  // Within the source surface (its pixels: samples x scale a guest pixel).
  const int32_t surface_w = int32_t(surface.image.width / (sample_x * scale_));
  const int32_t surface_h = int32_t(surface.image.height / (sample_y * scale_));
  if (x0 < 0 || y0 < 0 || x0 >= surface_w || y0 >= surface_h) return Fail("resolve outside its surface");
  width = std::min<uint32_t>(width, uint32_t(surface_w - x0));
  height = std::min<uint32_t>(height, uint32_t(surface_h - y0));
  const int32_t dx0 = x0 + dest_dx, dy0 = y0 + dest_dy;
  const uint32_t pitch = (dest_pitch + 31) & ~31u;
  // Within the destination's pitch (the image is that wide).
  if (dx0 < 0 || dy0 < 0 || uint32_t(dx0) >= pitch) return Fail("resolve outside its destination");
  width = std::min<uint32_t>(width, pitch - uint32_t(dx0));
  // As many rows as resolved (textures sample the image in place when it is exactly theirs; a texture reaching to
  // the end of the 32-row tile is copied with zeros there).
  const uint32_t rows = uint32_t(dy0) + height;
  Resolved& r = resolved_[dest_base];
  // Scaled as the surface is: textures copied from it keep the resolution.
  const int32_t s = int32_t(scale_);
  if (r.image.image && r.scale != scale_) {
    Record();
    RetireResolveImage(r.image);  // another scale (a depth resolve there before): nothing of it is kept
    r.image = Image{};
    r.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  }
  // Half-float images can take an exponent bias in place (ScaleOnGpu: a storage image).
  // So can k_16_16_16_16 ones, written by the conversion (Fixed16Pass), and the half-float and 8-bit images a
  // k_16_16_16_16 target is converted into the same way.
  // So are k_1_5_5_5 ones (R16_UINT) from a k_8_8_8_8 target, the samples, the bias and the swap with them.
  const bool fixed_source = !surface.key.depth && surface.image.format == VK_FORMAT_R16G16B16A16_SNORM;
  const bool to_1555 = format == VK_FORMAT_R16_UINT;
  // And k_8_8_8_8 ones from a half-float target.
  const bool half_to_8 = !surface.key.depth && surface.image.format == VK_FORMAT_R16G16B16A16_SFLOAT &&
                         format == VK_FORMAT_R8G8B8A8_UNORM;
  // And k_2_10_10_10 ones.
  const bool half_to_10 = !surface.key.depth && surface.image.format == VK_FORMAT_R16G16B16A16_SFLOAT &&
                          format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
  const bool fixed16 = format == VK_FORMAT_R16G16B16A16_UNORM || to_1555 || half_to_8 || half_to_10 ||
                       (fixed_source && (format == VK_FORMAT_R16G16B16A16_SFLOAT || format == VK_FORMAT_R8G8B8A8_UNORM));
  const Fixed16Mode fixed16_mode = to_1555                                   ? (swap_red_blue ? kRgba8To1555Swapped : kRgba8To1555)
                                   : half_to_8                                 ? (swap_red_blue ? kHalfToUnorm8Swapped : kHalfToUnorm8)
                                   : half_to_10                                ? (swap_red_blue ? kHalfToUnorm10Swapped : kHalfToUnorm10)
                                   : format == VK_FORMAT_R16G16B16A16_UNORM    ? kFixed16ToUnorm16
                                   : format == VK_FORMAT_R16G16B16A16_SFLOAT ? kFixed16ToHalf
                                   : swap_red_blue                           ? kFixed16ToUnorm8Swapped
                                                                             : kFixed16ToUnorm8;
  // So can the images a 2x surface drawn as views is resolved into straight from its layers (below).
  const bool views_candidate =
      views_resolve_ && surface.views.image && !surface.key.depth && !fixed_source && !half_to_8 && !half_to_10 &&
      sample_x == 1 && sample_y == 2 && one_sample < 0;
  const bool views_format = views_candidate && ViewsResolveFormat(format);
  const VkImageUsageFlags storage =
      format == VK_FORMAT_R16G16B16A16_SFLOAT || fixed16 || views_format ? VK_IMAGE_USAGE_STORAGE_BIT : 0;
  if (!EnsureResolveImage(r, format, pitch * scale_, rows * scale_,
                          VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                              storage)) {
    if (r.stencil.image) batch().retired.push_back(r.stencil);
    resolved_.erase(dest_base);
    return Fail("resolve image");
  }
  // An exponent bias takes a set from the batch's depth pool: a full pool is reset by a flush, before this resolve
  // records anything (a flush in the middle left the rest recorded into a command buffer already submitted: Mirror's
  // Edge's renderer hung a few frames in, its HDR resolves no longer each flushing on the CPU path).
  // A guest 2x surface drawn as views whose layers hold the rectangle (none of its rows written outside them since
  // they last matched): each host texel's two samples averaged straight from the layers, the bias with them, in one
  // compute pass; the layers are not copied into the rows (a transpose of every texel), nor blitted and scaled after.
  // The destination takes storage writes: half-float, or another float or normalized format that takes them
  // (ViewsResolveFormat), when its image was made with them; any other copies through the rows as before.
  const int32_t rows_top = y0 * 2 * s, rows_bottom = (y0 + int32_t(height)) * 2 * s;
  const bool any_format = format != VK_FORMAT_R16G16B16A16_SFLOAT;
  const bool from_views = views_format && (r.image.usage & VK_IMAGE_USAGE_STORAGE_BIT) &&
                          !(surface.StaleViews() && surface.views_stale[0] < rows_bottom && surface.views_stale[1] > rows_top);
  if (from_views && !ViewsResolvePass(any_format)) return false;
  // One sample of such a surface (a guest resolve that copies sample 0 or 1, not their average): that sample's layer
  // holds it at the destination's own rows, blitted as it is (any format a blit takes), with no copy into the rows.
  const bool from_layer = views_resolve_ && !from_views && surface.views.image && !surface.key.depth && !fixed_source &&
                          sample_x == 1 && sample_y == 2 && one_sample >= 0 && !fixed16 &&
                          !(surface.StaleViews() && surface.views_stale[0] < rows_bottom && surface.views_stale[1] > rows_top);
  // A half-float resolve with a bias: the samples averaged and scaled into the destination in one compute pass.
  const bool half_bias = half_bias_one_pass_ && bias && !from_views && !fixed16 && format == VK_FORMAT_R16G16B16A16_SFLOAT;
  if (bias || fixed16 || from_views) {
    if (!from_views && !(fixed16 || half_bias ? Fixed16Pass(half_bias ? kHalfToHalf : fixed16_mode) : ScalePass())) {
      return false;
    }
    if (depth_sets_ >= kDepthSets) Flush();
  }
  // After the draws in the batch: the surface's samples over the rectangle into the destination's texels, one sample
  // copied as it is, or the samples averaged (a linear blit to half the size averages each 2x2 or 1x2 block).
  EndRendering();
  VkCommandBuffer cb = Record();
  GpuMark(batch(), cb, kGpuResolves);
  // A copy of a surface the title draws with one sample: one sample of the host's MSAA too. Averaged, a buffer of
  // data (the ids an outline pass compares) gets values no draw wrote, between those of the surfaces a pixel
  // covers, and the pass finds edges that are not there (lines inside The Simpsons Game's characters).
  if (!from_views && !from_layer) {
    ResolveSamples(cb, surface, x0 * int32_t(sample_x) * s, y0 * int32_t(sample_y) * s,
                   (x0 + int32_t(width)) * int32_t(sample_x) * s, (y0 + int32_t(height)) * int32_t(sample_y) * s,
                   /*one_sample=*/sample_x * sample_y == 1 || one_sample >= 0);
  }
  GpuMark(batch(), cb, kGpuResolves);
  if (from_views) {
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = batch().depth_pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &depth_layout_;
    if (f.vkAllocateDescriptorSets(device_.device(), &alloc, &set) != VK_SUCCESS) return Fail("views resolve set");
    ++depth_sets_;
    const VkDescriptorImageInfo infos[2] = {{VK_NULL_HANDLE, surface.views.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                            {VK_NULL_HANDLE, r.image.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    for (uint32_t i = 0; i < 2; ++i) {
      writes[i].dstSet = set;
      writes[i].dstBinding = i;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      writes[i].pImageInfo = &infos[i];
    }
    f.vkUpdateDescriptorSets(device_.device(), 2, writes, 0, nullptr);
    Transition(cb, surface.views, surface.views_layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT);
    f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, any_format ? views_resolve_any_pipeline_ : views_resolve_pipeline_);
    f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_pipeline_layout_, 0, 1, &set, 0, nullptr);
    // A layer's host rows are the guest pixel rows times the scale, as the destination's.
    struct {
      int32_t source[2], dest[2];
      uint32_t size[2];
      float scale;  // the average's half and 2^bias
      uint32_t second;  // sample 1's layer
    } push{{x0 * s, y0 * s}, {dx0 * s, dy0 * s}, {width * uint32_t(s), height * uint32_t(s)}, std::ldexp(0.5f, bias),
           SampleLayer(1)};
    f.vkCmdPushConstants(cb, depth_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    f.vkCmdDispatch(cb, (width * uint32_t(s) + 7) / 8, (height * uint32_t(s) + 7) / 8, 1);
    // Before what reads the destination next in the same layout (the half-pixel fill's copies).
    VkMemoryBarrier2 written{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    written.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    written.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    written.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    written.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo done{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    done.memoryBarrierCount = 1;
    done.pMemoryBarriers = &written;
    f.vkCmdPipelineBarrier2(cb, &done);
    ++stats_.view_direct_resolves;
  } else if (fixed16 || half_bias) {
    // The samples averaged (and for k_16_16_16_16 converted: the CPU path's words) in a compute pass, the bias with
    // them.
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = batch().depth_pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &depth_layout_;
    if (f.vkAllocateDescriptorSets(device_.device(), &alloc, &set) != VK_SUCCESS) return Fail("fixed16 resolve set");
    ++depth_sets_;
    const VkDescriptorImageInfo infos[2] = {{VK_NULL_HANDLE, surface.image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                            {VK_NULL_HANDLE, r.image.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    for (uint32_t i = 0; i < 2; ++i) {
      writes[i].dstSet = set;
      writes[i].dstBinding = i;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      writes[i].pImageInfo = &infos[i];
    }
    f.vkUpdateDescriptorSets(device_.device(), 2, writes, 0, nullptr);
    Transition(cb, surface.image, surface.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT);
    f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fixed16_pipelines_[half_bias ? kHalfToHalf : fixed16_mode]);
    f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fixed16_pipeline_layout_, 0, 1, &set, 0, nullptr);
    struct {
      int32_t source[2], dest[2];
      uint32_t size[2];
      int32_t pixel[2], scale, samples;
      float bias;
      int32_t first;  // the first sample taken (k_1_5_5_5)
    } push{{x0 * int32_t(sample_x) * s, y0 * int32_t(sample_y) * s},
           {dx0 * s, dy0 * s},
           {width * uint32_t(s), height * uint32_t(s)},
           {int32_t(sample_x) * s, int32_t(sample_y) * s},
           s,
           one_sample >= 0 ? 1 : int32_t(sample_x * sample_y),
           std::ldexp(1.0f, bias),
           std::max(one_sample, 0)};
    if (to_1555) push.bias = std::ldexp(1.0f, bias) / float(push.samples);  // the k_1_5_5_5 pass takes 2^bias / samples
    f.vkCmdPushConstants(cb, fixed16_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    f.vkCmdDispatch(cb, (width * uint32_t(s) + 7) / 8, (height * uint32_t(s) + 7) / 8, 1);
    if (half_bias) {
      ++stats_.half_bias_resolves, ++stats_.resolves_biased_on_gpu;
    } else if (to_1555) {
      ++stats_.resolves_1555_on_gpu;
      if (bias) ++stats_.resolves_biased_on_gpu;
    } else if (half_to_8) {
      ++stats_.resolves_half_to_8_on_gpu;
      if (bias) ++stats_.resolves_biased_on_gpu;
    } else if (half_to_10) {
      ++stats_.resolves_half_to_10_on_gpu;
      if (bias) ++stats_.resolves_biased_on_gpu;
    } else {
      ++stats_.resolves_fixed16_on_gpu;
      if (fixed16_mode != kFixed16ToUnorm16) ++stats_.resolves_fixed16_converted;
    }
  } else if (from_layer) {
    // A layer's host rows are the guest pixel rows times the scale, as the destination's: one region.
    Transition(cb, surface.views, surface.views_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageBlit region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, SampleLayer(uint32_t(one_sample)), 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.srcOffsets[0] = {x0 * s, y0 * s, 0};
    region.srcOffsets[1] = {(x0 + int32_t(width)) * s, (y0 + int32_t(height)) * s, 1};
    region.dstOffsets[0] = {dx0 * s, dy0 * s, 0};
    region.dstOffsets[1] = {(dx0 + int32_t(width)) * s, (dy0 + int32_t(height)) * s, 1};
    f.vkCmdBlitImage(cb, surface.views.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r.image.image,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_NEAREST);
    ++stats_.resolves_one_sample_on_gpu, ++stats_.view_direct_resolves;
  } else {
  Transition(cb, surface.image, surface.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  VkImageBlit region{};
  region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.srcOffsets[0] = {x0 * int32_t(sample_x) * s, y0 * int32_t(sample_y) * s, 0};
  region.srcOffsets[1] = {(x0 + int32_t(width)) * int32_t(sample_x) * s, (y0 + int32_t(height)) * int32_t(sample_y) * s, 1};
  region.dstOffsets[0] = {dx0 * s, dy0 * s, 0};
  region.dstOffsets[1] = {(dx0 + int32_t(width)) * s, (dy0 + int32_t(height)) * s, 1};
  if (one_sample >= 0) {
    // One sample of each pixel: its host rows (a pixel row is the upper sample's rows, then the lower's), a region a
    // pixel row, blitted as they are.
    std::vector<VkImageBlit>& rows_blit = one_sample_regions_;
    rows_blit.resize(height);
    for (uint32_t y = 0; y < height; ++y) {
      VkImageBlit& row = rows_blit[y];
      row = region;
      const int32_t top = ((y0 + int32_t(y)) * 2 + one_sample) * s;
      row.srcOffsets[0].y = top, row.srcOffsets[1].y = top + s;
      row.dstOffsets[0].y = (dy0 + int32_t(y)) * s, row.dstOffsets[1].y = (dy0 + int32_t(y) + 1) * s;
    }
    f.vkCmdBlitImage(cb, surface.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r.image.image,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, height, rows_blit.data(), VK_FILTER_NEAREST);
    ++stats_.resolves_one_sample_on_gpu;
  } else {
  f.vkCmdBlitImage(cb, surface.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r.image.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region,
                   sample_x * sample_y > 1 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
  }
  }
  if (fill_half_pixel && s > 1 && width > 1 && height > 1) {
    // D3D's pixel centres (PA_SU_VTX_CNTL pix_center 0) move the geometry half a guest pixel: scaled, the first host
    // rows and columns of a quad drawn on whole pixels are not covered (a guest pixel's centre is, its first host
    // pixel's is not), and they keep what was there before. As the reference does, the first `scale / 2` host rows
    // and columns at the top and left of the resolved area take the first covered one (a texture read 1:1 from such a
    // pass came back with its first row averaged with the clear colour).
    const int32_t fill = s / 2;
    // The copies read and write what the compute pass just wrote in GENERAL (the transition below records no barrier
    // then), and the scale pass after them (GENERAL too) reads what they wrote.
    const auto barrier = [&](VkPipelineStageFlags2 src_stages, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stages,
                             VkAccessFlags2 dst_access) {
      VkMemoryBarrier2 between{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
      between.srcStageMask = src_stages, between.srcAccessMask = src_access;
      between.dstStageMask = dst_stages, between.dstAccessMask = dst_access;
      VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      dependency.memoryBarrierCount = 1;
      dependency.pMemoryBarriers = &between;
      f.vkCmdPipelineBarrier2(cb, &dependency);
    };
    const bool was_general = r.layout == VK_IMAGE_LAYOUT_GENERAL;
    Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT);
    if (was_general) {
      barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
              VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }
    for (int32_t k = 0; k < fill; ++k) {
      VkImageCopy row{};
      row.srcSubresource = row.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      row.srcOffset = {dx0 * s, dy0 * s + fill, 0};
      row.dstOffset = {dx0 * s, dy0 * s + k, 0};
      row.extent = {width * uint32_t(s), 1, 1};
      f.vkCmdCopyImage(cb, r.image.image, VK_IMAGE_LAYOUT_GENERAL, r.image.image, VK_IMAGE_LAYOUT_GENERAL, 1, &row);
    }
    barrier(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    for (int32_t k = 0; k < fill; ++k) {
      VkImageCopy column{};
      column.srcSubresource = column.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      column.srcOffset = {dx0 * s + fill, dy0 * s, 0};
      column.dstOffset = {dx0 * s + k, dy0 * s, 0};
      column.extent = {1, height * uint32_t(s), 1};
      f.vkCmdCopyImage(cb, r.image.image, VK_IMAGE_LAYOUT_GENERAL, r.image.image, VK_IMAGE_LAYOUT_GENERAL, 1, &column);
    }
    if (bias && !fixed16 && !from_views && !half_bias) {
      barrier(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
              VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    }
  }
  if (bias && !fixed16 && !from_views && !half_bias &&
      !ScaleOnGpu(cb, r.image, r.layout, dx0 * s, dy0 * s, width * uint32_t(s), height * uint32_t(s), bias)) {
    return false;
  }
  Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  // The rectangle to write back: this one, with what earlier ones left unwritten (another player's half).
  uint32_t rx0 = uint32_t(dx0), ry0 = uint32_t(dy0), rx1 = rx0 + width, ry1 = ry0 + height;
  r.last_x = rx0, r.last_y = ry0, r.last_width = width;
  if (r.stale && r.width && r.height) {
    rx0 = std::min(rx0, r.x), ry0 = std::min(ry0, r.y);
    rx1 = std::max(rx1, r.x + r.width), ry1 = std::max(ry1, r.y + r.height);
  }
  // Never beyond the image (a copy out of it loses the device).
  rx1 = std::min(rx1, r.image.width / uint32_t(s)), ry1 = std::min(ry1, r.image.height / uint32_t(s));
  rx0 = std::min(rx0, rx1), ry0 = std::min(ry0, ry1);
  r.pitch = pitch, r.endian = dest_endian, r.x = rx0, r.y = ry0, r.width = rx1 - rx0, r.height = ry1 - ry0;
  r.stale = true;
  r.depth = false;
  r.scale = scale_;
  // Watched: a CPU write into the destination from now on supersedes it (CpuWrote).
  if (guest_watch_) {
    const uint32_t element = ResolveTexelBytes(r.image.format);
    const uint64_t end = uint64_t(dest_base) + uint64_t(pitch) * ((ry1 + 31) & ~31u) * element;
    WatchGuest(dest_base, uint32_t(std::min<uint64_t>(end, mirror_bytes_)));
  }
  TrimResolvesBelow(dest_base);
  if (textures_) {
    TextureCache::GpuSource source{r.image.image, r.image.format, dest_base, pitch, dest_endian, r.image.width,
                                   r.image.height, ++resolve_generation_, false, scale_};
    source.written_rows = ry1;
    textures_->SetGpuSource(source);
  }
  return true;
}

uint16_t VulkanRenderer::GpuTag(const std::string& name) {
  std::lock_guard lock(gpu_tag_mutex_);
  const auto known = std::find(gpu_tag_names_.begin(), gpu_tag_names_.end(), name);
  if (known != gpu_tag_names_.end()) return uint16_t(known - gpu_tag_names_.begin());
  if (gpu_tag_names_.size() >= UINT16_MAX) return 0;
  gpu_tag_names_.push_back(name);
  return uint16_t(gpu_tag_names_.size() - 1);
}

void VulkanRenderer::GpuPart(VkCommandBuffer cb, GpuKind kind, const char* part, bool mark) {
  if (resolve_timing_ && gpu_tag_path_) {
    gpu_tag_ = GpuTag(gpu_tag_names_[gpu_tag_path_] + " |" + part);
  } else if (!mark) {
    return;
  }
  GpuMark(batch(), cb, kind);
}

std::map<std::string, uint64_t> VulkanRenderer::ResolvePathGpuNs() const {
  std::map<std::string, uint64_t> out;
  std::lock_guard lock(gpu_tag_mutex_);
  for (size_t i = 1; i < gpu_tag_ns_.size() && i < gpu_tag_names_.size(); ++i) out[gpu_tag_names_[i]] += gpu_tag_ns_[i];
  return out;
}

void VulkanRenderer::Copy(const uint32_t* regs) {
  Timer resolve_timer(stats_.ns_resolves);
  struct PathTimer {
    uint64_t* ns = nullptr;
    uint64_t start = Diagnosing() ? ClockNow() : 0;
    ~PathTimer() {
      if (ns) *ns += ClockNs(ClockNow() - start);
    }
  } path_timer;
  struct TagEnd {
    uint16_t &tag, &path;
    ~TagEnd() { tag = path = 0; }
  } tag_end{gpu_tag_, gpu_tag_path_};
  ApplyCpuWrites();  // before a new resolve joins an earlier one's rectangle
  WritingGuestMemoryScope writing;  // what a resolve writes into guest memory is not the CPU's
  const Functions& f = device_.fn();
  const uint32_t copy_control = regs[kRbCopyControl];
  const uint32_t source = copy_control & 7, copy_command = (copy_control >> 20) & 3;
  const bool clear_color = (copy_control >> 8) & 1, clear_depth = (copy_control >> 9) & 1;
  if (copy_command > 1) {
    Fail("resolve copy command " + std::to_string(copy_command) + " (not yet)");
    return;
  }
  if (source < 4 && !clear_color && !clear_depth && !ResolvableFormat((regs[kRbCopyDestInfo] >> 7) & 0x3F)) {
    ++stats_.resolves;
    ++stats_.resolves_not_written;
    return;
  }
  // An MSAA source is drawn as its samples (see Draw): the rectangle is in pixels, the surface in samples.
  const uint32_t surface_info = regs[kRbSurfaceInfo];
  const uint32_t msaa = (surface_info >> 16) & 3;
  if (msaa > 2) {
    Fail("MSAA mode 3");
    return;
  }
  const uint32_t sample_x = msaa == 2 ? 2 : 1, sample_y = msaa ? 2 : 1;
  const uint32_t pitch = surface_info & 0x3FFF;

  // The rectangle: the copy draw's three vertices (vertex fetch constant 0, float2 window coordinates), with the
  // D3D half-pixel offset, in 24.8 fixed point, within the scissor, aligned to 8 pixels (as the reference does).
  const uint32_t fetch0 = regs[reg::kFetchConstants], fetch1 = regs[reg::kFetchConstants + 1];
  if ((fetch0 & 3) != 3 || ((fetch1 >> 2) & 0xFFFFFF) != 6) {
    Fail("resolve vertex buffer format");
    return;
  }
  const uint32_t vertex_address = fetch0 & 0x1FFFFFFC;
  if (vertex_address + 24 > mirror_bytes_) {
    Fail("resolve vertices outside the mirrored memory");
    return;
  }
  const float half_pixel = ((regs[kPaSuVtxCntl] & 1) == 0) ? 0.5f : 0.0f;  // pix_center: D3D zero
  int32_t fixed[6];
  for (uint32_t i = 0; i < 6; ++i) {
    uint32_t bits;
    std::memcpy(&bits, physical_ + vertex_address + 4 * i, 4);
    const float value = std::bit_cast<float>(GpuSwap(bits, Endian(fetch1 & 3))) + half_pixel;
    fixed[i] = int32_t(std::lround(value * 256.0f));
  }
  int32_t x0 = (std::min({fixed[0], fixed[2], fixed[4]}) + 127) >> 8, y0 = (std::min({fixed[1], fixed[3], fixed[5]}) + 127) >> 8;
  int32_t x1 = (std::max({fixed[0], fixed[2], fixed[4]}) + 127) >> 8, y1 = (std::max({fixed[1], fixed[3], fixed[5]}) + 127) >> 8;
  const uint32_t window_offset = regs[kPaScWindowOffset];
  if ((regs[kPaSuScModeCntl] >> 16) & 1) {
    const int32_t ox = int32_t(window_offset << 17) >> 17, oy = int32_t(window_offset << 1) >> 17;
    x0 += ox, x1 += ox, y0 += oy, y1 += oy;
  }
  // The scissor with the window offset applied to it unless window_offset_disable (as the reference does): a screen
  // resolved in bands (Test Drive Unlimited's second band, drawn with a window offset of -360 rows) otherwise keeps
  // only the rows where the unmoved scissor and the moved rectangle overlap.
  const uint32_t window_tl = regs[kPaScWindowScissorTl], window_br = regs[kPaScWindowScissorBr];
  int32_t wl = int32_t(window_tl & 0x3FFF), wt = int32_t((window_tl >> 16) & 0x3FFF);
  int32_t wr = int32_t(window_br & 0x3FFF), wb = int32_t((window_br >> 16) & 0x3FFF);
  if (!(window_tl >> 31)) {
    const int32_t ox = int32_t(window_offset << 17) >> 17, oy = int32_t(window_offset << 1) >> 17;
    wl += ox, wr += ox, wt += oy, wb += oy;
  }
  const int32_t sl = std::max({wl, int32_t(regs[kPaScScreenScissorTl] & 0x7FFF), 0});
  const int32_t st = std::max({wt, int32_t((regs[kPaScScreenScissorTl] >> 16) & 0x7FFF), 0});
  const int32_t sr = std::min(wr, int32_t(regs[kPaScScreenScissorBr] & 0x7FFF));
  const int32_t sb = std::min(wb, int32_t((regs[kPaScScreenScissorBr] >> 16) & 0x7FFF));
  x0 = std::clamp(x0, sl, std::max(sl, sr)), x1 = std::clamp(x1, sl, std::max(sl, sr));
  y0 = std::clamp(y0, st, std::max(st, sb)), y1 = std::clamp(y1, st, std::max(st, sb));
  x0 &= ~7, y0 &= ~7, x1 = (x1 + 7) & ~7, y1 = (y1 + 7) & ~7;
  x1 = std::min(x1, int32_t(pitch & ~7u));
  if (x0 >= x1 || y0 >= y1) {
    ++stats_.resolves;
    ++stats_.resolves_empty;
    return;
  }

  // The source surface and the targets the resolve clears.
  const bool is_depth = source >= 4;
  const uint32_t color_info = is_depth ? 0 : regs[kRbColorInfo[source]];
  const uint32_t depth_info = regs[kRbDepthInfo];
  const SurfaceKey source_key = is_depth ? SurfaceKey{depth_info & 0xFFF, pitch * sample_x, (depth_info >> 16) & 1, 1}
                                         : SurfaceKey{color_info & 0xFFF, pitch * sample_x, (color_info >> 16) & 0xF, 0};
  Surface* surface = GetSurface(source_key);
  if (!surface) {
    Fail("resolve source surface");
    return;
  }
  SyncAliases(*surface, 0, 0, y1 * int32_t(sample_y * scale_));  // what was drawn over the same EDRAM at another base
  // Host pixels a guest pixel (samples, each scale x scale pixels).
  const uint32_t host_x = sample_x * scale_, host_y = sample_y * scale_;
  if (x0 >= int32_t(surface->image.width / host_x) || y0 >= int32_t(surface->image.height / host_y)) {
    Fail("resolve region outside the source surface");
    return;
  }
  const uint32_t width = uint32_t(std::min<int32_t>(x1, int32_t(surface->image.width / host_x)) - x0);
  const uint32_t height = uint32_t(std::min<int32_t>(y1, int32_t(surface->image.height / host_y)) - y0);
  // The samples the copy takes of each pixel (RB_COPY_CONTROL copy_sample_select: 0-3 one sample, 4 samples 0 and 1,
  // 5 samples 2 and 3, 6 all four), made valid for the sample count as the reference does: depth is never averaged.
  // Samples are numbered top-left, bottom-left, top-right, bottom-right.
  uint32_t sample_select = (copy_control >> 4) & 7;
  if (msaa == 2) {
    sample_select = std::min(sample_select, 6u);
    if (is_depth) sample_select = sample_select == 4 || sample_select == 6 ? 0 : sample_select == 5 ? 2 : sample_select;
  } else if (msaa == 1) {
    sample_select = sample_select == 2 ? 0 : sample_select == 3 ? 1 : std::min(sample_select, 4u);
    if (is_depth && sample_select == 4) sample_select = 0;
  } else {
    sample_select = 0;
  }
  const uint32_t first_sample = sample_select < 4 ? sample_select : sample_select == 5 ? 2 : 0;
  const uint32_t sample_count = sample_select < 4 ? 1 : sample_select == 6 ? 4 : 2;

  // The copy: the region read back, converted, tiled into guest memory (destination texels at the source's
  // coordinates, at RB_COPY_DEST_BASE with RB_COPY_DEST_PITCH).
  const uint32_t dest_info = regs[kRbCopyDestInfo];
  const uint32_t dest_endian = dest_info & 7, dest_format = (dest_info >> 7) & 0x3F, dest_swap = (dest_info >> 24) & 1;
  const int32_t dest_bias = int32_t(dest_info << 10) >> 26;  // bits 16-21, signed
  uint32_t dest_base = regs[kRbCopyDestBase] & 0x1FFFFFFF;
  const uint32_t dest_pitch = regs[kRbCopyDestPitch] & 0x3FFF;
  if ((dest_info >> 3) & 1) {
    Fail("resolve to a 3D / array destination (not yet)");
    return;
  }
  // A colour resolve to a format the copy cannot write (not a colour format: k_1_REVERSE, compressed, depth
  // formats) writes nothing into guest memory, as the reference does; its clears are still made.
  const bool writes = is_depth || ResolvableFormat(dest_format);
  // A colour resolve a texture can read as it is (no exponent bias, no red/blue swap, the target's own format, one
  // sample or all averaged) stays on the GPU, recorded in the batch after the draws it follows; only a small one is
  // also read back into guest memory for the CPU. Any other is read back (the batch runs first).
  const VkFormat host_format = surface->image.format;
  const bool fixed_target = !is_depth && host_format == VK_FORMAT_R16G16B16A16_SNORM;
  // k_8_8_8_8 from a half-float host target (k_2_10_10_10_FLOAT, k_16_16_16_16_FLOAT): converted on the GPU as the CPU
  // path converts it (Fixed16Pass), the bias and the red/blue swap with it (the swapped components in an R8G8B8A8
  // image: the same bytes).
  const bool half_to_8 = !is_depth && host_format == VK_FORMAT_R16G16B16A16_SFLOAT && dest_format == 6;
  // k_2_10_10_10 the same way, the swapped components in an A2B10G10R10 image (Forza Motorsport 2's HDR scene).
  const bool half_to_10 = !is_depth && host_format == VK_FORMAT_R16G16B16A16_SFLOAT && dest_format == 7 && storage_10_;
  VkFormat gpu_format = VK_FORMAT_UNDEFINED;
  // One sample of a 2x surface's pixels, copied as it is (Split/Second's G-buffer, each of its three targets' two
  // samples resolved apart in three bands a frame: 18 flushes a frame on the CPU path).
  const bool one_sample_2x = !is_depth && msaa == 1 && sample_count == 1;
  if (!is_depth && (!msaa || sample_count == sample_x * sample_y || one_sample_2x)) {
    if (dest_format == 6 && host_format == VK_FORMAT_R8G8B8A8_UNORM) {
      gpu_format = dest_swap ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
    } else if (dest_format == 6 && host_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
      // k_8_8_8_8 from a k_2_10_10_10 target: the blit converts each component (10 bits and the 2-bit alpha to 8,
      // rounded to nearest), the red/blue swap kept in the image's component order as above.
      gpu_format = dest_swap ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
    } else if (half_to_8) {
      gpu_format = VK_FORMAT_R8G8B8A8_UNORM;
    } else if (half_to_10) {
      gpu_format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    } else if (!dest_swap && dest_format == 32 && host_format == VK_FORMAT_R16G16B16A16_SFLOAT) {
      gpu_format = host_format;
    } else if (!dest_swap && dest_format == 31 && host_format == VK_FORMAT_R16G16_SFLOAT) {
      gpu_format = host_format;  // k_16_16_FLOAT
    } else if (!dest_swap && dest_format == 36 && host_format == VK_FORMAT_R32_SFLOAT) {
      gpu_format = host_format;  // k_32_FLOAT from a k_32_FLOAT target (Test Drive Unlimited)
    } else if (!dest_swap && dest_format == 25 && host_format == VK_FORMAT_R16G16_SNORM) {
      gpu_format = host_format;  // k_16_16 from a k_16_16 target, the same 16-bit words (Test Drive Unlimited)
    } else if (!dest_swap && dest_format == 26 && host_format == VK_FORMAT_R16G16B16A16_SNORM && fixed16_storage_) {
      // k_16_16_16_16 from a k_16_16_16_16 target: converted on the GPU as the CPU path does (Fixed16OnGpu), its
      // exponent bias with it. Mirror's Edge's exposure and bloom chain, read back on the CPU, took about 20 ms a frame
      // of the renderer's thread at 1440p.
      gpu_format = VK_FORMAT_R16G16B16A16_UNORM;
    } else if (fixed_target && ((!dest_swap && dest_format == 32) || dest_format == 6)) {
      // k_16_16_16_16_FLOAT or k_8_8_8_8 from a k_16_16_16_16 target: converted on the GPU as the reference's resolve
      // converts it (Fixed16Pass), the bias and an 8-bit destination's red/blue swap with it (the swapped components
      // in an R8G8B8A8 image: the same bytes). Split/Second's HDR, bloom and luminance chain.
      gpu_format = dest_format == 32 ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
    } else if (!dest_swap && dest_format == 2 && host_format == VK_FORMAT_R8G8B8A8_UNORM) {
      gpu_format = VK_FORMAT_R8_UNORM;  // k_8: the first component, as the CPU path packs it
    } else if (dest_format == 3 && host_format == VK_FORMAT_R8G8B8A8_UNORM && storage_1555_) {
      // k_1_5_5_5: converted by a compute pass as the CPU path converts it (samples, bias, red/blue swap), into an
      // R16_UINT image holding the A1R5G5B5 words a k_1_5_5_5 texture's image holds.
      gpu_format = VK_FORMAT_R16_UINT;
    } else if (dest_format == 7 &&
               (host_format == VK_FORMAT_A8B8G8R8_UNORM_PACK32 || host_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32)) {
      // k_2_10_10_10 (a 10-bit front buffer: The Simpsons Game) from a k_2_10_10_10 target, its red/blue swap kept
      // in the image's component order as the 8-bit path does.
      gpu_format = dest_swap ? VK_FORMAT_A2R10G10B10_UNORM_PACK32 : VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    }
    // An exponent bias on the GPU for half floats (each component times 2^bias, ScaleOnGpu) and k_1_5_5_5 (in its
    // pass); any other format with a bias goes through the CPU path. Mirror's Edge resolves its HDR scene (k_2_10_10_10_FLOAT targets to
    // k_16_16_16_16_FLOAT, bias -3) every frame: read back on the CPU it ran at 5 frames a second.
    if (dest_bias && !fixed_target && !half_to_8 && !half_to_10 && gpu_format != VK_FORMAT_R16G16B16A16_SFLOAT &&
        gpu_format != VK_FORMAT_R16G16B16A16_UNORM && gpu_format != VK_FORMAT_R16_UINT) {
      gpu_format = VK_FORMAT_UNDEFINED;
    }
    // One sample: a plain copy only (no bias, no conversion), or the k_1_5_5_5 pass (it takes the sample).
    if (one_sample_2x && gpu_format != VK_FORMAT_R16_UINT &&
        (dest_bias || fixed_target || half_to_8 || half_to_10 || gpu_format == VK_FORMAT_R16G16B16A16_UNORM)) {
      gpu_format = VK_FORMAT_UNDEFINED;
    }
  }
  if (cpu_resolves_) gpu_format = VK_FORMAT_UNDEFINED;
  // A depth resolve: one sample a pixel, the depth value for the depth texture formats, on the GPU too.
  const bool depth_on_gpu = is_depth && (dest_format == 6 || dest_format == 22 || dest_format == 23 || dest_format == 36);
  const bool on_gpu = gpu_format != VK_FORMAT_UNDEFINED || depth_on_gpu;
  if (Diagnosing() || resolve_timing_) {
    char path[192];
    std::snprintf(path, sizeof(path), "%s %s target format %u (host %d) to format %u%s%s%s, %ux%u",
                  on_gpu ? "GPU" : "CPU", is_depth ? "depth" : "colour", source_key.format, int(host_format), dest_format,
                  dest_bias ? ", exponent bias" : "", dest_swap ? ", red/blue swap" : "",
                  !msaa ? "" : sample_count == sample_x * sample_y ? ", samples averaged" : ", one sample", width, height);
    ++resolve_paths_[path];
    path_timer.ns = &resolve_path_ns_[path];
    if (resolve_timing_) gpu_tag_ = gpu_tag_path_ = GpuTag(path);
  }
  if (depth_on_gpu) {
    // Within an earlier depth resolve's image at a whole tile of it: stored there (JoinContainingResolve), at the
    // scale ResolveDepthOnGpu resolves at.
    const bool from_views = surface->use_views && surface->views.image && surface->key.depth;
    int32_t dest_dx = 0, dest_dy = 0;
    JoinContainingResolve(dest_base, VK_FORMAT_R32_SFLOAT, dest_pitch, from_views ? scale_ : 1, dest_endian, true, width,
                          dest_dx, dest_dy);
    if (!ResolveDepthOnGpu(*surface, x0, y0, width, height, host_x, host_y, first_sample, dest_base, dest_pitch,
                           dest_endian, (regs[kPaSuVtxCntl] & 1) == 0, dest_dx, dest_dy)) {
      return;
    }
    if (resolve_timing_ && gpu_tag_path_ && batch_open_) GpuPart(Record(), kGpuDepthResolves, "after return");
  }
  if (gpu_format != VK_FORMAT_UNDEFINED) {
    // A destination within one an earlier resolve kept on the GPU, at a whole tile of it: that image at the tile's
    // place (JoinContainingResolve).
    int32_t dest_dx = 0, dest_dy = 0;
    JoinContainingResolve(dest_base, gpu_format, dest_pitch, scale_, dest_endian, false, width, dest_dx, dest_dy,
                          (regs[kRbCopyDestPitch] >> 16) & 0x3FFF);
    if (!ResolveOnGpu(*surface, x0, y0, width, height, sample_x, sample_y, dest_base, dest_pitch, dest_endian,
                      gpu_format, dest_dx, dest_dy, (regs[kPaSuVtxCntl] & 1) == 0, dest_bias,
                      (fixed_target || half_to_8 || half_to_10 || gpu_format == VK_FORMAT_R16_UINT) && dest_swap,
                      one_sample_2x ? int32_t(first_sample) : -1)) {
      return;
    }
  }
  // Read back as well: what the CPU may read (small resolves) and front buffers (presented from guest memory), when
  // the CPU path has the format.
  // A 10-bit resolve kept on the GPU is written back from its image's bytes too (a texture taller than the resolve,
  // its other rows written by the CPU, reads guest memory: The Simpsons Game's 64x8 palette rows in a 64x64 texture).
  const bool cpu_has_format = is_depth || (dest_format == 6 && host_format == VK_FORMAT_R8G8B8A8_UNORM) ||
                              (dest_format == 6 && host_format == VK_FORMAT_A2B10G10R10_UNORM_PACK32) ||
                              (dest_format == 32 && host_format == VK_FORMAT_R16G16B16A16_SFLOAT) ||
                              (half_to_8 && gpu_format == VK_FORMAT_R8G8B8A8_UNORM) ||
                              (dest_format == 36 && gpu_format == VK_FORMAT_R32_SFLOAT) ||
                              (dest_format == 7 && gpu_format != VK_FORMAT_UNDEFINED) ||
                              (dest_format == 2 && gpu_format == VK_FORMAT_R8_UNORM) ||
                              (dest_format == 3 && gpu_format == VK_FORMAT_R16_UINT) ||
                              (dest_format == 26 && gpu_format == VK_FORMAT_R16G16B16A16_UNORM) ||
                              (fixed_target && (dest_format == 32 || dest_format == 6) && gpu_format != VK_FORMAT_UNDEFINED);
  const bool small = (small_copies_written_ || count_waits_) && on_gpu && writes &&
                     uint64_t(width) * height * (is_depth ? 4 : ResolveTexelBytes(gpu_format)) <= kReadBackMaxBytes;
  const bool read_back = writes &&
      (!on_gpu || (small && small_copies_written_) || (cpu_has_format && (uint64_t(width) * height * (dest_format == 32 || dest_format == 26 ? 8 : dest_format == 2 ? 1 : dest_format == 3 ? 2 : 4) <= kReadBackMaxBytes ||
                                     (front_buffers_.count(dest_base) && !front_on_gpu_.count(dest_base)))));
  if (read_back && on_gpu) {
    // Its write into guest memory recorded in the batch, done when the batch has run (no wait here).
    const bool queued = QueueWriteBack(dest_base, resolved_[dest_base]);
    if (small && queued) small_copy_serial_ = copy_serial_ = batch().serial;
    small_copy_kept_ |= small && !queued;
  } else if (small) {
    small_copy_kept_ = true;
  } else if (read_back) {
    // An earlier resolve kept on the GPU over this memory, not yet written back, is older than this one: into guest
    // memory first (landed by the wait below), else its write-back, when a texture reads there, would put its texels
    // over this one's. Forza Motorsport 2 resolves its screen on the GPU, then next frame its HDR scene on the CPU to
    // the same base: the screen's k_8_8_8_8 bytes landed over the HDR scene's (the frame's lower band changed).
    WriteBackResolvesUnder(dest_base, ResolveDestEnd(dest_base, dest_pitch, uint32_t(y0) + height, is_depth, dest_format));
    // The draws before the resolve must be in the surface, and the submitter thread done with the queue: the copy
    // below is a one-time submit that waits for the queue to be idle, and a queue used from two threads at once is
    // undefined (Call of Duty: Black Ops's first resolve on this path hung the renderer there for good).
    Flush();
    WaitIdle();
  }
  if (count_waits_ && small && std::find(small_copies_noted_.begin(), small_copies_noted_.end(), dest_base) == small_copies_noted_.end()) {
    std::erase_if(small_copies_, [&](const SmallCopy& c) { return c.base == dest_base; });
    if (small_copies_.size() < kSmallCopiesNoted) {
      small_copies_.push_back({dest_base, width, height, dest_format, is_depth, read_back, batch_open_ ? batch().serial : batch_serial_});
    }
  }
  if (!on_gpu && writes && textures_) textures_->DropGpuSources(dest_base, dest_base + 1, "written by a resolve on the CPU", true);
  if (on_gpu || !writes) {
    // On the GPU (and queued for guest memory when read back), or nothing to write.
  } else if (is_depth) {
    if (!ResolveDepth(*surface, source_key.format == 1, x0, y0, width, height, host_x, host_y, first_sample, dest_base,
                      dest_pitch, dest_endian, dest_format, (regs[kPaSuVtxCntl] & 1) == 0)) {
      return;
    }
  } else {
    const VkFormat format = surface->image.format;
    const ResolveHost host = format == VK_FORMAT_R8G8B8A8_UNORM            ? ResolveHost::kRgba8
                             : format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? ResolveHost::kRgb10A2
                             : format == VK_FORMAT_R16G16B16A16_SFLOAT      ? ResolveHost::kRgba16Float
                             : format == VK_FORMAT_R16G16B16A16_SNORM       ? ResolveHost::kRgba16Snorm
                                                                            : ResolveHost::kOther;
    uint32_t dest_bytes = 0, source_bytes = 0;
    bool unorm_convert = false;
    if (!CpuResolveSizes(host, dest_format, dest_bytes, source_bytes, &unorm_convert)) {
      Fail("resolve from host format " + std::to_string(format) + " to format " + std::to_string(dest_format) + " (not yet)");
      return;
    }
    const uint32_t samples_wide = width * host_x, samples_high = height * host_y;
    Buffer readback;
    if (!AcquireReadback(VkDeviceSize(samples_wide) * samples_high * source_bytes, readback)) {
      Fail("resolve readback buffer");
      return;
    }
    bool ok = device_.Submit([&](VkCommandBuffer cb) {
      ResolveSamples(cb, *surface, x0 * int32_t(host_x), y0 * int32_t(host_y),
                     x0 * int32_t(host_x) + int32_t(samples_wide), y0 * int32_t(host_y) + int32_t(samples_high));
      Transition(cb, surface->image, surface->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageOffset = {x0 * int32_t(host_x), y0 * int32_t(host_y), 0};
      region.imageExtent = {samples_wide, samples_high, 1};
      f.vkCmdCopyImageToBuffer(cb, surface->image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    });
    if (ok) {
      CpuResolve cpu;
      cpu.samples = static_cast<const uint8_t*>(readback.mapped);
      cpu.host = host;
      cpu.dest_format = dest_format, cpu.dest_endian = dest_endian, cpu.dest_bias = dest_bias, cpu.dest_swap = dest_swap;
      cpu.dest_base = dest_base, cpu.dest_pitch = dest_pitch;
      cpu.x0 = uint32_t(x0), cpu.y0 = uint32_t(y0), cpu.width = width, cpu.height = height;
      cpu.host_x = host_x, cpu.host_y = host_y, cpu.scale = scale_;
      cpu.first_sample = first_sample, cpu.sample_count = sample_count;
      CpuResolveToGuest(physical_, mirror_bytes_, cpu, resolve_scratch_);
      if (unorm_convert) ++stats_.resolves_unorm_converted;
    }
    ReleaseReadback(readback);
    if (!ok) {
      Fail("resolve copy");
      return;
    }
  }

  // The clears: the colour source and the depth target over the same rectangle, with the values RB_COLOR_CLEAR /
  // RB_DEPTH_CLEAR give in the targets' formats (as the reference decodes them).
  if (clear_color || clear_depth) {
    Surface* color_target = clear_color ? surface : nullptr;
    Surface* depth_target =
        clear_depth ? GetSurface({depth_info & 0xFFF, pitch * sample_x, (depth_info >> 16) & 1, 1}) : nullptr;
    if (depth_target) {
      if (resolve_timing_ && gpu_tag_path_ && batch_open_) GpuPart(Record(), kGpuResolves, "clear: alias sync");
      // The rows the clear leaves keep what is over them; those it covers whole need nothing.
      const bool whole_rows = x0 == 0 && (x0 + int32_t(width)) * int32_t(host_x) >= int32_t(depth_target->image.width);
      SyncAliases(*depth_target, whole_rows ? y0 * int32_t(host_y) : 0, whole_rows ? (y0 + int32_t(height)) * int32_t(host_y) : 0);
    }
    VkClearValue color_value{}, depth_value{};
    if (color_target) {
      const uint64_t clear = regs[kRbColorClear] | uint64_t(regs[kRbColorClearLo]) << 32;
      switch (source_key.format) {
        case 0: case 1:  // 8_8_8_8 (gamma alike)
          for (uint32_t j = 0; j < 4; ++j) color_value.color.float32[j] = float((clear >> (8 * j)) & 0xFF) / 255.0f;
          break;
        case 2: case 10:  // 2_10_10_10 (and AS_10_10_10_10): three 10-bit components and a 2-bit alpha
          for (uint32_t j = 0; j < 3; ++j) color_value.color.float32[j] = float((clear >> (10 * j)) & 0x3FF) / 1023.0f;
          color_value.color.float32[3] = float((clear >> 30) & 3) / 3.0f;
          break;
        case 3: case 12:  // 2_10_10_10_FLOAT (and AS_16_16_16_16): three 7e3 components and a 2-bit alpha
          for (uint32_t j = 0; j < 3; ++j) color_value.color.float32[j] = Float7e3ToFloat(uint32_t(clear >> (10 * j)) & 0x3FF);
          color_value.color.float32[3] = float((clear >> 30) & 3) / 3.0f;
          break;
        case 6: case 7:  // 16-bit float
          for (uint32_t j = 0; j < 4; ++j) color_value.color.float32[j] = HalfToFloat(uint16_t(clear >> (16 * j)));
          break;
        case 4: case 5:  // 16_16 and 16_16_16_16: signed 16-bit words, which the host's SNORM texels hold as they are
          for (uint32_t j = 0; j < (source_key.format == 5 ? 4u : 2u); ++j) {
            color_value.color.float32[j] = std::max(float(int16_t(uint16_t(clear >> (16 * j)))) / 32767.0f, -1.0f);
          }
          break;
        case 14:
          color_value.color.float32[0] = std::bit_cast<float>(uint32_t(clear));
          break;
        default:
          Fail("resolve clear of target format " + std::to_string(source_key.format) + " (not yet)");
          return;
      }
    }
    if (depth_target) {
      const uint32_t clear = regs[kRbDepthClear];
      // D24FS8 holds depth as float24 (20e4: 4 exponent bits, bias 15, 20 mantissa bits); the host depth buffer
      // holds the same value in its own format.
      const float depth = ((depth_info >> 16) & 1) ? Float20e4ToFloat(clear >> 8) : float(clear >> 8) / float(0xFFFFFF);
      depth_value.depthStencil = {ClearDepth(depth), clear & 0xFF};
    }
    {
      // In the batch, after whatever it copies from the surface. A render pass over the rectangle that clears on
      // load and stores: clears exactly the rectangle.
      // A 2x target cleared in its layers (as its passes draw it), any other in its rows (before the command buffer is
      // taken: making the layers may flush).
      const bool as_views = views_2x_ && msaa == 1;
      const int32_t cleared[4] = {x0 * int32_t(host_x), y0 * int32_t(host_y), (x0 + int32_t(width)) * int32_t(host_x),
                                  (y0 + int32_t(height)) * int32_t(host_y)};
      if (resolve_timing_ && gpu_tag_path_ && batch_open_ && !rendering_open_) GpuPart(Record(), kGpuResolves, "clear: layers");
      for (Surface* t : {color_target, depth_target}) {
        if (t && !UseViews(*t, as_views)) return;
        // Cleared as rows over rows its layers hold newer, the layers not cleared with them (not whole pixel rows):
        // the layers' rows into the rows first (they would otherwise come back over the clear later).
        const int32_t pixel = 2 * int32_t(scale_);
        if (t && !as_views && t->views.image && t->drawn[2] > t->drawn[0] && t->drawn[1] < cleared[3] &&
            t->drawn[3] > cleared[1] && (cleared[1] % pixel || cleared[3] % pixel)) {
          EndRendering();
          ResolveSamples(Record(), *t, INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX);
        }
      }
      EndRendering();
      VkCommandBuffer cb = Record();
      GpuPart(cb, kGpuResolves, "clear", true);  // a resolve clearing its targets
      const int32_t area[4] = {x0 * int32_t(host_x), y0 * int32_t(host_y), (x0 + int32_t(width)) * int32_t(host_x),
                               (y0 + int32_t(height)) * int32_t(host_y)};
      // A clear over all a target holds: one drawn back at one sample may have its samples again.
      GiveSamplesBack(color_target, area);
      GiveSamplesBack(depth_target, area);
      VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}, depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
      if (color_target) {
        Transition(cb, color_target->target(), color_target->target_layout(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_IMAGE_ASPECT_COLOR_BIT);
        color.imageView = color_target->target().view;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.clearValue = color_value;
      }
      if (depth_target) {
        Transition(cb, depth_target->target(), depth_target->target_layout(), VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                   VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
        depth.imageView = depth_target->target().view;
        depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth.clearValue = depth_value;
      }
      // What a target holds is the clear when it covers all it held.
      for (Surface* t : {color_target, depth_target}) {
        if (!t) continue;
        int32_t* w = t->written;
        if (area[0] <= w[0] && area[1] <= w[1] && area[2] >= w[2] && area[3] >= w[3]) {
          w[0] = w[1] = INT32_MAX, w[2] = w[3] = INT32_MIN;
        }
        GrowDrawn(t, area[0], area[1], area[2], area[3]);
      }
      // A pass for each target: one may be multisampled and the other not.
      VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
      rendering.renderArea = {{area[0], area[1]}, {width * host_x, height * host_y}};
      rendering.layerCount = 1;
      if (as_views) {  // a layer's rows: half the rows image's
        rendering.renderArea = {{area[0], area[1] / 2}, {width * host_x, height * host_y / 2}};
        rendering.viewMask = 0b11;
      }
      if (color_target) {
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color;
        f.vkCmdBeginRendering(cb, &rendering);
        f.vkCmdEndRendering(cb);
      }
      if (depth_target) {
        rendering.colorAttachmentCount = 0;
        rendering.pColorAttachments = nullptr;
        rendering.pDepthAttachment = rendering.pStencilAttachment = &depth;
        f.vkCmdBeginRendering(cb, &rendering);
        f.vkCmdEndRendering(cb);
      }
      // Targets drawn as views: their rows cleared too (the same value in both samples' rows), so the rectangle is
      // no longer something the layers hold newer: what reads the rows next copies none of the clear back.
      if (as_views) {
        GpuPart(cb, kGpuResolves, "clear rows");
        VkRenderingInfo rows{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rows.renderArea = {{area[0], area[1]}, {width * host_x, height * host_y}};
        rows.layerCount = 1;
        for (Surface* t : {color_target, depth_target}) {
          if (!t || !t->use_views) continue;
          VkRenderingAttachmentInfo a = t == color_target ? color : depth;
          const bool is_depth = t == depth_target;
          Transition(cb, t->image, t->layout,
                     is_depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     is_depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
          a.imageView = t->image.view;
          a.imageLayout = is_depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
          rows.colorAttachmentCount = is_depth ? 0 : 1;
          rows.pColorAttachments = is_depth ? nullptr : &a;
          rows.pDepthAttachment = rows.pStencilAttachment = is_depth ? &a : nullptr;
          f.vkCmdBeginRendering(cb, &rows);
          f.vkCmdEndRendering(cb);
          ShrinkDrawn(*t, area[0], area[1], area[2], area[3]);
        }
      }
      // Targets with layers cleared as rows: their layers cleared too, so the rectangle needs no load before the
      // next 2x pass (nor any copy back: both hold the clear).
      if (!as_views) {
        for (Surface* t : {color_target, depth_target}) {
          if (!t || !t->views.image) continue;
          const bool is_depth = t == depth_target;
          VkRenderingAttachmentInfo a = is_depth ? depth : color;
          Transition(cb, t->views, t->views_layout,
                     is_depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     is_depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
          a.imageView = t->views.view;
          a.imageLayout = is_depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
          // The rows image's rectangle in a layer's rows (whole pixel rows of the rows image: both samples).
          const int32_t pixel = 2 * int32_t(scale_);
          const int32_t layer_top = area[1] / pixel * int32_t(scale_), layer_bottom = area[3] / pixel * int32_t(scale_);
          if (area[1] % pixel || area[3] % pixel || layer_bottom <= layer_top) continue;  // not whole pixel rows: left
          VkRenderingInfo layers{VK_STRUCTURE_TYPE_RENDERING_INFO};
          layers.renderArea = {{area[0], layer_top}, {uint32_t(area[2] - area[0]), uint32_t(layer_bottom - layer_top)}};
          layers.viewMask = 0b11;
          layers.colorAttachmentCount = is_depth ? 0 : 1;
          layers.pColorAttachments = is_depth ? nullptr : &a;
          layers.pDepthAttachment = layers.pStencilAttachment = is_depth ? &a : nullptr;
          f.vkCmdBeginRendering(cb, &layers);
          f.vkCmdEndRendering(cb);
          // All its rows held outside the layers within the rectangle, across the whole width: none left.
          if (area[0] <= 0 && area[2] >= int32_t(t->image.width) && area[1] <= t->views_stale[0] &&
              area[3] >= t->views_stale[1]) {
            t->FreshViews();
          }
        }
      }
    }
    // The depth surfaces, and the colour surfaces of other pitches and formats, over the EDRAM tiles the colour clear
    // covers hold its word now.
    if (resolve_timing_ && gpu_tag_path_ && batch_open_) GpuPart(Record(), kGpuResolves, "after clear");
    if (color_target) {
      ClearColourOverDepth(*color_target, x0 * int32_t(sample_x), y0 * int32_t(sample_y),
                           (x0 + int32_t(width)) * int32_t(sample_x), (y0 + int32_t(height)) * int32_t(sample_y),
                           regs[kRbColorClear], depth_target);
    }
  }
  // Textures over the destination are hashed again before their next use (the tiled rows the rectangle reaches).
  if (textures_ && writes) {
    const uint32_t end = ResolveDestEnd(dest_base, dest_pitch, uint32_t(y0) + height, is_depth, dest_format);
    if (!on_gpu || read_back) AuditWrite(on_gpu ? "resolve (queued)" : "resolve on the CPU", dest_base, end);
    textures_->MemoryChanged(dest_base, end);
    GuestMemoryWritten(dest_base, end);  // the pages copied into video memory too (vertices a title resolved)
  }
  if (!writes) {
    ++stats_.resolves;
    ++stats_.resolves_not_written;
    return;
  }
  last_resolve_ = {surface, dest_base, dest_endian, uint32_t(x0), uint32_t(y0), width, height,
                   !is_depth && !msaa && dest_format == 6 && !dest_bias && !dest_swap};
  ++stats_.resolves;
  resolve_formats_[dest_base] = is_depth ? 0x100 | dest_format : dest_format;
  if (is_depth) ++stats_.resolves_depth;
  if (on_gpu) ++stats_.resolves_on_gpu;
  if (read_back) ++stats_.resolves_read_back;
}

void VulkanRenderer::SetMemoryWatch(std::function<void(uint32_t, uint32_t)> watch) {
  guest_watch_ = std::move(watch);
  const size_t words = (size_t(mirror_bytes_) >> kGuestPageShift) / 64 + 1;
  vram_valid_ = std::make_unique<std::atomic<uint64_t>[]>(words);
  for (size_t i = 0; i < words; ++i) vram_valid_[i] = 0;
  vram_writes_ = std::make_unique<std::atomic<uint8_t>[]>(words * 64);
  for (size_t i = 0; i < words * 64; ++i) vram_writes_[i] = 0;
}

void VulkanRenderer::GuestMemoryWritten(uint32_t begin, uint32_t end) {
  if (!vram_valid_ || begin >= end) return;
  const uint32_t first = begin >> kGuestPageShift, last = (std::min<uint64_t>(end, mirror_bytes_) - 1) >> kGuestPageShift;
  for (uint32_t page = first; page <= last;) {
    // A word's bits at once.
    const uint32_t word = page / 64, bit = page % 64, bits = std::min<uint32_t>(64 - bit, last - page + 1);
    const uint64_t mask = (bits == 64 ? ~uint64_t(0) : ((uint64_t(1) << bits) - 1)) << bit;
    const uint64_t was = vram_valid_[word].fetch_and(~mask, std::memory_order_acq_rel) & mask;
    // A write to a page we copied: counted (the watch is one-shot, so a write between copies counts once).
    for (uint64_t hit = t_writing_guest_memory ? 0 : was; hit; hit &= hit - 1) {
      std::atomic<uint8_t>& writes = vram_writes_[size_t(word) * 64 + std::countr_zero(hit)];
      const uint8_t n = writes.load(std::memory_order_relaxed);
      if (n < 255) writes.store(uint8_t(n + 1), std::memory_order_relaxed);
    }
    page += bits;
  }
}

bool VulkanRenderer::WritingGuestMemory() { return t_writing_guest_memory; }

void VulkanRenderer::AuditWrite(const char* what, uint32_t begin, uint32_t end) {
  if (!audit_writes_ || begin >= end) return;
  std::lock_guard lock(audit_mutex_);
  if (audit_pending_.size() < 100000) audit_pending_.push_back({what, begin, end});
}

void VulkanRenderer::CheckAuditedWrites() {
  if (!audit_writes_ || !textures_) return;
  std::vector<AuditedWrite> pending;
  {
    std::lock_guard lock(audit_mutex_);
    pending.swap(audit_pending_);
  }
  for (const AuditedWrite& w : pending) {
    uint32_t base = 0, format = 0;
    uint64_t age = 0;
    if (!textures_->CompressedOver(w.begin, w.end, base, format, age)) continue;
    ++audit_hits_;
    if (age < 2) ++audit_hits_in_use_;
    std::lock_guard lock(audit_mutex_);
    // Those over a texture in use (drawn with this frame or the last) first; a few of the others.
    if (audit_logged_ >= 200 || (age >= 2 && audit_logged_ >= 20)) continue;
    ++audit_logged_;
    char text[200];
    std::snprintf(text, sizeof text, "GPU-side write (%s) of %08X-%08X over a texture of format %u at %08X used %llu frame(s) ago",
                  w.what, w.begin, w.end, format, base, (unsigned long long)age);
    audit_log_.push_back(text);
  }
}

std::vector<std::string> VulkanRenderer::TakeAuditLog() {
  std::lock_guard lock(audit_mutex_);
  std::vector<std::string> log;
  log.swap(audit_log_);
  return log;
}

void VulkanRenderer::CpuWrote(uint32_t begin, uint32_t end) {
  if (t_writing_guest_memory || begin >= end) return;
  std::lock_guard lock(cpu_writes_mutex_);
  cpu_writes_.emplace_back(begin, end);
  any_cpu_writes_.store(true, std::memory_order_release);
}

void VulkanRenderer::ApplyCpuWrites() {
  if (!any_cpu_writes_.load(std::memory_order_acquire)) return;
  std::vector<std::pair<uint32_t, uint32_t>> writes;
  {
    std::lock_guard lock(cpu_writes_mutex_);
    writes.swap(cpu_writes_);
    any_cpu_writes_.store(false, std::memory_order_relaxed);
  }
  for (auto& [base, r] : resolved_) {
    if (!r.stale) continue;
    const uint32_t element = ResolveTexelBytes(r.image.format);
    const uint64_t end = uint64_t(base) + uint64_t(r.pitch) * ((r.y + r.height + 31) & ~31u) * element;
    for (const auto& [b, e] : writes) {
      if (b >= end || base >= e) continue;
      // The title's own data is there now: the copy kept on the GPU is not written back, nor read in its place.
      r.stale = false;
      r.x = r.y = r.width = r.height = 0;
      r.write_back->landed.store(0, std::memory_order_relaxed);
      if (textures_) textures_->DropGpuSources(base, base + 1, "dropped by a CPU write");
      ++stats_.resolves_superseded;
      break;
    }
  }
}

void VulkanRenderer::Invalidate(uint32_t base, uint32_t size) {
  // A coherency request (hundreds a frame): with the CPU's writes watched, the textures already know.
  if (textures_ && !textures_->watching()) textures_->MemoryChanged(base & 0x1FFFFFFF, uint32_t(std::min<uint64_t>(uint64_t(base & 0x1FFFFFFF) + size, mirror_bytes_)));
}

bool VulkanRenderer::EnsureResolveImage(Resolved& r, VkFormat format, uint32_t pitch, uint32_t rows,
                                        VkImageUsageFlags usage) {
  if (r.image.image && r.image.format == format && r.image.width >= pitch && r.image.height >= rows &&
      (r.image.usage & usage) == usage) {
    return true;
  }
  if (r.image.image && r.image.format != format) {
    // Another format: a spare if one is this one and large enough, the current one kept as a spare. The rectangle
    // left to write back was the other image's: it does not describe this one (Call of Duty: Black Ops resolves
    // 1024 rows in one format, then 608 in another, to the same address; the union of the two, copied out of the
    // 608-row image, lost the Vulkan device).
    r.stale = false;
    r.x = r.y = r.width = r.height = 0;
    for (Resolved::Spare& s : r.spares) {
      if (s.image.format == format && s.scale == r.scale && s.image.width >= pitch && s.image.height >= rows &&
          (s.image.usage & usage) == usage) {
        std::swap(r.image, s.image);
        std::swap(r.layout, s.layout);
        std::swap(r.small, s.small);
        std::swap(r.small_layout, s.small_layout);
        // The one swapped out is now the newest.
        std::rotate(&s, &s + 1, r.spares.data() + r.spares.size());
        return true;
      }
    }
    // Another spare of this format (too small, another scale or without a usage asked for) goes: the new image replaces it.
    for (size_t i = 0; i < r.spares.size();) {
      if (r.spares[i].image.format != format) {
        ++i;
        continue;
      }
      Record();
      RetireResolveImage(r.spares[i].image);  // batches may still read it: freed after this one has run
      if (r.spares[i].small.image) batch().retired.push_back(r.spares[i].small);
      r.spares.erase(r.spares.begin() + ptrdiff_t(i));
    }
    if (r.spares.size() >= Resolved::kSpares) {
      Record();
      RetireResolveImage(r.spares.front().image);
      if (r.spares.front().small.image) batch().retired.push_back(r.spares.front().small);
      r.spares.erase(r.spares.begin());
    }
    r.spares.push_back({r.image, r.layout, r.scale, r.small, r.small_layout});
    r.image = Image{};
    r.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    r.small = Image{};
    r.small_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  }
  Image grown;
  const bool keep = r.image.image && r.image.format == format;
  if (!CreateImage2D(device_, std::max(pitch, keep ? r.image.width : 0u), std::max({rows, 1u, keep ? r.image.height : 0u}),
                     format, usage, VK_IMAGE_ASPECT_COLOR_BIT, grown)) {
    DestroyImage(device_, grown);
    return false;
  }
  VkImageLayout grown_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  {
    // Zeros where no resolve has written yet (a texture over more of the destination than a first resolve covers
    // read what video memory held before).
    EndRendering();
    VkCommandBuffer cb = Record();
    Transition(cb, grown, grown_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    const VkClearColorValue zero{};
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    device_.fn().vkCmdClearColorImage(cb, grown.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
    // The clears before whatever writes or reads the image next (a copy into it in the same layout gets no
    // transition, so no barrier of its own).
    {
      VkMemoryBarrier2 cleared{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
      cleared.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
      cleared.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
      cleared.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      cleared.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
      VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
      dependency.memoryBarrierCount = 1;
      dependency.pMemoryBarriers = &cleared;
      device_.fn().vkCmdPipelineBarrier2(cb, &dependency);
    }
  }
  if (keep) {
    // What earlier resolves to this base wrote stays (a second rectangle below the first, say).
    EndRendering();
    VkCommandBuffer cb = Record();
    Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    Transition(cb, grown, grown_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {r.image.width, r.image.height, 1};
    device_.fn().vkCmdCopyImage(cb, r.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, grown.image,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    // The copy before the resolve's blit into it, in the same layout (no transition, so no barrier of its own).
    VkMemoryBarrier2 copied{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    copied.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    copied.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    copied.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    copied.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &copied;
    device_.fn().vkCmdPipelineBarrier2(cb, &dependency);
  }
  if (r.image.image) {
    Record();
    RetireResolveImage(r.image);  // batches may still read it: freed after this one has run
  }
  r.image = grown;
  r.layout = grown_layout;
  return true;
}

void VulkanRenderer::RetireResolveImage(Image& image) {
  if (!image.image) return;
  batch().retired.push_back(image);
  if (const auto it = source_views_.find(image.image); it != source_views_.end()) {
    for (auto& [key, view] : it->second) batch().retired_views.push_back(view);
    source_views_.erase(it);
    NewSetGeneration();
  }
}

VulkanRenderer::Resolved* VulkanRenderer::SourceResolved(uint32_t base, VkImage image) {
  const auto it = resolved_.find(base);
  return it != resolved_.end() && it->second.image.image == image ? &it->second : nullptr;
}

bool VulkanRenderer::SourceLayout(uint32_t base, VkImage image, VkImageLayout layout) {
  Resolved* r = SourceResolved(base, image);
  if (!r) return false;
  if (r->layout != layout) {
    EndRendering();  // barriers outside rendering
    VkCommandBuffer cb = Record();
    Transition(cb, r->image, r->layout, layout, VK_IMAGE_ASPECT_COLOR_BIT);
  }
  return true;
}

VkImageView VulkanRenderer::SourceView(uint32_t base, VkImage image, VkFormat format, VkComponentMapping c) {
  if (!SourceResolved(base, image)) return VK_NULL_HANDLE;
  const uint64_t key = uint64_t(format) << 32 | uint64_t(c.r) | uint64_t(c.g) << 8 | uint64_t(c.b) << 16 | uint64_t(c.a) << 24;
  std::vector<std::pair<uint64_t, VkImageView>>& views = source_views_[image];
  VkImageView view = VK_NULL_HANDLE;
  for (const auto& [k, v] : views) {
    if (k == key) view = v;
  }
  if (!view) {
    // 2D textures are declared arrayed: a one-layer array view.
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    vi.format = format;
    vi.components = c;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (device_.fn().vkCreateImageView(device_.device(), &vi, nullptr, &view) != VK_SUCCESS) return VK_NULL_HANDLE;
    views.push_back({key, view});
  }
  if (!SourceLayout(base, image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)) return VK_NULL_HANDLE;
  return view;
}

bool VulkanRenderer::WriteBackResolved(uint32_t base, Resolved& r) {
  if (!QueueWriteBack(base, r)) return false;
  const uint32_t index = current_;
  Flush();
  WaitBatch(index);
  return true;
}

void VulkanRenderer::WaitPendingWriteBack(const Resolved& r) {
  if (!r.write_back->pending.load(std::memory_order_acquire)) return;
  // Its write is recorded in a batch: done once that batch has run (the batches after it may still run).
  const uint32_t index = r.pending_batch;
  if (index == current_ && batch_open_) Flush();
  WaitBatch(index);
}

bool VulkanRenderer::QueueWriteBack(uint32_t base, Resolved& r) {
  // The image holds the destination's bytes as a texture reads them: copied into a buffer in the batch, then tiled
  // into guest memory with its endianness once the batch has run (FinishWriteBacks).
  r.stale = false;
  ++stats_.resolve_write_backs;
  PendingWriteBack w{};
  w.state = r.write_back;
  w.base = base, w.x = r.x, w.y = r.y, w.width = r.width, w.height = r.height, w.pitch = r.pitch, w.endian = r.endian;
  w.depth = r.depth;
  w.float24 = r.float24;
  w.element = ResolveTexelBytes(r.image.format);
  w.exchange_5_bit_fields = r.image.format == VK_FORMAT_R16_UINT;
  w.signature = r.Signature();
  // A depth resolve's stencil, the low byte of each word, when it kept one over the rectangle.
  w.stencil = w.depth && r.stencil_valid && r.stencil.width >= r.x + r.width && r.stencil.height >= r.y + r.height;
  // A scaled depth resolve is taken down by the depth copy's compute pass (a set of the batch's pool).
  const bool depth_down = w.depth && r.scale > 1;
  if (depth_down) {
    if (!DepthPass()) return false;
    if (depth_sets_ >= kDepthSets) Flush();  // resets the pool
  }
  if (!r.width || !AcquireReadback(VkDeviceSize(r.width) * r.height * (w.element + (w.stencil ? 1 : 0)), w.buffer)) {
    return false;
  }
  EndRendering();
  VkCommandBuffer cb = Record();
  GpuMark(batch(), cb, kGpuWriteBacks);
  const VkImageLayout sampled = r.layout;  // SHADER_READ_ONLY_OPTIMAL: textures sample it in place (put back after)
  Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  Image* source = &r.image;
  if (r.scale > 1) {
    // A scaled resolve: averaged down to one texel a guest texel (a linear blit by an integer factor; depth: one
    // texel taken) into a small image of its own, read back from there. Passes that make data at the guest's
    // resolution give every host pixel of a guest pixel the console's value (the translator's 1:1 fetches), so
    // their average is that value.
    const uint32_t small_width = r.image.width / r.scale, small_height = r.image.height / r.scale;
    if (!r.small.image || r.small.format != r.image.format || r.small.width < small_width || r.small.height < small_height) {
      if (r.small.image) {
        batch().retired.push_back(r.small);
        r.small = Image{};
      }
      if (!CreateImage2D(device_, small_width, small_height, r.image.format,
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                             (depth_down ? VK_IMAGE_USAGE_STORAGE_BIT : 0u),
                         VK_IMAGE_ASPECT_COLOR_BIT, r.small)) {
        DestroyImage(device_, r.small);
        ReleaseReadback(w.buffer);
        return Fail("resolve write-back image");
      }
      r.small_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    }
    const int32_t s = int32_t(r.scale);
    if (depth_down) {
      // Depth: one host texel of each guest texel, as a resolve at the guest's resolution reads its pixel
      // (a blit's nearest texel is another one).
      VkDescriptorSet set = VK_NULL_HANDLE;
      VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
      alloc.descriptorPool = batch().depth_pool;
      alloc.descriptorSetCount = 1;
      alloc.pSetLayouts = &depth_layout_;
      const Functions& f = device_.fn();
      if (f.vkAllocateDescriptorSets(device_.device(), &alloc, &set) != VK_SUCCESS) {
        ReleaseReadback(w.buffer);
        return Fail("depth write-back set");
      }
      ++depth_sets_;
      Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      Transition(cb, r.small, r.small_layout, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT);
      const VkDescriptorImageInfo scaled_info{VK_NULL_HANDLE, r.image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
      const VkDescriptorImageInfo small_info{VK_NULL_HANDLE, r.small.view, VK_IMAGE_LAYOUT_GENERAL};
      VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
      writes[0].dstSet = writes[1].dstSet = set;
      writes[0].dstBinding = 0, writes[1].dstBinding = 1;
      writes[0].descriptorCount = writes[1].descriptorCount = 1;
      writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      writes[0].pImageInfo = &scaled_info;
      writes[1].pImageInfo = &small_info;
      f.vkUpdateDescriptorSets(device_.device(), 2, writes, 0, nullptr);
      f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_pipeline_);
      f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, depth_pipeline_layout_, 0, 1, &set, 0, nullptr);
      // With D3D's pixel centres, the host texel `scale / 2` down and right (ResolveDepthOnGpu).
      const int32_t centre = r.d3d_centres ? s / 2 : 0;
      const int32_t region[8] = {int32_t(r.x) * s + centre, int32_t(r.y) * s + centre, int32_t(r.x), int32_t(r.y),
                                 int32_t(r.width), int32_t(r.height), s, s};
      f.vkCmdPushConstants(cb, depth_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(region), region);
      f.vkCmdDispatch(cb, (r.width + 7) / 8, (r.height + 7) / 8, 1);
      Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      Transition(cb, r.small, r.small_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      source = &r.small;
    }
  }
  if (r.scale > 1 && !depth_down) {
    const int32_t s = int32_t(r.scale);
    Transition(cb, r.small, r.small_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageBlit blit{};
    blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[0] = {int32_t(r.x) * s, int32_t(r.y) * s, 0};
    blit.srcOffsets[1] = {int32_t(r.x + r.width) * s, int32_t(r.y + r.height) * s, 1};
    blit.dstOffsets[0] = {int32_t(r.x), int32_t(r.y), 0};
    blit.dstOffsets[1] = {int32_t(r.x + r.width), int32_t(r.y + r.height), 1};
    device_.fn().vkCmdBlitImage(cb, r.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r.small.image,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                                w.depth || w.exchange_5_bit_fields ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
    Transition(cb, r.small, r.small_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    source = &r.small;
  }
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageOffset = {int32_t(r.x), int32_t(r.y), 0};
  region.imageExtent = {r.width, r.height, 1};
  device_.fn().vkCmdCopyImageToBuffer(cb, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, w.buffer.buffer, 1, &region);
  if (w.stencil) {
    Transition(cb, r.stencil, r.stencil_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy stencil = region;
    stencil.bufferOffset = VkDeviceSize(r.width) * r.height * w.element;
    device_.fn().vkCmdCopyImageToBuffer(cb, r.stencil.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, w.buffer.buffer, 1, &stencil);
  }
  if (sampled == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  }
  r.write_back->pending = true;
  r.pending_batch = current_;
  batch().write_backs.push_back(w);
  return true;
}

bool VulkanRenderer::AcquireReadback(VkDeviceSize size, Buffer& out) {
  {
    // The smallest free one that fits.
    std::lock_guard lock(readback_mutex_);
    size_t best = free_readbacks_.size();
    for (size_t i = 0; i < free_readbacks_.size(); ++i) {
      if (free_readbacks_[i].size >= size && (best == free_readbacks_.size() || free_readbacks_[i].size < free_readbacks_[best].size)) {
        best = i;
      }
    }
    if (best != free_readbacks_.size()) {
      out = free_readbacks_[best];
      free_readbacks_[best] = free_readbacks_.back();
      free_readbacks_.pop_back();
      free_readback_bytes_ -= out.size;
      return true;
    }
  }
  // None: a new one, rounded up to a power of two (64 KB at least) so it serves other sizes later.
  const VkDeviceSize rounded = VkDeviceSize(1) << (64 - std::countl_zero(uint64_t(size - 1) | 0xFFFF));
  return CreateBuffer(device_, std::max(rounded, size), VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, out);
}

void VulkanRenderer::ReleaseReadback(Buffer& buffer) {
  constexpr VkDeviceSize kMaxFreeBytes = 128ull << 20;
  std::lock_guard lock(readback_mutex_);
  if (free_readback_bytes_ + buffer.size > kMaxFreeBytes) {
    DestroyBuffer(device_, buffer);
    return;
  }
  free_readback_bytes_ += buffer.size;
  free_readbacks_.push_back(buffer);
  buffer = Buffer{};
}

void VulkanRenderer::LandMemExports(uint32_t begin, uint32_t end) {
  if (begin >= end || (memexport_logs_.empty() && !memexport_unlanded_.load(std::memory_order_acquire))) return;
  auto over = [&](const std::vector<MemExport>& ranges) {
    for (const MemExport& e : ranges) {
      if (e.base < end && begin < e.base + e.bytes) return true;
    }
    return false;
  };
  // The open batch's: submitted, then awaited like the others (not from within its own flush, which lands none).
  if (batch_open_ && !memexport_logs_.empty() && over(memexport_log_ranges_)) {
    const uint32_t index = current_;
    ++stats_.memexport_waits;
    Flush();
    WaitBatch(index, sys::WaitCause::kMemExport);
  }
  for (;;) {
    int32_t wait = -1;
    {
      std::lock_guard lock(done_mutex_);
      for (uint32_t i : in_flight_) {
        if (!batches_[i].done && over(batches_[i].memexport_ranges)) {
          wait = int32_t(i);
          break;
        }
      }
    }
    if (wait < 0) return;
    ++stats_.memexport_waits;
    WaitBatch(uint32_t(wait), sys::WaitCause::kMemExport);
  }
}

bool VulkanRenderer::ReadVideoMemory(uint32_t address, uint32_t bytes, std::vector<uint8_t>& out) {
  if (!vram_guest_on_ || !bytes || uint64_t(address) + bytes > mirror_bytes_) return false;
  Buffer host;
  if (!CreateBuffer(device_, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, host)) return false;
  const Functions& f = device_.fn();
  EndRendering();
  if (!batch_open_) SizeBatchRings(batch());
  const VkCommandBuffer cb = Record();
  VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
  barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
  VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &barrier;
  f.vkCmdPipelineBarrier2(cb, &dependency);
  const VkBufferCopy region{address, 0, bytes};
  f.vkCmdCopyBuffer(cb, vram_guest_.buffer, host.buffer, 1, &region);
  barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
  barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
  barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
  f.vkCmdPipelineBarrier2(cb, &dependency);
  Flush();
  WaitIdle();
  const uint8_t* data = static_cast<const uint8_t*>(host.mapped);
  out.assign(data, data + bytes);
  DestroyBuffer(device_, host);
  return true;
}

void VulkanRenderer::FinishMemExportLogs(Batch& b) {
  if (b.memexport_logs.empty()) return;
  std::lock_guard land(memexport_land_mutex_);
  b.memexport_landed = true;
  // Each logged store, in the order the shaders made them: the bits it replaces, in guest memory as it is now.
  WritingGuestMemoryScope writing;
  const uint32_t* log = static_cast<const uint32_t*>(b.memexport_log_readback.mapped);
  const uint32_t region = b.memexport_logs.front().first_dword;
  for (const LoggedExport& e : b.memexport_logs) {
    const uint32_t* entry = log + (e.first_dword - region);
    uint32_t low = UINT32_MAX, high = 0;
    for (uint32_t i = 0; i < e.entries; ++i, entry += 3) {
      const uint32_t mask = entry[2];
      if (!mask) continue;
      const uint64_t at = uint64_t(entry[0]) * 4;
      if (at + 4 > mirror_bytes_) continue;
      uint32_t word;
      std::memcpy(&word, physical_ + at, 4);
      word = (word & ~mask) | (entry[1] & mask);
      std::memcpy(physical_ + at, &word, 4);
      low = std::min(low, uint32_t(at)), high = std::max(high, uint32_t(at + 4));
      ++stats_.memexport_logged_stores;
    }
    if (low >= high) continue;
    AuditWrite("memexport", low, high);
    if (textures_) textures_->QueueMemoryChanged(low, high);
  }
  memexport_unlanded_.fetch_sub(1, std::memory_order_release);
}

void VulkanRenderer::FinishWriteBacks(Batch& b) {
  WritingGuestMemoryScope writing;  // the renderer's own writes, not the CPU's
  for (PendingWriteBack& w : b.write_backs) {
    AuditWrite(w.depth ? "depth resolve write-back" : "resolve write-back", w.base,
               uint32_t(std::min<uint64_t>(uint64_t(w.base) + uint64_t(w.pitch) * ((w.y + w.height + 31) & ~31u) * w.element,
                                           mirror_bytes_)));
    // Tiled and byte-swapped into guest memory (write_back.cpp: a table of a row's offsets, 2.5x the first version
    // on a 720p colour resolve).
    WriteBack params;
    params.base = w.base, params.x = w.x, params.y = w.y, params.width = w.width, params.height = w.height;
    params.pitch = w.pitch, params.endian = w.endian, params.element = w.element, params.depth = w.depth;
    params.float24 = w.float24;
    params.exchange_5_bit_fields = w.exchange_5_bit_fields;
    params.stencil = w.stencil ? static_cast<const uint8_t*>(w.buffer.mapped) + size_t(w.width) * w.height * w.element : nullptr;
    {
      static const bool bench = std::getenv("ANY360_WRITE_BACK_BENCH") != nullptr;
      static uint64_t order = 0;
      const uint8_t* pixels = static_cast<const uint8_t*>(w.buffer.mapped);
      const auto timed = [&](auto&& write, uint64_t& total) {
        const auto start = std::chrono::steady_clock::now();
        write(physical_, mirror_bytes_, pixels, params);
        total += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
      };
      // Bench mode: the three passes (shipped, first version, a memcpy of the bytes) in one of the 6 orders, chosen
      // by the count times the golden ratio's fraction, so each pass is first (cold source) as often as last.
      if (!bench) {
        timed(WriteBackTiled, stats_.ns_write_backs);
      } else {
        thread_local std::vector<uint8_t> scratch;
        const size_t bytes = size_t(w.width) * w.height * w.element;
        if (scratch.size() < bytes) scratch.resize(bytes);
        const uint64_t call = order++;
        const uint32_t permutation = uint32_t(((call * 0x9E3779B97F4A7C15ull) >> 32) % 6);
        static constexpr uint8_t kOrders[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
        uint64_t ns[3] = {};
        for (uint8_t pass : kOrders[permutation]) {
          uint64_t one = 0;
          if (pass == 0) timed(WriteBackTiled, one);
          if (pass == 1) timed(WriteBackTiledReference, one);
          if (pass == 2) {
            const auto start = std::chrono::steady_clock::now();
            std::memcpy(scratch.data(), pixels, bytes);
            one = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
          }
          ns[pass] = one;
        }
        stats_.ns_write_backs += ns[0], stats_.ns_write_backs_reference += ns[1], stats_.ns_write_backs_memcpy += ns[2];
        // One line a write-back for calls 600-699: its shape, each pass's ns and which pass ran first.
        if (call >= 600 && call < 700)
          std::fprintf(stderr, "write-back call %llu: %ux%u at (%u,%u) pitch %u, %u bytes an element, %s, endian %u, %zu bytes: "
                       "shipped %llu ns, first version %llu ns, memcpy %llu ns, first pass %s\n",
                       (unsigned long long)call, w.width, w.height, w.x, w.y, w.pitch, w.element,
                       w.depth ? (w.float24 ? "depth float24" : "depth unorm24") : "colour", w.endian, bytes,
                       (unsigned long long)ns[0], (unsigned long long)ns[1], (unsigned long long)ns[2],
                       kOrders[permutation][0] == 0 ? "shipped" : kOrders[permutation][0] == 1 ? "first version" : "memcpy");
      }
    }
    const uint32_t element = w.element;
    CountSwapped(g_swapped.write_backs, uint64_t(w.width) * w.height * element);
    if (textures_) textures_->QueueMemoryChanged(w.base, w.base + w.pitch * ((w.y + w.height + 31) & ~31u) * element);
    GuestMemoryWritten(w.base, w.base + w.pitch * ((w.y + w.height + 31) & ~31u) * element);
    w.state->landed.store(w.signature, std::memory_order_release);
    w.state->pending = false;
    ReleaseReadback(w.buffer);
  }
  b.write_backs.clear();
}

bool VulkanRenderer::ReadImageRGBA8(Image& image, VkImageLayout& layout, uint32_t x, uint32_t y, uint32_t width,
                                    uint32_t height, std::vector<uint32_t>& pixels) {
  Flush();
  WaitIdle();
  Buffer readback;
  if (!CreateBuffer(device_, VkDeviceSize(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, readback)) return false;
  const bool ok = device_.Submit([&](VkCommandBuffer cb) {
    Transition(cb, image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageOffset = {int32_t(x), int32_t(y), 0};
    region.imageExtent = {width, height, 1};
    device_.fn().vkCmdCopyImageToBuffer(cb, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
  });
  if (ok) {
    pixels.resize(size_t(width) * height);
    std::memcpy(pixels.data(), readback.mapped, pixels.size() * 4);
    TexelsToRGBA8(image.format, pixels);
  }
  DestroyBuffer(device_, readback);
  return ok;
}

bool VulkanRenderer::ReadResolvedRawForTools(uint32_t dest_base, uint32_t& width, uint32_t& height,
                                             uint32_t& bytes_per_texel, std::vector<uint8_t>& bytes) {
  const auto it = resolved_.find(dest_base & 0x1FFFFFFF);
  if (it == resolved_.end() || !it->second.image.image || it->second.depth) return false;
  Resolved& r = it->second;
  switch (r.image.format) {
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R16G16B16A16_UNORM:
    case VK_FORMAT_R16G16B16A16_SNORM:
    case VK_FORMAT_R32G32_SFLOAT:
      bytes_per_texel = 8;
      break;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
      bytes_per_texel = 16;
      break;
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R16G16_UNORM:
    case VK_FORMAT_R16G16_SNORM:
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
      bytes_per_texel = 4;
      break;
    default:
      return false;
  }
  width = r.width * r.scale, height = r.height * r.scale;
  Flush();
  WaitIdle();
  Buffer readback;
  if (!CreateBuffer(device_, VkDeviceSize(width) * height * bytes_per_texel, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true,
                    readback)) {
    return false;
  }
  const bool ok = device_.Submit([&](VkCommandBuffer cb) {
    Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageOffset = {int32_t(r.x * r.scale), int32_t(r.y * r.scale), 0};
    region.imageExtent = {width, height, 1};
    device_.fn().vkCmdCopyImageToBuffer(cb, r.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
  });
  if (ok) {
    bytes.resize(size_t(width) * height * bytes_per_texel);
    std::memcpy(bytes.data(), readback.mapped, bytes.size());
  }
  DestroyBuffer(device_, readback);
  return ok;
}

void VulkanRenderer::TexelsToRGBA8(VkFormat format, std::vector<uint32_t>& pixels) {
  switch (format) {
    case VK_FORMAT_B8G8R8A8_UNORM:
      for (uint32_t& p : pixels) p = (p & 0xFF00FF00u) | (p & 0xFF) << 16 | ((p >> 16) & 0xFF);
      break;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32: {
      // Red in bits 0-9 (A2B10G10R10) or 20-29 (A2R10G10B10), green in 10-19, the other in the rest; alpha 30-31.
      const bool red_low = format == VK_FORMAT_A2B10G10R10_UNORM_PACK32;
      auto to8 = [](uint32_t v10) { return (v10 * 255 + 511) / 1023; };
      for (uint32_t& p : pixels) {
        const uint32_t low = to8(p & 0x3FF), green = to8((p >> 10) & 0x3FF), high = to8((p >> 20) & 0x3FF);
        const uint32_t red = red_low ? low : high, blue = red_low ? high : low;
        p = red | green << 8 | blue << 16 | ((p >> 30) * 85) << 24;
      }
      break;
    }
    default:
      break;
  }
}

void VulkanRenderer::Swap(uint32_t, uint32_t width, uint32_t height, const uint32_t* regs) {
  Flush();  // a frame boundary: nothing stays pending across it
  Timer call_timer(stats_.ns_swap_calls);
  if (export_frames_) --export_frames_;
  // Pages written often are forgotten slowly: one the title stops writing is watched again after a while.
  if (vram_writes_ && ++hot_decay_frames_ >= 600) {
    hot_decay_frames_ = 0;
    const size_t pages = ((size_t(mirror_bytes_) >> kGuestPageShift) / 64 + 1) * 64;
    for (size_t i = 0; i < pages; ++i) {
      const uint8_t n = vram_writes_[i].load(std::memory_order_relaxed);
      if (n) vram_writes_[i].store(uint8_t(n / 2), std::memory_order_relaxed);
    }
  }
  pipeline_waits_this_frame_ = 0;
  // The recipes of earlier runs, a little each frame until all are queued (2 ms here: menus and loading screens
  // swap too).
  if (warm_next_ < recipes_loaded_) {
    const sys::WaitScope waits(sys::WaitCause::kPipeline);
    WarmUpPipelines(std::chrono::microseconds(2000));
  }
  if (samples_ > VK_SAMPLE_COUNT_1_BIT) {
    for (auto& [key, s] : surfaces_) {
      if (s->unpaired_this_frame && !s->paired && s->ms.image) DropSamples(*s);
      s->unpaired_this_frame = s->paired = false;
    }
    FreeSpareSamples(false);
  }
  CheckAuditedWrites();
  if (textures_) textures_->NewFrame();  // the CPU may have written any texture since
  // Textures not used for a while (the title moved on) are dropped, now and then, once there are many: the cache
  // otherwise grows for as long as the title runs. Freed after the open batch has run (batches before may read them).
  if (textures_ && ++evict_frames_ >= 300) {
    evict_frames_ = 0;
    if (textures_->texture_count() > 1024) EvictTextures(1200);
  }
  Timer swap_timer(stats_.ns_swaps);
  // The front buffer is a texture in guest memory, usually the last resolve's destination. When it is exactly that
  // (same address, k_8_8_8_8 read with the endianness it was written with, the colour components unswizzled), the
  // frame is that resolve's source surface on the GPU and nothing is read back.
  Frame next;
  const TextureFetch fetch = TextureFetch::Parse(regs + reg::kFetchConstants);
  if (front_buffers_.insert(fetch.base & 0x1FFFFFFF).second) {
    // A front buffer seen for the first time: a resolve there before now stayed on the GPU only.
    const auto it = resolved_.find(fetch.base & 0x1FFFFFFF);
    if (it != resolved_.end()) WriteBackResolved(it->first, it->second);
  }
  // A front buffer that is a resolve kept on the GPU, read as the resolve's image shows it (an 8-bit resolve, its
  // red/blue swap undone by the fetch swizzle or absent): presented from that image.
  const uint32_t front = fetch.base & 0x1FFFFFFF;
  const auto front_resolve = resolved_.find(front);
  // The same for a 10-bit front buffer (k_2_10_10_10, or its AS_16_16_16_16 form) resolved into a 10-bit image.
  const bool eight_bit = fetch.format == 6, ten_bit = fetch.format == 7 || fetch.format == 54;
  if (front_resolve != resolved_.end() && fetch.type == 2 && (eight_bit || ten_bit)) {
    Resolved& r = front_resolve->second;
    const uint32_t swizzle = fetch.swizzle & 0x1FF, rgb = 0 | 1 << 3 | 2 << 6, bgr = 2 | 1 << 3 | 0 << 6;
    const VkFormat in_order = eight_bit ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    const VkFormat swapped = eight_bit ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_A2R10G10B10_UNORM_PACK32;
    const bool as_shown = (r.image.format == in_order && swizzle == rgb) || (r.image.format == swapped && swizzle == bgr);
    if (as_shown && fetch.endian == r.endian && r.x == 0 && r.y == 0) {
      next.width = std::min({width ? width : fetch.width, fetch.width, r.width}) * r.scale;
      next.height = std::min({height ? height : fetch.height, fetch.height, r.height}) * r.scale;
      next.on_gpu = true;
      next.number = frame_.number + 1;
      frame_ = std::move(next);
      frame_surface_ = nullptr;
      frame_resolved_ = &r;
      frame_x_ = frame_y_ = 0;
      front_on_gpu_.insert(front);
      return;
    }
  }
  front_on_gpu_.erase(front);
  frame_resolved_ = nullptr;
  const LastResolve& lr = last_resolve_;
  if (lr.surface && lr.plain && fetch.type == 2 && fetch.format == 6 && (fetch.base & 0x1FFFFFFF) == lr.dest_base &&
      fetch.endian == lr.endian && (fetch.swizzle & 0x1FF) == (0 | 1 << 3 | 2 << 6) && lr.x == 0 && lr.y == 0) {
    next.width = std::min({width ? width : fetch.width, fetch.width, lr.width}) * scale_;
    next.height = std::min({height ? height : fetch.height, fetch.height, lr.height}) * scale_;
    next.on_gpu = true;
    next.number = frame_.number + 1;
    frame_ = std::move(next);
    frame_surface_ = lr.surface;
    frame_x_ = lr.x * scale_, frame_y_ = lr.y * scale_;
    return;
  }
  frame_surface_ = nullptr;
  std::string error;
  std::vector<uint32_t> texels;
  uint32_t tw = 0, th = 0;
  WaitIdle();  // the front buffer read from guest memory: resolves written into it first
  if (!textures_ || !textures_->ReadRGBA8(regs + reg::kFetchConstants, tw, th, texels, error)) {
    Fail("swap: " + error);
    return;
  }
  next.width = std::min(width ? width : tw, tw);
  next.height = std::min(height ? height : th, th);
  next.pixels.resize(size_t(next.width) * next.height);
  for (uint32_t y = 0; y < next.height; ++y) {
    std::memcpy(&next.pixels[size_t(y) * next.width], &texels[size_t(y) * tw], size_t(next.width) * 4);
  }
  // Through the gamma ramp, as presented.
  for (uint32_t& px : next.pixels) {
    px = (px & 0xFF000000u) | gamma_lut_[0][px & 0xFF] | uint32_t(gamma_lut_[1][(px >> 8) & 0xFF]) << 8 |
         uint32_t(gamma_lut_[2][(px >> 16) & 0xFF]) << 16;
  }
  next.number = frame_.number + 1;
  frame_ = std::move(next);
}

std::vector<uint32_t> BuildGammaShader();  // gamma_shader.cpp
std::vector<uint32_t> BuildDepthCopyShader(bool fused, bool stencil = false);  // depth_shader.cpp
struct TessellationConstants {
  uint32_t set, binding;
  uint32_t vertex_base_index, vertex_index_min, vertex_index_max, factor_min, factor_max;
};
std::vector<uint32_t> BuildTessellationVertexShader(bool adaptive, const TessellationConstants& constants);  // tess_shader.cpp
std::vector<uint32_t> BuildTessellationControlShader(bool quads, bool adaptive, uint32_t inputs, uint32_t outputs,
                                                     const TessellationConstants& constants);

VkShaderModule VulkanRenderer::TessellationModule(bool control, bool quads, bool patch_indexed, bool adaptive) {
  VkShaderModule& module = control ? tess_control_modules_[uint32_t(quads) << 2 | uint32_t(patch_indexed) << 1 | uint32_t(adaptive)]
                                   : tess_vertex_modules_[uint32_t(adaptive)];
  if (module) return module;
  using SC = SpirvShaderTranslator::SystemConstants;
  const TessellationConstants constants{SpirvShaderTranslator::kDescriptorSetConstants,
                                        SpirvShaderTranslator::kConstantBufferSystem,
                                        uint32_t(offsetof(SC, vertex_base_index)),
                                        uint32_t(offsetof(SC, vertex_index_min)),
                                        uint32_t(offsetof(SC, vertex_index_max)),
                                        uint32_t(offsetof(SC, tessellation_factor_range_min)),
                                        uint32_t(offsetof(SC, tessellation_factor_range_max))};
  const uint32_t corners = quads ? 4 : 3;
  const uint32_t inputs = adaptive ? corners : patch_indexed ? 1 : corners;
  const uint32_t outputs = adaptive || patch_indexed ? 1 : corners;
  const std::vector<uint32_t> code = control ? BuildTessellationControlShader(quads, adaptive, inputs, outputs, constants)
                                             : BuildTessellationVertexShader(adaptive, constants);
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  info.codeSize = code.size() * 4;
  info.pCode = code.data();
  if (device_.fn().vkCreateShaderModule(device_.device(), &info, nullptr, &module) != VK_SUCCESS) module = VK_NULL_HANDLE;
  return module;
}
std::vector<uint32_t> BuildScaleShader();      // scale_shader.cpp
std::vector<uint32_t> BuildDepthWordShader();  // depth_word_shader.cpp
std::vector<uint32_t> BuildMemExportApplyShader();  // memexport_apply_shader.cpp

bool VulkanRenderer::MemExportApplyPass() {
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  const VkDescriptorSetLayoutBinding bindings[2] = {
      {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
      {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
  VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  layout_info.bindingCount = 2;
  layout_info.pBindings = bindings;
  if (f.vkCreateDescriptorSetLayout(d, &layout_info, nullptr, &memexport_apply_layout_) != VK_SUCCESS) {
    return Fail("memexport apply set layout");
  }
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 24};
  VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pipeline_layout_info.setLayoutCount = 1;
  pipeline_layout_info.pSetLayouts = &memexport_apply_layout_;
  pipeline_layout_info.pushConstantRangeCount = 1;
  pipeline_layout_info.pPushConstantRanges = &push;
  if (f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &memexport_apply_pipeline_layout_) != VK_SUCCESS) {
    return Fail("memexport apply pipeline layout");
  }
  const std::vector<uint32_t> code = BuildMemExportApplyShader();
  VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module_info.codeSize = code.size() * 4;
  module_info.pCode = code.data();
  VkShaderModule module = VK_NULL_HANDLE;
  if (f.vkCreateShaderModule(d, &module_info, nullptr, &module) != VK_SUCCESS) return Fail("memexport apply shader");
  VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  pipeline_info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = memexport_apply_pipeline_layout_;
  const VkResult created = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &memexport_apply_pipeline_);
  f.vkDestroyShaderModule(d, module, nullptr);
  if (created != VK_SUCCESS) {
    memexport_apply_pipeline_ = VK_NULL_HANDLE;
    return Fail("memexport apply pipeline");
  }
  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 1;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &size;
  if (f.vkCreateDescriptorPool(d, &pool_info, nullptr, &memexport_apply_pool_) != VK_SUCCESS) {
    return Fail("memexport apply pool");
  }
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = memexport_apply_pool_;
  alloc.descriptorSetCount = 1;
  alloc.pSetLayouts = &memexport_apply_layout_;
  if (f.vkAllocateDescriptorSets(d, &alloc, &memexport_apply_set_) != VK_SUCCESS) return Fail("memexport apply set");
  const VkDescriptorBufferInfo infos[2] = {{memexport_log_.buffer, 0, VK_WHOLE_SIZE}, {vram_guest_.buffer, 0, VK_WHOLE_SIZE}};
  VkWriteDescriptorSet writes[2];
  for (uint32_t i = 0; i < 2; ++i) {
    writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, memexport_apply_set_, i, 0, 1,
                 VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &infos[i], nullptr};
  }
  f.vkUpdateDescriptorSets(d, 2, writes, 0, nullptr);
  return true;
}

bool VulkanRenderer::CreateMemExportLog(uint32_t batch_dwords) {
  const Functions& f = device_.fn();
  DestroyBuffer(device_, memexport_log_);
  memexport_log_batch_dwords_ = 0;
  if (!CreateBuffer(device_, VkDeviceSize(batch_dwords) * 4 * kBatches,
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                    false, memexport_log_)) {
    memexport_log_ = {};
    return false;
  }
  const VkBuffer log = memexport_log_.buffer;
  const VkDeviceSize log_bytes = VkDeviceSize(batch_dwords) * 4 * kBatches;
  if (!device_.Submit([&](VkCommandBuffer cb) { f.vkCmdFillBuffer(cb, log, 0, log_bytes, 0); })) {
    DestroyBuffer(device_, memexport_log_);
    memexport_log_ = {};
    return false;
  }
  for (Batch& b : batches_) b.memexport_log_used = 0;
  memexport_log_batch_dwords_ = batch_dwords;
  stats_.memexport_log_batch_dwords = batch_dwords;
  const VkDescriptorBufferInfo log_info{memexport_log_.buffer, 0, VK_WHOLE_SIZE};
  VkWriteDescriptorSet writes[2];
  uint32_t count = 0;
  writes[count++] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, shared_set_, SpirvShaderTranslator::kMemExportLogBinding,
                     0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &log_info, nullptr};
  if (memexport_apply_set_) {
    writes[count++] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, memexport_apply_set_, 0, 0, 1,
                       VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &log_info, nullptr};
  }
  f.vkUpdateDescriptorSets(device_.device(), count, writes, 0, nullptr);
  return true;
}

bool VulkanRenderer::GrowMemExportLog(uint64_t dwords) {
  // Every batch run and its logs landed first: the regions move, and the sets that bind the log are rewritten.
  constexpr uint32_t kStep = 1u << 18;  // 1 MB
  const uint32_t before = memexport_log_batch_dwords_;
  const uint32_t want = std::min(std::max(AlignUp(uint32_t(dwords), kStep), before * 2), kMemExportLogMostDwords);
  if (batch_open_) Flush();
  for (uint32_t i = 0; i < kBatches; ++i) WaitBatch(i, sys::WaitCause::kMemExport);
  if (CreateMemExportLog(want)) {
    ++stats_.memexport_log_grows;
    return true;
  }
  if (!CreateMemExportLog(before)) Fail("memexport log buffer");
  return false;
}

void VulkanRenderer::ApplyMemExportLogs(VkCommandBuffer cb, const std::vector<uint32_t>& batches) {
  const Functions& f = device_.fn();
  VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
  barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
  VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &barrier;
  f.vkCmdPipelineBarrier2(cb, &dependency);
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, memexport_apply_pipeline_);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, memexport_apply_pipeline_layout_, 0, 1,
                            &memexport_apply_set_, 0, nullptr);
  barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
  for (uint32_t index : batches) {
    const Batch& other = batches_[index];
    for (const LoggedExport& e : other.memexport_logs) {
      if (!e.stride) continue;
      const uint32_t invocations = e.entries / e.stride;
      ++stats_.memexport_reapplied;
      for (uint32_t k = 0; k < e.stride; ++k) {
        for (const VkBufferCopy& region : upload_regions_) {
          const uint32_t apply[6] = {e.first_dword, invocations, e.stride, k, uint32_t(region.dstOffset / 4),
                                     uint32_t((region.dstOffset + region.size) / 4)};
          f.vkCmdPushConstants(cb, memexport_apply_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof apply, apply);
          f.vkCmdDispatch(cb, (invocations + 63) / 64, 1, 1);
        }
        f.vkCmdPipelineBarrier2(cb, &dependency);  // an invocation's later entries after its earlier ones
      }
    }
  }
  barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  f.vkCmdPipelineBarrier2(cb, &dependency);
}

bool VulkanRenderer::DepthWordPass() {
  if (depth_word_pipeline_) return true;
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                             VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
  VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  layout_info.bindingCount = 1;
  layout_info.pBindings = &binding;
  if (f.vkCreateDescriptorSetLayout(d, &layout_info, nullptr, &depth_word_layout_) != VK_SUCCESS) return Fail("depth word set layout");
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 20};
  VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pipeline_layout_info.setLayoutCount = 1;
  pipeline_layout_info.pSetLayouts = &depth_word_layout_;
  pipeline_layout_info.pushConstantRangeCount = 1;
  pipeline_layout_info.pPushConstantRanges = &push;
  if (f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &depth_word_pipeline_layout_) != VK_SUCCESS) {
    return Fail("depth word pipeline layout");
  }
  const std::vector<uint32_t> code = BuildDepthWordShader();
  VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module_info.codeSize = code.size() * 4;
  module_info.pCode = code.data();
  VkShaderModule module = VK_NULL_HANDLE;
  if (f.vkCreateShaderModule(d, &module_info, nullptr, &module) != VK_SUCCESS) return Fail("depth word shader");
  VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  pipeline_info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = depth_word_pipeline_layout_;
  VkPipeline pipeline = VK_NULL_HANDLE;
  const VkResult created = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
  f.vkDestroyShaderModule(d, module, nullptr);
  if (created != VK_SUCCESS) return Fail("depth word pipeline");
  // One set for the one buffer (written again when the buffer grows, the batches before it done).
  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 1;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &size;
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorSetCount = 1;
  alloc.pSetLayouts = &depth_word_layout_;
  if (f.vkCreateDescriptorPool(d, &pool_info, nullptr, &depth_word_pool_) != VK_SUCCESS ||
      (alloc.descriptorPool = depth_word_pool_, f.vkAllocateDescriptorSets(d, &alloc, &depth_word_set_)) != VK_SUCCESS) {
    f.vkDestroyPipeline(d, pipeline, nullptr);
    return Fail("depth word set");
  }
  depth_word_pipeline_ = pipeline;
  return true;
}

bool VulkanRenderer::ScalePass() {
  if (scale_pipeline_) return true;
  if (!DepthPass()) return false;  // its per-batch pools hold the sets
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
  VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  layout_info.bindingCount = 1;
  layout_info.pBindings = &binding;
  if (f.vkCreateDescriptorSetLayout(d, &layout_info, nullptr, &scale_layout_) != VK_SUCCESS) return Fail("scale set layout");
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 20};
  VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pipeline_layout_info.setLayoutCount = 1;
  pipeline_layout_info.pSetLayouts = &scale_layout_;
  pipeline_layout_info.pushConstantRangeCount = 1;
  pipeline_layout_info.pPushConstantRanges = &push;
  if (f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &scale_pipeline_layout_) != VK_SUCCESS) {
    return Fail("scale pipeline layout");
  }
  const std::vector<uint32_t> code = BuildScaleShader();
  VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module_info.codeSize = code.size() * 4;
  module_info.pCode = code.data();
  VkShaderModule module = VK_NULL_HANDLE;
  if (f.vkCreateShaderModule(d, &module_info, nullptr, &module) != VK_SUCCESS) return Fail("scale shader");
  VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  pipeline_info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = scale_pipeline_layout_;
  const VkResult created = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &scale_pipeline_);
  f.vkDestroyShaderModule(d, module, nullptr);
  if (created != VK_SUCCESS) return Fail("scale pipeline");
  return true;
}

bool VulkanRenderer::ScaleOnGpu(VkCommandBuffer cb, Image& image, VkImageLayout& layout, int32_t x, int32_t y,
                                uint32_t width, uint32_t height, int32_t bias) {
  if (!ScalePass()) return false;
  const Functions& f = device_.fn();
  if (depth_sets_ >= kDepthSets) return Fail("scale set: the pool is full");  // the caller flushes before recording
  VkDescriptorSet set = VK_NULL_HANDLE;
  VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  alloc.descriptorPool = batch().depth_pool;
  alloc.descriptorSetCount = 1;
  alloc.pSetLayouts = &scale_layout_;
  if (f.vkAllocateDescriptorSets(device_.device(), &alloc, &set) != VK_SUCCESS) return Fail("scale set");
  ++depth_sets_;
  const VkDescriptorImageInfo target{VK_NULL_HANDLE, image.view, VK_IMAGE_LAYOUT_GENERAL};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstSet = set;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  write.pImageInfo = &target;
  f.vkUpdateDescriptorSets(device_.device(), 1, &write, 0, nullptr);
  Transition(cb, image, layout, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT);
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, scale_pipeline_);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, scale_pipeline_layout_, 0, 1, &set, 0, nullptr);
  struct {
    int32_t x, y;
    uint32_t width, height;
    float scale;
  } region{x, y, width, height, std::ldexp(1.0f, bias)};
  f.vkCmdPushConstants(cb, scale_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(region), &region);
  f.vkCmdDispatch(cb, (width + 7) / 8, (height + 7) / 8, 1);
  ++stats_.resolves_biased_on_gpu;
  return true;
}

std::vector<uint32_t> BuildFixed16ResolveShader(uint32_t mode);  // fixed16_shader.cpp

bool VulkanRenderer::Fixed16Pass(Fixed16Mode mode) {
  VkPipeline& pipeline = fixed16_pipelines_[mode];
  if (pipeline) return true;
  if (!DepthPass()) return false;  // its set layout and per-batch pools
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  if (!fixed16_pipeline_layout_) {
    const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline_layout_info.setLayoutCount = 1;
    pipeline_layout_info.pSetLayouts = &depth_layout_;
    pipeline_layout_info.pushConstantRangeCount = 1;
    pipeline_layout_info.pPushConstantRanges = &push;
    if (f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &fixed16_pipeline_layout_) != VK_SUCCESS) {
      return Fail("fixed16 resolve pipeline layout");
    }
  }
  const std::vector<uint32_t> code = BuildFixed16ResolveShader(mode);
  VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module_info.codeSize = code.size() * 4;
  module_info.pCode = code.data();
  VkShaderModule module = VK_NULL_HANDLE;
  if (f.vkCreateShaderModule(d, &module_info, nullptr, &module) != VK_SUCCESS) return Fail("fixed16 resolve shader");
  VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  pipeline_info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = fixed16_pipeline_layout_;
  const VkResult created = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
  f.vkDestroyShaderModule(d, module, nullptr);
  if (created != VK_SUCCESS) return Fail("fixed16 resolve pipeline");
  return true;
}

std::vector<uint32_t> BuildViewsResolveShader(bool any_format);  // views_resolve_shader.cpp

bool VulkanRenderer::ViewsResolveFormat(VkFormat format) {
  if (format == VK_FORMAT_R16G16B16A16_SFLOAT) return true;
  if (!device_.storage_write_without_format()) return false;
  switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_R32G32B32A32_SFLOAT:
      break;
    default:
      return false;
  }
  const auto known = views_resolve_formats_.find(format);
  if (known != views_resolve_formats_.end()) return known->second;
  VkFormatProperties props{};
  device_.fn().vkGetPhysicalDeviceFormatProperties(device_.physical(), format, &props);
  const bool storage = (props.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
  views_resolve_formats_[format] = storage;
  return storage;
}

bool VulkanRenderer::ViewsResolvePass(bool any_format) {
  VkPipeline& pipeline = any_format ? views_resolve_any_pipeline_ : views_resolve_pipeline_;
  if (pipeline) return true;
  if (!DepthPass()) return false;  // its set layout, pipeline layout and per-batch pools
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  const std::vector<uint32_t> code = BuildViewsResolveShader(any_format);
  VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module_info.codeSize = code.size() * 4;
  module_info.pCode = code.data();
  VkShaderModule module = VK_NULL_HANDLE;
  if (f.vkCreateShaderModule(d, &module_info, nullptr, &module) != VK_SUCCESS) return Fail("views resolve shader");
  VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  pipeline_info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = depth_pipeline_layout_;
  const VkResult created = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
  f.vkDestroyShaderModule(d, module, nullptr);
  if (created != VK_SUCCESS) return Fail("views resolve pipeline");
  return true;
}

bool VulkanRenderer::DepthPass() {
  if (depth_pipeline_) return true;
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                                              {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
  VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  layout_info.bindingCount = 2;
  layout_info.pBindings = bindings;
  if (f.vkCreateDescriptorSetLayout(d, &layout_info, nullptr, &depth_layout_) != VK_SUCCESS) return Fail("depth copy set layout");
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
  VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pipeline_layout_info.setLayoutCount = 1;
  pipeline_layout_info.pSetLayouts = &depth_layout_;
  pipeline_layout_info.pushConstantRangeCount = 1;
  pipeline_layout_info.pPushConstantRanges = &push;
  if (f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &depth_pipeline_layout_) != VK_SUCCESS) {
    return Fail("depth copy pipeline layout");
  }
  const std::vector<uint32_t> code = BuildDepthCopyShader(false);
  VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module_info.codeSize = code.size() * 4;
  module_info.pCode = code.data();
  VkShaderModule module = VK_NULL_HANDLE;
  if (f.vkCreateShaderModule(d, &module_info, nullptr, &module) != VK_SUCCESS) return Fail("depth copy shader");
  VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  pipeline_info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = depth_pipeline_layout_;
  const VkResult created = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &depth_pipeline_);
  f.vkDestroyShaderModule(d, module, nullptr);
  if (created != VK_SUCCESS) return Fail("depth copy pipeline");
  {
    VkDescriptorSetLayoutBinding fused_bindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo fused_layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    fused_layout_info.bindingCount = 3;
    fused_layout_info.pBindings = fused_bindings;
    if (f.vkCreateDescriptorSetLayout(d, &fused_layout_info, nullptr, &depth_fused_layout_) != VK_SUCCESS) {
      return Fail("fused depth copy set layout");
    }
    const VkPushConstantRange fused_push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 56};
    VkPipelineLayoutCreateInfo fused_pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    fused_pipeline_layout_info.setLayoutCount = 1;
    fused_pipeline_layout_info.pSetLayouts = &depth_fused_layout_;
    fused_pipeline_layout_info.pushConstantRangeCount = 1;
    fused_pipeline_layout_info.pPushConstantRanges = &fused_push;
    if (f.vkCreatePipelineLayout(d, &fused_pipeline_layout_info, nullptr, &depth_fused_pipeline_layout_) != VK_SUCCESS) {
      return Fail("fused depth copy pipeline layout");
    }
    const std::vector<uint32_t> fused_code = BuildDepthCopyShader(true);
    VkShaderModuleCreateInfo fused_module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    fused_module_info.codeSize = fused_code.size() * 4;
    fused_module_info.pCode = fused_code.data();
    VkShaderModule fused_module = VK_NULL_HANDLE;
    if (f.vkCreateShaderModule(d, &fused_module_info, nullptr, &fused_module) != VK_SUCCESS) {
      return Fail("fused depth copy shader");
    }
    VkComputePipelineCreateInfo fused_info = pipeline_info;
    fused_info.stage.module = fused_module;
    fused_info.layout = depth_fused_pipeline_layout_;
    const VkResult fused_created = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &fused_info, nullptr, &depth_fused_pipeline_);
    f.vkDestroyShaderModule(d, fused_module, nullptr);
    if (fused_created != VK_SUCCESS) return Fail("fused depth copy pipeline");
  }
  if (device_.storage_image_extended_formats()) {
    // With the stencil (r8ui storage: without it the stencil stays 0, as before): the depth copy's bindings, then the
    // stencil aspect and its R8UI image; one layout for the plain and the fused copy.
    const VkDescriptorSetLayoutBinding stencil_bindings[5] = {
        {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo stencil_layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    stencil_layout_info.bindingCount = 5;
    stencil_layout_info.pBindings = stencil_bindings;
    if (f.vkCreateDescriptorSetLayout(d, &stencil_layout_info, nullptr, &depth_stencil_layout_) != VK_SUCCESS) {
      return Fail("depth and stencil copy set layout");
    }
    const VkPushConstantRange stencil_push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
    VkPipelineLayoutCreateInfo stencil_pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    stencil_pipeline_layout_info.setLayoutCount = 1;
    stencil_pipeline_layout_info.pSetLayouts = &depth_stencil_layout_;
    stencil_pipeline_layout_info.pushConstantRangeCount = 1;
    stencil_pipeline_layout_info.pPushConstantRanges = &stencil_push;
    if (f.vkCreatePipelineLayout(d, &stencil_pipeline_layout_info, nullptr, &depth_stencil_pipeline_layout_) != VK_SUCCESS) {
      return Fail("depth and stencil copy pipeline layout");
    }
    for (bool fused : {false, true}) {
      const std::vector<uint32_t> stencil_code = BuildDepthCopyShader(fused, true);
      VkShaderModuleCreateInfo stencil_module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      stencil_module_info.codeSize = stencil_code.size() * 4;
      stencil_module_info.pCode = stencil_code.data();
      VkShaderModule stencil_module = VK_NULL_HANDLE;
      if (f.vkCreateShaderModule(d, &stencil_module_info, nullptr, &stencil_module) != VK_SUCCESS) {
        return Fail("depth and stencil copy shader");
      }
      VkComputePipelineCreateInfo stencil_info = pipeline_info;
      stencil_info.stage.module = stencil_module;
      stencil_info.layout = depth_stencil_pipeline_layout_;
      const VkResult stencil_created = f.vkCreateComputePipelines(
          d, VK_NULL_HANDLE, 1, &stencil_info, nullptr, fused ? &depth_stencil_fused_pipeline_ : &depth_stencil_pipeline_);
      f.vkDestroyShaderModule(d, stencil_module, nullptr);
      if (stencil_created != VK_SUCCESS) return Fail("depth and stencil copy pipeline");
    }
  }
  // Sets of any layout (a fused one takes a second storage image; with the stencil, one more of each).
  const VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2 * kDepthSets},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 * kDepthSets}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = kDepthSets;
  pool_info.poolSizeCount = 2;
  pool_info.pPoolSizes = sizes;
  for (Batch& b : batches_) {
    if (f.vkCreateDescriptorPool(d, &pool_info, nullptr, &b.depth_pool) != VK_SUCCESS) return Fail("depth copy pool");
  }
  return true;
}

void VulkanRenderer::TrimResolvesBelow(uint32_t dest_base) {
  // A resolve landing inside the memory an earlier one (at a lower address) still has to write back: that one keeps
  // only its rows above it, else its write-back would put its older rows over this one's (a frame resolved in bands
  // after a resolve of the whole height to the first band's address).
  for (auto& [base, r] : resolved_) {
    if (base >= dest_base || !r.stale || !r.pitch || !r.height) continue;
    const uint64_t element = ResolveTexelBytes(r.image.format);
    const uint64_t row_bytes = uint64_t(r.pitch) * element;
    if (uint64_t(dest_base) >= base + row_bytes * ((uint64_t(r.y) + r.height + 31) & ~uint64_t(31))) continue;
    const uint32_t kept = uint32_t((uint64_t(dest_base) - base) / row_bytes) & ~31u;
    if (kept <= r.y) {
      r.stale = false;
      r.width = r.height = 0;
    } else {
      r.height = std::min(r.height, kept - r.y);
    }
  }
}

uint32_t VulkanRenderer::ResolveDestEnd(uint32_t dest_base, uint32_t dest_pitch, uint32_t bottom, bool is_depth,
                                        uint32_t dest_format) const {
  // The destination's texel size: 64-bit formats (k_16_16_16_16 and its float and EXPAND forms, k_32_32 and
  // k_32_32_FLOAT) and 128-bit ones; with 4 bytes, half of a k_16_16_16_16 resolve stayed stale in a title whose
  // textures are watched (Call of Duty: Black Ops's HDR bloom). Whole tiled rows of 32.
  const uint32_t element = is_depth                                                                      ? 4
                           : dest_format == 26 || dest_format == 29 || dest_format == 32 ||
                                     dest_format == 34 || dest_format == 37                              ? 8
                           : dest_format == 35 || dest_format == 38                                      ? 16
                                                                                                         : 4;
  const uint64_t rows = (uint64_t(bottom) + 31) & ~uint64_t(31);
  return uint32_t(std::min<uint64_t>(dest_base + rows * ((dest_pitch + 31) & ~31u) * element, mirror_bytes_));
}

void VulkanRenderer::WriteBackResolvesUnder(uint32_t begin, uint32_t end) {
  for (auto& [base, r] : resolved_) {
    if (base >= end) break;
    if (!r.stale || !r.pitch || !r.height) continue;
    const uint64_t element = ResolveTexelBytes(r.image.format);
    if (uint64_t(base) + uint64_t(r.pitch) * element * ((uint64_t(r.y) + r.height + 31) & ~uint64_t(31)) <= begin) continue;
    QueueWriteBack(base, r);
  }
}

void VulkanRenderer::SeedJoinedRows(uint32_t own_base, uint32_t dest_base, uint32_t dest_pitch, int32_t dest_dy,
                                    uint32_t rows) {
  // Far Cry 3 resolves a 640x352 k_32_FLOAT buffer to 14260000, then a k_8_8_8_8 one to 14184000 right above it,
  // then light in a few rectangles to 14260000 as k_8_8_8_8: those joined the k_8_8_8_8 image at row 352, whose rows
  // there held nothing, and the texture over 14260000 read memory below the rectangles (noise over the bottom of
  // the lit scene, black live). The console's memory holds the k_32_FLOAT words around them.
  const auto joined = resolved_.find(dest_base);
  if (!textures_ || !rows || joined == resolved_.end() || !joined->second.image.image) return;
  Resolved& r = joined->second;
  if (ResolveTexelBytes(r.image.format) != 4 || r.depth) return;
  const uint32_t pitch = (dest_pitch + 31) & ~31u;
  const uint64_t row_bytes = uint64_t(pitch) * 4;
  // The newest other resolve kept on the GPU whose rows hold the destination's first one, a whole number of 32-row
  // tiles below its base (at its base itself: its own resolve's image).
  const Resolved* from = nullptr;
  uint32_t from_top = 0;
  uint64_t from_order = 0;
  auto it = resolved_.upper_bound(own_base);
  for (uint32_t looked = 0; it != resolved_.begin() && looked < 16; ++looked) {
    --it;
    const Resolved& c = it->second;
    if (&c == &r || !c.image.image || c.depth || c.pitch != pitch || c.scale != r.scale ||
        ResolveTexelBytes(c.image.format) != 4) {
      continue;
    }
    const uint64_t delta = uint64_t(own_base) - it->first;
    if (delta % (row_bytes * 32)) continue;
    const uint32_t top = uint32_t(delta / row_bytes);
    const TextureCache::GpuSource* source = textures_->FindGpuSource(it->first);
    if (!source || source->image != c.image.image || source->height / std::max(source->scale, 1u) <= top) continue;
    if (!from || source->order > from_order) from = &c, from_top = top, from_order = source->order;
  }
  if (!from || (r.seeded_row == dest_dy && r.seeded_order == from_order)) return;
  const uint32_t s = r.scale;
  const uint32_t copied = std::min(rows, from->image.height / s - from_top);
  if (!EnsureResolveImage(r, r.image.format, std::max(r.image.width, pitch * s), (uint32_t(dest_dy) + copied) * s,
                          r.image.usage)) {
    return;
  }
  EndRendering();
  VkCommandBuffer cb = Record();
  Resolved& source = resolved_.find(own_base - uint32_t(uint64_t(from_top) * row_bytes))->second;
  Transition(cb, source.image, source.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  VkImageCopy region{};
  region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.srcOffset = {0, int32_t(from_top * s), 0};
  region.dstOffset = {0, dest_dy * int32_t(s), 0};
  region.extent = {std::min(pitch * s, std::min(source.image.width, r.image.width)), copied * s, 1};
  device_.fn().vkCmdCopyImage(cb, source.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r.image.image,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  // The copy before the resolve's own writes into the rows, in the same layout (no transition, no barrier of its own).
  VkMemoryBarrier2 seeded{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  seeded.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
  seeded.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
  seeded.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  seeded.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &seeded;
  device_.fn().vkCmdPipelineBarrier2(cb, &dependency);
  // The rows are the image's now: written back and given to textures with the resolve's rectangle.
  const uint32_t y1 = uint32_t(dest_dy) + copied;
  if (r.stale && r.width && r.height) {
    const uint32_t x1 = std::max(r.x + r.width, pitch), bottom = std::max(r.y + r.height, y1);
    r.y = std::min(r.y, uint32_t(dest_dy)), r.x = 0, r.width = x1, r.height = bottom - r.y;
  } else {
    r.x = 0, r.y = uint32_t(dest_dy), r.width = pitch, r.height = copied;
  }
  r.stale = true;
  r.seeded_row = dest_dy;
  r.seeded_order = from_order;
}

void VulkanRenderer::JoinContainingResolve(uint32_t& dest_base, VkFormat format, uint32_t dest_pitch, uint32_t scale,
                                           uint32_t dest_endian, bool depth, uint32_t width, int32_t& dest_dx,
                                           int32_t& dest_dy, uint32_t dest_rows) {
  // A destination within one an earlier resolve kept on the GPU (same pitch, format, scale and kind), at a whole tile
  // of it: that image at the tile's place. The Simpsons Game's split screen resolves each player's half to the full
  // screen's base, the second half's at the base plus x 640's tiled offset; apart, a texture of the whole screen
  // would read the first half only. Depth too: Far Cry 3 draws its frame in two predicated tiles side by side and
  // resolves the second's depth at the base plus x 864's tiled offset; apart, its depth texture found neither image
  // whole and read guest memory, both written back every frame.
  const uint32_t aligned_pitch = (dest_pitch + 31) & ~31u;
  const uint32_t texel_log2 = uint32_t(std::countr_zero(ResolveTexelBytes(format)));
  // A front buffer is presented whole from its own base, never a band of another image: two front buffers back to
  // back (Split/Second's, the second's base the first's end) joined, the second showed a stale frame every other
  // swap.
  if (front_buffers_.count(dest_base)) return;
  for (auto it = resolved_.lower_bound(dest_base); it != resolved_.begin();) {
    --it;
    const Resolved& c = it->second;
    if (!c.image.image || c.image.format != format || c.pitch != aligned_pitch || c.scale != scale ||
        c.endian != dest_endian || c.depth != depth) {
      continue;
    }
    const uint32_t held_rows = c.image.height / c.scale;
    const uint32_t delta = dest_base - it->first;
    // Within the image, or its first row right below it: the next band of a screen resolved in bands (Mirror's
    // Edge resolves rows 0-511, then 512-719 at the base plus 512 rows; apart, a texture of the whole screen found
    // neither image whole and read guest memory, the bands written back first every frame).
    if (uint64_t(delta) > (uint64_t(aligned_pitch) * held_rows << texel_log2)) continue;
    int32_t dx = -1, dy = -1;
    for (uint32_t ty = 0; ty <= held_rows && dx < 0; ty += 32) {
      for (uint32_t tx = 0; tx < aligned_pitch; tx += 32) {
        if (uint32_t(TiledOffset2D(int32_t(tx), int32_t(ty), dest_pitch, texel_log2)) == delta) {
          dx = int32_t(tx), dy = int32_t(ty);
          break;
        }
      }
    }
    // Only where its width fits (a match of the tiled offset elsewhere would write past the image's side); it may
    // reach below the image, which grows to hold it (Test Drive Unlimited's second screen band starts at row 352
    // of the first band's 384-row image).
    if (dx < 0 || uint32_t(dx) + width > c.image.width / c.scale) continue;
    // Beside another, as the halves and tiles above: reaching the destination's right side, or right of the last
    // resolve there on its rows. A tiled offset matches other places too: Far Cry 3's 864-wide resolve to a new
    // 1280-pitch destination matched x 256, row 352 of an older 1280x1760 image below which it lies, joined there
    // instead of its own (0, 0); the texture of the whole destination then found no source and read memory holding
    // another resolve (its overexposed camp).
    // The last resolve's own rectangle, not the union kept for the write-back: Far Cry 3's three 768-wide shadow
    // cascades side by side in a 2304-wide atlas joined in the first frame only, the union then 2304 wide (the
    // second cascade apart, its atlas texture read memory: no shadow map, the lit world black).
    if (dx > 0 && uint32_t(dx) + width != dest_pitch && (uint32_t(dy) != c.last_y || uint32_t(dx) != c.last_x + c.last_width)) {
      continue;
    }
    // Depth beside it only: depth bands one under the other stay sources of their own, which the texture cache
    // composes and stores into in place (its bands and fused targets).
    if (depth && dx == 0) continue;
    // Its rows there first take what memory holds (its own image from before, in another format, included).
    if (!depth && dx == 0 && dy > 0 && dest_rows) SeedJoinedRows(dest_base, it->first, dest_pitch, dy, dest_rows);
    const auto own = resolved_.find(dest_base);
    if (own != resolved_.end()) {
      // An image of its own from before: superseded (its texels now live in the containing one).
      if (own->second.stale) WriteBackResolved(own->first, own->second);
      Record();
      RetireResolveImage(own->second.image);
      if (own->second.small.image) batch().retired.push_back(own->second.small);
      for (Resolved::Spare& s : own->second.spares) {
        RetireResolveImage(s.image);
        if (s.small.image) batch().retired.push_back(s.small);
      }
      if (own->second.stencil.image) batch().retired.push_back(own->second.stencil);
      resolved_.erase(own);
      if (textures_) textures_->DropGpuSources(dest_base, dest_base + 1, "superseded by a containing resolve");
    }
    dest_base = it->first;
    dest_dx = dx, dest_dy = dy;
    return;
  }
}

bool VulkanRenderer::ResolveDepthOnGpu(Surface& surface, int32_t x0, int32_t y0, uint32_t width, uint32_t height,
                                       uint32_t sample_x, uint32_t sample_y, uint32_t sample, uint32_t dest_base,
                                       uint32_t dest_pitch, uint32_t dest_endian, bool d3d_centres, int32_t dest_dx,
                                       int32_t dest_dy) {
  if (!DepthPass()) return false;
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  if (!surface.depth_view) {
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = surface.image.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = surface.image.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    if (f.vkCreateImageView(d, &vi, nullptr, &surface.depth_view) != VK_SUCCESS) return Fail("depth resolve view");
  }
  // The destination's texels: the source's, moved by dest_dx/dest_dy within a containing resolve (JoinContainingResolve).
  const uint32_t pitch = (dest_pitch + 31) & ~31u;
  const int32_t dx0 = x0 + dest_dx, dy0 = y0 + dest_dy;
  if (dx0 < 0 || dy0 < 0 || uint32_t(dx0) >= pitch) return Fail("depth resolve outside its destination");
  width = std::min<uint32_t>(width, pitch - uint32_t(dx0));
  Resolved& r = resolved_[dest_base];
  // At the guest resolution whatever the resolution scale (one host pixel of each guest pixel or sample): a depth
  // texture is data a title samples texel by texel, a shadow map's percentage-closer filter with offsets of one guest
  // texel and getWeights2D's weights on the guest grid. Scaled, the point fetches landed on host texels off that grid
  // and light leaked along shadow edges (Call of Duty: Black Ops's stairs at 2x: thin lit streaks).
  // A 2x MSAA surface drawn as views is the screen at the host's resolution, each sample's layer where the console
  // has that sample: its depth resolved at the host's resolution, read from the sample's layer. A title writing it
  // back as depth and testing the same geometry against it (Mirror's Edge's lights, GEQUAL) then matches every host
  // pixel; at the guest's resolution half of them failed in alternate columns (walls and characters seen through).
  const bool from_views = surface.use_views && surface.views.image && surface.key.depth;
  const uint32_t s = from_views ? scale_ : 1;
  const uint32_t layer = SampleLayer(sample);
  if (from_views && !surface.views_depth[layer]) {
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = surface.views.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = surface.views.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, layer, 1};
    if (f.vkCreateImageView(d, &vi, nullptr, &surface.views_depth[layer]) != VK_SUCCESS) return Fail("depth layer view");
  }
  if (r.image.image && r.scale != s) {
    Record();
    RetireResolveImage(r.image);  // another scale: nothing of it is kept
    r.image = Image{};
    r.layout = VK_IMAGE_LAYOUT_UNDEFINED;
  }
  // An earlier depth resolve's texels in this image, not yet written back, kept (another tile's, beside this one): its
  // rectangle joins this one's. Anything else there (a colour resolve's) is replaced.
  const bool keep = r.image.image && r.stale && r.depth && r.scale == s && r.image.format == VK_FORMAT_R32_SFLOAT &&
                    r.pitch == pitch && r.width && r.height;
  // Rows as resolved (see ResolveOnGpu), with the rows kept.
  const uint32_t rows = std::max(uint32_t(dy0) + height, keep ? r.y + r.height : 0u);
  if (!EnsureResolveImage(r, VK_FORMAT_R32_SFLOAT, pitch * s, rows * s,
                          VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                              VK_IMAGE_USAGE_SAMPLED_BIT)) {
    if (r.stencil.image) batch().retired.push_back(r.stencil);
    resolved_.erase(dest_base);
    return Fail("depth resolve image");
  }
  // A texture that samples this destination among other resolves (TextureCache::FusedDepthTarget), at the guest
  // resolution: the texels stored into its image too, which then needs no copy out of this one.
  std::vector<TextureCache::FusedTarget>& fused = fused_targets_;
  fused.clear();
  if (textures_ && s == 1) textures_->FusedDepthTargets(dest_base, pitch, r.image.image, fused);
  const bool fuse = !fused.empty();
  // One set a dispatch: the resolve's (with the first texture), one more a further texture.
  if (depth_sets_ + std::max<size_t>(fused.size(), 1) > kDepthSets) Flush();  // resets the pool
  // After the draws in the batch. The sample's position in its pixel: bit 0 down, bit 1 right.
  EndRendering();
  VkCommandBuffer cb = Record();
  {
    char facts[160] = "source";
    if (resolve_timing_ && gpu_tag_path_) {
      std::snprintf(facts, sizeof(facts), "source (layer %d, scale %u, fused %zu, stencil %d, joined %d, layout %d)",
                    from_views ? int(layer) : -1, s, fused.size(), int(r.stencil.image != VK_NULL_HANDLE), int(keep),
                    int(from_views ? surface.views_layout : surface.layout));
    }
    GpuPart(cb, kGpuDepthResolves, facts, true);
  }
  if (from_views) {
    // Read in the layer itself (the rows get the layers when something else reads them).
    Transition(cb, surface.views, surface.views_layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
               VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  } else {
    ResolveSamples(cb, surface, x0 * int32_t(sample_x), y0 * int32_t(sample_y),
                   (x0 + int32_t(width)) * int32_t(sample_x), (y0 + int32_t(height)) * int32_t(sample_y));
    GpuMark(batch(), cb, kGpuDepthResolves);
    Transition(cb, surface.image, surface.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
               VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
  }
  GpuPart(cb, kGpuDepthResolves, "dest layout");
  Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT);
  // The stencil of the same texels, stored by the same dispatch at the guest's resolution (one host pixel of each
  // guest pixel, as the depth at scale 1): kept beside the depth for the depth words a texture or the write-back makes
  // (the low byte).
  const bool had_stencil = r.stencil_valid;
  r.stencil_valid = false;
  bool with_stencil = false;
  if (depth_stencil_pipeline_) {
    const uint32_t stencil_width = r.image.width / s, stencil_height = r.image.height / s;
    bool ready = r.stencil.image && r.stencil.width >= stencil_width && r.stencil.height >= stencil_height;
    if (!ready) {
      Image grown;
      if (CreateImage2D(device_, stencil_width, stencil_height, VK_FORMAT_R8_UINT,
                        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT, grown)) {
        VkImageLayout grown_layout = VK_IMAGE_LAYOUT_UNDEFINED;
        Transition(cb, grown, grown_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
        const VkClearColorValue zero{};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        f.vkCmdClearColorImage(cb, grown.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
        if (keep && had_stencil && r.stencil.image) {
          // The earlier tile's stencil stays with its depth (kept above).
          VkMemoryBarrier2 cleared{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
          cleared.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, cleared.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
          cleared.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, cleared.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
          VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
          dependency.memoryBarrierCount = 1;
          dependency.pMemoryBarriers = &cleared;
          f.vkCmdPipelineBarrier2(cb, &dependency);
          Transition(cb, r.stencil, r.stencil_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
          VkImageCopy copy{};
          copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
          copy.extent = {std::min(r.stencil.width, stencil_width), std::min(r.stencil.height, stencil_height), 1};
          f.vkCmdCopyImage(cb, r.stencil.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, grown.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        }
        if (r.stencil.image) batch().retired.push_back(r.stencil);
        r.stencil = grown;
        r.stencil_layout = grown_layout;
        ready = true;
      } else {
        DestroyImage(device_, grown);
      }
    }
    VkImageView& stencil_view = from_views ? surface.views_stencil[layer] : surface.stencil_view;
    if (ready && !stencil_view) {
      VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
      vi.image = from_views ? surface.views.image : surface.image.image;
      vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
      vi.format = from_views ? surface.views.format : surface.image.format;
      vi.subresourceRange = {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, from_views ? layer : 0u, 1};
      if (f.vkCreateImageView(d, &vi, nullptr, &stencil_view) != VK_SUCCESS) stencil_view = VK_NULL_HANDLE;
    }
    if (ready && stencil_view) {
      Transition(cb, r.stencil, r.stencil_layout, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT);
      with_stencil = true;
    }
  }
  VkDescriptorSet sets[1 + TextureCache::kFusedTargets] = {};
  for (size_t i = 0; i < std::max<size_t>(fused.size(), 1); ++i) {
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = batch().depth_pool;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = with_stencil ? &depth_stencil_layout_ : fuse ? &depth_fused_layout_ : &depth_layout_;
    if (f.vkAllocateDescriptorSets(d, &alloc, &sets[i]) != VK_SUCCESS) return Fail("depth resolve set");
    ++depth_sets_;
  }
  const VkDescriptorSet set = sets[0];
  const VkDescriptorImageInfo source{VK_NULL_HANDLE, from_views ? surface.views_depth[layer] : surface.depth_view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  const VkDescriptorImageInfo dest{VK_NULL_HANDLE, r.image.view, VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo dest2{VK_NULL_HANDLE, fuse ? fused[0].view : VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorImageInfo stencil_source{VK_NULL_HANDLE,
                                             with_stencil ? (from_views ? surface.views_stencil[layer] : surface.stencil_view)
                                                          : VK_NULL_HANDLE,
                                             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  const VkDescriptorImageInfo stencil_dest{VK_NULL_HANDLE, with_stencil ? r.stencil.view : VK_NULL_HANDLE,
                                           VK_IMAGE_LAYOUT_GENERAL};
  // Bindings 0-1, 2 when fused, 3-4 with the stencil.
  VkWriteDescriptorSet writes[5];
  const VkDescriptorImageInfo* infos[5] = {&source, &dest, &dest2, &stencil_source, &stencil_dest};
  const VkDescriptorType types[5] = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                     VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                     VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
  uint32_t write_count = 0;
  for (uint32_t binding = 0; binding < 5; ++binding) {
    if ((binding == 2 && !fuse) || (binding >= 3 && !with_stencil)) continue;
    VkWriteDescriptorSet& w = writes[write_count++] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set, w.dstBinding = binding, w.descriptorCount = 1, w.descriptorType = types[binding];
    w.pImageInfo = infos[binding];
  }
  f.vkUpdateDescriptorSets(d, write_count, writes, 0, nullptr);
  for (size_t i = 1; i < fused.size(); ++i) {  // a further texture: it as both stores' image (limit2 0: one store)
    const VkDescriptorImageInfo further{VK_NULL_HANDLE, fused[i].view, VK_IMAGE_LAYOUT_GENERAL};
    for (uint32_t w = 0; w < write_count; ++w) {
      writes[w].dstSet = sets[i];
      if (writes[w].dstBinding == 1 || writes[w].dstBinding == 2) writes[w].pImageInfo = &further;
    }
    f.vkUpdateDescriptorSets(d, write_count, writes, 0, nullptr);
  }

  // The texture's layer: after the draws that sampled it, stored into, then sampled again by the draws after.
  auto fused_barrier = [&](VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src_stage, VkAccessFlags2 src,
                           VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst) {
    VkImageMemoryBarrier2 barriers[TextureCache::kFusedTargets];
    for (size_t i = 0; i < fused.size(); ++i) {
      VkImageMemoryBarrier2& barrier = barriers[i] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
      barrier.srcStageMask = src_stage, barrier.srcAccessMask = src;
      barrier.dstStageMask = dst_stage, barrier.dstAccessMask = dst;
      barrier.oldLayout = from, barrier.newLayout = to;
      barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      barrier.image = fused[i].image;
      barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, fused[i].layer, 1};
    }
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = uint32_t(fused.size());
    dependency.pImageMemoryBarriers = barriers;
    f.vkCmdPipelineBarrier2(cb, &dependency);
  };
  if (fuse) {
    fused_barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                  VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  }
  const VkPipelineLayout layout = with_stencil ? depth_stencil_pipeline_layout_
                                 : fuse       ? depth_fused_pipeline_layout_
                                              : depth_pipeline_layout_;
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE,
                      with_stencil ? (fuse ? depth_stencil_fused_pipeline_ : depth_stencil_pipeline_)
                      : fuse       ? depth_fused_pipeline_
                                   : depth_pipeline_);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
  // `sample_x` / `sample_y`: host pixels a guest pixel; a sample is scale x scale of them (its top-left one read, or
  // with D3D's pixel centres the one `scale / 2` down and right).
  const int32_t sc = int32_t(scale_), rs = int32_t(s), centre = d3d_centres ? sc / 2 : 0;
  // From a layer: a guest pixel is scale x scale host pixels there, each read.
  const int32_t region[8] = {from_views ? x0 * sc : x0 * int32_t(sample_x) + (int32_t(sample_x) > sc ? int32_t(sample >> 1) * sc : 0) + centre,
                             from_views ? y0 * sc : y0 * int32_t(sample_y) + (int32_t(sample_y) > sc ? int32_t(sample & 1) * sc : 0) + centre,
                             dx0 * rs, dy0 * rs, int32_t(width) * rs, int32_t(height) * rs,
                             rs > 1 || from_views ? 1 : int32_t(sample_x), rs > 1 || from_views ? 1 : int32_t(sample_y)};
  f.vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(region), region);
  // The stencil image's compute writes made visible (before another dispatch that binds it, and the copies out of
  // it): a barrier on this image only, not a drain.
  auto stencil_stored = [&] {
    VkImageMemoryBarrier2 stored{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    stored.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, stored.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    stored.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    stored.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
    stored.oldLayout = stored.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    stored.srcQueueFamilyIndex = stored.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    stored.image = r.stencil.image;
    stored.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &stored;
    f.vkCmdPipelineBarrier2(cb, &dependency);
  };
  if (with_stencil) {
    // The stencil read at the depth's texel (from a layer: the one `centre` picks in each guest pixel's scale x scale),
    // stored at the guest texel, one each `rs` host pixels along each axis.
    const int32_t stencil_region[6] = {from_views ? centre : 0, from_views ? centre : 0, dx0, dy0, rs, rs};
    f.vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 56, sizeof(stencil_region), stencil_region);
  }
  GpuPart(cb, kGpuDepthResolves, "dispatch");
  for (size_t i = 0; i < std::max<size_t>(fused.size(), 1); ++i) {
    if (fuse) {
      // Where the resolve's texel (x0, y0) lands in the texture and the texture's size, then the first store's
      // bounds: the resolve's image (the first dispatch), else this texture again with the second store off.
      const TextureCache::FusedTarget& t = fused[i];
      const int32_t at[2] = {dx0 + t.x, dy0 + t.y};
      const int32_t fused_region[6] = {at[0], at[1], i ? 0 : int32_t(t.width), i ? 0 : int32_t(t.height),
                                       i ? int32_t(t.width) : int32_t(r.image.width),
                                       i ? int32_t(t.height) : int32_t(r.image.height)};
      if (i) {
        const int32_t dest_at[2] = {at[0], at[1]};
        f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &sets[i], 0, nullptr);
        f.vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 8, sizeof(dest_at), dest_at);
        if (i == 1 && with_stencil) {
          // Stored by the first dispatch: off here (the image still bound, after its writes).
          const int32_t no_stencil[2] = {0, 0};
          f.vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 72, sizeof(no_stencil), no_stencil);
          stencil_stored();
        }
      }
      f.vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(region), sizeof(fused_region), fused_region);
    }
    f.vkCmdDispatch(cb, (width * s + 7) / 8, (height * s + 7) / 8, 1);
  }
  // A tile joining an earlier one keeps that one's stencil only if it had one. The image stays in GENERAL: the
  // depth words and the write-back that read it take it to TRANSFER_SRC (a full barrier, only when read).
  r.stencil_valid = with_stencil && (!keep || had_stencil);
  GpuPart(cb, kGpuDepthResolves, "after");
  if (with_stencil) stencil_stored();
  if (fuse) {
    fused_barrier(VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                  VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
  }
  Transition(cb, r.image, r.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  // The rectangle to write back: this one, with what earlier ones left unwritten (the other predicated tile).
  uint32_t rx0 = uint32_t(dx0), ry0 = uint32_t(dy0), rx1 = rx0 + width, ry1 = ry0 + height;
  r.last_x = rx0, r.last_y = ry0, r.last_width = width;
  if (keep) {
    rx0 = std::min(rx0, r.x), ry0 = std::min(ry0, r.y);
    rx1 = std::max(rx1, r.x + r.width), ry1 = std::max(ry1, r.y + r.height);
  }
  rx1 = std::min(rx1, r.image.width / s), ry1 = std::min(ry1, r.image.height / s);
  rx0 = std::min(rx0, rx1), ry0 = std::min(ry0, ry1);
  r.pitch = pitch, r.endian = dest_endian, r.x = rx0, r.y = ry0, r.width = rx1 - rx0, r.height = ry1 - ry0;
  r.stale = true;
  r.depth = true;
  r.float24 = surface.key.format == 1;
  r.d3d_centres = d3d_centres;
  r.scale = s;
  if (guest_watch_) {  // a CPU write into the destination supersedes it (CpuWrote)
    const uint64_t end = uint64_t(dest_base) + uint64_t(pitch) * ((ry1 + 31) & ~31u) * 4;
    WatchGuest(dest_base, uint32_t(std::min<uint64_t>(end, mirror_bytes_)));
  }
  TrimResolvesBelow(dest_base);
  if (textures_) {
    TextureCache::GpuSource source{r.image.image, VK_FORMAT_R32_SFLOAT, dest_base, pitch, dest_endian, r.image.width,
                                   r.image.height, ++resolve_generation_, true, s};
    source.written_rows = ry1;
    textures_->SetGpuSource(source);
    if (fuse) {
      textures_->FusedDepthWritten(dest_base, resolve_generation_, dx0, dy0, width, height, r.image.width, r.image.height,
                                   r.image.image);
    }
  }
  return true;
}

bool VulkanRenderer::GammaPass() {
  if (gamma_pipeline_) return true;
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  VkDescriptorSetLayoutBinding bindings[3] = {
      {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
      {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
      {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
  VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  layout_info.bindingCount = 3;
  layout_info.pBindings = bindings;
  if (f.vkCreateDescriptorSetLayout(d, &layout_info, nullptr, &gamma_layout_) != VK_SUCCESS) return Fail("gamma set layout");
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
  VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pipeline_layout_info.setLayoutCount = 1;
  pipeline_layout_info.pSetLayouts = &gamma_layout_;
  pipeline_layout_info.pushConstantRangeCount = 1;
  pipeline_layout_info.pPushConstantRanges = &push;
  if (f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &gamma_pipeline_layout_) != VK_SUCCESS) {
    return Fail("gamma pipeline layout");
  }
  const std::vector<uint32_t> code = BuildGammaShader();
  VkShaderModuleCreateInfo module_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module_info.codeSize = code.size() * 4;
  module_info.pCode = code.data();
  VkShaderModule module = VK_NULL_HANDLE;
  if (f.vkCreateShaderModule(d, &module_info, nullptr, &module) != VK_SUCCESS) return Fail("gamma shader");
  VkComputePipelineCreateInfo pipeline_info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  pipeline_info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline_info.stage.module = module;
  pipeline_info.stage.pName = "main";
  pipeline_info.layout = gamma_pipeline_layout_;
  const VkResult created = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &gamma_pipeline_);
  f.vkDestroyShaderModule(d, module, nullptr);
  if (created != VK_SUCCESS) return Fail("gamma pipeline");
  // One of each descriptor a frame's set (the pool must hold them all: AMD's driver refuses the sets past its sizes,
  // where NVIDIA's lets them through).
  const VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kGammaFrames},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kGammaFrames},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kGammaFrames}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = kGammaFrames;
  pool_info.poolSizeCount = 3;
  pool_info.pPoolSizes = sizes;
  if (f.vkCreateDescriptorPool(d, &pool_info, nullptr, &gamma_pool_) != VK_SUCCESS) return Fail("gamma pool");
  for (GammaFrame& g : gamma_frames_) {
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = gamma_pool_;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &gamma_layout_;
    if (f.vkAllocateDescriptorSets(d, &alloc, &g.set) != VK_SUCCESS) return Fail("gamma set");
    if (!CreateBuffer(device_, 3 * 256 * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, g.lut)) return Fail("gamma LUT");
  }
  return true;
}

void VulkanRenderer::RecordFrameBlit(VkCommandBuffer cb, VkImage target, VkOffset3D dst0, VkOffset3D dst1) {
  if (frame_.on_gpu) {
    if ((!frame_surface_ && !frame_resolved_) || !GammaPass()) return;
  } else if (!frame_.width || !frame_.height || frame_.pixels.size() < size_t(frame_.width) * frame_.height) {
    return;
  }
  const Functions& f = device_.fn();
  const uint32_t out_width = uint32_t(std::abs(dst1.x - dst0.x)), out_height = uint32_t(std::abs(dst1.y - dst0.y));
  const bool fsr = upscale_ == Upscale::kFsr1 && out_width >= frame_.width && out_height >= frame_.height &&
                   (out_width > frame_.width || out_height > frame_.height);
  const uint32_t index = gamma_next_;
  GammaFrame& g = gamma_frames_[index];
  gamma_next_ = (gamma_next_ + 1) % kGammaFrames;
  // The output image: as large as the frame, exactly its size under FSR (EASU reads past the frame's edge).
  if (g.image.width < frame_.width || g.image.height < frame_.height ||
      (fsr && (g.image.width != frame_.width || g.image.height != frame_.height))) {
    {
      std::lock_guard queue_lock(device_.queue_mutex());
      f.vkDeviceWaitIdle(device_.device());
    }
    DestroyImage(device_, g.image);
    g.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!CreateImage2D(device_, frame_.width, frame_.height, VK_FORMAT_R8G8B8A8_UNORM,
                       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                           VK_IMAGE_USAGE_SAMPLED_BIT,
                       VK_IMAGE_ASPECT_COLOR_BIT, g.image)) {
      Fail("gamma image");
      return;
    }
  }
  if (frame_.on_gpu) {
    RecordGamma(cb, g);
  } else {
    // The CPU frame's pixels (already through the ramp) copied into the image.
    const VkDeviceSize bytes = VkDeviceSize(frame_.width) * frame_.height * 4;
    if (g.upload.size < bytes) {
      DestroyBuffer(device_, g.upload);
      if (!CreateBuffer(device_, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, g.upload)) {
        Fail("frame upload buffer");
        return;
      }
    }
    std::memcpy(g.upload.mapped, frame_.pixels.data(), size_t(bytes));
    Transition(cb, g.image, g.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {frame_.width, frame_.height, 1};
    f.vkCmdCopyBufferToImage(cb, g.upload.buffer, g.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  }
  Transition(cb, g.image, g.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  VkImageBlit blit{};
  blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  blit.srcOffsets[1] = {int32_t(frame_.width), int32_t(frame_.height), 1};
  blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  blit.dstOffsets[0] = dst0;
  blit.dstOffsets[1] = dst1;
  if (fsr && RecordFsr(cb, index, out_width, out_height)) {
    blit.srcOffsets[1] = {int32_t(out_width), int32_t(out_height), 1};
    f.vkCmdBlitImage(cb, fsr_rcas_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     1, &blit, VK_FILTER_NEAREST);
    return;
  }
  f.vkCmdBlitImage(cb, g.image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                   &blit, VK_FILTER_LINEAR);
}

void VulkanRenderer::RecordGamma(VkCommandBuffer cb, GammaFrame& g) {
  Image& frame_image = frame_surface_ ? frame_surface_->image : frame_resolved_->image;
  VkImageLayout& frame_layout = frame_surface_ ? frame_surface_->layout : frame_resolved_->layout;
  // The layout the batches recorded so far leave the frame in: this present's command buffer, submitted apart from
  // them, puts it back, so that a batch recorded before it and submitted after finds what it expects.
  const VkImageLayout batches_layout = frame_layout;
  if (frame_surface_) ResolveSamples(cb, *frame_surface_, int32_t(frame_x_), int32_t(frame_y_),
                                     int32_t(frame_x_ + frame_.width), int32_t(frame_y_ + frame_.height));
  const Functions& f = device_.fn();
  // The ramp as 8-bit outputs (the shader's LUT), and the set (the frame's surface may change from frame to frame).
  uint32_t* lut = static_cast<uint32_t*>(g.lut.mapped);
  for (uint32_t ch = 0; ch < 3; ++ch) {
    for (uint32_t i = 0; i < 256; ++i) lut[ch * 256 + i] = gamma_lut_[ch][i];
  }
  const VkDescriptorImageInfo source{VK_NULL_HANDLE, frame_image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  const VkDescriptorImageInfo dest{VK_NULL_HANDLE, g.image.view, VK_IMAGE_LAYOUT_GENERAL};
  const VkDescriptorBufferInfo lut_info{g.lut.buffer, 0, VK_WHOLE_SIZE};
  VkWriteDescriptorSet writes[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  const VkDescriptorType types[3] = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
  for (uint32_t i = 0; i < 3; ++i) {
    writes[i].dstSet = g.set;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = types[i];
  }
  writes[0].pImageInfo = &source;
  writes[1].pImageInfo = &dest;
  writes[2].pBufferInfo = &lut_info;
  f.vkUpdateDescriptorSets(device_.device(), 3, writes, 0, nullptr);

  Transition(cb, frame_image, frame_layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  Transition(cb, g.image, g.layout, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT);
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gamma_pipeline_);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, gamma_pipeline_layout_, 0, 1, &g.set, 0, nullptr);
  const int32_t region[4] = {int32_t(frame_x_), int32_t(frame_y_), int32_t(frame_.width), int32_t(frame_.height)};
  f.vkCmdPushConstants(cb, gamma_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(region), region);
  f.vkCmdDispatch(cb, (frame_.width + 7) / 8, (frame_.height + 7) / 8, 1);
  if (batches_layout != VK_IMAGE_LAYOUT_UNDEFINED) {
    Transition(cb, frame_image, frame_layout, batches_layout, VK_IMAGE_ASPECT_COLOR_BIT);
  }
}

bool VulkanRenderer::FsrPass() {
  if (fsr_easu_pipeline_ && fsr_rcas_pipeline_) return true;
  if (fsr_layout_) return false;  // made once; a failure is not retried every frame
  const Functions& f = device_.fn();
  const VkDevice d = device_.device();
  const VkDescriptorSetLayoutBinding bindings[3] = {
      {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
      {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
      {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
  VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  layout_info.bindingCount = 3;
  layout_info.pBindings = bindings;
  if (f.vkCreateDescriptorSetLayout(d, &layout_info, nullptr, &fsr_layout_) != VK_SUCCESS) return Fail("fsr set layout");
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
  VkPipelineLayoutCreateInfo pipeline_layout_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pipeline_layout_info.setLayoutCount = 1;
  pipeline_layout_info.pSetLayouts = &fsr_layout_;
  pipeline_layout_info.pushConstantRangeCount = 1;
  pipeline_layout_info.pPushConstantRanges = &push;
  if (f.vkCreatePipelineLayout(d, &pipeline_layout_info, nullptr, &fsr_pipeline_layout_) != VK_SUCCESS) {
    return Fail("fsr pipeline layout");
  }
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
    pipeline_info.layout = fsr_pipeline_layout_;
    const VkResult created = f.vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
    f.vkDestroyShaderModule(d, module, nullptr);
    return created == VK_SUCCESS;
  };
  if (!make(kFsr1EasuSpirv, sizeof(kFsr1EasuSpirv), fsr_easu_pipeline_)) return Fail("fsr easu pipeline");
  if (!make(kFsr1RcasSpirv, sizeof(kFsr1RcasSpirv), fsr_rcas_pipeline_)) return Fail("fsr rcas pipeline");
  VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_LINEAR;
  sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler_info.addressModeU = sampler_info.addressModeV = sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  if (f.vkCreateSampler(d, &sampler_info, nullptr, &fsr_sampler_) != VK_SUCCESS) return Fail("fsr sampler");
  const VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2 * kGammaFrames},
                                         {VK_DESCRIPTOR_TYPE_SAMPLER, 2 * kGammaFrames},
                                         {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * kGammaFrames}};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 2 * kGammaFrames;
  pool_info.poolSizeCount = 3;
  pool_info.pPoolSizes = sizes;
  if (f.vkCreateDescriptorPool(d, &pool_info, nullptr, &fsr_pool_) != VK_SUCCESS) return Fail("fsr pool");
  for (GammaFrame& g : gamma_frames_) {
    const VkDescriptorSetLayout layouts[2] = {fsr_layout_, fsr_layout_};
    VkDescriptorSet sets[2] = {};
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = fsr_pool_;
    alloc.descriptorSetCount = 2;
    alloc.pSetLayouts = layouts;
    if (f.vkAllocateDescriptorSets(d, &alloc, sets) != VK_SUCCESS) return Fail("fsr sets");
    g.easu_set = sets[0];
    g.rcas_set = sets[1];
  }
  return true;
}

bool VulkanRenderer::RecordFsr(VkCommandBuffer cb, uint32_t index, uint32_t width, uint32_t height) {
  if (!FsrPass()) return false;
  const Functions& f = device_.fn();
  GammaFrame& g = gamma_frames_[index];
  if (fsr_easu_.width != width || fsr_easu_.height != height) {
    {
      std::lock_guard queue_lock(device_.queue_mutex());
      f.vkDeviceWaitIdle(device_.device());
    }
    DestroyImage(device_, fsr_easu_);
    DestroyImage(device_, fsr_rcas_);
    fsr_easu_layout_ = fsr_rcas_layout_ = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!CreateImage2D(device_, width, height, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                       VK_IMAGE_ASPECT_COLOR_BIT, fsr_easu_) ||
        !CreateImage2D(device_, width, height, VK_FORMAT_R8G8B8A8_UNORM,
                       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, fsr_rcas_)) {
      DestroyImage(device_, fsr_easu_);
      return Fail("fsr images");
    }
  }
  const auto bind = [&](VkDescriptorSet set, VkImageView source, VkImageView dest) {
    const VkDescriptorImageInfo source_info{VK_NULL_HANDLE, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo sampler_info{fsr_sampler_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    const VkDescriptorImageInfo dest_info{VK_NULL_HANDLE, dest, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet writes[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                      {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    const VkDescriptorType types[3] = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLER,
                                       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    const VkDescriptorImageInfo* infos[3] = {&source_info, &sampler_info, &dest_info};
    for (uint32_t i = 0; i < 3; ++i) {
      writes[i].dstSet = set;
      writes[i].dstBinding = i;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = types[i];
      writes[i].pImageInfo = infos[i];
    }
    f.vkUpdateDescriptorSets(device_.device(), 3, writes, 0, nullptr);
  };
  bind(g.easu_set, g.image.view, fsr_easu_.view);
  bind(g.rcas_set, fsr_easu_.view, fsr_rcas_.view);
  const Fsr1Constants c = Fsr1Setup(frame_.width, frame_.height, g.image.width, g.image.height, width, height, fsr_sharpness_);
  const uint32_t groups_x = (width + 15) / 16, groups_y = (height + 15) / 16;

  Transition(cb, g.image, g.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  Transition(cb, fsr_easu_, fsr_easu_layout_, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT);
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fsr_easu_pipeline_);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fsr_pipeline_layout_, 0, 1, &g.easu_set, 0, nullptr);
  f.vkCmdPushConstants(cb, fsr_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c.easu), c.easu);
  f.vkCmdDispatch(cb, groups_x, groups_y, 1);

  Transition(cb, fsr_easu_, fsr_easu_layout_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  Transition(cb, fsr_rcas_, fsr_rcas_layout_, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT);
  f.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fsr_rcas_pipeline_);
  f.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, fsr_pipeline_layout_, 0, 1, &g.rcas_set, 0, nullptr);
  f.vkCmdPushConstants(cb, fsr_pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c.rcas), c.rcas);
  f.vkCmdDispatch(cb, groups_x, groups_y, 1);
  Transition(cb, fsr_rcas_, fsr_rcas_layout_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
  return true;
}

void VulkanRenderer::GammaRamp(const uint32_t* table, const uint32_t*) {
  // An 8-bit value through the 256-entry table: its 10-bit output scaled back to 8 bits (red from bit 20, green from
  // bit 10, blue from bit 0).
  for (uint32_t c = 0; c < 3; ++c) {
    for (uint32_t i = 0; i < 256; ++i) {
      const uint32_t v10 = (table[i] >> (10 * (2 - c))) & 0x3FF;
      gamma_lut_[c][i] = uint8_t((v10 * 255 + 511) / 1023);
    }
  }
}

bool VulkanRenderer::ReadFrame(std::vector<uint32_t>& pixels) {
  if (!frame_.on_gpu) {
    pixels = frame_.pixels;
    return !pixels.empty();
  }
  if (frame_resolved_) {
    if (!ReadImageRGBA8(frame_resolved_->image, frame_resolved_->layout, 0, 0, frame_.width, frame_.height, pixels)) {
      return false;
    }
  } else {
    if (!frame_surface_) return false;
    std::vector<uint8_t> bytes;
    if (frame_x_ || frame_y_ || !ReadBack(frame_surface_->key, frame_.width, frame_.height, bytes)) return false;
    pixels.resize(size_t(frame_.width) * frame_.height);
    std::memcpy(pixels.data(), bytes.data(), pixels.size() * 4);
  }
  for (uint32_t& p : pixels) {
    p = (p & 0xFF000000u) | gamma_lut_[0][p & 0xFF] | uint32_t(gamma_lut_[1][(p >> 8) & 0xFF]) << 8 |
        uint32_t(gamma_lut_[2][(p >> 16) & 0xFF]) << 16;
  }
  return !pixels.empty();
}

}  // namespace any360::gfx::vk
