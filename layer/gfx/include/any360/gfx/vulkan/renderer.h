// The Vulkan renderer behind the command processor: each DrawCall becomes a host draw. Shaders are translated from
// Xenos microcode to SPIR-V (the vendored translator) and cached by microcode hash; pipelines are cached by shader
// pair, topology and render state; the five constant buffers the translated shaders read (system constants, vertex
// and pixel float constants packed as each shader uses them, bool/loop constants, fetch constants) are filled from
// the register file; guest physical memory is mirrored into a storage buffer (the translated shaders fetch vertices
// from it); indices are copied with their endian swap.
//
// Render targets are host images, one per EDRAM surface the title binds: RB_SURFACE_INFO (pitch), RB_COLOR{,1,2,3}_INFO
// and RB_DEPTH_INFO (EDRAM base and format) key them, so a title's colour targets 0-3 and its depth/stencil target
// are drawn into directly instead of through an EDRAM emulation. A colour target is bound when its RB_COLOR_MASK
// bits are set and the pixel shader writes it.
//
// Render state comes from the registers as the reference Vulkan backend reads them: depth and stencil
// (RB_DEPTHCONTROL, RB_STENCILREFMASK{,_BF}), blending and write mask per target (RB_BLENDCONTROL0-3, RB_COLOR_MASK,
// RB_BLEND_*), culling, front face, fill mode and polygon offset (PA_SU_SC_MODE_CNTL, PA_SU_POLY_OFFSET_*), the
// scissor (PA_SC_WINDOW_* with the window offset, PA_SC_SCREEN_SCISSOR_*); what Vulkan keeps dynamic (viewport,
// scissor, depth bias, blend constants, stencil masks and references) is set per draw.
//
// Textures come from the texture cache (textures.h), sampled through the descriptor sets the translated shaders
// declare; resolves (Copy) write guest memory; swaps keep the frame on the GPU when it is the last resolve.
// Guest memory is imported in place when the device allows it, and draws run in batches (Flush).
//
// MSAA surfaces are drawn as their samples (2x: twice the rows; 4x: twice the columns too), and resolves pick or
// average a pixel's samples as RB_COPY_CONTROL asks.
//
// Resolution scale (an integer, both axes): surfaces, colour resolves and the textures copied from them hold scale x
// scale host texels a guest pixel; the translated shaders take the scale into account (pixel positions, texel sizes
// of scaled textures). What reaches guest memory (write-backs, CPU resolves) is one texel a guest pixel; depth
// resolves stay at the guest resolution.
//
// Still narrow: surfaces that alias the same EDRAM in another format do not share contents; colour resolves of a
// few formats only. Each limit is a later step.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <functional>
#include <deque>
#include <condition_variable>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <vector>

#include "any360/gfx/command_processor.h"
#include "any360/gfx/flat_key_map.h"
#include "any360/gfx/slow_frames.h"
#include "any360/gfx/vulkan/recipe_store.h"
#include "device.h"
#include "textures.h"

namespace rex::graphics {
class SpirvShaderTranslator;
class SpirvShader;
}  // namespace rex::graphics

namespace any360::gfx::vk {

// Kinds of GPU work, timed apart (RendererStats::ns_gpu_kind).
enum GpuKind : uint8_t {
  kGpuOther, kGpuDraws, kGpuResolves, kGpuSampleResolves, kGpuDepthResolves, kGpuTextureCopies, kGpuWriteBacks,
  kGpuLayerCopies,  // 2x MSAA as views: rows copied into the layers and back (CopyViews), apart from the other MSAA work
  kGpuMemExports,   // memory exports drawn without rasterization: the log's clear, the dispatch and their barriers
  kGpuKinds
};

struct RendererStats {
  uint32_t draws = 0;
  uint32_t draws_guest_2x = 0, draws_guest_4x = 0;  // of those, into targets of the title's own 2x and 4x MSAA
  uint32_t skipped = 0;     // draws with nothing to draw (EDRAM mode ignore, empty scissor, no target)
  uint32_t failed = 0;      // draws not drawn (see last_error)
  uint32_t memexports = 0;  // draws whose shaders export to memory
  uint64_t memexport_bytes = 0;  // the bytes of their streams' ranges sent to the GPU again and read back
  uint32_t memexports_logged = 0;   // of them, their stores logged by the shader and written once their batch has run
  uint32_t memexports_before_pass = 0;  // of them, recorded before the open pass (its prologue): the pass kept open
  uint64_t memexport_logged_stores = 0;  // the stores those wrote into guest memory
  uint32_t memexport_waits = 0;  // times the renderer waited for a batch's logged exports before reading that memory
  uint32_t memexport_sync_drawn = 0;      // synchronous (Flush + wait) because the exporting draw rasterizes
  uint32_t memexport_sync_unbounded = 0;  // synchronous: a compute export whose translation does not bound its stores
  uint32_t memexport_sync_oversized = 0;  // synchronous: a compute export whose log is larger than one batch's region
  uint32_t memexport_sync_drawn_pixel = 0;     // of the drawn ones: the pixel shader exports
  uint32_t memexport_sync_drawn_textured = 0;  // of the drawn ones: the vertex shader exports and fetches textures
  uint64_t memexport_sync_drawn_bytes = 0, memexport_sync_compute_bytes = 0;  // ranges read back, by path
  uint64_t ns_memexport_sync_drawn = 0, ns_memexport_sync_compute = 0;  // spent in the Flush + wait + write-back
  // The synchronous path's phases: the ranges' upload and copy, the batch's submission, the wait, the write-back.
  uint64_t ns_memexport_sync_prepare = 0, ns_memexport_sync_flush = 0, ns_memexport_sync_wait = 0,
           ns_memexport_sync_writeback = 0;
  uint64_t memexport_oversized_log_dwords = 0;  // the largest oversized export's log (entries x 3 dwords)
  uint32_t memexport_oversized_vertices = 0, memexport_oversized_stride = 0;  // that export's invocations, stores each
  uint32_t memexport_log_grows = 0;  // times the store log grew (every batch waited for)
  uint32_t memexport_log_batch_dwords = 0;  // its region a batch now
  uint32_t memexport_reapplied = 0;  // logged exports written again over pages a later batch uploaded before they landed
  uint32_t translations = 0;
  uint32_t pipelines = 0;
  uint32_t sample_resolves = 0;        // host MSAA: surfaces' samples resolved for a read
  uint64_t sample_resolve_pixels = 0;  // and the host pixels they covered
  uint32_t samples_dropped = 0;        // surfaces back to one sample (drawn without colour and depth together)
  uint32_t samples_given_back = 0;     // and given their samples again (drawn with them together, then cleared)
  uint32_t samples_reused = 0;         // of those, samples taken from the pool of dropped ones (no image created)
  uint32_t view_loads = 0;             // 2x MSAA as views: surfaces' rows copied into their layers before a draw
  uint32_t view_resolves = 0;          // and their layers copied into their rows for a read
  uint64_t view_resolve_pixels = 0;    // the host pixels of those copies (both ways)
  uint64_t half_bias_resolves = 0;     // half-float resolves with an exponent bias, in one compute pass
  uint64_t view_alias_copies = 0;     // EDRAM alias copies from one surface's layers into another's (AliasLayers)
  uint64_t depth_copy_draws = 0;       // depth and stencil copied between layers, or rows and layers, by a draw (stencil export)
  uint64_t colour_copy_draws = 0;      // colour copied between a 2x surface's rows and its layers by a draw (ViewsCopyDraw)
  uint64_t depth_word_draws = 0;       // colour words written into depth by a draw (stencil export, CopyColourWords)
  uint64_t colour_words_fused = 0;     // of those, read from the colour surface and converted in the same draw
  uint64_t colour_words_layers = 0;    // and also written into the depth surface's 2x layers (not loaded again)
  uint64_t host_queries = 0;  // host occlusion queries begun: one for a guest query's consecutive draws in a command buffer
  uint32_t view_copies_by_rows = 0;    // of those, copies outside a batch (a region a pixel row's sample: slow)
  uint32_t view_copies_buffer = 0;     // copies between rows and layers in a batch through the buffer (no draw)
  uint32_t view_copies_pool_full = 0;  // of those, a draw's descriptor sets not left in the batch's pool (kDepthSets)
  uint32_t view_direct_resolves = 0;   // colour resolves averaged straight from the layers (no copy into the rows)
  uint32_t edram_alias_copies = 0;     // copies between surfaces over the same EDRAM (SyncAliases)
  uint32_t edram_depth_to_colour = 0;
  uint32_t edram_colour_to_depth = 0;  // of them, colour words into a depth surface (SyncColourIntoDepth)
  uint32_t edram_colour_formats = 0;   // of them, EDRAM words between colour surfaces of two formats (SyncFormatsIntoColour)
  uint32_t depth_word_textures = 0;  // k_8_8_8_8 textures made of a depth resolve's words on the GPU
  uint32_t edram_colour_clears_into_depth = 0;  // depth surfaces a colour clear over their EDRAM tiles set (ClearColourOverDepth)
  uint32_t edram_colour_clear_rects = 0;        // and the rectangles of them it cleared
  uint64_t edram_clear_draws = 0;               // of them, drawn (ClearRects), not cleared by vkCmdClearAttachments
  uint32_t edram_colour_clears_into_colour = 0; // colour surfaces of other pitches or formats it set (the same)
  uint32_t targets_reused = 0;  // draws that took the last draw's targets, scissor and pipeline as they were
  uint32_t extents_estimated = 0;  // draws without clipping whose rows came from their vertices (EstimateVertexMaxY)
  uint64_t ns_extents = 0;         // time running their vertex shaders on the CPU for it  // of them, depth words into a colour surface (SyncDepthIntoColour)
  uint32_t pipeline_waits = 0;  // draws not drawn while their pipeline compiles (SetAsyncPipelines)
  uint32_t pipelines_warmed = 0;  // pipelines queued from the recipes of earlier runs (WarmUpPipelines)
  uint32_t render_targets = 0;
  uint32_t texture_uploads = 0;
  uint32_t texture_gpu_copies = 0;  // textures copied from a resolve kept on the GPU
  uint32_t texture_direct_views = 0;  // textures that sampled a resolve's image in place (no copy)
  uint32_t resolves = 0;
  uint32_t resolves_on_gpu = 0, resolves_read_back = 0, resolves_depth = 0;  // kinds of resolves among them
  uint32_t resolves_biased_on_gpu = 0;  // GPU resolves with an exponent bias (ScaleOnGpu)
  uint32_t resolves_half_to_8_on_gpu = 0;  // half-float targets into k_8_8_8_8, converted by a compute pass
  uint32_t resolves_half_to_10_on_gpu = 0;  // half-float targets into k_2_10_10_10, converted by a compute pass
  uint32_t resolves_fixed16_on_gpu = 0;  // k_16_16_16_16 resolves converted on the GPU (Fixed16OnGpu)
  uint32_t resolves_fixed16_converted = 0;  // among them, to k_16_16_16_16_FLOAT or k_8_8_8_8 textures
  uint32_t resolves_1555_on_gpu = 0;  // 8_8_8_8 targets into k_1_5_5_5 converted on the GPU (R16_UINT images)
  uint32_t resolves_unorm_converted = 0;  // 8_8_8_8 or half-float targets into k_8 or k_2_10_10_10 on the CPU
  uint32_t resolves_not_written = 0;  // to a format a resolve cannot write: clears only
  uint32_t resolves_empty = 0;        // a rectangle with nothing inside the scissor: no copy, no clear
  uint32_t resolves_one_sample_on_gpu = 0;  // one sample of a 2x surface's pixels, on the GPU
  uint32_t resolves_superseded = 0;  // resolves kept on the GPU the CPU wrote over before they were written back
  uint32_t resolve_write_backs = 0;  // GPU resolves written into guest memory later (read by a texture otherwise)
  uint32_t resolve_read_waits = 0;   // texture reads of memory a resolve still writes: waited for that resolve's batch
  uint32_t idle_waits = 0;           // waits for every batch in flight (WaitIdle)
  uint32_t batches_released = 0;     // batches whose deferred writes ran at submission (captured, fences_when_captured)
  // Their pixels written into guest memory (WriteBackTiled), and with ANY360_WRITE_BACK_BENCH the first version on
  // the same pixels too (each write-back done both ways, in alternating order: the same bytes twice), and a plain
  // memcpy of its bytes into a scratch buffer last (the bound: the bytes moved once, after the two passes).
  uint64_t ns_write_backs = 0, ns_write_backs_reference = 0, ns_write_backs_memcpy = 0;
  uint64_t ns_texture_hash = 0, ns_texture_load = 0;  // within textures: hashing, loading levels for uploads
  uint64_t ns_texture_staging = 0;                    // within textures: the uploads' copies into staging memory
  uint32_t flushes = 0;
  uint32_t ring_growths = 0;  // a ring of constants or indices doubled for the next batches (GrowRing)
  // Time spent (nanoseconds, summed): draws in all, of which copying guest memory and submitting; resolves; swaps.
  uint64_t ns_draws = 0, ns_memory = 0, ns_submit = 0, ns_resolves = 0, ns_swaps = 0;
  uint64_t ns_swap_calls = 0;  // Swap after its flush: the frame's upkeep and the front buffer
  uint64_t ns_memexport_calls = 0;  // MemExportWithoutRasterization once its vertex shader exports
  // Submit in parts: within ns_submit, the flush (the rest is the draws' hand-off to the recording threads: render
  // pass, job queued), of which its waits for the oldest batch's fence and its copies of guest memory for the upload;
  // on the thread that submits (its own, or the renderer's), Submit in all, of which waiting for the recording
  // threads and vkQueueSubmit; the recording threads' time recording (driver calls included), summed over them.
  uint64_t ns_flush = 0, ns_flush_wait = 0, ns_flush_upload = 0;
  uint64_t ns_flush_end_rendering = 0, ns_flush_reset = 0;  // the flush's EndRendering; the next batch's pools reset
  uint64_t ns_submit_thread = 0, ns_submit_record_wait = 0, ns_queue_submit = 0, ns_record_threads = 0;
  uint64_t record_tasks = 0, queue_submits = 0;
  // Draws' texture sets looked up by their contents; of them, made; the recording threads' kept sets dropped (a view
  // retired, or too many kept).
  uint64_t texture_sets = 0, texture_sets_made = 0, texture_set_flushes = 0;
  // The GPU's time running the batches (time stamps at each batch's start and end), and from each batch's submission
  // to its completion seen on the CPU.
  uint64_t ns_gpu = 0, ns_gpu_latency = 0, gpu_batches = 0;
  uint64_t ns_gpu_upload = 0;  // the GPU's time copying guest memory into video memory before batches
  uint64_t gpu_uploads = 0, gpu_uploads_untimed = 0;  // those copies; of them, the ones whose time stamps were not valid
  // The GPU's time by kind of work (GpuKind), from time stamps at each piece of work's start.
  uint64_t ns_gpu_kind[kGpuKinds] = {};
  uint64_t guest_upload_bytes = 0;  // guest memory copied into video memory for the shaders
  uint64_t ns_guest_upload_pages = 0;    // their ranges merged and pages walked, marked current and watched
  uint64_t ns_guest_upload_staging = 0;  // their copy into the batch's staging buffer
  // Within draws: texture views (upload, untiling, hashing), shader translation, pipeline lookup and creation.
  uint64_t ns_textures = 0, ns_shaders = 0, ns_pipelines = 0;
  // Draws in four parts: shaders, textures and fixed state; targets, scissor and pipeline; constants and indices;
  // descriptor sets and recording.
  uint64_t ns_draw_setup = 0, ns_draw_targets = 0, ns_draw_constants = 0, ns_draw_record = 0;
  uint64_t system_constants_reused = 0;  // draws whose system constants were built from the last draw's inputs
  uint64_t edram_marks = 0, edram_marks_skipped = 0;  // MarkWritten calls; those whose rows already were as written
  uint64_t edram_changes = 0;  // EDRAM state changes outside MarkWritten (surfaces made, syncs, clears)
  uint64_t ns_draw_indices = 0;  // in recording: the DMA indices copied and swapped (ConvertGuestIndices)
  uint64_t draw_index_bytes = 0, draw_index_draws = 0;  // their bytes and draws
  // CommandProcessor::SetCountWaits: WAIT_UNTIL's writes by value, in the order first seen (the last entry: every other
  // value). Of them, those with a small resolve (one the renderer writes back for the CPU by its size) on its way to guest
  // memory, and those after a small resolve kept on the GPU alone since the write before.
  struct WaitUntil {
    uint32_t value = 0, count = 0, on_its_way = 0, kept = 0;
  };
  static constexpr uint32_t kWaitUntilValues = 8;
  WaitUntil wait_until[kWaitUntilValues];
  // Writes of WAIT_UNTIL followed by a signal (Renderer::Signal's order; the first of its kind counts) given to the CPU
  // while such a resolve was not in guest memory: on its way, kept on the GPU.
  uint32_t early_signals[3] = {}, kept_signals[3] = {};
  // CommandProcessor::SetWaitUntilIdle: the signals attached to a batch still to run, those batches, and the time from the
  // first signal held on each to its end.
  uint32_t signals_held = 0, batches_held = 0;
  uint64_t held_ns = 0;
};
// WAIT_UNTIL's counts between two moments, as a line for the frame report.
std::string WaitUntilReport(const RendererStats& now, const RendererStats& before, double frames);

// An EDRAM surface: base in tiles, pitch in pixels, a ColorRenderTargetFormat (or DepthRenderTargetFormat with
// `depth`).
struct SurfaceKey {
  uint32_t base = 0, pitch = 0, format = 0, depth = 0;
  bool operator<(const SurfaceKey& o) const { return std::memcmp(this, &o, sizeof(*this)) < 0; }
  bool operator==(const SurfaceKey& o) const { return std::memcmp(this, &o, sizeof(*this)) == 0; }
};
// A hash over a key's bytes (keys without padding, compared with memcmp).
struct BytesHash {
  template <typename T>
  size_t operator()(const T& key) const {
    static_assert(sizeof(T) % 4 == 0);
    uint32_t words[sizeof(T) / 4];
    std::memcpy(words, &key, sizeof(T));
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint32_t w : words) h = (h ^ w) * 0x100000001B3ull;
    return size_t(h ^ (h >> 29));
  }
};

