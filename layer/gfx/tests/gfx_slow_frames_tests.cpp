// A slow frame's split by cause (gfx/slow_frames.h) over made-up lanes and card times: a frame for each cause, one with
// none, the card ending a frame late, waits still open, a ring written over, screenshots, and no allocation.
//
//   gfx_slow_frames_tests            the tests
//   gfx_slow_frames_tests --bench    and the time of a recorded wait, of one with the recording off, and of a frame
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include "any360/gfx/slow_frames.h"
#include "any360/sys/alloc_meter.h"

using namespace any360::gfx;
using any360::sys::WaitCause;
using any360::sys::WaitLane;
using any360::sys::WaitLanes;

namespace {
int g_checks = 0, g_failures = 0;
#define CHECK(condition)                                                                                  \
  do {                                                                                                    \
    ++g_checks;                                                                                           \
    if (!(condition) && ++g_failures <= 20) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)

constexpr int64_t kMs = 1'000'000;
constexpr uint8_t kRenderer = 0, kProcessor = 1, kTitle = 2, kOther = 3;

int64_t Part(const FrameCost& c, FramePart p) { return c.part[size_t(p)]; }
int64_t Sum(const FrameCost& c) { return std::accumulate(c.part.begin(), c.part.end(), int64_t(0)); }

struct Work {
  int64_t textures = 0, images = 0, staging = 0, short_idle = 0;
};

// A title at 2 ms a frame: 1 ms of the renderer's work, 0.5 of the command processor's, 0.5 of the title's code.
// `extra`: 6 ms more in one frame of the period, for one cause.
struct Game {
  std::unique_ptr<WaitLanes> lanes = std::make_unique<WaitLanes>();
  CardFrames card;
  SlowFrames slow;
  int64_t now = 100 * kMs;

  Game() { lanes->SetProcessor(kProcessor); }

