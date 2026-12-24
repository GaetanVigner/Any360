// any360::sys guest fibers (any360/sys/fibers.h) on a guest memory of the test's own, with no runtime: a thread's own
// fiber and started fibers switching back and forth (each finds the other from the token in its lr slot), 1000 fibers
// switched in a random order with their stack state checked, DeleteFiber of a suspended fiber (host fiber and stack
// freed, counters, the structure's address reused by CreateFiber), a fiber ended by an exception (the thread's fiber
// gets it, the ended host fiber is freed), a host thread's end freeing its fibers, a resume from a host thread that
// does not own the fiber (refused), ConvertFiberToThread's detach, a slot reused under a stale token, and the host
// state a switch keeps: each fiber's MXCSR and x87 control word, a started fiber's 16-byte stack alignment and the
// starting thread's MXCSR, values held in registers across a switch.
// Run: sys_fiber_tests
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>

#include "any360/sys/fibers.h"

#if defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

namespace {

int g_failures = 0;
#define CHECK(condition)                                         \
  do {                                                           \
    if (!(condition)) {                                          \
      std::printf("FAILED line %d: %s\n", __LINE__, #condition); \
      ++g_failures;                                              \
    }                                                            \
  } while (0)

using namespace any360::sys;
const FiberLayout& L = kXapiFiber;

std::vector<uint8_t> g_memory(0x400000);
Guest G() { return Guest{g_memory.data()}; }

constexpr uint32_t kThreadFiber = 0x1000, kFibers = 0x10000, kStride = 0xA60;
uint32_t FiberAt(uint32_t i) { return kFibers + i * kStride; }

// CreateFiber's part that matters here: a code address in the lr slot.
void CreateFiber(uint32_t fiber) {
  std::memset(G().host(fiber), 0xCD, L.size);
  G().Store32(fiber + L.lr, 0x82000000);
}

GuestFiber* g_home = nullptr;

// Ping-pong: each run adds its argument to a counter and switches home.
struct PingState {
  uint64_t runs = 0;
};
void PingEntry(GuestFiber& self) {
  auto* state = static_cast<PingState*>(self.start[0]);
  const uint64_t marker = 0x5EED0000ull + self.guest();
  for (;;) {
    volatile uint64_t local = marker;
    ++state->runs;
    fibers::Switch(G(), self, *g_home, L);
    if (local != marker) throw std::runtime_error("stack state lost");
  }
}

void PingPongTest() {
  const FiberCounters before = fibers::Counters();
  CreateFiber(FiberAt(0));
  GuestFiber& home = fibers::Current(kThreadFiber);
  g_home = &home;
  CHECK(home.guest() == kThreadFiber);
  CHECK(fibers::Find(G(), FiberAt(0), L) == nullptr);
  PingState state;
  GuestFiber& co = fibers::Start(FiberAt(0), &PingEntry, &state, nullptr, nullptr);
  for (int i = 0; i < 10; ++i) {
    GuestFiber* to = i ? fibers::Find(G(), FiberAt(0), L) : &co;
    CHECK(to == &co);
    fibers::Switch(G(), home, co, L);
    CHECK(state.runs == uint64_t(i + 1));
    CHECK((G().Load32(FiberAt(0) + L.lr) & 1u) == 1u);
    CHECK(fibers::Find(G(), kThreadFiber, L) == &home);
  }
  CHECK(fibers::TakePending(home) == nullptr);
  const FiberCounters after = fibers::Counters();
  CHECK(after.switches - before.switches == 20);
  CHECK(after.started - before.started == 1);
  CHECK(after.reserved - before.reserved == (16u << 20));
  CHECK(fibers::Delete(G(), FiberAt(0), L));
  const FiberCounters deleted = fibers::Counters();
  CHECK(deleted.deleted - before.deleted == 1);
  CHECK(deleted.live == after.live - 1);
  CHECK(deleted.reserved == before.reserved);
  CHECK(fibers::Find(G(), FiberAt(0), L) == nullptr);
  CHECK(!fibers::Delete(G(), FiberAt(0), L));
  CHECK(!fibers::Delete(G(), kThreadFiber, L));
}

// The structure's address reused by CreateFiber after DeleteFiber: a new host fiber, not the old one.
void ReuseTest() {
  GuestFiber& home = fibers::Current(kThreadFiber);
  g_home = &home;
  PingState first, second;
  CreateFiber(FiberAt(1));
  GuestFiber& a = fibers::Start(FiberAt(1), &PingEntry, &first, nullptr, nullptr);
  fibers::Switch(G(), home, a, L);
  const uint32_t old_token = G().Load32(FiberAt(1) + L.lr);
  CHECK(fibers::Delete(G(), FiberAt(1), L));
  CreateFiber(FiberAt(1));
  CHECK(fibers::Find(G(), FiberAt(1), L) == nullptr);
  GuestFiber& b = fibers::Start(FiberAt(1), &PingEntry, &second, nullptr, nullptr);
  fibers::Switch(G(), home, b, L);
  CHECK(first.runs == 1 && second.runs == 1);
  // The slot is reused with another generation: the stale token finds nothing.
  const uint32_t new_token = G().Load32(FiberAt(1) + L.lr);
  CHECK(new_token != old_token);
  G().Store32(FiberAt(1) + L.lr, old_token);
  CHECK(fibers::Find(G(), FiberAt(1), L) == nullptr);
  G().Store32(FiberAt(1) + L.lr, new_token);
  CHECK(fibers::Find(G(), FiberAt(1), L) == &b);
  CHECK(fibers::Delete(G(), FiberAt(1), L));
}

// 1000 fibers, each switching to a random other one (or home) 50000 times in all; every fiber checks the locals it
// keeps on its host stack and counts its runs.
constexpr uint32_t kMany = 1000;
std::mt19937 g_random(1234);
std::vector<GuestFiber*> g_many;
std::vector<uint64_t> g_many_runs;
uint64_t g_many_left = 0, g_many_bad = 0;

GuestFiber& NextTarget() {
  const uint32_t pick = g_random() % (kMany + 1);
  if (pick == kMany || g_many_left == 0) return *g_home;
  return *g_many[pick];
}

void ManyEntry(GuestFiber& self) {
  const uint32_t index = uint32_t(reinterpret_cast<uintptr_t>(self.start[0]));
  uint64_t locals[8];
  for (uint32_t i = 0; i < 8; ++i) locals[i] = (uint64_t(index) << 32) ^ (i * 0x9E3779B97F4A7C15ull);
  for (;;) {
    ++g_many_runs[index];
    if (g_many_left) --g_many_left;
    GuestFiber* to = &NextTarget();
    if (to == &self) to = g_home;
    if (to != g_home) {
      GuestFiber* found = fibers::Find(G(), to->guest(), L);
      if (found && found != to) ++g_many_bad;
    }
    fibers::Switch(G(), self, *to, L);
    for (uint32_t i = 0; i < 8; ++i)
      if (locals[i] != ((uint64_t(index) << 32) ^ (i * 0x9E3779B97F4A7C15ull))) ++g_many_bad;
  }
}

void ManyTest() {
  const FiberCounters before = fibers::Counters();
  fibers::SetHostStackSize(256 * 1024);
  GuestFiber& home = fibers::Current(kThreadFiber);
  g_home = &home;
  g_many.assign(kMany, nullptr);
  g_many_runs.assign(kMany, 0);
  for (uint32_t i = 0; i < kMany; ++i) {
    CreateFiber(FiberAt(i));
    g_many[i] = &fibers::Start(FiberAt(i), &ManyEntry, reinterpret_cast<void*>(uintptr_t(i)), nullptr, nullptr);
  }
  g_many_left = 50000;
  while (g_many_left) {
    GuestFiber* to = g_many[g_random() % kMany];
    fibers::Switch(G(), home, *to, L);
  }
  uint64_t total = 0;
  for (uint64_t runs : g_many_runs) total += runs;
  CHECK(total >= 50000);
  CHECK(g_many_bad == 0);
  CHECK(fibers::Counters().live - before.live == kMany);
  for (uint32_t i = 0; i < kMany; ++i) CHECK(fibers::Delete(G(), FiberAt(i), L));
  const FiberCounters after = fibers::Counters();
  CHECK(after.live == before.live);
  CHECK(after.reserved == before.reserved);
  fibers::SetHostStackSize(0);
}

// A fiber's entry ends by an exception: the thread's own fiber gets it; the ended host fiber is freed there.
struct Exit {
  int code;
};
void ThrowEntry(GuestFiber& self) {
  fibers::Switch(G(), self, *g_home, L);
  throw Exit{7};
}

void ExceptionTest() {
  const FiberCounters before = fibers::Counters();
  GuestFiber& home = fibers::Current(kThreadFiber);
  g_home = &home;
  CreateFiber(FiberAt(2));
  GuestFiber& co = fibers::Start(FiberAt(2), &ThrowEntry, nullptr, nullptr, nullptr);
  fibers::Switch(G(), home, co, L);
  CHECK(fibers::TakePending(home) == nullptr);
  fibers::Switch(G(), home, *fibers::Find(G(), FiberAt(2), L), L);
  std::exception_ptr error = fibers::TakePending(home);
  CHECK(error != nullptr);
  int code = 0;
  try {
    if (error) std::rethrow_exception(error);
  } catch (const Exit& e) {
    code = e.code;
  }
  CHECK(code == 7);
  CHECK(fibers::TakePending(home) == nullptr);
  const FiberCounters after = fibers::Counters();
  CHECK(after.ended - before.ended == 1);
  CHECK(after.live == before.live);
  CHECK(after.reserved == before.reserved);
  CHECK(fibers::Find(G(), FiberAt(2), L) == nullptr);
}

// A host thread that ends with fibers it started still suspended: they are freed with it, its own fiber too.
void ThreadEndTest() {
  const FiberCounters before = fibers::Counters();
  std::thread worker([] {
    GuestFiber& home = fibers::Current(0x1800);
    g_home = &home;
    static PingState states[4];
    for (uint32_t i = 0; i < 4; ++i) {
      CreateFiber(FiberAt(10 + i));
      GuestFiber& f = fibers::Start(FiberAt(10 + i), &PingEntry, &states[i], nullptr, nullptr);
      fibers::Switch(G(), home, f, L);
    }
  });
  worker.join();
  const FiberCounters after = fibers::Counters();
  CHECK(after.released - before.released == 4);
  CHECK(after.live == before.live);
  CHECK(after.reserved == before.reserved);
}

// A fiber left suspended by one host thread and switched to from another: refused, the handler told.
uint32_t g_foreign_seen = 0;
void Foreign(uint32_t guest_fiber) { g_foreign_seen = guest_fiber; }

void ForeignTest() {
  fibers::SetForeignResumeHandler(&Foreign);
  const FiberCounters before = fibers::Counters();
  std::thread owner([] {
    GuestFiber& home = fibers::Current(0x1C00);
    g_home = &home;
    static PingState state;
    CreateFiber(FiberAt(20));
    GuestFiber& f = fibers::Start(FiberAt(20), &PingEntry, &state, nullptr, nullptr);
    fibers::Switch(G(), home, f, L);
    std::thread other([] { CHECK(fibers::Find(G(), FiberAt(20), L) == nullptr); });
    other.join();
    CHECK(fibers::Find(G(), FiberAt(20), L) == &f);
  });
  owner.join();
  CHECK(g_foreign_seen == FiberAt(20));
  CHECK(fibers::Counters().foreign - before.foreign == 1);
  fibers::SetForeignResumeHandler(nullptr);
}

// ConvertFiberToThread: the running fiber has no label any more; its token finds nothing.
void DetachTest() {
  std::thread worker([] {
    GuestFiber& home = fibers::Current(0x2000);
    g_home = &home;
    static PingState state;
    CreateFiber(FiberAt(30));
    GuestFiber& f = fibers::Start(FiberAt(30), &PingEntry, &state, nullptr, nullptr);
    fibers::Switch(G(), home, f, L);
    CHECK(fibers::Find(G(), 0x2000, L) == &home);
    fibers::Detach();
    CHECK(home.guest() == 0);
    CHECK(fibers::Find(G(), 0x2000, L) == nullptr);
    GuestFiber& again = fibers::Current(0x2400);
    CHECK(&again == &home && home.guest() == 0x2400);
  });
  worker.join();
}

#if defined(__x86_64__) || defined(_M_X64)
uint16_t ControlWord() {
#if defined(_MSC_VER) && !defined(__clang__)
  return 0;
#else
  uint16_t control;
  __asm__ volatile("fnstcw %0" : "=m"(control));
  return control;
#endif
}
void SetControlWord(uint16_t control) {
#if !(defined(_MSC_VER) && !defined(__clang__))
  __asm__ volatile("fldcw %0" : : "m"(control));
#else
  (void)control;
#endif
}

struct HostState {
  uint32_t first_csr = 0;
  uintptr_t aligned_local = 0;
  uint32_t csr_after = 0;
  uint16_t control_after = 0;
  uint64_t sum = 0;
};
constexpr uint32_t kFiberCsr = 0x7F80 | 0x6000, kHomeCsr = 0x1F80 | 0x2000;
constexpr uint16_t kFiberControl = 0x0C7F, kHomeControl = 0x047F;

void HostStateEntry(GuestFiber& self) {
  auto* state = static_cast<HostState*>(self.start[0]);
  alignas(16) volatile uint8_t local[16] = {};
  state->aligned_local = reinterpret_cast<uintptr_t>(&local[0]);
  state->first_csr = _mm_getcsr();
  _mm_setcsr(kFiberCsr);
  SetControlWord(kFiberControl);
  uint64_t a = 0x1111111111111111ull ^ self.guest(), b = 0x2222222222222222ull, c = 0x3333333333333333ull,
           d = 0x4444444444444444ull, e = 0x5555555555555555ull, f = 0x6666666666666666ull;
  for (int i = 0; i < 4; ++i) {
    fibers::Switch(G(), self, *g_home, L);
    state->csr_after = _mm_getcsr();
    state->control_after = ControlWord();
    a += 1, b += 2, c += 3, d += 4, e += 5, f += 6;
  }
  state->sum = a + b + c + d + e + f;
  for (;;) fibers::Switch(G(), self, *g_home, L);
}

void HostStateTest() {
  const uint32_t saved_csr = _mm_getcsr();
  const uint16_t saved_control = ControlWord();
  GuestFiber& home = fibers::Current(kThreadFiber);
  g_home = &home;
  _mm_setcsr(kHomeCsr);
  SetControlWord(kHomeControl);
  CreateFiber(FiberAt(7));
  HostState state;
  GuestFiber& co = fibers::Start(FiberAt(7), &HostStateEntry, &state, nullptr, nullptr);
  uint64_t a = 7, b = 11, c = 13;
  for (int i = 0; i < 5; ++i) {
    fibers::Switch(G(), home, co, L);
    CHECK(_mm_getcsr() == kHomeCsr);
    if (ControlWord()) CHECK(ControlWord() == kHomeControl);
    a *= 3, b *= 5, c *= 7;
  }
  CHECK(a == 7 * 243 && b == 11 * 3125 && c == 13 * 16807);
#ifndef _WIN32
  CHECK(state.first_csr == kHomeCsr);
#endif
  CHECK(state.aligned_local % 16 == 0);
  CHECK(state.csr_after == kFiberCsr);
  if (state.control_after) CHECK(state.control_after == kFiberControl);
  const uint64_t base = (0x1111111111111111ull ^ FiberAt(7)) + 0x2222222222222222ull + 0x3333333333333333ull +
                        0x4444444444444444ull + 0x5555555555555555ull + 0x6666666666666666ull;
  CHECK(state.sum == base + 4 * (1 + 2 + 3 + 4 + 5 + 6));
  CHECK(fibers::Delete(G(), FiberAt(7), L));
  _mm_setcsr(saved_csr);
  SetControlWord(saved_control);
}
#else
void HostStateTest() {}
#endif

}  // namespace

int main() {
  fibers::Configure(256, 64);
  PingPongTest();
  ReuseTest();
  ManyTest();
  ExceptionTest();
  ThreadEndTest();
  ForeignTest();
  DetachTest();
  HostStateTest();
  fibers::ReleaseThread();
  CHECK(fibers::Counters().live == 0);
  CHECK(fibers::Counters().reserved == 0);
  if (g_failures) {
    std::printf("sys_fiber_tests: %d failed\n", g_failures);
    return 1;
  }
  std::printf("sys_fiber_tests: all passed\n");
  return 0;
}
