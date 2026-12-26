// The input path's cost for one poll of the title (XamInputGetState on user 0) over the reference runtime's own
// InputSystem and a driver of fake devices: time, and host memory on this side of the runtime's DLL. The fake driver
// costs next to nothing, so the figures are the assignment's, the merge's and any360::sys's, not SDL's.
//   host_players_bench several|one <pads> [rounds]
// "several": one pad a player (the default); "one": every pad on user 0 (players.h, SetOnePlayer), refused by a build
// without it, so that the same file times the tree before it. A synthetic keyboard device is always there.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "any360/host/players.h"
#include "any360/host/settings.h"
#include "any360/sys/alloc_meter.h"
#include "any360/sys/guest.h"
#include "any360/sys/xam.h"
#include "fake_pads.h"

#include <rex/input/input_system.h>

using namespace any360;
using namespace any360::host::rexglue;

namespace {

rex::input::InputSystem* g_input = nullptr;

bool HostConnected(uint32_t user) {
  rex::input::X_INPUT_STATE s{};
  return g_input->GetState(user, &s) == 0;
}
bool HostState(uint32_t user, sys::GamepadState& pad) {
  rex::input::X_INPUT_STATE s{};
  if (g_input->GetState(user, &s) != 0) return false;
  pad.buttons = s.gamepad.buttons;
  pad.thumb_lx = s.gamepad.thumb_lx;
  ObservePlayer(g_input, user, pad);
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  const bool one = argc > 1 && !std::strcmp(argv[1], "one");
  const int pads = argc > 2 ? std::atoi(argv[2]) : 0, rounds = argc > 3 ? std::atoi(argv[3]) : 9;
  if (argc < 3 || (!one && std::strcmp(argv[1], "several")) || pads < 0 || pads > 8 || rounds < 1) {
    std::printf("usage: host_players_bench several|one <pads 0-8> [rounds]\n");
    return 2;
  }
  if (one) {
#ifdef ANY360_REXGLUE_ONE_PLAYER
    SetOnePlayer(true);
#else
    std::printf("host_players_bench: this build has no one-player option\n");
    return 2;
#endif
  }
  rex::input::InputSystem input(nullptr);
  auto owned = std::make_unique<tests::FakePads>();
  tests::FakePads* fake = owned.get();
  input.AddDriver(std::move(owned));
  g_input = &input;
  for (int i = 0; i < pads; ++i) fake->Add(uint64_t(i + 1), "DualSense", tests::kDualSenseGuid);
  fake->Add(100, "Keyboard and mouse", "", true);
  InstallPlayers(&input, nullptr);
  sys::XamHost& host = sys::XamState().host();
  host.controller_connected = &HostConnected;
  host.controller_state = &HostState;
  host.controller_family = &PlayerFamily;
  std::vector<uint8_t> memory(0x1000);
  const sys::Guest g{memory.data()};
  constexpr int kPolls = 20000;
  std::vector<double> ns;
  ns.reserve(size_t(rounds));
  sys::AllocCounts spent{};
  uint32_t failed = 0;
  for (int r = 0; r < rounds; ++r) {
    const sys::AllocCounts before = sys::ThreadAllocations();
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kPolls; ++i) {
      fake->pads[0].pad.thumb_lx = int16_t(i * 7);
      failed += sys::XamState().InputGetState(g, 0, 1, 0x100) != 0;
    }
    ns.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kPolls);
    spent = sys::ThreadAllocations() - before;
  }
  std::sort(ns.begin(), ns.end());
  std::printf("| XamInputGetState, %s, %d pads and the keyboard | %.1f ns median (%.1f to %.1f, %d rounds of %d) | %.1f bytes | "
              "%.2f allocations |\n", one ? "one player" : "several players", pads, ns[ns.size() / 2], ns.front(), ns.back(), rounds,
              kPolls, double(spent.bytes) / kPolls, double(spent.count) / kPolls);
  host = {};
  return failed ? 1 : 0;
}
