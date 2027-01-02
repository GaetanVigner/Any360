// End to end on a real driver: PM4 written by hand (no game data) runs through the command processor, whose draws
// the Vulkan renderer turns into host draws with translated shaders, vertices fetched from guest memory, constants
// from the register file and indices by DMA; the render state comes from the registers. Each scenario clears the
// targets, runs its packets and checks the pixels it read back. Skipped without a Vulkan 1.3 device.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <cstdlib>
#include <cstdio>
#include <map>
#include <memory>
#include <cstring>
#include <filesystem>
#include <chrono>
#include <new>
#include <random>
#include <set>
#include <functional>
#include <string>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <tuple>
#include <vector>

#include "any360/gfx/async_renderer.h"
#include "any360/gfx/capture.h"
#include "any360/gfx/command_processor.h"
#include "any360/gfx/vulkan/renderer.h"
#include "any360/sys/alloc_meter.h"
#include "any360/sys/graphics.h"
#include "fsr1_reference.h"
#include "ucode_encode.h"

// After Any360's headers: windows.h's macros (Yield) would rename their functions.
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#undef near  // minwindef.h's, empty: the tests' own names
#undef far
#else
#include <unistd.h>
#endif

namespace {

// The process's committed private memory (Windows) or resident set (elsewhere), in bytes.
uint64_t ProcessBytes() {
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS_EX counters{};
  counters.cb = sizeof(counters);
  if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) {
    return 0;
  }
  return counters.PrivateUsage;
#else
  long pages = 0, resident = 0;
  if (FILE* f = std::fopen("/proc/self/statm", "r")) {
    if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
    std::fclose(f);
  }
  return uint64_t(resident) * uint64_t(sysconf(_SC_PAGESIZE));
#endif
}

using namespace any360::gfx;
using pm4::Type0;
using pm4::Type3;
namespace t = any360::gfx::test;
namespace uc = rex::graphics::ucode;

int g_failures = 0;
#define CHECK(condition)                                                  \
  do {                                                                    \
    if (!(condition)) {                                                   \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);         \
      ++g_failures;                                                       \
    }                                                                     \
  } while (0)

constexpr uint32_t kMemory = 0x600000, kRing = 0x10000, kVertices = 0x40000, kIndices = 0x48000, kSize = 64;
// Guest memory: page-aligned so the renderer can import it in place (--copy shifts it off alignment, so the
// renderer takes its copying path instead).
uint8_t* const g_storage = [] {
  auto* p = static_cast<uint8_t*>(::operator new(kMemory + 64, std::align_val_t(65536)));
  std::memset(p, 0, kMemory + 64);
  return p;
}();
uint8_t* g_memory = g_storage;
// --capture PATH: the capture scenario's file is kept there (for gfx_replay) instead of deleted.
std::string g_capture;

// Register indices the scenarios write.
constexpr uint32_t kRbDepthControl = 0x2200, kRbBlendControl0 = 0x2201, kRbColorMask = 0x2104,
                   kRbStencilRefMask = 0x210D, kPaSuScModeCntl = 0x2205, kPaScWindowScissorTl = 0x2081,
                   kPaScWindowScissorBr = 0x2082;
// Xenos primitive types.
constexpr uint32_t kTriangleList = 4, kTriangleStrip = 6;

void SetBig(uint32_t address, uint32_t value) {
  value = std::byteswap(value);
  std::memcpy(g_memory + address, &value, 4);
}
uint32_t Bits(float f) { return std::bit_cast<uint32_t>(f); }
uint32_t Rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return a << 24 | b << 16 | g << 8 | r; }

// Vertex sets (float4 each, big-endian), set k at kVertices + 0x100 * k: a quad in strip order (lower-left,
// lower-right, upper-left, upper-right) at depth z; the lower-left triangle is its first three vertices.
void WriteQuad(uint32_t set, float z) {
  const float v[4][4] = {{-1, -1, z, 1}, {1, -1, z, 1}, {-1, 1, z, 1}, {1, 1, z, 1}};
  for (uint32_t i = 0; i < 4; ++i) {
    for (uint32_t c = 0; c < 4; ++c) SetBig(kVertices + 0x100 * set + 16 * i + 4 * c, Bits(v[i][c]));
  }
}

struct Scene {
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
  // Pixel shader c0 is float constant 256: dword 1024 of the ALU constants.
  void Color(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(r / 255.0f), Bits(g / 255.0f), Bits(b / 255.0f), Bits(a / 255.0f)});
  }
  void Vertices(uint32_t set) { Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0x100 * set) | 3, 2u | 16u << 2}); }
  void DrawAuto(uint32_t primitive, uint32_t count) { Put({Type3(pm4::DRAW_INDX_2, 1), count << 16 | 2u << 6 | primitive}); }
  void DrawIndexed16(uint32_t primitive, uint32_t count) {
    Put({Type3(pm4::DRAW_INDX, 4), 0, count << 16 | 0u << 6 | primitive, kIndices, 1u << 30 | count});
  }
  // The state every scenario starts from: colour+depth, a D3D viewport over the target (y up, W as is), the full
  // target as screen and window scissor, no depth, stencil or blending, all colour written, no culling.
  void Defaults() {
    // Surfaces: pitch 64, colour 0 at EDRAM tile 0 (k_8_8_8_8), depth at tile 1024 (D24S8).
    Put({Type0(0x2000, 3), kSize, 0u << 16 | 0, 0u << 16 | 1024});
    Reg(0x2208, 4);
    // Indices: the full range (VGT_MAX_VTX_INDX, VGT_MIN_VTX_INDX), no offset, no primitive reset.
    Put({Type0(0x2100, 4), 0xFFFFFF, 0, 0, 0});
    Reg(0x2206, 0x3F | 1u << 10);
    Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(kSize) / 2.0f), Bits(kSize / 2.0f), Bits(1), Bits(0)});
    Put({Type0(0x200E, 2), 0, kSize << 16 | kSize});
    Put({Type0(0x2080, 3), 0, 0, kSize << 16 | kSize});
    Reg(kRbDepthControl, 0);
    Reg(kRbBlendControl0, 0x00010001);
    Put({Type0(0x2209, 3), 0x00010001, 0x00010001, 0x00010001});  // RB_BLENDCONTROL1-3: 0 would blend ZERO + ZERO
    Reg(kRbColorMask, 0xF);
    Reg(kPaSuScModeCntl, 0);
  }
  void Run() {
    cp.WriteRegister(reg::CP_RB_WPTR, write);
    CHECK(cp.Execute());
  }
};

struct Pixels {
  std::vector<uint32_t> data;
  uint32_t At(uint32_t x, uint32_t y) const { return data[y * kSize + x]; }
  uint32_t Count(uint32_t color) const {
    uint32_t n = 0;
    for (uint32_t p : data) n += p == color;
    return n;
  }
};

const uint32_t kBlack = Rgba(0, 0, 0, 255);
// The pixels the lower-left triangle covers (centres strictly below the anti-diagonal; the diagonal itself goes to
// one side or the other by the rasterization rules).
bool LowerLeft(uint32_t x, uint32_t y) { return x + (kSize - 1 - y) < kSize - 1; }
bool OnDiagonal(uint32_t x, uint32_t y) { return x + (kSize - 1 - y) == kSize - 1; }

// A device without some sampled formats (Mesa ANV has no A4B4G4R4): the texture cache asks before it creates an
// image. Formats the hook denies report no features; every image created is counted by format.
vk::Functions g_real_fn;
uint32_t g_denied_images = 0;
bool Denied(VkFormat format) { return format == VK_FORMAT_R8G8_UNORM || format == VK_FORMAT_A4B4G4R4_UNORM_PACK16; }
VKAPI_ATTR void VKAPI_CALL DenyFormat(VkPhysicalDevice physical, VkFormat format, VkFormatProperties* props) {
  g_real_fn.vkGetPhysicalDeviceFormatProperties(physical, format, props);
  if (Denied(format)) *props = {};
}
VKAPI_ATTR VkResult VKAPI_CALL CountImage(VkDevice device, const VkImageCreateInfo* info, const VkAllocationCallbacks* a,
                                          VkImage* image) {
  g_denied_images += Denied(info->format);
  return g_real_fn.vkCreateImage(device, info, a, image);
}

void TestUnsampleableFormats(vk::Device& device) {
  vk::Functions& f = device.mutable_fn_for_tests();
  g_real_fn = f;
  f.vkGetPhysicalDeviceFormatProperties = DenyFormat;
  f.vkCreateImage = CountImage;
  {
    vk::TextureCache cache(device, g_memory, kMemory);
    // A linear 32x32 texture at 0x180000 in `format`, 16-bit units swapped 8-in-16.
    auto fetch = [](uint32_t format, uint32_t (&d)[6]) {
      d[0] = 2u | 1u << 22;
      d[1] = format | 1u << 6 | 0x180000;
      d[2] = 31u | 31u << 13;
      d[3] = (0u | 1u << 3 | 2u << 6 | 3u << 9) << 1;
      d[4] = 0;
      d[5] = 1u << 9;
    };
    uint32_t d[6];
    std::string error;
    fetch(10, d);  // k_8_8: R8G8_UNORM, denied
    const VkImageView refused = cache.View(d, vk::TextureCache::ViewType::k2DArray, error);
    std::printf("gfx_render_tests: k_8_8 on a device without R8G8_UNORM: %s, %u images in it (%s)\n",
                refused ? "viewed" : "refused", g_denied_images, error.c_str());
    CHECK(!refused && g_denied_images == 0 && error.find("not sampleable") != std::string::npos);
    fetch(15, d);  // k_4_4_4_4 on a device without A4B4G4R4
    error.clear();
    const VkImageView view = cache.View(d, vk::TextureCache::ViewType::k2DArray, error);
    std::printf("gfx_render_tests: k_4_4_4_4 on a device without A4B4G4R4: %s, %u images in it%s%s\n",
                view ? "viewed" : "refused", g_denied_images, error.empty() ? "" : ": ", error.c_str());
    CHECK(view && g_denied_images == 0);
  }
  f = g_real_fn;
}

// Memory refused by the driver (a process at its limit, a full card): the texture is refused, each time it is asked for,
// nothing of it kept (an image without memory, once copied into, is a fault inside the driver), and it is made once
// there is memory again. What is held is counted by place, and what was freed no longer counts.
void TestMemoryRefused(vk::Device& device) {
  const auto total = [] {
    const vk::GpuMemoryHeld held = vk::HeldGpuMemory();
    return held.host_bytes + held.video_bytes;
  };
  const uint64_t before = total();
  {
    vk::Buffer buffer;
    CHECK(vk::CreateBuffer(device, 1 << 20, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, buffer));
    const vk::GpuMemoryHeld held = vk::HeldGpuMemory();
    uint64_t here = 0, sum = 0;
    for (const vk::GpuMemoryPlace& place : held.places) {
      sum += place.bytes;
      if (place.host_visible && !place.where.rfind("gfx_render_tests.cpp:", 0)) here += place.bytes;
    }
    CHECK(here >= (1 << 20) && sum == held.host_bytes + held.video_bytes && total() - before == here);
    const uint64_t refused = held.refused;
    vk::SetGpuMemoryLimit(total());
    vk::Buffer none;
    vk::Image no_image;
    CHECK(!vk::CreateBuffer(device, 1 << 20, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, none));
    CHECK(!none.buffer && !none.memory && !none.size);
    CHECK(!vk::CreateImage2D(device, 64, 64, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT, no_image));
    CHECK(!no_image.image && !no_image.memory && !no_image.view);
    CHECK(vk::HeldGpuMemory().refused == refused + 2 && !vk::HeldGpuMemory().last_refused.rfind("gfx_render_tests.cpp:", 0));
    {
      vk::TextureCache cache(device, g_memory, kMemory);
      const uint32_t d[6] = {2u | 1u << 22, 6u | 2u << 6 | 0x180000, 31u | 31u << 13, (0u | 1u << 3 | 2u << 6 | 3u << 9) << 1, 0, 1u << 9};
      const uint64_t held_before = total();
      for (int i = 0; i < 3; ++i) {
        std::string error;
        CHECK(!cache.View(d, vk::TextureCache::ViewType::k2DArray, error) && error == "texture memory");
      }
      CHECK(total() == held_before);
      vk::SetGpuMemoryLimit(0);
      std::string error;
      CHECK(cache.View(d, vk::TextureCache::ViewType::k2DArray, error) && error.empty() && total() > held_before);
    }
    vk::SetGpuMemoryLimit(0);
    vk::DestroyBuffer(device, buffer);
  }
  CHECK(total() == before);
}

// A small resolve and then WAIT_UNTIL (idle and clean): kSize x kSize of (x, y) in a colour target's format at `resolved`.
struct SmallResolve {
  const char* name;
  uint32_t target, dest, endian;
  float x, y;
  void Put(Scene& s, uint32_t resolved, uint32_t wait = 1u << 17) const {
    constexpr uint32_t rectangle = kVertices + 0x800;
    const float corners[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
    for (uint32_t i = 0; i < 3; ++i) {
      for (uint32_t c = 0; c < 2; ++c) SetBig(rectangle + 8 * i + 4 * c, Bits(corners[i][c]));
    }
    s.Defaults();
    s.Reg(0x2001, target << 16 | 1536);
    s.Vertices(0);
    s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(x), Bits(y), Bits(0.0f), Bits(1.0f)});
    s.DrawAuto(kTriangleStrip, 4);
    s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rectangle | 3, 2u | 6u << 2});
    s.Put({Type0(0x2318, 4), 0u, resolved, kSize | kSize << 16, endian | dest << 7});
    s.Reg(0x2208, 6);
    s.DrawAuto(8, 3);
    s.Reg(0x2208, 4);
    s.Reg(reg::WAIT_UNTIL, wait);
  }
};

// The counts of SetCountWaits, the batches held 200 ms after their submission: a request with a small k_32_FLOAT resolve on
// its way, the interrupt and memory write given at once early, the fence behind the batch not; once it has landed, none; a
// k_16_16_FLOAT resolve kept on the GPU; no resolve; the report's line. Straight and through the asynchronous renderer.
void TestCountWaits(vk::Device& device) {
  const SmallResolve written{"k_32_FLOAT", 14, 36, 2, -1234.5f, 0.0f}, kept{"k_16_16_FLOAT", 6, 31, 1, 1.5f, -0.25f};
  for (const bool threaded : {false, true}) {
    std::memset(g_memory, 0, kMemory);
    vk::VulkanRenderer renderer(device, g_memory, kMemory);
    CHECK(renderer.Initialize());
    renderer.SetFencesWhenCaptured(false);
    renderer.SetCountWaits(true);
    CommandProcessor cp(g_memory);
    std::unique_ptr<AsyncRenderer> async;
    if (threaded) async = std::make_unique<AsyncRenderer>(cp, renderer);
    cp.SetRenderer(threaded ? static_cast<Renderer*>(async.get()) : &renderer);
    cp.SetWritesAfterDraws(false);
    cp.SetCountWaits(true);
    cp.SetInterruptHandler([](uint32_t, uint32_t) {});
    cp.InitializeRingBuffer({}, kRing, 12);
    Scene s{cp};
    WriteQuad(0, 0.5f);
    s.Shader(0, t::BuildFetchPositionShader());
    s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
    renderer.SetCompletionDelay(std::chrono::milliseconds(200));
    const auto signals = [&] {
      s.Put({Type3(pm4::MEM_WRITE, 2), 0xD0000 | 2, 0x600D, Type3(pm4::INTERRUPT, 1), 4, Type3(pm4::INTERRUPT, 1), 4});
      s.Put({Type3(pm4::EVENT_WRITE_SHD, 3), 0x14, 0xD0004 | 2, 0xF00D});
      s.Run();
    };
    const auto land = [&] {
      if (async) async->Drain();
      renderer.Flush();
      renderer.WaitIdle();
    };
    const vk::RendererStats start = renderer.stats();
    written.Put(s, 0xE0000);
    signals();
    land();
    s.Reg(reg::WAIT_UNTIL, 1u << 17);  // landed
    signals();
    land();
    const vk::RendererStats first = renderer.stats();
    CHECK(first.wait_until[0].value == 1u << 17 && first.wait_until[0].count == 2);
    CHECK(first.wait_until[0].on_its_way == 1 && first.wait_until[0].kept == 0);
    CHECK(first.early_signals[0] == 1 && first.early_signals[1] == 1 && first.early_signals[2] == 0);
    CHECK(first.kept_signals[0] == 0 && first.kept_signals[1] == 0 && first.kept_signals[2] == 0);
    kept.Put(s, 0xE8000, 1u << 17 | 1u << 15);
    signals();
    signals();  // counted once
    land();
    s.Reg(reg::WAIT_UNTIL, 1u << 17);  // none since
    signals();
    land();
    const vk::RendererStats second = renderer.stats();
    CHECK(second.wait_until[1].value == (1u << 17 | 1u << 15) && second.wait_until[1].count == 1);
    CHECK(second.wait_until[1].on_its_way == 0 && second.wait_until[1].kept == 1);
    CHECK(second.wait_until[0].count == 3 && second.wait_until[0].on_its_way == 1 && second.wait_until[0].kept == 0);
    for (uint32_t k = 0; k < 3; ++k) CHECK(second.kept_signals[k] == 1 && second.early_signals[k] == first.early_signals[k]);
    for (uint32_t i = 0; i < 9; ++i) s.Reg(reg::WAIT_UNTIL, 1u << i);  // more values than are kept apart
    s.Run();
    land();
    const vk::RendererStats third = renderer.stats();
    CHECK(third.wait_until[6].value == 1u << 4 && third.wait_until[7].count == 4);
    const std::string line = vk::WaitUntilReport(first, start, 1.0);
    std::printf("gfx_render_tests: %s: %s\n", threaded ? "asynchronous" : "straight", line.c_str());
    CHECK(line.find("00020000 2.00 (small resolve on its way 1.00, kept on the GPU 0.00)") != std::string::npos);
    CHECK(line.find("interrupt 1.00 / 0.00, memory write 1.00 / 0.00, fence 0.00 / 0.00") != std::string::npos);
    CHECK(vk::WaitUntilReport(first, first, 1.0).ends_with(" none"));
    CHECK(renderer.stats().failed == 0 && renderer.stats().skipped == 0);
    cp.SetRenderer(nullptr);
  }
  std::memset(g_memory, 0, kMemory);
}

// A small resolve on its way, the stream's wait for the 3D engine (WAIT_UNTIL, idle and clean), then a memory write, an
// interrupt and a fence, as Far Cry 3's callback: its texels are in guest memory when the interrupt comes and when the
// fence is seen, the batch held 200 ms after its submission (SetCompletionDelay). Without SetWaitUntilIdle they are not
// there at the interrupt; with SetCountWaits the log says so, without it nothing is followed. k_32_FLOAT is written back either way; k_16_16_FLOAT and k_16_16 only with
// SetSmallCopiesWritten. Straight and through the asynchronous renderer.
void TestWaitUntilIdle(vk::Device& device) {
  enum Mode { kOff, kCounted, kKept };
  static const char* const kModes[] = {"off", "counted", "the wait kept"};
  struct Format {
    SmallResolve resolve;
    uint32_t word;
  };
  const Format formats[] = {{{"k_32_FLOAT", 14, 36, 2, -1234.5f, 0.0f}, Bits(-1234.5f)},
                            {{"k_16_16_FLOAT", 6, 31, 1, 1.5f, -0.25f}, 0x3E00B400u},
                            {{"k_16_16", 4, 25, 1, 32.0f, -32.0f}, 0x7FFF8001u}};
  for (const bool threaded : {false, true}) {
    std::memset(g_memory, 0, kMemory);
    std::mutex log_mutex;
    std::vector<std::string> log;
    vk::VulkanRenderer renderer(device, g_memory, kMemory);
    CHECK(renderer.Initialize());
    renderer.SetStallLog([&](const std::string& line) {
      std::lock_guard lock(log_mutex);
      log.push_back(line);
    });
    CommandProcessor cp(g_memory);
    std::unique_ptr<AsyncRenderer> async;
    if (threaded) async = std::make_unique<AsyncRenderer>(cp, renderer);
    cp.SetRenderer(threaded ? static_cast<Renderer*>(async.get()) : &renderer);
    cp.SetWritesAfterDraws(false);
    cp.InitializeRingBuffer({}, kRing, 12);
    Scene s{cp};
    WriteQuad(0, 0.5f);
    s.Shader(0, t::BuildFetchPositionShader());
    s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
    renderer.SetCompletionDelay(std::chrono::milliseconds(200));
    uint32_t number = 0;
    for (const Format& format : formats) {
      for (const Mode mode : {kOff, kCounted, kKept}) {
        const bool on = mode == kKept;
        const uint32_t resolved = 0xE0000 + 0x8000 * number, marker = 0xD0000 + 16 * number, fence = marker + 4;
        ++number;
        std::memset(g_memory + resolved, 0xCD, kSize * kSize * 4);
        cp.SetWaitUntilIdle(on);
        renderer.SetSmallCopiesWritten(on);
        cp.SetCountWaits(mode == kCounted);
        renderer.SetCountWaits(mode == kCounted);
        const uint32_t held_before = renderer.stats().signals_held;
        const auto wrong = [&] {
          uint32_t n = 0;
          for (uint32_t y = 0; y < kSize; ++y) {
            for (uint32_t x = 0; x < kSize; ++x) {
              const uint8_t* p = g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2);
              n += (uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]) != format.word;
            }
          }
          return n;
        };
        const auto load = [&](uint32_t address) {
          return std::byteswap(std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(g_memory + address)).load());
        };
        std::atomic<uint32_t> interrupts{0}, at_interrupt{0}, marked{0};
        cp.SetInterruptHandler([&](uint32_t, uint32_t) {
          at_interrupt = wrong();
          marked = load(marker) == 0x600D;
          ++interrupts;
        });
        format.resolve.Put(s, resolved, reg::WAIT_UNTIL_3D_IDLECLEAN);
        s.Put({Type3(pm4::MEM_WRITE, 2), marker | 2, 0x600D, Type3(pm4::INTERRUPT, 1), 4});
        s.Put({Type3(pm4::EVENT_WRITE_SHD, 3), 0x14, fence | 2, 0xF00D});
        s.Run();
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while ((load(fence) != 0xF00D || !interrupts) && std::chrono::steady_clock::now() < limit) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const uint32_t at_fence = wrong();
        CHECK(load(fence) == 0xF00D && interrupts == 1 && marked == 1);
        if (async) async->Drain();
        renderer.WaitIdle();
        const uint32_t at_end = wrong();
        const uint32_t held = renderer.stats().signals_held - held_before;
        uint32_t told = 0;
        {
          char address[48];
          std::snprintf(address, sizeof(address), "format %u at %08X:", format.resolve.dest, resolved);
          std::lock_guard lock(log_mutex);
          for (const std::string& line : log) told += line.find("small resolve 64x64") != std::string::npos &&
                                                      line.find(address) != std::string::npos;
        }
        std::printf("gfx_render_tests: small %s resolve, %s, %s: %u wrong texels at the interrupt, %u at the fence, "
                    "%u at the end, %u signals held, %u lines in the log\n", format.resolve.name,
                    threaded ? "asynchronous" : "straight", kModes[mode], at_interrupt.load(), at_fence, at_end, held, told);
        if (on) {
          CHECK(at_interrupt == 0 && at_fence == 0 && at_end == 0 && told == 0 && held > 0);
        } else {
          CHECK(at_interrupt == kSize * kSize && told == (mode == kCounted ? 1u : 0u) && held == 0);
          CHECK(at_end == (format.resolve.dest == 36 ? 0 : kSize * kSize));
        }
      }
    }
    CHECK(renderer.stats().failed == 0 && renderer.stats().skipped == 0);
    renderer.SetCompletionDelay(std::chrono::milliseconds(0));
    cp.SetInterruptHandler([](uint32_t, uint32_t) {});
    cp.SetRenderer(nullptr);
  }
  std::memset(g_memory, 0, kMemory);
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // the lines so far survive a crash
  // Recording threads by the processors the process may run on: two from 2 to 11 (the small profile, a Steam Deck),
  // four from 12, none on one.
  CHECK(vk::VulkanRenderer::AutoRecordThreads(1) == 0 && vk::VulkanRenderer::AutoRecordThreads(2) == 2);
  CHECK(vk::VulkanRenderer::AutoRecordThreads(8) == 2 && vk::VulkanRenderer::AutoRecordThreads(11) == 2);
  CHECK(vk::VulkanRenderer::AutoRecordThreads(12) == 4 && vk::VulkanRenderer::AutoRecordThreads(16) == 4);
  vk::Device device;
  vk::DeviceOptions options;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--copy")) g_memory = g_storage + 64;
    else if (!std::strcmp(argv[i], "--capture") && i + 1 < argc) g_capture = argv[++i];
    else options.prefer = argv[i];
  }
  if (!device.Create(options)) {
    std::printf("gfx_render_tests: skipped (%s)\n", device.error().c_str());
    return 0;
  }
  TestUnsampleableFormats(device);
  TestMemoryRefused(device);
  TestCountWaits(device);
  TestWaitUntilIdle(device);
  vk::VulkanRenderer renderer(device, g_memory, kMemory);
  CHECK(renderer.Initialize());
  // A lost device's fault (its address and the allocation it is in or near, ANY360_GPU_CHECKPOINTS=1 for the names)
  // and the checkpoints passed, in the output.
  renderer.SetStallLog([](const std::string& line) {
    std::printf("gfx_render_tests: %s\n", line.c_str());
    std::fflush(stdout);
  });
  // After a failed read-back: a GPU that no longer runs an empty submission (a lost device: vkQueueWaitIdle may still
  // say VK_SUCCESS on AMD) ends the run at once, as the next draws would wait on it forever.
  auto stop_if_lost = [&](const std::string& what) {
    if (device.Submit([](VkCommandBuffer) {})) return;
    std::printf("gfx_render_tests: %s: the GPU no longer runs submissions, the device lost (%s); stopped\n", what.c_str(),
                renderer.last_error().c_str());
    std::fflush(stdout);
    std::_Exit(1);
  };
  const vk::SurfaceKey color0{0, kSize, 0, 0}, depth{1024, kSize, 0, 1};
  auto read = [&](const vk::SurfaceKey& key) {
    Pixels p;
    std::vector<uint8_t> bytes;
    CHECK(renderer.ReadBack(key, kSize, kSize, bytes));
    p.data.assign(kSize * kSize, 0);
    if (bytes.size() == kSize * kSize * 4) std::memcpy(p.data.data(), bytes.data(), bytes.size());
    return p;
  };
  CommandProcessor cp(g_memory);
  cp.SetRenderer(&renderer);
  cp.InitializeRingBuffer({}, kRing, 12);  // 32 KB: 8192 dwords
  Scene s{cp};

  WriteQuad(0, 0.5f);
  WriteQuad(1, 0.75f);
  WriteQuad(2, 0.25f);
  const uint16_t indices[3] = {1, 3, 2};  // the upper-right triangle of a quad
  for (uint32_t i = 0; i < 3; ++i) {
    const uint16_t big = uint16_t(indices[i] << 8 | indices[i] >> 8);
    std::memcpy(g_memory + kIndices + 2 * i, &big, 2);
  }
  s.Shader(0, t::BuildFetchPositionShader());
  s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));

  const float black[4] = {0, 0, 0, 1};
  auto scenario = [&](const char* name, const float* clear, const std::function<void()>& packets) {
    const uint32_t failed_before = renderer.stats().failed;
    CHECK(renderer.ClearColor(color0, clear ? clear : black));
    CHECK(renderer.ClearDepthStencil(depth, 1.0f, 0));
    s.Defaults();
    packets();
    s.Run();
    if (renderer.stats().failed != failed_before) std::printf("gfx_render_tests: %s: %s\n", name, renderer.last_error().c_str());
    Pixels p = read(color0);
    return p;
  };

  // Two triangles: the lower-left auto-indexed, the upper-right by DMA with 16-bit indices swapped 8-in-16.
  {
    const uint32_t a = Rgba(51, 102, 153, 255), b = Rgba(204, 51, 102, 255);
    Pixels p = scenario("triangles", nullptr, [&] {
      s.Vertices(0);
      s.Color(51, 102, 153, 255);
      s.DrawAuto(kTriangleList, 3);
      s.Color(204, 51, 102, 255);
      s.DrawIndexed16(kTriangleList, 3);
    });
    CHECK(p.At(4, 59) == a && p.At(59, 4) == b && p.Count(a) + p.Count(b) == kSize * kSize);
    std::printf("gfx_render_tests: triangles %u + %u pixels\n", p.Count(a), p.Count(b));
  }
  // The batch rings start small and grow: 12 draws of 65535 DMA indices (128 KB each, the upper-right triangle over
  // and over) need more than a batch's first index ring (1 MB). The ring grows, every draw lands, nothing fails.
  {
    constexpr uint32_t kCount = 65535;
    for (uint32_t i = 0; i < kCount; ++i) {
      const uint16_t big = uint16_t(indices[i % 3] << 8 | indices[i % 3] >> 8);
      std::memcpy(g_memory + kIndices + 2 * i, &big, 2);
    }
    const uint32_t color = Rgba(90, 160, 20, 255), growths_before = renderer.stats().ring_growths;
    const uint32_t failed_before = renderer.stats().failed;
    Pixels p = scenario("ring growth", nullptr, [&] {
      s.Vertices(0);
      s.Color(90, 160, 20, 255);
      for (int d = 0; d < 12; ++d) s.DrawIndexed16(kTriangleList, kCount);
    });
    const uint32_t growths = renderer.stats().ring_growths - growths_before;
    std::printf("gfx_render_tests: ring growth: %u growths, %u of %u pixels\n", growths, p.Count(color), kSize * kSize / 2);
    CHECK(growths > 0 && renderer.stats().failed == failed_before);
    CHECK(p.At(59, 4) == color && p.At(4, 59) == kBlack);
    // The indices as the later scenarios expect them: the first three, zero after.
    std::memset(g_memory + kIndices + 6, 0, 2 * kCount - 6);
  }
  // Primitive reset and index offset: a triangle strip of DMA indices {0, 1, 2, reset, 1, 3, 2} with reset index
  // 0x1234 (PA_SU_SC_MODE_CNTL multi_prim_ib_ena) is the two triangles of a quad; the vertex fetch constant points
  // at vertex set 5 (all zero: nothing would be drawn) and VGT_INDX_OFFSET 16 moves the indices to set 6's quad
  // (indices are 24-bit: the offset cannot reach below the fetch constant's base).
  {
    const uint32_t strip_indices = kIndices + 0x100;
    WriteQuad(6, 0.5f);
    const uint16_t strip[7] = {0, 1, 2, 0x1234, 1, 3, 2};
    for (uint32_t i = 0; i < 7; ++i) {
      const uint16_t big = uint16_t(strip[i] << 8 | strip[i] >> 8);
      std::memcpy(g_memory + strip_indices + 2 * i, &big, 2);
    }
    const uint32_t color = Rgba(10, 200, 30, 255);
    Pixels p = scenario("primitive reset", nullptr, [&] {
      s.Reg(kPaSuScModeCntl, 1u << 21);
      s.Reg(0x2103, 0x1234);           // VGT_MULTI_PRIM_IB_RESET_INDX
      s.Reg(0x2102, 16);               // VGT_INDX_OFFSET
      s.Vertices(5);
      s.Color(10, 200, 30, 255);
      s.Put({Type3(pm4::DRAW_INDX, 4), 0, 7u << 16 | 0u << 6 | kTriangleStrip, strip_indices, 1u << 30 | 7u});
      s.Put({Type0(0x2102, 2), 0, 0});
    });
    std::printf("gfx_render_tests: primitive reset and index offset: %u of %u pixels\n", p.Count(color), kSize * kSize);
    CHECK(p.Count(color) == kSize * kSize);
  }
  // Immediate indices (source select 1: the indices in the packet after the initiator, two 16-bit ones a dword, the
  // first in the low half): DRAW_INDX_2 with 16-bit {1, 3, 2} draws the upper-right triangle; with 32-bit {0, 1, 3, 2}
  // as a quad list, the whole quad; DRAW_INDX with the strip {0, 1, 2, reset, 1, 3, 2} and reset index 0x1234, the
  // quad's two triangles.
  {
    const uint32_t color = Rgba(120, 30, 210, 255);
    uint32_t lit[3] = {};
    Pixels p = scenario("immediate indices 16-bit", nullptr, [&] {
      s.Vertices(0);
      s.Color(120, 30, 210, 255);
      s.Put({Type3(pm4::DRAW_INDX_2, 3), 3u << 16 | 1u << 6 | kTriangleList, 3u << 16 | 1u, 2u});
    });
    lit[0] = p.Count(color);
    // Read high half first, the indices would be {3, 1, 0}: the lower-right triangle, without pixel (4, 4).
    CHECK(p.At(59, 4) == color && p.At(4, 4) == color && p.At(4, 59) == kBlack);
    p = scenario("immediate indices 32-bit", nullptr, [&] {
      s.Vertices(0);
      s.Color(120, 30, 210, 255);
      s.Put({Type3(pm4::DRAW_INDX_2, 5), 4u << 16 | 1u << 11 | 1u << 6 | 13u, 0u, 1u, 3u, 2u});
    });
    lit[1] = p.Count(color);
    p = scenario("immediate indices with reset", nullptr, [&] {
      s.Reg(kPaSuScModeCntl, 1u << 21);
      s.Reg(0x2103, 0x1234);
      s.Vertices(0);
      s.Color(120, 30, 210, 255);
      s.Put({Type3(pm4::DRAW_INDX, 6), 0, 7u << 16 | 1u << 6 | kTriangleStrip, 1u << 16 | 0u, 0x1234u << 16 | 2u,
             3u << 16 | 1u, 2u});
    });
    lit[2] = p.Count(color);
    std::printf("gfx_render_tests: immediate indices: 16-bit triangle %u, 32-bit quad %u, strip with reset %u pixels\n",
                lit[0], lit[1], lit[2]);
    CHECK(lit[0] > kSize * kSize / 2 - kSize && lit[0] < kSize * kSize / 2 + kSize && lit[1] == kSize * kSize &&
          lit[2] == kSize * kSize);
  }
  // A rectangle list (three corners; the vertex shader makes the fourth) and a quad list (corners in order around
  // the quad, drawn as two triangles), each auto-indexed over the full target.
  {
    const float perimeter[4][4] = {{-1, -1, 0.5f, 1}, {1, -1, 0.5f, 1}, {1, 1, 0.5f, 1}, {-1, 1, 0.5f, 1}};
    for (uint32_t i = 0; i < 4; ++i) {
      for (uint32_t j = 0; j < 4; ++j) SetBig(kVertices + 0x700 + 16 * i + 4 * j, Bits(perimeter[i][j]));
    }
    const uint32_t color = Rgba(90, 20, 220, 255);
    Pixels p = scenario("rectangle list", nullptr, [&] {
      s.Vertices(0);
      s.Color(90, 20, 220, 255);
      s.DrawAuto(8, 3);
    });
    std::printf("gfx_render_tests: rectangle list: %u of %u pixels\n", p.Count(color), kSize * kSize);
    CHECK(p.Count(color) == kSize * kSize);
    p = scenario("quad list", nullptr, [&] {
      s.Vertices(7);
      s.Color(90, 20, 220, 255);
      s.DrawAuto(13, 4);
    });
    std::printf("gfx_render_tests: quad list: %u of %u pixels\n", p.Count(color), kSize * kSize);
    CHECK(p.Count(color) == kSize * kSize);
  }
  // Tessellation (VGT_OUTPUT_PATH_CNTL path_select 1, VGT_HOS_CNTL tess_mode, VGT_HOS_MAX/MIN_TESS_LEVEL): the vertex
  // shader runs on the domain points. It places a domain point (u, v) at x = 2u - 1, y = 8u(1 - u)v - 1 and adds the
  // vertex its control point or patch index fetches: (0, 0, 0.5, 1) at index 5, zero elsewhere (w 0: nothing drawn).
  // A patch's corners all land on y = -1: drawn without tessellation it covers nothing. The quad domain is a lens under
  // the parabola y = 8u(1 - u) - 1 (apex (0, 1)), drawn as the polyline of its top edge's segments; the triangle domain
  // (v <= 1 - u) the area under y = 8u(1 - u)^2 - 1.
  {
    const uint32_t elements = kVertices + 0x5000, tess_indices = kIndices + 0x600;
    for (uint32_t i = 0; i < 8; ++i) {
      for (uint32_t c = 0; c < 4; ++c) SetBig(elements + 16 * i + 4 * c, Bits(i == 5 ? (c == 2 ? 0.5f : c == 3 ? 1.0f : 0.0f) : 0.0f));
    }
    // r0.[u] and r0.[v]: the domain location's components; the index fetched from r[index_reg].[index_comp].
    auto lens_shader = [](uint32_t u, uint32_t v, uint32_t index_reg, uint32_t index_comp) {
      using V = uc::AluVectorOpcode;
      auto all = [](uint32_t comp) {
        uint32_t s = 0;
        for (uint32_t i = 0; i < 4; ++i) s |= ((comp - i) & 3) << (2 * i);
        return s;
      };
      std::vector<uint32_t> code;
      t::PushVertexFetch(code, 4, index_reg, 0, rex::graphics::xenos::VertexFormat::k_32_32_32_32_FLOAT, 4, 0);
      code[code.size() - 3] |= index_comp << 30;
      const t::AluOperand r0{0, true}, r2{2, true}, r4{4, true}, r5{5, true}, r6{6, true};
      t::Alu a;
      a.vector = V::kMad, a.vector_mask = 0xF, a.dest = 2, a.src1 = r0, a.src2 = {0, false}, a.src3 = {1, false};
      t::PushAlu(code, a);  // r2 = 1 - r0
      a = {};
      a.vector = V::kMul, a.vector_mask = 0xF, a.dest = 2, a.src1 = r0, a.src2 = r2;
      t::PushAlu(code, a);  // r2 = r0 (1 - r0)
      a = {};
      a.vector = V::kMul, a.vector_mask = 0b0010, a.dest = 6, a.src1 = r2, a.src2 = r0;
      a.src1_swizzle = all(u), a.src2_swizzle = all(v);
      t::PushAlu(code, a);  // r6.y = u (1 - u) v
      a = {};
      a.vector = V::kMax, a.vector_mask = 0b0001, a.dest = 6, a.src1 = r0, a.src2 = r0;
      a.src1_swizzle = all(u), a.src2_swizzle = all(u);
      t::PushAlu(code, a);  // r6.x = u
      a = {};
      a.vector = V::kMad, a.vector_mask = 0xF, a.dest = 5, a.src1 = r6, a.src2 = {2, false}, a.src3 = {3, false};
      t::PushAlu(code, a);  // r5 = (2u - 1, 8 u (1 - u) v - 1, 0, 0)
      a = {};
      a.vector = V::kAdd, a.vector_mask = 0xF, a.dest = uint32_t(uc::ExportRegister::kVSPosition), a.is_export = true;
      a.src1 = r5, a.src2 = r4;
      t::PushAlu(code, a);
      return t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0), t::CfExec(uc::ControlFlowOpcode::kExec, 2, 6, 0b1),
                               t::CfExec(uc::ControlFlowOpcode::kExecEnd, 8, 1, 0)},
                              code);
    };
    // Vertex constants c0-c3.
    auto lens_constants = [&] {
      s.Put({Type3(pm4::SET_CONSTANT, 17), 0u << 16 | 0, Bits(-1), Bits(-1), Bits(-1), Bits(-1), Bits(1), Bits(1), Bits(1),
             Bits(1), Bits(2), Bits(8), Bits(0), Bits(0), Bits(-1), Bits(-1), Bits(0), Bits(0)});
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, elements | 3, 2u | 32u << 2});
    };
    auto tessellation = [&](uint32_t mode, float max_level, float min_level) {
      s.Put({Type0(0x2284, 4), 1u, mode, Bits(max_level), Bits(min_level)});
    };
    auto set16 = [&](std::initializer_list<uint16_t> values) {
      uint32_t at = tess_indices;
      for (uint16_t value : values) {
        const uint16_t big = uint16_t(value << 8 | value >> 8);
        std::memcpy(g_memory + at, &big, 2);
        at += 2;
      }
    };
    auto set_factors = [&](std::initializer_list<float> factors) {
      uint32_t at = tess_indices;
      for (float factor : factors) SetBig(at, Bits(factor)), at += 4;
    };
    // NDC -> the pixel there (y up).
    auto at = [](const Pixels& p, float x, float y) {
      return p.At(uint32_t((x + 1.0f) * kSize / 2), uint32_t((1.0f - y) * kSize / 2));
    };
    const uint32_t color = Rgba(30, 140, 230, 255);
    auto tess_draw = [&](const char* name, uint32_t shader_u, uint32_t shader_v, uint32_t index_reg, uint32_t index_comp,
                         const std::function<void()>& draw) {
      return scenario(name, nullptr, [&] {
        s.Shader(0, lens_shader(shader_u, shader_v, index_reg, index_comp));
        lens_constants();
        s.Color(30, 140, 230, 255);
        draw();
        s.Put({Type0(0x2284, 4), 0u, 0u, 0u, 0u});
        s.Shader(0, t::BuildFetchPositionShader());
      });
    };
    struct Check {
      float x, y;
      bool lit;
    };
    auto check = [&](const char* name, const Pixels& p, std::initializer_list<Check> checks) {
      uint32_t wrong = 0;
      for (const Check& c : checks) wrong += (at(p, c.x, c.y) == color) != c.lit;
      std::printf("gfx_render_tests: %s: %u pixels, %u of %zu checks wrong\n", name, p.Count(color), wrong, checks.size());
      CHECK(wrong == 0);
      return p.Count(color);
    };
    // The lens: the apex and the curve's inside well under it lit; above the curve and outside x unlit.
    const std::initializer_list<Check> lens_fine = {{0.0f, 0.9f, true},  {-0.5f, 0.3f, true},  {0.5f, 0.3f, true},
                                                    {0.0f, -0.9f, true}, {-0.5f, 0.75f, false}, {0.5f, 0.75f, false},
                                                    {-0.9f, 0.5f, false}};
    // Quad lists (tess_mode 1, continuous): DMA indices 5, 6, 7, 8; r0.xy = (u, v), r0.z the first control point.
    set16({5, 6, 7, 8});
    Pixels p = tess_draw("tessellation:quad list continuous", 0, 1, 0, 2, [&] {
      tessellation(1, 14.0f, 0.0f);
      s.Put({Type3(pm4::DRAW_INDX, 4), 0, 4u << 16 | 1u << 8 | 0u << 6 | 13u, tess_indices, 1u << 30 | 4u});
    });
    check("tessellation:quad list continuous", p, lens_fine);
    // Factor 2.5 (VGT_HOS_MAX_TESS_LEVEL 1.5, + 1): discrete rounds to 3 equal segments (the top edge flat at
    // y = 7/9 over x = -1/3 ... 1/3), continuous (fractional even) to 4 with a point at the apex.
    const std::initializer_list<Check> apex = {{-0.03f, 0.89f, true}, {0.03f, 0.89f, true}, {0.0f, 0.0f, true}};
    const std::initializer_list<Check> flat = {{-0.03f, 0.89f, false}, {0.03f, 0.89f, false}, {0.0f, 0.0f, true},
                                               {0.0f, 0.7f, true}};
    p = tess_draw("tessellation:quad list continuous 2.5", 0, 1, 0, 2, [&] {
      tessellation(1, 1.5f, 0.0f);
      s.Put({Type3(pm4::DRAW_INDX, 4), 0, 4u << 16 | 1u << 8 | 0u << 6 | 13u, tess_indices, 1u << 30 | 4u});
    });
    check("tessellation:quad list continuous 2.5", p, apex);
    p = tess_draw("tessellation:quad list discrete 2.5", 0, 1, 0, 2, [&] {
      tessellation(0, 1.5f, 0.0f);
      s.Put({Type3(pm4::DRAW_INDX, 4), 0, 4u << 16 | 1u << 8 | 0u << 6 | 13u, tess_indices, 1u << 30 | 4u});
    });
    check("tessellation:quad list discrete 2.5", p, flat);
    // Culling (PA_SU_SC_MODE_CNTL cull_front / cull_back): the lens is drawn by exactly one of them.
    uint32_t culled[2];
    for (uint32_t cull = 0; cull < 2; ++cull) {
      p = tess_draw("tessellation:quad list culled", 0, 1, 0, 2, [&] {
        s.Reg(kPaSuScModeCntl, 1u << cull);
        tessellation(1, 14.0f, 0.0f);
        s.Put({Type3(pm4::DRAW_INDX, 4), 0, 4u << 16 | 1u << 8 | 0u << 6 | 13u, tess_indices, 1u << 30 | 4u});
      });
      culled[cull] = p.Count(color);
    }
    std::printf("gfx_render_tests: tessellation:culling: cull front %u, cull back %u pixels\n", culled[0], culled[1]);
    CHECK((culled[0] == 0) != (culled[1] == 0));
    // Triangle lists (tess_mode 0 and 1): r0.xyz the barycentric location, r1.xyz the control points; (u, v) = (r0.y,
    // r0.x). Lit under the curve's top (u = 1/3: y = 0.185), unlit above it and right of its fall.
    const std::initializer_list<Check> triangle = {{-0.33f, -0.2f, true}, {-0.6f, -0.5f, true}, {-0.33f, 0.5f, false},
                                                   {0.6f, -0.4f, false}, {0.0f, 0.4f, false}};
    set16({5, 6, 7});
    for (uint32_t mode = 0; mode < 2; ++mode) {
      const char* name = mode ? "tessellation:triangle list continuous" : "tessellation:triangle list discrete";
      p = tess_draw(name, 1, 0, 1, 0, [&] {
        tessellation(mode, 14.0f, 0.0f);
        s.Put({Type3(pm4::DRAW_INDX, 4), 0, 3u << 16 | 1u << 8 | 0u << 6 | kTriangleList, tess_indices, 1u << 30 | 3u});
      });
      check(name, p, triangle);
    }
    // Quad and triangle patches (0x12, 0x11; explicit major mode by the type), continuous: an auto index, moved to 5
    // by VGT_INDX_OFFSET (the patch index is r0.x for quads, r1.x for triangles; quads' (u, v) = r0.yz).
    p = tess_draw("tessellation:quad patch continuous", 1, 2, 0, 0, [&] {
      tessellation(1, 14.0f, 0.0f);
      s.Reg(0x2102, 5);
      s.DrawAuto(0x12, 1);
      s.Reg(0x2102, 0);
    });
    check("tessellation:quad patch continuous", p, lens_fine);
    p = tess_draw("tessellation:triangle patch continuous", 1, 0, 1, 0, [&] {
      tessellation(1, 14.0f, 0.0f);
      s.Reg(0x2102, 5);
      s.DrawAuto(0x11, 1);
      s.Reg(0x2102, 0);
    });
    check("tessellation:triangle patch continuous", p, triangle);
    // Adaptive (tess_mode 2): a patch's edge factors are 32-bit floats in the index buffer (8-in-32), each + 1 and
    // clamped to the levels + 1. The quad's top edge (v = 1) takes its third factor. Top factor 1 (2 segments): the
    // diamond under the apex, unlit at u = 1/4 above y = 0; 14 (15 segments): the parabola; every factor 14 with
    // VGT_HOS_MAX_TESS_LEVEL 1: clamped to 2.
    const std::initializer_list<Check> diamond = {{0.0f, 0.9f, true}, {-0.5f, 0.25f, false}, {0.5f, 0.25f, false},
                                                  {-0.5f, -0.25f, true}};
    const std::initializer_list<Check> curve = {{0.0f, 0.9f, true}, {-0.5f, 0.25f, true}, {0.5f, 0.25f, true}};
    struct Adaptive {
      const char* name;
      std::initializer_list<float> factors;
      float max_level;
      std::initializer_list<Check> checks;
    };
    const Adaptive adaptive[] = {{"tessellation:quad patch adaptive top 1", {14, 14, 1, 14}, 14.0f, diamond},
                                 {"tessellation:quad patch adaptive top 14", {1, 1, 14, 1}, 14.0f, curve},
                                 {"tessellation:quad patch adaptive clamped", {14, 14, 14, 14}, 1.0f, diamond}};
    for (const Adaptive& c : adaptive) {
      set_factors(c.factors);
      p = tess_draw(c.name, 1, 2, 0, 0, [&] {
        tessellation(2, c.max_level, 0.0f);
        s.Reg(0x2102, 5);
        s.Put({Type3(pm4::DRAW_INDX, 4), 0, 4u << 16 | 1u << 11 | 0u << 6 | 0x12u, tess_indices, 2u << 30 | 4u});
        s.Reg(0x2102, 0);
      });
      check(c.name, p, c.checks);
    }
    // Triangle patch, adaptive: every factor 14.
    set_factors({14, 14, 14});
    p = tess_draw("tessellation:triangle patch adaptive", 1, 0, 1, 0, [&] {
      tessellation(2, 14.0f, 0.0f);
      s.Reg(0x2102, 5);
      s.Put({Type3(pm4::DRAW_INDX, 4), 0, 3u << 16 | 1u << 11 | 0u << 6 | 0x11u, tess_indices, 2u << 30 | 3u});
      s.Reg(0x2102, 0);
    });
    check("tessellation:triangle patch adaptive", p, triangle);
    // The triangle's curved edge (T.x = 0) takes its second factor: 1 there (2 segments, the polyline through (0, 0)),
    // 14 elsewhere: unlit at (-1/3, -0.1), under the curve but above the polyline.
    set_factors({14, 1, 14});
    p = tess_draw("tessellation:triangle patch adaptive curved edge 1", 1, 0, 1, 0, [&] {
      tessellation(2, 14.0f, 0.0f);
      s.Reg(0x2102, 5);
      s.Put({Type3(pm4::DRAW_INDX, 4), 0, 3u << 16 | 1u << 11 | 0u << 6 | 0x11u, tess_indices, 2u << 30 | 3u});
      s.Reg(0x2102, 0);
    });
    check("tessellation:triangle patch adaptive curved edge 1", p,
          {{-0.33f, -0.1f, false}, {0.0f, -0.5f, true}, {-0.6f, -0.7f, true}, {0.0f, 0.4f, false}});
    // VGT_HOS_MIN_TESS_LEVEL 14: every factor 0 raised to 15, the curve.
    set_factors({0, 0, 0, 0});
    p = tess_draw("tessellation:quad patch adaptive min clamped", 1, 2, 0, 0, [&] {
      tessellation(2, 14.0f, 14.0f);
      s.Reg(0x2102, 5);
      s.Put({Type3(pm4::DRAW_INDX, 4), 0, 4u << 16 | 1u << 11 | 0u << 6 | 0x12u, tess_indices, 2u << 30 | 4u});
      s.Reg(0x2102, 0);
    });
    check("tessellation:quad patch adaptive min clamped", p, curve);
    // 2x MSAA drawn as views: a rectangle from x = -1 to a vertical edge at window x 32.6 (between pixel 32's samples,
    // 32.25 and 32.75), tessellated (x = 1.01875u - 1, y = 2v - 1) and drawn plain: the same samples, a sample row lit
    // and the other not in column 32 (each view at its own sample's offset).
    {
      const float x1 = 0.01875f;
      const float rect[4][4] = {{-1, -1, 0.5f, 1}, {x1, -1, 0.5f, 1}, {-1, 1, 0.5f, 1}, {x1, 1, 0.5f, 1}};
      const uint32_t rect_vertices = kVertices + 0x5100;
      for (uint32_t i = 0; i < 4; ++i) {
        for (uint32_t c = 0; c < 4; ++c) SetBig(rect_vertices + 16 * i + 4 * c, Bits(rect[i][c]));
      }
      auto setup_2x = [&] {
        s.Reg(0x2000, 64u | 1u << 16);
        s.Reg(0x2302, 1);
        s.Put({Type0(0x210F, 6), Bits(32), Bits(32), Bits(-16), Bits(16), Bits(1), Bits(0)});
        s.Put({Type0(0x200E, 2), 0, 32u << 16 | 64u});
        s.Put({Type0(0x2080, 3), 0, 0, 32u << 16 | 64u});
        s.Color(30, 140, 230, 255);
      };
      Pixels plain = scenario("tessellation:2x plain", nullptr, [&] {
        setup_2x();
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect_vertices | 3, 2u | 16u << 2});
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2302, 0);
      });
      std::vector<uint32_t> rect_code;
      t::PushVertexFetch(rect_code, 4, 0, 0, rex::graphics::xenos::VertexFormat::k_32_32_32_32_FLOAT, 4, 0);
      rect_code[rect_code.size() - 3] |= 2u << 30;
      t::Alu a;
      a.vector = uc::AluVectorOpcode::kMad, a.vector_mask = 0xF, a.dest = 5, a.src1 = {0, true}, a.src2 = {2, false};
      a.src3 = {3, false};
      t::PushAlu(rect_code, a);
      a = {};
      a.vector = uc::AluVectorOpcode::kAdd, a.vector_mask = 0xF, a.dest = uint32_t(uc::ExportRegister::kVSPosition);
      a.is_export = true, a.src1 = {5, true}, a.src2 = {4, true};
      t::PushAlu(rect_code, a);
      set16({5, 6, 7, 8});
      Pixels tess = scenario("tessellation:2x as views", nullptr, [&] {
        setup_2x();
        s.Shader(0, t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0),
                                      t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 3, 0b1)},
                                     rect_code));
        s.Put({Type3(pm4::SET_CONSTANT, 9), 0u << 16 | 8, Bits(1.0f + x1), Bits(2), Bits(0), Bits(0), Bits(-1), Bits(-1),
               Bits(0), Bits(0)});
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, elements | 3, 2u | 32u << 2});
        tessellation(1, 3.0f, 0.0f);
        s.Put({Type3(pm4::DRAW_INDX, 4), 0, 4u << 16 | 1u << 8 | 0u << 6 | 13u, tess_indices, 1u << 30 | 4u});
        s.Put({Type0(0x2284, 4), 0u, 0u, 0u, 0u});
        s.Reg(0x2302, 0);
        s.Shader(0, t::BuildFetchPositionShader());
      });
      uint32_t column_lit = 0, differ = 0;
      for (uint32_t y = 0; y < kSize; ++y) column_lit += plain.At(32, y) == color;
      for (uint32_t i = 0; i < kSize * kSize; ++i) differ += plain.data[i] != tess.data[i];
      std::printf("gfx_render_tests: tessellation:2x as views: %u samples, %u differ from the plain draw (%u of %u "
                  "column 32 samples lit)\n",
                  tess.Count(color), differ, column_lit, kSize);
      CHECK(differ == 0 && column_lit == kSize / 2 && tess.Count(color) == 32 * kSize + kSize / 2);
    }
  }
  // MSAA as samples: a full-target quad drawn with RB_SURFACE_INFO at 4x MSAA and pitch 32 (a 32x32 viewport and
  // scissor) covers the 64x64 samples of the same EDRAM, the 1x surface of pitch 64.
  {
    const uint32_t color = Rgba(200, 120, 10, 255);
    Pixels p = scenario("MSAA as samples", nullptr, [&] {
      s.Reg(0x2000, 32u | 2u << 16);  // RB_SURFACE_INFO: pitch 32, 4x MSAA
      s.Reg(0x2302, 1);               // PA_SU_VTX_CNTL: OpenGL pixel centres (D3D's would move the quad half a pixel)
      s.Put({Type0(0x210F, 6), Bits(16), Bits(16), Bits(-16), Bits(16), Bits(1), Bits(0)});
      s.Put({Type0(0x200E, 2), 0, 32u << 16 | 32u});
      s.Put({Type0(0x2080, 3), 0, 0, 32u << 16 | 32u});
      s.Vertices(0);
      s.Color(200, 120, 10, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2302, 0);
    });
    std::printf("gfx_render_tests: MSAA as samples: %u of %u samples\n", p.Count(color), kSize * kSize);
    CHECK(p.Count(color) == kSize * kSize);
  }
  // Depth over a colour surface's EDRAM below the rows its draws reach: colour at tile 0 (its image spans EDRAM's
  // rows), depth at tile 64 (pixel row 1024 of the colour surface at pitch 64), a 64-row scissor. Every depth-tested
  // draw writes depth under the colour surface's far rows, yet the draws after the first take the targets as they
  // were; the pixels are the same.
  {
    const uint32_t reused = renderer.stats().targets_reused, converted = renderer.stats().edram_depth_to_colour;
    Pixels p = scenario("depth below the scissor", nullptr, [&] {
      s.Put({Type0(0x2000, 3), kSize, 0u << 16 | 0, 0u << 16 | 64});
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
      s.Vertices(0);
      for (uint32_t i = 0; i < 8; ++i) {
        s.Color(uint8_t(30 * i), 255, 0, 255);
        s.DrawAuto(kTriangleStrip, 4);
      }
    });
    const uint32_t last = Rgba(210, 255, 0, 255);
    std::printf("gfx_render_tests: depth below the scissor: %u of 8 draws took the targets as they were, %u of %u pixels\n",
                renderer.stats().targets_reused - reused, p.Count(last), kSize * kSize);
    CHECK(renderer.stats().targets_reused - reused >= 7);
    CHECK(p.Count(last) == kSize * kSize);
    // Nothing converted for the draws; a colour surface read over those rows reads the depth words there.
    CHECK(renderer.stats().edram_depth_to_colour == converted);
    std::vector<uint8_t> bytes;
    CHECK(renderer.ReadBack({64, kSize, 0, 0}, kSize, kSize, bytes));
    CHECK(renderer.stats().edram_depth_to_colour > converted);
  }
  // Depth: a quad at 0.5 (LESS, writes), one behind at 0.75 hidden, a triangle in front at 0.25 shown.
  {
    const uint32_t mid = Rgba(0, 255, 0, 255), back = Rgba(255, 0, 0, 255), front = Rgba(0, 0, 255, 255);
    Pixels p = scenario("depth", nullptr, [&] {
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 1u << 4);  // z_enable, z_write, LESS
      s.Vertices(0);
      s.Color(0, 255, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Vertices(1);
      s.Color(255, 0, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Vertices(2);
      s.Color(0, 0, 255, 255);
      s.DrawAuto(kTriangleList, 3);
    });
    std::printf("gfx_render_tests: depth front %u, middle %u, back %u\n", p.Count(front), p.Count(mid), p.Count(back));
    CHECK(p.Count(back) == 0 && p.At(4, 59) == front && p.At(59, 4) == mid);
    CHECK(p.Count(front) + p.Count(mid) == kSize * kSize && p.Count(front) > 1900);
    // The same with a D24FS8 depth surface (RB_DEPTH_INFO depth_format 1: float24 depth).
    CHECK(renderer.ClearDepthStencil({1024, kSize, 1, 1}, 1.0f, 0));
    p = scenario("float24 depth", nullptr, [&] {
      s.Reg(0x2002, 1u << 16 | 1024);
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 1u << 4);
      s.Vertices(0);
      s.Color(0, 255, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Vertices(1);
      s.Color(255, 0, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Vertices(2);
      s.Color(0, 0, 255, 255);
      s.DrawAuto(kTriangleList, 3);
    });
    std::printf("gfx_render_tests: float24 depth front %u, middle %u, back %u\n", p.Count(front), p.Count(mid), p.Count(back));
    CHECK(p.Count(back) == 0 && p.At(4, 59) == front && p.At(59, 4) == mid);
    CHECK(p.Count(front) + p.Count(mid) == kSize * kSize && p.Count(front) > 1900);
  }
  // A depth pre-pass, then a colour pass over the same geometry with an EQUAL depth test (Unreal Engine 3's, Call of
  // Duty's): the colour pass binds a colour target of fewer rows than the depth surface, so the bound targets differ
  // between the passes; their depths must still be the same bit for bit. A slanted quad over the whole target, then
  // many slanted triangles over it whose corners sit on the rasterizer's subpixel rounding points (any difference in
  // the window coordinates moves them); every pixel passes the second pass.
  {
    constexpr uint32_t kTriangles = 400, kCount = 6 + 3 * kTriangles, kBase = kVertices + 0xC00;
    uint32_t seed = 12345;
    const auto next = [&seed] { return seed = seed * 1664525u + 1013904223u, float(seed >> 8) / float(1u << 24); };
    const auto put = [&](uint32_t i, float x, float y, float z) {
      const float v[4] = {x, y, z, 1};
      for (uint32_t c = 0; c < 4; ++c) SetBig(kBase + 16 * i + 4 * c, Bits(v[c]));
    };
    const float quad[6][3] = {{-1, -1, 0.9123457f}, {1, -1, 0.9876543f}, {-1, 1, 0.9314159f},
                              {1, -1, 0.9876543f}, {1, 1, 0.9707107f}, {-1, 1, 0.9314159f}};
    for (uint32_t i = 0; i < 6; ++i) put(i, quad[i][0], quad[i][1], quad[i][2]);
    for (uint32_t i = 6; i < kCount; ++i) {
      // Window coordinates (half the target per NDC unit) within 1/8192 pixel of a mid-point between two subpixel steps.
      const auto near_tie = [&] { return std::floor(next() * kSize * 256) / 256 + 1.0f / 512 + (next() - 0.5f) / 4096; };
      const float wx = near_tie(), wy = near_tie();
      put(i, wx / (kSize / 2) - 1, wy / (kSize / 2) - 1, 0.1f + 0.7f * next());
    }
    const vk::SurfaceKey short_target{1800, kSize, 0, 0};  // 248 tile rows to the end of EDRAM: fewer rows than the depth
    CHECK(renderer.ClearColor(short_target, black));
    scenario("depth pre-pass then EQUAL", nullptr, [&] {
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kBase | 3, 2u | (4 * kCount) << 2});
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // the pre-pass: z_enable, z_write, ALWAYS
      s.Reg(kRbColorMask, 0);                               // depth only: no colour target bound
      s.DrawAuto(kTriangleList, kCount);
      s.Reg(0x2001, 0u << 16 | 1800);                       // the colour pass: the shorter target
      s.Reg(kRbColorMask, 0xF);
      s.Reg(kRbDepthControl, 1u << 1 | 2u << 4);            // z_enable, no write, EQUAL
      s.Color(255, 255, 255, 255);
      s.DrawAuto(kTriangleList, kCount);
    });
    const Pixels p = read(short_target);
    const uint32_t white = Rgba(255, 255, 255, 255);
    std::printf("gfx_render_tests: depth pre-pass then EQUAL with a shorter colour target: %u of %u pixels pass\n",
                p.Count(white), kSize * kSize);
    CHECK(p.Count(white) == kSize * kSize);
    const float zero[4] = {0, 0, 0, 0};  // its EDRAM rows back to zeros: the fresh targets below share them
    CHECK(renderer.ClearColor(short_target, zero));
  }
  // Primitive types the host draws otherwise: a triangle fan and a polygon over the four corners in order around
  // the target, a quad strip over them in strip order, each covering it all; a line list, strip and loop over the
  // corners of a square inset to +-0.7, each one more edge than the one before (about 45 pixels an edge).
  {
    const float inset[4][4] = {{-0.7f, -0.7f, 0.5f, 1}, {0.7f, -0.7f, 0.5f, 1}, {0.7f, 0.7f, 0.5f, 1}, {-0.7f, 0.7f, 0.5f, 1}};
    for (uint32_t i = 0; i < 4; ++i) {
      for (uint32_t c = 0; c < 4; ++c) SetBig(kVertices + 0x900 + 16 * i + 4 * c, Bits(inset[i][c]));
    }
    const uint32_t color = Rgba(30, 160, 90, 255);
    const struct {
      const char* name;
      uint32_t primitive, set;
    } fills[] = {{"triangle fan", 5, 7}, {"polygon", 15, 7}, {"quad strip", 14, 0}};
    for (const auto& fill : fills) {
      Pixels p = scenario(fill.name, nullptr, [&] {
        s.Vertices(fill.set);
        s.Color(30, 160, 90, 255);
        s.DrawAuto(fill.primitive, 4);
      });
      std::printf("gfx_render_tests: %s: %u of %u pixels\n", fill.name, p.Count(color), kSize * kSize);
      CHECK(p.Count(color) == kSize * kSize);
    }
    uint32_t lit[3] = {};
    const uint32_t lines[3] = {2, 3, 12};  // line list, line strip, line loop
    for (uint32_t i = 0; i < 3; ++i) {
      Pixels p = scenario("lines", nullptr, [&] {
        s.Vertices(9);
        s.Color(30, 160, 90, 255);
        s.DrawAuto(lines[i], 4);
      });
      lit[i] = p.Count(color);
    }
    std::printf("gfx_render_tests: line list %u, strip %u, loop %u pixels\n", lit[0], lit[1], lit[2]);
    CHECK(lit[0] >= 80 && lit[0] <= 100 && lit[1] >= lit[0] + 40 && lit[1] <= lit[0] + 50 && lit[2] >= lit[1] + 40 &&
          lit[2] <= lit[1] + 50);
    // A point list over the same four corners with PA_SU_POINT_SIZE 4 pixels each way (12.4 fixed point, half the
    // size): four 8x8 squares.
    Pixels p = scenario("points", nullptr, [&] {
      s.Reg(0x2280, 64u << 16 | 64u);
      s.Vertices(9);
      s.Color(30, 160, 90, 255);
      s.DrawAuto(1, 4);
    });
    std::printf("gfx_render_tests: points: %u pixels\n", p.Count(color));
    CHECK(p.Count(color) == 4 * 64 && p.At(54, 9) == color && p.At(9, 54) == color && p.At(32, 32) == kBlack);
    // Point sprite coordinates: pixel parameter generation (SQ_PROGRAM_CNTL param_gen, SQ_CONTEXT_MISC param_gen_pos
    // 0) into r0, which the pixel shader exports: z and w (blue, alpha) are the point coordinates S and T, 0 to 1
    // across each 8x8 square, S rightwards and T downwards as D3D's point sprites: a square's corner pixels 7/8 apart
    // (223 of 255), the first near 1/16 (the square sits a tenth of a pixel off the pixel grid).
    s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, true}));
    p = scenario("point sprites", nullptr, [&] {
      s.Reg(0x2280, 64u << 16 | 64u);
      s.Reg(0x2180, 1u << 18);
      s.Reg(0x2181, 0);
      s.Vertices(9);
      s.DrawAuto(1, 4);
      s.Reg(0x2180, 0);
    });
    s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
    // The square of the upper-left point: its first lit pixel, then its corners' S and T.
    uint32_t x0 = kSize, y0 = kSize;
    for (uint32_t y = 0; y < kSize / 2 && x0 == kSize; ++y) {
      for (uint32_t x = 0; x < kSize / 2; ++x) {
        if (p.At(x, y) != kBlack) {
          x0 = x, y0 = y;
          break;
        }
      }
    }
    auto st = [&](uint32_t x, uint32_t y) { return std::pair<int, int>(p.At(x, y) >> 16 & 0xFF, p.At(x, y) >> 24); };
    const auto tl = st(x0, y0), tr = st(x0 + 7, y0), bl = st(x0, y0 + 7), br = st(x0 + 7, y0 + 7);
    std::printf("gfx_render_tests: point sprites: square at (%u, %u), S,T corners %d,%d %d,%d %d,%d %d,%d\n", x0, y0,
                tl.first, tl.second, tr.first, tr.second, bl.first, bl.second, br.first, br.second);
    auto near = [](int v, int expect) { return std::abs(v - expect) <= 2; };
    CHECK(x0 < kSize && tl.first >= 8 && tl.first <= 24 && near(tl.second, tl.first) && near(tr.first - tl.first, 223) &&
          near(tr.second, tl.second) && near(bl.first, tl.first) && near(bl.second - tl.second, 223) &&
          near(br.first, tr.first) && near(br.second, bl.second));
  }
  // Memory export: a vertex shader writes, for each of four auto-indexed points (size 0: nothing drawn), the element
  // (index, 10, 20, 30) of a 32_32_32_32_FLOAT stream (c1: base 0x1F8000, 4 elements, no swap) through
  // `mad eA, r0.xxxx, c0 (0, 1, 0, 0), c1` and `mad eM0, r0.xxxx, c3 (1, 0, 0, 0), c4 (0, 10, 20, 30)`; the elements
  // reach guest memory once the draw has run.
  {
    const uint32_t dest = 0x1F8000;
    std::memset(g_memory + dest, 0xCD, 128);
    std::vector<uint32_t> words;
    t::VertexFetch position;
    t::PushVertexFetch(words, position);
    t::Alu out_position;
    out_position.vector_mask = 0b1111, out_position.is_export = true;
    out_position.dest = uint32_t(uc::ExportRegister::kVSPosition), out_position.src1 = out_position.src2 = {1, true};
    t::PushAlu(words, out_position);
    const uint32_t xxxx = 0 | 3u << 2 | 2u << 4 | 1u << 6;
    t::Alu address, data;
    address.vector = data.vector = uc::AluVectorOpcode::kMad;
    address.vector_mask = data.vector_mask = 0b1111, address.is_export = data.is_export = true;
    address.dest = uint32_t(uc::ExportRegister::kExportAddress), data.dest = uint32_t(uc::ExportRegister::kExportData0);
    address.src1 = data.src1 = {0, true}, address.src1_swizzle = data.src1_swizzle = xxxx;
    address.src2 = {0, false}, address.src3 = {1, false};
    data.src2 = {3, false}, data.src3 = {4, false};
    t::PushAlu(words, address);
    t::PushAlu(words, data);
    s.Shader(0, t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0),
                                  t::CfExec(uc::ControlFlowOpcode::kExec, 2, 2, 0b0001),
                                  t::CfAlloc(uc::AllocType::kMemory, 0),
                                  t::CfExec(uc::ControlFlowOpcode::kExecEnd, 4, 2, 0)},
                                 words));
    const uint32_t memexports_before = renderer.stats().memexports;
    const uint32_t sync_drawn_before = renderer.stats().memexport_sync_drawn;
    const auto sync_before = renderer.stats();
    auto stream_constants = [&] {
      s.Put({Type3(pm4::SET_CONSTANT, 21), 0u << 16 | 0,
             Bits(0), Bits(1), Bits(0), Bits(0),
             1u << 30 | dest >> 2, 0x4B000000u, 0x4B0u << 20 | 7u << 16 | 38u << 8, 0x96u << 23 | 4u,
             0, 0, 0, 0,
             Bits(1), Bits(0), Bits(0), Bits(0),
             Bits(0), Bits(10), Bits(20), Bits(30)});
      s.Reg(0x2280, 0);
      s.Vertices(9);
    };
    // Which of the four elements hold (i, 10, 20, 30); the rest still the fill.
    auto written = [&] {
      uint32_t mask = 0;
      for (uint32_t i = 0; i < 4; ++i) {
        float e[4];
        std::memcpy(e, g_memory + dest + 16 * i, 16);
        if (e[0] == float(i) && e[1] == 10 && e[2] == 20 && e[3] == 30) mask |= 1u << i;
        else if (g_memory[dest + 16 * i] != 0xCD) mask |= 0x10;  // neither written nor untouched
      }
      return mask;
    };
    scenario("memexport", nullptr, [&] {
      stream_constants();
      s.DrawAuto(1, 4);
    });
    const uint32_t drawn = written();
    const bool counted = renderer.stats().memexports == memexports_before + 1;
    // A rasterizing export is synchronous (Flush + wait), counted under its cause.
    CHECK(renderer.stats().memexport_sync_drawn == sync_drawn_before + 1);
    // Its cost counted: from the vertex shader without textures, its range's bytes, a wait timed.
    CHECK(renderer.stats().memexport_sync_drawn_pixel == sync_before.memexport_sync_drawn_pixel &&
          renderer.stats().memexport_sync_drawn_textured == sync_before.memexport_sync_drawn_textured &&
          renderer.stats().memexport_sync_drawn_bytes > sync_before.memexport_sync_drawn_bytes &&
          renderer.stats().ns_memexport_sync_wait > sync_before.ns_memexport_sync_wait &&
          renderer.stats().ns_memexport_sync_drawn > sync_before.ns_memexport_sync_drawn);
    // Without rasterization (EDRAM mode 0: nothing reaches a target), as a compute dispatch: auto indices, then 16-bit
    // DMA indices {2, 3} (swapped 8-in-16) that write elements 2 and 3 only.
    const uint32_t dispatches_before = renderer.memexport_dispatches();
    std::memset(g_memory + dest, 0xCD, 128);
    scenario("memexport without rasterization", nullptr, [&] {
      s.Reg(0x2208, 0);
      stream_constants();
      s.DrawAuto(1, 4);
      s.Reg(0x2208, 4);
    });
    const uint32_t computed = written();
    std::memset(g_memory + dest, 0xCD, 128);
    const uint32_t indices = kIndices + 0x300;
    SetBig(indices, 2u << 16 | 3u);  // big-endian halves: 2 then 3
    scenario("memexport without rasterization, DMA indices", nullptr, [&] {
      s.Reg(0x2208, 0);
      stream_constants();
      s.Put({Type3(pm4::DRAW_INDX, 4), 0, 2u << 16 | 0u << 6 | 1u, indices, 1u << 30 | 2u});
      s.Reg(0x2208, 4);
    });
    const uint32_t indexed = written();
    const uint32_t dispatches = renderer.memexport_dispatches() - dispatches_before;
    // Logged exports (guest memory in video memory), each batch's completion held 300 ms after its submission (a
    // GPU that far behind): three exports of elements 2 and 3 in one batch, no wait for any of them; a fence after
    // them, run once their words are in guest memory; a CPU write of element 0 while the batch is in flight, kept (only
    // the words the shaders changed are written); a texture over the range, read once the exports have landed.
    renderer.WaitIdle();
    std::memset(g_memory + dest, 0xCD, 128);
    renderer.SetCompletionDelay(std::chrono::milliseconds(300));
    const vk::RendererStats deferred_before = renderer.stats();
    const uint32_t deferred_dispatches = renderer.memexport_dispatches();
    std::atomic<int> fence_saw{-1};
    const auto deferred_start = std::chrono::steady_clock::now();
    s.Defaults();
    s.Reg(0x2208, 0);
    stream_constants();
    for (uint32_t i = 0; i < 3; ++i) s.Put({Type3(pm4::DRAW_INDX, 4), 0, 2u << 16 | 0u << 6 | 1u, indices, 1u << 30 | 2u});
    s.Reg(0x2208, 4);
    s.Run();
    renderer.WhenDone([&] { fence_saw = (written() & 0xC) == 0xC ? 1 : 0; });
    const double submit_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - deferred_start).count();
    const uint32_t landed_at_submit = written();
    const uint32_t unlanded_in_flight = renderer.memexport_unlanded();
    std::memset(g_memory + dest, 0xEE, 16);
    const uint32_t texture_fetch[6] = {2u | 1u << 22, dest | 6u, 31u, 0x688u << 1, 0, 1u << 9};
    std::string texture_error;
    const bool texture_viewed =
        renderer.texture_cache() &&
        renderer.texture_cache()->View(texture_fetch, vk::TextureCache::ViewType::k2DArray, texture_error) != VK_NULL_HANDLE;
    float landed[2][4];
    std::memcpy(landed, g_memory + dest + 32, 32);
    const bool landed_ok = landed[0][0] == 2 && landed[1][0] == 3 && landed[0][1] == 10 && landed[1][3] == 30;
    const vk::RendererStats deferred_after = renderer.stats();
    renderer.WaitIdle();
    const uint32_t unlanded_idle = renderer.memexport_unlanded();
    {
      // A wait of more than 5 s: the stall line says where the completion thread is and for how long.
      std::string stall;
      renderer.SetStallLog([&](const std::string& line) {
        if (line.find("renderer stalled") != std::string::npos) stall = line;
      });
      renderer.SetCompletionDelay(std::chrono::milliseconds(5500));
      CHECK(renderer.ClearColor(color0, black));
      renderer.WaitIdle();
      renderer.SetStallLog([](const std::string& line) {
        std::printf("gfx_render_tests: %s\n", line.c_str());
        std::fflush(stdout);
      });
      std::printf("gfx_render_tests: %s\n", stall.c_str());
      CHECK(stall.find("completion thread waiting for the fence (batch ") != std::string::npos);
      CHECK(stall.find(" s in it, 0 batches finished in the last 5 s; page watches ") != std::string::npos);
    }
    renderer.SetCompletionDelay(std::chrono::milliseconds(0));
    const bool cpu_kept = g_memory[dest] == 0xEE && g_memory[dest + 15] == 0xEE && g_memory[dest + 16] == 0xCD;
    std::printf("gfx_render_tests: logged memexport: %u dispatches submitted in %.0f ms (completion held 300 ms), "
                "elements written at submission %X, fence saw them %d, texture read waited %u time(s) and saw them %d, "
                "CPU write beside them kept %d, %u idle waits, %u logged (%llu stores)\n",
                renderer.memexport_dispatches() - deferred_dispatches, submit_ms, landed_at_submit, fence_saw.load(),
                deferred_after.memexport_waits - deferred_before.memexport_waits, int(landed_ok), int(cpu_kept),
                deferred_after.idle_waits - deferred_before.idle_waits,
                deferred_after.memexports_logged - deferred_before.memexports_logged,
                (unsigned long long)(deferred_after.memexport_logged_stores - deferred_before.memexport_logged_stores));
    CHECK(renderer.memexport_dispatches() - deferred_dispatches == 3 && submit_ms < 250 && landed_at_submit == 0);
    {
      // An interrupt run by a batch's action, waiting for a lock held by the thread that waits for that batch.
      std::string stall;
      renderer.SetStallLog([&](const std::string& line) {
        if (line.find("renderer stalled") != std::string::npos) stall = line;
      });
      std::timed_mutex title_lock;
      std::atomic<bool> taken{true};
      std::unique_lock held(title_lock);
      renderer.SetFencesWhenCaptured(false);
      renderer.SetCompletionDelay(std::chrono::milliseconds(500));
      s.Defaults();
      s.Reg(0x2208, 0);
      stream_constants();
      s.Put({Type3(pm4::DRAW_INDX, 4), 0, 2u << 16 | 0u << 6 | 1u, indices, 1u << 30 | 2u});
      s.Reg(0x2208, 4);
      s.Run();
      renderer.WhenDone([&] {
        any360::sys::Graphics().InterruptBegins(0x82001000, 1, 2);
        const bool got = title_lock.try_lock_for(std::chrono::seconds(8));
        any360::sys::Graphics().InterruptEnds();
        if (got) title_lock.unlock();
        taken = got;
      });
      renderer.WaitIdle();
      held.unlock();
      renderer.SetFencesWhenCaptured(true);
      renderer.SetStallLog([](const std::string& line) {
        std::printf("gfx_render_tests: %s\n", line.c_str());
        std::fflush(stdout);
      });
      std::printf("gfx_render_tests: %s\n", stall.c_str());
      CHECK(!taken);
      CHECK(stall.find("completion thread finishing the batch (fences and interrupts) (batch ") != std::string::npos);
      CHECK(stall.find("; an action running; interrupt 82001000 source 1 on processor 2 for ") != std::string::npos);
    }
    CHECK(fence_saw == 1 && texture_viewed && landed_ok && cpu_kept);
    CHECK(deferred_after.memexport_waits - deferred_before.memexport_waits >= 1);
    CHECK(deferred_after.idle_waits == deferred_before.idle_waits);
    CHECK(deferred_after.memexports_logged - deferred_before.memexports_logged == 3);
    std::printf("gfx_render_tests: batches with unlanded memexports: %u in flight, %u after WaitIdle\n", unlanded_in_flight, unlanded_idle);
    CHECK(unlanded_in_flight >= 1 && unlanded_idle == 0);
    // A logged export whose log is twice the store log's region, after one still in flight (its completion held 100
    // ms): the log grows once every batch has run and the earlier export has landed, and the large export stays
    // logged. Elements 0-3 end (i, 10, 20, 30); its other vertices fall past the stream's four elements.
    renderer.WaitIdle();
    std::memset(g_memory + dest, 0xCD, 128);
    renderer.SetCompletionDelay(std::chrono::milliseconds(100));
    const vk::RendererStats grow_before = renderer.stats();
    const uint32_t grow_vertices = 2 * grow_before.memexport_log_batch_dwords / 3 + 1;
    s.Defaults();
    s.Reg(0x2208, 0);
    stream_constants();
    s.Put({Type3(pm4::DRAW_INDX, 4), 0, 2u << 16 | 0u << 6 | 1u, indices, 1u << 30 | 2u});
    s.DrawAuto(1, grow_vertices);
    s.Reg(0x2208, 4);
    s.Run();
    renderer.WaitIdle();
    renderer.SetCompletionDelay(std::chrono::milliseconds(0));
    const vk::RendererStats grow_after = renderer.stats();
    const uint32_t grown = written();
    std::printf("gfx_render_tests: memexport log grown for %u vertices: region %u -> %u dwords a batch, %u growth(s), "
                "%u logged, %u synchronous, elements written %X\n",
                grow_vertices, grow_before.memexport_log_batch_dwords, grow_after.memexport_log_batch_dwords,
                grow_after.memexport_log_grows - grow_before.memexport_log_grows,
                grow_after.memexports_logged - grow_before.memexports_logged,
                grow_after.memexport_sync_oversized - grow_before.memexport_sync_oversized, grown);
    CHECK(grow_before.memexport_log_batch_dwords > 0 &&
          grow_after.memexport_log_batch_dwords >= 3 * grow_vertices &&
          grow_after.memexport_log_grows == grow_before.memexport_log_grows + 1);
    CHECK(grow_after.memexports_logged - grow_before.memexports_logged == 2 &&
          grow_after.memexport_sync_oversized == grow_before.memexport_sync_oversized && grown == 0xF);
    // A batch that uploads the stream's page while the export into it is still in flight (its completion held 300
    // ms; the CPU wrote element 0 since): the page staged from guest memory, then the export's logged stores written
    // into video memory again, with no wait. Video memory and guest memory end the same: element 0 the CPU's,
    // elements 2 and 3 the export's, the rest the fill.
    renderer.WaitIdle();
    std::memset(g_memory + dest, 0xCD, 128);
    renderer.SetCompletionDelay(std::chrono::milliseconds(300));
    const vk::RendererStats over_before = renderer.stats();
    s.Defaults();
    s.Reg(0x2208, 0);
    stream_constants();
    s.Put({Type3(pm4::DRAW_INDX, 4), 0, 2u << 16 | 0u << 6 | 1u, indices, 1u << 30 | 2u});
    s.Reg(0x2208, 4);
    s.Run();
    renderer.Flush();
    std::memset(g_memory + dest, 0xEE, 16);
    const auto over_start = std::chrono::steady_clock::now();
    s.Shader(0, t::BuildFetchPositionShader());
    s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, dest | 3, 2u | 32u << 2});  // the stream's 128 bytes as vertices
    s.DrawAuto(kTriangleStrip, 16);
    s.Run();
    renderer.Flush();
    const double over_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - over_start).count();
    const vk::RendererStats over_after = renderer.stats();
    std::vector<uint8_t> video;
    const bool video_read = renderer.ReadVideoMemory(dest, 128, video);
    renderer.SetCompletionDelay(std::chrono::milliseconds(0));
    auto stream_ok = [&](const uint8_t* m) {
      float e[2][4];
      std::memcpy(e, m + 32, 32);
      bool fill = true;
      for (uint32_t at = 16; at < 32; ++at) fill = fill && m[at] == 0xCD;
      for (uint32_t at = 64; at < 128; ++at) fill = fill && m[at] == 0xCD;
      return fill && m[0] == 0xEE && m[15] == 0xEE && e[0][0] == 2 && e[0][1] == 10 && e[0][3] == 30 && e[1][0] == 3 &&
             e[1][2] == 20;
    };
    const bool video_ok = video_read && video.size() == 128 && stream_ok(video.data());
    const bool guest_ok = stream_ok(g_memory + dest);
    std::printf("gfx_render_tests: logged memexport under a later upload: submitted in %.0f ms, %u written again, %u "
                "waits; video memory %d, guest memory %d\n",
                over_ms, over_after.memexport_reapplied - over_before.memexport_reapplied,
                over_after.memexport_waits - over_before.memexport_waits, int(video_ok), int(guest_ok));
    CHECK(over_after.memexport_reapplied - over_before.memexport_reapplied == 1 && over_ms < 250);
    CHECK(over_after.memexport_waits == over_before.memexport_waits && video_ok && guest_ok);
    // Guest writes deferred to a batch's end run in the order they were asked for, whatever thread runs them: an
    // action of a batch released at submission (it reads no guest memory once staged) still running on the thread that
    // released it, and an action asked for after it (the next fence of the stream), which the old code ran at once on
    // the asking thread. The older fence then landed over the newer one, and a title waiting for the newer one waited
    // for ever (Split/Second, 60-90 s into a race).
    {
      renderer.WaitIdle();
      const uint32_t released_before = renderer.stats().batches_released;
      std::mutex order_mutex;
      std::condition_variable order_cv;
      bool first_started = false, first_go = false;
      std::thread::id first_thread;
      std::vector<int> order;
      // Vertices in pages no draw read before: the batch stages them, so it can be released before it has run.
      const uint32_t fresh = 0x1FC000;  // no other test reads it
      std::memset(g_memory + fresh, 0, 128);
      // Ahead of it, a batch held in flight 300 ms (SetCompletionDelay) that is never released (its logged exports land
      // once it has run): the draw's batch is released only when that one is done, on the completion thread, with the
      // first action attached by then.
      renderer.SetCompletionDelay(std::chrono::milliseconds(300));
      s.Defaults();
      s.Shader(0, t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0),
                                    t::CfExec(uc::ControlFlowOpcode::kExec, 2, 2, 0b0001),
                                    t::CfAlloc(uc::AllocType::kMemory, 0),
                                    t::CfExec(uc::ControlFlowOpcode::kExecEnd, 4, 2, 0)},
                                   words));
      s.Reg(0x2208, 0);
      stream_constants();
      s.Put({Type3(pm4::DRAW_INDX, 4), 0, 2u << 16 | 0u << 6 | 1u, indices, 1u << 30 | 2u});
      s.Reg(0x2208, 4);
      s.Run();
      s.Defaults();
      s.Shader(0, t::BuildFetchPositionShader());
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, fresh | 3, 2u | 32u << 2});  // vertices from guest memory
      s.DrawAuto(kTriangleStrip, 16);
      s.Run();
      renderer.WhenDone([&] {
        std::unique_lock lock(order_mutex);
        first_started = true, first_thread = std::this_thread::get_id();
        order_cv.notify_all();
        order_cv.wait_for(lock, std::chrono::seconds(5), [&] { return first_go; });
        order.push_back(1);
      });
      bool started;
      {
        std::unique_lock lock(order_mutex);
        started = order_cv.wait_for(lock, std::chrono::seconds(5), [&] { return first_started; });
      }
      renderer.WhenDone([&] {
        std::lock_guard lock(order_mutex);
        order.push_back(2);
      });
      {
        std::lock_guard lock(order_mutex);
        first_go = true;
      }
      order_cv.notify_all();
      renderer.WaitIdle();
      renderer.SetCompletionDelay(std::chrono::milliseconds(0));
      bool both;
      {
        std::unique_lock lock(order_mutex);
        both = order_cv.wait_for(lock, std::chrono::seconds(5), [&] { return order.size() == 2; });
      }
      // The waiter above may miss the last push (it is not notified): looked at once more after the wait.
      std::lock_guard lock(order_mutex);
      both = order.size() == 2;
      const uint32_t released = renderer.stats().batches_released - released_before;
      std::printf("gfx_render_tests: deferred writes in order: %u batch(es) released, first started %d on "
                  "another thread %d; order %d then %d\n",
                  released, int(started), int(first_thread != std::this_thread::get_id()),
                  order.size() > 0 ? order[0] : 0, order.size() > 1 ? order[1] : 0);
      CHECK(released >= 1 && started && first_thread != std::this_thread::get_id());
      CHECK(both && order[0] == 1 && order[1] == 2);
    }
    s.Shader(0, t::BuildFetchPositionShader());
    std::printf("gfx_render_tests: memexport: drawn %X, without rasterization %X, from DMA indices %X (elements written), "
                "%u dispatches\n", drawn, computed, indexed, dispatches);
    CHECK(counted && drawn == 0xF && computed == 0xF && indexed == 0xC && dispatches == 2 && g_memory[dest + 64] == 0xCD);
  }
  // Centroid interpolation: which interpolators the pixel shader samples at their centroid (none at 1x or with
  // centres only; all with centroids only; by SQ_INTERPOLATOR_CNTL's pattern, a set bit a centre, otherwise), and a
  // draw at 2x MSAA, centroids only, whose pixel shader exports interpolator 0 (the vertex position).
  {
    using vk::CentroidInterpolators;
    const uint32_t msaa2 = 1u << 16, msaa4 = 2u << 16;
    CHECK(CentroidInterpolators(0xF, 0, 0, 0) == 0);                       // 1x
    CHECK(CentroidInterpolators(0xF, msaa2, 1u << 2, 0) == 0);             // centres only (sc_sample_cntl, bit 2)
    CHECK(CentroidInterpolators(0xF, msaa2, 0, 0) == 0xF);                 // centroids only
    CHECK(CentroidInterpolators(0xF, msaa4, 2u << 2, 0x5u << 16) == 0xA);  // the pattern: 0 and 2 at centres
    std::vector<uint32_t> words;
    t::VertexFetch position;
    t::PushVertexFetch(words, position);
    t::Alu out_position, out_value;
    out_position.vector_mask = out_value.vector_mask = 0b1111, out_position.is_export = out_value.is_export = true;
    out_position.dest = uint32_t(uc::ExportRegister::kVSPosition), out_position.src1 = out_position.src2 = {1, true};
    out_value.dest = uint32_t(uc::ExportRegister::kVSInterpolator0), out_value.src1 = out_value.src2 = {1, true};
    t::PushAlu(words, out_position);
    t::PushAlu(words, out_value);
    s.Shader(0, t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0),
                                  t::CfExec(uc::ControlFlowOpcode::kExec, 2, 2, 0b0001),
                                  t::CfAlloc(uc::AllocType::kVsInterpolators, 0),
                                  t::CfExec(uc::ControlFlowOpcode::kExecEnd, 4, 1, 0)},
                                 words));
    s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, true}));
    Pixels p = scenario("centroid", nullptr, [&] {
      s.Reg(0x2000, 64u | 1u << 16);
      s.Reg(0x2302, 1);
      s.Put({Type0(0x210F, 6), Bits(32), Bits(32), Bits(-16), Bits(16), Bits(1), Bits(0)});
      s.Put({Type0(0x200E, 2), 0, 32u << 16 | 64u});
      s.Put({Type0(0x2080, 3), 0, 0, 32u << 16 | 64u});
      s.Reg(0x2181, 0);  // sc_sample_cntl: centroids only
      s.Vertices(0);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2302, 0);
    });
    s.Shader(0, t::BuildFetchPositionShader());
    s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
    // Interpolator 0 is the quad's position: x from -1 to 1 (red 0 at the left edge, 251 at the right pixel's centre,
    // 0.98), z 0.5 (blue), w 1 (alpha).
    const uint32_t left = p.At(0, 32), right = p.At(63, 32), middle = p.At(48, 20);
    std::printf("gfx_render_tests: centroid: %08X %08X %08X\n", left, right, middle);
    CHECK((left & 0xFF) == 0 && (right & 0xFF) >= 0xF8 && std::abs(int(middle >> 16 & 0xFF) - 128) <= 1 &&
          middle >> 24 == 0xFF && (middle & 0xFF) > 0x80);
  }
  // Render target formats: c0 written over the whole target of each format, read back as the host stores it.
  {
    struct Target {
      const char* name;
      uint32_t format;
      float c[4];
      uint32_t bytes;     // read back a texel
      int64_t expect[4];  // host components (UNORM8 bytes, SNORM16, half or float bits)
    };
    const Target targets[] = {
        {"k_8_8_8_8_GAMMA", 1, {1, 0, 1, 0}, 4, {255, 0, 255, 0}},
        // 10-bit components and a 2-bit alpha, kept at that precision (titles pack data into them).
        {"k_2_10_10_10", 2, {0.2f, 0.6f, 1, 0.4f}, 4, {205, 614, 1023, 1}},
        {"k_2_10_10_10_AS_10_10_10_10", 10, {0.2f, 0.6f, 1, 0.4f}, 4, {205, 614, 1023, 1}},
        {"k_2_10_10_10_FLOAT", 3, {0.5f, -2, 1024, 0.125f}, 8, {0x3800, 0xC000, 0x6400, 0x3000}},
        {"k_2_10_10_10_FLOAT_AS_16_16_16_16", 12, {0.5f, -2, 1024, 0.125f}, 8, {0x3800, 0xC000, 0x6400, 0x3000}},
        // The 16-bit fixed-point formats hold -32...32: the shader's 8 is a quarter of full scale.
        {"k_16_16", 4, {8, -16, 0, 0}, 4, {8192, -16384}},
        {"k_16_16_16_16", 5, {8, -16, 16, -8}, 8, {8192, -16384, 16384, -8192}},
        {"k_16_16_FLOAT", 6, {0.5f, -2, 0, 0}, 4, {0x3800, 0xC000}},
        {"k_32_FLOAT", 14, {3.25f, 0, 0, 0}, 4, {int64_t(Bits(3.25f))}},
    };
    for (const Target& target : targets) {
      const vk::SurfaceKey key{1536, kSize, target.format, 0};
      const float zero[4] = {};
      CHECK(renderer.ClearColor(key, zero));
      scenario(target.name, nullptr, [&] {
        s.Reg(0x2001, target.format << 16 | 1536);
        s.Vertices(0);
        s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(target.c[0]), Bits(target.c[1]), Bits(target.c[2]),
               Bits(target.c[3])});
        s.DrawAuto(kTriangleStrip, 4);
      });
      std::vector<uint8_t> bytes;
      CHECK(renderer.ReadBack(key, kSize, kSize, bytes));
      int64_t got[4] = {};
      if (bytes.size() == size_t(kSize) * kSize * target.bytes) {
        const uint8_t* texel = bytes.data() + (32 * kSize + 32) * target.bytes;
        const bool unorm8 = target.format == 1, unorm10 = target.format == 2 || target.format == 10;
        const bool snorm = target.format == 4 || target.format == 5;
        const uint32_t count = target.format == 14 ? 1 : target.bytes == 8 || unorm8 || unorm10 ? 4 : 2;
        for (uint32_t i = 0; i < count; ++i) {
          if (unorm10) {
            uint32_t v;
            std::memcpy(&v, texel, 4);
            got[i] = i < 3 ? (v >> (10 * i)) & 0x3FF : v >> 30;
          } else if (unorm8) {
            got[i] = texel[i];
          } else if (target.format == 14) {
            uint32_t v;
            std::memcpy(&v, texel, 4);
            got[i] = v;
          } else {
            uint16_t v;
            std::memcpy(&v, texel + 2 * i, 2);
            got[i] = snorm ? int16_t(v) : v;
          }
        }
      }
      bool ok = true;
      for (uint32_t i = 0; i < 4; ++i) ok &= std::llabs(got[i] - target.expect[i]) <= 1;
      std::printf("gfx_render_tests: target %s: %lld %lld %lld %lld%s\n", target.name, (long long)got[0], (long long)got[1],
                  (long long)got[2], (long long)got[3], ok ? "" : " (wrong)");
      CHECK(ok);
    }
    // A k_16_16_16_16 target resolved to a k_16_16_16_16 texture with an exponent bias of -4: the guest's values
    // (-32...32) divided by 16, as 16-bit unorm clamped to 0...1, in guest memory (tiled, 8 bytes a texel, 8-in-16),
    // as the reference packs them. Call of Duty: Black Ops's HDR chain (black, then green, before).
    {
      const uint32_t rect = kVertices + 0x800, resolved = 0xA0000;
      const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      std::memset(g_memory + resolved, 0xCD, kSize * kSize * 8);
      const vk::SurfaceKey key{1536, kSize, 5, 0};
      const float zero[4] = {};
      CHECK(renderer.ClearColor(key, zero));
      scenario("k_16_16_16_16 resolve", nullptr, [&] {
        s.Reg(0x2001, 5u << 16 | 1536);
        s.Vertices(0);
        s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(8), Bits(-16), Bits(16), Bits(-8)});
        s.DrawAuto(kTriangleStrip, 4);
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});  // vf0: the copy rectangle
        // Control (colour 0), base, pitch | height, info: endian 8-in-16, k_16_16_16_16, exponent bias -4.
        s.Put({Type0(0x2318, 4), 0u, resolved, kSize | kSize << 16, 1u | 26u << 7 | 0x3Cu << 16});
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      });
      // 8 / 16 = 0.5, -16 clamped to 0, 16 / 16 = 1, -8 clamped to 0.
      const int32_t expect[4] = {32768, 0, 65535, 0};
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < kSize; y += 7) {
        for (uint32_t x = 0; x < kSize; x += 7) {
          const uint8_t* texel = g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 3);
          for (uint32_t c = 0; c < 4; ++c) {
            const int32_t word = int32_t(uint16_t(texel[2 * c]) << 8 | texel[2 * c + 1]);
            wrong += std::abs(word - expect[c]) > 2;
          }
        }
      }
      std::printf("gfx_render_tests: k_16_16_16_16 resolve, bias -4: %u wrong words\n", wrong);
      CHECK(wrong == 0);
    }
    // A k_2_10_10_10 target resolved to a k_8_8_8_8 texture (Fable II's logo videos, black before: the resolve failed):
    // each component to 8 bits rounded to nearest, the 2-bit alpha too (1 -> 85), red and blue swapped when asked.
    // Without a bias on the GPU (a blit; read back into guest memory, the resolve being small), with one on the CPU.
    {
      const uint32_t rect = kVertices + 0x800, resolved = 0xA0000;
      const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      const vk::SurfaceKey key{1536, kSize, 2, 0};
      for (uint32_t swap = 0; swap < 2; ++swap) {
        for (int32_t bias : {0, -1}) {
          std::memset(g_memory + resolved, 0xCD, kSize * kSize * 4);
          const float zero[4] = {};
          CHECK(renderer.ClearColor(key, zero));
          const uint32_t on_gpu_before = renderer.stats().resolves_on_gpu;
          scenario("k_2_10_10_10 to k_8_8_8_8 resolve", nullptr, [&] {
            s.Reg(0x2001, 2u << 16 | 1536);
            s.Vertices(0);
            s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(0.2f), Bits(0.6f), Bits(1.0f), Bits(0.4f)});
            s.DrawAuto(kTriangleStrip, 4);
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
            // Control (colour 0), base, pitch | height, info: no endian swap, k_8_8_8_8, bias, red/blue swap.
            s.Put({Type0(0x2318, 4), 0u, resolved, kSize | kSize << 16,
                   6u << 7 | (uint32_t(bias) & 0x3F) << 16 | swap << 24});
            s.Reg(0x2208, 6);
            s.DrawAuto(8, 3);
            s.Reg(0x2208, 4);
          });
          renderer.WaitIdle();
          const bool on_gpu = renderer.stats().resolves_on_gpu != on_gpu_before;
          // 205/1023, 614/1023, 1, 1/3 of 255 (halved with the bias of -1).
          int32_t expect[4] = {51, 153, 255, 85};
          if (bias) expect[0] = 26, expect[1] = 77, expect[2] = 128, expect[3] = 43;
          if (swap) std::swap(expect[0], expect[2]);
          uint32_t wrong = 0;
          for (uint32_t y = 0; y < kSize; y += 7) {
            for (uint32_t x = 0; x < kSize; x += 7) {
              const uint8_t* texel = g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2);
              for (uint32_t c = 0; c < 4; ++c) wrong += std::abs(int32_t(texel[c]) - expect[c]) > 1;
            }
          }
          const uint8_t* first = g_memory + resolved;
          std::printf("gfx_render_tests: k_2_10_10_10 to k_8_8_8_8 resolve, swap %u, bias %d, on the %s: %u %u %u %u, %u wrong\n",
                      swap, bias, on_gpu ? "GPU" : "CPU", first[0], first[1], first[2], first[3], wrong);
          CHECK(wrong == 0);
          CHECK(on_gpu == (bias == 0));
        }
      }
    }
    // A resolve on the CPU over one kept on the GPU, not yet written back: guest memory holds the newer one's texels
    // once a texture reads there (the older one written back first, not after). Forza Motorsport 2 resolves its screen
    // on the GPU, then next frame its HDR scene on the CPU to the same base: the screen's bytes landed over the
    // HDR scene's. 384x192 texels: too large to be read back with the GPU resolve.
    {
      const uint32_t rect = kVertices + 0x800, resolved = 0xA0000, w = 384, h = 192;
      const float rv[3][2] = {{0, 0}, {float(w), 0}, {float(w), float(h)}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      std::memset(g_memory + resolved, 0xCD, size_t(w) * h * 4);
      const vk::SurfaceKey key{1536, w, 0, 0};
      const float zero[4] = {};
      CHECK(renderer.ClearColor(key, zero));
      const auto resolve = [&](float grey_or_red, int32_t bias) {
        scenario("resolve on the CPU over a GPU resolve", nullptr, [&] {
          s.Reg(0x2000, w);
          s.Reg(0x2001, 0u << 16 | 1536);
          s.Put({Type0(0x210F, 6), Bits(w / 2.0f), Bits(w / 2.0f), Bits(-float(h) / 2.0f), Bits(h / 2.0f), Bits(1), Bits(0)});
          s.Put({Type0(0x200E, 2), 0, h << 16 | w});
          s.Put({Type0(0x2080, 3), 0, 0, h << 16 | w});
          s.Vertices(0);
          const bool red = grey_or_red < 0;
          const float c = red ? 1.0f : grey_or_red;
          s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(c), Bits(red ? 0.0f : c), Bits(red ? 0.0f : c), Bits(1.0f)});
          s.DrawAuto(kTriangleStrip, 4);
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
          // Control (colour 0), base, pitch | height, info: no endian swap, k_8_8_8_8, the bias.
          s.Put({Type0(0x2318, 4), 0u, resolved, w | h << 16, 6u << 7 | (uint32_t(bias) & 0x3F) << 16});
          s.Reg(0x2208, 6);
          s.DrawAuto(8, 3);
          s.Reg(0x2208, 4);
          s.Reg(0x2000, kSize);
        });
      };
      const auto stats_before = renderer.stats();
      resolve(-1, 0);  // red, on the GPU, kept there
      const bool kept = renderer.stats().resolves_on_gpu == stats_before.resolves_on_gpu + 1 &&
                        renderer.stats().resolves_read_back == stats_before.resolves_read_back;
      resolve(0.6f, -1);  // grey, halved: on the CPU
      // What a texture over the destination does before reading guest memory.
      renderer.texture_cache()->BeforeMemoryRead()(resolved, resolved + w * h * 4);
      renderer.WaitIdle();
      const int32_t expect[4] = {77, 77, 77, 128};  // 153 / 2, alpha 255 / 2
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < h; y += 7) {
        for (uint32_t x = 0; x < w; x += 7) {
          const uint8_t* texel = g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), w, 2);
          for (uint32_t c = 0; c < 4; ++c) wrong += std::abs(int32_t(texel[c]) - expect[c]) > 1;
        }
      }
      const uint8_t* first = g_memory + resolved;
      std::printf("gfx_render_tests: resolve on the CPU over a GPU resolve (kept %u): %u %u %u %u, %u wrong\n", kept,
                  first[0], first[1], first[2], first[3], wrong);
      CHECK(kept);
      CHECK(wrong == 0);
    }
    // The same resolve on the GPU (Fixed16OnGpu) against the CPU path's words, bit for bit: a k_16_16_16_16 target
    // holding each pixel's position (parameter generation: 0.5 to 63.5, the range's top clamped), at 1x and at 2x
    // MSAA (the samples averaged), with exponent biases of -6, 0 and +1; the expected words computed from the
    // target's own 16-bit words as the CPU path computes them (sum of the samples rounded, times 32 and 2^bias,
    // clamped, rounded).
    {
      const uint32_t rect = kVertices + 0x800, dest = 0x180000;
      uint32_t wrong = 0, words = 0;
      const uint32_t fixed16_before = renderer.stats().resolves_fixed16_on_gpu;
      for (const uint32_t msaa : {0u, 1u}) {
        for (const int32_t bias : {-6, 0, 1}) {
          const uint32_t w = kSize, h = msaa ? kSize / 2 : kSize, sample_y = msaa ? 2 : 1;
          const float rv[3][2] = {{0, 0}, {float(w), 0}, {float(w), float(h)}};
          for (uint32_t i = 0; i < 3; ++i) {
            SetBig(rect + 8 * i, Bits(rv[i][0]));
            SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
          }
          std::memset(g_memory + dest, 0xCD, size_t(w) * h * 8);
          const vk::SurfaceKey target{1536, kSize, 5, 0};
          const float zero[4] = {};
          CHECK(renderer.ClearColor(target, zero));
          scenario("k_16_16_16_16 resolve on the GPU", nullptr, [&] {
            s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, true}));
            s.Reg(0x2000, w | msaa << 16);  // RB_SURFACE_INFO: the pitch in pixels, the MSAA mode
            s.Reg(0x2001, 5u << 16 | 1536);  // RB_COLOR_INFO: k_16_16_16_16 at tile 1536
            s.Reg(0x2302, 1);
            s.Put({Type0(0x210F, 6), Bits(w / 2.0f), Bits(w / 2.0f), Bits(-float(h) / 2.0f), Bits(h / 2.0f), Bits(1), Bits(0)});
            s.Put({Type0(0x200E, 2), 0, h << 16 | w});
            s.Put({Type0(0x2080, 3), 0, 0, h << 16 | w});
            s.Reg(0x2180, 1u << 18);  // SQ_PROGRAM_CNTL: param_gen
            s.Reg(0x2181, 0);
            s.Vertices(0);
            s.DrawAuto(kTriangleStrip, 4);
            s.Reg(0x2180, 0);
            s.Reg(0x2302, 0);
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});  // vf0: the copy rectangle
            // Control (colour 0; at 2x samples 0 and 1 averaged), base, pitch | height, info: endian 8-in-16,
            // k_16_16_16_16, the bias.
            s.Put({Type0(0x2318, 4), (msaa ? 4u : 0u) << 4, dest, w | h << 16, 1u | 26u << 7 | (uint32_t(bias) & 0x3F) << 16});
            s.Reg(0x2208, 6);
            s.DrawAuto(8, 3);
            s.Reg(0x2208, 4);
            s.Reg(0x2000, kSize);
          });
          std::vector<uint8_t> samples;
          CHECK(renderer.ReadBack(target, w, h * sample_y, samples));
          if (samples.size() != size_t(w) * h * sample_y * 8) {
            ++wrong;
            continue;
          }
          const float scale = std::ldexp(1.0f, bias);
          for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
              const uint8_t* texel = g_memory + dest + vk::TiledOffset2D(int32_t(x), int32_t(y), w, 3);
              for (uint32_t c = 0; c < 4; ++c) {
                int32_t sum = 0;
                for (uint32_t k = 0; k < sample_y; ++k) {
                  int16_t word;
                  std::memcpy(&word, samples.data() + ((size_t(y) * sample_y + k) * w + x) * 8 + 2 * c, 2);
                  sum += word;
                }
                const int16_t word = int16_t(std::lround(float(sum) / float(sample_y)));
                const float value = float(word) * (32.0f / 32767.0f) * scale;
                const uint16_t expect = uint16_t(std::lround(std::clamp(value, 0.0f, 1.0f) * 65535.0f));
                const uint16_t got = uint16_t(uint16_t(texel[2 * c]) << 8 | texel[2 * c + 1]);
                wrong += got != expect;
                ++words;
              }
            }
          }
        }
      }
      s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));  // the copy rectangle back to the whole target for the checks below
      const uint32_t on_gpu = renderer.stats().resolves_fixed16_on_gpu - fixed16_before;
      std::printf("gfx_render_tests: k_16_16_16_16 resolves on the GPU (1x and 2x MSAA, bias -6, 0, 1): %u of %u words "
                  "differ from the CPU path's, %u on the GPU\n", wrong, words, on_gpu);
      CHECK(wrong == 0 && words == 3 * (kSize * kSize + kSize * kSize / 2) * 4 && on_gpu == 6);
    }
    // A k_8_8_8_8 target resolved to a k_8 texture on the GPU (an R8 image, written back as the CPU reads it) against
    // the CPU path (SetCpuResolves), byte for byte over the tiled destination: a grid of 8x8 blocks of distinct
    // colours, at 1x and at 2x MSAA (samples averaged), whole and part of the target, into destinations as wide as the
    // copy and wider. Fable II resolves its 1120x720 k_8_8_8_8 target to k_8 every frame (on the CPU path before: a
    // wait for the GPU to be idle each time).
    {
      const uint32_t rect = kVertices + 0x800, dest = 0x180000;
      uint32_t cases = 0, wrong = 0, bytes = 0, on_gpu = 0, on_cpu = 0;
      for (const uint32_t msaa : {0u, 1u}) {
        for (const auto [w, h, pitch] : {std::array<uint32_t, 3>{64, 64, 64}, {48, 40, 64}, {64, 32, 160}}) {
          const uint32_t rows = msaa ? h / 2 : h;
          std::vector<uint8_t> result[2];
          for (const bool cpu : {true, false}) {
            const float rv[3][2] = {{0, 0}, {float(w), 0}, {float(w), float(rows)}};
            for (uint32_t i = 0; i < 3; ++i) {
              SetBig(rect + 8 * i, Bits(rv[i][0]));
              SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
            }
            const size_t span = size_t(pitch) * ((rows + 31) & ~31u);
            std::memset(g_memory + dest, 0xCD, span);
            const vk::SurfaceKey target{1536, kSize, 0, 0};
            const float zero[4] = {};
            CHECK(renderer.ClearColor(target, zero));
            renderer.SetCpuResolves(cpu);
            const auto before = renderer.stats();
            scenario("k_8 resolve", nullptr, [&] {
              s.Reg(0x2000, kSize | msaa << 16);
              s.Reg(0x2001, 0u << 16 | 1536);
              s.Reg(0x2302, 1);
              s.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(rows) / 2.0f), Bits(rows / 2.0f),
                     Bits(1), Bits(0)});
              s.Vertices(0);
              for (uint32_t by = 0; by < rows; by += 8) {
                for (uint32_t bx = 0; bx < kSize; bx += 8) {
                  s.Put({Type0(0x200E, 2), by << 16 | bx, (by + 8) << 16 | (bx + 8)});
                  s.Color((bx * 29 + by * 7 + 3) & 0xFF, (bx + by) & 0xFF, 9, 255);
                  s.DrawAuto(kTriangleStrip, 4);
                }
              }
              s.Put({Type0(0x200E, 2), 0, kSize << 16 | kSize});
              s.Reg(0x2302, 0);
              s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
              // Control (colour 0; at 2x samples 0 and 1 averaged), base, pitch | height, info: k_8, no swap.
              s.Put({Type0(0x2318, 4), (msaa ? 4u : 0u) << 4, dest, pitch | rows << 16, 2u << 7});
              s.Reg(0x2208, 6);
              s.DrawAuto(8, 3);
              s.Reg(0x2208, 4);
              s.Reg(0x2000, kSize);
            });
            renderer.texture_cache()->BeforeMemoryRead()(dest, dest + uint32_t(span));
            renderer.WaitIdle();
            const auto after = renderer.stats();
            (cpu ? on_cpu : on_gpu) += uint32_t(cpu ? after.resolves_read_back - before.resolves_read_back
                                                    : after.resolves_on_gpu - before.resolves_on_gpu);
            result[cpu].assign(g_memory + dest, g_memory + dest + span);
          }
          ++cases;
          bytes += uint32_t(result[0].size());
          for (size_t i = 0; i < result[0].size(); ++i) wrong += result[0][i] != result[1][i];
        }
      }
      renderer.SetCpuResolves(false);
      SetBig(rect + 8 * 2, Bits(float(kSize)));
      SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
      std::printf("gfx_render_tests: k_8 resolves on the GPU against the CPU path (%u cases, 1x and 2x MSAA): %u of %u "
                  "bytes differ; %u on the GPU, %u on the CPU\n", cases, wrong, bytes, on_gpu, on_cpu);
      CHECK(wrong == 0 && on_gpu == cases && on_cpu == cases);
    }
    // A half-float host target (k_2_10_10_10_FLOAT, k_16_16_16_16_FLOAT) resolved to a k_8_8_8_8 and to a k_2_10_10_10
    // texture on the GPU (the compute pass, written back as the CPU reads it) against the CPU path (SetCpuResolves), byte for byte over the
    // tiled destination: 8x8 blocks of distinct colours from -0.25 to 1.75, then in each block the target's lower-left
    // triangle in another colour. At 1x and at 2x MSAA (samples averaged), the red/blue swap on and off, biases of 0, -1
    // and 1, byte orders none and 8-in-32, into destinations as wide as the copy and wider, and rectangles that do not
    // start at the target's corner nor have a multiple of 8 pixels.
    {
      const uint32_t rect = kVertices + 0x800, dest = 0x200000;
      uint32_t cases = 0, wrong = 0, bytes = 0, on_gpu = 0, on_cpu = 0, converted = 0, expect_on_gpu = 0;
      size_t fewest = 256;  // distinct byte values in a destination
      for (const auto [format, dest_format] : {std::array<uint32_t, 2>{3, 6}, {7, 6}, {3, 7}, {7, 7}, {12, 7}}) {
        for (const uint32_t msaa : {0u, 1u}) {
          for (const auto [w, h, pitch, left, top] : {std::array<uint32_t, 5>{64, 64, 64, 0, 0}, {48, 40, 160, 0, 0},
                                                      {37, 22, 96, 8, 8}}) {
            for (const uint32_t swap : {0u, 1u}) {
              for (const int32_t bias : {0, -1, 1}) {
                const uint32_t rows = msaa ? h / 2 : h, high = msaa ? kSize / 2 : kSize, endian = bias ? 2u : 0u;
                std::vector<uint8_t> result[2];
                for (const bool cpu : {true, false}) {
                  const float x0 = float(left), y0 = float(top), x1 = float(left + w), y1 = float(top + rows);
                  const float rv[3][2] = {{x0, y0}, {x1, y0}, {x1, y1}};
                  for (uint32_t i = 0; i < 3; ++i) {
                    SetBig(rect + 8 * i, Bits(rv[i][0]));
                    SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
                  }
                  const size_t span = size_t(pitch) * ((top + rows + 31) & ~31u) * 4;
                  std::memset(g_memory + dest, 0xCD, span);
                  const vk::SurfaceKey target{1536, kSize, format, 0};
                  const float zero[4] = {};
                  CHECK(renderer.ClearColor(target, zero));
                  renderer.SetCpuResolves(cpu);
                  const auto before = renderer.stats();
                  scenario("half floats to k_8_8_8_8 / k_2_10_10_10 resolve", nullptr, [&] {
                    s.Reg(0x2000, kSize | msaa << 16);
                    s.Reg(0x2001, format << 16 | 1536);
                    s.Reg(0x2302, 1);
                    s.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(high) / 2.0f), Bits(high / 2.0f),
                           Bits(1), Bits(0)});
                    s.Vertices(0);
                    std::mt19937 rng(format * 64 + msaa);
                    const auto colour = [&] {
                      const auto value = [&] { return Bits(-0.25f + 2.0f * float(rng() & 0xFFFFFF) / 16777215.0f); };
                      const uint32_t r = value(), g = value(), b = value(), a = value();
                      s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, r, g, b, a});
                    };
                    for (uint32_t by = 0; by < high; by += 8) {
                      for (uint32_t bx = 0; bx < kSize; bx += 8) {
                        s.Put({Type0(0x200E, 2), by << 16 | bx, (by + 8) << 16 | (bx + 8)});
                        colour();
                        s.DrawAuto(kTriangleStrip, 4);
                        colour();
                        s.DrawAuto(kTriangleStrip, 3);
                      }
                    }
                    s.Put({Type0(0x200E, 2), 0, kSize << 16 | kSize});
                    s.Reg(0x2302, 0);
                    s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
                    // Control (colour 0; at 2x samples 0 and 1 averaged), base, pitch | height, info: the byte order,
                    // the format, the bias, the swap.
                    s.Put({Type0(0x2318, 4), (msaa ? 4u : 0u) << 4, dest, pitch | (top + rows) << 16,
                           endian | dest_format << 7 | (uint32_t(bias) & 0x3F) << 16 | swap << 24});
                    s.Reg(0x2208, 6);
                    s.DrawAuto(8, 3);
                    s.Reg(0x2208, 4);
                    s.Reg(0x2000, kSize);
                  });
                  renderer.texture_cache()->BeforeMemoryRead()(dest, dest + uint32_t(span));
                  renderer.WaitIdle();
                  const auto after = renderer.stats();
                  (cpu ? on_cpu : on_gpu) += uint32_t(cpu ? after.resolves_read_back - before.resolves_read_back
                                                          : after.resolves_on_gpu - before.resolves_on_gpu);
                  converted += after.resolves_half_to_8_on_gpu - before.resolves_half_to_8_on_gpu +
                               after.resolves_half_to_10_on_gpu - before.resolves_half_to_10_on_gpu;
                  result[cpu].assign(g_memory + dest, g_memory + dest + span);
                }
                ++cases;
                expect_on_gpu += dest_format == 6 || renderer.ConvertsHalfTo10OnGpu();
                bytes += uint32_t(result[0].size());
                std::set<uint8_t> values;
                for (size_t i = 0; i < result[0].size(); ++i) {
                  wrong += result[0][i] != result[1][i];
                  values.insert(result[1][i]);
                }
                fewest = std::min(fewest, values.size());
              }
            }
          }
        }
      }
      renderer.SetCpuResolves(false);
      s.Reg(0x2001, 0);
      SetBig(rect + 8 * 2, Bits(float(kSize)));
      SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
      std::printf("gfx_render_tests: half floats to k_8_8_8_8 and k_2_10_10_10 on the GPU against the CPU path (%u cases): %u of %u bytes "
                  "differ; %u on the GPU (%u converted), %u on the CPU; at least %zu byte values in each\n", cases, wrong, bytes,
                  on_gpu, converted, on_cpu, fewest);
      CHECK(wrong == 0 && on_gpu == expect_on_gpu && converted == expect_on_gpu && on_cpu == cases && fewest > 10);
    }
    // A k_8_8_8_8 target resolved to a k_1_5_5_5 texture on the GPU (the compute pass into an R16_UINT image, written
    // back with its 5-bit fields exchanged) against the CPU path (SetCpuResolves), byte for byte over the tiled
    // destination: 8x8 blocks of distinct colours (all four components vary, alpha across 127/128), then in each block
    // (scissored to it) the target's lower-left triangle in the block's complement colour, so at 2x the pixels the
    // triangle's edge crosses average two samples summing to 255 (each component on the rounding's half). At 1x, at 2x (samples averaged, sample 1 alone), the red/blue swap
    // on and off, the four byte orders that move 16-bit texels (8-in-32 and 16-in-32 at a bias of -1 and 1), whole
    // and part of the target, into destinations as wide as the copy and wider. Fable II resolves 8_8_8_8 to k_1_5_5_5
    // swapped at 256..32 square, four a frame (on the CPU path before: a wait for the GPU to be idle each time).
    {
      const uint32_t rect = kVertices + 0x800, dest = 0x200000;
      uint32_t cases = 0, wrong = 0, bytes = 0, on_gpu = 0, on_cpu = 0;
      struct Samples {
        uint32_t msaa, select;
      };
      for (const Samples sampled : {Samples{0, 0}, Samples{1, 4}, Samples{1, 1}}) {
        for (const auto [w, h, pitch] : {std::array<uint32_t, 3>{64, 64, 64}, {48, 40, 160}}) {
          for (const uint32_t swap : {0u, 1u}) {
            for (const uint32_t endian : {0u, 1u, 2u, 3u}) {
              const uint32_t msaa = sampled.msaa, rows = msaa ? h / 2 : h;
              const int32_t bias = endian == 2 ? -1 : endian == 3 ? 1 : 0;
              std::vector<uint8_t> result[2];
              for (const bool cpu : {true, false}) {
                const float rv[3][2] = {{0, 0}, {float(w), 0}, {float(w), float(rows)}};
                for (uint32_t i = 0; i < 3; ++i) {
                  SetBig(rect + 8 * i, Bits(rv[i][0]));
                  SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
                }
                const size_t span = size_t(pitch) * ((rows + 31) & ~31u) * 2 + 4096;
                std::memset(g_memory + dest, 0xCD, span);
                const vk::SurfaceKey target{1536, kSize, 0, 0};
                const float zero[4] = {};
                CHECK(renderer.ClearColor(target, zero));
                renderer.SetCpuResolves(cpu);
                const auto before = renderer.stats();
                scenario("k_1_5_5_5 resolve", nullptr, [&] {
                  s.Reg(0x2000, kSize | msaa << 16);
                  s.Reg(0x2001, 0u << 16 | 1536);
                  s.Reg(0x2302, 1);
                  s.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(rows) / 2.0f),
                         Bits(rows / 2.0f), Bits(1), Bits(0)});
                  s.Vertices(0);
                  for (uint32_t by = 0; by < rows; by += 8) {
                    for (uint32_t bx = 0; bx < kSize; bx += 8) {
                      const uint32_t c[4] = {(bx * 29 + by * 7 + 3) & 0xFF, (bx * 13 + by * 31 + 50) & 0xFF,
                                             (bx * 5 + by * 17 + 200) & 0xFF, (bx * 3 + by * 11 + 120) & 0xFF};
                      s.Put({Type0(0x200E, 2), by << 16 | bx, (by + 8) << 16 | (bx + 8)});
                      s.Color(c[0], c[1], c[2], c[3]);
                      s.DrawAuto(kTriangleStrip, 4);
                      s.Color(255 - c[0], 255 - c[1], 255 - c[2], 255 - c[3]);
                      s.DrawAuto(kTriangleList, 3);
                    }
                  }
                  s.Put({Type0(0x200E, 2), 0, kSize << 16 | kSize});
                  s.Reg(0x2302, 0);
                  s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
                  // Control (colour 0, the samples), base, pitch | height, info: the byte order, k_1_5_5_5, the bias,
                  // the swap.
                  s.Put({Type0(0x2318, 4), sampled.select << 4, dest, pitch | rows << 16,
                         endian | 3u << 7 | (uint32_t(bias) & 0x3F) << 16 | swap << 24});
                  s.Reg(0x2208, 6);
                  s.DrawAuto(8, 3);
                  s.Reg(0x2208, 4);
                  s.Reg(0x2000, kSize);
                });
                renderer.texture_cache()->BeforeMemoryRead()(dest, dest + uint32_t(span));
                renderer.WaitIdle();
                const auto after = renderer.stats();
                (cpu ? on_cpu : on_gpu) += uint32_t(cpu ? after.resolves_read_back - before.resolves_read_back
                                                        : after.resolves_1555_on_gpu - before.resolves_1555_on_gpu);
                result[cpu].assign(g_memory + dest, g_memory + dest + span);
              }
              ++cases;
              bytes += uint32_t(result[0].size());
              for (size_t i = 0; i < result[0].size(); ++i) wrong += result[0][i] != result[1][i];
            }
          }
        }
      }
      renderer.SetCpuResolves(false);
      // A k_1_5_5_5 texture over such a resolve, its write-back not forced: copied from the resolve's R16_UINT image
      // (one GPU copy, no source miss), with no wait for the resolve's batch and no upload from memory.
      const bool gpu_1555 = renderer.Converts1555OnGpu();
      uint32_t texture_copies = 0, texture_misses = 0, texture_waits = 0, texture_uploads = 0;
      if (vk::TextureCache* cache = renderer.texture_cache()) {
        const uint32_t endian = 1, swap = 1;
        const float rv[3][2] = {{0, 0}, {64, 0}, {64, 64}};
        for (uint32_t i = 0; i < 3; ++i) {
          SetBig(rect + 8 * i, Bits(rv[i][0]));
          SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
        }
        std::memset(g_memory + dest, 0xCD, 64 * 64 * 2);
        const float zero[4] = {};
        CHECK(renderer.ClearColor({1536, kSize, 0, 0}, zero));
        cache->source_misses().clear();
        scenario("k_1_5_5_5 resolve under a texture", nullptr, [&] {
          s.Reg(0x2001, 0u << 16 | 1536);
          s.Vertices(0);
          s.Color(200, 100, 50, 255);
          s.DrawAuto(kTriangleStrip, 4);
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
          s.Put({Type0(0x2318, 4), 0u, dest, 64u | 64u << 16, endian | 3u << 7 | swap << 24});
          s.Reg(0x2208, 6);
          s.DrawAuto(8, 3);
          s.Reg(0x2208, 4);
        });
        const auto before = renderer.stats();
        const uint32_t copies_before = cache->gpu_copies();
        // k_1_5_5_5, 64x64, tiled, pitch 64, 8-in-16.
        const uint32_t fetch[6] = {2u | (64u / 32) << 22 | 1u << 31, dest | 3u | endian << 6, 63u | 63u << 13,
                                   0x688u << 1, 0, 1u << 9};
        std::string error;
        CHECK(cache->View(fetch, vk::TextureCache::ViewType::k2DArray, error) != VK_NULL_HANDLE);
        const auto after = renderer.stats();
        texture_copies = cache->gpu_copies() - copies_before;
        for (const auto& [why, miss] : cache->source_misses()) {
          std::printf("gfx_render_tests:   miss: %s\n", vk::TextureCache::FormatSourceMiss(why, miss).c_str());
          texture_misses += miss.count;
        }
        cache->source_misses().clear();
        texture_waits = after.resolve_read_waits - before.resolve_read_waits;
        texture_uploads = after.texture_uploads - before.texture_uploads;
        renderer.WaitIdle();
      }
      std::printf("gfx_render_tests: a k_1_5_5_5 texture over a GPU k_1_5_5_5 resolve: %u copies, %u misses, %u waits, "
                  "%u uploads\n", texture_copies, texture_misses, texture_waits, texture_uploads);
      CHECK(!gpu_1555 || !renderer.texture_cache() ||
            (texture_copies == 1 && texture_misses == 0 && texture_waits == 0 && texture_uploads == 0));
      SetBig(rect + 8 * 1, Bits(float(kSize)));
      SetBig(rect + 8 * 2, Bits(float(kSize)));
      SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
      std::printf("gfx_render_tests: k_1_5_5_5 resolves on the GPU against the CPU path (%u cases, 1x and 2x MSAA, swap "
                  "on and off, 4 byte orders): %u of %u bytes differ; %u on the GPU%s, %u on the CPU\n",
                  cases, wrong, bytes, on_gpu, gpu_1555 ? "" : " (no R16_UINT storage images)", on_cpu);
      CHECK(wrong == 0 && on_gpu == (gpu_1555 ? cases : 0) && on_cpu == cases);
    }
    // A k_16_16_16_16 target resolved to k_16_16_16_16_FLOAT and k_8_8_8_8 textures, against the reference's resolve
    // shaders (resolve_full_64bpp / resolve_full_32bpp): each sample's word times 32/32767, no lower than -1, the
    // samples summed, times 2^bias / samples; then half floats (8-in-16), or clamped to 0...1 and rounded to 8 bits
    // (red and blue swapped when the destination asks). The target holds each pixel's position (0.5 to 63.5, the
    // range's top clamped), or a constant colour with values under -1 (kept at -1) and between -1 and 0; at 1x, at 2x
    // MSAA with samples 0 and 1 averaged (both on the GPU) and with sample 1 alone (the CPU path); biases -6, 0 and 1.
    // Split/Second's HDR, bloom and luminance chain (magenta and garbled before: refused).
    {
      const uint32_t rect = kVertices + 0x800, dest = 0x180000;
      auto half_rte = [](float f) -> uint16_t {
        const uint32_t b = std::bit_cast<uint32_t>(f);
        const uint32_t sign = (b >> 16) & 0x8000;
        const float a = std::fabs(f);
        if (a >= 65520.0f) return uint16_t(sign | 0x7C00);
        if (a < 6.103515625e-05f) return uint16_t(sign | uint32_t(std::nearbyint(a * 16777216.0f)));  // subnormal, ties to even
        const int32_t e = int32_t((b >> 23) & 0xFF) - 127 + 15;
        uint32_t h = uint32_t(e) << 10 | ((b & 0x7FFFFF) >> 13);
        const uint32_t rest = b & 0x1FFF;
        if (rest > 0x1000 || (rest == 0x1000 && (h & 1))) ++h;
        return uint16_t(sign | h);
      };
      uint32_t wrong = 0, values = 0, scenarios = 0, refused = 0;
      const uint32_t converted_before = renderer.stats().resolves_fixed16_converted;
      uint32_t expect_on_gpu = 0;
      // dest: 32 half floats; 6 8-bit; 6 + swap.
      for (const uint32_t kind : {0u, 1u, 2u}) {
        for (const uint32_t msaa : {0u, 1u}) {
          for (const uint32_t select : msaa ? std::vector<uint32_t>{4u, 1u} : std::vector<uint32_t>{0u}) {
            for (const int32_t bias : {-6, 0, 1}) {
              for (const bool positions : {true, false}) {
                const uint32_t dest_format = kind == 0 ? 32 : 6, swap = kind == 2 ? 1 : 0, bytes = kind == 0 ? 8 : 4;
                const uint32_t w = kSize, h = msaa ? kSize / 2 : kSize, sample_y = msaa ? 2 : 1;
                const float rv[3][2] = {{0, 0}, {float(w), 0}, {float(w), float(h)}};
                for (uint32_t i = 0; i < 3; ++i) {
                  SetBig(rect + 8 * i, Bits(rv[i][0]));
                  SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
                }
                std::memset(g_memory + dest, 0xCD, size_t(w) * h * bytes);
                const vk::SurfaceKey target{1536, kSize, 5, 0};
                const float zero[4] = {};
                CHECK(renderer.ClearColor(target, zero));
                const uint32_t failed_before = renderer.stats().failed;
                scenario("k_16_16_16_16 resolve to k_16_16_16_16_FLOAT / k_8_8_8_8", nullptr, [&] {
                  s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0),
                                                         {0, positions}));
                  s.Reg(0x2000, w | msaa << 16);   // RB_SURFACE_INFO: the pitch in pixels, the MSAA mode
                  s.Reg(0x2001, 5u << 16 | 1536);  // RB_COLOR_INFO: k_16_16_16_16 at tile 1536
                  s.Reg(0x2302, 1);
                  s.Put({Type0(0x210F, 6), Bits(w / 2.0f), Bits(w / 2.0f), Bits(-float(h) / 2.0f), Bits(h / 2.0f), Bits(1),
                         Bits(0)});
                  s.Put({Type0(0x200E, 2), 0, h << 16 | w});
                  s.Put({Type0(0x2080, 3), 0, 0, h << 16 | w});
                  if (positions) s.Reg(0x2180, 1u << 18);  // SQ_PROGRAM_CNTL: param_gen
                  s.Reg(0x2181, 0);
                  s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(8.0f), Bits(-16.0f), Bits(0.75f), Bits(-0.5f)});
                  s.Vertices(0);
                  s.DrawAuto(kTriangleStrip, 4);
                  s.Reg(0x2180, 0);
                  s.Reg(0x2302, 0);
                  s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});  // vf0: the copy rectangle
                  // Control (colour 0, the samples), base, pitch | height, info: endian (8-in-16 for half floats, none
                  // for 8-bit), the format, the bias, the red/blue swap.
                  s.Put({Type0(0x2318, 4), select << 4, dest, w | h << 16,
                         (kind == 0 ? 1u : 0u) | dest_format << 7 | (uint32_t(bias) & 0x3F) << 16 | swap << 24});
                  s.Reg(0x2208, 6);
                  s.DrawAuto(8, 3);
                  s.Reg(0x2208, 4);
                  s.Reg(0x2000, kSize);
                });
                renderer.Flush();
                renderer.WaitIdle();
                refused += renderer.stats().failed - failed_before;
                ++scenarios;
                expect_on_gpu += !(msaa && select == 1) && !(kind == 0 && swap);
                std::vector<uint8_t> samples;
                CHECK(renderer.ReadBack(target, w, h * sample_y, samples));
                if (samples.size() != size_t(w) * h * sample_y * 8) {
                  ++wrong;
                  continue;
                }
                const uint32_t first = msaa ? (select == 1 ? 1 : 0) : 0, count = msaa && select == 4 ? 2 : 1;
                const float factor = std::ldexp(1.0f, bias) / float(count);
                for (uint32_t y = 0; y < h; ++y) {
                  for (uint32_t x = 0; x < w; ++x) {
                    float v[4] = {};
                    for (uint32_t k = first; k < first + count; ++k) {
                      for (uint32_t c = 0; c < 4; ++c) {
                        int16_t word;
                        std::memcpy(&word, samples.data() + ((size_t(y) * sample_y + k) * w + x) * 8 + 2 * c, 2);
                        v[c] += std::max(float(word) * (32.0f / 32767.0f), -1.0f);
                      }
                    }
                    const uint8_t* texel = g_memory + dest + vk::TiledOffset2D(int32_t(x), int32_t(y), w, kind == 0 ? 3 : 2);
                    for (uint32_t c = 0; c < 4; ++c) {
                      const float value = v[c] * factor;
                      if (kind == 0) {
                        const int32_t expect = half_rte(value);
                        const int32_t got = int32_t(uint16_t(texel[2 * c]) << 8 | texel[2 * c + 1]);
                        wrong += std::abs(got - expect) > 1;  // the driver's rounding of the half (to nearest or not)
                      } else {
                        const uint32_t expect = uint32_t(std::floor(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f));
                        wrong += texel[swap && c != 1 && c != 3 ? 2 - c : c] != expect;
                      }
                      ++values;
                    }
                  }
                }
              }
            }
          }
        }
      }
      s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
      const uint32_t converted = renderer.stats().resolves_fixed16_converted - converted_before;
      std::printf("gfx_render_tests: k_16_16_16_16 resolves to k_16_16_16_16_FLOAT and k_8_8_8_8 (%u, %u refused): %u of "
                  "%u values differ from the reference's, %u converted on the GPU (of %u)\n",
                  scenarios, refused, wrong, values, converted, expect_on_gpu);
      CHECK(refused == 0 && wrong == 0 && values == 3 * 3 * 2 * (kSize * kSize + 2 * kSize * kSize / 2) * 4 &&
            converted == expect_on_gpu);
    }
    // A k_8_8_8_8 target resolved to k_8 and k_1_5_5_5 textures, and k_16_16_16_16_FLOAT and
    // k_2_10_10_10_FLOAT_AS_16_16_16_16 targets to k_2_10_10_10, k_16_16_16_16 and k_8_8_8_8 ones (Grand Theft Auto
    // IV's, swapped, refused before), against the reference's
    // resolve: the samples averaged as floats, times 2^bias, red and blue swapped when asked; k_8 the first component,
    // the others all four packed 5:5:5:1 (red low; 8-in-16 and 8-in-32, two texels a word), 10:10:10:2 (8-in-32) or
    // 16:16:16:16 (8-in-16), each clamped to 0...1 and rounded. The target holds each pixel's position or a constant
    // colour (over 1, under 0, and between); at 1x and 2x MSAA (both samples averaged, sample 1 alone); biases -6 and
    // 0. Forza Motorsport 2's race (its luminance chain to k_8, its HDR scene to k_2_10_10_10; refused before, the
    // scene black), Fable II's k_1_5_5_5 maps and Far Cry 3's k_16_16_16_16 HDR chain (refused before).
    {
      const uint32_t rect = kVertices + 0x800, dest = 0x180000;
      auto half_to_float = [](uint16_t h) {
        const uint32_t sign = uint32_t(h & 0x8000) << 16, e = (h >> 10) & 0x1F, m = h & 0x3FF;
        if (!e) return std::bit_cast<float>(sign) + (sign ? -1.0f : 1.0f) * float(m) * std::ldexp(1.0f, -24);
        if (e == 31) return std::bit_cast<float>(sign | 0x7F800000u | m << 13);
        return std::bit_cast<float>(sign | (e + 112) << 23 | m << 13);
      };
      uint32_t wrong = 0, values = 0, scenarios = 0, refused = 0, expect_values = 0;
      const uint32_t converted_before = renderer.stats().resolves_unorm_converted;
      const uint32_t on_gpu_before = renderer.stats().resolves_on_gpu;
      struct Case {
        uint32_t target_format, dest_format, endian;
      };
      const Case cases[] = {{0, 2, 0}, {7, 7, 2}, {12, 7, 2}, {0, 3, 1}, {0, 3, 2}, {7, 26, 1}, {12, 26, 1},
                            {7, 6, 2}, {12, 6, 2}, {12, 6, 0}};
      for (const Case& c : cases) {
        const uint32_t target_format = c.target_format, dest_format = c.dest_format, endian = c.endian;
        const uint32_t target_bytes = target_format == 0 ? 4 : 8;
        for (const uint32_t msaa : {0u, 1u}) {
          for (const uint32_t select : msaa ? std::vector<uint32_t>{4u, 1u} : std::vector<uint32_t>{0u}) {
            for (const int32_t bias : {-6, 0}) {
              for (const uint32_t swap : {0u, 1u}) {
                for (const bool positions : {true, false}) {
                  const uint32_t w = kSize, h = msaa ? kSize / 2 : kSize, sample_y = msaa ? 2 : 1;
                  const uint32_t dest_bytes = dest_format == 2 ? 1 : dest_format == 3 ? 2 : dest_format == 26 ? 8 : 4;
                  const uint32_t bpp_log2 = dest_bytes == 1 ? 0 : dest_bytes == 2 ? 1 : dest_bytes == 4 ? 2 : 3;
                  const float rv[3][2] = {{0, 0}, {float(w), 0}, {float(w), float(h)}};
                  for (uint32_t i = 0; i < 3; ++i) {
                    SetBig(rect + 8 * i, Bits(rv[i][0]));
                    SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
                  }
                  std::memset(g_memory + dest, 0xCD, size_t(w) * h * dest_bytes);
                  const vk::SurfaceKey target{1536, kSize, target_format, 0};
                  const float zero[4] = {};
                  CHECK(renderer.ClearColor(target, zero));
                  const uint32_t failed_before = renderer.stats().failed;
                  scenario("resolve to k_8 / k_2_10_10_10", nullptr, [&] {
                    s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0),
                                                           {0, positions}));
                    s.Reg(0x2000, w | msaa << 16);
                    s.Reg(0x2001, target_format << 16 | 1536);
                    s.Reg(0x2302, 1);
                    s.Put({Type0(0x210F, 6), Bits(w / 2.0f), Bits(w / 2.0f), Bits(-float(h) / 2.0f), Bits(h / 2.0f), Bits(1),
                           Bits(0)});
                    s.Put({Type0(0x200E, 2), 0, h << 16 | w});
                    s.Put({Type0(0x2080, 3), 0, 0, h << 16 | w});
                    if (positions) s.Reg(0x2180, 1u << 18);
                    s.Reg(0x2181, 0);
                    s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(0.3f), Bits(2.5f), Bits(0.75f), Bits(-0.5f)});
                    s.Vertices(0);
                    s.DrawAuto(kTriangleStrip, 4);
                    s.Reg(0x2180, 0);
                    s.Reg(0x2302, 0);
                    s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
                    // Control (colour 0, the samples), base, pitch | height, info: the byte order, the format, the
                    // bias, the red/blue swap.
                    s.Put({Type0(0x2318, 4), select << 4, dest, w | h << 16,
                           endian | dest_format << 7 | (uint32_t(bias) & 0x3F) << 16 | swap << 24});
                    s.Reg(0x2208, 6);
                    s.DrawAuto(8, 3);
                    s.Reg(0x2208, 4);
                    s.Reg(0x2000, kSize);
                  });
                  renderer.Flush();
                  renderer.WaitIdle();
                  refused += renderer.stats().failed - failed_before;
                  ++scenarios;
                  std::vector<uint8_t> samples;
                  CHECK(renderer.ReadBack(target, w, h * sample_y, samples));
                  if (samples.size() != size_t(w) * h * sample_y * target_bytes) {
                    ++wrong;
                    continue;
                  }
                  expect_values += w * h * (dest_format == 2 ? 1 : 4);
                  const uint32_t first = msaa ? (select == 1 ? 1 : 0) : 0, count = msaa && select == 4 ? 2 : 1;
                  const float factor = std::ldexp(1.0f, bias) / float(count);
                  for (uint32_t y = 0; y < h; ++y) {
                    for (uint32_t x = 0; x < w; ++x) {
                      float v[4] = {};
                      for (uint32_t k = first; k < first + count; ++k) {
                        const uint8_t* texel = samples.data() + ((size_t(y) * sample_y + k) * w + x) * target_bytes;
                        for (uint32_t c = 0; c < 4; ++c) {
                          if (target_bytes == 4) {
                            v[c] += float(texel[c]) / 255.0f;
                          } else {
                            uint16_t half;
                            std::memcpy(&half, texel + 2 * c, 2);
                            v[c] += half_to_float(half);
                          }
                        }
                      }
                      for (float& c : v) c = std::clamp(c * factor, 0.0f, 1.0f);
                      if (swap) std::swap(v[0], v[2]);
                      const uint8_t* out = g_memory + dest + vk::TiledOffset2D(int32_t(x), int32_t(y), w, bpp_log2);
                      const auto unorm = [&](uint32_t k, float max) { return uint32_t(std::floor(v[k] * max + 0.5f)); };
                      if (dest_format == 3) {
                        // 8-in-16: the texel's two bytes; 8-in-32: the word of it and its pair, big-endian, this
                        // texel's half.
                        uint32_t got;
                        if (endian == 1) {
                          got = uint32_t(out[0]) << 8 | out[1];
                        } else {
                          const uint8_t* pair = g_memory + dest + vk::TiledOffset2D(int32_t(x & ~1u), int32_t(y), w, 1);
                          const uint32_t word = uint32_t(pair[0]) << 24 | uint32_t(pair[1]) << 16 | uint32_t(pair[2]) << 8 | pair[3];
                          got = (word >> (16 * (x & 1))) & 0xFFFF;
                        }
                        wrong += (got & 31) != unorm(0, 31.0f);
                        wrong += (got >> 5 & 31) != unorm(1, 31.0f);
                        wrong += (got >> 10 & 31) != unorm(2, 31.0f);
                        wrong += (got >> 15) != unorm(3, 1.0f);
                        values += 4;
                      } else if (dest_format == 26) {
                        for (uint32_t k = 0; k < 4; ++k) wrong += (uint32_t(out[2 * k]) << 8 | out[2 * k + 1]) != unorm(k, 65535.0f);
                        values += 4;
                      } else if (dest_format == 2) {
                        wrong += out[0] != uint32_t(std::floor(v[0] * 255.0f + 0.5f));
                        ++values;
                      } else if (dest_format == 6) {
                        // Red in the low byte; 8-in-32: the bytes reversed.
                        for (uint32_t k = 0; k < 4; ++k) wrong += out[endian == 2 ? 3 - k : k] != unorm(k, 255.0f);
                        values += 4;
                      } else {
                        const uint32_t got = uint32_t(out[0]) << 24 | uint32_t(out[1]) << 16 | uint32_t(out[2]) << 8 | out[3];
                        const uint32_t expect[4] = {uint32_t(std::floor(v[0] * 1023.0f + 0.5f)),
                                                    uint32_t(std::floor(v[1] * 1023.0f + 0.5f)),
                                                    uint32_t(std::floor(v[2] * 1023.0f + 0.5f)),
                                                    uint32_t(std::floor(v[3] * 3.0f + 0.5f))};
                        wrong += (got & 0x3FF) != expect[0];
                        wrong += (got >> 10 & 0x3FF) != expect[1];
                        wrong += (got >> 20 & 0x3FF) != expect[2];
                        wrong += (got >> 30) != expect[3];
                        values += 4;
                      }
                    }
                  }
                }
              }
            }
          }
        }
      }
      s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
      const uint32_t converted = renderer.stats().resolves_unorm_converted - converted_before;
      const uint32_t on_gpu = renderer.stats().resolves_on_gpu - on_gpu_before;
      // On the GPU: k_8 without the swap or a bias (1x, 2x averaged, 2x one sample; both contents: 6), and every
      // k_1_5_5_5 one where the device has R16_UINT storage images (2 byte orders x 24), and the half-float targets to
      // k_8_8_8_8 (3 cases x 16: 1x and 2x averaged) and to k_2_10_10_10 (2 cases x 16) where the device has A2B10G10R10
      // storage images; the others converted on the CPU.
      const uint32_t expect_on_gpu = 6 + (renderer.Converts1555OnGpu() ? 2 * 24 : 0) + 3 * 16 +
                                     (renderer.ConvertsHalfTo10OnGpu() ? 2 * 16 : 0);
      std::printf("gfx_render_tests: resolves to k_8, k_1_5_5_5, k_2_10_10_10 and k_16_16_16_16 (%u, %u refused): %u of "
                  "%u values differ from the reference's, %u converted on the CPU, %u on the GPU\n", scenarios, refused,
                  wrong, values, converted, on_gpu);
      const uint32_t per_case = 3 * 2 * 2 * 2;
      CHECK(refused == 0 && wrong == 0 && scenarios == uint32_t(std::size(cases)) * per_case &&
            converted + on_gpu == scenarios && on_gpu == expect_on_gpu &&
            values == expect_values && expect_values == 2 * 2 * 2 * (kSize * kSize + 2 * kSize * kSize / 2) * (1 + 9 * 4));
    }
    // A k_16_16_16_16_FLOAT target resolved to a k_16_16_16_16_FLOAT texture with an exponent bias of -3, on the GPU
    // (ScaleOnGpu): every component times 1/8, as the CPU path writes it (half floats, 8-in-16). Small, it is read
    // back into guest memory once the batch has run.
    {
      const uint32_t rect = kVertices + 0x800, resolved = 0xE0000;
      std::memset(g_memory + resolved, 0xCD, kSize * kSize * 8);
      const vk::SurfaceKey key{1536, kSize, 7, 0};
      const float zero[4] = {};
      CHECK(renderer.ClearColor(key, zero));
      const uint32_t biased_before = renderer.stats().resolves_biased_on_gpu;
      const uint64_t one_pass_before = renderer.stats().half_bias_resolves;
      scenario("k_16_16_16_16_FLOAT resolve with bias", nullptr, [&] {
        s.Reg(0x2001, 7u << 16 | 1536);
        s.Vertices(0);
        s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(8.0f), Bits(-2.0f), Bits(0.5f), Bits(3.0f)});
        s.DrawAuto(kTriangleStrip, 4);
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});  // vf0: the copy rectangle
        // Control (colour 0), base, pitch | height, info: endian 8-in-16, k_16_16_16_16_FLOAT, exponent bias -3.
        s.Put({Type0(0x2318, 4), 0u, resolved, kSize | kSize << 16, 1u | 32u << 7 | 0x3Du << 16});
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      });
      renderer.Flush();
      renderer.WaitIdle();  // its write into guest memory lands once the batch has run
      const uint16_t expect[4] = {0x3C00, 0xB400, 0x2C00, 0x3600};  // 1, -0.25, 0.0625, 0.375
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < kSize; y += 7) {
        for (uint32_t x = 0; x < kSize; x += 7) {
          const uint8_t* texel = g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 3);
          for (uint32_t c = 0; c < 4; ++c) wrong += uint16_t(texel[2 * c] << 8 | texel[2 * c + 1]) != expect[c];
        }
      }
      const uint32_t on_gpu = renderer.stats().resolves_biased_on_gpu - biased_before;
      const uint64_t one_pass = renderer.stats().half_bias_resolves - one_pass_before;
      std::printf("gfx_render_tests: k_16_16_16_16_FLOAT resolve, bias -3, 64x64 (%u on the GPU, %llu in one pass): "
                  "%u wrong halves\n",
                  on_gpu, (unsigned long long)one_pass, wrong);
      CHECK(wrong == 0 && on_gpu == 1 && one_pass == 1);
    }
    // A k_32_FLOAT target resolved to a k_32_FLOAT texture (8-in-32), small: read back into guest memory for the CPU
    // as its floats once the batch has run (kept on the GPU only, the CPU read what was there before).
    {
      const uint32_t rect = kVertices + 0x800, resolved = 0xE0000;
      std::memset(g_memory + resolved, 0xCD, kSize * kSize * 4);
      const vk::SurfaceKey key{1536, kSize, 14, 0};
      const float zero[4] = {};
      CHECK(renderer.ClearColor(key, zero));
      scenario("k_32_FLOAT resolve read back", nullptr, [&] {
        s.Reg(0x2001, 14u << 16 | 1536);
        s.Vertices(0);
        s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(-1234.5f), Bits(0.0f), Bits(0.0f), Bits(1.0f)});
        s.DrawAuto(kTriangleStrip, 4);
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
        s.Put({Type0(0x2318, 4), 0u, resolved, kSize | kSize << 16, 2u | 36u << 7});
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      });
      renderer.Flush();
      renderer.WaitIdle();
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
          const uint8_t* texel = g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2);
          wrong += uint32_t(texel[0] << 24 | texel[1] << 16 | texel[2] << 8 | texel[3]) != Bits(-1234.5f);
        }
      }
      std::printf("gfx_render_tests: k_32_FLOAT resolve read back by the CPU, 64x64: %u wrong floats\n", wrong);
      CHECK(wrong == 0);
    }
    // The same on the GPU (ScaleOnGpu): a 256x256 k_16_16_16_16_FLOAT surface (512 KB: not read back), cleared to the
    // values, resolved 70 times in one batch, more than the batch's pool has sets (kDepthSets, 64): the batch
    // flushes before the resolve that finds the pool full, never in the middle of it. Written back for the check.
    {
      constexpr uint32_t kBig = 256;
      const uint32_t rect = kVertices + 0x800, resolved = 0x100000;
      const float rv[3][2] = {{0, 0}, {float(kBig), 0}, {float(kBig), float(kBig)}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      std::memset(g_memory + resolved, 0xCD, kBig * kBig * 8);
      const vk::SurfaceKey key{0, kBig, 7, 0};
      const float values[4] = {8.0f, -2.0f, 0.5f, 3.0f};
      CHECK(renderer.ClearColor(key, values));
      const uint32_t biased_before = renderer.stats().resolves_biased_on_gpu;
      s.Put({Type0(0x2000, 2), kBig, 7u << 16 | 0});  // RB_SURFACE_INFO pitch 256, RB_COLOR_INFO k_16_16_16_16_FLOAT
      s.Put({Type0(0x2080, 3), 0, 0, kBig << 16 | kBig});  // window scissor over the surface
      s.Put({Type0(0x200E, 2), 0, kBig << 16 | kBig});     // screen scissor
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});  // vf0: the copy rectangle
      for (uint32_t i = 0; i < 70; ++i) {
        s.Put({Type0(0x2318, 4), 0u, resolved, kBig | kBig << 16, 1u | 32u << 7 | 0x3Du << 16});
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      }
      s.Run();
      CHECK(renderer.WriteBackForTools(resolved));
      renderer.Flush();
      renderer.WaitIdle();
      const uint16_t expect[4] = {0x3C00, 0xB400, 0x2C00, 0x3600};  // 1, -0.25, 0.0625, 0.375
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < kBig; y += 13) {
        for (uint32_t x = 0; x < kBig; x += 13) {
          const uint8_t* texel = g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), kBig, 3);
          for (uint32_t c = 0; c < 4; ++c) wrong += uint16_t(texel[2 * c] << 8 | texel[2 * c + 1]) != expect[c];
        }
      }
      const uint32_t on_gpu = renderer.stats().resolves_biased_on_gpu - biased_before;
      std::printf("gfx_render_tests: k_16_16_16_16_FLOAT resolve, bias -3, 256x256 on the GPU (%u in one batch): %u wrong halves\n",
                  on_gpu, wrong);
      CHECK(wrong == 0 && on_gpu == 70);
    }
    // A screen resolved in bands: a band right below the image an earlier resolve keeps on the GPU (its base the
    // earlier base plus its rows' tiled offset) joins that image, so a texture of the whole screen finds one image of
    // all of it (Mirror's Edge: rows 0-511, then 512-719). Rows 0-287 of a 256-wide k_8_8_8_8 surface resolved to D,
    // then again to D plus 288 rows (288 KB each: not read back); written back from D, guest memory holds both bands
    // (the second kept apart, D's image held only the first and rows 288-575 stayed as they were). A format and an
    // address no earlier resolve of these tests has: an image of theirs over D would take the band instead.
    {
      constexpr uint32_t kWide = 256, kBand = 288;
      const uint32_t rect = kVertices + 0x800, band = 0xC0000, band_bytes = kWide * kBand * 4;
      const float rv[3][2] = {{0, 0}, {float(kWide), 0}, {float(kWide), float(kBand)}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      std::memset(g_memory + band, 0xCD, 2 * band_bytes);
      const float values[4] = {0.0f, 1.0f, 0.0f, 1.0f};
      CHECK(renderer.ClearColor({0, kWide, 0, 0}, values));
      s.Put({Type0(0x2000, 2), kWide, 0u << 16 | 0});  // RB_SURFACE_INFO pitch 256, RB_COLOR_INFO k_8_8_8_8
      s.Put({Type0(0x2080, 3), 0, 0, 512u << 16 | kWide});
      s.Put({Type0(0x200E, 2), 0, 512u << 16 | kWide});
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});  // vf0: the copy rectangle
      for (uint32_t base : {band, band + band_bytes}) {
        s.Put({Type0(0x2318, 4), 0u, base, kWide | (2 * kBand) << 16, 6u << 7});  // k_8_8_8_8, no swap
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      }
      s.Run();
      CHECK(renderer.WriteBackForTools(band));
      renderer.Flush();
      renderer.WaitIdle();
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < 2 * kBand; y += 7) {
        for (uint32_t x = 0; x < kWide; x += 13) {
          uint32_t texel;
          std::memcpy(&texel, g_memory + band + vk::TiledOffset2D(int32_t(x), int32_t(y), kWide, 2), 4);
          wrong += texel != Rgba(0, 255, 0, 255);
        }
      }
      std::printf("gfx_render_tests: screen bands: the band below joins the image above, %u texels wrong of both\n", wrong);
      CHECK(wrong == 0);
      // A texture whose base level lies below a resolve kept on the GPU and whose mip levels lie above it (a 1024x2048
      // DXT1 of Split/Second's around its depth resolves): the resolve is between them, in no memory the texture
      // reads, so reading the texture neither waits for it nor writes it back.
      {
        std::memset(g_memory + band, 0xCD, band_bytes);
        s.Put({Type0(0x2318, 4), 0u, band, kWide | (2 * kBand) << 16, 6u << 7});
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
        s.Run();
        const uint32_t base = band - 0x4000, mips = band + 2 * band_bytes + 0x4000;
        std::memset(g_memory + base, 0x40, 0x4000);
        std::memset(g_memory + mips, 0x80, 0x4000);
        const uint32_t waits = renderer.stats().resolve_read_waits, write_backs = renderer.stats().resolve_write_backs;
        SetBig(rect + 8 * 1, Bits(float(kSize)));
        SetBig(rect + 8 * 2, Bits(float(kSize)));
        SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
        scenario("texture around a resolve, with mips", nullptr, [&] {
          s.Shader(0, t::BuildTexturedVertexShader());
          s.Shader(1, t::BuildTexturedPixelShader(1));
          s.Put({Type0(0x2000, 2), kSize, 1536u | 7u << 16});
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0x400) | 3, 2u | 24u << 2});
          s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31, 6u | base,
                 63u | 63u << 13, 0x688u << 1, 3u << 6, 1u << 9 | mips});
          s.DrawAuto(kTriangleStrip, 4);
        });
        renderer.Flush();
        renderer.WaitIdle();
        uint32_t written = 0;
        for (uint32_t i = 0; i < band_bytes; i += 64) written += g_memory[band + i] != 0xCD;
        const uint32_t waited = renderer.stats().resolve_read_waits - waits;
        const uint32_t wrote_back = renderer.stats().resolve_write_backs - write_backs;
        std::printf("gfx_render_tests: texture around a resolve: %u waits, %u write-backs, %u of %u words written (%s)\n",
                    waited, wrote_back, written, band_bytes / 64, renderer.last_error().c_str());
        CHECK(waited == 0 && wrote_back == 0 && written == 0);
        s.Shader(0, t::BuildFetchPositionShader());
        s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
        s.Put({Type0(0x2000, 2), kWide, 0u << 16 | 0});
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      }
      SetBig(rect + 8 * 1, Bits(float(kSize)));  // the copy rectangle as the scenarios after expect it
      SetBig(rect + 8 * 2, Bits(float(kSize)));
      SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
    }
    // An image of its own whose write-back is still queued in the open batch, superseded by the image above when its
    // band is resolved again (joined): the write-back lands when the batch completes, after the entry is gone, and
    // must not touch it (a use after free on the completer thread: SmackDown vs. Raw 2009's match start). Band 2 is
    // resolved alone (green, read back), band 1 (red) makes the image above, band 2 again (blue) joins it, all in one
    // batch; guest memory ends with red then blue.
    {
      constexpr uint32_t kWide = 64, kBand = 32;
      const uint32_t rect = kVertices + 0x800, band = 0x1C0000, band_bytes = kWide * kBand * 4;
      const float rv[3][2] = {{0, 0}, {float(kWide), 0}, {float(kWide), float(kBand)}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      std::memset(g_memory + band, 0xCD, 2 * band_bytes);
      const vk::SurfaceKey key{0, kWide, 0, 0};
      const float green[4] = {0, 1, 0, 1}, red[4] = {1, 0, 0, 1}, blue[4] = {0, 0, 1, 1};
      const uint32_t write_backs_before = renderer.stats().resolve_write_backs;
      s.Put({Type0(0x2000, 2), kWide, 0u << 16 | 0});  // RB_SURFACE_INFO pitch 64, RB_COLOR_INFO k_8_8_8_8
      s.Put({Type0(0x2080, 3), 0, 0, 512u << 16 | kWide});
      s.Put({Type0(0x200E, 2), 0, 512u << 16 | kWide});
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});  // vf0: the copy rectangle
      s.Run();
      const auto resolve = [&](uint32_t base, uint32_t rows) {
        s.Put({Type0(0x2318, 4), 0u, base, kWide | rows << 16, 6u << 7});  // k_8_8_8_8, no swap
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
        s.Run();
      };
      CHECK(renderer.ClearColor(key, green));
      resolve(band + band_bytes, kBand);
      CHECK(renderer.ClearColor(key, red));
      resolve(band, 2 * kBand);
      CHECK(renderer.ClearColor(key, blue));
      resolve(band + band_bytes, kBand);
      renderer.Flush();
      renderer.WaitIdle();
      CHECK(renderer.WriteBackForTools(band));
      renderer.Flush();
      renderer.WaitIdle();
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < 2 * kBand; y += 3) {
        for (uint32_t x = 0; x < kWide; x += 5) {
          uint32_t texel;
          std::memcpy(&texel, g_memory + band + vk::TiledOffset2D(int32_t(x), int32_t(y), kWide, 2), 4);
          wrong += texel != (y < kBand ? Rgba(255, 0, 0, 255) : Rgba(0, 0, 255, 255));
        }
      }
      const uint32_t write_backs = renderer.stats().resolve_write_backs - write_backs_before;
      std::printf("gfx_render_tests: a queued write-back of an image superseded in its batch: %u write-backs, %u texels wrong\n",
                  write_backs, wrong);
      CHECK(wrong == 0 && write_backs >= 2);
      SetBig(rect + 8 * 1, Bits(float(kSize)));
      SetBig(rect + 8 * 2, Bits(float(kSize)));
      SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
    }
    // Drawn into a k_8_8_8_8_GAMMA target, resolved with the target's format set to k_8_8_8_8: the same EDRAM
    // bytes. Call of Duty: Black Ops resolves its scene this way; read from an empty surface before, it was black.
    {
      const uint32_t rect = kVertices + 0x800, resolved = 0xC0000;
      std::memset(g_memory + resolved, 0xCD, kSize * kSize * 4);
      const vk::SurfaceKey key{1536, kSize, 1, 0};
      const float zero[4] = {};
      CHECK(renderer.ClearColor(key, zero));
      scenario("k_8_8_8_8_GAMMA resolved as k_8_8_8_8", nullptr, [&] {
        s.Reg(0x2001, 1u << 16 | 1536);
        s.Vertices(0);
        s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(1.0f), Bits(0.0f), Bits(1.0f), Bits(0.0f)});
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2001, 0u << 16 | 1536);
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});  // vf0: the copy rectangle
        // Control (colour 0), base, pitch | height, info: no byte swap, k_8_8_8_8.
        s.Put({Type0(0x2318, 4), 0u, resolved, kSize | kSize << 16, 6u << 7});
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      });
      const uint8_t expect[4] = {255, 0, 255, 0};
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < kSize; y += 7) {
        for (uint32_t x = 0; x < kSize; x += 7) {
          const uint8_t* texel = g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2);
          for (uint32_t c = 0; c < 4; ++c) wrong += texel[c] != expect[c];
        }
      }
      std::printf("gfx_render_tests: k_8_8_8_8_GAMMA resolved as k_8_8_8_8: %u wrong bytes\n", wrong);
      CHECK(wrong == 0);
    }
  }
  // A texture read of memory a resolve still writes waits for that resolve's batch only. With each batch's completion
  // held 300 ms after its submission (SetCompletionDelay, a GPU that far behind), a small resolve is written back
  // once its batch has run; a later kick fills another batch; a linear texture over the resolve's destination (read
  // from memory, not from the resolve's image) then waits for the first batch, not for every batch (no WaitIdle):
  // the second is still in flight, and memory holds the resolve's bytes.
  {
    const uint32_t rect = kVertices + 0x800, resolved = 0xC8000;
    std::memset(g_memory + resolved, 0xCD, kSize * kSize * 4);
    renderer.WaitIdle();
    renderer.SetCompletionDelay(std::chrono::milliseconds(300));
    CHECK(renderer.ClearColor(color0, black));
    s.Defaults();
    s.Vertices(0);
    s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(1.0f), Bits(0.0f), Bits(1.0f), Bits(0.0f)});
    s.DrawAuto(kTriangleStrip, 4);
    s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
    s.Put({Type0(0x2318, 4), 0u, resolved, kSize | kSize << 16, 6u << 7});  // colour 0 to k_8_8_8_8, no swap
    s.Reg(0x2208, 6);
    s.DrawAuto(8, 3);
    s.Reg(0x2208, 4);
    s.Run();
    renderer.Flush();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));  // the next batch completes 150 ms after it
    s.Vertices(1);
    s.DrawAuto(kTriangleStrip, 4);
    s.Run();
    renderer.Flush();
    const vk::RendererStats before = renderer.stats();
    const uint32_t fetch[6] = {2u | (kSize / 32) << 22, resolved | 6u, (kSize - 1) | (kSize - 1) << 13, 0x688u << 1, 0, 1u << 9};
    std::string error;
    const auto read_start = std::chrono::steady_clock::now();
    const bool viewed = renderer.texture_cache() &&
                        renderer.texture_cache()->View(fetch, vk::TextureCache::ViewType::k2DArray, error) != VK_NULL_HANDLE;
    const double read_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - read_start).count();
    const size_t in_flight = renderer.batches_in_flight();
    const vk::RendererStats after = renderer.stats();
    const uint8_t expect[4] = {255, 0, 255, 0};
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < kSize; y += 7) {
      for (uint32_t x = 0; x < kSize; x += 7) {
        const uint8_t* texel = g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2);
        for (uint32_t c = 0; c < 4; ++c) wrong += texel[c] != expect[c];
      }
    }
    std::printf("gfx_render_tests: a read of a resolve still in flight: waited %.0f ms, %u wait for its batch, %u for "
                "every batch, %zu batch(es) still in flight after it, %u wrong bytes\n",
                read_ms, after.resolve_read_waits - before.resolve_read_waits, after.idle_waits - before.idle_waits,
                in_flight, wrong);
    CHECK(viewed);
    CHECK(after.resolve_read_waits - before.resolve_read_waits == 1);
    CHECK(after.idle_waits == before.idle_waits);
    CHECK(in_flight >= 1);
    CHECK(wrong == 0);
    renderer.WaitIdle();
    renderer.SetCompletionDelay(std::chrono::milliseconds(0));
  }
  // Blending: ONE + ONE over a grey clear: (51, 51, 51) + (51, 102, 0) = (102, 153, 51).
  {
    const float grey[4] = {51 / 255.0f, 51 / 255.0f, 51 / 255.0f, 1};
    Pixels p = scenario("blend", grey, [&] {
      s.Reg(kRbBlendControl0, 0x01010101);  // colour and alpha: src ONE, ADD, dst ONE
      s.Vertices(0);
      s.Color(51, 102, 0, 0);
      s.DrawAuto(kTriangleStrip, 4);
    });
    CHECK(p.Count(Rgba(102, 153, 51, 255)) == kSize * kSize);
  }
  // Colour write mask: red only.
  {
    Pixels p = scenario("mask", nullptr, [&] {
      s.Reg(kRbColorMask, 0x1);
      s.Vertices(0);
      s.Color(255, 255, 255, 0);
      s.DrawAuto(kTriangleStrip, 4);
    });
    CHECK(p.Count(Rgba(255, 0, 0, 255)) == kSize * kSize);
  }
  // Culling, D3D semantics: the lower-left triangle winds counter-clockwise on screen; with clockwise front faces
  // (face = 1) it is a back face, culled by cull_back and kept by cull_front.
  {
    const uint32_t white = Rgba(255, 255, 255, 255);
    auto drawn = [&](uint32_t mode_cntl) {
      Pixels p = scenario("cull", nullptr, [&] {
        s.Reg(kPaSuScModeCntl, mode_cntl);
        s.Vertices(0);
        s.Color(255, 255, 255, 255);
        s.DrawAuto(kTriangleList, 3);
      });
      return p.Count(white);
    };
    const uint32_t cw_cull_back = drawn(1u << 2 | 1u << 1), cw_cull_front = drawn(1u << 2 | 1u << 0);
    const uint32_t ccw_cull_back = drawn(1u << 1), both = drawn(3);
    std::printf("gfx_render_tests: cull pixels cw+back %u, cw+front %u, ccw+back %u, both %u\n", cw_cull_back,
                cw_cull_front, ccw_cull_back, both);
    CHECK(cw_cull_back == 0 && cw_cull_front > 1900 && ccw_cull_back > 1900 && both == 0);
    // A rectangle list is not a polygon (the reference's draw_util): never culled, whatever its winding.
    for (const uint32_t mode_cntl : {1u << 1, 1u << 0, 3u, 1u << 2 | 3u}) {
      Pixels p = scenario("rectangle list culling", nullptr, [&] {
        s.Reg(kPaSuScModeCntl, mode_cntl);
        s.Vertices(0);
        s.Color(255, 255, 255, 255);
        s.DrawAuto(8, 3);
      });
      std::printf("gfx_render_tests: rectangle list with cull mode %u: %u of %u pixels\n", mode_cntl, p.Count(white),
                  kSize * kSize);
      CHECK(p.Count(white) == kSize * kSize);
    }
  }
  // Depth over the EDRAM of a colour surface: the colour surface reads the depth words (depth << 8 | stencil, 24-bit
  // unorm for D24S8, float24 for D24FS8), as the EDRAM holds them; a colour write after the depth keeps the colour.
  {
    const float red[4] = {1, 0, 0, 1};
    auto words = [&](const vk::SurfaceKey& key) {
      std::vector<uint8_t> bytes;
      std::vector<uint32_t> w(kSize * kSize, 0);
      CHECK(renderer.ReadBack(key, kSize, kSize, bytes));
      if (bytes.size() == w.size() * 4) std::memcpy(w.data(), bytes.data(), bytes.size());
      return w;
    };
    auto all = [](const std::vector<uint32_t>& w, uint32_t value) {
      return std::all_of(w.begin(), w.end(), [&](uint32_t v) { return v == value; });
    };
    const uint32_t copies = renderer.stats().edram_depth_to_colour;
    CHECK(renderer.ClearDepthStencil({768, kSize, 0, 1}, 1.0f, 0x5A));
    const std::vector<uint32_t> unorm = words({768, kSize, 0, 0});
    std::printf("gfx_render_tests: D24S8 1.0 / 5A under k_8_8_8_8: %08X\n", unorm[0]);
    CHECK(all(unorm, 0xFFFFFF5Au));
    // 0.25 in float24: exponent 13 (bias 15), mantissa 0.
    CHECK(renderer.ClearDepthStencil({776, kSize, 1, 1}, 0.25f, 0x33));
    const std::vector<uint32_t> float24 = words({776, kSize, 0, 0});
    std::printf("gfx_render_tests: D24FS8 0.25 / 33 under k_8_8_8_8: %08X\n", float24[0]);
    CHECK(all(float24, 0xD0000033u));
    CHECK(renderer.stats().edram_depth_to_colour > copies);
    // Colour written after the depth: its own.
    CHECK(renderer.ClearDepthStencil({784, kSize, 0, 1}, 1.0f, 0x5A));
    CHECK(renderer.ClearColor({784, kSize, 0, 0}, red));
    CHECK(all(words({784, kSize, 0, 0}), Rgba(255, 0, 0, 255)));
  }
  // The reverse: colour words drawn over the EDRAM of a depth surface are its depth from then on (depth << 8 | stencil;
  // 24-bit unorm for D24S8, float24 for D24FS8). Titles restore a depth buffer this way: Grand Theft Auto IV draws its
  // packed depth as k_8_8_8_8 at the depth's base after its G-buffer, then tests its light volumes against it (they
  // tested against the depth left there before, lighting nothing below the last predicated tile). A quad writes the
  // words of depth 0.625 and stencil 5A at the depth's tile 1024 (the depth bound, not written), then over the target:
  // a quad at 0.5 passes LESS, one at 0.75 does not, and a quad passes stencil EQUAL 5A.
  {
    const uint32_t green = Rgba(0, 255, 0, 255), red = Rgba(255, 0, 0, 255), blue = Rgba(0, 0, 255, 255);
    auto restore = [&](uint32_t depth_format, uint32_t depth24) {
      if (depth_format) s.Reg(0x2002, 1u << 16 | 1024);
      s.Reg(0x2001, 0u << 16 | 1024);  // RB_COLOR_INFO: k_8_8_8_8 over the depth's tile 1024
      s.Reg(kRbDepthControl, 0);
      s.Vertices(1);
      // The word as the colour: R the low byte (the stencil), then the depth's bits.
      s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(0x5A / 255.0f), Bits((depth24 & 0xFF) / 255.0f),
             Bits(((depth24 >> 8) & 0xFF) / 255.0f), Bits((depth24 >> 16) / 255.0f)});
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 0);  // back to the target the scenario reads
    };
    for (const uint32_t depth_format : {0u, 1u}) {
      // 0.625: unorm24 0xA00000; float24 exponent 14 (bias 15), mantissa 0.25.
      const uint32_t depth24 = depth_format ? 0xE40000u : 0xA00000u;
      const uint32_t converted = renderer.stats().edram_colour_to_depth;
      if (depth_format) CHECK(renderer.ClearDepthStencil({1024, kSize, 1, 1}, 1.0f, 0));
      Pixels p = scenario(depth_format ? "D24FS8 restored as colour words" : "D24S8 restored as colour words", nullptr, [&] {
        restore(depth_format, depth24);
        s.Reg(kRbDepthControl, 1u << 1 | 1u << 4);  // z_enable, LESS, no write
        s.Vertices(0);
        s.Color(0, 255, 0, 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Vertices(1);
        s.Color(255, 0, 0, 255);
        s.DrawAuto(kTriangleStrip, 4);
      });
      const uint32_t depth_green = p.Count(green), depth_red = p.Count(red);
      if (depth_format) CHECK(renderer.ClearDepthStencil({1024, kSize, 1, 1}, 1.0f, 0));
      p = scenario(depth_format ? "D24FS8 stencil restored as colour words" : "D24S8 stencil restored as colour words", nullptr, [&] {
        restore(depth_format, depth24);
        s.Reg(kRbStencilRefMask, 0xFFu << 16 | 0xFFu << 8 | 0x5A);
        s.Reg(kRbDepthControl, 1u | 2u << 8);  // stencil on, EQUAL, keep; no depth test
        s.Vertices(1);
        s.Color(0, 0, 255, 255);
        s.DrawAuto(kTriangleStrip, 4);
      });
      std::printf("gfx_render_tests: %s restored as colour words: %u of %u pixels pass LESS at 0.5, %u at 0.75; %u pass "
                  "stencil EQUAL 5A; %u conversions\n",
                  depth_format ? "D24FS8" : "D24S8", depth_green, kSize * kSize, depth_red, p.Count(blue),
                  renderer.stats().edram_colour_to_depth - converted);
      CHECK(depth_green == kSize * kSize && depth_red == 0 && p.Count(blue) == kSize * kSize);
      CHECK(renderer.stats().edram_colour_to_depth > converted);
    }
  }
  // A depth tile holds its two 40-sample halves swapped against a colour tile over the same EDRAM (xenos.h): titles
  // restoring depth and stencil through a colour alias draw each half's words in the other half (Far Cry 3's night
  // camp, lit only where the stencil matched: in alternate 40-pixel columns). Pitch 64: one tile a row, its second
  // half 24 samples wide (its columns 24-39 pair with samples past the surface: kept in place). Rectangles in window
  // coordinates over columns 0-23 of the first tile row:
  // - depth 0.5 / stencil 5A drawn there: the colour surface reads those words at columns 40-63 (from 0-23), and the
  //   cleared depth (1.0 / 0) at columns 0-23 (from 40-63);
  // - colour words of stencil 33 drawn there: a stencil EQUAL 33 draw over the screen passes at columns 40-63 only.
  {
    const float half_rect[3][4] = {{0, 0, 0.5f, 1}, {24, 0, 0.5f, 1}, {0, 16, 0.5f, 1}};
    const float screen_rect[3][4] = {{0, 0, 0.5f, 1}, {float(kSize), 0, 0.5f, 1}, {0, float(kSize), 0.5f, 1}};
    for (uint32_t i = 0; i < 3; ++i) {
      for (uint32_t c = 0; c < 4; ++c) {
        SetBig(kVertices + 0x6000 + 16 * i + 4 * c, Bits(half_rect[i][c]));
        SetBig(kVertices + 0x6100 + 16 * i + 4 * c, Bits(screen_rect[i][c]));
      }
    }
    const auto window_rects = [&] {
      s.Reg(0x2204, 1u << 16);  // PA_CL_CLIP_CNTL: clip_disable
      s.Reg(0x2206, 3u << 8);   // PA_CL_VTE_CNTL: window coordinates as they are
      s.Put({Type0(0x200E, 2), 0, 8192u << 16 | 8192u});
      s.Put({Type0(0x2080, 3), 0, 0, 8192u << 16 | 8192u});
    };
    const auto rect = [&](uint32_t at) {
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + at) | 3, 2u | 12u << 2});
      s.DrawAuto(8, 3);
    };
    scenario("depth over half a tile", nullptr, [&] {
      window_rects();
      s.Reg(kRbStencilRefMask, 0xFFu << 16 | 0xFFu << 8 | 0x5A);
      s.Reg(kRbDepthControl, 1u | 1u << 1 | 1u << 2 | 7u << 4 | 7u << 8 | 2u << 14);  // stencil REPLACE, z ALWAYS
      s.Reg(kRbColorMask, 0);
      rect(0x6000);
    });
    std::vector<uint8_t> bytes;
    std::vector<uint32_t> words(kSize * kSize, 0);
    CHECK(renderer.ReadBack({1024, kSize, 0, 0}, kSize, kSize, bytes) && bytes.size() == words.size() * 4);
    if (bytes.size() == words.size() * 4) std::memcpy(words.data(), bytes.data(), bytes.size());
    uint32_t moved = 0, back = 0;
    for (uint32_t y = 0; y < 16; ++y) {
      for (uint32_t x = 40; x < kSize; ++x) {
        const uint32_t w = words[y * kSize + x];
        moved += (w & 0xFF) == 0x5A && std::abs(int32_t(w >> 8) - 0x800000) <= 2;
      }
      for (uint32_t x = 0; x < 24; ++x) back += words[y * kSize + x] == 0xFFFFFF00u;
    }
    std::printf("gfx_render_tests: depth over half a tile: %u of %u words at columns 40-63 hold it, %u of %u at 0-23 the "
                "cleared depth (%08X %08X)\n",
                moved, 16 * 24, back, 16 * 24, words[0], words[40]);
    CHECK(moved == 16 * 24 && back == 16 * 24);
    const uint32_t blue = Rgba(0, 0, 255, 255);
    Pixels p = scenario("colour words over half a depth tile", nullptr, [&] {
      window_rects();
      s.Reg(0x2001, 0u << 16 | 1024);  // RB_COLOR_INFO: k_8_8_8_8 over the depth's tile 1024
      s.Reg(kRbDepthControl, 0);
      // The word as the colour: R the low byte (the stencil 33), then depth 0x400000.
      s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(0x33 / 255.0f), Bits(0.0f), Bits(0.0f), Bits(0x40 / 255.0f)});
      rect(0x6000);
      s.Reg(0x2001, 0);
      s.Reg(kRbStencilRefMask, 0xFFu << 16 | 0xFFu << 8 | 0x33);
      s.Reg(kRbDepthControl, 1u | 2u << 8);  // stencil on, EQUAL, keep; no depth test
      s.Color(0, 0, 255, 255);
      rect(0x6100);
    });
    uint32_t passed = 0, passed_where = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        const bool is_blue = p.At(x, y) == blue;
        passed += is_blue;
        passed_where += is_blue && y < 16 && x >= 40;
      }
    }
    std::printf("gfx_render_tests: colour words over half a depth tile: %u pixels pass stencil EQUAL 33, %u of them at "
                "columns 40-63 of the first 16 rows (of %u)\n",
                passed, passed_where, 16 * 24);
    CHECK(passed == 16 * 24 && passed_where == 16 * 24);
  }
  // Colour formats over the same EDRAM: a surface of another 32-bit format reads the words drawn last (the console
  // has one EDRAM). Far Cry 3 draws its scene as k_2_10_10_10_FLOAT and resolves the same tiles as k_2_10_10_10: the
  // k_2_10_10_10 surface kept what was drawn there before, a white frame crossed by black dashes. Tile 1100, 64 wide:
  // k_2_10_10_10_FLOAT cleared to known floats reads back as k_2_10_10_10 with their exact 7e3 words; every 7e3 code
  // written as k_2_10_10_10 reads back as k_2_10_10_10_FLOAT as the code's value, and back again as the same word; a
  // k_2_10_10_10 write after it stays its own, and k_8_8_8_8 (bits as they are) reads the words too.
  {
    const vk::SurfaceKey unorm{1100, kSize, 2, 0}, floats{1100, kSize, 3, 0}, bytes8{1100, kSize, 0, 0};
    auto words = [&](const vk::SurfaceKey& key) {
      std::vector<uint8_t> bytes;
      std::vector<uint32_t> w(kSize * kSize, 0);
      CHECK(renderer.ReadBack(key, kSize, kSize, bytes));
      if (bytes.size() == w.size() * 4) std::memcpy(w.data(), bytes.data(), bytes.size());
      return w;
    };
    auto half_to_float = [](uint16_t h) {
      const uint32_t exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
      const float magnitude = exponent ? std::ldexp(1.0f + float(mantissa) / 1024.0f, int(exponent) - 15)
                                       : std::ldexp(float(mantissa) / 1024.0f, -14);
      return (h & 0x8000) ? -magnitude : magnitude;
    };
    auto halves = [&]() {
      std::vector<uint8_t> bytes;
      std::vector<float> v(kSize * kSize * 4, -1.0f);
      CHECK(renderer.ReadBack(floats, kSize, kSize, bytes));
      if (bytes.size() == v.size() * 2) {
        for (size_t i = 0; i < v.size(); ++i) v[i] = half_to_float(uint16_t(bytes[2 * i] | bytes[2 * i + 1] << 8));
      }
      return v;
    };
    auto all = [](const std::vector<uint32_t>& w, uint32_t value) {
      return std::all_of(w.begin(), w.end(), [&](uint32_t v) { return v == value; });
    };
    const uint32_t converted = renderer.stats().edram_colour_formats;
    // 1.5: 7e3 exponent 3, mantissa 64; 0.125: denormal, mantissa 64; 31.875 the largest; alpha 1 = 3. Then values
    // past the range: negative to 0, 100 clamped to 31.875, alpha 0.4 to 1 of 3.
    const float known[4] = {1.5f, 0.125f, 31.875f, 1.0f};
    CHECK(renderer.ClearColor(floats, known));
    const std::vector<uint32_t> packed = words(unorm);
    std::printf("gfx_render_tests: k_2_10_10_10_FLOAT 1.5 0.125 31.875 1 read as k_2_10_10_10: %08X\n", packed[0]);
    CHECK(all(packed, 0x1C0u | 0x040u << 10 | 0x3FFu << 20 | 3u << 30));
    const float clamped[4] = {-2.0f, 100.0f, 0.2509765625f, 0.4f};
    CHECK(renderer.ClearColor(floats, clamped));
    const std::vector<uint32_t> clamped_words = words(unorm);
    std::printf("gfx_render_tests: k_2_10_10_10_FLOAT -2 100 0.251 0.4 read as k_2_10_10_10: %08X\n", clamped_words[0]);
    CHECK(all(clamped_words, 0u | 0x3FFu << 10 | 0x080u << 20 | 1u << 30));
    // Every code, three to a word, one alpha each, there and back.
    uint32_t wrong_values = 0, wrong_words = 0;
    for (uint32_t code = 0; code < 1024; code += 3) {
      const uint32_t c[3] = {code, std::min(code + 1, 1023u), std::min(code + 2, 1023u)};
      const uint32_t a = (code / 3) & 3;
      const float rgba[4] = {float(c[0]) / 1023.0f, float(c[1]) / 1023.0f, float(c[2]) / 1023.0f, float(a) / 3.0f};
      CHECK(renderer.ClearColor(unorm, rgba));
      const std::vector<float> v = halves();
      for (uint32_t k = 0; k < 3; ++k) wrong_values += v[k] != vk::Float7e3ToFloat(c[k]);
      wrong_values += std::fabs(v[3] - float(a) / 3.0f) > 1e-3f;
      const float back[4] = {v[0], v[1], v[2], v[3]};
      CHECK(renderer.ClearColor(floats, back));
      wrong_words += words(unorm)[0] != (c[0] | c[1] << 10 | c[2] << 20 | a << 30);
    }
    std::printf("gfx_render_tests: 7e3 codes as k_2_10_10_10_FLOAT and back: %u wrong values, %u wrong words\n",
                wrong_values, wrong_words);
    CHECK(wrong_values == 0 && wrong_words == 0);
    // k_2_10_10_10 written after: its own; k_8_8_8_8 reads its bits.
    const float red[4] = {1, 0, 0, 1};
    CHECK(renderer.ClearColor(floats, known));
    CHECK(renderer.ClearColor(unorm, red));
    CHECK(all(words(unorm), 0x3FFu | 3u << 30));
    CHECK(all(words(bytes8), 0x3FFu | 3u << 30));
    std::printf("gfx_render_tests: colour formats over the same EDRAM: %u conversions\n",
                renderer.stats().edram_colour_formats - converted);
    CHECK(renderer.stats().edram_colour_formats > converted);
  }
  // A surface running past the end of EDRAM: a depth surface at tile 2046 (64 wide, a tile a row) reaches tile 2048 at
  // row 32, yet a title draws all of its rows. Fable II draws its depth pre-pass at tile 1008 of a 2X 1120x720 target
  // (1260 tiles): its depth stopped at row 592, and the shadow mask built from it was flat below. A quad at 0.5 writes
  // the depth over all 64 rows, then one at 0.75 must fail LESS everywhere.
  {
    const uint32_t green = Rgba(0, 255, 0, 255), red = Rgba(255, 0, 0, 255);
    CHECK(renderer.ClearDepthStencil({2046, kSize, 0, 1}, 1.0f, 0));
    Pixels p = scenario("depth past the end of EDRAM", nullptr, [&] {
      s.Reg(0x2002, 2046);  // RB_DEPTH_INFO: D24S8 at tile 2046
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 1u << 4);  // z_enable, z_write, LESS
      s.Vertices(0);
      s.Color(0, 255, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 4);  // LESS, no write
      s.Vertices(1);
      s.Color(255, 0, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    uint32_t low_green = 0, low_red = 0;
    for (uint32_t y = 32; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        low_green += p.At(x, y) == green;
        low_red += p.At(x, y) == red;
      }
    }
    std::printf("gfx_render_tests: depth past the end of EDRAM: %u of %u pixels at 0.5, %u at 0.75 (rows 32-63: %u, %u)\n",
                p.Count(green), kSize * kSize, p.Count(red), low_green, low_red);
    CHECK(p.Count(green) == kSize * kSize && p.Count(red) == 0);
  }
  // A colour clear over a depth surface of another pitch (one EDRAM): a resolve clearing 40 rows of a 160-pitch colour
  // target (2 tiles a row) at tile `colour_base` covers its first two tile rows whole, EDRAM tiles colour_base to
  // colour_base + 3. A depth surface of pitch 80 (1 tile a row) a tile before reads the clear word in its tile rows
  // 1-4 (depth << 8 | stencil) and keeps what it held in row 0 (before the clear) and row 5 (the colour's third tile
  // row, which the clear covers only in part). D24FS8 first, higher in EDRAM, so the D24S8 surface below (which spans
  // to the end of EDRAM) is made after it is read.
  // Then a depth pitch whose tile rows do not line up with the colour's (240: 3 tiles a row, the clear's tiles 1-2 of
  // its first row and 0-1 of its second), and a clear one tile wide (80 of the 160 columns: tiles colour_base and
  // colour_base + 2 only), each EDRAM tile checked.
  {
    const uint32_t rect = kVertices + 0xC00, resolved = 0x1C0000;
    auto words = [&](uint32_t base, uint32_t pitch, uint32_t rows) {
      std::vector<uint8_t> bytes;
      std::vector<uint32_t> w(pitch * rows, 0);
      CHECK(renderer.ReadBack({base, pitch, 0, 0}, pitch, rows, bytes));
      if (bytes.size() == w.size() * 4) std::memcpy(w.data(), bytes.data(), bytes.size());
      return w;
    };
    // depth_pitch: 80 or 240; clear_width: 160 or 80 columns of the 160-pitch colour, 40 rows.
    auto check = [&](const char* name, uint32_t depth_format, uint32_t depth_pitch, uint32_t colour_base,
                     uint32_t clear_width, uint32_t word, float before_depth, uint32_t tiles_before = 1, bool print = true) {
      const float rv[3][2] = {{0, 0}, {float(clear_width), 0}, {float(clear_width), 40}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      const uint32_t depth_base = colour_base - tiles_before, rows = 96, depth_tiles = depth_pitch / 80;
      CHECK(renderer.ClearDepthStencil({depth_base, depth_pitch, depth_format, 1}, before_depth, 0x5A));
      const std::vector<uint32_t> before = words(depth_base, depth_pitch, rows);
      const uint32_t carried = renderer.stats().edram_colour_clears_into_depth;
      scenario(name, nullptr, [&] {
        s.Put({Type0(0x2000, 2), 160u, 0u << 16 | colour_base});  // RB_SURFACE_INFO: pitch 160; RB_COLOR_INFO
        s.Put({Type0(0x200E, 2), 0, 48u << 16 | 160u});            // screen scissor
        s.Put({Type0(0x2080, 3), 0, 0, 48u << 16 | 160u});         // window offset and scissor
        s.Reg(0x231E, word);                                       // RB_COLOR_CLEAR
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});  // vf0: the copy rectangle
        // Control: colour 0, clear colour, copy command 1; base, pitch | height, info: k_8_8_8_8.
        s.Put({Type0(0x2318, 4), 1u << 8 | 1u << 20, resolved, 160u | 48u << 16, 6u << 7});
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      });
      const std::vector<uint32_t> after = words(depth_base, depth_pitch, rows);
      // The EDRAM tiles the clear covers whole: the colour's tile rows 0 and 1, its columns below clear_width.
      auto covered = [&](int64_t tile) {
        const int64_t t = tile - int64_t(colour_base);
        return t >= 0 && t < 4 && (t % 2) < int64_t(clear_width / 80);
      };
      const bool own_pitch = depth_pitch == 160 && tiles_before % 2 == 0;
      uint32_t right = 0, cleared = 0, kept = 0, first_wrong = UINT32_MAX;
      for (uint32_t y = 0; y < rows; ++y) {
        for (uint32_t x = 0; x < depth_pitch; ++x) {
          const uint32_t i = y * depth_pitch + x;
          // The colour's own rows at its own pitch: all 40 of them, a part of the third tile row too.
          const bool c = own_pitch ? y >= 8 * tiles_before && y < 8 * tiles_before + 40
                                   : covered(int64_t(depth_base) + int64_t(y / 16) * depth_tiles + x / 80);
          const bool ok = c ? after[i] == word : after[i] == before[i] && before[i] != word;
          right += ok, cleared += c && ok, kept += !c && ok;
          if (!ok && first_wrong == UINT32_MAX) first_wrong = i;
        }
      }
      if (print || right != rows * depth_pitch) {
        std::printf("gfx_render_tests: %s: %u of %u words right (%u carried, %u kept; held %08X), %u surfaces cleared", name,
                    right, rows * depth_pitch, cleared, kept, before[0],
                    renderer.stats().edram_colour_clears_into_depth - carried);
        if (first_wrong != UINT32_MAX) {
          std::printf("; first wrong at row %u column %u: %08X", first_wrong / depth_pitch, first_wrong % depth_pitch,
                      after[first_wrong]);
        }
        std::printf("\n");
      }
      CHECK(right == rows * depth_pitch && cleared > 0);
      CHECK(renderer.stats().edram_colour_clears_into_depth > carried);
      return right == rows * depth_pitch;
    };
    // D24FS8 first, highest in EDRAM: each surface spans to its end, so one made later lower down is not over it yet.
    // A word above float24 1.0 (0xFFFFFF: 1.99999988, white or opaque black over depth): a colour surface over the same
    // tiles reads the word itself, whatever the depth surface's host format makes of it.
    std::printf("gfx_render_tests: depth clear values outside [0, 1] %s\n",
                device.depth_unrestricted() ? "kept (VK_EXT_depth_range_unrestricted)" : "clamped (no VK_EXT_depth_range_unrestricted)");
    check("colour clear above 1.0 over D24FS8 of pitch 80", 1, 80, 2000, 160, 0xFFFFFF33u, 0.5f);
    check("colour clear over D24FS8 of pitch 80", 1, 80, 1900, 160, 0xD0000011u, 0.5f);  // float24 0.25, stencil 11
    check("colour clear over D24S8 of pitch 240", 0, 240, 1800, 160, 0xFFFFFF22u, 0.0f);  // unorm 1.0, stencil 22
    check("narrow colour clear over D24S8 of pitch 80", 0, 80, 1600, 80, 0xFFFFFF11u, 0.0f);
    // The same clear over colour surfaces in other groups: k_8_8_8_8 of pitch 240, k_2_10_10_10 of pitch 160. Fable
    // II resolves its haze target 8 rows below what its own clears cover, rows a scene resolve's clear had zeroed
    // at another pitch and format; kept stale, they smeared the frame's bottom rows.
    auto check_colour = [&](const char* name, uint32_t format, uint32_t pitch, uint32_t colour_base, uint32_t word) {
      const float rv[3][2] = {{0, 0}, {160, 0}, {160, 40}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      const uint32_t other_base = colour_base - 1, rows = 96, tiles = (pitch + 79) / 80;
      const vk::SurfaceKey other{other_base, pitch, format, 0};
      const float grey[4] = {0.5f, 0.25f, 0.75f, 1.0f};
      CHECK(renderer.ClearColor(other, grey));
      auto read = [&] {
        std::vector<uint8_t> bytes;
        std::vector<uint32_t> w(pitch * rows, 0);
        CHECK(renderer.ReadBack(other, pitch, rows, bytes));
        if (bytes.size() == w.size() * 4) std::memcpy(w.data(), bytes.data(), bytes.size());
        return w;
      };
      const std::vector<uint32_t> before = read();
      const uint32_t carried = renderer.stats().edram_colour_clears_into_colour;
      scenario(name, nullptr, [&] {
        s.Put({Type0(0x2000, 2), 160u, 0u << 16 | colour_base});
        s.Put({Type0(0x200E, 2), 0, 48u << 16 | 160u});
        s.Put({Type0(0x2080, 3), 0, 0, 48u << 16 | 160u});
        s.Reg(0x231E, word);
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
        s.Put({Type0(0x2318, 4), 1u << 8 | 1u << 20, resolved, 160u | 48u << 16, 6u << 7});
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      });
      const std::vector<uint32_t> after = read();
      uint32_t right = 0, cleared = 0;
      for (uint32_t y = 0; y < rows; ++y) {
        for (uint32_t x = 0; x < pitch; ++x) {
          const uint32_t i = y * pitch + x;
          const int64_t t = int64_t(other_base) + int64_t(y / 16) * tiles + x / 80 - int64_t(colour_base);
          const bool c = t >= 0 && t < 4;  // the colour's tile rows 0 and 1, both its columns
          const bool ok = c ? after[i] == word : after[i] == before[i] && before[i] != word;
          right += ok, cleared += c && ok;
        }
      }
      std::printf("gfx_render_tests: %s: %u of %u words right (%u cleared), %u surfaces cleared\n", name, right,
                  rows * pitch, cleared, renderer.stats().edram_colour_clears_into_colour - carried);
      CHECK(right == rows * pitch && cleared > 0);
    };
    check_colour("colour clear over k_8_8_8_8 of pitch 240", 0, 240, 1400, 0x00000000u);
    check_colour("colour clear over k_2_10_10_10 of pitch 160", 2, 160, 1200, 0xC0100401u);
    // Channels at the edges of a unorm step (1, 127, 128, 254; 10 bits: 1, 511, 512, alpha 2) and a stencil above
    // 127, each word to the bit; the rectangles drawn (from one a clear, below the default of 8 that the clears above
    // take through vkCmdClearAttachments) unless ANY360_CLEAR_ATTACHMENTS=1.
    const uint64_t clear_draws = renderer.stats().edram_clear_draws;
    renderer.SetClearDrawMinRects(1);
    check_colour("colour clear of edge channels over k_8_8_8_8 of pitch 240", 0, 240, 1400, 0x01807FFEu);
    check_colour("colour clear of edge channels over k_2_10_10_10 of pitch 160", 2, 160, 1200, 0xA007FC01u);
    check("colour clear of stencil 0x81 over D24FS8 of pitch 80", 1, 80, 1900, 160, 0x7FFFFF81u, 0.5f);
    renderer.SetClearDrawMinRects(8);
    const char* attachments = std::getenv("ANY360_CLEAR_ATTACHMENTS");
    std::printf("gfx_render_tests: colour clears over other surfaces: %llu rectangles drawn\n",
                (unsigned long long)(renderer.stats().edram_clear_draws - clear_draws));
    CHECK((attachments && *attachments == '1') || renderer.stats().edram_clear_draws > clear_draws);
    // The word whatever order the renderer visits the surfaces over it in (a hash table's, another at each base and with
    // each standard library): a depth surface of pitch 80, then one of the cleared colour's own pitch, at 24 bases each,
    // downwards so that a surface is over none of the earlier clears. Float24 words a D24 host depth cannot hold.
    uint32_t right[2] = {};
    for (uint32_t i = 0; i < 24; ++i) {
      const uint32_t base = 1100 - 20 * i;
      right[0] += check("colour clear over D24FS8 of pitch 80, one of 24 bases", 1, 80, base, 160, 0x7FFFFF81u, 0.5f, 1, false);
      right[1] += check("colour clear over D24FS8 of its pitch, one of 24 bases", 1, 160, base - 10, 160, 0x12345681u, 0.5f, 2, false);
    }
    std::printf("gfx_render_tests: colour clears over D24FS8 at 24 bases: the word to the bit at %u of pitch 80, at %u of its own "
                "pitch\n", right[0], right[1]);
    CHECK(right[0] == 24 && right[1] == 24);
  }
  // A resolve's GPU source drops the sources starting within the memory it wrote: the rows it wrote, in 32-row tiles,
  // not its image's rows (an image kept for its destination, taller from an earlier resolve). Crackdown's half-res
  // depth, resolved right below a 248-row colour resolve kept in a 720-row image, lost its source and was read from
  // memory every frame. Sources only (no image, no draw): at addresses nothing here reads, dropped after.
  if (vk::TextureCache* cache = renderer.texture_cache()) {
    const uint32_t colour = 0x1F00000, row_bytes = 64 * 4;
    uint32_t wrong = 0;
    struct Case {
      const char* name;
      uint32_t scale, image_rows, written_rows, depth_row;  // the depth source's first row below the colour's base
      int expected;  // 0 dropped, 1 kept, 2 kept overlaid (its rows below the resolve's still its own)
    };
    for (const Case& c : {Case{"32 rows written in a 64-row image", 1, 64, 32, 32, 1},
                          Case{"the same at scale 2", 2, 128, 32, 32, 1},
                          Case{"40 rows written (a 32-row tile reaching it)", 1, 64, 40, 32, 2},
                          Case{"rows written unknown: the image's", 1, 64, 0, 32, 0},
                          Case{"64 rows written over a source 64 rows down", 1, 128, 64, 64, 1}}) {
      const uint32_t depth = colour + c.depth_row * row_bytes;
      vk::TextureCache::GpuSource d{VK_NULL_HANDLE, VK_FORMAT_R32_SFLOAT, depth, 64, 2, 64 * c.scale, 32 * c.scale, 1, true, c.scale};
      d.written_rows = 32;
      cache->SetGpuSource(d);
      vk::TextureCache::GpuSource s{VK_NULL_HANDLE, VK_FORMAT_R8G8B8A8_UNORM, colour, 64, 2, 64 * c.scale, c.image_rows, 2, false, c.scale};
      s.written_rows = c.written_rows;
      cache->SetGpuSource(s);
      const vk::TextureCache::GpuSource* found = cache->FindGpuSource(depth);
      const int state = !found ? 0 : found->overlaid ? 2 : 1;
      std::printf("gfx_render_tests: colour source over a depth source %u rows down, %s: depth source %s\n", c.depth_row,
                  c.name, state == 0 ? "dropped" : state == 1 ? "kept" : "kept overlaid");
      wrong += state != c.expected;
      cache->DropGpuSources(colour, colour + 256 * row_bytes);
    }
    // A source's memory by its format's texel: a colour resolve (pitch x rows) and a depth source set before it at its
    // end, or over its last rows. k_8 1120x720 ends 0xCA000 below its base (Fable II's shadow map lies there).
    struct Extent {
      const char* name;
      VkFormat format;
      uint32_t pitch, rows, end, inside;
    };
    for (const Extent& c : {Extent{"k_8", VK_FORMAT_R8_UNORM, 1120, 720, 0xCA000, 0xC2000},
                            Extent{"k_1_5_5_5", VK_FORMAT_R16_UINT, 64, 64, 0x2000, 0x1000},
                            Extent{"k_8_8_8_8", VK_FORMAT_R8G8B8A8_UNORM, 64, 64, 0x4000, 0x3000},
                            Extent{"k_16_16_16_16", VK_FORMAT_R16G16B16A16_UNORM, 64, 64, 0x8000, 0x7000},
                            Extent{"k_16_16_16_16 signed", VK_FORMAT_R16G16B16A16_SNORM, 64, 64, 0x8000, 0x7000}}) {
      for (const bool inside : {false, true}) {
        for (const bool colour_first : {false, true}) {
          const uint32_t depth = colour + (inside ? c.inside : c.end);
          vk::TextureCache::GpuSource d{VK_NULL_HANDLE, VK_FORMAT_R32_SFLOAT, depth, 32, 2, 32, 32, 1, true, 1};
          vk::TextureCache::GpuSource s{VK_NULL_HANDLE, c.format, colour, c.pitch, 2, c.pitch, c.rows, 2, false, 1};
          d.written_rows = 32, s.written_rows = c.rows;
          cache->SetGpuSource(colour_first ? s : d);
          cache->SetGpuSource(colour_first ? d : s);
          const vk::TextureCache::GpuSource* older = cache->FindGpuSource(colour_first ? colour : depth);
          // Set first, the colour one keeps its rows above the depth one's; the depth one goes when it is covered.
          const bool untouched = older && !older->overlaid && older->height == (colour_first ? c.rows : 32);
          if (untouched == inside) {
            std::printf("gfx_render_tests: %s source, a depth source %s its end, set %s: wrong\n", c.name,
                        inside ? "before" : "at", colour_first ? "after" : "before");
            ++wrong;
          }
          cache->DropGpuSources(colour, colour + 0x200000);
        }
      }
    }
    CHECK(wrong == 0);
  }
  // A texture over a GPU source it cannot use reads guest memory: the miss is noted with the first condition the
  // source fails, its age and what memory holds of it; one over memory a source was dropped from lately, with what
  // dropped it. The log a live run is read from where its capture's replay does not show the fault (Far Cry 3's shop).
  if (vk::TextureCache* cache = renderer.texture_cache()) {
    const uint32_t wide = 0x1E4000, written = 0x1E8000;
    cache->source_misses().clear();
    vk::TextureCache::GpuSource a{VK_NULL_HANDLE, VK_FORMAT_R8G8B8A8_UNORM, wide, 128, 2, 128, 64, 1, false, 1};
    a.written_rows = 64;
    cache->SetGpuSource(a);
    // Below it: its rows past 32 trimmed (the memory is the newer one's).
    vk::TextureCache::GpuSource b{VK_NULL_HANDLE, VK_FORMAT_R8G8B8A8_UNORM, written, 64, 2, 64, 64, 2, false, 1};
    b.written_rows = 64;
    cache->SetGpuSource(b);
    cache->DropGpuSourcesWritten({{written, written + 0x100}});
    std::string error;
    for (const uint32_t base : {wide, written}) {
      // k_8_8_8_8, 64x64, tiled, pitch 64, endian 8in32 (as the sources)
      const uint32_t fetch[6] = {2u | (64u / 32) << 22 | 1u << 31, base | 6u | 2u << 6, 63u | 63u << 13, 0x688u << 1, 0,
                                 1u << 9};
      const bool viewed = cache->View(fetch, vk::TextureCache::ViewType::k2DArray, error) != VK_NULL_HANDLE;
      if (!viewed) std::printf("gfx_render_tests: texture at %08X not viewed: %s\n", base, error.c_str());
      CHECK(viewed);
    }
    uint32_t pitch_misses = 0, drop_misses = 0;
    for (const auto& [why, miss] : cache->source_misses()) {
      std::printf("gfx_render_tests: miss noted: %s\n", vk::TextureCache::FormatSourceMiss(why, miss).c_str());
      const std::string line = vk::TextureCache::FormatSourceMiss(why, miss);
      pitch_misses += why.find("at 001E4000, source 001E4000 (+0) colour host 37 128x32 scale 1: pitch "
                               "128, the texture's 64") != std::string::npos &&
                      miss.count == 1 && miss.min_age == 0 && miss.max_resolves == 1 && miss.states[0] == 1 &&
                      line.find("sources 001E4000") != std::string::npos;
      drop_misses += why.find("at 001E8000: no source: dropped by a CPU write 0 frame(s) before") != std::string::npos &&
                     miss.count == 1 && line.find("dropped 001E8000-001EC000 dropped by a CPU write") != std::string::npos;
    }
    CHECK(pitch_misses == 1 && drop_misses == 1);
    cache->DropGpuSources(wide, wide + 0x10000);
    cache->source_misses().clear();
  }
  // A draw without clipping under Direct3D 9's 8192 scissor (a screen-space rectangle) writes the rows its vertices
  // reach, not the whole surface: a depth rectangle over the first tile row (pixel rows 0-15 at pitch 64) turns those
  // rows of a colour surface at the same base into depth words and leaves a colour surface a tile row lower as it was.
  {
    const float red[4] = {1, 0, 0, 1};
    const float rect[3][4] = {{0, 0, 0.5f, 1}, {float(kSize), 0, 0.5f, 1}, {0, 16, 0.5f, 1}};
    for (uint32_t i = 0; i < 3; ++i) {
      for (uint32_t c = 0; c < 4; ++c) SetBig(kVertices + 0xA00 + 16 * i + 4 * c, Bits(rect[i][c]));
    }
    const vk::SurfaceKey near_colour{1024, kSize, 0, 0}, far_colour{1024 + 1, kSize, 0, 0};
    const uint32_t estimated = renderer.stats().extents_estimated;
    scenario("unclipped rectangle extent", nullptr, [&] {
      s.Run();  // the scenario's clears in first
      CHECK(renderer.ClearColor(near_colour, red));
      CHECK(renderer.ClearColor(far_colour, red));
      s.Reg(0x2204, 1u << 16);  // PA_CL_CLIP_CNTL: clip_disable
      s.Reg(0x2206, 3u << 8);   // PA_CL_VTE_CNTL: window coordinates as they are
      s.Put({Type0(0x200E, 2), 0, 8192u << 16 | 8192u});
      s.Put({Type0(0x2080, 3), 0, 0, 8192u << 16 | 8192u});
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
      s.Reg(kRbColorMask, 0);
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0xA00) | 3, 2u | 12u << 2});
      s.DrawAuto(8, 3);
    });
    std::vector<uint8_t> bytes;
    std::vector<uint32_t> near_words(kSize * kSize, 0), far_words(kSize * kSize, 0);
    CHECK(renderer.ReadBack(near_colour, kSize, kSize, bytes) && bytes.size() == near_words.size() * 4);
    if (bytes.size() == near_words.size() * 4) std::memcpy(near_words.data(), bytes.data(), bytes.size());
    CHECK(renderer.ReadBack(far_colour, kSize, kSize, bytes) && bytes.size() == far_words.size() * 4);
    if (bytes.size() == far_words.size() * 4) std::memcpy(far_words.data(), bytes.data(), bytes.size());
    const uint32_t red_word = Rgba(255, 0, 0, 255);
    uint32_t near_depth = 0, near_red = 0, far_red = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        near_depth += y < 16 && near_words[y * kSize + x] != red_word;
        near_red += y >= 16 && near_words[y * kSize + x] == red_word;
        far_red += far_words[y * kSize + x] == red_word;
      }
    }
    std::printf("gfx_render_tests: unclipped rectangle: %u extents estimated, colour at its base: %u depth words over "
                "its first 16 rows, %u red below; a tile row down: %u red\n",
                renderer.stats().extents_estimated - estimated, near_depth, near_red, far_red);
    CHECK(renderer.stats().extents_estimated > estimated);
    CHECK(near_depth == 16 * kSize && near_red == (kSize - 16) * kSize && far_red == kSize * kSize);
  }
  // Without clipping (PA_CL_CLIP_CNTL clip_disable) a rectangle just behind the near plane is drawn, its depth clamped
  // to 0, as Direct3D 9's clears on the console are (Fable II clears a target through a 4x MSAA depth alias with z
  // -3.7e-9: dropped, the colour kept the previous clear's depth words and a heat haze map shifted the frame's
  // bottom rows into streaks). A rectangle at z 0.75, then one at z -3.7e-9: the colour at the base reads depth 0.
  {
    const vk::SurfaceKey colour{1024, kSize, 0, 0};
    const float red[4] = {1, 0, 0, 1};
    auto rectangle = [&](float z) {
      const float rect[3][4] = {{0, 0, z, 1}, {float(kSize), 0, z, 1}, {0, 16, z, 1}};
      for (uint32_t i = 0; i < 3; ++i) {
        for (uint32_t c = 0; c < 4; ++c) SetBig(kVertices + 0xA00 + 16 * i + 4 * c, Bits(rect[i][c]));
      }
      s.Reg(0x2204, 1u << 16);  // PA_CL_CLIP_CNTL: clip_disable
      s.Reg(0x2206, 3u << 8);   // PA_CL_VTE_CNTL: window coordinates as they are
      s.Put({Type0(0x200E, 2), 0, 8192u << 16 | 8192u});
      s.Put({Type0(0x2080, 3), 0, 0, 8192u << 16 | 8192u});
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
      s.Reg(kRbColorMask, 0);
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0xA00) | 3, 2u | 12u << 2});
      s.DrawAuto(8, 3);
    };
    scenario("unclipped rectangle behind the near plane", nullptr, [&] {
      s.Run();
      CHECK(renderer.ClearColor(colour, red));
      rectangle(0.75f);
      rectangle(-3.7252903e-9f);
    });
    std::vector<uint8_t> bytes;
    uint32_t zero = 0, other = 0;
    if (renderer.ReadBack(colour, kSize, 16, bytes) && bytes.size() == size_t(kSize) * 16 * 4) {
      for (size_t i = 0; i < size_t(kSize) * 16; ++i) {
        uint32_t word;
        std::memcpy(&word, bytes.data() + 4 * i, 4);
        ((word >> 8) == 0 ? zero : other) += 1;
      }
    }
    std::printf("gfx_render_tests: unclipped rectangle behind the near plane: %u depth words 0, %u others\n", zero, other);
    CHECK(zero == kSize * 16 && other == 0);
  }
  // The same without a depth target: a colour-only rectangle at z -3.7e-9 with clip_disable (Direct3D 9 clearing the
  // leftover half tile row of a target with a 1x colour rectangle) is drawn over its 16 rows, not clipped away.
  {
    const uint32_t green = Rgba(0, 255, 0, 255);
    const float rect[3][4] = {{0, 0, -3.7252903e-9f, 1}, {float(kSize), 0, -3.7252903e-9f, 1}, {0, 16, -3.7252903e-9f, 1}};
    for (uint32_t i = 0; i < 3; ++i) {
      for (uint32_t c = 0; c < 4; ++c) SetBig(kVertices + 0xA00 + 16 * i + 4 * c, Bits(rect[i][c]));
    }
    Pixels p = scenario("unclipped colour rectangle behind the near plane", nullptr, [&] {
      s.Reg(0x2204, 1u << 16);  // PA_CL_CLIP_CNTL: clip_disable
      s.Reg(0x2206, 3u << 8);   // PA_CL_VTE_CNTL: window coordinates as they are
      s.Put({Type0(0x200E, 2), 0, 8192u << 16 | 8192u});
      s.Put({Type0(0x2080, 3), 0, 0, 8192u << 16 | 8192u});
      s.Color(0, 255, 0, 255);
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0xA00) | 3, 2u | 12u << 2});
      s.DrawAuto(8, 3);
    });
    uint32_t inside = 0, outside = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) (y < 16 ? inside : outside) += p.At(x, y) == green;
    }
    std::printf("gfx_render_tests: unclipped colour rectangle behind the near plane: %u green in its 16 rows, %u below\n",
                inside, outside);
    CHECK(inside == kSize * 16 && outside == 0);
  }
  // Scissor: the window scissor (16, 16)-(48, 48).
  {
    Pixels p = scenario("scissor", nullptr, [&] {
      s.Reg(kPaScWindowScissorTl, 16u << 16 | 16u);
      s.Reg(kPaScWindowScissorBr, 48u << 16 | 48u);
      s.Vertices(0);
      s.Color(255, 255, 255, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    CHECK(p.Count(Rgba(255, 255, 255, 255)) == 32 * 32 && p.At(16, 16) != kBlack && p.At(15, 16) == kBlack &&
          p.At(47, 47) != kBlack && p.At(48, 47) == kBlack);
  }
  // Stencil: the lower-left triangle writes 1 (ALWAYS, REPLACE, no colour), then a quad draws where stencil EQUALS 1.
  {
    const uint32_t yellow = Rgba(255, 255, 0, 255);
    Pixels p = scenario("stencil", nullptr, [&] {
      s.Reg(kRbColorMask, 0);
      s.Reg(kRbStencilRefMask, 0xFFu << 16 | 0xFFu << 8 | 1);
      s.Reg(kRbDepthControl, 1u | 7u << 8 | 2u << 14);  // stencil on, ALWAYS, zpass REPLACE
      s.Vertices(0);
      s.DrawAuto(kTriangleList, 3);
      s.Reg(kRbColorMask, 0xF);
      s.Reg(kRbDepthControl, 1u | 2u << 8);  // stencil on, EQUAL, keep
      s.Color(255, 255, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        if (!OnDiagonal(x, y)) wrong += (p.At(x, y) == yellow) != LowerLeft(x, y);
      }
    }
    std::printf("gfx_render_tests: stencil %u pixels, %u off the triangle\n", p.Count(yellow), wrong);
    CHECK(p.At(4, 59) == yellow && p.At(59, 4) == kBlack && wrong == 0);
  }

  // Back-face stencil: the lower-left triangle, a back face with clockwise front faces, writes 1 through the back
  // stencil state (RB_DEPTHCONTROL backface_enable, RB_STENCILREFMASK_BF) while the front state keeps; then the
  // quad draws where stencil EQUALS 1.
  {
    const uint32_t yellow = Rgba(255, 255, 0, 255);
    Pixels p = scenario("stencil back", nullptr, [&] {
      s.Reg(kRbColorMask, 0);
      s.Reg(kPaSuScModeCntl, 1u << 2);
      s.Reg(kRbStencilRefMask, 0xFFu << 16 | 0xFFu << 8 | 1);
      s.Reg(0x210C, 0xFFu << 16 | 0xFFu << 8 | 1);  // RB_STENCILREFMASK_BF
      s.Reg(kRbDepthControl, 1u | 1u << 7 | 7u << 8 | 7u << 20 | 2u << 26);  // front ALWAYS keep, back ALWAYS REPLACE
      s.Vertices(0);
      s.DrawAuto(kTriangleList, 3);
      s.Reg(kRbColorMask, 0xF);
      s.Reg(kPaSuScModeCntl, 0);
      s.Reg(kRbDepthControl, 1u | 2u << 8);
      s.Color(255, 255, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        if (!OnDiagonal(x, y)) wrong += (p.At(x, y) == yellow) != LowerLeft(x, y);
      }
    }
    std::printf("gfx_render_tests: back-face stencil %u pixels, %u off the triangle\n", p.Count(yellow), wrong);
    CHECK(p.At(4, 59) == yellow && p.At(59, 4) == kBlack && wrong == 0);
  }
  // Blend constants: source factor CONSTANT_COLOR (RB_BLEND_RED-ALPHA 0.5, 0.25, 1, 1), destination ZERO.
  {
    Pixels p = scenario("blend constants", nullptr, [&] {
      s.Put({Type0(0x2105, 4), Bits(0.5f), Bits(0.25f), Bits(1), Bits(1)});
      s.Reg(kRbBlendControl0, 12u | 1u << 16);  // colour CONSTANT_COLOR * src + 0, alpha ONE * src + 0
      s.Vertices(0);
      s.Color(200, 200, 200, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    const uint32_t px = p.At(32, 32);
    std::printf("gfx_render_tests: blend constants: %08X\n", px);
    CHECK(std::abs(int(px & 0xFF) - 100) <= 1 && std::abs(int(px >> 8 & 0xFF) - 50) <= 1 && (px >> 16 & 0xFF) == 200);
  }
  // Alpha test (RB_COLORCONTROL, RB_ALPHA_REF 0.5) on alpha 0.25: GREATER passes nothing, LESS everything.
  {
    const uint32_t color = Rgba(90, 40, 200, 64);
    uint32_t passed[2] = {};
    for (uint32_t i = 0; i < 2; ++i) {
      Pixels p = scenario("alpha test", nullptr, [&] {
        s.Reg(0x210E, Bits(0.5f));
        s.Reg(0x2202, (i ? 1u : 4u) | 1u << 3);
        s.Vertices(0);
        s.Color(90, 40, 200, 64);
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2202, 0);
      });
      passed[i] = p.Count(color);
    }
    std::printf("gfx_render_tests: alpha test: GREATER %u, LESS %u pixels\n", passed[0], passed[1]);
    CHECK(passed[0] == 0 && passed[1] == kSize * kSize);
  }
  // Wireframe fill (PA_SU_SC_MODE_CNTL poly_mode dual, both faces as lines): the quad's two triangles as their
  // edges only.
  {
    const uint32_t color = Rgba(250, 250, 250, 255);
    Pixels p = scenario("wireframe", nullptr, [&] {
      s.Reg(kPaSuScModeCntl, 1u << 3 | 1u << 5 | 1u << 8);
      s.Vertices(0);
      s.Color(250, 250, 250, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    std::printf("gfx_render_tests: wireframe: %u pixels\n", p.Count(color));
    CHECK(p.Count(color) > 60 && p.Count(color) < 400 && p.At(20, 30) == kBlack);
  }
  // Polygon offset: a second quad at the same depth passes LESS only moved towards the viewer by
  // PA_SU_POLY_OFFSET_FRONT_OFFSET (poly_offset_front_enable), in the depth format's units.
  {
    const uint32_t green = Rgba(0, 255, 0, 255), red = Rgba(255, 0, 0, 255);
    uint32_t reds[2] = {};
    for (uint32_t offset = 0; offset < 2; ++offset) {
      Pixels p = scenario("polygon offset", nullptr, [&] {
        s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 1u << 4);
        s.Vertices(0);
        s.Color(0, 255, 0, 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Put({Type0(0x2380, 2), Bits(0), Bits(offset ? -0.001f : 0.0f)});
        s.Reg(kPaSuScModeCntl, 1u << 11);
        s.Color(255, 0, 0, 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Put({Type0(0x2380, 2), 0, 0});
      });
      reds[offset] = p.Count(red);
      if (!offset) CHECK(p.Count(green) == kSize * kSize);
    }
    std::printf("gfx_render_tests: polygon offset: %u red pixels without, %u with\n", reds[0], reds[1]);
    CHECK(reds[0] == 0 && reds[1] == kSize * kSize);
  }
  // Window offset (PA_SC_WINDOW_OFFSET x 16, vtx_window_offset_enable): the quad and the window scissor move right.
  {
    const uint32_t color = Rgba(20, 220, 220, 255);
    Pixels p = scenario("window offset", nullptr, [&] {
      s.Reg(0x2080, 16);
      s.Reg(kPaSuScModeCntl, 1u << 16);
      s.Vertices(0);
      s.Color(20, 220, 220, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    std::printf("gfx_render_tests: window offset: %u pixels, first column %u\n", p.Count(color), p.At(15, 30) == color ? 15 : 16);
    CHECK(p.Count(color) == 48 * kSize && p.At(15, 30) == kBlack && p.At(16, 30) == color);
  }
  // MSAA 2x as samples: RB_SURFACE_INFO msaa 1 at pitch 64 (a 64x32 viewport and scissor) covers the 64x64 samples.
  {
    const uint32_t color = Rgba(200, 60, 120, 255);
    Pixels p = scenario("MSAA 2x as samples", nullptr, [&] {
      s.Reg(0x2000, 64u | 1u << 16);
      s.Reg(0x2302, 1);
      s.Put({Type0(0x210F, 6), Bits(32), Bits(32), Bits(-16), Bits(16), Bits(1), Bits(0)});
      s.Put({Type0(0x200E, 2), 0, 32u << 16 | 64u});
      s.Put({Type0(0x2080, 3), 0, 0, 32u << 16 | 64u});
      s.Vertices(0);
      s.Color(200, 60, 120, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2302, 0);
    });
    std::printf("gfx_render_tests: MSAA 2x as samples: %u of %u samples\n", p.Count(color), kSize * kSize);
    CHECK(p.Count(color) == kSize * kSize);
  }
  // Alpha to coverage (RB_COLORCONTROL alpha_to_mask_enable): a sample is kept when alpha reaches its threshold less
  // the pixel's dither offset. 1x, alpha 0.5: offsets 3 at even x and y only (threshold 1 - 3/4) keep a quarter; 2x,
  // alpha 0.6: the top samples (0.5) and not the bottom ones (1); 4x, alpha 0.6: BL (0.25) and TR (0.5), not TL
  // (0.75) or BR (1).
  {
    const uint32_t half = Rgba(30, 160, 90, 128), more = Rgba(30, 160, 90, 153);
    Pixels p = scenario("alpha to coverage 1x", nullptr, [&] {
      s.Reg(0x2202, 1u << 4 | 3u << 24);
      s.Vertices(0);
      s.Color(30, 160, 90, 128);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2202, 0);
    });
    const uint32_t kept_1x = p.Count(half);
    CHECK(kept_1x == kSize * kSize / 4 && p.At(0, 0) == half && p.At(1, 0) == kBlack && p.At(0, 1) == kBlack);
    p = scenario("alpha to coverage 2x", nullptr, [&] {
      s.Reg(0x2000, 64u | 1u << 16);
      s.Reg(0x2302, 1);
      s.Put({Type0(0x210F, 6), Bits(32), Bits(32), Bits(-16), Bits(16), Bits(1), Bits(0)});
      s.Put({Type0(0x200E, 2), 0, 32u << 16 | 64u});
      s.Put({Type0(0x2080, 3), 0, 0, 32u << 16 | 64u});
      s.Reg(0x2202, 1u << 4);
      s.Vertices(0);
      s.Color(30, 160, 90, 153);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2202, 0);
      s.Reg(0x2302, 0);
    });
    const uint32_t kept_2x = p.Count(more);
    CHECK(kept_2x == kSize * kSize / 2 && p.At(5, 0) == more && p.At(5, 1) == kBlack);
    p = scenario("alpha to coverage 4x", nullptr, [&] {
      s.Reg(0x2000, 32u | 2u << 16);
      s.Reg(0x2302, 1);
      s.Put({Type0(0x210F, 6), Bits(16), Bits(16), Bits(-16), Bits(16), Bits(1), Bits(0)});
      s.Put({Type0(0x200E, 2), 0, 32u << 16 | 32u});
      s.Put({Type0(0x2080, 3), 0, 0, 32u << 16 | 32u});
      s.Reg(0x2202, 1u << 4);
      s.Vertices(0);
      s.Color(30, 160, 90, 153);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2202, 0);
      s.Reg(0x2302, 0);
    });
    const uint32_t kept_4x = p.Count(more);
    std::printf("gfx_render_tests: alpha to coverage: 1x %u, 2x %u, 4x %u of %u samples\n", kept_1x, kept_2x, kept_4x,
                kSize * kSize);
    CHECK(kept_4x == kSize * kSize / 2 && p.At(0, 1) == more && p.At(1, 0) == more && p.At(0, 0) == kBlack &&
          p.At(1, 1) == kBlack);
  }
  // Occlusion queries (EVENT_WRITE_ZPD): a begin block (no end markers), the draws, an end block (D3D's markers in
  // its ZPass words): the renderer's count lands in the end block once the draws ran. A full-target quad passes every
  // sample; one the alpha test (GREATER 0.5 on alpha 0.25) discards passes none.
  if (renderer.CountsSamples()) {
    const uint32_t begin = 0x1F0000, end = 0x1F0040;
    uint32_t counts[2] = {};
    std::vector<uint32_t> latencies;
    uint64_t dropped = 0;
    renderer.WaitIdle();
    renderer.TakeQueryLatencies(latencies, dropped);  // the queries of earlier scenarios, if any
    std::chrono::steady_clock::duration kick_to_idle{};  // the longest time from a scenario's start to its run done
    for (uint32_t i = 0; i < 2; ++i) {
      std::memset(g_memory + begin, 0, 0x80);
      for (uint32_t word = 8; word < 24; word += 4) SetBig(end + word, 0xFFFFFEED);
      const auto started = std::chrono::steady_clock::now();
      scenario("occlusion query", nullptr, [&] {
        s.Reg(0x2325, begin);
        s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
        if (i) s.Reg(0x210E, Bits(0.5f)), s.Reg(0x2202, 4u | 1u << 3);
        s.Vertices(0);
        s.Color(90, 40, 200, i ? 64 : 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2202, 0);
        s.Reg(0x2325, end);
        s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
      });
      renderer.WaitIdle();
      kick_to_idle = std::max(kick_to_idle, std::chrono::steady_clock::now() - started);
      std::memcpy(&counts[i], g_memory + end + 16, 4);  // ZPass_A, host order
    }
    std::printf("gfx_render_tests: occlusion queries: %u and %u samples passed\n", counts[0], counts[1]);
    CHECK(counts[0] == kSize * kSize && counts[1] == 0);
    // Each query's end-to-result time is taken, within its own kick's run (that kick's Flush and its batch's fence,
    // never a later one: each scenario waits for the renderer to be idle), then the next period starts empty.
    renderer.TakeQueryLatencies(latencies, dropped);
    const auto bound = std::chrono::duration_cast<std::chrono::microseconds>(kick_to_idle).count();
    std::printf("gfx_render_tests: occlusion query latencies %u and %u us (bound %lld us)\n",
                latencies.size() > 0 ? latencies[0] : 0u, latencies.size() > 1 ? latencies[1] : 0u, (long long)bound);
    CHECK(latencies.size() == 2 && dropped == 0);
    for (uint32_t us : latencies) CHECK(us <= uint64_t(bound));
    renderer.TakeQueryLatencies(latencies, dropped);
    CHECK(latencies.empty() && dropped == 0);
  }
  // An occlusion query whose end comes after its draws' batch was submitted (a fence between them), nothing recorded
  // since: its counts are written once that batch has run (held 200 ms here), not at the batch's submission, where
  // the GPU has not counted them yet and a visible object read 0 samples (Mirror's Edge's small models flickered).
  if (renderer.CountsSamples()) {
    const uint32_t begin = 0x1F0200, end = 0x1F0240, fence = 0x1F0300;
    renderer.WaitIdle();
    std::vector<vk::VulkanRenderer::QueryTiming> timings;
    uint64_t dropped = 0;
    renderer.TakeQueryTimings(timings, dropped);
    std::memset(g_memory + begin, 0, 0x80);
    for (uint32_t word = 8; word < 24; word += 4) SetBig(end + word, 0xFFFFFEED);
    renderer.SetCompletionDelay(std::chrono::milliseconds(200));
    scenario("occlusion query ended after its batch", nullptr, [&] {
      s.Reg(0x2325, begin);
      s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
      s.Vertices(0);
      s.Color(90, 40, 200, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Put({Type3(pm4::EVENT_WRITE_SHD, 3), 0x14, fence, 1});
      s.Reg(0x2325, end);
      s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
    });
    renderer.WaitIdle();
    renderer.SetCompletionDelay(std::chrono::milliseconds(0));
    uint32_t count = 0;
    std::memcpy(&count, g_memory + end + 16, 4);
    renderer.TakeQueryTimings(timings, dropped);
    std::printf("gfx_render_tests: occlusion query ended after its batch: %u samples, written %u us after its end\n", count,
                timings.empty() ? 0u : timings[0].total);
    CHECK(count == kSize * kSize);
    CHECK(timings.size() == 1 && timings[0].total >= 100000);
  }
  // An occlusion query polled as a title polls it (GetData: its batch's fence word, then its end block): the
  // command processor on its own thread, the renderer on another (AsyncRenderer), the kick a write of CP_RB_WPTR.
  // Shapes: "fence at once" (the end, then the fence) and "fence after 200 draws" (Fable II's: each run of query ends
  // is followed by some 130-240 draws before the next fence). Each reports the polls and the time from the kick to the
  // fence seen and to the counts seen, and the renderer's stages. Then the same with each batch's completion held
  // 40 ms (a GPU that far behind): a thread sleeping on the command processor's progress (WaitProgress) wakes when
  // the counts land, not at its timeout, though the fence landed at the batch's submission.
  if (renderer.CountsSamples()) {
    const uint32_t begin = 0x1F0200, end = 0x1F0240, fence = 0x1F0300;
    renderer.WaitIdle();
    std::vector<vk::VulkanRenderer::QueryTiming> timings;
    uint64_t dropped = 0;
    renderer.TakeQueryTimings(timings, dropped);
    s.Defaults();
    s.Run();
    renderer.WaitIdle();
    cp.Start();
    {
      AsyncRenderer async(cp, renderer);
      cp.SetRenderer(&async);
      const auto load = [&](uint32_t address) {
        uint32_t v;
        std::memcpy(&v, g_memory + address, 4);
        return v;
      };
      // One query (its begin, a full-target quad, its end), `after` draws, a fence of `value`; the kick, then polls
      // until the fence word and the end block both changed. Returns {polls, us to the fence, us to the counts}.
      const auto issue = [&](uint32_t after, uint32_t value, bool sleep) {
        std::memset(g_memory + begin, 0, 0x80);
        for (uint32_t word = 8; word < 24; word += 4) SetBig(end + word, 0xFFFFFEED);
        std::memset(g_memory + fence, 0, 4);
        const uint32_t unwritten = load(end + 16);
        s.Reg(0x2325, begin);
        s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
        s.Vertices(0);
        s.Color(90, 40, 200, 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2325, end);
        s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
        for (uint32_t i = 0; i < after; ++i) s.DrawAuto(kTriangleStrip, 4);
        s.Put({Type3(pm4::EVENT_WRITE_SHD, 3), 0x14, fence, value});
        uint64_t polls = 0;
        double fence_us = -1;
        const auto kicked = std::chrono::steady_clock::now();
        cp.WriteRegister(reg::CP_RB_WPTR, s.write);
        for (;;) {
          const uint64_t seen = cp.Progress();
          ++polls;
          const bool fenced = load(fence) != 0;
          if (fenced && fence_us < 0) {
            fence_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - kicked).count();
          }
          if (fenced && load(end + 16) != unwritten) break;
          if (sleep) cp.WaitProgress(seen, std::chrono::milliseconds(400));
        }
        const double counts_us =
            std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - kicked).count();
        return std::array<double, 3>{double(polls), fence_us, counts_us};
      };
      const auto median = [](std::vector<double> v) {
        std::sort(v.begin(), v.end());
        return v.empty() ? 0.0 : v[v.size() / 2];
      };
      const auto stage = [&](uint32_t vk::VulkanRenderer::QueryTiming::*field) {
        std::vector<double> v;
        for (const auto& t : timings) v.push_back(t.*field);
        return median(v);
      };
      uint32_t value = 1;
      for (const uint32_t after : {0u, 200u}) {
        std::vector<double> polls, fence_us, counts_us;
        renderer.TakeQueryTimings(timings, dropped);
        for (uint32_t rep = 0; rep < 21; ++rep) {
          const auto r = issue(after, value++, false);
          polls.push_back(r[0]), fence_us.push_back(r[1]), counts_us.push_back(r[2]);
        }
        async.Drain();
        renderer.WaitIdle();
        renderer.TakeQueryTimings(timings, dropped);
        std::printf("gfx_render_tests: query polled, fence after %u draws: median %.0f polls, kick to fence %.0f us, "
                    "to counts %.0f us (renderer: end to submit %.0f us, on the GPU %.0f us, to write %.0f us)\n",
                    after, median(polls), median(fence_us), median(counts_us), stage(&vk::VulkanRenderer::QueryTiming::to_submit),
                    stage(&vk::VulkanRenderer::QueryTiming::on_gpu), stage(&vk::VulkanRenderer::QueryTiming::to_write));
        CHECK(timings.size() == 21 && dropped == 0);
      }
      // A GPU 40 ms behind: the fence lands at the submission (the batch released early), the counts 40 ms later.
      renderer.SetCompletionDelay(std::chrono::milliseconds(40));
      const uint32_t released_before = renderer.stats().batches_released;
      std::vector<double> waits, fence_us;
      for (uint32_t rep = 0; rep < 5; ++rep) {
        const auto r = issue(0, value++, true);
        waits.push_back(r[2]), fence_us.push_back(r[1]);
      }
      async.Drain();
      renderer.WaitIdle();
      renderer.SetCompletionDelay(std::chrono::milliseconds(0));
      const uint32_t released = renderer.stats().batches_released - released_before;
      std::printf("gfx_render_tests: query waited on progress with the GPU 40 ms behind: kick to fence %.1f ms, to counts "
                  "%.1f ms (median of 5; %u batches released at submission)\n",
                  median(fence_us) / 1e3, median(waits) / 1e3, released);
      CHECK(median(waits) >= 40e3 && median(waits) < 200e3);
      renderer.TakeQueryTimings(timings, dropped);
      cp.SetRenderer(&renderer);
    }
    cp.Stop();
  }
  // Occlusion queries over a 2x MSAA surface: two full-target quads, each in its own query; every guest sample (64x32
  // pixels, 2 samples each) passes in both.
  if (renderer.CountsSamples()) {
    const uint32_t blocks[2][2] = {{0x1F0000, 0x1F0040}, {0x1F0080, 0x1F00C0}};
    std::memset(g_memory + 0x1F0000, 0, 0x100);
    for (const auto& b : blocks) {
      for (uint32_t word = 8; word < 24; word += 4) SetBig(b[1] + word, 0xFFFFFEED);
    }
    scenario("occlusion queries at 2x MSAA", nullptr, [&] {
      s.Reg(0x2000, kSize | 1u << 16);  // RB_SURFACE_INFO: pitch 64, 2x MSAA
      s.Reg(0x2302, 1);                 // PA_SU_VTX_CNTL: pixel centers at integers (the quad covers every sample)
      s.Put({Type0(0x210F, 6), Bits(32), Bits(32), Bits(-16), Bits(16), Bits(1), Bits(0)});
      s.Put({Type0(0x200E, 2), 0, 32u << 16 | 64u});
      s.Put({Type0(0x2080, 3), 0, 0, 32u << 16 | 64u});
      s.Vertices(0);
      for (const auto& b : blocks) {
        s.Reg(0x2325, b[0]);
        s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
        s.Color(90, 40, 200, 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2325, b[1]);
        s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
      }
      s.Reg(0x2302, 0);
    });
    renderer.WaitIdle();
    uint32_t counts[2] = {};
    for (uint32_t i = 0; i < 2; ++i) std::memcpy(&counts[i], g_memory + blocks[i][1] + 16, 4);
    std::printf("gfx_render_tests: occlusion queries at 2x MSAA: %u and %u of %u samples\n", counts[0], counts[1], kSize * kSize);
    CHECK(counts[0] == kSize * kSize && counts[1] == kSize * kSize);
  }
  // A guest query around several draws, at 1x and at 2x (drawn as views): a full-target quad, the same quad the alpha
  // test discards, the full quad again. The count is both full quads' samples, and the three draws share one host
  // query; a second guest query with one draw takes its own.
  if (renderer.CountsSamples()) {
    for (const uint32_t msaa : {0u, 1u}) {
      const uint32_t blocks[2][2] = {{0x1F0000, 0x1F0040}, {0x1F0080, 0x1F00C0}};
      std::memset(g_memory + 0x1F0000, 0, 0x100);
      for (const auto& b : blocks) {
        for (uint32_t word = 8; word < 24; word += 4) SetBig(b[1] + word, 0xFFFFFEED);
      }
      const uint64_t host_before = renderer.stats().host_queries;
      scenario("occlusion query over several draws", nullptr, [&] {
        if (msaa) {
          s.Reg(0x2000, kSize | 1u << 16);  // RB_SURFACE_INFO: pitch 64, 2x MSAA
          s.Reg(0x2302, 1);                 // PA_SU_VTX_CNTL: pixel centers at integers (the quad covers every sample)
          s.Put({Type0(0x210F, 6), Bits(32), Bits(32), Bits(-16), Bits(16), Bits(1), Bits(0)});
          s.Put({Type0(0x200E, 2), 0, 32u << 16 | 64u});
          s.Put({Type0(0x2080, 3), 0, 0, 32u << 16 | 64u});
        }
        s.Vertices(0);
        s.Reg(0x2325, blocks[0][0]);
        s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
        s.Color(90, 40, 200, 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x210E, Bits(0.5f)), s.Reg(0x2202, 4u | 1u << 3);
        s.Color(90, 40, 200, 64);
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2202, 0);
        s.Color(20, 200, 40, 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2325, blocks[0][1]);
        s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
        s.Reg(0x2325, blocks[1][0]);
        s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2325, blocks[1][1]);
        s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
        if (msaa) s.Reg(0x2302, 0);
      });
      renderer.WaitIdle();
      uint32_t counts[2] = {};
      for (uint32_t i = 0; i < 2; ++i) std::memcpy(&counts[i], g_memory + blocks[i][1] + 16, 4);
      const uint64_t host = renderer.stats().host_queries - host_before;
      const uint32_t samples = kSize * kSize;  // a full quad: 64x64 pixels at 1x, 64x32 of 2 samples at 2x
      std::printf("gfx_render_tests: occlusion query over three draws at %ux: %u and %u samples (full quad %u), %llu host queries\n",
                  msaa ? 2u : 1u, counts[0], counts[1], samples, (unsigned long long)host);
      CHECK(counts[0] == 2 * samples && counts[1] == samples);
      CHECK(host == 2);
    }
  }
  // A guest query over draws into two colour targets: the second draw ends the first draw's pass and begins another.
  // Each pass takes its own host query (2), and the count is both full quads' samples. Before the fix the second draw
  // took the first pass's query index before ending its pass and began it again in the new one (no reset between:
  // VUID-vkCmdBeginQuery-None-00807, one host query, the first pass's samples lost).
  if (renderer.CountsSamples()) {
    const uint32_t begin = 0x1F0000, end = 0x1F0040;
    std::memset(g_memory + begin, 0, 0x80);
    for (uint32_t word = 8; word < 24; word += 4) SetBig(end + word, 0xFFFFFEED);
    const uint64_t host_before = renderer.stats().host_queries;
    scenario("occlusion query over two passes", nullptr, [&] {
      s.Vertices(0);
      s.Reg(0x2325, begin);
      s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
      s.Color(90, 40, 200, 255);
      s.Reg(0x2001, 1536);  // RB_COLOR_INFO: k_8_8_8_8 at EDRAM tile 1536 (another pass)
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 0);     // back to the target the scenario reads
      s.Color(20, 200, 40, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2325, end);
      s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
    });
    renderer.WaitIdle();
    uint32_t count = 0;
    std::memcpy(&count, g_memory + end + 16, 4);
    const uint64_t host = renderer.stats().host_queries - host_before;
    std::printf("gfx_render_tests: occlusion query over two passes: %u samples (two full quads %u), %llu host queries\n",
                count, 2 * kSize * kSize, (unsigned long long)host);
    CHECK(count == 2 * kSize * kSize && host == 2);
  }
  // Occlusion counts switched off (SetOcclusionCounts(false)): the renderer no longer counts, and the command
  // processor answers the query at once with its fixed count (every object visible), the draw that passes nothing too.
  {
    renderer.SetOcclusionCounts(false);
    const uint32_t begin = 0x1F0000, end = 0x1F0040;
    std::memset(g_memory + begin, 0, 0x80);
    for (uint32_t word = 8; word < 24; word += 4) SetBig(end + word, 0xFFFFFEED);
    scenario("occlusion query, fixed count", nullptr, [&] {
      s.Reg(0x2325, begin);
      s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
      s.Reg(0x210E, Bits(0.5f)), s.Reg(0x2202, 4u | 1u << 3);
      s.Vertices(0);
      s.Color(90, 40, 200, 64);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2202, 0);
      s.Reg(0x2325, end);
      s.Put({Type3(pm4::EVENT_WRITE_ZPD, 1), 0x15});
    });
    renderer.WaitIdle();
    uint32_t total = 0, zpass = 0;
    std::memcpy(&total, g_memory + end, 4), std::memcpy(&zpass, g_memory + end + 16, 4);  // Total_A, ZPass_A
    std::printf("gfx_render_tests: occlusion counts off: Total %u, ZPass %u (counts %s)\n", total, zpass,
                renderer.CountsSamples() ? "on" : "off");
    CHECK(!renderer.CountsSamples() && total == 1000 && zpass == 1000);
    renderer.SetOcclusionCounts(true);
  }
  // User clip plane 0 (PA_CL_CLIP_CNTL ucp_ena_0, PA_CL_UCP_0 = x >= 0 in clip space): the right half is kept.
  {
    const uint32_t color = Rgba(240, 120, 0, 255);
    Pixels p = scenario("user clip plane", nullptr, [&] {
      s.Put({Type0(0x2388, 4), Bits(1), Bits(0), Bits(0), Bits(0)});
      s.Reg(0x2204, 1);
      s.Vertices(0);
      s.Color(240, 120, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2204, 0);
    });
    std::printf("gfx_render_tests: user clip plane: %u pixels\n", p.Count(color));
    CHECK(p.Count(color) == kSize * kSize / 2 && p.At(31, 30) == kBlack && p.At(32, 30) == color);
  }

  // Several targets and formats: a pixel shader writing oC0 = c0 and oC1 = c1; colour 1 a k_16_16_16_16_FLOAT
  // surface at EDRAM tile 512 (its own host image, apart from colour 0's).

  {
    const vk::SurfaceKey color1{512, kSize, 7, 0};
    const float zero[4] = {0, 0, 0, 0};
    CHECK(renderer.ClearColor(color1, zero));
    Pixels p = scenario("two targets", nullptr, [&] {
      s.Shader(1, t::BuildTwoTargetPixelShader());
      s.Reg(0x2003, 7u << 16 | 512);  // RB_COLOR1_INFO
      s.Reg(kRbColorMask, 0xFF);
      s.Put({Type3(pm4::SET_CONSTANT, 9), 0u << 16 | 1024, Bits(51 / 255.0f), Bits(102 / 255.0f), Bits(153 / 255.0f), Bits(1),
             Bits(0.5f), Bits(-2.0f), Bits(1024.0f), Bits(0.125f)});
      s.Vertices(0);
      s.DrawAuto(kTriangleStrip, 4);
    });
    CHECK(p.Count(Rgba(51, 102, 153, 255)) == kSize * kSize);
    std::vector<uint8_t> bytes;
    CHECK(renderer.ReadBack(color1, kSize, kSize, bytes));
    // Half floats: 0.5 = 0x3800, -2 = 0xC000, 1024 = 0x6400, 0.125 = 0x3000.
    uint32_t exact = 0;
    for (size_t i = 0; i + 8 <= bytes.size(); i += 8) {
      uint16_t h[4];
      std::memcpy(h, bytes.data() + i, 8);
      exact += h[0] == 0x3800 && h[1] == 0xC000 && h[2] == 0x6400 && h[3] == 0x3000;
    }
    if (bytes.size() >= 8) {
      uint16_t h[4];
      std::memcpy(h, bytes.data(), 8);
      std::printf("gfx_render_tests: colour 1 first pixel %04X %04X %04X %04X\n", h[0], h[1], h[2], h[3]);
    }
    std::printf("gfx_render_tests: two targets: colour 1 (16_16_16_16_FLOAT) %u of %u pixels exact\n", exact, kSize * kSize);
    CHECK(exact == kSize * kSize);
  }
  // Pixel parameter generation (SQ_PROGRAM_CNTL param_gen, SQ_CONTEXT_MISC param_gen_pos = 0): the pixel shader
  // exports r0, which the rasterizer fills with the pixel's position (x with the back-facing sign, y), 0 for a
  // triangle in z and 0 in w; drawn into a 16_16_16_16_FLOAT target so the positions stay exact.
  {
    const vk::SurfaceKey target{1536, kSize, 7, 0};
    const float zero[4] = {0, 0, 0, 0};
    CHECK(renderer.ClearColor(target, zero));
    scenario("parameter generation", nullptr, [&] {
      s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, true}));
      s.Reg(0x2001, 7u << 16 | 1536);  // RB_COLOR_INFO: k_16_16_16_16_FLOAT at tile 1536
      s.Reg(0x2180, 1u << 18);         // SQ_PROGRAM_CNTL: param_gen, one register each
      s.Reg(0x2181, 0);                // SQ_CONTEXT_MISC: param_gen_pos 0
      s.Vertices(0);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2180, 0);
    });
    std::vector<uint8_t> bytes;
    CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
    auto half = [](uint16_t h) {
      const float magnitude = std::ldexp(float((h & 0x3FF) | ((h >> 10) & 0x1F ? 0x400 : 0)), ((h >> 10) & 0x1F ? (h >> 10) & 0x1F : 1) - 25);
      return h & 0x8000 ? -magnitude : magnitude;
    };
    uint32_t exact = 0, back_facing = 0;
    for (uint32_t y = 0; y < kSize && bytes.size() == kSize * kSize * 8; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        uint16_t h[4];
        std::memcpy(h, bytes.data() + (size_t(y) * kSize + x) * 8, 8);
        exact += std::fabs(half(h[0])) == float(x) && half(h[1]) == float(y) && (h[2] & 0x7FFF) == 0 && h[3] == 0;
        back_facing += (h[0] & 0x8000) != 0;
      }
    }
    std::printf("gfx_render_tests: parameter generation: %u of %u pixels with their own position, %u back-facing\n", exact,
                kSize * kSize, back_facing);
    CHECK(exact == kSize * kSize && (back_facing == 0 || back_facing == kSize * kSize - kSize));
  }
  // The same over a guest MSAA surface, which the renderer draws as its samples (2x: twice the rows; 4x: twice the
  // columns too): each sample gets its guest pixel's position, as the console's pixel shader does (a soft particle
  // reading the scene's depth at its pixel read rows twice too far down before: Call of Duty: Black Ops's lamp halos
  // were cut to their quads).
  for (const uint32_t msaa : {1u, 2u}) {
    const vk::SurfaceKey target{1536, kSize, 7, 0};
    const float zero[4] = {0, 0, 0, 0};
    CHECK(renderer.ClearColor(target, zero));
    const uint32_t pitch = msaa == 2 ? kSize / 2 : kSize, rows = kSize / 2;
    scenario(msaa == 1 ? "parameter generation at 2x MSAA" : "parameter generation at 4x MSAA", nullptr, [&] {
      s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, true}));
      s.Reg(0x2000, pitch | msaa << 16);  // RB_SURFACE_INFO: the pitch in pixels, the MSAA mode
      s.Reg(0x2001, 7u << 16 | 1536);     // RB_COLOR_INFO: k_16_16_16_16_FLOAT at tile 1536
      s.Reg(0x2302, 1);
      s.Put({Type0(0x210F, 6), Bits(pitch / 2.0f), Bits(pitch / 2.0f), Bits(-float(rows) / 2.0f), Bits(rows / 2.0f), Bits(1), Bits(0)});
      s.Put({Type0(0x200E, 2), 0, rows << 16 | pitch});
      s.Put({Type0(0x2080, 3), 0, 0, rows << 16 | pitch});
      s.Reg(0x2180, 1u << 18);  // SQ_PROGRAM_CNTL: param_gen
      s.Reg(0x2181, 0);
      s.Vertices(0);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2180, 0);
      s.Reg(0x2302, 0);
    });
    std::vector<uint8_t> bytes;
    CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
    auto half = [](uint16_t h) {
      const float magnitude = std::ldexp(float((h & 0x3FF) | ((h >> 10) & 0x1F ? 0x400 : 0)), ((h >> 10) & 0x1F ? (h >> 10) & 0x1F : 1) - 25);
      return h & 0x8000 ? -magnitude : magnitude;
    };
    uint32_t exact = 0;
    for (uint32_t y = 0; y < kSize && bytes.size() == kSize * kSize * 8; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        uint16_t h[2];
        std::memcpy(h, bytes.data() + (size_t(y) * kSize + x) * 8, 4);
        exact += std::fabs(half(h[0])) == float(msaa == 2 ? x / 2 : x) && half(h[1]) == float(y / 2);
      }
    }
    std::printf("gfx_render_tests: parameter generation at %ux MSAA: %u of %u samples with their pixel's position\n",
                msaa == 2 ? 4 : 2, exact, kSize * kSize);
    CHECK(exact == kSize * kSize);
  }
  // A render target the renderer has not held before reads zeros, as the console's EDRAM before anything is drawn
  // there, not what video memory held (a title blending over a target before its first clear showed that as
  // flickering colours). Fresh targets of three formats, read back before any draw.
  {
    uint32_t nonzero = 0;
    for (const uint32_t format : {0u, 6u, 7u}) {
      const vk::SurfaceKey fresh{1960 + format * 8, kSize, format, 0};  // tiles no clear reaches
      std::vector<uint8_t> bytes;
      CHECK(renderer.ReadBack(fresh, kSize, kSize, bytes));
      for (uint8_t b : bytes) nonzero += b != 0;
    }
    std::printf("gfx_render_tests: fresh render targets: %u nonzero bytes\n", nonzero);
    CHECK(nonzero == 0);
  }
  // The colour exponent bias of RB_COLOR_INFO: +1 doubles what the shader writes (0.2 -> 0.4).
  {
    Pixels p = scenario("exponent bias", nullptr, [&] {
      s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      s.Reg(0x2001, 1u << 20 | 0u << 16 | 0);  // bias +1, k_8_8_8_8, tile 0
      s.Vertices(0);
      s.Color(51, 102, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    std::printf("gfx_render_tests: exponent bias +1: %08X\n", p.At(10, 10));
    CHECK(p.Count(Rgba(102, 204, 0, 255)) == kSize * kSize);
  }

  // Textures: a full-target quad with texcoords sampling a 32x32 texture (point filtering, one texel per 2x2
  // pixels) whose quadrants have four colours; linear and tiled k_8_8_8_8, tiled DXT1.
  {
    // Vertices: position xyzw, texcoord uv (top of the target is v = 0).
    const uint32_t quad = kVertices + 0x400;
    const float v[4][6] = {{-1, -1, 0, 1, 0, 1}, {1, -1, 0, 1, 1, 1}, {-1, 1, 0, 1, 0, 0}, {1, 1, 0, 1, 1, 0}};
    for (uint32_t i = 0; i < 4; ++i) {
      for (uint32_t c = 0; c < 6; ++c) SetBig(quad + 24 * i + 4 * c, Bits(v[i][c]));
    }
    // Quadrant colours (top-left, top-right, bottom-left, bottom-right), exact in RGB565 for DXT1.
    const uint32_t quadrant[4] = {Rgba(255, 0, 0, 255), Rgba(0, 255, 0, 255), Rgba(0, 0, 255, 255), Rgba(255, 255, 255, 255)};
    const uint16_t quadrant565[4] = {0xF800, 0x07E0, 0x001F, 0xFFFF};
    auto quadrant_of = [](uint32_t x, uint32_t y, uint32_t half) { return (y >= half ? 2 : 0) + (x >= half ? 1 : 0); };
    struct Case {
      const char* name;
      uint32_t base, format, endian, tiled;
    };
    const Case cases[] = {{"8888 linear", 0x50000, 6, 2, 0}, {"8888 tiled", 0x60000, 6, 2, 1}, {"DXT1 tiled", 0x70000, 18, 1, 1}};
    for (const Case& c : cases) {
      // The texels as the title stores them: big-endian words, rows of 256-byte pitch (linear) or 32x32 tiles.
      if (c.format == 6) {
        for (uint32_t y = 0; y < 32; ++y) {
          for (uint32_t x = 0; x < 32; ++x) {
            const uint32_t at = c.tiled ? uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 32, 2)) : y * 256 + x * 4;
            SetBig(c.base + at, quadrant[quadrant_of(x, y, 16)]);  // 8-in-32 swapped: R in the low byte
          }
        }
      } else {
        for (uint32_t by = 0; by < 8; ++by) {
          for (uint32_t bx = 0; bx < 8; ++bx) {
            const uint32_t at = uint32_t(vk::TiledOffset2D(int32_t(bx), int32_t(by), 8, 3));
            const uint16_t color = quadrant565[quadrant_of(bx, by, 4)];
            const uint8_t block[8] = {uint8_t(color >> 8), uint8_t(color), 0, 0, 0, 0, 0, 0};  // 8-in-16: big-endian halves
            std::memcpy(g_memory + c.base + at, block, 8);
          }
        }
      }
      Pixels p = scenario(c.name, nullptr, [&] {
        s.Shader(0, t::BuildTexturedVertexShader());
        s.Shader(1, t::BuildTexturedPixelShader(1));
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});  // vf0: 4 vertices of 6 floats
        // tf1 (fetch dwords 6-11): texture, clamp to edge, pitch 32, tiled; format, endian, base; 32x32; swizzle
        // RGBA, point filtering; 2D.
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 1u << 22 | c.tiled << 31,
               c.format | c.endian << 6 | c.base, 31u | 31u << 13, 0x688u << 1, 0, 1u << 9});
        s.DrawAuto(kTriangleStrip, 4);
      });
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) wrong += p.At(x, y) != quadrant[quadrant_of(x, y, 32)];
      }
      std::printf("gfx_render_tests: texture %s: %u of %u pixels wrong (top-left %08X, bottom-right %08X)\n", c.name, wrong,
                  kSize * kSize, p.At(5, 5), p.At(60, 60));
      CHECK(wrong == 0);
    }
    // Mip levels: a 128x128 tiled k_8_8_8_8 texture, red, whose level 1 (64x64, at the mip address, its own tiled
    // pitch) is green, drawn over the 64x64 target: one texel a pixel at level 1, so all green. Then a packed mip
    // tail: a 32x16 texture's level 1 (blue), read from its packed offset in the mip tile.
    {
      const uint32_t base = 0xA0000, mips = 0xB0000;
      for (uint32_t y = 0; y < 128; ++y) {
        for (uint32_t x = 0; x < 128; ++x) SetBig(base + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 128, 2)), Rgba(255, 0, 0, 255));
      }
      for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) SetBig(mips + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2)), Rgba(0, 255, 0, 255));
      }
      auto mipped = [&](uint32_t address, uint32_t mip_address, uint32_t width, uint32_t height, bool packed, uint32_t min_level) {
        s.Shader(0, t::BuildTexturedVertexShader());
        s.Shader(1, t::BuildTexturedPixelShader(1));
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        // tf1: point filters, levels 0-1 (mip filter point), 2D, the mip address (and the packed bit).
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | (std::max(width, 32u) / 32) << 22 | 1u << 31,
               6u | 2u << 6 | address, (width - 1) | (height - 1) << 13, 0x688u << 1, min_level << 2 | 1u << 6,
               1u << 9 | (packed ? 1u << 11 : 0u) | mip_address});
        s.DrawAuto(kTriangleStrip, 4);
      };
      const uint32_t green = Rgba(0, 255, 0, 255), blue = Rgba(0, 0, 255, 255);
      Pixels p = scenario("mip levels", nullptr, [&] { mipped(base, mips, 128, 128, false, 0); });
      std::printf("gfx_render_tests: mip levels: %u of %u pixels from level 1\n", p.Count(green), kSize * kSize);
      CHECK(p.Count(green) == kSize * kSize);
      // The packed tail: a 32x16 texture's shorter side is 16, so every level is packed, level 1 (16x8) at y = 8 of
      // the mip address's tile (a wide texture's levels go down the tile). Levels 1-1 (mip_min_level 1): the sampler
      // reads level 1 only.
      const uint32_t tail_base = 0xB8000, tail_mips = 0xB9000;
      for (uint32_t y = 0; y < 32; ++y) {
        for (uint32_t x = 0; x < 32; ++x) {
          SetBig(tail_base + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 32, 2)), Rgba(255, 0, 0, 255));
          SetBig(tail_mips + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 32, 2)), y >= 8 && y < 16 ? blue : Rgba(255, 0, 0, 255));
        }
      }
      p = scenario("packed mip tail", nullptr, [&] { mipped(tail_base, tail_mips, 32, 16, true, 1); });
      std::printf("gfx_render_tests: packed mip tail: %u of %u pixels from level 1\n", p.Count(blue), kSize * kSize);
      CHECK(p.Count(blue) == kSize * kSize);
    }
    // A signed texture: k_8_8_8_8 with every component signed (sign 1), texels 0x40 0xC0 0x40 0x7F, read as
    // 64/127 = 0.504, -0.504, 0.504, 1 into a 16_16_16_16_FLOAT target.
    {
      const uint32_t signed_base = 0xC0000;
      for (uint32_t y = 0; y < 32; ++y) {
        for (uint32_t x = 0; x < 32; ++x) {
          SetBig(signed_base + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 32, 2)), Rgba(0x40, 0xC0, 0x40, 0x7F));
        }
      }
      const vk::SurfaceKey target{1536, kSize, 7, 0};
      const float zero[4] = {0, 0, 0, 0};
      CHECK(renderer.ClearColor(target, zero));
      scenario("signed texture", nullptr, [&] {
        s.Shader(0, t::BuildTexturedVertexShader());
        s.Shader(1, t::BuildTexturedPixelShader(1));
        s.Reg(0x2001, 7u << 16 | 1536);
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 0x55u << 2 | 2u << 10 | 2u << 13 | 1u << 22 | 1u << 31,
               6u | 2u << 6 | signed_base, 31u | 31u << 13, 0x688u << 1, 0, 1u << 9});
        s.DrawAuto(kTriangleStrip, 4);
      });
      std::vector<uint8_t> bytes;
      CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
      auto half = [](uint16_t h) {
        const uint32_t e = (h >> 10) & 0x1F;
        const float m = std::ldexp(float((h & 0x3FF) | (e ? 0x400 : 0)), (e ? int(e) : 1) - 25);
        return h & 0x8000 ? -m : m;
      };
      uint32_t right = 0;
      float first[4] = {};
      for (size_t i = 0; i + 8 <= bytes.size(); i += 8) {
        uint16_t h[4];
        std::memcpy(h, bytes.data() + i, 8);
        if (!i) for (int k = 0; k < 4; ++k) first[k] = half(h[k]);
        right += std::fabs(half(h[0]) - 64 / 127.0f) < 0.002f && std::fabs(half(h[1]) + 64 / 127.0f) < 0.002f &&
                 std::fabs(half(h[2]) - 64 / 127.0f) < 0.002f && std::fabs(half(h[3]) - 1.0f) < 0.002f;
      }
      std::printf("gfx_render_tests: signed texture: %u of %u pixels right (%.3f %.3f %.3f %.3f)\n", right, kSize * kSize,
                  first[0], first[1], first[2], first[3]);
      CHECK(right == kSize * kSize);
      s.Reg(0x2001, 0);
    }
    // Resolve: the quadrant texture (tiled k_8_8_8_8 at 0x60000) drawn into colour 0, resolved to guest memory at
    // 0x80000 (k_8_8_8_8, 8-in-32, tiled, pitch 64) with a green clear of the target, then sampled back from there.
    const uint32_t rect = kVertices + 0x800, resolved = 0x80000;
    const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    std::memset(g_memory + resolved, 0xCD, 64 * 64 * 4);
    auto textured = [&](uint32_t base, uint32_t size) {
      s.Shader(0, t::BuildTexturedVertexShader());
      s.Shader(1, t::BuildTexturedPixelShader(1));
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
      s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | (size / 32) << 22 | 1u << 31,
             6u | 2u << 6 | base, (size - 1) | (size - 1) << 13, 0x688u << 1, 0, 1u << 9});
      s.DrawAuto(kTriangleStrip, 4);
    };
    const uint32_t green = Rgba(0, 255, 0, 255);
    Pixels p = scenario("resolve", nullptr, [&] {
      textured(0x60000, 32);
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});  // vf0: the copy rectangle
      // Control (colour 0, clear colour and depth), base, pitch, info.
      s.Put({Type0(0x2318, 4), 0u | 1u << 8 | 1u << 9, resolved, 64u | 64u << 16, 2u | 6u << 7});
      s.Reg(0x231E, 0xFF00FF00);  // RB_COLOR_CLEAR: green, opaque (component 0 in the low byte)
      s.Reg(0x231D, 0);           // RB_DEPTH_CLEAR: depth 0 (nearest), stencil 0
      s.Reg(0x2208, 6);           // EDRAM copy mode
      s.DrawAuto(8, 3);           // the rectangle list the runtime draws for a resolve
      s.Reg(0x2208, 4);
      // The depth clear took: a quad at depth 0.5 tested LESS draws nothing over depth 0.
      s.Shader(0, t::BuildFetchPositionShader());
      s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 1u << 4);
      s.Vertices(0);
      s.Color(255, 0, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    std::printf("gfx_render_tests: resolve: target after clear %u of %u green\n", p.Count(green), kSize * kSize);
    CHECK(p.Count(green) == kSize * kSize);
    uint32_t wrong_texels = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        uint32_t big;
        std::memcpy(&big, g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
        wrong_texels += std::byteswap(big) != quadrant[quadrant_of(x, y, 32)];
      }
    }
    std::printf("gfx_render_tests: resolve: %u of %u texels wrong in guest memory\n", wrong_texels, kSize * kSize);
    CHECK(wrong_texels == 0);
    p = scenario("resolved texture", nullptr, [&] { textured(resolved, 64); });
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) wrong += p.At(x, y) != quadrant[quadrant_of(x, y, 32)];
    }
    std::printf("gfx_render_tests: resolve: sampled back, %u of %u pixels wrong\n", wrong, kSize * kSize);
    CHECK(wrong == 0);
    // A resolve clearing a D24FS8 depth surface to the float24 word 0xFFFFFF (1.99999988: above 1.0, a depth clear
    // value Vulkan takes only with VK_EXT_depth_range_unrestricted, else clamped to 1.0): a quad at depth 0.5 tested
    // LESS then draws everywhere. Before the fix the validation layer reported VUID-VkClearDepthStencilValue-depth-00022.
    {
      const uint32_t red = Rgba(255, 0, 0, 255);
      Pixels far = scenario("resolve clearing float24 depth above 1.0", nullptr, [&] {
        s.Reg(0x2002, 1u << 16 | 1024);  // RB_DEPTH_INFO: D24FS8 at EDRAM tile 1024
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
        s.Put({Type0(0x2318, 4), 0u | 1u << 8 | 1u << 9, 0x1B8000u, 64u | 64u << 16, 2u | 6u << 7});
        s.Reg(0x231E, 0xFF00FF00);
        s.Reg(0x231D, 0xFFFFFF00);  // RB_DEPTH_CLEAR: float24 0xFFFFFF, stencil 0
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
        s.Shader(0, t::BuildFetchPositionShader());
        s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
        s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 1u << 4);
        s.Vertices(0);
        s.Color(255, 0, 0, 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(kRbDepthControl, 0);
        s.Reg(0x2002, 0);
      });
      std::printf("gfx_render_tests: resolve clearing float24 depth above 1.0: %u of %u pixels drawn at depth 0.5\n",
                  far.Count(red), kSize * kSize);
      CHECK(far.Count(red) == kSize * kSize);
    }
    // Textures of a resolve's exact size sample its image in place (no copy). A chain at one address (a luminance or
    // bloom chain): each step resolves the target, cleared to its own colour, to one address and samples it back in the
    // same batch; the image goes from sampled to resolved into and back each step. Between two steps the destination
    // is resolved with the red/blue swap (another image format, B8G8R8A8: the R8G8B8A8 image kept as a spare, its
    // views with it), sampled in place as k_8_8_8_8 with red and blue exchanged as a copy of its bytes shows them.
    {
      auto resolve_to = [&](uint32_t base, uint32_t info, uint32_t rectangle, uint32_t rows) {
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rectangle | 3, 2u | 6u << 2});  // vf0: the copy rectangle
        s.Put({Type0(0x2318, 4), 0u, base, 64u | rows << 16, info});                     // no clear
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      };
      const uint32_t chain_base = 0x150000;  // its own address: `resolved` keeps the quadrant for the swap below
      const uint32_t direct_before = renderer.stats().texture_direct_views, copies_before = renderer.stats().texture_gpu_copies;
      uint32_t chain_wrong = 0;
      for (uint32_t step = 0; step < 5; ++step) {
        if (step == 3) {
          const float orange[4] = {200 / 255.0f, 100 / 255.0f, 30 / 255.0f, 1.0f};
          const Pixels swapped = scenario("resolve chain: red/blue swap", orange, [&] {
            resolve_to(chain_base, 2u | 6u << 7 | 1u << 24, rect, 64);
            textured(chain_base, 64);
          });
          chain_wrong += kSize * kSize - swapped.Count(Rgba(30, 100, 200, 255));
        }
        const uint32_t colour = Rgba(40 * step + 20, 250 - 50 * step, 60 * step, 255);
        const float clear[4] = {(40 * step + 20) / 255.0f, (250 - 50 * step) / 255.0f, (60 * step) / 255.0f, 1.0f};
        const Pixels chain = scenario("resolve chain", clear, [&] {
          resolve_to(chain_base, 2u | 6u << 7, rect, 64);
          textured(chain_base, 64);
        });
        chain_wrong += kSize * kSize - chain.Count(colour);
      }
      const uint32_t direct = renderer.stats().texture_direct_views - direct_before;
      const uint32_t copies = renderer.stats().texture_gpu_copies - copies_before;
      std::printf("gfx_render_tests: resolve chain: 5 steps and a swapped one at one address, %u pixels wrong, %u sampled in place, %u copies\n",
                  chain_wrong, direct, copies);
      CHECK(chain_wrong == 0 && direct >= 6 && copies == 0);
      // A texture never sampled before: its slot is in the cache, still empty, while the renderer's read before its
      // memory is hashed runs (it applies CPU writes, which asks the cache which textures span a superseded resolve).
      // The cache's walks over its textures skip that slot: Mirror's Edge crashed there at 1440p. The renderer's
      // callback wrapped with those walks, then put back.
      {
        vk::TextureCache& cache = *renderer.texture_cache();
        const std::function<void(uint32_t, uint32_t)> original = cache.BeforeMemoryRead();
        uint32_t walks = 0, found = 0;
        cache.SetBeforeMemoryRead([&](uint32_t begin, uint32_t end) {
          if (original) original(begin, end);
          uint32_t base = 0, format = 0;
          uint64_t age = 0;
          found += !cache.CachedOver(0xFFFFFFF0u, 0xFFFFFFFFu);  // no texture there: every entry walked
          cache.CompressedOver(0, 0xFFFFFFFFu, base, format, age);
          ++walks;
        });
        std::memset(g_memory + 0x170000, 0x40, 32 * 32 * 4);
        const Pixels fresh = scenario("new texture while the cache is walked", nullptr, [&] { textured(0x170000, 32); });
        cache.SetBeforeMemoryRead(original);
        std::printf("gfx_render_tests: new texture while the cache is walked: %u walks, %u of %u pixels\n", walks,
                    fresh.Count(Rgba(0x40, 0x40, 0x40, 0x40)), kSize * kSize);
        CHECK(walks >= 1 && found >= walks && fresh.Count(Rgba(0x40, 0x40, 0x40, 0x40)) == kSize * kSize);
      }
      // A patched texture (texture_patches.h): 32x32 grey texels, patched at twice the size with a 16x16 red region
      // in a corner. The quad shows the 64x64 host image texel for pixel: 32x32 red pixels, the rest the guest's
      // grey. A patch removed: the guest's texture again; a patch set again over changed memory: the new content.
      {
        const uint32_t base = 0x180000, grey = Rgba(0x40, 0x40, 0x40, 0x40), red = Rgba(255, 0, 0, 255);
        std::memset(g_memory + base, 0x40, 32 * 32 * 4);
        TexturePatch patch;
        patch.base = base, patch.width = 32, patch.height = 32, patch.scale = 2;
        patch.regions.push_back({0, 0, 16, 16, std::vector<uint32_t>(32 * 32, red)});
        TexturePatches::Global().Set(patch);
        const uint32_t uploads_before = renderer.texture_cache()->patched_uploads();
        const Pixels patched = scenario("patched texture", nullptr, [&] { textured(base, 32); });
        const Pixels again = scenario("patched texture again", nullptr, [&] { textured(base, 32); });
        const uint32_t uploads = renderer.texture_cache()->patched_uploads() - uploads_before;
        TexturePatches::Global().Remove(base);
        const Pixels unpatched = scenario("patch removed", nullptr, [&] { textured(base, 32); });
        std::memset(g_memory + base, 0x80, 32 * 32 * 4);
        renderer.texture_cache()->MemoryChanged(base, base + 32 * 32 * 4);
        TexturePatches::Global().Set(patch);
        // A page shown before keeps its image until the new one is composed (on a thread of its own): the draws
        // never wait. Drawn until it is there (a frame or two).
        const uint32_t uploads_before_new = renderer.texture_cache()->patched_uploads();
        Pixels repatched;
        uint32_t frames_late = 0;
        do {
          repatched = scenario("patched over new content", nullptr, [&] { textured(base, 32); });
        } while (renderer.texture_cache()->patched_uploads() == uploads_before_new && ++frames_late < 200);
        repatched = scenario("patched over new content", nullptr, [&] { textured(base, 32); });
        std::printf("gfx_render_tests: patched texture over new content: shown %u frames later\n", frames_late);
        CHECK(frames_late < 200);
        // A patch changed over the shown page, drawn once (its image composing), then removed: once the composition
        // is done, one more draw and nothing stays queued (the renderer goes back to its remembered views).
        // Another patch over the same memory (a glyph family change: no write to the page): shown too, a frame or two
        // later, though the memory is not hashed again.
        const uint32_t blue = Rgba(0, 0, 255, 255);
        patch.regions[0].pixels.assign(32 * 32, blue);
        TexturePatches::Global().Set(patch);
        Pixels changed;
        uint32_t frames_changed = 0;
        do {
          changed = scenario("patch changed over the same memory", nullptr, [&] { textured(base, 32); });
        } while (changed.Count(blue) != 32 * 32 && ++frames_changed < 200);
        std::printf("gfx_render_tests: patch changed over the same memory: %u blue, shown %u frames later\n",
                    changed.Count(blue), frames_changed);
        CHECK(changed.Count(blue) == 32 * 32);
        patch.regions[0].pixels.assign(32 * 32, Rgba(0, 255, 0, 255));
        TexturePatches::Global().Set(patch);
        scenario("patch changed, drawn once", nullptr, [&] { textured(base, 32); });
        TexturePatches::Global().Remove(base);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));  // the composition finishes meanwhile
        scenario("patch removed while composing", nullptr, [&] { textured(base, 32); });
        const Pixels after_job = scenario("patch removed while composing", nullptr, [&] { textured(base, 32); });
        std::printf("gfx_render_tests: patch removed while composing: %s queued after, %u light grey\n",
                    renderer.texture_cache()->changes_queued() ? "changes" : "nothing",
                    after_job.Count(Rgba(0x80, 0x80, 0x80, 0x80)));
        CHECK(!renderer.texture_cache()->changes_queued() && after_job.Count(Rgba(0x80, 0x80, 0x80, 0x80)) == kSize * kSize);
        TexturePatches::Global().Remove(base);
        std::printf("gfx_render_tests: patched texture: %u red, %u grey of %u; %u uploads for two draws; removed: %u grey; "
                    "over new content: %u red, %u light grey\n",
                    patched.Count(red), patched.Count(grey), kSize * kSize, uploads, unpatched.Count(grey), repatched.Count(red),
                    repatched.Count(Rgba(0x80, 0x80, 0x80, 0x80)));
        CHECK(patched.Count(red) == 32 * 32 && patched.Count(grey) == kSize * kSize - 32 * 32);
        CHECK(again.Count(red) == 32 * 32 && uploads == 1);
        CHECK(unpatched.Count(grey) == kSize * kSize);
        CHECK(repatched.Count(red) == 32 * 32 && repatched.Count(Rgba(0x80, 0x80, 0x80, 0x80)) == kSize * kSize - 32 * 32);
      }
      // A patched texture drawn smaller than its host image samples the patch's mips, also when the same texture was
      // drawn before the patch was set (the sampler chosen then had no mips: Mirror's Edge's button glyphs aliased).
      // 32x32 texels patched at 8x with a one-texel black and white checkerboard, drawn on 64x64 pixels (a quarter of
      // the host size): the mips give grey, the base level alone black and white.
      {
        const uint32_t base = 0x190000;
        std::memset(g_memory + base, 0x40, 32 * 32 * 4);
        scenario("minified texture before its patch", nullptr, [&] { textured(base, 32); });
        TexturePatch patch;
        patch.base = base, patch.width = 32, patch.height = 32, patch.scale = 8;
        std::vector<uint32_t> checker(256 * 256);
        for (uint32_t y = 0; y < 256; ++y)
          for (uint32_t x = 0; x < 256; ++x) checker[y * 256 + x] = (x + y) & 1 ? Rgba(255, 255, 255, 255) : Rgba(0, 0, 0, 255);
        patch.regions.push_back({0, 0, 32, 32, std::move(checker)});
        TexturePatches::Global().Set(patch);
        const uint32_t uploads_before = renderer.texture_cache()->patched_uploads();
        uint32_t frames = 0;
        do scenario("minified patched texture", nullptr, [&] { textured(base, 32); });
        while (renderer.texture_cache()->patched_uploads() == uploads_before && ++frames < 200);
        const Pixels minified = scenario("minified patched texture", nullptr, [&] { textured(base, 32); });
        TexturePatches::Global().Remove(base);
        uint32_t grey = 0;
        for (uint32_t i = 0; i < kSize * kSize; ++i) {
          const uint32_t r = minified.data[i] & 0xFF;
          grey += r >= 0x60 && r <= 0xA0;
        }
        std::printf("gfx_render_tests: patched texture minified 4x: %u of %u pixels grey (its mips)\n", grey, kSize * kSize);
        CHECK(grey == kSize * kSize);
      }
      // A page whose patch changes scale (glyph_pages.h, GlyphPage::scale): each scale shown at its own size. The 16x16
      // region covers 32x32 pixels: one colour at 1x, 4x and 8x, at 2x a one-host-texel checkerboard, which only an
      // image of twice the guest's size shows pixel for pixel.
      {
        const uint32_t base = 0x1A0000, grey = Rgba(0x40, 0x40, 0x40, 0x40);
        std::memset(g_memory + base, 0x40, 32 * 32 * 4);
        const uint32_t white = Rgba(255, 255, 255, 255), dark = Rgba(0, 0, 0, 255);
        uint32_t step = 0;
        for (const uint32_t scale : {4u, 1u, 2u, 8u, 1u, 2u}) {
          const uint32_t colour = Rgba(uint8_t(40 * ++step), 0, 255, 255), side = 16 * scale;
          TexturePatch patch;
          patch.base = base, patch.width = 32, patch.height = 32, patch.scale = scale;
          std::vector<uint32_t> pixels(size_t(side) * side, colour);
          if (scale == 2)
            for (uint32_t i = 0; i < side * side; ++i) pixels[i] = ((i % side) + (i / side)) & 1 ? white : dark;
          patch.regions.push_back({0, 0, 16, 16, std::move(pixels)});
          TexturePatches::Global().Set(patch);
          const uint32_t uploads_before = renderer.texture_cache()->patched_uploads();
          uint32_t frames = 0;
          do scenario("page at another scale", nullptr, [&] { textured(base, 32); });
          while (renderer.texture_cache()->patched_uploads() == uploads_before && ++frames < 200);
          const Pixels shown = scenario("page at another scale", nullptr, [&] { textured(base, 32); });
          const uint32_t region = scale == 2 ? std::min(shown.Count(white), shown.Count(dark)) * 2 : shown.Count(colour);
          std::printf("gfx_render_tests: a page at %ux after another scale: %u region pixels, %u grey, %u frames later\n", scale,
                      region, shown.Count(grey), frames);
          CHECK(region == 32 * 32 && shown.Count(grey) == kSize * kSize - 32 * 32);
        }
        TexturePatches::Global().Remove(base);
      }
      // A page wider than the device's images once enlarged (8192 texels at 8x): the title's own texture.
      {
        const uint32_t base = 0x500000;
        std::memset(g_memory + base, 0x40, 8192 * 32 * 4);
        TexturePatch patch;
        patch.base = base, patch.width = 8192, patch.height = 32, patch.scale = 8;
        patch.regions.push_back({0, 0, 8192, 1, std::vector<uint32_t>(size_t(8192) * 8 * 8, Rgba(255, 0, 0, 255))});
        TexturePatches::Global().Set(patch);
        const uint32_t uploads_before = renderer.texture_cache()->patched_uploads();
        const Pixels wide = scenario("page too wide to enlarge", nullptr, [&] {
          s.Shader(0, t::BuildTexturedVertexShader());
          s.Shader(1, t::BuildTexturedPixelShader(1));
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
          s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | (8192u / 32) << 22 | 1u << 31,
                 6u | 2u << 6 | base, 8191u | 31u << 13, 0x688u << 1, 0, 1u << 9});
          s.DrawAuto(kTriangleStrip, 4);
        });
        TexturePatches::Global().Remove(base);
        std::printf("gfx_render_tests: a page too wide to enlarge: %u of %u the guest's grey, device limit %u\n",
                    wide.Count(Rgba(0x40, 0x40, 0x40, 0x40)), kSize * kSize, device.properties().limits.maxImageDimension2D);
        CHECK(wide.Count(Rgba(0x40, 0x40, 0x40, 0x40)) == kSize * kSize);
        CHECK(renderer.texture_cache()->patched_uploads() == uploads_before);
      }
      // A texture taller than the resolve, within its last 32-row tile (64 rows over 40 resolved, at an address of its
      // own): copied, the rows below the resolve zeros.
      const uint32_t short_rect = kVertices + 0xB00, short_base = 0x140000;
      const float sv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), 40}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(short_rect + 8 * i, Bits(sv[i][0]));
        SetBig(short_rect + 8 * i + 4, Bits(sv[i][1]));
      }
      const uint32_t copies_short = renderer.stats().texture_gpu_copies;
      const Pixels tall = scenario("texture taller than its resolve", nullptr, [&] {
        textured(0x60000, 32);
        resolve_to(short_base, 2u | 6u << 7, short_rect, 64);
        textured(short_base, 64);
      });
      uint32_t tall_wrong = 0;
      for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) tall_wrong += tall.At(x, y) != (y < 40 ? quadrant[quadrant_of(x, y, 32)] : 0u);
      }
      std::printf("gfx_render_tests: texture of 64 rows over a 40-row resolve: %u of %u pixels wrong, %u copies\n", tall_wrong,
                  kSize * kSize, renderer.stats().texture_gpu_copies - copies_short);
      CHECK(tall_wrong == 0 && renderer.stats().texture_gpu_copies - copies_short == 1);
    }
    // Swap: what VdSwap writes, the front buffer's fetch constant 0 then XE_SWAP; the presented frame is the
    // resolved image.
    s.Put({Type0(0x4800, 6), 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31, 6u | 2u << 6 | resolved, 63u | 63u << 13,
           0x688u << 1, 0, 1u << 9});
    s.Put({Type3(pm4::XE_SWAP, 4), 0x53574150, resolved, kSize, kSize});
    s.Run();
    const vk::VulkanRenderer::Frame& frame = renderer.frame();
    std::vector<uint32_t> frame_pixels;
    CHECK(renderer.ReadFrame(frame_pixels));
    uint32_t frame_wrong = frame_pixels.size() == kSize * kSize ? 0 : kSize * kSize;
    for (uint32_t y = 0; y < kSize && !frame_wrong; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) frame_wrong += frame_pixels[y * kSize + x] != quadrant[quadrant_of(x, y, 32)];
    }
    std::printf("gfx_render_tests: swap: frame held %s\n", frame.on_gpu ? "on the GPU (the resolve's source)" : "on the CPU");
    std::printf("gfx_render_tests: swap: frame %llu, %ux%u, %u pixels wrong\n", (unsigned long long)frame.number, frame.width,
                frame.height, frame_wrong);
    CHECK(frame.number == 1 && frame.width == kSize && frame.height == kSize && frame_wrong == 0);
    // The window path: the GPU frame through the gamma ramp (an inverting ramp here) by the compute pass, blitted
    // into an image the size of the frame, read back: the same pixels as ReadFrame gives through the ramp on the CPU.
    {
      uint32_t table[256];
      for (uint32_t i = 0; i < 256; ++i) {
        const uint32_t v = 0x3FF - i * 0x3FF / 0xFF;
        table[i] = v | v << 10 | v << 20;
      }
      renderer.GammaRamp(table, nullptr);
      std::vector<uint32_t> through_cpu;
      CHECK(renderer.ReadFrame(through_cpu) && through_cpu.size() == kSize * kSize);
      vk::Image target;
      vk::Buffer readback;
      CHECK(vk::CreateImage2D(device, kSize, kSize, VK_FORMAT_R8G8B8A8_UNORM,
                              VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, target));
      CHECK(vk::CreateBuffer(device, kSize * kSize * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, readback));
      const auto& f = device.fn();
      auto barrier = [&](VkCommandBuffer cb, VkImageLayout from, VkImageLayout to) {
        VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = target.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = &b;
        f.vkCmdPipelineBarrier2(cb, &dep);
      };
      CHECK(device.Submit([&](VkCommandBuffer cb) {
        barrier(cb, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        renderer.RecordFrameBlit(cb, target.image, {0, 0, 0}, {int32_t(kSize), int32_t(kSize), 1});
        barrier(cb, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {kSize, kSize, 1};
        f.vkCmdCopyImageToBuffer(cb, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
      }));
      uint32_t differ = through_cpu.size() == kSize * kSize ? 0 : kSize * kSize;
      const uint32_t* through_gpu = static_cast<const uint32_t*>(readback.mapped);
      for (size_t i = 0; i < through_cpu.size() && !differ; ++i) {
        differ += (through_gpu[i] & 0xFFFFFF) != (through_cpu[i] & 0xFFFFFF);
      }
      std::printf("gfx_render_tests: window path through the gamma ramp: %u of %u pixels differ from ReadFrame (first %08X)\n", differ,
                  kSize * kSize, through_gpu[0]);
      CHECK(differ == 0 && (through_gpu[0] & 0xFFFFFF) != (quadrant[0] & 0xFFFFFF));
      vk::DestroyImage(device, target);
      vk::DestroyBuffer(device, readback);
      for (uint32_t i = 0; i < 256; ++i) {
        const uint32_t v = i * 0x3FF / 0xFF;
        table[i] = v | v << 10 | v << 20;
      }
      renderer.GammaRamp(table, nullptr);
    }
    // The window path (RecordFrameBlit) into an out x out RGBA8 target, read back.
    const auto present_window = [&](uint32_t out, std::vector<uint32_t>& pixels) {
      const auto& f = device.fn();
      vk::Image target;
      vk::Buffer readback;
      bool ok = vk::CreateImage2D(device, out, out, VK_FORMAT_R8G8B8A8_UNORM,
                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                                  target) &&
                vk::CreateBuffer(device, out * out * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, readback);
      auto barrier = [&](VkCommandBuffer cb, VkImageLayout from, VkImageLayout to) {
        VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = target.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.imageMemoryBarrierCount = 1;
        dep.pImageMemoryBarriers = &b;
        f.vkCmdPipelineBarrier2(cb, &dep);
      };
      ok = ok && device.Submit([&](VkCommandBuffer cb) {
        barrier(cb, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        renderer.RecordFrameBlit(cb, target.image, {0, 0, 0}, {int32_t(out), int32_t(out), 1});
        barrier(cb, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {out, out, 1};
        f.vkCmdCopyImageToBuffer(cb, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
      });
      if (ok) pixels.assign(static_cast<const uint32_t*>(readback.mapped), static_cast<const uint32_t*>(readback.mapped) + out * out);
      vk::DestroyImage(device, target);
      vk::DestroyBuffer(device, readback);
      return ok;
    };
    // The largest channel difference between `got` (the window path into out x out under FSR 1) and the C++ model of
    // FSR 1 (fsr1_reference.h) run on the frame as ReadFrame gives it; -1 when either is missing.
    const auto fsr_against_model = [&](uint32_t out, float sharpness, const std::vector<uint32_t>& got) {
      std::vector<uint32_t> frame, easu, expected;
      if (!renderer.ReadFrame(frame) || frame.size() != size_t(kSize) * kSize || got.size() != size_t(out) * out) return -1;
      const vk::Fsr1Constants c = vk::Fsr1Setup(kSize, kSize, kSize, kSize, out, out, sharpness);
      fsr1_reference::Upscale(frame.data(), kSize, kSize, out, out, c.easu, c.rcas[0], easu, expected);
      int worst = 0;
      for (size_t i = 0; i < got.size(); ++i) {
        for (uint32_t shift = 0; shift < 24; shift += 8) {
          worst = std::max(worst, std::abs(int((got[i] >> shift) & 0xFF) - int((expected[i] >> shift) & 0xFF)));
        }
      }
      return worst;
    };
    // Of 255 a channel, the model against both passes chained (as gfx_fsr_tests).
    constexpr int kFsrTolerance = 7;
    // The window path with FSR 1 (EASU then RCAS, sharpest) into a window 2x and 1.5x the frame: within kFsrTolerance
    // of the model; inside each quadrant, away from its edges by the kernels' reach, every pixel is the quadrant's
    // colour (within 2 of 255 a channel: EASU's approximate reciprocals); at the edges FSR's pixels are nearer a pure
    // colour than the linear blit's (sharper). A window the frame's size is not upscaled.
    {
      const auto near = [](uint32_t a, uint32_t b) {
        for (uint32_t shift = 0; shift < 24; shift += 8) {
          if (std::abs(int((a >> shift) & 0xFF) - int((b >> shift) & 0xFF)) > 2) return false;
        }
        return true;
      };
      for (const uint32_t out : {kSize * 2, kSize * 3 / 2}) {
        std::vector<uint32_t> linear, fsr;
        renderer.SetUpscale(vk::VulkanRenderer::Upscale::kLinear);
        CHECK(present_window(out, linear));
        renderer.SetUpscale(vk::VulkanRenderer::Upscale::kFsr1, 0.0f);
        CHECK(present_window(out, fsr));
        const int model_diff = fsr_against_model(out, 0.0f, fsr);
        std::printf("gfx_render_tests: FSR 1 window path, GPU frame %ux%u -> %ux%u: at most %d of 255 from the model\n", kSize,
                    kSize, out, out, model_diff);
        CHECK(model_diff >= 0 && model_diff <= kFsrTolerance);
        const auto off_pure = [&](uint32_t pixel) {
          int best = 1 << 30;
          for (uint32_t c : quadrant) {
            int sum = 0;
            for (uint32_t shift = 0; shift < 24; shift += 8) sum += std::abs(int((pixel >> shift) & 0xFF) - int((c >> shift) & 0xFF));
            best = std::min(best, sum);
          }
          return uint64_t(best);
        };
        uint32_t inside = 0, inside_wrong = 0;
        uint64_t blur_linear = 0, blur_fsr = 0;
        for (uint32_t y = 0; y < out && fsr.size() == size_t(out) * out && linear.size() == fsr.size(); ++y) {
          for (uint32_t x = 0; x < out; ++x) {
            const float sx = (x + 0.5f) * kSize / out - 0.5f, sy = (y + 0.5f) * kSize / out - 0.5f;
            const uint32_t q = quadrant_of(uint32_t(sx + 0.5f), uint32_t(sy + 0.5f), kSize / 2);
            bool flat = true;
            for (int dy = -3; dy <= 3 && flat; ++dy) {
              for (int dx = -3; dx <= 3; ++dx) {
                const int nx = std::clamp(int(sx) + dx, 0, int(kSize) - 1), ny = std::clamp(int(sy) + dy, 0, int(kSize) - 1);
                if (quadrant_of(uint32_t(nx), uint32_t(ny), kSize / 2) != q) flat = false;
              }
            }
            const uint32_t i = y * out + x;
            if (flat) {
              ++inside;
              inside_wrong += !near(fsr[i], quadrant[q]);
              continue;
            }
            blur_linear += off_pure(linear[i]);
            blur_fsr += off_pure(fsr[i]);
          }
        }
        std::printf("gfx_render_tests: FSR 1 window path %ux%u -> %ux%u: %u of %u pixels inside the quadrants wrong; at the "
                    "edges %llu of channel distance to the nearest pure colour (linear blit %llu)\n",
                    kSize, kSize, out, out, inside_wrong, inside, (unsigned long long)blur_fsr, (unsigned long long)blur_linear);
        CHECK(fsr.size() == size_t(out) * out && inside > 0 && inside_wrong == 0 && blur_fsr < blur_linear);
      }
      std::vector<uint32_t> same_size;
      CHECK(present_window(kSize, same_size) && same_size.size() == size_t(kSize) * kSize &&
            (same_size[0] & 0xFFFFFF) == (quadrant[0] & 0xFFFFFF));
      renderer.SetUpscale(vk::VulkanRenderer::Upscale::kLinear);
    }
    // The same front buffer swizzled blue-green-red: no longer the resolve as it is, so read from guest memory on the
    // CPU, with red and blue exchanged.
    s.Put({Type0(0x4800, 6), 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31, 6u | 2u << 6 | resolved, 63u | 63u << 13,
           (2u | 1u << 3 | 0u << 6 | 3u << 9) << 1, 0, 1u << 9});
    s.Put({Type3(pm4::XE_SWAP, 4), 0x53574150, resolved, kSize, kSize});
    s.Run();
    CHECK(renderer.ReadFrame(frame_pixels) && !renderer.frame().on_gpu && renderer.frame().number == 2);
    uint32_t swizzled_wrong = frame_pixels.size() == kSize * kSize ? 0 : kSize * kSize;
    for (uint32_t y = 0; y < kSize && !swizzled_wrong; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        const uint32_t q = quadrant[quadrant_of(x, y, 32)];
        swizzled_wrong += frame_pixels[y * kSize + x] != ((q & 0xFF00FF00u) | (q >> 16 & 0xFF) | (q & 0xFF) << 16);
      }
    }
    std::printf("gfx_render_tests: swap: swizzled front buffer read on the CPU, %u pixels wrong\n", swizzled_wrong);
    CHECK(swizzled_wrong == 0);
    // The CPU frame through the window path: copied 1:1 into a window its size, and through FSR 1 (default
    // sharpness) into one 2x its size within kFsrTolerance of the model.
    {
      std::vector<uint32_t> same_size, fsr;
      renderer.SetUpscale(vk::VulkanRenderer::Upscale::kLinear);
      CHECK(present_window(kSize, same_size));
      uint32_t copy_wrong = same_size.size() == frame_pixels.size() ? 0 : kSize * kSize;
      for (size_t i = 0; i < same_size.size() && !copy_wrong; ++i) copy_wrong += (same_size[i] & 0xFFFFFF) != (frame_pixels[i] & 0xFFFFFF);
      renderer.SetUpscale(vk::VulkanRenderer::Upscale::kFsr1);
      CHECK(present_window(kSize * 2, fsr));
      const int model_diff = fsr_against_model(kSize * 2, renderer.fsr_sharpness(), fsr);
      std::printf("gfx_render_tests: CPU frame through the window path: %u pixels wrong 1:1; FSR 1 %ux%u -> %ux%u at most %d of 255 "
                  "from the model\n", copy_wrong, kSize, kSize, kSize * 2, kSize * 2, model_diff);
      CHECK(copy_wrong == 0 && model_diff >= 0 && model_diff <= kFsrTolerance);
      renderer.SetUpscale(vk::VulkanRenderer::Upscale::kLinear);
    }
    s.Shader(0, t::BuildFetchPositionShader());
  }

  const vk::RendererStats& stats = renderer.stats();
  std::printf("gfx_render_tests: %s (depth %s), %u draws, %u skipped, %u failed%s%s, %u shaders, %u pipelines, %u render targets, %u texture uploads, %u resolves\n",
              device.properties().deviceName, renderer.depth_format() == VK_FORMAT_D24_UNORM_S8_UINT ? "D24S8" : "D32S8",
              stats.draws, stats.skipped, stats.failed, stats.failed ? ": " : "", renderer.last_error().c_str(),
              stats.translations, stats.pipelines, stats.render_targets, stats.texture_uploads, stats.resolves);
  // Render targets: colour 0, depth, colour 1, the 16_16_16_16_FLOAT target, the float24 depth surface and the nine
  // render target formats, of which the two AS_ ones share their base format's surface (12, not 14), as k_8_8_8_8
  // shares k_8_8_8_8_GAMMA's; the three fresh targets read back as zeros (15); the 256-wide half-float one (16);
  // and the 256-wide k_8_8_8_8 one of the screen bands (17); the depth-under-colour checks' three depth and three
  // colour surfaces and the unclipped rectangle's two colour surfaces (25); the depth pre-pass check's shorter
  // colour target (26); the depth-below-the-scissor check's depth surface and the colour surface read over it (28);
  // the colour-clear-over-depth checks' three colour targets, three depth surfaces and three colour surfaces read over
  // them (37); the 384-wide k_8_8_8_8 target of the resolve on the CPU over a GPU resolve (38); 42 with the checks
  // added since; the depth surface past the end of EDRAM (43); k_2_10_10_10, k_2_10_10_10_FLOAT and k_8_8_8_8 over the
  // same EDRAM (46); the colour clear above 1.0 over a D24FS8 surface: its colour target, depth surface and colour
  // surface read over it (49); the 48 colour clears over D24FS8 at 24 bases, the same three each (193).
  // Texture uploads: 14 (the minified patched texture adds its guest image and its patched one), and the linear
  // texture over the resolve still in flight (15), the texture around a resolve kept on the GPU (16), and the texture
  // over the logged memory exports (17), the two textures over a GPU source they cannot use (19), the page patched at six scales in turn and the page too wide to enlarge (26); the k_1_5_5_5 texture over a GPU k_1_5_5_5 resolve is copied from its image (uploaded only without R16_UINT storage images).
  // Resolves: 90, and the superseded write-back check's three (93); 149 with the checks added since; the three colour
  // clears over depth of another pitch (152); the 72 to k_8 and k_2_10_10_10 (224); the four k_2_10_10_10 to k_8_8_8_8 (228); the two of a resolve on the CPU over a GPU resolve (230); the 96 to k_1_5_5_5 and k_16_16_16_16 (326); the resolve clearing float24 depth above 1.0 and the colour clear above 1.0 over D24FS8 (402); the three clears of edge values over other surfaces (405); the 12 to k_8 on the GPU and on the CPU (417); the 96 to k_1_5_5_5 on the GPU and on the CPU and the one under a k_1_5_5_5 texture (514); the 360 of half floats to k_8_8_8_8 and k_2_10_10_10 on the GPU and on the CPU (874).
  // Then the clears of those 48 (922).
  CHECK(stats.failed == 0 && stats.skipped == 0 && stats.render_targets == 193 && stats.texture_uploads == 26 + (renderer.Converts1555OnGpu() ? 0u : 1u) && stats.resolves == 922);
  // (The resolved texture is read from the resolve on the GPU, not uploaded; the one read while the cache is walked
  // is, and the patched texture's five (patched, removed, patched over new content, another patch over it, removed over it): 12 uploads. 90 resolves: the five of the scenarios before (one with an exponent bias on the GPU), the six
  // k_16_16_16_16 ones on the GPU, the 70 with one, the two screen bands, the chain's six and the 40-row one.)
  // Depth resolve: a quad at depth 0.5 written into the D24S8 surface, its depth resolved to guest memory as k_24_8
  // (depth << 8 | stencil, 8-in-32, tiled), then sampled back as a k_24_8 texture into a 16_16_16_16_FLOAT target.
  // The float24 conversions round-trip first.
  {
    uint32_t round_trip_wrong = 0;
    for (float v : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.0f / 3.0f, 0.001f}) {
      round_trip_wrong += std::fabs(vk::Float20e4ToFloat(vk::FloatTo20e4(v)) - v) > v * 1e-6f;
    }
    CHECK(vk::FloatTo20e4(1.0f) == 0xF00000 && vk::FloatTo20e4(0.5f) == 0xE00000 && round_trip_wrong == 0);
    // 7e3 (k_2_10_10_10_FLOAT clears): every one of the 1024 values against the reference's bit construction
    // (exponent + 124 into a float's exponent, the mantissa's 7 bits at 16; the denormals normalized), and fixed values.
    uint32_t f7e3_wrong = 0;
    for (uint32_t f10 = 0; f10 < 1024; ++f10) {
      uint32_t mantissa = f10 & 0x7F, exponent = f10 >> 7;
      float expected = 0.0f;
      if (f10) {
        if (!exponent) {
          const uint32_t lz = uint32_t(std::countl_zero(mantissa)) - 24;
          exponent = uint32_t(1 - int32_t(lz));
          mantissa = (mantissa << lz) & 0x7F;
        }
        expected = std::bit_cast<float>(uint32_t(((exponent + 124) << 23) | (mantissa << 16)));
      }
      f7e3_wrong += vk::Float7e3ToFloat(f10) != expected;
    }
    CHECK(f7e3_wrong == 0 && vk::Float7e3ToFloat(0x180) == 1.0f && vk::Float7e3ToFloat(0x3FF) == 31.875f &&
          vk::Float7e3ToFloat(0x040) == 0.125f);
    // A resolve clearing a k_2_10_10_10_FLOAT target (Mirror's Edge's HDR scene): RB_COLOR_CLEAR's three 7e3 fields
    // and 2-bit alpha land in the target's 16-bit floats (1.0, 0.125, 31.875, 2/3 here).
    {
      const vk::SurfaceKey hdr{1536, kSize, 3, 0};
      scenario("7e3 resolve clear", nullptr, [&] {
        s.Reg(0x2001, 1536u | 3u << 16);  // RB_COLOR_INFO: base 1536, k_2_10_10_10_FLOAT
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0x800) | 3, 2u | 6u << 2});  // vf0: the copy rectangle written above
        // Control (colour 0, clear colour), base, pitch, info (k_16_16_16_16_FLOAT, 8-in-64).
        s.Put({Type0(0x2318, 4), 0u | 1u << 8, 0xA0000u, 64u | 64u << 16, 3u | 32u << 7});
        s.Reg(0x231E, 0x180u | 0x040u << 10 | 0x3FFu << 20 | 2u << 30);  // RB_COLOR_CLEAR
        s.Reg(0x2208, 6);  // EDRAM copy mode
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      });
      std::vector<uint8_t> bytes;
      CHECK(renderer.ReadBack(hdr, kSize, kSize, bytes));
      // IEEE half to float (no infinities or NaNs here).
      const auto half = [](uint16_t h) {
        const uint32_t exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
        const float value = exponent ? std::ldexp(1.0f + mantissa / 1024.0f, int(exponent) - 15)
                                     : std::ldexp(mantissa / 1024.0f, -14);
        return (h & 0x8000) ? -value : value;
      };
      uint32_t wrong = bytes.size() == size_t(kSize) * kSize * 8 ? 0 : 1;
      for (size_t i = 0; !wrong && i < size_t(kSize) * kSize; ++i) {
        uint16_t h[4];
        std::memcpy(h, bytes.data() + 8 * i, 8);
        const float expected[4] = {1.0f, 0.125f, 31.875f, 2.0f / 3.0f};
        for (uint32_t c = 0; c < 4; ++c) wrong += std::fabs(half(h[c]) - expected[c]) > 1e-3f;
      }
      std::printf("gfx_render_tests: 7e3 resolve clear: %u wrong texels\n", wrong);
      CHECK(wrong == 0);
    }
    // A resolve clearing a k_16_16_16_16 target: RB_COLOR_CLEAR (components 0 and 1) and RB_COLOR_CLEAR_LO (2 and 3)
    // land in the target as the same signed 16-bit words (positive, negative, zero and the largest).
    {
      const vk::SurfaceKey fixed{1536, kSize, 5, 0};
      const uint16_t words[4] = {0x1234, 0xC000, 0x0000, 0x7FFF};
      scenario("16_16_16_16 resolve clear", nullptr, [&] {
        s.Reg(0x2001, 1536u | 5u << 16);  // RB_COLOR_INFO: base 1536, k_16_16_16_16
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0x800) | 3, 2u | 6u << 2});  // vf0: the copy rectangle written above
        // Control (colour 0, clear colour), base, pitch, info (k_16_16_16_16, 8-in-16).
        s.Put({Type0(0x2318, 4), 0u | 1u << 8, 0xA0000u, 64u | 64u << 16, 1u | 26u << 7});
        s.Put({Type0(0x231E, 2), uint32_t(words[0]) | uint32_t(words[1]) << 16, uint32_t(words[2]) | uint32_t(words[3]) << 16});
        s.Reg(0x2208, 6);  // EDRAM copy mode
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      });
      std::vector<uint8_t> bytes;
      CHECK(renderer.ReadBack(fixed, kSize, kSize, bytes));
      uint32_t wrong = bytes.size() == size_t(kSize) * kSize * 8 ? 0 : 1;
      for (size_t i = 0; !wrong && i < size_t(kSize) * kSize; ++i) {
        uint16_t h[4];
        std::memcpy(h, bytes.data() + 8 * i, 8);
        for (uint32_t c = 0; c < 4; ++c) wrong += h[c] != words[c];
      }
      std::printf("gfx_render_tests: 16_16_16_16 resolve clear: %u wrong texels (%s)\n", wrong, renderer.last_error().c_str());
      CHECK(wrong == 0);
    }
    // A colour resolve to a format a resolve cannot write (k_1_REVERSE, format 0; k_DXT1, 18): nothing written into
    // guest memory, as the reference does (an empty destination extent); the clear it asks for is still made, and
    // the target keeps what it held without one. Split/Second's race resolves its k_16_16_16_16 scene to format 0.
    {
      const vk::SurfaceKey fixed{1536, kSize, 5, 0};
      const uint16_t words[4] = {0x0100, 0xFF00, 0x2000, 0x0001};
      const uint32_t dest = 0xA0000, bytes = kSize * kSize * 8;
      std::memset(g_memory + dest, 0xCD, bytes);
      const uint32_t failed_before = renderer.stats().failed, not_written_before = renderer.stats().resolves_not_written;
      uint32_t wrong = 0;
      for (const uint32_t dest_format : {0u, 18u}) {
        for (const bool clear : {false, true}) {
          std::vector<uint8_t> before;
          CHECK(renderer.ReadBack(fixed, kSize, kSize, before));
          scenario("resolve to a format it cannot write", nullptr, [&] {
            s.Reg(0x2001, 1536u | 5u << 16);  // RB_COLOR_INFO: base 1536, k_16_16_16_16
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0x800) | 3, 2u | 6u << 2});
            // Control (colour 0, raw copy, the clear or not), base, pitch, info (the format, no endian).
            s.Put({Type0(0x2318, 4), clear ? 1u << 8 : 0u, dest, 64u | 64u << 16, dest_format << 7});
            s.Put({Type0(0x231E, 2), uint32_t(words[0]) | uint32_t(words[1]) << 16, uint32_t(words[2]) | uint32_t(words[3]) << 16});
            s.Reg(0x2208, 6);
            s.DrawAuto(8, 3);
            s.Reg(0x2208, 4);
          });
          renderer.Flush();
          renderer.WaitIdle();
          for (uint32_t i = 0; i < bytes; ++i) wrong += g_memory[dest + i] != 0xCD;
          std::vector<uint8_t> after;
          CHECK(renderer.ReadBack(fixed, kSize, kSize, after));
          if (after.size() != size_t(bytes) || before.size() != size_t(bytes)) {
            ++wrong;
            continue;
          }
          for (size_t i = 0; i < size_t(kSize) * kSize; ++i) {
            uint16_t h[4];
            std::memcpy(h, after.data() + 8 * i, 8);
            for (uint32_t c = 0; c < 4; ++c) {
              uint16_t old;
              std::memcpy(&old, before.data() + 8 * i + 2 * c, 2);
              wrong += h[c] != (clear ? words[c] : old);
            }
          }
        }
      }
      const uint32_t refused = renderer.stats().failed - failed_before;
      const uint32_t not_written = renderer.stats().resolves_not_written - not_written_before;
      std::printf("gfx_render_tests: resolves to a format they cannot write: %u wrong, %u refused, %u not written (of 4)\n",
                  wrong, refused, not_written);
      CHECK(wrong == 0 && refused == 0 && not_written == 4);
    }
    // A resolve whose rectangle has nothing inside the scissor (Forza Motorsport 2's second HDR tile, rows 512-720
    // under a scissor ending at row 512): nothing copied and nothing cleared, as the reference does, and not refused.
    {
      const vk::SurfaceKey fixed{1536, kSize, 5, 0};
      const uint16_t words[4] = {0x0100, 0xFF00, 0x2000, 0x0001};
      const uint32_t dest = 0xA0000, bytes = kSize * kSize * 8;
      std::memset(g_memory + dest, 0xCD, bytes);
      const uint32_t failed_before = renderer.stats().failed, empty_before = renderer.stats().resolves_empty;
      uint32_t wrong = 0;
      for (const bool clear : {false, true}) {
        std::vector<uint8_t> before;
        CHECK(renderer.ReadBack(fixed, kSize, kSize, before));
        scenario("resolve with nothing inside the scissor", nullptr, [&] {
          s.Reg(0x2001, 1536u | 5u << 16);  // RB_COLOR_INFO: base 1536, k_16_16_16_16
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (kVertices + 0x800) | 3, 2u | 6u << 2});
          s.Put({Type0(kPaScWindowScissorTl, 2), kSize << 16, kSize << 16 | kSize});
          s.Put({Type0(0x2318, 4), clear ? 1u << 8 : 0u, dest, 64u | 64u << 16, 26u << 7});
          s.Put({Type0(0x231E, 2), uint32_t(words[0]) | uint32_t(words[1]) << 16, uint32_t(words[2]) | uint32_t(words[3]) << 16});
          s.Reg(0x2208, 6);
          s.DrawAuto(8, 3);
          s.Reg(0x2208, 4);
        });
        renderer.Flush();
        renderer.WaitIdle();
        for (uint32_t i = 0; i < bytes; ++i) wrong += g_memory[dest + i] != 0xCD;
        std::vector<uint8_t> after;
        CHECK(renderer.ReadBack(fixed, kSize, kSize, after));
        wrong += after != before;
      }
      const uint32_t refused = renderer.stats().failed - failed_before;
      const uint32_t empty = renderer.stats().resolves_empty - empty_before;
      std::printf("gfx_render_tests: resolves with nothing inside the scissor: %u wrong, %u refused, %u empty (of 2)\n",
                  wrong, refused, empty);
      CHECK(wrong == 0 && refused == 0 && empty == 2);
    }
    const uint32_t rect = kVertices + 0x800, quad = kVertices + 0x400, resolved = 0x90000;
    std::memset(g_memory + resolved, 0xCD, 64 * 64 * 4);
    scenario("depth resolve", nullptr, [&] {
      s.Shader(0, t::BuildFetchPositionShader());
      s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
      s.Vertices(0);
      s.Color(255, 255, 255, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      s.Put({Type0(0x2318, 4), 4u, resolved, 64u | 64u << 16, 2u | 22u << 7});  // depth, k_24_8, 8-in-32
      s.Reg(0x2208, 6);
      s.DrawAuto(8, 3);
      s.Reg(0x2208, 4);
    });
    uint32_t wrong_words = 0, sample = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        uint32_t big;
        std::memcpy(&big, g_memory + resolved + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
        const uint32_t word = std::byteswap(big);
        if (x == 10 && y == 10) sample = word;
        wrong_words += (word & 0xFF) != 0 || std::abs(int32_t(word >> 8) - 0x800000) > 2;
      }
    }
    std::printf("gfx_render_tests: depth resolve: %u of %u words wrong (%08X)\n", wrong_words, kSize * kSize, sample);
    CHECK(wrong_words == 0);
    // A depth resolve on the GPU keeps the stencil: the guest's depth word is depth << 8 | stencil, both in the words a
    // k_8_8_8_8 texture over it reads (made on the GPU) and in what the write-back leaves in memory. Far Cry 3 resolves
    // its depth and stencil as k_8_8_8_8, draws the words back over the depth's EDRAM, then lights only where the
    // stencil matches: with the stencil 0, nothing in its night camp was lit. A quad at 0.5 writes stencil 5A.
    {
      const uint32_t stencil_dest = 0x98000;
      std::memset(g_memory + stencil_dest, 0xCD, 64 * 64 * 4);
      scenario("depth resolve with stencil", nullptr, [&] {
        s.Shader(0, t::BuildFetchPositionShader());
        s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
        s.Reg(kRbStencilRefMask, 0xFFu << 16 | 0xFFu << 8 | 0x5A);
        // stencil on, ALWAYS, REPLACE on pass; z_enable, z_write, ALWAYS
        s.Reg(kRbDepthControl, 1u | 1u << 1 | 1u << 2 | 7u << 4 | 7u << 8 | 2u << 14);
        s.Vertices(0);
        s.Color(255, 255, 255, 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(kRbDepthControl, 0);
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
        s.Put({Type0(0x2318, 4), 4u, stencil_dest, 64u | 64u << 16, 2u | 6u << 7});  // depth, k_8_8_8_8, 8-in-32
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      });
      // The words as a k_8_8_8_8 texture (red the low byte: the stencil) into a k_16_16_16_16_FLOAT target.
      const vk::SurfaceKey words_target{1536, kSize, 7, 0};
      const float no_colour[4] = {0, 0, 0, 0};
      CHECK(renderer.ClearColor(words_target, no_colour));
      scenario("depth words with stencil as a k_8_8_8_8 texture", nullptr, [&] {
        s.Shader(0, t::BuildTexturedVertexShader());
        s.Shader(1, t::BuildTexturedPixelShader(1));
        s.Reg(0x2001, 7u << 16 | 1536);
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
               6u | 2u << 6 | stencil_dest, 63u | 63u << 13, 0x688u << 1, 0, 1u << 9});  // k_8_8_8_8, 8-in-32
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2001, 0);
      });
      std::vector<uint8_t> texels;
      CHECK(renderer.ReadBack(words_target, kSize, kSize, texels));
      uint32_t texture_wrong = texels.size() == kSize * kSize * 8 ? 0 : kSize * kSize;
      for (size_t i = 0; i + 8 <= texels.size(); i += 8) {
        uint16_t h;
        std::memcpy(&h, texels.data() + i, 2);
        const uint32_t e = (h >> 10) & 31, m = h & 1023;
        const float red = e ? std::ldexp(1.0f + m / 1024.0f, int(e) - 15) : std::ldexp(m / 1024.0f, -14);
        texture_wrong += std::fabs(red - 0x5A / 255.0f) > 0.002f;
      }
      // Then written back into memory.
      renderer.texture_cache()->BeforeMemoryRead()(stencil_dest, stencil_dest + 64 * 64 * 4);
      renderer.WaitIdle();
      uint32_t memory_wrong = 0, memory_sample = 0;
      for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
          uint32_t big;
          std::memcpy(&big, g_memory + stencil_dest + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
          const uint32_t word = std::byteswap(big);
          if (x == 10 && y == 10) memory_sample = word;
          memory_wrong += (word & 0xFF) != 0x5A || std::abs(int32_t(word >> 8) - 0x800000) > 2;
        }
      }
      std::printf("gfx_render_tests: depth resolve with stencil 5A: texture %u, memory %u of %u words wrong (%08X)\n",
                  texture_wrong, memory_wrong, kSize * kSize, memory_sample);
      CHECK(texture_wrong == 0 && memory_wrong == 0);
    }
    const vk::SurfaceKey target{1536, kSize, 7, 0};
    const float zero[4] = {0, 0, 0, 0};
    CHECK(renderer.ClearColor(target, zero));
    scenario("depth texture", nullptr, [&] {
      s.Shader(0, t::BuildTexturedVertexShader());
      s.Shader(1, t::BuildTexturedPixelShader(1));
      s.Reg(0x2001, 7u << 16 | 1536);
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
      s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
             22u | 2u << 6 | resolved, 63u | 63u << 13, 0x688u << 1, 0, 1u << 9});
      s.DrawAuto(kTriangleStrip, 4);
    });
    std::vector<uint8_t> bytes;
    CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
    uint32_t half_wrong = bytes.size() == kSize * kSize * 8 ? 0 : kSize * kSize;
    for (size_t i = 0; i + 8 <= bytes.size(); i += 8) {
      uint16_t h;
      std::memcpy(&h, bytes.data() + i, 2);
      half_wrong += h != 0x3800;  // 0.5
    }
    std::printf("gfx_render_tests: depth texture (k_24_8): %u of %u pixels not 0.5\n", half_wrong, kSize * kSize);
    CHECK(half_wrong == 0);
    // A frame drawn in two predicated tiles side by side (Far Cry 3's): the left tile's depth (0.25) resolved to
    // `dest`, columns 0-31, then the right tile's (0.75, drawn at the same EDRAM columns) to `dest` plus the tiled
    // offset of column 32. The 64x64 texture over both reads each half from the one image both are stored into, and
    // guest memory gets both halves, nothing below their rows; apart, the texture found neither resolve whole and read
    // guest memory, both written back first every frame. A next frame re-resolves the left tile only (0.5) before
    // the texture is sampled: the right half is still the first frame's.
    {
      const uint32_t dest = 0xB0000, dest_bytes = 64 * 64 * 4, below = 32 * 64 * 4;
      std::memset(g_memory + dest, 0xCD, dest_bytes + below);
      const float rv[3][2] = {{0, 0}, {32, 0}, {32, float(kSize)}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      const uint32_t right = dest + uint32_t(vk::TiledOffset2D(32, 0, 64, 2));
      const auto tiles = [&](const char* name, std::initializer_list<std::pair<uint32_t, uint32_t>> resolves) {
        scenario(name, nullptr, [&] {
          s.Shader(0, t::BuildFetchPositionShader());
          s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
          s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
          for (const auto& [set, base] : resolves) {
            s.Vertices(set);
            s.Color(255, 255, 255, 255);
            s.DrawAuto(kTriangleStrip, 4);
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
            s.Put({Type0(0x2318, 4), 4u, base, 64u | 64u << 16, 2u | 22u << 7});  // depth, k_24_8, 8-in-32
            s.Reg(0x2208, 6);
            s.DrawAuto(8, 3);
            s.Reg(0x2208, 4);
          }
        });
      };
      // The texture's pixels not `left` / `right` (halves), its uploads, then guest memory's words not `left_word` /
      // `right_word` once a texture reads it as another format would (both tiles written back), and bytes changed below.
      const auto check = [&](uint16_t left, uint16_t right_half, int32_t left_word, int32_t right_word, uint32_t& texture_wrong,
                             uint32_t& uploaded, uint32_t& memory_wrong, uint32_t& below_changed) {
        CHECK(renderer.ClearColor(target, zero));
        const uint32_t uploads_before = renderer.stats().texture_uploads;
        scenario("depth texture over tiles side by side", nullptr, [&] {
          s.Shader(0, t::BuildTexturedVertexShader());
          s.Shader(1, t::BuildTexturedPixelShader(1));
          s.Reg(0x2001, 7u << 16 | 1536);
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
          s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
                 22u | 2u << 6 | dest, 63u | 63u << 13, 0x688u << 1, 0, 1u << 9});
          s.DrawAuto(kTriangleStrip, 4);
        });
        bytes.clear();
        CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
        texture_wrong = bytes.size() == kSize * kSize * 8 ? 0 : kSize * kSize;
        for (size_t i = 0; i + 8 <= bytes.size(); i += 8) {
          uint16_t h;
          std::memcpy(&h, bytes.data() + i, 2);
          texture_wrong += std::abs(int32_t(h) - int32_t(uint32_t(i / 8) % kSize < 32 ? left : right_half)) > 1;
        }
        uploaded = renderer.stats().texture_uploads - uploads_before;
        renderer.texture_cache()->BeforeMemoryRead()(dest, dest + dest_bytes);
        renderer.WaitIdle();
        memory_wrong = 0;
        for (uint32_t y = 0; y < kSize; ++y) {
          for (uint32_t x = 0; x < kSize; ++x) {
            uint32_t big;
            std::memcpy(&big, g_memory + dest + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
            memory_wrong += std::abs(int32_t(std::byteswap(big) >> 8) - (x < 32 ? left_word : right_word)) > 2;
          }
        }
        below_changed = 0;
        for (uint32_t i = 0; i < below; ++i) below_changed += g_memory[dest + dest_bytes + i] != 0xCD;
      };
      tiles("depth resolved in tiles side by side", {{2, dest}, {1, right}});  // 0.25, then 0.75
      // The same depth read as a k_8_8_8_8 texture before anything wrote it back (Far Cry 3 reads its depth so too):
      // each texel the guest's depth word (depth << 8, stencil 0: red 0, green and blue the depth's low bytes, alpha its
      // high one), made from the resolve on the GPU, not uploaded from memory (still 0xCD there).
      uint32_t words_wrong = 0, word_uploads = 0, word_copies = 0;
      {
        CHECK(renderer.ClearColor(target, zero));
        const uint32_t uploads_before = renderer.stats().texture_uploads;
        const uint32_t copies_before = renderer.texture_cache()->depth_word_copies();
        scenario("depth words as a k_8_8_8_8 texture", nullptr, [&] {
          s.Shader(0, t::BuildTexturedVertexShader());
          s.Shader(1, t::BuildTexturedPixelShader(1));
          s.Reg(0x2001, 7u << 16 | 1536);
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
          s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
                 6u | 2u << 6 | dest, 63u | 63u << 13, 0x688u << 1, 0, 1u << 9});  // k_8_8_8_8, 8-in-32
          s.DrawAuto(kTriangleStrip, 4);
        });
        word_uploads = renderer.stats().texture_uploads - uploads_before;
        word_copies = renderer.texture_cache()->depth_word_copies() - copies_before;
        bytes.clear();
        CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
        const auto half = [](uint16_t h) {  // normal halves and zero (the unorm values here)
          const uint32_t e = (h >> 10) & 31, m = h & 1023;
          return e ? std::ldexp(1.0f + m / 1024.0f, int(e) - 15) : std::ldexp(m / 1024.0f, -14);
        };
        words_wrong = bytes.size() == kSize * kSize * 8 ? 0 : kSize * kSize;
        for (size_t i = 0; i + 8 <= bytes.size(); i += 8) {
          uint16_t c[4];
          std::memcpy(c, bytes.data() + i, 8);
          // The words as the write-back rounds them (lround of the float times 0xFFFFFF): 0.75 is 0xBFFFFF.
          const uint32_t word = (uint32_t(i / 8) % kSize < 32 ? 0x400000u : 0xBFFFFFu) << 8;
          for (uint32_t k = 0; k < 4; ++k) {
            if (std::abs(half(c[k]) - float((word >> (8 * k)) & 0xFF) / 255.0f) > 0.002f) {
              ++words_wrong;
              break;
            }
          }
        }
      }
      uint32_t first_wrong, first_uploads, first_memory, first_below;
      check(0x3400, 0x3A00, 0x400000, 0xC00000, first_wrong, first_uploads, first_memory, first_below);
      tiles("depth resolved in the left tile again", {{0, dest}});  // 0.5
      uint32_t next_wrong, next_uploads, next_memory, next_below;
      check(0x3800, 0x3A00, 0x800000, 0xC00000, next_wrong, next_uploads, next_memory, next_below);
      std::printf("gfx_render_tests: depth resolved in tiles side by side: texture %u, memory %u of %u pixels wrong, %u "
                  "uploads, %u bytes below changed; the left tile again: %u, %u wrong, %u uploads, %u below\n",
                  first_wrong, first_memory, kSize * kSize, first_uploads, first_below, next_wrong, next_memory,
                  next_uploads, next_below);
      CHECK(first_wrong == 0 && first_memory == 0 && first_uploads == 0 && first_below == 0);
      CHECK(next_wrong == 0 && next_memory == 0 && next_uploads == 0 && next_below == 0);
      std::printf("gfx_render_tests: depth words as a k_8_8_8_8 texture: %u of %u pixels wrong, %u uploads, %u made on the "
                  "GPU\n", words_wrong, kSize * kSize, word_uploads, word_copies);
      CHECK(words_wrong == 0 && word_uploads == 0 && word_copies == 1);
    }
    // A frame resolved in bands after a resolve of its whole height: the 64 rows above went to `resolved` (0.5);
    // now 32 rows at depth 0.25 to `resolved` and 32 rows at 0.75 to the 32 rows below it (Mirror's Edge's depth in
    // two predicated tiles). The 64-row texture over both reads each band from its own resolve: the older image's
    // lower rows are memory the second band has overwritten.
    {
      const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), 32}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      scenario("depth resolved in bands", nullptr, [&] {
        s.Shader(0, t::BuildFetchPositionShader());
        s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
        s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
        for (const auto& [set, dest] : {std::pair<uint32_t, uint32_t>{2, resolved}, {1, resolved + 32 * kSize * 4}}) {
          s.Vertices(set);  // 0.25, then 0.75
          s.Color(255, 255, 255, 255);
          s.DrawAuto(kTriangleStrip, 4);
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
          s.Put({Type0(0x2318, 4), 4u, dest, 64u | 32u << 16, 2u | 22u << 7});  // depth, k_24_8, 8-in-32
          s.Reg(0x2208, 6);
          s.DrawAuto(8, 3);
          s.Reg(0x2208, 4);
        }
      });
      CHECK(renderer.ClearColor(target, zero));
      const uint32_t copies = renderer.texture_cache() ? renderer.texture_cache()->gpu_copies() : 0;
      scenario("depth texture over bands", nullptr, [&] {
        s.Shader(0, t::BuildTexturedVertexShader());
        s.Shader(1, t::BuildTexturedPixelShader(1));
        s.Reg(0x2001, 7u << 16 | 1536);
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
               22u | 2u << 6 | resolved, 63u | 63u << 13, 0x688u << 1, 0, 1u << 9});
        s.DrawAuto(kTriangleStrip, 4);
      });
      bytes.clear();
      CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
      uint32_t band_wrong = bytes.size() == kSize * kSize * 8 ? 0 : kSize * kSize;
      for (size_t i = 0; i + 8 <= bytes.size(); i += 8) {
        uint16_t h;
        std::memcpy(&h, bytes.data() + i, 2);
        const uint32_t y = uint32_t(i / 8) / kSize;
        band_wrong += std::abs(int32_t(h) - int32_t(y < 32 ? 0x3400 : 0x3A00)) > 1;  // 0.25 above, 0.75 below
      }
      const uint32_t copied = renderer.texture_cache() ? renderer.texture_cache()->gpu_copies() - copies : 0;
      std::printf("gfx_render_tests: depth texture over two bands: %u of %u pixels wrong, %u copies from the resolves\n",
                  band_wrong, kSize * kSize, copied);
      CHECK(band_wrong == 0 && copied > 0);
      // A CPU write over a held depth resolve, reported as the runtime's write watch does (rexglue's MemoryWritten: the
      // texture cache's queue and CpuWrote, visible at the next kick): depth 0x808080 (0.502: 0x3804). The texture
      // over it reads memory there next, the resolve's write-back landed or not: first over the lower band (the upper
      // band's resolve above, as written back), then over both. Resolved again in bands, the texture shows the resolves
      // again. Before the fix (2026-12-14) the sample after the write still showed the resolve (0x3A00): a resolve
      // whose write-back had landed stayed a texture source, and a texture whose first rows had a source kept its
      // other rows as it held them.
      if (vk::TextureCache* cache = renderer.texture_cache()) {
        auto bands_again = [&](std::initializer_list<std::pair<uint32_t, uint32_t>> bands) {
          scenario("depth resolved in bands again", nullptr, [&] {
            s.Shader(0, t::BuildFetchPositionShader());
            s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
            s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);
            for (const auto& [set, dest] : bands) {
              s.Vertices(set);
              s.Color(255, 255, 255, 255);
              s.DrawAuto(kTriangleStrip, 4);
              s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
              s.Put({Type0(0x2318, 4), 4u, dest, 64u | 32u << 16, 2u | 22u << 7});
              s.Reg(0x2208, 6);
              s.DrawAuto(8, 3);
              s.Reg(0x2208, 4);
            }
            s.Reg(kRbDepthControl, 0);
          });
        };
        auto sample_bands = [&](uint16_t above, uint16_t below) {
          CHECK(renderer.ClearColor(target, zero));
          scenario("depth texture over bands after a CPU write", nullptr, [&] {
            s.Shader(0, t::BuildTexturedVertexShader());
            s.Shader(1, t::BuildTexturedPixelShader(1));
            s.Reg(0x2001, 7u << 16 | 1536);
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
            s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
                   22u | 2u << 6 | resolved, 63u | 63u << 13, 0x688u << 1, 0, 1u << 9});
            s.DrawAuto(kTriangleStrip, 4);
          });
          bytes.clear();
          CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
          uint32_t wrong = bytes.size() == kSize * kSize * 8 ? 0 : kSize * kSize;
          for (size_t i = 0; i + 8 <= bytes.size(); i += 8) {
            uint16_t h;
            std::memcpy(&h, bytes.data() + i, 2);
            wrong += std::abs(int32_t(h) - int32_t(uint32_t(i / 8) / kSize < 32 ? above : below)) > 1;
          }
          return wrong;
        };
        auto resolve_bands = [&] {
          scenario("depth resolved in bands again", nullptr, [&] {
            s.Shader(0, t::BuildFetchPositionShader());
            s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
            s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);
            for (const auto& [set, dest] : {std::pair<uint32_t, uint32_t>{2, resolved}, {1, resolved + 32 * kSize * 4}}) {
              s.Vertices(set);  // 0.25, then 0.75
              s.Color(255, 255, 255, 255);
              s.DrawAuto(kTriangleStrip, 4);
              s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
              s.Put({Type0(0x2318, 4), 4u, dest, 64u | 32u << 16, 2u | 22u << 7});
              s.Reg(0x2208, 6);
              s.DrawAuto(8, 3);
              s.Reg(0x2208, 4);
            }
            s.Reg(kRbDepthControl, 0);
          });
        };
        const uint32_t band_bytes = 32 * kSize * 4;
        auto cpu_write = [&](uint32_t begin, uint32_t end) {
          std::memset(&g_memory[begin], 0x80, end - begin);
          cache->QueueCpuWrite(begin, end);
          renderer.CpuWrote(begin, end);
          renderer.CpuWritesVisible(renderer.CpuWriteMark());
        };
        const uint64_t dropped = cache->cpu_dropped_sources();
        cpu_write(resolved + band_bytes, resolved + 2 * band_bytes);
        const uint32_t one_wrong = sample_bands(0x3400, 0x3804);
        cpu_write(resolved, resolved + 2 * band_bytes);
        const uint32_t both_wrong = sample_bands(0x3804, 0x3804);
        const uint32_t copies_before = cache->gpu_copies();
        resolve_bands();
        const uint32_t again_wrong = sample_bands(0x3400, 0x3A00);
        const bool copied_again = cache->gpu_copies() > copies_before;
        std::printf("gfx_render_tests: after a CPU write over a held depth resolve: one band %u, both bands %u of %u pixels "
                    "wrong; resolved again %u wrong (copied %s); %llu sources dropped by the writes\n",
                    one_wrong, both_wrong, kSize * kSize, again_wrong, copied_again ? "yes" : "no",
                    (unsigned long long)(cache->cpu_dropped_sources() - dropped));
        CHECK(one_wrong == 0 && both_wrong == 0 && again_wrong == 0 && copied_again);
        CHECK(cache->cpu_dropped_sources() - dropped >= 2);
        resolve_bands();  // the bands as before for the checks below (0.25 above, 0.75 below)
        // Sampled again after its bands were resolved again: each resolve stored straight into the texture that
        // copied them (FusedDepthTarget), so it needs no copy. Both bands swapped (0.75 above, 0.25 below), then only
        // the lower band again (0.75: the upper one as the texture holds it).
        // Main's checks above leave the texture read from memory and its sources resolved anew: one sampling copies
        // them first (the texture learns where each lands), as after the first sampling above.
        sample_bands(0x3400, 0x3A00);
        vk::TextureCache& tc = *cache;
        const uint32_t before_copies = tc.gpu_copies(), before_skips = tc.fused_skips();
        bands_again({{1, resolved}, {2, resolved + 32 * kSize * 4}});  // 0.75 above, 0.25 below
        const uint32_t swapped_wrong = sample_bands(0x3A00, 0x3400);
        const uint32_t swapped_skips = tc.fused_skips() - before_skips;
        bands_again({{1, resolved + 32 * kSize * 4}});  // the lower band only, 0.75
        const uint32_t lower_wrong = sample_bands(0x3A00, 0x3A00);
        const uint32_t skips = tc.fused_skips() - before_skips;
        std::printf("gfx_render_tests: depth texture over two bands resolved again: %u + %u of %u pixels wrong, %u copies "
                    "skipped (stored by the resolves), %u made\n", swapped_wrong, lower_wrong, kSize * kSize, skips,
                    tc.gpu_copies() - before_copies - skips);
        CHECK(swapped_wrong == 0 && lower_wrong == 0);
        if (!std::getenv("ANY360_NO_FUSED_DEPTH")) CHECK(swapped_skips == 1 && skips == 2);
        // After a CPU write over both bands (main's checks above: the texture reads memory) no resolve stores into the
        // texture (FusedDepthTarget: "texture from memory"): resolved again, it is copied (none skipped); once more,
        // stored by the resolves and skipped.
        cpu_write(resolved, resolved + 2 * band_bytes);
        sample_bands(0x3804, 0x3804);
        const uint32_t cpu_skips = tc.fused_skips(), cpu_copies = tc.gpu_copies();
        bands_again({{2, resolved}, {1, resolved + band_bytes}});  // 0.25 above, 0.75 below
        const uint32_t after_cpu_wrong = sample_bands(0x3400, 0x3A00);
        const bool copied_after_cpu = tc.gpu_copies() > cpu_copies && tc.fused_skips() == cpu_skips;
        bands_again({{1, resolved}, {2, resolved + band_bytes}});  // 0.75 above, 0.25 below
        const uint32_t fused_again_wrong = sample_bands(0x3A00, 0x3400);
        std::printf("gfx_render_tests: fused depth after a CPU write over both bands: %u + %u of %u pixels wrong, copied "
                    "first %s, then %u skipped\n", after_cpu_wrong, fused_again_wrong, kSize * kSize,
                    copied_after_cpu ? "yes" : "no", tc.fused_skips() - cpu_skips);
        CHECK(after_cpu_wrong == 0 && fused_again_wrong == 0 && copied_after_cpu);
        if (!std::getenv("ANY360_NO_FUSED_DEPTH")) CHECK(tc.fused_skips() - cpu_skips == 1);
        bands_again({{2, resolved}, {1, resolved + band_bytes}});  // back to 0.25 above, 0.75 below (slice 0 below)
      }
      // A stacked depth texture whose two slices are each resolved in two bands (Split/Second's 2x MSAA depth: each
      // sample to a slice, in three predicated tiles): slice 0 the bands above, slice 1 (a slice further: 16 KB) 0.75
      // above and 0.25 below. Each slice and band sampled at one point, from the resolves.
      {
        const uint32_t slice1 = resolved + 64 * 64 * 4;
        scenario("depth resolved in bands to a second slice", nullptr, [&] {
          s.Shader(0, t::BuildFetchPositionShader());
          s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
          s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);
          for (const auto& [set, dest] : {std::pair<uint32_t, uint32_t>{1, slice1}, {2, slice1 + 32 * kSize * 4}}) {
            s.Vertices(set);  // 0.75, then 0.25
            s.Color(255, 255, 255, 255);
            s.DrawAuto(kTriangleStrip, 4);
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
            s.Put({Type0(0x2318, 4), 4u, dest, 64u | 32u << 16, 2u | 22u << 7});
            s.Reg(0x2208, 6);
            s.DrawAuto(8, 3);
            s.Reg(0x2208, 4);
          }
          s.Reg(kRbDepthControl, 0);
        });
        const uint32_t stacked_copies = renderer.texture_cache() ? renderer.texture_cache()->gpu_copies() : 0;
        uint32_t stacked_wrong = 0;
        for (const uint32_t layer : {0u, 1u}) {
          for (const uint32_t half : {0u, 1u}) {
            CHECK(renderer.ClearColor(target, zero));
            t::Alu load;
            load.vector_mask = 0b1111, load.dest = 2, load.src1 = load.src2 = {0, false};
            t::Tex fetch;
            fetch.src = 2, fetch.dimension = rex::graphics::xenos::FetchOpDimension::k3DOrStacked;
            fetch.mag = fetch.min = 0, fetch.mip = 0, fetch.computed_lod = false;
            t::Alu out;
            out.vector_mask = 0b0011, out.dest = uint32_t(uc::ExportRegister::kPSColor0), out.is_export = true;
            out.src1 = out.src2 = {1, true};
            std::vector<uint32_t> words;
            t::PushAlu(words, load);
            t::PushTex(words, fetch);
            t::PushAlu(words, out);
            const auto ps = t::BuildCfShader(
                {t::CfAlloc(uc::AllocType::kPsColors, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 3, 0b0100)}, words);
            scenario("stacked depth texture over bands", nullptr, [&] {
              s.Shader(0, t::BuildTexturedVertexShader());
              s.Shader(1, ps);
              s.Reg(0x2001, 7u << 16 | 1536);
              s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
              s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
                     22u | 2u << 6 | 1u << 10 | resolved, 63u | 63u << 13 | 1u << 26, 0x688u << 1, 0, 1u << 9});
              s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(0.5f), Bits(half ? 0.75f : 0.25f),
                     Bits((layer + 0.5f) / 2), Bits(0.0f)});
              s.DrawAuto(kTriangleStrip, 4);
            });
            bytes.clear();
            CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
            uint16_t h = 0;
            if (bytes.size() >= 2) std::memcpy(&h, bytes.data(), 2);
            stacked_wrong += std::abs(int32_t(h) - int32_t((layer == half) ? 0x3400 : 0x3A00)) > 1;
          }
        }
        const uint32_t stacked_copied = renderer.texture_cache() ? renderer.texture_cache()->gpu_copies() - stacked_copies : 0;
        std::printf("gfx_render_tests: stacked depth texture over two bands a slice: %u of 4 samples wrong, %u copies "
                    "from the resolves\n", stacked_wrong, stacked_copied);
        CHECK(stacked_wrong == 0 && stacked_copied > 0);
      }
      // A band starting above the texture: 64 rows at 0.25 resolved 32 rows above `resolved`, then 32 rows at 0.75 to
      // the rows below `resolved`'s first 32 (Crackdown's depth: a tile resolved from above the buffer's base, the
      // next band under it). The texture reads rows 0-31 from the first resolve's lower half, the rest from the second.
      {
        const uint32_t above = resolved - 32 * kSize * 4;
        auto band = [&](uint32_t set, uint32_t rows, uint32_t dest) {
          const float bv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(rows)}};
          for (uint32_t i = 0; i < 3; ++i) {
            SetBig(rect + 8 * i, Bits(bv[i][0]));
            SetBig(rect + 8 * i + 4, Bits(bv[i][1]));
          }
          scenario("depth band", nullptr, [&] {
            s.Shader(0, t::BuildFetchPositionShader());
            s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
            s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
            s.Vertices(set);
            s.Color(255, 255, 255, 255);
            s.DrawAuto(kTriangleStrip, 4);
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
            s.Put({Type0(0x2318, 4), 4u, dest, 64u | rows << 16, 2u | 22u << 7});  // depth, k_24_8, 8-in-32
            s.Reg(0x2208, 6);
            s.DrawAuto(8, 3);
            s.Reg(0x2208, 4);
          });
        };
        band(2, 64, above);
        band(1, 32, resolved + 32 * kSize * 4);
        CHECK(renderer.ClearColor(target, zero));
        const uint32_t composed_copies = renderer.texture_cache() ? renderer.texture_cache()->gpu_copies() : 0;
        scenario("depth texture over a band from above", nullptr, [&] {
          s.Shader(0, t::BuildTexturedVertexShader());
          s.Shader(1, t::BuildTexturedPixelShader(1));
          s.Reg(0x2001, 7u << 16 | 1536);
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
          s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
                 22u | 2u << 6 | resolved, 63u | 63u << 13, 0x688u << 1, 0, 1u << 9});
          s.DrawAuto(kTriangleStrip, 4);
        });
        bytes.clear();
        CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
        uint32_t composed_wrong = bytes.size() == kSize * kSize * 8 ? 0 : kSize * kSize;
        for (size_t i = 0; i + 8 <= bytes.size(); i += 8) {
          uint16_t h;
          std::memcpy(&h, bytes.data() + i, 2);
          const uint32_t y = uint32_t(i / 8) / kSize;
          composed_wrong += std::abs(int32_t(h) - int32_t(y < 32 ? 0x3400 : 0x3A00)) > 1;
        }
        const uint32_t composed = renderer.texture_cache() ? renderer.texture_cache()->gpu_copies() - composed_copies : 0;
        std::printf("gfx_render_tests: depth texture over a band from above: %u of %u pixels wrong, %u copies from the "
                    "resolves\n",
                    composed_wrong, kSize * kSize, composed);
        CHECK(composed_wrong == 0 && composed > 0);
        // Three bands in Crackdown's order: 64 rows at 0.5 to `third`, 40 rows at 0.25 from 32 rows above it (over the
        // first's top 8 rows), 32 rows at 0.75 to its rows 32-63. Rows 8-31 are still the first resolve's.
        {
          const uint32_t third = 0x180000;
          band(0, 64, third);
          band(2, 40, third - 32 * kSize * 4);
          band(1, 32, third + 32 * kSize * 4);
          CHECK(renderer.ClearColor(target, zero));
          const uint32_t three_copies = renderer.texture_cache() ? renderer.texture_cache()->gpu_copies() : 0;
          scenario("depth texture over three overlapping bands", nullptr, [&] {
            s.Shader(0, t::BuildTexturedVertexShader());
            s.Shader(1, t::BuildTexturedPixelShader(1));
            s.Reg(0x2001, 7u << 16 | 1536);
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
            s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
                   22u | 2u << 6 | third, 63u | 63u << 13, 0x688u << 1, 0, 1u << 9});
            s.DrawAuto(kTriangleStrip, 4);
          });
          bytes.clear();
          CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
          uint32_t three_wrong = bytes.size() == kSize * kSize * 8 ? 0 : kSize * kSize;
          for (size_t i = 0; i + 8 <= bytes.size(); i += 8) {
            uint16_t h;
            std::memcpy(&h, bytes.data() + i, 2);
            const uint32_t y = uint32_t(i / 8) / kSize;
            three_wrong += std::abs(int32_t(h) - int32_t(y < 8 ? 0x3400 : y < 32 ? 0x3800 : 0x3A00)) > 1;
          }
          const uint32_t three = renderer.texture_cache() ? renderer.texture_cache()->gpu_copies() - three_copies : 0;
          std::printf("gfx_render_tests: depth texture over three overlapping bands: %u of %u pixels wrong, %u copies from "
                      "the resolves\n",
                      three_wrong, kSize * kSize, three);
          CHECK(three_wrong == 0 && three > 0);
        }
        const float rv2[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), 32}};
        for (uint32_t i = 0; i < 3; ++i) {
          SetBig(rect + 8 * i, Bits(rv2[i][0]));
          SetBig(rect + 8 * i + 4, Bits(rv2[i][1]));
        }
      }
      // A stacked texture's two slices resolved one right below the other (288 rows each: kept on the GPU, not read
      // back), the second joining the first's image (Split/Second's G-buffer, each target's two samples to two
      // slices): each slice copied from that image at its rows, red the first, green the second.
      {
        constexpr uint32_t kWide = 256, kBand = 288;
        const uint32_t band = 0xC0000, band_bytes = kWide * kBand * 4;
        const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1};
        SetBig(rect + 8 * 1, Bits(float(kWide)));
        SetBig(rect + 8 * 2, Bits(float(kWide)));
        SetBig(rect + 8 * 2 + 4, Bits(float(kBand)));
        const uint32_t on_gpu_before = renderer.stats().resolves_on_gpu;
        for (uint32_t slice = 0; slice < 2; ++slice) {
          CHECK(renderer.ClearColor({0, kWide, 0, 0}, slice ? green : red));
          s.Put({Type0(0x2000, 2), kWide, 0u << 16 | 0});
          s.Put({Type0(0x2080, 3), 0, 0, 512u << 16 | kWide});
          s.Put({Type0(0x200E, 2), 0, 512u << 16 | kWide});
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
          s.Put({Type0(0x2318, 4), 0u, band + slice * band_bytes, kWide | (2 * kBand) << 16, 6u << 7});
          s.Reg(0x2208, 6);
          s.DrawAuto(8, 3);
          s.Reg(0x2208, 4);
          s.Run();
        }
        SetBig(rect + 8 * 1, Bits(float(kSize)));
        SetBig(rect + 8 * 2, Bits(float(kSize)));
        SetBig(rect + 8 * 2 + 4, Bits(float(32)));
        const uint32_t resolved_on_gpu = renderer.stats().resolves_on_gpu - on_gpu_before;
        const uint32_t joined_copies = renderer.texture_cache() ? renderer.texture_cache()->gpu_copies() : 0;
        uint32_t joined_wrong = 0;
        for (const uint32_t layer : {1u, 0u}) {
          CHECK(renderer.ClearColor(target, zero));
          t::Alu load;
          load.vector_mask = 0b1111, load.dest = 2, load.src1 = load.src2 = {0, false};
          t::Tex fetch;
          fetch.src = 2, fetch.dimension = rex::graphics::xenos::FetchOpDimension::k3DOrStacked;
          fetch.mag = fetch.min = 0, fetch.mip = 0, fetch.computed_lod = false;
          t::Alu out;
          out.vector_mask = 0b0011, out.dest = uint32_t(uc::ExportRegister::kPSColor0), out.is_export = true;
          out.src1 = out.src2 = {1, true};
          std::vector<uint32_t> words;
          t::PushAlu(words, load);
          t::PushTex(words, fetch);
          t::PushAlu(words, out);
          const auto ps = t::BuildCfShader(
              {t::CfAlloc(uc::AllocType::kPsColors, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 3, 0b0100)}, words);
          scenario("stacked texture over a joined resolve", nullptr, [&] {
            s.Shader(0, t::BuildTexturedVertexShader());
            s.Shader(1, ps);
            s.Reg(0x2001, 7u << 16 | 1536);
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
            s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | (kWide / 32) << 22 | 1u << 31,
                   6u | 1u << 10 | band, (kWide - 1) | (kBand - 1) << 13 | 1u << 26, 0x688u << 1, 0, 1u << 9});
            s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(0.5f), Bits(0.5f), Bits((layer + 0.5f) / 2),
                   Bits(0.0f)});
            s.DrawAuto(kTriangleStrip, 4);
          });
          bytes.clear();
          CHECK(renderer.ReadBack(target, kSize, kSize, bytes));
          uint16_t rg[2] = {};
          if (bytes.size() >= 4) std::memcpy(rg, bytes.data(), 4);
          joined_wrong += rg[0] != (layer ? 0 : 0x3C00) || rg[1] != (layer ? 0x3C00 : 0);
        }
        const uint32_t joined_copied =
            renderer.texture_cache() ? renderer.texture_cache()->gpu_copies() - joined_copies : 0;
        std::printf("gfx_render_tests: stacked texture over a joined resolve: %u of 2 slices wrong, %u copies, %u of 2 "
                    "resolves on the GPU\n", joined_wrong, joined_copied, resolved_on_gpu);
        CHECK(joined_wrong == 0 && joined_copied > 0 && resolved_on_gpu == 2);
      }
      SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));  // the copy rectangle as the scenarios after expect it
    }
    s.Shader(0, t::BuildFetchPositionShader());
  }
  // MSAA resolves: the lower-left triangle drawn at 1x over the 64x64 samples, then resolved as a 4x surface of
  // pitch 32 (32x32 pixels, 2x2 samples each: top-left, bottom-left, top-right, bottom-right) three times, to
  // k_8_8_8_8 at pitch 32: all four samples averaged, the bottom-left sample alone, the top-right sample alone.
  // A pixel left of the diagonal (x < y) is the triangle's colour, right of it black; a diagonal pixel has its
  // bottom-left sample inside, its top-right one outside, and its other two (on the edge) on the same side.
  {
    const uint32_t rect = kVertices + 0x900, dests[3] = {0xD0000, 0xD1000, 0xD2000}, selects[3] = {6, 1, 2};
    const float rv[3][2] = {{0, 0}, {32, 0}, {32, 32}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    for (uint32_t d : dests) std::memset(g_memory + d, 0xCD, 32 * 32 * 4);
    const uint32_t a = Rgba(200, 100, 0, 255);
    scenario("MSAA resolves", nullptr, [&] {
      s.Shader(0, t::BuildFetchPositionShader());
      s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      s.Vertices(0);
      s.Color(200, 100, 0, 255);
      s.DrawAuto(kTriangleList, 3);
      s.Reg(0x2000, 32u | 2u << 16);  // RB_SURFACE_INFO: pitch 32, 4x MSAA
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      for (uint32_t i = 0; i < 3; ++i) {
        s.Put({Type0(0x2318, 4), selects[i] << 4, dests[i], 32u | 32u << 16, 2u | 6u << 7});  // colour 0, k_8_8_8_8
        s.Reg(0x2208, 6);
        s.DrawAuto(8, 3);
        s.Reg(0x2208, 4);
      }
    });
    uint32_t wrong[3] = {}, diagonal = 0;
    for (uint32_t y = 0; y < 32; ++y) {
      for (uint32_t x = 0; x < 32; ++x) {
        uint32_t texel[3];
        for (uint32_t i = 0; i < 3; ++i) {
          uint32_t big;
          std::memcpy(&big, g_memory + dests[i] + vk::TiledOffset2D(int32_t(x), int32_t(y), 32, 2), 4);
          texel[i] = std::byteswap(big);
        }
        if (x == y) {
          // One or three of four samples inside: 200/4 or 600/4 red (rounded), 100/4 or 300/4 green.
          wrong[0] += texel[0] != Rgba(50, 25, 0, 255) && texel[0] != Rgba(150, 75, 0, 255);
          if (x == 5) diagonal = texel[0];
        } else {
          wrong[0] += texel[0] != (x < y ? a : kBlack);
        }
        wrong[1] += texel[1] != (x <= y ? a : kBlack);
        wrong[2] += texel[2] != (x < y ? a : kBlack);
      }
    }
    std::printf("gfx_render_tests: MSAA resolves: %u / %u / %u of 1024 texels wrong (averaged, sample 1, sample 2), "
                "diagonal %08X\n", wrong[0], wrong[1], wrong[2], diagonal);
    CHECK(wrong[0] == 0 && wrong[1] == 0 && wrong[2] == 0);
    // The same 64x64 samples resolved as a 2x surface of pitch 64 (64x32 pixels, each an upper and a lower sample),
    // one sample alone (0, then 1), on the GPU (a blit of each pixel row's sample rows): sample k of pixel (x, y) is
    // sample row 2y + k, inside the triangle when x < 2y + k.
    {
      const uint32_t rect2 = kVertices + 0x980, dests2[2] = {0xD0000, 0xD2000};
      const float rv2[3][2] = {{0, 0}, {64, 0}, {64, 32}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect2 + 8 * i, Bits(rv2[i][0]));
        SetBig(rect2 + 8 * i + 4, Bits(rv2[i][1]));
      }
      for (uint32_t d : dests2) std::memset(g_memory + d, 0xCD, 64 * 32 * 4);
      const uint32_t on_gpu_before = renderer.stats().resolves_one_sample_on_gpu;
      scenario("2x MSAA one-sample resolves", nullptr, [&] {
        s.Shader(0, t::BuildFetchPositionShader());
        s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
        s.Vertices(0);
        s.Color(200, 100, 0, 255);
        s.DrawAuto(kTriangleList, 3);
        s.Reg(0x2000, 64u | 1u << 16);  // RB_SURFACE_INFO: pitch 64, 2x MSAA
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect2 | 3, 2u | 6u << 2});
        for (uint32_t k = 0; k < 2; ++k) {
          s.Put({Type0(0x2318, 4), k << 4, dests2[k], 64u | 32u << 16, 2u | 6u << 7});
          s.Reg(0x2208, 6);
          s.DrawAuto(8, 3);
          s.Reg(0x2208, 4);
        }
        s.Reg(0x2000, kSize);
      });
      renderer.Flush();
      renderer.WaitIdle();
      uint32_t wrong2[2] = {};
      for (uint32_t k = 0; k < 2; ++k) {
        for (uint32_t y = 0; y < 32; ++y) {
          for (uint32_t x = 0; x < 64; ++x) {
            uint32_t big;
            std::memcpy(&big, g_memory + dests2[k] + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
            wrong2[k] += std::byteswap(big) != (x < 2 * y + k ? a : kBlack);
          }
        }
      }
      const uint32_t on_gpu = renderer.stats().resolves_one_sample_on_gpu - on_gpu_before;
      std::printf("gfx_render_tests: 2x MSAA one-sample resolves: %u / %u of 2048 texels wrong (sample 0, sample 1), "
                  "%u on the GPU (of 2)\n", wrong2[0], wrong2[1], on_gpu);
      CHECK(wrong2[0] == 0 && wrong2[1] == 0 && on_gpu == 2);
    }
  }
  // Capture and replay: a frame (two triangles, a resolve, a swap) captured as it runs, then replayed into fresh
  // memory, a fresh command processor and a fresh renderer; the replayed frame must be the captured one.
  {
    const uint32_t rect = kVertices + 0x800, resolved = 0x80000;
    const std::string path = g_capture.empty() ? "gfx_render_tests_capture.a360cap" : g_capture;
    capture::Writer writer;
    CHECK(writer.Open(path, g_memory, kMemory, cp.registers(), reg::kRegisterCount, "gfx_render_tests"));
    writer.Shaders(cp.shader(0).microcode, cp.shader(1).microcode);
    writer.GammaRamp(cp.gamma_table(), cp.gamma_pwl());
    cp.SetCapture(&writer);
    s.Defaults();
    s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
    s.Vertices(0);
    s.Color(51, 102, 153, 255);
    s.DrawAuto(kTriangleList, 3);
    s.Color(204, 51, 102, 255);
    s.DrawIndexed16(kTriangleList, 3);
    s.Run();  // a kick of its own: the replay must carry the state across kicks
    s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
    s.Put({Type0(0x2318, 4), 0u, resolved, 64u | 64u << 16, 2u | 6u << 7});
    s.Reg(0x2208, 6);
    s.DrawAuto(8, 3);
    s.Reg(0x2208, 4);
    s.Put({Type0(0x4800, 6), 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31, 6u | 2u << 6 | resolved, 63u | 63u << 13,
           0x688u << 1, 0, 1u << 9});
    s.Put({Type3(pm4::XE_SWAP, 4), 0x53574150, resolved, kSize, kSize});
    s.Run();
    cp.SetCapture(nullptr);
    std::vector<uint32_t> reference;
    CHECK(renderer.ReadFrame(reference) && reference.size() == kSize * kSize);
    if (reference.size() == kSize * kSize) writer.Frame(kSize, kSize, reference.data());
    const uint64_t capture_bytes = writer.bytes_written();
    writer.Close();
    const uint32_t a = Rgba(51, 102, 153, 255), b = Rgba(204, 51, 102, 255);
    uint32_t reference_ab = 0;
    for (uint32_t px : reference) reference_ab += px == a || px == b;
    CHECK(reference_ab == kSize * kSize);

    auto* fresh = static_cast<uint8_t*>(::operator new(kMemory, std::align_val_t(65536)));
    std::memset(fresh, 0, kMemory);
    {
      vk::VulkanRenderer replay_renderer(device, fresh, kMemory);
      CHECK(replay_renderer.Initialize());
      CommandProcessor replay(fresh);
      replay.SetRenderer(&replay_renderer);
      replay.SetInterruptHandler([](uint32_t, uint32_t) {});
      capture::ReplayStats rs;
      std::string error;
      uint32_t compared = 0, wrong = kSize * kSize;
      const bool ok = capture::Replay(path, replay, fresh, kMemory, [&](uint32_t w, uint32_t h, const uint32_t* rgba) {
        std::vector<uint32_t> ours;
        if (!replay_renderer.ReadFrame(ours) || w != kSize || h != kSize || ours.size() != size_t(w) * h) return;
        ++compared;
        wrong = 0;
        for (size_t i = 0; i < ours.size(); ++i) wrong += ours[i] != rgba[i];
      }, rs, error);
      CHECK(ok);
      std::printf("gfx_render_tests: capture: %llu KB, %u kicks, %u pages, %u frame; replay: %u draws, %u failed, %u of %u pixels "
                  "differ from the reference%s%s\n",
                  (unsigned long long)(capture_bytes / 1024), rs.kicks, rs.pages, rs.frames, replay_renderer.stats().draws,
                  replay_renderer.stats().failed, wrong, kSize * kSize, ok ? "" : ": ", error.c_str());
      CHECK(rs.kicks == 2 && rs.failed_kicks == 0 && rs.frames == 1 && compared == 1 && wrong == 0);
      CHECK(replay_renderer.stats().failed == 0 && replay_renderer.stats().resolves == 1);
      CHECK(replay.opcode_counts()[pm4::XE_SWAP] == 1 && replay.opcode_counts()[pm4::DRAW_INDX] == 1);
    }
    ::operator delete(fresh, std::align_val_t(65536));
    if (g_capture.empty()) std::remove(path.c_str());
  }
  // ALU opcodes: each operation of the microcode's vector and scalar units run by a pixel shader on constants c0-c3,
  // its result exported to a k_32_32_FLOAT target over the whole target and read back, against the semantics
  // ucode.h documents for it. A pixel killed keeps the clear value.
  {
    using V = uc::AluVectorOpcode;
    using S = uc::AluScalarOpcode;
    const uint32_t kColor0 = uint32_t(uc::ExportRegister::kPSColor0);
    const vk::SurfaceKey target{1536, kSize, 15, 0};
    constexpr float kMaxFloat = 3.402823466e+38f, kKilled = -9.0f;
    struct Case {
      std::string unit;
      std::vector<t::Alu> alus;
      float c[4][4];
      float x, y, tolerance;
      std::vector<uint32_t> ps = {}, vs = {};  // whole shaders instead of `alus` (and the default vertex shader)
      uint32_t bools = 0, loop0 = 0;          // bool constants 0-31 and loop constant 0
      std::function<void()> setup = {};       // after the default vertices: other vertices, textures
      bool signs_both = false;  // drawn with texture signs specialized and read at run time: the same bits
    };
    std::vector<Case> cases;
    const t::AluOperand c0{0, false}, c1{1, false}, c2{2, false}, c3{3, false};
    // A vector operation on c0, c1 (and c2), x and y exported.
    auto vector = [&](V op, std::initializer_list<float> a, std::initializer_list<float> b, std::initializer_list<float> c,
                      float x, float y, float tolerance = 0.0f) {
      Case k{std::string("shader ALU vector:") , {}, {}, x, y, tolerance};
      t::Alu alu;
      alu.vector = op, alu.vector_mask = 0b0011, alu.dest = kColor0, alu.is_export = true;
      alu.src1 = c0, alu.src2 = c1, alu.src3 = c2;
      k.alus = {alu};
      std::copy(a.begin(), a.end(), k.c[0]);
      std::copy(b.begin(), b.end(), k.c[1]);
      std::copy(c.begin(), c.end(), k.c[2]);
      cases.push_back(k);
      return &cases.back();
    };
    // A scalar operation on c2 (a = c2.w, b = c2.x), x and y exported.
    auto scalar = [&](S op, float a, float b, float result, float tolerance = 0.0f) {
      Case k{"shader ALU scalar:", {}, {}, result, result, tolerance};
      t::Alu alu;
      alu.scalar = op, alu.scalar_mask = 0b0011, alu.dest = kColor0, alu.is_export = true, alu.src3 = c2;
      k.alus = {alu};
      k.c[2][0] = b, k.c[2][3] = a;
      cases.push_back(k);
      return &cases.back();
    };
    // A scalar operation with the previous scalar result: first ps = c2.w + c2.x, then `op` on c3 (a = w, b = x).
    auto previous = [&](S op, float first_a, float first_b, float a, float b, float result) {
      Case k{"shader ALU scalar:", {}, {}, result, result, 0.0f};
      t::Alu first, second;
      first.scalar = S::kAdds, first.src3 = c2, first.dest = 1, first.scalar_dest = 1;
      second.scalar = op, second.scalar_mask = 0b0011, second.dest = kColor0, second.is_export = true, second.src3 = c3;
      k.alus = {first, second};
      k.c[2][0] = first_b, k.c[2][3] = first_a, k.c[3][0] = b, k.c[3][3] = a;
      cases.push_back(k);
      return &cases.back();
    };
    // A constant-scalar operation: r<temp> = c3 first (temp 0 or 1), then `op` on c2.w and r<temp>.x (the temp
    // register's index in the opcode's low bit, src3's selector and its swizzle bits).
    auto constant = [&](S op, uint32_t temp, float constant_w, float temp_x, float result) {
      Case k{"shader ALU scalar:", {}, {}, result, result, 0.0f};
      t::Alu load, alu;
      load.vector_mask = 0b1111, load.dest = temp, load.src1 = c3, load.src2 = c3;
      alu.scalar = S(uint32_t(op) | temp), alu.scalar_mask = 0b0011, alu.dest = kColor0, alu.is_export = true;
      alu.src3 = c2;
      k.alus = {load, alu};
      k.c[2][3] = constant_w, k.c[3][0] = temp_x;
      cases.push_back(k);
      return &cases.back();
    };
    const char* vnames[] = {"kAdd", "kMul", "kMax", "kMin", "kSeq", "kSgt", "kSge", "kSne", "kFrc", "kTrunc",
                            "kFloor", "kMad", "kCndEq", "kCndGe", "kCndGt", "kDp4", "kDp3", "kDp2Add", "kCube",
                            "kMax4", "kSetpEqPush", "kSetpNePush", "kSetpGtPush", "kSetpGePush", "kKillEq",
                            "kKillGt", "kKillGe", "kKillNe", "kDst", "kMaxA"};
    auto vname = [&](Case* k, V op) { k->unit += vnames[uint32_t(op)]; };
    vname(vector(V::kAdd, {1.5f, -2.25f}, {0.25f, 4}, {}, 1.75f, 1.75f), V::kAdd);
    vname(vector(V::kMul, {1.5f, -2}, {4, 0.5f}, {}, 6, -1), V::kMul);
    vname(vector(V::kMax, {1, 5}, {3, 2}, {}, 3, 5), V::kMax);
    vname(vector(V::kMin, {1, 5}, {3, 2}, {}, 1, 2), V::kMin);
    vname(vector(V::kSeq, {1, 2}, {1, 3}, {}, 1, 0), V::kSeq);
    vname(vector(V::kSgt, {2, 1}, {1, 1}, {}, 1, 0), V::kSgt);
    vname(vector(V::kSge, {1, 0}, {1, 1}, {}, 1, 0), V::kSge);
    vname(vector(V::kSne, {1, 2}, {1, 3}, {}, 0, 1), V::kSne);
    vname(vector(V::kFrc, {1.25f, -1.25f}, {}, {}, 0.25f, 0.75f), V::kFrc);
    vname(vector(V::kTrunc, {1.75f, -1.75f}, {}, {}, 1, -1), V::kTrunc);
    vname(vector(V::kFloor, {1.75f, -1.25f}, {}, {}, 1, -2), V::kFloor);
    vname(vector(V::kMad, {2, 3}, {4, -1}, {0.5f, 0.5f}, 8.5f, -2.5f), V::kMad);
    // The Xenos multiply rule: +0 times anything, infinity and NaN included, is +0 (whichever form the translator
    // writes it in for the driver: Features::zero_multiply_by_comparisons; test.ps1 runs these with both).
    const float kInf = std::numeric_limits<float>::infinity(), kNaN = std::numeric_limits<float>::quiet_NaN();
    auto zero_rule = [&](Case* k, V op, const char* what) {
      vname(k, op);
      k->unit += what;
    };
    zero_rule(vector(V::kMul, {0, kInf}, {kInf, 0}, {}, 0, 0), V::kMul, " 0 * inf");
    zero_rule(vector(V::kMul, {kNaN, 0}, {0, kNaN}, {}, 0, 0), V::kMul, " NaN * 0");
    zero_rule(vector(V::kMul, {-0.0f, 3}, {kInf, -2}, {}, 0, -6), V::kMul, " -0 * inf");
    zero_rule(vector(V::kMad, {0, kInf}, {kInf, 0}, {0.5f, -2}, 0.5f, -2), V::kMad, " 0 * inf + c");
    zero_rule(vector(V::kDp4, {0, 1, 0, 2}, {kInf, 3, kNaN, 4}, {}, 11, 11), V::kDp4, " 0 * inf terms");
    vname(vector(V::kCndEq, {0, 1}, {5, 5}, {7, 7}, 5, 7), V::kCndEq);
    vname(vector(V::kCndGe, {0, -1}, {5, 5}, {7, 7}, 5, 7), V::kCndGe);
    vname(vector(V::kCndGt, {0, 1}, {5, 5}, {7, 7}, 7, 5), V::kCndGt);
    vname(vector(V::kDp4, {1, 2, 3, 4}, {5, 6, 7, 8}, {}, 70, 70), V::kDp4);
    vname(vector(V::kDp3, {1, 2, 3, 4}, {5, 6, 7, 8}, {}, 38, 38), V::kDp3);
    vname(vector(V::kDp2Add, {1, 2, 3, 4}, {5, 6, 7, 8}, {0.5f, 9}, 17.5f, 17.5f), V::kDp2Add);
    vname(vector(V::kMax4, {1, 9, 3, 4}, {}, {}, 9, 9), V::kMax4);
    // cube r, s.zzxy, s.yxzz: x = T, y = S of the face of the major axis (z here, then x).
    auto cube = [&](float sx, float sy, float sz, float t_coord, float s_coord) {
      Case* k = vector(V::kCube, {sx, sy, sz, 0}, {sx, sy, sz, 0}, {}, t_coord, s_coord);
      k->alus[0].src1_swizzle = 2 | 1 << 2 | 2 << 4 | 2 << 6;  // zzxy
      k->alus[0].src2_swizzle = 1 | 3 << 2 | 0 << 4 | 3 << 6;  // yxzz
      vname(k, V::kCube);
    };
    cube(0.5f, 0.25f, 1, -0.25f, 0.5f);
    cube(-1, 0.5f, 0.25f, -0.5f, 0.25f);
    // setp_*_push: dest = 0 when src0.x == 0 and the comparison of src1.x holds, else src0.x + 1.
    vname(vector(V::kSetpEqPush, {0, 0, 0, 0}, {0, 0, 0, 0}, {}, 0, 0), V::kSetpEqPush);
    vname(vector(V::kSetpNePush, {2, 0, 0, 0}, {1, 0, 0, 0}, {}, 3, 3), V::kSetpNePush);
    vname(vector(V::kSetpGtPush, {0, 0, 0, 0}, {1, 0, 0, 0}, {}, 0, 0), V::kSetpGtPush);
    vname(vector(V::kSetpGePush, {0, 0, 0, 0}, {-1, 0, 0, 0}, {}, 1, 1), V::kSetpGePush);
    // kill_*: any component comparing true discards the pixel; none, dest = 0.
    vname(vector(V::kKillEq, {1, 2, 3, 4}, {9, 2, 9, 9}, {}, kKilled, kKilled), V::kKillEq);
    vname(vector(V::kKillGt, {1, 2, 3, 4}, {1, 2, 3, 4}, {}, 0, 0), V::kKillGt);
    vname(vector(V::kKillGe, {1, 2, 3, 4}, {1, 9, 9, 9}, {}, kKilled, kKilled), V::kKillGe);
    vname(vector(V::kKillNe, {1, 2, 3, 4}, {1, 2, 3, 4}, {}, 0, 0), V::kKillNe);
    vname(vector(V::kDst, {9, 2, 3, 9}, {9, 5, 9, 7}, {}, 1, 10), V::kDst);
    vname(vector(V::kMaxA, {1.5f, 2}, {1, 3}, {}, 1.5f, 3), V::kMaxA);
    const char* snames[] = {"kAdds", "kAddsPrev", "kMuls", "kMulsPrev", "kMulsPrev2", "kMaxs", "kMins", "kSeqs",
                            "kSgts", "kSges", "kSnes", "kFrcs", "kTruncs", "kFloors", "kExp", "kLogc", "kLog",
                            "kRcpc", "kRcpf", "kRcp", "kRsqc", "kRsqf", "kRsq", "kMaxAs", "kMaxAsf", "kSubs",
                            "kSubsPrev", "kSetpEq", "kSetpNe", "kSetpGt", "kSetpGe", "kSetpInv", "kSetpPop",
                            "kSetpClr", "kSetpRstr", "kKillsEq", "kKillsGt", "kKillsGe", "kKillsNe", "kKillsOne",
                            "kSqrt", "", "kMulsc0", "kMulsc1", "kAddsc0", "kAddsc1", "kSubsc0", "kSubsc1", "kSin",
                            "kCos", "kRetainPrev"};
    auto sname = [&](Case* k, S op) { k->unit += snames[uint32_t(op)]; };
    sname(scalar(S::kAdds, 1.5f, 2.25f, 3.75f), S::kAdds);
    sname(scalar(S::kMuls, 1.5f, -2, -3), S::kMuls);
    {
      Case* k = scalar(S::kMuls, 0, std::numeric_limits<float>::infinity(), 0);  // the multiply rule, scalar unit
      sname(k, S::kMuls);
      k->unit += " 0 * inf";
    }
    sname(scalar(S::kMaxs, 1, 3, 3), S::kMaxs);
    sname(scalar(S::kMins, 1, 3, 1), S::kMins);
    sname(scalar(S::kSeqs, 0, 5, 1), S::kSeqs);
    sname(scalar(S::kSgts, 0.5f, 0, 1), S::kSgts);
    sname(scalar(S::kSges, -0.5f, 0, 0), S::kSges);
    sname(scalar(S::kSnes, 0, 5, 0), S::kSnes);
    sname(scalar(S::kFrcs, -1.25f, 0, 0.75f), S::kFrcs);
    sname(scalar(S::kTruncs, -1.75f, 0, -1), S::kTruncs);
    sname(scalar(S::kFloors, -1.25f, 0, -2), S::kFloors);
    sname(scalar(S::kExp, 3, 0, 8, 1e-5f), S::kExp);
    sname(scalar(S::kLogc, 0, 0, -kMaxFloat), S::kLogc);
    sname(scalar(S::kLog, 8, 0, 3, 1e-5f), S::kLog);
    sname(scalar(S::kRcpc, 0, 0, kMaxFloat), S::kRcpc);
    sname(scalar(S::kRcpf, 0, 0, 0), S::kRcpf);
    sname(scalar(S::kRcp, 4, 0, 0.25f, 1e-6f), S::kRcp);
    sname(scalar(S::kRsqc, 0, 0, kMaxFloat), S::kRsqc);
    sname(scalar(S::kRsqf, 0, 0, 0), S::kRsqf);
    sname(scalar(S::kRsq, 4, 0, 0.5f, 1e-6f), S::kRsq);
    sname(scalar(S::kMaxAs, 5, 3, 5), S::kMaxAs);
    sname(scalar(S::kMaxAsf, 2, 7, 7), S::kMaxAsf);
    sname(scalar(S::kSubs, 5, 2, 3), S::kSubs);
    sname(scalar(S::kSetpEq, 0, 0, 0), S::kSetpEq);
    sname(scalar(S::kSetpNe, 0, 0, 1), S::kSetpNe);
    sname(scalar(S::kSetpGt, 2, 0, 0), S::kSetpGt);
    sname(scalar(S::kSetpGe, -2, 0, 1), S::kSetpGe);
    sname(scalar(S::kSetpInv, 3, 0, 3), S::kSetpInv);
    sname(scalar(S::kSetpPop, 3, 0, 2), S::kSetpPop);
    sname(scalar(S::kSetpClr, 3, 0, kMaxFloat), S::kSetpClr);
    sname(scalar(S::kSetpRstr, 3, 0, 3), S::kSetpRstr);
    sname(scalar(S::kKillsEq, 0, 0, kKilled), S::kKillsEq);
    sname(scalar(S::kKillsGt, 0, 0, 0), S::kKillsGt);
    sname(scalar(S::kKillsGe, 0, 0, kKilled), S::kKillsGe);
    sname(scalar(S::kKillsNe, 0, 0, 0), S::kKillsNe);
    sname(scalar(S::kKillsOne, 1, 0, kKilled), S::kKillsOne);
    sname(scalar(S::kSqrt, 9, 0, 3, 1e-6f), S::kSqrt);
    sname(scalar(S::kSin, 1.57079633f, 0, 1, 1e-4f), S::kSin);
    sname(scalar(S::kCos, 0, 0, 1, 1e-4f), S::kCos);
    sname(previous(S::kAddsPrev, 1, 2, 0.5f, 0, 3.5f), S::kAddsPrev);
    sname(previous(S::kMulsPrev, 1, 2, 4, 0, 12), S::kMulsPrev);
    sname(previous(S::kSubsPrev, 1, 2, 10, 0, 7), S::kSubsPrev);
    sname(previous(S::kMulsPrev2, 1, 2, 4, 1, 12), S::kMulsPrev2);
    sname(previous(S::kRetainPrev, 1, 2, 0, 0, 3), S::kRetainPrev);
    // Constant-scalar operations: both opcode numbers of each pair (the low bit chooses the temp register).
    for (uint32_t temp : {0u, 1u}) {
      sname(constant(S::kMulsc0, temp, 3, 4, 12), S(uint32_t(S::kMulsc0) | temp));
      sname(constant(S::kAddsc0, temp, 3, 4, 7), S(uint32_t(S::kAddsc0) | temp));
      sname(constant(S::kSubsc0, temp, 3, 4, -1), S(uint32_t(S::kSubsc0) | temp));
    }

    // Control flow: r1 = c0 (A), the flow under test may add c1 to it (B), then oC0 = r1 (C); E exports c1 instead,
    // P sets the predicate from c2.w == 0. c0 = (1, 2), c1 = (10, 20): (1, 2) when B is skipped, (11, 22) when it
    // runs once.
    {
      using O = uc::ControlFlowOpcode;
      t::Alu a, b, c, e, p;
      a.vector_mask = 0b1111, a.dest = 1, a.src1 = c0, a.src2 = c0;
      b.vector = V::kAdd, b.vector_mask = 0b1111, b.dest = 1, b.src1 = {1, true}, b.src2 = c1;
      c.vector_mask = 0b0011, c.dest = kColor0, c.is_export = true, c.src1 = c.src2 = {1, true};
      e.vector_mask = 0b0011, e.dest = kColor0, e.is_export = true, e.src1 = e.src2 = c1;
      p.scalar = S::kSetpEq, p.src3 = c2, p.dest = 2, p.scalar_dest = 2;
      // Instruction slots after four control flow pairs: A 4, P 5, B 6, C 7, E 8.
      constexpr uint32_t kA = 4, kB = 6, kC = 7, kE = 8;
      std::vector<uint32_t> body;
      for (const t::Alu* alu : {&a, &p, &b, &c, &e}) t::PushAlu(body, *alu);
      auto flow = [&](const char* unit, std::vector<t::Cf> cf, uint32_t bools, uint32_t loop0, float p_source, float x,
                      float y) {
        cf.insert(cf.begin(), t::CfAlloc(uc::AllocType::kPsColors, 0));
        while (cf.size() < 8) cf.push_back(t::CfNop());
        Case k{std::string("shader control flow:") + unit, {}, {}, x, y, 0.0f};
        k.ps = t::BuildCfShader(cf, body);
        k.bools = bools, k.loop0 = loop0;
        k.c[0][0] = 1, k.c[0][1] = 2, k.c[1][0] = 10, k.c[1][1] = 20, k.c[2][3] = p_source;
        cases.push_back(k);
      };
      const t::Cf exec_a = t::CfExec(O::kExec, kA, 1, 0), exec_ap = t::CfExec(O::kExec, kA, 2, 0),
                  exec_b = t::CfExec(O::kExec, kB, 1, 0), end_c = t::CfExec(O::kExecEnd, kC, 1, 0);
      flow("kNop", {t::CfNop(), exec_a, end_c}, 0, 0, 1, 1, 2);
      for (bool taken : {true, false}) {
        const float x = taken ? 11 : 1, y = taken ? 22 : 2, ex = taken ? 10 : 1, ey = taken ? 20 : 2;
        flow("kCondExec", {exec_a, t::CfCondExec(O::kCondExec, kB, 1, 0, 3, true), end_c}, taken ? 8 : 0, 0, 1, x, y);
        flow("kCondExecEnd", {exec_a, t::CfCondExec(O::kCondExecEnd, kE, 1, 0, 3, true), end_c}, taken ? 8 : 0, 0, 1,
             ex, ey);
        flow("kCondExecPredClean", {exec_a, t::CfCondExec(O::kCondExecPredClean, kB, 1, 0, 3, true), end_c},
             taken ? 8 : 0, 0, 1, x, y);
        flow("kCondExecPredCleanEnd", {exec_a, t::CfCondExec(O::kCondExecPredCleanEnd, kE, 1, 0, 3, true), end_c},
             taken ? 8 : 0, 0, 1, ex, ey);
        // The predicate: p0 = (c2.w == 0).
        flow("kCondExecPred", {exec_ap, t::CfCondExecPred(O::kCondExecPred, kB, 1, 0, true), end_c}, 0, 0,
             taken ? 0.0f : 5.0f, x, y);
        flow("kCondExecPredEnd", {exec_ap, t::CfCondExecPred(O::kCondExecPredEnd, kE, 1, 0, true), end_c}, 0, 0,
             taken ? 0.0f : 5.0f, ex, ey);
        // A call to B (control flow 4) and its return, unconditional or on bool 3; C after it.
        for (const char* unit : {"kCondCall", "kReturn"}) {
          flow(unit, {exec_a, t::CfBranch(O::kCondCall, 4, taken, 3, true), end_c, exec_b, t::CfReturn()}, 0, 0, 1,
               taken ? 11 : 1, taken ? 22 : 2);
        }
        // A jump over B: unconditional (B skipped) or on bool 3 being set (clear here: B runs).
        flow("kCondJmp", {exec_a, t::CfBranch(O::kCondJmp, 4, taken, 3, true), exec_b, end_c}, 0, 0, 1,
             taken ? 1 : 11, taken ? 2 : 22);
        // If p0 then B twice, else B once: a predicated jump to the else, an unconditional one at the end of the
        // then past it (the two jumps' ranges cross).
        flow(taken ? "kCondJmp, if/else, else" : "kCondJmp, if/else, then",
             {exec_ap, t::CfPredicatedBranch(O::kCondJmp, 5, true), exec_b, t::CfBranch(O::kCondJmp, 7, true), exec_b,
              exec_b, end_c},
             0, 0, taken ? 0.0f : 5.0f, taken ? 21 : 11, taken ? 42 : 22);
        // On p0, a jump over a shader end: C exports r1 = c0; without, E exports c1 and the shader ends there.
        flow(taken ? "kCondJmp, over a shader end, taken" : "kCondJmp, over a shader end, not taken",
             {exec_ap, t::CfPredicatedBranch(O::kCondJmp, 4, true), t::CfExec(O::kExecEnd, kE, 1, 0), end_c}, 0, 0,
             taken ? 0.0f : 5.0f, taken ? 1 : 10, taken ? 2 : 20);
      }
      // Nested: on bool 3 a jump past both Bs; inside, on p0 a jump over the first: B runs 0, 1 or 2 times.
      for (bool outer : {true, false}) {
        for (bool inner : {true, false}) {
          const float n = outer ? 0.0f : inner ? 1.0f : 2.0f;
          flow((std::string("kCondJmp, nested, outer ") + (outer ? "taken" : "not taken") + ", inner " +
                (inner ? "taken" : "not taken")).c_str(),
               {exec_ap, t::CfBranch(O::kCondJmp, 6, false, 3, true), t::CfPredicatedBranch(O::kCondJmp, 5, true),
                exec_b, exec_b, end_c},
               outer ? 8 : 0, 0, inner ? 0.0f : 5.0f, 1 + 10 * n, 2 + 20 * n);
        }
      }
      // A loop of B, three iterations (loop constant 0: count 3, start 0, step 1): r1 = c0 + 3 c1. The loop start
      // jumps past its end (control flow 5) when the count is 0; the end back to the body (control flow 3).
      for (const char* unit : {"kLoopStart", "kLoopEnd"}) {
        flow(unit, {exec_a, t::CfLoopStart(5, 0), exec_b, t::CfLoopEnd(3, 0), end_c}, 0, 3u | 0u << 8 | 1u << 16, 1,
             31, 62);
      }
      // A count of 0 skips the body; a predicated break (on p0 = c2.w == 0) leaves after the first iteration when p0
      // is set and runs all three when it is not; a loop of three in a loop of three runs B nine times.
      flow("kLoopStart, count 0", {exec_a, t::CfLoopStart(5, 0), exec_b, t::CfLoopEnd(3, 0), end_c}, 0,
           0u | 0u << 8 | 1u << 16, 1, 1, 2);
      for (bool taken : {true, false}) {
        flow(taken ? "kLoopEnd, predicated break taken" : "kLoopEnd, predicated break not taken",
             {exec_ap, t::CfLoopStart(5, 0), exec_b, t::CfLoopEndPredicatedBreak(3, 0, true), end_c}, 0,
             3u | 0u << 8 | 1u << 16, taken ? 0.0f : 5.0f, taken ? 11 : 31, taken ? 22 : 62);
      }
      flow("kLoopStart, nested",
           {exec_a, t::CfLoopStart(7, 0), t::CfLoopStart(6, 0), exec_b, t::CfLoopEnd(4, 0), t::CfLoopEnd(3, 0), end_c},
           0, 3u | 0u << 8 | 1u << 16, 1, 91, 182);
      // kMarkVsFetchDone in a vertex shader between its fetch and its position export.
      {
        Case k{"shader control flow:kMarkVsFetchDone", {}, {}, 1, 2, 0.0f};
        t::Alu position;
        position.vector_mask = 0b1111, position.dest = uint32_t(uc::ExportRegister::kVSPosition), position.is_export = true;
        position.src1 = position.src2 = {1, true};
        std::vector<uint32_t> vs_body;
        t::PushVertexFetch(vs_body, 1, 0, 0, rex::graphics::xenos::VertexFormat::k_32_32_32_32_FLOAT, 4, 0);
        t::PushAlu(vs_body, position);
        k.vs = t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0), t::CfExec(O::kExec, 2, 1, 0b01),
                                 t::CfMarkVsFetchDone(), t::CfExec(O::kExecEnd, 3, 1, 0)},
                                vs_body);
        t::Alu export_c0;
        export_c0.vector_mask = 0b0011, export_c0.dest = kColor0, export_c0.is_export = true, export_c0.src1 = export_c0.src2 = c0;
        k.alus = {export_c0};
        k.c[0][0] = 1, k.c[0][1] = 2;
        cases.push_back(k);
      }
    }

    // The texture unit's queries and setters, on a full-target quad whose texcoords (u right, v down, 0 to 1) reach
    // the pixel shader in r0: a 128x128 texture with two levels (red, then green at 64x64) and a 32x32 one (four
    // coloured quadrants). Read at pixel (32, 32).
    {
      using F = uc::FetchOpcode;
      const uint32_t quad = kVertices + 0x400, mip_base = 0xA0000, mip_levels = 0xB0000, small = 0x50000;
      const float v[4][6] = {{-1, -1, 0, 1, 0, 1}, {1, -1, 0, 1, 1, 1}, {-1, 1, 0, 1, 0, 0}, {1, 1, 0, 1, 1, 0}};
      for (uint32_t i = 0; i < 4; ++i) {
        for (uint32_t c = 0; c < 6; ++c) SetBig(quad + 24 * i + 4 * c, Bits(v[i][c]));
      }
      for (uint32_t y = 0; y < 128; ++y) {
        for (uint32_t x = 0; x < 128; ++x) {
          SetBig(mip_base + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 128, 2)), Rgba(255, 0, 0, 255));
          if (x < 64 && y < 64) SetBig(mip_levels + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2)), Rgba(0, 255, 0, 255));
          if (x < 32 && y < 32) SetBig(small + y * 256 + x * 4, Rgba(x < 16 ? 255 : 0, y < 16 ? 255 : 0, 0, 255));
        }
      }
      // tf1: the two-level texture (tiled, point filters, levels 0-1), or the small one (linear, one level).
      auto bind = [&s, quad, mip_base, mip_levels, small](bool mipped) {
        s.Shader(0, t::BuildTexturedVertexShader());
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        if (mipped) {
          s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 4u << 22 | 1u << 31,
                 6u | 2u << 6 | mip_base, 127u | 127u << 13, 0x688u << 1, 1u << 6, 1u << 9 | mip_levels});
        } else {
          s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 1u << 22, 6u | 2u << 6 | small,
                 31u | 31u << 13, 0x688u << 1, 0, 1u << 9});
        }
      };
      t::Alu export_r1;
      export_r1.vector_mask = 0b0011, export_r1.dest = kColor0, export_r1.is_export = true;
      export_r1.src1 = export_r1.src2 = {1, true};
      t::Alu load_r2, load_r3;
      load_r2.vector_mask = 0b1111, load_r2.dest = 2, load_r2.src1 = load_r2.src2 = c0;
      load_r3.vector_mask = 0b1111, load_r3.dest = 3, load_r3.src1 = load_r3.src2 = c1;
      // `program`: the instructions in order, `fetches` a bit for each that is a fetch; then r1.xy exported.
      auto fetch_case = [&](const char* unit, bool mipped, std::vector<std::function<void(std::vector<uint32_t>&)>> program,
                            uint32_t fetches, std::initializer_list<float> c0_value, std::initializer_list<float> c1_value,
                            float x, float y, float tolerance) {
        std::vector<uint32_t> words;
        for (auto& push : program) push(words);
        t::PushAlu(words, export_r1);
        const uint32_t count = uint32_t(program.size()) + 1;
        uint32_t sequence = 0;
        for (uint32_t i = 0; i < count; ++i) sequence |= ((fetches >> i) & 1) << (2 * i);
        Case k{std::string("shader fetch:") + unit, {}, {}, x, y, tolerance};
        k.ps = t::BuildCfShader({t::CfAlloc(uc::AllocType::kPsColors, 0),
                                 t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, count, sequence)},
                                words);
        std::copy(c0_value.begin(), c0_value.end(), k.c[0]);
        std::copy(c1_value.begin(), c1_value.end(), k.c[1]);
        k.setup = [bind, mipped] { bind(mipped); };
        cases.push_back(k);
      };
      auto tex = [](t::Tex x) { return [x](std::vector<uint32_t>& w) { t::PushTex(w, x); }; };
      auto alu = [](t::Alu a) { return [a](std::vector<uint32_t>& w) { t::PushAlu(w, a); }; };
      constexpr uint32_t kXYKeep = 7u << 6 | 7u << 9;
      t::Tex gradients;
      gradients.opcode = F::kGetTextureGradients, gradients.src_swizzle = 0 | 1 << 2;
      fetch_case("kGetTextureGradients", false, {tex(gradients)}, 0b1, {}, {}, 1.0f / 64, 0, 1e-4f);  // ddx(u), ddy(u)
      gradients.dest_swizzle = 2 | 3 << 3 | kXYKeep;
      fetch_case("kGetTextureGradients", false, {tex(gradients)}, 0b1, {}, {}, 0, 1.0f / 64, 1e-4f);  // ddx(v), ddy(v)
      t::Tex lod;
      lod.opcode = F::kGetTextureComputedLod, lod.dest_swizzle = 0 | 0 << 3 | kXYKeep;
      fetch_case("kGetTextureComputedLod", true, {tex(lod)}, 0b1, {}, {}, 1, 1, 1e-2f);  // 128 texels over 64 pixels
      // setTexLOD r2.x, then a fetch at the register LOD (point mip filter): level 1 (green) or 0 (red).
      t::Tex set_lod, at_lod;
      set_lod.opcode = F::kSetTextureLod, set_lod.src = 2, set_lod.src_swizzle = 0;
      at_lod.computed_lod = false, at_lod.register_lod = true, at_lod.mip = 0;
      for (float level : {1.0f, 0.0f}) {
        fetch_case("kSetTextureLod", true, {alu(load_r2), tex(set_lod), tex(at_lod)}, 0b110, {level}, {},
                   level ? 0.0f : 1.0f, level ? 1.0f : 0.0f, 0.0f);
      }
      // setTexGradientsH r2.xyz, setTexGradientsV r3.xyz, then a fetch with the register gradients: two texels a
      // pixel (level 1, green) or half a texel (level 0, red).
      t::Tex set_h, set_v, at_gradients;
      set_h.opcode = F::kSetTextureGradientsHorz, set_h.src = 2;
      set_v.opcode = F::kSetTextureGradientsVert, set_v.src = 3;
      at_gradients.register_gradients = true, at_gradients.mip = 0;
      for (float texels : {2.0f, 0.5f}) {
        for (const char* unit : {"kSetTextureGradientsHorz", "kSetTextureGradientsVert"}) {
          fetch_case(unit, true, {alu(load_r2), alu(load_r3), tex(set_h), tex(set_v), tex(at_gradients)}, 0b11100,
                     {texels / 128, 0, 0}, {0, texels / 128, 0}, texels > 1 ? 0.0f : 1.0f, texels > 1 ? 1.0f : 0.0f,
                     0.0f);
        }
      }
      // Bilinear weights on the 32x32 texture magnified twice: D3D pixel centres are at integer coordinates, so pixel
      // 32 reads u = 0.5, texel coordinate 16 - 0.5: weights 0.5 (the translator adds a 1.5/1024 rounding offset).
      t::Tex weights;
      weights.opcode = F::kGetTextureWeights, weights.mag = weights.min = 1, weights.mip = 0;
      weights.dest_swizzle = 0 | 1 << 3 | kXYKeep;
      fetch_case("kGetTextureWeights", false, {tex(weights)}, 0b1, {}, {}, 0.5f, 0.5f, 1.0f / 256);
      // Border colour fraction, at coordinates c0.xy (in r2) on the 32x32 texture with X clamped to the border and Y
      // mirror-clamped to it: the share of the footprint outside the texture. Linear (texel coordinate u * 32 - 0.5):
      // inside 0; u = 0, half the left texel pair outside 0.5; v = 1, half the bottom pair 0.5; both 1 - 0.5 * 0.5;
      // v = 0 mirrors texel -1 onto texel 0, inside: 0. Point, u = -1/32: the one texel outside, 1. Both in x and y.
      t::Tex border;
      border.opcode = F::kGetTextureBorderColorFrac, border.src = 2, border.mag = border.min = 1, border.mip = 0;
      border.dest_swizzle = 0 | 0 << 3 | kXYKeep;
      auto border_bind = [&s, quad, small] {
        s.Shader(0, t::BuildTexturedVertexShader());
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 6u << 10 | 7u << 13 | 1u << 22, 6u | 2u << 6 | small,
               31u | 31u << 13, 0x688u << 1, 0, 1u << 9});
      };
      struct Border {
        float u, v, fraction;
        bool point;
      };
      for (const Border& b : {Border{0.5f, 0.5f, 0, false}, Border{0, 0.5f, 0.5f, false}, Border{0.5f, 1, 0.5f, false},
                              Border{0, 1, 0.75f, false}, Border{0.5f, 0, 0, false}, Border{-1.0f / 32, 0.5f, 1, true}}) {
        t::Tex at = border;
        if (b.point) at.mag = at.min = 0;
        fetch_case("kGetTextureBorderColorFrac", false, {alu(load_r2), tex(at)}, 0b10, {b.u, b.v}, {}, b.fraction,
                   b.fraction, 1.0f / 256);
        cases.back().setup = border_bind;
      }
    }

    // Vertex formats: a full-target quad whose vertices carry, after their float4 position, four dwords of an
    // attribute in the format under test (the same in every vertex, big-endian, swapped 8-in-32 by the fetch
    // constant); the vertex shader fetches it into interpolator 0, the pixel shader exports it. x and y, then z and
    // w through the fetch's destination swizzle. Components the format lacks read 0 (a title's shader asks for 1
    // through the swizzle, which the XNA compiler emits as the constant-1 selector).
    {
      using VF = rex::graphics::xenos::VertexFormat;
      const uint32_t buffer = kVertices + 0x800;
      const char* names[64] = {};
      names[6] = "k_8_8_8_8", names[7] = "k_2_10_10_10", names[16] = "k_10_11_11", names[17] = "k_11_11_10",
      names[25] = "k_16_16", names[26] = "k_16_16_16_16", names[31] = "k_16_16_FLOAT", names[32] = "k_16_16_16_16_FLOAT",
      names[33] = "k_32", names[34] = "k_32_32", names[35] = "k_32_32_32_32", names[36] = "k_32_FLOAT",
      names[37] = "k_32_32_FLOAT", names[38] = "k_32_32_32_32_FLOAT", names[57] = "k_32_32_32_FLOAT";
      t::Alu export_r0;
      export_r0.vector_mask = 0b0011, export_r0.dest = kColor0, export_r0.is_export = true;
      export_r0.src1 = export_r0.src2 = {0, true};
      auto vertex_case = [&](VF format, bool is_signed, bool is_integer, int32_t exp_adjust,
                             std::array<uint32_t, 4> attribute, std::array<float, 4> expected, float tolerance) {
        for (bool zw : {false, true}) {
          t::VertexFetch position, value;
          position.stride_dwords = value.stride_dwords = 8;
          value.dest = 2, value.format = format, value.offset_dwords = 4, value.exp_adjust = exp_adjust;
          value.is_signed = is_signed, value.is_integer = is_integer;
          if (zw) value.dest_swizzle = 2 | 3 << 3 | 7 << 6 | 7 << 9;
          std::vector<uint32_t> words;
          t::PushVertexFetch(words, position);
          t::PushVertexFetch(words, value);
          t::Alu out_position, out_value;
          out_position.vector_mask = out_value.vector_mask = 0b1111;
          out_position.is_export = out_value.is_export = true;
          out_position.dest = uint32_t(uc::ExportRegister::kVSPosition);
          out_value.dest = uint32_t(uc::ExportRegister::kVSInterpolator0);
          out_position.src1 = out_position.src2 = {1, true};
          out_value.src1 = out_value.src2 = {2, true};
          t::PushAlu(words, out_position);
          t::PushAlu(words, out_value);
          Case k{std::string("vertex formats:") + names[uint32_t(format)], {export_r0}, {},
                 expected[zw ? 2 : 0], expected[zw ? 3 : 1], tolerance};
          k.vs = t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0),
                                   t::CfExec(uc::ControlFlowOpcode::kExec, 2, 3, 0b000101),
                                   t::CfAlloc(uc::AllocType::kVsInterpolators, 0),
                                   t::CfExec(uc::ControlFlowOpcode::kExecEnd, 5, 1, 0)},
                                  words);
          k.setup = [&s, buffer, attribute] {
            const float corners[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
            for (uint32_t i = 0; i < 4; ++i) {
              const float position[4] = {corners[i][0], corners[i][1], 0.5f, 1};
              for (uint32_t c = 0; c < 4; ++c) SetBig(buffer + 32 * i + 4 * c, Bits(position[c]));
              for (uint32_t c = 0; c < 4; ++c) SetBig(buffer + 32 * i + 16 + 4 * c, attribute[c]);
            }
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, buffer | 3, 2u | 32u << 2});
          };
          cases.push_back(k);
        }
      };
      // Half floats: 0.5 = 0x3800, -2 = 0xC000, 1024 = 0x6400, 0.125 = 0x3000.
      const float u8 = 1.0f / 255, s8 = 1.0f / 127;
      vertex_case(VF::k_8_8_8_8, false, false, 0, {0x80C04020}, {32 * u8, 64 * u8, 192 * u8, 128 * u8}, 1e-6f);
      vertex_case(VF::k_8_8_8_8, true, false, 0, {0x7FC0E020}, {32 * s8, -32 * s8, -64 * s8, 1}, 1e-6f);
      vertex_case(VF::k_8_8_8_8, false, true, 0, {0x80C04020}, {32, 64, 192, 128}, 0.0f);
      vertex_case(VF::k_2_10_10_10, false, false, 0, {100u | 1000u << 10 | 512u << 20 | 3u << 30},
                  {100.0f / 1023, 1000.0f / 1023, 512.0f / 1023, 1}, 1e-6f);
      vertex_case(VF::k_10_11_11, false, false, 0, {1000u | 2000u << 11 | 500u << 22},
                  {1000.0f / 2047, 2000.0f / 2047, 500.0f / 1023, 0}, 1e-6f);
      vertex_case(VF::k_11_11_10, false, false, 0, {500u | 1000u << 10 | 2000u << 21},
                  {500.0f / 1023, 1000.0f / 2047, 2000.0f / 2047, 0}, 1e-6f);
      vertex_case(VF::k_16_16, false, false, 0, {0xC0004000}, {16384.0f / 65535, 49152.0f / 65535, 0, 0}, 1e-6f);
      vertex_case(VF::k_16_16, true, false, 0, {0xC0004000}, {16384.0f / 32767, -16384.0f / 32767, 0, 0}, 1e-6f);
      vertex_case(VF::k_16_16, false, true, -1, {0x00080004}, {2, 4, 0, 0}, 0.0f);  // integer, times 2^-1
      vertex_case(VF::k_16_16_16_16, false, true, 0, {1u | 2u << 16, 3u | 4u << 16}, {1, 2, 3, 4}, 0.0f);
      vertex_case(VF::k_16_16_FLOAT, false, false, 0, {0xC0003800}, {0.5f, -2, 0, 0}, 0.0f);
      vertex_case(VF::k_16_16_16_16_FLOAT, false, false, 0, {0xC0003800, 0x30006400},
                  {0.5f, -2, 1024, 0.125f}, 0.0f);
      vertex_case(VF::k_32, false, true, 0, {1234}, {1234, 0, 0, 0}, 0.0f);
      vertex_case(VF::k_32_32, true, true, 0, {uint32_t(-5), 7}, {-5, 7, 0, 0}, 0.0f);
      vertex_case(VF::k_32_32_32_32, false, true, 0, {1, 2, 3, 4}, {1, 2, 3, 4}, 0.0f);
      vertex_case(VF::k_32_FLOAT, false, false, 0, {Bits(2.5f)}, {2.5f, 0, 0, 0}, 0.0f);
      vertex_case(VF::k_32_32_FLOAT, false, false, 0, {Bits(2.5f), Bits(-3)}, {2.5f, -3, 0, 0}, 0.0f);
      vertex_case(VF::k_32_32_32_FLOAT, false, false, 0, {Bits(1.5f), Bits(2.5f), Bits(3.5f)}, {1.5f, 2.5f, 3.5f, 0}, 0.0f);
      vertex_case(VF::k_32_32_32_32_FLOAT, false, false, 0, {Bits(1), Bits(-2), Bits(3), Bits(-4)}, {1, -2, 3, -4}, 0.0f);
      // One register from three k_32_FLOAT fetches, each writing one component and keeping the others (destination
      // swizzle 7), the last writing w one: (1.5, 2.5, 3.5, 1), read as xy then as zw.
      for (bool zw : {false, true}) {
        t::VertexFetch position;
        position.stride_dwords = 8;
        std::vector<uint32_t> words;
        t::PushVertexFetch(words, position);
        const uint32_t swizzles[3] = {0 | 7 << 3 | 7 << 6 | 7 << 9, 7 | 0 << 3 | 7 << 6 | 7 << 9, 7 | 7 << 3 | 0 << 6 | 5 << 9};
        for (uint32_t c = 0; c < 3; ++c) {
          t::VertexFetch value;
          value.dest = 2, value.format = VF::k_32_FLOAT, value.stride_dwords = 8, value.offset_dwords = int32_t(4 + c);
          value.dest_swizzle = swizzles[c];
          t::PushVertexFetch(words, value);
        }
        t::Alu out_position, out_value;
        out_position.vector_mask = out_value.vector_mask = 0b1111;
        out_position.is_export = out_value.is_export = true;
        out_position.dest = uint32_t(uc::ExportRegister::kVSPosition);
        out_value.dest = uint32_t(uc::ExportRegister::kVSInterpolator0);
        out_position.src1 = out_position.src2 = {1, true};
        out_value.src1 = out_value.src2 = {2, true};
        if (zw) out_value.src1_swizzle = out_value.src2_swizzle = 2 | 2 << 2 | 2 << 4 | 2 << 6;
        t::PushAlu(words, out_position);
        t::PushAlu(words, out_value);
        Case k{"vertex formats:k_32_FLOAT x3 kept", {export_r0}, {}, zw ? 3.5f : 1.5f, zw ? 1.0f : 2.5f, 0.0f};
        k.vs = t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0),
                                 t::CfExec(uc::ControlFlowOpcode::kExec, 2, 5, 0b01010101),
                                 t::CfAlloc(uc::AllocType::kVsInterpolators, 0),
                                 t::CfExec(uc::ControlFlowOpcode::kExecEnd, 7, 1, 0)},
                                words);
        k.setup = [&s, buffer] {
          const float corners[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
          for (uint32_t i = 0; i < 4; ++i) {
            const float position[4] = {corners[i][0], corners[i][1], 0.5f, 1};
            const float value[4] = {1.5f, 2.5f, 3.5f, 9};
            for (uint32_t c = 0; c < 4; ++c) SetBig(buffer + 32 * i + 4 * c, Bits(position[c]));
            for (uint32_t c = 0; c < 4; ++c) SetBig(buffer + 32 * i + 16 + 4 * c, Bits(value[c]));
          }
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, buffer | 3, 2u | 32u << 2});
        };
        cases.push_back(k);
      }
    }

    // Texture formats: a 4x4 texture of one texel (or one block) value in the format under test, linear, at its own
    // address, its texels stored as the title does (big-endian units of `swap` bytes, undone by the fetch constant's
    // endian mode); sampled with point filtering by the textured quad, x and y then z and w of the fetch exported.
    // The fetch constant's swizzle (3 bits a component: 0-3, 4 zero, 5 one) fills what the format lacks.
    {
      const uint32_t quad = kVertices + 0x400;
      const float v[4][6] = {{-1, -1, 0, 1, 0, 1}, {1, -1, 0, 1, 1, 1}, {-1, 1, 0, 1, 0, 0}, {1, 1, 0, 1, 1, 0}};
      for (uint32_t i = 0; i < 4; ++i) {
        for (uint32_t c = 0; c < 6; ++c) SetBig(quad + 24 * i + 4 * c, Bits(v[i][c]));
      }
      const char* names[64] = {};
      names[2] = "k_8", names[3] = "k_1_5_5_5", names[4] = "k_5_6_5", names[6] = "k_8_8_8_8", names[7] = "k_2_10_10_10",
      names[8] = "k_8_A", names[10] = "k_8_8", names[15] = "k_4_4_4_4", names[5] = "k_6_5_5", names[27] = "k_16_EXPAND",
      names[28] = "k_16_16_EXPAND", names[29] = "k_16_16_16_16_EXPAND", names[58] = "k_DXT3A", names[60] = "k_CTX1",
      names[11] = "k_Cr_Y1_Cb_Y0_REP", names[12] = "k_Y1_Cr_Y0_Cb_REP",
      names[18] = "k_DXT1", names[19] = "k_DXT2_3", names[20] = "k_DXT4_5", names[23] = "k_24_8_FLOAT", names[24] = "k_16",
      names[25] = "k_16_16", names[26] = "k_16_16_16_16", names[30] = "k_16_FLOAT", names[31] = "k_16_16_FLOAT",
      names[32] = "k_16_16_16_16_FLOAT", names[36] = "k_32_FLOAT", names[37] = "k_32_32_FLOAT",
      names[38] = "k_32_32_32_32_FLOAT", names[49] = "k_DXN", names[50] = "k_8_8_8_8_AS_16_16_16_16", names[51] = "k_DXT1_AS_16_16_16_16",
      names[52] = "k_DXT2_3_AS_16_16_16_16", names[53] = "k_DXT4_5_AS_16_16_16_16", names[54] = "k_2_10_10_10_AS_16_16_16_16",
      names[59] = "k_DXT5A", names[16] = "k_10_11_11", names[17] = "k_11_11_10", names[55] = "k_10_11_11_AS_16_16_16_16",
      names[56] = "k_11_11_10_AS_16_16_16_16", names[61] = "k_DXT3A_AS_1_1_1_1";
      t::Tex fetch;
      fetch.mag = fetch.min = 0, fetch.mip = 0;
      t::Alu out_xy, out_zw;
      out_xy.vector_mask = out_zw.vector_mask = 0b0011, out_xy.dest = out_zw.dest = kColor0;
      out_xy.is_export = out_zw.is_export = true;
      out_xy.src1 = out_xy.src2 = out_zw.src1 = out_zw.src2 = {1, true};
      out_zw.src1_swizzle = out_zw.src2_swizzle = 2 | 2 << 2;  // x <- z, y <- w
      uint32_t address = 0x100000;
      // `unit`: the host bytes of one texel or block; `block`: 1 or 4 texels; `swap`: 2 (8-in-16) or 4 (8-in-32).
      // `data_dimension` 1 (2D or stacked) or 2 (3D, one slice): with `stacked_fetch`, fetched as k3DOrStacked.
      auto texture_case = [&](uint32_t format, std::vector<uint8_t> unit, uint32_t block, uint32_t swap, uint32_t swizzle,
                              uint32_t signs, std::array<float, 4> expected, float tolerance, bool signs_both = false,
                              uint32_t data_dimension = 1, bool stacked_fetch = false) {
        const uint32_t base = address;
        address += 0x1000;
        // Rows of 32 texels (the pitch's unit): units of `unit` bytes, 32 / block of them a row, rows 256-byte aligned
        // (linear textures' pitch alignment).
        const uint32_t row_units = 32 / block, rows = 4 / block, unit_bytes = uint32_t(unit.size());
        const uint32_t row_bytes = (row_units * unit_bytes + 255) & ~255u;
        for (uint32_t r = 0; r < rows; ++r) {
          for (uint32_t u = 0; u < row_units; ++u) {
            const uint32_t at = base + r * row_bytes + u * unit_bytes;
            for (uint32_t b = 0; b < unit_bytes; ++b) g_memory[at + (b ^ (swap - 1))] = unit[b];
          }
        }
        const uint32_t endian = swap == 2 ? 1 : 2;
        for (bool zw : {false, true}) {
          std::vector<uint32_t> words;
          t::Tex case_fetch = fetch;
          if (stacked_fetch) case_fetch.dimension = rex::graphics::xenos::FetchOpDimension::k3DOrStacked;
          t::PushTex(words, case_fetch);
          t::PushAlu(words, zw ? out_zw : out_xy);
          std::string unit_name = std::string("texture formats:") + names[format];
          if (signs_both) {
            char suffix[64];
            std::snprintf(suffix, sizeof(suffix), " signs %02X swizzle %03X%s", signs, swizzle,
                          !stacked_fetch ? "" : data_dimension == 2 ? " 3D" : " stacked");
            unit_name = std::string("texture signs:") + names[format] + suffix;
          }
          Case k{unit_name, {}, {}, expected[zw ? 2 : 0], expected[zw ? 3 : 1], tolerance};
          k.signs_both = signs_both;
          k.ps = t::BuildCfShader({t::CfAlloc(uc::AllocType::kPsColors, 0),
                                   t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 2, 0b01)},
                                  words);
          const uint32_t size = data_dimension == 2 ? 3u | 3u << 11 : 3u | 3u << 13;
          k.setup = [&s, quad, base, format, endian, swizzle, signs, size, data_dimension] {
            s.Shader(0, t::BuildTexturedVertexShader());
            s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
            s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | signs << 2 | 2u << 10 | 2u << 13 | 1u << 22,
                   format | endian << 6 | base, size, swizzle << 1, 0, data_dimension << 9});
          };
          cases.push_back(k);
        }
      };
      auto sw = [](uint32_t x, uint32_t y, uint32_t z, uint32_t w) { return x | y << 3 | z << 6 | w << 9; };
      const uint32_t rgba = sw(0, 1, 2, 3), r001 = sw(0, 4, 4, 5), rg01 = sw(0, 1, 4, 5), rgb1 = sw(0, 1, 2, 5);
      auto le16 = [](std::initializer_list<uint16_t> values) {
        std::vector<uint8_t> out;
        for (uint16_t v : values) out.push_back(uint8_t(v)), out.push_back(uint8_t(v >> 8));
        return out;
      };
      auto le32 = [](std::initializer_list<uint32_t> values) {
        std::vector<uint8_t> out;
        for (uint32_t v : values) {
          for (uint32_t b = 0; b < 4; ++b) out.push_back(uint8_t(v >> (8 * b)));
        }
        return out;
      };
      // 5-bit components reach the sampler through 8 bits (bit replication: 16/31 reads 132/255).
      const float u8 = 1.0f / 255, u16 = 1.0f / 65535, kUnorm8 = 1.0f / 1024, kUnorm5 = 1.0f / 256, kUnorm16 = 1e-4f;
      for (uint32_t format : {2u, 8u}) {
        texture_case(format, {0x80, 0x80, 0x80, 0x80}, 1, 4, r001, 0, {128 * u8, 0, 0, 1}, kUnorm8);
      }
      texture_case(10, {0x40, 0xC0}, 1, 2, rg01, 0, {64 * u8, 192 * u8, 0, 1}, kUnorm8);
      texture_case(4, le16({uint16_t(31 | 0 << 5 | 16 << 11)}), 1, 2, rgb1, 0, {1, 0, 16.0f / 31, 1}, kUnorm5);
      texture_case(3, le16({uint16_t(31 | 16 << 5 | 0 << 10 | 1 << 15)}), 1, 2, rgba, 0, {1, 16.0f / 31, 0, 1}, kUnorm5);
      texture_case(15, le16({uint16_t(0xF | 0x8 << 4 | 0x4 << 8)}), 1, 2, rgba, 0, {1, 8.0f / 15, 4.0f / 15, 0}, kUnorm8);
      for (uint32_t format : {6u, 50u}) {
        texture_case(format, {0x40, 0x80, 0xC0, 0xFF}, 1, 4, rgba, 0, {64 * u8, 128 * u8, 192 * u8, 1}, kUnorm8);
      }
      for (uint32_t format : {7u, 54u}) {
        texture_case(format, le32({100u | 1000u << 10 | 512u << 20 | 3u << 30}), 1, 4, rgba, 0,
                     {100.0f / 1023, 1000.0f / 1023, 512.0f / 1023, 1}, kUnorm8);
      }
      for (uint32_t format : {24u}) {
        texture_case(format, le16({0x4000}), 1, 2, r001, 0, {16384 * u16, 0, 0, 1}, kUnorm16);
      }
      for (uint32_t format : {25u}) {
        texture_case(format, le16({0x4000, 0xC000}), 1, 2, rg01, 0, {16384 * u16, 49152 * u16, 0, 1}, kUnorm16);
      }
      // Signed x and y (fetch constant sign 1 each): the same bits as -1...1.
      texture_case(25, le16({0x4000, 0xC000}), 1, 2, rg01, 1 | 1 << 2, {16384.0f / 32767, -16384.0f / 32767, 0, 1}, kUnorm16);
      texture_case(26, le16({0x4000, 0xC000, 0xFFFF, 0}), 1, 2, rgba, 0, {16384 * u16, 49152 * u16, 1, 0}, kUnorm16);
      // Every sign (unsigned, signed, biased 2x - 1, gamma), alone and mixed per component, before and after a swizzle,
      // fetched as 2D, stacked and 3D: specialized per pipeline, the same bits as the signs read at run time.
      {
        const std::vector<uint8_t> texel = le16({0x4000, 0xC000, 0xFFFF, 0});
        const uint32_t wzyx = sw(3, 2, 1, 0), mixed = 0 | 1 << 2 | 2 << 4 | 3 << 6;
        const float snorm = 1.0f / 32767;
        texture_case(26, texel, 1, 2, rgba, 0x55, {16384 * snorm, -16384 * snorm, -1 * snorm, 0}, kUnorm16, true);
        texture_case(26, texel, 1, 2, rgba, 0xAA, {2 * 16384 * u16 - 1, 2 * 49152 * u16 - 1, 1, -1}, kUnorm16, true);
        texture_case(26, texel, 1, 2, rgba, 0xFF, {0.0f, 0.0f, 1, 0}, 1.0f, true);
        texture_case(26, texel, 1, 2, rgba, mixed, {16384 * u16, -16384 * snorm, 1, 0}, kUnorm16, true);
        texture_case(26, texel, 1, 2, wzyx, mixed, {0, 1, -16384 * snorm, 16384 * u16}, kUnorm16, true);
        for (uint32_t dimension : {1u, 2u}) {
          texture_case(26, texel, 1, 2, rgba, mixed, {16384 * u16, -16384 * snorm, 1, 0}, kUnorm16, true, dimension, true);
          texture_case(26, texel, 1, 2, rgba, 0x55, {16384 * snorm, -16384 * snorm, -1 * snorm, 0}, kUnorm16, true,
                       dimension, true);
        }
      }
      texture_case(30, le16({0x3800}), 1, 2, r001, 0, {0.5f, 0, 0, 1}, 0.0f);
      texture_case(31, le16({0x3800, 0xC000}), 1, 2, rg01, 0, {0.5f, -2, 0, 1}, 0.0f);
      texture_case(32, le16({0x3800, 0xC000, 0x6400, 0x3000}), 1, 2, rgba, 0, {0.5f, -2, 1024, 0.125f}, 0.0f);
      texture_case(36, le32({Bits(2.5f)}), 1, 4, r001, 0, {2.5f, 0, 0, 1}, 0.0f);
      texture_case(37, le32({Bits(2.5f), Bits(-3)}), 1, 4, rg01, 0, {2.5f, -3, 0, 1}, 0.0f);
      texture_case(38, le32({Bits(1), Bits(-2), Bits(3), Bits(-4)}), 1, 4, rgba, 0, {1, -2, 3, -4}, 0.0f);
      texture_case(23, le32({vk::FloatTo20e4(0.5f) << 8}), 1, 4, r001, 0, {0.5f, 0, 0, 1}, 1e-6f);
      // Blocks of 4x4 texels, both end points the same colour: red (DXT1), green (DXT2/3, alpha 15 of 15), blue
      // (DXT4/5, alpha end points 255); DXN 128 and 64 in red and green, DXT5A 192.
      const std::vector<uint8_t> red = le16({0xF800, 0xF800, 0, 0}), green = le16({0x07E0, 0x07E0, 0, 0}),
                                 blue = le16({0x001F, 0x001F, 0, 0});
      for (uint32_t format : {18u, 51u}) texture_case(format, red, 4, 2, rgba, 0, {1, 0, 0, 1}, kUnorm8);
      std::vector<uint8_t> dxt3(8, 0xFF);
      dxt3.insert(dxt3.end(), green.begin(), green.end());
      for (uint32_t format : {19u, 52u}) texture_case(format, dxt3, 4, 2, rgba, 0, {0, 1, 0, 1}, kUnorm8);
      std::vector<uint8_t> dxt5 = {0xFF, 0xFF, 0, 0, 0, 0, 0, 0};
      dxt5.insert(dxt5.end(), blue.begin(), blue.end());
      for (uint32_t format : {20u, 53u}) texture_case(format, dxt5, 4, 2, rgba, 0, {0, 0, 1, 1}, kUnorm8);
      texture_case(49, {0x80, 0x80, 0, 0, 0, 0, 0, 0, 0x40, 0x40, 0, 0, 0, 0, 0, 0}, 4, 2, rg01, 0, {128 * u8, 64 * u8, 0, 1},
                   kUnorm8);
      texture_case(59, {0xC0, 0xC0, 0, 0, 0, 0, 0, 0}, 4, 2, r001, 0, {192 * u8, 0, 0, 1}, kUnorm8);
      // 6:5:5: x 5 bits, y 5, z 6 (16/31 and 32/63 through 8 bits); DXT3A: every 4-bit alpha 8 (136/255); CTX1: both
      // end points (red 0x80, green 0x40); the EXPAND formats' bits as half floats.
      texture_case(5, le16({uint16_t(31 | 16 << 5 | 32 << 10)}), 1, 2, rgb1, 0, {1, 16.0f / 31, 32.0f / 63, 1}, kUnorm5);
      texture_case(58, std::vector<uint8_t>(8, 0x88), 4, 2, r001, 0, {136 * u8, 0, 0, 1}, kUnorm8);
      // DXT3A_AS_1_1_1_1: each texel's 4 bits as red (bit 3), green, blue, alpha (bit 0).
      texture_case(61, std::vector<uint8_t>(8, 0x88), 4, 2, rgba, 0, {1, 0, 0, 0}, 0.0f);
      texture_case(61, std::vector<uint8_t>(8, 0x44), 4, 2, rgba, 0, {0, 1, 0, 0}, 0.0f);
      texture_case(61, std::vector<uint8_t>(8, 0x22), 4, 2, rgba, 0, {0, 0, 1, 0}, 0.0f);
      texture_case(61, std::vector<uint8_t>(8, 0x11), 4, 2, rgba, 0, {0, 0, 0, 1}, 0.0f);
      texture_case(60, {0x40, 0x80, 0x40, 0x80, 0, 0, 0, 0}, 4, 2, rg01, 0, {128 * u8, 64 * u8, 0, 1}, kUnorm8);
      texture_case(27, le16({0x3800}), 1, 2, r001, 0, {0.5f, 0, 0, 1}, 0.0f);
      // 4:2:2 YUV (two texels a 32-bit block): Y0 0x40, Y1 0xC0, Cb 0x80, Cr 0x20 in each format's byte order; pixel
      // 32 reads texel 2, a block's first: (Cr, Y0, Cb).
      texture_case(11, {0x40, 0x80, 0xC0, 0x20}, 1, 4, rgb1, 0, {0x20 * u8, 0x40 * u8, 0x80 * u8, 1}, kUnorm8);
      texture_case(12, {0x80, 0x40, 0x20, 0xC0}, 1, 4, rgb1, 0, {0x20 * u8, 0x40 * u8, 0x80 * u8, 1}, kUnorm8);
      texture_case(28, le16({0x3800, 0xC000}), 1, 2, rg01, 0, {0.5f, -2, 0, 1}, 0.0f);
      texture_case(29, le16({0x3800, 0xC000, 0x6400, 0x3000}), 1, 2, rgba, 0, {0.5f, -2, 1024, 0.125f}, 0.0f);
      for (uint32_t format : {16u, 55u}) {
        texture_case(format, le32({1000u | 2000u << 11 | 500u << 22}), 1, 4, rgb1, 0, {1000.0f / 2047, 2000.0f / 2047, 500.0f / 1023, 1},
                     kUnorm16);
      }
      for (uint32_t format : {17u, 56u}) {
        texture_case(format, le32({500u | 1000u << 10 | 2000u << 21}), 1, 4, rgb1, 0, {500.0f / 1023, 1000.0f / 2047, 2000.0f / 2047, 1},
                     kUnorm16);
      }
    }

    // Vertex textures: the vertex shader fetches tf1 (a 4x4 texture of one 32-bit float pair) at c0.xy into
    // interpolator 0, which the pixel shader exports.
    {
      const uint32_t base = 0x1F0000;
      for (uint32_t i = 0; i < 16; ++i) {
        SetBig(base + (i / 4) * 256 + (i % 4) * 8, Bits(0.75f));
        SetBig(base + (i / 4) * 256 + (i % 4) * 8 + 4, Bits(-6));
      }
      std::vector<uint32_t> words;
      t::VertexFetch position;
      t::PushVertexFetch(words, position);
      t::Alu coords, out_position, out_value;
      coords.vector_mask = 0b1111, coords.dest = 3, coords.src1 = coords.src2 = c0;
      out_position.vector_mask = out_value.vector_mask = 0b1111, out_position.is_export = out_value.is_export = true;
      out_position.dest = uint32_t(uc::ExportRegister::kVSPosition), out_position.src1 = out_position.src2 = {1, true};
      out_value.dest = uint32_t(uc::ExportRegister::kVSInterpolator0), out_value.src1 = out_value.src2 = {2, true};
      t::PushAlu(words, coords);
      t::Tex vertex_fetch;
      vertex_fetch.dest = 2, vertex_fetch.src = 3, vertex_fetch.mag = vertex_fetch.min = 0, vertex_fetch.mip = 0;
      vertex_fetch.computed_lod = false;
      t::PushTex(words, vertex_fetch);
      t::PushAlu(words, out_position);
      t::PushAlu(words, out_value);
      t::Alu export_r0;
      export_r0.vector_mask = 0b0011, export_r0.dest = kColor0, export_r0.is_export = true;
      export_r0.src1 = export_r0.src2 = {0, true};
      Case k{"render features:vertex textures", {export_r0}, {}, 0.75f, -6, 0.0f};
      k.vs = t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0),
                               t::CfExec(uc::ControlFlowOpcode::kExec, 2, 4, 0b00010001),
                               t::CfAlloc(uc::AllocType::kVsInterpolators, 0),
                               t::CfExec(uc::ControlFlowOpcode::kExecEnd, 6, 1, 0)},
                              words);
      k.c[0][0] = 0.5f, k.c[0][1] = 0.5f;  // vertex shader c0 (float constant 0) set below, pixel c0 unused
      k.setup = [&s, base] {
        s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 0, Bits(0.5f), Bits(0.5f), 0, 0});
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 1u << 22, 37u | 2u << 6 | base,
               3u | 3u << 13, (0u | 1u << 3 | 4u << 6 | 5u << 9) << 1, 0, 1u << 9});
      };
      cases.push_back(k);
    }
    // Texture filtering: a 32x32 k_8_8_8_8 texture, its left half black and right half white, magnified twice with
    // linear filtering: pixel 32 reads texel coordinate 15.5 (D3D pixel centres), half of each half (point: one).
    for (uint32_t linear : {1u, 0u}) {
      const uint32_t base = 0x1E0000, quad = kVertices + 0x400;
      for (uint32_t y = 0; y < 32; ++y) {
        for (uint32_t x = 0; x < 32; ++x) SetBig(base + y * 256 + x * 4, x < 16 ? Rgba(0, 0, 0, 255) : Rgba(255, 255, 255, 255));
      }
      t::Tex filtered;
      filtered.mag = filtered.min = linear, filtered.mip = 0;
      t::Alu out;
      out.vector_mask = 0b0011, out.dest = kColor0, out.is_export = true, out.src1 = out.src2 = {1, true};
      std::vector<uint32_t> words;
      t::PushTex(words, filtered);
      t::PushAlu(words, out);
      Case k{"render features:texture filtering", {}, {}, linear ? 0.5f : 1.0f, linear ? 0.5f : 1.0f, 1.0f / 256};
      k.ps = t::BuildCfShader({t::CfAlloc(uc::AllocType::kPsColors, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 2, 0b01)},
                              words);
      k.setup = [&s, base, quad] {
        s.Shader(0, t::BuildTexturedVertexShader());
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 1u << 22, 6u | 2u << 6 | base,
               31u | 31u << 13, 0x688u << 1, 0, 1u << 9});
      };
      cases.push_back(k);
    }
    // Texture dimensions: k_32_32_FLOAT textures, linear, 4x4 a slice, each slice's texels (10 s + 1, 10 s + 2):
    // stacked layers (2D, depth 3; slices 4 KB-aligned) read with tfetch3D at normalized w; a 3D texture (depth 4;
    // z slices at the row pitch times 32 rows) likewise; a cube's six faces with tfetchCube at (1.5, 1.5, face).
    {
      using D = rex::graphics::xenos::FetchOpDimension;
      const uint32_t quad = kVertices + 0x400;
      auto fill = [](uint32_t base, uint32_t slices, uint32_t stride) {
        for (uint32_t z = 0; z < slices; ++z) {
          for (uint32_t i = 0; i < 16; ++i) {
            SetBig(base + z * stride + (i / 4) * 256 + (i % 4) * 8, Bits(10.0f * z + 1));
            SetBig(base + z * stride + (i / 4) * 256 + (i % 4) * 8 + 4, Bits(10.0f * z + 2));
          }
        }
      };
      // dimension_field: fetch constant word 5's (0 1D, 1 2D, 2 3D, 3 cube); size: word 2.
      auto dimension_case = [&](const char* unit, uint32_t base, uint32_t dimension_field, uint32_t size, D dimension,
                                std::array<float, 3> coords, float x, float y) {
        t::Alu load;
        load.vector_mask = 0b1111, load.dest = 2, load.src1 = load.src2 = c0;
        t::Tex fetch;
        fetch.src = 2, fetch.dimension = dimension, fetch.mag = fetch.min = 0, fetch.mip = 0;
        fetch.computed_lod = false;
        t::Alu out;
        out.vector_mask = 0b0011, out.dest = kColor0, out.is_export = true, out.src1 = out.src2 = {1, true};
        std::vector<uint32_t> words;
        t::PushAlu(words, load);
        t::PushTex(words, fetch);
        t::PushAlu(words, out);
        Case k{std::string("render features:") + unit, {}, {}, x, y, 0.0f};
        k.ps = t::BuildCfShader({t::CfAlloc(uc::AllocType::kPsColors, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 3, 0b0100)},
                                words);
        k.c[0][0] = coords[0], k.c[0][1] = coords[1], k.c[0][2] = coords[2];
        k.setup = [&s, quad, base, dimension_field, size] {
          s.Shader(0, t::BuildTexturedVertexShader());
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
          s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 16 | 1u << 22,
                 37u | 2u << 6 | base, size, (0u | 1u << 3 | 4u << 6 | 5u << 9) << 1, 0, dimension_field << 9});
        };
        cases.push_back(k);
      };
      fill(0x180000, 3, 8192);
      for (uint32_t layer : {2u, 0u}) {
        // Word 1's stacked bit (10) with the base.
        dimension_case("texture arrays", 0x180000 | 1u << 10, 1, 3u | 3u << 13 | 2u << 26, D::k3DOrStacked,
                       {0.5f, 0.5f, (layer + 0.5f) / 3}, 10.0f * layer + 1, 10.0f * layer + 2);
      }
      // The same without the stacked bit: one 2D texture (its stack depth ignored, as the reference does), layer 0
      // whatever w asks.
      dimension_case("2D textures with a stack depth, not stacked", 0x180000, 1, 3u | 3u << 13 | 2u << 26, D::k3DOrStacked,
                     {0.5f, 0.5f, 2.5f / 3}, 1, 2);
      // A 1D texture (word 5's dimension 0, word 2 its width - 1): one linear row of 8 texels (i + 1, i + 2), read
      // with tfetch1D at normalized x. Fable II's title screen (refused before).
      for (uint32_t i = 0; i < 8; ++i) {
        SetBig(0x1EC000 + i * 8, Bits(i + 1.0f));
        SetBig(0x1EC000 + i * 8 + 4, Bits(i + 2.0f));
      }
      for (uint32_t texel : {5u, 0u, 7u}) {
        dimension_case("textures (1D)", 0x1EC000, 0, 7u, D::k1D, {(texel + 0.5f) / 8, 0.5f, 0.0f}, texel + 1.0f, texel + 2.0f);
      }
      fill(0x190000, 4, 8192);
      for (uint32_t slice : {2u, 3u}) {
        dimension_case("textures (3D)", 0x190000, 2, 3u | 3u << 11 | 3u << 22, D::k3DOrStacked, {0.5f, 0.5f, (slice + 0.5f) / 4},
                       10.0f * slice + 1, 10.0f * slice + 2);
      }
      fill(0x1A0000, 6, 8192);
      for (uint32_t face : {4u, 1u}) {
        dimension_case("cube textures", 0x1A0000, 3, 3u | 3u << 13, D::kCube, {1.5f, 1.5f, float(face)}, 10.0f * face + 1,
                       10.0f * face + 2);
      }
      // 3D textures with mip levels, each level's z slices half the one above's: the level sampled alone (the fetch
      // constant's mip range from it to it), each texel (100 level + 10 z + 1, 100 level + 10 z + 2), at the places
      // the reference lays them out (texture_util::GetGuestTextureLayout). Linear 4x4x4: levels 1-2 from the mip
      // address, rows of 256 bytes, z slices every 32 rows, each level the base's depth (4) of slices aligned to
      // 4 KB (32 KB a level). Tiled 16x16x4 with packed mips: every level in the 32x32 tail tile (the base's at the
      // base address, the others at the mip address), at x 16, 8, 4 blocks for levels 0-2, then y 8 and 4 (levels 3
      // and 4), in the 3D tiling of a 32x32 tile. Split/Second's texture 11 (refused before).
      auto put = [](uint32_t address, uint32_t level, uint32_t z) {
        SetBig(address, Bits(100.0f * level + 10.0f * z + 1));
        SetBig(address + 4, Bits(100.0f * level + 10.0f * z + 2));
      };
      const uint32_t linear_base = 0x1D4000, linear_mips = 0x1B0000;
      for (uint32_t level = 0; level <= 2; ++level) {
        const uint32_t size = 4u >> level, start = level ? linear_mips + (level - 1) * 0x8000 : linear_base;
        for (uint32_t z = 0; z < size; ++z) {
          for (uint32_t y = 0; y < size; ++y) {
            for (uint32_t x = 0; x < size; ++x) put(start + z * 8192 + y * 256 + x * 8, level, z);
          }
        }
      }
      const uint32_t tiled_base = 0x1C4000, tiled_mips = 0x1E2000;
      const uint32_t tail_x[5] = {16, 8, 4, 0, 0}, tail_y[5] = {0, 0, 0, 8, 4};
      for (uint32_t level = 0; level <= 4; ++level) {
        const uint32_t size = 16u >> level, depth = std::max(4u >> level, 1u);
        for (uint32_t z = 0; z < depth; ++z) {
          for (uint32_t y = 0; y < size; ++y) {
            for (uint32_t x = 0; x < size; ++x) {
              put((level ? tiled_mips : tiled_base) +
                      uint32_t(vk::TiledOffset3D(int32_t(x + tail_x[level]), int32_t(y + tail_y[level]), int32_t(z), 32, 32, 3)),
                  level, z);
            }
          }
        }
      }
      auto mip_case = [&](const char* unit, uint32_t word0, uint32_t base, uint32_t mips, uint32_t size, uint32_t packed,
                          uint32_t level, uint32_t depth, uint32_t z) {
        t::Alu load;
        load.vector_mask = 0b1111, load.dest = 2, load.src1 = load.src2 = c0;
        t::Tex fetch;
        fetch.src = 2, fetch.dimension = D::k3DOrStacked, fetch.mag = fetch.min = 0, fetch.mip = 0;
        fetch.computed_lod = false;
        t::Alu out;
        out.vector_mask = 0b0011, out.dest = kColor0, out.is_export = true, out.src1 = out.src2 = {1, true};
        std::vector<uint32_t> words;
        t::PushAlu(words, load);
        t::PushTex(words, fetch);
        t::PushAlu(words, out);
        Case k{std::string("render features:") + unit, {}, {}, 100.0f * level + 10.0f * z + 1, 100.0f * level + 10.0f * z + 2,
               0.0f};
        k.ps = t::BuildCfShader({t::CfAlloc(uc::AllocType::kPsColors, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 3, 0b0100)},
                                words);
        k.c[0][0] = 0.5f, k.c[0][1] = 0.5f, k.c[0][2] = (z + 0.5f) / float(depth);
        k.setup = [&s, quad, word0, base, mips, size, packed, level] {
          s.Shader(0, t::BuildTexturedVertexShader());
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
          s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, word0, 37u | 2u << 6 | base, size,
                 (0u | 1u << 3 | 4u << 6 | 5u << 9) << 1, level << 2 | level << 6, 2u << 9 | packed << 11 | mips});
        };
        cases.push_back(k);
      };
      const uint32_t linear_word0 = 2u | 2u << 10 | 2u << 13 | 2u << 16 | 1u << 22;
      for (const auto& [level, z] : std::vector<std::pair<uint32_t, uint32_t>>{{1, 1}, {2, 0}, {0, 3}}) {
        mip_case("3D texture mip levels (linear)", linear_word0, linear_base, linear_mips, 3u | 3u << 11 | 3u << 22, 0, level,
                 4u >> level, z);
      }
      for (const auto& [level, z] : std::vector<std::pair<uint32_t, uint32_t>>{{0, 3}, {1, 1}, {2, 0}, {3, 0}, {4, 0}}) {
        mip_case("3D texture mip levels (tiled, packed)", linear_word0 | 1u << 31, tiled_base, tiled_mips, 15u | 15u << 11 | 3u << 22,
                 1, level, std::max(4u >> level, 1u), z);
      }
    }
    // Anisotropic filtering: a 128x32 linear k_8_8_8_8 texture with three levels (red, green, blue) over the 64x64
    // target: two texels a pixel across, half a texel down. Isotropically level 1 (green); with 4:1 anisotropy
    // (the fetch constant's aniso_filter 3) the longer axis is sampled four times and the level is 0 (red).
    for (uint32_t aniso : {0u, 3u}) {
      const uint32_t base = 0x1C0000, mips = 0x1D0000, quad = kVertices + 0x400;
      for (uint32_t i = 0; i < 32 * 128; ++i) SetBig(base + i * 4, Rgba(255, 0, 0, 255));
      for (uint32_t i = 0; i < 8192 / 4; ++i) SetBig(mips + i * 4, Rgba(0, 255, 0, 255));
      for (uint32_t i = 0; i < 8192 / 4; ++i) SetBig(mips + 8192 + i * 4, Rgba(0, 0, 255, 255));
      t::Tex fetch;
      fetch.mag = fetch.min = 1, fetch.mip = 0;
      t::Alu out;
      out.vector_mask = 0b0011, out.dest = kColor0, out.is_export = true, out.src1 = out.src2 = {1, true};
      std::vector<uint32_t> words;
      t::PushTex(words, fetch);
      t::PushAlu(words, out);
      Case k{"render features:anisotropic filtering", {}, {}, aniso ? 1.0f : 0.0f, aniso ? 0.0f : 1.0f, 1.0f / 256};
      k.ps = t::BuildCfShader({t::CfAlloc(uc::AllocType::kPsColors, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 2, 0b01)},
                              words);
      k.setup = [&s, base, mips, quad, aniso] {
        s.Shader(0, t::BuildTexturedVertexShader());
        s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 4u << 22, 6u | 2u << 6 | base,
               127u | 31u << 13, 0x688u << 1 | aniso << 25, 2u << 6, 1u << 9 | mips});
      };
      cases.push_back(k);
    }
    // Dynamic constant addressing: maxas sets a0 = 2 from c3.w, then the export reads c[a0 + 0] = c2.
    {
      t::Alu set_a0, read;
      set_a0.scalar = S::kMaxAs, set_a0.src3 = c3, set_a0.dest = 2, set_a0.scalar_dest = 2;
      read.vector_mask = 0b0011, read.dest = kColor0, read.is_export = true, read.src1 = read.src2 = c0;
      read.src1_constant_by_a0 = true;
      Case k{"render features:dynamic constant addressing", {set_a0, read}, {}, 5, 6, 0.0f};
      k.c[2][0] = 5, k.c[2][1] = 6, k.c[3][3] = 2, k.c[3][0] = 2;
      k.c[0][0] = -100, k.c[0][1] = -100;  // c0 itself: below anything c2 holds (max(c[a0], c0) = c2)
      cases.push_back(k);
    }
    // A relative constant outside the stage's 256 reads as zero (Xenia's interpreter, Direct3D past a constant buffer;
    // Xenos hardware not verified): a0 = -256
    // (maxas clamps there, a NaN too) reads before the block, which on AMD wrapped to 4 GB past the batch's constant
    // ring and lost the device (Mirror's Edge uncapped); a0 = 255 plus 1 reads past it, where the ring holds the
    // bool constants next (5.0's bits in the first word: what the unbounded read found). max(c[a0 + n], c0) = 0.
    for (const auto& [a0, n, name] : {std::tuple{-256.0f, 0u, "before"}, std::tuple{255.0f, 1u, "past"}}) {
      t::Alu set_a0, read;
      set_a0.scalar = S::kMaxAs, set_a0.src3 = c3, set_a0.dest = 2, set_a0.scalar_dest = 2;
      read.vector_mask = 0b0011, read.dest = kColor0, read.is_export = true, read.src1 = {n, false}, read.src2 = c0;
      read.src1_constant_by_a0 = true;
      Case k{std::string("render features:dynamic constant addressing ") + name + " the constants", {set_a0, read}, {}, 0, 0,
             0.0f};
      k.c[3][3] = a0, k.c[3][0] = a0;
      k.c[2][0] = 5, k.c[2][1] = 6;  // what an index wrapped into the block would find
      k.c[0][0] = -100, k.c[0][1] = -100;
      k.bools = 0x40A00000u;  // bools 0-31, unused by the shader: 5.0f's bits
      cases.push_back(k);
    }

    const float clear[4] = {kKilled, kKilled, 0, 0};
    std::vector<std::string> passed;
    for (const Case& k : cases) {
     std::vector<uint8_t> dynamic_bytes;
     for (const bool dynamic : k.signs_both ? std::vector<bool>{true, false} : std::vector<bool>{false}) {
      renderer.SetTextureSignsDynamic(dynamic);
      const uint32_t failed_before = renderer.stats().failed;
      CHECK(renderer.ClearColor(target, clear));
      s.Defaults();
      s.Reg(0x2001, 15u << 16 | 1536);  // RB_COLOR_INFO: k_32_32_FLOAT at tile 1536
      s.Shader(1, k.ps.empty() ? t::BuildAluPixelShader(k.alus) : k.ps);
      if (!k.vs.empty()) s.Shader(0, k.vs);
      s.Reg(0x4900, k.bools);  // SHADER_CONSTANT_BOOL_000_031
      s.Reg(0x4908, k.loop0);  // SHADER_CONSTANT_LOOP_00
      s.Put({Type3(pm4::SET_CONSTANT, 17), 0u << 16 | 1024});
      for (uint32_t i = 0; i < 16; ++i) s.Put(Bits(k.c[i / 4][i % 4]));
      s.Vertices(0);
      if (k.setup) k.setup();
      s.DrawAuto(kTriangleStrip, 4);
      if (!k.vs.empty() || k.setup) s.Shader(0, t::BuildFetchPositionShader());
      s.Run();
      std::vector<uint8_t> bytes;
      const bool read_back = renderer.ReadBack(target, kSize, kSize, bytes);
      CHECK(read_back);
      if (!read_back) stop_if_lost(k.unit);
      if (dynamic) {
        dynamic_bytes = bytes;
        continue;
      }
      if (k.signs_both && bytes != dynamic_bytes) {
        std::printf("gfx_render_tests: %s: specialized signs differ from the signs read at run time\n", k.unit.c_str());
        ++g_failures;
      }
      float got[2] = {};
      if (bytes.size() == size_t(kSize) * kSize * 8) std::memcpy(got, bytes.data() + (32 * kSize + 32) * 8, 8);
      auto near = [&](float g, float e) {
        return g == e || std::fabs(g - e) <= k.tolerance * std::max(1.0f, std::fabs(e));
      };
      const bool ok = renderer.stats().failed == failed_before && near(got[0], k.x) && near(got[1], k.y);
      if (ok) {
        passed.push_back(k.unit);
      } else {
        std::printf("gfx_render_tests: %s: got (%g, %g), expected (%g, %g)%s%s\n", k.unit.c_str(), got[0], got[1], k.x,
                    k.y, renderer.stats().failed != failed_before ? ": " : "",
                    renderer.stats().failed != failed_before ? renderer.last_error().c_str() : "");        ++g_failures;
      }
     }
    }
    renderer.SetTextureSignsDynamic(false);
    std::printf("gfx_render_tests: shader opcodes: %zu of %zu cases right\n", passed.size(), cases.size());
    s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
  }
  // EDRAM is one memory: a 64-pixel pitch is one tile a row (16 rows), so a target at base 2 is the rows of the one at
  // base 0 from row 32 on. Red drawn at base 0, then green at base 2: the surface at base 0 reads red above row 32,
  // green from it (as Call of Duty: Black Ops draws its shadow atlas at two bases and resolves it from the first);
  // then red again at base 0 over its top half only leaves the green below.
  {
    const uint32_t red = Rgba(204, 0, 0, 255), green = Rgba(0, 204, 0, 255);
    const uint32_t copies_before = renderer.stats().edram_alias_copies;
    Pixels p = scenario("EDRAM aliasing", nullptr, [&] {
      s.Vertices(0);
      s.Color(204, 0, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 2);  // RB_COLOR_INFO: k_8_8_8_8 at tile 2
      s.Color(0, 204, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 0);
    });
    CHECK(p.At(5, 10) == red && p.At(5, 31) == red && p.At(5, 32) == green && p.At(60, 63) == green);
    // Red over the top half at base 0 (window scissor rows 0-31): the green rows stay.
    Pixels q = scenario("EDRAM aliasing again", nullptr, [&] {
      s.Vertices(0);
      s.Reg(0x2001, 2);
      s.Color(0, 204, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 0);
      s.Put({Type0(kPaScWindowScissorTl, 2), 0, 32u << 16 | kSize});
      s.Color(204, 0, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    CHECK(q.At(5, 10) == red && q.At(5, 40) == green);
    // Only what is newer comes across, row by row: blue at base 2, red over all of base 0 (its rows 32-63 are base 2's
    // rows 0-31), then green at base 2 below what base 0 reads (its rows 40-63, base 0's rows 72-95). Base 0 keeps its
    // red: base 2's old blue over the same rows must not come back with its newer green (a shadow atlas piece took
    // another frame's depth that way in Call of Duty: Black Ops: the player's gun in a lamp's light).
    const uint32_t blue = Rgba(0, 0, 204, 255);
    Pixels r = scenario("EDRAM aliasing, newer rows only", nullptr, [&] {
      s.Vertices(0);
      s.Reg(0x2001, 2);
      s.Color(0, 0, 204, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 0);
      s.Color(204, 0, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 2);
      s.Put({Type0(kPaScWindowScissorTl, 2), 40u << 16, 64u << 16 | kSize});
      s.Color(0, 204, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 0);
    });
    CHECK(r.At(5, 10) == red && r.At(5, 40) == red && r.At(60, 63) == red && r.Count(blue) == 0);
    const uint32_t copies = renderer.stats().edram_alias_copies - copies_before;
    CHECK(copies >= 2);
    std::printf("gfx_render_tests: EDRAM aliasing: rows 32 on drawn at base 2 read at base 0 (%u copies)\n", copies);
    // Writes over several tile rows each, alternating between the two bases: red over all of base 0, green at base 2
    // over its rows 0-15 (base 0's rows 32-47), blue at base 0 from row 40 down. Base 0 reads red above row 32, the
    // green it took in before the blue in rows 32-39, blue below.
    Pixels m = scenario("EDRAM aliasing, writes over many rows", nullptr, [&] {
      s.Vertices(0);
      s.Color(204, 0, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 2);
      s.Put({Type0(kPaScWindowScissorTl, 2), 0, 16u << 16 | kSize});
      s.Color(0, 204, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 0);
      s.Put({Type0(kPaScWindowScissorTl, 2), 40u << 16, 64u << 16 | kSize});
      s.Color(0, 0, 204, 255);
      s.DrawAuto(kTriangleStrip, 4);
    });
    CHECK(m.At(5, 10) == red && m.At(5, 31) == red && m.At(5, 32) == green && m.At(5, 39) == green &&
          m.At(5, 40) == blue && m.At(60, 63) == blue);
    std::printf("gfx_render_tests: EDRAM aliasing: writes over many rows: red %u, green %u, blue %u pixels\n",
                m.Count(red), m.Count(green), m.Count(blue));
    // Eight rounds of green over all of base 2 (base 0's rows 32 on), then red at base 0 over its rows 0-15 only: base
    // 0 takes in nothing while it draws above base 2's rows, and the green once, when it is read.
    const auto alias_rounds = [&] {
      s.Vertices(0);
      for (int round = 0; round < 8; ++round) {
        s.Reg(0x2001, 2);
        s.Put({Type0(kPaScWindowScissorTl, 2), 0, uint32_t(kSize) << 16 | kSize});
        s.Color(0, 204, 0, 255);
        s.DrawAuto(kTriangleStrip, 4);
        s.Reg(0x2001, 0);
        s.Put({Type0(kPaScWindowScissorTl, 2), 0, 16u << 16 | kSize});
        s.Color(204, 0, 0, 255);
        s.DrawAuto(kTriangleStrip, 4);
      }
    };
    const uint32_t rounds_before = renderer.stats().edram_alias_copies;
    Pixels n = scenario("EDRAM aliasing, rows below the scissor", nullptr, alias_rounds);
    const uint32_t round_copies = renderer.stats().edram_alias_copies - rounds_before;
    CHECK(n.At(5, 0) == red && n.At(60, 15) == red && n.At(5, 32) == green && n.At(60, 63) == green);
    CHECK(n.Count(red) == 16u * kSize && n.Count(green) == 32u * kSize);
    CHECK(round_copies >= 1 && round_copies <= 2);
    std::printf("gfx_render_tests: EDRAM aliasing: rows below the scissor: %u copies over 8 rounds\n", round_copies);
    // The same rounds 40 times more: the process's memory stays where the first ones left it.
    for (int i = 0; i < 4; ++i) scenario("EDRAM aliasing, rows below the scissor (warm-up)", nullptr, alias_rounds);
    const uint64_t bytes_before = ProcessBytes();
    for (int i = 0; i < 40; ++i) scenario("EDRAM aliasing, rows below the scissor (memory)", nullptr, alias_rounds);
    const int64_t grown = int64_t(ProcessBytes()) - int64_t(bytes_before);
    CHECK(bytes_before > 0 && grown < (8ll << 20));
    std::printf("gfx_render_tests: EDRAM aliasing: 40 more rounds of 8: process memory %+.2f MB\n", double(grown) / (1 << 20));
  }
  // At a resolution scale of 2, a depth resolve kept on the GPU stays at the guest resolution (a title samples a depth
  // texture texel by texel: a shadow map's filter with offsets of one guest texel and weights on the guest grid leaked
  // light along shadow edges when it was scaled), a colour resolve is scaled.
  {
    vk::VulkanRenderer scaled(device, g_memory, kMemory, 2);
    CHECK(scaled.Initialize());
    CommandProcessor c(g_memory);
    c.SetRenderer(&scaled);
    c.InitializeRingBuffer({}, kRing, 12);
    Scene w{c};
    const uint32_t rect = kVertices + 0x800, depth_dest = 0xC0000, colour_dest = 0xD0000;
    const float clear[4] = {0, 0, 0, 1};
    CHECK(scaled.ClearColor(color0, clear));
    CHECK(scaled.ClearDepthStencil(depth, 1.0f, 0));
    w.Defaults();
    w.Shader(0, t::BuildFetchPositionShader());
    w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
    w.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
    w.Vertices(0);
    w.Color(255, 255, 255, 255);
    w.DrawAuto(kTriangleStrip, 4);
    w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
    w.Put({Type0(0x2318, 4), 4u, depth_dest, 64u | 64u << 16, 2u | 22u << 7});  // depth, k_24_8, 8-in-32
    w.Reg(0x2208, 6);
    w.DrawAuto(8, 3);
    w.Put({Type0(0x2318, 4), 0u, colour_dest, 64u | 64u << 16, 2u | 6u << 7});  // colour 0, k_8_8_8_8
    w.DrawAuto(8, 3);
    w.Reg(0x2208, 4);
    w.Run();
    CHECK(scaled.stats().failed == 0);
    CHECK(scaled.resolve_scale(depth_dest) == 1 && scaled.resolve_scale(colour_dest) == 2);
    std::printf("gfx_render_tests: resolves at scale 2: depth held at %ux, colour at %ux\n", scaled.resolve_scale(depth_dest),
                scaled.resolve_scale(colour_dest));
    // At scale 2, a depth resolve and then a k_32_FLOAT colour resolve into one destination (both held in a 32-bit
    // float image): the colour one written back as its floats, not as depth words.
    {
      const uint32_t k32_dest = 0xE0000;
      const vk::SurfaceKey k32{1536, 64, 14, 0};
      const float zero4[4] = {};
      CHECK(scaled.ClearColor(k32, zero4));
      std::memset(g_memory + k32_dest, 0xCD, 64 * 64 * 4);
      const float rv[3][2] = {{0, 0}, {64, 0}, {64, 64}};  // the copy rectangle: the whole target
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      w.Put({Type0(0x2318, 4), 4u, k32_dest, 64u | 64u << 16, 2u | 36u << 7});  // depth, k_32_FLOAT
      w.Reg(0x2208, 6);
      w.DrawAuto(8, 3);
      w.Reg(0x2208, 4);
      w.Reg(0x2001, 14u << 16 | 1536);
      w.Vertices(0);
      w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(-1234.5f), Bits(0.0f), Bits(0.0f), Bits(1.0f)});
      w.Reg(kRbDepthControl, 0);
      w.DrawAuto(kTriangleStrip, 4);
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      w.Put({Type0(0x2318, 4), 0u, k32_dest, 64u | 64u << 16, 2u | 36u << 7});  // colour 0, k_32_FLOAT
      w.Reg(0x2208, 6);
      w.DrawAuto(8, 3);
      w.Reg(0x2208, 4);
      w.Reg(0x2001, 0);
      w.Run();
      scaled.Flush();
      scaled.WaitIdle();
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
          const uint8_t* texel = g_memory + k32_dest + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2);
          wrong += uint32_t(texel[0] << 24 | texel[1] << 16 | texel[2] << 8 | texel[3]) != Bits(-1234.5f);
        }
      }
      std::printf("gfx_render_tests: at scale 2, depth then k_32_FLOAT colour resolved to one place, read back: %u wrong "
                  "floats\n", wrong);
      CHECK(scaled.stats().failed == 0 && wrong == 0);
    }
    // At scale 2 with D3D's pixel centres, resolves through a compute pass (a k_16_16_16_16 target to a
    // k_16_16_16_16_FLOAT texture, converted; a k_16_16_16_16_FLOAT one with an exponent bias) have their first host
    // row and column filled from the next ones: each resolve's image the same colour everywhere, row 0 and column 0
    // too (they were copied before the pass had written them, at random), and two runs the same bytes.
    {
      const uint32_t first_dest = 0x180000, rounds = 8;
      auto run = [&](uint32_t target_format, uint32_t bias, std::vector<std::vector<uint8_t>>& images) {
        const vk::SurfaceKey f16{1536, 64, target_format, 0};
        const float zero4[4] = {};
        CHECK(scaled.ClearColor(f16, zero4));
        w.Reg(0x2302, 0);  // PA_SU_VTX_CNTL: D3D's pixel centres
        w.Reg(0x2001, target_format << 16 | 1536);
        w.Reg(kRbDepthControl, 0);
        for (uint32_t i = 0; i < rounds; ++i) {
          w.Vertices(0);
          w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(1.0f + float(i)), Bits(-0.5f), Bits(0.25f), Bits(2.0f)});
          w.DrawAuto(kTriangleStrip, 4);
          w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
          // Colour 0, k_16_16_16_16_FLOAT, endian 8-in-16, the exponent bias.
          w.Put({Type0(0x2318, 4), 0u, first_dest + i * 0x10000, 64u | 64u << 16, 1u | 32u << 7 | (bias & 0x3F) << 16});
          w.Reg(0x2208, 6);
          w.DrawAuto(8, 3);
          w.Reg(0x2208, 4);
        }
        w.Reg(0x2001, 0);
        w.Run();
        images.assign(rounds, {});
        for (uint32_t i = 0; i < rounds; ++i) {
          uint32_t width = 0, height = 0, bytes = 0;
          CHECK(scaled.ReadResolvedRawForTools(first_dest + i * 0x10000, width, height, bytes, images[i]));
          CHECK(width == 128 && height == 128 && bytes == 8);
        }
      };
      struct Case {
        const char* name;
        uint32_t target_format, bias;
      };
      for (const Case& c : {Case{"k_16_16_16_16 to k_16_16_16_16_FLOAT", 5, 0}, Case{"k_16_16_16_16_FLOAT, bias -3", 7, 0x3D}}) {
      const uint32_t fixed16_before = scaled.stats().resolves_fixed16_on_gpu;
      const uint64_t half_bias_before = scaled.stats().half_bias_resolves;
      std::vector<std::vector<uint8_t>> once, twice;
      run(c.target_format, c.bias, once);
      run(c.target_format, c.bias, twice);
      const uint64_t on_compute = scaled.stats().resolves_fixed16_on_gpu - fixed16_before +
                                  (scaled.stats().half_bias_resolves - half_bias_before);
      uint32_t uneven = 0, same_colour = 0, edge = 0;
      for (uint32_t i = 0; i < rounds; ++i) {
        const std::vector<uint8_t>& image = once[i];
        if (image.size() != 128 * 128 * 8) {
          ++uneven;
          continue;
        }
        const uint8_t* centre = image.data() + (64 * 128 + 64) * 8;
        for (uint32_t t = 0; t < 128 * 128; ++t) {
          if (std::memcmp(image.data() + size_t(t) * 8, centre, 8) == 0) continue;
          ++uneven;
          edge += t < 128 || t % 128 == 0;
        }
        if (i && once[i - 1].size() == image.size()) same_colour += std::memcmp(once[i - 1].data() + (64 * 128 + 64) * 8, centre, 8) == 0;
      }
      const bool same_runs = once == twice;
      std::printf("gfx_render_tests: at scale 2, %u resolves %s (%llu in a compute pass), their first row and column "
                  "filled: %u texels unlike the rest (%u in the first row or column), runs %s\n",
                  rounds, c.name, (unsigned long long)on_compute, uneven, edge, same_runs ? "the same" : "different");
      CHECK(scaled.stats().failed == 0 && uneven == 0 && same_colour == 0 && same_runs && on_compute == 2 * rounds);
      }
    }
    // Polygon offset's slope at scale 2: the guest's unit is 1/16 of a guest pixel, and a host pixel is half of one,
    // so the depth slope per host pixel is half: the bias is scaled back up (as the reference does). A plane sloped
    // 1/128 a guest pixel along x, then the same plane 0.005 further with a slope bias of -16 (-1/128 at the guest's
    // scale; -1/256 without the scale, which would leave it behind): it passes LESS everywhere.
    {
      const uint32_t near_plane = kVertices + 0xD00, far_plane = kVertices + 0xE00;
      const float xs[4] = {-1, 1, -1, 1}, ys[4] = {-1, -1, 1, 1};
      for (uint32_t i = 0; i < 4; ++i) {
        const float z = 0.5f + 0.25f * xs[i];
        const float a[4] = {xs[i], ys[i], z, 1}, b[4] = {xs[i], ys[i], z + 0.005f, 1};
        for (uint32_t c = 0; c < 4; ++c) {
          SetBig(near_plane + 16 * i + 4 * c, Bits(a[c]));
          SetBig(far_plane + 16 * i + 4 * c, Bits(b[c]));
        }
      }
      CHECK(scaled.ClearColor(color0, clear));
      CHECK(scaled.ClearDepthStencil(depth, 1.0f, 0));
      w.Defaults();
      w.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 1u << 4);  // z_enable, z_write, LESS
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, near_plane | 3, 2u | 16u << 2});
      w.Color(255, 0, 0, 255);
      w.DrawAuto(kTriangleStrip, 4);
      w.Reg(kPaSuScModeCntl, 1u << 11 | 1u << 12);  // polygon offset, front and back
      w.Put({Type0(0x2380, 4), Bits(-16.0f), Bits(0.0f), Bits(-16.0f), Bits(0.0f)});
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, far_plane | 3, 2u | 16u << 2});
      w.Color(0, 255, 0, 255);
      w.DrawAuto(kTriangleStrip, 4);
      w.Reg(kPaSuScModeCntl, 0);
      w.Put({Type0(0x2380, 4), 0, 0, 0, 0});
      w.Run();
      std::vector<uint8_t> bytes;
      CHECK(scaled.ReadBack(color0, 2 * kSize, 2 * kSize, bytes));
      // The half-pixel shift of D3D's pixel centres leaves the first host row and column to the clear colour.
      uint32_t green = 0, red = 0;
      for (size_t i = 0; i + 4 <= bytes.size(); i += 4) {
        green += bytes[i] == 0 && bytes[i + 1] == 255 && bytes[i + 2] == 0;
        red += bytes[i] == 255 && bytes[i + 1] == 0 && bytes[i + 2] == 0;
      }
      std::printf("gfx_render_tests: polygon offset slope at scale 2: %u of %u host pixels in front\n", green,
                  4 * kSize * kSize);
      CHECK(red == 0 && green >= (2 * kSize - 1) * (2 * kSize - 1));
    }
    // A texture at the guest's resolution read one texel a guest pixel by a full-screen pass, with linear
    // filtering, at 2x: every host pixel of a guest pixel gets the console's value (the texel at its centre), so a
    // resolve averaged down and written back holds the texture exactly. Columns alternate black and white: a host
    // pixel a quarter texel off read a quarter of the neighbour, and the average was grey (Call of Duty: Black Ops's
    // colour grading table, built that way from an identity table, turned black pink at 2x).
    {
      const uint32_t texture = 0x1B0000, written_back = 0xE0000, quad = kVertices + 0x400;
      for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
          SetBig(texture + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2)),
                 x & 1 ? Rgba(255, 255, 255, 255) : Rgba(0, 0, 0, 255));
        }
      }
      // Texcoords half a texel in: the console reads each texel at its centre.
      const float h = 0.5f / 64.0f;
      const float v[4][6] = {{-1, -1, 0, 1, h, 1 + h}, {1, -1, 0, 1, 1 + h, 1 + h}, {-1, 1, 0, 1, h, h}, {1, 1, 0, 1, 1 + h, h}};
      for (uint32_t i = 0; i < 4; ++i) {
        for (uint32_t c = 0; c < 6; ++c) SetBig(quad + 24 * i + 4 * c, Bits(v[i][c]));
      }
      const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      std::vector<uint8_t> dynamic_bytes;
      for (const bool dynamic : {true, false}) {
        scaled.SetTextureSignsDynamic(dynamic);
        std::memset(g_memory + written_back, 0x55, 64 * 64 * 4);
        CHECK(scaled.ClearColor(color0, clear));
        w.Defaults();
        w.Shader(0, t::BuildTexturedVertexShader());
        w.Shader(1, t::BuildTexturedPixelShader(1));
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        // tf1: clamp to edge, pitch 64, tiled, k_8_8_8_8 8-in-32; 64x64; RGBA, linear mag and min filters; 2D.
        w.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
               6u | 2u << 6 | texture, 63u | 63u << 13, 0x688u << 1 | 1u << 19 | 1u << 21, 0, 1u << 9});
        w.DrawAuto(kTriangleStrip, 4);
        w.Shader(0, t::BuildFetchPositionShader());
        w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
        w.Put({Type0(0x2318, 4), 0u, written_back, 64u | 64u << 16, 2u | 6u << 7});  // colour 0, k_8_8_8_8
        w.Reg(0x2208, 6);
        w.DrawAuto(8, 3);
        w.Reg(0x2208, 4);
        w.Run();
        scaled.WriteBackForTools(written_back);
        scaled.WaitIdle();
        if (dynamic) dynamic_bytes.assign(g_memory + written_back, g_memory + written_back + 64 * 64 * 4);
      }
      scaled.SetTextureSignsDynamic(false);
      const bool same = std::equal(dynamic_bytes.begin(), dynamic_bytes.end(), g_memory + written_back);
      uint32_t exact = 0, grey = 0;
      for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
          uint32_t got, want;
          std::memcpy(&got, g_memory + written_back + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
          std::memcpy(&want, g_memory + texture + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
          exact += got == want;
          const uint8_t r = uint8_t(got >> 24);
          grey += r > 16 && r < 240;
        }
      }
      std::printf("gfx_render_tests: a texture read 1:1 at 2x, written back: %u of 4096 texels exact, %u grey, %s read at "
                  "run time and specialized\n", exact, grey, same ? "the same" : "DIFFERENT");
      CHECK(exact == 4096 && grey == 0 && same);
    }
    // Four quads of 32x32 guest pixels side by side, each reading its part of a 64x64 texture of its own one texel a
    // guest pixel with point sampling, their edges half a pixel before D3D's pixel centres (as D3D titles draw 1:1),
    // at 2x: the resolve averaged down and written back holds every texel of each, with no seam where two quads meet
    // (the bench's texture probe, a mosaic of such cells, read the neighbour's last texel into a cell's first one when
    // its edges were on the pixel centres: a host pixel there is the neighbour's).
    {
      const uint32_t texture = 0x1D0000, written_back = 0xF0000, quads = kVertices + 0x600;
      auto texel = [](uint32_t x, uint32_t y, uint32_t q) {
        const uint32_t v = (x * 73856093u) ^ (y * 19349663u) ^ ((q + 1) * 83492791u);
        return Rgba(uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), 255);
      };
      for (uint32_t q = 0; q < 4; ++q) {
        for (uint32_t y = 0; y < 64; ++y) {
          for (uint32_t x = 0; x < 64; ++x) {
            SetBig(texture + 0x4000 * q + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2)), texel(x, y, q));
          }
        }
      }
      for (uint32_t q = 0; q < 4; ++q) {
        const float x0 = float(32 * (q % 2)), y0 = float(32 * (q / 2));
        const float corner[4][2] = {{x0, y0 + 32}, {x0 + 32, y0 + 32}, {x0, y0}, {x0 + 32, y0}};
        for (uint32_t i = 0; i < 4; ++i) {
          const float px = corner[i][0] - 0.5f, py = corner[i][1] - 0.5f;
          const float v[6] = {px / 32.0f - 1, 1 - py / 32.0f, 0, 1, corner[i][0] / 64.0f, corner[i][1] / 64.0f};
          for (uint32_t c = 0; c < 6; ++c) SetBig(quads + 96 * q + 24 * i + 4 * c, Bits(v[c]));
        }
      }
      std::memset(g_memory + written_back, 0x55, 64 * 64 * 4);
      CHECK(scaled.ClearColor(color0, clear));
      w.Defaults();
      w.Shader(0, t::BuildTexturedVertexShader());
      w.Shader(1, t::BuildTexturedPixelShader(1));
      // tf1: clamp to edge, pitch 64, tiled, k_8_8_8_8 8-in-32; 64x64; RGBA, point mag and min filters; 2D.
      for (uint32_t q = 0; q < 4; ++q) {
        w.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
               6u | 2u << 6 | (texture + 0x4000 * q), 63u | 63u << 13, 0x688u << 1, 0, 1u << 9});
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (quads + 96 * q) | 3, 2u | 24u << 2});
        w.DrawAuto(kTriangleStrip, 4);
      }
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      w.Put({Type0(0x2318, 4), 0u, written_back, 64u | 64u << 16, 2u | 6u << 7});  // colour 0, k_8_8_8_8
      w.Reg(0x2208, 6);
      w.DrawAuto(8, 3);
      w.Reg(0x2208, 4);
      w.Run();
      scaled.WriteBackForTools(written_back);
      scaled.WaitIdle();
      uint32_t exact = 0, seam = 0;
      for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
          uint32_t got, want;
          std::memcpy(&got, g_memory + written_back + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
          const uint32_t q = (x >= 32 ? 1u : 0u) + (y >= 32 ? 2u : 0u);
          std::memcpy(&want, g_memory + texture + 0x4000 * q + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
          exact += got == want;
          seam += got != want && (x == 32 || y == 32);
        }
      }
      std::printf("gfx_render_tests: four 1:1 quads at 2x, written back: %u of 4096 texels exact, %u wrong where quads meet\n",
                  exact, seam);
      CHECK(scaled.stats().failed == 0 && exact == 4096);
    }
    // A copy of a render target at 2x (a colour resolve held scaled) read back one texel a guest pixel with point
    // sampling, its coordinates on the texel edges at D3D's pixel centres: every host pixel keeps to the texel the
    // console fetches at its guest pixel's centre, so the resolve written back holds the drawn texels. Drawn with the
    // resolution scale, whole-target and magnification bits read at run time and as the pipeline's specialization
    // constants: the same bytes both ways.
    {
      const uint32_t source = 0x1A0000, copy = 0x1A4000, written_back = 0x1A8000, quad = kVertices + 0xA00;
      auto texel = [](uint32_t x, uint32_t y) {
        const uint32_t v = (x * 2654435761u) ^ (y * 40503u + 0x9E37u);
        return Rgba(uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), 255);
      };
      for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) SetBig(source + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2)), texel(x, y));
      }
      const float corner[4][2] = {{0, 64}, {64, 64}, {0, 0}, {64, 0}};
      for (uint32_t i = 0; i < 4; ++i) {
        const float px = corner[i][0] - 0.5f, py = corner[i][1] - 0.5f;
        const float v[6] = {px / 32.0f - 1, 1 - py / 32.0f, 0, 1, corner[i][0] / 64.0f, corner[i][1] / 64.0f};
        for (uint32_t c = 0; c < 6; ++c) SetBig(quad + 24 * i + 4 * c, Bits(v[c]));
      }
      // tf1: clamp to edge, pitch 64, tiled, k_8_8_8_8 8-in-32; 64x64; RGBA, point mag and min filters; 2D.
      auto fetch = [&](uint32_t address) {
        w.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31,
               6u | 2u << 6 | address, 63u | 63u << 13, 0x688u << 1, 0, 1u << 9});
      };
      auto resolve = [&](uint32_t address) {
        w.Shader(0, t::BuildFetchPositionShader());
        w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
        w.Put({Type0(0x2318, 4), 0u, address, 64u | 64u << 16, 2u | 6u << 7});  // colour 0, k_8_8_8_8
        w.Reg(0x2208, 6);
        w.DrawAuto(8, 3);
        w.Reg(0x2208, 4);
      };
      auto draw = [&](bool dynamic) {
        scaled.SetTextureSignsDynamic(dynamic);
        std::memset(g_memory + written_back, 0x55, 64 * 64 * 4);
        CHECK(scaled.ClearColor(color0, clear));
        w.Defaults();
        w.Shader(0, t::BuildTexturedVertexShader());
        w.Shader(1, t::BuildTexturedPixelShader(1));
        fetch(source);
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        w.DrawAuto(kTriangleStrip, 4);
        resolve(copy);
        CHECK(scaled.ClearColor(color0, clear));
        w.Shader(0, t::BuildTexturedVertexShader());
        w.Shader(1, t::BuildTexturedPixelShader(1));
        fetch(copy);
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        w.DrawAuto(kTriangleStrip, 4);
        resolve(written_back);
        w.Run();
        scaled.WriteBackForTools(written_back);
        scaled.WaitIdle();
        return std::vector<uint8_t>(g_memory + written_back, g_memory + written_back + 64 * 64 * 4);
      };
      const std::vector<uint8_t> dynamic_bytes = draw(true), specialized_bytes = draw(false);
      scaled.SetTextureSignsDynamic(false);
      uint32_t exact = 0;
      for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
          uint32_t got, want;
          std::memcpy(&got, specialized_bytes.data() + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
          std::memcpy(&want, g_memory + source + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
          exact += got == want;
        }
      }
      std::printf("gfx_render_tests: a 2x copy of a target read 1:1 with point sampling, written back: %u of 4096 texels "
                  "exact, %s read at run time and specialized\n",
                  exact, dynamic_bytes == specialized_bytes ? "the same" : "DIFFERENT");
      CHECK(scaled.stats().failed == 0 && scaled.resolve_scale(copy) == 2 && exact == 4096 &&
            dynamic_bytes == specialized_bytes);
    }
    // A depth resolve at 2x written back for the guest: 16 quads of 16x16 guest pixels at 16 depths, their edges on
    // whole pixels, with D3D's pixel centres (pix_center 0) and the host's (1). Each texel holds the depth of the quad
    // whose pixel it is on the console (the one covering its centre), the same as the texel in the middle of its quad.
    for (uint32_t pix_center = 0; pix_center < 2; ++pix_center) {
      const uint32_t quads = kVertices + 0x4000;
      for (uint32_t q = 0; q < 16; ++q) {
        const float x0 = float(16 * (q % 4)), y0 = float(16 * (q / 4)), z = float(q + 1) / 32.0f;
        const float corner[4][2] = {{x0, y0 + 16}, {x0 + 16, y0 + 16}, {x0, y0}, {x0 + 16, y0}};
        for (uint32_t i = 0; i < 4; ++i) {
          const float v[4] = {corner[i][0] / 32.0f - 1, 1 - corner[i][1] / 32.0f, z, 1};
          for (uint32_t c = 0; c < 4; ++c) SetBig(quads + 64 * q + 16 * i + 4 * c, Bits(v[c]));
        }
      }
      std::memset(g_memory + depth_dest, 0x55, 64 * 64 * 4);
      CHECK(scaled.ClearColor(color0, clear));
      CHECK(scaled.ClearDepthStencil(depth, 1.0f, 0));
      w.Defaults();
      w.Reg(0x2302, pix_center);  // PA_SU_VTX_CNTL
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
      w.Color(255, 255, 255, 255);
      for (uint32_t q = 0; q < 16; ++q) {
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (quads + 64 * q) | 3, 2u | 16u << 2});
        w.DrawAuto(kTriangleStrip, 4);
      }
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      w.Put({Type0(0x2318, 4), 4u, depth_dest, 64u | 64u << 16, 2u | 22u << 7});  // depth, k_24_8, 8-in-32
      w.Reg(0x2208, 6);
      w.DrawAuto(8, 3);
      w.Reg(0x2208, 4);
      w.Reg(0x2302, 0);
      w.Run();
      scaled.WriteBackForTools(depth_dest);
      scaled.WaitIdle();
      auto word = [&](uint32_t x, uint32_t y) {
        uint32_t v;
        std::memcpy(&v, g_memory + depth_dest + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
        return v;
      };
      uint32_t right = 0, edges_wrong = 0;
      std::set<uint32_t> depths;
      for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
          const uint32_t middle = word(x / 16 * 16 + 8, y / 16 * 16 + 8);
          if (x % 16 == 8 && y % 16 == 8) depths.insert(middle);
          right += word(x, y) == middle;
          edges_wrong += word(x, y) != middle && (x % 16 == 0 || y % 16 == 0);
        }
      }
      std::printf("gfx_render_tests: depth resolve at 2x written back, pix_center %u: %u of 4096 texels their quad's depth "
                  "(%u wrong on quads' first rows and columns), %zu distinct depths\n",
                  pix_center, right, edges_wrong, depths.size());
      CHECK(scaled.stats().failed == 0 && depths.size() == 16 && right == 4096);
    }
    // A texture smaller than the target read one texel a guest pixel over part of it (text from a font page, a
    // sprite) is shown, not data: each host pixel samples its own place, so the two host pixels of a guest pixel
    // differ along a gradient (made at the guest pixel's centre, every texel came out a 2x2 block: Mirror's Edge's
    // menu text at 2x). A patched texture drawn so shows its own texels, one a host pixel.
    {
      const uint32_t texture = 0x1C0000, quad = kVertices + 0x500;
      constexpr uint32_t kTex = 32;
      for (uint32_t y = 0; y < kTex; ++y) {
        for (uint32_t x = 0; x < kTex; ++x) {
          SetBig(texture + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), kTex, 2)), Rgba(uint8_t(8 * x), 0, 0, 255));
        }
      }
      // The target's top left quarter (32x32 guest pixels), texcoords half a texel in.
      const float h = 0.5f / float(kTex);
      const float v[4][6] = {{-1, 0, 0, 1, h, 1 + h}, {0, 0, 0, 1, 1 + h, 1 + h}, {-1, 1, 0, 1, h, h}, {0, 1, 0, 1, 1 + h, h}};
      for (uint32_t i = 0; i < 4; ++i) {
        for (uint32_t c = 0; c < 6; ++c) SetBig(quad + 24 * i + 4 * c, Bits(v[i][c]));
      }
      // The red of each host pixel over the quad's rows, drawn once.
      auto draw = [&] {
        CHECK(scaled.ClearColor(color0, clear));
        w.Defaults();
        w.Shader(0, t::BuildTexturedVertexShader());
        w.Shader(1, t::BuildTexturedPixelShader(1));
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, quad | 3, 2u | 24u << 2});
        // tf1: clamp to edge, pitch 32, tiled, k_8_8_8_8 8-in-32; 32x32; linear mag and min filters; 2D.
        w.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | 2u << 10 | 2u << 13 | 1u << 22 | 1u << 31,
               6u | 2u << 6 | texture, (kTex - 1) | (kTex - 1) << 13, 0x688u << 1 | 1u << 19 | 1u << 21, 0, 1u << 9});
        w.DrawAuto(kTriangleStrip, 4);
        w.Run();
        std::vector<uint8_t> bytes;
        CHECK(scaled.ReadBack(color0, 2 * kSize, 2 * kSize, bytes));
        return bytes;
      };
      // Guest pixels inside the quad (one in from its edges, which clamp) whose host pixels step by about `step`.
      auto stepped = [&](const std::vector<uint8_t>& bytes, int step) {
        uint32_t count = 0;
        for (uint32_t y = 2; y < 2 * kTex - 2; ++y) {
          for (uint32_t x = 1; x + 1 < kTex; ++x) {
            const size_t left = (size_t(y) * 2 * kSize + 2 * x) * 4;
            if (left + 8 > bytes.size()) continue;
            const int d = int(bytes[left + 4]) - int(bytes[left]);
            count += d >= step - 1 && d <= step + 1;
          }
        }
        return count;
      };
      const uint32_t inside = (2 * kTex - 4) * (kTex - 2);
      const uint32_t plain = stepped(draw(), 4);
      std::printf("gfx_render_tests: a font-page-like texture drawn 1:1 over part of the target at 2x: %u of %u guest "
                  "pixels with their own host detail\n", plain, inside);
      CHECK(plain == inside);
      // Patched at twice the size: host texel x holds red 4x, so the host pixels of a guest pixel step by 4 exactly.
      TexturePatch patch;
      patch.base = texture, patch.width = kTex, patch.height = kTex, patch.scale = 2;
      std::vector<uint32_t> region(4 * kTex * kTex);
      for (uint32_t y = 0; y < 2 * kTex; ++y) {
        for (uint32_t x = 0; x < 2 * kTex; ++x) region[y * 2 * kTex + x] = Rgba(uint8_t(4 * x), 0, 0, 255);
      }
      patch.regions.push_back({0, 0, kTex, kTex, std::move(region)});
      TexturePatches::Global().Set(patch);
      const uint32_t uploads_before = scaled.texture_cache()->patched_uploads();
      std::vector<uint8_t> bytes;
      for (uint32_t i = 0; i < 100 && scaled.texture_cache()->patched_uploads() == uploads_before; ++i) bytes = draw();
      bytes = draw();
      TexturePatches::Global().Remove(texture);
      const uint32_t patched = stepped(bytes, 4);
      std::printf("gfx_render_tests: a patched texture drawn 1:1 over part of the target at 2x: %u of %u guest pixels "
                  "show its host texels\n", patched, inside);
      CHECK(patched == inside);
    }
  }
  // Depth and stencil copied from one 2x surface's layers into another's over the same EDRAM (AliasLayers): by a draw
  // that exports stencil where the device has it, else by an image copy. A sloped plane (depth) with two stencil
  // values drawn into a 2x depth surface, then a draw into the 2x depth surface one tile row down (its layers take
  // the first one's rows), both its samples resolved with their stencil (k_24_8): every word the same both ways, at
  // resolution scales 1 and 2.
  for (const uint32_t scale : {1u, 2u}) {
    auto set_env = [](const char* name, const char* value) {
#ifdef _WIN32
      _putenv_s(name, value);
#else
      if (*value) setenv(name, value, 1);
      else unsetenv(name);
#endif
    };
    const uint32_t plane = kVertices + 0x3000, rect = kVertices + 0x3100;
    const float xs[4] = {-1, 1, -1, 1}, ys[4] = {-1, -1, 1, 1};
    for (uint32_t i = 0; i < 4; ++i) {
      const float v[4] = {xs[i], ys[i], 0.5f + 0.3f * xs[i] + 0.15f * ys[i], 1};
      for (uint32_t k = 0; k < 4; ++k) SetBig(plane + 16 * i + 4 * k, Bits(v[k]));
    }
    const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    std::vector<uint32_t> words[2];  // [by the image copy]
    uint64_t draws[2] = {};
    uint32_t failed = 0;
    for (const bool image : {false, true}) {
      set_env("ANY360_DEPTH_COPY_IMAGE", image ? "1" : "");
      vk::VulkanRenderer r2(device, g_memory, kMemory, scale);
      CHECK(r2.Initialize());
      set_env("ANY360_DEPTH_COPY_IMAGE", "");
      CommandProcessor c(g_memory);
      c.SetRenderer(&r2);
      c.InitializeRingBuffer({}, kRing, 12);
      Scene w{c};
      const uint32_t dests[3] = {0x1F0000, 0x1F4000, 0x1F8000};  // depth of samples 0 and 1, colour
      for (uint32_t d : dests) std::memset(g_memory + d, 0xCD, kSize * kSize * 4);
      CHECK(r2.ClearDepthStencil({1024, kSize, 0, 1}, 1.0f, 0));
      CHECK(r2.ClearDepthStencil({1025, kSize, 0, 1}, 1.0f, 0));
      w.Defaults();
      w.Reg(0x2000, kSize | 1u << 16);  // RB_SURFACE_INFO: pitch, 2x MSAA
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Reg(kRbColorMask, 0);
      w.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(kSize) / 2.0f), Bits(kSize / 2.0f),
             Bits(1), Bits(0)});
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, plane | 3, 2u | 16u << 2});
      // Both surfaces drawn once as views first (the second at depth tile 1025: one tile row down).
      w.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
      w.Reg(0x2002, 1025);
      w.DrawAuto(kTriangleStrip, 4);
      w.Reg(0x2002, 1024);
      // The plane, stencil 0x5A everywhere, then 0xA5 over its lower-left triangle (stencil ALWAYS, REPLACE).
      w.Reg(kRbDepthControl, 1u | 1u << 1 | 1u << 2 | 7u << 4 | 7u << 8 | 2u << 14);
      w.Reg(kRbStencilRefMask, 0x5Au | 0xFFu << 8 | 0xFFu << 16);
      w.DrawAuto(kTriangleStrip, 4);
      w.Reg(kRbStencilRefMask, 0xA5u | 0xFFu << 8 | 0xFFu << 16);
      w.DrawAuto(kTriangleList, 3);
      // A draw into the surface one tile row down that writes nothing: its layers take the plane's rows first.
      w.Reg(kRbDepthControl, 1u << 1 | 1u << 4);  // z_enable, LESS, no write
      w.Reg(0x2002, 1025);
      w.DrawAuto(kTriangleStrip, 4);
      // Its stencil, read by colour draws: red where it is 0xA5, green where 0x5A (stencil EQUAL, depth test off).
      w.Reg(kRbColorMask, 0xF);
      const float red[4] = {200 / 255.0f, 0, 0, 1}, green[4] = {0, 200 / 255.0f, 0, 1};
      for (const auto& [ref, colour] : {std::pair<uint32_t, const float*>{0xA5u, red}, {0x5Au, green}}) {
        w.Reg(kRbDepthControl, 1u | 2u << 8);
        w.Reg(kRbStencilRefMask, ref | 0xFFu << 8 | 0xFFu << 16);
        w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(colour[0]), Bits(colour[1]), Bits(colour[2]), Bits(colour[3])});
        w.DrawAuto(kTriangleStrip, 4);
      }
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      for (uint32_t sample = 0; sample < 2; ++sample) {
        // Control: depth, the sample; k_24_8, 8-in-32.
        w.Put({Type0(0x2318, 4), 4u | sample << 4, dests[sample], kSize | kSize << 16, 2u | 22u << 7});
        w.Reg(0x2208, 6);
        w.DrawAuto(8, 3);
        w.Reg(0x2208, 4);
      }
      // Colour 0, sample 0, k_8_8_8_8.
      w.Put({Type0(0x2318, 4), 0u, dests[2], kSize | kSize << 16, 2u | 6u << 7});
      w.Reg(0x2208, 6);
      w.DrawAuto(8, 3);
      w.Reg(0x2208, 4);
      w.Run();
      for (uint32_t d : dests) r2.WriteBackForTools(d);
      r2.WaitIdle();
      for (uint32_t d : dests) {
        for (uint32_t i = 0; i < kSize * kSize; ++i) {
          uint32_t word;
          std::memcpy(&word, g_memory + d + 4 * i, 4);
          words[image].push_back(word);
        }
      }
      draws[image] = r2.stats().depth_copy_draws;
      failed += r2.stats().failed;
    }
    // Words 0-8191: the two samples' depth; 8192 on: the colour the stencil chose.
    uint32_t differ = 0, untouched = 0, depths = 0;
    std::map<uint32_t, uint32_t> depth_values, colours;
    for (size_t i = 0; i < words[0].size(); ++i) {
      differ += words[0][i] != words[1][i];
      untouched += words[0][i] == 0xCDCDCDCDu;
      if (i < 2 * kSize * kSize) ++depth_values[std::byteswap(words[0][i]) >> 8];
      else ++colours[words[0][i]];
    }
    depths = uint32_t(depth_values.size());
    uint32_t top[2] = {};
    for (const auto& [word, n] : colours) {
      if (n > top[0]) top[1] = top[0], top[0] = n;
      else if (n > top[1]) top[1] = n;
    }
    std::printf("gfx_render_tests: depth and stencil between 2x surfaces' layers at scale %u: %u of %zu words differ "
                "between the draw (%llu) and the image copy (%llu); %u depth values, the two stencil colours %u and %u "
                "pixels, %u untouched (%u failed)\n",
                scale, differ, words[0].size(), (unsigned long long)draws[0], (unsigned long long)draws[1], depths, top[0],
                top[1], untouched, failed);
    CHECK(failed == 0 && differ == 0 && untouched == 0 && depths > kSize && top[1] > kSize && draws[1] == 0);
    CHECK(!device.stencil_export() || draws[0] > 0);
  }
  // A 2x depth surface drawn as views, a band of its rows written by a 1x pass over the same EDRAM (sloped along x),
  // then drawn as views again with the depth test (its rows loaded into the layers first), several rounds: every
  // resolved depth word the same from round to round and between two renderers, the second loading the rows by the
  // copies through the buffer (ANY360_VIEWS_LOAD_COPY=1) where the first draws them, at resolution scales 1 and 2.
  // Then the same over D24FS8 with a 1x resolve clearing its 64 rows (the 2x surface's pixel rows 0-31) to float24
  // 0xFFFFFF (above 1.0) each round and the last 2x pass tested GREATER: it loads every row into the layers and fails
  // against the clear, so pixel rows 16-31 read back 0xFFFFFF where the device keeps depth outside [0, 1] in a float
  // image, 1.0 (0xF00000) where it clamps.
  for (const bool above_one : {false, true})
  for (const uint32_t scale : {1u, 2u}) {
    auto set_env = [](const char* name, const char* value) {
#ifdef _WIN32
      _putenv_s(name, value);
#else
      if (*value) setenv(name, value, 1);
      else unsetenv(name);
#endif
    };
    const uint32_t quads = kVertices + 0x3200, rect = kVertices + 0x3100;
    const float depth_of[3] = {0.5f, 0.65f, 0.7f}, bottom_of[3] = {-1, 0, -1};  // full, top half, full
    for (uint32_t q = 0; q < 3; ++q) {
      const float xs[4] = {-1, 1, -1, 1}, ys[4] = {bottom_of[q], bottom_of[q], 1, 1};
      for (uint32_t i = 0; i < 4; ++i) {
        const float v[4] = {xs[i], ys[i], depth_of[q] + (q == 1 ? 0.1f * xs[i] : 0.0f), 1};
        for (uint32_t k = 0; k < 4; ++k) SetBig(quads + 64 * q + 16 * i + 4 * k, Bits(v[k]));
      }
    }
    const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    constexpr uint32_t kRounds = 4;
    const uint32_t dest = 0x1A0000, colour_dest = 0x1C0000;  // each round's two samples, one after the other
    std::vector<uint32_t> words[2], colour_words[2];  // [renderer]
    uint32_t loads = 0, failed = 0;
    uint64_t load_draws[2] = {}, colour_draws[2] = {};
    VkFormat r_depth_format = VK_FORMAT_UNDEFINED;
    for (const uint32_t run : {0u, 1u}) {
      set_env("ANY360_VIEWS_LOAD_COPY", run ? "1" : "");
      vk::VulkanRenderer r2(device, g_memory, kMemory, scale);
      CHECK(r2.Initialize());
      set_env("ANY360_VIEWS_LOAD_COPY", "");
      CommandProcessor c(g_memory);
      c.SetRenderer(&r2);
      c.InitializeRingBuffer({}, kRing, 12);
      Scene w{c};
      std::memset(g_memory + dest, 0xCD, kRounds * 2 * kSize * kSize * 4);
      std::memset(g_memory + colour_dest, 0xCD, kRounds * 2 * kSize * kSize * 4);
      w.Defaults();
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Reg(kRbColorMask, 0xF);
      w.Reg(0x2002, (above_one ? 1u << 16 : 0u) | 1024);  // RB_DEPTH_INFO: D24FS8 or D24S8 at EDRAM tile 1024
      w.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(kSize) / 2.0f), Bits(kSize / 2.0f),
             Bits(1), Bits(0)});
      for (uint32_t round = 0; round < kRounds; ++round) {
        auto quad = [&](uint32_t q, uint32_t msaa, uint32_t depth_control) {
          w.Reg(0x2000, kSize | msaa << 16);  // RB_SURFACE_INFO: pitch, MSAA
          // A stencil of its own for each quad and round where it passes, every bit used: the layers' copies keep it.
          w.Reg(kRbDepthControl, depth_control | 1u | 7u << 8 | 2u << 14);  // stencil_enable, ALWAYS, REPLACE on pass
          w.Reg(0x210D, ((0xA5u >> q | 0xA5u << (8 - q)) ^ 0x1Bu * round) & 0xFF | 0xFFu << 8 | 0xFFu << 16);
          const float colour[4] = {0.1f + 0.3f * float(q), 0.5f + 0.01f * float(round), 1.0f - 0.25f * float(q), 1.0f};
          w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(colour[0]), Bits(colour[1]), Bits(colour[2]), Bits(colour[3])});
          w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (quads + 64 * q) | 3, 2u | 16u << 2});
          w.DrawAuto(kTriangleStrip, 4);
        };
        quad(0, 1, 1u << 1 | 1u << 2 | 7u << 4);  // 2x: 0.5 everywhere (z_enable, z_write, ALWAYS)
        if (above_one) {
          // 1x: a resolve clearing depth to float24 0xFFFFFF, stencil 0 (its colour to where this round's first depth
          // resolve goes next).
          w.Reg(0x2000, kSize);
          w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
          w.Put({Type0(0x2318, 4), 1u << 9, dest + 2 * round * kSize * kSize * 4, kSize | kSize << 16, 2u | 6u << 7});
          w.Reg(0x231D, 0xFFFFFF00);
          w.Reg(0x2208, 6);
          w.DrawAuto(8, 3);
          w.Reg(0x2208, 4);
        }
        quad(1, 0, 1u << 1 | 1u << 2 | 7u << 4);  // 1x over the same EDRAM: 0.9 over its top half
        quad(2, 1, 1u << 1 | 1u << 2 | (above_one ? 4u : 1u) << 4);  // 2x: 0.7 where it is nearer (LESS; GREATER over D24FS8)
        w.Reg(0x2000, kSize | 1u << 16);
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
        for (uint32_t sample = 0; sample < 2; ++sample) {
          // Control: depth, the sample; k_24_8, 8-in-32.
          w.Put({Type0(0x2318, 4), 4u | sample << 4, dest + (2 * round + sample) * kSize * kSize * 4,
                 kSize | kSize << 16, 2u | 22u << 7});
          w.Reg(0x2208, 6);
          w.DrawAuto(8, 3);
          w.Reg(0x2208, 4);
          // Colour 0, the sample; k_8_8_8_8.
          w.Put({Type0(0x2318, 4), sample << 4, colour_dest + (2 * round + sample) * kSize * kSize * 4,
                 kSize | kSize << 16, 2u | 6u << 7});
          w.Reg(0x2208, 6);
          w.DrawAuto(8, 3);
          w.Reg(0x2208, 4);
        }
      }
      w.Run();
      for (uint32_t i = 0; i < 2 * kRounds; ++i) {
        r2.WriteBackForTools(dest + i * kSize * kSize * 4);
        r2.WriteBackForTools(colour_dest + i * kSize * kSize * 4);
      }
      r2.WaitIdle();
      for (uint32_t i = 0; i < kRounds * 2 * kSize * kSize; ++i) {
        uint32_t word;
        std::memcpy(&word, g_memory + dest + 4 * i, 4);
        words[run].push_back(word);
        std::memcpy(&word, g_memory + colour_dest + 4 * i, 4);
        colour_words[run].push_back(word);
      }
      loads += r2.stats().view_loads;
      load_draws[run] = r2.stats().depth_copy_draws;
      colour_draws[run] = r2.stats().colour_copy_draws;
      failed += r2.stats().failed;
      r_depth_format = r2.depth_format();
    }
    const size_t round_words = 2 * kSize * kSize;
    uint32_t differ = 0, rounds_differ = 0, untouched = 0;
    std::map<uint32_t, uint32_t> values;
    std::set<uint32_t> stencils;
    for (size_t i = 0; i < words[0].size(); ++i) {
      differ += words[0][i] != words[1][i];
      if (i >= 2 * round_words) rounds_differ += (words[0][i] ^ words[0][round_words + i % round_words]) & std::byteswap(0xFFFFFF00u);  // the depth
      untouched += words[0][i] == 0xCDCDCDCDu;
      ++values[std::byteswap(words[0][i]) >> 8];
      stencils.insert(std::byteswap(words[0][i]) & 0xFF);
    }
    uint32_t stencil_bits_seen = 0;
    for (const uint32_t value : stencils) stencil_bits_seen |= value;
    std::printf("gfx_render_tests: 2x stencil layers at scale %u%s: %zu values, bits %02X, %llu depth and stencil draws, %u words differ\n",
                scale, above_one ? " (D24FS8)" : "", stencils.size(), stencil_bits_seen, (unsigned long long)load_draws[0], differ);
    CHECK(stencils.size() >= 4 && stencil_bits_seen == 0xFF && load_draws[0] > 0);  // drawn on every device
    uint32_t colour_differ = 0, colour_untouched = 0;
    std::set<uint32_t> colours;
    for (size_t i = 0; i < colour_words[0].size(); ++i) {
      colour_differ += colour_words[0][i] != colour_words[1][i];
      colour_untouched += colour_words[0][i] == 0xCDCDCDCDu;
      colours.insert(colour_words[0][i]);
    }
    std::printf("gfx_render_tests: 2x colour layers loaded again over a band at scale %u: %u of %zu words differ between "
                "the draw (%llu) and the copies (%llu); %zu colours, %u untouched\n",
                scale, colour_differ, colour_words[0].size(), (unsigned long long)colour_draws[0],
                (unsigned long long)colour_draws[1], colours.size(), colour_untouched);
    CHECK(colour_differ == 0 && colour_untouched == 0 && colours.size() >= 3 && colour_draws[0] >= kRounds && colour_draws[1] == 0);
    // The 2x surface's pixel rows below the 1x pass's band (its 32 rows: the 2x rows 0-15): 0.5 (only the 2x passes
    // reach them; the 0.7 pass fails LESS there), or over D24FS8 the clear's word in rows 16-31, in both renderers.
    // At scale 1 from column 1: sample 0 of column 0 is not drawn there (depth 0, either renderer).
    const uint32_t lower =
        !above_one ? 0x800000u : device.depth_unrestricted() && r_depth_format != VK_FORMAT_D24_UNORM_S8_UINT ? 0xFFFFFFu : 0xF00000u;
    const uint32_t lower_end = above_one ? kSize / 2 : kSize;
    uint32_t lower_wrong = 0, lower_checked = 0;
    for (uint32_t run = 0; run < 2; ++run) {
      for (size_t slot = 0; slot < 2 * kRounds; ++slot) {
        for (uint32_t y = kSize / 4; y < lower_end; ++y) {
          for (uint32_t x = scale == 1 ? 1 : 0; x < kSize; ++x) {
            const size_t i = slot * kSize * kSize + size_t(vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2)) / 4;
            lower_wrong += (std::byteswap(words[run][i]) >> 8) != lower;
            ++lower_checked;
          }
        }
      }
    }
    std::printf("gfx_render_tests: 2x depth layers loaded again over a band%s at scale %u: %u of %zu words differ "
                "between the draw (%llu) and the copies (%llu), %u from round to round, %u below the band not %06X "
                "(%u loads, %zu depth values, %u untouched, %u failed)\n",
                above_one ? " (D24FS8, cleared above 1.0)" : "", scale, differ, words[0].size(),
                (unsigned long long)load_draws[0], (unsigned long long)load_draws[1],
                rounds_differ, lower_wrong, lower, loads, values.size(), untouched, failed);
    CHECK(lower_checked > 0 && failed == 0 && differ == 0 && rounds_differ == 0 && lower_wrong == 0 && untouched == 0 &&
          values.size() > (above_one ? 4u : kSize / 2) &&
          loads >= 2 * kRounds);
    CHECK(load_draws[1] == 0 && (!device.stencil_export() || load_draws[0] >= kRounds));
  }
  // The colour copies over the console's 10-bit floats (k_2_10_10_10_FLOAT and its AS_16_16_16_16, half floats on the
  // host): a 2x surface, a 1x pass over the top half of its EDRAM (its rows are the 2x surface's samples in turn, so the
  // two samples differ there), then a 2x pass over a corner, which loads the rows into the layers and brings them back.
  // Every pixel has its own colour: below 0, above 1, fractions and half denormals. Each sample is resolved to
  // k_16_16_16_16_FLOAT: the draw and the copies through the buffer (ANY360_VIEWS_LOAD_COPY=1) give the same bits.
  for (const uint32_t format : {3u, 12u})
  for (const uint32_t scale : {1u, 2u}) {
    auto set_env = [](const char* name, const char* value) {
#ifdef _WIN32
      _putenv_s(name, value);
#else
      if (*value) setenv(name, value, 1);
      else unsetenv(name);
#endif
    };
    const uint32_t quads = kVertices + 0x3200, rect = kVertices + 0x3100;
    const float quad_box[3][4] = {{-1, -1, 1, 1}, {-1, 0, 1, 1}, {-1, 0.5f, 0.25f, 1}};  // left, bottom, right, top
    for (uint32_t q = 0; q < 3; ++q) {
      for (uint32_t i = 0; i < 4; ++i) {
        const float v[4] = {quad_box[q][i & 1 ? 2 : 0], quad_box[q][i & 2 ? 3 : 1], 0.5f, 1};
        for (uint32_t k = 0; k < 4; ++k) SetBig(quads + 64 * q + 16 * i + 4 * k, Bits(v[k]));
      }
    }
    const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    t::Alu gradient;  // oC0 = r0.xyxy (the pixel's position) * c0 + c1
    gradient.vector = uc::AluVectorOpcode::kMad;
    gradient.vector_mask = 0xF;
    gradient.dest = uint32_t(uc::ExportRegister::kPSColor0);
    gradient.is_export = true;
    gradient.src1 = {0, true};
    gradient.src1_swizzle = 2u << 4 | 2u << 6;
    gradient.src2 = {0, false};
    gradient.src3 = {1, false};
    constexpr uint32_t kRounds = 4, kTexelBytes = 8, kImage = kSize * kSize * kTexelBytes;
    const uint32_t dest = 0x1A0000;  // each round's two samples, one after the other
    std::vector<uint16_t> halves[2];  // [renderer]
    uint64_t draws[2] = {};
    bool half_draw = false;  // this device's draws keep every half (ProbeHalfCopy), else the first renderer copies too
    uint32_t loads = 0, failed = 0;
    for (const uint32_t run : {0u, 1u}) {
      set_env("ANY360_VIEWS_LOAD_COPY", run ? "1" : "");
      vk::VulkanRenderer r2(device, g_memory, kMemory, scale);
      CHECK(r2.Initialize());
      set_env("ANY360_VIEWS_LOAD_COPY", "");
      CommandProcessor c(g_memory);
      c.SetRenderer(&r2);
      c.InitializeRingBuffer({}, kRing, 12);
      Scene w{c};
      std::memset(g_memory + dest, 0xCD, kRounds * 2 * kImage);
      w.Defaults();
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildAluPixelShader({gradient}));
      w.Reg(kRbColorMask, 0xF);
      w.Reg(kRbDepthControl, 0);
      w.Reg(0x2001, format << 16 | 1536);  // RB_COLOR_INFO
      w.Reg(0x2180, 1u << 18);             // SQ_PROGRAM_CNTL: param_gen
      w.Reg(0x2181, 0);                    // SQ_CONTEXT_MISC: param_gen_pos 0
      w.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(kSize) / 2.0f), Bits(kSize / 2.0f),
             Bits(1), Bits(0)});
      for (uint32_t round = 0; round < kRounds; ++round) {
        auto quad = [&](uint32_t q, uint32_t msaa) {
          w.Reg(0x2000, kSize | msaa << 16);  // RB_SURFACE_INFO: pitch, MSAA
          const float step = 1.0f + 0.25f * float(q) + 0.0625f * float(round);
          const float by[4] = {0.37f * step, 0.013f * step, std::ldexp(step, -23), 0.011f * step};
          const float from[4] = {-8.0f + float(q), 0.1f * step, 0, 0.2f};
          w.Put({Type3(pm4::SET_CONSTANT, 9), 0u << 16 | 1024});
          for (const float v : by) w.Put(Bits(v));
          for (const float v : from) w.Put(Bits(v));
          w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (quads + 64 * q) | 3, 2u | 16u << 2});
          w.DrawAuto(kTriangleStrip, 4);
        };
        quad(0, 1);
        quad(1, 0);
        quad(2, 1);
        w.Reg(0x2000, kSize | 1u << 16);
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
        for (uint32_t sample = 0; sample < 2; ++sample) {
          // Colour 0, the sample; k_16_16_16_16_FLOAT, 8-in-16.
          w.Put({Type0(0x2318, 4), sample << 4, dest + (2 * round + sample) * kImage, kSize | kSize << 16, 1u | 32u << 7});
          w.Reg(0x2208, 6);
          w.DrawAuto(8, 3);
          w.Reg(0x2208, 4);
        }
      }
      w.Run();
      for (uint32_t i = 0; i < 2 * kRounds; ++i) r2.WriteBackForTools(dest + i * kImage);
      r2.WaitIdle();
      halves[run].resize(kRounds * 2 * kImage / 2);
      std::memcpy(halves[run].data(), g_memory + dest, kRounds * 2 * kImage);
      for (uint16_t& h : halves[run]) h = std::byteswap(h);
      draws[run] = r2.stats().colour_copy_draws;
      half_draw |= !run && r2.half_copy().exact;
      loads += r2.stats().view_loads;
      failed += r2.stats().failed;
    }
    uint32_t differ = 0, untouched = 0, negative = 0, above_one = 0, denormal = 0, samples_differ = 0;
    const std::set<uint16_t> values(halves[0].begin(), halves[0].end());
    for (size_t i = 0; i < halves[0].size(); ++i) {
      const uint16_t h = halves[0][i], magnitude = h & 0x7FFF;
      differ += h != halves[1][i];
      untouched += h == 0xCDCD;
      negative += (h & 0x8000) && magnitude;
      above_one += !(h & 0x8000) && magnitude > 0x3C00;
      denormal += magnitude && magnitude < 0x400;
      if (i / (kImage / 2) % 2 == 0) samples_differ += h != halves[0][i + kImage / 2];
    }
    std::printf("gfx_render_tests: 2x 10-bit float colour (format %u) between rows and layers at scale %u: %u of %zu halves "
                "differ between the draw (%llu) and the copies (%llu); %zu values, %u below 0, %u above 1, %u denormal, "
                "%u differ between the samples, %u untouched (%u loads, %u failed)\n",
                format, scale, differ, halves[0].size(), (unsigned long long)draws[0], (unsigned long long)draws[1],
                values.size(), negative, above_one, denormal, samples_differ, untouched, loads, failed);
    CHECK(differ == 0 && untouched == 0 && failed == 0 && (half_draw ? draws[0] >= kRounds : draws[0] == 0) && draws[1] == 0 &&
          loads >= 2 * kRounds);
    CHECK(values.size() > 500 && negative > 0 && above_one > 0 && denormal > 0 && samples_differ > kSize * kSize / 4);
  }
  // CopyViews alone against a model of it on the CPU, over whole images: a 2x surface's rows and its layers filled with
  // words of their own (hashes: the depth, all 256 stencils; every half but the NaNs), then a rectangle copied one way.
  // Each texel inside has the exact bits of the texel the layout gives (a pixel row is `scale` rows of sample 0, then of
  // sample 1), each one outside keeps its depth, its 8 stencil bits or its halves, and so does the image copied from.
  // D24S8, D24FS8 (depths above 1 where the device keeps them) and k_2_10_10_10_FLOAT (AS_16_16_16_16 is the same
  // surface), scales 1 and 2, the two samples and the title's 2x drawn as one sample (layer 0 alone loaded, and read
  // for both samples on the way back), the host depth format the device chooses and D32S8. Four ways: the renderer's
  // choice (draws; half floats through the buffer where ProbeHalfCopy found their draws not exact), the same on a device
  // without stencil export (ANY360_NO_STENCIL_EXPORT=1, where this one has it), the copies through the buffer
  // (ANY360_VIEWS_LOAD_COPY=1: a depth load takes every row), and half floats alone kept off the draws
  // (ANY360_HALF_COPY_DRAW=0). The last kind holds all 65,536 half patterns, NaNs included: every one goes both ways at
  // both scales.
  {
    auto set_env = [](const char* name, const char* value) {
#ifdef _WIN32
      _putenv_s(name, value);
#else
      if (*value) setenv(name, value, 1);
      else unsetenv(name);
#endif
    };
    vk::Device no_export;
    if (device.stencil_export()) {
      set_env("ANY360_NO_STENCIL_EXPORT", "1");
      CHECK(no_export.Create(options) && !no_export.stencil_export());
      set_env("ANY360_NO_STENCIL_EXPORT", "");
    }
    auto hash = [](uint32_t i, uint32_t salt) {
      uint32_t h = i * 0x9E3779B9u + salt * 0x85EBCA6Bu;
      h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12, h *= 0x297A2D39u;
      return h ^ h >> 15;
    };
    struct Side {
      std::vector<uint8_t> texels, stencil;
      bool operator==(const Side&) const = default;
    };
    constexpr uint32_t kPitch = 40;
    constexpr uint32_t kWays = 4;
    const char* const ways[kWays] = {"the renderer's choice", "without stencil export", "copies through the buffer",
                                     "half floats kept off the draws"};
    const char* const kinds[4] = {"D24S8", "D24FS8", "k_2_10_10_10_FLOAT", "k_2_10_10_10_FLOAT, every half"};
    uint32_t cases[kWays] = {}, wrong_inside[kWays] = {}, wrong_outside[kWays] = {}, wrong_source[kWays] = {}, above_one = 0;
    uint64_t checked_inside[kWays] = {}, checked_outside[kWays] = {}, halves_checked[kWays] = {}, halves_changed[kWays] = {};
    std::map<std::pair<uint16_t, uint16_t>, uint32_t> half_changes;
    double probe_least = 1e9, probe_most = 0;
    std::string probe;
    const char* outer = std::getenv("ANY360_HALF_COPY_DRAW");
    const std::string half_setting = outer ? outer : "";
    for (const uint32_t scale : {1u, 2u})
    for (const bool one_sample : {false, true})
    for (const bool force_d32 : {false, true})
    for (uint32_t way = 0; way < kWays; ++way) {
      if (way == 1 && !device.stencil_export()) continue;  // way 0 is these draws
      if (way == 3 && force_d32) continue;                 // half floats alone
      vk::Device& on = way == 1 ? no_export : device;
      if (way == 1 && !on.device()) continue;
      set_env("ANY360_VIEWS_LOAD_COPY", way == 2 ? "1" : "");
      if (way == 3) set_env("ANY360_HALF_COPY_DRAW", "0");
      vk::VulkanRenderer r2(on, g_memory, kMemory, scale);
      if (force_d32) r2.SetDepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT);
      r2.SetGuestMsaaOneSample(one_sample);
      CHECK(r2.Initialize());
      set_env("ANY360_VIEWS_LOAD_COPY", "");
      set_env("ANY360_HALF_COPY_DRAW", half_setting.c_str());
      const vk::VulkanRenderer::HalfCopy& half = r2.half_copy();
      CHECK(half.measured == (way != 2) && (way < 2 || !half.exact));
      if (half.measured) probe_least = std::min(probe_least, half.ms), probe_most = std::max(probe_most, half.ms);
      if (way == 0) probe = half.Describe();
      for (uint32_t kind = 0; kind < 4; ++kind) {
        const bool depth = kind < 2, every_half = kind == 3;
        if (force_d32 && !depth) continue;
        if (way == 3 && depth) continue;
        const bool draws = depth ? way != 2 : half.exact;
        const vk::SurfaceKey key{depth ? 1024u : 0u, kPitch, depth ? kind : 3u, depth ? 1u : 0u};
        vk::VulkanRenderer::Surface* surface = r2.GetSurface(key);
        CHECK(surface != nullptr);
        if (!surface) continue;
        const uint32_t width = surface->image.width, height = surface->image.height, texel = depth ? 4 : 8, sc = scale;
        const size_t texels = size_t(width) * height;
        const bool d24 = surface->image.format == VK_FORMAT_D24_UNORM_S8_UINT;
        Side filled[2];  // the rows, the layers
        for (uint32_t side = 0; side < 2; ++side) {
          Side& f = filled[side];
          f.texels.resize(texels * texel);
          if (depth) f.stencil.resize(texels);
          for (size_t i = 0; i < texels; ++i) {
            const uint32_t h = hash(uint32_t(i), 2 * kind + side);
            if (depth) {
              const bool above = kind == 1 && !d24 && on.depth_unrestricted() && (h & 0xF) == 3;
              const uint32_t word = d24 ? h >> 8 : Bits(float(h >> 8) / 16777215.0f + (above ? 0.75f : 0.0f));
              above_one += above;
              std::memcpy(&f.texels[4 * i], &word, 4);
              f.stencil[i] = uint8_t(hash(uint32_t(i), 100 + 2 * kind + side));
            } else {
              uint32_t two[2] = {h, hash(uint32_t(i), 200 + side)};
              uint16_t halves[4];
              std::memcpy(halves, two, 8);
              for (uint32_t k = 0; k < 4; ++k) {
                uint16_t& v = halves[k];
                if (every_half) v = uint16_t((4 * i + k) * 0x9E37 + side);
                else if ((v & 0x7C00) == 0x7C00 && (v & 0x3FF)) v &= (v & 1) ? 0xFC00 : 0xBFFF;  // an infinity, or a number
              }
              std::memcpy(&f.texels[8 * i], halves, 8);
            }
          }
        }
        const int32_t w = int32_t(width), hr = int32_t(height), pixel = 2 * int32_t(sc);
        // Left, top, right, bottom in the rows image: no edge on a tile or a pixel row's first host row; one pixel; all.
        const int32_t rects[3][4] = {{7 * int32_t(sc) + 1, 5 * pixel + 1, w - 5, 37 * pixel - 1},
                                     {w - 1, 41 * pixel, w, 42 * pixel}, {0, 0, w, hr}};
        for (const auto& rect : rects)
        for (const bool into : {true, false}) {
          CHECK(r2.TransferViewsForTests(key, false, true, filled[0].texels, filled[0].stencil));
          CHECK(r2.TransferViewsForTests(key, true, true, filled[1].texels, filled[1].stencil));
          const vk::RendererStats before = r2.stats();
          CHECK(r2.CopyViewsForTests(key, rect, into));
          const vk::RendererStats after = r2.stats();
          const uint64_t drawn = depth ? after.depth_copy_draws - before.depth_copy_draws
                                       : after.colour_copy_draws - before.colour_copy_draws;
          CHECK(drawn == (draws ? 1u : 0u) && after.view_copies_buffer - before.view_copies_buffer == (draws ? 0u : 1u));
          CHECK(after.view_copies_by_rows == before.view_copies_by_rows && after.failed == before.failed);
          Side got[2];
          CHECK(r2.TransferViewsForTests(key, false, false, got[0].texels, got[0].stencil));
          CHECK(r2.TransferViewsForTests(key, true, false, got[1].texels, got[1].stencil));
          ++cases[way];
          wrong_source[way] += !(got[into ? 0 : 1] == filled[into ? 0 : 1]);
          const Side &from = filled[into ? 0 : 1], &kept = filled[into ? 1 : 0], &to = got[into ? 1 : 0];
          CHECK(to.texels.size() == kept.texels.size() && to.stencil.size() == kept.stencil.size());
          if (to.texels.size() != kept.texels.size() || to.stencil.size() != kept.stencil.size()) continue;
          const bool whole = way == 2 && depth && into;
          const uint32_t left = whole ? 0 : uint32_t(rect[0]), right = whole ? width : uint32_t(rect[2]);
          const uint32_t top = whole ? 0 : uint32_t(rect[1]) / (2 * sc);  // pixel rows
          const uint32_t bottom = whole ? height / (2 * sc) : (uint32_t(rect[3]) + 2 * sc - 1) / (2 * sc);
          const uint32_t layer_rows = height / 2;
          std::vector<bool> seen(every_half ? 65536 : 0);
          for (uint32_t row = 0; row < height; ++row) {  // the destination's: the rows, or layer 0's then layer 1's
            const uint32_t layer = into ? row / layer_rows : 0, y = into ? row % layer_rows : row;
            const uint32_t pixel_row = into ? y / sc : y / (2 * sc);
            const uint32_t sample = into ? layer : y % (2 * sc) / sc;
            const uint32_t source = into ? pixel_row * 2 * sc + layer * sc + y % sc
                                         : (one_sample ? 0 : sample) * layer_rows + pixel_row * sc + y % sc;
            const bool copied_row = pixel_row >= top && pixel_row < bottom && !(into && one_sample && layer == 1);
            for (uint32_t x = 0; x < width; ++x) {
              const bool copied = copied_row && x >= left && x < right;
              const Side& expect = copied ? from : kept;
              const size_t at = size_t(row) * width + x, e = copied ? size_t(source) * width + x : at;
              ++(copied ? checked_inside : checked_outside)[way];
              if (every_half && copied) {
                uint16_t is[4], was[4];
                std::memcpy(is, &to.texels[at * 8], 8), std::memcpy(was, &expect.texels[e * 8], 8);
                for (uint32_t k = 0; k < 4; ++k) {
                  seen[was[k]] = true;
                  ++halves_checked[way], halves_changed[way] += is[k] != was[k];
                  if (is[k] != was[k] && half_changes.size() < 4096) ++half_changes[{was[k], is[k]}];
                }
              }
              if (!std::memcmp(&to.texels[at * texel], &expect.texels[e * texel], texel) &&
                  (!depth || to.stencil[at] == expect.stencil[e])) {
                continue;
              }
              if (!(copied ? wrong_inside : wrong_outside)[way]++) {
                uint32_t a = 0, b = 0;
                std::memcpy(&a, &to.texels[at * texel], 4), std::memcpy(&b, &expect.texels[e * texel], 4);
                std::printf("gfx_render_tests: 2x copy, %s, %s %s, scale %u%s%s: first texel wrong %s the rectangle, row %u column "
                            "%u: %08X stencil %02X, not %08X %02X\n",
                            ways[way], kinds[kind], into ? "into the layers" : "into the rows", scale,
                            one_sample ? ", one sample" : "", d24 ? ", D24" : depth ? ", D32" : "", copied ? "inside" : "outside", row, x, a,
                            depth ? to.stencil[at] : 0, b, depth ? expect.stencil[e] : 0);
              }
            }
          }
          if (every_half && !one_sample && rect[2] == w && rect[3] == hr) CHECK(std::count(seen.begin(), seen.end(), true) == 65536);
        }
      }
    }
    for (uint32_t way = 0; way < kWays; ++way) {
      if (way == 1 && !device.stencil_export()) {
        std::printf("gfx_render_tests: 2x copies against the model, %s: the first way, this device has no stencil export\n", ways[way]);
        continue;
      }
      std::printf("gfx_render_tests: 2x copies against the model, %s: %u cases, %u of %llu texels wrong inside the rectangle, %u of "
                  "%llu outside, %u sources changed; every half pattern: %llu copied, %llu changed\n",
                  ways[way], cases[way], wrong_inside[way], (unsigned long long)checked_inside[way], wrong_outside[way],
                  (unsigned long long)checked_outside[way], wrong_source[way],
                  (unsigned long long)halves_checked[way], (unsigned long long)halves_changed[way]);
      // Scales, samples; three rectangles each way over the two depths and the two colours, then the two depths in D32S8.
      CHECK(cases[way] == 2 * 2 * 3 * 2 * (way == 3 ? 2 : 4 + 2) && wrong_inside[way] == 0 && wrong_outside[way] == 0 &&
            wrong_source[way] == 0);
      CHECK(halves_checked[way] > 0 && halves_changed[way] == 0);
    }
    std::printf("gfx_render_tests: %s; %.2f to %.2f ms a renderer\n", probe.c_str(), probe_least, probe_most);
    std::printf("gfx_render_tests: 2x copies against the model: %u depths above 1; halves changed, the first:", above_one);
    uint32_t shown = 0;
    for (const auto& [change, n] : half_changes) {
      if (shown++ < 8) std::printf(" %04X->%04X", change.first, change.second);
    }
    std::printf("\n");
  }
  // NaNs a pixel shader writes into a k_2_10_10_10_FLOAT 2x surface (a half-float image, which holds them; the
  // console's format has none): a 2x pass, a 1x pass over half its EDRAM, a 2x pass over a corner, each of its own
  // constants (quiet and signalling NaNs of both signs, infinities, -0), both samples resolved to k_16_16_16_16_FLOAT,
  // k_2_10_10_10 and k_8_8_8_8: what the draws and the copies through the buffer give, with both samples and with the
  // title's 2x drawn as one (both samples' resolves then the same).
  for (const bool one_sample : {false, true})
  for (const uint32_t scale : {1u, 2u}) {
    auto set_env = [](const char* name, const char* value) {
#ifdef _WIN32
      _putenv_s(name, value);
#else
      if (*value) setenv(name, value, 1);
      else unsetenv(name);
#endif
    };
    const uint32_t quads = kVertices + 0x3200, rect = kVertices + 0x3100;
    const float quad_box[3][4] = {{-1, -1, 1, 1}, {-1, 0, 1, 1}, {-1, 0.5f, 0.25f, 1}};  // left, bottom, right, top
    for (uint32_t q = 0; q < 3; ++q) {
      for (uint32_t i = 0; i < 4; ++i) {
        const float v[4] = {quad_box[q][i & 1 ? 2 : 0], quad_box[q][i & 2 ? 3 : 1], 0.5f, 1};
        for (uint32_t k = 0; k < 4; ++k) SetBig(quads + 64 * q + 16 * i + 4 * k, Bits(v[k]));
      }
    }
    const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    const uint32_t constants[3][4] = {{0x7FC00000, 0xFFC00000, 0x7F802000, Bits(0.5f)},
                                      {0x7FD54000, Bits(0.25f), 0xFFA0E000, 0x7FC00000},
                                      {0x7F800000, 0xFF800000, 0x80000000, 0x7FFFE000}};
    struct Dest {
      const char* name;
      uint32_t info, bytes;
    };
    const Dest dests[3] = {{"k_16_16_16_16_FLOAT", 1u | 32u << 7, 8}, {"k_2_10_10_10", 2u | 7u << 7, 4}, {"k_8_8_8_8", 2u | 6u << 7, 4}};
    constexpr uint32_t kStep = kSize * kSize * 8;
    const uint32_t dest = 0x1A0000;
    std::vector<uint8_t> resolved[2];
    uint64_t draws[2] = {};
    uint32_t failed = 0;
    bool half_draw = false;
    for (const uint32_t run : {0u, 1u}) {
      set_env("ANY360_VIEWS_LOAD_COPY", run ? "1" : "");
      vk::VulkanRenderer r2(device, g_memory, kMemory, scale);
      r2.SetGuestMsaaOneSample(one_sample);
      CHECK(r2.Initialize());
      set_env("ANY360_VIEWS_LOAD_COPY", "");
      CommandProcessor c(g_memory);
      c.SetRenderer(&r2);
      c.InitializeRingBuffer({}, kRing, 12);
      Scene w{c};
      std::memset(g_memory + dest, 0xCD, 6 * kStep);
      w.Defaults();
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Reg(0x2001, 3u << 16 | 1536);  // RB_COLOR_INFO: k_2_10_10_10_FLOAT
      w.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(kSize) / 2.0f), Bits(kSize / 2.0f),
             Bits(1), Bits(0)});
      for (uint32_t q = 0; q < 3; ++q) {
        w.Reg(0x2000, kSize | (q == 1 ? 0u : 1u) << 16);  // RB_SURFACE_INFO: 2x, 1x, 2x
        w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, constants[q][0], constants[q][1], constants[q][2], constants[q][3]});
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (quads + 64 * q) | 3, 2u | 16u << 2});
        w.DrawAuto(kTriangleStrip, 4);
      }
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      for (uint32_t i = 0; i < 6; ++i) {
        w.Put({Type0(0x2318, 4), (i & 1) << 4, dest + i * kStep, kSize | kSize << 16, dests[i / 2].info});
        w.Reg(0x2208, 6);
        w.DrawAuto(8, 3);
        w.Reg(0x2208, 4);
      }
      w.Run();
      for (uint32_t i = 0; i < 6; ++i) r2.WriteBackForTools(dest + i * kStep);
      r2.WaitIdle();
      resolved[run].assign(g_memory + dest, g_memory + dest + 6 * kStep);
      draws[run] = r2.stats().colour_copy_draws;
      half_draw |= !run && r2.half_copy().exact;
      failed += r2.stats().failed;
    }
    std::set<uint16_t> patterns[2];
    std::map<std::pair<uint16_t, uint16_t>, uint32_t> changes;  // [copies, draws]
    uint32_t differ[3] = {}, not_nan = 0, samples_differ = 0;
    for (uint32_t i = 0; i < 6; ++i) {
      const uint32_t bytes = dests[i / 2].bytes, unit = i < 2 ? 2 : 4;
      for (uint32_t at = 0; at < kSize * kSize * bytes; at += unit) {
        const uint8_t *a = &resolved[0][i * kStep + at], *b = &resolved[1][i * kStep + at];
        const bool same = !std::memcmp(a, b, unit);
        differ[i / 2] += !same;
        if (!(i & 1)) samples_differ += std::memcmp(a, a + kStep, unit) != 0;
        if (i >= 2) continue;
        const uint16_t h[2] = {uint16_t(a[0] << 8 | a[1]), uint16_t(b[0] << 8 | b[1])};
        bool is_nan[2];
        for (uint32_t k = 0; k < 2; ++k) {
          is_nan[k] = (h[k] & 0x7C00) == 0x7C00 && (h[k] & 0x3FF);
          if (is_nan[k]) patterns[k].insert(h[k]);
        }
        if (!same) ++changes[{h[1], h[0]}], not_nan += !is_nan[0] || !is_nan[1];
      }
    }
    std::printf("gfx_render_tests: NaNs drawn into a 2x k_2_10_10_10_FLOAT at scale %u%s: draws (%llu) against copies (%llu):", scale,
                one_sample ? ", one sample" : "", (unsigned long long)draws[0], (unsigned long long)draws[1]);
    for (uint32_t k = 0; k < 3; ++k) std::printf(" %u units of %s differ;", differ[k], dests[k].name);
    std::printf(" NaN patterns %zu and %zu, %u differences not NaN to NaN, %u units differ between the samples (%u failed):",
                patterns[0].size(), patterns[1].size(), not_nan, samples_differ, failed);
    for (const auto& [change, n] : changes) std::printf(" %04X->%04X x%u", change.first, change.second, n);
    std::printf("\n");
    CHECK(failed == 0 && (draws[0] > 0) == half_draw && draws[1] == 0 && not_nan == 0 && differ[1] == 0 && differ[2] == 0);
    CHECK(!one_sample || samples_differ == 0);
    CHECK(differ[0] == 0);
  }
  // Depth between two single-sample surfaces over the same EDRAM, at 640x352 (Far Cry 3's half-resolution target;
  // smaller surfaces do not show a stale AMD depth cache): A at tile 1024 drawn at 0.5, B 11 tile rows further (A's rows
  // 176 on) drawn sloped along x, then A again at 0.45 tested LESS: its rows 176 on are B's, taken in from it before the
  // draw. Rows 0-191 of A resolved, the same words whether the rows come across by a draw (where the device exports
  // stencil) or by the image copy (ANY360_DEPTH_COPY_IMAGE=1).
  {
    auto set_env = [](const char* name, const char* value) {
#ifdef _WIN32
      _putenv_s(name, value);
#else
      if (*value) setenv(name, value, 1);
      else unsetenv(name);
#endif
    };
    constexpr uint32_t kWide = 640, kTall = 352, kRead = 192, kSplit = 176;
    const uint32_t quads = kVertices + 0x3400, rect = kVertices + 0x3300, dest = 0x180000;
    const float depth_of[3] = {0.5f, 0.3f, 0.45f};
    for (uint32_t q = 0; q < 3; ++q) {
      const float xs[4] = {-1, 1, -1, 1}, ys[4] = {-1, -1, 1, 1};
      for (uint32_t i = 0; i < 4; ++i) {
        const float v[4] = {xs[i], ys[i], depth_of[q] + (q == 1 ? 0.1f * xs[i] : 0.0f), 1};
        for (uint32_t k = 0; k < 4; ++k) SetBig(quads + 64 * q + 16 * i + 4 * k, Bits(v[k]));
      }
    }
    const float rv[3][2] = {{0, 0}, {float(kWide), 0}, {float(kWide), float(kRead)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    std::vector<uint32_t> words[2];
    uint64_t draws[2] = {};
    uint32_t failed = 0, copies = 0;
    for (const uint32_t run : {0u, 1u}) {
      set_env("ANY360_DEPTH_COPY_IMAGE", run ? "1" : "");
      vk::VulkanRenderer r2(device, g_memory, kMemory, 1);
      CHECK(r2.Initialize());
      set_env("ANY360_DEPTH_COPY_IMAGE", "");
      CommandProcessor c(g_memory);
      c.SetRenderer(&r2);
      c.InitializeRingBuffer({}, kRing, 12);
      Scene w{c};
      std::memset(g_memory + dest, 0xCD, kWide * kRead * 4);
      w.Defaults();
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Reg(kRbColorMask, 0);
      w.Reg(0x2000, kWide);
      w.Put({Type0(0x210F, 6), Bits(kWide / 2.0f), Bits(kWide / 2.0f), Bits(-float(kTall) / 2.0f), Bits(kTall / 2.0f),
             Bits(1), Bits(0)});
      w.Put({Type0(0x200E, 2), 0, kTall << 16 | kWide});
      w.Put({Type0(0x2080, 3), 0, 0, kTall << 16 | kWide});
      auto quad = [&](uint32_t q, uint32_t base, uint32_t depth_control) {
        w.Reg(0x2002, base);  // RB_DEPTH_INFO: D24S8
        w.Reg(kRbDepthControl, depth_control);
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (quads + 64 * q) | 3, 2u | 16u << 2});
        w.DrawAuto(kTriangleStrip, 4);
      };
      quad(0, 1024, 1u << 1 | 1u << 2 | 7u << 4);                   // A: 0.5 (z_enable, z_write, ALWAYS)
      quad(1, 1024 + kSplit / 16 * kWide / 80, 1u << 1 | 1u << 2 | 7u << 4);  // B: 0.2-0.4 over A's rows 176 on
      quad(2, 1024, 1u << 1 | 1u << 2 | 1u << 4);                   // A: 0.45 where nearer (LESS)
      w.Reg(0x2002, 1024);
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      w.Put({Type0(0x2318, 4), 4u, dest, kWide | kRead << 16, 2u | 22u << 7});  // depth, k_24_8, 8-in-32
      w.Reg(0x2208, 6);
      w.DrawAuto(8, 3);
      w.Reg(0x2208, 4);
      w.Run();
      r2.WriteBackForTools(dest);
      r2.WaitIdle();
      for (uint32_t y = 0; y < kRead; ++y) {
        for (uint32_t x = 0; x < kWide; ++x) {
          uint32_t word;
          std::memcpy(&word, g_memory + dest + vk::TiledOffset2D(int32_t(x), int32_t(y), kWide, 2), 4);
          words[run].push_back(std::byteswap(word) >> 8);
        }
      }
      draws[run] = r2.stats().depth_copy_draws;
      copies += r2.stats().edram_alias_copies;
      failed += r2.stats().failed;
    }
    uint32_t differ = 0, top_wrong = 0, below = 0;
    const uint32_t near = words[0][0];
    std::set<uint32_t> lower;
    for (uint32_t i = 0; i < kWide * kRead; ++i) {
      differ += words[0][i] != words[1][i];
      if (i / kWide < kSplit) {
        top_wrong += words[0][i] != near;
      } else {
        below += words[0][i] < near;
        lower.insert(words[0][i]);
      }
    }
    std::printf("gfx_render_tests: depth between single-sample surfaces over one EDRAM, 640x352: %u of %u words differ "
                "between the draw (%llu) and the image copy (%llu); %u above row 176 not 0.45, %u of %u below it "
                "nearer (%zu values); %u alias copies, %u failed\n",
                differ, kWide * kRead, (unsigned long long)draws[0], (unsigned long long)draws[1], top_wrong, below,
                kWide * (kRead - kSplit), lower.size(), copies, failed);
    CHECK(std::abs(double(near) / 0xFFFFFF - 0.45) < 1e-4);
    CHECK(failed == 0 && differ == 0 && top_wrong == 0 && below == kWide * (kRead - kSplit) && lower.size() > 16 && copies >= 2);
    CHECK(draws[1] == 0 && (!device.stencil_export() || draws[0] > 0));
  }
  // 2x MSAA sample positions. The console's sample 0 of a 2x pixel lies at (-0.25, +0.25) of a pixel from its centre
  // (window coordinates, y down), sample 1 at (+0.25, -0.25). A title that moves its 2x viewport by the sample's
  // offset sees, in that sample, what a 1x pass sees at the pixel's centre, to the bit: Mirror's Edge resolves the
  // depth of sample 0 of its 2x scene, writes it back through a 1x pass and tests its lights GEQUAL against it (black
  // walls when the sample was elsewhere). A plane sloped along x and y, drawn at 1x, then at 2x moved by sample 0's
  // offset and by sample 1's, each depth resolved (the 2x ones of that sample): the same words everywhere, at
  // resolution scales 1 and 2.
  for (const uint32_t scale : {1u, 2u}) {
    vk::VulkanRenderer r2(device, g_memory, kMemory, scale);
    CHECK(r2.Initialize());
    CommandProcessor c(g_memory);
    c.SetRenderer(&r2);
    c.InitializeRingBuffer({}, kRing, 12);
    Scene w{c};
    const uint32_t plane = kVertices + 0x3000, rect = kVertices + 0x3100;
    const uint32_t dests[3] = {0x1C0000, 0x1C4000, 0x1C8000};  // 1x, 2x sample 0, 2x sample 1
    const float xs[4] = {-1, 1, -1, 1}, ys[4] = {-1, -1, 1, 1};
    for (uint32_t i = 0; i < 4; ++i) {
      const float v[4] = {xs[i], ys[i], 0.5f + 0.3f * xs[i] + 0.15f * ys[i], 1};
      for (uint32_t k = 0; k < 4; ++k) SetBig(plane + 16 * i + 4 * k, Bits(v[k]));
    }
    const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    const struct {
      uint32_t msaa, sample;
      float dx, dy;
    } passes[3] = {{0, 0, 0, 0}, {1, 0, -0.25f, 0.25f}, {1, 1, 0.25f, -0.25f}};
    for (uint32_t p = 0; p < 3; ++p) {
      std::memset(g_memory + dests[p], 0xCD, kSize * kSize * 4);
      CHECK(r2.ClearDepthStencil({1024, kSize, 0, 1}, 1.0f, 0));
      w.Defaults();
      w.Reg(0x2000, kSize | passes[p].msaa << 16);  // RB_SURFACE_INFO: pitch, MSAA
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Reg(kRbColorMask, 0);
      w.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
      w.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f + passes[p].dx), Bits(-float(kSize) / 2.0f),
             Bits(kSize / 2.0f + passes[p].dy), Bits(1), Bits(0)});
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, plane | 3, 2u | 16u << 2});
      w.DrawAuto(kTriangleStrip, 4);
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      // Control: depth, the sample; k_24_8, 8-in-32.
      w.Put({Type0(0x2318, 4), 4u | passes[p].sample << 4, dests[p], kSize | kSize << 16, 2u | 22u << 7});
      w.Reg(0x2208, 6);
      w.DrawAuto(8, 3);
      w.Reg(0x2208, 4);
      w.Reg(kRbColorMask, 0xF);
      w.Run();
      r2.WriteBackForTools(dests[p]);
      r2.WaitIdle();
    }
    CHECK(r2.stats().failed == 0);
    uint32_t differ[2] = {}, sloped = 0;
    uint32_t first = 0, previous = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        uint32_t words[3];
        for (uint32_t p = 0; p < 3; ++p) {
          std::memcpy(&words[p], g_memory + dests[p] + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2), 4);
          words[p] = std::byteswap(words[p]) >> 8;
        }
        differ[0] += words[1] != words[0];
        differ[1] += words[2] != words[0];
        if (x == 0 && y == 0) first = words[0];
        sloped += x > 0 && words[0] != previous;
        previous = words[0];
      }
    }
    const vk::RendererStats& st = r2.stats();
    std::printf("gfx_render_tests: 2x sample positions at scale %u: %u (sample 0) and %u (sample 1) of %u depth words "
                "differ from 1x (%06X at the corner, %u steps); layers loaded %u times, copied back %u\n", scale,
                differ[0], differ[1], kSize * kSize, first, sloped, st.view_loads, st.view_resolves);
    CHECK(differ[0] == 0 && differ[1] == 0 && sloped > kSize * kSize / 2 && first != 0xCDCDCD);
    // The layers loaded from the rows once, when made (the clear before the second 2x pass clears them too), within
    // a batch (through the buffer, not a copy a row); the depth resolves read the sample's layer itself (nothing
    // copied back into the rows).
    CHECK(st.view_loads == 1 && st.view_resolves == 0 && st.view_copies_by_rows == 0);
    CHECK(st.draws_guest_2x == 2 && st.draws_guest_4x == 0 && st.draws > st.draws_guest_2x);
    // The same 2x surface drawn at 1x in between, a pass that only tests its depth (no depth write, a colour target
    // written): its rows get the layers' depth first (it reads them), and the 2x pass after it loads nothing (nothing
    // was written in the rows); sample 0's depth resolved again is still the 1x pass's.
    {
      const uint32_t loads = st.view_loads, backs = st.view_resolves, dest = 0x1CC000;
      std::memset(g_memory + dest, 0xCD, kSize * kSize * 4);
      CHECK(r2.ClearDepthStencil({1024, kSize, 0, 1}, 1.0f, 0));
      const uint32_t loads_cleared = r2.stats().view_loads;
      w.Defaults();
      // 2x at sample 0's offset, ALWAYS: the layers' depth newer than the rows.
      w.Reg(0x2000, kSize | 1u << 16);
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Reg(kRbColorMask, 0);
      w.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);
      w.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f - 0.25f), Bits(-float(kSize) / 2.0f),
             Bits(kSize / 2.0f + 0.25f), Bits(1), Bits(0)});
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, plane | 3, 2u | 16u << 2});
      w.DrawAuto(kTriangleStrip, 4);
      w.Reg(kRbColorMask, 0xF);
      w.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(kSize) / 2.0f), Bits(kSize / 2.0f), Bits(1), Bits(0)});
      w.Reg(0x2000, kSize);  // 1x
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Reg(kRbDepthControl, 1u << 1 | 6u << 4);  // z_enable, GEQUAL, no write
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, plane | 3, 2u | 16u << 2});
      w.DrawAuto(kTriangleStrip, 4);
      w.Reg(0x2000, kSize | 1u << 16);  // 2x again, the same draw
      w.Reg(kRbColorMask, 0);
      w.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);
      w.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f - 0.25f), Bits(-float(kSize) / 2.0f),
             Bits(kSize / 2.0f + 0.25f), Bits(1), Bits(0)});
      w.DrawAuto(kTriangleStrip, 4);
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      w.Put({Type0(0x2318, 4), 4u, dest, kSize | kSize << 16, 2u | 22u << 7});
      w.Reg(0x2208, 6);
      w.DrawAuto(8, 3);
      w.Reg(0x2208, 4);
      w.Reg(kRbColorMask, 0xF);
      w.Run();
      r2.WriteBackForTools(dest);
      r2.WaitIdle();
      uint32_t wrong = 0;
      for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
          uint32_t a, b;
          std::memcpy(&a, g_memory + dest + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2), 4);
          std::memcpy(&b, g_memory + dests[0] + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2), 4);
          wrong += (std::byteswap(a) >> 8) != (std::byteswap(b) >> 8);
        }
      }
      const vk::RendererStats& after = r2.stats();
      std::printf("gfx_render_tests: 2x, 1x depth test, 2x at scale %u: %u depth words differ, layers loaded %u times, "
                  "copied back %u (%u failed)\n", scale, wrong, after.view_loads - loads, after.view_resolves - backs,
                  after.failed);
      CHECK(wrong == 0 && after.view_loads == loads_cleared && loads_cleared == loads && after.view_resolves == backs + 1 &&
            after.failed == 0);
    }
  }
  // One sample of a 2x D24FS8 surface drawn as views, resolved on the GPU as k_8_8_8_8 (depth << 8 | stencil) in two
  // bands into one destination: a sloped plane at stencil 5A, drawn at 1x and resolved whole, then at 2x moved by
  // sample 0's offset and by sample 1's, each sample's two bands resolved. Every word of either sample is the 1x
  // word (float24 depth and stencil), at resolution scales 1 and 2, and nothing is copied back into the rows.
  for (const uint32_t scale : {1u, 2u}) {
    vk::VulkanRenderer r2(device, g_memory, kMemory, scale);
    CHECK(r2.Initialize());
    CommandProcessor c(g_memory);
    c.SetRenderer(&r2);
    c.InitializeRingBuffer({}, kRing, 12);
    Scene w{c};
    r2.SetResolveTiming(true);
    const uint32_t plane = kVertices + 0x3000, bands = kVertices + 0x3200;
    const uint32_t dests[3] = {0x1D0000, 0x1D4000, 0x1D8000};  // 1x, 2x sample 0, 2x sample 1
    const float xs[4] = {-1, 1, -1, 1}, ys[4] = {-1, -1, 1, 1};
    for (uint32_t i = 0; i < 4; ++i) {
      const float v[4] = {xs[i], ys[i], 0.5f + 0.3f * xs[i] + 0.15f * ys[i], 1};
      for (uint32_t k = 0; k < 4; ++k) SetBig(plane + 16 * i + 4 * k, Bits(v[k]));
    }
    // Rectangles: the whole surface, its upper half, its lower half.
    const float rv[3][3][2] = {{{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}},
                               {{0, 0}, {float(kSize), 0}, {float(kSize), kSize / 2.0f}},
                               {{0, kSize / 2.0f}, {float(kSize), kSize / 2.0f}, {float(kSize), float(kSize)}}};
    for (uint32_t r = 0; r < 3; ++r) {
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(bands + 24 * r + 8 * i, Bits(rv[r][i][0]));
        SetBig(bands + 24 * r + 8 * i + 4, Bits(rv[r][i][1]));
      }
    }
    const struct {
      uint32_t msaa, sample;
      float dx, dy;
    } passes[3] = {{0, 0, 0, 0}, {1, 0, -0.25f, 0.25f}, {1, 1, 0.25f, -0.25f}};
    for (uint32_t p = 0; p < 3; ++p) {
      std::memset(g_memory + dests[p], 0xCD, kSize * kSize * 4);
      CHECK(r2.ClearDepthStencil({1024, kSize, 1, 1}, 1.0f, 0));
      w.Defaults();
      w.Reg(0x2000, kSize | passes[p].msaa << 16);  // RB_SURFACE_INFO: pitch, MSAA
      w.Reg(0x2002, 1u << 16 | 1024);              // RB_DEPTH_INFO: D24FS8 at EDRAM tile 1024
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Reg(kRbColorMask, 0);
      w.Reg(kRbStencilRefMask, 0xFFu << 16 | 0xFFu << 8 | 0x5A);
      // stencil on, ALWAYS, REPLACE on pass; z_enable, z_write, ALWAYS
      w.Reg(kRbDepthControl, 1u | 1u << 1 | 1u << 2 | 7u << 4 | 7u << 8 | 2u << 14);
      w.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f + passes[p].dx), Bits(-float(kSize) / 2.0f),
             Bits(kSize / 2.0f + passes[p].dy), Bits(1), Bits(0)});
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, plane | 3, 2u | 16u << 2});
      w.DrawAuto(kTriangleStrip, 4);
      w.Reg(kRbDepthControl, 0);
      // The 1x pass resolved whole, a 2x one in its two bands. Control: depth, the sample; k_8_8_8_8, 8-in-32.
      for (uint32_t band = p ? 1 : 0; band <= (p ? 2u : 0u); ++band) {
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, (bands + 24 * band) | 3, 2u | 6u << 2});
        w.Put({Type0(0x2318, 4), 4u | passes[p].sample << 4, dests[p], kSize | kSize << 16, 2u | 6u << 7});
        w.Reg(0x2208, 6);
        w.DrawAuto(8, 3);
        w.Reg(0x2208, 4);
      }
      w.Reg(kRbColorMask, 0xF);
      w.Run();
      r2.WriteBackForTools(dests[p]);
      r2.WaitIdle();
    }
    CHECK(r2.stats().failed == 0);
    uint32_t differ[2] = {}, stencil_wrong = 0, sloped = 0, first = 0, previous = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
      for (uint32_t x = 0; x < kSize; ++x) {
        uint32_t words[3];
        for (uint32_t p = 0; p < 3; ++p) {
          std::memcpy(&words[p], g_memory + dests[p] + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2), 4);
          words[p] = std::byteswap(words[p]);
          stencil_wrong += (words[p] & 0xFF) != 0x5A;
        }
        differ[0] += words[1] != words[0];
        differ[1] += words[2] != words[0];
        if (x == 0 && y == 0) first = words[0];
        sloped += x > 0 && words[0] != previous;
        previous = words[0];
      }
    }
    const vk::RendererStats& st = r2.stats();
    std::printf("gfx_render_tests: 2x D24FS8 one-sample depth resolve in bands at scale %u: %u (sample 0) and %u "
                "(sample 1) of %u words differ from 1x, %u stencil bytes wrong (%08X at the corner, %u steps); copied "
                "back %u\n", scale, differ[0], differ[1], kSize * kSize, stencil_wrong, first, sloped, st.view_resolves);
    CHECK(differ[0] == 0 && differ[1] == 0 && stencil_wrong == 0 && sloped > kSize * kSize / 2 && first != 0xCDCDCDCD);
    CHECK(st.view_resolves == 0 && st.view_copies_by_rows == 0);
    // Resolve timing: the four band resolves under their path, its dispatch timed apart.
    uint32_t bands_resolved = 0;
    for (const auto& [path, count] : r2.resolve_paths()) {
      if (path.find("depth target format 1 ") != std::string::npos && path.find("one sample, 64x32") != std::string::npos) {
        bands_resolved += count;
      }
    }
    uint64_t dispatch_ns = 0;
    for (const auto& [name, ns] : r2.ResolvePathGpuNs()) {
      if (name.find("one sample, 64x32 |dispatch") != std::string::npos) dispatch_ns += ns;
    }
    std::printf("gfx_render_tests: resolve timing at scale %u: %u band resolves, their dispatches %llu ns\n", scale,
                bands_resolved, (unsigned long long)dispatch_ns);
    CHECK(bands_resolved == 4 && dispatch_ns > 0);
  }
  // A 2x k_16_16_16_16_FLOAT target resolved to a k_16_16_16_16_FLOAT texture with an exponent bias of -3, straight
  // from its layers (one compute pass: the two samples averaged, times 2^bias) and through its rows (ANY360_VIEWS_
  // RESOLVE_ROWS=1: the layers copied into the rows, blitted, scaled). A full quad in one colour, then a sloped
  // triangle in another: inside either, each texel is the colour times 1/8; along the triangle's edges a pixel's
  // samples differ and the resolve averages them. At scale 1 both paths write the same words, and the one from the
  // layers copies nothing into the rows. At scale 2 a host texel is the average of the two samples at its place
  // (through the rows, the upper half of a pixel was sample 0 and the lower half sample 1): every texel inside the
  // shapes is the scale-1 word.
  {
    auto set_env = [](const char* name, const char* value) {
#ifdef _WIN32
      _putenv_s(name, value);
#else
      if (*value) setenv(name, value, 1);
      else unsetenv(name);
#endif
    };
    const uint32_t tri = kVertices + 0x3200, rect = kVertices + 0x3300, dest = 0x1D0000;
    const float tv[3][4] = {{-1, -1, 0.5f, 1}, {1, -0.6f, 0.5f, 1}, {-0.3f, 1, 0.5f, 1}};
    for (uint32_t i = 0; i < 3; ++i) {
      for (uint32_t k = 0; k < 4; ++k) SetBig(tri + 16 * i + 4 * k, Bits(tv[i][k]));
    }
    const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    // Half floats exactly, and their averages too: no rounding anywhere (how a pixel shader's output or a blit rounds
    // to half floats is the driver's).
    const float colour_a[4] = {1.0f, 0.125f, 0.375f, 1.0f}, colour_b[4] = {0.25f, 0.75f, 3.0f, 0.5f};
    // The halves a texel of one colour holds: the colour as the target holds it (a half float, round to nearest
    // even), times 1/8 (three less in the exponent).
    auto half = [](float f) {
      const uint32_t b = std::bit_cast<uint32_t>(f);
      const uint32_t sign = (b >> 16) & 0x8000, mantissa = b & 0x7FFFFF;
      const int32_t exponent = int32_t((b >> 23) & 0xFF) - 127 + 15;
      uint32_t h = sign | uint32_t(exponent) << 10 | mantissa >> 13;
      const uint32_t rest = mantissa & 0x1FFF;
      if (rest > 0x1000 || (rest == 0x1000 && (h & 1))) ++h;
      return uint16_t(h);
    };
    uint64_t word_a = 0, word_b = 0;
    for (uint32_t c = 0; c < 4; ++c) {
      word_a |= uint64_t(uint16_t(half(colour_a[c]) - (3u << 10))) << (16 * c);
      word_b |= uint64_t(uint16_t(half(colour_b[c]) - (3u << 10))) << (16 * c);
    }
    std::vector<uint64_t> words[2][2];  // [scale - 1][through the rows]
    uint32_t direct[2][2] = {}, backs[2][2] = {}, failed = 0;
    for (const uint32_t scale : {1u, 2u}) {
      for (const bool rows : {false, true}) {
        set_env("ANY360_VIEWS_RESOLVE_ROWS", rows ? "1" : "");
        vk::VulkanRenderer r2(device, g_memory, kMemory, scale);
        CHECK(r2.Initialize());
        set_env("ANY360_VIEWS_RESOLVE_ROWS", "");
        CommandProcessor c(g_memory);
        c.SetRenderer(&r2);
        c.InitializeRingBuffer({}, kRing, 12);
        Scene w{c};
        std::memset(g_memory + dest, 0xCD, kSize * kSize * 8);
        w.Defaults();
        w.Reg(0x2000, kSize | 1u << 16);    // RB_SURFACE_INFO: pitch, 2x MSAA
        w.Reg(0x2001, 7u << 16 | 1536);     // RB_COLOR_INFO: k_16_16_16_16_FLOAT at tile 1536
        w.Shader(0, t::BuildFetchPositionShader());
        w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
        w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(colour_a[0]), Bits(colour_a[1]), Bits(colour_a[2]), Bits(colour_a[3])});
        w.Vertices(0);
        w.DrawAuto(kTriangleStrip, 4);
        w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(colour_b[0]), Bits(colour_b[1]), Bits(colour_b[2]), Bits(colour_b[3])});
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, tri | 3, 2u | 16u << 2});
        w.DrawAuto(4, 3);  // a triangle list
        w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
        // Control (colour 0, samples 0 and 1 averaged), base, pitch | height, info: endian 8-in-16,
        // k_16_16_16_16_FLOAT, exponent bias -3.
        w.Put({Type0(0x2318, 4), 4u << 4, dest, kSize | kSize << 16, 1u | 32u << 7 | 0x3Du << 16});
        w.Reg(0x2208, 6);
        w.DrawAuto(8, 3);
        w.Reg(0x2208, 4);
        w.Run();
        r2.WriteBackForTools(dest);
        r2.WaitIdle();
        std::vector<uint64_t>& out = words[scale - 1][rows];
        for (uint32_t y = 0; y < kSize; ++y) {
          for (uint32_t x = 0; x < kSize; ++x) {
            const uint8_t* texel = g_memory + dest + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 3);
            uint64_t word = 0;
            for (uint32_t k = 0; k < 4; ++k) word |= uint64_t(uint16_t(texel[2 * k] << 8 | texel[2 * k + 1])) << (16 * k);
            out.push_back(word);
          }
        }
        direct[scale - 1][rows] = r2.stats().view_direct_resolves;
        backs[scale - 1][rows] = r2.stats().view_resolves;
        failed += r2.stats().failed;
      }
    }
    uint32_t differ = 0, pure_a = 0, pure_b = 0, mixed = 0, inside_differ = 0, inside = 0;
    for (size_t i = 0; i < words[0][0].size(); ++i) {
      const uint64_t v = words[0][0][i];
      differ += v != words[0][1][i];
      pure_a += v == word_a, pure_b += v == word_b;
      mixed += v != word_a && v != word_b;
      // Away from the edges (its neighbours the same colour at scale 1): the same word at scale 2.
      const uint32_t x = uint32_t(i % kSize), y = uint32_t(i / kSize);
      bool deep = (v == word_a || v == word_b) && x > 0 && y > 0 && x + 1 < kSize && y + 1 < kSize;
      for (int32_t dy = -1; deep && dy <= 1; ++dy) {
        for (int32_t dx = -1; deep && dx <= 1; ++dx) deep = words[0][0][(y + dy) * kSize + (x + dx)] == v;
      }
      if (deep) {
        ++inside;
        inside_differ += words[1][0][i] != v;
      }
    }
    std::printf("gfx_render_tests: 2x k_16_16_16_16_FLOAT resolve, bias -3, from the layers: %u of %u words differ from "
                "the copy through the rows at scale 1 (%u of one colour, %u of the other, %u averaged at edges); "
                "%u resolves from the layers, %u copies into the rows; at scale 2, %u of %u texels away from the edges "
                "differ from scale 1 (%u failed)\n",
                differ, kSize * kSize, pure_a, pure_b, mixed, direct[0][0], backs[0][0], inside_differ, inside, failed);
    CHECK(failed == 0 && differ == 0 && pure_a > kSize * kSize / 4 && pure_b > kSize * kSize / 4 && mixed > 0);
    CHECK(direct[0][0] == 1 && backs[0][0] == 0 && direct[0][1] == 0 && backs[0][1] >= 1);
    CHECK(direct[1][0] == 1 && backs[1][0] == 0 && inside > kSize * kSize / 2 && inside_differ == 0);
  }
  // The same resolve of a k_8_8_8_8 2x surface (a format the pass stores without a format qualifier): two colours
  // whose bytes sum to even numbers, so every average is a whole byte (no rounding rule involved). From the layers
  // and through the rows, every word is the same at scale 1; the one from the layers copies nothing into the rows.
  if (device.storage_write_without_format()) {
    auto set_env = [](const char* name, const char* value) {
#ifdef _WIN32
      _putenv_s(name, value);
#else
      if (*value) setenv(name, value, 1);
      else unsetenv(name);
#endif
    };
    const uint32_t tri = kVertices + 0x3200, rect = kVertices + 0x3300, dest = 0x1D0000;
    const float colour_a[4] = {255 / 255.0f, 50 / 255.0f, 150 / 255.0f, 255 / 255.0f};
    const float colour_b[4] = {51 / 255.0f, 200 / 255.0f, 100 / 255.0f, 127 / 255.0f};
    std::vector<uint32_t> words[2];  // [through the rows]
    uint32_t direct[2] = {}, backs[2] = {}, failed = 0;
    for (const bool rows : {false, true}) {
      set_env("ANY360_VIEWS_RESOLVE_ROWS", rows ? "1" : "");
      vk::VulkanRenderer r2(device, g_memory, kMemory, 1);
      CHECK(r2.Initialize());
      set_env("ANY360_VIEWS_RESOLVE_ROWS", "");
      CommandProcessor c(g_memory);
      c.SetRenderer(&r2);
      c.InitializeRingBuffer({}, kRing, 12);
      Scene w{c};
      std::memset(g_memory + dest, 0xCD, kSize * kSize * 4);
      w.Defaults();
      w.Reg(0x2000, kSize | 1u << 16);  // RB_SURFACE_INFO: pitch, 2x MSAA
      w.Reg(0x2001, 0u << 16 | 1536);   // RB_COLOR_INFO: k_8_8_8_8 at tile 1536
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(colour_a[0]), Bits(colour_a[1]), Bits(colour_a[2]), Bits(colour_a[3])});
      w.Vertices(0);
      w.DrawAuto(kTriangleStrip, 4);
      w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(colour_b[0]), Bits(colour_b[1]), Bits(colour_b[2]), Bits(colour_b[3])});
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, tri | 3, 2u | 16u << 2});
      w.DrawAuto(4, 3);  // a triangle list
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      // Control (colour 0, samples 0 and 1 averaged), base, pitch | height, info: endian 8-in-32, k_8_8_8_8.
      w.Put({Type0(0x2318, 4), 4u << 4, dest, kSize | kSize << 16, 2u | 6u << 7});
      w.Reg(0x2208, 6);
      w.DrawAuto(8, 3);
      w.Reg(0x2208, 4);
      w.Run();
      r2.WriteBackForTools(dest);
      r2.WaitIdle();
      for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
          uint32_t word;
          std::memcpy(&word, g_memory + dest + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2), 4);
          words[rows].push_back(word);
        }
      }
      direct[rows] = r2.stats().view_direct_resolves;
      backs[rows] = r2.stats().view_resolves;
      failed += r2.stats().failed;
    }
    std::map<uint32_t, uint32_t> counts;
    uint32_t differ = 0;
    for (size_t i = 0; i < words[0].size(); ++i) {
      differ += words[0][i] != words[1][i];
      ++counts[words[0][i]];
    }
    uint32_t top[2] = {};
    for (const auto& [word, n] : counts) {
      if (n > top[0]) top[1] = top[0], top[0] = n;
      else if (n > top[1]) top[1] = n;
    }
    std::printf("gfx_render_tests: 2x k_8_8_8_8 resolve from the layers: %u of %u words differ from the copy through the "
                "rows (%zu distinct, the two colours %u and %u texels); %u resolves from the layers, %u copies into the "
                "rows (%u failed)\n",
                differ, kSize * kSize, counts.size(), top[0], top[1], direct[0], backs[0], failed);
    CHECK(failed == 0 && differ == 0 && counts.size() >= 3 && top[1] > kSize * kSize / 4);
    CHECK(direct[0] == 1 && backs[0] == 0 && direct[1] == 0 && backs[1] >= 1);
  }
  // A resolve of one sample (0 or 1) of a k_8_8_8_8 2x surface drawn as views, at scales 1 and 2: from that sample's
  // layer (one blit, nothing copied into the rows) every word is the one the copy through the rows gives, and the two
  // samples differ along the triangle's edges (each resolve read its own sample).
  {
    auto set_env = [](const char* name, const char* value) {
#ifdef _WIN32
      _putenv_s(name, value);
#else
      if (*value) setenv(name, value, 1);
      else unsetenv(name);
#endif
    };
    const uint32_t tri = kVertices + 0x3200, rect = kVertices + 0x3300, dest = 0x1D0000;
    const float colour_a[4] = {255 / 255.0f, 50 / 255.0f, 150 / 255.0f, 255 / 255.0f};
    const float colour_b[4] = {51 / 255.0f, 200 / 255.0f, 100 / 255.0f, 127 / 255.0f};
    std::vector<uint32_t> words[2][2][2];  // [scale - 1][sample][through the rows]
    uint32_t direct[2][2][2] = {}, backs[2][2][2] = {}, failed = 0;
    for (const uint32_t scale : {1u, 2u}) {
      for (const uint32_t sample : {0u, 1u}) {
        for (const bool rows : {false, true}) {
          set_env("ANY360_VIEWS_RESOLVE_ROWS", rows ? "1" : "");
          vk::VulkanRenderer r2(device, g_memory, kMemory, scale);
          CHECK(r2.Initialize());
          set_env("ANY360_VIEWS_RESOLVE_ROWS", "");
          CommandProcessor c(g_memory);
          c.SetRenderer(&r2);
          c.InitializeRingBuffer({}, kRing, 12);
          Scene w{c};
          std::memset(g_memory + dest, 0xCD, kSize * kSize * 4);
          w.Defaults();
          w.Reg(0x2000, kSize | 1u << 16);  // RB_SURFACE_INFO: pitch, 2x MSAA
          w.Reg(0x2001, 0u << 16 | 1536);   // RB_COLOR_INFO: k_8_8_8_8 at tile 1536
          w.Shader(0, t::BuildFetchPositionShader());
          w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
          w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(colour_a[0]), Bits(colour_a[1]), Bits(colour_a[2]), Bits(colour_a[3])});
          w.Vertices(0);
          w.DrawAuto(kTriangleStrip, 4);
          w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(colour_b[0]), Bits(colour_b[1]), Bits(colour_b[2]), Bits(colour_b[3])});
          w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, tri | 3, 2u | 16u << 2});
          w.DrawAuto(4, 3);  // a triangle list
          w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
          // Control (colour 0, the one sample), base, pitch | height, info: endian 8-in-32, k_8_8_8_8.
          w.Put({Type0(0x2318, 4), sample << 4, dest, kSize | kSize << 16, 2u | 6u << 7});
          w.Reg(0x2208, 6);
          w.DrawAuto(8, 3);
          w.Reg(0x2208, 4);
          w.Run();
          r2.WriteBackForTools(dest);
          r2.WaitIdle();
          std::vector<uint32_t>& out = words[scale - 1][sample][rows];
          for (uint32_t y = 0; y < kSize; ++y) {
            for (uint32_t x = 0; x < kSize; ++x) {
              uint32_t word;
              std::memcpy(&word, g_memory + dest + vk::TiledOffset2D(int32_t(x), int32_t(y), kSize, 2), 4);
              out.push_back(word);
            }
          }
          direct[scale - 1][sample][rows] = r2.stats().view_direct_resolves;
          backs[scale - 1][sample][rows] = r2.stats().view_resolves;
          failed += r2.stats().failed;
        }
      }
    }
    for (const uint32_t scale : {1u, 2u}) {
      uint32_t differ = 0, samples_differ = 0;
      std::set<uint32_t> distinct;
      for (size_t i = 0; i < words[scale - 1][0][0].size(); ++i) {
        for (const uint32_t sample : {0u, 1u}) {
          differ += words[scale - 1][sample][0][i] != words[scale - 1][sample][1][i];
          distinct.insert(words[scale - 1][sample][0][i]);
        }
        samples_differ += words[scale - 1][0][0][i] != words[scale - 1][1][0][i];
      }
      std::printf("gfx_render_tests: 2x k_8_8_8_8 one-sample resolves at scale %u from the layers: %u of %u words differ "
                  "from the copy through the rows (%zu distinct, samples 0 and 1 differ at %u); resolves from the layers "
                  "%u and %u, copies into the rows %u and %u (through the rows: %u and %u) (%u failed)\n",
                  scale, differ, 2 * kSize * kSize, distinct.size(), samples_differ, direct[scale - 1][0][0],
                  direct[scale - 1][1][0], backs[scale - 1][0][0], backs[scale - 1][1][0], backs[scale - 1][0][1],
                  backs[scale - 1][1][1], failed);
      CHECK(failed == 0 && differ == 0 && distinct.size() >= 2 && samples_differ > 0);
      for (const uint32_t sample : {0u, 1u}) {
        CHECK(direct[scale - 1][sample][0] == 1 && backs[scale - 1][sample][0] == 0);
        CHECK(direct[scale - 1][sample][1] == 0 && backs[scale - 1][sample][1] >= 1);
      }
    }
  }
  // The queue from two threads at once: one-time submits on a thread of their own while the renderer draws and its
  // submitter thread submits batches. Every submit succeeds and no draw fails (Device::queue_mutex: unguarded, two
  // threads on the queue lost the device now and then at a title's start).
  {
    std::atomic<bool> stop{false};
    std::atomic<uint32_t> other_failed{0}, other_done{0};
    const uint32_t failed_before = renderer.stats().failed;
    std::thread other([&] {
      while (!stop.load()) {
        if (!device.Submit([](VkCommandBuffer) {})) other_failed.fetch_add(1);
        other_done.fetch_add(1);
      }
    });
    const uint32_t color = Rgba(30, 60, 90, 255);
    uint32_t right = 0;
    for (uint32_t i = 0; i < 100; ++i) {
      Pixels p = scenario("queue from two threads", nullptr, [&] {
        s.Vertices(0);
        s.Color(30, 60, 90, 255);
        s.DrawAuto(kTriangleStrip, 4);
      });
      right += p.Count(color) == kSize * kSize;
    }
    stop = true;
    other.join();
    std::printf("gfx_render_tests: queue from two threads: %u of 100 frames right, %u one-time submits beside them, %u "
                "failed\n", right, other_done.load(), other_failed.load());
    CHECK(right == 100 && other_failed.load() == 0 && other_done.load() > 0 && renderer.stats().failed == failed_before);
  }
  // Pipeline warm-up: a run with asynchronous pipelines and one sample records its pipelines' recipes beside the
  // pipeline cache; the next run, at 4x host MSAA (pipelines the driver's cache of the first run cannot hold),
  // compiles them before the title draws (WarmUpPipelines, FinishPipelines), and its first frame waits for none.
  {
    // A name of its own: ctest runs this executable twice at once (gfx_render_tests_checkpoints), and a shared file
    // made one run read the other's half-written recipes.
    const std::string cache = (std::filesystem::temp_directory_path() /
                               ("gfx_render_tests_warmup_" + std::to_string(std::random_device{}()) + ".bin"))
                                  .string();
    std::error_code error;
    std::filesystem::remove(cache, error);
    std::filesystem::remove(cache + ".recipes", error);
    const float black_clear[4] = {0, 0, 0, 1};
    // A frame of two pipelines: colour only, then colour with a depth test.
    auto frame = [&](vk::VulkanRenderer& r) {
      CommandProcessor c(g_memory);
      c.SetRenderer(&r);
      c.InitializeRingBuffer({}, kRing, 12);
      Scene w{c};
      CHECK(r.ClearColor(color0, black_clear));
      CHECK(r.ClearDepthStencil(depth, 1.0f, 0));
      w.Defaults();
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Vertices(0);
      w.Color(51, 102, 153, 255);
      w.DrawAuto(kTriangleList, 3);
      w.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 1u << 4);
      w.Color(204, 51, 102, 255);
      w.DrawIndexed16(kTriangleList, 3);
      w.Run();
    };
    {
      vk::VulkanRenderer first(device, g_memory, kMemory);
      first.SetPipelineCache(cache);
      first.SetAsyncPipelines(true);
      CHECK(first.Initialize());
      for (int i = 0; i < 3; ++i) {
        frame(first);
        first.FinishPipelines();
      }
      CHECK(first.stats().failed == 0);
    }  // the cache and its recipes written
    CHECK(std::filesystem::exists(cache + ".recipes", error));
    size_t recipes = 0;
    {
      vk::VulkanRenderer second(device, g_memory, kMemory);
      second.SetPipelineCache(cache);
      second.SetAsyncPipelines(true);
      second.SetMsaa(4);
      CHECK(second.Initialize());
      recipes = second.recipes_loaded();
      CHECK(recipes >= 2);
      CHECK(second.WarmUpPipelines(std::chrono::seconds(10)) == 0);
      second.FinishPipelines();
      const uint32_t warmed = second.stats().pipelines_warmed, waits_before = second.stats().pipeline_waits;
      const uint32_t made_before = second.stats().pipelines;
      CHECK(warmed >= recipes);
      frame(second);
      const uint32_t waits = second.stats().pipeline_waits - waits_before, made = second.stats().pipelines - made_before;
      // Every pipeline the frame drew with was one of the warmed ones: none made at its draw, none waited for.
      CHECK(waits == 0 && made == 0 && second.stats().failed == 0);
      std::printf("gfx_render_tests: pipeline warm-up: %zu recipes, %u pipelines compiled ahead at 4x MSAA; the frame "
                  "made %u and waited for %u\n", recipes, warmed, made, waits);
    }  // its recipes written: those it drew at 4x under their own settings
    // Back to one sample: the store holds the recipes of both settings, and only those of this one are warmed.
    {
      vk::VulkanRenderer third(device, g_memory, kMemory);
      third.SetPipelineCache(cache);
      third.SetAsyncPipelines(true);
      CHECK(third.Initialize());
      std::printf("gfx_render_tests: pipeline warm-up back at one sample: %zu recipes of %zu warmed\n",
                  third.recipes_loaded(), recipes);
      CHECK(third.recipes_loaded() == recipes);
      CHECK(third.WarmUpPipelines(std::chrono::seconds(10)) == 0);
      third.FinishPipelines();
      const uint32_t made_before_third = third.stats().pipelines;
      frame(third);
      CHECK(third.stats().pipelines == made_before_third && third.stats().failed == 0);
    }
    // Depth surfaces forced to D32S8 (the format of devices without D24S8 attachments): recipes recorded with D24S8
    // surfaces are warmed with D32S8 attachments, and the frame draws with them, none made at its draw.
    {
      vk::VulkanRenderer fourth(device, g_memory, kMemory);
      fourth.SetPipelineCache(cache);
      fourth.SetAsyncPipelines(true);
      fourth.SetDepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT);
      CHECK(fourth.Initialize());
      CHECK(fourth.depth_format() == VK_FORMAT_D32_SFLOAT_S8_UINT);
      CHECK(fourth.recipes_loaded() == recipes);
      CHECK(fourth.WarmUpPipelines(std::chrono::seconds(10)) == 0);
      fourth.FinishPipelines();
      const uint32_t made_before_fourth = fourth.stats().pipelines;
      frame(fourth);
      std::printf("gfx_render_tests: pipeline warm-up with D32S8 depth: %zu recipes warmed, the frame made %u\n",
                  fourth.recipes_loaded(), fourth.stats().pipelines - made_before_fourth);
      CHECK(fourth.stats().pipelines == made_before_fourth && fourth.stats().failed == 0);
    }
    std::filesystem::remove(cache, error);
    std::filesystem::remove(cache + ".recipes", error);
  }

  // k_2_10_10_10_FLOAT_AS_16_16_16_16 and k_16_16_16_16_FLOAT targets resolved to k_8_8_8_8, and to k_2_10_10_10 where
  // the device has A2B10G10R10 storage images, at a resolution scale of 2,
  // with one host sample and with four: 8x8 blocks of distinct colours from -0.25 to 1.75, at guest 1x and 2x MSAA (both
  // samples averaged), the red/blue swap on and off. The same target is resolved to k_16_16_16_16_FLOAT too: every host
  // texel holds those halves clamped and rounded to 8 bits (10 and 2), the halves are the block's colour away from the target's
  // edges, and each resolve is made by the compute pass. Before each k_2_10_10_10 one, a k_2_10_10_10 target is resolved
  // to the same address, then the half floats to k_8_8_8_8: the address changes format twice and takes its first 10-bit
  // image up again.
  for (const uint32_t samples : {1u, 4u}) {
    auto half_to_float = [](uint16_t h) {
      const uint32_t e = (h >> 10) & 0x1F, m = h & 0x3FF;
      const float v = e ? std::ldexp(float(1024 + m), int(e) - 25) : std::ldexp(float(m), -24);
      return h & 0x8000 ? -v : v;
    };
    vk::VulkanRenderer scaled(device, g_memory, kMemory, 2);
    scaled.SetMsaa(samples);
    CHECK(scaled.Initialize());
    CommandProcessor c(g_memory);
    c.SetRenderer(&scaled);
    c.InitializeRingBuffer({}, kRing, 12);
    Scene w{c};
    w.Defaults();
    w.Shader(0, t::BuildFetchPositionShader());
    w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
    const uint32_t rect = kVertices + 0x800, dest = 0x200000, half_dest = 0x240000;
    uint32_t cases = 0, texels = 0, wrong = 0, inside = 0, edges = 0;
    const auto before = scaled.stats();
    uint32_t tens = 0;
    for (const auto [format, dest_format] : {std::array<uint32_t, 2>{12, 6}, {7, 6}, {12, 7}, {7, 7}}) {
      const bool ten = dest_format == 7;
      if (ten && !scaled.ConvertsHalfTo10OnGpu()) continue;
      for (const uint32_t msaa : {0u, 1u}) {
        for (const uint32_t swap : {0u, 1u}) {
          const uint32_t rows = msaa ? kSize / 2 : kSize;
          const float corners[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(rows)}};
          for (uint32_t i = 0; i < 3; ++i) {
            SetBig(rect + 8 * i, Bits(corners[i][0]));
            SetBig(rect + 8 * i + 4, Bits(corners[i][1]));
          }
          const float zero[4] = {};
          CHECK(scaled.ClearColor(vk::SurfaceKey{1536, kSize, format, 0}, zero));
          w.Reg(kRbDepthControl, 0);
          w.Reg(0x2000, kSize | msaa << 16);
          w.Reg(0x2001, format << 16 | 1536);
          w.Reg(0x2302, 1);
          w.Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(rows) / 2.0f), Bits(rows / 2.0f),
                 Bits(1), Bits(0)});
          w.Vertices(0);
          std::mt19937 rng(format * 64 + msaa);
          std::vector<std::array<float, 4>> colours;
          for (uint32_t by = 0; by < rows; by += 8) {
            for (uint32_t bx = 0; bx < kSize; bx += 8) {
              std::array<float, 4> v;
              for (float& component : v) component = float(int32_t(rng() % 513) - 64) / 256.0f;
              colours.push_back(v);
              w.Put({Type0(0x200E, 2), by << 16 | bx, (by + 8) << 16 | (bx + 8)});
              w.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(v[0]), Bits(v[1]), Bits(v[2]), Bits(v[3])});
              w.DrawAuto(kTriangleStrip, 4);
            }
          }
          w.Put({Type0(0x200E, 2), 0, kSize << 16 | kSize});
          w.Reg(0x2302, 0);
          w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
          w.Reg(0x2208, 6);
          const auto resolve = [&](uint32_t base, uint32_t info) {
            w.Put({Type0(0x2318, 4), (msaa ? 4u : 0u) << 4, base, kSize | rows << 16, info});
            w.DrawAuto(8, 3);
          };
          if (ten) {
            w.Reg(0x2001, 2u << 16 | 1792);
            resolve(dest, 2u | 7u << 7);
            w.Reg(0x2001, format << 16 | 1536);
            resolve(dest, 2u | 6u << 7);
          }
          resolve(dest, 2u | dest_format << 7 | swap << 24);
          resolve(half_dest, 1u | 32u << 7);
          w.Reg(0x2208, 4);
          w.Reg(0x2000, kSize);
          w.Reg(0x2001, 0);
          w.Run();
          uint32_t width = 0, height = 0, bytes = 0, half_width = 0, half_height = 0, half_bytes = 0;
          std::vector<uint8_t> image, halves;
          CHECK(scaled.ReadResolvedRawForTools(dest, width, height, bytes, image));
          CHECK(scaled.ReadResolvedRawForTools(half_dest, half_width, half_height, half_bytes, halves));
          const size_t count = size_t(2 * kSize) * 2 * rows;
          const bool sized = width == 2 * kSize && bytes == 4 && image.size() >= count * 4 && half_width == 2 * kSize &&
                             half_bytes == 8 && halves.size() >= count * 8;
          CHECK(sized);
          ++cases;
          tens += ten;
          for (uint32_t y = 0; sized && y < 2 * rows; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
              const size_t i = size_t(y) * width + x;
              const std::array<float, 4>& block = colours[size_t(y / 16) * (kSize / 8) + x / 16];
              bool same = true, whole = true;
              uint32_t word;
              std::memcpy(&word, image.data() + i * 4, 4);
              for (uint32_t k = 0; k < 4; ++k) {
                uint16_t half;
                std::memcpy(&half, halves.data() + i * 8 + 2 * (swap && k != 3 ? 2 - k : k), 2);
                const float value = half_to_float(half);
                const uint32_t shift = ten ? 10 * k : 8 * k, most = !ten ? 255 : k == 3 ? 3 : 1023;
                same &= (word >> shift & most) == uint32_t(std::floor(std::clamp(value, 0.0f, 1.0f) * float(most) + 0.5f));
                whole &= value == block[swap && k != 3 ? 2 - k : k];
              }
              ++texels;
              wrong += !same;
              if (!whole) ++(x == 0 || y == 0 || x == width - 1 || y == 2 * rows - 1 ? edges : inside);
            }
          }
        }
      }
    }
    const auto after = scaled.stats();
    const uint32_t converted_8 = after.resolves_half_to_8_on_gpu - before.resolves_half_to_8_on_gpu;
    const uint32_t converted_10 = after.resolves_half_to_10_on_gpu - before.resolves_half_to_10_on_gpu;
    std::printf("gfx_render_tests: half floats to k_8_8_8_8 and k_2_10_10_10 at scale 2, %u host samples: %u cases, %u of %u texels unlike "
                "the half floats, %u + %u converted on the GPU; not their block's colour: %u at the edges, %u inside\n",
                samples, cases, wrong, texels, converted_8, converted_10, edges, inside);
    CHECK(after.failed == before.failed && wrong == 0 && inside == 0 &&
          texels == cases / 2 * (128 * 128 + 128 * 64) && cases == (scaled.ConvertsHalfTo10OnGpu() ? 16u : 8u) &&
          converted_8 == cases && converted_10 == tens);
    CHECK(scaled.msaa() == 1 || after.sample_resolves > before.sample_resolves);
  }

  // Host MSAA samples pooled. A depth target drawn alone through a frame (a shadow map) goes back to one sample at the
  // swap; the next frame a colour target drawn with it (a pass mixing one-sample and multisampled targets) goes back
  // to one sample too. Their dropped multisampled images, once the batches that used them have run, are taken by the
  // next targets of the same size and format that need samples, instead of new ones (a title doing this every frame
  // created and freed 160 MB a frame at 1440p with 4 samples). The new targets draw the same as with fresh samples.
  {
    vk::VulkanRenderer ms(device, g_memory, kMemory);
    ms.SetMsaa(4);
    CHECK(ms.Initialize());
    const uint32_t red = Rgba(255, 0, 0, 255);
    const vk::SurfaceKey x_key{256, kSize, 0, 0}, y_key{512, kSize, 0, 0}, e_key{1536, kSize, 0, 1};
    auto frame = [&](const std::function<void(Scene&)>& packets) {
      CommandProcessor c(g_memory);
      c.SetRenderer(&ms);
      c.InitializeRingBuffer({}, kRing, 12);
      Scene w{c};
      w.Defaults();
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Vertices(0);
      packets(w);
      w.Put({Type3(pm4::XE_SWAP, 4), 0x53574150, 0, kSize, kSize});
      w.Run();
    };
    auto reds = [&](const vk::SurfaceKey& key) {
      std::vector<uint8_t> bytes;
      CHECK(ms.ReadBack(key, kSize, kSize, bytes));  // after the GPU has run everything before
      uint32_t n = 0;
      for (size_t i = 0; i + 4 <= bytes.size(); i += 4) {
        uint32_t v;
        std::memcpy(&v, bytes.data() + i, 4);
        n += v == red;
      }
      return n;
    };
    auto red_quad = [&](Scene& w) {
      w.Reg(kRbDepthControl, 1u << 1 | 1u << 4);  // z_enable, LESS, no write
      w.Color(255, 0, 0, 255);
      w.DrawAuto(kTriangleStrip, 4);
    };
    // Frame 0: the depth target (tile 1024) drawn alone: back to one sample at the swap.
    CHECK(ms.ClearDepthStencil(depth, 1.0f, 0));
    frame([&](Scene& w) {
      w.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, z_write, ALWAYS
      w.Reg(kRbColorMask, 0);
      w.DrawAuto(kTriangleStrip, 4);
      w.Reg(kRbColorMask, 0xF);
    });
    const uint32_t dropped_alone = ms.stats().samples_dropped;
    // Frame 1: colour target X (tile 256, new: multisampled) with that one-sample depth: X back to one sample.
    CHECK(ms.ClearColor(x_key, black));
    CHECK(ms.ClearDepthStencil(depth, 1.0f, 0));
    frame([&](Scene& w) {
      w.Reg(0x2001, 256);
      red_quad(w);
    });
    const uint32_t x_reds = reds(x_key), dropped = ms.stats().samples_dropped;
    // Frame 2: new colour target Y (tile 512) and depth target E (tile 1536), the sizes and formats of X and of the
    // first depth target: their samples from the pool.
    const uint32_t reused_before = ms.stats().samples_reused;
    CHECK(ms.ClearColor(y_key, black));
    CHECK(ms.ClearDepthStencil(e_key, 1.0f, 0));
    frame([&](Scene& w) {
      w.Put({Type0(0x2001, 2), 512, 1536});  // RB_COLOR_INFO, RB_DEPTH_INFO
      red_quad(w);
    });
    const uint32_t reused = ms.stats().samples_reused - reused_before;
    std::vector<uint8_t> y_bytes, z_bytes;
    CHECK(ms.ReadBack(y_key, kSize, kSize, y_bytes));
    // Frame 3: the same with targets Z (tile 768) and F (tile 1792), the pool now empty: fresh samples, drawn the same.
    const vk::SurfaceKey z_key{768, kSize, 0, 0}, f_key{1792, kSize, 0, 1};
    CHECK(ms.ClearColor(z_key, black));
    CHECK(ms.ClearDepthStencil(f_key, 1.0f, 0));
    frame([&](Scene& w) {
      w.Put({Type0(0x2001, 2), 768, 1792});
      red_quad(w);
    });
    CHECK(ms.ReadBack(z_key, kSize, kSize, z_bytes));
    const uint32_t fresh_reused = ms.stats().samples_reused - reused_before - reused;
    uint32_t different = 0;
    for (size_t i = 0; i < y_bytes.size() && i < z_bytes.size(); ++i) different += y_bytes[i] != z_bytes[i];
    std::printf("gfx_render_tests: host MSAA samples pooled: %u dropped (%u at the swap), %u taken from the pool by new "
                "targets; red %u pixels at one sample; with pooled samples %u of %zu bytes differ from fresh ones\n",
                dropped, dropped_alone, reused, x_reds, different, z_bytes.size());
    // The swaps present nothing (the frame's front buffer address holds no texture): the only failures allowed.
    uint32_t other_failures = 0;
    for (const auto& [why, n] : ms.failures()) other_failures += why.starts_with("swap:") ? 0 : n;
    CHECK(dropped_alone == 1 && dropped == 2 && reused == 2 && fresh_reused == 0);
    CHECK(x_reds == kSize * kSize && !y_bytes.empty() && y_bytes.size() == z_bytes.size() && different == 0 &&
          other_failures == 0);
  }

  // Vertex fetches past the guest's 512 MB of physical memory: indices 0x200000 and up with a 64-dword stride put
  // the vertex addresses 512 MB above the quad's, and the fetch takes them modulo 512 MB as the console's 29-bit
  // physical addresses do (Vulkan leaves a read past the buffer undefined: an NVIDIA GPU reset in Call of Duty:
  // Black Ops, whose streamed geometry can hold such indices). A renderer of its own over 512 MB of guest memory
  // (the other scenarios' is 2 MB); the quad must cover the target.
  {
    constexpr uint32_t kFull = 0x20000000, kStride = 64;
    uint8_t* const full = static_cast<uint8_t*>(::operator new(kFull, std::align_val_t(65536)));
    uint8_t* const saved = g_memory;
    g_memory = full;  // Scene and SetBig write here meanwhile
    std::memset(full, 0, kMemory);
    {
      vk::VulkanRenderer wide(device, full, kFull);
      CHECK(wide.Initialize());
      CommandProcessor wide_cp(full);
      wide_cp.SetRenderer(&wide);
      wide_cp.InitializeRingBuffer({}, kRing, 12);
      Scene w{wide_cp};
      const float v[4][4] = {{-1, -1, 0.5f, 1}, {1, -1, 0.5f, 1}, {-1, 1, 0.5f, 1}, {1, 1, 0.5f, 1}};
      for (uint32_t i = 0; i < 4; ++i) {
        for (uint32_t c = 0; c < 4; ++c) SetBig(kVertices + 4 * kStride * i + 4 * c, Bits(v[i][c]));
      }
      std::vector<uint32_t> vs;
      t::PushCfPair(vs, t::CfAlloc(uc::AllocType::kVsPosition, 0), t::CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 2, 0b0001));
      t::PushVertexFetch(vs, 1, 0, 0, rex::graphics::xenos::VertexFormat::k_32_32_32_32_FLOAT, kStride, 0);
      t::PushAluVector(vs, uc::AluVectorOpcode::kMax, uint32_t(uc::ExportRegister::kVSPosition), true, 0b1111, {1, true},
                       {1, true});
      const float clear[4] = {0, 0, 0, 1};
      CHECK(wide.ClearColor(color0, clear));
      w.Defaults();
      w.Shader(0, vs);
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kVertices | 3, 2u | (4 * kStride) << 2});
      w.Color(51, 102, 153, 255);
      // A strip of four immediate 32-bit indices, each 2^27 / 64 = 0x200000 above the quad's.
      constexpr uint32_t kWrap = (kFull / 4) / kStride;
      w.Put({Type3(pm4::DRAW_INDX_2, 5), 4u << 16 | 1u << 11 | 1u << 6 | kTriangleStrip, kWrap + 0, kWrap + 1, kWrap + 2,
             kWrap + 3});
      w.Run();
      std::vector<uint8_t> bytes;
      CHECK(wide.ReadBack(color0, kSize, kSize, bytes));
      Pixels p;
      p.data.assign(kSize * kSize, 0);
      if (bytes.size() == kSize * kSize * 4) std::memcpy(p.data.data(), bytes.data(), bytes.size());
      const uint32_t colour = Rgba(51, 102, 153, 255);
      CHECK(wide.stats().failed == 0);
      CHECK(p.Count(colour) == kSize * kSize);
      std::printf("gfx_render_tests: vertex fetch past 512 MB: %u of %u pixels drawn from the wrapped address (%s)\n",
                  p.Count(colour), kSize * kSize, wide.guest_memory_in_place() ? "read in place" : "copied");
    }
    g_memory = saved;
    ::operator delete(full, std::align_val_t(65536));
  }

  // Texture loads from tiled memory (textures.cpp LoadLevel's groups: 8 blocks of 1 or 2 bytes, 16 bytes of larger
  // ones): each texel as the tiled address formula places it, its words swapped as the GPU reads memory, in each byte
  // order, at sizes whose rows end mid-group; and a 1280x720 k_8 load timed against reading it texel by texel (the
  // way 1 and 2-byte texels were loaded before).
  {
    std::vector<uint8_t> saved_memory(g_memory, g_memory + kMemory);
    std::mt19937 rng(7);
    constexpr uint32_t kBase = 0x100000;
    const auto byte_at = [](uint32_t address, uint32_t endian) {
      uint32_t v;
      std::memcpy(&v, g_memory + (address & ~3u), 4);
      if (endian == 1) v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
      if (endian == 2) v = std::byteswap(v);
      if (endian == 3) v = (v << 16) | (v >> 16);
      return reinterpret_cast<const uint8_t*>(&v)[address & 3];
    };
    const auto fetch_of = [](uint32_t format, uint32_t endian, uint32_t width, uint32_t height, uint32_t fetch[6],
                             bool tiled = true) {
      const uint32_t pitch = (width + 31) & ~31u;
      const uint32_t words[6] = {2u | (pitch / 32) << 22 | uint32_t(tiled) << 31, format | endian << 6 | kBase,
                                 (width - 1) | (height - 1) << 13, 0x688u << 1, 0, 1u << 9};
      std::memcpy(fetch, words, sizeof(words));
    };
    struct Size {
      uint32_t format, bytes, width, height;
      bool tiled;
    };
    const Size sizes[] = {{2, 1, 640, 360, true},  {10, 2, 640, 360, true}, {6, 4, 320, 180, true}, {2, 1, 70, 37, true},
                          {10, 2, 70, 37, true},   {6, 4, 70, 37, true},    {2, 1, 640, 360, false}, {10, 2, 640, 360, false},
                          {6, 4, 320, 180, false}, {2, 1, 70, 37, false},   {10, 2, 70, 37, false},  {6, 4, 70, 37, false}};
    uint32_t loads = 0, wrong_loads = 0, wrong_texels = 0;
    for (const Size& z : sizes) {
      for (uint32_t endian = 0; endian < 4; ++endian) {
        const uint32_t pitch = (z.width + 31) & ~31u, rows = (z.height + 31) & ~31u;
        for (uint32_t i = 0; i < pitch * rows * z.bytes; ++i) g_memory[kBase + i] = uint8_t(rng());
        uint32_t fetch[6];
        fetch_of(z.format, endian, z.width, z.height, fetch, z.tiled);
        std::vector<uint8_t> blocks;
        std::string error;
        ++loads;
        if (!renderer.texture_cache()->LoadBlocks(fetch, blocks, error) ||
            blocks.size() != size_t(z.width) * z.height * z.bytes) {
          ++wrong_loads;
          continue;
        }
        const uint32_t log2 = uint32_t(std::countr_zero(z.bytes));
        for (uint32_t y = 0; y < z.height; ++y) {
          for (uint32_t x = 0; x < z.width; ++x) {
            const uint32_t row_pitch = (pitch * z.bytes + 255) & ~255u;  // linear rows: 256-byte aligned
            const uint32_t at = kBase + (z.tiled ? uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), pitch, log2))
                                                 : y * row_pitch + x * z.bytes);
            for (uint32_t b = 0; b < z.bytes; ++b) {
              if (blocks[(size_t(y) * z.width + x) * z.bytes + b] != byte_at(at + b, endian)) {
                ++wrong_texels;
                break;
              }
            }
          }
        }
      }
    }
    CHECK(wrong_loads == 0 && wrong_texels == 0);
    // A reused buffer: a load into one holding another texture's bytes (larger, then smaller) gives what a load into a
    // fresh one gives; a texture running past the end of guest memory reads zeros there, not the buffer's old bytes.
    {
      uint32_t reused_wrong = 0;
      std::vector<uint8_t> reused(size_t(4) << 20, 0xEE), fresh;
      std::string load_error;
      for (const Size& z : sizes) {
        const uint32_t pitch = (z.width + 31) & ~31u, rows = (z.height + 31) & ~31u;
        for (uint32_t i = 0; i < pitch * rows * z.bytes; ++i) g_memory[kBase + i] = uint8_t(rng());
        uint32_t fetch[6];
        fetch_of(z.format, 1, z.width, z.height, fetch, z.tiled);
        fresh.clear();
        CHECK(renderer.texture_cache()->LoadBlocks(fetch, fresh, load_error));
        CHECK(renderer.texture_cache()->LoadBlocks(fetch, reused, load_error));
        reused_wrong += reused != fresh;
        std::fill(reused.begin(), reused.end(), uint8_t(0xEE));
      }
      uint32_t fetch[6];
      fetch_of(6, 0, 320, 180, fetch, false);
      const uint32_t near_end = uint32_t(kMemory - 0x10000) & ~0xFFFu;
      fetch[1] = (fetch[1] & 0xFFFu) | near_end;
      std::fill(g_memory + near_end, g_memory + kMemory, uint8_t(0x5A));
      std::vector<uint8_t> past(size_t(1) << 20, 0xEE);
      CHECK(renderer.texture_cache()->LoadBlocks(fetch, past, load_error) && past.size() == size_t(320) * 180 * 4);
      const size_t inside = kMemory - near_end;
      bool tail_zero = true, head_kept = true;
      for (size_t row = 0; row < 180; ++row) {
        for (size_t b = 0; b < 320 * 4; ++b) {
          const size_t at = row * 1280 + b;  // the 256-byte aligned pitch of 320 texels is 1280 bytes
          if (at + 4 <= inside) head_kept &= past[row * 1280 + b] == 0x5A;
          else if (at >= inside) tail_zero &= past[row * 1280 + b] == 0;
        }
      }
      CHECK(reused_wrong == 0 && head_kept && tail_zero);
      std::printf("gfx_render_tests: texture loads into reused buffers: %u of %u differ from fresh ones; past guest memory's end: "
                  "%s\n", reused_wrong, uint32_t(std::size(sizes)), tail_zero ? "zeros" : "old bytes");
    }
    // Timed: the best of 8 loads each way.
    for (uint32_t i = 0; i < 1280 * 736; ++i) g_memory[kBase + i] = uint8_t(rng());
    uint32_t fetch[6];
    fetch_of(2, 2, 1280, 720, fetch);
    std::vector<uint8_t> blocks, texels(1280 * 720);
    std::string error;
    double grouped = 1e9, by_texel = 1e9;
    any360::sys::AllocCounts load_alloc;
    for (int round = 0; round < 8; ++round) {
      const any360::sys::AllocCounts alloc_start = any360::sys::ThreadAllocations();
      auto start = std::chrono::steady_clock::now();
      CHECK(renderer.texture_cache()->LoadBlocks(fetch, blocks, error));
      if (round) load_alloc = any360::sys::ThreadAllocations() - alloc_start;  // the buffer already there
      grouped = std::min(grouped, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
      start = std::chrono::steady_clock::now();
      for (uint32_t y = 0; y < 720; ++y) {
        for (uint32_t x = 0; x < 1280; ++x) {
          texels[y * 1280 + x] = byte_at(kBase + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), 1280, 0)), 2);
        }
      }
      by_texel = std::min(by_texel, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    CHECK(blocks == texels);
    // The same texture linear (as titles keep the textures their CPU writes each frame: video frames, overlays).
    fetch_of(2, 0, 1280, 720, fetch, false);
    double linear = 1e9, linear_texel = 1e9;
    for (int round = 0; round < 8; ++round) {
      auto start = std::chrono::steady_clock::now();
      CHECK(renderer.texture_cache()->LoadBlocks(fetch, blocks, error));
      linear = std::min(linear, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
      start = std::chrono::steady_clock::now();
      for (uint32_t y = 0; y < 720; ++y) {
        for (uint32_t x = 0; x < 1280; ++x) texels[y * 1280 + x] = byte_at(kBase + y * 1280 + x, 0);
      }
      linear_texel = std::min(linear_texel, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    CHECK(blocks == texels);
    std::printf("gfx_render_tests: texture loads: %u of %u right (tiled and linear; 1, 2 and 4-byte texels, 4 byte orders; %u texels "
                "wrong); 1280x720 k_8 in %.3f ms (texel by texel, like the old code: %.3f ms, %.1fx), allocated %llu B in "
                "%llu a load into a reused buffer; linear: %.3f ms (texel by texel %.3f ms, %.1fx)\n",
                loads - wrong_loads, loads, wrong_texels, grouped, by_texel, by_texel / grouped,
                static_cast<unsigned long long>(load_alloc.bytes), static_cast<unsigned long long>(load_alloc.count), linear,
                linear_texel, linear_texel / linear);
    CHECK(load_alloc.count == 0);
    std::memcpy(g_memory, saved_memory.data(), kMemory);
  }

  // Guest memory kept in video memory (SetMemoryWatch: a page copied once stays current until a CPU write is reported):
  // a batch that reads no guest memory between two that draw the same vertices. It copied again the list of the
  // batch before it, whose sources were by then offsets into that batch's staging buffer: the first bytes of guest
  // memory landed over the vertices, marked current, and the second draw read them (Mirror's Edge's skyline drawn
  // black, 4 MB of its level meshes zero in video memory).
  {
    renderer.SetMemoryWatch([](uint32_t, uint32_t) {});
    std::memset(g_memory, 0, 0x1000);  // the bytes the stale copy would bring: no vertex there
    const uint32_t color = Rgba(90, 160, 30, 255);
    auto draw = [&] {
      s.Vertices(0);
      s.Color(90, 160, 30, 255);
      s.DrawAuto(kTriangleStrip, 4);
    };
    // The resolve's rectangle on a page of its own (the CPU reads it, no shader does).
    const uint32_t rect = kVertices + 0x2000;
    const float rv[3][2] = {{0, 0}, {float(kSize), 0}, {float(kSize), float(kSize)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    Pixels first = scenario("video memory copy, first batch", nullptr, draw);  // ReadBack submits the batch
    // A batch with a resolve only (k_8_8_8_8, kept on the GPU): it reads no guest memory.
    s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
    s.Put({Type0(0x2318, 4), 0u, 0x180000u, 64u | 64u << 16, 2u | 6u << 7});
    s.Reg(0x2208, 6);
    s.DrawAuto(8, 3);
    s.Reg(0x2208, 4);
    s.Run();
    renderer.Flush();
    Pixels second = scenario("video memory copy, after a batch without reads", nullptr, draw);
    CHECK(first.Count(color) == kSize * kSize && second.Count(color) == kSize * kSize);
    std::printf("gfx_render_tests: video memory copy of guest memory: %u then %u pixels of the quad (of %u)\n",
                first.Count(color), second.Count(color), kSize * kSize);
  }

  // Two front buffers back to back (the second's base the first's end, as Split/Second's are): each is presented
  // whole from its own base, never a band below the other's image. Large enough to stay on the GPU (not read back),
  // resolved and presented in turn, the higher one first (the last case: none after reads these addresses); joined to the lower one's image, the higher one showed the
  // colour of its first frame from then on (every other frame stale).
  {
    std::vector<uint32_t> frame_pixels;
    constexpr uint32_t kWide = 256, kTall = 288;
    const uint32_t rect = kVertices + 0x800, low = 0x160000, high = low + kWide * kTall * 4;
    const float rv[3][2] = {{0, 0}, {float(kWide), 0}, {float(kWide), float(kTall)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    const vk::SurfaceKey key{0, kWide, 0, 0};
    s.Put({Type0(0x2000, 2), kWide, 0u << 16 | 0});  // RB_SURFACE_INFO pitch 256, RB_COLOR_INFO k_8_8_8_8
    s.Put({Type0(0x2080, 3), 0, 0, 512u << 16 | kWide});
    s.Put({Type0(0x200E, 2), 0, 512u << 16 | kWide});
    s.Run();
    const float colours[5][4] = {{0, 1, 0, 1}, {1, 0, 0, 1}, {0, 0, 1, 1}, {1, 1, 0, 1}, {0, 1, 1, 1}};
    uint32_t wrong_frames = 0;
    for (uint32_t i = 0; i < 5; ++i) {
      const uint32_t base = i % 2 ? low : high;
      CHECK(renderer.ClearColor(key, colours[i]));
      // vf0, the copy rectangle: the swap's fetch constant 0 is the same registers.
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      s.Put({Type0(0x2318, 4), 0u, base, kWide | kTall << 16, 6u << 7});  // k_8_8_8_8, no swap
      s.Reg(0x2208, 6);
      s.DrawAuto(8, 3);
      s.Reg(0x2208, 4);
      s.Put({Type0(0x4800, 6), 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31, 6u | base,
             (kWide - 1) | (kTall - 1) << 13, 0x688u << 1, 0, 1u << 9});
      s.Put({Type3(pm4::XE_SWAP, 4), 0x53574150, base, kWide, kTall});
      s.Run();
      const uint32_t want = Rgba(uint8_t(colours[i][0] * 255), uint8_t(colours[i][1] * 255), uint8_t(colours[i][2] * 255), 255);
      CHECK(renderer.ReadFrame(frame_pixels));
      uint32_t wrong = frame_pixels.size() == kWide * kTall ? 0 : 1;
      for (size_t p = 0; p < frame_pixels.size() && !wrong; ++p) wrong += frame_pixels[p] != want;
      if (wrong) {
        std::printf("gfx_render_tests:   frame %u at %05X: %zu pixels, first %08X, want %08X, %s\n", i, base,
                    frame_pixels.size(), frame_pixels.empty() ? 0u : frame_pixels[0], want,
                    renderer.frame().on_gpu ? "on the GPU" : "on the CPU");
      }
      wrong_frames += wrong != 0;
    }
    std::printf("gfx_render_tests: two front buffers back to back, presented in turn: %u of 5 frames wrong\n", wrong_frames);
    CHECK(wrong_frames == 0);
    SetBig(rect + 8 * 1, Bits(float(kSize)));  // the copy rectangle as the scenarios after expect it
    SetBig(rect + 8 * 2, Bits(float(kSize)));
    SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
  }

  // A resolve within an earlier one's image at a tiled offset joins it only beside another (reaching the destination's
  // right side, or right of the last resolve there): a 64-wide resolve whose base is the tiled offset of x 64, row 64
  // of a 256x288 image kept on the GPU is a destination of its own (Far Cry 3's 864-wide resolve to a new destination
  // matched x 256, row 352 of an older image and was joined there: the texture of its destination read memory). A
  // 128-wide one at x 128 (the right half) joins it.
  {
    constexpr uint32_t kWide = 256, kTall = 288;
    const uint32_t rect = kVertices + 0x800, image = 0x160000;
    const vk::SurfaceKey key{0, kWide, 0, 0};
    s.Put({Type0(0x2000, 2), kWide, 0u << 16 | 0});  // RB_SURFACE_INFO pitch 256, RB_COLOR_INFO k_8_8_8_8
    s.Put({Type0(0x2080, 3), 0, 0, 512u << 16 | kWide});
    s.Put({Type0(0x200E, 2), 0, 512u << 16 | kWide});
    s.Run();
    auto resolve = [&](uint32_t base, uint32_t width, uint32_t height) {
      const float rv[3][2] = {{0, 0}, {float(width), 0}, {float(width), float(height)}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      const float colour[4] = {0, 0.5f, 1, 1};
      CHECK(renderer.ClearColor(key, colour));
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      s.Put({Type0(0x2318, 4), 0u, base, kWide | height << 16, 6u << 7});  // k_8_8_8_8, no swap
      s.Reg(0x2208, 6);
      s.DrawAuto(8, 3);
      s.Reg(0x2208, 4);
      s.Run();
    };
    auto own = [&](uint32_t base) {
      char line[32];
      std::snprintf(line, sizeof(line), "resolve %08X:", base);
      return renderer.ResolveLayout().find(line) != std::string::npos;
    };
    resolve(image, kWide, kTall);  // kept on the GPU (288 KB)
    const uint32_t inside = image + uint32_t(vk::TiledOffset2D(64, 64, kWide, 2));
    const uint32_t right = image + uint32_t(vk::TiledOffset2D(128, 0, kWide, 2));
    resolve(inside, 64, 64);
    const bool inside_own = own(inside);
    resolve(image, kWide, kTall);
    resolve(right, 128, kTall);
    const bool right_own = own(right);
    std::printf("gfx_render_tests: resolves at a tiled offset of a kept image: 64 wide at x 64 row 64 %s, 128 wide at x 128 %s\n",
                inside_own ? "apart" : "JOINED", right_own ? "APART" : "joined");
    CHECK(inside_own && !right_own);
    {
      // A taller resolve to the same base retires the image: its destruction, held 5.5 s, is named by the stall line
      // and then logged as slow.
      renderer.Flush();
      renderer.WaitIdle();
      std::mutex lines_mutex;
      std::string stall, slow;
      renderer.SetStallLog([&](const std::string& line) {
        std::lock_guard lock(lines_mutex);
        if (line.find("renderer stalled") != std::string::npos) stall = line;
        if (line.find("slow destruction") != std::string::npos) slow = line;
      });
      device.DelayNextDestroyForTests(vk::DestroyCall::kImage, std::chrono::milliseconds(5500));
      resolve(image, kWide, kTall + 32);
      renderer.Flush();
      renderer.WaitIdle();
      renderer.SetStallLog([](const std::string& line) {
        std::printf("gfx_render_tests: %s\n", line.c_str());
        std::fflush(stdout);
      });
      std::printf("gfx_render_tests: %s\ngfx_render_tests: %s\n", stall.c_str(), slow.c_str());
      CHECK(stall.find("completion thread finishing the batch (retired images; image 1 of ") != std::string::npos);
      CHECK(stall.find("; in vkDestroyImage (") != std::string::npos);
      CHECK(slow.find("Any360: slow destruction: vkDestroyImage (") == 0);
      CHECK(slow.find(" KB) took 5") != std::string::npos);
    }
    SetBig(rect + 8 * 1, Bits(float(kSize)));  // the copy rectangle as the scenarios after expect it
    SetBig(rect + 8 * 2, Bits(float(kSize)));
    SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
  }

  // Resolves joined at a row offset of a kept image, as Far Cry 3's light buffers are, read by textures:
  // - Overlaid: a 256x288 resolve joined 160 rows down an image at J (kept, 288 rows), then a 320-row resolve 160 rows
  //   above J writing over J's first rows. A texture at the joined resolve's base reads J's rows 160-448, below what
  //   the newer resolve wrote: J's image, not memory (it read memory, J's source overlaid).
  // - Seeded: a k_32_FLOAT resolve to U, a k_8_8_8_8 one to U's 288 rows above it (J2), then a 64x64 k_8_8_8_8
  //   rectangle to U, joined at J2's row 288. Memory around the rectangle holds the k_32_FLOAT words: the joined rows
  //   take them first, so a texture over U finds every row in the image and memory gets them on a write-back (the
  //   rows below the rectangle were read from memory, which held neither).
  if (vk::TextureCache* cache = renderer.texture_cache()) {
    constexpr uint32_t kWide = 256, kTall = 288, kRowBytes = kWide * 4;
    const uint32_t rect = kVertices + 0x800;
    auto surface = [&](uint32_t format, uint32_t base) {
      s.Put({Type0(0x2000, 2), kWide, format << 16 | base});  // RB_SURFACE_INFO pitch 256, RB_COLOR_INFO
      s.Put({Type0(0x2080, 3), 0, 0, 512u << 16 | kWide});
      s.Put({Type0(0x200E, 2), 0, 512u << 16 | kWide});
      s.Run();
    };
    auto resolve = [&](const vk::SurfaceKey& key, const float* colour, uint32_t base, uint32_t width, uint32_t height,
                       uint32_t dest_rows, uint32_t dest_format) {
      const float rv[3][2] = {{0, 0}, {float(width), 0}, {float(width), float(height)}};
      for (uint32_t i = 0; i < 3; ++i) {
        SetBig(rect + 8 * i, Bits(rv[i][0]));
        SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
      }
      CHECK(renderer.ClearColor(key, colour));
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      // endian 0; k_32_FLOAT as a float number (Far Cry 3's info 0000F202: kept on the GPU)
      s.Put({Type0(0x2318, 4), 0u, base, kWide | dest_rows << 16, dest_format << 7 | (dest_format == 36 ? 7u << 13 : 0u)});
      s.Reg(0x2208, 6);
      s.DrawAuto(8, 3);
      s.Reg(0x2208, 4);
      s.Run();
    };
    auto missed = [&](uint32_t base) {
      cache->source_misses().clear();
      std::string error;
      // k_8_8_8_8, 256x288, tiled, pitch 256, endian 0
      const uint32_t fetch[6] = {2u | (kWide / 32) << 22 | 1u << 31, base | 6u, (kWide - 1) | (kTall - 1) << 13,
                                 0x688u << 1, 0, 1u << 9};
      const bool viewed = cache->View(fetch, vk::TextureCache::ViewType::k2DArray, error) != VK_NULL_HANDLE;
      CHECK(viewed);
      uint32_t misses = 0;
      for (const auto& [why, miss] : cache->source_misses()) {
        std::printf("gfx_render_tests:   miss: %s\n", vk::TextureCache::FormatSourceMiss(why, miss).c_str());
        misses += miss.count;
      }
      cache->source_misses().clear();
      return misses;
    };
    const vk::SurfaceKey colour_key{0, kWide, 0, 0}, float_key{1024, kWide, 14, 0};
    const float blue[4] = {0, 0.5f, 1, 1}, green[4] = {0, 1, 0, 1}, half[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    surface(0, 0);
    const uint32_t j = 0x240000, joined = j + 160 * kRowBytes, above = j - 160 * kRowBytes;
    resolve(colour_key, blue, j, kWide, kTall, kTall, 6);
    resolve(colour_key, green, joined, kWide, kTall, kTall, 6);
    resolve(colour_key, blue, above, kWide, 320, 320, 6);
    const vk::TextureCache::GpuSource* jsource = cache->FindGpuSource(j);
    const bool overlaid = jsource && jsource->overlaid;
    const uint32_t overlaid_misses = missed(joined);
    const uint32_t j2 = 0x2C0000, u = j2 + kTall * kRowBytes;
    surface(14, 1024);
    resolve(float_key, half, u, kWide, kTall, kTall, 36);
    surface(0, 0);
    resolve(colour_key, blue, j2, kWide, kTall, kTall, 6);
    resolve(colour_key, green, u, 64, 64, kTall, 6);
    const uint32_t seeded_misses = missed(u);
    CHECK(renderer.WriteBackForTools(j2));
    uint32_t word = 0, rect_word = 0;
    std::memcpy(&word, g_memory + u + uint32_t(vk::TiledOffset2D(200, 200, kWide, 2)), 4);
    std::memcpy(&rect_word, g_memory + u + uint32_t(vk::TiledOffset2D(10, 10, kWide, 2)), 4);
    std::printf("gfx_render_tests: resolves joined at a row offset: overlaid source %s, its texture %u misses; "
                "seeded rows: texture %u misses, memory below the rectangle %08X (want %08X), in it %08X\n",
                overlaid ? "yes" : "NO", overlaid_misses, seeded_misses, word, Bits(0.5f), rect_word);
    CHECK(overlaid && overlaid_misses == 0 && seeded_misses == 0 && word == Bits(0.5f) && rect_word != word);
    cache->DropGpuSources(above, j2);
    cache->DropGpuSources(j2, j2 + 0x100000);
    SetBig(rect + 8 * 1, Bits(float(kSize)));  // the copy rectangle as the scenarios after expect it
    SetBig(rect + 8 * 2, Bits(float(kSize)));
    SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
  }

  // Three resolves side by side in one destination (Far Cry 3's 768-wide shadow cascades in a 2304-wide atlas), here
  // 256 wide in a 1024 pitch, 288 rows each (kept on the GPU), two frames: the second and third join the first's image
  // beside the last resolve there in both. The second frame's first resolve kept the union of the three for its
  // write-back (768 wide), and the second, compared with that, stayed apart: the atlas texture read memory.
  {
    constexpr uint32_t kWide = 1024, kTall = 288, kPart = 256;
    const uint32_t rect = kVertices + 0x800, atlas = 0x400000;
    const vk::SurfaceKey key{0, kWide, 0, 0};
    s.Put({Type0(0x2000, 2), kWide, 0u << 16 | 0});  // RB_SURFACE_INFO pitch 1024, RB_COLOR_INFO k_8_8_8_8
    s.Put({Type0(0x2080, 3), 0, 0, 512u << 16 | kWide});
    s.Put({Type0(0x200E, 2), 0, 512u << 16 | kWide});
    s.Run();
    const float rv[3][2] = {{0, 0}, {float(kPart), 0}, {float(kPart), float(kTall)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    auto resolve = [&](uint32_t base) {
      const float colour[4] = {1, 0.5f, 0, 1};
      CHECK(renderer.ClearColor(key, colour));
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      s.Put({Type0(0x2318, 4), 0u, base, kWide | kTall << 16, 6u << 7});  // k_8_8_8_8, no swap
      s.Reg(0x2208, 6);
      s.DrawAuto(8, 3);
      s.Reg(0x2208, 4);
      s.Run();
    };
    auto own = [&](uint32_t base) {
      char line[32];
      std::snprintf(line, sizeof(line), "resolve %08X:", base);
      return renderer.ResolveLayout().find(line) != std::string::npos;
    };
    const uint32_t second = atlas + uint32_t(vk::TiledOffset2D(int32_t(kPart), 0, kWide, 2));
    const uint32_t third = atlas + uint32_t(vk::TiledOffset2D(int32_t(2 * kPart), 0, kWide, 2));
    uint32_t apart = 0;
    for (uint32_t frame = 0; frame < 2; ++frame) {
      resolve(atlas);
      resolve(second);
      apart += own(second);
      resolve(third);
      apart += own(third);
    }
    std::printf("gfx_render_tests: three resolves side by side, two frames: %u of 4 apart\n", apart);
    CHECK(apart == 0);
    if (vk::TextureCache* cache = renderer.texture_cache()) cache->DropGpuSources(atlas, atlas + 0x200000);
    SetBig(rect + 8 * 1, Bits(float(kSize)));  // the copy rectangle as the scenarios after expect it
    SetBig(rect + 8 * 2, Bits(float(kSize)));
    SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
  }

  // A capture's start state (Renderer::SaveState): two bands kept on the GPU (288 rows each, not read back) resolved
  // before a capture starts, then presented in turn by its kicks. Replayed into a fresh renderer with the state put
  // back: the frames the capture recorded, and the same resolve layout (every resolve and GPU source kept from the
  // cases before, line for line). With the state ignored (as before it was kept): the frames read memory that never
  // held the bands.
  {
    constexpr uint32_t kWide = 256, kTall = 288;
    const uint32_t rect = kVertices + 0x800, low = 0x160000, high = low + kWide * kTall * 4;
    const float rv[3][2] = {{0, 0}, {float(kWide), 0}, {float(kWide), float(kTall)}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(rect + 8 * i, Bits(rv[i][0]));
      SetBig(rect + 8 * i + 4, Bits(rv[i][1]));
    }
    const vk::SurfaceKey key{0, kWide, 0, 0};
    s.Put({Type0(0x2000, 2), kWide, 0u << 16 | 0});  // RB_SURFACE_INFO pitch 256, RB_COLOR_INFO k_8_8_8_8
    s.Put({Type0(0x2080, 3), 0, 0, 512u << 16 | kWide});
    s.Put({Type0(0x200E, 2), 0, 512u << 16 | kWide});
    s.Run();
    const float colours[2][4] = {{1, 0, 1, 1}, {1, 1, 1, 1}};
    for (uint32_t i = 0; i < 2; ++i) {
      const uint32_t base = i ? high : low;
      CHECK(renderer.ClearColor(key, colours[i]));
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, rect | 3, 2u | 6u << 2});
      s.Put({Type0(0x2318, 4), 0u, base, kWide | kTall << 16, 6u << 7});  // k_8_8_8_8, no swap
      s.Reg(0x2208, 6);
      s.DrawAuto(8, 3);
      s.Reg(0x2208, 4);
      s.Put({Type0(0x4800, 6), 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31, 6u | base,
             (kWide - 1) | (kTall - 1) << 13, 0x688u << 1, 0, 1u << 9});
      s.Run();
    }
    const std::string path = "gfx_render_tests_state.a360cap";
    std::string saved;
    uint64_t state_bytes = 0;
    uint32_t reference_right = 0;
    {
      capture::Writer writer;
      CHECK(writer.Open(path, g_memory, kMemory, cp.registers(), reg::kRegisterCount, "gfx_render_tests state"));
      writer.Shaders(cp.shader(0).microcode, cp.shader(1).microcode);
      writer.GammaRamp(cp.gamma_table(), cp.gamma_pwl());
      const std::vector<uint8_t> state = renderer.SaveState(saved);
      state_bytes = state.size();
      writer.RendererState(state);
      cp.SetCapture(&writer);
      std::vector<uint32_t> frame;
      for (uint32_t i = 0; i < 2; ++i) {
        const uint32_t base = i ? high : low;
        // The front buffer: texture fetch constant 0 (what VdSwap writes), then the swap.
        s.Put({Type0(0x4800, 6), 2u | 2u << 10 | 2u << 13 | 2u << 22 | 1u << 31, 6u | base,
               (kWide - 1) | (kTall - 1) << 13, 0x688u << 1, 0, 1u << 9});
        s.Put({Type3(pm4::XE_SWAP, 4), 0x53574150, base, kWide, kTall});
        s.Run();
        const uint32_t want = Rgba(uint8_t(colours[i][0] * 255), uint8_t(colours[i][1] * 255),
                                   uint8_t(colours[i][2] * 255), 255);
        CHECK(renderer.ReadFrame(frame) && frame.size() == kWide * kTall);
        if (frame.size() != kWide * kTall) continue;
        for (uint32_t px : frame) reference_right += px == want;
        writer.Frame(kWide, kTall, frame.data());
      }
      cp.SetCapture(nullptr);
      writer.Close();
    }
    auto replay = [&](bool restore, capture::ReplayStats& rs) {
      uint32_t wrong = 0, compared = 0;
      auto* fresh = static_cast<uint8_t*>(::operator new(kMemory, std::align_val_t(65536)));
      std::memset(fresh, 0, kMemory);
      {
        vk::VulkanRenderer replay_renderer(device, fresh, kMemory);
        CHECK(replay_renderer.Initialize());
        CommandProcessor replay_cp(fresh);
        replay_cp.SetRenderer(&replay_renderer);
        replay_cp.SetInterruptHandler([](uint32_t, uint32_t) {});
        std::string error;
        const bool ok = capture::Replay(path, replay_cp, fresh, kMemory, [&](uint32_t w, uint32_t h, const uint32_t* rgba) {
          std::vector<uint32_t> ours;
          if (!replay_renderer.ReadFrame(ours) || ours.size() != size_t(w) * h) {
            wrong += w * h;
            return;
          }
          ++compared;
          for (size_t i = 0; i < ours.size(); ++i) wrong += ours[i] != rgba[i];
        }, rs, error, {}, {}, restore);
        CHECK(ok && rs.frames == 2 && rs.state);
        CHECK(replay_renderer.stats().failed == 0);
      }
      ::operator delete(fresh, std::align_val_t(65536));
      return wrong;
    };
    capture::ReplayStats with_state, without_state;
    const uint32_t wrong_with = replay(true, with_state), wrong_without = replay(false, without_state);
    auto layout = [](const std::string& summary) {
      const size_t line = summary.find('\n');
      return line == std::string::npos ? std::string() : summary.substr(line + 1);
    };
    const std::string live = layout(saved), put_back = layout(with_state.state_summary);
    const bool same_layout = with_state.state_restored && !live.empty() && live == put_back;
    auto lines = [&](const char* kind) {
      size_t n = 0;
      for (size_t at = 0; (at = live.find(kind, at)) != std::string::npos; ++at) n += at == 0 || live[at - 1] == '\n';
      return n;
    };
    const size_t resolves = lines("resolve "), sources = lines("source ");
    std::printf("gfx_render_tests: capture start state: %zu resolves and %zu GPU sources (%llu KB); put back: layout %s, "
                "%u of %u pixels differ from the capture's frames; ignored: %u differ\n",
                resolves, sources, (unsigned long long)(state_bytes >> 10), same_layout ? "the same" : "DIFFERENT",
                wrong_with, 2 * kWide * kTall, wrong_without);
    if (!same_layout) {
      std::printf("gfx_render_tests:   saved: %s\ngfx_render_tests:   put back: %s\n", saved.substr(0, 2000).c_str(),
                  with_state.state_summary.substr(0, 2000).c_str());
    }
    CHECK(reference_right == 2 * kWide * kTall);
    CHECK(same_layout && wrong_with == 0 && wrong_without > 0);
    CHECK(!without_state.state_restored);
    std::remove(path.c_str());
    SetBig(rect + 8 * 1, Bits(float(kSize)));  // the copy rectangle as the scenarios after expect it
    SetBig(rect + 8 * 2, Bits(float(kSize)));
    SetBig(rect + 8 * 2 + 4, Bits(float(kSize)));
  }

  // The title's 2x MSAA drawn as one sample (SetGuestMsaaOneSample), against a renderer drawing both: a rectangle
  // from x = -1 to a vertical edge at window x 32.6 over a 64x32 2x surface (column 32's samples at 32.25 and 32.75:
  // sample 0 lit, sample 1 not), then resolved with the samples averaged (k_8_8_8_8). Both samples: column 32's
  // sample rows alternate, its resolve between the lit and unlit pixels. One sample: every pixel's sample 1 is its
  // sample 0 (column 32 lit in all rows), the resolve gives sample 0 (column 32 as lit as column 10); every other pixel
  // the same in both.
  {
    const float x1 = 0.01875f;
    const float edge[4][4] = {{-1, -1, 0.5f, 1}, {x1, -1, 0.5f, 1}, {-1, 1, 0.5f, 1}, {x1, 1, 0.5f, 1}};
    const uint32_t edge_vertices = kVertices + 0x5200, copy_rect = kVertices + 0x5300, resolved = 0x1C0000;
    for (uint32_t i = 0; i < 4; ++i) {
      for (uint32_t c = 0; c < 4; ++c) SetBig(edge_vertices + 16 * i + 4 * c, Bits(edge[i][c]));
    }
    const float copy_vertices[3][2] = {{0, 0}, {64, 0}, {64, 32}};
    for (uint32_t i = 0; i < 3; ++i) {
      SetBig(copy_rect + 8 * i, Bits(copy_vertices[i][0]));
      SetBig(copy_rect + 8 * i + 4, Bits(copy_vertices[i][1]));
    }
    struct Drawn {
      std::vector<uint8_t> samples, resolve;
      uint32_t failed = 0;
    };
    auto draw_2x = [&](bool one_sample) {
      Drawn out;
      vk::VulkanRenderer r(device, g_memory, kMemory);
      r.SetGuestMsaaOneSample(one_sample);
      CHECK(r.Initialize());
      const vk::SurfaceKey target{0, 64, 0, 0};
      CHECK(r.ClearColor(target, black));
      std::memset(g_memory + resolved, 0xCD, 64 * 32 * 4);
      CommandProcessor c(g_memory);
      c.SetRenderer(&r);
      c.InitializeRingBuffer({}, kRing, 12);
      Scene w{c};
      w.Defaults();
      w.Shader(0, t::BuildFetchPositionShader());
      w.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
      w.Reg(0x2000, 64u | 1u << 16);  // RB_SURFACE_INFO: pitch 64, 2x MSAA
      w.Reg(0x2001, 0);               // RB_COLOR_INFO: k_8_8_8_8 at tile 0
      w.Reg(0x2302, 1);
      w.Put({Type0(0x210F, 6), Bits(32), Bits(32), Bits(-16), Bits(16), Bits(1), Bits(0)});
      w.Put({Type0(0x200E, 2), 0, 32u << 16 | 64u});
      w.Put({Type0(0x2080, 3), 0, 0, 32u << 16 | 64u});
      w.Color(30, 140, 230, 255);
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, edge_vertices | 3, 2u | 16u << 2});
      w.DrawAuto(kTriangleStrip, 4);
      w.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, copy_rect | 3, 2u | 6u << 2});
      // Copy control: colour 0, samples 0 and 1 averaged; base, pitch | height, info: k_8_8_8_8.
      w.Put({Type0(0x2318, 4), 4u << 4, resolved, 64u | 32u << 16, 6u << 7});
      w.Reg(0x2208, 6);
      w.DrawAuto(8, 3);
      w.Reg(0x2208, 4);
      w.Reg(0x2302, 0);
      w.Run();
      CHECK(r.ReadBack(target, 64, 64, out.samples));
      out.resolve.assign(g_memory + resolved, g_memory + resolved + 64 * 32 * 4);
      out.failed = r.stats().failed;
      return out;
    };
    const Drawn both = draw_2x(false), one = draw_2x(true);
    auto sample = [](const Drawn& d, uint32_t x, uint32_t row) {
      uint32_t v = 0;
      if (d.samples.size() == 64 * 64 * 4) std::memcpy(&v, d.samples.data() + (size_t(row) * 64 + x) * 4, 4);
      return v;
    };
    auto pixel = [](const Drawn& d, uint32_t x, uint32_t y) {
      uint32_t v;
      std::memcpy(&v, d.resolve.data() + vk::TiledOffset2D(int32_t(x), int32_t(y), 64, 2), 4);
      return v;
    };
    const uint32_t lit = sample(both, 10, 0), unlit = sample(both, 50, 0);
    uint32_t both_alternate = 0, one_pairs = 0, one_column = 0, other_differ = 0, resolve_differ = 0, half = 0, full = 0;
    for (uint32_t y = 0; y < 32; ++y) {
      both_alternate += sample(both, 32, 2 * y) == lit && sample(both, 32, 2 * y + 1) == unlit;
      one_column += sample(one, 32, 2 * y) == lit && sample(one, 32, 2 * y + 1) == lit;
      for (uint32_t x = 0; x < 64; ++x) {
        one_pairs += sample(one, x, 2 * y) == sample(one, x, 2 * y + 1);
        if (x != 32) {
          other_differ += sample(one, x, 2 * y) != sample(both, x, 2 * y) || sample(one, x, 2 * y + 1) != sample(both, x, 2 * y + 1);
          resolve_differ += pixel(one, x, y) != pixel(both, x, y);
        }
      }
      half += pixel(both, 32, y) != pixel(both, 10, y) && pixel(both, 32, y) != pixel(both, 50, y);
      full += pixel(one, 32, y) == pixel(one, 10, y);
    }
    std::printf("gfx_render_tests: 2x MSAA drawn as one sample: column 32 alternating %u of 32 rows with both samples, "
                "lit %u of 32 with one; %u of 2048 pixels' samples alike; %u other samples and %u other resolved pixels "
                "differ; column 32 resolved between %u, as lit %u of 32\n",
                both_alternate, one_column, one_pairs, other_differ, resolve_differ, half, full);
    CHECK(lit != unlit && both.failed == 0 && one.failed == 0);
    CHECK(both_alternate == 32 && one_column == 32 && one_pairs == 2048);
    CHECK(other_differ == 0 && resolve_differ == 0 && half == 32 && full == 32);
  }

  // Colour words over depth drawn first, at 640x352 (Far Cry 3's half-resolution target), each step its own submission:
  // depth 0.25 drawn (ALWAYS, written), the words of 0.625 and stencil 5A restored over it through a colour alias, then
  // quads at 0.5 (must pass LESS) and 0.75 (must not). Radeon's hierarchical depth kept the drawn depth's bounds over a
  // copy into the image: some tiles failed LESS at 0.5, a different count each run. Last, as its surfaces span the rest
  // of EDRAM at pitch 640.
  {
    WriteQuad(0, 0.5f);
    WriteQuad(1, 0.75f);
    WriteQuad(2, 0.25f);
    s.Shader(0, t::BuildFetchPositionShader());
    s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
    const uint32_t green = Rgba(0, 255, 0, 255), red = Rgba(255, 0, 0, 255);
    auto restore = [&](uint32_t depth_format, uint32_t depth24) {
      if (depth_format) s.Reg(0x2002, 1u << 16 | 1024);
      s.Reg(0x2001, 0u << 16 | 1024);  // RB_COLOR_INFO: k_8_8_8_8 over the depth's tile 1024
      s.Reg(kRbDepthControl, 0);
      s.Vertices(1);
      s.Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits(0x5A / 255.0f), Bits((depth24 & 0xFF) / 255.0f),
             Bits(((depth24 >> 8) & 0xFF) / 255.0f), Bits((depth24 >> 16) / 255.0f)});
      s.DrawAuto(kTriangleStrip, 4);
      s.Reg(0x2001, 0);
    };
    for (const uint32_t depth_format : {0u, 1u}) {
      constexpr uint32_t kWide = 640, kRows = 352;
      const uint32_t depth24 = depth_format ? 0xE40000u : 0xA00000u;
      const vk::SurfaceKey colour{0, kWide, 0, 0}, depth{1024, kWide, depth_format, 1};
      const uint64_t word_draws = renderer.stats().depth_word_draws;
      CHECK(renderer.ClearColor(colour, black));
      CHECK(renderer.ClearDepthStencil(depth, 1.0f, 0));
      auto wide = [&] {
        s.Defaults();
        s.Put({Type0(0x2000, 3), kWide, 0u << 16 | 0, depth_format << 16 | 1024});
        s.Put({Type0(0x210F, 6), Bits(kWide / 2.0f), Bits(kWide / 2.0f), Bits(-float(kRows) / 2.0f), Bits(kRows / 2.0f),
               Bits(1), Bits(0)});
        s.Put({Type0(0x200E, 2), 0, kRows << 16 | kWide});
        s.Put({Type0(0x2080, 3), 0, 0, kRows << 16 | kWide});
      };
      wide();
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 2 | 7u << 4);  // z_enable, write, ALWAYS
      s.Vertices(2);
      s.Color(0, 0, 255, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Run();
      wide();
      restore(depth_format, depth24);
      s.Run();
      wide();
      s.Reg(kRbDepthControl, 1u << 1 | 1u << 4);  // z_enable, LESS, no write
      s.Vertices(0);
      s.Color(0, 255, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Vertices(1);
      s.Color(255, 0, 0, 255);
      s.DrawAuto(kTriangleStrip, 4);
      s.Run();
      std::vector<uint8_t> bytes;
      CHECK(renderer.ReadBack(colour, kWide, kRows, bytes) && bytes.size() == size_t(kWide) * kRows * 4);
      uint32_t wide_green = 0, wide_red = 0;
      for (size_t i = 0; i + 4 <= bytes.size(); i += 4) {
        uint32_t w;
        std::memcpy(&w, bytes.data() + i, 4);
        wide_green += w == green;
        wide_red += w == red;
      }
      std::printf("gfx_render_tests: %s drawn, then restored as colour words, 640x352: %u of %u pixels pass LESS at 0.5, "
                  "%u at 0.75\n",
                  depth_format ? "D24FS8" : "D24S8", wide_green, kWide * kRows, wide_red);
      CHECK(wide_green == kWide * kRows && wide_red == 0);
      CHECK(!device.stencil_export() || renderer.stats().depth_word_draws > word_draws);
    }
  }

  // Colour words into depth (CopyColourWords) in one draw against the three passes (copy out, compute, draw in), word
  // for word: a colour surface of varied words (every tile half different, float24 exponents 0 and 15, depth 0 and
  // 0xFFFFFF, stencil bytes of every value) at pitch 200 (2.5 tiles: the last tile's halves not swapped), into D24S8
  // and D24FS8 surfaces on the device's host depth format and on D32S8, from k_8_8_8_8 and k_2_10_10_10, 1x and 2x
  // (the layers: loaded from the rows after the three passes, written by the draw), scales 1 and 2, over row ranges
  // that start at other tile rows on each side and one cut by the end of the surface. Every depth texel and stencil
  // byte of the rows (and of the layers) equal; each also checked against the word it came from.
  {
    constexpr uint32_t kPitch = 200;
    struct Rows {
      uint32_t colour_row, depth_row, rows;
    };
    const Rows cases[3] = {{0, 0, 4}, {3, 1, 5}, {254, 250, 6}};  // the last: the colour's end cuts it at 2 tile rows
    uint32_t combos = 0, fused_draws = 0, layer_draws = 0, differ = 0, layer_differ = 0, wrong_stencil = 0, wrong_depth = 0;
    uint32_t loads_fused = 0, failed = 0;
    for (const uint32_t scale : {1u, 2u}) {
      for (const bool force_d32 : {false, true}) {
        vk::VulkanRenderer r2(device, g_memory, kMemory, scale);
        if (force_d32) r2.SetDepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT);
        CHECK(r2.Initialize());
        vk::VulkanRenderer::Surface* probe = r2.GetSurface({1024, kPitch, 0, 1});
        CHECK(probe != nullptr);
        if (!probe) continue;
        const bool host_unorm = probe->image.format == VK_FORMAT_D24_UNORM_S8_UINT;
        const uint32_t width = kPitch * scale, rows_per_tile = 16 * scale, height = probe->image.height;
        for (const uint32_t colour_format : {0u, 2u}) {
          const vk::SurfaceKey colour_key{0, kPitch, colour_format, 0};
          vk::VulkanRenderer::Surface* colour = r2.GetSurface(colour_key);
          CHECK(colour != nullptr);
          if (!colour) continue;
          // The colour words: a hash of the texel, with chosen words in the first rows of each case's range.
          std::vector<uint32_t> words(size_t(width) * colour->image.height);
          for (size_t i = 0; i < words.size(); ++i) {
            uint32_t h = uint32_t(i) * 0x9E3779B9u + colour_format * 0x85EBCA6Bu;
            h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12;
            words[i] = h;
          }
          const uint32_t chosen[] = {0x00000000u, 0xFFFFFFFFu, 0x000000FFu, 0xFFFFFF00u, 0x0FFFFF5Au, 0x00000A01u,
                                     0xF000007Fu, 0xEFFFFF80u, 0x10000033u, 0x7FFFFFC3u, 0x80000011u, 0x00001000u};
          for (const Rows& c : cases) {
            const size_t first = size_t(c.colour_row) * rows_per_tile * width;
            for (uint32_t k = 0; k < std::size(chosen); ++k) {
              words[first + 3 * k] = chosen[k];                               // in a tile's first half
              words[first + size_t(width) + 40 * scale + 3 * k] = chosen[k];  // in its second half, a row below
            }
          }
          std::vector<uint8_t> bytes(words.size() * 4);
          std::memcpy(bytes.data(), words.data(), bytes.size());
          for (const uint32_t depth_format : {0u, 1u}) {
            for (const bool views : {false, true}) {
              // A surface of its own for each: layers made for one are not there in the others.
              const vk::SurfaceKey depth_key{1024 + 8 * (colour_format + depth_format * 4 + (views ? 1 : 0)), kPitch, depth_format, 1};
              for (const Rows& c : cases) {
                std::vector<uint32_t> depth[2], layer_depth[2];
                std::vector<uint8_t> stencil[2], layer_stencil[2];
                for (const bool fused : {false, true}) {
                  r2.SetColourWordsPasses(fused, fused);
                  CHECK(r2.WriteRowsForTests(colour_key, 0, width, colour->image.height, bytes));
                  CHECK(r2.ClearDepthStencil(depth_key, 0.375f, 0xC3));
                  if (views) {
                    CHECK(r2.MakeViewsForTests(depth_key));
                  }
                  const vk::RendererStats before = r2.stats();
                  CHECK(r2.CopyColourWordsForTests(colour_key, depth_key, c.colour_row, c.depth_row, c.rows, views));
                  const vk::RendererStats& after = r2.stats();
                  failed += after.failed - before.failed;
                  if (fused) {
                    fused_draws += uint32_t(after.colour_words_fused - before.colour_words_fused);
                    layer_draws += uint32_t(after.colour_words_layers - before.colour_words_layers);
                    loads_fused += after.view_loads - before.view_loads;
                  }
                  CHECK(r2.ReadDepthStencilForTests(depth_key, false, depth[fused], stencil[fused]));
                  if (views) {
                    CHECK(r2.ReadDepthStencilForTests(depth_key, true, layer_depth[fused], layer_stencil[fused]));
                  }
                }
                ++combos;
                for (size_t i = 0; i < depth[0].size() && i < depth[1].size(); ++i) {
                  differ += depth[0][i] != depth[1][i] || stencil[0][i] != stencil[1][i];
                }
                differ += depth[0].size() != depth[1].size() || depth[0].empty();
                for (size_t i = 0; views && i < layer_depth[0].size() && i < layer_depth[1].size(); ++i) {
                  layer_differ += layer_depth[0][i] != layer_depth[1][i] || layer_stencil[0][i] != layer_stencil[1][i];
                }
                layer_differ += views && (layer_depth[0].size() != layer_depth[1].size() || layer_depth[0].empty());
                // Against the words: the texels the copy wrote, each tile's halves swapped (not past the width).
                const uint32_t top = c.depth_row * rows_per_tile, source_top = c.colour_row * rows_per_tile;
                const uint32_t copied = std::min({c.rows * rows_per_tile, height - top, colour->image.height - source_top});
                const uint32_t half = 40 * scale;
                for (uint32_t y = 0; y < copied && depth[1].size() == size_t(width) * height; ++y) {
                  for (uint32_t x = 0; x < width; ++x) {
                    const uint32_t within = x % (2 * half);
                    uint32_t from = x - within + (within < half ? within + half : within - half);
                    if (from >= width) from = x;
                    const uint32_t word = words[size_t(source_top + y) * width + from];
                    const size_t at = size_t(top + y) * width + x;
                    wrong_stencil += stencil[1][at] != (word & 0xFF);
                    const uint32_t d24 = word >> 8, got = depth[1][at];
                    // float24: 4 exponent bits (bias 15), 20 mantissa bits, as a float (up to 2: a float depth
                    // attachment may keep it or clamp it to 1).
                    const uint32_t f24 = (d24 >> 20) == 0 ? std::bit_cast<uint32_t>(float(d24 & 0xFFFFF) * 0x1p-34f)
                                                          : (d24 << 3) + 0x38000000u;
                    bool ok;
                    if (depth_format == 1) {
                      // The shader's product and sum, in floats.
                      const uint32_t unorm = std::min(uint32_t(std::bit_cast<float>(f24) * 16777215.0f + 0.5f), 0xFFFFFFu);
                      ok = host_unorm ? got == unorm
                                      : got == f24 || (f24 > 0x3F800000u && got == 0x3F800000u);
                    } else {
                      // As a float: the shader's division by 16777215, which a driver may make a product with the rounded
                      // reciprocal (one unit above from 0.5 up).
                      ok = host_unorm ? got == d24
                                      : std::abs(std::lround(double(std::bit_cast<float>(got)) * 16777215.0) - long(d24)) <= 1;
                    }
                    if (!ok && !wrong_depth++) {
                      std::printf("gfx_render_tests: first depth texel unlike its word: word %08X, got %08X, %s into %s, scale %u, "
                                  "column %u, row %u\n",
                                  word, got, depth_format == 1 ? "float24" : "unorm24", host_unorm ? "D24" : "D32", scale, x, top + y);
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
    std::printf("gfx_render_tests: colour words into depth, one draw against three passes: %u cases, %u texels differ "
                "in the rows, %u in the layers; %u stencil bytes and %u depth texels unlike their words; %u fused draws, "
                "%u into the layers, %u layer loads after them, %u failed\n",
                combos, differ, layer_differ, wrong_stencil, wrong_depth, fused_draws, layer_draws, loads_fused, failed);
    CHECK(combos == 2 * 2 * 2 * 2 * 2 * 3 && differ == 0 && layer_differ == 0 && wrong_stencil == 0 && wrong_depth == 0 &&
          failed == 0);
    CHECK(!device.stencil_export() || (fused_draws == combos && layer_draws == combos / 2 && loads_fused == 0));
  }

  std::printf("gfx_render_tests: guest memory %s\n", renderer.guest_memory_in_place() ? "read in place" : "copied per draw");
  std::printf("gfx_render_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
