// any360_bench: Any360's own benchmark title (docs/BENCH.md). Scripted, deterministic scenes run on any360::sys and
// any360::gfx the way a recompiled title runs on them, headless or in a window, with the frame report titles give.
//
//   any360_bench [--scene city|msaa|xma|stream|jobs|hdr|records] [--hdr-format 7e3|16] [--cache DIR] [--job-workers N] [--frames N] [--warmup N] [--objects N] [--workers N] [--window] [--gpu NAME]
//                [--pipeline-cache FILE] [--host-msaa N] [--scale N] [--gpu-latency-ms N] [--read-resolves]
//                [--any360_cpu_affinity=MASK] [--any360_gpu_device=NAME] [--call-stats] [--packet-stats] [--preconverted] [--stream-uncompressed] [--sync-renderer] [--sync-pipelines] [--report-seconds S] [--json FILE] [--timeout S] [--screenshot FILE.png]
//                [--size WxH] [--vblank-hz N] [--set SWITCH=VALUE]... [--as-titles] [--list-switches] [--unit-counts FILE]
//                [--check FILE | --write-expected FILE]
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "any360/sys/version.h"
#include "bench_version.h"
#include "gpu.h"
#include "guest_space.h"
#include "json_text.h"
#include "stream.h"
#include "switches.h"
#include "title.h"
#include "xma_voices.h"

namespace {

using namespace any360::bench;

constexpr uint32_t kThumbWidth = 32, kThumbHeight = 18;

std::vector<uint32_t> Thumbnail(const std::vector<uint32_t>& pixels, uint32_t width, uint32_t height) {
  std::vector<uint32_t> thumb(kThumbWidth * kThumbHeight);
  for (uint32_t ty = 0; ty < kThumbHeight; ++ty) {
    for (uint32_t tx = 0; tx < kThumbWidth; ++tx) {
      uint64_t sum[3] = {}, n = 0;
      for (uint32_t y = ty * height / kThumbHeight; y < (ty + 1) * height / kThumbHeight; ++y) {
        for (uint32_t x = tx * width / kThumbWidth; x < (tx + 1) * width / kThumbWidth; ++x, ++n) {
          const uint32_t p = pixels[size_t(y) * width + x];
          for (int c = 0; c < 3; ++c) sum[c] += p >> (8 * c) & 0xFF;
        }
      }
      uint32_t v = 0;
      for (int c = 0; c < 3; ++c) v |= uint32_t(n ? sum[c] / n : 0) << (8 * c);
      thumb[ty * kThumbWidth + tx] = v;
    }
  }
  return thumb;
}

std::map<std::string, std::string> ReadExpected(const std::string& path) {
  std::map<std::string, std::string> values;
  std::ifstream in(path);
  std::string key, value;
  while (in >> key >> value) values[key] = value;
  return values;
}

std::string Hex(uint64_t v) {
  char text[32];
  std::snprintf(text, sizeof(text), "%016llx", (unsigned long long)v);
  return text;
}

// The ANY360_* variables of the process: the renderer's and the layer's switches read from the environment.
std::map<std::string, std::string> Environment() {
  std::map<std::string, std::string> values;
  for (char** v = _environ; v && *v; ++v) {
    const std::string text = *v;
    const size_t equals = text.find('=');
    if (text.rfind("ANY360_", 0) == 0 && equals != std::string::npos) values[text.substr(0, equals)] = text.substr(equals + 1);
  }
  return values;
}

// "1920x1080" as a guest frame's size.
bool ParseSize(const std::string& text, uint32_t& width, uint32_t& height) {
  const size_t x = text.find('x');
  if (x == std::string::npos || text.find_first_not_of("0123456789x") != std::string::npos) return false;
  width = uint32_t(std::strtoul(text.c_str(), nullptr, 10)), height = uint32_t(std::strtoul(text.c_str() + x + 1, nullptr, 10));
  return width && height;
}

// The run's counts for tools/bench_coverage.py --counts.
bool WriteUnitCounts(const std::string& path, const std::string& scene, const RunSummary& s, const std::vector<CallFigures>& calls) {
  std::map<std::string, uint64_t> counts = s.unit_counts;
  for (const CallFigures& c : calls) counts[c.name] += c.count;
  std::ofstream out(path);
  out << "{\n  \"scene\": " << JsonString(scene) << ",\n  \"families\": [";
  for (size_t i = 0; i < s.counted_families.size(); ++i) out << (i ? ", " : "") << JsonString(s.counted_families[i]);
  out << "],\n  \"counts\": " << JsonMap(counts) << "\n}\n";
  return bool(out);
}

}  // namespace

