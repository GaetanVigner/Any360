// Timings of the D3D replacements (any360/xdk/d3d.h) against their models: nanoseconds a call by mask. Not a test.
// The figures that decide a binding are the title's own (--any360_xdk_bench): docs/NATIVE_FUNCTIONS.md.
// Run: xdk_d3d_bench [repeats]
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

#include "xdk_bench.h"

#include "any360/xdk/d3d.h"
#include "any360/xdk/d3d_buffer.h"
#include "any360/xdk/d3d_reference.h"

namespace {

namespace xdk = any360::xdk;

template <class F>
double NsPerCall(F&& f, int calls) {
  const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < calls; ++i) f();
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / calls;
  const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - before;
  xdk_bench::Allocated& a = xdk_bench::g_allocated;
  a.calls += uint64_t(calls), a.bytes += spent.bytes, a.count += spent.count;
  a.max_bytes_a_call = std::max(a.max_bytes_a_call, double(spent.bytes) / double(calls));
  return ns;
}

// The recording buffer's append as first written (the fixed point later versions are measured against).
bool FirstBufferAppend(const xdk::Memory& m, uint32_t buffer, uint32_t source, uint32_t bytes, uint32_t& r3) {
  if (!xdk::IsPlainMemory(buffer, 20)) return false;
  uint8_t* b = m.Host(buffer);
  const auto at = [&](uint32_t offset) { return std::byteswap(xdk::detail::Load32(b + offset)); };
  const uint32_t used = at(4), capacity = at(8), after = used + bytes;
  r3 = buffer;
  if (after <= capacity) {
    if (source) {
      const uint32_t destination = at(0) + used;
      if (!xdk::IsPlainMemory(destination, bytes) || !xdk::IsPlainMemory(source, bytes) ||
          !xdk::detail::Disjoint(destination, bytes, source, bytes) ||
          !xdk::detail::Disjoint(destination, bytes, buffer, 20) || !xdk::detail::Disjoint(source, bytes, buffer, 20)) {
        return false;
      }
      std::memcpy(m.Host(destination), m.Host(source), bytes);
      r3 = destination;
    }
  } else if (capacity) {
    xdk::detail::Store32(b + 16, std::byteswap(0x80004005u));
  }
  xdk::detail::Store32(b + 4, std::byteswap(after));
  if (after > at(12)) xdk::detail::Store32(b + 12, std::byteswap(after));
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  const int repeats = argc > 1 ? std::atoi(argv[1]) : 3;
  std::vector<uint8_t> arena(4u << 20, 0x11);
  xdk::Memory memory;
  memory.base = arena.data();
  constexpr uint32_t kDevice = 0x300000, kOffset = 48, kBuffer = 0x100000, kSource = 0x200000;
  const auto reset = [&] {
    const uint32_t cursor = std::byteswap(kBuffer), end = std::byteswap(kBuffer + 0x80000);
    std::memcpy(&arena[kDevice + kOffset], &cursor, 4);
    std::memcpy(&arena[kDevice + kOffset + 4], &end, 4);
  };
  for (int r = 0; r < repeats; ++r) {
    for (uint64_t mask : {0x8000000000000000ull, 0xF000000000000000ull, 0xFFFF000000000000ull, 0x7FFFFFFFFFFFFFFFull,
                          0xFFFFFFFFFFFFFFFEull, ~0ull, 0x5555555555555555ull}) {
      uint64_t index = 0, cursor = 0;
      const double native = NsPerCall([&] {
        reset();
        index = 0;
        xdk::D3dDirtyConstants(memory, kDevice, kOffset, mask, index, kSource, cursor);
      }, 200000);
      const double model = NsPerCall([&] {
        reset();
        uint64_t r4 = mask, r5 = 0;
        xdk::reference::D3dDirtyConstants(memory, kOffset, kDevice, r4, r5, kSource);
      }, 20000);
      std::printf("dirty constants mask %016llX (%2d constants): replacement %7.1f ns, model %8.1f ns\n",
                  static_cast<unsigned long long>(mask), std::popcount(mask), native, model);
      const double words = NsPerCall([&] {
        reset();
        index = 0;
        xdk::D3dDirtyWords(memory, kDevice, kOffset, mask, index, kSource, cursor);
      }, 200000);
      const double words_model = NsPerCall([&] {
        reset();
        uint64_t r4 = mask, r5 = 0;
        xdk::reference::D3dDirtyWords(memory, kOffset, kDevice, r4, r5, kSource);
      }, 20000);
      std::printf("dirty words     mask %016llX (%2d words):     replacement %7.1f ns, model %8.1f ns\n",
                  static_cast<unsigned long long>(mask), std::popcount(mask), words, words_model);
    }
  }
  for (int r = 0; r < repeats; ++r) {
    constexpr uint32_t kRecording = 0x380000, kData = 0x100000;
    const auto start = [&] {
      for (auto [at, v] : {std::pair{0u, kData}, {4u, 0u}, {8u, 0x80000u}, {12u, 0u}}) {
        const uint32_t be = std::byteswap(v);
        std::memcpy(&arena[kRecording + at], &be, 4);
      }
    };
    for (uint32_t bytes : {0u, 4u, 20u, 64u, 256u, 1024u, 4096u}) {
      const uint32_t source = bytes ? kSource : 0;
      uint32_t r3 = 0;
      const double native = NsPerCall([&] { start(); xdk::D3dBufferAppend(memory, kRecording, source, bytes, r3); }, 200000);
      const double first = NsPerCall([&] { start(); FirstBufferAppend(memory, kRecording, source, bytes, r3); }, 200000);
      const double model = NsPerCall([&] { start(); xdk::reference::D3dBufferAppend(memory, kRecording, source, bytes); }, 20000);
      std::printf("buffer append %4u bytes%s: replacement %7.1f ns, first %7.1f ns, model %8.1f ns\n", bytes,
                  source ? "" : " (no source)", native, first, model);
    }
  }
  for (int r = 0; r < repeats; ++r) {
    // The command buffer's small writers (d3d_buffer.h) on The Simpsons Game's offsets, with room.
    xdk::D3dLayout l;
    l.float_constant_base[0] = 120, l.float_constant_base[1] = 376, l.begin_end = 13428, l.tiling_flags = 10940;
    l.viz_ids = 12048, l.viz_depth = 12113, l.viz_used = 12040, l.viz_control = 10672;
    const auto room = [&] {
      for (auto [at, v] : {std::pair{l.command_cursor, kBuffer}, {l.command_end, kBuffer + 0x80000},
                           {l.command_limit, kBuffer + 0x80000}, {l.begin_end, kBuffer + 64}}) {
        const uint32_t be = std::byteswap(v);
        std::memcpy(&arena[kDevice + at], &be, 4);
      }
      arena[kDevice + l.viz_depth] = 1;
    };
    namespace bref = xdk::reference::buffer;
    uint32_t cursor = 0;
    uint64_t out = 0;
    bool tail = false;
    const auto row = [](const char* name, double native, double model) {
      std::printf("%-26s replacement %7.1f ns, model %8.1f ns\n", name, native, model);
    };
    row("RingAlloc 64 dwords", NsPerCall([&] { room(); xdk::D3dReserve(memory, l, kDevice, 64, cursor); }, 200000),
        NsPerCall([&] { room(); bref::RingAlloc(memory, l, kDevice, 64, out); }, 200000));
    const xdk::D3dEndVerticesPlan end_plan = xdk::EndVerticesPlan(l);  // made once, as the host binding does
    row("EndVertices", NsPerCall([&] { room(); tail = xdk::D3dEndVertices(memory, end_plan, kDevice) == 2; }, 200000),
        NsPerCall([&] { room(); bref::EndVertices(memory, l, kDevice); }, 200000));
    row("BeginVizQuery", NsPerCall([&] { room(); xdk::D3dBeginVizQuery(memory, l, kDevice, 5, 1); }, 200000),
        NsPerCall([&] { room(); bref::BeginVizQuery(memory, l, kDevice, 5, 1); }, 200000));
    row("EndVizQuery", NsPerCall([&] { room(); xdk::D3dEndVizQuery(memory, l, kDevice, 0); }, 200000),
        NsPerCall([&] { room(); bref::EndVizQuery(memory, l, kDevice, 0); }, 200000));
    row("GpuBeginShaderConstantF4", NsPerCall([&] {
          room();
          xdk::D3dGpuBeginShaderConstantF4(memory, l, kDevice, 1, 16, kSource, kSource + 4, 8);
        }, 200000),
        NsPerCall([&] { room(); bref::GpuBeginShaderConstantF4(memory, l, kDevice, 1, 16, kSource, kSource + 4, 8, out); },
                  200000));
  }
  xdk_bench::PrintAllocated("xdk_d3d_bench");
  return 0;
}
