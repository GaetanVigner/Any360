// The six copies of the XDK against a thread working beside them, each next to the title's own function (its
// recompiled code from tools/crt_reference_models.py, as xdk_crt_limit_bench takes it): memcpy, the forward copy,
// memmove (destination below and above), memcpy_s, memmove_s (both) and XMemCpy, ours called through the same entry a
// title's bind reaches (crt.h's CrtMemcpy ... and xapi.h's XMemCpy, Accepts included).
// - Source side: a writer thread rewrites the source's aligned doublewords, each the same byte eight times (a
//   counter); after each copy, the aligned doublewords of the source the destination holds whole (words when the two
//   are not 0 mod 8 apart) whose bytes differ were read in pieces.
// - Destination side: this thread copies two sources in turn (every byte 0x11, every byte 0x22) while a reader thread
//   reads the destination's aligned doublewords (words when not 0 mod 8 apart) the copy covers whole, and counts
//   those that are neither: seen half-written.
// Rule: wherever the title's function shows no such piece, ours must show none. A call ours declines runs nowhere
// (the title's own code keeps it in a game) and is reported as declined.
// Run: xdk_copy_race_tests_<title> <image.bin> [seconds a case and side, default 0.1]
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <thread>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "any360/xdk/crt.h"
#include "any360/xdk/xapi.h"
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include "crt_reference_models.h"

