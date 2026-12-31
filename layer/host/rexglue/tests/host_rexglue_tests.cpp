// The graphics binding inside a running reference runtime (ReXGlue, tool mode: memory and kernel, no GPU): this test
// is the "title". It overrides the Vd* exports as a title does (ANY360_REXGLUE_GRAPHICS_EXPORTS), checks that before
// the binding they reach the runtime's own exports, registers the GPU MMIO range the runtime's graphics system
// would have (a placeholder that must never be reached afterwards), then binds and drives a ring the way a title
// does: Vd* calls for the ring, the read-pointer write-back and the interrupt callback, packets in guest memory, and
// the write pointer stored through the MMIO handler. The command processor must run the ring, write the read pointer
// back, and the title's callback (a guest function) must run on the runtime's thread for the ring's INTERRUPT
// (source 1) and for vertical blanks (source 0).
// Run: host_rexglue_tests [--gpu NAME]
#include <utility>
#include <vector>
#include <algorithm>
#include <initializer_list>
#include <tuple>
#include <bit>
#include <rex/cvar.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/mmio_handler.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

#include "../../../gfx/tests/ucode_encode.h"
#include "any360/host/module_host.h"
#include "any360/host/rexglue.h"
#include "any360/host/system.h"

namespace any360::host::rexglue::d3d_draw {
bool DrawRecords();
}

ANY360_REXGLUE_GRAPHICS_EXPORTS()
ANY360_REXGLUE_BIND_GRAPHICS(VdSwap)
#include "any360/host/display_exports.inc"

