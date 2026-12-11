// Pipeline creation timed one pipeline after another, as a title's first draws make them: every recipe of a recipe
// store (<cache>.recipes) compiled whole, or linked from pipeline libraries made as they are first needed
// (VK_EXT_graphics_pipeline_library). Prints, a mode, the time each pipeline took before it could draw (median, 99th
// percentile, largest, sum), and for the pipelines whose libraries were all there already (a known vertex and pixel
// shader in a new render state) the link alone.
// As a test (no --recipes) it records a store of its own: 18 pipelines of one vertex and one pixel shader over 3 depth
// states, 3 blend states and 2 cull modes, and checks that both modes make them all and that the libraries number 12
// (a vertex input, 2 pre-rasterization, 3 fragment shader, and 6 output: 3 blends with and without a depth target).
// gfx_pipeline_bench --recipes FILE --mode whole|libraries [--repeat N] [device]: a title's store, one mode a process
// (a mode leaves the driver's caches warm for the next), the driver's own disk caches turned off where an environment
// variable does it (NVIDIA, Mesa).
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

#include "any360/gfx/command_processor.h"
#include "any360/gfx/vulkan/renderer.h"
#include "ucode_encode.h"

namespace {

using namespace any360::gfx;
using pm4::Type0;
using pm4::Type3;
namespace t = any360::gfx::test;
namespace uc = rex::graphics::ucode;

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kMemory = 0x200000, kRing = 0x10000, kVertices = 0x40000, kSize = 64;
uint8_t* const g_memory = [] {
  auto* p = static_cast<uint8_t*>(::operator new(kMemory, std::align_val_t(65536)));
  std::memset(p, 0, kMemory);
  return p;
}();

void SetBig(uint32_t address, uint32_t value) {
  value = std::byteswap(value);
  std::memcpy(g_memory + address, &value, 4);
}
uint32_t Bits(float f) { return std::bit_cast<uint32_t>(f); }

struct Ring {
  CommandProcessor& cp;
  uint32_t write = 0;
  void Put(uint32_t dword) {
    SetBig(kRing + 4 * write, dword);
    write = (write + 1) % 8192;
  }
  void Put(std::initializer_list<uint32_t> dwords) {
    for (uint32_t d : dwords) Put(d);
  }
  void Reg(uint32_t index, uint32_t value) { Put({Type0(index, 1), value}); }
  void Shader(uint32_t type, const std::vector<uint32_t>& words) {
    Put({Type3(pm4::IM_LOAD_IMMEDIATE, 2 + uint32_t(words.size())), type, uint32_t(words.size())});
    for (uint32_t w : words) Put(w);
  }
  void Run() {
    cp.WriteRegister(reg::CP_RB_WPTR, write);
    CHECK(cp.Execute());
  }
};

// Colour + depth at pitch 64, a viewport over the target, full scissors, a quad's vertices.
void Defaults(Ring& r) {
  r.Put({Type0(0x2000, 3), kSize, 0u << 16 | 0, 0u << 16 | 1024});
  r.Reg(0x2208, 4);
  r.Put({Type0(0x2100, 4), 0xFFFFFF, 0, 0, 0});
  r.Reg(0x2206, 0x3F | 1u << 10);
  r.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(kSize) / 2.0f), Bits(kSize / 2.0f), Bits(1), Bits(0)});
  r.Put({Type0(0x200E, 2), 0, kSize << 16 | kSize});
  r.Put({Type0(0x2080, 3), 0, 0, kSize << 16 | kSize});
  r.Put({Type0(0x2209, 3), 0x00010001, 0x00010001, 0x00010001});
  r.Reg(0x2104, 0xF);
  r.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kVertices | 3, 2u | 16u << 2});
  const float v[4][4] = {{-1, -1, 0.5f, 1}, {1, -1, 0.5f, 1}, {-1, 1, 0.5f, 1}, {1, 1, 0.5f, 1}};
  for (uint32_t i = 0; i < 4; ++i) {
    for (uint32_t c = 0; c < 4; ++c) SetBig(kVertices + 16 * i + 4 * c, Bits(v[i][c]));
  }
}

void RecordStore(vk::Device& device, const std::string& cache) {
  vk::VulkanRenderer r(device, g_memory, kMemory);
  r.SetPipelineCache(cache);
  r.SetPipelineLibraries(vk::VulkanRenderer::PipelineLibraries::kOff);
  CHECK(r.Initialize());
  CommandProcessor cp(g_memory);
  cp.SetRenderer(&r);
  cp.InitializeRingBuffer({}, kRing, 12);
  Ring ring{cp};
  Defaults(ring);
  ring.Shader(0, t::BuildFetchPositionShader());
  ring.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
  const uint32_t depth[3] = {0, 1u << 1 | 1u << 2 | 7u << 4, 1u << 1 | 3u << 4};
  const uint32_t blend[3] = {0x00010001, 0x01010101, 0x05040504};
  for (uint32_t d : depth) {
    for (uint32_t b : blend) {
      for (uint32_t cull : {0u, 1u}) {
        ring.Reg(0x2200, d);
        ring.Reg(0x2201, b);
        ring.Reg(0x2205, cull);
        ring.Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 4u});
        ring.Run();
      }
    }
  }
  CHECK(r.stats().pipelines == 18 && r.stats().failed == 0);
}

