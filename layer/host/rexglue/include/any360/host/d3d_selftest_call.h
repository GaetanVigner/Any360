// One call of a self-test case (d3d_selftest.h) run both ways and compared, and a case's result: what
// src/d3d_selftest.cpp does with each case, apart from its slices, its clock and its memory.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <vector>

#include <xmmintrin.h>

#include "any360/sys/alloc_meter.h"
#include "d3d_selftest.h"
#include "d3d_wait_watch.h"

ANY360_IMAGE_LOCAL_BEGIN
namespace any360::host::rexglue::d3d {

// A guest range's bytes.
struct Region {
  uint32_t at, bytes;
};
inline std::vector<uint8_t> Read(const std::vector<Region>& regions) {
  size_t total = 0;
  for (const Region& r : regions) total += r.bytes;
  std::vector<uint8_t> out(total);
  size_t at = 0;
  for (const Region& r : regions) std::memcpy(out.data() + at, g_selftest_memory.Host(r.at), r.bytes), at += r.bytes;
  return out;
}
inline void Write(const std::vector<Region>& regions, const std::vector<uint8_t>& bytes) {
  size_t at = 0;
  for (const Region& r : regions) std::memcpy(g_selftest_memory.Host(r.at), bytes.data() + at, r.bytes), at += r.bytes;
}
// The first byte that differs: its address, or false.
inline bool FirstDifference(const std::vector<Region>& regions, const std::vector<uint8_t>& a,
                            const std::vector<uint8_t>& b, uint32_t& address) {
  size_t at = 0;
  for (const Region& r : regions) {
    for (uint32_t i = 0; i < r.bytes; ++i) {
      if (a[at + i] != b[at + i]) {
        address = r.at + i;
        return true;
      }
    }
    at += r.bytes;
  }
  return false;
}

// Whether two sides whose bytes differ do so by a signalling NaN's quiet bit alone (CopiedFloat): the replacement has
// the input's bits in both words, the original the same bits and the quiet bit, every other byte is equal.
inline bool QuietBitAlone(const std::vector<Region>& regions, const CopiedFloat& copied, std::vector<uint8_t> original,
                          const std::vector<uint8_t>& replacement) {
  if (!SignallingNan(copied.bits)) return false;
  for (const uint32_t word : copied.at) {
    size_t at = 0;
    const Region* in = nullptr;
    for (const Region& r : regions) {
      if (word >= r.at && word - r.at + 4 <= r.bytes) {
        in = &r;
        break;
      }
      at += r.bytes;
    }
    if (!in) return false;
    at += word - in->at;
    for (uint32_t i = 0; i < 4; ++i) {
      const uint32_t shift = 24 - 8 * i;
      if (replacement[at + i] != uint8_t(copied.bits >> shift)) return false;
      if (original[at + i] != uint8_t((copied.bits | kQuietBit) >> shift)) return false;
      original[at + i] = replacement[at + i];
    }
  }
  return original == replacement;
}

inline const char* R3Differs(const PPCContext& a, const PPCContext& b) { return a.r3.u64 != b.r3.u64 ? "r3" : nullptr; }

// The registers a case's calls start from, on the thread that runs this slice: r13 names the thread's PCR, by which the
// title's critical sections know their owner. Slices of one case may run on several of the title's threads.
inline void RunOnThread(PPCContext& seed, const PPCContext& thread) { seed.r13 = thread.r13; }

// The memory of a case's calls.
struct CallMemory {
  std::vector<Region> compared;
  std::vector<Region> restored;  // put back between the two sides: the compared ones and the stack below the call's
};
// The device copy, the scratch, the 4 KB from the stack pointer up (the caller's frames) and, for a case that uses it,
// the physical memory. Below the stack pointer: the callee's own, not compared, but each side finds it as the other
// did (a function may read what an earlier call left there).
inline CallMemory MemoryOf(const Case& c, const CallSetup& s) {
  CallMemory m;
  m.compared = {{s.device, kDeviceBytes}, {s.scratch, kScratchBytes}, {s.stack, 0x1000}};
  if (c.physical && s.physical) m.compared.push_back({s.physical, kPhysicalBytes});
  m.restored = m.compared;
  m.restored.push_back({s.stack - 0x2000, 0x2000});
  return m;
}

struct Result {
  std::string name;
  uint64_t calls = 0, declined = 0;
  uint64_t different = 0;  // each time the call is run, or in one of the runs again
  uint64_t once = 0;       // different the first time, the same each time the call is run again
  uint64_t expected = 0;   // different by a signalling NaN's quiet bit alone (QuietBitAlone), in no other count
  double original_ns = 0, native_ns = 0;
  // Host heap allocations of each side over its compared calls (any360/sys/alloc_meter.h), a call's first run only; the
  // title's guest heap is guest memory, not counted here.
  any360::sys::AllocCounts original_alloc, native_alloc;
  uint64_t native_calls = 0;  // the compared calls the replacement took
  std::vector<uint32_t> own_output;   // the bytes each compared call of the original changed
  std::vector<uint32_t> mine_output;  // and of the replacement (before either is normalized)
  std::string first_difference, first_once;
  // The next different calls, of both sorts: call number and where, kNextListed at most.
  std::string next;
  uint32_t next_listed = 0;
  uint64_t declined_dirty = 0;  // declined calls that left memory or a register changed
  std::string first_dirty;
};

// The MXCSR a context says it has: the recompiled code keeps the flush-to-zero bits cached in the context and sets
// MXCSR only when the cache differs (disableFlushMode), so each side starts with the MXCSR its context claims (else a
// side left with flush on by the one before would flush a denormal its code means to keep).
inline void SyncCsr(const PPCContext& ctx) { _mm_setcsr(ctx.fpscr.csr); }

// Whether the title's layout has every field the case's inputs and comparison use: the setup drawn kRehearsals times
// on random scratch, drawn again every kSameScratch calls (a word of it can decide a path), without a call, the memory
// and the generator put back. What it lacks is in s.missing.
constexpr uint32_t kRehearsals = 256, kSameScratch = 16;
inline bool Rehearse(const Case& c, CallSetup& s, const PPCContext& seed, const CallMemory& memory) {
  const std::vector<uint8_t> before = Read(memory.restored);
  const std::mt19937_64 rng = *s.rng;
  for (uint32_t i = 0; i < kRehearsals; ++i) {
    for (uint32_t at = 0; i % kSameScratch == 0 && at < kScratchBytes; at += 8) {
      const uint64_t v = (*s.rng)();
      std::memcpy(g_selftest_memory.Host(s.scratch) + at, &v, 8);
    }
    PPCContext call = seed;
    s.call = i;
    c.setup(s, call);
    if (c.normalize && !s.missing.Any()) c.normalize(s, call);
  }
  *s.rng = rng;
  Write(memory.restored, before);
  return !s.missing.Any();
}

// The self-test's own calls: a GPU wait one of them reaches ends at its first step, and is told.
class WatchedWaits {
 public:
  WatchedWaits() : watch_(xdk::D3dWatchedWaits()) { watch_.on = true, watch_.steps = 0; }
  ~WatchedWaits() { watch_.on = false; }
  WatchedWaits(const WatchedWaits&) = delete;
  WatchedWaits& operator=(const WatchedWaits&) = delete;
  bool Reached() const { return watch_.steps != 0; }

