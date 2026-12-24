// SIGTERM and SIGINT as an orderly stop with a hard deadline (include/any360/sys/stop_signals.h).
//
// The handler only records the signal and wakes a watcher thread (a pipe on POSIX, an event on Windows): on_stop, the
// log and the deadline all run there, outside the signal context.
#include "any360/sys/stop_signals.h"

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace any360::sys {
namespace {

StopSignalOptions g_options;
std::atomic<bool> g_installed{false};
std::atomic<int> g_signals{0};       // signals received
std::atomic<int> g_first_signal{0};  // the one on_stop gets
void (*g_exit)(int) = nullptr;

void ExitNow(int code) { std::_Exit(code); }

#ifdef _WIN32
HANDLE g_wake = nullptr;
#else
int g_pipe[2] = {-1, -1};
#endif

void Handler(int signal) {
#ifdef _WIN32
  std::signal(signal, &Handler);  // the CRT resets the handler to the default before calling it
#endif
  if (g_signals.fetch_add(1, std::memory_order_acq_rel) > 0) {
    g_exit(StopSignalExitCode(signal));  // a second signal: the stop is not wanted orderly any more
    return;
  }
  g_first_signal.store(signal, std::memory_order_release);
#ifdef _WIN32
  SetEvent(g_wake);
#else
  const char byte = static_cast<char>(signal);
  ssize_t written = write(g_pipe[1], &byte, 1);  // async-signal-safe
  (void)written;
#endif
}

void Watch() {
#ifdef _WIN32
  WaitForSingleObject(g_wake, INFINITE);
#else
  char byte = 0;
  while (read(g_pipe[0], &byte, 1) != 1) {
  }
#endif
  const int signal = g_first_signal.load(std::memory_order_acquire);
  const long long ms = static_cast<long long>(g_options.deadline.count());
  if (g_options.log) {
    g_options.log("signal " + std::to_string(signal) + ": stopping the title, the process ends in " + std::to_string(ms) +
                  " ms at the latest (a second signal ends it now)");
  }
  if (g_options.on_stop) g_options.on_stop(signal);
  std::this_thread::sleep_for(g_options.deadline);
  if (g_options.log) g_options.log("signal " + std::to_string(signal) + ": the title did not stop in time, ending the process");
  g_exit(StopSignalExitCode(signal));
}

}  // namespace

int StopSignalExitCode(int signal) { return 128 + signal; }

bool InstallStopSignals(StopSignalOptions options) {
  if (g_installed.exchange(true)) return false;
  g_options = std::move(options);
  g_exit = g_options.exit_process ? g_options.exit_process : &ExitNow;
#ifdef _WIN32
  g_wake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!g_wake) return false;
  std::signal(SIGINT, &Handler);
  std::signal(SIGTERM, &Handler);
#else
  if (pipe(g_pipe) != 0) return false;
  struct sigaction action {};
  action.sa_handler = &Handler;
  sigemptyset(&action.sa_mask);
  sigaddset(&action.sa_mask, SIGINT);
  sigaddset(&action.sa_mask, SIGTERM);
  action.sa_flags = SA_RESTART;
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);
#endif
  std::thread(&Watch).detach();
  return true;
}

}  // namespace any360::sys
