// The CPU translator's end-to-end test: a title's functions as Any360 translates them from the XEX's words, against
// the same functions as the reference runtime recompiled them (tools/cpu_e2e.py), each pair run from the same
// register states on two guest spaces that start with the same memory; every register and every byte either version
// touched must match (but a register, vector element or memory word holding a NaN in both with another payload:
// counted apart, the host compiler's choice between two NaN operands), a run that stops at its bound (steps or call
// depth) must stop at the same point in both, and both must call the runtime's hooks (global lock, time base, traps,
// imports, memory-mapped I/O: cpu_hooks.h) the same way, in order; the global lock's calls apart for a function whose tree has a
// reservation section the translation runs without the lock (the reference keeps it).
//
// It also measures the blocks of the translated functions its states reach: each state first runs the copy of the
// translation with block marks (cpu_e2e_blocks.h, ANY360_CPU_BLOCK) from the same memory, then the two versions
// compared, which carry no marks. After the plain states of every pair, each translated function (root or callee)
// whose own blocks are not all reached runs aimed states, its versions called directly: registers and memory drawn
// from the constants its tree compares against (cpu_e2e.py), up to the same bounds.
//
//   cpu_e2e_tests [states a pair] [trace] [plain] [part=<k>/<n>] [list=<file>] [counts=<file>] [blocks=<file>]
//     plain: the plain states only; part: the aimed states of one part in n of the functions that left blocks after
//     the plain states; list: only those of the functions the file lists (hex addresses, # comments); counts: the
//     number of functions that left blocks and of those this run aimed at (tools/cpu_e2e_parts.py adds the parts up);
//     blocks=<file>: every block (id, function, its statements' lines in cpu_e2e_translated.h, state)
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "cpu_e2e_steps.h"
#ifdef ANY360_CPU_TEST_REX
#include "cpu_bridge.h"
#ifdef ANY360_CPU_VOLATILE_MEMORY
constexpr char kContext[] = "on the runtime's PPCContext, volatile memory: ";
#else
constexpr char kContext[] = "on the runtime's PPCContext: ";
#endif
#else
constexpr char kContext[] = "";
#endif
#include "cpu_e2e_table.h"
#include "cpu_test.h"

using namespace any360::cpu::test;
namespace e2e = any360::cpu::e2e;

constexpr uint64_t kSteps = 1 << 14;
constexpr uint32_t kAimedStates = 192;
constexpr size_t kBlockCount = sizeof e2e::kBlocks / sizeof e2e::kBlocks[0];
static_assert(kBlockCount <= kMaxBlocks);

namespace {

struct Counts {
  uint64_t runs = 0, stopped = 0, aimed_runs = 0, aimed_functions = 0, nan_payloads = 0;
};

struct Reach {
  size_t live = 0, reached = 0, dead = 0;
};

Reach Measure() {
  Reach r;
  for (size_t b = 0; b < kBlockCount; ++b) {
    if (e2e::kBlocks[b].dead) {
      ++r.dead;
    } else {
      ++r.live;
      r.reached += g_blocks[b] != 0;
    }
  }
  return r;
}

const e2e::FunctionBlocks& Find(uint32_t address) {
  for (const e2e::FunctionBlocks& f : e2e::kFunctions) {
    if (f.address == address) return f;
  }
  return e2e::kFunctions[0];
}

bool LeavesBlocks(const e2e::FunctionBlocks& f) {
  for (uint32_t b = f.first_block; b < f.first_block + f.blocks; ++b) {
    if (!e2e::kBlocks[b].dead && !g_blocks[b]) return true;
  }
  return false;
}

std::set<uint32_t> Listed(const char* path) {
  std::set<uint32_t> listed;
  if (FILE* in = std::fopen(path, "r")) {
    char line[256];
    while (std::fgets(line, sizeof line, in)) {
      char* end = nullptr;
      const uint32_t address = uint32_t(std::strtoul(line, &end, 16));
      if (end != line) listed.insert(address);
    }
    std::fclose(in);
  }
  return listed;
}

}  // namespace

