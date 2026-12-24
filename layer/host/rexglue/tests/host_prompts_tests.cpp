// A declared prompt function through the ABI (any360/host/prompts.h): a guest function taking a prompt id in an
// argument register, called the way a title calls it, runs with the id ChoosePrompt answers when the title has the art,
// and with its own arguments otherwise (the id unknown, the family without the title's art, nothing bound, a register
// the binding does not name). --bench times the call against the function alone.
#include <chrono>
#include <cstdio>
#include <cstring>

#include "any360/host/prompts.h"
#include "any360/sys/alloc_meter.h"

using namespace any360;
using namespace any360::host::rexglue;

namespace {

int g_failures = 0;
#define CHECK(c)                                                            \
  do {                                                                      \
    if (!(c)) {                                                             \
      std::printf("host_prompts_tests: FAILED line %d: %s\n", __LINE__, #c); \
      ++g_failures;                                                         \
    }                                                                       \
  } while (0)

using F = sys::ControllerFamily;
using X = sys::XboxControl;

// What the guest function saw.
uint64_t g_seen_r4 = 0, g_seen_r5 = 0;
void GuestPrompt(PPCContext& ctx, uint8_t*) {
  g_seen_r4 = ctx.r4.u64;
  g_seen_r5 = ctx.r5.u64;
}

// The glyph source: A and B swapped on the family `g_family`.
F g_family = F::kXbox360;
bool g_unbound = false;
sys::Glyph Swapped(uint32_t, X control) {
  sys::Glyph g{g_family, sys::GlyphSet(g_family), ""};
  if (g_unbound) return g;
  if (control == X::kA) g.control = "east";
  else if (control == X::kB) g.control = "south";
  else g.control = sys::Name(sys::OwnPlace(control));
  return g;
}

const sys::PromptTable kTable({{1, X::kA}, {2, X::kB}, {3, X::kX}},
                              {{"xenon", {F::kXbox360, F::kXboxOne}}, {"ps", {F::kPs4, F::kPs5}}});
const PromptIdBinding kBinding{&kTable, 4, 0, &Swapped};

uint64_t Call(const PromptIdBinding& b, uint64_t r4, uint64_t r5 = 0x55) {
  PPCContext ctx{};
  ctx.r4.u64 = r4;
  ctx.r5.u64 = r5;
  g_seen_r4 = g_seen_r5 = ~0ull;
  PromptIdCall(ctx, nullptr, &GuestPrompt, &b);
  return g_seen_r4;
}

void Tests() {
  g_family = F::kXbox360;
  g_unbound = false;
  CHECK(Call(kBinding, 1) == 2 && g_seen_r5 == 0x55);
  CHECK(Call(kBinding, 2) == 1);
  CHECK(Call(kBinding, 3) == 3);
  CHECK(Call(kBinding, 7) == 7);                                    // not in the table
  CHECK(Call(kBinding, 0x100000001ull) == 2);                       // the id is the low word
  g_family = F::kPs5;
  CHECK(Call(kBinding, 1) == 1);                                    // PlayStation art: not the set this function draws
  const PromptIdBinding switching{&kTable, 4, 0, &Swapped, -1};
  CHECK(Call(switching, 1) == 2);                                   // the adapter switches the art itself
  const PromptIdBinding ps{&kTable, 4, 0, &Swapped, 1};
  CHECK(Call(ps, 1) == 2);
  g_family = F::kXbox360;
  CHECK(Call(ps, 1) == 1);                                          // Xbox art shown, the function draws the other set
  g_family = F::kPs5;
  g_family = F::kSwitch;
  CHECK(Call(kBinding, 1) == 1);                                    // no title art: its own id, Any360's glyphs
  g_family = F::kXbox360;
  g_unbound = true;
  CHECK(Call(kBinding, 1) == 1);
  g_unbound = false;
  const PromptIdBinding r5{&kTable, 5, 0, &Swapped};
  CHECK(Call(r5, 9, 1) == 9 && g_seen_r5 == 2);
  const PromptIdBinding none{&kTable, 11, 0, &Swapped};
  CHECK(Call(none, 1) == 1);
  const PromptIdBinding empty{nullptr, 4, 0, &Swapped};
  CHECK(Call(empty, 1) == 1);

  // ChoosePromptFor, the call a title's own wrapper makes.
  CHECK(ChoosePromptFor(kTable, 0, 1, &Swapped).id == 2);
  CHECK(ChoosePromptFor(kTable, 0, 5, &Swapped).id == 5);
  CHECK(PromptId(kBinding, 1) == 2 && PromptId(kBinding, 5) == 5 && PromptId(empty, 1) == 1);

  // No allocation a call.
  const sys::AllocCounts before = sys::ThreadAllocations();
  for (int i = 0; i < 1000; ++i) Call(kBinding, 1 + uint64_t(i % 3));
  const sys::AllocCounts spent = sys::ThreadAllocations() - before;
  CHECK(spent.count == 0 && spent.bytes == 0);
}

void Bench() {
  g_family = F::kXbox360;
  constexpr int kCalls = 10'000'000;
  PPCContext ctx{};
  for (int bound = 0; bound < 2; ++bound) {
    const auto start = std::chrono::steady_clock::now();
    const sys::AllocCounts before = sys::ThreadAllocations();
    for (int i = 0; i < kCalls; ++i) {
      ctx.r4.u64 = 1;
      if (bound) PromptIdCall(ctx, nullptr, &GuestPrompt, &kBinding);
      else GuestPrompt(ctx, nullptr);
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kCalls;
    const sys::AllocCounts spent = sys::ThreadAllocations() - before;
    std::printf("host_prompts_tests: %s: %.2f ns a call, %.3f allocations and %.1f bytes a call\n",
                bound ? "bound" : "the function alone", ns, double(spent.count) / kCalls, double(spent.bytes) / kCalls);
  }
}

}  // namespace

int main(int argc, char** argv) {
  Tests();
  if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) Bench();
  std::printf("host_prompts_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
