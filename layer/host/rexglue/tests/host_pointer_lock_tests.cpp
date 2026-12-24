// When the title's window holds the mouse pointer (any360/host/pointer_lock.h): only while a pad is in use, in the
// focused window, with no overlay open and no mouse look; and how often the UI thread is asked.
#include <chrono>
#include <cstdio>

#include "any360/host/pointer_lock.h"

using namespace any360::host::rexglue;
using namespace std::chrono_literals;

namespace {
int g_checks = 0, g_failures = 0;
#define CHECK(condition)                                                                                  \
  do {                                                                                                    \
    ++g_checks;                                                                                           \
    if (!(condition) && ++g_failures <= 20) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)
}  // namespace

int main() {
  using Pad = any360::sys::GamepadState;
  Pad rest, drift, look, look_down, button, trigger, resting_trigger;
  drift.thumb_rx = 3000, drift.thumb_ly = -3000;
  look.thumb_rx = 6000;
  look_down.thumb_ry = -32768;
  button.buttons = 0x1000;
  trigger.right_trigger = 200;
  resting_trigger.left_trigger = 10;
  CHECK(!PadHeld(rest) && !PadHeld(drift) && !PadHeld(resting_trigger));
  CHECK(PadHeld(look) && PadHeld(look_down) && PadHeld(button) && PadHeld(trigger));

  const PointerLock::Clock::time_point start = PointerLock::Clock::now();
  const PointerLock::Window playing{true, false, false};
  PointerLock lock;
  // The mouse is free until the pad is used, whatever the polls.
  CHECK(!lock.Wanted(playing, start));
  CHECK(lock.Polled(false, start) && !lock.Wanted(playing, start));
  // The UI thread is asked once every kRecheck, but a push in between counts.
  CHECK(!lock.Polled(true, start + 10ms) && lock.Wanted(playing, start + 10ms));
  CHECK(!lock.Polled(true, start + 99ms) && lock.Polled(true, start + 100ms) && !lock.Polled(true, start + 101ms));
  // The desktop, an overlay and mouse look have the pointer at once.
  CHECK(!lock.Wanted({false, false, false}, start + 101ms));
  CHECK(!lock.Wanted({true, true, false}, start + 101ms));
  CHECK(!lock.Wanted({true, false, true}, start + 101ms));
  // A stick held still keeps it; the pad at rest gives it back after kKeep, the next push takes it again.
  CHECK(lock.Polled(true, start + 10s) && lock.Wanted(playing, start + 10s + PointerLock::kKeep - 1ms));
  CHECK(lock.Polled(false, start + 10s + PointerLock::kKeep));
  CHECK(!lock.Wanted(playing, start + 10s + PointerLock::kKeep));
  CHECK(lock.Polled(true, start + 20s) && lock.Wanted(playing, start + 20s));

  std::printf("host_pointer_lock_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
