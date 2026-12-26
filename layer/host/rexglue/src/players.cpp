#include "any360/host/players.h"
#include "any360/host/pointer_lock.h"

// The runtime's device assignment hook (ReXGlue 0.10). A title on an older runtime (The Simpsons Game's 0.8) has none:
// there the runtime keeps its own order of devices and players, and the glyphs follow the default family.
#if __has_include(<rex/input/device_assignment.h>)
#include <rex/input/device_assignment.h>
#define ANY360_DEVICE_ASSIGNMENT 1
#else
#define ANY360_DEVICE_ASSIGNMENT 0
#endif
#include <rex/input/input_system.h>
#include <rex/runtime.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#include "any360/sys/input_players.h"

namespace any360::host::rexglue {

namespace {

using sys::ControllerFamily;
using Clock = std::chrono::steady_clock;

#if ANY360_DEVICE_ASSIGNMENT
using DeviceId = rex::input::DeviceId;
#else
using DeviceId = uint64_t;
#endif

struct Known {
  DeviceId id;
  uint32_t local;          // the device's number for PlayerSlots and the glyph query
  bool keyboard;           // a synthetic device: the keyboard and mouse (or the runtime's stand-in)
  ControllerFamily family;
  std::string name;
  std::string guid;
  // One player: the pad's state when last read, and when it last gave real input (an order, not a time; 0: never).
  sys::GamepadState seen{};
  uint64_t used = 0;
};

// Everything below is guarded by g_players. The runtime calls the assignment from inside its GetState, which the host
// calls holding LockHostInput; ObservePlayer never holds g_players across a GetState.
std::mutex g_players;
bool g_installed = false;
std::function<void(const std::string&)> g_log;
std::vector<Known> g_known;
[[maybe_unused]] uint32_t g_next_local = 1;  // unused without the device hook
sys::PlayerSlots g_slots;
sys::GlyphQuery g_glyphs;
struct UserSeen {
  sys::GamepadState merged{}, pad{};
  ControllerFamily shown = ControllerFamily::kCount;
};
std::array<UserSeen, sys::PlayerSlots::kUsers> g_seen{};
// While set, the user's devices are its pad alone (ObservePlayer reading the pad apart from the keyboard).
uint32_t g_solo_user = sys::PlayerSlots::kNone;
// One player (PlayerSlots::set_one_player): while set, user 0's devices are this pad alone.
uint32_t g_solo_pad = sys::PlayerSlots::kNone;
// One player: the pad in use (the last one pressed, else the first connected), the keyboard once it was used, what the
// merged state last held that no pad did, and the count of pad uses.
uint32_t g_pad_in_use = sys::PlayerSlots::kNone;
uint32_t g_keyboard_used = sys::PlayerSlots::kNone;
sys::GamepadState g_keyboard_seen{};
uint64_t g_uses = 0;
// One player: the pads read apart by ObservePlayer; guarded by LockHostInput.
std::vector<std::pair<uint32_t, sys::GamepadState>> g_pads_read;

void Log(const std::string& line) {
  if (g_log) g_log(line);
}

Known* FindLocal(uint32_t local) {
  for (Known& k : g_known)
    if (k.local == local) return &k;
  return nullptr;
}

// A pad's identity across connections: its GUID, and which of the pads sharing it (in connection order).
[[maybe_unused]] uint64_t Identity(const std::string& guid, size_t same_before) {
  uint64_t h = 1469598103934665603ull;  // FNV-1a
  for (unsigned char c : guid) h = (h ^ c) * 1099511628211ull;
  return h ^ (uint64_t(same_before) << 56);
}

std::string PlayerName(uint32_t user) { return "player " + std::to_string(user + 1); }

bool Held(const sys::GamepadState& pad) { return sys::IsRealInput(sys::GamepadState{}, pad); }

// One player, after devices came or left (g_players held): the pad in use, when it left, is replaced by the one held,
// else the last one used, else the first connected. The prompts show it unless the keyboard was used and the new pad is
// not held (the glyph query's own choice then stays).
[[maybe_unused]] void FollowPads() {
  const Known* pad = FindLocal(g_pad_in_use);
  bool held = false;
  if (!pad) {
    for (const Known& k : g_known) {
      if (k.keyboard) continue;
      if (!pad || std::pair(Held(k.seen), k.used) > std::pair(Held(pad->seen), pad->used)) pad = &k;
    }
    held = pad && Held(pad->seen);
  }
  g_pad_in_use = pad ? pad->local : sys::PlayerSlots::kNone;
  if (pad && (held || g_keyboard_used == sys::PlayerSlots::kNone)) g_glyphs.user(0).Prefer(pad->local);
}

#if ANY360_DEVICE_ASSIGNMENT
class PlayerAssignment final : public rex::input::DeviceAssignment {
 public:
  void OnDevicesChanged(const std::vector<rex::input::DeviceInfo>& devices) override {
    std::lock_guard lock(g_players);
    // Gone.
    for (size_t i = 0; i < g_known.size();) {
      const Known k = g_known[i];
      const bool present = std::any_of(devices.begin(), devices.end(), [&](const auto& d) { return d.id == k.id; });
      if (present) {
        ++i;
        continue;
      }
      const uint32_t user = g_slots.UserOf(k.local);
      if (user != sys::PlayerSlots::kNone) g_glyphs.user(user).Disconnected(k.local);
      const uint32_t placed = g_slots.Disconnected(k.local);
      if (g_keyboard_used == k.local) g_keyboard_used = sys::PlayerSlots::kNone;
      g_known.erase(g_known.begin() + i);
      Log(k.name + " left" + (user != sys::PlayerSlots::kNone ? " (" + PlayerName(user) + ")" : std::string()));
      if (placed != sys::PlayerSlots::kNone) {
        if (const Known* w = FindLocal(placed)) {
          const uint32_t u = g_slots.UserOf(placed);
          g_glyphs.user(u).Connected(placed, w->family);
          Log(w->name + " is now " + PlayerName(u));
        }
      }
    }
    // New, in the runtime's order.
    for (const rex::input::DeviceInfo& d : devices) {
      if (std::any_of(g_known.begin(), g_known.end(), [&](const Known& k) { return k.id == d.id; })) continue;
      Known k{d.id, g_next_local++, d.synthetic, ControllerFamily::kKeyboardMouse, d.name, d.guid};
      uint32_t user;
      std::string how;
      if (k.keyboard) {
        user = g_slots.ConnectKeyboard(k.local);
        how = "keyboard and mouse";
      } else {
        const sys::PadDescription desc = sys::DescribePad(d.guid, d.name);
        k.family = sys::FamilyOf(desc);
        size_t same = 0;
        for (const Known& other : g_known)
          if (!other.keyboard && other.guid == d.guid) ++same;
        user = g_slots.ConnectPad(k.local, Identity(d.guid, same));
        char ids[32];
        std::snprintf(ids, sizeof ids, "%04X:%04X", desc.vendor, desc.product);
        how = std::string(sys::Name(k.family)) + ", " + ids + ", GUID " + d.guid;
      }
      g_known.push_back(k);
      if (user != sys::PlayerSlots::kNone) g_glyphs.user(user).Connected(k.local, k.family);
      Log(k.name + " (" + how + ") " + (user != sys::PlayerSlots::kNone ? "is " + PlayerName(user) : "waits for a free player"));
    }
    if (g_slots.one_player()) FollowPads();
  }

