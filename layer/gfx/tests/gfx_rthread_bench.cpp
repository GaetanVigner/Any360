// Micro-benches of the hand-off to the renderer's thread (docs/perf/gpu-functions.md rows #3 and #8) and the floors
// their limit proof compares them with (docs/perf/archive/2026-12-10-gpu-fn-rthread/).
//
//   gfx_rthread_bench [producer_cpu worker_cpu [seconds]]   (default 2 4: two cores of lane A; -1 -1: where the system
//   puts them; seconds: only the hand-off at 4 blocks a draw, again and again for that long, for a sampling profiler)
//
// 1. The hand-off: kicks of 64 draws, each writing B register blocks (8 registers a block, Type 0) and DRAW_INDX_2,
//    run by the command processor on the calling thread; the draws go straight to an empty renderer, or through the
//    AsyncRenderer to the same empty renderer on its worker. The difference of the producer's time a draw is the
//    hand-off's cost on the command processor's thread (SendRegisters, Reserve, Publish); the worker's busy time a
//    draw (an empty target) is its cost on the renderer's thread (Run, Execute: the register copy into the shadow).
// 2. Floors for the same bytes: one cache line handed between the two threads and back (latency), the bytes of a
//    draw's registers streamed through an SPSC ring of the same size by the two threads (each message copied in and
//    out, as the hand-off does), and the same copies within one thread (no line crosses a core).
// 3. Row #3's lock: lock, scan an empty in-flight list and unlock a mutex another thread takes at 1 kHz (the
//    completion thread's rhythm), against the atomic load that replaces it.
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "any360/gfx/async_renderer.h"
#include "any360/gfx/command_processor.h"
#if defined(_WIN32)
#include <windows.h>
#endif

