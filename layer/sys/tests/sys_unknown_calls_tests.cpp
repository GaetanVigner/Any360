// Every call of unknown_calls.inc through its PowerPC adapter: the value it returns or r3 left as passed, no guest page touched (read or
// written), one log line a run naming it, and no host allocation once that line is written. The reference runtime is not
// run, only linked for the context's type.
#include <rex/ppc.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/exports.h"
#include "any360/sys/xam_messages.h"
#include "guest_memory.h"

namespace {

using Function = void (*)(PPCContext& ctx, uint8_t* base);

int g_failures = 0;

#define CHECK(condition, name)                                                    \
  do {                                                                            \
    if (!(condition)) {                                                           \
      std::printf("%s:%d: %s: %s\n", __FILE__, __LINE__, name, #condition);       \
      ++g_failures;                                                               \
    }                                                                             \
  } while (0)

struct Unknown {
  const char* name;
  bool keeps;  // r3 is left as passed; `code` is unused
  uint32_t code;
};

const Unknown kCalls[] = {
#define ANY360_UNKNOWN_CALL(name, code, family) {#name, false, code},
#define ANY360_UNKNOWN_KEEP(name, family) {#name, true, 0},
#include "any360/sys/unknown_calls.inc"
#undef ANY360_UNKNOWN_CALL
#undef ANY360_UNKNOWN_KEEP
};

// Guest addresses nothing else touches: the arguments point into [kArguments, kArguments + kWatched), the stack pointer
// into the same block.
constexpr uint32_t kArguments = 0x50000000, kWatched = 0x10000;

uint8_t* g_base = nullptr;

Function Export(const char* name) {
  for (unsigned i = 0; i < any360::sys::kExportCount; ++i) {
    if (!std::strcmp(any360::sys::kExports[i].name, name)) {
      return reinterpret_cast<Function>(any360::sys::kExports[i].function);
    }
  }
  return nullptr;
}

uint64_t Call(Function f, std::initializer_list<uint64_t> args) {
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  int i = 0;
  for (const uint64_t a : args) regs[i++]->u64 = a;
  ctx.r1.u64 = kArguments + 0x8000;
  f(ctx, g_base);
  return ctx.r3.u64;
}

// A guest page no load or store has reached: the test's guest memory commits a page on its first touch.
bool Untouched(uint32_t address, uint32_t size) {
#if defined(_WIN32)
  for (uint64_t at = address; at < uint64_t(address) + size; at += any360::test::kPageSize) {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(g_base + at, &info, sizeof info) || info.State != MEM_RESERVE) return false;
  }
#else
  (void)address, (void)size;
#endif
  return true;
}

}  // namespace

int main() {
  g_base = any360::test::GuestMemory::Get().base();
  std::vector<std::string> lines;
  any360::sys::xmsg::SetLog([&](const std::string& line) { lines.push_back(line); });
  constexpr uint64_t p = kArguments;
  for (const Unknown& call : kCalls) {
    const Function f = Export(call.name);
    CHECK(f != nullptr, call.name);
    if (!f) continue;
    const auto expected = [&call](uint64_t r3) -> uint64_t { return call.keeps ? r3 : call.code; };
    lines.clear();
    CHECK(Call(f, {1, p, p + 0x100, p + 0x200, p + 0x300, p + 0x400, p + 0x500, p + 0x600}) == expected(1), call.name);
    CHECK(Call(f, {0, 0, 0, 0, 0, 0, 0, 0}) == expected(0), call.name);
    CHECK(Call(f, {~0ull, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF}) ==
              expected(~0ull),
          call.name);
    CHECK(lines.size() == 1, call.name);
    CHECK(lines.size() == 1 && lines[0].rfind(std::string(call.name) + ": behaviour unknown, nothing done, ", 0) == 0,
          call.name);
    const any360::sys::AllocCounts before = any360::sys::ThreadAllocations();
    CHECK(Call(f, {1, p, 4}) == expected(1), call.name);
    CHECK(any360::sys::ThreadAllocations().count == before.count, call.name);
  }
  CHECK(Untouched(kArguments, kWatched), "arguments");
  CHECK(Untouched(0, any360::test::kPageSize), "address 0");
  CHECK(Untouched(0xFFFFF000, any360::test::kPageSize), "address 0xFFFFFFFF");
  any360::sys::xmsg::SetLog(nullptr);
  std::printf("sys_unknown_calls_tests: %zu calls, %d failures\n", std::size(kCalls), g_failures);
  return g_failures ? 1 : 0;
}