 private:
  xdk::D3dWaitWatch& watch_;
};

// One side of a call from the memory `before` (which is there when it starts) and the registers `call`; the memory put
// back after. False: the replacement declined.
struct SideCost {
  any360::sys::AllocCounts allocated;
  uint32_t changed = 0;  // the bytes it changed
};
struct SideResult {
  PPCContext after;
  std::vector<uint8_t> bytes;
};
inline bool RunSide(const Case& c, CallSetup& s, uint8_t* base, const CallMemory& memory, const PPCContext& call,
                    const std::vector<uint8_t>& before, bool original, SideResult& out, SideCost* cost = nullptr) {
  out.after = call;
  std::vector<uint8_t> unchanged;
  if (cost) unchanged = Read(memory.compared);
  bool taken = true;
  const any360::sys::AllocCounts start = any360::sys::ThreadAllocations();
  SyncCsr(out.after);
  {
    const WatchedWaits waits;
    if (original) c.original(out.after, base);
    else taken = c.native(out.after, base);
    if (waits.Reached()) s.waited = original ? CallSetup::Waited::kOriginal : CallSetup::Waited::kReplacement;
  }
  const any360::sys::AllocCounts spent = any360::sys::ThreadAllocations() - start;
  if (cost) {
    cost->allocated = spent;
    const std::vector<uint8_t> changed = Read(memory.compared);
    for (size_t i = 0; i < changed.size(); ++i) cost->changed += changed[i] != unchanged[i];
  }
  if (taken) {
    if (c.normalize) c.normalize(s, out.after);
    out.bytes = Read(memory.compared);
  }
  Write(memory.restored, before);
  return taken;
}

inline std::string DescribeDifference(uint32_t number, const PPCContext& call, bool bytes_differ, uint32_t where,
                                      const char* reg) {
  char text[200];
  std::snprintf(text, sizeof text, "call %u: %s%s%s at %08X (r3 %08X r4 %016llX r5 %08X r6 %08X r7 %016llX)", number,
                bytes_differ ? "memory" : "", bytes_differ && reg ? " and " : "", reg ? reg : "", bytes_differ ? where : 0,
                call.r3.u32, static_cast<unsigned long long>(call.r4.u64), call.r5.u32, call.r6.u32,
                static_cast<unsigned long long>(call.r7.u64));
  return text;
}

// A call as its setup left it, run both ways and compared; its count in `r`. A call the two sides leave different is
// run again kReruns times from the same memory and registers.
constexpr int kReruns = 3;
constexpr uint32_t kNextListed = 16;
enum class Compared { kSame, kDifferent, kOnce, kExpected, kDeclined, kNotRun, kWaited };
// A replacement that declines leaves the memory and the registers of the call as they were: the title's code runs on
// them next. The first register of the call it left different, or null.
inline const char* LeftDifferent(const PPCContext& a, const PPCContext& b) {
  if (a.r1.u64 != b.r1.u64) return "r1";
  if (a.r3.u64 != b.r3.u64) return "r3";
  if (a.r4.u64 != b.r4.u64) return "r4";
  if (a.r5.u64 != b.r5.u64) return "r5";
  if (a.r6.u64 != b.r6.u64) return "r6";
  if (a.r7.u64 != b.r7.u64) return "r7";
  if (a.r8.u64 != b.r8.u64) return "r8";
  if (a.r9.u64 != b.r9.u64) return "r9";
  if (a.r10.u64 != b.r10.u64) return "r10";
  if (a.f1.u64 != b.f1.u64) return "f1";
  if (a.f2.u64 != b.f2.u64) return "f2";
  if (a.f3.u64 != b.f3.u64) return "f3";
  if (a.f4.u64 != b.f4.u64) return "f4";
  return nullptr;
}
inline Compared CompareCall(const Case& c, CallSetup& s, uint8_t* base, const CallMemory& memory, const PPCContext& call,
                            uint32_t number, Result& r) {
  if (s.missing.Any()) return Compared::kNotRun;
  const std::vector<uint8_t> before = Read(memory.restored);
  SideResult own, mine;
  SideCost own_cost, mine_cost;
  RunSide(c, s, base, memory, call, before, true, own, &own_cost);
  if (s.waited != CallSetup::Waited::kNo) return Compared::kWaited;
  const bool taken = RunSide(c, s, base, memory, call, before, false, mine, &mine_cost);
  if (s.waited != CallSetup::Waited::kNo) return Compared::kWaited;
  r.own_output.push_back(own_cost.changed);
  ++r.calls;
  if (!taken) {
    ++r.declined;
    if (mine_cost.changed || LeftDifferent(mine.after, call)) {
      // Run again: what another thread wrote is not there the second time.
      SideResult again;
      SideCost again_cost;
      if (!RunSide(c, s, base, memory, call, before, false, again, &again_cost)) {
        const char* const left = LeftDifferent(again.after, call);
        if ((again_cost.changed || left) && r.declined_dirty++ == 0) {
          r.first_dirty = "call " + std::to_string(number) + ": " + (left ? std::string(left) : std::to_string(again_cost.changed) + " bytes");
        }
      }
    }
    return Compared::kDeclined;
  }
  r.original_alloc.bytes += own_cost.allocated.bytes, r.original_alloc.count += own_cost.allocated.count;
  r.native_alloc.bytes += mine_cost.allocated.bytes, r.native_alloc.count += mine_cost.allocated.count;
  r.mine_output.push_back(mine_cost.changed);
  ++r.native_calls;
  const auto differs = c.differs ? c.differs : &R3Differs;
  uint32_t where = 0;
  const bool bytes_differ = FirstDifference(memory.compared, own.bytes, mine.bytes, where);
  const char* const reg = differs(mine.after, own.after);
  if (!bytes_differ && !reg) return Compared::kSame;
  if (!reg && c.copied && QuietBitAlone(memory.compared, c.copied(s, call), own.bytes, mine.bytes)) {
    ++r.expected;
    return Compared::kExpected;
  }
  bool again = false;
  for (int i = 0; i < kReruns && !again; ++i) {
    SideResult own_again, mine_again;
    uint32_t at = 0;
    Write(memory.restored, before);
    RunSide(c, s, base, memory, call, before, true, own_again);
    if (s.waited != CallSetup::Waited::kNo) return Compared::kWaited;
    Write(memory.restored, before);
    again = !RunSide(c, s, base, memory, call, before, false, mine_again) ||
            FirstDifference(memory.compared, own_again.bytes, mine_again.bytes, at) ||
            differs(mine_again.after, own_again.after);
    if (s.waited != CallSetup::Waited::kNo) return Compared::kWaited;
  }
  std::string& first = again ? r.first_difference : r.first_once;
  if ((again ? r.different : r.once)++ == 0) {
    first = DescribeDifference(number, call, bytes_differ, where, reg);
  } else if (r.next_listed < kNextListed) {
    ++r.next_listed;
    char text[64];
    if (bytes_differ) std::snprintf(text, sizeof text, "%scall %u%s at %08X", r.next.empty() ? "" : ", ", number, again ? "" : " (once)", where);
    else std::snprintf(text, sizeof text, "%scall %u%s %s", r.next.empty() ? "" : ", ", number, again ? "" : " (once)", reg);
    r.next += text;
  }
  return again ? Compared::kDifferent : Compared::kOnce;
}

constexpr int kSelfTestCallLongest = 60;

inline double Median(std::vector<uint32_t>& v) {
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  return double(v[v.size() / 2]);
}

// The report's line of a case that ran. Allocated per call, as BenchmarkDotNet reports it: bytes and allocations, each
// side (the calls both made).
inline std::string ReportLine(Result& r) {
  const double n = double(std::max<uint64_t>(r.native_calls, 1));
  char line[512];
  std::snprintf(line, sizeof line, "%-28s %6llu calls, %llu declined, %llu different", r.name.c_str(),
                static_cast<unsigned long long>(r.calls), static_cast<unsigned long long>(r.declined),
                static_cast<unsigned long long>(r.different));
  std::string out = line;
  if (r.expected) {
    out += ", " + std::to_string(r.expected) +
           " expected (signalling NaN: the console keeps the bits, the translation makes it quiet)";
  }
  if (r.once) {
    std::snprintf(line, sizeof line, ", %llu different once, the same when run again", static_cast<unsigned long long>(r.once));
    out += line;
  }
  if (r.declined_dirty) out += ", " + std::to_string(r.declined_dirty) + " DECLINED AFTER WRITING (" + r.first_dirty + ")";
  std::snprintf(line, sizeof line,
                "; median original %.1f ns, native %.1f ns (%.2fx faster); allocated per call: original %.1f B in %.2f, "
                "native %.1f B in %.2f; original's output %.0f B, native's %.0f B (median)",
                r.original_ns, r.native_ns, r.native_ns > 0 ? r.original_ns / r.native_ns : 0.0,
                double(r.original_alloc.bytes) / n, double(r.original_alloc.count) / n, double(r.native_alloc.bytes) / n,
                double(r.native_alloc.count) / n, r.own_output.empty() ? 0.0 : Median(r.own_output),
                r.mine_output.empty() ? 0.0 : Median(r.mine_output));
  out += line;
  if (!r.native_calls) out += "; nothing compared: every call declined";
  if (!r.first_difference.empty()) out += "; first: " + r.first_difference;
  if (!r.first_once.empty()) out += "; first different once: " + r.first_once;
  if (!r.next.empty()) out += "; next: " + r.next;
  return out + "\n";
}
// And of one that did not.
inline std::string NotRunLine(const std::string& name, const MissingFields& missing) {
  char line[64];
  std::snprintf(line, sizeof line, "%-28s ", name.c_str());
  return (name.size() > 28 ? name + " " : std::string(line)) + "not run: the title's D3D layout lacks " + missing.Names() + "\n";
}
// And of one stopped at a call that reached the runtime's GPU wait.
inline std::string WaitedLine(const std::string& name, uint32_t number, bool timed, CallSetup::Waited side) {
  char line[64];
  std::snprintf(line, sizeof line, "%-28s ", name.c_str());
  return (name.size() > 28 ? name + " " : std::string(line)) + "stopped: " + (timed ? "timed" : "compared") + " call " +
         std::to_string(number) + " of the " + (side == CallSetup::Waited::kOriginal ? "original" : "replacement") +
         " reached the runtime's GPU wait, which no GPU ends on the self-test's device; nothing of the case is counted\n";
}
// And of one whose call does not return: the report's last line but one.
inline std::string StuckLine(const std::string& name, bool in_wait, size_t left) {
  return name + " does not return" +
         (in_wait ? ": it goes back to the runtime's GPU wait each time the wait is ended"
                  : " after " + std::to_string(kSelfTestCallLongest) + " s") +
         "; the self-test ends here, " + std::to_string(left) + " cases after it not run\n";
}
// Looked at once a second from another thread: whether the call under way (its number, 0 between calls) has been the
// same for kSelfTestCallLongest looks.
class LongCall {
 public:
  bool Look(uint64_t call) {
    seen_ = call != 0 && call == last_ ? seen_ + 1 : 0;
    last_ = call;
    return seen_ >= kSelfTestCallLongest;
  }