namespace {

constexpr uint32_t kEntry = 0x82000000, kCallback = 0x82000100;
constexpr uint32_t kCpRbWptr = 0x7FC80000 + 0x01C5 * 4;

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

std::string g_gpu;
std::atomic<bool> g_done{false};
std::atomic<int> g_interrupts[2] = {0, 0};
std::atomic<uint32_t> g_user_data{0}, g_placeholder_writes{0};
std::atomic<bool> g_on_runtime_thread{true};
// The interrupt callback held (a title's waiting on its own lock), and what it saw at g_fence_at when it started.
std::atomic<bool> g_hold{false};
std::atomic<uint32_t> g_fence_at{0}, g_fence_seen{0};
// XDK D3D's fence: the counter the ring interrupt's callback acknowledges, and what it found there.
std::atomic<uint32_t> g_ack_at{0}, g_acks{0}, g_bad_acks{0};
std::atomic<int> g_ack_work_us{0};  // the callback's work before it acknowledges
std::atomic<int64_t> g_started_ns{0};  // when the last ring interrupt's callback began
std::mutex g_log_mutex;
std::string g_log;  // the binding's log lines (it keeps the logger for its whole life)

uint32_t PlaceholderRead(void*, void*, uint32_t) { return 0; }
void PlaceholderWrite(void*, void*, uint32_t, uint32_t) { ++g_placeholder_writes; }

int g_route = 0;
void RouteAny360(PPCContext&, uint8_t*) { g_route = 1; }
void RouteRuntime(PPCContext&, uint8_t*) { g_route = 2; }
int Route(bool reference, PPCContext& ctx, uint8_t* base) {
  g_route = 0;
  any360::host::rexglue::CallDisplayExport("Route", &RouteAny360, reference ? &RouteRuntime : nullptr, ctx, base);
  return g_route;
}
uint16_t Load16(uint8_t* base, uint32_t address) { return uint16_t(base[address] << 8 | base[address + 1]); }

uint32_t Load32(uint8_t* base, uint32_t address) {
  uint32_t v;
  std::memcpy(&v, base + address, 4);
  return __builtin_bswap32(v);
}
void Store32(uint8_t* base, uint32_t address, uint32_t value) {
  value = __builtin_bswap32(value);
  std::memcpy(base + address, &value, 4);
}

// The title's graphics interrupt callback: r3 the source, r4 its user data.
void Callback(PPCContext& ctx, uint8_t* base) {
  if (!rex::system::XThread::GetCurrentThread()) g_on_runtime_thread = false;
  g_user_data = ctx.r4.u32;
  if (ctx.r3.u32 == 1) g_started_ns = std::chrono::steady_clock::now().time_since_epoch().count();
  if (ctx.r3.u32 == 1 && g_hold) {
    uint32_t seen;
    std::memcpy(&seen, base + g_fence_at.load(), 4);
    g_fence_seen = __builtin_bswap32(seen);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (g_hold && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  if (ctx.r3.u32 == 1 && g_ack_at) {
    uint32_t counter;
    std::memcpy(&counter, base + g_ack_at.load(), 4);
    if (__builtin_bswap32(counter) != 4) ++g_bad_acks;
    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(g_ack_work_us.load());
    while (std::chrono::steady_clock::now() < until) {
    }
    Store32(base, g_ack_at, 0);
    ++g_acks;
  }
  if (ctx.r3.u32 < 2) ++g_interrupts[ctx.r3.u32];
}

void Entry(PPCContext& ctx, uint8_t* base) {
  auto* runtime = rex::Runtime::instance();
  rex::memory::Memory* memory = runtime->memory();
  using namespace any360::host::rexglue;

  // Before the binding: the overrides reach the runtime's exports, found in its library by name.
  CHECK(!GraphicsBound());
  CHECK(!d3d_draw::DrawRecords());
  CHECK(ReferenceExport("__imp__VdSwap") != nullptr && ReferenceExport("__imp__NoSuchExport") == nullptr);
  const uint32_t scratch = memory->SystemHeapAlloc(0x200, 0x100);
  ctx.r3.u64 = scratch;
  ctx.r4.u64 = scratch + 0x100;
  __imp__VdGetSystemCommandBuffer(ctx, base);
  CHECK(Load32(base, scratch) == 0xBEEF0000 && Load32(base, scratch + 0x100) == 0xBEEF0001);

  // The display calls before the binding: the runtime's (with none, Any360's). Any360's mode at 1280x720 is the
  // runtime's window's, at render scale 1 and 2 alike.
  CHECK(Route(true, ctx, base) == 2 && Route(false, ctx, base) == 1);
  ctx.r3.u64 = scratch;
  __imp__VdQueryVideoMode(ctx, base);
  const uint32_t runtime_width = Load32(base, scratch), runtime_height = Load32(base, scratch + 4);
  std::printf("host_rexglue_tests: the runtime's display mode %ux%u\n", runtime_width, runtime_height);
  for (const uint32_t scale : {1u, 2u}) {
    GraphicsOptions at720;
    at720.resolution_scale = scale;
    ApplyDisplayMode(at720);
    std::memset(base + scratch, 0xCD, 0x100);
    ctx.r3.u64 = scratch;
    any360_VdQueryVideoMode(ctx, base);
    CHECK(Load32(base, scratch) == 1280 && Load32(base, scratch + 4) == 720);
    CHECK(Load32(base, scratch) == runtime_width && Load32(base, scratch + 4) == runtime_height);
    ctx.r3.u64 = scratch + 0x80;
    any360_VdGetCurrentDisplayInformation(ctx, base);
    CHECK(Load16(base, scratch + 0x80) == 1280 && Load16(base, scratch + 0x82) == 720);
  }

  // The binding.
  GraphicsOptions options;
  options.gpu = g_gpu;
  options.width = 320, options.height = 180;
  options.vblank_hz = 200.0;
  options.upscale = GraphicsOptions::Upscale::kFsr1;
  options.fsr_sharpness = 0.5f;
  // Tool mode has no display window: the binding renders and says it presents nowhere.
  options.log = [](const std::string& line) {
    std::lock_guard lock(g_log_mutex);
    g_log += line + "\n";
  };
  CHECK(rex::cvar::SetFlagByName("any360_render_scale", "2") && rex::cvar::SetFlagByName("any360_msaa_samples", "4"));
  std::string error;
  if (!StartGraphics(options, error)) {
    std::printf("host_rexglue_tests: StartGraphics: %s\n", error.c_str());
    ++g_failures;
    g_done = true;
    return;
  }
  CHECK(GraphicsBound());
  CHECK(d3d_draw::DrawRecords());
  // Bound: the display calls are Any360's, the guest's mode the command processor presents (320x180, render scale 2).
  CHECK(Route(true, ctx, base) == 1);
  std::memset(base + scratch, 0xCD, 0x100);
  ctx.r3.u64 = scratch;
  __imp__VdQueryVideoMode(ctx, base);
  ctx.r3.u64 = scratch + 0x40;
  __imp__XGetVideoMode(ctx, base);
  CHECK(Load32(base, scratch) == 320 && Load32(base, scratch + 4) == 180);
  CHECK(std::memcmp(base + scratch, base + scratch + 0x40, 48) == 0);
  ctx.r3.u64 = scratch + 0x80;
  __imp__VdGetCurrentDisplayInformation(ctx, base);
  CHECK(Load16(base, scratch + 0x80) == 320 && Load16(base, scratch + 0x82) == 180);
  {
    std::lock_guard lock(g_log_mutex);
    CHECK(g_log.find("no display window; frames are rendered, not presented") != std::string::npos);
    // The scale and MSAA settings reach the renderer over the title's 1 and 1.
    CHECK(g_log.find("render targets at 2x the title's resolution, 4 sample(s) a pixel") != std::string::npos);
    // The upscale option reaches the renderer (unless ANY360_UPSCALE overrides it).
    const char* upscale_env = std::getenv("ANY360_UPSCALE");
    if (!upscale_env || !*upscale_env) {
      CHECK(g_log.find("frames scaled to the window with FSR 1 (sharpness") != std::string::npos);
      if (!std::getenv("ANY360_FSR_SHARPNESS")) CHECK(g_log.find("FSR 1 (sharpness 0.50 stops)") != std::string::npos);
    }
  }

  // The title's side: a 64 KB ring and the write-back word in physical memory, the callback, then an INTERRUPT
  // packet for CPU 2 and padding, kicked through the GPU MMIO.
  const uint32_t ring = memory->SystemHeapAlloc(0x10000, 0x10000, rex::memory::kSystemHeapPhysical);
  const uint32_t write_back = memory->SystemHeapAlloc(0x100, 0x100, rex::memory::kSystemHeapPhysical);
  std::printf("host_rexglue_tests: ring %08X, write-back %08X\n", ring, write_back);
  ctx.r3.u64 = ring;
  ctx.r4.u64 = 13;  // log2 of its quadwords: 64 KB
  __imp__VdInitializeRingBuffer(ctx, base);
  ctx.r3.u64 = write_back;
  ctx.r4.u64 = 2;
  __imp__VdEnableRingBufferRPtrWriteBack(ctx, base);
  ctx.r3.u64 = kCallback;
  ctx.r4.u64 = 0x1234;
  __imp__VdSetGraphicsInterruptCallback(ctx, base);
  uint32_t at = 0;
  Store32(base, ring + 4 * at++, 3u << 30 | 0u << 16 | 0x54u << 8);  // INTERRUPT, one dword: the CPU mask
  Store32(base, ring + 4 * at++, 1u << 2);
  while (at < 8) Store32(base, ring + 4 * at++, 2u << 30);  // type-2 padding
  rex::runtime::MMIOHandler::global_handler()->CheckStore(kCpRbWptr, at);

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while ((g_interrupts[1] < 1 || g_interrupts[0] < 5 || Load32(base, write_back) == 0) &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  uint32_t read_back = 0;
  std::memcpy(&read_back, base + write_back, 4);
  std::printf("host_rexglue_tests: %d ring interrupts, %d vertical blanks, user data %04X, read pointer written back "
              "%08X (raw), placeholder MMIO writes %u\n",
              g_interrupts[1].load(), g_interrupts[0].load(), g_user_data.load(), read_back, g_placeholder_writes.load());
  CHECK(g_interrupts[1] == 1 && g_interrupts[0] >= 5 && g_user_data == 0x1234 && g_on_runtime_thread);
  CHECK(read_back == at || __builtin_bswap32(read_back) == at);
  CHECK(g_placeholder_writes == 0);

  // A fence, an interrupt whose callback waits, a fence: the stream goes on beside the callback, which sees the first
  // fence; the interrupts after it run in order once it returns.
  auto put = [&](uint32_t word) { Store32(base, ring + 4 * (at++ % 0x4000), word); };
  auto memory_write = [&](uint32_t address, uint32_t value) {
    put(3u << 30 | 1u << 16 | 0x3Du << 8);  // MEM_WRITE: the address (8-in-32 swap), the value
    put((address & 0x1FFFFFFFu) | 2u);
    put(value);
  };
  // From the kick of an INTERRUPT to its callback's start, the GPU idle.
  std::vector<double> delays;
  for (int i = 0; i < 301; ++i) {
    put(3u << 30 | 0u << 16 | 0x54u << 8), put(1u << 2);
    while (at % 8) put(2u << 30);
    const int before = g_interrupts[1];
    const auto kicked = std::chrono::steady_clock::now();
    rex::runtime::MMIOHandler::global_handler()->CheckStore(kCpRbWptr, at);
    while (g_interrupts[1] == before && std::chrono::steady_clock::now() - kicked < std::chrono::seconds(2)) {
      std::this_thread::yield();
    }
    delays.push_back(std::chrono::duration<double, std::micro>(
                         std::chrono::steady_clock::duration(g_started_ns.load()) - kicked.time_since_epoch())
                         .count());
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::sort(delays.begin(), delays.end());
  std::printf("host_rexglue_tests: kick to ring interrupt callback: median %.1f us, 99th of 100 %.1f us\n",
              delays[delays.size() / 2], delays[delays.size() * 99 / 100]);
  const int counted = g_interrupts[1];
  const uint32_t first_fence = write_back + 16, second_fence = write_back + 32;
  g_fence_at = first_fence;
  g_hold = true;
  const auto held_at = std::chrono::steady_clock::now();
  memory_write(first_fence, 0x11);
  put(3u << 30 | 0u << 16 | 0x54u << 8), put(1u << 2);
  memory_write(second_fence, 0x22);
  for (int i = 0; i < 4; ++i) put(3u << 30 | 0u << 16 | 0x54u << 8), put(1u << 2);
  while (at % 8) put(2u << 30);
  rex::runtime::MMIOHandler::global_handler()->CheckStore(kCpRbWptr, at);
  while (Load32(base, second_fence) != 0x22 && std::chrono::steady_clock::now() - held_at < std::chrono::seconds(4)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  const bool went_on = Load32(base, second_fence) == 0x22 && g_interrupts[1] == counted;
  g_hold = false;
  const auto released = std::chrono::steady_clock::now();
  while (g_interrupts[1] < counted + 5 && std::chrono::steady_clock::now() - released < std::chrono::seconds(4)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::printf("host_rexglue_tests: beside a waiting interrupt the stream %s; it saw fence %02X; %d ring interrupts\n",
              went_on ? "went on" : "stopped", g_fence_seen.load(), g_interrupts[1].load());
  CHECK(went_on && g_fence_seen == 0x11 && g_interrupts[1] == counted + 5);

  // XDK D3D's fence as FenceWords writes it: the scratch value, a wait for it, INTERRUPT, 0x45E, a wait for the
  // callback's acknowledgement at 0. Alone, then two one after the other.
  {
    const uint32_t block = write_back + 64, counter = block, marker = write_back + 128;
    auto registers = [&](uint32_t index, uint32_t value) { put(index), put(value); };
    auto wait = [&](uint32_t reference) {
      put(0xC0043C01u);
      for (uint32_t v : {19u, (counter & 0x1FFFFFFFu) | 2u, reference, 0xFFFFFFFFu, 256u}) put(v);
    };
    auto fence = [&] {
      registers(0x578, 4);
      wait(4);
      put(0xC0005401u), put(4);
      registers(0x45E, 4);
      wait(0);
    };
    registers(0x1DD, block & 0x1FFFFFFFu);
    registers(0x1DC, 1);
    Store32(base, counter, 0);
    g_ack_at = counter;
    // A quad over a 320x180 surface, colour blended: the draws still in flight when the stream reaches the fence, their
    // passed samples counted by an occlusion query.
    namespace shaders = any360::gfx::test;
    namespace uc = rex::graphics::ucode;
    const uint32_t quad = memory->SystemHeapAlloc(0x1000, 0x1000, rex::memory::kSystemHeapPhysical);
    const float corners[4][4] = {{-1, -1, 0.5f, 1}, {1, -1, 0.5f, 1}, {-1, 1, 0.5f, 1}, {1, 1, 0.5f, 1}};
    for (uint32_t i = 0; i < 16; ++i) Store32(base, quad + 4 * i, std::bit_cast<uint32_t>(corners[i / 4][i % 4]));
    const uint32_t query_begin = quad + 0x100, query_end = quad + 0x140;
    auto type0 = [&](uint32_t index, std::initializer_list<uint32_t> values) {
      put((uint32_t(values.size()) - 1) << 16 | index);
      for (uint32_t v : values) put(v);
    };
    auto type3 = [&](uint32_t opcode, std::initializer_list<uint32_t> values) {
      put(3u << 30 | (uint32_t(values.size()) - 1) << 16 | opcode << 8);
      for (uint32_t v : values) put(v);
    };
    auto load = [&](uint32_t type, const std::vector<uint32_t>& words) {
      put(3u << 30 | uint32_t(words.size() + 1) << 16 | 0x2Bu << 8);  // IM_LOAD_IMMEDIATE
      put(type), put(uint32_t(words.size()));
      for (uint32_t v : words) put(v);
    };
    auto bits = [](float f) { return std::bit_cast<uint32_t>(f); };
    load(0, shaders::BuildFetchPositionShader());
    load(1, shaders::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
    type0(0x2000, {320, 0, 1024});
    type0(0x2208, {4});
    type0(0x2100, {0xFFFFFF, 0, 0, 0});
    type0(0x2206, {0x3F | 1u << 10});
    type0(0x210F, {bits(160), bits(160), bits(-90), bits(90), bits(1), bits(0)});
    type0(0x200E, {0, 180u << 16 | 320});
    type0(0x2080, {0, 0, 180u << 16 | 320});
    type0(0x2200, {0});
    type0(0x2201, {0x07060706});  // source alpha blending
    type0(0x2209, {0x00010001, 0x00010001, 0x00010001});
    type0(0x2104, {0xF});
    type0(0x2205, {0});
    type3(0x2D, {1u << 16 | 0, (quad & 0x1FFFFFFFu) | 3u, 2u | 16u << 2});  // SET_CONSTANT: vertex fetch 0
    type3(0x2D, {1024, bits(0.5f), bits(0.25f), bits(0.75f), bits(0.5f)});   // pixel c0
    auto draws = [&](int count) {
      type0(0x2325, {query_begin & 0x1FFFFFFFu});
      type3(0x5B, {0x15});  // EVENT_WRITE_ZPD
      for (int i = 0; i < count; ++i) type3(0x36, {4u << 16 | 2u << 6 | 6u});  // DRAW_INDX_2: a 4-vertex strip
      type0(0x2325, {query_end & 0x1FFFFFFFu});
      type3(0x5B, {0x15});
    };
    uint32_t run = 0;
    for (const auto [draw_count, fences, work_us] :
         {std::tuple{0, 1, 0}, std::tuple{0, 2, 0}, std::tuple{0, 1, 300}, std::tuple{0, 2, 300}, std::tuple{50, 1, 0},
          std::tuple{50, 2, 0}, std::tuple{50, 1, 300}, std::tuple{50, 2, 300}}) {
      g_ack_work_us = work_us;
      std::memset(base + query_begin, 0, 0x80);
      ++run;
      std::vector<double> times;
      const uint32_t before = g_acks;
      for (uint32_t i = 1; i <= 301; ++i) {
        if (draw_count) {
          for (uint32_t word = 8; word < 24; word += 4) Store32(base, query_end + word, 0xFFFFFEED);  // D3D's end markers
          draws(draw_count);
        }
        // The ring is 16K dwords: the write index wraps.
        for (int n = 0; n < fences; ++n) fence();
        memory_write(marker, run << 16 | i);
        while (at % 8) put(2u << 30);
        const auto kicked = std::chrono::steady_clock::now();
        rex::runtime::MMIOHandler::global_handler()->CheckStore(kCpRbWptr, at % 0x4000);
        while (Load32(base, marker) != (run << 16 | i) && std::chrono::steady_clock::now() - kicked < std::chrono::seconds(2)) {
          std::this_thread::yield();
        }
        times.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - kicked).count());
        if (times.back() > 1e6) {
          std::printf("host_rexglue_tests: draws %d, fences %d: iteration %u stuck, ring %u of 16384, marker %08X, %u acks\n",
                      draw_count, fences, i, at % 0x4000, Load32(base, marker), g_acks - before);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      std::sort(times.begin(), times.end());
      uint32_t samples;
      std::memcpy(&samples, base + query_end + 16, 4);  // ZPass_A, host order
      CHECK((draw_count != 0) == (samples != 0));
      std::printf("host_rexglue_tests: draws %d (samples passed %u), fences %d, callback work %d us: kick to the write after, median %.1f us, 99th of 100 "
                  "%.1f us, max %.1f us; acknowledged %u, wrong %u\n",
                  draw_count, samples, fences, work_us, times[times.size() / 2], times[times.size() * 99 / 100], times.back(), g_acks - before,
                  g_bad_acks.load());
      CHECK(g_acks - before == uint32_t(fences) * 301 && g_bad_acks == 0);
    }
    g_ack_at = 0;
  }
  {
    const size_t line = g_log.find("Any360: Vulkan device ");
    if (line != std::string::npos) std::printf("host_rexglue_tests: %s\n", g_log.substr(line + 8, g_log.find('\n', line) - line - 8).c_str());
  }
  StopGraphics();
  g_done = true;
}

}  // namespace

int main(int argc, char** argv) {
  // The table a title's executable gives its guest DLL modules' natives (module_natives.cpp) is this build's.
  CHECK(any360::host::rexglue::ModuleHostProblem(any360_module_host()).empty());
  for (int i = 1; i + 1 < argc; ++i) {
    if (!std::strcmp(argv[i], "--gpu")) g_gpu = argv[++i];
  }
  // The guest vertical blanks' rate: an explicit rate whatever vsync says, else 60 with vsync and 1000 without.
  CHECK(any360::host::rexglue::GuestVblankHz(0.0, true) == 60.0);
  CHECK(any360::host::rexglue::GuestVblankHz(0.0, false) == 1000.0);
  CHECK(any360::host::rexglue::GuestVblankHz(1000.0, true) == 1000.0);
  CHECK(any360::host::rexglue::GuestVblankHz(240.0, true) == 240.0);
  CHECK(any360::host::rexglue::GuestVblankHz(60.0, false) == 60.0);
  CHECK(any360::host::rexglue::GuestVblankHz(-1.0, true) == 60.0);
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360-host-rexglue-tests";
  std::filesystem::create_directories(root);
  rex::Runtime runtime(root);
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != 0) {
    std::printf("host_rexglue_tests: the reference runtime did not set up\n");
    return 2;
  }
  // The GPU MMIO range the runtime's graphics system registers (none in tool mode): a placeholder the binding takes.
  runtime.memory()->AddVirtualMappedRange(0x7FC80000, 0xFFFF0000, 0xFFFF, nullptr,
                                          reinterpret_cast<rex::runtime::MMIOReadCallback>(&PlaceholderRead),
                                          reinterpret_cast<rex::runtime::MMIOWriteCallback>(&PlaceholderWrite));
  auto* dispatcher = runtime.function_dispatcher();
  if (!dispatcher->InitializeFunctionTable(kEntry, 0x10000, kEntry, 0x20000, true) || !dispatcher->SetFunction(kEntry, &Entry) ||
      !dispatcher->SetFunction(kCallback, &Callback)) {
    std::printf("host_rexglue_tests: cannot register the guest functions\n");
    return 2;
  }
  auto thread = rex::system::make_object<rex::system::XThread>(runtime.kernel_state(), 256 * 1024, 0, kEntry, 0, 0, true, true);
  if (thread->Create() != 0) {
    std::printf("host_rexglue_tests: cannot create the guest thread\n");
    return 2;
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
  while (!g_done && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  if (!g_done) ++g_failures;
  std::printf("host_rexglue_tests: %d failing checks\n", g_failures);
  std::fflush(stdout);
  std::_Exit(g_failures ? 1 : 0);
}
