// A bound on the run of a translated or recompiled function on made-up data: the generated headers pass
// ANY360_CPU_STEP() at each function's entry and each label, and ANY360_CPU_ENTER() at each entry; a run that passes
// more steps than its budget, or nests calls deeper than kMaxDepth, stops there. Both versions of a function pass the
// same steps and calls; a trap the code cannot continue from (ANY360_CPU_UNREACHABLE()) stops the run the same way.
// The translated header also passes ANY360_CPU_BLOCK(n) at the start of each of its blocks,
// which marks block n reached in g_blocks. Each call's frame is on g_frames (cpu_hooks.h) while it runs, so that a
// longjmp can tell a live setjmp from one whose function has returned.
#pragma once

#include <cstdint>

#include "cpu_hooks.h"

namespace any360::cpu::test {

struct OutOfSteps {};
inline uint64_t g_steps_left = 0;
constexpr int kMaxDepth = 256;

struct Depth {
  Depth() : serial(++g_frame_serial) {
    if (g_frames.size() >= size_t(kMaxDepth)) throw OutOfSteps{};
    g_frames.push_back(serial);
  }
  ~Depth() {
    if (!g_frames.empty() && g_frames.back() == serial) g_frames.pop_back();
  }
  const uint64_t serial;
  Depth(const Depth&) = delete;
  Depth& operator=(const Depth&) = delete;
};

template <typename F>
bool RunWithin(uint64_t steps, F&& f) {
  g_steps_left = steps;
  g_frames.clear();
  try {
    f();
    return true;
  } catch (const OutOfSteps&) {
    return false;
  } catch (const NoJumpTarget&) {
    return false;
  }
}

}  // namespace any360::cpu::test

#define ANY360_CPU_STEP()                                                                          \
  do {                                                                                             \
    if (--any360::cpu::test::g_steps_left == 0) throw any360::cpu::test::OutOfSteps{};             \
  } while (0)

#define ANY360_CPU_ENTER() const ::any360::cpu::test::Depth any360_cpu_depth

#define ANY360_CPU_UNREACHABLE() throw ::any360::cpu::test::OutOfSteps{}

namespace any360::cpu::test {

constexpr uint32_t kMaxBlocks = 1u << 17;
inline uint8_t g_blocks[kMaxBlocks];

}  // namespace any360::cpu::test

#define ANY360_CPU_BLOCK(n) (::any360::cpu::test::g_blocks[n] = 1)
