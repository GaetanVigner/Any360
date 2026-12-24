// memcpy's build of the XDK's CRT with the 4-byte head and the 12-byte tail (Call of Duty: Black Ops, Fable II, GTA IV
// and others: XDK_MEMCPY_BUILDS) against the native (xdk::CrtMemcpy), through the PowerPC ABI on the title's own
// recompiled function, modelled by tools/ppc_model.py at build time. Each call runs on both sides from the same memory;
// compared: r3, the doubleword below r1 (memcpy leaves its destination register there), every byte of the
// destination, 256 bytes on each side of it, the source and 64 bytes around r1.
// Calls: the copies Black Ops' and SvR 2009's in-game verify logged as different (14,864 and 262,160 bytes, at their
// addresses' offsets mod 16 MB), every size 0 to 512 at every pair of source and
// destination alignments mod 16 and at every destination alignment mod 128 against seven source alignments, large
// sizes at every destination alignment mod 128 against nine source alignments, forward overlaps (destination below
// the source), and r3 with its upper word set.
// Run: xdk_memcpy_builds_tests_<title>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "any360/xdk/crt.h"
#include "any360/xdk/crt_reference.h"
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include XDK_MEMCPY_HEADER

namespace {

using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
namespace xdk = any360::xdk;

constexpr uint32_t kArena = 64u << 20, kStack = kArena - 4096, kAround = 256;
Memory g_memory;
uint8_t* H(uint32_t address) { return g_memory.Host(address); }

bool MapArena() {
#if defined(_WIN32)
  auto* base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_NOACCESS));
  if (!base || !VirtualAlloc(base, kArena, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
  auto* base = static_cast<uint8_t*>(mmap(nullptr, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  if (base == MAP_FAILED || mprotect(base, kArena, PROT_READ | PROT_WRITE)) return false;
#endif
  g_memory.base = base;
  return true;
}

std::mt19937 g_random(17);
uint64_t g_calls = 0, g_declined = 0, g_failures = 0;

void Fill(uint32_t at, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) H(at)[i] = uint8_t(g_random());
}

// The bytes a call is compared on: the destination with kAround bytes on each side, the source with as many (one
// window when the two are close), and the bytes around r1.
struct Window {
  uint32_t at, size;
};
std::vector<Window> WindowsOf(uint32_t dest, uint32_t source, uint32_t size) {
  const Window d{dest - kAround, size + 2 * kAround}, s{source - kAround, size + 2 * kAround};
  const uint32_t low = std::min(d.at, s.at), high = std::max(d.at + d.size, s.at + s.size);
  if (high - low <= d.size + s.size) return {{low, high - low}};
  return {d, s};
}
std::vector<uint8_t> Read(const std::vector<Window>& windows) {
  std::vector<uint8_t> bytes;
  for (const Window& w : windows) bytes.insert(bytes.end(), H(w.at), H(w.at) + w.size);
  bytes.insert(bytes.end(), H(kStack - 64), H(kStack + 64));
  return bytes;
}
void Write(const std::vector<Window>& windows, const std::vector<uint8_t>& bytes) {
  size_t at = 0;
  for (const Window& w : windows) std::memcpy(H(w.at), bytes.data() + at, w.size), at += w.size;
  std::memcpy(H(kStack - 64), bytes.data() + at, 128);
}

void Run(const char* what, uint64_t dest_register, uint32_t source, uint32_t size) {
  const uint32_t dest = uint32_t(dest_register);
  const std::vector<Window> windows = WindowsOf(dest, source, size);
  for (const Window& w : windows) Fill(w.at, w.size);
  Fill(kStack - 64, 128);
  const std::vector<uint8_t> start = Read(windows);
  Ctx ctx{};
  ctx.r1.u64 = kStack, ctx.r3.u64 = dest_register, ctx.r4.u64 = source, ctx.r5.u64 = size;
  XDK_MEMCPY_FUNCTION(ctx, g_memory);
  const uint64_t reference_r3 = ctx.r3.u64;
  const std::vector<uint8_t> reference = Read(windows);
  Write(windows, start);
  ++g_calls;
  if (!xdk::CrtMemcpy(g_memory, dest_register, source, size, kStack)) {
    ++g_declined;
    return;
  }
  const std::vector<uint8_t> native = Read(windows);
  if (dest_register == reference_r3 && native == reference) return;
  if (++g_failures <= 20) {
    size_t first = 0;
    while (first < native.size() && native[first] == reference[first]) ++first;
    std::printf("DIFFERENT: %s: r3 %016llX source %08X size %u: r3 %s, first different compared byte %zu of %zu\n", what,
                (unsigned long long)dest_register, source, size, dest_register == reference_r3 ? "same" : "different",
                first, native.size());
  }
}

}  // namespace

int main() {
  if (!MapArena()) {
    std::printf("xdk_memcpy_builds_tests: could not map the guest arena\n");
    return 1;
  }
  // The copies the titles' in-game verify logged as different, at their guest addresses' low 24 bits (the same
  // offsets in a page and in 16 MB): Black Ops' 14,864 bytes from 0x83F00200 and 0x83EF19C0 into 0x300D84E0 and
  // 0x300FD750, SvR 2009's 262,160 bytes from 0xADD8D120 and 0xADD8EB00 into 0xA3A3E0A0; each title's sizes and their
  // neighbours at both titles' addresses.
  const uint32_t logged_dest[] = {0x000D84E0, 0x000FD750, 0x00A3E0A0};
  const uint32_t logged_source[] = {0x00F00200, 0x00EF19C0, 0x00D8D120, 0x00D8EB00};
  const uint32_t logged_size[] = {14856, 14863, 14864, 14865, 14872, 262152, 262159, 262160, 262161, 262168};
  for (uint32_t size : logged_size)
    for (uint32_t d : logged_dest)
      for (uint32_t s : logged_source) Run("logged", d, s, size);

  const uint32_t kDest = 0x00200000, kSource = 0x00400000;
  for (uint32_t size = 0; size <= 512; ++size)
    for (uint32_t s = 0; s < 16; ++s)
      for (uint32_t d = 0; d < 16; ++d) Run("small, mod 16", kDest + d, kSource + s, size);
  const uint32_t small_sources[] = {0, 1, 3, 4, 8, 64, 127};
  for (uint32_t size = 0; size <= 512; ++size)
    for (uint32_t s : small_sources)
      for (uint32_t d = 0; d < 128; ++d) Run("small, mod 128", kDest + d, kSource + s, size);

  const uint32_t large_sizes[] = {513, 1024, 1031, 4096, 4100, 8191, 14864, 16384, 65539};
  for (uint32_t size : large_sizes)
    for (uint32_t d = 0; d < 128; ++d) {
      const uint32_t sources[] = {0, 1, 4, 8, 64, 127, d, (d + 4) & 127, (d + 8) & 127};
      for (uint32_t s : sources) Run("large", 0x00800000 + d, 0x01800000 + s, size);
    }
  const uint32_t huge_sizes[] = {262149, 1048576};
  for (uint32_t size : huge_sizes)
    for (uint32_t d : {0u, 1u, 4u, 8u, 0x60u, 0x7Fu})
      for (uint32_t s : {0u, 4u, 0x40u}) Run("huge", 0x00800000 + d, 0x01800000 + s, size);

  for (uint32_t size : {8u, 16u, 31u, 64u, 200u, 4096u, 14864u})
    for (uint32_t back : {1u, 4u, 7u, 8u, 9u, 64u, 129u}) Run("forward overlap", kDest, kDest + back, size);

  // Stack destinations: in the caller's frame just above r1, and ending right below the doubleword at r1-8 the
  // function writes.
  for (uint32_t size : {8u, 16u, 100u, 1024u, 3000u})
    for (uint32_t above : {0u, 8u, 16u, 80u}) Run("in the caller's frame", kStack + above, kSource + 0x40, size);
  for (uint32_t size : {1u, 8u, 64u, 1000u, 14864u, 262160u}) Run("ending below r1-8", kStack - 8 - size, kSource + 0x20, size);

  for (uint64_t upper : {0xFFFFFFFF00000000ull, 0x0000000100000000ull, 0x8000000000000000ull})
    for (uint32_t size : {0u, 1u, 12u, 14864u}) Run("upper word of r3", upper | (kDest + 0x60), kSource + 0x40, size);

  std::printf("xdk_memcpy_builds_tests (%s %s): %llu calls, %llu declined, %llu failing\n", XDK_MEMCPY_TITLE,
              XDK_MEMCPY_ADDRESS, (unsigned long long)g_calls, (unsigned long long)g_declined,
              (unsigned long long)g_failures);
  return g_failures || g_declined ? 1 : 0;
}
