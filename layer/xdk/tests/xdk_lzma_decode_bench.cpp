// The LZMA decoder's loop: the title's own function against the native (any360/xdk/lzma.h), nanoseconds a decoded byte,
// the fastest of the runs, the two alternating on the same streams. "Range chain": the shortest chain of dependent
// operations of a bit (a shift, a multiply, a select) as often as the stream has bits, what no decoder of the format
// can go below on one thread.
// Run: xdk_lzma_decode_bench <title> [runs] [file ...]   (the streams: a part of each file, else of this program)
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) std::abort()
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "any360/sys/alloc_meter.h"
#include "xdk_lzma_decode_models.h"
#include "xdk_lzma_streams.h"

namespace {

namespace lz = any360::xdk::lzma;
using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;

constexpr uint32_t kDecoder = 0x40001000, kProbs = 0x40010000, kDic = 0x41000000, kMost = 0x400000, kInput = 0x42000000,
                   kStackLow = 0x43000000, kTop = kStackLow + 0x8000, kStatesTable = 0x83E1BB4C;
Memory g_memory;
volatile uint32_t g_sink = 0;

void Put(uint32_t at, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(g_memory.Host(at), &v, 4);
}
void SetUp(const std::vector<uint8_t>& in, uint32_t size) {
  const uint32_t code = uint32_t(in[1]) << 24 | uint32_t(in[2]) << 16 | uint32_t(in[3]) << 8 | in[4];
  const uint32_t words[][2] = {{lz::kLc, 3}, {lz::kLp, 0}, {lz::kPb, 2}, {lz::kProbs, kProbs}, {lz::kDic, kDic},
                               {lz::kBuf, kInput + 5}, {lz::kRange, 0xFFFFFFFF}, {lz::kCode, code}, {lz::kDicPos, 0},
                               {lz::kDicSize, size}, {lz::kProcessed, 0}, {lz::kCheckDicSize, 0}, {lz::kState, 0},
                               {lz::kReps, 1}, {lz::kReps + 4, 1}, {lz::kReps + 8, 1}, {lz::kReps + 12, 1},
                               {lz::kBufEnd, kInput + uint32_t(in.size())}};
  for (const auto& w : words) Put(kDecoder + w[0], w[1]);
  for (uint32_t i = 0; i < lz::Probs(3, 0); ++i) g_memory.Host(kProbs)[2 * i] = 4, g_memory.Host(kProbs)[2 * i + 1] = 0;
}
template <class F>
double Nanoseconds(F&& f) {
  const auto start = std::chrono::steady_clock::now();
  f();
  return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
}
__attribute__((noinline)) uint32_t Chain(uint64_t bits) {
  uint32_t range = 0xFFFFFFFF, p = 1024 + (g_sink & 1);
  for (uint64_t i = 0; i < bits; ++i) {
    range = (range >> 11) * p | 0x80000000u;
    __asm__("" : "+r"(range), "+r"(p));
  }
  return range;
}

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "farcry3";
  const int runs = argc > 2 ? std::max(1, std::atoi(argv[2])) : 9;
  const TitleModel* model = kTitleModels;
  while (model->title && std::strcmp(title, model->title)) ++model;
  if (!model->title) {
    std::printf("xdk_lzma_decode_bench: no function of %s here\n", title);
    return 77;
  }
  g_memory.base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100000000ull, MEM_RESERVE, PAGE_NOACCESS));
  const uint32_t ranges[][2] = {{0x40000000, 0x2000}, {kProbs, 0x10000}, {kDic, kMost}, {kInput, 2 * kMost},
                                {kStackLow, 0x10000}, {kStatesTable & ~0xFFFu, 0x1000}};
  for (const auto& r : ranges)
    if (!g_memory.base || !VirtualAlloc(g_memory.Host(r[0]), r[1], MEM_COMMIT, PAGE_READWRITE)) return 1;
  std::memcpy(g_memory.Host(kStatesTable), lz::kLiteralNext, lz::kStates);
  std::vector<std::string> files(argv + std::min(argc, 3), argv + argc);
  if (files.empty()) files.push_back(argv[0]);
  std::printf("xdk_lzma_decode_bench: %s %08X, %d runs\n  %9s %9s %6s | %9s %9s %6s | %9s %7s | %s\n", model->title,
              model->address, runs, "bytes", "packed", "bits/B", "title ns/B", "native", "x", "chain", "bound x", "allocated");
  int bad = 0;
  for (const std::string& name : files) {
    std::ifstream file(name, std::ios::binary);
    std::vector<uint8_t> all((std::istreambuf_iterator<char>(file)), {});
    for (const uint32_t size : {4096u, 65536u, 1u << 20, kMost}) {
      if (all.size() < size) continue;
      const size_t from = (all.size() - size) / 2;
      const std::vector<uint8_t> bytes(all.begin() + from, all.begin() + from + size);
      xdk_lzma::Encoder e(3, 0, 2);
      xdk_lzma::Encode(e, bytes);
      std::memcpy(g_memory.Host(kInput), e.out.data(), e.out.size());
      double best[3] = {1e30, 1e30, 1e30};
      uint64_t allocated = 0;
      const int repeats = int(std::max(1u, (1u << 18) / size));
      for (int r = 0; r < runs * repeats; ++r) {
        for (const int side : {0, 1}) {
          SetUp(e.out, size);
          g_memory.Host(kDic)[size - 1] ^= 0xFF;
          Ctx ctx;
          ctx.r1.u64 = kTop, ctx.r3.u64 = kDecoder, ctx.r4.u64 = size;
          uint64_t r3 = 0;
          const auto before = any360::sys::ThreadAllocations();
          const double ns = Nanoseconds([&] {
            if (side) any360::xdk::LzmaDecodeReal(g_memory, {kDecoder, size}, r3);
            else model->run(ctx, g_memory);
          });
          if (side) allocated += (any360::sys::ThreadAllocations() - before).bytes;
          best[side] = std::min(best[side], ns);
          if (std::memcmp(g_memory.Host(kDic), bytes.data(), size)) ++bad;
        }
        best[2] = std::min(best[2], Nanoseconds([&] { g_sink = Chain(e.bits); }));
      }
      std::printf("  %9u %9zu %6.2f | %9.3f %9.3f %6.2f | %9.3f %7.2f | %llu B  %s\n", size, e.out.size(),
                  double(e.bits) / size, best[0] / size, best[1] / size, best[0] / best[1], best[2] / size,
                  best[0] / best[2], (unsigned long long)allocated, name.substr(name.find_last_of("/\\") + 1).c_str());
    }
  }
  if (bad) std::printf("  %d decoded wrong\n", bad);
  return bad ? 1 : 0;
}
