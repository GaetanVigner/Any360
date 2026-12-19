#include <windows.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
template <class F> static double Avg(F f) {
  auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < 40; ++i) f();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 40;
}
static void Pump() { MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m); }
int main(int argc, char** argv) {
  const bool ignore = argc > 1 && !std::strcmp(argv[1], "ignore");
  if (ignore) {
    PROCESS_POWER_THROTTLING_STATE s{};
    s.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    s.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    s.StateMask = 0;
    std::printf("SetProcessInformation: %d\n", SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof(s)));
  }
  timeBeginPeriod(1);
  HWND w = CreateWindowExW(0, L"STATIC", L"timer probe", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, nullptr, nullptr, nullptr, nullptr);
  ShowWindow(w, SW_SHOWMINNOACTIVE);
  for (int i = 0; i < 300; ++i) { Pump(); Sleep(10); }
  auto sleep1 = [] { Pump(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); };
  std::printf("%s, minimized window: sleep_for(1ms) %.2f ms\n", ignore ? "ignore-timer-resolution" : "default", Avg(sleep1));
  DestroyWindow(w);
}