struct Summary {
  size_t count = 0;
  double p50 = 0, p99 = 0, max = 0, sum = 0;
};
Summary Summarize(std::vector<double> us) {
  Summary s;
  s.count = us.size();
  if (us.empty()) return s;
  std::sort(us.begin(), us.end());
  s.p50 = us[us.size() / 2];
  s.p99 = us[std::min(us.size() - 1, us.size() * 99 / 100)];
  s.max = us.back();
  for (double v : us) s.sum += v;
  return s;
}
void Print(const char* mode, const char* what, const Summary& s) {
  std::printf("gfx_pipeline_bench: %s: %s: %zu pipelines, median %.1f us, p99 %.1f us, largest %.1f us, sum %.2f ms\n",
              mode, what, s.count, s.p50, s.p99, s.max, s.sum / 1000.0);
}

// One mode over the store at `recipes`: a fresh pipeline cache, the store copied beside it.
bool Run(vk::Device& device, const std::string& recipes, bool libraries, uint32_t* made_pipelines, uint32_t* made_libraries) {
  const auto dir = std::filesystem::temp_directory_path();
  const std::string cache = (dir / ("gfx_pipeline_bench_" + std::to_string(std::random_device{}()) + ".bin")).string();
  std::error_code error;
  std::filesystem::copy_file(recipes, cache + ".recipes", std::filesystem::copy_options::overwrite_existing, error);
  if (error) {
    std::printf("gfx_pipeline_bench: cannot copy %s\n", recipes.c_str());
    return false;
  }
  const char* mode = libraries ? "libraries" : "whole";
  {
    vk::VulkanRenderer r(device, g_memory, kMemory);
    r.SetPipelineCache(cache);
    r.SetPipelineLibraries(libraries ? vk::VulkanRenderer::PipelineLibraries::kFastOnly
                                     : vk::VulkanRenderer::PipelineLibraries::kOff);
    CHECK(r.Initialize());
    if (libraries && !r.pipeline_libraries()) {
      std::printf("gfx_pipeline_bench: libraries: skipped (no VK_EXT_graphics_pipeline_library with fast linking)\n");
    } else {
      const std::vector<vk::VulkanRenderer::RecipeTiming> timings = r.TimeRecipes();
      std::vector<double> ready, known_link, known_whole;
      uint32_t made = 0, libs = 0;
      for (const auto& t : timings) {
        made += t.made;
        libs += t.libraries_made;
        ready.push_back(double(t.ns_libraries + t.ns_pipeline) / 1000.0);
        if (libraries && !t.libraries_made) known_link.push_back(double(t.ns_pipeline) / 1000.0);
      }
      std::printf("gfx_pipeline_bench: %s: %u of %zu pipelines made\n", mode, made, timings.size());
      CHECK(made == timings.size());
      Print(mode, "time to a pipeline", Summarize(ready));
      if (libraries) {
        Print(mode, "libraries all there (linked only)", Summarize(known_link));
        std::printf("gfx_pipeline_bench: libraries: %u libraries for %zu pipelines\n", libs, timings.size());
      }
      if (made_pipelines) *made_pipelines = made;
      if (made_libraries) *made_libraries = libs;
    }
    CHECK(r.stats().failed == 0);
  }
  std::filesystem::remove(cache, error);
  std::filesystem::remove(cache + ".recipes", error);
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  std::string recipes, mode;
  uint32_t repeat = 1;
  vk::DeviceOptions options;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--recipes") && i + 1 < argc) recipes = argv[++i];
    else if (!std::strcmp(argv[i], "--mode") && i + 1 < argc) mode = argv[++i];
    else if (!std::strcmp(argv[i], "--repeat") && i + 1 < argc) repeat = uint32_t(std::atoi(argv[++i]));
    else options.prefer = argv[i];
  }
  if (!recipes.empty()) {
#ifdef _WIN32
    _putenv_s("__GL_SHADER_DISK_CACHE", "0");
    _putenv_s("MESA_SHADER_CACHE_DISABLE", "true");
#else
    setenv("__GL_SHADER_DISK_CACHE", "0", 1);
    setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
#endif
  }
  options.pipeline_library = true;
  vk::Device device;
  if (!device.Create(options)) {
    std::printf("gfx_pipeline_bench: skipped (%s)\n", device.error().c_str());
    return 0;
  }
  std::printf("gfx_pipeline_bench: %s, pipeline libraries %s\n", device.properties().deviceName,
              device.pipeline_library() ? "with fast linking" : "not available");
  if (!recipes.empty()) {
    for (uint32_t i = 0; i < repeat; ++i) {
      if (mode != "libraries") Run(device, recipes, false, nullptr, nullptr);
      if (mode != "whole") Run(device, recipes, true, nullptr, nullptr);
    }
    return g_failures ? 1 : 0;
  }
  const std::string cache = (std::filesystem::temp_directory_path() /
                             ("gfx_pipeline_bench_store_" + std::to_string(std::random_device{}()) + ".bin"))
                                .string();
  RecordStore(device, cache);
  uint32_t whole = 0, linked = 0, libraries = 0;
  CHECK(Run(device, cache + ".recipes", false, &whole, nullptr));
  CHECK(whole == 18);
  if (device.pipeline_library()) {
    CHECK(Run(device, cache + ".recipes", true, &linked, &libraries));
    CHECK(linked == 18 && libraries == 12);
  }
  std::error_code error;
  std::filesystem::remove(cache, error);
  std::filesystem::remove(cache + ".recipes", error);
  std::printf("gfx_pipeline_bench: %s\n", g_failures ? "FAILED" : "ok");
  return g_failures ? 1 : 0;
}
