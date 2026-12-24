// memcpy racing a writer: one thread rewrites the source in aligned doublewords, each the same byte eight times (a
// counter, so a doubleword whose bytes differ was read in pieces from two of its values), while this thread copies
// it with the title's own recompiled memcpy (XDK_MEMCPY_FUNCTION, modelled by tools/ppc_model.py at build time), the
// copy crt.h used before (xdk_copy_before.h) and crt.h's MoveAscending (memcpy, the forward copy, XMemCpy) and
// MoveDescending (memmove's backward copy). After each copy every aligned doubleword of the source the destination
// holds whole is checked (the aligned words when source and destination differ by 4 mod 8, which the title's code
// copies as words). The title's code and the two copies of crt.h must give no torn piece; the copy before is counted.
// The destination side (DestinationRace below): a reader counts destination pieces seen half-written while the title's
// code, MoveAscending, MoveDescending and XMemCpy copy; where the title's code shows none, the others must show none.
// The title's memmove and XMemCpy are not in this program (only its memcpy is modelled): their destination stores were
// read from their instructions (NOTES.md).
// Run: xdk_memcpy_race_tests_<title> [seconds a case, default 0.25]
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
#include "xdk_copy_before.h"
#define ANY360_CPU_TRAP(ctx, base, type) std::abort()
#include XDK_MEMCPY_HEADER

namespace {

using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
namespace xdk = any360::xdk;

constexpr uint32_t kArena = 64u << 20, kStack = kArena - 4096;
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

// The writer: the aligned doublewords of [from, to) rewritten in a loop, each pass with the next counter byte.
std::atomic<uint32_t> g_from{0}, g_to{0};
std::atomic<bool> g_writing{false}, g_quit{false};
std::atomic<uint64_t> g_passes{0};
void Writer() {
  uint8_t counter = 1;
  while (!g_quit.load(std::memory_order_relaxed)) {
    if (!g_writing.load(std::memory_order_acquire)) {
      std::this_thread::yield();
      continue;
    }
    const uint32_t from = g_from.load(std::memory_order_relaxed), to = g_to.load(std::memory_order_relaxed);
    const uint64_t value = 0x0101010101010101ull * counter;
    for (uint32_t at = from; at < to; at += 8) *reinterpret_cast<volatile uint64_t*>(H(at)) = value;
    counter = uint8_t(counter == 255 ? 1 : counter + 1);
    g_passes.fetch_add(1, std::memory_order_relaxed);
  }
}

enum Copier { kTitle, kBefore, kAscending, kDescending, kCopiers };
constexpr const char* kCopierNames[kCopiers] = {"title's code", "copy before", "MoveAscending", "MoveDescending"};

void Copy(Copier copier, uint32_t dest, uint32_t source, uint32_t size) {
  switch (copier) {
    case kTitle: {
      Ctx ctx{};
      ctx.r1.u64 = kStack, ctx.r3.u64 = dest, ctx.r4.u64 = source, ctx.r5.u64 = size;
      XDK_MEMCPY_FUNCTION(ctx, g_memory);
      break;
    }
    case kBefore: xdk::before::Move(H(dest), H(source), size); break;
    case kAscending: xdk::detail::MoveAscending(H(dest), H(source), size); break;
    default: xdk::detail::MoveDescending(H(dest), H(source), size); break;
  }
}

// The torn pieces in the destination: the aligned doublewords (or words) of the source it holds whole, whose bytes are
// not all the same.
uint64_t Torn(uint32_t dest, uint32_t source, uint32_t size) {
  const uint32_t piece = ((dest - source) & 7) == 0 ? 8 : 4;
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

struct Case {
  const char* what;
  uint32_t dest, source, size;
};

int g_failures = 0;

void Race(const Case& c, double seconds) {
  for (uint32_t at = c.source & ~7u; at < c.source + c.size + 8; at += 8) std::memset(H(at), 0, 8);
  g_from.store(c.source & ~7u), g_to.store((c.source + c.size + 7) & ~7u);
  g_writing.store(true, std::memory_order_release);
  uint64_t copies[kCopiers] = {}, torn[kCopiers] = {};
  const auto stop = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  const uint64_t passes_before = g_passes.load();
  while (std::chrono::steady_clock::now() < stop) {
    for (int k = 0; k < kCopiers; ++k) {
      Copy(Copier(k), c.dest, c.source, c.size);
      ++copies[k];
      torn[k] += Torn(c.dest, c.source, c.size);
    }
  }
  g_writing.store(false, std::memory_order_release);
  const uint64_t passes = g_passes.load() - passes_before;
  std::printf("%-26s dest %08X source %08X size %6u (apart %u mod 8), writer passes %llu:", c.what, c.dest, c.source,
              c.size, (c.dest - c.source) & 7, (unsigned long long)passes);
  for (int k = 0; k < kCopiers; ++k)
    std::printf(" %s %llu torn in %llu;", kCopierNames[k], (unsigned long long)torn[k], (unsigned long long)copies[k]);
  std::printf("\n");
  if (torn[kTitle] || torn[kAscending] || torn[kDescending]) ++g_failures;
}

// The destination side: this thread copies two sources in turn (every byte 0x11 in one, 0x22 in the other) into the
// destination while a reader thread reads the destination's aligned doublewords the copy covers whole (words when
// source and destination are not 0 mod 8 apart) and counts those whose bytes differ: a piece written by more than one
// store, seen between them. Each copier runs alone with the reader for the case's time.
std::atomic<uint32_t> g_read_from{0}, g_read_to{0}, g_read_piece{8};
std::atomic<bool> g_reading{false};
std::atomic<uint64_t> g_mixed{0}, g_reads{0};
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
    g_reads.fetch_add(1, std::memory_order_relaxed);
  }
}

