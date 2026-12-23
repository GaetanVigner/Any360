// dynamics.h's Envelope and Clamp against their reference models (dynamics_reference.h): every byte of the follower,
// the output and the samples, over the detectors, channel counts, sample counts, value sets (specials included) and
// limits of DynamicsCases; the fast path and the statements alone (g_force_statements) both.
// Run: lionhead_dynamics_tests
#include "lionhead_dynamics_harness.h"

using namespace lionhead_dynamics_test;
namespace ref = any360::engines::lionhead::reference;

namespace {

void One(Guest& a, Guest& b, const lh::DynamicsBuild& build, const DynamicsCase& c, uint64_t seed, bool envelope) {
  a.Clear(), b.Clear();
  Ctx ca, cb;
  LayOut(a, c, seed, ca);
  LayOut(b, c, seed, cb);
  if (envelope) {
    EnvelopeRegisters(ca, c);
    bool fast = false;
    CHECK(lh::EnvelopePlanned(a.M(), build, ca.r1.u32, ca.r3.u32, ca.r4.u32, ca.r5.u32, ca.r6.u32, &fast));
    WithCsr(ca, [&] { lh::Envelope(ca, a.M(), build, fast); });
    ref::Envelope(b.M(), build, kFollower, kPointers, c.in_place && c.channels ? kSamples : kOut, c.count);
  } else {
    ClampRegisters(ca, c);
    CHECK(lh::ClampPlanned(a.M(), ca.r3.u32, ca.r4.u32, ca.r5.u32));
    WithCsr(ca, [&] { lh::Clamp(ca, a.M()); });
    ref::Clamp(b.M(), c.limit, kPointers, c.channels, c.count);
  }
  const uint32_t at = MemoryDifference(a, b);
  CHECK(at == 0);
  if (at) {
    std::printf("  %s mode %d channels %d count %d values %d: differs at %08X\n", envelope ? "envelope" : "clamp", c.mode,
                c.channels, c.count, c.values, at);
  }
}

}  // namespace

int main() {
  ReportFaults();
  Guest a, b;
  const lh::DynamicsBuild build = LayOutDynamicsConstants(a);
  LayOutDynamicsConstants(b);
  uint64_t seed = 1;
  for (bool statements : {false, true}) {
    lh::dynamics::g_force_statements = statements;
    for (const DynamicsCase& c : DynamicsCases()) {
      One(a, b, build, c, seed, true);
      One(a, b, build, c, seed, false);
      ++seed;
    }
  }
  lh::dynamics::g_force_statements = false;
  std::printf("lionhead_dynamics_tests: %llu samples by the fast paths\n",
              (unsigned long long)lh::dynamics::g_fast_samples.load());
  CHECK(lh::dynamics::g_fast_samples.load() > 0);
  return Finish("lionhead_dynamics_tests");
}
