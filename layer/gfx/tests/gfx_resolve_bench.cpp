// Half-float targets resolved to k_2_10_10_10 at the sizes titles resolve, through the command processor into
// VulkanRenderer::Copy: on the CPU path (SetCpuResolves: the batch run, the texels read back and converted) and by the
// compute pass. Every texel of the two results is compared. As a test (no arguments but the device) it resolves a few
// times; --bench N makes N resolves a case and path, alternating the paths in rounds, and prints for each: the calling
// thread's ms a resolve (median, 99%), the ms a resolve from the ring to the GPU's end, the compute pass's GPU ms, and
// the allocations and bytes a resolve. Each resolve follows a small draw into its target and ends its batch.
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <map>
#include <new>
#include <random>
#include <string>
#include <vector>

#include "any360/gfx/command_processor.h"
#include "any360/gfx/diagnostics.h"
#include "any360/gfx/vulkan/renderer.h"
#include "any360/sys/alloc_meter.h"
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

constexpr uint32_t kMemory = 0x1000000, kRing = 0x10000, kRingDwords = 8192, kVertices = 0x40000, kRectangle = 0x41000;
constexpr uint32_t kDest[2] = {0x400000, 0x800000};  // the CPU path's, the compute pass's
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
  uint32_t write = 0, pending = 0;
  void Put(std::initializer_list<uint32_t> dwords) {
    for (uint32_t d : dwords) {
      SetBig(kRing + 4 * write, d);
      write = (write + 1) % kRingDwords;
      ++pending;
    }
  }
  void Reg(uint32_t index, uint32_t value) { Put({Type0(index, 1), value}); }
  void Shader(uint32_t type, const std::vector<uint32_t>& words) {
    Put({Type3(pm4::IM_LOAD_IMMEDIATE, 2 + uint32_t(words.size())), type, uint32_t(words.size())});
    for (uint32_t w : words) Put({w});
  }
  void Run() {
    cp.WriteRegister(reg::CP_RB_WPTR, write);
    CHECK(cp.Execute());
    pending = 0;
  }
};

struct Case {
  const char* name;
  uint32_t format, width, height, msaa;
  int32_t bias;
};
// Forza Motorsport 2's race: its HDR scene's two screen tiles (2x, samples averaged) and its bloom chain.
constexpr Case kCases[] = {
    {"AS_16 1280x512 2x", 12, 1280, 512, 1, 0},       {"AS_16 1280x512 2x, bias", 12, 1280, 512, 1, -1},
    {"AS_16 1280x208 2x", 12, 1280, 208, 1, 0},       {"AS_16 1280x208 2x, bias", 12, 1280, 208, 1, -1},
    {"2101010F 320x184", 3, 320, 184, 0, 0},          {"2101010F 320x184, bias", 3, 320, 184, 0, -1},
    {"2101010F 64x32, bias", 3, 64, 32, 0, -1},       {"2101010F 16x8, bias", 3, 16, 8, 0, -1},
};

double Milliseconds(std::chrono::steady_clock::time_point from) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

uint64_t Total(const std::map<std::string, uint64_t>& paths) {
  uint64_t ns = 0;
  for (const auto& [path, value] : paths) ns += value;
  return ns;
}

struct Path {
  std::vector<double> thread_ms;
  double wall_ms = 0, gpu_ms = 0;
  uint64_t allocations = 0, bytes = 0;
};

void Colour(Ring& r, std::mt19937& rng) {
  const auto value = [&] { return Bits(-0.25f + 2.0f * float(rng() & 0xFFFFFF) / 16777215.0f); };
  const uint32_t red = value(), green = value(), blue = value(), alpha = value();
  r.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, red, green, blue, alpha});
}