// The host format of a Xenos colour render target format, as the reference maps it (VK_FORMAT_UNDEFINED: unknown).
VkFormat ColorTargetFormat(uint32_t color_format);
// The interpolators (of `interpolators`) a pixel shader samples at their centroid: RB_SURFACE_INFO's MSAA mode,
// SQ_CONTEXT_MISC sc_sample_cntl and SQ_INTERPOLATOR_CNTL's sampling pattern, as the reference picks them.
uint32_t CentroidInterpolators(uint32_t interpolators, uint32_t surface_info, uint32_t context_misc,
                               uint32_t interpolator_cntl);

// FSR 1's push constants, as AMD's FsrEasuCon and FsrRcasCon compute them: EASU's con0-con3 then the output size,
// RCAS's con then the output size. `frame`: the input's size, at the top left of an image of `image` size.
// `sharpness`: RCAS's reduction in stops (0 the sharpest).
struct Fsr1Constants {
  uint32_t easu[20];
  uint32_t rcas[8];
};
Fsr1Constants Fsr1Setup(uint32_t frame_width, uint32_t frame_height, uint32_t image_width, uint32_t image_height,
                        uint32_t out_width, uint32_t out_height, float sharpness);

struct RendererProbe;  // tests: the renderer's private state and functions

// The stall line's words for FinishBatch's step (1 to 11; "" for none): the step, and for the steps that destroy or
// take a lock the item it is at (from 0) of `items`, and the destroy call in progress (PackDestroy, 0: none) and for
// how long.
std::string FinishStepText(uint32_t step, uint32_t item, uint32_t items, uint64_t call, std::chrono::nanoseconds in_call);

class VulkanRenderer : public gfx::Renderer {
  friend struct RendererProbe;

 public:
  // `physical`: guest physical memory; the first `mirror_bytes` of it are visible to shaders. `resolution_scale`: host
  // pixels a guest pixel along each axis (1-4).
  VulkanRenderer(Device& device, uint8_t* physical, uint32_t mirror_bytes, uint32_t resolution_scale = 1);
  uint32_t resolution_scale() const { return scale_; }
  // Pipelines kept in the file at `path` across runs (read by Initialize, written as new ones are made and at the
  // end). Before Initialize; empty: none kept.
  void SetPipelineCache(std::string path) { pipeline_cache_path_ = std::move(path); }
  // Host MSAA: render targets drawn with this many samples a host pixel (1, 2, 4, 8; the most the device has up to
  // it), averaged when anything reads them (depth: sample 0). Apart from the resolution scale (supersampling) and
  // from the title's own MSAA (drawn as pixels). Before Initialize.
  void SetMsaa(uint32_t samples) { msaa_ = samples; }
  // How a presented frame is scaled to the window: a linear blit (the default), or FSR 1 (EASU upsampling, then RCAS
  // sharpening by `sharpness` stops, 0 the sharpest) when the window is larger than the frame, for GPU and CPU frames
  // alike. The constructor takes ANY360_UPSCALE and ANY360_FSR_SHARPNESS (UpscaleFromEnvironment).
  enum class Upscale : uint8_t { kLinear, kFsr1 };
  void SetUpscale(Upscale upscale, float sharpness = 0.2f) {
    upscale_ = upscale;
    fsr_sharpness_ = sharpness;
  }
  Upscale upscale() const { return upscale_; }
  float fsr_sharpness() const { return fsr_sharpness_; }
  // ANY360_UPSCALE=fsr1|linear and ANY360_FSR_SHARPNESS=<stops, 0 or more> over `upscale` and `sharpness`, when set
  // (anything else left as it is).
  static void UpscaleFromEnvironment(Upscale& upscale, float& sharpness);
  // The title's 2x MSAA drawn as one sample: its passes draw sample 0 alone (as views, at the console's position of
  // it), and what reads sample 1 reads sample 0 (a resolve averaging the two gives sample 0). Half the pixels a 2x
  // pass shades. Before Initialize.
  void SetGuestMsaaOneSample(bool on) { one_sample_2x_ = on; }
  // Texture signs and data dimensions read at run time instead of specialized per pipeline (A/B and tests).
  void SetTextureSignsDynamic(bool on) { texture_signs_dynamic_ = on; }
  bool guest_msaa_one_sample() const { return one_sample_2x_; }
  uint32_t msaa() const { return uint32_t(samples_); }
  // Pipelines compiled on threads of their own: a draw waits a millisecond at most for its pipeline, then is not
  // drawn until it is ready (a frame or so without it rather than a stall of tens of milliseconds). Before Initialize.
  void SetAsyncPipelines(bool on) { async_pipelines_ = on; }
  // Pipeline warm-up. Every pipeline a title draws with is kept as a recipe beside the pipeline cache
  // (<cache>.recipes: the shaders' microcode, their modifications and the render state, and whether the pass was
  // multisampled, but not the host MSAA or resolution of that run). The driver's cache only holds pipelines for the
  // settings they were made with; the recipes are compiled again for this run (a new driver) before the title draws
  // with them, so its objects are not left out while their pipelines compile. Only the recipes drawn with this run's
  // settings are warmed (with none, those of the settings drawn last), and the store drops what was not drawn for a
  // while (recipe_store.h). With
  // asynchronous pipelines only: each swap queues what `budget` allows (translating the shaders is the cost on this
  // thread; the compiler threads make the pipelines); a title may call it with more in its loading screens.
  // Returns the recipes left.
  size_t WarmUpPipelines(std::chrono::microseconds budget);
  size_t recipes_loaded() const { return recipes_loaded_; }      // the recipes this run warms
  size_t recipes_left() const { return recipes_loaded_ - warm_next_; }  // of them, not queued yet
  size_t recipes_stored() const { return recipes_.size(); }     // the store's entries when it was read, and since
  size_t recipes_dropped() const { return recipes_.dropped(); }  // dropped from the store when it was read
  // Waits until every pipeline queued (by draws or the warm-up) is compiled and ready for the draws.
  void FinishPipelines();
  ~VulkanRenderer() override;

  // The depth/stencil surfaces' host format: VK_FORMAT_UNDEFINED (the default) takes D24S8 where the device can attach
  // it, else D32S8; VK_FORMAT_D32_SFLOAT_S8_UINT takes D32S8 on every device. Set before Initialize.
  void SetDepthFormat(VkFormat format) { depth_format_request_ = format; }
  bool Initialize();
  // Threads that record draws (into secondary command buffers, a chunk of a render pass's draws each) while this
  // thread prepares the next ones; 0 records them here. Set before the first draw.
  void SetRecordThreads(uint32_t count);
  // Texture sets a recording thread keeps across batches (8192 by default); more drop them all. Set before the first
  // draw.
  void SetKeptTextureSets(uint32_t count) { kept_texture_sets_ = std::max(2u, count); }
  // Drops the textures not used in the last `unused_frames` frames: their images and views are freed once the open
  // batch has run.
  void EvictTextures(uint64_t unused_frames);
  // What follows a batch (the command processor's fences) once the batch no longer reads guest memory, instead of
  // once the GPU has run it (as the console's GPU passes a fence once it has fetched what precedes it); resolves read
  // back into guest memory land when it has run. Off: once it has run.
  void SetFencesWhenCaptured(bool on) { fences_when_captured_ = on; }
  // Each batch's completion (what waits for it, its guest memory writes, its fences) held until `delay` after its
  // submission, as a GPU running that far behind would (0: none). For tests and the bench's --gpu-latency-ms.
  void SetCompletionDelay(std::chrono::milliseconds delay) { completion_delay_ = delay; }
  // The GPU's copy of guest memory (guest memory in video memory) from `address`, once every batch has run: for tests.
  bool ReadVideoMemory(uint32_t address, uint32_t bytes, std::vector<uint8_t>& out);
  // Batches submitted and not completed yet.
  size_t batches_in_flight();
  // A texture read from guest memory over a resolve kept on the GPU (one it cannot take from there: a mip chain
  // built from resolves of each level) reads what the resolve wrote a frame or so before, its write-back queued in
  // the batch, instead of the batch flushed and waited for there. Off by default: a title mixing CPU-written and
  // resolved texels in one texture would see them a frame apart.
  void SetLateResolveReads(bool on) { late_resolve_reads_ = on; }
  // Every colour resolve through the CPU path (read back and packed on the CPU), as a reference for tests.
  void SetCpuResolves(bool on) { cpu_resolves_ = on; }
  // Whether k_1_5_5_5 resolves from k_8_8_8_8 targets can be converted on the GPU (R16_UINT storage images).
  bool Converts1555OnGpu() const { return storage_1555_; }
  // Whether k_2_10_10_10 resolves from half-float targets can be converted on the GPU (A2B10G10R10 storage images).
  bool ConvertsHalfTo10OnGpu() const { return storage_10_; }
  // A count for this machine: what its cores leave after the title's threads and the command processor's.
  // `allowed`: the processors the process may run on (0: not known, the machine's are counted).
  static uint32_t AutoRecordThreads(uint32_t allowed = 0);
  static size_t DrawJobBytes() { return sizeof(DrawJob); }          // a draw as Draw prepares it
  static size_t DrawJobCoreBytes() { return sizeof(DrawJobCore); }  // what the recording threads take of it
  uint32_t record_threads() const { return record_threads_; }
  // With recording threads, a thread of its own submits the batches (it waits for their chunks, records their render
  // passes around them): wait until everything flushed is on the queue, before using the queue otherwise (presenting).
  void WaitSubmitted();