  // What fills the extra time, from `start` to `end`.
  template <class Extra>
  FrameCost Frame(int64_t extra, Extra&& fill, Work work = {}, bool picture = false) {
    const int64_t from = now;
    // Idle: the title's code, then the command processor's work.
    const int64_t kick = from + kMs / 2, called = from + kMs;
    lanes->at(kProcessor).Add(WaitCause::kIdle, from, kick, kTitle);
    lanes->at(kRenderer).Add(WaitCause::kIdle, from, called);
    fill(called, called + extra);
    now = called + extra + kMs;
    FrameCost cost;
    SplitFrame(*lanes, kRenderer, from, now, work.short_idle, work.textures, work.images, work.staging, cost);
    cost.number = card.Submitted();
    CardFrames::Times times;
    times.total = kMs, times.kind[1] = kMs;
    card.Finished(cost.number, &times);
    card.Close();
    cost.picture = picture;
    slow.Add(cost, card);
    return cost;
  }
  void Usual(int count) {
    for (int i = 0; i < count; ++i) Frame(0, [](int64_t, int64_t) {});
  }
};

// One frame of 8 ms among frames of 2: its cause named, its parts whole.
template <class Extra>
void TestCause(FramePart expected, Extra&& extra, Work work = {}) {
  Game game;
  game.Usual(50);
  const FrameCost c = game.Frame(6 * kMs, [&](int64_t a, int64_t b) { extra(game, a, b); }, work);
  game.Usual(49);
  CHECK(c.ns == 8 * kMs);
  CHECK(Sum(c) == c.ns);
  CHECK(game.slow.frames() == 100 && game.slow.kept() == SlowFrames::kKept);
  CHECK(game.slow.Slowest(0).number == c.number);
  const SlowFrames::Verdict v = game.slow.Explain(game.slow.Slowest(0));
  CHECK(!v.usual && v.usual_ns == 2 * kMs && v.excess_ns == 6 * kMs);
  if (v.part != expected) std::printf("expected \"%s\", got \"%s\"\n", Name(expected), Name(v.part));
  CHECK(v.part == expected);
  char text[1536];
  const size_t n = game.slow.FormatFrame(0, text, sizeof text);
  CHECK(n == std::strlen(text) && n + 1 < sizeof text);
  CHECK(std::strstr(text, expected == FramePart::kUnknown ? "cause: unknown;" : Name(expected)) != nullptr);
  game.slow.FormatPeriod(text, sizeof text);
  CHECK(std::strstr(text, (std::string(Name(expected)) + " 1;").c_str()) != nullptr);
}

void TestCauses() {
  // The renderer's own waits.
  const std::pair<WaitCause, FramePart> own[] = {
      {WaitCause::kFreeBatch, FramePart::kFreeBatch}, {WaitCause::kReadBack, FramePart::kReadBack},
      {WaitCause::kMemExport, FramePart::kMemExport}, {WaitCause::kPipeline, FramePart::kPipeline},
      {WaitCause::kPresent, FramePart::kPresent},     {WaitCause::kSubmit, FramePart::kSubmit},
      {WaitCause::kScreenshot, FramePart::kScreenshot}, {WaitCause::kReport, FramePart::kReport}};
  for (const auto& [cause, part] : own) {
    TestCause(part, [cause = cause](Game& g, int64_t a, int64_t b) { g.lanes->at(kRenderer).Add(cause, a, b); });
  }
  // Its work.
  TestCause(FramePart::kRenderer, [](Game&, int64_t, int64_t) {});
  TestCause(FramePart::kTextures, [](Game&, int64_t, int64_t) {}, {.textures = 6 * kMs});
  TestCause(FramePart::kImages, [](Game&, int64_t, int64_t) {}, {.images = 6 * kMs});
  TestCause(FramePart::kStaging, [](Game&, int64_t, int64_t) {}, {.staging = 6 * kMs});
  TestCause(FramePart::kGaps, [](Game&, int64_t, int64_t) {}, {.short_idle = 6 * kMs});
  // It is idle: the command processor.
  TestCause(FramePart::kProcessor, [](Game& g, int64_t a, int64_t b) { g.lanes->at(kRenderer).Add(WaitCause::kIdle, a, b); });
  TestCause(FramePart::kRegister, [](Game& g, int64_t a, int64_t b) {
    g.lanes->at(kRenderer).Add(WaitCause::kIdle, a, b);
    g.lanes->at(kProcessor).Add(WaitCause::kRegister, a, b);
  });
  // Both are: the title's thread that submitted next.
  const auto idle = [](Game& g, int64_t a, int64_t b, uint8_t kicker) {
    g.lanes->at(kRenderer).Add(WaitCause::kIdle, a, b);
    g.lanes->at(kProcessor).Add(WaitCause::kIdle, a, b, kicker);
  };
  TestCause(FramePart::kTitle, [&](Game& g, int64_t a, int64_t b) { idle(g, a, b, kTitle); });
  const std::pair<WaitCause, FramePart> title[] = {
      {WaitCause::kObject, FramePart::kObject},     {WaitCause::kPacer, FramePart::kPacer},
      {WaitCause::kDelay, FramePart::kDelay},       {WaitCause::kCardStep, FramePart::kCardStep},
      {WaitCause::kFile, FramePart::kFile},         {WaitCause::kAllocation, FramePart::kAllocation}};
  for (const auto& [cause, part] : title) {
    TestCause(part, [&, cause = cause](Game& g, int64_t a, int64_t b) {
      idle(g, a, b, kTitle);
      g.lanes->at(kTitle).Add(cause, a, b);
    });
    // Another thread of the title waiting then is no cause.
    TestCause(FramePart::kTitle, [&, cause = cause](Game& g, int64_t a, int64_t b) {
      idle(g, a, b, kTitle);
      g.lanes->at(kOther).Add(cause, a, b);
    });
  }
  // Without a cause: nobody known submitted next; the time shared between parts, none of them half of it.
  TestCause(FramePart::kUnknown, [&](Game& g, int64_t a, int64_t b) { idle(g, a, b, WaitLanes::kNone); });
  TestCause(FramePart::kUnknown, [&](Game& g, int64_t a, int64_t) {
    g.lanes->at(kRenderer).Add(WaitCause::kFreeBatch, a, a + 2 * kMs);
    g.lanes->at(kRenderer).Add(WaitCause::kPresent, a + 2 * kMs, a + 4 * kMs);
    g.lanes->at(kRenderer).Add(WaitCause::kPipeline, a + 4 * kMs, a + 6 * kMs);
  });
}

// The renderer on the command processor's thread: its idle time is the title's.
void TestOneThread() {
  WaitLanes& lanes = *new WaitLanes;
  lanes.SetProcessor(kRenderer);
  lanes.at(kRenderer).Add(WaitCause::kIdle, kMs, 5 * kMs, kTitle);
  lanes.at(kTitle).Add(WaitCause::kObject, 2 * kMs, 4 * kMs);
  FrameCost c;
  SplitFrame(lanes, kRenderer, kMs, 7 * kMs, 0, 0, 0, 0, c);
  CHECK(Part(c, FramePart::kObject) == 2 * kMs && Part(c, FramePart::kTitle) == 2 * kMs);
  CHECK(Part(c, FramePart::kRenderer) == 2 * kMs && Sum(c) == 6 * kMs);
  delete &lanes;
}

void TestLanes() {
  auto lanes = std::make_unique<WaitLanes>();
  WaitLane& r = lanes->at(kRenderer);
  // A wait inside another is the outer one's; short ones are left in the running time.
  CHECK(r.Begin(WaitCause::kScreenshot, 1 * kMs));
  CHECK(!r.Begin(WaitCause::kReadBack, 2 * kMs));
  r.Add(WaitCause::kReadBack, 2 * kMs, 3 * kMs);
  r.End(4 * kMs);
  r.Add(WaitCause::kPresent, 5 * kMs, 5 * kMs + WaitLane::kShortest - 1);
  r.Add(WaitCause::kIdle, 6 * kMs, 6 * kMs + 1000);
  CHECK(r.short_idle() == 1000);
  FrameCost c;
  SplitFrame(*lanes, kRenderer, 0, 8 * kMs, r.short_idle(), 0, 0, 0, c);
  CHECK(Part(c, FramePart::kScreenshot) == 3 * kMs && Part(c, FramePart::kReadBack) == 0);
  CHECK(Part(c, FramePart::kPresent) == 0 && Part(c, FramePart::kGaps) == 1000 && Sum(c) == 8 * kMs);
  // Over a frame's two ends: each part to its frame.
  r.Add(WaitCause::kFreeBatch, 9 * kMs, 12 * kMs, 1);
  SplitFrame(*lanes, kRenderer, 8 * kMs, 10 * kMs, 0, 0, 0, 0, c);
  CHECK(Part(c, FramePart::kFreeBatch) == kMs && Sum(c) == 2 * kMs && c.awaited_ago == 1);
  SplitFrame(*lanes, kRenderer, 10 * kMs, 13 * kMs, 0, 0, 0, 0, c);
  CHECK(Part(c, FramePart::kFreeBatch) == 2 * kMs && Sum(c) == 3 * kMs);
  // A wait still open.
  lanes->SetProcessor(kProcessor);
  r.Add(WaitCause::kIdle, 14 * kMs, 16 * kMs);
  CHECK(lanes->at(kProcessor).Begin(WaitCause::kRegister, 15 * kMs));
  SplitFrame(*lanes, kRenderer, 13 * kMs, 17 * kMs, 0, 0, 0, 0, c);
  CHECK(Part(c, FramePart::kRegister) == kMs && Part(c, FramePart::kProcessor) == kMs && Sum(c) == 4 * kMs);
  // Own work cannot be more than the running time.
  SplitFrame(*lanes, kRenderer, 13 * kMs, 17 * kMs, 0, 100 * kMs, kMs, 0, c);
  CHECK(Part(c, FramePart::kTextures) == 2 * kMs && Part(c, FramePart::kImages) == 0 && Sum(c) == 4 * kMs);
  // More waits than the ring holds: what is gone is unknown.
  int64_t t = 20 * kMs;
  for (uint32_t i = 0; i < 2 * WaitLane::kSize; ++i, t += 20000) r.Add(WaitCause::kPresent, t, t + 10000);
  SplitFrame(*lanes, kRenderer, 20 * kMs, t, 0, 0, 0, 0, c);
  CHECK(Sum(c) == t - 20 * kMs);
  CHECK(Part(c, FramePart::kPresent) == int64_t(WaitLane::kSize - 1) * 10000);
  CHECK(Part(c, FramePart::kUnknown) >= int64_t(WaitLane::kSize) * 20000);
  // No lane.
  SplitFrame(*lanes, WaitLanes::kNone, 0, kMs, 0, 0, 0, 0, c);
  CHECK(Part(c, FramePart::kUnknown) == kMs && Sum(c) == kMs);
  // Every lane taken, given back, taken again.
  std::vector<uint8_t> taken;
  for (uint32_t i = 0; i < WaitLanes::kLanes; ++i) taken.push_back(lanes->Take());
  std::sort(taken.begin(), taken.end());
  CHECK(std::adjacent_find(taken.begin(), taken.end()) == taken.end() && taken.back() == WaitLanes::kLanes - 1);
  CHECK(lanes->Take() == WaitLanes::kNone);
  lanes->Give(7);
  CHECK(lanes->Take() == 7);
}

// The card ends a frame's batches while later frames are made: their times go to the frame that submitted them.
void TestCard() {
  CardFrames card;
  SlowFrames slow;
  CardFrames::Times times;
  const auto add = [&](int64_t ns, uint8_t awaited) {
    FrameCost c;
    c.number = card.Close(), c.ns = ns, c.part[size_t(FramePart::kFreeBatch)] = ns, c.awaited_ago = awaited;
    slow.Add(c, card);
    return c.number;
  };
  const uint64_t a = card.Submitted();
  CHECK(card.Submitted() == a);
  CHECK(card.Read(a, times) == CardFrames::State::kPending);
  CHECK(add(5 * kMs, WaitLane::kNoTag) == a);
  const uint64_t b = card.Submitted();
  CHECK(b == a + 1);
  times.total = 4 * kMs, times.kind[1] = 3 * kMs;
  card.Finished(a, &times);  // one of a's two, during b
  CHECK(card.Read(a, times) == CardFrames::State::kPending);
  CHECK(add(9 * kMs, 1) == b);
  CHECK(!slow.Slowest(0).card_known && !slow.Slowest(1).card_known);
  times = {}, times.total = 2 * kMs, times.upload = kMs;
  card.Finished(a, &times);
  times = {}, times.total = 7 * kMs;
  card.Finished(b, &times);
  add(kMs, WaitLane::kNoTag);  // a frame with no batch
  CHECK(slow.Slowest(0).number == b && slow.Slowest(0).card_known && slow.Slowest(0).card_ns == 7 * kMs);
  CHECK(slow.Slowest(0).awaited_card_ns == 6 * kMs);
  CHECK(slow.Slowest(1).number == a && slow.Slowest(1).card_ns == 6 * kMs && slow.Slowest(1).card[1] == 3 * kMs);
  CHECK(slow.Slowest(1).card_upload_ns == kMs);
  CHECK(slow.Slowest(2).card_known && slow.Slowest(2).card_ns == 0);
  char text[1536];
  slow.FormatFrame(0, text, sizeof text);
  CHECK(std::strstr(text, "awaited a batch of 1 frame(s) before (6.00 ms on the card)") != nullptr);
  // A batch whose time stamps could not be read: said, not taken for 0; and one never finished.
  const uint64_t d = card.Submitted();
  card.Finished(d, nullptr);
  add(20 * kMs, WaitLane::kNoTag);
  CHECK(card.Read(d, times) == CardFrames::State::kUntimed);
  slow.FormatFrame(0, text, sizeof text);
  CHECK(std::strstr(text, "card: not known") != nullptr);
  const uint64_t e = card.Submitted();
  add(30 * kMs, WaitLane::kNoTag);
  slow.FormatFrame(0, text, sizeof text);
  CHECK(slow.Slowest(0).number == e && std::strstr(text, "card: not known") != nullptr);
  // The ring goes round past it: its end is dropped, later frames still count.
  for (uint32_t i = 0; i < 2 * CardFrames::kFrames; ++i) add(kMs, WaitLane::kNoTag);
  CHECK(card.Read(e, times) == CardFrames::State::kGone);
  times = {}, times.total = 50 * kMs;
  card.Finished(e, &times);
  const uint64_t f = card.Submitted();
  times.total = 3 * kMs;
  card.Finished(f, &times);
  add(40 * kMs, WaitLane::kNoTag);
  CHECK(slow.Slowest(0).number == f && slow.Slowest(0).card_ns == 3 * kMs);
  // A late end for a frame of the period before touches nothing of the new one.
  const uint64_t g = card.Submitted();
  add(kMs, WaitLane::kNoTag);
  slow.Reset();
  CHECK(slow.frames() == 0 && slow.kept() == 0);
  card.Finished(g, &times);
  add(2 * kMs, WaitLane::kNoTag);
  CHECK(slow.frames() == 1 && slow.Slowest(0).card_known && slow.Slowest(0).card_ns == 0);
}

void TestPeriod() {
  // Screenshots: counted apart, whatever they take.
  Game game;
  game.Usual(100);
  game.Frame(50 * kMs, [&](int64_t a, int64_t b) { game.lanes->at(kRenderer).Add(WaitCause::kScreenshot, a, b); }, {}, true);
  CHECK(game.slow.frames() == 100 && game.slow.pictures() == 1 && game.slow.Slowest(0).ns == 2 * kMs);
  CHECK(game.slow.Explain(game.slow.Slowest(0)).usual);
  char text[1536];
  game.slow.FormatPeriod(text, sizeof text);
  CHECK(std::strstr(text, "1 frame(s) with our screenshot, or just after one, left out, the slowest 52.00 ms") != nullptr);
  CHECK(std::strstr(text, "as long as the others 1;") != nullptr);
  // The slowest kept, in order, whatever order they come in.
  SlowFrames slow;
  CardFrames card;
  std::vector<int64_t> all;
  uint32_t seed = 1;
  for (int i = 0; i < 5000; ++i) {
    seed = seed * 1664525u + 1013904223u;
    FrameCost c;
    c.number = card.Close(), c.ns = int64_t(seed >> 8);
    slow.Add(c, card);
    all.push_back(c.ns);
  }
  std::sort(all.rbegin(), all.rend());
  for (uint32_t i = 0; i < SlowFrames::kKept; ++i) CHECK(slow.Slowest(i).ns == all[i]);
  // Nothing to say; a buffer too small; one frame alone has nothing to be compared with.
  SlowFrames none;
  CHECK(none.FormatFrame(0, text, sizeof text) == 0 && text[0] == 0);
  CHECK(none.FormatPeriod(text, sizeof text) == std::strlen(text));
  for (size_t size : {size_t(1), size_t(2), size_t(20), size_t(200)}) {
    std::memset(text, 'x', sizeof text);
    CHECK(slow.FormatFrame(0, text, size) == size - 1 && text[size - 1] == 0 && text[size] == 'x');
  }
  FrameCost c;
  c.number = 1, c.ns = 9 * kMs, c.part[0] = 9 * kMs;
  none.Add(c, card);
  CHECK(none.Explain(c).part == FramePart::kUnknown);
}

// The frames over twice the average with the time of day they ended at, in that order, a clock that starts mid-day or not.
void TestEnds() {
  char text[1536];
  SlowFrames slow;
  CardFrames card;
  CHECK(slow.FormatEnds(0, text, sizeof text) == 0 && text[0] == 0);
  const auto add = [&](int64_t ns, int64_t end) {
    FrameCost c;
    c.number = card.Close(), c.ns = ns, c.end = end;
    slow.Add(c, card);
  };
  constexpr int64_t kSecond = 1000 * kMs;
  for (int i = 0; i < 100; ++i) add(10 * kMs, kSecond + i);
  CHECK(slow.FormatEnds(0, text, sizeof text) == 0);
  const int64_t midnight = -(86390 * kSecond);  // the clock's 0 is at 23:59:50
  add(30 * kMs, 12 * kSecond + 34 * kMs + 560000);  // past the next midnight
  add(70 * kMs, 5 * kSecond + 7 * kMs);
  add(15 * kMs, 6 * kSecond);
  CHECK(slow.FormatEnds(midnight, text, sizeof text) == std::strlen(text));
  CHECK(std::strcmp(text, "Any360: 2 frame(s) over twice the average of 10.83 ms, ended at: 23:59:55.0070 (70.0 ms), "
                          "00:00:02.0345 (30.0 ms)") == 0);
  for (int i = 0; i < 40; ++i) add(400 * kMs, 20 * kSecond + i * kMs);
  slow.FormatEnds(midnight, text, sizeof text);
  CHECK(std::strstr(text, "32 or more frame(s)") != nullptr && std::strlen(text) < sizeof text - 1);
  slow.Reset();
  CHECK(slow.FormatEnds(midnight, text, sizeof text) == 0);
}

// The recorder: the frame with a screenshot and the one after are apart, the next is not.
void TestRecorder() {
  any360::sys::g_wait_lanes.SetOn(true);
  FrameRecorder recorder;
  CardFrames card;
  SlowFrames slow;
  int64_t now = 1000 * kMs;
  const auto frame = [&](int64_t ns) {
    now += ns;
    recorder.Close(now, card, {}, {}, slow);
  };
  frame(0);
  CHECK(slow.frames() == 0);
  frame(2 * kMs);
  recorder.Picture();
  frame(50 * kMs);
  CHECK(slow.pictures() == 1 && slow.frames() == 1);
  frame(9 * kMs);
  CHECK(slow.pictures() == 2 && slow.frames() == 1);
  frame(3 * kMs);
  CHECK(slow.pictures() == 2 && slow.frames() == 2 && slow.Slowest(0).ns == 3 * kMs);
  CHECK(slow.Slowest(0).number == 5 && Sum(slow.Slowest(0)) == 3 * kMs && slow.Slowest(0).end == now);
  any360::sys::g_wait_lanes.SetOn(false);
}

void TestNoAllocation() {
  auto game = std::make_unique<Game>();
  char text[1536];
  const auto before = any360::sys::ThreadAllocations();
  game->Usual(200);
  for (uint32_t i = 0; i < 3; ++i) game->slow.FormatFrame(i, text, sizeof text);
  game->slow.FormatPeriod(text, sizeof text);
  game->slow.Reset();
  CHECK((any360::sys::ThreadAllocations() - before).count == 0);
}

// Read while its owner writes: every split whole, whatever is lost.
void TestThreads() {
  auto lanes = std::make_unique<WaitLanes>();
  std::atomic<bool> stop{false};
  std::atomic<int64_t> written{kMs};
  std::thread owner([&] {
    int64_t t = kMs;
    while (!stop) {
      lanes->at(kRenderer).Begin(WaitCause::kPresent, t);
      lanes->at(kRenderer).End(t + 10000);
      t += 20000;
      written = t;
    }
  });
  for (int i = 0; i < 20000; ++i) {
    const int64_t to = written, from = std::max(kMs, to - 100 * 20000);
    FrameCost c;
    SplitFrame(*lanes, kRenderer, from, to, 0, 0, 0, 0, c);
    CHECK(Sum(c) == to - from);
    CHECK(Part(c, FramePart::kPresent) + Part(c, FramePart::kRenderer) + Part(c, FramePart::kUnknown) == to - from);
    CHECK(Part(c, FramePart::kPresent) <= 100 * 10000);
  }
  stop = true;
  owner.join();
}

template <class F>
double NsEach(uint32_t count, F&& f) {
  double best = 1e30;
  for (int round = 0; round < 15; ++round) {
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < count; ++i) f(i);
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / count);
  }
  return best;
}

