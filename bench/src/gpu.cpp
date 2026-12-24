#include "gpu.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <vector>

#include "any360/gfx/watch_spans.h"
#include "any360/gfx/async_renderer.h"
#include "any360/gfx/command_processor.h"
#include "any360/gfx/frame_counter.h"
#include "any360/gfx/png.h"
#include "any360/gfx/vulkan/presenter.h"
#include "any360/gfx/vulkan/renderer.h"
#include "any360/host/usage.h"
#include "any360/sys/alloc_meter.h"
#include "unit_counts.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#include <psapi.h>

#if ANY360_BENCH_WINDOW
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <vulkan/vulkan_win32.h>
#endif

namespace any360::bench {

namespace vk = gfx::vk;
using Clock = std::chrono::steady_clock;

uint64_t PrivateBytes() {
  PROCESS_MEMORY_COUNTERS_EX counters{};
  counters.cb = sizeof(counters);
  if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) return 0;
  return counters.PrivateUsage;
}

bool KeepAffinity(const std::string& mask) {
  const uint64_t parsed = host::ParseAffinityMask(mask);
  return parsed && host::KeepProcessAffinity(parsed);
}

// The game host's words for a period's occlusion query latencies (rexglue.cpp's report): sorts `us` in place.
std::string QueryLatencyText(std::vector<uint32_t>& us, uint64_t dropped) {
  if (us.empty()) return {};
  std::sort(us.begin(), us.end());
  char text[160];
  std::snprintf(text, sizeof text, "; occlusion queries: %zu, end to result median %.2f ms, max %.2f ms", us.size(),
                us[us.size() / 2] / 1e3, us.back() / 1e3);
  return dropped ? text + std::string(" (") + std::to_string(dropped) + " more not timed)" : std::string(text);
}

bool SavePng(const std::string& path, uint32_t width, uint32_t height, const std::vector<uint32_t>& pixels) {
  return pixels.size() >= size_t(width) * height && gfx::WritePng(path, width, height, pixels.data());
}

double ProcessCpuSeconds() {
  FILETIME created, exited, kernel, user;
  if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
  auto seconds = [](const FILETIME& t) { return double(uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) * 1e-7; };
  return seconds(kernel) + seconds(user);
}

class BenchRenderer;

struct BenchGpu::State {
  GpuOptions o;
  vk::Device device;
  std::unique_ptr<BenchRenderer> renderer;
  std::unique_ptr<gfx::CommandProcessor> cp;
  std::unique_ptr<gfx::AsyncRenderer> async;
  std::unique_ptr<UnitCounter> counter;
  std::unique_ptr<vk::Presenter> presenter;
#if ANY360_BENCH_WINDOW
  SDL_Window* window = nullptr;
#endif
  std::atomic<uint32_t> window_width{0}, window_height{0};
  Clock::time_point window_start;
  uint32_t startup_step = 0;  // --startup-resize: the steps taken
  bool minimized_done = false;  // --minimized
  std::atomic<bool> resize{false};
  std::atomic<uint64_t> frames{0};

  // On the renderer's thread: swap times, the period's and the run's.
  Clock::time_point last_swap{}, period_start{}, first_swap{};
  bool warm_reported = false;
  std::vector<float> period_ms, run_ms;
  float period_worst = 0;
  uint32_t period_slow = 0;
  vk::RendererStats period_stats{};
  uint64_t period_cp_busy = 0;
  sys::AllocCounts period_allocs = sys::ProcessAllocations(), run_allocs{};
  host::UsageMeter period_usage;
  std::unique_ptr<host::UsageMeter> run_usage;
  std::atomic<bool> measure_requested{false};
  bool measuring = false;
  Clock::time_point run_start{};
  vk::RendererStats run_stats{};
  uint64_t run_cp_busy = 0, run_async_busy = 0, run_frames = 0;
  std::array<uint64_t, 129> run_opcode_ticks{};
  std::array<uint64_t, 128> run_opcode_counts{};
  uint64_t run_tsc = 0;
  Clock::time_point run_tsc_time{};
  float run_worst = 0;
  uint32_t run_slow = 0;
  double peak_private = 0;
  // Occlusion query latencies (VulkanRenderer::TakeQueryLatencies, microseconds): the period's, the run's.
  std::vector<uint32_t> period_latencies, run_latencies;
  uint64_t run_latencies_dropped = 0;

  void OnSwap(vk::VulkanRenderer& r);
  void Report(const vk::RendererStats& now, Clock::time_point t);
};

