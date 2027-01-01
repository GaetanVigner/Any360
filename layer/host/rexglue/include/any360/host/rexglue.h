// any360::host::rexglue: a title built on the ReXGlue runtime (stage 0) bound to Any360's layers, a piece at a time.
//
// First piece, the graphics: the title's GPU system calls (the Vd* exports below) go to any360::sys's GraphicsKernel
// instead of the runtime's, and its GPU MMIO (0x7FC80000-0x7FC8FFFF: the ring's write pointer above all) to the same
// kernel, whose backend is any360::gfx (CommandProcessor and VulkanRenderer), presenting into the title's own window
// (the runtime's display window, taken from its presenter at our first frame; none in tool mode: rendered only).
// The rest of the kernel stays the runtime's for now: the title's guest threads are the runtime's, so the graphics
// interrupt callback runs on a runtime host thread (an interrupt dispatch), not on a context of the layer's. The end
// state is the whole title on Any360's layers; every piece moved here is one less the runtime provides.
//
// Use, in the title's sources:
//
//   #include "any360/host/rexglue.h"
//   ANY360_REXGLUE_GRAPHICS_EXPORTS()   // once, at namespace scope: the Vd* overrides
//   ANY360_REXGLUE_BIND_GRAPHICS(VdSwap)  // unless the title hooks VdSwap itself: its hook then calls
//                                         // any360_VdSwap when GraphicsBound(), the runtime's VdSwap otherwise
//
//   // When the runtime is set up (ReXApp::OnPostSetup), before the title's first Vd* call, when a setting asks:
//   std::string error;
//   if (!any360::host::rexglue::StartGraphics({}, error)) { /* log; the runtime's GPU stays in use */ }
//
// Until StartGraphics succeeds (and when it is never called), each override calls the runtime's own export, found in
// the runtime library by name, so one build runs either way.
#pragma once

#include <rex/ppc.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace any360::gfx {
struct GlyphPage;  // any360/gfx/glyph_pages.h (SetGlyphPages's callers include it)
}

// GraphicsOptions has pipeline_cache_path and async_pipelines.
#define ANY360_REXGLUE_PIPELINE_CACHE 1
// GraphicsOptions has msaa_samples.
#define ANY360_REXGLUE_MSAA 1
// The player sets resolution_scale and msaa_samples with --any360_render_scale=1..4 and --any360_msaa_samples=1|2|4|8.
#define ANY360_REXGLUE_SCALE_MSAA_SETTINGS 1
// GraphicsOptions has guest_msaa_one_sample.
#define ANY360_REXGLUE_GUEST_MSAA_ONE_SAMPLE 1
// The player sets it with --any360_guest_msaa_one_sample=on|off.
#define ANY360_REXGLUE_GUEST_MSAA_ONE_SAMPLE_SETTING 1
// GraphicsOptions has upscale and fsr_sharpness.
#define ANY360_REXGLUE_UPSCALE 1

