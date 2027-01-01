// The verify of Lua 5.1.1's luaC_step (any360/host/lua_natives.h, RunLuaVerifySlow). The native runs on a thread of
// its own, on a shadow of the guest memory: pages at the same offsets in another reservation, each copied the first time
// the native reaches it. The two threads never run at once.
#include "any360/host/rexglue.h"
#include "any360/host/xdk_natives.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <semaphore>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

REXCVAR_DEFINE_INT32(any360_lua_gc_verify_step, 1, "Kernel",
                     "Any360: under any360_xdk_verify, one step of Lua's collector in this many is verified, the others "
                     "run the title's code");

namespace any360::host::rexglue::xdk {
namespace {

std::atomic<uint64_t> g_steps{0}, g_compared{0}, g_different{0}, g_calls{0}, g_unverified{0};
std::atomic<bool> g_unavailable_logged{false};

void Unavailable(const char* why) {
  if (!g_unavailable_logged.exchange(true)) REXLOG_ERROR("Any360 Lua verify: nothing is compared: {}", why);
}

#if defined(_WIN32)

constexpr const char* kCalleeNames[kLuaCalleeCount] = {
    "markroot",        "atomic",           "GCTM",          "luaS_resize",    "luaM_toobig",
    "luaM_realloc_",   "luaD_reallocCI",   "luaD_reallocstack", "luaF_freeupval", "luaF_freeproto",
    "luaE_freethread", "luaF_freeclosure", "luaH_free"};
constexpr size_t kPage = 4096, kReserve = 0x100020000ull, kPages = kReserve / kPage, kTouched = 1 << 16;
constexpr uint64_t kStepsLogged = 16;
constexpr uint32_t kBytesLogged = 8;

// Guest memory as the native sees it under the verify.
struct Shadow {
  any360::xdk::Memory real;
  uint8_t* base = nullptr;
  uint8_t* before = nullptr;  // each page as it was copied, to tell who wrote a byte
  uint32_t* seen = nullptr;   // by page: the step that copied it last
  mutable std::vector<size_t> touched;
  uint32_t step = 0;