class BenchRenderer : public vk::VulkanRenderer {
 public:
  BenchRenderer(vk::Device& device, uint8_t* physical, BenchGpu::State& owner, uint32_t scale)
      : VulkanRenderer(device, physical, 0x20000000, scale), owner_(owner) {}
  void Swap(uint32_t frontbuffer, uint32_t width, uint32_t height, const uint32_t* registers) override {
    VulkanRenderer::Swap(frontbuffer, width, height, registers);
    owner_.OnSwap(*this);
  }

 private:
  BenchGpu::State& owner_;
};

void BenchGpu::State::OnSwap(vk::VulkanRenderer& r) {
  if (presenter) {
    if (resize.exchange(false)) presenter->Resize(window_width, window_height);
    const vk::VulkanRenderer::Frame& frame = r.frame();
    const bool shown = frame.on_gpu ? presenter->Present([&](VkCommandBuffer cb, VkImage target, VkOffset3D a, VkOffset3D b) {
                                        r.RecordFrameBlit(cb, target, a, b);
                                      }, frame.width, frame.height)
                                    : presenter->Present(frame.pixels.data(), frame.width, frame.height);
    if (!shown && presenter->error().find("out of date") != std::string::npos) resize = true;
  }
  const Clock::time_point now = Clock::now();
  const uint64_t n = frames.fetch_add(1, std::memory_order_relaxed) + 1;
  if (!warm_reported && r.recipes_loaded() && !r.recipes_left()) {
    warm_reported = true;
    if (o.log) {
      o.log("Any360 bench: pipeline recipes all queued " +
            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(now - (n == 1 ? now : first_swap)).count()) +
            " ms after the first frame (" + std::to_string(r.stats().pipelines_warmed) + " pipelines warmed)");
    }
  }
  if (n == 1) {
    first_swap = now;
    last_swap = period_start = now;
    period_stats = r.stats();
    period_cp_busy = cp->ns_busy();
    period_usage.Take();
    return;
  }
  const float ms = std::chrono::duration<float, std::milli>(now - last_swap).count();
  last_swap = now;
  period_ms.push_back(ms);
  period_worst = std::max(period_worst, ms);
  period_slow += ms > 16.7f;
  if (measure_requested.exchange(false)) {
    measuring = true;
    run_start = now;
    run_usage = std::make_unique<host::UsageMeter>();
    run_stats = r.stats();
    run_cp_busy = cp->ns_busy();
    if (o.packet_stats) {
      for (uint32_t op = 0; op < 129; ++op) run_opcode_ticks[op] = cp->opcode_ticks(op);
      run_opcode_counts = cp->opcode_counts();
      run_tsc = __rdtsc(), run_tsc_time = Clock::now();
    }
    run_allocs = sys::ProcessAllocations();
    uint64_t dropped = 0;
    r.TakeQueryLatencies(period_latencies, dropped);  // the warm-up's, left out of the run
    run_latencies.clear(), run_latencies_dropped = 0;
    run_async_busy = async ? async->busy_ns() : 0;
    run_ms.clear();
    run_ms.reserve(1 << 16);
  } else if (measuring) {
    run_ms.push_back(ms);
    run_worst = std::max(run_worst, ms);
    run_slow += ms > 16.7f;
    ++run_frames;
  }
  if (std::chrono::duration<double>(now - period_start).count() >= o.report_seconds) Report(r.stats(), now);
}