enum DestCopier { kDestTitle, kDestAscending, kDestDescending, kDestXMemCpy, kDestCopiers };
constexpr const char* kDestNames[kDestCopiers] = {"title's code", "MoveAscending", "MoveDescending", "XMemCpy"};

// Returns false when the copier does not take the call (XMemCpy declining it).
bool DestCopy(DestCopier copier, uint32_t dest, uint32_t source, uint32_t size) {
  switch (copier) {
    case kDestTitle: Copy(kTitle, dest, source, size); return true;
    case kDestAscending: Copy(kAscending, dest, source, size); return true;
    case kDestDescending: Copy(kDescending, dest, source, size); return true;
    default: return xdk::XMemCpy(g_memory, dest, source, size, true);
  }
}

void DestinationRace(const Case& c, double seconds) {
  const uint32_t other = c.source + 0x01000000;
  std::memset(H(c.source), 0x11, c.size);
  std::memset(H(other), 0x22, c.size);
  std::memset(H(c.dest & ~7u), 0x11, ((c.dest + c.size + 7) & ~7u) - (c.dest & ~7u));
  const uint32_t piece = ((c.dest - c.source) & 7) == 0 ? 8 : 4;
  g_read_piece.store(piece);
  g_read_from.store((c.dest + piece - 1) & ~(piece - 1)), g_read_to.store((c.dest + c.size) & ~(piece - 1));
  uint64_t mixed[kDestCopiers] = {}, copies[kDestCopiers] = {}, reads[kDestCopiers] = {};
  bool taken[kDestCopiers] = {};
  for (int k = 0; k < kDestCopiers; ++k) {
    taken[k] = DestCopy(DestCopier(k), c.dest, c.source, c.size);
    if (!taken[k]) continue;
    const uint64_t mixed_before = g_mixed.load(), reads_before = g_reads.load();
    g_reading.store(true, std::memory_order_release);
    const auto stop = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < stop) {
      DestCopy(DestCopier(k), c.dest, other, c.size);
      DestCopy(DestCopier(k), c.dest, c.source, c.size);
      copies[k] += 2;
    }
    g_reading.store(false, std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));  // the reader's last pass counted
    mixed[k] = g_mixed.load() - mixed_before, reads[k] = g_reads.load() - reads_before;
  }
  std::printf("destination %-14s dest %08X source %08X size %6u (apart %u mod 8, %s):", c.what, c.dest, c.source,
              c.size, (c.dest - c.source) & 7, piece == 8 ? "doublewords" : "words");
  for (int k = 0; k < kDestCopiers; ++k) {
    if (!taken[k]) {
      std::printf(" %s declines;", kDestNames[k]);
      continue;
    }
    std::printf(" %s %llu mixed in %llu reads (%llu copies);", kDestNames[k], (unsigned long long)mixed[k],
                (unsigned long long)reads[k], (unsigned long long)copies[k]);
  }
  std::printf("\n");
  // Where the title's code gives no mixed piece, crt.h's copies must give none.
  if (mixed[kDestTitle] == 0 && (mixed[kDestAscending] || mixed[kDestDescending] || mixed[kDestXMemCpy])) ++g_failures;
}

}  // namespace