  bool Reserve() {
    base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kReserve, MEM_RESERVE, PAGE_NOACCESS));
    before = static_cast<uint8_t*>(VirtualAlloc(nullptr, kReserve, MEM_RESERVE, PAGE_NOACCESS));
    seen = static_cast<uint32_t*>(VirtualAlloc(nullptr, kPages * sizeof(uint32_t), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    touched.reserve(kTouched);
    return base && before && seen;
  }
  void Begin(const any360::xdk::Memory& memory) {
    real = memory;
    touched.clear();
    if (!++step) std::memset(seen, 0, kPages * sizeof(uint32_t)), step = 1;
  }
  // A page the host cannot read stays as it was: the native then reads zeroes or an older copy.
  void Copy(size_t page) const {
    MEMORY_BASIC_INFORMATION info;
    const uint8_t* const from = real.base + page * kPage;
    if (!VirtualQuery(from, &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
      return;
    std::memcpy(base + page * kPage, from, kPage);
    std::memcpy(before + page * kPage, base + page * kPage, kPage);
  }
  uint8_t* Host(uint32_t at, uint32_t size = any360::xdk::lua::kHeader) const {
    const size_t offset = size_t(real.Host(at) - real.base);
    const size_t last = std::min((offset + std::max(size, 1u) - 1) / kPage, kPages - 1);
    for (size_t page = offset / kPage; page <= last; ++page) {
      if (seen[page] == step) continue;
      if (!VirtualAlloc(base + page * kPage, kPage, MEM_COMMIT, PAGE_READWRITE) ||
          !VirtualAlloc(before + page * kPage, kPage, MEM_COMMIT, PAGE_READWRITE))
        std::abort();
      seen[page] = step;
      touched.push_back(page);
      Copy(page);
    }
    return base + offset;
  }
  void Refresh() const {
    for (const size_t page : touched) Copy(page);
  }
};

struct Aborted {};
enum class Phase : uint32_t { kIdle, kTitle, kCallee };
struct Session {
  Phase phase = Phase::kIdle;
  uint32_t r1 = 0;
  bool following = false;  // the native is still there to be compared
  bool differs = false;
};
thread_local Session t_session;

class Verifier {
 public:
  static Verifier* Get() {
    static Verifier* const verifier = [] {
      auto* v = new Verifier;  // never destroyed: its thread waits until the process ends
      if (!v->shadow_.Reserve()) return static_cast<Verifier*>(nullptr);
      std::thread([v] { v->Serve(); }).detach();
      return v;
    }();
    return verifier;
  }

  bool Claim() { return !busy_.exchange(true); }
  void Release() { busy_.store(false); }

  // The native to its first call, or to the end of the step.
  void Start(const any360::xdk::Memory& memory, uint32_t state, uint64_t step) {
    shadow_.Begin(memory);
    state_ = state, number_ = step, abort_ = false, done_ = false;
    collector_state_ = *memory.Host(Big(memory.Host(state + any360::xdk::lua::kGlobal)) + any360::xdk::lua::kGcState);
    Resume();
  }
  // Ends the native where it stands.
  void Stop() {
    if (done_) return;
    abort_ = true;
    Resume();
  }
  void Callee(PPCContext& ctx, uint32_t what) {
    const uint32_t title[4] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32};
    if (done_ || what_ != what || std::memcmp(title, args_, 4 * kLuaCalleeArguments[what])) {
      if (Differ()) {
        REXLOG_ERROR(
            "Any360 Lua verify: step {} (state {}): the title calls {}({:08X}, {:08X}, {:08X}, {:08X}), the native {} "
            "({:08X}, {:08X}, {:08X}, {:08X})",
            number_, collector_state_, kCalleeNames[what], title[0], title[1], title[2], title[3],
            done_ ? "had ended" : kCalleeNames[what_], args_[0], args_[1], args_[2], args_[3]);
      }
      t_session.following = false;
      Stop();
      return;
    }
    g_calls.fetch_add(1, std::memory_order_relaxed);
    Compare(kCalleeNames[what]);
  }
  void Returned(uint32_t result) {
    result_ = result;
    Resume();
  }
  void End() {
    if (!done_) {
      if (Differ()) {
        REXLOG_ERROR("Any360 Lua verify: step {} (state {}): the title has ended, the native calls {}", number_,
                     collector_state_, kCalleeNames[what_]);
      }
      Stop();
      return;
    }
    Compare("the end");
  }

 private:
  static uint32_t Big(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return __builtin_bswap32(v);
  }

  struct Calls {
    Verifier& v;
    uint32_t Pause(uint32_t what, uint32_t a, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0) {
      v.what_ = what, v.args_[0] = a, v.args_[1] = b, v.args_[2] = c, v.args_[3] = d;
      v.to_title_.release();
      v.to_native_.acquire();
      if (v.abort_) throw Aborted{};
      v.shadow_.Refresh();
      return v.result_;
    }
    void MarkRoot(uint32_t l) { Pause(kLuaMarkRoot, l); }
    void Atomic(uint32_t l) { Pause(kLuaAtomic, l); }
    void Finalise(uint32_t l) { Pause(kLuaFinalise, l); }
    void ResizeStrings(uint32_t l, uint32_t size) { Pause(kLuaResizeStrings, l, size); }
    uint32_t TooBig(uint32_t l) { return Pause(kLuaTooBig, l); }
    uint32_t Realloc(uint32_t l, uint32_t block, uint32_t from, uint32_t to) {
      return Pause(kLuaRealloc, l, block, from, to);
    }
    void ResizeCalls(uint32_t l, uint32_t size) { Pause(kLuaResizeCalls, l, size); }
    void ResizeStack(uint32_t l, uint32_t size) { Pause(kLuaResizeStack, l, size); }
    void FreeUpvalue(uint32_t l, uint32_t o) { Pause(kLuaFreeUpvalue, l, o); }
    void FreePrototype(uint32_t l, uint32_t o) { Pause(kLuaFreePrototype, l, o); }
    void FreeThread(uint32_t l, uint32_t o) { Pause(kLuaFreeThread, l, o); }
    void FreeClosure(uint32_t l, uint32_t o) { Pause(kLuaFreeClosure, l, o); }
    void FreeTable(uint32_t l, uint32_t o) { Pause(kLuaFreeTable, l, o); }
  };

  void Resume() {
    to_native_.release();
    to_title_.acquire();
  }
  void Serve() {
    Calls calls{*this};
    for (;;) {
      to_native_.acquire();
      if (!abort_) {
        try {
          any360::xdk::LuaStep(shadow_, calls, state_);
        } catch (const Aborted&) {
        }
      }
      done_ = true;
      to_title_.release();
    }
  }

  // Counts the step once as different; whether to log it.
  bool Differ() {
    if (!t_session.differs) t_session.differs = true, logged_ = g_different.fetch_add(1, std::memory_order_relaxed);
    return logged_ < kStepsLogged;
  }
  // Every byte of the pages the native reached, the copy against the real memory.
  void Compare(const char* where) {
    uint64_t native_wrote = 0, title_only = 0;
    uint32_t listed = 0;
    for (const size_t page : shadow_.touched) {
      const uint8_t *mine = shadow_.base + page * kPage, *was = shadow_.before + page * kPage,
                    *real = shadow_.real.base + page * kPage;
      MEMORY_BASIC_INFORMATION info;
      if (!VirtualQuery(real, &info, sizeof(info)) || info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        continue;
      if (!std::memcmp(mine, real, kPage)) continue;
      for (size_t i = 0; i < kPage; ++i) {
        if (mine[i] == real[i]) continue;
        ++(mine[i] != was[i] ? native_wrote : title_only);
        if (listed < kBytesLogged && Differ()) {
          ++listed;
          const size_t offset = page * kPage + i;
          REXLOG_ERROR("Any360 Lua verify: step {} (state {}), at {}: {:08X} was {:02X}, native {:02X}, title {:02X}",
                       number_, collector_state_, where,
                       uint32_t(offset >= 0xE0000000u + shadow_.real.physical_offset ? offset - shadow_.real.physical_offset : offset),
                       was[i], mine[i], real[i]);
        }
      }
    }
    if ((native_wrote || title_only) && Differ()) {
      REXLOG_ERROR("Any360 Lua verify: step {} (state {}), at {}: {} bytes the native wrote differ, {} only the title wrote",
                   number_, collector_state_, where, native_wrote, title_only);
    }
  }

  std::binary_semaphore to_native_{0}, to_title_{0};
  std::atomic<bool> busy_{false};
  Shadow shadow_;
  uint32_t state_ = 0, what_ = 0, args_[4] = {}, result_ = 0, collector_state_ = 0;
  uint64_t number_ = 0, logged_ = 0;
  bool abort_ = false, done_ = true;
};

void LogTotals() {
  REXLOG_INFO("Any360 Lua verify: {} steps, {} compared, {} different, {} calls of the title met, {} not verified",
              g_steps.load(), g_compared.load(), g_different.load(), g_calls.load(), g_unverified.load());
}

// Ends a session, however the title's code was left.
struct Ending {
  Verifier& verifier;
  ~Ending() {
    verifier.Stop();
    t_session = {};
    verifier.Release();
  }
};

#endif

}  // namespace

LuaVerifyCounts LuaVerifyTotals() {
  return {g_steps.load(), g_compared.load(), g_different.load(), g_calls.load(), g_unverified.load()};
}

#if defined(_WIN32)

void RunLuaVerifySlow(PPCContext& ctx, uint8_t* base, GuestFunction original, bool hooked) {
  const uint64_t step = g_steps.fetch_add(1, std::memory_order_relaxed);
  if (t_session.phase != Phase::kIdle) {
    // A step inside a finaliser runs below its caller's frame; one at or above it means the outer one was left by a
    // jump of the title's and is over.
    if (ctx.r1.u32 < t_session.r1) return original(ctx, base);
    Verifier* const left = Verifier::Get();
    left->Stop();
    t_session = {};
    left->Release();
  }
  const uint32_t every = uint32_t(std::max(REXCVAR_GET(any360_lua_gc_verify_step), 1));
  if (step % every) return original(ctx, base);
  Verifier* const verifier = Verifier::Get();
  if (!hooked || !verifier) {
    Unavailable(hooked ? "no address space for the copy"
                       : "bind it with ANY360_XDK_BIND_LUA_STEP_511_VERIFIABLE, which binds its thirteen functions too");
    g_unverified.fetch_add(1, std::memory_order_relaxed);
    return original(ctx, base);
  }
  if (!verifier->Claim()) {
    g_unverified.fetch_add(1, std::memory_order_relaxed);
    return original(ctx, base);
  }
  static const bool at_exit = !std::atexit(&LogTotals);
  static_cast<void>(at_exit);
  const Ending ending{*verifier};
  t_session = {Phase::kTitle, ctx.r1.u32, true, false};
  verifier->Start(g_memory, ctx.r3.u32, step);
  original(ctx, base);
  if (t_session.following) verifier->End();
  if (!(g_compared.fetch_add(1, std::memory_order_relaxed) % 10000)) LogTotals();
}

void RunLuaCalleeSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t what) {
  if (t_session.phase != Phase::kTitle) return original(ctx, base);
  Verifier* const verifier = Verifier::Get();
  if (t_session.following) verifier->Callee(ctx, what);
  t_session.phase = Phase::kCallee;
  original(ctx, base);
  t_session.phase = Phase::kTitle;
  if (t_session.following) verifier->Returned(ctx.r3.u32);
}

#else

void RunLuaVerifySlow(PPCContext& ctx, uint8_t* base, GuestFunction original, bool) {
  g_steps.fetch_add(1, std::memory_order_relaxed);
  g_unverified.fetch_add(1, std::memory_order_relaxed);
  Unavailable("the verify is written for Windows");
  original(ctx, base);
}
void RunLuaCalleeSlow(PPCContext& ctx, uint8_t* base, GuestFunction original, uint32_t) { original(ctx, base); }

#endif

}  // namespace any360::host::rexglue::xdk