void BenchGpu::State::Report(const vk::RendererStats& s, Clock::time_point t) {
  const double seconds = std::chrono::duration<double>(t - period_start).count();
  const double n = double(std::max<size_t>(1, period_ms.size())), ms = n * 1e6;
  const vk::RendererStats& l = period_stats;
  const double cp_busy = double(cp->ns_busy() - period_cp_busy);
  const double fps = n / seconds;
  std::string usage = host::FormatUsage(period_usage.Take(int64_t(s.ns_gpu - l.ns_gpu)));
  uint64_t latencies_dropped = 0;
  renderer->TakeQueryLatencies(period_latencies, latencies_dropped);
  if (measuring) {
    run_latencies.insert(run_latencies.end(), period_latencies.begin(), period_latencies.end());
    run_latencies_dropped += latencies_dropped;
  }
  usage += QueryLatencyText(period_latencies, latencies_dropped);
  const double private_mb = double(PrivateBytes()) / 1e6;
  peak_private = std::max(peak_private, private_mb);
  const sys::AllocCounts allocs_now = sys::ProcessAllocations(), allocs = allocs_now - period_allocs;
  period_allocs = allocs_now;
  char line[1024];
  std::snprintf(line, sizeof(line),
                "Any360: %.1f FPS; per frame: %.0f draws, %.0f skipped, %.0f failed, %.0f resolves, %.1f texture uploads, "
                "%.1f pipelines, %.1f host allocations (%.0f bytes); ms: draws %.2f (textures %.2f, shaders %.2f, pipelines %.2f, "
                "guest memory %.2f, submit %.2f), resolves %.2f, swaps %.2f; command processor %.2f, GPU %.2f; %s",
                fps, (s.draws - l.draws) / n, (s.skipped - l.skipped) / n, (s.failed - l.failed) / n, (s.resolves - l.resolves) / n,
                (s.texture_uploads - l.texture_uploads) / n, (s.pipelines - l.pipelines) / n, double(allocs.count) / n,
                double(allocs.bytes) / n, (s.ns_draws - l.ns_draws) / ms,
                (s.ns_textures - l.ns_textures) / ms, (s.ns_shaders - l.ns_shaders) / ms, (s.ns_pipelines - l.ns_pipelines) / ms,
                (s.ns_memory - l.ns_memory) / ms, (s.ns_submit - l.ns_submit) / ms, (s.ns_resolves - l.ns_resolves) / ms,
                (s.ns_swaps - l.ns_swaps) / ms, cp_busy / ms, double(s.ns_gpu - l.ns_gpu) / ms, usage.c_str());
  if (o.log) o.log(line);
  const gfx::FrameTimeSummary f = gfx::SummarizeFrameTimes(period_ms);
  std::snprintf(line, sizeof(line),
                "Any360: %.1f FPS with the diagnostics off (bench); frame times: median %.2f ms (%.1f FPS), 10%% low %.1f FPS, "
                "1%% low %.1f FPS; slowest frame %.1f ms, %u over 16.7 ms; %.0f MB private; %s",
                fps, f.median_ms, f.median_ms > 0 ? 1e3 / f.median_ms : 0, f.p90_ms > 0 ? 1e3 / f.p90_ms : 0,
                f.p99_ms > 0 ? 1e3 / f.p99_ms : 0, period_worst, period_slow, private_mb, usage.c_str());
  if (o.log) o.log(line);
  // Each batch's time from its submission to its completion, on average (what a present stalling the queue raises),
  // and the swapchain's recreations.
  std::snprintf(line, sizeof(line), "Any360 bench: batches: %.0f, submit to completion %.2f ms on average; swapchain made %llu times",
                double(s.gpu_batches - l.gpu_batches),
                s.gpu_batches > l.gpu_batches ? double(s.ns_gpu_latency - l.ns_gpu_latency) / double(s.gpu_batches - l.gpu_batches) / 1e6 : 0.0,
                (unsigned long long)(presenter ? presenter->recreations() : 0));
  if (o.log) o.log(line);
#if ANY360_BENCH_WINDOW
  if (window) {
    const SDL_WindowFlags w = SDL_GetWindowFlags(window);
    std::snprintf(line, sizeof(line), "Any360 bench: window flags: hidden %d, minimized %d, occluded %d, input focus %d",
                  int((w & SDL_WINDOW_HIDDEN) != 0), int((w & SDL_WINDOW_MINIMIZED) != 0), int((w & SDL_WINDOW_OCCLUDED) != 0),
                  int((w & SDL_WINDOW_INPUT_FOCUS) != 0));
    if (o.log) o.log(line);
  }
#endif
  period_ms.clear();
  period_worst = 0, period_slow = 0;
  period_start = t;
  period_stats = s;
  period_cp_busy = cp->ns_busy();
}

BenchGpu::BenchGpu() : s_(std::make_unique<State>()) {}
BenchGpu::~BenchGpu() { Stop(); }

