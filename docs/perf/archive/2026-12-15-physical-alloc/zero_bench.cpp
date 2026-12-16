// Zeroing 4 MB blocks: std::memset against non-temporal stores, on fresh committed pages and on touched pages
// beyond the cache (a 512 MB pool walked block by block).
#include <windows.h>
#include <immintrin.h>

#include <chrono>
#include <cstdio>
#include <cstring>

static double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static void StreamZero(void* p, size_t n) {
  __m256i z = _mm256_setzero_si256();
  char* c = static_cast<char*>(p);
  for (size_t i = 0; i < n; i += 128) {
    _mm256_stream_si256((__m256i*)(c + i), z);
    _mm256_stream_si256((__m256i*)(c + i + 32), z);
    _mm256_stream_si256((__m256i*)(c + i + 64), z);
    _mm256_stream_si256((__m256i*)(c + i + 96), z);
  }
  _mm_sfence();
}

int main() {
  const size_t pool = 512ull << 20, block = 4u << 20;
  for (int mode = 0; mode < 3; ++mode) {
    for (int fresh = 1; fresh >= 0; --fresh) {
      char* p = static_cast<char*>(VirtualAlloc(nullptr, pool, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
      if (!fresh) std::memset(p, 1, pool);
      const double t0 = Now();
      for (size_t at = 0; at < pool; at += block) {
        if (mode == 0) std::memset(p + at, 0, block);
        else if (mode == 1) StreamZero(p + at, block);
        else {
          WIN32_MEMORY_RANGE_ENTRY range{p + at, block};
          PrefetchVirtualMemory(GetCurrentProcess(), 1, &range, 0);
          StreamZero(p + at, block);
        }
      }
      const double t = Now() - t0;
      std::printf("%-12s %-8s %.2f GB/s (%.0f us a 4 MB block)\n", mode == 2 ? "prefetch+st" : mode ? "stream" : "memset", fresh ? "fresh" : "touched",
                  pool / t / 1e9, t / (pool / block) * 1e6);
      VirtualFree(p, 0, MEM_RELEASE);
    }
  }
}