int main(int argc, char** argv) {
  const double seconds = argc > 1 ? std::atof(argv[1]) : 0.25;
  if (!MapArena()) {
    std::printf("xdk_memcpy_race_tests: could not map the guest arena\n");
    return 1;
  }
  std::thread writer(Writer);
  const Case cases[] = {
      {"Black Ops' logged copy", 0x000D84E0, 0x00F00200, 14864},
      {"SvR 2009's logged copy", 0x00A3E0A0, 0x00D8D120, 262160},
      {"14,864, apart 8 mod 16", 0x002000E8, 0x00400200, 14864},
      {"262,160, apart 8 mod 16", 0x02000008, 0x01400000, 262160},
      {"14,864, apart 4 mod 8", 0x00200004, 0x00400200, 14864},
      {"small", 0x00200000, 0x00400000, 24},
      {"small", 0x00200008, 0x00400008, 40},
      {"small", 0x00200000, 0x00400000, 100},
      {"small", 0x00200008, 0x00400000, 100},
      {"small", 0x00200004, 0x00400000, 100},
      {"small", 0x00200000, 0x00400000, 124},
      {"small", 0x00200000, 0x00400000, 1000},
      {"small", 0x00200008, 0x00400000, 4100},
  };
  for (const Case& c : cases) Race(c, seconds);
  std::thread reader(Reader);
  const Case destination_cases[] = {
      {"0 mod 16", 0x00200000, 0x00400000, 24},     {"0 mod 16", 0x00200000, 0x00400000, 100},
      {"0 mod 16", 0x00200000, 0x00400000, 14864},  {"8 mod 16", 0x00200008, 0x00400000, 100},
      {"8 mod 16", 0x002000E8, 0x00400200, 14864},  {"0 mod 8", 0x00200003, 0x00400003, 61},
      {"4 mod 8", 0x00200004, 0x00400000, 13},      {"4 mod 8", 0x00200004, 0x00400000, 100},
      {"4 mod 8", 0x0020000C, 0x00400008, 117},     {"4 mod 8", 0x00200004, 0x00400200, 14864},
      {"4 mod 8", 0x02000004, 0x01400000, 262160},  {"odd", 0x00200001, 0x00400000, 100},
      {"odd", 0x00200004, 0x00400003, 300},         {"odd", 0x00200001, 0x00400000, 14864},
      {"2 mod 4", 0x00200002, 0x00400000, 14864},
  };
  for (const Case& c : destination_cases) DestinationRace(c, seconds);
  g_quit.store(true);
  writer.join();
  reader.join();
  std::printf("xdk_memcpy_race_tests (%s %s): %d case(s) with torn pieces from the title's code or crt.h\n",
              XDK_MEMCPY_TITLE, XDK_MEMCPY_ADDRESS, g_failures);
  return g_failures ? 1 : 0;
}
