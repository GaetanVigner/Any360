// The hooks that tell a slow frame's cause (sys/wait_lanes.h), through the real threads: a title's thread that kicks a
// ring, the command processor's worker, the renderer's thread (AsyncRenderer). In each period one frame is held up on
// purpose, by the real wait of one cause, and the period's slowest frame must be named after it.
//
//   gfx_slow_frames_hook_tests [--no-gpu] [--gpu NAME] [CAPTURE...]
//
// First over a renderer that draws nothing; then, unless --no-gpu, each capture (capture.h) over the Vulkan renderer:
// a frame is a pass over its kicks.
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "any360/gfx/async_renderer.h"
#include "any360/gfx/capture.h"
#include "any360/gfx/command_processor.h"
#include "any360/gfx/slow_frames.h"
#include "any360/gfx/vulkan/device.h"
#include "any360/gfx/vulkan/renderer.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/timer_resolution.h"
#include "any360/sys/wait_lanes.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

using namespace any360;
using namespace any360::gfx;

namespace {

int g_checks = 0, g_failures = 0;
#define CHECK(condition)                                                                                  \
  do {                                                                                                    \
    ++g_checks;                                                                                           \
    if (!(condition) && ++g_failures <= 40) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)

constexpr uint64_t kPhysicalBytes = 512ull << 20;
// The guest's last megabyte, which no capture here uses: our ring, the kicks' packets, a fence, an event, a thread.
constexpr uint32_t kOurs = 0x1FF00000, kRing = kOurs, kRingLog2 = 10, kPackets = kOurs + 0x10000, kPacketBytes = 0xE0000,
                   kFence = kOurs + 0x4000, kEvent = kOurs + 0x4100, kPcr = kOurs + 0x5000;
// Well past what a loaded machine holds up a thread for: the frame held on purpose stays the slowest.
constexpr auto kHeld = std::chrono::milliseconds(300);
constexpr uint32_t kFrames = 60, kHeldFrame = 30;

uint8_t* AllocatePhysical() {
#ifdef _WIN32
  return static_cast<uint8_t*>(VirtualAlloc(nullptr, kPhysicalBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
#else
  void* p = mmap(nullptr, kPhysicalBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
#endif
}

// What a swap closes, on the renderer's thread, as the host's report does.
struct Frames {
  SlowFrames slow;
  FrameRecorder recorder;
  std::atomic<uint32_t> closed{0};
  std::function<void()> at_swap;  // run once, inside the frame that ends

  void End(CardFrames& card) {
    if (at_swap) at_swap(), at_swap = nullptr;
    recorder.Close(sys::WaitClock(), card, {}, {}, slow);
    closed.fetch_add(1, std::memory_order_release);
    closed.notify_all();
  }
};

struct NullRenderer : Renderer {
  Frames& frames;
  CardFrames card;
  explicit NullRenderer(Frames& f) : frames(f) {}
  void Swap(uint32_t, uint32_t, uint32_t, const uint32_t*) override {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    frames.End(card);
  }
};

struct ReplayRenderer : vk::VulkanRenderer {
  Frames* frames = nullptr;  // none while the capture is first played
  uint32_t swaps = 0;        // since the pass began
  uint32_t swaps_a_pass = 0;
  bool release_when_blocked = false;  // the completion delay ends with the first frame it held up
  std::chrono::steady_clock::time_point last{};
  using VulkanRenderer::VulkanRenderer;
  void Swap(uint32_t f, uint32_t w, uint32_t h, const uint32_t* registers) override {
    VulkanRenderer::Swap(f, w, h, registers);
    if (++swaps < swaps_a_pass || !frames) return;
    swaps = 0;
    const auto now = std::chrono::steady_clock::now();
    if (release_when_blocked && now - last > kHeld / 2) {
      SetCompletionDelay(std::chrono::milliseconds(0));
      release_when_blocked = false;
    }
    last = now;
    frames->End(card_frames());
  }
};

// The title's thread: it kicks a frame, waits until it is drawn, kicks the next.
class Title {
 public:
  Title(CommandProcessor& cp, uint8_t* physical, Frames& frames) : cp_(cp), physical_(physical), frames_(frames) {}

  void Put(std::initializer_list<uint32_t> dwords) {
    for (const uint32_t d : dwords) {
      Big(kRing + 4 * write_, d);
      write_ = (write_ + 1) % cp_.ring_dwords();
    }
  }
  void Big(uint32_t address, uint32_t value) {
    value = std::byteswap(value);
    std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(physical_ + address)).store(value, std::memory_order_release);
  }
  void Kick() { cp_.WriteRegister(reg::CP_RB_WPTR, write_); }

  // A period: `held` runs on this thread before the held frame's kick, `frame` puts each frame's packets.
  void Period(const std::function<void()>& frame, const std::function<void()>& held) {
    for (uint32_t i = 0; i < kFrames; ++i) {
      const uint32_t before = frames_.closed.load(std::memory_order_acquire);
      if (i == kHeldFrame && held) held();
      frame();
      Kick();
      while (frames_.closed.load(std::memory_order_acquire) == before) frames_.closed.wait(before);
    }
  }

 private:
  CommandProcessor& cp_;
  uint8_t* physical_;
  Frames& frames_;
  uint32_t write_ = 0;
};

// The period's slowest frame, named; the period ends.
void Expect(const char* where, FramePart part, Frames& frames, uint32_t pictures = 0) {
  char text[1536];
  const FrameCost& c = frames.slow.Slowest(0);
  const SlowFrames::Verdict v = frames.slow.Explain(c);
  int64_t sum = 0;
  for (const int64_t ns : c.part) sum += ns;
  CHECK(sum == c.ns);
  CHECK(frames.slow.pictures() == pictures);
  if (!pictures) {
    CHECK(c.ns >= std::chrono::nanoseconds(kHeld).count() / 2);
    CHECK(v.part == part);
  }
  frames.slow.FormatPeriod(text, sizeof text);
  std::printf("%s, held up by \"%s\": %s\n", where, Name(part), text);
  frames.slow.FormatFrame(0, text, sizeof text);
  std::printf("  %s\n", text);
  frames.slow.Reset();
}

// Every cause this thread or the ring can bring, over whatever draws a frame. The threads are at rest between periods.
void TestTitleCauses(const char* where, Title& title, Frames& frames, uint8_t* physical, const std::function<void()>& frame) {
  const sys::Guest g{physical};
  title.Period(frame, {});  // the first frames: pipelines, textures
  frames.slow.Reset();
  title.Period(frame, [&] { sys::Threads().Delay(g, kPcr, -std::chrono::nanoseconds(kHeld).count() / 100); });
  Expect(where, FramePart::kDelay, frames);
  title.Period(frame, [&] {
    const int64_t timeout = -std::chrono::nanoseconds(kHeld).count() / 100;
    std::memset(physical + kEvent, 0, 0x20);
    physical[kEvent] = 1;  // a synchronization event nobody sets
    sys::Objects().WaitForObject(g, kEvent, 0, &timeout, false);
  });
  Expect(where, FramePart::kObject, frames);
  title.Period(frame, [&] {
    const auto until = std::chrono::steady_clock::now() + kHeld;
    while (std::chrono::steady_clock::now() < until) {
    }
  });
  Expect(where, FramePart::kTitle, frames);
  title.Period(frame, [&] {
    title.Big(kFence, 0);
    title.Put({pm4::Type3(pm4::WAIT_REG_MEM, 5), 0x13, kFence | 2, 1, 0xFFFFFFFF, 0x100});
    title.Kick();
    std::this_thread::sleep_for(kHeld);
    title.Big(kFence, 1);
  });
  Expect(where, FramePart::kRegister, frames);
}

void TestNull(uint8_t* physical) {
  Frames frames;
  NullRenderer target(frames);
  CommandProcessor cp(physical);
  cp.SetInterruptHandler([](uint32_t, uint32_t) {});
  {
    AsyncRenderer async(cp, target);
    cp.SetRenderer(&async);
    cp.InitializeRingBuffer({physical}, kRing, kRingLog2);
    cp.Start();
    Title title(cp, physical, frames);
    const auto frame = [&] { title.Put({pm4::Type3(pm4::XE_SWAP, 4), 0x53574150, 0x100000, 640, 480}); };
    TestTitleCauses("no drawing", title, frames, physical, frame);
    // Its own thread: a wait there, then work.
    const std::pair<sys::WaitCause, FramePart> own[] = {{sys::WaitCause::kPresent, FramePart::kPresent},
                                                        {sys::WaitCause::kRunning, FramePart::kRenderer}};
    for (const auto& [cause, part] : own) {
      title.Period(frame, [&, cause = cause] {
        frames.at_swap = [cause] {
          std::optional<sys::WaitScope> waits;
          if (cause != sys::WaitCause::kRunning) waits.emplace(cause);
          std::this_thread::sleep_for(kHeld);
        };
      });
      Expect("no drawing", part, frames);
    }
    cp.Stop();
    async.Drain();
    cp.SetRenderer(nullptr);
  }
}

struct Pass {
  struct Kick {
    std::vector<uint8_t> pages;     // as the chunk: a count, then {index, 4096 bytes}
    std::vector<uint32_t> packets;  // the ring it runs, in guest order, taken once the pages are there
    uint32_t base = 0, size = 0, read = 0, write = 0;
  };
  std::vector<Kick> kicks;
};

bool LoadPass(const std::string& path, Pass& pass) {
  capture::Reader reader;
  if (!reader.Open(path)) return false;
  uint32_t type;
  std::vector<uint8_t> payload, pages;
  while (reader.Next(type, payload)) {
    if (type == capture::kPages) {
      pages = payload;
    } else if (type == capture::kKick && payload.size() >= 16) {
      Pass::Kick k;
      uint32_t v[4];
      std::memcpy(v, payload.data(), 16);
      k.pages = std::move(pages), pages.clear();
      k.base = v[0] & 0x1FFFFFFF, k.size = v[1], k.read = v[2], k.write = v[3];
      pass.kicks.push_back(std::move(k));
    }
  }
  return reader.error().empty() && !pass.kicks.empty();
}

void TestCapture(vk::Device& device, uint8_t* physical, const std::string& path) {
  std::memset(physical, 0, kPhysicalBytes);
  Pass pass;
  CHECK(LoadPass(path, pass));
  Frames frames;
  ReplayRenderer renderer(device, physical, uint32_t(kPhysicalBytes));
  CHECK(renderer.Initialize());
  renderer.SetRecordThreads(2);
  CommandProcessor cp(physical);
  cp.SetInterruptHandler([](uint32_t, uint32_t) {});
  cp.SetMemoryWrittenHook([&renderer](uint32_t begin, uint32_t end) { renderer.GuestMemoryWritten(begin, end); });
  {
    AsyncRenderer async(cp, renderer);
    cp.SetRenderer(&async);
    capture::ReplayStats stats;
    std::string error;
    const auto drain = [&] { async.Drain(), renderer.Flush(), renderer.WaitIdle(); };
    CHECK(capture::Replay(path, cp, physical, kPhysicalBytes, {}, stats, error, drain));
    drain();
    CHECK(stats.failed_kicks == 0 && renderer.swaps > 0);
    renderer.swaps_a_pass = renderer.swaps, renderer.swaps = 0;
    renderer.frames = &frames;
    cp.InitializeRingBuffer({physical}, kRing, kRingLog2);
    cp.Start();
    Title title(cp, physical, frames);
    // The pages first, then every kick's packets as one indirect buffer each: a pass is one kick of ours.
    const auto frame = [&] {
      uint32_t at = kPackets;
      for (const Pass::Kick& k : pass.kicks) {
        uint32_t count = 0;
        if (k.pages.size() >= 4) std::memcpy(&count, k.pages.data(), 4);
        for (uint32_t i = 0; i < count; ++i) {
          const uint8_t* entry = k.pages.data() + 4 + size_t(i) * (4 + capture::kPageBytes);
          uint32_t page;
          std::memcpy(&page, entry, 4);
          const uint32_t address = page * capture::kPageBytes;
          if (address >= kOurs || !std::memcmp(physical + address, entry + 4, capture::kPageBytes)) continue;
          std::memcpy(physical + address, entry + 4, capture::kPageBytes);
          renderer.GuestMemoryWritten(address, address + capture::kPageBytes);
        }
        const uint32_t dwords = (k.write + k.size - k.read) % k.size;
        if (!dwords || at + 4 * dwords > kPackets + kPacketBytes) continue;
        for (uint32_t i = 0; i < dwords; ++i) {
          std::memcpy(physical + at + 4 * i, physical + k.base + 4 * ((k.read + i) % k.size), 4);
        }
        title.Put({pm4::Type3(pm4::INDIRECT_BUFFER, 2), at, dwords});
        at += 4 * dwords;
      }
    };
    const std::string where = std::filesystem::path(path).filename().string();
    TestTitleCauses(where.c_str(), title, frames, physical, frame);
    // The card far behind: the renderer waits for what it draws.
    title.Period(frame, [&] {
      renderer.SetCompletionDelay(kHeld);
      frames.at_swap = [&] {
        renderer.WaitIdle();
        renderer.SetCompletionDelay(std::chrono::milliseconds(0));
      };
    });
    CHECK(frames.slow.Slowest(0).card_known);
    Expect(where.c_str(), FramePart::kReadBack, frames);
    // The same until every batch is in flight: a flush then waits for a free one.
    title.Period(frame, [&] {
      renderer.release_when_blocked = true;
      renderer.SetCompletionDelay(2 * kHeld);
    });
    CHECK(!renderer.release_when_blocked);
    Expect(where.c_str(), FramePart::kFreeBatch, frames);
    // A screenshot: its frame and the next left out.
    title.Period(frame, [&] {
      frames.at_swap = [&] {
        const sys::WaitScope waits(sys::WaitCause::kScreenshot);
        frames.recorder.Picture();
        std::vector<uint32_t> pixels;
        CHECK(renderer.ReadFrame(pixels) && !pixels.empty());
        std::this_thread::sleep_for(kHeld);
      };
    });
    CHECK(frames.slow.frames() == kFrames - 2);
    Expect(where.c_str(), FramePart::kScreenshot, frames, 2);
    cp.Stop();
    drain();
    cp.SetRenderer(nullptr);
  }
}

}  // namespace

int main(int argc, char** argv) {
  bool gpu = true;
  std::vector<std::string> captures;
  vk::DeviceOptions options;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--no-gpu")) gpu = false;
    else if (!std::strcmp(argv[i], "--gpu") && i + 1 < argc) options.prefer = argv[++i];
    else captures.push_back(argv[i]);
  }
  sys::KeepTimerResolution();
  uint8_t* physical = AllocatePhysical();
  if (!physical) return std::printf("gfx_slow_frames_hook_tests: no guest memory\n"), 1;
  sys::Objects().SetGuest({physical});
  sys::g_wait_lanes.SetOn(true);
  TestNull(physical);
  if (gpu) {
    vk::Device device;
    if (!device.Create(options)) {
      std::printf("gfx_slow_frames_hook_tests: replays skipped (%s)\n", device.error().c_str());
    } else {
      for (const std::string& path : captures) {
        std::error_code error;
        if (std::filesystem::exists(path, error)) TestCapture(device, physical, path);
        else std::printf("gfx_slow_frames_hook_tests: %s not found, skipped\n", path.c_str());
      }
    }
  }
  sys::g_wait_lanes.SetOn(false);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures != 0;
}
