// DIAGNOSTIC ONLY (gfx-frame-arena study, never committed): when ANY360_ALLOC_SITES names a file, every allocation
// made after ANY360_ALLOC_SITES_SKIP_MS (default 5000) adds its count and bytes to the slot of its call stack (the
// first 6 return addresses past operator new, hashed into an open table). At exit the table is written as
// "count bytes module+rva module+rva ..." lines, for llvm-symbolizer.
#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#include <cstdio>
#include <cstring>
#pragma comment(lib, "psapi.lib")
namespace diag_sites {
constexpr int kDepth = 6, kSkip = 3;
constexpr uint32_t kSlots = 1u << 16;
struct Slot {
  std::atomic<uint64_t> key{0};
  std::atomic<uint64_t> count{0}, bytes{0};
  void* frames[kDepth];
};
Slot* g_slots = nullptr;
std::atomic<int> g_state{0};  // 0 unknown, 1 on, 2 off
uint64_t g_start_ms = 0, g_skip_ms = 5000;
char g_path[512];
thread_local bool t_inside = false;

void Dump();
bool On() {
  int s = g_state.load(std::memory_order_acquire);
  if (s) return s == 1;
  char buf[512];
  DWORD n = GetEnvironmentVariableA("ANY360_ALLOC_SITES", buf, sizeof buf);
  if (!n || n >= sizeof buf) { g_state.store(2); return false; }
  std::memcpy(g_path, buf, n + 1);
  char skip[32];
  if (DWORD m = GetEnvironmentVariableA("ANY360_ALLOC_SITES_SKIP_MS", skip, sizeof skip); m && m < sizeof skip)
    g_skip_ms = std::strtoull(skip, nullptr, 10);
  g_slots = static_cast<Slot*>(VirtualAlloc(nullptr, sizeof(Slot) * kSlots, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  g_start_ms = GetTickCount64();
  std::atexit(Dump);
  g_state.store(1, std::memory_order_release);
  return true;
}

void Record(std::size_t size) {
  if (t_inside || !On()) return;
  if (GetTickCount64() - g_start_ms < g_skip_ms) return;
  t_inside = true;
  void* f[kDepth] = {};
  USHORT got = RtlCaptureStackBackTrace(kSkip, kDepth, f, nullptr);
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < got; ++i) h = (h ^ uint64_t(f[i])) * 1099511628211ull;
  if (!h) h = 1;
  for (uint32_t i = 0, at = uint32_t(h) & (kSlots - 1); i < kSlots; ++i, at = (at + 1) & (kSlots - 1)) {
    Slot& s = g_slots[at];
    uint64_t k = s.key.load(std::memory_order_acquire);
    if (k == 0) {
      uint64_t expected = 0;
      if (s.key.compare_exchange_strong(expected, ~0ull)) {
        std::memcpy(s.frames, f, sizeof f);
        s.key.store(h, std::memory_order_release);
        k = h;
      } else {
        k = expected;
      }
    }
    while (k == ~0ull) k = s.key.load(std::memory_order_acquire);
    if (k == h) {
      s.count.fetch_add(1, std::memory_order_relaxed);
      s.bytes.fetch_add(size, std::memory_order_relaxed);
      break;
    }
  }
  t_inside = false;
}

void Dump() {
  t_inside = true;
  FILE* out = std::fopen(g_path, "w");
  if (!out) return;
  HMODULE mods[256];
  DWORD need = 0;
  EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need);
  int nm = int(need / sizeof(HMODULE));
  MODULEINFO info[256];
  char names[256][MAX_PATH];
  for (int i = 0; i < nm && i < 256; ++i) {
    GetModuleInformation(GetCurrentProcess(), mods[i], &info[i], sizeof info[i]);
    GetModuleFileNameA(mods[i], names[i], MAX_PATH);
  }
  std::fprintf(out, "# elapsed_ms %llu skip_ms %llu\n", (unsigned long long)(GetTickCount64() - g_start_ms),
               (unsigned long long)g_skip_ms);
  for (uint32_t i = 0; i < kSlots; ++i) {
    Slot& s = g_slots[i];
    uint64_t k = s.key.load();
    if (!k || k == ~0ull) continue;
    std::fprintf(out, "%llu %llu", (unsigned long long)s.count.load(), (unsigned long long)s.bytes.load());
    for (int d = 0; d < kDepth; ++d) {
      uintptr_t a = uintptr_t(s.frames[d]);
      if (!a) break;
      int m = -1;
      for (int j = 0; j < nm && j < 256; ++j) {
        uintptr_t b = uintptr_t(info[j].lpBaseOfDll);
        if (a >= b && a < b + info[j].SizeOfImage) { m = j; break; }
      }
      if (m >= 0) std::fprintf(out, " %s+0x%llx", names[m], (unsigned long long)(a - uintptr_t(info[m].lpBaseOfDll)));
      else std::fprintf(out, " ?+0x%llx", (unsigned long long)a);
    }
    std::fprintf(out, "\n");
  }
  std::fclose(out);
}
}  // namespace diag_sites
#define DIAG_RECORD(size) diag_sites::Record(size)
#else
#define DIAG_RECORD(size) (void)0
#endif
