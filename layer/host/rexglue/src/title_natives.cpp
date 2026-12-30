#include "any360/host/title_natives.h"
#include "any360/host/guest_fpscr.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/xmemory.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <mutex>

#include "any360/xdk/crt.h"
#include "any360/xdk/ppc_model.h"

REXCVAR_DECLARE(bool, any360_xdk_natives);
REXCVAR_DECLARE(bool, any360_xdk_verify);
REXCVAR_DEFINE_STRING(any360_title_skip, "", "Kernel",
                      "Any360: the title's own functions replaced by its port that run their own code, by address, "
                      "comma-separated (8269EB80,8270A590); all: every one");

namespace any360::host::rexglue::title {

namespace {

constexpr uint32_t kMargin = 256;  // bytes looked at on each side of a named range
constexpr int kTries = 3;          // another thread may write the same memory between the two sides

struct Table {
  std::mutex lock;
  std::vector<Bound*> bound;
};
Table& Bounds() {
  static Table table;
  return table;
}

const char* NameOf(Mode mode) {
  return mode == Mode::kNative   ? "as a host routine"
         : mode == Mode::kVerify ? "both ways, compared (any360_xdk_verify)"
                                 : "its own code";
}

bool Skipped(uint32_t address) {
  std::string skip = REXCVAR_GET(any360_title_skip);
  skip.erase(std::remove_if(skip.begin(), skip.end(), [](unsigned char c) { return std::isspace(c); }), skip.end());
  std::transform(skip.begin(), skip.end(), skip.begin(), [](unsigned char c) { return char(std::toupper(c)); });
  return skip == "ALL" || ("," + skip + ",").find(fmt::format(",{:08X},", address)) != std::string::npos;
}

Mode Resolve(Bound& bound) {
  const Mode mode = !REXCVAR_GET(any360_xdk_natives) || Skipped(bound.address) ? Mode::kOriginal
                    : REXCVAR_GET(any360_xdk_verify)                           ? Mode::kVerify
                                                                               : Mode::kNative;
  Mode expected = Mode::kUnresolved;
  if (bound.mode.compare_exchange_strong(expected, mode)) {
    REXLOG_INFO("Any360 title natives: {:08X} ({}) runs {}", bound.address, bound.name, NameOf(mode));
  }
  return mode;
}

struct Bytes {
  uint32_t at;
  std::vector<uint8_t> bytes;
};
using Saved = std::vector<Bytes>;

any360::xdk::Memory MemoryAt(uint8_t* base) {
  any360::xdk::Memory m;
  m.base = base;
  m.physical_offset = uint32_t(rex::memory::GuestPtr<uint8_t*>(base, 0xE0000000u) - (base + 0xE0000000u));
  return m;
}

Saved Take(const any360::xdk::Memory& m, const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  Saved saved;
  for (const auto& [at, size] : ranges) saved.push_back({at, {m.Host(at), m.Host(at) + size}});
  return saved;
}
void Put(const any360::xdk::Memory& m, const Saved& saved) {
  for (const Bytes& s : saved) std::memcpy(m.Host(s.at), s.bytes.data(), s.bytes.size());
}
// The first address whose byte is not the saved one, but those of `except`; false when there is none.
bool Changed(const any360::xdk::Memory& m, const Saved& saved, const std::vector<std::pair<uint32_t, uint32_t>>& except,
             uint32_t& where) {
  for (const Bytes& s : saved) {
    const uint8_t* const now = m.Host(s.at);
    for (uint32_t i = 0; i < s.bytes.size(); ++i) {
      if (now[i] == s.bytes[i]) continue;
      where = s.at + i;
      if (std::none_of(except.begin(), except.end(), [&](const auto& r) { return where - r.first < r.second; })) return true;
    }
  }
  return false;
}
// The bytes beside the named ranges, within the 4 KB pages they touch.
std::vector<std::pair<uint32_t, uint32_t>> Beside(const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  std::vector<std::pair<uint32_t, uint32_t>> beside;
  for (const auto& [at, size] : ranges) {
    const uint32_t before = std::min(kMargin, at & 0xFFFu), end = at + size;
    const uint32_t after = std::min(kMargin, (0u - end) & 0xFFFu);
    if (before) beside.emplace_back(at - before, before);
    if (after) beside.emplace_back(end, after);
  }
  return beside;
}

std::string RegisterDifference(const PPCContext& own, const PPCContext& mine, bool returns) {
  auto& a = const_cast<PPCContext&>(own);
  auto& b = const_cast<PPCContext&>(mine);
  using namespace any360::xdk::ppc_model;
  for (int n = 1; n < 32; ++n) {
    const bool kept = n == 1 || n == 2 || n >= 13, result = n == 3 && returns;
    if ((kept || result) && GprOf(a, n).u64 != GprOf(b, n).u64) {
      return fmt::format("r{}: own {:X}, native {:X}", n, GprOf(a, n).u64, GprOf(b, n).u64);
    }
    if ((n >= 14 || (n == 1 && returns)) && FprOf(a, n).u64 != FprOf(b, n).u64) {
      return fmt::format("f{}: own {:016X}, native {:016X}", n, FprOf(a, n).u64, FprOf(b, n).u64);
    }
  }
  for (int n = 64; n < 128; ++n) {
    if (std::memcmp(VrOf(a, n).u32, VrOf(b, n).u32, 16) != 0) return fmt::format("v{}", n);
  }
  if ((own.fpscr.csr ^ mine.fpscr.csr) & kGuestFpscrMask<PPCFPSCRRegister>) return "fpscr";
  return {};
}

void Verify(Bound& bound, PPCContext& ctx, uint8_t* base) {
  const any360::xdk::Memory m = MemoryAt(base);
  const PPCContext entry = ctx;
  Writes writes;
  bound.writes(entry, base, writes);
  const auto& ranges = writes.ranges;
  const bool plain = std::all_of(ranges.begin(), ranges.end(),
                                 [](const auto& r) { return any360::xdk::IsPlainMemory(r.first, r.second); });
  if (!plain) {
    bound.declined.fetch_add(1, std::memory_order_relaxed);
    bound.original(ctx, base);
    return;
  }
  const auto beside = Beside(ranges);
  const Saved before = Take(m, ranges);
  Saved own;
  std::string differs;
  bool taken = true;
  for (int tries = 0; tries < kTries; ++tries) {
    differs.clear();
    uint32_t at = 0;
    if (tries) Put(m, before);
    ctx = entry;
    ctx.fpscr.setcsr(ctx.fpscr.csr);
    Saved around = Take(m, beside);
    bound.original(ctx, base);
    if (Changed(m, around, ranges, at)) differs = fmt::format("its own code wrote {:08X}, outside the ranges named", at);
    own = Take(m, ranges);
    Put(m, before);
    PPCContext mine = entry;
    mine.fpscr.setcsr(mine.fpscr.csr);
    around = Take(m, beside);
    taken = bound.native(mine, base);
    if (Changed(m, around, ranges, at)) {
      differs = fmt::format("the native wrote {:08X}, outside the ranges named", at);
    } else if (!taken) {
      if (Changed(m, before, {}, at)) differs = fmt::format("the native declined after writing {:08X}", at);
      else if (std::memcmp(&mine, &entry, sizeof mine) != 0) differs = "the native declined after changing a register";
    } else if (differs.empty() && Changed(m, own, {}, at)) {
      differs = fmt::format("memory at {:08X}: own {:02X}, native {:02X}", at, [&] {
        for (const Bytes& s : own) if (at - s.at < s.bytes.size()) return s.bytes[at - s.at];
        return uint8_t(0);
      }(), *m.Host(at));
    } else if (differs.empty()) {
      differs = RegisterDifference(ctx, mine, bound.returns);
    }
    if (differs.empty()) break;
  }
  Put(m, own);
  ctx.fpscr.setcsr(ctx.fpscr.csr);
  if (!taken && differs.empty()) {
    bound.declined.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint64_t verified = bound.verified.fetch_add(1, std::memory_order_relaxed) + 1;
  if (!differs.empty() && bound.different.fetch_add(1, std::memory_order_relaxed) < 20) {
    REXLOG_ERROR("Any360 title natives: {:08X} ({}) differs from the function's own code: r3 {:08X} r4 {:08X} r5 {:08X} "
                 "r6 {:08X} lr {:08X}: {}",
                 bound.address, bound.name, entry.r3.u32, entry.r4.u32, entry.r5.u32, entry.r6.u32, uint32_t(entry.lr), differs);
  }
  if (verified == 1 || verified == 1000 || verified % 1000000 == 0) REXLOG_INFO("{}", Report());
}

}  // namespace

Bound::Bound(uint32_t address, const char* name, GuestFunction original, Native native, NativeWrites writes, bool returns)
    : address(address), name(name), original(original), native(native), writes(writes), returns(returns) {
  Table& table = Bounds();
  std::lock_guard<std::mutex> hold(table.lock);
  table.bound.push_back(this);
}

void RunSlow(Bound& bound, PPCContext& ctx, uint8_t* base) {
  Mode mode = bound.mode.load(std::memory_order_relaxed);
  if (mode == Mode::kUnresolved) mode = Resolve(bound);
  if (mode == Mode::kVerify) return Verify(bound, ctx, base);
  if (mode == Mode::kNative) return Run(bound, ctx, base);
  bound.original(ctx, base);
}

std::string Report() {
  Table& table = Bounds();
  std::lock_guard<std::mutex> hold(table.lock);
  std::string text;
  for (const Bound* b : table.bound) {
    const Mode mode = b->mode.load(std::memory_order_relaxed);
    text += fmt::format("{}{:08X} ({}) ", text.empty() ? "Any360 title natives: " : "; ", b->address, b->name);
    if (mode == Mode::kUnresolved) {
      text += "no call so far";
      continue;
    }
    const Counts c = b->counts();
    text += mode == Mode::kOriginal ? "its own code" : fmt::format("{} left to its own code", c.declined);
    if (mode == Mode::kVerify) text += fmt::format(", {} compared, {} different", c.verified, c.different);
  }
  return text;
}

}  // namespace any360::host::rexglue::title