namespace {
using namespace any360;
using namespace any360::gfx;
using Clock = std::chrono::steady_clock;

std::vector<uint8_t> g_physical(0x200000);
constexpr uint32_t kRing = 0x10000, kRingLog2 = 14, kWriteBack = 0x8000;  // a 128 KB ring: a kick fits

void SetBig(uint32_t address, uint32_t value) {
  value = std::byteswap(value);
  std::memcpy(g_physical.data() + address, &value, 4);
}

struct Ring {
  CommandProcessor& cp;
  uint32_t write = 0;
  void Put(uint32_t dword) {
    SetBig(kRing + 4 * write, dword);
    write = (write + 1) % cp.ring_dwords();
  }
  void Run() {
    cp.WriteRegister(reg::CP_RB_WPTR, write);
    if (!cp.Execute()) std::printf("gfx_rthread_bench: the ring stopped\n"), std::exit(1);
  }
};

struct Empty : Renderer {
  uint64_t draws = 0, sum = 0;
  void Draw(const DrawCall& d) override {
    ++draws;
    sum += d.registers[0x4000];  // the registers read, as a renderer does
  }
};

bool Pin(HANDLE thread, int cpu) {
#if defined(_WIN32)
  if (cpu < 0) return true;
  DWORD_PTR process = 0, system = 0;
  if (!GetProcessAffinityMask(GetCurrentProcess(), &process, &system) || !(process & (DWORD_PTR(1) << cpu))) return false;
  return SetThreadAffinityMask(thread, DWORD_PTR(1) << cpu) != 0;
#else
  (void)thread, (void)cpu;
  return true;
#endif
}

double Median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

// One pass: kKicks kicks of 64 draws, each writing `blocks` blocks; the producer's ns a draw, the worker's busy ns a
// draw (0 without the AsyncRenderer).
struct Pass {
  double producer_ns, worker_ns, queue_bytes;
};
Pass HandOff(uint32_t blocks, bool async_on, int here, int there) {
  constexpr uint32_t kKicks = 400, kDraws = 64;
  CommandProcessor cp(g_physical.data());
  Ring ring{cp};
  std::memset(g_physical.data(), 0, g_physical.size());
  cp.InitializeRingBuffer({}, kRing, kRingLog2);
  cp.EnableReadPointerWriteBack({}, kWriteBack, 6);
  Empty target;
  std::unique_ptr<AsyncRenderer> async;
  if (async_on) {
    async = std::make_unique<AsyncRenderer>(cp, target, size_t(1) << 20);
    if (!Pin(HANDLE(async->worker_handle()), there)) std::printf("gfx_rthread_bench: processor %d not available\n", there);
    cp.SetRenderer(async.get());
  } else {
    cp.SetRenderer(&target);
  }
  const uint32_t auto_initiator = 4u << 16 | 2u << 6 | 1u << 11 | 8;
  auto kick = [&](uint32_t k) {
    for (uint32_t d = 0; d < kDraws; ++d) {
      // Constants: `blocks` blocks of 8 at a moving base, apart (each its own run, as draws write them sparsely).
      for (uint32_t b = 0; b < blocks; ++b) {
        const uint32_t block = 0x4000 + 8 * ((2 * b + (k * kDraws + d) * 2 * blocks) % 256);
        ring.Put(pm4::Type0(block, 8));
        for (uint32_t i = 0; i < 8; ++i) ring.Put(d + i + k);
      }
      ring.Put(pm4::Type0(0x2102, 1)), ring.Put(d), ring.Put(pm4::Type3(pm4::DRAW_INDX_2, 1)), ring.Put(auto_initiator);
    }
    ring.Run();
  };
  for (uint32_t k = 0; k < 50; ++k) kick(k);  // warm: the queue wraps, its pages touched
  if (async) async->Drain();
  const uint64_t busy0 = async ? async->busy_ns() : 0, bytes0 = async ? async->queued_bytes() : 0;
  const auto start = Clock::now();
  for (uint32_t k = 0; k < kKicks; ++k) kick(k);
  const double ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
  if (async) async->Drain();
  const double draws = double(kKicks) * kDraws;
  Pass p{ns / draws, async ? double(async->busy_ns() - busy0) / draws : 0,
         async ? double(async->queued_bytes() - bytes0) / draws : 0};
  (void)here;
  return p;
}

// A line handed to the other thread and back: half the round trip.
double LineLatency(int here, int there) {
  alignas(64) static std::atomic<uint64_t> line{0};
  constexpr uint64_t kTrips = 200000;
  line = 0;
  std::thread other([&] {
    Pin(GetCurrentThread(), there);
    for (uint64_t v = 1; v < 2 * kTrips; v += 2) {
      while (line.load(std::memory_order_acquire) != v) {
      }
      line.store(v + 1, std::memory_order_release);
    }
  });
  Pin(GetCurrentThread(), here);
  const auto start = Clock::now();
  for (uint64_t v = 0; v < 2 * kTrips; v += 2) {
    line.store(v + 1, std::memory_order_release);
    while (line.load(std::memory_order_acquire) != v + 2) {
    }
  }
  const double ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
  other.join();
  return ns / kTrips / 2;
}

// `bytes` a message through an SPSC ring of 1 MB: copied in by the producer, out into a shadow by the consumer, the
// position published every 2 KB (as the AsyncRenderer announces). Two threads: ns a message, the producer's view;
// one thread: the same copies with no line crossing a core.
double Stream(uint32_t bytes, bool two_threads, int here, int there) {
  constexpr size_t kQueue = size_t(1) << 20;
  constexpr uint64_t kMessages = 400000;
  std::vector<uint8_t> queue(kQueue), source(bytes, 7), shadow(bytes);
  alignas(64) static std::atomic<uint64_t> published{0};
  alignas(64) static std::atomic<uint64_t> consumed{0};
  published = 0, consumed = 0;
  const uint64_t step = (bytes + 63) & ~uint64_t(63);
  if (!two_threads) {
    Pin(GetCurrentThread(), here);
    const auto start = Clock::now();
    for (uint64_t m = 0, at = 0; m < kMessages; ++m, at += step) {
      std::memcpy(queue.data() + at % kQueue, source.data(), bytes);
      std::memcpy(shadow.data(), queue.data() + at % kQueue, bytes);
    }
    return std::chrono::duration<double, std::nano>(Clock::now() - start).count() / kMessages;
  }
  std::thread consumer([&] {
    Pin(GetCurrentThread(), there);
    uint64_t at = 0;
    for (uint64_t m = 0; m < kMessages; ++m, at += step) {
      while (published.load(std::memory_order_acquire) < at + step) {
      }
      std::memcpy(shadow.data(), queue.data() + at % kQueue, bytes);
      consumed.store(at + step, std::memory_order_release);
    }
  });
  Pin(GetCurrentThread(), here);
  const auto start = Clock::now();
  uint64_t at = 0, announced = 0, seen = 0;
  for (uint64_t m = 0; m < kMessages; ++m) {
    while (at + step - seen > kQueue) seen = consumed.load(std::memory_order_acquire);
    std::memcpy(queue.data() + at % kQueue, source.data(), bytes);
    at += step;
    if (at - announced >= 2048) published.store(announced = at, std::memory_order_release);
  }
  published.store(at, std::memory_order_release);
  consumer.join();
  return std::chrono::duration<double, std::nano>(Clock::now() - start).count() / kMessages;
}

// Row #3: the lock LandMemExports took at every draw that reads indices, against the count it now loads.
void LockAgainstLoad(int here, int there) {
  std::mutex mutex;
  std::deque<uint32_t> in_flight;
  alignas(64) std::atomic<uint32_t> running{0};
  std::atomic<bool> stop{false};
  std::thread completer([&] {
    Pin(GetCurrentThread(), there);
    while (!stop.load(std::memory_order_relaxed)) {
      {
        std::lock_guard lock(mutex);
        in_flight.push_back(1), in_flight.pop_front();
      }
      std::this_thread::sleep_for(std::chrono::microseconds(1000));
    }
  });
  Pin(GetCurrentThread(), here);
  constexpr uint32_t kCalls = 4000000;
  uint64_t found = 0;
  std::vector<double> locked, loaded;
  for (int pass = 0; pass < 5; ++pass) {
    auto start = Clock::now();
    for (uint32_t i = 0; i < kCalls; ++i) {
      std::lock_guard lock(mutex);
      for (uint32_t b : in_flight) found += b;
    }
    locked.push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count() / kCalls);
    start = Clock::now();
    for (uint32_t i = 0; i < kCalls; ++i) {
      found += running.load(std::memory_order_acquire);
      std::atomic_signal_fence(std::memory_order_seq_cst);  // one load a call, not hoisted
    }
    loaded.push_back(std::chrono::duration<double, std::nano>(Clock::now() - start).count() / kCalls);
  }
  stop = true;
  completer.join();
  std::printf("row #3 lock: mutex + empty scan %.2f ns a draw, atomic load %.3f ns (%.0fx) [%llu]\n", Median(locked),
              Median(loaded), Median(locked) / Median(loaded), (unsigned long long)found);
}

}  // namespace

