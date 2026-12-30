// The least work of one call, from the title's own function on one state, and its time.
// Written: the words the call changes; every implementation stores them. Read: the words that, given another value,
// change something else the call leaves (memory, r3, or a fault); an implementation that does not load one gives the
// same result for two states where the title gives two. Words of the stack and of the image are not counted, nor a word
// whose few other values tried here change nothing: both counts are lower bounds.
// The program: the fewest 32-byte loads and stores that cover those words, straight-line x86-64-v3 made here, with no
// computation, test, byte swap or helper call. No implementation for one core does less.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <vector>

#include <windows.h>

#include "any360/xdk/crt.h"

namespace least_work {

using any360::xdk::Memory;

struct Range {
  uint32_t at, size;
  bool input;  // false: put back before each run and compared, its words not altered (the stack)
};
struct Work {
  std::vector<uint32_t> read, written;  // guest addresses of the words
  std::vector<uint32_t> loads, stores;  // of the 32-byte accesses
  uint32_t commands = 0;                // bytes written in the command buffer
  bool steady = false;                  // two runs from the same bytes left the same bytes
};

using Run = uint64_t (*)(void* context);

inline bool g_searching = false;  // a fault now is a word's answer, not a failure

// The title's code went where its model ends (KeBugCheck, which does not return; an unknown address): in a search the
// call ends here, an answer as a fault is.
constexpr DWORD kLeft = 0xE0360001;
inline void Leave() {
  if (g_searching) RaiseException(kLeft, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}

// The call, or false when it faulted or left its model.
inline bool Guarded(Run run, void* context, uint64_t& result) {
  __try {
    result = run(context);
    return true;
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION || GetExceptionCode() == kLeft ? EXCEPTION_EXECUTE_HANDLER
                                                                                             : EXCEPTION_CONTINUE_SEARCH) {
    return false;
  }
}

inline std::vector<uint32_t> Cover(const std::vector<uint32_t>& words) {
  std::vector<uint32_t> out;
  for (uint32_t at : words)
    if (out.empty() || at - out.back() > 28) out.push_back(at);
  return out;
}

inline Work Find(const Memory& m, const std::vector<Range>& ranges, uint32_t commands, uint32_t commands_end, Run run,
                 void* context) {
  using Bytes = std::vector<std::vector<uint8_t>>;
  const auto take = [&] {
    Bytes b;
    for (const Range& r : ranges) b.emplace_back(m.Host(r.at), m.Host(r.at) + r.size);
    return b;
  };
  const auto put = [&](const Bytes& b) {
    for (size_t i = 0; i < ranges.size(); ++i) std::memcpy(m.Host(ranges[i].at), b[i].data(), b[i].size());
  };
  const auto same = [&](const Bytes& b) {
    for (size_t i = 0; i < ranges.size(); ++i)
      if (ranges[i].input && std::memcmp(m.Host(ranges[i].at), b[i].data(), b[i].size())) return false;
    return true;
  };
  struct Searching {
    Searching() { g_searching = true; }
    ~Searching() { g_searching = false; }
  } const searching;
  Work w;
  uint64_t first = 0, now = 0;
  const Bytes before = take();
  if (!Guarded(run, context, first)) return put(before), w;
  const Bytes after = take();
  put(before);
  w.steady = Guarded(run, context, now) && now == first && same(after);
  for (size_t i = 0; i < ranges.size(); ++i) {
    if (!ranges[i].input) continue;
    for (uint32_t o = 0; o < ranges[i].size; o += 4) {
      if (!std::memcmp(&before[i][o], &after[i][o], 4)) continue;
      const uint32_t at = ranges[i].at + o;
      w.written.push_back(at);
      if (at >= commands && at < commands_end) w.commands += 4;
    }
  }
  // Whether words of [o, o + size) of the range, each xor `flip`, change anything but themselves.
  const auto changes = [&](size_t i, uint32_t o, uint32_t size, uint32_t flip) {
    put(before);
    for (uint32_t k = o; k < o + size; k += 4) {
      uint32_t v;
      std::memcpy(&v, &before[i][k], 4), v ^= flip;
      std::memcpy(m.Host(ranges[i].at + k), &v, 4);
    }
    if (!Guarded(run, context, now) || now != first) return true;
    std::memcpy(m.Host(ranges[i].at + o), &after[i][o], size);
    return !same(after);
  };
  constexpr uint32_t kBlock = 256, kFlips[] = {0xFFFFFFFF, 0x01000000, 0x00000100, 0x00010000, 0x00000001};
  for (size_t i = 0; i < ranges.size() && w.steady; ++i) {
    if (!ranges[i].input) continue;
    for (uint32_t block = 0; block < ranges[i].size; block += kBlock) {
      if (std::none_of(std::begin(kFlips), std::end(kFlips), [&](uint32_t f) { return changes(i, block, kBlock, f); })) continue;
      for (uint32_t o = block; o < block + kBlock; o += 4)
        if (std::any_of(std::begin(kFlips), std::end(kFlips), [&](uint32_t f) { return changes(i, o, 4, f); }))
          w.read.push_back(ranges[i].at + o);
    }
  }
  put(before);
  std::sort(w.read.begin(), w.read.end()), std::sort(w.written.begin(), w.written.end());
  w.loads = Cover(w.read), w.stores = Cover(w.written);
  return w;
}

// vmovdqu ymm0, [rcx + d] a load, vmovdqu [rcx + d], ymm0 a store, ret; rcx: guest address 0x80000000 on the host.
class Program {
 public:
  Program(const Memory& m, const Work& w) : base_(m.base + 0x80000000ull) {
    std::vector<uint8_t> code;
    const auto access = [&](uint8_t op, uint32_t at) {
      const int64_t distance = m.Host(at) - base_;
      const int32_t d = int32_t(distance);
      fits_ &= d == distance;
      for (uint8_t b : {uint8_t(0xC5), uint8_t(0xFE), op, uint8_t(0x81)}) code.push_back(b);
      code.insert(code.end(), reinterpret_cast<const uint8_t*>(&d), reinterpret_cast<const uint8_t*>(&d) + 4);
    };
    for (uint32_t at : w.loads) access(0x6F, at);
    for (uint32_t at : w.stores) access(0x7F, at);
    code.push_back(0xC3);
    size_ = code.size();
    code_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, size_, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    DWORD old;
    if (!code_) return;
    std::memcpy(code_, code.data(), size_);
    if (!VirtualProtect(code_, size_, PAGE_EXECUTE_READ, &old)) fits_ = false;
    FlushInstructionCache(GetCurrentProcess(), code_, size_);
  }
  ~Program() {
    if (code_) VirtualFree(code_, 0, MEM_RELEASE);
  }
  Program(const Program&) = delete;
  Program& operator=(const Program&) = delete;
  bool Ready() const { return code_ && fits_; }
  void operator()() const { reinterpret_cast<void (*)(uint8_t*)>(code_)(base_); }

  // ns a call, one after the other with everything in the first cache: the fastest of the runs.
  double Fastest() const {
    double best = 1e30;
    for (int run = 0; run < 400; ++run) {
      const auto from = std::chrono::steady_clock::now();
      for (int i = 0; i < 2048; ++i) (*this)();
      best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - from).count() / 2048);
    }
    return best;
  }

 private:
  uint8_t *base_, *code_ = nullptr;
  size_t size_ = 0;
  bool fits_ = true;
};

}  // namespace least_work