bool BenchGpu::Start(const GpuOptions& options, uint8_t* physical, std::function<void(uint32_t, uint32_t, bool span)> watch,
                     std::string& error) {
  State& s = *s_;
  s.o = options;
  vk::DeviceOptions device_options;
  device_options.prefer = options.gpu;
  device_options.validation = options.validation;
#if ANY360_BENCH_WINDOW
  if (options.window) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
      error = std::string("SDL_Init: ") + SDL_GetError();
      return false;
    }
    s.window = SDL_CreateWindow("Any360 bench", int(options.width), int(options.height), SDL_WINDOW_RESIZABLE);
    s.window_start = Clock::now();
    if (!s.window) {
      error = std::string("window: ") + SDL_GetError();
      return false;
    }
    device_options.instance_extensions = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    SDL_Window* window = s.window;
    device_options.make_surface = [window](VkInstance instance) {
      VkSurfaceKHR surface = VK_NULL_HANDLE;
      auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
          reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkGetInstanceProcAddr")));
      auto create = get ? reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(get(instance, "vkCreateWin32SurfaceKHR")) : nullptr;
      VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
      info.hinstance = GetModuleHandleA(nullptr);
      info.hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
      if (!create || !info.hwnd || create(instance, &info, nullptr, &surface) != VK_SUCCESS) return VkSurfaceKHR(VK_NULL_HANDLE);
      return surface;
    };
  }
#else
  if (options.window) {
    error = "this build has no window (no SDL3)";
    return false;
  }
#endif
  if (!s.device.Create(device_options)) {
    error = "device: " + s.device.error();
    return false;
  }
  s.renderer = std::make_unique<BenchRenderer>(s.device, physical, s, options.scale);
  s.renderer->SetMsaa(options.host_msaa);
  s.renderer->SetCompletionDelay(std::chrono::milliseconds(options.gpu_latency_ms));
  if (!options.pipeline_cache.empty()) s.renderer->SetPipelineCache(options.pipeline_cache);
  s.renderer->SetAsyncPipelines(options.async_pipelines);
  if (!s.renderer->Initialize()) {
    error = "renderer: " + s.renderer->last_error();
    return false;
  }
  s.renderer->SetRecordThreads(vk::VulkanRenderer::AutoRecordThreads(host::UsageMeter::AllowedProcessors()));
  // The texture cache takes a texture as changed whatever page was written: its arms are spans, opened whole at the
  // first write; the renderer's are exact pages (any360/gfx/watch_spans.h).
  if (vk::TextureCache* textures = s.renderer->texture_cache()) {
    textures->SetMemoryWatch([watch](uint32_t begin, uint32_t end) { watch(begin, end, true); });
  }
  s.renderer->SetMemoryWatch([watch](uint32_t begin, uint32_t end) { watch(begin, end, false); });
#if ANY360_BENCH_WINDOW
  if (s.window) {
    s.presenter = std::make_unique<vk::Presenter>(s.device);
    if (options.present_immediate) s.presenter->PreferPresentMode(VK_PRESENT_MODE_IMMEDIATE_KHR);
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(s.window, &pw, &ph);
    s.window_width = uint32_t(pw), s.window_height = uint32_t(ph);
    if (!s.presenter->Resize(uint32_t(pw), uint32_t(ph))) {
      error = "swapchain: " + s.presenter->error();
      return false;
    }
  }
#endif
  s.cp = std::make_unique<gfx::CommandProcessor>(physical);
  if (options.async_renderer) {
    s.async = std::make_unique<gfx::AsyncRenderer>(*s.cp, *s.renderer);
    s.cp->SetRenderer(s.async.get());
  } else {
    s.cp->SetRenderer(s.renderer.get());
  }
  if (options.unit_counts) {
    s.counter = std::make_unique<UnitCounter>(s.async ? static_cast<gfx::Renderer&>(*s.async) : *s.renderer);
    s.cp->SetRenderer(s.counter.get());
  }
  s.cp->SetDisplaySize(options.width, options.height);
  s.cp->SetMemoryWrittenHook([renderer = s.renderer.get()](uint32_t begin, uint32_t end) { renderer->GuestMemoryWritten(begin, end); });
  s.cp->Start();
  if (options.log) {
    options.log(std::string("Any360 bench: ") + s.device.properties().deviceName + ", " +
                (options.async_renderer ? "asynchronous renderer" : "renderer on the command processor's thread") + ", " +
                std::to_string(std::max(1u, s.renderer->record_threads())) + " recording thread(s), " +
                (options.window ? "windowed" : "headless"));
    if (!options.pipeline_cache.empty()) {
      options.log("Any360 bench: pipeline recipes: " + std::to_string(s.renderer->recipes_loaded()) + " to warm of the store's " +
                  std::to_string(s.renderer->recipes_stored()) + " (" + std::to_string(s.renderer->recipes_dropped()) +
                  " dropped when read); host MSAA " + std::to_string(options.host_msaa) + ", scale " + std::to_string(options.scale));
    }
  }
  return true;
}

sys::GpuBackend* BenchGpu::backend() { return s_->cp.get(); }

