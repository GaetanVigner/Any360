#include <windows.h>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#pragma comment(lib, "winmm.lib")
template <class F> static double Avg(F f) {
  auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < 50; ++i) f();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 50;
}
int main() {
  std::mutex m; std::condition_variable cv;
  auto sleep1 = [] { std::this_thread::sleep_for(std::chrono::milliseconds(1)); };
  auto cv1 = [&] { std::unique_lock l(m); cv.wait_for(l, std::chrono::milliseconds(1)); };
  std::printf("default: sleep_for(1ms) %.2f ms, cv wait_for(1ms) %.2f ms\n", Avg(sleep1), Avg(cv1));
  timeBeginPeriod(1);
  std::printf("timeBeginPeriod(1): sleep_for(1ms) %.2f ms, cv wait_for(1ms) %.2f ms\n", Avg(sleep1), Avg(cv1));
}
