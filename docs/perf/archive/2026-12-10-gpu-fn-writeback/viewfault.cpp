// Does protecting a section's pages read-only and back in three views make the first write to them through a fourth,
// never-protected view slower (soft faults)? 256 KB, timed per frame.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <chrono>
#include <cstdio>
#include <cstring>
int main() {
  const size_t kBytes = 16u << 20, kTex = 256 << 10, kBase = 8u << 20;
  HANDLE s = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_COMMIT, 0, DWORD(kBytes), nullptr);
  unsigned char* v[4];
  for (auto& p : v) p = static_cast<unsigned char*>(MapViewOfFile(s, FILE_MAP_ALL_ACCESS, 0, 0, kBytes));
  std::memset(v[3], 1, kBytes);
  std::memset(v[0], 1, kBytes);
  auto protect = [&](DWORD p) { DWORD old; for (int i = 0; i < 3; ++i) VirtualProtect(v[i] + kBase, kTex, p, &old); };
  const int kN = 2000;
  for (int rep = 0; rep < 3; ++rep) {
    double t[4] = {};
    for (int mode = 0; mode < 4; ++mode) {
      for (int f = 0; f < kN; ++f) {
        if (mode == 1 || mode == 3) { protect(PAGE_READONLY); protect(PAGE_READWRITE); }
        if (mode == 2) { protect(PAGE_READONLY); }
        auto a = std::chrono::steady_clock::now();
        std::memset(v[3] + kBase, f, kTex);  // the GPU view's write (the write-back)
        t[mode] += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - a).count();
        if (mode == 2) protect(PAGE_READWRITE);
        if (mode == 3) std::memset(v[0] + kBase, f, kTex);  // the CPU view written too
      }
    }
    std::printf("256 KB through the 4th view: plain %.2f us; after RO+RW in 3 views %.2f us; while RO in 3 views %.2f us; "
                "RO+RW and CPU view written %.2f us\n", t[0] / kN, t[1] / kN, t[2] / kN, t[3] / kN);
  }
}