int main(int argc, char** argv) {
  const uint32_t states = argc > 1 ? uint32_t(std::stoul(argv[1])) : 64;
  bool trace = false, plain = false;
  const char* blocks_file = nullptr;
  const char* list_file = nullptr;
  const char* counts_file = nullptr;
  uint32_t part = 0, parts = 1;
  for (int a = 2; a < argc; ++a) {
    if (std::strcmp(argv[a], "trace") == 0) trace = true;
    if (std::strcmp(argv[a], "plain") == 0) plain = true;
    if (std::strncmp(argv[a], "blocks=", 7) == 0) blocks_file = argv[a] + 7;
    if (std::strncmp(argv[a], "list=", 5) == 0) list_file = argv[a] + 5;
    if (std::strncmp(argv[a], "counts=", 7) == 0) counts_file = argv[a] + 7;
    if (std::strncmp(argv[a], "part=", 5) == 0) std::sscanf(argv[a] + 5, "%u/%u", &part, &parts);
  }
  if (parts == 0 || part >= parts) {
    std::printf("cpu_e2e_tests: part=%u/%u is not one of the parts\n", part, parts);
    return 2;
  }
  const std::set<uint32_t> listed = list_file ? Listed(list_file) : std::set<uint32_t>{};
  if (list_file && listed.empty()) {
    std::printf("cpu_e2e_tests: %s lists no function\n", list_file);
    return 2;
  }
  Space translated_space(11), reference_space(11);
  const Memory translated_memory{translated_space.base()}, reference_memory{reference_space.base()};
  std::set<uint32_t> failed;
  int printed = 0;
  Counts counts;

  auto run = [&](uint32_t address, e2e::Function translated_function, e2e::Function reference_function,
                 e2e::Function marked_function, bool lock_free, const Ctx& input, uint32_t seed, uint32_t s) {
    if (trace) std::fprintf(stderr, "sub_%08X state %u\n", address, s);
    Ctx marked = input;
    const HookCounts hook_counts = g_hook_counts;
    const uint64_t indirect_calls = g_indirect_calls;
    ResetHooks(seed);
    RunFrom([&](Ctx& c) { RunWithin(kSteps, [&] { marked_function(c, translated_memory); }); }, marked);
    translated_space.Reset();
    g_hook_counts = hook_counts;
    g_indirect_calls = indirect_calls;
    Ctx translated = input, reference = input;
    bool translated_ends = false, reference_ends = false;
    ResetHooks(seed);
    RunFrom([&](Ctx& c) { translated_ends = RunWithin(kSteps, [&] { translated_function(c, translated_memory); }); },
            translated);
    const uint64_t translated_hooks = g_hook_trace, translated_lock = g_lock_trace;
    ResetHooks(seed);
    RunFrom([&](Ctx& c) { reference_ends = RunWithin(kSteps, [&] { reference_function(c, reference_memory); }); },
            reference);
    const std::string registers = Differences(translated, reference, &counts.nan_payloads);
    uint32_t where = 0;
    const bool memory = MemoryDiffers(translated_space, reference_space, &where, &counts.nan_payloads);
    const bool hooks = translated_hooks != g_hook_trace || (!lock_free && translated_lock != g_lock_trace);
    const bool differ = !registers.empty() || memory || hooks || translated_ends != reference_ends;
    if (differ) failed.insert(address);
    if (differ && printed++ < 40) {
      std::printf("FAILED sub_%08X state %u:%s", address, s, registers.c_str());
      if (memory) std::printf(" memory at %08X", where);
      if (hooks) std::printf(" runtime hooks");
      if (translated_ends != reference_ends) std::printf(" one version reached its bound");
      std::printf("\n");
    }
    counts.stopped += !reference_ends;
    translated_space.Reset();
    reference_space.Reset();
    ++counts.runs;
  };

  uint64_t instructions = 0;
  for (const e2e::Pair& pair : e2e::kPairs) {
    for (uint32_t s = 0; s < states; ++s) {
      const e2e::FunctionBlocks& f = Find(pair.address);
      run(pair.address, pair.translated, pair.reference, f.marked, f.lock_free,
          RandomState(pair.address ^ (s * 0x01000193u)), pair.address ^ s, s);
    }
    instructions += pair.instructions;
  }
  const Reach before = Measure();

  std::vector<const e2e::FunctionBlocks*> left;
  for (const e2e::FunctionBlocks& f : e2e::kFunctions) {
    if (LeavesBlocks(f)) left.push_back(&f);
  }
  if (!plain) {
    for (size_t i = part; i < left.size(); i += parts) {
      const e2e::FunctionBlocks& f = *left[i];
      if (list_file && !listed.count(f.address)) continue;
      const uint32_t* values = f.constants ? &e2e::kConstants[f.first_constant] : nullptr;
      translated_space.Aim(values, f.constants);
      reference_space.Aim(values, f.constants);
      ++counts.aimed_functions;
      for (uint32_t s = 0; s < kAimedStates; ++s) {
        const uint32_t seed = f.address ^ ((states + s) * 0x01000193u) ^ 0xA1u;
        run(f.address, f.translated, f.reference, f.marked, f.lock_free, AimedState(seed, values, f.constants), seed, states + s);
        ++counts.aimed_runs;
      }
      translated_space.Aim(nullptr, 0);
      reference_space.Aim(nullptr, 0);
    }
  }
  const Reach after = Measure();

  size_t partial = 0;
  for (const e2e::FunctionBlocks& f : e2e::kFunctions) partial += LeavesBlocks(f);
  if (blocks_file) {
    if (FILE* out = std::fopen(blocks_file, "w")) {
      for (size_t b = 0; b < kBlockCount; ++b) {
        const e2e::Block& block = e2e::kBlocks[b];
        std::fprintf(out, "%zu sub_%08X %u %u %s\n", b, e2e::kFunctions[block.function].address, block.first_line,
                     block.last_line, block.dead ? "dead" : g_blocks[b] ? "reached" : "unreached");
      }
      std::fclose(out);
    }
  }

  if (counts_file) {
    if (FILE* out = std::fopen(counts_file, "w")) {
      std::fprintf(out, "left %zu aimed %llu\n", left.size(), (unsigned long long)counts.aimed_functions);
      std::fclose(out);
    }
  }

  const size_t pairs = sizeof e2e::kPairs / sizeof e2e::kPairs[0];
  const size_t functions = sizeof e2e::kFunctions / sizeof e2e::kFunctions[0];
  std::printf("cpu_e2e_tests: %s%s, %zu functions (%llu instructions; %u vector ones with their callees) of the %u both "
              "versions take (%u more left out: an older recompiler's), %llu runs "
              "(%llu stopped at %llu steps or %d calls deep), %llu indirect calls, %llu import calls, %llu traps, "
              "%llu global lock checks / enters / leaves %llu / %llu, %llu lock states read by reservation sections "
              "without the lock, %llu time base reads, %llu / %llu I/O loads / stores, %llu setjmps / %llu "
              "longjmps, %llu NaN payloads chosen by "
              "the host compiler (not failures): %s\n",
              kContext, e2e::kTitle, pairs, (unsigned long long)instructions, e2e::kVectorInstructions, e2e::kCandidates,
              e2e::kOlderRecompiler, (unsigned long long)counts.runs,
              (unsigned long long)counts.stopped, (unsigned long long)kSteps, kMaxDepth,
              (unsigned long long)g_indirect_calls, (unsigned long long)g_hook_counts.imports,
              (unsigned long long)g_hook_counts.traps, (unsigned long long)g_hook_counts.lock_checks,
              (unsigned long long)g_hook_counts.lock_enters, (unsigned long long)g_hook_counts.lock_leaves,
              (unsigned long long)g_hook_counts.lock_states, (unsigned long long)g_hook_counts.timebase_reads,
              (unsigned long long)g_hook_counts.mmio_loads, (unsigned long long)g_hook_counts.mmio_stores,
              (unsigned long long)g_hook_counts.setjmps, (unsigned long long)g_hook_counts.longjmps,
              (unsigned long long)counts.nan_payloads,
              failed.empty() ? "all match the reference" : (std::to_string(failed.size()) + " functions differ").c_str());
  std::printf("cpu_e2e_tests: blocks reached by %u states a pair: %zu of %zu (%.1f%%); with %llu aimed states on the "
              "%llu functions that left blocks: %zu (%.1f%%); %zu dead blocks (after a branch, no label) not counted; "
              "%zu of %zu translated functions still leave blocks\n",
              states, before.reached, before.live, 100.0 * double(before.reached) / double(before.live),
              (unsigned long long)counts.aimed_runs, (unsigned long long)counts.aimed_functions, after.reached,
              100.0 * double(after.reached) / double(after.live), after.dead, partial, functions);
  return failed.empty() ? 0 : 1;
}
