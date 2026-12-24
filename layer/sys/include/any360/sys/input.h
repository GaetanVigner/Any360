// A controller's input as a queue, behind the console's own calls (XamInputGetState, XamInputGetKeystroke): nothing
// for a title to call or hook. A title made for a console polls at most once per vertical blank; run faster than that
// (unlocked frame rate) its logic may step slower than it polls, and a change seen by one poll only can fall between
// two logic steps. So:
//
// - The controller is sampled on its own thread (Sample), far faster than any title polls. Every change of a button,
//   and of a trigger past its threshold (with hysteresis), is queued. The sticks queue nothing and are always
//   presented live: they cannot fill the queue faster than it is read, a camera stick never lags behind, a released
//   stick is released at the next poll.
// - A poll (Present) takes the queue one step at a time: a step takes the queued changes in order as long as no input
//   changes twice, so inputs pressed together arrive together while a second change of the same input (a double tap)
//   waits for the next step. Steps are at least one console frame apart (the step period): every change stays
//   visible for at least one console frame, as a pad polled on the console would show it, so a title stepping its
//   logic at up to the console's rate sees each one. A trigger shows the step's value only while a change of it waits.
// - Keystrokes are made from every sampled change, the sticks' eight directions included (no step: they are a queue
//   already).
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace any360::sys {

struct GamepadState {
  uint16_t buttons = 0;
  uint8_t left_trigger = 0, right_trigger = 0;
  int16_t thumb_lx = 0, thumb_ly = 0, thumb_rx = 0, thumb_ry = 0;
  bool operator==(const GamepadState&) const = default;
};

class InputQueue {
 public:
  using Clock = std::chrono::steady_clock;
  // One console frame (59.94 Hz).
  static constexpr Clock::duration kConsoleFrame = std::chrono::microseconds(16683);
  static constexpr size_t kCapacity = 256;

  // The controller as sampled at `at` (the sampling thread, or a poll when nothing samples).
  void Sample(const GamepadState& state, Clock::time_point at);
  // What a poll at `at` presents, stepping the queue if `step` has passed since the last step (0: every poll steps).
  GamepadState Present(Clock::time_point at, Clock::duration step = kConsoleFrame);
  // The next keystroke (virtual key, XINPUT_KEYSTROKE flags); false when none. Repeats are made here, from `at`.
  bool NextKeystroke(Clock::time_point at, uint16_t& key, uint16_t& flags);

  size_t pending() const { return queue_.size(); }
  void Clear() { *this = InputQueue{}; }

  // The digital inputs of a state (bit layout below), with hysteresis against the previous ones.
  static uint32_t Digital(const GamepadState& state, uint32_t previous);
  // Bits: buttons 0-15, left trigger 16, right trigger 17, left stick up/down/right/left 18-21, right stick 22-25.
  static constexpr uint32_t kLeftTrigger = 1u << 16, kRightTrigger = 1u << 17, kLeftStick = 18, kRightStick = 22;
  // The inputs that queue: the buttons and the triggers.
  static constexpr uint32_t kQueued = 0x3FFFF;

 private:
  struct Change {
    GamepadState state;
    uint32_t digital;
  };
  void Keystrokes(uint32_t from, uint32_t to);

  GamepadState latest_{};
  uint32_t sampled_digital_ = 0;
  std::deque<Change> queue_;
  GamepadState presented_{};
  uint32_t presented_digital_ = 0;
  bool stepped_ = false;
  Clock::time_point last_step_{};
  // Keystrokes: (virtual key, flags), the key repeating and when.
  std::deque<std::array<uint16_t, 2>> keystrokes_;
  uint16_t repeat_key_ = 0;
  Clock::time_point repeat_at_{};
  Clock::time_point last_sample_{};
};

// Button presses played at set times, for tests that reach a title's game without a player: "20:start,24:a/500,
// 30:a+x" presses Start 20 s after the script starts (for kPressDefault), A at 24 s for 500 ms, A and X at 30 s. The
// buttons are added to the first controller's (XInputGetState); names: a b x y start back up down left right lb rb ls
// rs, and lt rt (the trigger pulled all the way: "40:rt/20000" accelerates for 20 s in a racing title). An entry it
// cannot read is skipped (`error` says which).
class InputScript {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr Clock::duration kPressDefault = std::chrono::milliseconds(200);
  struct Press {
    Clock::duration at, hold;
    uint16_t buttons;
    uint8_t triggers = 0;  // kLeftTrigger | kRightTrigger
  };
  static constexpr uint8_t kLeftTrigger = 1, kRightTrigger = 2;
  static InputScript Parse(const std::string& text, std::string* error = nullptr);
  bool empty() const { return presses_.empty(); }
  const std::vector<Press>& presses() const { return presses_; }
  // The buttons held `since` after the script started.
  uint16_t ButtonsAt(Clock::duration since) const {
    uint16_t buttons = 0;
    for (const Press& p : presses_)
      if (since >= p.at && since < p.at + p.hold) buttons |= p.buttons;
    return buttons;
  }
  // The triggers pulled `since` after the script started (kLeftTrigger | kRightTrigger).
  uint8_t TriggersAt(Clock::duration since) const {
    uint8_t triggers = 0;
    for (const Press& p : presses_)
      if (since >= p.at && since < p.at + p.hold) triggers |= p.triggers;
    return triggers;
  }

 private:
  std::vector<Press> presses_;
};

// A controller's states over time: recorded from a player (every change, as sampled) and played back on the first
// controller, so that a run through a title (a route through a level, its sticks and triggers included) can be
// repeated without a player, for A/B measures. Times are from the recording's start. Text form: a first line
// "any360 input recording 1", then one line an event: "<microseconds> <buttons, hex> <left trigger> <right trigger>
// <left x> <left y> <right x> <right y>".
class InputRecording {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr const char* kHeader = "any360 input recording 1";
  struct Event {
    Clock::duration at;
    GamepadState state;
  };
  // `state` at `at` (not before the last event's time), kept when it differs from the last state.
  void Add(Clock::duration at, const GamepadState& state);
  // The state `since` the start: the last event's at or before it; neutral before the first.
  GamepadState StateAt(Clock::duration since) const;
  bool empty() const { return events_.empty(); }
  const std::vector<Event>& events() const { return events_; }
  Clock::duration length() const { return events_.empty() ? Clock::duration::zero() : events_.back().at; }
  // The text of the events from index `from` on (with the header when `from` is 0).
  std::string Text(size_t from = 0) const;
  // Reads a recording's text; false (and `error`) when the header or a line cannot be read.
  static bool Parse(const std::string& text, InputRecording& out, std::string* error = nullptr);

 private:
  std::vector<Event> events_;
};

// The time an input replay or recording runs on. With no cap, the wall clock. With a cap, the title's clock: each
// presented frame (Frame) counts its wall time up to the cap, and the time since the last frame counts up to the cap
// too; a slow frame, a stall or a load the title spends without presenting adds at most the cap. With a step, each
// presented frame counts exactly the step and the time between frames nothing: the clock is the count of frames.
class InputClock {
 public:
  using Clock = std::chrono::steady_clock;
  void Start(Clock::time_point now, Clock::duration cap, Clock::duration step = Clock::duration::zero()) {
    cap_ = cap, step_ = step;
    origin_ = last_ = now;
    elapsed_ = Clock::duration::zero();
  }
  void Frame(Clock::time_point now) {
    if (step_ > Clock::duration::zero()) {
      elapsed_ += step_;
      return;
    }
    if (now <= last_) return;
    elapsed_ += Capped(now - last_);
    last_ = now;
  }
  // The clock's time at `now` (zero at Start).
  Clock::duration At(Clock::time_point now) const {
    if (step_ > Clock::duration::zero()) return elapsed_;
    if (cap_ <= Clock::duration::zero()) return now - origin_;
    return elapsed_ + (now > last_ ? Capped(now - last_) : Clock::duration::zero());
  }
  Clock::duration cap() const { return cap_; }
  Clock::duration step() const { return step_; }

 private:
  Clock::duration Capped(Clock::duration d) const {
    return cap_ > Clock::duration::zero() && d > cap_ ? cap_ : d;
  }
  Clock::duration cap_{}, step_{}, elapsed_{};
  Clock::time_point origin_{}, last_{};
};

}  // namespace any360::sys
