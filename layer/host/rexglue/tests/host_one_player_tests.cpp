// One player (players.h, SetOnePlayer) as a title sees it: any360::sys's XamInput calls over the reference runtime's own
// InputSystem, a driver of fake devices and Any360's assignment. Several pads merged on user 0, the other users without
// a controller, vibration, prompts and bindings profile following the pad in use, pads plugged and unplugged, more than
// four of them, packet numbers.
// Run: host_one_player_tests
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "any360/host/players.h"
#include "any360/host/settings.h"
#include "any360/sys/guest.h"
#include "any360/sys/xam.h"
#include "fake_pads.h"

#include <rex/cvar.h>
#include <rex/input/input_system.h>

using namespace any360;
using namespace any360::host::rexglue;
using namespace any360::tests;
using sys::ControllerFamily;
using sys::XboxControl;

namespace {

int g_failures = 0, g_checks = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    ++g_checks;                                                   \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

rex::input::InputSystem* g_input = nullptr;
std::vector<uint8_t> g_memory(0x10000);
constexpr uint32_t kState = 0x100, kKeystroke = 0x200, kVibration = 0x300, kNotConnected = 0x48F;

// The host's callbacks, as system.cpp's.
bool HostConnected(uint32_t user) {
  rex::input::X_INPUT_STATE s{};
  return g_input->GetState(user, &s) == 0;
}
bool HostState(uint32_t user, sys::GamepadState& pad) {
  rex::input::X_INPUT_STATE s{};
  const bool ok = g_input->GetState(user, &s) == 0;
  if (ok) {
    pad.buttons = s.gamepad.buttons;
    pad.left_trigger = s.gamepad.left_trigger, pad.right_trigger = s.gamepad.right_trigger;
    pad.thumb_lx = s.gamepad.thumb_lx, pad.thumb_ly = s.gamepad.thumb_ly;
    pad.thumb_rx = s.gamepad.thumb_rx, pad.thumb_ry = s.gamepad.thumb_ry;
  }
  ObservePlayer(g_input, user, pad);
  return ok;
}
void HostVibration(uint32_t user, uint16_t left, uint16_t right) {
  rex::input::X_INPUT_VIBRATION v{};
  v.left_motor_speed = left, v.right_motor_speed = right;
  g_input->SetState(user, &v);
}

struct Seen {
  uint32_t status = 0, packet = 0;
  sys::GamepadState pad;
};
// XamInputGetState, as a title calls it.
Seen Poll(uint32_t user = 0) {
  const sys::Guest g{g_memory.data()};
  Seen s;
  s.status = sys::XamState().InputGetState(g, user, 1, kState);
  if (s.status) return s;
  s.packet = g.Load32(kState);
  s.pad.buttons = g.Load16(kState + 4);
  s.pad.left_trigger = g.Load8(kState + 6), s.pad.right_trigger = g.Load8(kState + 7);
  s.pad.thumb_lx = int16_t(g.Load16(kState + 8)), s.pad.thumb_ly = int16_t(g.Load16(kState + 10));
  s.pad.thumb_rx = int16_t(g.Load16(kState + 12)), s.pad.thumb_ry = int16_t(g.Load16(kState + 14));
  return s;
}
bool OthersNotConnected() {
  const sys::Guest g{g_memory.data()};
  for (uint32_t u = 1; u < 4; ++u) {
    if (Poll(u).status != kNotConnected) return false;
    if (sys::XamState().InputGetKeystroke(g, u, 1, kKeystroke) != kNotConnected) return false;
    if (sys::XamState().InputGetCapabilities(g, u, 1, kState) != kNotConnected) return false;
    if (sys::XamState().InputSetState(g, u, kVibration) != kNotConnected) return false;
  }
  return true;
}
uint32_t Vibrate(uint32_t user, uint16_t left, uint16_t right) {
  const sys::Guest g{g_memory.data()};
  g.Store16(kVibration, left), g.Store16(kVibration + 2, right);
  return sys::XamState().InputSetState(g, user, kVibration);
}
ControllerFamily Prompts() { return PlayerGlyph(0, XboxControl::kA).family; }
void PastDebounce() { std::this_thread::sleep_for(std::chrono::milliseconds(300)); }

void SettingTests() {
  bool known = false;
  CHECK(!OnePlayerSetting(known) && known);
  SetDefaultOnePlayer(true);
  CHECK(OnePlayerSetting(known) && known);
  CHECK(rex::cvar::SetFlagByName("any360_input_one_player", "off"));
  CHECK(!OnePlayerSetting(known) && known);
  rex::cvar::SetFlagByName("any360_input_one_player", "maybe");
  CHECK(OnePlayerSetting(known) && !known);
  SetDefaultOnePlayer(false);
  CHECK(!OnePlayerSetting(known) && !known);
  rex::cvar::SetFlagByName("any360_input_one_player", "on");
  CHECK(OnePlayerSetting(known) && known);
  rex::cvar::SetFlagByName("any360_input_one_player", "");
  CHECK(!OnePlayerSetting(known) && known && !SystemOptions{}.one_player);
}

// any360_frame_rate over the title's own rate.
void FrameRateTests() {
  bool known = false;
  for (int32_t title : {0, 30, 60}) {
    CHECK(FrameRateOver(-1, title, known) == title && known);
    for (int32_t setting : {0, 1, 30, 144, kMaxFrameRate}) CHECK(FrameRateOver(setting, title, known) == setting && known);
    for (int32_t setting : {-2, kMaxFrameRate + 1}) CHECK(FrameRateOver(setting, title, known) == title && !known);
  }
  for (int32_t blanks : {1, 2}) {
    CHECK(FrameRateVblankHz(-1, blanks) == 0.0);
    CHECK(FrameRateVblankHz(0, blanks) == 1000.0 * blanks);
    CHECK(FrameRateVblankHz(144, blanks) == 144.0 * blanks);
    CHECK(FrameRateVblankHz(kMaxFrameRate + 1, blanks) == 0.0);
  }
  CHECK(FrameRateVblankHz(144, 0) == 0.0);
  CHECK(!FrameRateDeclared() && FrameRate() == 0);
  SetDefaultFrameRate(30);
  CHECK(FrameRateDeclared() && FrameRate() == 30);
  CHECK(rex::cvar::SetFlagByName("any360_frame_rate", "0"));
  CHECK(FrameRate() == 0);
  rex::cvar::SetFlagByName("any360_frame_rate", "144");
  CHECK(FrameRate() == 144 && FrameRateVblankHz() == 0.0);
  SetDefaultFrameRate(30, 2);
  CHECK(FrameRateVblankHz() == 288.0);
  SetDefaultFrameRate(60);
  CHECK(FrameRateVblankHz() == 0.0);
  CHECK(FrameRate() == 144);
  rex::cvar::SetFlagByName("any360_frame_rate", "-1");
  CHECK(FrameRate() == 60);
  SetDefaultFrameRate(-5);
  CHECK(FrameRateDeclared() && FrameRate() == 0);
  SetDefaultFrameRate(kMaxFrameRate + 1);
  CHECK(FrameRate() == kMaxFrameRate);
  // The wait follows the setting, read at each frame.
  SetDefaultFrameRate(0);
  CHECK(WaitForFrame() == 0 && WaitForFrame() == 0);
  rex::cvar::SetFlagByName("any360_frame_rate", "50");
  WaitForFrame();
  CHECK(WaitForFrame() > 0);
  any360::sys::FixedSteps steps(60);
  CHECK(StepsDue(steps) == 1 && steps.totals().frames == 1);
  rex::cvar::SetFlagByName("any360_frame_rate", "0");
  CHECK(WaitForFrame() == 0);
  rex::cvar::SetFlagByName("any360_frame_rate", "-1");
}

}  // namespace

