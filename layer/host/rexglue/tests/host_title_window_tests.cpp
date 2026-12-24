// The choice of the title's window among a toolkit's windows (any360/host/title_window.h): the largest visible one,
// hidden and empty ones never, the first of equal ones; and an X11 window counts only with a connection and an id.
// Finding a GTK window on X11 and presenting to it are checked in game (a GTK runtime under Xvfb or Xwayland).
#include <cstdio>
#include <vector>

#include "any360/host/title_window.h"

using namespace any360::host::rexglue;

namespace {
int g_checks = 0, g_failures = 0;
#define CHECK(condition)                                                                                  \
  do {                                                                                                    \
    ++g_checks;                                                                                           \
    if (!(condition) && ++g_failures <= 20) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)
}  // namespace

int main() {
  CHECK(LargestVisibleWindow({}) == kNoWindow);
  const std::vector<WindowCandidate> hidden{{false, 1280, 720}, {false, 1920, 1080}};
  CHECK(LargestVisibleWindow(hidden) == kNoWindow);
  const std::vector<WindowCandidate> empty{{true, 0, 720}, {true, 1280, 0}};
  CHECK(LargestVisibleWindow(empty) == kNoWindow);
  const std::vector<WindowCandidate> menu_and_game{{true, 1280, 24}, {true, 1280, 696}, {false, 3840, 2160}};
  CHECK(LargestVisibleWindow(menu_and_game) == 1);
  const std::vector<WindowCandidate> equal{{true, 640, 480}, {true, 480, 640}};
  CHECK(LargestVisibleWindow(equal) == 0);
  const std::vector<WindowCandidate> large{{true, 65535, 65535}, {true, 65535, 65534}};
  CHECK(LargestVisibleWindow(large) == 0);

  int connection = 0;
  CHECK(!X11Window{});
  CHECK(!(X11Window{&connection, 0}));
  CHECK(!(X11Window{nullptr, 42}));
  CHECK(bool(X11Window{&connection, 42}));
  uint32_t w = 7, h = 9;
  CHECK(!X11WindowSize(X11Window{}, w, h) && w == 7 && h == 9);
  CHECK(CreateX11Surface(nullptr, X11Window{}) == nullptr);

  std::printf("host_title_window_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
