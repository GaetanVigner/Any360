// A driver of fake devices for the reference runtime's InputSystem: each device's state set by the test, its reads and
// its vibration kept.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include <rex/input/input_driver.h>

namespace any360::tests {

struct FakePad {
  rex::input::DeviceInfo info;
  rex::input::X_INPUT_GAMEPAD pad{};
  uint32_t reads = 0;                   // GetDeviceState calls
  uint32_t vibrations = 0;              // SetDeviceVibration calls, and the last one's motors
  uint16_t left_motor = 0, right_motor = 0;
};

class FakePads final : public rex::input::InputDriver {
 public:
  FakePads() : InputDriver(nullptr, 0) {}
  rex::X_STATUS Setup() override { return 0; }
  void EnumerateDevices(std::vector<rex::input::DeviceInfo>& out) override {
    for (const FakePad& p : pads) out.push_back(p.info);
  }
  rex::X_RESULT GetDeviceState(rex::input::DeviceId id, rex::input::X_INPUT_STATE* out) override {
    FakePad* p = Find(uint64_t(id));
    if (!p) return kNotConnected;
    ++p->reads;
    if (out) {
      *out = {};
      out->gamepad = p->pad;
    }
    return 0;
  }
  rex::X_RESULT GetDeviceCapabilities(rex::input::DeviceId, uint32_t, rex::input::X_INPUT_CAPABILITIES*) override { return 0; }
  rex::X_RESULT SetDeviceVibration(rex::input::DeviceId id, rex::input::X_INPUT_VIBRATION* v) override {
    FakePad* p = Find(uint64_t(id));
    if (!p) return kNotConnected;
    ++p->vibrations;
    p->left_motor = v->left_motor_speed;
    p->right_motor = v->right_motor_speed;
    return 0;
  }
  rex::X_RESULT GetDeviceKeystroke(rex::input::DeviceId, uint32_t, rex::input::X_INPUT_KEYSTROKE*) override { return 0x10D2; }

  void Add(uint64_t id, const char* name, const char* guid, bool synthetic = false) {
    FakePad p;
    p.info.id = rex::input::DeviceId(id);
    p.info.name = name;
    p.info.guid = guid;
    p.info.synthetic = synthetic;
    pads.push_back(p);
  }
  void Remove(uint64_t id) {
    std::erase_if(pads, [&](const FakePad& p) { return uint64_t(p.info.id) == id; });
  }
  FakePad* Find(uint64_t id) {
    for (FakePad& p : pads)
      if (uint64_t(p.info.id) == id) return &p;
    return nullptr;
  }
  void Press(uint64_t id, uint16_t buttons) { Find(id)->pad.buttons = buttons; }

  static constexpr rex::X_RESULT kNotConnected = 0x48F;
  std::vector<FakePad> pads;
};

// SDL GUIDs (USB, vendor and product).
inline constexpr const char* kDeckGuid = "03000000de2800000512000000000000";
inline constexpr const char* kSteamControllerGuid = "03000000de2800004211000000000000";
inline constexpr const char* kDualSenseGuid = "030000004c050000e60c000000000000";
inline constexpr const char* kSwitchProGuid = "030000007e0500000920000000000000";

}  // namespace any360::tests
