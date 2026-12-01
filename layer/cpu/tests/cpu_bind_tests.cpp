// A bind list run as a title runs it: every other function of the end-to-end set (tools/cpu_e2e.py) bound to its
// translation, whose calls to a function of the list stay in the translations and whose calls to any other function
// go to that function's reference (the title's own recompiled function), against the reference alone, from the same
// register states on two guest spaces that start with the same memory. Every register, every byte either version
// touched and every runtime hook's call in order must match, and a run that stops at its bound must stop at the same
// point in both.
//
//   cpu_bind_tests [states]
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>

#include "cpu_e2e_steps.h"
#include "cpu_e2e_bind_table.h"
#include "cpu_test.h"

using namespace any360::cpu::test;
namespace bind = any360::cpu::e2e_bind;

constexpr uint64_t kSteps = 1 << 14;

int main(int argc, char** argv) {
  const uint32_t states = argc > 1 ? uint32_t(std::stoul(argv[1])) : 64;
  Space bound_space(11), reference_space(11);
  const Memory bound_memory{bound_space.base()}, reference_memory{reference_space.base()};
  std::set<uint32_t> failed;
  int printed = 0;
  uint64_t runs = 0, stopped = 0, instructions = 0;
  for (const bind::Pair& pair : bind::kPairs) {
    for (uint32_t s = 0; s < states; ++s) {
      const Ctx input = RandomState(pair.address ^ (s * 0x01000193u));
      Ctx bound = input, reference = input;
      bool bound_ends = false, reference_ends = false;
      ResetHooks(pair.address ^ s);
      RunFrom([&](Ctx& c) { bound_ends = RunWithin(kSteps, [&] { pair.translated(c, bound_memory); }); }, bound);
      const uint64_t bound_hooks = g_hook_trace;
      ResetHooks(pair.address ^ s);
      RunFrom([&](Ctx& c) { reference_ends = RunWithin(kSteps, [&] { pair.reference(c, reference_memory); }); },
              reference);
      const std::string registers = Differences(bound, reference);
      uint32_t where = 0;
      const bool memory = MemoryDiffers(bound_space, reference_space, &where);
      const bool hooks = bound_hooks != g_hook_trace;
      if (!registers.empty() || memory || hooks || bound_ends != reference_ends) {
        failed.insert(pair.address);
        if (printed++ < 40) {
          std::printf("FAILED sub_%08X state %u:%s%s%s%s\n", pair.address, s, registers.c_str(),
                      memory ? (" memory at " + std::to_string(where)).c_str() : "", hooks ? " runtime hooks" : "",
                      bound_ends != reference_ends ? " one version reached its bound" : "");
        }
      }
      stopped += !reference_ends;
      bound_space.Reset();
      reference_space.Reset();
      ++runs;
    }
    instructions += pair.instructions;
  }
  const size_t pairs = sizeof bind::kPairs / sizeof bind::kPairs[0];
  std::printf("cpu_bind_tests: %s, %zu bound functions (%llu instructions), %llu runs (%llu stopped at %llu steps), "
              "%llu indirect calls, %llu import calls: %s\n",
              bind::kTitle, pairs, (unsigned long long)instructions, (unsigned long long)runs,
              (unsigned long long)stopped, (unsigned long long)kSteps, (unsigned long long)g_indirect_calls,
              (unsigned long long)g_hook_counts.imports,
              failed.empty() ? "all match the reference" : (std::to_string(failed.size()) + " functions differ").c_str());
  return failed.empty() ? 0 : 1;
}