int main() {
  SettingTests();
  FrameRateTests();
  constexpr uint64_t kDeck = 1, kDualSense = 2, kSwitch = 3, kKeyboard = 9;
  constexpr uint16_t kA = 0x1000, kB = 0x2000, kX = 0x4000;
  rex::input::InputSystem input(nullptr);
  auto owned = std::make_unique<FakePads>();
  FakePads* fake = owned.get();
  fake->pads.reserve(32);
  input.AddDriver(std::move(owned));
  g_input = &input;
  std::vector<std::string> log;
  SetKeyboardPlayer(2);
  SetOnePlayer(true);
  InstallPlayers(&input, [&](const std::string& line) { log.push_back(line); });
  sys::XamHost& host = sys::XamState().host();
  host.controller_connected = &HostConnected;
  host.controller_state = &HostState;
  host.controller_family = &PlayerFamily;
  host.vibrate = &HostVibration;
  sys::XamState().SetInputStep(std::chrono::microseconds(0));

  // Nothing plugged in: nobody.
  CHECK(Poll().status == kNotConnected && OthersNotConnected());
  // The keyboard alone (the runtime always has a synthetic device), given to player 3: user 0 all the same.
  fake->Add(kKeyboard, "Keyboard and mouse", "", true);
  Seen s = Poll();
  const uint32_t first_packet = s.packet;
  CHECK(s.status == 0 && s.pad == sys::GamepadState{} && OthersNotConnected());
  CHECK(Prompts() == ControllerFamily::kKeyboardMouse && PlayerFamily(0) == ControllerFamily::kCount);
  // A pad only connected: its prompts and its profile at once. A second one only connected changes neither.
  fake->Add(kDeck, "Steam Deck", kDeckGuid);
  CHECK(Poll().status == 0 && Prompts() == ControllerFamily::kSteamDeck && PlayerFamily(0) == ControllerFamily::kSteamDeck);
  fake->Add(kDualSense, "DualSense", kDualSenseGuid);
  s = Poll();
  CHECK(Prompts() == ControllerFamily::kSteamDeck && PlayerFamily(0) == ControllerFamily::kSteamDeck);
  // Plugging pads in moves no packet number; polls of the same state neither.
  CHECK(s.packet == first_packet && Poll().packet == first_packet && OthersNotConnected());
  for (uint32_t u = 1; u < 4; ++u) CHECK(PlayerFamily(u) == ControllerFamily::kCount);

  // Both held: buttons OR, the stronger trigger, each axis the stronger stick.
  auto& deck = fake->Find(kDeck)->pad;
  auto& sense = fake->Find(kDualSense)->pad;
  deck.buttons = kA, deck.left_trigger = 100, deck.thumb_lx = 10000, deck.thumb_ly = -32768, deck.thumb_rx = 5;
  sense.buttons = kB, sense.left_trigger = 50, sense.right_trigger = 200, sense.thumb_lx = -20000, sense.thumb_ly = 300;
  s = Poll();
  CHECK(s.status == 0 && s.packet == first_packet + 1);
  CHECK(s.pad.buttons == (kA | kB) && s.pad.left_trigger == 100 && s.pad.right_trigger == 200);
  CHECK(s.pad.thumb_lx == -20000 && s.pad.thumb_ly == -32768 && s.pad.thumb_rx == 5 && s.pad.thumb_ry == 0);
  CHECK(PlayerFamily(0) == ControllerFamily::kSteamDeck);  // pressed together: the one in use stays
  deck = {}, sense = {};
  CHECK(Poll().pad == sys::GamepadState{} && OthersNotConnected());

  // The pad pressed last is the one in use: its profile at once, its prompts after the debounce. A pad let go, or a
  // drifting stick, takes nothing over.
  sense.buttons = kB;
  s = Poll();
  CHECK(s.pad.buttons == kB && PlayerFamily(0) == ControllerFamily::kPs5 && Prompts() == ControllerFamily::kSteamDeck);
  PastDebounce();
  CHECK(Poll().status == 0 && Prompts() == ControllerFamily::kPs5);
  deck.buttons = kA;
  CHECK(Poll().pad.buttons == (kA | kB) && PlayerFamily(0) == ControllerFamily::kSteamDeck);
  sense.buttons = kB | kX;
  CHECK(Poll().pad.buttons == (kA | kB | kX) && PlayerFamily(0) == ControllerFamily::kPs5);
  deck.buttons = 0, deck.thumb_lx = 6000;
  s = Poll();
  CHECK(s.pad.buttons == (kB | kX) && s.pad.thumb_lx == 6000 && PlayerFamily(0) == ControllerFamily::kPs5);
  PastDebounce();
  CHECK(Poll().status == 0 && Prompts() == ControllerFamily::kPs5);
  deck = {}, sense = {};
  Poll();

  // Vibration: every pad, the stop too; the other users reach none.
  CHECK(Vibrate(0, 0x1234, 0xFFFF) == 0);
  for (const uint64_t id : {kDeck, kDualSense}) CHECK(fake->Find(id)->left_motor == 0x1234 && fake->Find(id)->right_motor == 0xFFFF);
  CHECK(Vibrate(1, 1, 1) == kNotConnected && fake->Find(kDualSense)->left_motor == 0x1234);
  CHECK(Vibrate(0, 0, 0) == 0);
  for (const uint64_t id : {kDeck, kDualSense}) CHECK(fake->Find(id)->left_motor == 0 && fake->Find(id)->vibrations == 2);

  // The keyboard: its key on user 0, the prompts on the keyboard after the debounce, the profile still the pad's.
  fake->Press(kKeyboard, kX);
  CHECK(Poll().pad.buttons == kX && PlayerFamily(0) == ControllerFamily::kPs5);
  PastDebounce();
  CHECK(Poll().status == 0 && Prompts() == ControllerFamily::kKeyboardMouse);
  fake->Press(kKeyboard, 0);
  Poll();
  // A poll (connected, then the state) reads each pad alone once more, the keyboard never: a read of the runtime's
  // keyboard driver takes the mouse's motion.
  for (FakePad& p : fake->pads) p.reads = 0;
  Poll();
  CHECK(fake->Find(kKeyboard)->reads == 2 && fake->Find(kDeck)->reads == 3 && fake->Find(kDualSense)->reads == 3);
  // Back on a pad, its press arriving between the merged read and the pad's own: the pad's, never the keyboard's.
  sense.buttons = kA;
  ObservePlayer(&input, 0, sys::GamepadState{});
  CHECK(PlayerFamily(0) == ControllerFamily::kPs5 && Poll().pad.buttons == kA);
  PastDebounce();
  CHECK(Poll().status == 0 && Prompts() == ControllerFamily::kPs5);

  // The pad in use unplugged while another is held (the keyboard used in between): user 0 never disconnected, the other
  // pad's state, prompts and profile at once, the packet number moved by one.
  deck.buttons = kB;
  Poll();
  CHECK(PlayerFamily(0) == ControllerFamily::kSteamDeck);
  fake->Press(kKeyboard, kX);
  Poll();
  PastDebounce();
  s = Poll();
  CHECK(s.pad.buttons == (kA | kB | kX) && Prompts() == ControllerFamily::kKeyboardMouse);
  fake->Press(kKeyboard, 0);
  const uint32_t before_unplug = Poll().packet;
  fake->Remove(kDeck);
  s = Poll();
  CHECK(s.status == 0 && s.pad.buttons == kA && s.packet == before_unplug + 1);
  CHECK(PlayerFamily(0) == ControllerFamily::kPs5 && Prompts() == ControllerFamily::kPs5 && OthersNotConnected());
  PastDebounce();
  CHECK(Poll().packet == before_unplug + 1 && Prompts() == ControllerFamily::kPs5);

  // The pad in use unplugged with another only connected and the keyboard never touched since it was plugged in: the
  // other pad's prompts, not the keyboard's.
  fake->Press(kDualSense, 0);
  Poll();
  fake->Remove(kKeyboard);
  Poll();
  fake->Add(kKeyboard, "Keyboard and mouse", "", true);
  fake->Add(kSwitch, "Pro Controller", kSwitchProGuid);
  Poll();
  CHECK(PlayerFamily(0) == ControllerFamily::kPs5 && Prompts() == ControllerFamily::kPs5);
  fake->Remove(kDualSense);
  s = Poll();
  CHECK(s.status == 0 && PlayerFamily(0) == ControllerFamily::kSwitch && Prompts() == ControllerFamily::kSwitch);

  // Seven pads: the last one plays, vibrates and shows its prompts like the first; the other users stay without one.
  for (uint64_t id = 20; id < 26; ++id) fake->Add(id, "Steam Controller", kSteamControllerGuid);
  Poll();
  CHECK(PlayerFamily(0) == ControllerFamily::kSwitch);
  const uint32_t before_seventh = Poll().packet;
  fake->Press(25, kX);
  s = Poll();
  CHECK(s.pad.buttons == kX && s.packet == before_seventh + 1 && PlayerFamily(0) == ControllerFamily::kSteamController);
  CHECK(OthersNotConnected() && Vibrate(0, 7, 9) == 0 && fake->Find(25)->left_motor == 7 && fake->Find(kSwitch)->right_motor == 9);
  PastDebounce();
  CHECK(Poll().status == 0 && Prompts() == ControllerFamily::kSteamController);
  // A keystroke of the seventh pad, asked for any user: user 0's.
  {
    const sys::Guest g{g_memory.data()};
    bool found = false;
    for (int i = 0; i < 1000 && sys::XamState().InputGetKeystroke(g, 0xFF, 1, kKeystroke) == 0; ++i) {
      CHECK(g.Load8(kKeystroke + 6) == 0);
      found |= g.Load16(kKeystroke) == 0x5802;  // VK_PAD_X
    }
    CHECK(found);
  }
  fake->Press(25, 0);
  // Unplugged one by one: user 0 stays connected, nobody becomes player 2.
  for (uint64_t id = 20; id < 26; ++id) {
    fake->Remove(id);
    CHECK(Poll().status == 0 && OthersNotConnected());
  }
  CHECK(PlayerFamily(0) == ControllerFamily::kSwitch);

  // Two families with bindings of their own: the pad in use's.
  const sys::InputBindings bindings = sys::InputBindings::Parse(
      R"({"version":1,"profiles":{"playstation":{"xbox:a":["east"],"xbox:b":["south"]}}})");
  sys::XamState().SetInputBindings(bindings);
  SetPlayerBindings(bindings);
  fake->Add(30, "DualSense", kDualSenseGuid);
  Poll();
  fake->Press(30, kA);
  CHECK(Poll().pad.buttons == kB);
  fake->Press(30, 0);
  Poll();
  fake->Press(kSwitch, kA);
  CHECK(Poll().pad.buttons == kA);
  fake->Press(kSwitch, 0);
  Poll();

  // One pad and nothing else: the merged state is the pad, not read again.
  fake->Remove(30);
  fake->Remove(kKeyboard);
  Poll();
  fake->Find(kSwitch)->reads = 0;
  fake->Press(kSwitch, kX);
  CHECK(Poll().pad.buttons == kX && fake->Find(kSwitch)->reads == 2);
  // The last pad gone: nobody; plugged back: user 0 again, its packet numbers going on.
  const uint32_t last_packet = Poll().packet;
  fake->Remove(kSwitch);
  CHECK(Poll().status == kNotConnected && OthersNotConnected());
  fake->Add(kSwitch, "Pro Controller", kSwitchProGuid);
  s = Poll();
  CHECK(s.status == 0 && s.pad == sys::GamepadState{} && s.packet == last_packet + 1);
  // Asked for once the players are installed: too late, nothing changes.
  SetOnePlayer(false);
  fake->Add(31, "DualSense", kDualSenseGuid);
  CHECK(Poll().status == 0 && OthersNotConnected());

  host = {};
  for (const std::string& line : log) std::printf("host_one_player_tests: %s\n", line.c_str());
  std::printf("host_one_player_tests: %d checks, %d failing checks\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
