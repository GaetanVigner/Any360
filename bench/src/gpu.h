// The bench's GPU side, as a title's host sets it up: any360::gfx's command processor as any360::sys's GpuBackend, in
// front of the Vulkan renderer (through the asynchronous renderer by default, as titles run), presenting to a window
// or headless. It times every swap and writes the periodic report lines tools/frame_lows.py reads.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace any360::sys {
class GpuBackend;
}

namespace any360::bench {

struct GpuOptions {
  std::string gpu;  // a substring of the device name; empty: the renderer's choice
  bool window = false;
  bool async_renderer = true;
  bool async_pipelines = true;
  bool validation = false;
  uint32_t width = 1280, height = 720;
  double report_seconds = 5.0;
  std::string pipeline_cache;  // the renderer's pipeline cache file (and its recipes beside it); empty: none
  uint32_t host_msaa = 1, scale = 1;  // the renderer's host MSAA samples and resolution scale
  uint32_t gpu_latency_ms = 0;  // each batch's completion held that long after its submission (SetCompletionDelay)
  // --window: during the first second the window is made smaller, minimized, restored and given its size back (SDL
  // calls), as a title's window is at startup: the swapchain is recreated after "out of date" each time.
  bool startup_resize = false;
  bool present_immediate = false;
  // The command processor's time by packet (RunSummary::packets), from the ticks it counts while diagnosing.
  bool packet_stats = false;
  bool unit_counts = false;  // the GPU units the run uses counted (RunSummary::unit_counts); a diagnostic
  bool minimized = false;  // --window: the window minimized 300 ms after it is made (a swapchain up), for the rest of the run  // --window: the swapchain presents without waiting for vblank
  std::function<void(const std::string&)> log;
};

// What a whole run measured, from its first swap after `warmup` frames to its last.
struct RunSummary {
  uint64_t frames = 0;
  double seconds = 0, fps = 0, median_ms = 0, p10_fps = 0, p1_fps = 0, slowest_ms = 0;
  uint32_t over_16ms = 0;
  double cpu_pct = 0;          // process CPU time over wall time, of one core (100 = one core busy)
  double cpu_allowed_pct = 0;  // the same over the processors the process may run on
  uint32_t cores = 0;
  uint64_t mask = 0;
  double gpu_pct = 0;          // the system's count of the busiest engine's time over wall time (else the renderer's)
  double gpu_own_pct = 0;      // the renderer's batches' time over wall time
  std::string usage;           // any360/host/usage.h's text
  double private_mb = 0, peak_private_mb = 0;
  // Per frame (ms): the renderer's draws (textures, shaders, pipelines, guest memory, submit), resolves, swaps; the
  // command processor busy; the GPU's time.
  double draws_ms = 0, textures_ms = 0, shaders_ms = 0, pipelines_ms = 0, memory_ms = 0, submit_ms = 0, resolves_ms = 0,
         swaps_ms = 0, cp_ms = 0, gpu_ms = 0, renderer_thread_ms = 0;
  double texture_hash_ms = 0, texture_load_ms = 0, texture_staging_ms = 0;  // within textures
  std::string submit_parts;  // RendererStats' submit counters in parts (ms a frame, calls a frame)
  double draw_setup_ms = 0, draw_targets_ms = 0, draw_constants_ms = 0, draw_indices_ms = 0, draw_record_ms = 0;  // within draws
  double indices_ms = 0, index_bytes = 0, index_draws = 0;  // DMA indices converted in recording, a frame
  double upload_pages_ms = 0, upload_staging_ms = 0, upload_bytes = 0;  // guest memory into video memory, a frame
  double draws = 0, resolves = 0, texture_uploads = 0, pipelines = 0, failed = 0;
  double memexports = 0, flushes = 0, idle_waits = 0;  // memexport draws, batches submitted, waits for every batch
  double memexport_mb = 0;  // MB of memexport streams sent up again and read back
  // Host heap allocations a frame, every thread of the process (any360/sys/alloc_meter.h): calls and bytes.
  double allocations = 0, allocated_bytes = 0;
  // A frame's resolves by kind, the MSAA sample paths, EDRAM copies and the GPU's time by kind of work.
  std::string profile;
  std::string shader_times;  // ANY360_DRAW_TIMING: the GPU's time by pixel shader, the costliest first
  // packet_stats: the command processor's ms a frame by packet (and packets a frame), the costliest first.
  std::string packets;
  struct Packet {
    std::string name;
    double ms = 0, count = 0;  // a frame
  };
  std::vector<Packet> packet_table;
  // unit_counts: every unit used since the start (unit_counts.h), and the families counted whole.
  std::map<std::string, uint64_t> unit_counts;
  std::vector<std::string> counted_families;
  std::string present_mode = "none";  // of the swapchain: "fifo", "mailbox", "immediate"; "none" headless or minimized
  // Occlusion queries timed a frame, from their end (EVENT_WRITE_ZPD) to their counts written: median and max.
  double queries_timed = 0, query_latency_median_ms = 0, query_latency_max_ms = 0;
  uint64_t total_failed = 0;
  std::string last_error;  // the renderer's, when a draw failed
  std::string device;
};

class BenchGpu {
 public:
  BenchGpu();
  ~BenchGpu();

  // `physical`: the guest's 512 MB of physical memory (a view the CPU's write watch never protects). `watch(begin,
  // end)` arms the host's one-shot write watch over physical [begin, end).
  bool Start(const GpuOptions& options, uint8_t* physical, std::function<void(uint32_t, uint32_t, bool span)> watch,
             std::string& error);
  sys::GpuBackend* backend();
  // The CPU wrote physical [begin, end) under the watch (any thread).
  // A watched CPU write opened [begin, end): the texture cache takes it; the renderer takes `page` when `exact`.
  void MemoryWritten(uint32_t begin, uint32_t end, uint32_t page, bool exact);
  // The window's events (the thread that started it); false once it is closed.
  bool PumpWindow();
  // Every swap so far.
  uint64_t frames() const;
  // From now on the summary counts (after the warm-up frames).
  void BeginMeasure();
  RunSummary Summary();
  // The last frame's pixels (RGBA8), read back.
  bool ReadFrame(std::vector<uint32_t>& pixels, uint32_t& width, uint32_t& height);
  void Stop();

  struct State;

 private:
  std::unique_ptr<State> s_;
};

// Restricts the process to the processors of `mask` ("0x3", "3", "0-1") and keeps it there (any360/host/usage.h);
// false when the text names none or the system refuses.
bool KeepAffinity(const std::string& mask);

// Writes RGBA8 pixels (red in the low byte) as a PNG.
bool SavePng(const std::string& path, uint32_t width, uint32_t height, const std::vector<uint32_t>& pixels);

// The process's private bytes and its CPU time (user + kernel, seconds).
uint64_t PrivateBytes();
double ProcessCpuSeconds();

}  // namespace any360::bench