namespace {

using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
namespace xdk = any360::xdk;

#ifndef ANY360_CRT_REF_IMAGE_BASE
#define ANY360_CRT_REF_IMAGE_BASE 0x82000000u
#endif
constexpr uint32_t kArena = 64u << 20, kStack = kArena - 4096, kImageBase = ANY360_CRT_REF_IMAGE_BASE;
Memory g_memory;
uint8_t* H(uint32_t address) { return g_memory.Host(address); }

bool MapGuest(const char* image_path) {
#if defined(_WIN32)
  auto* base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_NOACCESS));
  if (!base || !VirtualAlloc(base, kArena, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
  auto* base = static_cast<uint8_t*>(mmap(nullptr, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  if (base == MAP_FAILED || mprotect(base, kArena, PROT_READ | PROT_WRITE)) return false;
#endif
  g_memory.base = base;
  std::ifstream f(image_path, std::ios::binary | std::ios::ate);
  if (!f) return false;
  const std::streamsize size = f.tellg();
  f.seekg(0);
  const uint32_t pages = (uint32_t(size) + 0xFFFFu) & ~0xFFFFu;
#if defined(_WIN32)
  if (!VirtualAlloc(base + kImageBase, pages, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
  if (mprotect(base + kImageBase, pages, PROT_READ | PROT_WRITE)) return false;
#endif
  return bool(f.read(reinterpret_cast<char*>(base + kImageBase), size));
}

// The title's function through the PowerPC ABI.
using Model = void (*)(Ctx&, const Memory&);
void RunModel(Model f, uint64_t r3, uint64_t r4, uint64_t r5, uint64_t r6 = 0) {
  Ctx ctx{};
  ctx.r1.u64 = kStack, ctx.r3.u64 = r3, ctx.r4.u64 = r4, ctx.r5.u64 = r5, ctx.r6.u64 = r6;
  f(ctx, g_memory);
}

struct Function {
  const char* name;
  uint32_t min_size;  // XMemCpy below 16 bytes reads the title's byte step: from 16 here
  void (*title)(uint32_t dest, uint32_t source, uint32_t size);
  bool (*ours)(uint32_t dest, uint32_t source, uint32_t size);  // false: declined
  bool both_directions;  // memmove and memmove_s: run with the destination below and above the source
};

uint64_t g_r3;
const Function kFunctions[] = {
#if defined(ANY360_CRT_REF_MEMCPY)
    {"memcpy", 0, [](uint32_t d, uint32_t s, uint32_t n) { RunModel(ANY360_CRT_REF_MEMCPY, d, s, n); },
     [](uint32_t d, uint32_t s, uint32_t n) { return xdk::CrtMemcpy(g_memory, d, s, n, kStack); }, false},
#endif
#if defined(ANY360_CRT_REF_COPY_FORWARD)
    {"forward copy", 0, [](uint32_t d, uint32_t s, uint32_t n) { RunModel(ANY360_CRT_REF_COPY_FORWARD, d, s, n); },
     [](uint32_t d, uint32_t s, uint32_t n) { return xdk::CrtCopyForward(g_memory, d, s, n); }, false},
#endif
#if defined(ANY360_CRT_REF_MEMMOVE)
    {"memmove", 0, [](uint32_t d, uint32_t s, uint32_t n) { RunModel(ANY360_CRT_REF_MEMMOVE, d, s, n); },
     [](uint32_t d, uint32_t s, uint32_t n) { return xdk::CrtMemmove(g_memory, d, s, n, kStack); }, true},
#endif
#if defined(ANY360_CRT_REF_MEMCPY_S)
    {"memcpy_s", 0, [](uint32_t d, uint32_t s, uint32_t n) { RunModel(ANY360_CRT_REF_MEMCPY_S, d, n, s, n); },
     [](uint32_t d, uint32_t s, uint32_t n) { return xdk::CrtMemcpyS(g_memory, d, n, s, n, kStack, g_r3); }, false},
#endif
#if defined(ANY360_CRT_REF_MEMMOVE_S)
    {"memmove_s", 0, [](uint32_t d, uint32_t s, uint32_t n) { RunModel(ANY360_CRT_REF_MEMMOVE_S, d, n, s, n); },
     [](uint32_t d, uint32_t s, uint32_t n) { return xdk::CrtMemmoveS(g_memory, d, n, s, n, kStack, g_r3); }, true},
#endif
#if defined(ANY360_CRT_REF_XMEMCPY)
    {"XMemCpy", 16, [](uint32_t d, uint32_t s, uint32_t n) { RunModel(ANY360_CRT_REF_XMEMCPY, d, s, n); },
     [](uint32_t d, uint32_t s, uint32_t n) { return xdk::XMemCpy(g_memory, d, s, n, true); }, false},
#endif
};

std::atomic<bool> g_quit{false};

// Source side: the writer.
std::atomic<uint32_t> g_write_from{0}, g_write_to{0};
std::atomic<bool> g_writing{false};
void Writer() {
  uint8_t counter = 1;
  while (!g_quit.load(std::memory_order_relaxed)) {
    if (!g_writing.load(std::memory_order_acquire)) {
      std::this_thread::yield();
      continue;
    }
    const uint32_t from = g_write_from.load(std::memory_order_relaxed), to = g_write_to.load(std::memory_order_relaxed);
    const uint64_t value = 0x0101010101010101ull * counter;
    for (uint32_t at = from; at < to; at += 8) *reinterpret_cast<volatile uint64_t*>(H(at)) = value;
    counter = uint8_t(counter == 255 ? 1 : counter + 1);
  }
}

// Destination side: the reader.
std::atomic<uint32_t> g_read_from{0}, g_read_to{0}, g_read_piece{8};
std::atomic<bool> g_reading{false};
std::atomic<uint64_t> g_mixed{0};
void Reader() {
  while (!g_quit.load(std::memory_order_relaxed)) {
    if (!g_reading.load(std::memory_order_acquire)) {
      std::this_thread::yield();
      continue;
    }
    const uint32_t from = g_read_from.load(std::memory_order_relaxed), to = g_read_to.load(std::memory_order_relaxed);
    uint64_t mixed = 0;
    if (g_read_piece.load(std::memory_order_relaxed) == 8) {
      for (uint32_t at = from; at < to; at += 8) {
        const uint64_t v = *reinterpret_cast<volatile uint64_t*>(H(at));
        mixed += v != 0x1111111111111111ull && v != 0x2222222222222222ull;
      }
    } else {
      for (uint32_t at = from; at < to; at += 4) {
        const uint32_t v = *reinterpret_cast<volatile uint32_t*>(H(at));
        mixed += v != 0x11111111u && v != 0x22222222u;
      }
    }
    g_mixed.fetch_add(mixed, std::memory_order_relaxed);
  }
}

uint32_t PieceOf(uint32_t dest, uint32_t source) { return ((dest - source) & 7) == 0 ? 8 : 4; }

// The source's aligned pieces the destination holds whole whose bytes differ.
uint64_t Torn(uint32_t dest, uint32_t source, uint32_t size) {
  const uint32_t piece = PieceOf(dest, source);
  uint64_t torn = 0;
  for (uint32_t at = (source + piece - 1) & ~(piece - 1); at + piece <= source + size; at += piece) {
    const uint8_t* p = H(dest + (at - source));
    for (uint32_t i = 1; i < piece; ++i) {
      if (p[i] != p[0]) {
        ++torn;
        break;
      }
    }
  }
  return torn;
}

struct Counts {
  uint64_t bad = 0, copies = 0;
  bool declined = false;
};

// One side of one case for one copier (title or ours).
Counts SourceSide(const Function& f, bool title, uint32_t dest, uint32_t source, uint32_t size, double seconds) {
  Counts c;
  for (uint32_t at = source & ~7u; at < source + size + 8; at += 8) std::memset(H(at), 0, 8);
  if (!title && !f.ours(dest, source, size)) return c.declined = true, c;
  g_write_from.store(source & ~7u), g_write_to.store((source + size + 7) & ~7u);
  g_writing.store(true, std::memory_order_release);
  const auto stop = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (std::chrono::steady_clock::now() < stop) {
    if (title) f.title(dest, source, size);
    else f.ours(dest, source, size);
    ++c.copies;
    c.bad += Torn(dest, source, size);
  }
  g_writing.store(false, std::memory_order_release);
  std::this_thread::sleep_for(std::chrono::milliseconds(2));
  return c;
}

Counts DestinationSide(const Function& f, bool title, uint32_t dest, uint32_t source, uint32_t other, uint32_t size,
                       double seconds) {
  Counts c;
  std::memset(H(source), 0x11, size);
  std::memset(H(other), 0x22, size);
  std::memset(H(dest), 0x11, size);
  if (!title && !f.ours(dest, source, size)) return c.declined = true, c;
  const uint32_t piece = PieceOf(dest, source);
  g_read_piece.store(piece);
  g_read_from.store((dest + piece - 1) & ~(piece - 1)), g_read_to.store((dest + size) & ~(piece - 1));
  const uint64_t before = g_mixed.load();
  g_reading.store(true, std::memory_order_release);
  const auto stop = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (std::chrono::steady_clock::now() < stop) {
    for (const uint32_t from : {other, source}) {
      if (title) f.title(dest, from, size);
      else f.ours(dest, from, size);
    }
    c.copies += 2;
  }
  g_reading.store(false, std::memory_order_release);
  std::this_thread::sleep_for(std::chrono::milliseconds(2));  // the reader's last pass counted
  c.bad = g_mixed.load() - before;
  return c;
}

struct Case {
  const char* what;
  uint32_t dest, source, size;  // destination below the source; the "above" run moves it up by kAbove
};
constexpr uint32_t kAbove = 0x02800000;  // above the source and the second source (16 MB higher), same mod 16

int g_failures = 0;

void Report(const char* side, const Function& f, const Case& k, bool above, uint32_t dest, uint32_t source,
            const Counts& title, const Counts& ours) {
  const bool fail = !ours.declined && title.bad == 0 && ours.bad != 0;
  g_failures += fail;
  std::printf("%-11s %-12s %-9s %-5s dest %08X source %08X size %6u (apart %u mod 8): title %llu in %llu, ours ",
              side, f.name, k.what, above ? "above" : "below", dest, source, k.size, (dest - source) & 7,
              (unsigned long long)title.bad, (unsigned long long)title.copies);
  if (ours.declined) std::printf("declined (the title's code)\n");
  else std::printf("%llu in %llu%s\n", (unsigned long long)ours.bad, (unsigned long long)ours.copies, fail ? "  FAIL" : "");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2 || !MapGuest(argv[1])) {
    std::printf("usage: xdk_copy_race_tests_<title> <image.bin of %s> [seconds a case and side]\n", ANY360_CRT_REF_TITLE);
    return 1;
  }
  const double seconds = argc > 2 ? std::atof(argv[2]) : 0.1;
  std::thread writer(Writer), reader(Reader);
  const Case cases[] = {
      {"0 mod 16", 0x00200000, 0x00400000, 100},   {"0 mod 16", 0x00200000, 0x00400000, 14864},
      {"8 mod 16", 0x002000E8, 0x00400200, 14864}, {"0 mod 8", 0x00200003, 0x00400003, 61},
      {"4 mod 8", 0x00200004, 0x00400000, 13},     {"4 mod 8", 0x0020000C, 0x00400008, 117},
      {"4 mod 8", 0x00200004, 0x00400200, 14864},  {"odd", 0x00200001, 0x00400000, 100},
      {"odd", 0x00200001, 0x00400000, 14864},      {"2 mod 4", 0x00200002, 0x00400000, 14864},
  };
  for (const Function& f : kFunctions) {
    for (const Case& k : cases) {
      if (k.size < f.min_size) continue;
      for (const bool above : {false, true}) {
        if (above && !f.both_directions) continue;
        const uint32_t dest = k.dest + (above ? kAbove : 0);
        Counts title = SourceSide(f, true, dest, k.source, k.size, seconds);
        Counts ours = SourceSide(f, false, dest, k.source, k.size, seconds);
        Report("source", f, k, above, dest, k.source, title, ours);
        title = DestinationSide(f, true, dest, k.source, k.source + 0x01000000, k.size, seconds);
        ours = DestinationSide(f, false, dest, k.source, k.source + 0x01000000, k.size, seconds);
        Report("destination", f, k, above, dest, k.source, title, ours);
      }
    }
  }
  g_quit.store(true);
  writer.join();
  reader.join();
  std::printf("xdk_copy_race_tests (%s): %d case(s) where the title's function showed no torn or half-written piece "
              "and ours did\n", ANY360_CRT_REF_TITLE, g_failures);
  return g_failures ? 1 : 0;
}
