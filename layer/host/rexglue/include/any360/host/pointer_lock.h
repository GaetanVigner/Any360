// The mouse pointer while a title is played with a controller. A console title has no pointer, but the desktop still
// has one: Steam Input's desktop layout moves the mouse with the right stick and clicks with the triggers next to the
// pad the title reads, so the pointer shows over the game, reaches the desktop's edges and hot corners, and a click
// outside the window takes the focus (a full screen window then goes behind or shrinks). While the pad is in use the
// title's window holds the pointer: hidden, and going nowhere. It comes back once the pad has been still for a moment,
// and at once for an overlay.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>

#include "any360/sys/input.h"

namespace rex {
class Runtime;
}

namespace any360::host::rexglue {

// Whether a pad is held away from rest. The stick's bar is low (an eighth of its range): Steam moves the mouse with
// small pushes too.
inline bool PadHeld(const sys::GamepadState& pad) {
  const auto pushed = [](int16_t axis) { return std::abs(int(axis)) > 4096; };
  return pad.buttons || pad.left_trigger > 30 || pad.right_trigger > 30 || pushed(pad.thumb_lx) ||
         pushed(pad.thumb_ly) || pushed(pad.thumb_rx) || pushed(pad.thumb_ry);
}

// When the window holds the pointer. The pad is noted on the threads that poll it, the rest is asked on the UI thread.
class PointerLock {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr std::chrono::milliseconds kKeep{3000};     // held this long after the pad's last input
  static constexpr std::chrono::milliseconds kRecheck{100};  // the UI thread asked at most this often

  struct Window {
    bool focused = false;
    bool overlay_open = false;  // a menu drawn over the title, which the mouse uses
    bool mouse_look = false;    // the runtime's mouse look is on: it holds the pointer itself
  };

  // A poll of a pad. True when the UI thread should look again (Wanted), at most once every kRecheck.
  bool Polled(bool held, Clock::time_point at) {
    const int64_t now = Ms(at);
    if (held) last_held_.store(now, std::memory_order_relaxed);
    int64_t checked = last_check_.load(std::memory_order_relaxed);
    if (checked != kNever && now - checked < kRecheck.count()) return false;
    return last_check_.compare_exchange_strong(checked, now, std::memory_order_relaxed);
  }

  bool Wanted(const Window& window, Clock::time_point at) const {
    if (!window.focused || window.overlay_open || window.mouse_look) return false;
    const int64_t held = last_held_.load(std::memory_order_relaxed);
    return held != kNever && Ms(at) - held < kKeep.count();
  }

 private:
  static constexpr int64_t kNever = INT64_MIN;
  static int64_t Ms(Clock::time_point at) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count();
  }
  std::atomic<int64_t> last_held_{kNever}, last_check_{kNever};
};

// A poll of a real pad (not the keyboard player): holds or gives back the pointer of `runtime`'s window, on its UI
// thread. Nothing with --any360_pointer_lock=false, without a window, or on a runtime whose window cannot hold the
// pointer (one line in the log).
void PadPolled(rex::Runtime* runtime, const sys::GamepadState& pad);

}  // namespace any360::host::rexglue