  // The host image of a surface, created on first use (width = pitch, height = the EDRAM rows the surface spans).
  // Surfaces over the same EDRAM (SyncAliases): by tile row, the version written last and the surface that wrote it.
  struct Surface;
  struct EdramGroup {
    std::vector<uint64_t> version;  // by tile row
    std::vector<Surface*> writer;   // by tile row (null: none yet)
    uint32_t members = 0;
    uint64_t changes = 0;  // MarkWritten calls that changed its rows or told its surfaces about writes over them
  };
  struct Surface {
    SurfaceKey key;
    Image image;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageView depth_view = VK_NULL_HANDLE;  // a depth surface's depth aspect, sampled by depth resolves
    VkImageView stencil_view = VK_NULL_HANDLE;  // its stencil aspect, the same (the depth word's low byte)
    // With host MSAA (SetMsaa): the multisampled image draws render into, resolved into `image` before anything
    // reads it; `drawn`: the host pixels drawn since (left, top, right, bottom; empty: nothing to resolve).
    Image ms;
    VkImageLayout ms_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    // Views of `ms` and `image` as unsigned integers of the same size, for resolving one sample instead of the
    // average (only integer formats may); null when the images cannot take them.
    VkImageView ms_bits = VK_NULL_HANDLE, image_bits = VK_NULL_HANDLE;
    bool bits_alias = false;  // `image` made to take its integer view
    int32_t drawn[4] = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
    bool paired = false;               // drawn with colour and depth targets together this frame
    bool unpaired_this_frame = false;  // a depth target drawn without colour targets this frame
    int32_t written[4] = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};  // what it holds: drawn or cleared since
    // EDRAM is one memory: surfaces of the same pitch, format and kind whose bases are a whole number of tile rows
    // apart hold the same samples (Call of Duty: Black Ops draws its shadow atlas at two bases 1024 rows apart and
    // resolves it whole from the first). Such surfaces share an EdramGroup that knows, for each tile row of EDRAM (16
    // sample rows), which surface wrote it last and the version it wrote; `row0` is this surface's first tile row
    // there, `have` the version of each of its tile rows it holds (SyncAliases).
    EdramGroup* group = nullptr;
    uint32_t row0 = 0;
    std::vector<uint64_t> have;
    // A colour surface: the first of its tile rows a depth surface wrote over since it last looked at them
    // (SyncDepthIntoColour); SIZE_MAX when none.
    size_t depth_over_row = SIZE_MAX;
    // A depth surface: the first of its tile rows a colour surface wrote over since it last looked at them
    // (SyncColourIntoDepth); SIZE_MAX when none.
    size_t colour_over_row = SIZE_MAX;
    // A 32-bit colour surface: the first of its tile rows a colour surface of another format wrote over since it last
    // looked at them (SyncFormatsIntoColour); SIZE_MAX when none.
    size_t format_over_row = SIZE_MAX;
    // The other surfaces of this pitch whose bases are a whole number of 32-bit tile rows from this one's (the
    // surfaces MarkWritten tells about its writes), as of `neighbours_of` surfaces made.
    std::vector<Surface*> neighbours;
    size_t neighbours_of = 0;
    // The tile rows [marked_first, marked_last) of its last MarkWritten, its group's `changes` and the renderer's
    // `edram_epoch_` right after it: while both stay, the EDRAM state already is what writing those rows again makes,
    // up to the versions' numbering.
    int32_t marked_first = 0, marked_last = 0;
    uint64_t marked_changes = 0, marked_epoch = UINT64_MAX;
    // Guest 2x MSAA drawn at the console's sample positions (UseViews): two layers of a pixel each (sample 0, then 1,
    // the pass's views), each drawn with its sample's offset. The image keeps its rows (a pixel's samples one under the
    // other, as EDRAM holds them) for everything else: the layers are copied into them before they are read
    // (ResolveSamples: drawn is what the layers hold newer), and loaded from them when they hold newer content
    // (views_stale: written while the surface was not drawn as views).
    Image views;
    VkImageLayout views_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageView views_depth[2] = {};  // a depth surface's layers' depth aspect, one each (depth resolves read them)
    VkImageView views_stencil[2] = {};  // their stencil aspect, the same
    VkImageView views_copy[2] = {};   // a depth surface's two layers, depth aspect then stencil (DepthStencilCopy)
    bool use_views = false;    // draws render into views
    // Host rows of the image holding what the layers do not (written outside the layers since they last matched; [0] >= [1]:
    // none): loaded into the layers before the next 2x pass.
    int32_t views_stale[2] = {0, INT32_MAX};
    bool StaleViews() const { return views_stale[0] < views_stale[1]; }
    void StaleRows(int32_t top, int32_t bottom) {
      views_stale[0] = std::min(views_stale[0], top), views_stale[1] = std::max(views_stale[1], bottom);
    }
    void FreshViews() { views_stale[0] = INT32_MAX, views_stale[1] = INT32_MIN; }
    Image& target() { return use_views ? views : ms.image ? ms : image; }  // what draws render into
    VkImageLayout& target_layout() { return use_views ? views_layout : ms.image ? ms_layout : layout; }
  };
  Surface* GetSurface(const SurfaceKey& key);
  bool ClearColor(const SurfaceKey& key, const float rgba[4]);
  bool ClearDepthStencil(const SurfaceKey& key, float depth, uint32_t stencil);
  // A width x height corner of a colour surface, as the host format's bytes, row after row.
  bool ReadBack(const SurfaceKey& key, uint32_t width, uint32_t height, std::vector<uint8_t>& bytes);
  // A colour surface's EDRAM words written into a depth surface (CopyColourWords): read and converted by one draw
  // (`fused`, where the device exports stencil), also into the depth surface's 2x layers when they matched its rows
  // (`layers`); else copied out, converted by a compute pass and drawn or copied in. The constructor's defaults are
  // both on; Initialize takes ANY360_COLOUR_WORDS_PASSES=3: neither, =2: fused without the layers (A/B).
  void SetColourWordsPasses(bool fused, bool layers) { colour_words_fused_ = fused, colour_words_layers_ = layers; }
  // For tests: `bytes` (the host format's, row after row) into rows [top, top + height) of a colour surface's image,
  // as they are.
  bool WriteRowsForTests(const SurfaceKey& key, uint32_t top, uint32_t width, uint32_t height, const std::vector<uint8_t>& bytes);
  // For tests: all of a 2x surface's rows image, or its two layers one after the other (`layers`; made when it has
  // none), written from (`write`) or read into `texels` (the host format's bytes; depth: 4 a texel, D24 in the low bits)
  // and a depth surface's `stencil` (a byte a texel). Nothing is copied between the two; a write leaves them as if they
  // matched.
  bool TransferViewsForTests(const SurfaceKey& key, bool layers, bool write, std::vector<uint8_t>& texels,
                             std::vector<uint8_t>& stencil);
  // For tests: CopyViews over the host pixels [rect[0], rect[2]) x [rect[1], rect[3]) of the rows image, in a batch, run
  // and waited for.
  bool CopyViewsForTests(const SurfaceKey& key, const int32_t rect[4], bool into_views);
  // For tests: a depth surface's 2x layers made and loaded from its rows (UseViews), then drawn as rows again.
  bool MakeViewsForTests(const SurfaceKey& key);
  // For tests: CopyColourWords from `colour`'s tile rows into `depth`'s, as SyncColourIntoDepth calls it, run and
  // waited for; then, with `load_views`, the depth surface's layers loaded from its rows where they are stale.
  bool CopyColourWordsForTests(const SurfaceKey& colour, const SurfaceKey& depth, uint32_t colour_row, uint32_t depth_row,
                               uint32_t rows, bool load_views);
  // For tests: a depth surface's rows image, or its two layers one after the other (`layers`), read back: the depth
  // aspect's 4 bytes a texel (D24: the depth's 24 bits, the rest zero; D32: the float) and the stencil's byte.
  bool ReadDepthStencilForTests(const SurfaceKey& key, bool layers, std::vector<uint32_t>& depth, std::vector<uint8_t>& stencil);

  void Draw(const DrawCall& draw) override;
  // Draws are recorded into one command buffer, the render pass kept open while the targets stay the same; Flush
  // submits them and waits (the command processor calls it before the CPU can observe GPU progress; resolves,
  // swaps, clears, readbacks and texture uploads call it first).
  void Flush() override;
  void WhenDone(std::function<void()> action) override;
  void WaitUntilSeen(uint32_t value) override;
  void SignalSeen(Signal signal, bool after_draws) override;
  void WhenCopied(std::function<void()> action, bool after_draws) override;
  void SignalGiven(Signal signal, bool held) override;
  void Note(const std::string& line) override {
    if (stall_log_) stall_log_(line);
  }
  // Small resolves of every format written into guest memory for the CPU, k_16_16 and k_16_16_FLOAT too (false, the
  // default, keeps those two on the GPU). With CommandProcessor::SetWaitUntilIdle, which has the CPU see them in time.
  void SetSmallCopiesWritten(bool on) { small_copies_written_ = on; }
  // The small resolves followed for CommandProcessor::SetCountWaits: its counts and the log's lines (false, the default).
  void SetCountWaits(bool on) { count_waits_ = on; }
  // Waits until every batch submitted so far has run and what follows each is done (guest memory up to date).
  void WaitIdle(sys::WaitCause cause = sys::WaitCause::kReadBack);
  // The card's time by frame, for the host's report, which closes each frame.
  CardFrames& card_frames() { return card_frames_; }
  // A resolve: the EDRAM surface RB_COPY_CONTROL selects, over the rectangle of the copy draw's vertices, converted to
  // RB_COPY_DEST_INFO's format and written tiled to guest memory at RB_COPY_DEST_BASE; then the cleared targets.
  void Copy(const uint32_t* registers) override;
  // A swap: the front buffer (texture fetch constant 0, as VdSwap writes it) read into the presented frame.
  void Swap(uint32_t frontbuffer, uint32_t width, uint32_t height, const uint32_t* registers) override;
  void Invalidate(uint32_t base, uint32_t size) override;
  uint64_t CpuWriteMark() const override { return textures_ ? textures_->CpuWriteMark() : 0; }
  void CpuWritesVisible(uint64_t mark) override {
    if (textures_) textures_->CpuWritesVisible(mark);
  }
  void GammaRamp(const uint32_t* table, const uint32_t* pwl) override;
  // A capture's start state (resolve_state.cpp): the resolves kept here (their images' texels, rectangles and
  // write-back state) and the texture cache's GPU sources over them, saved once every batch has run and put back
  // into a renderer that holds none. Not kept: the spares and small images, EDRAM, the textures cached from memory.
  std::vector<uint8_t> SaveState(std::string& summary) override;
  bool RestoreState(const std::vector<uint8_t>& state, std::string& summary) override;
  // The resolves and GPU sources, a line each (images numbered in the order of the resolves' bases): what a
  // capture's start state holds, the same after it is put back.
  std::string ResolveLayout() const;
  bool CountsSamples() const override { return query_pool_ != VK_NULL_HANDLE && occlusion_counts_; }
  // Occlusion queries counted on the GPU (the default), or answered at once with a fixed count by the command
  // processor, as the runtime's own GPU does (every object visible). Before the first query.
  void SetOcclusionCounts(bool counted) { occlusion_counts_ = counted; }
  void OcclusionQuery(bool end, uint32_t address) override;
  void SetProgressListener(std::function<void()> listener) override { progress_listener_ = std::move(listener); }

  // The last presented frame: RGBA8 pixels (R in the low byte), row after row; `number` counts swaps.
  // A frame is either still on the GPU (the surface the front buffer was resolved from, when guest memory holds
  // exactly that resolve: presented with RecordFrameBlit, no CPU work) or CPU pixels read from guest memory.
  struct Frame {
    uint32_t width = 0, height = 0;
    std::vector<uint32_t> pixels;  // CPU frames only
    uint64_t number = 0;
    bool on_gpu = false;
  };
  const Frame& frame() const { return frame_; }
  // The frame's pixels whichever way it is held (a GPU frame is read back: for tests and screenshots), through the
  // display gamma ramp as the reference presents them (k_8_8_8_8 front buffers: the 256-entry table). CPU frames'
  // pixels are already through it.
  bool ReadFrame(std::vector<uint32_t>& pixels);
  // Texels read back from an image of `format` made RGBA8 (red in the low byte) in place: BGRA8 swapped, the 10-bit
  // A2B10G10R10 / A2R10G10B10 ones rounded to 8 bits a channel (alpha 0-3 to 0-255). RGBA8 and other formats as they
  // are.
  static void TexelsToRGBA8(VkFormat format, std::vector<uint32_t>& pixels);
  // The 8-bit output of each 8-bit input through the gamma ramp's table, per channel (red, green, blue).
  const std::array<std::array<uint8_t, 256>, 3>& gamma_lut() const { return gamma_lut_; }
  // Records the frame's blit onto `target` (in TRANSFER_DST layout) over [dst0, dst1): a GPU frame through the gamma
  // ramp (a compute pass into an intermediate image), a CPU frame's pixels copied into that image; then the linear
  // blit, or FSR 1 and a 1:1 blit (SetUpscale).
  void RecordFrameBlit(VkCommandBuffer cb, VkImage target, VkOffset3D dst0, VkOffset3D dst1);

  const RendererStats& stats() const { return stats_; }
  // Whether this device's colour draws copy half floats between 2x rows and layers to the bit (ProbeHalfCopy): if not,
  // k_2_10_10_10_FLOAT surfaces are copied through the buffer.
  struct HalfCopy {
    bool exact = false;             // what the copies go by
    bool measured = false;          // the draws ran and were compared
    uint32_t changed[2] = {};       // halves of 262,144 (each of the 65,536 in each channel): into the layers, back
    uint16_t first[2] = {};         // the first one changed: before, after
    double ms = 0;
    std::string Describe() const;
  };
  const HalfCopy& half_copy() const { return half_copy_; }
  // Clears of other surfaces over at least `rects` rectangles are drawn, fewer go to vkCmdClearAttachments (8 by default).
  void SetClearDrawMinRects(size_t rects) { clear_draw_min_rects_ = rects; }
  // Each occlusion query's time from its end (EVENT_WRITE_ZPD) to its counts written into guest memory, in
  // microseconds, since the last call (any thread; at most kQueryLatencies kept a period, `dropped` the rest).
  static constexpr size_t kQueryLatencies = 1 << 16;
  void TakeQueryLatencies(std::vector<uint32_t>& out, uint64_t& dropped);
  // The same time in its stages (microseconds): from the end to its batch's submission, from there to the batch's
  // fence seen signalled (the GPU's run, behind the batches before it), from there to the counts written.
  struct QueryTiming {
    uint32_t total = 0, to_submit = 0, on_gpu = 0, to_write = 0;
  };
  void TakeQueryTimings(std::vector<QueryTiming>& out, uint64_t& dropped);
  // With ANY360_DRAW_TIMING set: the GPU's time by pixel shader (its hash; 0: draws without one), from a time stamp
  // before each draw, nanoseconds and draws. A diagnostic: the time stamps cost a little and serialize nothing, so a
  // draw's interval may hold some of its neighbours' work.
  struct ShaderTime {
    uint64_t ns = 0, draws = 0, vertex_hash = 0;
    uint64_t indices = 0;  // the draws' vertices (indices), to tell vertex-bound draws from small ones
  };
  std::map<uint64_t, ShaderTime> shader_times() const {
    std::lock_guard lock(shader_times_mutex_);
    return shader_times_;
  }
  const std::string& last_error() const { return last_error_; }
  // Every failure so far, by reason (last_error's text).
  const std::map<std::string, uint32_t>& failures() const { return failures_; }
  bool guest_memory_in_place() const { return shared_memory_imported_; }
  // For diagnostics: the textures uploaded so far by (base, format, width, height), and whether a base is the
  // destination of a resolve (with its destination format, or UINT32_MAX).
  TextureCache* texture_cache() { return textures_.get(); }
  // What the renderer holds, to see it does not grow without bound: render targets, resolves kept, pipelines.
  size_t surface_count() const { return surfaces_.size(); }
  size_t resolved_count() const { return resolved_.size(); }
  // The resolution scale a resolve kept on the GPU holds at `dest_base` (0: none there), for tests.
  uint32_t resolve_scale(uint32_t dest_base) const {
    const auto it = resolved_.find(dest_base & 0x1FFFFFFF);
    return it == resolved_.end() ? 0 : it->second.scale;
  }
  // Writes a resolve kept on the GPU at `dest_base` into guest memory now, for tools that read the destination
  // (gfx_replay --dump-resolves): false when none is kept there, or guest memory already holds it or newer texels (a
  // resolve on the CPU since: written back again, the older image went over them, and the replay went on with it).
  // A write-back already recorded in a batch (not stale, pending) is waited for: memory holds it on return.
  bool WriteBackForTools(uint32_t dest_base) {
    const auto it = resolved_.find(dest_base & 0x1FFFFFFF);
    if (it == resolved_.end() || !it->second.image.image) return false;
    if (it->second.stale) return WriteBackResolved(it->first, it->second);
    WaitPendingWriteBack(it->second);
    return true;
  }
  // A resolve kept on the GPU at `dest_base` as its image holds it (resolution scale included), 8-bit RGBA texels, for
  // tools that compare replays at a scale (gfx_replay --dump-resolves): false when none is kept there.
  bool ReadResolvedForTools(uint32_t dest_base, uint32_t& width, uint32_t& height, std::vector<uint32_t>& pixels) {
    const auto it = resolved_.find(dest_base & 0x1FFFFFFF);
    if (it == resolved_.end() || !it->second.image.image || it->second.depth) return false;
    Resolved& r = it->second;
    width = r.width * r.scale, height = r.height * r.scale;
    return ReadImageRGBA8(r.image, r.layout, r.x * r.scale, r.y * r.scale, width, height, pixels);
  }
  // The same, any colour format, as the image's texels are stored (`bytes_per_texel` of them each).
  bool ReadResolvedRawForTools(uint32_t dest_base, uint32_t& width, uint32_t& height, uint32_t& bytes_per_texel,
                               std::vector<uint8_t>& bytes);
  size_t pipeline_count() const { return pipelines_.size(); }
  // A host that watches guest memory for CPU writes (as for textures): guest memory copied into video memory is then
  // copied again only after a write (GuestMemoryWritten), not at every batch. `watch(begin, end)` arms a one-shot watch.
  void SetMemoryWatch(std::function<void(uint32_t, uint32_t)> watch);
  // [begin, end) of guest memory was written (by the CPU, a resolve's write-back, a replay): its copy in video memory
  // is stale. Any thread.
  void GuestMemoryWritten(uint32_t begin, uint32_t end);
  // The CPU wrote [begin, end) of guest memory (a watched write; any thread): a resolve kept on the GPU over it is
  // superseded, never written back over what the title put there since (a title reuses a resolve's memory for
  // streamed textures and vertices; written back late, the old copy turned them to noise). Writes the renderer makes
  // itself (WritingGuestMemory on the writing thread) are not the CPU's.
  void CpuWrote(uint32_t begin, uint32_t end);
  static bool WritingGuestMemory();
  // Diagnostics: each write the GPU side makes into guest memory checked against the textures in the cache; one that
  // lands on a compressed texture (DXT, DXN, 5:6:5: never a render target's copy) is noted with where it came from
  // (TakeAuditLog, any thread). `what`: the writing path.
  void SetAuditWrites(bool on) { audit_writes_ = on; }
  // Diagnostics: told where the renderer's threads are when a wait for a batch lasts more than 5 s (once a wait).
  // Also where a destruction of more than kSlowDestroy is logged.
  void SetStallLog(std::function<void(const std::string&)> log) {
    device_.SetSlowDestroyLog(log);
    stall_log_ = std::move(log);
  }
  void AuditWrite(const char* what, uint32_t begin, uint32_t end);
  std::vector<std::string> TakeAuditLog();
  uint32_t ResolveFormatAt(uint32_t base) const {
    const auto it = resolve_formats_.find(base);
    return it == resolve_formats_.end() ? UINT32_MAX : it->second;
  }
  VkFormat depth_format() const { return depth_format_; }

 private:
  struct TranslatedShader;
  // Everything a pipeline is created from; plain dwords so it compares as bytes.
  struct PipelineKey {
    uint64_t vs_module, ps_module;  // the translations (a shader per modification: interpolators...)
    uint64_t layout;                // the pipeline layout (by texture and sampler counts)
    uint32_t topology, cull_mode, front_face_clockwise, polygon_mode;
    uint32_t depth_control;     // RB_DEPTHCONTROL normalized (0: depth and stencil off)
    uint32_t depth_format;      // host format of the depth/stencil attachment (VK_FORMAT_UNDEFINED: none)
    uint32_t color_formats[4];  // host format of each colour attachment (VK_FORMAT_UNDEFINED: none)
    uint32_t blend_controls[4]; // RB_BLENDCONTROL0-3 (0x00010001: no blending)
    uint32_t color_masks;       // RB_COLOR_MASK of the bound targets
    uint32_t primitive_restart; // strips cut where the index buffer holds the reset index
    uint32_t samples;           // host MSAA samples of the pass's targets
    uint32_t view_mask;         // the pass's views (0b11: a 2x MSAA pass drawn one layer a sample; 0: none)
    uint32_t patch_control_points;  // tessellated: control points a patch (vs_module is then the evaluation stage)
    uint32_t depth_clamp;           // PA_CL_CLIP_CNTL clip_disable: no near/far clipping, depth clamped to 0-1
    uint64_t tess_vertex_module, tess_control_module;  // tessellated: the helper vertex and control shaders
    // The pixel shader's texture specialization constants (SpirvShaderTranslator::TextureSpecialization): post-swizzle
    // signs, a byte a fetch constant, and a bit a fetch constant for 3D data, resolution-scaled textures, textures the
    // size of the scissor (textures_whole_target) and point magnification of resolution-scaled textures.
    uint32_t ps_texture_signs[8];
    uint32_t ps_textures_3d, ps_textures_scaled, ps_textures_whole, ps_textures_point;
    bool operator<(const PipelineKey& other) const { return std::memcmp(this, &other, sizeof(*this)) < 0; }
    bool operator==(const PipelineKey& other) const { return std::memcmp(this, &other, sizeof(*this)) == 0; }
  };
  // The analyzed shader (no translation yet), and its translation for a modification.
  TranslatedShader* GetShader(const gfx::Shader& shader);
  VkShaderModule GetModule(TranslatedShader& shader, uint64_t modification);
  // The pipeline of a key; asynchronously, VK_NULL_HANDLE with `pending` set while it compiles.
  VkPipeline GetPipeline(const PipelineKey& key, bool& pending);
  VkPipeline CreatePipeline(const PipelineKey& key);  // any thread
  // ANY360_PIPELINE_STATS=<file>: each pipeline's shaders as the driver compiled them, a line a pipeline (registers,
  // instructions, spills...), and with ANY360_PIPELINE_ISA=<dir> their internal representations (the GPU's assembly).
  void PipelineStats(const PipelineKey& key, VkPipeline pipeline);
  std::mutex module_names_mutex_;
  std::unordered_map<uint64_t, std::string> module_names_;  // "ps <hash>_<modification>", while the stats are on
  void CompilePipelines();                            // a compiler thread
  void TakeCompiledPipelines();                       // compile_mutex_ held
  void SavePipelineCache();                           // any thread
  void RecordRecipe(const PipelineKey& key);  // the renderer's thread
  void LoadRecipes();                         // Initialize
  void SaveRecipes();                         // any thread
  // Texture set layouts by stage and counts (sampled images, then samplers, as the reference lays them out) and
  // pipeline layouts by the four counts.
  VkDescriptorSetLayout TextureSetLayout(bool vertex, uint32_t textures, uint32_t samplers);
  VkPipelineLayout PipelineLayout(uint32_t vs_textures, uint32_t vs_samplers, uint32_t ps_textures, uint32_t ps_samplers);
  bool Fail(const std::string& why);
  bool GammaPass();  // the gamma pass's pipeline and resources, made on first use
  struct GammaFrame;
  // The GPU frame through the gamma ramp into `g`'s image (left in GENERAL layout).
  void RecordGamma(VkCommandBuffer cb, GammaFrame& g);
  bool FsrPass();    // the FSR 1 passes' pipelines and resources, made on first use
  // EASU from gamma frame `index`'s image (the frame through the gamma ramp, frame_.width x frame_.height, in
  // TRANSFER_SRC_OPTIMAL) to a width x height image, then RCAS into fsr_rcas_, left in TRANSFER_SRC_OPTIMAL.
  bool RecordFsr(VkCommandBuffer cb, uint32_t index, uint32_t width, uint32_t height);
  // A depth resolve's copy: the surface's depth and stencil over the rectangle (in pixels; one sample of each pixel
  // of an MSAA surface, `sample_x` x `sample_y` samples a pixel), written as the EDRAM words. `d3d_centres`: drawn
  // with D3D's pixel centres (PA_SU_VTX_CNTL pix_center 0), see ResolveDepthOnGpu.
  bool ResolveDepth(Surface& surface, bool float24, int32_t x0, int32_t y0, uint32_t width, uint32_t height,
                    uint32_t sample_x, uint32_t sample_y, uint32_t sample, uint32_t dest_base, uint32_t dest_pitch,
                    uint32_t dest_endian, uint32_t dest_format, bool d3d_centres);
  bool ImportGuestMemory();
  VkCommandBuffer Record();  // the batch's command buffer, begun when needed
  void EndRendering();
  void Transition(VkCommandBuffer cb, Image& image, VkImageLayout& layout, VkImageLayout to, VkImageAspectFlags aspect);

  Device& device_;
  // A depth clear value as Vulkan takes it: as is with VK_EXT_depth_range_unrestricted (a float24 word above 1.0 kept
  // to the bit), else clamped to [0, 1] (fragments never pass 1.0, so depth tests see no difference).
  float ClearDepth(float depth) const {
    return device_.depth_unrestricted() ? depth : depth < 0.0f ? 0.0f : depth > 1.0f ? 1.0f : depth;
  }
  uint8_t* physical_;  // written by resolves
  uint32_t mirror_bytes_;
  uint32_t scale_ = 1;  // resolution scale
  uint32_t msaa_ = 1;   // host MSAA asked for
  bool occlusion_counts_ = true;  // SetOcclusionCounts
  VkSampleCountFlagBits samples_ = VK_SAMPLE_COUNT_1_BIT;  // host MSAA the device has
  // The samples drawn into a surface's multisampled image since its last resolve, within the host pixels x0-x1,
  // y0-y1 (what is about to be read), into its image (outside a pass).
  // `one_sample`: sample 0 of each pixel instead of the average, the samples kept to resolve again (a copy a title
  // reads as data); averaged when the surface cannot.
  void ResolveSamples(VkCommandBuffer cb, Surface& surface, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                      bool one_sample = false);
  bool SampleBitsViews(Surface& surface);
  // A surface back to one sample: its samples resolved, its multisampled image pooled once the batch has run (nothing
  // of it lost; the next surface of its size and format needing samples takes it, else freed after 2 s).
  // top, bottom: the host rows about to be written in its image (a surface drawn as views loads them again).
  // `whole_rows`: the write that follows covers rows top to bottom across the surface's width.
  void DropSamples(Surface& surface, int32_t top = 0, int32_t bottom = INT32_MAX, bool whole_rows = false);
  // A surface's multisampled image (not yet drawn into).
  bool CreateSamples(Surface& surface);
  // A surface drawn back at one sample given its samples again, when a clear over `area` is about to cover all it
  // holds (the multisampled image needs nothing of the single-sample one).
  void GiveSamplesBack(Surface* surface, const int32_t area[4]);
  // A surface about to be drawn by a pass of guest 2x MSAA (views true: into its layers, made and loaded first when
  // needed) or of anything else (false: its layers copied into its rows first; they are loaded again before the next
  // 2x pass). Outside a pass. False when the layers cannot be made.
  bool UseViews(Surface& surface, bool views);
  // Copies between a surface's layers and its rows over host pixels [left, right) x [top, bottom) of the rows (whole
  // pixel rows: both samples), outside a pass.
  void CopyViews(VkCommandBuffer cb, Surface& surface, int32_t left, int32_t top, int32_t right, int32_t bottom,
                 bool into_views);
  std::vector<VkImageCopy> view_regions_;  // CopyViews' regions, reused
  // Guest 2x MSAA drawn as views (the default; ANY360_2X_AS_ROWS=1: as rows, both samples at the pixel's x).
  bool views_2x_ = true;
  bool one_sample_2x_ = false;  // SetGuestMsaaOneSample
  bool texture_signs_dynamic_ = false;  // ANY360_TEXTURE_SIGNS_DYNAMIC=1: texture signs read at run time
  // The views a 2x pass draws: both samples' layers, or sample 0's alone (SetGuestMsaaOneSample).
  uint32_t ViewMask() const { return one_sample_2x_ ? 0b01u : 0b11u; }
  // The layer holding a sample.
  uint32_t SampleLayer(uint32_t sample) const { return one_sample_2x_ ? 0u : sample & 1; }
  // Colour resolves of a surface drawn as views read its layers (ANY360_VIEWS_RESOLVE_ROWS=1: through its rows, A/B).
  bool views_resolve_ = true;
  bool half_bias_one_pass_ = true;  // ANY360_HALF_BIAS_TWO_PASSES=1: a blit then ScaleOnGpu (A/B)
  // Before a surface is read or drawn: what the surfaces over the same EDRAM wrote since it last did, copied into it
  // at their rows (their samples first resolved and dropped, its own too). True when something was copied.
  // Rows within [skip_top, skip_bottom) (host rows) are left: the caller overwrites them whole.
  // `need_bottom`: the host rows the caller uses (depth under the rows below it is converted later, when needed).
  bool SyncAliases(Surface& surface, int32_t skip_top = 0, int32_t skip_bottom = 0, int32_t need_bottom = INT32_MAX);
  // An EDRAM alias copy between two surfaces drawn as views (SyncAliases): `writer`'s layers into `s`'s, straight,
  // when the writer's layers hold the rows and the copy replaces whole pixel rows of `s` that its rows do not hold
  // newer. Neither's rows are touched; `s`'s layers hold the rows newer after it. False: nothing done.
  bool AliasLayers(Surface& s, Surface& writer, int32_t top, int32_t source_top, int32_t width, int32_t height);
  // Whether a surface over shared EDRAM has rows above `need_bottom` (host rows) another one wrote since it last held
  // them: depth words over a colour surface's rows, or rows a surface of its group wrote.
  bool AliasesNewer(const Surface* surface, int32_t need_bottom = INT32_MAX) const {
    return DepthOver(surface, need_bottom) || ColourOver(surface, need_bottom) || FormatOver(surface, need_bottom) ||
           GroupNewer(surface, need_bottom);
  }
  // The tile rows above host row `bottom` (all of them for INT32_MAX).
  size_t RowsAbove(const Surface& surface, int32_t bottom) const {
    const int32_t row_height = 16 * int32_t(scale_);
    return std::min(surface.have.size(), size_t((int64_t(std::max(bottom, 0)) + row_height - 1) / row_height));
  }
  bool DepthOver(const Surface* surface, int32_t need_bottom) const {
    return surface && surface->depth_over_row < RowsAbove(*surface, need_bottom);
  }
  bool ColourOver(const Surface* surface, int32_t need_bottom) const {
    return surface && surface->colour_over_row < RowsAbove(*surface, need_bottom);
  }
  bool FormatOver(const Surface* surface, int32_t need_bottom) const {
    return surface && surface->format_over_row < RowsAbove(*surface, need_bottom);
  }
  bool GroupNewer(const Surface* surface, int32_t need_bottom = INT32_MAX) const {
    if (!surface || !surface->group || surface->group->members < 2) return false;
    const EdramGroup& g = *surface->group;
    for (size_t i = 0, rows = RowsAbove(*surface, need_bottom); i < rows; ++i) {
      if (g.version[surface->row0 + i] > surface->have[i] && g.writer[surface->row0 + i] != surface) return true;
    }
    return false;
  }
  // The tile rows of `surface` host rows [top, bottom) cover, written by it now; `version`: one write that several
  // surfaces hold (ClearColourOverDepth), none of them newer than another.
  void MarkWritten(Surface* surface, int32_t top, int32_t bottom, uint64_t version = 0);
  // A colour clear of `colour`'s samples [left, right) x [top, bottom) with the 32-bit EDRAM word `word`: the depth
  // surfaces of any pitch over the EDRAM tiles it covers whole read that word there from now on (depth word << 8 |
  // stencil, 24-bit unorm or float24), as the console's one EDRAM holds it. A depth pass at half resolution over the
  // tiles of a full-resolution colour target, cleared through that target and tested GEQUAL (Crackdown's smoke),
  // otherwise kept what an earlier pass left there and rejected everything. `skip`: a depth surface the same resolve
  // clears itself. Colour draws over depth are not carried (their content is not one value). Colour surfaces of
  // other pitches or formats over those tiles (k_8_8_8_8 and k_2_10_10_10 hosts) take the word too: Fable II resolves
  // its haze target 8 rows below what its clears cover, rows a scene resolve's clear had zeroed at another pitch.
  void ClearColourOverDepth(Surface& colour, int32_t left, int32_t top, int32_t right, int32_t bottom,
                            uint32_t word, const Surface* skip);
  std::map<std::array<uint32_t, 4>, std::unique_ptr<EdramGroup>> edram_groups_;
  uint64_t edram_version_ = 0;
  uint64_t edram_epoch_ = 0;  // changes to the EDRAM state other than MarkWritten's (surfaces made, syncs, clears)
  void EdramChanged() { ++edram_epoch_, ++stats_.edram_changes; }
  uint32_t viewport_extent_ = 4096;  // the host viewport's size for every draw (a power of two: Draw)
  // What a surface's samples or layers hold newer, less a rectangle its single-sample image now holds the same: by
  // the band rule of ResolveSamples (only a band across what was drawn takes it in).
  static void ShrinkDrawn(Surface& s, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    int32_t* d = s.drawn;
    if (x0 <= d[0] && x1 >= d[2]) {
      if (y0 <= d[1]) d[1] = std::max(d[1], y1);
      if (y1 >= d[3]) d[3] = std::min(d[3], y0);
    } else if (y0 <= d[1] && y1 >= d[3]) {
      if (x0 <= d[0]) d[0] = std::max(d[0], x1);
      if (x1 >= d[2]) d[2] = std::min(d[2], x0);
    }
    if (d[2] <= d[0] || d[3] <= d[1]) d[0] = d[1] = INT32_MAX, d[2] = d[3] = INT32_MIN;
  }
  // `writes`: the rows change (false: a depth target only tested).
  void GrowDrawn(Surface* surface, int32_t left, int32_t top, int32_t right, int32_t bottom, bool writes = true) {
    if (!surface) return;
    // EDRAM the draw leaves as it was is not newer there (a depth target only tested: a colour surface over it, or its
    // words drawn into it, stay newer).
    if (surface->group && writes) MarkWritten(surface, top, bottom);
    int32_t* w = surface->written;
    w[0] = std::min(w[0], left), w[1] = std::min(w[1], top), w[2] = std::max(w[2], right), w[3] = std::max(w[3], bottom);
    if (writes && surface->views.image && !surface->use_views) {  // its rows drawn, not its layers
      surface->StaleRows(top, bottom);
    }
    if (!surface->ms.image && !surface->use_views) return;
    surface->drawn[0] = std::min(surface->drawn[0], left), surface->drawn[1] = std::min(surface->drawn[1], top);
    surface->drawn[2] = std::max(surface->drawn[2], right), surface->drawn[3] = std::max(surface->drawn[3], bottom);
  }
  std::unique_ptr<rex::graphics::SpirvShaderTranslator> translator_;
  struct ShaderKeyHash {
    size_t operator()(const std::pair<uint32_t, uint64_t>& k) const { return size_t(k.second ^ (uint64_t(k.first) << 63)); }
  };
  std::unordered_map<std::pair<uint32_t, uint64_t>, std::unique_ptr<TranslatedShader>, ShaderKeyHash> shaders_;  // (type, hash)
  std::unordered_map<PipelineKey, VkPipeline, BytesHash> pipelines_;  // VK_NULL_HANDLE: creation failed
  VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
  std::string pipeline_cache_path_;
  std::mutex save_mutex_;
  bool async_pipelines_ = false;
  // Asynchronous pipelines: the keys to compile, those queued or compiling, those done (taken by GetPipeline), and
  // the count made and the count in the file when it was last written.
  std::mutex compile_mutex_;
  std::condition_variable compile_cv_, compiled_cv_;
  std::deque<PipelineKey> compile_queue_;
  std::set<PipelineKey> compiling_;
  std::vector<std::pair<PipelineKey, VkPipeline>> compiled_;
  uint32_t compiled_total_ = 0, compiled_saved_ = 0;
  uint32_t pipeline_waits_this_frame_ = 0;  // draws that waited for a pipeline since the last swap
  bool compile_stop_ = false;
  std::vector<std::thread> compilers_;
  // Recipes (recipe_store.h), and what a pipeline key's handles were made from. recipes_mutex_ guards what SaveRecipes
  // reads from another thread.
  std::mutex recipes_mutex_;
  PipelineRecipeStore recipes_;
  std::unordered_map<uint64_t, std::pair<const TranslatedShader*, uint64_t>> module_sources_;  // module: shader, modification
  std::unordered_map<uint64_t, std::array<uint32_t, 4>> layout_counts_;  // pipeline layout: its counts
  size_t recipes_loaded_ = 0, warm_next_ = 0;  // recipes_.warm()[warm_next_ ...] are still to be queued
  // The pipelines the warm-up queued: recorded in the store at their first draw.
  std::unordered_set<PipelineKey, BytesHash> warmed_keys_;
  // The host settings a recipe's pipelines depend on (host MSAA, resolution scale, 2x drawn as views, depth format).
  uint64_t RecipeSettings() const;
  std::unordered_map<SurfaceKey, std::unique_ptr<Surface>, BytesHash> surfaces_;
  std::unique_ptr<TextureCache> textures_;
  VkFormat depth_format_ = VK_FORMAT_UNDEFINED;
  VkFormat depth_format_request_ = VK_FORMAT_UNDEFINED;

  VkDescriptorSetLayout shared_layout_ = VK_NULL_HANDLE, constants_layout_ = VK_NULL_HANDLE, empty_layout_ = VK_NULL_HANDLE;
  std::map<std::array<uint32_t, 3>, VkDescriptorSetLayout> texture_layouts_;
  VkDescriptorSetLayout texture_layout_table_[2][17][17] = {};  // texture_layouts_ for counts up to 16, without the tree
  std::map<std::array<uint32_t, 4>, VkPipelineLayout> pipeline_layouts_;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkDescriptorSet shared_set_ = VK_NULL_HANDLE, empty_set_ = VK_NULL_HANDLE;
  Buffer shared_memory_;
  bool shared_memory_imported_ = false;  // guest memory read in place (no copy per draw)
  // Guest memory the shaders read (vertices) from video memory: each batch first copies the ranges its draws fetch
  // from the imported guest memory (one transfer over the bus, not a fetch per vertex attribute through it).
  Buffer vram_guest_;
  // Memory exports (memexport): the guest ranges a draw's shaders wrote, each at an offset of the readback buffer
  // (guest memory in video memory: copied there at the flush, then into guest memory once the batch is done).
  struct MemExport {
    uint32_t base, bytes, readback;
  };
  std::vector<MemExport> memexports_;
  Buffer memexport_readback_;
  void MemExported(std::vector<MemExport> exports);
  // Memory exports logged by the shader (a compute dispatch whose translation bounds its stores): the dispatch's store
  // log in memexport_log_ (a region a batch), read back at the batch's end and written into guest memory once it has
  // run; the streams it may write (LandMemExports waits for them). The batch holds what follows it until then.
  struct LoggedExport {
    uint32_t first_dword, entries, stride;  // stride: the entries an invocation
  };
  // A region a batch, small at first and grown to the largest export (or batch of exports) seen, up to the most.
  static constexpr uint32_t kMemExportLogFirstDwords = 1u << 16;  // 256 KB a batch
  static constexpr uint32_t kMemExportLogMostDwords = 8u << 20;   // 32 MB a batch
  uint32_t memexport_log_batch_dwords_ = 0;
  Buffer memexport_log_;
  bool CreateMemExportLog(uint32_t batch_dwords);
  bool GrowMemExportLog(uint64_t dwords);
  std::map<VkShaderModule, uint32_t> memexport_log_strides_;  // a compute module's entries an invocation (0: none)
  std::vector<LoggedExport> memexport_logs_;                  // the open batch's
  std::vector<MemExport> memexport_log_ranges_;
  uint32_t memexport_log_dwords_ = 0;
  void LandMemExports(uint32_t begin, uint32_t end);
  // Logged exports landed (written into guest memory) and the CPU's copy staged for an upload are not interleaved:
  // pages staged while an export into them is in flight get its logged stores again on the GPU after the copy
  // (ApplyMemExportLogs, memexport_apply_shader.cpp), those staged after it has landed already hold them.
  std::mutex memexport_land_mutex_;
  mutable std::atomic<uint64_t> ns_record_indices_{0}, record_index_bytes_{0}, record_index_draws_{0};
  std::atomic<uint32_t> memexport_unlanded_{0};  // batches whose logged stores are not in guest memory yet
  bool MemExportApplyPass();
  void ApplyMemExportLogs(VkCommandBuffer cb, const std::vector<uint32_t>& batches);
  VkDescriptorSetLayout memexport_apply_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout memexport_apply_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline memexport_apply_pipeline_ = VK_NULL_HANDLE;
  VkDescriptorPool memexport_apply_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet memexport_apply_set_ = VK_NULL_HANDLE;
  void MemExportRanges(const uint32_t* regs, const TranslatedShader* vs, const TranslatedShader* ps,
                       std::vector<MemExport>& exports) const;
  std::vector<MemExport> memexport_ranges_;  // MemExportWithoutRasterization's, reused
  // A draw nothing of which reaches a target (EDRAM mode other than 4 or 5, no target, an empty scissor): a vertex
  // shader exporting to memory still runs, as a compute dispatch of its translation for memexport (one invocation a
  // guest vertex). False when the vertex shader exports nothing.
  bool MemExportWithoutRasterization(const DrawCall& draw);
  std::map<VkShaderModule, VkPipeline> memexport_pipelines_;
  uint32_t memexport_dispatches_ = 0;
 public:
  uint32_t memexport_dispatches() const { return memexport_dispatches_; }
  uint32_t memexport_unlanded() const { return memexport_unlanded_.load(std::memory_order_acquire); }
 private:
  bool vram_guest_on_ = false;
  // Pages (4 KB) of guest memory whose copy in video memory is current (with a watch set; else none are kept).
  static constexpr uint32_t kGuestPageShift = 12;
  std::unique_ptr<std::atomic<uint64_t>[]> vram_valid_;
  // By page: how often the CPU wrote it after it was copied (each a fault on the watch), halved every few hundred
  // frames. A page written that often (a vertex buffer the title fills every frame) is copied again by every batch
  // that reads it instead, never watched: a copy of 4 KB costs far less than the fault.
  std::unique_ptr<std::atomic<uint8_t>[]> vram_writes_;
  static constexpr uint8_t kHotPageWrites = 3;
  uint32_t hot_decay_frames_ = 0;
  std::vector<VkBufferCopy> watch_runs_;
  std::function<void(uint32_t, uint32_t)> guest_watch_;
  std::vector<VkBufferCopy> upload_regions_, upload_regions_scratch_;
  // Without the import: the guest memory ranges the batch's shaders read (vertex buffers, indices a rectangle list's
  // vertex shader loads), copied into the mirror when the batch is submitted.
  std::vector<std::pair<uint32_t, uint32_t>> batch_ranges_;  // begin, end
  // Resolves kept on the GPU, by destination base: the destination's texels at their coordinates (an image as wide
  // as the destination pitch), which textures reading that destination copy from. A resolve of more than
  // kReadBackMaxBytes is not read back into guest memory (the CPU reads small ones: exposure, picking).
  struct Resolved {
    Image image;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t pitch = 0, endian = 0, x = 0, y = 0, width = 0, height = 0;  // the last resolve's rectangle
    // The last resolve's own rectangle, without what earlier ones left unwritten (x, y, width, height then hold the
    // union): where JoinContainingResolve takes the next one beside it.
    uint32_t last_x = 0, last_y = 0, last_width = 0;
    bool stale = false;    // guest memory lacks it (a resolve kept on the GPU only)
    // The state of its writes into guest memory, shared with the write-backs queued in batches (the completion
    // thread sets it once a batch has run, also after this destination was superseded and erased).
    struct WriteBackState {
      std::atomic<bool> pending{false};  // a write into guest memory is recorded in a batch, done when it has run
      // What guest memory holds of this destination: the Signature of the last write-back that landed there (0:
      // none). A late read (late_resolve_reads) is only right when it is this resolve's: a destination two resolves
      // share in a frame (Call of Duty: Black Ops's shadow depth, then its colour grading table) holds the other
      // one's texels.
      std::atomic<uint64_t> landed{0};
    };
    std::shared_ptr<WriteBackState> write_back = std::make_shared<WriteBackState>();
    uint32_t pending_batch = 0;  // the batch of the write pending
    uint64_t Signature() const {
      return (uint64_t(image.format) * 0x9E3779B97F4A7C15ull) ^ (uint64_t(pitch) << 48 | uint64_t(width) << 32 |
                                                                  uint64_t(height) << 16 | (x ^ y << 8));
    }
    bool depth = false;    // a depth resolve (written back as the guest's depth words; a k_32_FLOAT colour one as its floats)
    bool float24 = false;  // a depth resolve from a D24FS8 surface (written back as float24 words)
    bool d3d_centres = false;  // a depth resolve of a pass drawn with D3D's pixel centres (ResolveDepthOnGpu)
    uint32_t scale = 1;    // host texels a guest texel along each axis (colour resolves: the resolution scale)
    Image small;           // a scaled resolve brought to one texel a guest texel for its write-back
    VkImageLayout small_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    // The images of the other formats last resolved here (titles alternate colour and depth resolves to one
    // destination, Crackdown three formats at one address in its cut-scenes): swapped back in instead of an image
    // made and freed at each resolve. The oldest beyond kSpares is freed.
    struct Spare {
      Image image;
      VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
      uint32_t scale = 1;
      Image small;  // its own small image, swapped in with it (else made again at each write-back)
      VkImageLayout small_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    };
    static constexpr size_t kSpares = 4;
    std::vector<Spare> spares;  // oldest first
    // A depth resolve's stencil (the depth word's low byte), R8_UINT at the guest's resolution, one texel a guest
    // texel of the destination, in TRANSFER_SRC_OPTIMAL between uses: what the write-back and the depth words a
    // k_8_8_8_8 texture reads put below the depth. `stencil_valid`: it holds this depth resolve's (else 0 is used).
    Image stencil;
    VkImageLayout stencil_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool stencil_valid = false;
    // SeedJoinedRows: the rows a joined destination starts at and the order of the source copied there last.
    int32_t seeded_row = -1;
    uint64_t seeded_order = 0;
  };
  // Writes a resolve kept on the GPU into guest memory: now (WriteBackResolved: the batch runs), or when the batch
  // has run (QueueWriteBack: its copy recorded in the batch; the CPU reads guest memory only after a fence, which runs
  // the batch first).
  bool WriteBackResolved(uint32_t base, Resolved& r);
  // The resolve image for `base` in `format`, at least `pitch` x `rows`: made, or grown keeping what earlier
  // resolves wrote there (copied in the batch; the old image freed once the batch has run).
  bool EnsureResolveImage(Resolved& r, VkFormat format, uint32_t pitch, uint32_t rows, VkImageUsageFlags usage);
  bool QueueWriteBack(uint32_t base, Resolved& r);
  // Waits for the batch that holds `r`'s recorded write-back, if one is pending (flushed first when still open).
  void WaitPendingWriteBack(const Resolved& r);
  // Textures sampling a resolve's image in place (TextureCache::SetSourceView): the destination's Resolved while
  // `image` is still its image, its views by format and components, and the image put in a layout for the next use.
  Resolved* SourceResolved(uint32_t base, VkImage image);
  VkImageView SourceView(uint32_t base, VkImage image, VkFormat format, VkComponentMapping components);
  bool SourceLayout(uint32_t base, VkImage image, VkImageLayout layout);
  // A resolve image no batch recorded from now on uses: freed with its sampled views once the batch has run.
  void RetireResolveImage(Image& image);
  struct PendingWriteBack {
    Buffer buffer;
    std::shared_ptr<Resolved::WriteBackState> state;
    uint32_t base, x, y, width, height, pitch, endian, element;
    bool depth, float24;
    bool stencil = false;  // a depth resolve's stencil bytes follow the floats in the buffer (width a row)
    bool exchange_5_bit_fields = false;  // k_1_5_5_5 from its A1R5G5B5 words (WriteBack's)
    uint64_t signature;  // the resolve's Signature when queued
  };
  // Batches in flight: each submission keeps what its commands use until the GPU has run it. A completion thread
  // waits for them in order, then does what was to follow each (guest memory writes of resolves, the command
  // processor's fences and interrupts) and frees what it used (staging buffers, retired images).
  static constexpr uint32_t kGpuMarks = 1024;  // time stamps a batch
  // A surface's samples dropped (DropSamples): kept once the batch that last drew them has run, for the next surface of
  // the same size and format that needs samples (a title that draws a target with and without its pair every frame
  // would otherwise create and free a multisampled image a frame, 160 MB at 1440p with 4 samples).
  struct SpareSamples {
    Image ms;
    VkImageView bits = VK_NULL_HANDLE;  // its integer view, when it had one
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    std::chrono::steady_clock::time_point since{};  // in the pool since
  };
  CardFrames card_frames_;
  static_assert(size_t(kGpuKinds) == kCardKinds);
  struct Batch {
    VkCommandBuffer cb = VK_NULL_HANDLE;
    uint64_t serial = 0;  // batches in the order they were opened, from 1
    uint64_t frame = 0;  // of card_frames_, that submitted it
    std::atomic<uint32_t> marks{0};          // GpuMark time stamps written (recording and submitting threads)
    std::vector<std::pair<uint64_t, uint64_t>> timing_keys;  // ANY360_DRAW_TIMING: each draw's pixel / vertex hash
    std::vector<uint32_t> timing_indices;                     // and its index count
    std::vector<std::pair<uint64_t, uint64_t>> shader_pairs;  // the vertex / pixel shaders it draws with (stall report)
    std::array<uint16_t, 512> shader_pair_slots{};  // shader_pairs by hash (open addressing): index + 1, 0 empty
    uint32_t memexport_dispatches = 0;                        // compute dispatches for memexport it records
    std::vector<std::string> checkpoints;  // its draws and other work (GpuMark) marked for the GPU, described (ANY360_GPU_CHECKPOINTS)
    std::array<uint8_t, kGpuMarks> mark_kinds{};
    std::array<uint16_t, kGpuMarks> mark_tags{};  // with resolve timing: the resolve path each mark is of, 0 none
    VkCommandBuffer upload_cb = VK_NULL_HANDLE;  // guest memory the batch's shaders read, copied into video memory first
    // With recording threads, the batch is several primary command buffers run in order: pieces this thread records
    // (cb the first), and a render pass's buffer each, recorded at the flush around its chunks.
    std::vector<VkCommandBuffer> pieces;
    uint32_t pieces_used = 0;
    VkFence fence = VK_NULL_HANDLE;
    Buffer constants, indices;
    VkDescriptorSet constants_set = VK_NULL_HANDLE;
    VkDescriptorPool draw_pool = VK_NULL_HANDLE, depth_pool = VK_NULL_HANDLE;
    std::vector<Buffer> staging;
    std::vector<Image> retired;
    std::vector<SpareSamples> spare_samples;  // dropped samples, pooled once it has run
    std::vector<VkImageView> retired_views;  // of textures dropped from the cache
    // Occlusion queries ended in it: their counts written into guest memory once it has run.
    struct Query {
      uint32_t address;
      std::vector<uint32_t> parts;  // host queries (a draw each), maybe of earlier batches
      std::chrono::steady_clock::time_point ended{};
    };
    std::vector<Query> queries;
    // Those ended after its submission, with nothing recorded since (guarded by done_mutex_): written once it has run
    // too, not at its release, when the GPU has not counted them yet.
    std::vector<Query> late_queries;
    std::chrono::steady_clock::time_point signalled{};  // when the completion thread saw its fence
    std::vector<PendingWriteBack> write_backs;
    std::vector<LoggedExport> memexport_logs;  // its logged exports, in order
    std::vector<MemExport> memexport_ranges;   // the streams they may write
    Buffer memexport_log_readback;             // its log region, read back at its end
    uint32_t memexport_log_used = 0;           // dwords of its log region filled the last time it ran, cleared next time
    bool memexport_landed = false;             // its logged stores are in guest memory (memexport_land_mutex_)
    std::vector<std::function<void()>> actions;
    bool done = true;  // run, and what follows it done (guarded by done_mutex_)
    // Its draws read no guest memory once submitted (what they fetch was copied on the CPU at the flush): what follows
    // it (fences) needs not wait for the GPU to run it (resolves written back land later, as the CPU rarely reads them).
    bool captured = false;
    bool held = false;    // holds signals of WhenCopied: not released before it has run (guarded by done_mutex_)
    int64_t held_since = 0;  // steady clock ns of the first of them
    bool submitted = false, released = false;  // on the queue; what follows it done then (guarded by done_mutex_)
    Buffer guest_staging;  // the guest memory its draws fetch, copied at the flush
    bool uploaded = false;  // its upload command buffer ran too (time stamped)
  };
  // A time stamp in `cb` (a batch's, run in submission order) where work of `kind` starts.
  void GpuMark(Batch& b, VkCommandBuffer cb, GpuKind kind);
  static constexpr uint32_t kBatches = 8;
  // Occlusion queries: a host query around each draw of an open guest query (so none spans command buffers or render
  // passes), a range of the pool by batch, reset when the batch begins; the guest query's count is their sum.
  static constexpr uint32_t kQueriesPerBatch = 1024;
  static constexpr uint32_t kMaxViews = 2;  // query indices a draw takes at most (2x drawn as views)
  VkQueryPool query_pool_ = VK_NULL_HANDLE;
  uint32_t queries_used_ = 0;  // of the open batch's range
  bool query_open_ = false;
  std::vector<uint32_t> query_parts_;
  // The host query the open guest query's draws share while they go into the same command buffer and render pass
  // (UINT32_MAX: the next one starts a new host query).
  uint32_t query_chain_ = UINT32_MAX;
  // Its counts into guest memory, and its timing kept (`submitted` and `signalled`: its batch's, or the time of the
  // write when its draws had all run already).
  void WriteQuery(const Batch::Query& query, std::chrono::steady_clock::time_point submitted,
                  std::chrono::steady_clock::time_point signalled);
  std::function<void()> progress_listener_;
  std::mutex query_latency_mutex_;
  std::vector<QueryTiming> query_latency_us_;
  uint64_t query_latency_dropped_ = 0;
  int32_t last_submitted_ = -1;  // the batch submitted last (its actions take what follows it)
  std::array<Batch, kBatches> batches_;
  uint32_t current_ = 0;  // the batch being recorded (not in flight)
  Batch& batch() { return batches_[current_]; }
  // Notes a draw's vertex / pixel shader pair in the batch's list (once each, the first 256).
  void NoteShaderPair(Batch& b, uint64_t vs, uint64_t ps);
  void FinishBatch(Batch& b);  // on the completion thread
  void FinishMemExportLogs(Batch& b);
  void FinishWriteBacks(Batch& b);
  // The batches submitted after every batch before them was done or released, and captured, released: what follows
  // them is queued to run (QueueActions), in order (under done_mutex_).
  // `b` holds one more signal of WhenCopied (done_mutex_ held).
  void HoldBatch(Batch& b);
  void TakeReleased();
  // What follows batches (WhenDone: guest writes such as fences, interrupts) runs in the order it became due, though
  // the completion, submission and recording threads each make some due: queued under done_mutex_ as they are taken,
  // run by one thread at a time, outside the lock. Run anywhere at once, an older fence value could land after a newer
  // one, and a title waiting for the newer one waited for ever.
  void QueueActions(std::vector<std::function<void()>>& actions);  // under done_mutex_; leaves ctions empty
  // Runs what is queued, unless another thread is running it: then returns (wait false; that thread runs it next) or
  // waits until what was queued before the call has run (wait true).
  void RunActions(bool wait);
  std::deque<std::function<void()>> ready_actions_;  // under done_mutex_
  uint64_t actions_queued_ = 0, actions_run_ = 0;    // under done_mutex_
  bool running_actions_ = false;                     // under done_mutex_
  bool actions_waiting_ = false;                     // under done_mutex_
  std::condition_variable actions_cv_;
  bool fences_when_captured_ = true;
  std::chrono::milliseconds completion_delay_{0};
  bool late_resolve_reads_ = false;
  // CpuWrote's ranges, applied on the renderer's thread before resolves are written back or read (ApplyCpuWrites).
  std::mutex cpu_writes_mutex_;
  std::vector<std::pair<uint32_t, uint32_t>> cpu_writes_;
  std::atomic<bool> any_cpu_writes_{false};
  void ApplyCpuWrites();
  bool audit_writes_ = false;
  std::function<void(const std::string&)> stall_log_;
  // Where the completion and submitter threads are (WaitBatch's stall report): phase codes and the batch.
  std::atomic<uint32_t> complete_phase_{0}, complete_batch_{0}, submit_phase_{0}, submit_batch_{0};
  // The step of FinishBatch (phase 4), when the phase or step began, and the batches finished.
  std::atomic<uint32_t> finish_step_{0};
  std::atomic<int64_t> complete_since_{0};
  std::atomic<uint64_t> batches_finished_{0};
  // The item of the step now running (retired images, views) and their number, and the destroy or free call the
  // completion thread is in.
  std::atomic<uint32_t> finish_item_{0}, finish_items_{0};
  DestroyProbe destroys_;
  void CompleteAt(uint32_t phase, uint32_t step = 0, size_t items = 0);
  // guest_watch_, timed: its total, and when the call or Flush's loop of calls running now began (0: none). It takes
  // the runtime's lock.
  void WatchGuest(uint32_t begin, uint32_t end);
  std::atomic<int64_t> watching_since_{0}, watched_ns_{0};
  std::mutex audit_mutex_;
  struct AuditedWrite {
    const char* what;
    uint32_t begin, end;
  };
  std::vector<AuditedWrite> audit_pending_;  // checked on the renderer's thread at each swap (CheckAuditedWrites)
  std::vector<std::string> audit_log_;
  uint32_t audit_logged_ = 0;
  void CheckAuditedWrites();

 public:
  // Audited writes that landed on a compressed texture, and among them on one used this frame or the last.
  std::atomic<uint64_t> audit_hits_{0}, audit_hits_in_use_{0};

 private:
  int32_t submitted_unlisted_ = -1;  // the batch handed to the submission thread before Flush listed it in flight
  void WaitBatch(uint32_t index, sys::WaitCause cause = sys::WaitCause::kReadBack);
  void Complete();  // the completion thread
  std::mutex done_mutex_;
  mutable std::mutex checkpoints_mutex_;  // the batches' checkpoint lists (draws on the renderer thread, marks on the submitter)
  // Dropped samples of finished batches (FinishBatch, the completion thread), taken by CreateSamples; freed after 2 s
  // unused (FreeSpareSamples at each frame's end) or all at the end.
  std::mutex sample_pool_mutex_;
  std::vector<SpareSamples> sample_pool_;
  void FreeSpareSamples(bool all);
  std::condition_variable done_cv_, work_cv_;
  std::deque<uint32_t> in_flight_;
  bool stopping_ = false;
  std::thread completer_;
  std::set<uint32_t> front_on_gpu_;  // front buffers presented from their resolve image (not read back)
  // Reads `image` (RGBA8, BGRA8 or a 10-bit A2B10G10R10 / A2R10G10B10 one) over a rectangle as RGBA8 pixels.
  bool ReadImageRGBA8(Image& image, VkImageLayout& layout, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                      std::vector<uint32_t>& pixels);
  // A depth resolve kept on the GPU: the depth of one sample a pixel into an R32F image (DepthPass, depth_shader.cpp).
  // At a resolution scale, the host pixel of each guest pixel (or sample) read is the one the console's pixel centre
  // falls in: with D3D's pixel centres (`d3d_centres`), the geometry moved half a guest pixel leaves the first host
  // pixel of a primitive's first column and row outside it, so the one `scale / 2` down and right is read (as the
  // colour resolves' half-pixel fill takes it).
  bool ResolveDepthOnGpu(Surface& surface, int32_t x0, int32_t y0, uint32_t width, uint32_t height, uint32_t sample_x,
                         uint32_t sample_y, uint32_t sample, uint32_t dest_base, uint32_t dest_pitch, uint32_t dest_endian,
                         bool d3d_centres, int32_t dest_dx = 0, int32_t dest_dy = 0);
  // Moves `dest_base` to an earlier resolve kept on the GPU (the same format, pitch, scale, endianness and kind) that
  // holds it at a whole tile, the tile's place in that image into `dest_dx` / `dest_dy`; else leaves them as they are.
  // `dest_rows`: the destination's rows (RB_COPY_DEST_PITCH), for SeedJoinedRows (0: no seed).
  void JoinContainingResolve(uint32_t& dest_base, VkFormat format, uint32_t dest_pitch, uint32_t scale, uint32_t dest_endian,
                             bool depth, uint32_t width, int32_t& dest_dx, int32_t& dest_dy, uint32_t dest_rows = 0);
  // A resolve joined at row `dest_dy` of the image at `dest_base` (JoinContainingResolve) from `own_base`, its own
  // destination of `rows` rows: those rows of the image first take what memory holds there, the newest other resolve
  // kept on the GPU over them (4-byte texels, the same pitch and scale), copied as its words are, when one was set
  // there since the rows last took one. The resolve may write a few rectangles only.
  void SeedJoinedRows(uint32_t own_base, uint32_t dest_base, uint32_t dest_pitch, int32_t dest_dy, uint32_t rows);
  bool DepthPass();
  // EDRAM a depth surface wrote last, under a colour surface of the same pitch whose host texels are the EDRAM word
  // (k_8_8_8_8, k_2_10_10_10): the depth words (depth << 8 | stencil, as the console lays them out) copied into it.
  // Titles clear a colour buffer by drawing depth over its EDRAM (Mirror's Edge's light buffer): without it the
  // colour surface kept the frame before, and the lighting added it to characters (seen through, half transparent).
  bool SyncDepthIntoColour(Surface& s, int32_t need_bottom, int32_t skip_top, int32_t skip_bottom);
  // The reverse: EDRAM a colour surface whose host texels are the EDRAM word wrote last, under a depth surface of the
  // same pitch: its words read as depth << 8 | stencil and stored into the depth surface. Titles restore a depth buffer
  // by drawing its packed words as colour over its EDRAM (Grand Theft Auto IV, after its G-buffer drawn in predicated
  // tiles): without it the depth surface kept the last tile's depth, and the light volumes tested against it.
  bool SyncColourIntoDepth(Surface& s, int32_t need_bottom, int32_t skip_top, int32_t skip_bottom);
  bool CopyColourWords(Surface& colour, Surface& depth, uint32_t colour_row, uint32_t depth_row, uint32_t rows);
  // CopyColourWords' one draw (SetColourWordsPasses): the colour surface's host rows from `colour_top` read and written
  // as depth and stencil into the depth surface's rows from `depth_top` (or its layers' rows of the same pixels,
  // `layers`), `width` x `height` host texels. False, with nothing recorded, when the pipeline or a descriptor set is
  // not there.
  struct ColourWordsDraw {
    VkPipeline rows = VK_NULL_HANDLE, layers = VK_NULL_HANDLE;  // layers: null when not asked for or not made
    VkDescriptorSet set = VK_NULL_HANDLE;                        // the colour image, sampled
  };
  bool PrepareColourWordsDraw(Surface& colour, Surface& depth, bool layers, ColourWordsDraw& out);
  void RecordColourWordsDraw(VkCommandBuffer cb, const ColourWordsDraw& draw, Surface& colour, Surface& depth, int32_t colour_top,
                             int32_t depth_top, uint32_t width, uint32_t height, bool layers);
  bool colour_words_fused_ = true, colour_words_layers_ = true;
  VkPipelineLayout colour_words_pipeline_layout_ = VK_NULL_HANDLE;
  std::map<uint32_t, VkPipeline> colour_words_pipelines_;  // by depth format << 1 | layers
  // EDRAM a 32-bit colour surface of another format wrote last, under a 32-bit colour surface of the same pitch: its
  // EDRAM words, as the other format reads them. The console's EDRAM holds the words, whatever format drew them: Far
  // Cry 3 draws its scene as k_2_10_10_10_FLOAT and resolves the same tiles as k_2_10_10_10, whose surface kept what
  // was drawn as k_2_10_10_10 before (a white frame crossed by black dashes where clears of another pitch fell).
  bool SyncFormatsIntoColour(Surface& s, int32_t need_bottom, int32_t skip_top, int32_t skip_bottom);
  // The words of `from`'s tile rows into `to`'s: copied as they are between host formats that hold the EDRAM word
  // (all but k_2_10_10_10_FLOAT's), converted to or from the 7e3 halves of k_2_10_10_10_FLOAT's on the GPU.
  bool CopyFormatWords(Surface& from, Surface& to, uint32_t from_row, uint32_t to_row, uint32_t rows);
  void TrimResolvesBelow(uint32_t dest_base);
  // Queues the write-back of every resolve kept on the GPU, not yet in guest memory, whose memory meets
  // [begin, end): a resolve on the CPU about to write there is newer and must land after it.
  void WriteBackResolvesUnder(uint32_t begin, uint32_t end);
  // The end of the guest memory a resolve's rows [0, bottom) reach at its destination format.
  uint32_t ResolveDestEnd(uint32_t dest_base, uint32_t dest_pitch, uint32_t bottom, bool is_depth,
                          uint32_t dest_format) const;
  bool CopyDepthWords(Surface& depth, Surface& colour, uint32_t depth_row, uint32_t colour_row, uint32_t rows);
  bool EnsureDepthWordBuffer(VkDeviceSize total);  // the depth word buffer at least `total` bytes (may flush)
  // A k_8_8_8_8 texture over a depth resolve kept on the GPU (TextureCache::SetDepthWords): whether the resolve's
  // words can be made for it (the pass and buffer ready), then recorded into its image as a write-back leaves them.
  bool PrepareDepthWords(const TextureCache::GpuSource& source, uint32_t width, uint32_t height);
  void RecordDepthWords(VkCommandBuffer cb, const TextureCache::GpuSource& source, VkImage image, uint32_t width,
                        uint32_t height);
  bool DepthWordPass();
  VkDescriptorSetLayout depth_word_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout depth_word_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline depth_word_pipeline_ = VK_NULL_HANDLE;
  VkDescriptorPool depth_word_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet depth_word_set_ = VK_NULL_HANDLE;
  Buffer depth_word_buffer_;  // the depth and stencil copies and the words, grown as needed
  // CopyViews within a batch: the rows through a buffer, reordered by a compute pass (view_rows_shader.cpp).
  // Its pipeline, and its buffer grown to need bytes (a flush and a wait when it grows: outside any command buffer
  // a caller holds).
  bool ViewRowsPass(VkDeviceSize need);
  uint32_t ViewTexelBytes(const Surface& surface) const;  // a texel's bytes in that buffer (depth: its depth aspect)
  VkDescriptorSetLayout view_rows_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout view_rows_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline view_rows_pipeline_ = VK_NULL_HANDLE;
  VkDescriptorPool view_rows_pool_ = VK_NULL_HANDLE;
  VkDescriptorSet view_rows_set_ = VK_NULL_HANDLE;
  Buffer view_rows_buffer_;  // both orders of the rows copied, grown as needed
  VkDescriptorSetLayout depth_layout_ = VK_NULL_HANDLE;
  // Depth and stencil copied between layers by a draw (stencil export) instead of vkCmdCopyImage, and colour words
  // written into depth by a draw instead of vkCmdCopyBufferToImage; ANY360_DEPTH_COPY_IMAGE=1: always the copies (A/B).
  bool depth_copy_draw_ = true;
  // A depth surface's rows and layers copied into each other by a draw (DepthStencilViewsCopy), loads of only the
  // stale rows; ANY360_VIEWS_LOAD_COPY=1: the copies through the buffer, loads of all the rows (A/B).
  bool views_load_draw_ = true;
  // Every half-float pattern through the draws ViewsCopyDraw makes, both ways, read back and compared: run once by
  // Initialize. ANY360_HALF_COPY_DRAW=1 or 0: the draw, or the buffer, whatever it finds (A/B).
  void ProbeHalfCopy();
  HalfCopy half_copy_;
  // A colour clear's rectangles over another surface's EDRAM drawn, one scissored draw each (ClearRects), instead of
  // vkCmdClearAttachments; ANY360_CLEAR_ATTACHMENTS=1: the clear command (A/B).
  bool clear_draw_ = true;
  VkPipelineLayout clear_pipeline_layout_ = VK_NULL_HANDLE;
  std::map<VkFormat, VkPipeline> clear_pipelines_;
  VkPipeline ClearPipeline(VkFormat format);
  // `rects` of `d`, in the rendering open on `cb`, set to `value` (its colour, or depth in value[0] and `stencil`) by a
  // draw each: the depth is the viewport's, its range [value[0], value[0]]. False when there is no pipeline for its format.
  bool ClearRects(VkCommandBuffer cb, const Surface& d, const float value[4], uint32_t stencil,
                  const std::vector<VkClearRect>& rects);
  VkDescriptorSetLayout depth_copy_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout depth_copy_pipeline_layout_ = VK_NULL_HANDLE;
  std::map<VkFormat, VkPipeline> depth_copy_pipelines_;
  bool DepthCopyLayouts();  // depth_copy_layout_ and depth_copy_pipeline_layout_, made once
  VkPipeline DepthStencilCopyPipeline(VkFormat format);
  VkPipelineLayout depth_words_pipeline_layout_ = VK_NULL_HANDLE;
  std::map<VkFormat, VkPipeline> depth_words_pipelines_;
  VkPipeline DepthWordsPipeline(VkFormat format);
  VkPipeline DepthReplacePipeline(VkFormat format, VkPipelineLayout layout, const std::vector<uint32_t>& fragment,
                                  uint32_t view_mask, bool stencil_reference = false, bool stencil_bit = false);
  // The depth word pass's depth and stencil (stencil bytes from word `stencil_word`) into the rows from `top`, a draw.
  void DepthWordsDraw(VkCommandBuffer cb, Surface& depth, VkPipeline pipeline, int32_t top, uint32_t width, uint32_t height,
                      uint32_t stencil_word, bool unorm);
  bool DepthStencilCopy(VkCommandBuffer cb, Surface& s, Surface& from, int32_t dest_row, int32_t source_row, uint32_t width,
                        uint32_t rows);
  // A 2x surface's pixel rows [top, bottom) copied by a draw between its rows and its layers (into the layers or
  // back): depth and stencil where the device exports stencil, unsigned normalized colour; false otherwise.
  bool ViewsCopyDraw(VkCommandBuffer cb, Surface& s, int32_t left, int32_t top, int32_t right, int32_t bottom, bool into_views);
  std::map<uint32_t, VkPipeline> views_copy_pipelines_;  // by format << 3 | back << 2 | view mask
  // Depth and stencil rows [source_top, source_top + height) of single-sample `from` into rows from `top` of `s`, a draw
  // (stencil export); false where the device or the images take no draw.
  bool RowsCopyDraw(VkCommandBuffer cb, Surface& s, Surface& from, int32_t top, int32_t source_top, uint32_t width,
                    uint32_t height);
  std::map<VkFormat, VkPipeline> rows_copy_pipelines_;
  bool rows_copy_draw_ = true;
  size_t clear_draw_min_rects_ = 8;
  VkPipelineLayout depth_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline depth_pipeline_ = VK_NULL_HANDLE;
  // The depth resolve also storing into a texture's image (TextureCache::FusedDepthTarget): binding 2, 48 bytes of
  // push constants.
  VkDescriptorSetLayout depth_fused_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout depth_fused_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline depth_fused_pipeline_ = VK_NULL_HANDLE;
  // The depth copy that also stores the stencil (depth_shader.cpp's stencil variants, plain and fused), one layout
  // for both (bindings 0-4, an 80-byte push): none without r8ui storage images (the stencil is then 0, as before).
  VkDescriptorSetLayout depth_stencil_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout depth_stencil_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline depth_stencil_pipeline_ = VK_NULL_HANDLE, depth_stencil_fused_pipeline_ = VK_NULL_HANDLE;

 public:
  // A run of columns a copy between a depth surface and a colour alias moves (renderer.cpp's SwappedHalves).
  struct HalfRun {
    uint32_t from, to, width;
  };

 private:
  // CopyDepthWords' and CopyColourWords' column runs and copy regions, kept between calls.
  std::vector<HalfRun> half_runs_;
  std::vector<VkBufferImageCopy> half_regions_;
  std::vector<TextureCache::FusedTarget> fused_targets_;  // the depth resolve's (kept: no allocation a resolve)
  // Tessellation's helper stages (tess_shader.cpp), made on first use: the vertex shaders (indices, adaptive edge
  // factors) and the control shaders by domain (quads), patch indexing and adaptive factors.
  VkShaderModule TessellationModule(bool control, bool quads, bool patch_indexed, bool adaptive);
  VkShaderModule tess_vertex_modules_[2] = {};
  VkShaderModule tess_control_modules_[8] = {};
  // A resolve's exponent bias on the GPU: an RGBA16F resolve image's texels over a rectangle times 2^bias, in place
  // (scale_shader.cpp; its sets from the batch's depth pool).
  bool ScalePass();
  bool ScaleOnGpu(VkCommandBuffer cb, Image& image, VkImageLayout& layout, int32_t x, int32_t y, uint32_t width,
                  uint32_t height, int32_t bias);
  VkDescriptorSetLayout scale_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout scale_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline scale_pipeline_ = VK_NULL_HANDLE;
  // k_16_16_16_16 targets resolved to k_16_16_16_16 textures on the GPU (fixed16_shader.cpp): the depth copy's set
  // layout (a sampled image, a storage image), when the device stores R16G16B16A16_UNORM in storage images.
  // The modes: a half-float target into a half-float image with the bias, in one pass; a k_16_16_16_16 target into a
  // k_16_16_16_16_FLOAT image (half floats) or a k_8_8_8_8 one (8-bit unorm, red and blue swapped or not), converted
  // as the reference's resolve converts it; a k_8_8_8_8 target into a k_1_5_5_5 image (an R16_UINT image holding
  // A1R5G5B5 words, red and blue swapped or not), converted as the CPU path converts it; a half-float target into a
  // k_8_8_8_8 or a k_2_10_10_10 image, red and blue swapped or not, as the CPU path converts it.
  enum Fixed16Mode : uint32_t {
    kFixed16ToUnorm16,
    kHalfToHalf,
    kFixed16ToHalf,
    kFixed16ToUnorm8,
    kFixed16ToUnorm8Swapped,
    kRgba8To1555,
    kRgba8To1555Swapped,
    kHalfToUnorm8,
    kHalfToUnorm8Swapped,
    kHalfToUnorm10,
    kHalfToUnorm10Swapped,
    kFixed16Modes
  };
  bool Fixed16Pass(Fixed16Mode mode);
  // The compute pass averaging a 2x surface's two layers into a resolve image (the depth copy's set and pipeline
  // layouts): half-float, or any format ViewsResolveFormat takes (`any_format`).
  bool ViewsResolvePass(bool any_format);
  // Whether a colour resolve image of `format` can be written by that pass: half-float, or a float or normalized
  // colour format that takes storage writes, stored without a format in the shader.
  bool ViewsResolveFormat(VkFormat format);
  VkPipeline views_resolve_pipeline_ = VK_NULL_HANDLE;
  VkPipeline views_resolve_any_pipeline_ = VK_NULL_HANDLE;  // its destination of any storage format
  std::map<VkFormat, bool> views_resolve_formats_;  // ViewsResolveFormat's answers
  bool fixed16_storage_ = false;
  bool storage_1555_ = false;  // R16_UINT resolve images written by a compute pass (k_1_5_5_5 on the GPU)
  bool storage_10_ = false;  // A2B10G10R10 resolve images written by a compute pass (half floats to k_2_10_10_10)
  VkPipelineLayout fixed16_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline fixed16_pipelines_[kFixed16Modes] = {};
  std::vector<VkImageBlit> one_sample_regions_;  // a one-sample resolve's rows, kept between resolves
  static constexpr uint32_t kDepthSets = 64;
  uint32_t depth_sets_ = 0;
  std::map<uint32_t, Resolved> resolved_;
  // The views textures sample resolve images through, by image: (format << 32 | components, view).
  std::unordered_map<VkImage, std::vector<std::pair<uint64_t, VkImageView>>> source_views_;
  std::map<uint32_t, uint32_t> resolve_formats_;  // destination base: format of the last resolve there
 public:
  // For diagnostics: resolves by path taken (GPU or CPU, source and destination formats, what kept it off the GPU).
  std::map<std::string, uint32_t>& resolve_paths() { return resolve_paths_; }
  // With the diagnostics on: the renderer thread's time in each path's resolves (nanoseconds; cleared with them).
  std::map<std::string, uint64_t>& resolve_path_ns() { return resolve_path_ns_; }
  // With the diagnostics on: each submission of an open batch by the code address that asked for it (Flush's
  // return address, for llvm-symbolizer), and the renderer thread's time in Flush from there (nanoseconds).
  struct FlushSite {
    uint64_t count = 0, ns = 0;
  };
  std::map<uintptr_t, FlushSite>& flush_sites() { return flush_sites_; }
  // The same for WaitIdle: its callers and the time waited there.
  std::map<uintptr_t, FlushSite>& idle_wait_sites() { return idle_wait_sites_; }
  // With the diagnostics on: each wait of a texture read for a resolve's write-back into guest memory (the resolve's
  // base, the read's first byte), how many flushed the open batch, and the renderer thread's time in them.
  struct ReadWait {
    uint64_t count = 0, flushes = 0, ns = 0;
  };
  std::map<std::pair<uint32_t, uint32_t>, ReadWait>& read_waits() { return read_waits_; }

  // Resolve timing: the GPU time of each resolve path (ns, from its first mark to the next mark of other work), with
  // or without diagnostics.
  void SetResolveTiming(bool on) { resolve_timing_ = on; }
  std::map<std::string, uint64_t> ResolvePathGpuNs() const;

 private:
  std::map<std::string, uint32_t> resolve_paths_;
  std::map<std::string, uint64_t> resolve_path_ns_;
  std::map<uintptr_t, FlushSite> flush_sites_, idle_wait_sites_;
  std::map<std::pair<uint32_t, uint32_t>, ReadWait> read_waits_;
  bool cpu_resolves_ = false;
  bool resolve_timing_ = false;
  uint16_t gpu_tag_ = 0;  // the resolve path being recorded (an index into gpu_tag_names_), 0 none
  uint16_t gpu_tag_path_ = 0;  // its path without a part (GpuPart)
  uint16_t GpuTag(const std::string& name);
  // With resolve timing: a mark that times what follows as `part` of the resolve path being recorded.
  // `mark`: a mark of `kind` without resolve timing too.
  void GpuPart(VkCommandBuffer cb, GpuKind kind, const char* part, bool mark = false);
  std::vector<std::string> gpu_tag_names_{std::string()};
  std::vector<uint64_t> gpu_tag_ns_;
  mutable std::mutex gpu_tag_mutex_;
  uint64_t resolve_generation_ = 0;
  // Readback buffers of resolve write-backs (a score a frame): back from the completion thread, kept for the next.
  bool AcquireReadback(VkDeviceSize size, Buffer& out);
  void ReleaseReadback(Buffer& buffer);
  std::mutex readback_mutex_;
  std::vector<Buffer> free_readbacks_;
  VkDeviceSize free_readback_bytes_ = 0;
  // Two converted destination rows of a resolve on the CPU (CpuResolveToGuest), kept between resolves.
  std::vector<uint8_t> resolve_scratch_;
  static constexpr uint64_t kReadBackMaxBytes = 256 * 1024;
  bool small_copies_written_ = false;
  bool count_waits_ = false;
  uint64_t batch_serial_ = 0;                // the last batch opened
  uint64_t copy_serial_ = 0;                 // the last batch with a small write-back, or a signal held behind one
  std::atomic<uint64_t> landed_serial_{0};   // the last batch that has run, what follows it done
  // The small resolves on the GPU no signal has been told of yet (SignalGiven), and the addresses in the log.
  struct SmallCopy {
    uint32_t base, width, height, format;
    bool depth, written;
    uint64_t serial;
  };
  std::vector<SmallCopy> small_copies_;
  std::vector<uint32_t> small_copies_noted_;
  static constexpr size_t kSmallCopiesNoted = 64;
  // `format`: the resolve image's format, the destination's bytes as a texture reads them (B8G8R8A8 for an 8-bit
  // resolve with the red/blue swap: the blit places each component, the texture copies the bytes as they are).
  // `swap_red_blue`: a k_16_16_16_16 target converted to R8G8B8A8 writes red and blue swapped, the same bytes.
  // `one_sample`: of a 2x surface, that sample of each pixel (0 the upper, 1 the lower) copied alone; -1 the samples
  // averaged.
  bool ResolveOnGpu(Surface& surface, int32_t x0, int32_t y0, uint32_t width, uint32_t height, uint32_t sample_x,
                    uint32_t sample_y, uint32_t dest_base, uint32_t dest_pitch, uint32_t dest_endian, VkFormat format,
                    int32_t dest_dx = 0, int32_t dest_dy = 0, bool fill_half_pixel = false, int32_t bias = 0,
                    bool swap_red_blue = false, int32_t one_sample = -1);
  std::set<uint32_t> front_buffers_;  // bases swapped as front buffers: resolves there are always read back
  void ReadsGuestMemory(uint32_t address, uint32_t bytes);
  VkQueryPool timestamps_ = VK_NULL_HANDLE;  // four a batch: start, end, its upload's start, end
  VkQueryPool gpu_marks_ = VK_NULL_HANDLE;   // kGpuMarks a batch (GpuMark)
  static constexpr uint32_t kDrawTimings = 16384;  // a batch's draws timed (ANY360_DRAW_TIMING)
  VkQueryPool draw_timing_ = VK_NULL_HANDLE;
  mutable std::mutex shader_times_mutex_;
  std::map<uint64_t, ShaderTime> shader_times_;
  std::array<std::chrono::steady_clock::time_point, 8> submitted_at_{};
  uint32_t constant_head_ = 0, index_head_ = 0;  // ring allocation of the batch's constants and indices
  // The size every batch's rings are given when it is next free: small at first, doubled whenever a draw finds no room
  // (a flush the frame did not ask for), up to the ceilings.
  static constexpr VkDeviceSize kConstantRingFirst = 2u << 20, kConstantRingMost = 32u << 20;
  static constexpr VkDeviceSize kIndexRingFirst = 1u << 20, kIndexRingMost = 16u << 20;
  VkDeviceSize constants_capacity_ = kConstantRingFirst, indices_capacity_ = kIndexRingFirst;
  void GrowRing(VkDeviceSize& capacity, VkDeviceSize need, VkDeviceSize most);
  bool SizeBatchRings(Batch& b);  // the batch's rings brought to the current capacities (the batch free)
  // The last block of each constant buffer written in the open batch: a draw whose block is the same reuses it
  // (most draws change only some constants; the batch's buffer is write-combined, slow to write and to read back).
  struct LastConstants {
    std::vector<uint8_t> bytes;
    uint32_t offset = 0;
    bool valid = false;
  };
  std::array<LastConstants, 8> last_constants_;  // by constant buffer (fewer than 8)
  // The last draw's system constants and what they were built from (SystemInputs).
  struct SystemMemo;
  std::unique_ptr<SystemMemo> system_memo_;
  uint32_t last_fetch_slots_ = 0;  // the fetch constants the last fetch block holds (the others: whatever was there)
  std::vector<uint8_t> float_scratch_;  // a stage's float constants packed, before they are compared
  static constexpr uint32_t kDrawSets = 8192, kDrawDescriptors = 32768;  // texture sets and descriptors a batch holds
  uint32_t draw_sets_ = 0, draw_images_ = 0, draw_samplers_ = 0;
  // Texture sets of the open batch by their contents (layout, views, samplers): draws with the same textures share
  // one, written once.
  FlatKeyMap batch_sets_;
  // Reused by each draw (thousands a frame): each stage's views and samplers, a texture set's key and writes.
  struct StageTextures {
    std::vector<VkImageView> views;
    std::vector<VkSampler> samplers;
  } stage_textures_[2];
  std::vector<uint64_t> set_key_;
  std::vector<VkDescriptorImageInfo> set_infos_;
  std::vector<VkWriteDescriptorSet> set_writes_;
  // Dynamic state last recorded into the open batch, so a draw records only what changed.
  struct RecordedState {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkViewport viewport{};
    VkRect2D scissor{};
    float depth_bias[2] = {};
    float blend[4] = {};
    uint32_t stencil[2] = {~0u, ~0u};
    VkPipelineLayout layout = VK_NULL_HANDLE;  // the descriptor sets bound with it, and the constants' offsets
    VkDescriptorSet sets[4] = {};
    uint32_t offsets[8] = {};
    bool valid = false;
    uint32_t query = UINT32_MAX;  // the host occlusion query left open after the last draw (EndQuery closes it)
  } recorded_;
  // The last shader and pipeline looked up (consecutive draws mostly use the same: no map search then).
  const void* last_shader_source_[2] = {};
  uint64_t last_shader_hash_[2] = {};
  // Most draws keep the previous draw's shaders, targets and pipeline state (only constants and fetch constants
  // change): what those registers gave last, reused while they hold the same values.
  struct ShaderMemo {
    uint64_t key[4] = {};  // vertex and pixel shader hashes, SQ_PROGRAM_CNTL << 32 | SQ_CONTEXT_MISC, flags
    bool valid = false;
    TranslatedShader *vs = nullptr, *ps = nullptr;
    VkShaderModule vs_module = VK_NULL_HANDLE, ps_module = VK_NULL_HANDLE;
    uint32_t fetch_slots = 0;  // the 6-dword fetch constants the two shaders read (vertex and texture fetches)
  } shader_memo_;
  struct LayoutMemo {
    uint32_t counts[4] = {};
    VkPipelineLayout layout = VK_NULL_HANDLE;
  } layout_memo_;
  struct TargetMemo {
    static constexpr uint32_t kWords = 40;
    uint32_t key[kWords] = {};
    bool valid = false;
    void* colors[4] = {};
    void* depth = nullptr;
    uint32_t width = 0, height = 0, depth_control = 0;
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    uint32_t textures_whole = 0;  // PipelineKey::ps_textures_whole, from the scissor above
    VkPipeline pipeline = VK_NULL_HANDLE;
  } target_memo_;
  struct TranslatedShader* last_shader_[2] = {};
  std::vector<uint16_t> index_scratch_;
  // A draw as prepared here, recorded by RecordJob: what it binds, its dynamic state, its indices (converted into the
  // batch's ring at `index_dst`, reserved here).
  // A draw as the recording threads take it (RecordTask::jobs); its texture handles, when the recording thread makes
  // its texture sets, go beside it in RecordTask::bindings (only those it has), at `bindings`.
  struct DrawJobCore {
    VkPipeline pipeline;
    VkPipelineLayout layout;
    VkDescriptorSet sets[4];
    uint32_t offsets[8];
    VkViewport viewport;
    VkRect2D scissor;
    float depth_bias[2];
    float blend[4];
    uint32_t stencil[2];
    enum class Indices : uint8_t { kNone, kRectangles, kQuads, kLineLoop, kDma } indices;
    bool index_32, restart;
    Endian endian;
    DrawSource source;
    VkIndexType index_type;
    VkBuffer index_buffer;
    VkDeviceSize index_offset;
    uint8_t* index_dst;
    const uint8_t* index_src;
    uint32_t index_bytes, primitives, reset_index, host_index_count;
    uint32_t query;  // the host occlusion query around the draw (UINT32_MAX: none)
    uint32_t timing;  // its time stamp in draw_timing_ (ANY360_DRAW_TIMING; UINT32_MAX: none)
    uint64_t checkpoint;  // its GPU marker (ANY360_GPU_CHECKPOINTS; 0: none): batch + 1 above, draw + 1 below
    // The texture sets a recording thread makes (sets[2 + stage] then), by layout: images, then samplers.
    static constexpr uint32_t kMaxBindings = 16;
    VkDescriptorSetLayout texture_layouts[2];
    uint8_t view_count[2], sampler_count[2];
    uint32_t bindings;  // in RecordTask::bindings: stage 0's views then samplers, then stage 1's
  };
  // A draw as Draw prepares it: the core and its texture handles by stage. Made with nothing set (no zeroing): a draw
  // zeroes the core (Clear) and fills in only the bindings it has (view_count/sampler_count by stage).
  struct DrawJob : DrawJobCore {
    DrawJob() {}
    VkImageView views[2][kMaxBindings];  // by stage, view_count of them set
    VkSampler samplers[2][kMaxBindings];  // by stage, sampler_count of them set
    void Clear() { std::memset(static_cast<DrawJobCore*>(this), 0, sizeof(DrawJobCore)); }
  };
  void RecordJob(VkCommandBuffer cb, const DrawJobCore& job, RecordedState& rs, std::vector<uint16_t>& scratch) const;
  // Closes the host occlusion query a command buffer's last draws left open, if any.
  void EndQuery(VkCommandBuffer cb, RecordedState& rs) const;
  // After a lost device: the draw each pipeline stage last passed (ANY360_GPU_CHECKPOINTS), to the stall log.
  void ReportCheckpoints() const;
  // Recording threads: chunks of the open render pass's draws, each into a secondary command buffer; the pass's
  // chunks run in order when it ends (EndRendering waits for them).
  struct RecordTask {
    std::vector<DrawJobCore> jobs;
    std::vector<uint64_t> bindings;  // the jobs' texture handles (DrawJobCore::bindings)
    uint32_t batch = 0;
    uint64_t set_generation = 0;  // of the texture views when it was handed over
    VkFormat formats[4] = {};  // the render pass's attachments
    VkFormat depth = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    uint32_t view_mask = 0;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    std::atomic<bool> done{false};
  };
  struct RecordWorker {
    std::thread thread;
    VkCommandPool pools[8] = {};              // by batch
    std::vector<VkCommandBuffer> buffers[8];  // allocated from each pool
    uint32_t used[8] = {};                    // of them, in use since the pool's reset
    std::vector<uint16_t> scratch;
    // Texture sets by their contents, kept across batches until a task of a newer view generation or
    // kept_texture_sets_ of them: then their pools go to the batch being recorded, reset when its slot is next used, spares for that slot.
    FlatKeyMap sets;
    std::vector<VkDescriptorPool> set_pools;  // of the kept sets
    uint32_t set_pool = 0;                    // the one allocated from
    std::vector<VkDescriptorPool> retired_set_pools[8], spare_set_pools[8];  // by batch
    uint64_t set_generation = 0;
    uint64_t texture_sets = 0, texture_sets_made = 0, texture_set_flushes = 0;  // since its last task, added into stats_
    std::vector<uint64_t> key;
    std::vector<VkDescriptorImageInfo> infos;
    std::vector<VkWriteDescriptorSet> writes;
  };
  void MakeTextureSets(RecordWorker& w, uint32_t batch, DrawJobCore& job, const uint64_t* bindings) const;
  void FlushTextureSets(RecordWorker& w, uint32_t batch) const;
  // Texture views retired: the draws handed over so far go to the recording threads, whose kept sets are dropped
  // before the next ones.
  void NewSetGeneration();
  uint32_t kept_texture_sets_ = 8192;  // texture sets a recording thread keeps
  uint64_t set_generation_ = 0;
  void RecordLoop(uint32_t worker);
  void DispatchChunk();
  uint32_t record_threads_ = 0;
  std::vector<std::unique_ptr<RecordWorker>> workers_;
  std::mutex record_mutex_;
  std::condition_variable record_cv_, record_done_cv_;
  std::deque<RecordTask*> record_queue_;
  bool record_stopping_ = false;
  uint32_t record_idle_ = 0;  // recording threads waiting for a chunk (guarded by record_mutex_)
  std::vector<std::unique_ptr<RecordTask>> segment_tasks_;  // the open render pass's chunks, in order
  std::vector<std::unique_ptr<RecordTask>> spare_tasks_;    // reused
  std::unique_ptr<RecordTask> open_task_;                   // the chunk being filled
  std::vector<VkCommandBuffer> segment_cbs_;
  std::vector<VkCommandBuffer> submit_cbs_;
  // The open batch in order: pieces (cb) and render passes (segment, an index into segments_).
  struct Segment {
    VkRenderingAttachmentInfo color[4];
    VkRenderingAttachmentInfo depth;
    bool has_depth = false;
    VkRect2D area;
    uint32_t view_mask = 0;
    std::vector<std::unique_ptr<RecordTask>> tasks;
  };
  struct Entry {
    VkCommandBuffer cb;
    int32_t segment;  // -1: a piece
  };
  std::vector<Segment> segments_;
  uint32_t segment_count_ = 0;
  std::vector<Entry> order_;
  VkCommandBuffer current_piece_ = VK_NULL_HANDLE;
  bool piece_open_ = false;
  VkCommandBuffer NextPiece(Batch& b);
  // A flushed batch as the submission thread takes it: its order and render passes, the render passes' buffers (from
  // submit_pool_, that thread's), the chunks it has recorded (back to spare_tasks_ when the batch is reused).
  struct Submission {
    std::vector<Entry> order;
    std::vector<Segment> segments;
    uint32_t segment_count = 0;
    bool upload = false;
    std::vector<VkCommandBuffer> pieces;
    uint32_t pieces_used = 0;
    std::vector<VkCommandBuffer> cbs, segment_cbs;
    std::vector<std::unique_ptr<RecordTask>> spent;
  };
  std::array<Submission, 8> submissions_;  // by batch
  void Submit(uint32_t index);             // on the submission thread, or here without one
  void SubmitLoop();
  std::thread submitter_;
  VkCommandPool submit_pool_ = VK_NULL_HANDLE;
  std::mutex submit_mutex_;
  std::condition_variable submit_cv_, submitted_cv_;
  std::deque<uint32_t> to_submit_;
  bool submitting_ = false, submit_stopping_ = false;
  uint32_t submitting_index_ = 0;  // the batch being submitted, while submitting_
  bool segment_secondary_ = false;  // the open pass takes secondary command buffers
  // Memory exports drawn without rasterization while a pass on the recording threads is open, recorded into a piece
  // before that pass (its prologue) when none of the pass's draws reads what they write: the pass stays open.
  struct GuestRange {
    uint32_t begin, end;
  };
  static constexpr uint32_t kSegmentReadRanges = 64;
  std::vector<GuestRange> segment_reads_;  // guest memory the open pass's shaders read (vertex buffers, DMA indices)
  uint32_t segment_read_hit_ = 0;
  size_t segment_entry_ = 0;  // the open pass's entry in order_
  bool segment_tracked_ = false;  // segment_reads_ holds every read of the open pass
  uint32_t export_frames_ = 0;  // frames left to track the passes' reads in since the last memexport dispatch
  VkCommandBuffer prologue_ = VK_NULL_HANDLE;
  void SegmentReads(uint32_t begin, uint32_t end);
  static bool Overlaps(const std::vector<GuestRange>& ranges, uint32_t begin, uint32_t end);
  void ClosePrologue();
  VkFormat segment_formats_[4] = {};
  VkFormat segment_depth_ = VK_FORMAT_UNDEFINED;
  VkSampleCountFlagBits segment_samples_ = VK_SAMPLE_COUNT_1_BIT;
  uint32_t segment_view_mask_ = 0;
  static constexpr uint32_t kChunkDraws = 128;
  // By texture fetch constant (32), view type (3) and signedness: the last view and swizzled signs for its six words,
  // reused while the texture cache says views stay valid (no search by the fetch constant's words then).
  struct TextureMemo {
    uint32_t fetch[6] = {};
    uint64_t version = 0, epoch = 0;
    VkImageView view = VK_NULL_HANDLE;
    uint64_t* used = nullptr;  // the texture's last-use frame, marked at each reuse (TextureCache::last_used)
    uint32_t signs = 0;
    bool scaled = false;  // a resolution-scaled texture (copied from a scaled resolve)
    bool patched = false;  // a patched texture (TextureCache::last_view_patched)
  };
  std::array<TextureMemo, 32 * 3 * 2> texture_memo_;
  uint32_t evict_frames_ = 0;  // frames since textures were last evicted
  // By texture fetch constant: the last sampler for its words and the binding's filters.
  struct SamplerMemo {
    uint32_t key[10] = {};
    uint64_t patches = 0;  // the patches' generation it was chosen under (a patched texture samples its mips)
    VkSampler sampler = VK_NULL_HANDLE;
  };
  std::array<SamplerMemo, 32> sampler_memo_;  // indices converted in ordinary memory, then copied at once
  VkCommandPool batch_pool_ = VK_NULL_HANDLE;
  bool batch_open_ = false, rendering_open_ = false;
  std::array<uint64_t, 7> rendering_key_{};  // the open render pass: 4 colour views, depth view, width, height
  uint32_t constant_alignment_ = 256;
  RendererStats stats_;
  uint64_t small_copy_serial_ = 0;          // the last batch with a small resolve's write into guest memory
  std::atomic<uint64_t> written_serial_{0};  // the last batch whose resolves are in guest memory
  bool small_copy_kept_ = false;            // a small resolve kept on the GPU alone since the last WAIT_UNTIL
  // The last WAIT_UNTIL: the batch of the small resolve on its way then (0: none), one kept on the GPU before it, the kinds
  // of signal seen since.
  uint64_t asked_serial_ = 0;
  bool asked_kept_ = false;
  uint32_t asked_signals_ = 0;
  Frame frame_;
  // The last resolve, to present a front buffer straight from its source surface.
  struct LastResolve {
    Surface* surface = nullptr;
    uint32_t dest_base = 0, endian = 0, x = 0, y = 0, width = 0, height = 0;
    bool plain = false;  // k_8_8_8_8 copied as it is (no exponent bias, no red/blue swap)
  } last_resolve_;
  Surface* frame_surface_ = nullptr;
  Resolved* frame_resolved_ = nullptr;  // the frame's image when it is a resolve kept on the GPU
  uint32_t frame_x_ = 0, frame_y_ = 0;
  std::string last_error_;
  std::map<std::string, uint32_t> failures_;
  // The gamma pass of GPU frames: the shader's set (source surface, output image, LUT), the output image.
  VkDescriptorSetLayout gamma_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout gamma_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline gamma_pipeline_ = VK_NULL_HANDLE;
  VkDescriptorPool gamma_pool_ = VK_NULL_HANDLE;
  // One set, LUT and output image a presented frame, used in turn: the presenter keeps frames in flight, and a frame
  // still running on the GPU must not see its set rewritten (a lost device) or its image overwritten.
  struct GammaFrame {
    VkDescriptorSet set = VK_NULL_HANDLE;
    Buffer lut;
    Image image;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkDescriptorSet easu_set = VK_NULL_HANDLE, rcas_set = VK_NULL_HANDLE;  // FSR 1's passes
    Buffer upload;  // a CPU frame's pixels, made on the first one
  };
  static constexpr uint32_t kGammaFrames = 4;  // more than the presenter's frames in flight
  std::array<GammaFrame, kGammaFrames> gamma_frames_;
  uint32_t gamma_next_ = 0;
  Upscale upscale_ = Upscale::kLinear;
  float fsr_sharpness_ = 0.2f;
  VkDescriptorSetLayout fsr_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout fsr_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline fsr_easu_pipeline_ = VK_NULL_HANDLE, fsr_rcas_pipeline_ = VK_NULL_HANDLE;
  VkSampler fsr_sampler_ = VK_NULL_HANDLE;
  VkDescriptorPool fsr_pool_ = VK_NULL_HANDLE;
  // FSR 1's images at the window's size, one pair for every frame: each use starts with a layout barrier after the
  // frame before's reads.
  Image fsr_easu_, fsr_rcas_;
  VkImageLayout fsr_easu_layout_ = VK_IMAGE_LAYOUT_UNDEFINED, fsr_rcas_layout_ = VK_IMAGE_LAYOUT_UNDEFINED;
  std::array<std::array<uint8_t, 256>, 3> gamma_lut_ = [] {
    std::array<std::array<uint8_t, 256>, 3> lut{};
    for (auto& channel : lut) {
      for (uint32_t i = 0; i < 256; ++i) channel[i] = uint8_t(i);
    }
    return lut;
  }();
};

}  // namespace any360::gfx::vk
