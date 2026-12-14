// gfx-frame-arena: cost of one operator new + delete pair at the sizes the msaa scene allocates (5 B growth of a small
// vector, 32-128 B nodes, 1 KB texture-cache scratch), and a vector regrown from empty to 58 elements a "frame".
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

static volatile uintptr_t sink;
int main() {
  using clk = std::chrono::steady_clock;
  const size_t sizes[] = {4, 8, 32, 128, 1024};
  for (size_t s : sizes) {
    double best = 1e30;
    for (int round = 0; round < 7; ++round) {
      const int n = 2'000'000;
      auto t0 = clk::now();
      for (int i = 0; i < n; ++i) {
        char* p = new char[s];
        p[0] = char(i);
        sink = uintptr_t(p);
        delete[] p;
      }
      double ns = std::chrono::duration<double, std::nano>(clk::now() - t0).count() / n;
      if (ns < best) best = ns;
    }
    std::printf("new+delete %5zu B: %.1f ns\n", s, best);
  }
  // 116 live small blocks a frame interleaved (closer to the renderer: several alive at once)
  double best = 1e30;
  for (int round = 0; round < 7; ++round) {
    const int frames = 50'000;
    std::vector<char*> live(116);
    auto t0 = clk::now();
    for (int f = 0; f < frames; ++f) {
      for (int i = 0; i < 116; ++i) live[i] = new char[(i % 7 == 0) ? 1024 : 16];
      for (char* p : live) { sink = uintptr_t(p); delete[] p; }
    }
    double us = std::chrono::duration<double, std::micro>(clk::now() - t0).count() / frames;
    if (us < best) best = us;
  }
  std::printf("116 blocks a frame (1 in 7 of 1 KB): %.2f us a frame\n", best);
  return 0;
}