void RunCase(vk::Device& device, const Case& c, uint32_t resolves) {
  vk::VulkanRenderer renderer(device, g_memory, kMemory);
  CHECK(renderer.Initialize());
  renderer.SetResolveTiming(true);
  CommandProcessor cp(g_memory);
  cp.SetRenderer(&renderer);
  cp.InitializeRingBuffer({}, kRing, 12);
  Ring r{cp};
  const float corners[3][2] = {{0, 0}, {float(c.width), 0}, {float(c.width), float(c.height)}};
  for (uint32_t i = 0; i < 3; ++i) {
    SetBig(kRectangle + 8 * i, Bits(corners[i][0]));
    SetBig(kRectangle + 8 * i + 4, Bits(corners[i][1]));
  }
  r.Put({Type0(0x2000, 3), c.width | c.msaa << 16, c.format << 16, 0u << 16 | 1024});
  r.Reg(0x2208, 4);
  r.Put({Type0(0x2100, 4), 0xFFFFFF, 0, 0, 0});
  r.Reg(0x2206, 0x3F | 1u << 10);
  r.Put({Type0(0x210F, 6), Bits(c.width / 2.0f), Bits(c.width / 2.0f), Bits(-float(c.height) / 2.0f), Bits(c.height / 2.0f),
         Bits(1), Bits(0)});
  r.Put({Type0(0x2080, 3), 0, 0, c.height << 16 | c.width});
  r.Reg(0x2200, 0);
  r.Reg(0x2201, 0x00010001);
  r.Put({Type0(0x2209, 3), 0x00010001, 0x00010001, 0x00010001});
  r.Reg(0x2104, 0xF);
  r.Reg(0x2205, 0);
  r.Reg(0x2302, c.msaa);
  r.Shader(0, t::BuildFetchPositionShader());
  r.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));

  std::mt19937 rng(c.width * 31 + c.height);
  const auto block = [&](uint32_t x, uint32_t y, uint32_t size) {
    r.Put({Type0(0x200E, 2), y << 16 | x, std::min(y + size, c.height) << 16 | std::min(x + size, c.width)});
    r.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kVertices | 3, 2u | 16u << 2});
    Colour(r, rng);
    r.Put({Type3(pm4::DRAW_INDX_2, 1), 4u << 16 | 2u << 6 | 6u});
    Colour(r, rng);
    r.Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 6u});
    if (r.pending > kRingDwords / 2) r.Run();
  };
  const uint32_t size = c.width >= 320 ? 32 : 8;
  for (uint32_t y = 0; y < c.height; y += size) {
    for (uint32_t x = 0; x < c.width; x += size) block(x, y, size);
  }
  r.Run();
  const auto resolve = [&](uint32_t path) {
    r.Put({Type0(0x200E, 2), 0, c.height << 16 | c.width});
    r.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kRectangle | 3, 2u | 6u << 2});
    r.Put({Type0(0x2318, 4), (c.msaa ? 4u : 0u) << 4, kDest[path], c.width | c.height << 16,
           2u | 7u << 7 | (uint32_t(c.bias) & 0x3F) << 16});
    r.Reg(0x2208, 6);
    r.Put({Type3(pm4::DRAW_INDX_2, 1), 3u << 16 | 2u << 6 | 8u});
    r.Reg(0x2208, 4);
  };

  const bool converts = renderer.ConvertsHalfTo10OnGpu();
  Path paths[2];
  constexpr uint32_t kRounds = 4;
  const uint32_t each = std::max(1u, resolves / kRounds);
  for (uint32_t round = 0; round <= kRounds; ++round) {  // round 0 warms up: pipelines, images, buffers
    for (uint32_t turn = 0; turn < 2; ++turn) {
      const uint32_t path = (round & 1) ? 1 - turn : turn;
      renderer.SetCpuResolves(path == 0);
      renderer.WaitIdle();
      const uint64_t gpu_before = Total(renderer.ResolvePathGpuNs());
      const auto allocations = any360::sys::ThreadAllocations();
      const auto start = std::chrono::steady_clock::now();
      std::vector<double> thread_ms;
      thread_ms.reserve(each);
      any360::sys::AllocCounts spent{};
      const auto reserved = any360::sys::ThreadAllocations() - allocations;
      for (uint32_t i = 0; i < each; ++i) {
        block(0, 0, 8);
        resolve(path);
        const uint64_t before = Total(renderer.resolve_path_ns());
        r.Run();
        thread_ms.push_back(double(Total(renderer.resolve_path_ns()) - before) / 1e6);
        renderer.Flush();
      }
      spent = any360::sys::ThreadAllocations() - allocations;
      renderer.WaitIdle();
      if (!round) continue;
      Path& p = paths[path];
      p.wall_ms += Milliseconds(start);
      p.gpu_ms += double(Total(renderer.ResolvePathGpuNs()) - gpu_before) / 1e6;
      p.allocations += spent.count - reserved.count, p.bytes += spent.bytes - reserved.bytes;
      p.thread_ms.insert(p.thread_ms.end(), thread_ms.begin(), thread_ms.end());
    }
  }

  // The target as it is now, resolved once more on each path and compared texel by texel.
  std::memset(g_memory + kDest[0], 0xCD, size_t(c.width) * ((c.height + 31) & ~31u) * 4);
  for (uint32_t path = 0; path < 2; ++path) {
    renderer.SetCpuResolves(path == 0);
    resolve(path);
    r.Run();
  }
  renderer.Flush();
  renderer.WaitIdle();
  uint32_t wrong = 0, compared = 0, width = 0, height = 0, bytes = 0;
  if (converts) {
    std::vector<uint8_t> image;
    CHECK(renderer.ReadResolvedRawForTools(kDest[1], width, height, bytes, image));
    const bool sized = width >= c.width && height >= c.height && bytes == 4 && image.size() >= size_t(width) * c.height * 4;
    CHECK(sized);
    for (uint32_t y = 0; sized && y < c.height; ++y) {
      for (uint32_t x = 0; x < c.width; ++x) {
        uint32_t cpu, gpu;
        std::memcpy(&cpu, g_memory + kDest[0] + vk::TiledOffset2D(int32_t(x), int32_t(y), c.width, 2), 4);
        std::memcpy(&gpu, image.data() + (size_t(y) * width + x) * 4, 4);
        wrong += std::byteswap(cpu) != gpu;
        ++compared;
      }
    }
    CHECK(compared == c.width * c.height && wrong == 0);
  }
  const vk::RendererStats& stats = renderer.stats();
  const uint32_t made = each * (kRounds + 1) + 1;
  CHECK(stats.failed == 0 && stats.resolves_half_to_10_on_gpu == (converts ? made : 0) &&
        stats.resolves_unorm_converted == (converts ? made : 2 * made));
  if (stats.failed) std::printf("gfx_resolve_bench: %s\n", renderer.last_error().c_str());
  const double n = double(each) * kRounds;
  for (uint32_t path = 0; path < 2; ++path) {
    if (path && !converts) break;
    Path& p = paths[path];
    std::sort(p.thread_ms.begin(), p.thread_ms.end());
    char gpu[32] = "not measured";
    if (path) std::snprintf(gpu, sizeof(gpu), "%.3f ms", p.gpu_ms / n);
    std::printf("gfx_resolve_bench: %-24s %-12s thread %.3f ms (99%% %.3f), ring to GPU's end %.3f ms, GPU %s, %.2f "
                "allocations (%.0f bytes)\n",
                c.name, path ? "compute pass" : "CPU path", p.thread_ms[p.thread_ms.size() / 2],
                p.thread_ms[p.thread_ms.size() * 99 / 100], p.wall_ms / n, gpu, double(p.allocations) / n, double(p.bytes) / n);
  }
  std::printf("gfx_resolve_bench: %-24s %u of %u texels differ\n", c.name, wrong, compared);
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  vk::Device device;
  vk::DeviceOptions options;
  uint32_t resolves = 8;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--bench") && i + 1 < argc) resolves = uint32_t(std::max(4, std::atoi(argv[++i])));
    else options.prefer = argv[i];
  }
  if (!device.Create(options)) {
    std::printf("gfx_resolve_bench: skipped (%s)\n", device.error().c_str());
    return 0;
  }
  const float corners[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
  for (uint32_t i = 0; i < 4; ++i) {
    const float vertex[4] = {corners[i][0], corners[i][1], 0.5f, 1};
    for (uint32_t k = 0; k < 4; ++k) SetBig(kVertices + 16 * i + 4 * k, Bits(vertex[k]));
  }
  std::printf("gfx_resolve_bench: %s, %u resolves a case and path\n", device.properties().deviceName, std::max(1u, resolves / 4) * 4);
  for (const Case& c : kCases) RunCase(device, c, resolves);
  std::printf("gfx_resolve_bench: %d failures\n", g_failures);
  return g_failures ? 1 : 0;
}