namespace any360::host::rexglue {

struct GraphicsOptions {
  std::string gpu;  // a substring of the Vulkan device name to prefer ("NVIDIA", "Radeon"); else discrete first
  uint32_t width = 1280, height = 720;  // the display mode the GPU reports
  // Vertical blanks a second; 0: as the runtime's own GPU does (60 with its vsync setting on, else 1000: titles pace
  // their presents on vertical blanks, and the runtime runs them uncapped that way).
  double vblank_hz = 0.0;
  // Host pixels a guest pixel along each axis (1-4): the title draws at its resolution times this. The
  // setting --any360_render_scale=1..4 (settings.h) overrides it.
  uint32_t resolution_scale = 1;
  // Host MSAA: samples a host pixel (1, 2, 4, 8), apart from the resolution scale (supersampling). The
  // setting --any360_msaa_samples=1|2|4|8 (settings.h) overrides it.
  uint32_t msaa_samples = 1;
  // The title's own 2x MSAA drawn as one sample (sample 0; a resolve averaging the two gives it): half the pixels its
  // 2x passes shade, its edges not smoothed. The setting --any360_guest_msaa_one_sample=on|off (settings.h) overrides it; also on
  // with ANY360_GUEST_MSAA_ONE_SAMPLE=1.
  bool guest_msaa_one_sample = false;
  // How frames are scaled to a window larger than them: a linear blit (the default), or FSR 1 (EASU upsampling, then
  // RCAS sharpening by `fsr_sharpness` stops, 0 the sharpest). The settings --any360_upscale and
  // --any360_fsr_sharpness (settings.h) override both, and ANY360_UPSCALE=fsr1|linear and ANY360_FSR_SHARPNESS=<stops>
  // override those.
  enum class Upscale : uint8_t { kLinear, kFsr1 };
  Upscale upscale = Upscale::kLinear;
  float fsr_sharpness = 0.2f;
  // Occlusion queries counted on the GPU (true), or answered with a fixed count, every object visible, as the
  // runtime's own GPU does (false): for a title whose culling flickers with real counts (Mirror's Edge's small
  // models, until the cause is found).
  bool occlusion_counts = true;
  // A file the pipelines are kept in across runs (the driver's compiled code: a stall of tens of milliseconds each
  // the first time). Empty: none kept.
  std::string pipeline_cache_path;
  // Pipelines compiled on threads of their own: a draw whose pipeline is not ready is left out a frame or so
  // rather than stalling the frame.
  bool async_pipelines = true;
  // No effect since frames always go to the title's own window (12445ad): kept so the titles that still set it from
  // their any360_gpu_embed setting (TDU, Black Ops) build; remove once they drop that setting.
  bool embed = true;
  // Fences, memory writes and interrupts of the command stream: false, as the runtime's own GPU, when the stream
  // reaches them (the CPU may see a fence before the draws before it are on screen, never waits on the GPU); true,
  // once those draws have run (what the CPU reads after them is there, at the cost of a GPU round trip each).
  bool writes_after_draws = false;
  // EVENT_WRITE_SHD fences apart: once the shaders before them are done, as on the console (the title reuses the
  // memory the GPU reads in place after them). False: when the stream reaches them, as the runtime.
  bool fences_after_draws = true;
  // With fences_after_draws: a fence once the batches before it no longer read guest memory (what they fetch copied
  // at their submission), unless they write some (resolves): not after the GPU has run them.
  bool fences_when_captured = true;
  // The stream's own waits for the 3D engine (WAIT_UNTIL, idle and clean) kept for the CPU's reads of small resolves: the
  // fences, memory writes and interrupts after one come once the small resolves before it are in guest memory, and
  // small k_16_16 and k_16_16_FLOAT resolves are written there too. The setting --any360_wait_until_idle=on|off
  // (settings.h) overrides it.
  bool wait_until_idle = false;
  // A texture the renderer must read from guest memory over a resolve it keeps on the GPU (a mip chain built from
  // per-level resolves) reads the resolve of a frame or so before instead of waiting for the GPU there: a stall each
  // time otherwise (Test Drive Unlimited: 105 -> 155 FPS in heavy scenes). Off by default: a title mixing CPU-written
  // and resolved texels in one texture would see them a frame apart.
  bool late_resolve_reads = false;
  // Textures checked again only once the CPU writes their memory (the runtime's physical memory access callbacks), as
  // the runtime's own GPU does; off: every texture hashed again each frame (slower; for a title whose memory is
  // written in ways the watch misses).
  bool watch_memory = true;
  // The renderer on a thread of its own (gfx::AsyncRenderer): the command processor reads the stream meanwhile.
  bool async_renderer = true;
  // Threads recording draws (secondary command buffers): -1 as many as the machine leaves (AutoRecordThreads), 0 none.
  int record_threads = -1;
  // Threads that wait spinning a moment (the command processor's WAIT_REG_MEM without vsync, the renderer's thread
  // between calls): -1 as they do by default, 0 none (they sleep at once, leaving the cores to the title's threads).
  int spin = -1;
  // A file to write samples of every thread to (the title's included: by thread, module offsets of the executable,
  // while the diagnostics are off: what it costs without them), for llvm-symbolizer. Empty: no sampling.
  std::string profile_path;
  // The frame counter over the top-left corner of the frames (gfx/frame_counter.h): frames per second, the average and
  // slowest frame time, the median and 10% / 1% lows, the GPU's time per frame and the command processor's idle share,
  // twice a second. --any360_fps_overlay (Any360's own setting) switches it on for every title as well, and then
  // composites it into screenshots too.
  bool show_fps = false;
  // Where the binding reports, every `stats_seconds`: frames per second and the renderer's cost per frame, the
  // draws it could not draw by reason. None: nothing reported.
  std::function<void(const std::string&)> log;
  double stats_seconds = 5.0;
  // Frame captures (any360/gfx/capture.h, for gfx_replay): when a file named `capture_path` + ".go" appears, the
  // next `capture_kicks` kicks of the ring are recorded into `capture_path` (the trigger file is removed). Captures
  // hold the title's data: they stay on the machine. Empty: none.
  std::string capture_path;
  uint32_t capture_kicks = 60;
  // Screenshots: when a file named `screenshot_path` + ".go" appears, the next presented frame is written to
  // `screenshot_path` as a PNG (the trigger file is removed; a second one writes it again). The frame as the
  // renderer holds it, before the window's scaling (with the frame counter of --any360_fps_overlay composited).
  // Empty: none.
  std::string screenshot_path;
  // The glyph sets (Any360's assets/glyphs, copied beside the title): <set>.json and its atlases. Empty: the
  // executable's folder's "glyphs". `glyph_scale`: host texels a guest texel of a patched glyph page (1-8)
  // that names no scale of its own (GlyphPage::scale).
  std::string glyphs_dir;
  uint32_t glyph_scale = 4;
};
// GraphicsOptions has glyphs_dir and SetGlyphPages exists.
#define ANY360_REXGLUE_GLYPH_PAGES 1
// GraphicsOptions has capture_path and capture_kicks.
#define ANY360_REXGLUE_CAPTURE 1
// GraphicsOptions has show_fps.
#define ANY360_REXGLUE_SHOW_FPS 1
// GraphicsOptions has late_resolve_reads.
#define ANY360_REXGLUE_LATE_RESOLVE_READS 1

// Binds the graphics to Any360: makes the window, the Vulkan device and renderer, the command processor; takes over
// the GPU MMIO range; starts the command processor's thread, the interrupt thread and vertical blanks. False with
// `error` when something is missing (no Vulkan 1.3 device, no window): nothing is bound then.
// Samples every thread of the process into `path`, as GraphicsOptions::profile_path does, without the graphics: to
// profile a title on the runtime's own GPU for comparison.
#define ANY360_REXGLUE_START_SAMPLING 1
void StartSampling(const std::string& path);

bool StartGraphics(const GraphicsOptions& options, std::string& error);
// A command buffer the title kicks, handed to the command processor without the ring (docs/D3D.md, D6): `position`
// the title's ring write index (its ring untouched). False when not taken (sys::GpuBackend::SubmitIndirect).
bool SubmitIndirect(uint32_t position, uint32_t address, uint32_t dwords);
// A bin mask or select (0-3: SET_BIN_MASK_LO, _HI, SET_BIN_SELECT_LO, _HI) the title would write into the ring,
// handed to the command processor instead, as SubmitIndirect hands a buffer. False: not taken.
bool SubmitBins(uint32_t position, uint32_t which, uint32_t value);
// The title's tiled brackets (BeginTiling) so far, Any360's native ones or the runtime's (d3d_draw.cpp).
uint64_t TilingBrackets(bool native);
// The tile ops runs (the DPC's interpreter) so far, Any360's or the runtime's.
uint64_t TileOpRuns(bool native);
// Changes the vertical blanks' rate while bound (a title pacing its videos on them: 60 while one plays, the unlocked
// rate after); 0: back to the rate StartGraphics chose. Nothing while not bound.
#define ANY360_REXGLUE_SET_VBLANK_HZ 1
void SetVblankHz(double hz);
// The guest's vertical blanks a second StartGraphics starts with: `requested` (GraphicsOptions::vblank_hz,
// --any360_gpu_vblank_hz) when above 0, whatever vsync says; else 60 with vsync on, 1000 with it off. Vsync itself
// paces only the host's presents.
double GuestVblankHz(double requested, bool vsync);
// For comparison with the runtime's own GPU (the graphics not bound): its VdSwap calls counted, `log` given frames
// per second and the slowest frame every `seconds`, as the binding's own report does. Call before the title's first
// VdSwap; null `log`: nothing reported. any360_hitch_trace_ms and any360_profile_seconds work there as on the binding's
// GPU: the hitch tracer on those VdSwap frames, the function profiler from any360_profile_after seconds after this call.
#define ANY360_REXGLUE_REPORT_RUNTIME_FRAMES 1
void ReportRuntimeFrames(std::function<void(const std::string&)> log, double seconds = 5.0);

// The runtime's own GPU as the reference for gfx_replay: once `<trace_path>.go` appears, its draw trace
// (gpu_draw_trace) and Any360 capture (gpu_any360_capture) record the next `frames` frames, the capture in
// `<trace_path>.a360cap` with the frames that GPU presented, which gfx_replay compares its own with. Holds game data:
// kept on the machine.
#define ANY360_REXGLUE_REFERENCE_CAPTURE 1
void WatchReferenceCapture(const std::string& trace_path, uint32_t frames, std::function<void(const std::string&)> log);
// The title adapter's pages of pad glyphs (gfx/glyph_pages.h, docs/GLYPHS.md section 4): each cell redrawn from the
// glyph sets for its user's bindings and device, as texture patches, from the next frame on and again whenever a
// glyph answer changes. Replaces the previous list; callable before StartGraphics (kept until then) and from any thread.
void SetGlyphPages(std::vector<gfx::GlyphPage> pages);
// Stops the threads (call before the runtime goes away).
void StopGraphics();
// Whether the Vd* overrides go to Any360 (fixed by the first StartGraphics, before the title's first Vd* call).
bool GraphicsBound();
// The display mode any360::sys's display calls report (sys::Video()): the guest's mode, `width` x `height`, the same the
// command processor presents, whatever the resolution scale. StartGraphics sets it.
void ApplyDisplayMode(const GraphicsOptions& options);
// The GPU's progress as the guest sees it, for a title's own wait loops (its runtime's ring-progress wait has
// nothing to wait for once the graphics are bound): a count that moves with it, and a wait for the count to move
// (at most `timeout_us`). 0 and an immediate return while not bound.
#define ANY360_REXGLUE_GPU_PROGRESS 1
uint64_t GpuProgress();
// The guest's time base (any360/sys/time_base.h), the executable's for each of its guest DLL modules.
uint64_t GuestTimeBase();
// At the title's start, before its first clock: the processor's counter, or the runtime's guest clock carried on; what
// was chosen, for the log. `check`: one read of 16 also compares the counter's clock with the host's; TimeBaseCheckLine
// is the result (empty: no check).
std::string StartGuestTimeBase(bool processor, bool check);
std::string TimeBaseCheckLine();
void WaitGpuProgress(uint64_t seen, uint32_t timeout_us);

using GuestFunction = void (*)(PPCContext&, uint8_t*);
// The runtime's own implementation of an export (`__imp__VdSwap`), looked up in its library by name; null when absent.
GuestFunction ReferenceExport(const char* symbol);
// Runs `any360` when the graphics are bound, the runtime's `symbol` otherwise.
void CallGraphicsExport(const char* symbol, GuestFunction any360, PPCContext& ctx, uint8_t* base);

}  // namespace any360::host::rexglue