 private:
  uint64_t last_ = 0;
  int seen_ = 0;
};

// The turn of one thread to work on the self-test. Not taken: another thread has it, or this one has already (a
// case's original called a bound function that names the device: the mutex is then not touched).
template <class Mutex>
class SelfTestTurn {
 public:
  explicit SelfTestTurn(Mutex& mutex) : mutex_(mutex), taken_(!inside_ && mutex.try_lock()) {
    if (taken_) inside_ = true;
  }
  ~SelfTestTurn() {
    if (!taken_) return;
    inside_ = false;
    mutex_.unlock();
  }
  SelfTestTurn(const SelfTestTurn&) = delete;
  SelfTestTurn& operator=(const SelfTestTurn&) = delete;
  explicit operator bool() const { return taken_; }

 private:
  static inline thread_local bool inside_ = false;
  Mutex& mutex_;
  bool taken_;
};

// The executable's, once its settings are resolved: with any360_d3d_selftest set, logs WaitingLine when the self-test
// has not started kSelfTestWait seconds later; once it runs, writes the report as it stands and ends the process when one
// call has not returned for kSelfTestCallLongest seconds (StuckLine).
void WatchSelfTest();
bool SelfTestAsked();
constexpr int kSelfTestWait = 60;
// `cases` registered, by the title and its modules; `seen`: a D3D call that names the device came; the self-test starts
// at the `after`-th.
inline std::string WaitingLine(size_t cases, bool seen, int after) {
  std::string out = "Any360 D3D self-test: not started after " + std::to_string(kSelfTestWait) + " s, " +
                    std::to_string(cases) + " cases of the title and its modules wait: ";
  if (seen) {
    return out + "fewer than " + std::to_string(after) +
           " calls (any360_d3d_selftest_after) of the bound functions that start it have come";
  }
  return out + "no bound function that can start it has been called. Those are the natives D3dSetShaderConstants, "
               "D3dEndVertices, D3dDirtyConstants, D3dDirtyWords and the D3dState setters: bind one the title calls, in the title or in a module";
}

}  // namespace any360::host::rexglue::d3d
ANY360_IMAGE_LOCAL_END