  void DevicesForUser(uint32_t user, std::vector<rex::input::DeviceId>& out) const override {
    std::lock_guard lock(g_players);
    out.clear();
    if (user >= sys::PlayerSlots::kUsers) return;
    if (g_slots.one_player()) {
      if (user != 0) return;
      const bool solo = g_solo_pad != sys::PlayerSlots::kNone;
      for (const Known& k : g_known)
        if (!k.keyboard && (!solo || k.local == g_solo_pad)) out.push_back(k.id);
      if (solo) return;
      for (const Known& k : g_known)
        if (k.keyboard) out.push_back(k.id);
      return;
    }
    if (const Known* pad = FindLocal(g_slots.PadIn(user))) out.push_back(pad->id);
    if (g_solo_user == user) return;
    if (user == g_slots.keyboard_user())
      for (const Known& k : g_known)
        if (k.keyboard) out.push_back(k.id);
  }
};
#endif

sys::GamepadState FromX(const rex::input::X_INPUT_STATE& s) {
  sys::GamepadState pad;
  pad.buttons = s.gamepad.buttons;
  pad.left_trigger = s.gamepad.left_trigger;
  pad.right_trigger = s.gamepad.right_trigger;
  pad.thumb_lx = s.gamepad.thumb_lx;
  pad.thumb_ly = s.gamepad.thumb_ly;
  pad.thumb_rx = s.gamepad.thumb_rx;
  pad.thumb_ry = s.gamepad.thumb_ry;
  return pad;
}

// `user`'s state through the assignment while `solo` (g_solo_user or g_solo_pad) is `value`; neutral when it cannot be
// read.
sys::GamepadState ReadSolo(rex::input::InputSystem* input, uint32_t user, uint32_t& solo, uint32_t value) {
  {
    std::lock_guard lock(g_players);
    solo = value;
  }
  rex::input::X_INPUT_STATE alone{};
  const bool read = input->GetState(user, &alone) == 0;
  std::lock_guard lock(g_players);
  solo = sys::PlayerSlots::kNone;
  return read ? FromX(alone) : sys::GamepadState{};
}

// The family `user`'s prompts show now, a change logged (g_players held).
void NoteShown(uint32_t user, Clock::time_point now) {
  UserSeen& seen = g_seen[user];
  const ControllerFamily shown = g_glyphs.user(user).Shown(now);
  if (shown == seen.shown) return;
  if (seen.shown != ControllerFamily::kCount) Log(PlayerName(user) + "'s prompts now " + std::string(sys::Name(shown)));
  seen.shown = shown;
}

// ObservePlayer with one player: each pad read apart (a lone pad with no keyboard is the merged state itself). A pad is
// used when it is pressed, not when it is let go; the keyboard, never read apart, when the merged state holds something
// new that no pad held at this read or the one before.
void ObserveOnePlayer(rex::input::InputSystem* input, const sys::GamepadState& merged) {
  uint32_t keyboard = sys::PlayerSlots::kNone;
  {
    std::lock_guard lock(g_players);
    g_pads_read.clear();
    for (const Known& k : g_known) {
      if (!k.keyboard) {
        g_pads_read.emplace_back(k.local, sys::GamepadState{});
      } else if (keyboard == sys::PlayerSlots::kNone) {
        keyboard = k.local;
      }
    }
  }
  const bool lone = g_pads_read.size() == 1 && keyboard == sys::PlayerSlots::kNone;
  for (auto& [local, pad] : g_pads_read) {
    if (lone) {
      pad = merged;
    } else if (input) {
      pad = ReadSolo(input, 0, g_solo_pad, local);
    }
    PadPolled(rex::Runtime::instance(), pad);
  }
  const auto now = Clock::now();
  std::lock_guard lock(g_players);
  sys::GamepadState rest = merged;
  uint32_t pressed = sys::PlayerSlots::kNone;
  bool all_there = true;
  for (const auto& [local, pad] : g_pads_read) {
    Known* k = FindLocal(local);
    if (!k) {
      all_there = false;
      continue;
    }
    rest = sys::WithoutPad(sys::WithoutPad(rest, k->seen), pad);
    if (Held(pad) && sys::IsRealInput(k->seen, pad)) {
      k->used = ++g_uses;
      if (pressed == sys::PlayerSlots::kNone || pressed != g_pad_in_use) pressed = local;
    }
    k->seen = pad;
  }
  if (pressed != sys::PlayerSlots::kNone) {
    g_pad_in_use = pressed;
    g_glyphs.user(0).Input(pressed, now);
  } else if (all_there && keyboard != sys::PlayerSlots::kNone && Held(rest) && sys::IsRealInput(g_keyboard_seen, rest)) {
    g_keyboard_used = keyboard;
    g_glyphs.user(0).Input(keyboard, now);
  }
  if (all_there) g_keyboard_seen = rest;
  NoteShown(0, now);
}

}  // namespace

void SetOnePlayer(bool on) {
  std::lock_guard lock(g_players);
  if (!g_installed) g_slots.set_one_player(on);
}

void InstallPlayers(rex::input::InputSystem* input, std::function<void(const std::string&)> log) {
  {
    std::lock_guard lock(g_players);
    if (g_installed || !input) return;
    g_installed = true;
    g_log = std::move(log);
  }
#if ANY360_DEVICE_ASSIGNMENT
  {
    std::lock_guard lock(g_players);
    if (g_slots.one_player()) Log("one player: every pad and the keyboard are player 1");
  }
  input->SetDeviceAssignment(std::make_unique<PlayerAssignment>());
#else
  std::lock_guard lock(g_players);
  g_slots.set_one_player(false);
  Log("Any360: the runtime has no device assignment hook: its own order of players stays");
#endif
}

bool PlayersInstalled() {
  std::lock_guard lock(g_players);
  return g_installed;
}

void ObservePlayer(rex::input::InputSystem* input, uint32_t user, const sys::GamepadState& merged) {
  if (user >= sys::PlayerSlots::kUsers) return;
  uint32_t pad_local, keyboard_local = sys::PlayerSlots::kNone;
  bool one_player;
  {
    std::lock_guard lock(g_players);
    if (!g_installed) return;
    one_player = g_slots.one_player();
    pad_local = g_slots.PadIn(user);
    if (user == g_slots.keyboard_user())
      for (const Known& k : g_known)
        if (k.keyboard) keyboard_local = k.local;
  }
  if (one_player) {
    if (user == 0) ObserveOnePlayer(input, merged);
    return;
  }
  const bool both = pad_local != sys::PlayerSlots::kNone && keyboard_local != sys::PlayerSlots::kNone;
  // The pad alone, when the keyboard shares the user: its own changes tell which device the player used.
  sys::GamepadState pad = merged;
  if (both && input) pad = ReadSolo(input, user, g_solo_user, user);
  // Without the device hook the pads are not known apart: the user's merged state stands for its pad.
  if (pad_local != sys::PlayerSlots::kNone || !ANY360_DEVICE_ASSIGNMENT) PadPolled(rex::Runtime::instance(), pad);
  const auto now = Clock::now();
  std::lock_guard lock(g_players);
  UserSeen& seen = g_seen[user];
  const bool pad_real = pad_local != sys::PlayerSlots::kNone && sys::IsRealInput(seen.pad, pad);
  const bool merged_real = sys::IsRealInput(seen.merged, merged);
  if (pad_real) {
    g_glyphs.user(user).Input(pad_local, now);
  } else if (merged_real) {
    const uint32_t device = keyboard_local != sys::PlayerSlots::kNone ? keyboard_local : pad_local;
    if (device != sys::PlayerSlots::kNone) g_glyphs.user(user).Input(device, now);
  }
  seen.pad = pad;
  seen.merged = merged;
  NoteShown(user, now);
}

ControllerFamily PlayerFamily(uint32_t user) {
  std::lock_guard lock(g_players);
  if (!g_installed) return ControllerFamily::kCount;
  const Known* pad = FindLocal(!g_slots.one_player() ? g_slots.PadIn(user) : user == 0 ? g_pad_in_use : sys::PlayerSlots::kNone);
  return pad ? pad->family : ControllerFamily::kCount;
}

sys::Glyph PlayerGlyph(uint32_t user, sys::XboxControl control) {
  std::lock_guard lock(g_players);
  return g_glyphs.For(user, control, Clock::now());
}

uint32_t PlayerGlyphGeneration() {
  std::lock_guard lock(g_players);
  return g_glyphs.Generation(Clock::now());
}

void SetKeyboardPlayer(uint32_t user) {
  std::lock_guard lock(g_players);
  g_slots.set_keyboard_user(user);
}

void ForcePlayerGlyphs(ControllerFamily family) {
  std::lock_guard lock(g_players);
  for (uint32_t u = 0; u < sys::GlyphQuery::kUsers; ++u) g_glyphs.user(u).Force(family);
}

void SetPlayerBindings(const sys::InputBindings& bindings) {
  std::lock_guard lock(g_players);
  g_glyphs.SetBindings(bindings);
}

}  // namespace any360::host::rexglue