int main(int argc, char** argv) {
  bool call_stats = false;
  TitleOptions title;
  GpuOptions gpu_options;
  std::string scene = "city", json, check, write_expected, screenshot, hdr_format = "7e3", unit_counts;
  Switches switches;
  std::string bad_switch;
  int bench_version = 1;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
    if (a == "--scene") scene = next();
    else if (a == "--bench") {
      const std::string v = next();
      bench_version = v == "v2" || v == "2" ? 2 : v == "v1" || v == "1" ? 1 : 0;
      if (!bench_version) {
        std::printf("any360_bench: unknown --bench %s (v1, v2)\n", v.c_str());
        return 2;
      }
    }
    else if (a == "--samples") title.city.samples = uint32_t(std::strtoul(next(), nullptr, 10));
    else if (a == "--frames") title.frames = uint32_t(std::strtoul(next(), nullptr, 10));
    else if (a == "--warmup") title.warmup = uint32_t(std::strtoul(next(), nullptr, 10));
    else if (a == "--objects") title.city.objects = uint32_t(std::strtoul(next(), nullptr, 10));
    else if (a == "--workers") title.workers = uint32_t(std::strtoul(next(), nullptr, 10));
    else if (a == "--window") gpu_options.window = true;
    else if (a == "--startup-resize") gpu_options.startup_resize = true;
    else if (a == "--present-immediate") gpu_options.present_immediate = true;
    else if (a == "--minimized") gpu_options.minimized = true;
    else if (a == "--packet-stats") gpu_options.packet_stats = true;
    else if (a == "--gpu") gpu_options.gpu = next();
    else if (a.rfind("--any360_gpu_device=", 0) == 0) gpu_options.gpu = a.substr(20);
    else if (a == "--cpu-affinity" || a.rfind("--any360_cpu_affinity=", 0) == 0) {
      const std::string mask = a == "--cpu-affinity" ? std::string(next()) : a.substr(22);
      if (!KeepAffinity(mask)) {
        std::printf("any360_bench: cannot keep the processors %s\n", mask.c_str());
        return 2;
      }
    }
    else if (a == "--sync-renderer") gpu_options.async_renderer = false;
    else if (a == "--preconverted") SetPreconvertedTextures(true);
    else if (a == "--stream-uncompressed") title.stream_uncompressed = true;
    else if (a == "--call-stats") call_stats = true;
    else if (a == "--sync-pipelines") gpu_options.async_pipelines = false;
    else if (a == "--report-seconds") gpu_options.report_seconds = std::strtod(next(), nullptr);
    else if (a == "--pipeline-cache") gpu_options.pipeline_cache = next();
    else if (a == "--host-msaa") gpu_options.host_msaa = uint32_t(std::strtoul(next(), nullptr, 10));
    else if (a == "--scale") gpu_options.scale = uint32_t(std::strtoul(next(), nullptr, 10));
    else if (a == "--gpu-latency-ms") gpu_options.gpu_latency_ms = uint32_t(std::strtoul(next(), nullptr, 10));
    else if (a == "--read-resolves") title.city.read_resolves = true;
    else if (a == "--hdr-format") hdr_format = next();
    else if (a == "--memexport") title.city.memexport = true;
    else if (a == "--json") json = next();
    else if (a == "--cache") title.cache = next();
    else if (a == "--sync-io") title.sync_io = true, switches.Set("sys_async_io=0", bad_switch);
    else if (a == "--as-titles") switches.AsTitles();
    else if (a == "--set") {
      if (!switches.Set(next(), bad_switch)) {
        std::printf("any360_bench: --set: %s\n", bad_switch.c_str());
        return 2;
      }
    }
    else if (a == "--list-switches") {
      for (const Switch& s : Switches::All()) std::printf("%s bench=%d titles=%d\n", s.name, s.bench_value, s.title_value);
      return 0;
    }
    else if (a == "--size") {
      const std::string size = next();
      if (!ParseSize(size, title.city.width, title.city.height)) {
        std::printf("any360_bench: --size %s: WIDTHxHEIGHT expected\n", size.c_str());
        return 2;
      }
    }
    else if (a == "--vblank-hz") title.vblank_hz = std::strtod(next(), nullptr);
    else if (a == "--unit-counts") unit_counts = next();
    else if (a == "--job-workers") title.job_workers = uint32_t(std::strtoul(next(), nullptr, 10));
    else if (a == "--timeout") title.timeout_seconds = std::strtod(next(), nullptr);
    else if (a == "--screenshot") screenshot = next();
    else if (a == "--check") check = next();
    else if (a == "--write-expected") write_expected = next();
    else if (i == 1 && a.find("--") != 0) gpu_options.gpu = a;  // the suite's GPU argument
    else {
      std::printf("any360_bench: unknown argument %s\n", a.c_str());
      return 2;
    }
  }
  if (!BenchHasScene(bench_version, scene)) {
    std::printf("any360_bench: unknown scene %s in bench v%d (scenes: %s)\n", scene.c_str(), bench_version,
                BenchScenes(bench_version).c_str());
    return 2;
  }
  if (scene == "msaa") {
    if (title.city.samples != 2) title.city.samples = 4;
  } else if (scene == "city" || scene == "stream" || scene == "jobs") {
    title.city.samples = 1;
    title.jobs = scene == "jobs";
    title.job_workers = std::clamp(title.job_workers, 1u, 8u);
    title.stream = scene == "stream";
    title.hash_stream = title.stream && (!check.empty() || !write_expected.empty());
    if (title.stream && title.cache.empty()) {
      title.cache = (std::filesystem::absolute(argv[0]).parent_path() / "bench_cache").string();
    }
  } else if (scene == "records") {
    title.city.samples = 1;
    title.city.records = true;
  } else if (scene == "exports") {
    title.city.samples = 1;
    title.city.exports = true;
  } else if (scene == "exports-stream") {
    title.city.samples = 1;
    title.city.exports_stream = true;
  } else if (scene == "gpu") {
    title.city.samples = 1;
    title.city.gpu = true;
    gpu_options.packet_stats = true;
  } else if (scene == "hdr") {
    title.city.samples = 1;
    if (hdr_format != "7e3" && hdr_format != "16") {
      std::printf("any360_bench: unknown --hdr-format %s (7e3, 16)\n", hdr_format.c_str());
      return 2;
    }
    title.city.hdr = hdr_format == "16" ? 2 : 1;
  } else if (scene == "xma") {
    title.city.samples = 1;
    title.xma = true;
    title.audio_hash_frames = 256;
  } else if (scene == "kernel") {
    title.city.samples = 1;
    title.kernel = true;
  } else if (scene == "load") {
    title.city.samples = 1;
    title.load = true;
    if (title.cache.empty()) title.cache = (std::filesystem::absolute(argv[0]).parent_path() / "bench_cache").string();
  } else if (scene == "xdk") {
    title.city.samples = 1;
    title.xdk = true;
  } else {
    std::printf("any360_bench: unknown scene %s (scenes: city, msaa, xma, stream, jobs, hdr, records)\n", scene.c_str());
    return 2;
  }
  if (!check.empty() || !write_expected.empty()) {
    gpu_options.async_pipelines = false;  // every frame drawn whole
    if (title.xma) _putenv_s("ANY360_XMA_NO_SIMD", "1");  // FFmpeg's C paths: the audio hash whatever its build
  }
  if (!City::Fits(title.city)) {
    std::printf("any360_bench: scene %s has no %ux%u frame: a size other than 1280x720 (a width multiple of 32 from 640 to "
                "2560, a height multiple of 8 from 360 to 1440) is for the scenes drawing the plain city\n", scene.c_str(),
                title.city.width, title.city.height);
    return 2;
  }
  if (!(title.vblank_hz >= 1 && title.vblank_hz <= 1000)) {
    std::printf("any360_bench: --vblank-hz: 1 to 1000\n");
    return 2;
  }
  const bool counting = !unit_counts.empty();
  gpu_options.unit_counts = counting;
  title.configure = [&switches] { switches.Apply(); };
  title.call_stats = call_stats || title.jobs || counting;
  title.warmup = std::min(title.warmup, title.frames / 2);
  gpu_options.width = title.city.width, gpu_options.height = title.city.height;
  auto log = [](const std::string& line) {
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
  };
  gpu_options.log = log;
  title.log = log;

  GuestSpace& space = GuestSpace::Get();
  if (!space.Create()) {
    std::printf("any360_bench: no guest address space\n");
    return 1;
  }
  BenchGpu gpu;
  std::string error;
  if (!gpu.Start(gpu_options, space.physical(), [&space](uint32_t begin, uint32_t end, bool span) { space.Watch(begin, end, span); }, error)) {
    std::printf("any360_bench: %s\n", error.c_str());
    return 1;
  }
  space.SetWriteHook([&gpu](uint32_t begin, uint32_t end, uint32_t page, bool exact) { gpu.MemoryWritten(begin, end, page, exact); });
  title.on_measure = [&gpu] { gpu.BeginMeasure(); };
  const double private_before = double(PrivateBytes()) / 1e6;
  TitleResult result;
  if (!RunTitle(title, gpu, result, error)) {
    std::printf("any360_bench: %s\n", error.c_str());
    return 1;
  }
  const RunSummary s = gpu.Summary();
  std::vector<uint32_t> pixels;
  uint32_t width = 0, height = 0;
  // At the resolution scale's host size: the thumbnail averages it to the same picture.
  const uint32_t frame_scale = std::max(gpu_options.scale, 1u);
  const bool read = gpu.ReadFrame(pixels, width, height) && width == title.city.width * frame_scale &&
                    height == title.city.height * frame_scale;
  uint32_t gpu_fence = 0;
  if (title.city.gpu) std::memcpy(&gpu_fence, space.physical() + result.gpu_fence, 4), gpu_fence = _byteswap_ulong(gpu_fence);
  uint32_t probe_wrong[kGpuProbeCells] = {}, probe_total = 0, rt_wrong[kGpuRtCells] = {}, rt_total = 0;
  if (title.city.gpu) {
    CityMemory probe;
    probe.physical = space.physical(), probe.gpu_textures = result.gpu_textures;
    probe_total = City(title.city).CheckProbe(probe, title.frames - 1, probe_wrong);
    rt_total = City(title.city).CheckRt(probe, title.frames - 1, rt_wrong);
  }
  gpu.Stop();
  if (!screenshot.empty() && read) std::printf("any360_bench: last frame %s %s\n", SavePng(screenshot, width, height, pixels) ? "written to" : "not written to", screenshot.c_str());

  const double n = std::max(1u, result.frames);
  std::printf("any360_bench: load: %.1f ms from the title's start to its first frame, %.1f ms of warm-up (%u frames)\n",
              result.setup_ms, result.warmup_ms, title.warmup);
  std::printf("any360_bench: bench v%d on Any360 %s\n", bench_version, any360::sys::VersionText().c_str());
  std::printf("any360_bench: scene %s, %u frames (%u warm-up), %u objects, %u workers, %s, %s\n", scene.c_str(), result.frames,
              title.warmup, title.city.objects, title.workers, s.device.c_str(), gpu_options.window ? "windowed" : "headless");
  const uint32_t frame_bands = City(title.city).Bands();
  std::printf("any360_bench: guest frame %ux%u at scale %u (%ux%u shown), vblank %.0f Hz (the title does not wait for it), present mode %s\n",
              title.city.width, title.city.height, frame_scale, title.city.width * frame_scale, title.city.height * frame_scale,
              title.vblank_hz, s.present_mode.c_str());
  if (title.city.width != 1280 || title.city.height != 720) {
    std::printf("any360_bench: this frame's command stream is its own (%u predicated band%s): not to be compared with a 1280x720 "
                "frame's at any scale, as if the scene had only changed size\n", frame_bands, frame_bands == 1 ? "" : "s");
  }
  std::printf("any360_bench: switches: %s%s\n", JsonMap(switches.values()).c_str(), counting ? "; units counted: not a timed run" : "");
  std::printf("any360_bench: %.1f FPS, median %.2f ms, 10%% low %.1f FPS, 1%% low %.1f FPS, slowest %.1f ms, %u over 16.7 ms\n",
              s.fps, s.median_ms, s.p10_fps, s.p1_fps, s.slowest_ms, s.over_16ms);
  std::printf("any360_bench: %s; %.2f FPS per CPU%%, %.2f FPS per GPU%%; private %.0f MB (peak %.0f, %.0f before the title)\n",
              s.usage.c_str(), s.cpu_pct > 0 ? s.fps / s.cpu_pct : 0, s.gpu_pct > 0 ? s.fps / s.gpu_pct : 0, s.private_mb,
              s.peak_private_mb, private_before);
  std::printf("any360_bench: ms a frame: title main %.3f, title render %.3f, command processor %.3f, renderer thread %.3f, "
              "draws %.3f (textures %.3f: hash %.3f, load %.3f, staging %.3f; shaders %.3f, pipelines %.3f, guest memory %.3f, submit %.3f), resolves %.3f, swaps %.3f, GPU %.3f; recording: indices %.3f (%.0f bytes, %.0f draws); guest memory into video memory: pages %.3f, staging %.3f (%.0f bytes)\n",
              result.main_ms, result.render_ms, s.cp_ms, s.renderer_thread_ms, s.draws_ms, s.textures_ms, s.texture_hash_ms, s.texture_load_ms, s.texture_staging_ms, s.shaders_ms,
              s.pipelines_ms, s.memory_ms, s.submit_ms, s.resolves_ms, s.swaps_ms, s.gpu_ms, s.indices_ms, s.index_bytes, s.index_draws, s.upload_pages_ms, s.upload_staging_ms, s.upload_bytes);
  std::printf("any360_bench: a frame: %.0f draws, %.1f resolves, %.2f texture uploads, %.2f pipelines, %.0f system calls, %.1f watched "
              "writes (and %.1f ranges the layer told before writing), %.0f PM4 dwords, %.1f host allocations (%.0f bytes); %llu audio frames, %llu vertical blanks, %llu draws failed\n",
              s.draws, s.resolves, s.texture_uploads, s.pipelines, result.kernel_calls, double(result.write_faults) / n, double(result.layer_writes) / n,
              double(result.pm4_dwords) / n, s.allocations, s.allocated_bytes, (unsigned long long)result.audio_frames, (unsigned long long)result.vblanks,
              (unsigned long long)s.total_failed);
  if (title.city.samples > 1) {
    const uint32_t bands = title.city.samples == 4 ? 3u : 2u;
    std::printf("any360_bench: msaa %ux in %u predicated tiles: %u occlusion queries a frame, %.1f read (%.1f answered when "
                "polled after the next frame's kick, %.1f polls waiting for those of two frames ago), %.0f samples passed a "
                "frame; end to result median %.2f ms, max %.2f ms (%.1f timed a frame)\n",
                title.city.samples, bands, bands * kQueryGroups, result.queries_read, result.queries_next_frame,
                result.query_polls, result.query_samples, s.query_latency_median_ms, s.query_latency_max_ms, s.queries_timed);
  }
  if (title.xma) {
    std::printf("any360_bench: xma: %u voices (%u streaming from two %u-packet buffers, %u looping), %llu audio frames "
                "rendered, %llu voices short of 256 samples when read, %llu input buffers refilled; audio callback %.3f ms "
                "a frame (the voices' kicks, decoding included, and mixing): kicks %.3f ms, mix %.3f ms\n",
                kXmaVoices, kXmaStreamingVoices, kXmaStreamPackets, kXmaVoices - kXmaStreamingVoices,
                (unsigned long long)result.xma_frames, (unsigned long long)result.xma_short_reads,
                (unsigned long long)result.xma_refills, result.audio_callback_ms, result.xma_kick_ms, result.xma_mix_ms);
  }
  if (title.kernel) {
    const KernelCalls::Stats& k = result.kernel;
    const double kf = double(std::max<uint64_t>(1, k.frames));
    uint64_t calls = 0, ns = 0;
    for (uint32_t i = 0; i < KernelCalls::kGroupCount; ++i) calls += k.calls[i], ns += k.ns[i];
    std::printf("any360_bench: kernel: %.0f calls a frame in %.3f ms (all frames), %llu checks, %llu wrong%s%s\n", double(calls) / kf,
                double(ns) / 1e6 / kf, (unsigned long long)k.checks, (unsigned long long)k.wrong, k.wrong ? ", first: " : "",
                k.first_wrong.c_str());
    for (uint32_t i = 0; i < KernelCalls::kGroupCount; ++i) {
      std::printf("any360_bench:   %-40s %6.0f calls a frame %7.0f ns a call %8.3f ms a frame\n", KernelCalls::kGroupNames[i],
                  double(k.calls[i]) / kf, k.calls[i] ? double(k.ns[i]) / double(k.calls[i]) : 0.0, double(k.ns[i]) / 1e6 / kf);
    }
  }
  if (title.load) {
    const LoadCalls::Stats& l = result.load;
    uint64_t calls = 0, ns = 0;
    for (uint32_t i = 0; i < LoadCalls::kGroupCount; ++i) calls += l.calls[i], ns += l.ns[i];
    std::printf("any360_bench: load calls: %llu rounds of %.0f calls in %.3f ms a round, %llu checks, %llu wrong%s%s\n",
                (unsigned long long)l.rounds, double(calls) / std::max<uint64_t>(1, l.rounds),
                double(ns) / 1e6 / std::max<uint64_t>(1, l.rounds), (unsigned long long)l.checks, (unsigned long long)l.wrong,
                l.wrong ? ", first: " : "", l.first_wrong.c_str());
    for (uint32_t i = 0; i < LoadCalls::kGroupCount; ++i) {
      std::printf("any360_bench:   %-40s %6.0f calls a round %7.0f ns a call\n", LoadCalls::kGroupNames[i],
                  double(l.calls[i]) / std::max<uint64_t>(1, l.rounds), l.calls[i] ? double(l.ns[i]) / double(l.calls[i]) : 0.0);
    }
  }
  if (title.xdk) {
    const XdkCalls::Stats& x = result.xdk;
    const double xf = double(std::max<uint64_t>(1, x.frames));
    uint64_t calls = 0, ns = 0;
    for (uint32_t i = 0; i < XdkCalls::kGroupCount; ++i) calls += x.calls[i], ns += x.ns[i];
    std::printf("any360_bench: xdk: %.0f calls a frame in %.3f ms (all frames), the reference and checks %.3f ms, %llu checks, "
                "%llu wrong, %llu declined%s%s\n", double(calls) / xf, double(ns) / 1e6 / xf, double(x.check_ns) / 1e6 / xf,
                (unsigned long long)x.checks, (unsigned long long)x.wrong, (unsigned long long)x.declined,
                x.wrong ? ", first: " : "", x.first_wrong.c_str());
    for (uint32_t i = 0; i < XdkCalls::kGroupCount; ++i) {
      std::printf("any360_bench:   %-40s %6.0f calls a frame %7.0f ns a call %8.3f ms a frame\n", XdkCalls::kGroupNames[i],
                  double(x.calls[i]) / xf, x.calls[i] ? double(x.ns[i]) / double(x.calls[i]) : 0.0, double(x.ns[i]) / 1e6 / xf);
    }
  }
  const double sf = std::max(1u, result.stream_frames);
  const double stream_seconds = result.stream_frames ? sf / std::max(0.001, s.fps) : 0;
  const double stream_mb_s = stream_seconds > 0 ? double(result.stream_bytes) / 1e6 / stream_seconds : 0;
  if (title.stream) {
    std::printf("any360_bench: stream%s: %.1f MB/s read (%.0f KB a frame, %.0f KB delivered), %.1f reads a frame (%.1f answered "
                "STATUS_PENDING, all issued before the wait, %.1f still in flight at the wait), %.1f LZX chunks, %.0f attribute/open/close calls; ms a frame: in "
                "NtReadFile %.3f, waiting for the reads %.3f, LDIDecompress %.3f, churn %.3f, the layer's host file time %.3f "
                "(%.1f host reads); %llu failures\n",
                result.stream_pack_made ? " (pack made this run)" : "", stream_mb_s, double(result.stream_bytes) / 1024 / sf,
                double(result.stream_delivered) / 1024 / sf, double(result.stream_reads) / sf, double(result.stream_pending) / sf, double(result.stream_in_flight) / sf,
                double(result.stream_chunks) / sf, double(result.stream_churn_calls) / sf, double(result.stream_read_ns) / 1e6 / sf,
                double(result.stream_wait_ns) / 1e6 / sf, double(result.stream_decompress_ns) / 1e6 / sf,
                double(result.stream_churn_ns) / 1e6 / sf, double(result.stream_file_ns) / 1e6 / sf,
                double(result.stream_host_reads) / sf, (unsigned long long)result.stream_failures);
  }
  if (title.jobs) {
    std::printf("any360_bench: jobs: %u workers, %.0f jobs a frame (%llu in all), %.1f spins a frame found the ring's lock held, "
                "%.1f RtlTryEnterCriticalSection a frame found the section owned, %.1f timer expiries a frame, %llu failures; "
                "results %s\n",
                title.job_workers, double(result.jobs_done) / n, (unsigned long long)result.jobs_done,
                double(result.job_spin_misses) / n, double(result.job_try_misses) / n, double(result.timer_ticks) / n,
                (unsigned long long)result.job_failures,
                result.jobs_hash == result.jobs_reference ? "the same as without the job system" : "DIFFERENT");
  }
  if (!result.calls.empty()) {
    std::vector<CallFigures> calls = result.calls;
    std::sort(calls.begin(), calls.end(), [](const auto& a, const auto& b) { return a.ns > b.ns; });
    std::printf("any360_bench: system calls by their time (all frames): calls a frame, ns a call, ms a frame, bytes and allocations a call\n");
    for (const auto& c : calls) {
      std::printf("any360_bench:   %-40s %10.1f %9.0f %8.3f %8.1f %6.2f\n", c.name.c_str(), double(c.count) / n,
                  double(c.ns) / double(c.count), double(c.ns) / 1e6 / n, double(c.bytes) / double(c.count),
                  double(c.allocations) / double(c.count));
    }
  }
  if (title.city.exports || title.city.exports_stream) {
    std::printf("any360_bench: memexports a frame: %.1f, %.0f MB of their streams sent again and read back, %.2f batches "
                "submitted, %.2f waits for every batch\n", s.memexports, s.memexport_mb, s.flushes, s.idle_waits);
  }
  if (title.city.exports_stream) {
    std::printf("any360_bench: exports-stream: %u memexport draws a frame into one %u MB stream, %u elements each (%u drawn "
                "as points, %u read by the CPU), %u guard elements after each; %llu frames checked; wrong: %llu read, %llu "
                "guard words, %llu drawn\n",
                kStreamExports, kStreamExportBytes >> 20, kStreamExportWrite, kStreamExportsDrawn, kStreamExports - kStreamExportsDrawn,
                kStreamGuard, (unsigned long long)result.xs_frames, (unsigned long long)result.xs_wrong,
                (unsigned long long)result.xs_wrong_guard, (unsigned long long)result.xs_wrong_drawn);
  }
  if (title.city.exports) {
    std::printf("any360_bench: exports: %u memexport draws a frame ((a) %u read by the GPU, (b) %u read by the CPU, (c) 1 into a "
                "range the CPU writes); a frame: %.1f memexports, %.2f batches submitted, %.2f waits for every batch; %llu frames "
                "checked; wrong: (a) %llu, (b) %llu, (c) %llu exported and %llu CPU words\n",
                kExportDrawsA + kExportsB + 1, kExportDrawsA, kExportsB, s.memexports, s.flushes, s.idle_waits,
                (unsigned long long)result.exports_frames, (unsigned long long)result.exports_wrong_a,
                (unsigned long long)result.exports_wrong_b, (unsigned long long)result.exports_wrong_c,
                (unsigned long long)result.exports_wrong_cpu);
  }
  if (title.city.memexport) {
    std::printf("any360_bench: memexport: %u elements a frame, %llu frames read back after their fence, %llu wrong elements\n",
                kMemexportElements, (unsigned long long)result.memexport_frames, (unsigned long long)result.memexport_wrong);
  }
  std::printf("any360_bench: a frame's renderer paths: %s\n", s.profile.c_str());
  if (!s.shader_times.empty()) std::printf("any360_bench: GPU time by pixel shader (ANY360_DRAW_TIMING): %s\n", s.shader_times.c_str());
  if (!s.packets.empty()) std::printf("any360_bench: command processor ms a frame by packet (packets a frame): %s\n", s.packets.c_str());
  std::printf("any360_bench: hashes: command stream %s, audio %s\n", Hex(result.pm4_hash).c_str(), Hex(result.audio_hash).c_str());

  if (!json.empty()) {
    std::ofstream out(json);
    out << "{\n  \"bench\": \"v" << bench_version << "\", \"any360\": \"" << any360::sys::VersionText() << "\",\n  \"scene\": \"" << scene
        << "\", \"device\": " << JsonString(s.device) << ", \"frames\": " << result.frames
        << ", \"guest_size\": \"" << title.city.width << 'x' << title.city.height << "\", \"bands\": " << frame_bands
        << ", \"scale\": " << frame_scale << ", \"shown_size\": \"" << title.city.width * frame_scale << 'x' << title.city.height * frame_scale
        << "\",\n  \"window\": " << (gpu_options.window ? "true" : "false") << ", \"present_mode\": " << JsonString(s.present_mode)
        << ", \"vblank_hz\": " << title.vblank_hz << ", \"frame_limiter\": false, \"counted\": " << (counting ? "true" : "false")
        << ", \"call_stats\": " << (title.call_stats ? "true" : "false")
        << ",\n  \"switches\": " << JsonMap(switches.values()) << ", \"environment\": " << JsonMap(Environment())
        << ", \"objects\": " << title.city.objects << ",\n  \"fps\": " << s.fps << ", \"median_ms\": " << s.median_ms
        << ", \"p10_fps\": " << s.p10_fps << ", \"p1_fps\": " << s.p1_fps << ", \"slowest_ms\": " << s.slowest_ms
        << ",\n  \"cpu_pct\": " << s.cpu_pct << ", \"cpu_allowed_pct\": " << s.cpu_allowed_pct << ", \"cores\": " << s.cores << ", \"mask\": \"0x" << std::hex << std::uppercase << s.mask << std::nouppercase << std::dec << "\""
        << ", \"fps_per_cpu_pct\": " << (s.cpu_pct > 0 ? s.fps / s.cpu_pct : 0) << ", \"fps_per_gpu_pct\": " << (s.gpu_pct > 0 ? s.fps / s.gpu_pct : 0)
        << ", \"gpu_pct\": " << s.gpu_pct << ", \"gpu_batches_pct\": " << s.gpu_own_pct << ", \"private_mb\": " << s.private_mb
        << ", \"peak_private_mb\": " << s.peak_private_mb << ",\n  \"ms\": {\"title_main\": " << result.main_ms
        << ", \"title_render\": " << result.render_ms << ", \"command_processor\": " << s.cp_ms << ", \"packets\": \"" << s.packets << "\""
        << ", \"renderer_thread\": " << s.renderer_thread_ms << ", \"draws\": " << s.draws_ms << ", \"draw_setup\": " << s.draw_setup_ms << ", \"draw_targets\": " << s.draw_targets_ms
        << ", \"draw_constants\": " << s.draw_constants_ms << ", \"draw_indices\": " << s.draw_indices_ms
        << ", \"draw_record\": " << s.draw_record_ms << ", \"textures\": " << s.textures_ms
        << ", \"shaders\": " << s.shaders_ms << ", \"pipelines\": " << s.pipelines_ms << ", \"guest_memory\": " << s.memory_ms
        << ", \"submit\": " << s.submit_ms << ", \"submit_parts\": \"" << s.submit_parts << "\", \"resolves\": " << s.resolves_ms << ", \"swaps\": " << s.swaps_ms
        << ", \"gpu\": " << s.gpu_ms << "},\n  \"per_frame\": {\"draws\": " << s.draws << ", \"resolves\": " << s.resolves
        << ", \"texture_uploads\": " << s.texture_uploads << ", \"system_calls\": " << result.kernel_calls
        << ", \"watched_writes\": " << double(result.write_faults) / n << ", \"host_allocations\": " << s.allocations
        << ", \"host_allocated_bytes\": " << s.allocated_bytes << ", \"occlusion_queries_timed\": " << s.queries_timed
        << ", \"occlusion_queries_read\": " << result.queries_read << ", \"audio_callback_ms\": " << result.audio_callback_ms << ", \"occlusion_queries_answered_next_frame\": "
        << result.queries_next_frame << "},\n  \"occlusion_query_latency_ms\": {\"median\": " << s.query_latency_median_ms
        << ", \"max\": " << s.query_latency_max_ms << "},\n  \"pm4_hash\": \"" << Hex(result.pm4_hash)
        << "\", \"audio_hash\": \"" << Hex(result.audio_hash) << "\"";
    if (!result.calls.empty()) out << ",\n  \"system_calls\": " << JsonCalls(result.calls, result.frames);
    if (title.kernel) out << ",\n  \"kernel_groups\": " << JsonCalls(GroupTable(result.kernel, KernelCalls::kGroupNames), result.kernel.frames);
    if (title.load) out << ",\n  \"load_groups\": " << JsonCalls(GroupTable(result.load, LoadCalls::kGroupNames), result.load.rounds);
    if (title.xdk) out << ",\n  \"xdk_groups\": " << JsonCalls(GroupTable(result.xdk, XdkCalls::kGroupNames), result.xdk.frames);
    if (!s.packet_table.empty()) {
      out << ",\n  \"packet_table\": [";
      for (size_t i = 0; i < s.packet_table.size(); ++i) {
        const RunSummary::Packet& p = s.packet_table[i];
        out << (i ? ", " : "") << "{\"name\": " << JsonString(p.name) << ", \"ms\": " << p.ms << ", \"count\": " << p.count << "}";
      }
      out << "]";
    }
    if (title.stream) {
      out << ",\n  \"stream\": {\"mb_per_s\": " << stream_mb_s << ", \"kb_a_frame\": " << double(result.stream_bytes) / 1024 / sf
          << ", \"reads_a_frame\": " << double(result.stream_reads) / sf << ", \"pending_a_frame\": " << double(result.stream_pending) / sf << ", \"in_flight_at_wait\": " << double(result.stream_in_flight) / sf
          << ", \"read_ms\": " << double(result.stream_read_ns) / 1e6 / sf << ", \"wait_ms\": " << double(result.stream_wait_ns) / 1e6 / sf
          << ", \"decompress_ms\": " << double(result.stream_decompress_ns) / 1e6 / sf
          << ", \"churn_ms\": " << double(result.stream_churn_ns) / 1e6 / sf << ", \"sys_file_ms\": " << double(result.stream_file_ns) / 1e6 / sf
          << ", \"failures\": " << result.stream_failures << ", \"hash\": \"" << Hex(result.stream_hash) << "\"}";
    }
    if (title.city.exports || title.city.exports_stream) {
      out << ",\n  \"memexport_mb\": " << s.memexport_mb;
    }
    if (title.city.exports_stream) {
      out << ",\n  \"exports\": {\"memexports\": " << s.memexports << ", \"batches\": " << s.flushes << ", \"idle_waits\": "
          << s.idle_waits << ", \"frames_checked\": " << result.xs_frames << ", \"wrong\": "
          << result.xs_wrong + result.xs_wrong_guard + result.xs_wrong_drawn << "}";
    }
    if (title.city.exports) {
      out << ",\n  \"exports\": {\"memexports\": " << s.memexports << ", \"batches\": " << s.flushes << ", \"idle_waits\": "
          << s.idle_waits << ", \"frames_checked\": " << result.exports_frames << ", \"wrong\": "
          << result.exports_wrong_a + result.exports_wrong_b + result.exports_wrong_c + result.exports_wrong_cpu << "}";
    }
    out << "\n}\n";
  }

  const std::vector<uint32_t> thumb = read ? Thumbnail(pixels, width, height) : std::vector<uint32_t>{};
  if (!write_expected.empty()) {
    std::ofstream out(write_expected);
    if (scene != "city") out << "scene " << scene << "\nsamples " << title.city.samples << "\n";
    if (title.city.hdr) out << "hdr " << title.city.hdr << "\n";
    if (title.city.memexport) out << "memexport 1\n";
    if (title.city.width != 1280 || title.city.height != 720) out << "size " << title.city.width << 'x' << title.city.height << "\n";
    out << "frames " << title.frames << "\nobjects " << title.city.objects << "\npm4_hash " << Hex(result.pm4_hash)
        << "\naudio_hash " << Hex(result.audio_hash);
    if (title.stream) out << "\nstream_hash " << Hex(result.stream_hash);
    out << "\nthumbnail ";
    for (uint32_t v : thumb) {
      char text[8];
      std::snprintf(text, sizeof(text), "%06x", v & 0xFFFFFF);
      out << text;
    }
    out << "\n";
    std::printf("any360_bench: expected values written to %s\n", write_expected.c_str());
  }
  if (s.total_failed) std::printf("any360_bench: the renderer's last error: %s\n", s.last_error.c_str());
  if (counting && !WriteUnitCounts(unit_counts, scene, s, result.calls)) {
    std::printf("any360_bench: %s not written\n", unit_counts.c_str());
    return 1;
  }
  const bool held = gpu_options.present_immediate && s.present_mode == "fifo";
  if (held) std::printf("any360_bench: FAILED: --present-immediate asked for, FIFO obtained: the frame rate is the display's\n");
  const std::pair<const char*, uint64_t> scene_checks[] = {
      {"load calls answered wrong", result.load.wrong}, {"xdk natives answered wrong", result.xdk.wrong},
      {"xdk natives declined", result.xdk.declined}, {"kernel calls answered wrong", result.kernel.wrong},
      {"jobs failed", result.job_failures}, {"stream calls failed", result.stream_failures},
      {"short XMA voice frames", result.xma_short_reads}, {"memexport elements wrong", result.memexport_wrong},
      {"exports wrong", result.exports_wrong_a + result.exports_wrong_b + result.exports_wrong_c + result.exports_wrong_cpu},
      {"stream exports wrong", result.xs_wrong + result.xs_wrong_guard + result.xs_wrong_drawn},
      {"probe texels wrong", uint64_t(probe_total) + rt_total}};
  bool scene_failed = false;
  for (const auto& [what, count] : scene_checks) {
    if (!count) continue;
    scene_failed = true;
    std::printf("any360_bench: FAILED: %llu %s\n", (unsigned long long)count, what);
  }
  if (check.empty()) return s.total_failed || held || scene_failed ? 1 : 0;

  int failures = held;
  auto expect = [&](bool ok, const std::string& what) {
    if (!ok) ++failures;
    std::printf("any360_bench: check %s: %s\n", what.c_str(), ok ? "ok" : "FAILED");
  };
  const auto expected = ReadExpected(check);
  auto value = [&](const char* key) {
    const auto it = expected.find(key);
    return it == expected.end() ? std::string() : it->second;
  };
  const std::string expected_scene = value("scene").empty() ? "city" : value("scene");
  const std::string expected_samples = value("samples").empty() ? "1" : value("samples");
  const std::string expected_hdr = value("hdr").empty() ? "0" : value("hdr");
  const bool expected_memexport = value("memexport") == "1";
  const std::string size = std::to_string(title.city.width) + "x" + std::to_string(title.city.height);
  const std::string expected_size = value("size").empty() ? "1280x720" : value("size");
  expect(expected_scene == scene && expected_size == size && expected_samples == std::to_string(title.city.samples) &&
             expected_hdr == std::to_string(title.city.hdr) && expected_memexport == title.city.memexport &&
             value("frames") == std::to_string(title.frames) && value("objects") == std::to_string(title.city.objects),
         "the expected file's run (" + expected_scene + " " + expected_samples + "x, " + value("frames") + " frames, " +
             value("objects") + " objects) is this run's");
  if (title.city.samples > 1) {
    const double queries = double((title.city.samples == 4 ? 3u : 2u) * kQueryGroups);
    expect(result.queries_read == queries, "every occlusion query answered and read by the title");
  }
  expect(result.frames == title.frames, "every frame swapped (" + std::to_string(result.frames) + ")");
  expect(s.total_failed == 0, "no draw failed");
  expect(value("pm4_hash") == Hex(result.pm4_hash), "the command stream is the expected one (deterministic title)");
  expect(result.audio_frames >= title.audio_hash_frames && value("audio_hash") == Hex(result.audio_hash), "the audio is the expected one");
  if (title.xma) {
    expect(result.xma_frames >= title.audio_hash_frames && result.xma_short_reads == 0,
           "every XMA voice had its 256 samples every audio frame (" + std::to_string(result.xma_short_reads) + " short)");
    expect(result.xma_refills > 2 * kXmaStreamingVoices, "the streaming voices refilled their input buffers");
  }
  expect(result.write_faults + result.layer_writes > 0,
         "the texture writes (the title's, and the layer's for it) reached the renderer through the write watch");
  if (title.load) {
    expect(result.load.rounds == LoadCalls::kRounds && result.load.checks > 0 && result.load.wrong == 0,
           "every load-time call answered as it must (" + std::to_string(result.load.wrong) + " of " +
               std::to_string(result.load.checks) + " checks wrong" +
               (result.load.wrong ? ", first: " + result.load.first_wrong : std::string()) + ")");
  }
  if (title.xdk) {
    expect(result.xdk.frames == title.frames && result.xdk.checks > 0 && result.xdk.wrong == 0 && result.xdk.declined == 0,
           "every xdk native answered as its reference (" + std::to_string(result.xdk.wrong) + " of " +
               std::to_string(result.xdk.checks) + " checks wrong" +
               (result.xdk.wrong ? ", first: " + result.xdk.first_wrong : std::string()) + ")");
  }
  if (title.kernel) {
    expect(result.kernel.frames == title.frames && result.kernel.checks > 0 && result.kernel.wrong == 0,
           "every kernel call answered as it must (" + std::to_string(result.kernel.wrong) + " of " +
               std::to_string(result.kernel.checks) + " checks wrong" +
               (result.kernel.wrong ? ", first: " + result.kernel.first_wrong : std::string()) + ")");
  }
  if (title.jobs) {
    expect(result.jobs_done == uint64_t(result.jobs_per_frame) * result.frames && result.job_failures == 0,
           "every job of every frame done, no allocation refused (" + std::to_string(result.jobs_done) + " jobs)");
    expect(result.jobs_hash == result.jobs_reference, "every job's result the same as computed without the job system");
    expect(result.timer_ticks > 0, "the periodic timer expired and its thread saw it");
  }
  if (title.stream) {
    expect(result.stream_failures == 0, "every stream read, wait, completion, decompression and churn call succeeded (" +
                                            std::to_string(result.stream_failures) + " failures)");
    expect(result.stream_reads == uint64_t(kStreamPerFrame) * result.stream_frames && result.stream_chunks > 0,
           "four reads and an LZX texture every measured frame");
    expect(value("stream_hash") == Hex(result.stream_hash), "every byte the title received is the expected one");
    expect(s.texture_uploads >= 1.0, "the streamed textures were uploaded again (" + std::to_string(s.texture_uploads) + " a frame)");
  }
  // The largest difference of a thumbnail's components from an expected file's (256: none to compare).
  auto worst_against = [&](const std::string& text) {
    uint32_t worst = 0;
    if (!read || text.size() != 6 * thumb.size()) return 256u;
    for (size_t i = 0; i < thumb.size(); ++i) {
      const uint32_t e = uint32_t(std::strtoul(text.substr(6 * i, 6).c_str(), nullptr, 16));
      for (int c = 0; c < 3; ++c) worst = std::max<uint32_t>(worst, uint32_t(std::abs(int(e >> (8 * c) & 0xFF) - int(thumb[i] >> (8 * c) & 0xFF))));
    }
    return worst;
  };
  const uint32_t worst = worst_against(value("thumbnail"));
  if (worst <= 255) {
    expect(worst <= 12, "the last frame matches the expected picture (largest difference " + std::to_string(worst) + " of 255)");
  } else {
    expect(false, "the last frame was read back");
  }
  if (title.city.exports_stream) {
    expect(result.xs_frames + 2 >= title.frames && result.xs_wrong == 0 && result.xs_wrong_guard == 0 &&
               result.xs_wrong_drawn == 0,
           "every frame's stream exports as written and the CPU's guard words kept (" + std::to_string(result.xs_frames) +
               " frames, wrong " + std::to_string(result.xs_wrong) + "/" + std::to_string(result.xs_wrong_guard) + "/" +
               std::to_string(result.xs_wrong_drawn) + ")");
  }
  if (title.city.exports) {
    expect(result.exports_frames + 2 >= title.frames && result.exports_wrong_a == 0 && result.exports_wrong_b == 0 &&
               result.exports_wrong_c == 0 && result.exports_wrong_cpu == 0,
           "every frame's exports as written: (a) read by the GPU, (b) by the CPU, (c)'s window, the CPU's words around it (" +
               std::to_string(result.exports_frames) + " frames, wrong " + std::to_string(result.exports_wrong_a) + "/" +
               std::to_string(result.exports_wrong_b) + "/" + std::to_string(result.exports_wrong_c) + "/" +
               std::to_string(result.exports_wrong_cpu) + ")");
  }
  if (title.city.memexport) {
    expect(result.memexport_frames + 2 >= title.frames && result.memexport_wrong == 0,
           "every frame's memexport buffer read back as written (" + std::to_string(result.memexport_frames) + " frames, " +
               std::to_string(result.memexport_wrong) + " wrong elements)");
  }
  if (title.city.gpu) {
    expect(gpu_fence == title.frames, "the GPU wrote every frame's fence (MEM_WRITE, " + std::to_string(gpu_fence) + " of " +
                                          std::to_string(title.frames) + ")");
    std::string cells;
    for (uint32_t cell = 0; cell < kGpuProbeCells; ++cell) cells += (cell ? " " : "") + std::to_string(probe_wrong[cell]);
    expect(probe_total == 0, "the texture probe shows every texel as its texture holds it (k_8, k_5_6_5, k_16_16, DXT2_3, "
                             "DXN, the k_24_8_FLOAT depth resolve, cube faces 0-5, 3D slices 0-3; texels wrong: " + cells + ")");
    std::string rt_cells;
    for (uint32_t cell = 0; cell < kGpuRtCells; ++cell) rt_cells += (cell ? " " : "") + std::to_string(rt_wrong[cell]);
    expect(rt_total == 0, "the render-target probe shows every texel as drawn (one draw into k_8_8_8_8, k_2_10_10_10, "
                          "k_16_16_16_16_FLOAT and k_32_FLOAT targets, the last fetched as a texture; D24S8 read as "
                          "k_8_8_8_8; texels wrong: " + rt_cells + ")");
  }
  if (title.city.records || title.city.gpu || size != "1280x720") {
    // The same picture as the city's 1280x720 PM4: its expected picture, beside this file.
    const auto city = ReadExpected((std::filesystem::path(check).parent_path() / "city.txt").string());
    const auto it = city.find("thumbnail");
    const uint32_t against_city = worst_against(it == city.end() ? std::string() : it->second);
    expect(against_city <= 12, "the last frame matches the city's expected picture (largest difference " +
                                   std::to_string(against_city) + " of 255)");
  }
  expect(s.peak_private_mb - private_before < 1024, "the process's memory stays bounded");
  std::printf("any360_bench: %d failing checks\n", failures);
  return failures ? 1 : 0;
}