// One override: the title's generated code calls `__imp__<name>`, which a definition in the title takes from the
// runtime's import library.
#define ANY360_REXGLUE_BIND_GRAPHICS(name)                                                          \
  extern "C" void any360_##name(PPCContext& ctx, uint8_t* base);                                    \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {                        \
    any360::host::rexglue::CallGraphicsExport("__imp__" #name, &any360_##name, ctx, base);          \
  }

// The GPU's system calls: the ring buffer and its read-pointer write-back, the interrupt callback, the system and
// scaler command buffers, the engines. VdSwap is bound on its own (ANY360_REXGLUE_BIND_GRAPHICS(VdSwap)), since titles
// often hook it already (frame pacing, frame counting). The rest of the video group (the display mode, the EDRAM
// training, VdPersistDisplay, the display hardware) is in display_exports.inc, which a title includes after
// any360/host/system.h.
#define ANY360_REXGLUE_GRAPHICS_EXPORTS()                                  \
  ANY360_REXGLUE_BIND_GRAPHICS(VdInitializeEngines)                        \
  ANY360_REXGLUE_BIND_GRAPHICS(VdShutdownEngines)                          \
  ANY360_REXGLUE_BIND_GRAPHICS(VdInitializeRingBuffer)                     \
  ANY360_REXGLUE_BIND_GRAPHICS(VdEnableRingBufferRPtrWriteBack)            \
  ANY360_REXGLUE_BIND_GRAPHICS(VdSetGraphicsInterruptCallback)             \
\
  ANY360_REXGLUE_BIND_GRAPHICS(VdGetSystemCommandBuffer)                   \
  ANY360_REXGLUE_BIND_GRAPHICS(VdSetSystemCommandBufferGpuIdentifierAddress) \
  ANY360_REXGLUE_BIND_GRAPHICS(VdInitializeScalerCommandBuffer)            \
  ANY360_REXGLUE_BIND_GRAPHICS(VdCallGraphicsNotificationRoutines)

// any360::sys's VdSwap, for a title whose own __imp__VdSwap hook forwards to it when the graphics are bound.
extern "C" void any360_VdSwap(PPCContext& ctx, uint8_t* base);