void Bench() {
  using any360::sys::WaitScope;
  any360::sys::g_wait_lanes.SetOn(false);
  std::printf("a wait, recording off: %.1f ns\n", NsEach(1'000'000, [](uint32_t) { const WaitScope w(WaitCause::kObject); }));
  std::printf("a kick, recording off: %.1f ns\n", NsEach(1'000'000, [](uint32_t) { any360::sys::NoteKick(); }));
  any360::sys::g_wait_lanes.SetOn(true);
  std::printf("a wait, its two times read: %.1f ns\n", NsEach(1'000'000, [](uint32_t) { const WaitScope w(WaitCause::kObject); }));
  std::printf("a kick: %.1f ns\n", NsEach(1'000'000, [](uint32_t) { any360::sys::NoteKick(); }));
  WaitLane& mine = *any360::sys::MyWaits();
  int64_t t = kMs;
  std::printf("a wait kept, its times given: %.1f ns\n", NsEach(1'000'000, [&](uint32_t) {
    mine.Add(WaitCause::kIdle, t, t + 10000);
    t += 20000;
  }));
  for (const uint32_t waits : {4u, 32u, 128u, 500u}) {
    // A 2 ms frame with this many idle spells of the renderer, each over one of the command processor's.
    auto lanes = std::make_unique<WaitLanes>();
    lanes->SetProcessor(kProcessor);
    const int64_t step = 2 * kMs / 500;
    const int64_t length = step * 3;
    int64_t at = kMs;
    for (uint32_t i = 0; i < waits; ++i, at += 2 * length) {
      lanes->at(kRenderer).Add(WaitCause::kIdle, at, at + length);
      lanes->at(kProcessor).Add(WaitCause::kIdle, at, at + length / 2, kTitle);
      lanes->at(kTitle).Add(WaitCause::kObject, at, at + length / 2);
    }
    CardFrames card;
    SlowFrames slow;
    const double ns = NsEach(20000, [&](uint32_t i) {
      FrameCost c;
      SplitFrame(*lanes, kRenderer, kMs, at, 0, 0, 0, 0, c);
      c.number = card.Submitted(), c.ns += i % 1000;
      CardFrames::Times times;
      times.total = kMs;
      card.Finished(c.number, &times);
      card.Close();
      slow.Add(c, card);
    });
    std::printf("a frame split and kept, %3u idle spells: %.0f ns, %.3f%% of 2 ms\n", waits, ns, ns / 2e4);
  }
  any360::sys::g_wait_lanes.SetOn(false);
}

}  // namespace

int main(int argc, char** argv) {
  TestCauses();
  TestOneThread();
  TestLanes();
  TestCard();
  TestPeriod();
  TestEnds();
  TestRecorder();
  TestNoAllocation();
  TestThreads();
  if (argc > 1 && !std::strcmp(argv[1], "--bench")) Bench();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures != 0;
}