void BenchGpu::MemoryWritten(uint32_t begin, uint32_t end, uint32_t page, bool exact) {
  vk::VulkanRenderer* r = s_->renderer.get();
  if (!r) return;
  if (vk::TextureCache* textures = r->texture_cache()) textures->QueueCpuWrite(begin, end);
  if (!exact) return;
  r->GuestMemoryWritten(page, page + gfx::WatchSpans::kPage);
  r->CpuWrote(page, page + gfx::WatchSpans::kPage);
}

bool BenchGpu::PumpWindow() {
#if ANY360_BENCH_WINDOW
  if (!s_->window) return true;
  if (s_->o.minimized && !s_->minimized_done &&
      std::chrono::duration<double>(Clock::now() - s_->window_start).count() >= 0.3) {
    SDL_MinimizeWindow(s_->window);
    s_->minimized_done = true;
    if (s_->o.log) s_->o.log("Any360 bench: window minimized");
  }
  if (s_->o.startup_resize && s_->startup_step < 4) {
    // Smaller at 200 ms, minimized at 400, restored at 600, its size back at 800.
    const double t = std::chrono::duration<double>(Clock::now() - s_->window_start).count();
    if (t >= 0.2 * (s_->startup_step + 1)) {
      const int w = int(s_->o.width), h = int(s_->o.height);
      switch (s_->startup_step++) {
        case 0: SDL_SetWindowSize(s_->window, w * 3 / 4, h * 3 / 4); break;
        case 1: SDL_MinimizeWindow(s_->window); break;
        case 2: SDL_RestoreWindow(s_->window); break;
        default: SDL_SetWindowSize(s_->window, w, h); break;
      }
      if (s_->o.log) s_->o.log("Any360 bench: startup window step " + std::to_string(s_->startup_step));
    }
  }
  SDL_Event event;
  bool open = true;
  while (SDL_PollEvent(&event)) {
    if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) open = false;
    if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
      int pw = 0, ph = 0;
      SDL_GetWindowSizeInPixels(s_->window, &pw, &ph);
      s_->window_width = uint32_t(pw), s_->window_height = uint32_t(ph);
      s_->resize = true;
    }
  }
  return open;
#else
  return true;
#endif
}

uint64_t BenchGpu::frames() const { return s_->frames.load(std::memory_order_relaxed); }

void BenchGpu::BeginMeasure() { s_->measure_requested = true; }