int main(int argc, char** argv) {
  const int here = argc > 2 ? std::atoi(argv[1]) : 2, there = argc > 2 ? std::atoi(argv[2]) : 4;
  if (!Pin(GetCurrentThread(), here)) {
    std::printf("gfx_rthread_bench: processor %d not available\n", here);
    return 1;
  }
  std::printf("gfx_rthread_bench: producer on processor %d, worker on %d\n", here, there);
  if (argc > 3) {
    const auto until = Clock::now() + std::chrono::duration<double>(std::atof(argv[3]));
    uint32_t passes = 0;
    while (Clock::now() < until) HandOff(4, true, here, there), ++passes;
    std::printf("%u passes\n", passes);
    return 0;
  }
  std::printf("row #8 hand-off (median of 5 passes, ns a draw):\n");
  std::printf("  blocks  queue B/draw  producer direct  producer async  hand-off (producer)  worker busy (empty target)\n");
  for (uint32_t blocks : {1u, 2u, 4u, 8u, 16u}) {
    std::vector<double> direct, async, worker, bytes;
    for (int pass = 0; pass < 5; ++pass) {
      const Pass d = HandOff(blocks, false, here, there), a = HandOff(blocks, true, here, there);
      direct.push_back(d.producer_ns), async.push_back(a.producer_ns), worker.push_back(a.worker_ns);
      bytes.push_back(a.queue_bytes);
    }
    std::printf("  %6u  %12.0f  %15.1f  %14.1f  %19.1f  %26.1f\n", blocks, Median(bytes), Median(direct), Median(async),
                Median(async) - Median(direct), Median(worker));
  }
  const double latency = LineLatency(here, there);
  std::printf("floor: one cache line to the other core %.1f ns (half a round trip)\n", latency);
  std::printf("floor: a message through a 1 MB SPSC ring, copied in and out (ns a message):\n");
  std::printf("  bytes  two threads  one thread  lines\n");
  for (uint32_t bytes : {64u, 128u, 256u, 512u, 1024u}) {
    std::vector<double> two, one;
    for (int pass = 0; pass < 5; ++pass) two.push_back(Stream(bytes, true, here, there)), one.push_back(Stream(bytes, false, here, there));
    std::printf("  %5u  %11.1f  %10.1f  %5u\n", bytes, Median(two), Median(one), (bytes + 63) / 64);
  }
  LockAgainstLoad(here, there);
  return 0;
}
