// The bench title: code in the recompiled form (functions of a PowerPC context and the guest memory base, at guest
// addresses the scheduler's dispatcher runs) calling any360::sys through its exports, as a title's import thunks do.
// RunTitle sets any360::sys up the way a title's host does, starts the title's main thread and waits for it.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "call_table.h"
#include "city.h"
#include "kernel_calls.h"
#include "xdk_calls.h"
#include "load_calls.h"

namespace any360::bench {

class BenchGpu;

struct TitleOptions {
  CityOptions city;
  uint32_t frames = 1200;
  uint32_t warmup = 120;  // frames before the measure starts
  uint32_t workers = 2;
  double vblank_hz = 60.0;
  double timeout_seconds = 0;  // > 0: the run ends with a report of where each title thread waits
  bool xma = false;            // the xma scene: 32 XMA voices mixed into the audio (xma_voices.h)
  uint32_t audio_hash_frames = 64;  // the audio frames the hash covers (and the title waits for at its end)
  // The stream scene: textures and blobs read each frame from a pack file in `cache` (a host folder mounted as the
  // title's cache: device), made there first when missing. `hash_stream`: every delivered byte hashed (the check).
  bool stream = false, hash_stream = false;
  bool stream_uncompressed = false;  // stream: the pack's LZX texture stored decompressed (BuildPack's `uncompressed`)
  bool sync_io = false;  // every file read completes inside its call (any360::sys's overlapped reads off)
  // The jobs scene: a job system beside the city (job_workers threads, a timer thread); call_stats: every system
  // call counted and timed (on in the jobs scene).
  bool jobs = false, call_stats = false;
  bool load = false;  // the load scene (bench v2): the titles' load-time calls, checked (load_calls.h)
  bool xdk = false;  // the xdk scene (bench v2): the library functions the titles contain and any360::xdk replaces (xdk_calls.h)
  bool kernel = false;  // the kernel scene (bench v2): the titles' kernel calls the city never makes (kernel_calls.h)
  uint32_t job_workers = 4;
  std::string cache;
  std::function<void()> configure;  // any360::sys's switches, once it is reset and before the title starts
  std::function<void()> on_measure;
  std::function<void(const std::string&)> log;
};

struct TitleResult {
  uint32_t frames = 0;
  uint64_t pm4_hash = 0;       // every frame's command buffer, in order
  uint64_t pm4_dwords = 0;
  uint64_t audio_hash = 0;     // the first audio_hash_frames audio frames the sink got
  uint64_t audio_frames = 0;
  uint64_t vblanks = 0;
  uint64_t write_faults = 0;   // CPU writes the watch reported
  uint64_t layer_writes = 0;   // watched ranges any360::sys told before writing them (no fault a page)
  double main_ms = 0;          // the main thread's work a frame (animation jobs, streaming, allocations), waits excluded
  double render_ms = 0;        // the render thread's work a frame (the command buffer, the ring), waits excluded
  double kernel_calls = 0;     // system calls a frame
  // msaa, a frame: occlusion queries the title read two frames later (all, when the GPU answered every one), those
  // already answered when polled one frame later, and their samples summed.
  double queries_read = 0, queries_next_frame = 0, query_samples = 0;
  double query_polls = 0;  // the polls a frame that found some of them not yet answered
  // xma: audio frames the voices rendered, voices short of 256 samples when read, input buffers refilled, and the
  // audio callback's time a frame (the voices' kicks, decoding included, and their mixing).
  uint64_t xma_frames = 0, xma_short_reads = 0, xma_refills = 0;
  double audio_callback_ms = 0, xma_kick_ms = 0, xma_mix_ms = 0;
  double setup_ms = 0, warmup_ms = 0;  // the title's start to its first frame (its loading), then the warm-up frames  // xma: a frame, in the kicks and in the mix
  // --memexport: the frames whose buffer the title read back after their fence, and the elements in them that were
  // not (index, frame, 20, 30).
  uint64_t memexport_frames = 0, memexport_wrong = 0;
  // exports: the frames checked after their fence; elements not as exported in (b) and in (c)'s window, and words of
  // (c)'s range not as the CPU wrote them; (a)'s last frame read back once the title ends: elements not as exported.
  uint64_t exports_frames = 0, exports_wrong_b = 0, exports_wrong_c = 0, exports_wrong_cpu = 0, exports_wrong_a = 0;
  // exports-stream: the frames checked after their fence; elements the CPU read not as exported; guard words not as
  // the CPU wrote them; the drawn exports of the last frame not as exported.
  uint64_t xs_frames = 0, xs_wrong = 0, xs_wrong_guard = 0, xs_wrong_drawn = 0;
  uint32_t gpu_fence = 0;  // gpu: the physical address of the fence word the GPU writes each frame (MEM_WRITE)
  uint32_t gpu_textures = 0;  // gpu: CityMemory::gpu_textures (the texture probe, City::CheckProbe)
  // stream, over the measured frames: bytes read and delivered (decompressed), reads, reads answered STATUS_PENDING,
  // reads or decompressions that failed, LZX chunks, the attribute / open / close calls; ns inside the NtReadFile calls,
  // in the waits for them (events, completion port), in LDIDecompress, in the churn's calls; the layer's own file
  // time (SysActivity's file_ns) and host reads; the hash of every delivered byte (hash_stream: all frames).
  uint32_t stream_frames = 0;
  uint64_t stream_bytes = 0, stream_delivered = 0, stream_reads = 0, stream_pending = 0, stream_failures = 0, stream_chunks = 0;
  uint64_t stream_churn_calls = 0, stream_read_ns = 0, stream_wait_ns = 0, stream_decompress_ns = 0, stream_churn_ns = 0;
  uint64_t stream_file_ns = 0, stream_host_reads = 0, stream_hash = 0;
  uint64_t stream_in_flight = 0;  // reads still in flight when the title began to wait for them, summed
  // jobs: the folded results and the same computed again without the job system, jobs done (all frames), jobs a frame,
  // failures (a pool or virtual allocation refused), spins that found the ring's lock held, RtlTryEnterCriticalSection
  // that found its section owned, the timer's expiries seen.
  uint64_t jobs_hash = 0, jobs_reference = 0, jobs_done = 0, jobs_per_frame = 0, job_failures = 0, job_spin_misses = 0;
  uint64_t job_try_misses = 0, timer_ticks = 0;
  std::vector<CallFigures> calls;  // call_stats: every system call made: its count, ns, and the calling thread's allocations
  LoadCalls::Stats load;        // the load scene: its calls and their time by group, its checks
  XdkCalls::Stats xdk;          // the xdk scene: its calls and their time by group, its checks
  KernelCalls::Stats kernel;    // the kernel scene: its calls and their time by group, its checks
  bool stream_pack_made = false;
};

bool RunTitle(const TitleOptions& options, BenchGpu& gpu, TitleResult& result, std::string& error);

}  // namespace any360::bench