RunSummary BenchGpu::Summary() {
  State& s = *s_;
  if (s.async) s.async->Drain();
  RunSummary r;
  r.device = s.device.properties().deviceName;
  if (s.presenter) r.present_mode = s.presenter->mode_name();
  if (s.counter) {
    r.unit_counts = s.counter->Take();
    r.counted_families = CountedFamilies();
    const std::array<uint64_t, 128>& packets = s.cp->opcode_counts();
    for (uint32_t op = 0; op < packets.size(); ++op) {
      if (packets[op]) r.unit_counts["command processor#" + std::to_string(op)] = packets[op];
    }
    if (const uint64_t bins = std::min(packets[gfx::pm4::SET_BIN_MASK], packets[gfx::pm4::SET_BIN_SELECT])) r.unit_counts["render features:predication (bins)"] = bins;
    if (const uint64_t back = s.renderer->stats().resolves_read_back) r.unit_counts["render features:resolve to guest memory"] = back;
  }
  if (!s.measuring || s.run_ms.empty()) return r;
  const vk::RendererStats& a = s.run_stats;
  const vk::RendererStats& b = s.renderer->stats();
  r.frames = s.run_frames;
  r.seconds = std::chrono::duration<double>(s.last_swap - s.run_start).count();
  r.fps = r.seconds > 0 ? double(r.frames) / r.seconds : 0;
  const gfx::FrameTimeSummary f = gfx::SummarizeFrameTimes(s.run_ms);
  r.median_ms = f.median_ms;
  r.p10_fps = f.p90_ms > 0 ? 1e3 / f.p90_ms : 0;
  r.p1_fps = f.p99_ms > 0 ? 1e3 / f.p99_ms : 0;
  r.slowest_ms = s.run_worst;
  r.over_16ms = s.run_slow;
  const host::UsageShares usage = s.run_usage->Take(int64_t(b.ns_gpu - a.ns_gpu));
  r.cpu_pct = std::max(0.0, usage.cpu_core_pct);
  r.cpu_allowed_pct = std::max(0.0, usage.cpu_allowed_pct);
  r.cores = usage.cores, r.mask = usage.mask;
  r.gpu_pct = usage.gpu_pct >= 0 ? usage.gpu_pct : std::max(0.0, usage.gpu_own_pct);
  r.gpu_own_pct = std::max(0.0, usage.gpu_own_pct);
  r.usage = host::FormatUsage(usage);
  r.private_mb = double(PrivateBytes()) / 1e6;
  r.peak_private_mb = std::max(s.peak_private, r.private_mb);
  const double n = double(std::max<uint64_t>(1, r.frames)), ms = n * 1e6;
  r.draws_ms = (b.ns_draws - a.ns_draws) / ms, r.textures_ms = (b.ns_textures - a.ns_textures) / ms;
  r.texture_hash_ms = (b.ns_texture_hash - a.ns_texture_hash) / ms, r.texture_load_ms = (b.ns_texture_load - a.ns_texture_load) / ms;
  r.texture_staging_ms = (b.ns_texture_staging - a.ns_texture_staging) / ms;
  r.indices_ms = (b.ns_draw_indices - a.ns_draw_indices) / ms, r.index_bytes = double(b.draw_index_bytes - a.draw_index_bytes) / n;
  r.index_draws = double(b.draw_index_draws - a.draw_index_draws) / n;
  r.upload_pages_ms = (b.ns_guest_upload_pages - a.ns_guest_upload_pages) / ms;
  r.upload_staging_ms = (b.ns_guest_upload_staging - a.ns_guest_upload_staging) / ms;
  r.upload_bytes = double(b.guest_upload_bytes - a.guest_upload_bytes) / n;
  r.shaders_ms = (b.ns_shaders - a.ns_shaders) / ms, r.pipelines_ms = (b.ns_pipelines - a.ns_pipelines) / ms;
  r.memory_ms = (b.ns_memory - a.ns_memory) / ms, r.submit_ms = (b.ns_submit - a.ns_submit) / ms;
  {
    char parts[1024];
    std::snprintf(parts, sizeof parts,
                  "draw_handoff %.4f; flush_wait %.4f; flush_upload %.4f; flush_end_rendering %.4f; flush_pools_reset %.4f; submit_thread %.4f (record_wait %.4f, vkQueueSubmit %.4f x %.2f); "
                  "record_threads %.4f (%.1f tasks); texture_sets %.1f (%.1f made, %.2f flushes); targets_reused %.1f; "
                  "system_constants_reused %.1f; edram_marks %.1f (%.1f skipped); edram_changes %.1f",
                  ((b.ns_submit - b.ns_flush) - (a.ns_submit - a.ns_flush)) / ms, (b.ns_flush_wait - a.ns_flush_wait) / ms,
                  (b.ns_flush_upload - a.ns_flush_upload) / ms, (b.ns_flush_end_rendering - a.ns_flush_end_rendering) / ms,
                  (b.ns_flush_reset - a.ns_flush_reset) / ms, (b.ns_submit_thread - a.ns_submit_thread) / ms,
                  (b.ns_submit_record_wait - a.ns_submit_record_wait) / ms, (b.ns_queue_submit - a.ns_queue_submit) / ms,
                  double(b.queue_submits - a.queue_submits) / n, (b.ns_record_threads - a.ns_record_threads) / ms,
                  double(b.record_tasks - a.record_tasks) / n, double(b.texture_sets - a.texture_sets) / n,
                  double(b.texture_sets_made - a.texture_sets_made) / n, double(b.texture_set_flushes - a.texture_set_flushes) / n,
                  double(b.targets_reused - a.targets_reused) / n, double(b.system_constants_reused - a.system_constants_reused) / n,
                  double(b.edram_marks - a.edram_marks) / n, double(b.edram_marks_skipped - a.edram_marks_skipped) / n,
                  double(b.edram_changes - a.edram_changes) / n);
    r.submit_parts = parts;
  }
  r.resolves_ms = (b.ns_resolves - a.ns_resolves) / ms, r.swaps_ms = (b.ns_swaps - a.ns_swaps) / ms;
  r.draw_setup_ms = (b.ns_draw_setup - a.ns_draw_setup) / ms, r.draw_targets_ms = (b.ns_draw_targets - a.ns_draw_targets) / ms;
  r.draw_constants_ms = (b.ns_draw_constants - a.ns_draw_constants) / ms, r.draw_indices_ms = (b.ns_draw_indices - a.ns_draw_indices) / ms;
  r.draw_record_ms = (b.ns_draw_record - a.ns_draw_record) / ms;
  r.cp_ms = double(s.cp->ns_busy() - s.run_cp_busy) / ms, r.gpu_ms = double(b.ns_gpu - a.ns_gpu) / ms;
  if (s.o.packet_stats && s.run_tsc && gfx::Diagnosing()) {
    const double ticks_per_ms = double(__rdtsc() - s.run_tsc) / (std::chrono::duration<double, std::milli>(Clock::now() - s.run_tsc_time).count());
    const std::array<uint64_t, 128> counts = s.cp->opcode_counts();
    std::vector<std::pair<uint64_t, uint32_t>> by_opcode;
    for (uint32_t op = 0; op < 129; ++op) {
      const uint64_t ticks = s.cp->opcode_ticks(op) - s.run_opcode_ticks[op];
      if (ticks) by_opcode.push_back({ticks, op});
    }
    std::sort(by_opcode.begin(), by_opcode.end(), std::greater<>());
    for (const auto& [ticks, op] : by_opcode) {
      char item[96];
      const char* name = op == 128 ? "registers" : gfx::pm4::OpcodeName(op);
      char hex[8];
      std::snprintf(hex, sizeof(hex), "%02X", op);
      const double count = op == 128 ? 0 : double(counts[op] - s.run_opcode_counts[op]) / n;
      if (op == 128) {
        std::snprintf(item, sizeof(item), "%s%s %.3f", r.packets.empty() ? "" : "; ", name, ticks / ticks_per_ms / n);
      } else {
        std::snprintf(item, sizeof(item), "%s%s %.3f (%.1f)", r.packets.empty() ? "" : "; ", name ? name : hex,
                      ticks / ticks_per_ms / n, count);
      }
      r.packets += item;
      r.packet_table.push_back({name ? name : hex, ticks / ticks_per_ms / n, count});
    }
  }
  r.renderer_thread_ms = s.async ? double(s.async->busy_ns() - s.run_async_busy) / ms : 0;
  r.draws = (b.draws - a.draws) / n, r.resolves = (b.resolves - a.resolves) / n;
  r.memexports = (b.memexports - a.memexports) / n, r.flushes = (b.flushes - a.flushes) / n;
  r.idle_waits = (b.idle_waits - a.idle_waits) / n;
  r.memexport_mb = double(b.memexport_bytes - a.memexport_bytes) / n / (1024.0 * 1024.0);
  r.texture_uploads = (b.texture_uploads - a.texture_uploads) / n, r.pipelines = (b.pipelines - a.pipelines) / n;
  r.failed = (b.failed - a.failed) / n;
  r.total_failed = b.failed;
  if (b.failed) r.last_error = s.renderer->last_error();
  {
    auto per = [&](auto field) { return double(b.*field - a.*field) / n; };
    auto gpu_kind = [&](vk::GpuKind k) { return double(b.ns_gpu_kind[k] - a.ns_gpu_kind[k]) / ms; };
    char line[1024];
    std::snprintf(line, sizeof(line),
                  "resolves %.1f (on the GPU %.1f, read back %.1f, depth %.1f, written back later %.1f in %.3f ms; texture reads "
                  "waiting for one %.2f, waits for every batch %.2f), "
                  "MSAA: sample resolves %.1f (%.0f host pixels), samples dropped %.2f / given back %.2f, "
                  "2x as views: rows into layers %.1f, layers into rows %.1f (%.0f host pixels, %.1f by rows), resolves "
                  "from the layers %.1f; EDRAM alias copies %.1f, depth into colour %.1f; GPU ms: draws %.3f, resolves %.3f, "
                  "sample resolves %.3f, depth resolves %.3f, texture copies %.3f, write-backs %.3f, memexports %.3f, other %.3f",
                  per(&vk::RendererStats::resolves), per(&vk::RendererStats::resolves_on_gpu),
                  per(&vk::RendererStats::resolves_read_back), per(&vk::RendererStats::resolves_depth),
                  per(&vk::RendererStats::resolve_write_backs), double(b.ns_write_backs - a.ns_write_backs) / ms,
                  per(&vk::RendererStats::resolve_read_waits), per(&vk::RendererStats::idle_waits),
                  per(&vk::RendererStats::sample_resolves), per(&vk::RendererStats::sample_resolve_pixels),
                  per(&vk::RendererStats::samples_dropped), per(&vk::RendererStats::samples_given_back),
                  per(&vk::RendererStats::view_loads), per(&vk::RendererStats::view_resolves),
                  per(&vk::RendererStats::view_resolve_pixels), per(&vk::RendererStats::view_copies_by_rows),
                  per(&vk::RendererStats::view_direct_resolves), per(&vk::RendererStats::edram_alias_copies),
                  per(&vk::RendererStats::edram_depth_to_colour), gpu_kind(vk::kGpuDraws), gpu_kind(vk::kGpuResolves),
                  gpu_kind(vk::kGpuSampleResolves) + gpu_kind(vk::kGpuLayerCopies), gpu_kind(vk::kGpuDepthResolves), gpu_kind(vk::kGpuTextureCopies),
                  gpu_kind(vk::kGpuWriteBacks), gpu_kind(vk::kGpuMemExports), gpu_kind(vk::kGpuOther));
    r.profile = line;
    std::snprintf(line, sizeof(line), "; swap calls %.4f ms; memexport calls %.4f ms; memexports before the pass %.1f", double(b.ns_swap_calls - a.ns_swap_calls) / ms, double(b.ns_memexport_calls - a.ns_memexport_calls) / ms,
                  per(&vk::RendererStats::memexports_before_pass));
    r.profile += line;
    std::snprintf(line, sizeof(line), "; host occlusion queries %.1f; 2x as views: alias copies layers into layers %.1f", per(&vk::RendererStats::host_queries),
                  per(&vk::RendererStats::view_alias_copies));
    r.profile += line;
    if (b.ns_write_backs_reference != a.ns_write_backs_reference) {  // ANY360_WRITE_BACK_BENCH
      std::snprintf(line, sizeof(line), "; write-back bench: first version %.4f ms, memcpy of the bytes %.4f ms",
                    double(b.ns_write_backs_reference - a.ns_write_backs_reference) / ms,
                    double(b.ns_write_backs_memcpy - a.ns_write_backs_memcpy) / ms);
      r.profile += line;
    }
  }
  // ANY360_DRAW_TIMING: the GPU's time by pixel shader over the run, the costliest first.
  if (const auto times = s.renderer->shader_times(); !times.empty()) {
    std::vector<std::pair<uint64_t, vk::VulkanRenderer::ShaderTime>> sorted(times.begin(), times.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto& x, const auto& y) { return x.second.ns > y.second.ns; });
    char line[256];
    for (size_t i = 0; i < sorted.size() && i < 8; ++i) {
      const auto& t = sorted[i].second;
      std::snprintf(line, sizeof(line), "%s%016llx: %.3f ms a frame, %.1f draws, %.0f indices a draw", i ? "; " : "",
                    (unsigned long long)sorted[i].first, double(t.ns) / 1e6 / std::max(1.0, double(s.frames.load())),
                    double(t.draws) / std::max(1.0, double(s.frames.load())), t.draws ? double(t.indices) / double(t.draws) : 0.0);
      r.shader_times += line;
    }
  }
  {
    uint64_t dropped = 0;
    s.renderer->TakeQueryLatencies(s.period_latencies, dropped);
    if (s.measuring) {
      s.run_latencies.insert(s.run_latencies.end(), s.period_latencies.begin(), s.period_latencies.end());
      s.run_latencies_dropped += dropped;
    }
    std::vector<uint32_t>& us = s.run_latencies;
    std::sort(us.begin(), us.end());
    r.queries_timed = double(us.size()) / n;
    r.query_latency_median_ms = us.empty() ? 0 : us[us.size() / 2] / 1e3;
    r.query_latency_max_ms = us.empty() ? 0 : us.back() / 1e3;
  }
  const sys::AllocCounts allocs = sys::ProcessAllocations() - s.run_allocs;
  r.allocations = double(allocs.count) / n, r.allocated_bytes = double(allocs.bytes) / n;
  return r;
}

bool BenchGpu::ReadFrame(std::vector<uint32_t>& pixels, uint32_t& width, uint32_t& height) {
  State& s = *s_;
  if (s.async) s.async->Drain();
  if (!s.renderer || !s.renderer->ReadFrame(pixels)) return false;
  width = s.renderer->frame().width, height = s.renderer->frame().height;
  return true;
}

void BenchGpu::Stop() {
  State& s = *s_;
  if (s.cp) s.cp->Stop();
  s.counter.reset();
  s.async.reset();
  if (s.renderer) s.renderer->WaitIdle();
  s.presenter.reset();
  s.cp.reset();
  s.renderer.reset();
#if ANY360_BENCH_WINDOW
  if (s.window) {
    SDL_DestroyWindow(s.window);
    SDL_Quit();
    s.window = nullptr;
  }
#endif
}

}  // namespace any360::bench
