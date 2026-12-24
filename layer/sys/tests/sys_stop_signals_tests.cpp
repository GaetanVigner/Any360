// SIGTERM and SIGINT as an orderly stop with a hard deadline (include/any360/sys/stop_signals.h).
//
// One process: the first signal calls on_stop once on the watcher thread, the process ends at the deadline (the exit is
// recorded here instead), a second signal ends it at once. With SDL (ANY360_STOP_SIGNALS_SDL), SDL started before and
// after the install, and stopped in between, leaves the handler in place: the lost-SIGTERM bug (SDL turned the signal
// into a quit event nothing read, the Linux release smoke run kept running 13 minutes after its timeout).
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <thread>

#include "any360/sys/stop_signals.h"

#ifdef ANY360_STOP_SIGNALS_SDL
#include <SDL3/SDL.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

int failures = 0;
std::atomic<int> g_stop_signal{0};
std::atomic<int> g_stop_calls{0};
std::atomic<int> g_exit_code{0};
std::atomic<int> g_exit_calls{0};

void Check(bool ok, const char* what) {
  std::printf("%s: %s\n", ok ? "ok" : "FAIL", what);
  if (!ok) ++failures;
}

void RecordExit(int code) {
  g_exit_code.store(code);
  g_exit_calls.fetch_add(1);
}

template <typename Done>
bool WaitFor(Done done, std::chrono::milliseconds limit) {
  const auto end = Clock::now() + limit;
  while (!done()) {
    if (Clock::now() > end) return false;
    std::this_thread::sleep_for(1ms);
  }
  return true;
}

}  // namespace

int main() {
  using namespace any360::sys;
#ifdef ANY360_STOP_SIGNALS_SDL
  // SDL first: its handler is in place (the default was), the install must replace it.
  Check(SDL_InitSubSystem(SDL_INIT_EVENTS), "SDL events start");
#endif
  StopSignalOptions options;
  options.deadline = 300ms;
  options.on_stop = [](int signal) {
    g_stop_signal.store(signal);
    g_stop_calls.fetch_add(1);
  };
  options.exit_process = &RecordExit;
  Check(InstallStopSignals(options), "install");
  Check(!InstallStopSignals(options), "a second install changes nothing");
#ifdef ANY360_STOP_SIGNALS_SDL
  // SDL stopped (it puts back what it replaced, not the default over ours) and started again (ours is not the default:
  // SDL leaves it).
  SDL_QuitSubSystem(SDL_INIT_EVENTS);
  Check(SDL_InitSubSystem(SDL_INIT_EVENTS), "SDL events start again");
#endif

  const auto sent = Clock::now();
  std::raise(SIGTERM);
  Check(WaitFor([] { return g_stop_calls.load() > 0; }, 2000ms), "SIGTERM calls on_stop");
  Check(g_stop_signal.load() == SIGTERM, "on_stop gets SIGTERM");
  Check(g_exit_calls.load() == 0, "the process is not ended before the deadline");
  Check(WaitFor([] { return g_exit_calls.load() > 0; }, 3000ms), "the process ends at the deadline");
  const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - sent).count();
  Check(waited >= 280, "not before the deadline");
  Check(g_exit_code.load() == StopSignalExitCode(SIGTERM), "exit code 128 + SIGTERM");
  Check(g_stop_calls.load() == 1, "on_stop once");
#ifdef ANY360_STOP_SIGNALS_SDL
  SDL_PumpEvents();
  Check(!SDL_HasEvent(SDL_EVENT_QUIT), "no SDL quit event: the signal was not taken by SDL");
#endif

  std::raise(SIGINT);
  Check(g_exit_calls.load() == 2, "a second signal ends the process at once");
  Check(g_exit_code.load() == StopSignalExitCode(SIGINT), "exit code 128 + SIGINT");
  Check(g_stop_calls.load() == 1, "a second signal does not call on_stop again");
#ifdef ANY360_STOP_SIGNALS_SDL
  SDL_Quit();
#endif

  std::printf("sys_stop_signals_tests: %d failing checks (deadline waited %lld ms)\n", failures,
              static_cast<long long>(waited));
  return failures ? 1 : 0;
}
