// A guest DLL module's side of module_host.h: the functions its native handlers call out of line, each a jump through
// the executable's table, and the module's copy of the executable's resolved state. Built into each module's library by
// any360_bind_module_targets. The table is looked up when the library loads; a table that is missing or of another
// build stops the title, with what differs, at the first call that needs it.
#include "any360/host/module_host.h"

#include <atomic>
#include <mutex>
#include <vector>

#include <rex/assert.h>
#include <rex/chrono/clock.h>

#if defined(_WIN32)
extern "C" __declspec(dllimport) void* __stdcall GetModuleHandleW(const wchar_t* name);
extern "C" __declspec(dllimport) void* __stdcall GetProcAddress(void* module, const char* name);
#else
#include <dlfcn.h>
#endif

namespace any360::host::rexglue {
namespace xdk {
Mode g_mode = Mode::kUnresolved;
any360::xdk::Memory g_memory;
bool g_unchecked = false;
}  // namespace xdk

namespace {

const ModuleHost* Find() {
  using HostFn = const ModuleHost* (*)();
#if defined(_WIN32)
  auto fn = reinterpret_cast<HostFn>(GetProcAddress(GetModuleHandleW(nullptr), "any360_module_host"));
#else
  auto fn = reinterpret_cast<HostFn>(dlsym(RTLD_DEFAULT, "any360_module_host"));
#endif
  return fn ? fn() : nullptr;
}

void AttachOrStop();
extern ModuleHost g_host;

// Until the executable's table is copied over it, each entry attaches, then makes the call it was made for.
constinit ModuleHost g_host = {
    0,
    0,
    0,
    [](uint8_t* base, SharedState& out) {
      AttachOrStop();
      g_host.state(base, out);
    },
    [](const PPCContext& ctx, uint8_t* base, uint32_t device) -> int64_t {
      AttachOrStop();
      return g_host.first_device(ctx, base, device);
    },
#define ANY360_HOST_RUN(returns, space, name, parameters, arguments) \
  [] parameters -> returns {                                         \
    AttachOrStop();                                                  \
    return g_host.name arguments;                                    \
  },
#define ANY360_HOST_CALL ANY360_HOST_RUN
#include "any360/host/module_host.inc"
#undef ANY360_HOST_CALL
#undef ANY360_HOST_RUN
};

// The module's bindings (ANY360_XDK_BIND's static initializers) until the executable's table is copied over: then
// they go to the executable's list, as the later ones do at once.
struct PendingBound {
  uint32_t address;
  GuestFunction original;
  const char* handler;
};
std::mutex& PendingLock() {
  static std::mutex lock;
  return lock;
}
std::vector<PendingBound>& Pending() {
  static std::vector<PendingBound> pending;
  return pending;
}
void SendPending() {
  std::lock_guard<std::mutex> hold(PendingLock());
  for (const PendingBound& p : Pending()) g_host.RegisterBoundInHost(p.address, p.original, p.handler);
  Pending().clear();
}

void AttachOrStop() {
  const ModuleHost* host = Find();
  if (const std::string problem = ModuleHostProblem(host); !problem.empty()) {
    rex::FatalError("Any360: a guest DLL module's natives: " + problem);
  }
  g_host = *host;
  SendPending();
}

void Adopt(uint8_t* base) {
  SharedState state;
  g_host.state(base, state);
  if (state.mode == xdk::Mode::kUnresolved) return;
  xdk::g_memory = state.memory;
  xdk::g_unchecked = state.unchecked;
  d3d::g_selftest_memory = state.memory;
  std::atomic_thread_fence(std::memory_order_release);
  xdk::g_mode = state.mode;
}

[[maybe_unused]] const bool g_attached = [] {
  const ModuleHost* host = Find();
  if (!ModuleHostProblem(host).empty()) return false;
  g_host = *host;
  SendPending();
  Adopt(nullptr);
  return true;
}();

}  // namespace

namespace xdk {
bool RegisterBound(uint32_t address, GuestFunction original, const char* handler) {
  {
    std::lock_guard<std::mutex> hold(PendingLock());
    if (!g_host.version) {
      Pending().push_back({address, original, handler});
      return true;
    }
  }
  return g_host.RegisterBoundInHost(address, original, handler);
}
}  // namespace xdk

namespace d3d {
void FirstDevice(const PPCContext& ctx, uint8_t* base, uint32_t device) {
  if (xdk::g_mode == xdk::Mode::kUnresolved) Adopt(base);
  g_device_calls_left = g_host.first_device(ctx, base, device);
}
}  // namespace d3d

}  // namespace any360::host::rexglue

// The module's own mftb: the executable's time base.
uint64_t rex::chrono::Clock::QueryGuestTickCount() { return any360::host::rexglue::GuestTimeBase(); }

namespace any360::host {
#define ANY360_HOST_RUN(returns, space, name, parameters, arguments)                           \
  auto space::name parameters -> returns {                                                     \
    if (rexglue::xdk::g_mode == rexglue::xdk::Mode::kUnresolved) [[unlikely]] rexglue::Adopt(base); \
    return rexglue::g_host.name arguments;                                                     \
  }
#define ANY360_HOST_CALL(returns, space, name, parameters, arguments) \
  auto space::name parameters -> returns { return rexglue::g_host.name arguments; }
#include "any360/host/module_host.inc"
#undef ANY360_HOST_CALL
#undef ANY360_HOST_RUN
}  // namespace any360::host
