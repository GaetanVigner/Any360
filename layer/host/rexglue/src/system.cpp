// any360::host::rexglue, the system calls: see the header.
#include "any360/host/system.h"
#include "any360/host/players.h"

#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/input/input_system.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/user_module.h>
#include <rex/system/xam/user_profile.h>
#include <rex/system/xevent.h>
#include <rex/system/xex_module.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>
// The input headers bring windows.h, whose Yield macro would rename Scheduler::Yield.
#ifdef Yield
#undef Yield
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <tuple>
#include <vector>
#include <string>
#include <unordered_set>
#include <utility>

#include "any360/sys/exports.h"
#include "any360/sys/files.h"
#include "any360/sys/guest.h"
#include "any360/sys/memory.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/time_zone.h"
#include "any360/sys/xam.h"

namespace any360::host::rexglue {

// crash_report.cpp: the report of a guest fault no handler took, with the registers `current_dispatch` gives.
void InstallGuestFaultReport(uint8_t* base, const PPCContext* (*current_dispatch)(uint32_t& entry));

std::atomic<uint32_t> direct_calls{0};
uint32_t direct_handle_base = 0, direct_handle_count = 0;

namespace {

constexpr const char* kGroupNames[] = {"stateless", "files", "objects", "threads", "memory", "xam", "input", "audio"};
static_assert(std::size(kGroupNames) == size_t(SysGroup::kCount));

std::array<std::atomic<bool>, size_t(SysGroup::kCount)> g_enabled{};
std::atomic<bool> g_started{false};
uint8_t* g_base = nullptr;
std::function<void(const std::string&)> g_log;
std::atomic<bool> g_trace{false};
std::atomic<bool> g_trace_every{false};
std::atomic<uint32_t> g_trace_groups{~0u};  // the groups every-call tracing reports (a bit per SysGroup)
// Calls kept on the runtime though their group is switched (set once by StartSystem, before the title's calls).
std::unordered_set<std::string> g_runtime_calls;
std::unordered_set<std::string> g_trace_names;  // when not empty, the only calls every-call tracing reports
std::atomic<bool> g_any_runtime_calls{false};

void UpdateDirectCalls() {
  uint32_t bits = 0;
  if (g_started.load() && !g_trace.load() && !g_trace_every.load() && !any360::sys::ShuttingDown()) {
    bits |= 1u << kDirectHandles;
    if (!g_any_runtime_calls.load()) {
      for (size_t group = 0; group < size_t(SysGroup::kCount); ++group) bits |= uint32_t(g_enabled[group].load()) << group;
    }
  }
  direct_calls.store(bits);
}
std::mutex g_traced_mutex;
std::unordered_set<const char*> g_traced;  // the names' literals, one each

// The first call of `name` on any360::sys, reported once.
void Trace(SysGroup group, const char* name) {
  {
    std::lock_guard lock(g_traced_mutex);
    if (!g_traced.insert(name).second) return;
  }
  if (g_log) g_log(std::string("first call on any360::sys: ") + name + " (" + kGroupNames[size_t(group)] + ")");
}

// With trace_calls, the first time a call goes to the runtime after StartSystem, and why (what keeps it there).
std::unordered_set<std::string> g_traced_runtime;
bool TracingRuntime() { return g_trace.load(std::memory_order_relaxed) && g_started.load(std::memory_order_relaxed); }

void TraceRuntime(const char* name, const std::string& why) {
  if (!TracingRuntime()) return;
  {
    std::lock_guard lock(g_traced_mutex);
    if (!g_traced_runtime.insert(std::string(name) + "|" + why).second) return;
  }
  if (g_log) g_log(std::string("first call on the runtime: ") + name + " (" + why + ")");
}

}  // namespace

const char* SysGroupName(SysGroup group) { return group < SysGroup::kCount ? kGroupNames[size_t(group)] : "?"; }

bool ParseSysGroup(const std::string& name, SysGroup& group) {
  for (size_t i = 0; i < std::size(kGroupNames); ++i) {
    if (name == kGroupNames[i]) {
      group = SysGroup(i);
      return true;
    }
  }
  return false;
}

void EnableSystemGroup(SysGroup group, bool enabled) {
  if (group < SysGroup::kCount) g_enabled[size_t(group)] = enabled;
  UpdateDirectCalls();
}

bool SystemGroupEnabled(SysGroup group) { return group < SysGroup::kCount && g_enabled[size_t(group)]; }

bool Enabled(SysGroup group) { return g_enabled[size_t(group)].load(std::memory_order_relaxed); }

bool TraceEvery(SysGroup group, const char* name) {
  return g_trace_every.load(std::memory_order_relaxed) &&
         (g_trace_groups.load(std::memory_order_relaxed) >> uint32_t(group) & 1) &&
         (g_trace_names.empty() || g_trace_names.count(name));
}

void RunAny360(SysGroup group, const char* name, GuestFunction any360, PPCContext& ctx, uint8_t* base) {
  any360::sys::ParkIfShuttingDown();
  if (g_trace.load(std::memory_order_relaxed)) Trace(group, name);
  if (!TraceEvery(group, name)) {
    any360(ctx, base);
    return;
  }
  char line[200];
  const int n = std::snprintf(line, sizeof(line), "%s(%08X %08X %08X %08X %08X %08X %08X %08X) lr %08X", name, ctx.r3.u32,
                              ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32,
                              uint32_t(ctx.lr));
  if (g_log && std::strstr(name, "Wait")) g_log(std::string("waiting: ") + line);  // a wait that never returns shows
  any360(ctx, base);
  std::snprintf(line + n, sizeof(line) - n, " = %08X", ctx.r3.u32);
  if (g_log) g_log(line);
}

// The runtime's export; an input call holds LockHostInput while it runs.
void CallReference(SysGroup group, GuestFunction reference, PPCContext& ctx, uint8_t* base) {
  std::unique_lock<std::mutex> lock;
  if (group == SysGroup::kInput) lock = LockHostInput();
  reference(ctx, base);
}

// The runtime's export, reported like RunAny360's calls (marked "runtime") with every-call tracing when an argument is
// one of any360::sys's handles: the runtime cannot use those.
void RunReference(SysGroup group, const char* name, GuestFunction reference, PPCContext& ctx, uint8_t* base) {
  any360::sys::ParkIfShuttingDown();
  if (!g_trace_every.load(std::memory_order_relaxed)) {
    CallReference(group, reference, ctx, base);
    return;
  }
  // Only the calls handed one of any360::sys's handles (the runtime knows nothing of them).
  const uint32_t registers[] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32};
  bool ours = false;
  for (uint32_t value : registers) ours = ours || any360::sys::Objects().OwnsHandle(value);
  if (!ours) {
    CallReference(group, reference, ctx, base);
    return;
  }
  char line[200];
  const int n = std::snprintf(line, sizeof(line), "runtime %s(%08X %08X %08X %08X %08X %08X %08X %08X) lr %08X", name,
                              ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32,
                              ctx.r10.u32, uint32_t(ctx.lr));
  CallReference(group, reference, ctx, base);
  std::snprintf(line + n, sizeof(line) - n, " = %08X", ctx.r3.u32);
  if (g_log) g_log(line);
}

void CallSystemExport(SysGroup group, const char* name, GuestFunction any360, GuestFunction reference, PPCContext& ctx,
                      uint8_t* base) {
  const bool kept = reference && g_any_runtime_calls.load(std::memory_order_relaxed) && g_runtime_calls.count(name);
  if (!reference || (!kept && g_started.load(std::memory_order_relaxed) && g_enabled[size_t(group)].load(std::memory_order_relaxed))) {
    RunAny360(group, name, any360, ctx, base);
  } else {
    if (TracingRuntime()) TraceRuntime(name, kept ? "kept on the runtime" : std::string("group ") + kGroupNames[size_t(group)] + " off");
    RunReference(group, name, reference, ctx, base);
  }
}

void CallDisplayExport(const char* name, GuestFunction any360, GuestFunction reference, PPCContext& ctx, uint8_t* base) {
  if (!reference || GraphicsBound()) {
    any360(ctx, base);
    return;
  }
  if (TracingRuntime()) TraceRuntime(name, "graphics not bound");
  reference(ctx, base);
}

void CallHandleExport(SysGroup group, const char* name, GuestFunction any360, GuestFunction reference, uint32_t handle,
                      PPCContext& ctx, uint8_t* base) {
  bool ours;
  if (!reference) ours = true;
  else if (!g_started.load(std::memory_order_relaxed)) ours = false;
  else if (handle >= 0xFFFFFFF0) ours = Enabled(group);  // the current thread or process
  else ours = any360::sys::Objects().OwnsHandle(handle);
  if (ours) {
    RunAny360(group, name, any360, ctx, base);
  } else {
    char why[48];
    std::snprintf(why, sizeof why, "the runtime's handle %08X", handle);
    if (TracingRuntime()) TraceRuntime(name, handle >= 0xFFFFFFF0 ? std::string("group ") + kGroupNames[size_t(group)] + " off" : why);
    RunReference(group, name, reference, ctx, base);
  }
}

void CallPathExport(SysGroup group, const char* name, GuestFunction any360, GuestFunction reference, PathKind kind,
                    uint32_t path, PPCContext& ctx, uint8_t* base) {
  // With the files group on, any360::sys answers every path (it mounts what the runtime does, and answers a device
  // nobody mounted as the console would); only a path relative to a directory the runtime opened stays the runtime's.
  bool ours = !reference;
  if (!ours && g_started.load(std::memory_order_relaxed) && Enabled(group)) {
    ours = true;
    if (kind == PathKind::kAttributes && path) {
      const uint32_t root = any360::sys::Guest{base}.Load32(path);
      if (root && root != 0xFFFFFFFD && !any360::sys::Objects().OwnsHandle(root)) ours = false;
    }
  }
  if (ours && TraceEvery(group, name) && g_log && path) {
    std::string text;
    if (kind == PathKind::kAttributes) {
      // OBJECT_ATTRIBUTES: root, then the name (an ANSI_STRING: length, maximum, buffer).
      const any360::sys::Guest g{base};
      const uint32_t string = g.Load32(path + 4);
      if (string) text.assign(reinterpret_cast<const char*>(g.host(g.Load32(string + 4))), g.Load16(string));
    } else {
      text = reinterpret_cast<const char*>(any360::sys::Guest{base}.host(path));
    }
    g_log(std::string(name) + " path " + text);
  }
  if (ours) {
    RunAny360(group, name, any360, ctx, base);
    return;
  }
  if (g_trace.load(std::memory_order_relaxed) && path && Enabled(group)) {
    std::string text;
    const any360::sys::Guest g{base};
    if (kind == PathKind::kAttributes) {
      const uint32_t string = g.Load32(path + 4);
      if (string) text.assign(reinterpret_cast<const char*>(g.host(g.Load32(string + 4))), g.Load16(string));
    } else {
      text = reinterpret_cast<const char*>(g.host(path));
    }
    TraceRuntime(name, "a path any360::sys does not know: " + text);
  } else {
    if (TracingRuntime()) TraceRuntime(name, std::string("group ") + kGroupNames[size_t(group)] + " off");
  }
  RunReference(group, name, reference, ctx, base);
}

void CallBothExport(SysGroup group, const char* name, GuestFunction any360, GuestFunction reference, PPCContext& ctx,
                    uint8_t* base) {
  if (reference && !(g_started.load(std::memory_order_relaxed) && Enabled(group))) {
    if (TracingRuntime()) TraceRuntime(name, std::string("group ") + kGroupNames[size_t(group)] + " off");
    RunReference(group, name, reference, ctx, base);
    return;
  }
  // Every path being any360::sys's, its symbolic links are too.
  RunAny360(group, name, any360, ctx, base);
}

// The heaps any360::sys's memory manager keeps (MemoryManager::Reset's layout).
constexpr std::pair<uint32_t, uint32_t> kSharedHeaps[] = {{0x00000000, 0x40000000}, {0x40000000, 0x3F000000},
                                                         {0xA0000000, 0x20000000}, {0xC0000000, 0x20000000},
                                                         {0xE0000000, 0x1FD00000}, {0x8C000000, 0x04000000}};

// The runtime's regions in [low, low + size) marked as its own in any360::sys's memory manager.
static void ImportRuntimeRange(uint32_t low, uint32_t size) {
  auto* memory = REX_KERNEL_STATE()->memory();
  const uint64_t end = uint64_t(low) + size;
  for (uint64_t address = low; address < end;) {
    rex::memory::BaseHeap* heap = memory->LookupHeap(uint32_t(address));
    rex::memory::HeapAllocationInfo info{};
    if (!heap || !heap->QueryRegionInfo(uint32_t(address), &info) || !info.region_size) {
      address += 0x1000;
      continue;
    }
    if (info.state) {
      any360::sys::Memory().MarkForeign(uint32_t(address), uint32_t(std::min<uint64_t>(info.region_size, end - address)));
    }
    address += info.region_size;
  }
}

static bool ClaimInRuntime(uint32_t address, uint32_t size, uint32_t, void*) {
  rex::memory::BaseHeap* heap = REX_KERNEL_STATE()->memory()->LookupHeap(address);
  if (!heap) return true;  // a range the runtime does not manage
  // Committed read-write there: the runtime keeps the host pages accessible for the guest code.
  if (heap->AllocFixed(address, size, heap->page_size(),
                       rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit,
                       rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite)) {
    return true;
  }
  ImportRuntimeRange(address, size);  // what the runtime took since, so the search moves past it
  return false;
}

static void ReleaseInRuntime(uint32_t address, void*) {
  if (rex::memory::BaseHeap* heap = REX_KERNEL_STATE()->memory()->LookupHeap(address)) heap->Release(address);
}

static void RunInRuntimeThread(void (*body)(void*), void* arg, void*) {
  auto* kernel = REX_KERNEL_STATE();
  auto thread = rex::system::make_object<rex::system::XHostThread>(kernel, 16 * 1024, 0, [body, arg] {
    body(arg);
    return 0;
  });
  if (!kernel || thread->Create() != 0) {
    body(arg);  // no runtime thread to be: run as before
    return;
  }
  thread->Wait(0, 0, 0, nullptr);
}

// The guest functions the dispatcher entered on this host thread, innermost first: a fault report's registers.
struct DispatchFrame {
  uint32_t entry;
  const PPCContext* ctx;
  DispatchFrame* outer;
};
thread_local DispatchFrame* t_dispatch = nullptr;

struct DispatchScope {
  DispatchFrame frame;
  DispatchScope(uint32_t entry, const PPCContext* ctx) : frame{entry, ctx, t_dispatch} { t_dispatch = &frame; }
  ~DispatchScope() { t_dispatch = frame.outer; }
};

uint64_t DispatchGuest(uint32_t address, uint32_t stack_top, uint32_t pcr, const uint64_t* args, uint32_t count, void*) {
  auto* kernel = REX_KERNEL_STATE();
  if (!kernel || !kernel->emulator()) return 0;
  ::PPCFunc* function = kernel->emulator()->function_dispatcher()->GetFunction(address);
  if (!function) return 0;
  // A context of its own: guest code a host-driven callback, an APC or a DPC runs leaves the caller's registers alone.
  // The floating-point state starts as the runtime's threads do.
  alignas(64) PPCContext ctx{};
  ctx.fpscr.InitHost();
  ctx.r1.u64 = stack_top;
  ctx.r13.u64 = pcr;
  PPCRegister* const registers[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (uint32_t i = 0; i < count && i < any360::sys::kMaxDispatchArguments; ++i) registers[i]->u64 = args[i];
  {
    DispatchScope scope(address, &ctx);
    function(ctx, kernel->memory()->virtual_membase());
  }
  return ctx.r3.u64;
}

namespace {
std::vector<std::pair<const char*, ::PPCFunc*>>& BoundExports() {
  static std::vector<std::pair<const char*, ::PPCFunc*>> exports;
  return exports;
}
std::mutex g_thunks_mutex;
// (dispatcher, the caller's module, the function) -> the thunk: a module's thunk space is small.
std::map<std::tuple<const rex::runtime::FunctionDispatcher*, uint32_t, ::PPCFunc*>, uint32_t> g_thunks;
}  // namespace

bool RegisterBoundExport(const char* name, void (*function)(PPCContext&, uint8_t*)) {
  BoundExports().emplace_back(name, function);
  return true;
}

uint32_t BoundExportThunk(rex::runtime::FunctionDispatcher& dispatcher, const char* name, uint32_t caller) {
  for (const auto& [bound, function] : BoundExports()) {
    if (std::strcmp(bound, name)) continue;
    const uint32_t module = dispatcher.FindCallerModuleBase(caller);
    if (!module) caller = 0;  // no module of the title's: the entry module's thunk space
    std::lock_guard lock(g_thunks_mutex);
    uint32_t& thunk = g_thunks[{&dispatcher, module, function}];
    if (!thunk) thunk = dispatcher.AllocateThunk(function, caller);
    return thunk;
  }
  return 0;
}

bool VariableGroup(const char* name, SysGroup& group) {
  static const struct {
    const char* name;
    SysGroup group;
  } kGroups[] = {
      {"XboxHardwareInfo", SysGroup::kStateless},       {"XboxKrnlVersion", SysGroup::kStateless},
      {"ExConsoleGameRegion", SysGroup::kStateless},    {"KeDebugMonitorData", SysGroup::kStateless},
      {"KeCertMonitorData", SysGroup::kStateless},      {"KeTimeStampBundle", SysGroup::kThreads},
      // Not the object types (ExEventObjectType...): a title only hands them back to ObReferenceObjectByHandle and
      // its kin, which any360::sys does not check and the runtime does against its own, for the handles it keeps.
      {"XexExecutableModuleHandle", SysGroup::kXam},    {"ExLoadedImageName", SysGroup::kXam},
      {"ExLoadedCommandLine", SysGroup::kXam},
  };
  for (const auto& entry : kGroups) {
    if (!std::strcmp(entry.name, name)) {
      group = entry.group;
      return true;
    }
  }
  return false;
}

uint32_t BindVariables() {
  auto* kernel = REX_KERNEL_STATE();
  if (!kernel || !g_base) return 0;
  auto module = kernel->GetExecutableModule();
  if (!module || !module->xex_module()) return 0;
  auto* resolver = kernel->emulator()->function_dispatcher()->export_resolver();
  const any360::sys::Guest g{g_base};
  uint32_t bound = 0;
  for (const auto& library : *module->xex_module()->import_libraries()) {
    for (const auto& import : library.imports) {
      if (!import.value_address) continue;
      const rex::runtime::Export* entry = resolver->GetExportByOrdinal(library.name, uint16_t(import.ordinal));
      if (!entry || entry->type != rex::runtime::Export::Type::kVariable) continue;
      SysGroup group;
      if (!VariableGroup(entry->name, group) || !SystemGroupEnabled(group)) continue;
      if (const uint32_t address = any360::sys::VariableAddress(g_base, entry->name)) {
        // The import table sits in the image, read-only once loaded: writable for the store, then as it was.
        rex::memory::BaseHeap* heap = kernel->memory()->LookupHeap(import.value_address);
        uint32_t protect = 0;
        if (heap) heap->Protect(import.value_address, 4, rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite, &protect);
        g.Store32(import.value_address, address);
        if (heap) heap->Protect(import.value_address, 4, protect);
        ++bound;
      }
    }
  }
  return bound;
}

namespace {
// The input group's source: the host's gamepads as the runtime's input drivers read them (SDL, XInput, a title's own
// keyboard and mouse driver), any360::sys answering the title (packets, keystrokes, users).
rex::input::InputSystem* HostInput() {
  auto* kernel = REX_KERNEL_STATE();
  return kernel && kernel->emulator() ? static_cast<rex::input::InputSystem*>(kernel->emulator()->input_system()) : nullptr;
}
// One call into the runtime's input system at a time: each of its calls refreshes its device list (a vector it
// clears and refills) without a lock, and any360::sys reaches it from its sampling thread and from the title's threads
// (Test Drive Unlimited drives the rumble from another thread than the one reading the pads: two refreshes at once
// crashed inside the runtime).
std::mutex g_host_input;
// Any360 decides which device is which player (players.h), installed on the runtime's input system at the first read
// (it may not exist yet when the system starts); off: the runtime's own assignment.
bool g_player_slots = true;
std::function<void(const std::string&)> g_player_log;
void InstallPlayersOnce(rex::input::InputSystem* input) {
  if (g_player_slots && input && !PlayersInstalled()) InstallPlayers(input, g_player_log);
}
// The title's guest DLLs, loaded by the runtime as its XexLoadImage loads them (the recompiled modules beside the
// executable, their entry points run), kept until the title ends.
std::mutex g_guest_modules_mutex;
std::vector<rex::system::object_ref<rex::system::UserModule>> g_guest_modules;
uint32_t HostLoadModule(const char* path) {
  auto* kernel = REX_KERNEL_STATE();
  if (!kernel) return 0;
  auto module = kernel->LoadUserModule(path);
  if (!module) return 0;
  const uint32_t handle = module->hmodule_ptr();
  std::lock_guard lock(g_guest_modules_mutex);
  g_guest_modules.push_back(std::move(module));
  return handle;
}
uint32_t HostModuleProcedure(uint32_t handle, uint32_t ordinal) {
  std::lock_guard lock(g_guest_modules_mutex);
  for (const auto& module : g_guest_modules) {
    if (module->hmodule_ptr() == handle) return module->GetProcAddressByOrdinal(uint16_t(ordinal));
  }
  return 0;
}
// An export of xam.xex or xboxkrnl.exe by ordinal, as the title's import of it would be bound.
uint32_t HostSystemProcedure(const char* library, uint32_t ordinal, uint32_t caller) {
  auto* kernel = REX_KERNEL_STATE();
  if (!kernel || !kernel->emulator()) return 0;
  // xam 520 (XamUserGetDeviceContext) is found by ordinal only with input on any360::sys.
  if (ordinal == 520 && std::string_view(library) == "xam.xex" && !SystemGroupEnabled(SysGroup::kInput)) return 0;
  auto* dispatcher = kernel->emulator()->function_dispatcher();
  const rex::runtime::Export* entry = dispatcher->export_resolver()->GetExportByOrdinal(library, uint16_t(ordinal));
  if (!entry) return 0;
  if (entry->type != rex::runtime::Export::Type::kVariable) return BoundExportThunk(*dispatcher, entry->name, caller);
  SysGroup group;
  const bool ours = VariableGroup(entry->name, group) && SystemGroupEnabled(group);
  const uint32_t address = ours ? any360::sys::VariableAddress(g_base, entry->name) : 0;
  return address ? address : entry->variable_ptr;
}
bool HostControllerConnected(uint32_t user) {
  rex::input::X_INPUT_STATE state{};
  rex::input::InputSystem* input = HostInput();
  std::lock_guard lock(g_host_input);
  InstallPlayersOnce(input);
  return input && input->GetState(user, &state) == 0;
}
any360::sys::ControllerFamily HostControllerFamily(uint32_t user) { return PlayerFamily(user); }
bool HostControllerState(uint32_t user, any360::sys::GamepadState& pad) {
  rex::input::X_INPUT_STATE state{};
  rex::input::InputSystem* input = HostInput();
  std::lock_guard lock(g_host_input);
  InstallPlayersOnce(input);
  if (!input || input->GetState(user, &state) != 0) {
    ObservePlayer(input, user, any360::sys::GamepadState{});
    return false;
  }
  pad.buttons = state.gamepad.buttons;
  pad.left_trigger = state.gamepad.left_trigger;
  pad.right_trigger = state.gamepad.right_trigger;
  pad.thumb_lx = state.gamepad.thumb_lx;
  pad.thumb_ly = state.gamepad.thumb_ly;
  pad.thumb_rx = state.gamepad.thumb_rx;
  pad.thumb_ry = state.gamepad.thumb_ry;
  ObservePlayer(input, user, pad);
  return true;
}
void HostVibrate(uint32_t user, uint16_t left, uint16_t right) {
  rex::input::X_INPUT_VIBRATION vibration{};
  vibration.left_motor_speed = left;
  vibration.right_motor_speed = right;
  std::lock_guard lock(g_host_input);
  if (rex::input::InputSystem* input = HostInput()) input->SetState(user, &vibration);
}

const PPCContext* CurrentGuestDispatch(uint32_t& entry) {
  const DispatchFrame* frame = t_dispatch;
  if (!frame) return nullptr;
  entry = frame->entry;
  return frame->ctx;
}
}  // namespace

std::unique_lock<std::mutex> LockHostInput() { return std::unique_lock<std::mutex>(g_host_input); }

bool StartSystem(const SystemOptions& options, std::string& error) {
  auto* kernel = REX_KERNEL_STATE();
  if (!kernel || !kernel->memory()) {
    error = "the runtime is not set up";
    return false;
  }
  g_base = kernel->memory()->virtual_membase();
  g_log = options.log;
  g_player_slots = options.player_slots;
  SetOnePlayer(options.one_player);
  g_player_log = [log = options.log](const std::string& line) {
    if (log) log("input: " + line);
  };
  g_trace = options.trace_calls;
  g_trace_every = options.trace_every_call;
  uint32_t traced = 0;
  for (SysGroup group : options.trace_groups) traced |= 1u << uint32_t(group);
  g_trace_groups = options.trace_groups.empty() ? ~0u : traced;
  g_runtime_calls = std::unordered_set<std::string>(options.runtime_calls.begin(), options.runtime_calls.end());
  g_any_runtime_calls = !g_runtime_calls.empty();
  g_trace_names = std::unordered_set<std::string>(options.trace_names.begin(), options.trace_names.end());
  const uint32_t heap = kernel->memory()->SystemHeapAlloc(options.kernel_heap_size, 0x10000);
  if (!heap) {
    error = "no room in the runtime's system heap for the kernel heap";
    return false;
  }
  std::memset(g_base + heap, 0, options.kernel_heap_size);
  // The runtime's physical view from 0xE0000000 (Memory::MapViews, PhysicalHostOffset): the title's code and any360::sys
  // must find the same bytes there.
  const auto* physical = kernel->memory()->LookupHeap(0xE0000000);
  any360::sys::SetPhysicalHostOffset(physical ? physical->host_address_offset() : 0);
  any360::sys::SetPhysicalMembase(kernel->memory()->TranslatePhysical<uint8_t*>(0));
  any360::sys::Objects().SetGuest(any360::sys::Guest{g_base});
  any360::sys::Objects().SetKernelHeap(heap, options.kernel_heap_size);
  any360::sys::Objects().SetHandleBase(options.handle_base);
  // The runtime's handles, for a group switched here that takes an object the runtime made (an event a file read sets).
  any360::sys::Objects().SetForeignHandles(
      {[](uint32_t handle) { return bool(REX_KERNEL_OBJECTS()->LookupObject<rex::system::XEvent>(handle)); },
       [](uint32_t handle) -> uint32_t {
         auto event = REX_KERNEL_OBJECTS()->LookupObject<rex::system::XEvent>(handle);
         if (!event) return 0xC0000008;  // STATUS_INVALID_HANDLE
         event->Set(0, false);
         return 0;
       }});
  any360::sys::Objects().Reset();
  any360::sys::Files().Reset();
  // The raw hard drive devices the runtime answers as null devices (titles' cache code probes and formats them); the
  // cache partitions become the title's own volumes once its user data folder is known.
  for (const char* device : {"\\Device\\Harddisk0\\Partition0", "\\Device\\Harddisk0\\Cache0", "\\Device\\Harddisk0\\Cache1"}) {
    any360::sys::Files().MountNull(device);
  }
  for (const SystemMount& mount : options.mounts) {
    any360::sys::Files().Mount(mount.device, mount.host, mount.read_only);
    for (const std::string& link : mount.links) any360::sys::Files().Link(link, mount.device);
  }
  any360::sys::Threads().SetDispatcher(&DispatchGuest, nullptr);
  // After the runtime's memory callbacks (installed with its memory): only the faults they decline reach it.
  InstallGuestFaultReport(g_base, &CurrentGuestDispatch);
  // The runtime numbers its own threads (the title's main thread among them) from 1: any360::sys numbers its threads
  // from 0x1000, so that no two threads share an id (Mirror's Edge's render thread had its main thread's).
  any360::sys::Threads().SetFirstThreadId(options.first_thread_id);
  // The runtime answers calls (its XAM, audio, input, memory while they are its) only on its own threads: any360::sys's
  // threads run inside one each (an XHostThread, whose KTHREAD and PCR the guest code never sees).
  any360::sys::Threads().SetThreadRunner(&RunInRuntimeThread, nullptr);
  // One guest address space, two allocators: any360::sys's memory manager starts from the runtime's page map and
  // claims each range it hands out in the runtime's heaps, which go on serving the runtime's own allocations.
  any360::sys::Memory().Reset();
  any360::sys::Memory().SetSharedOwner({&ClaimInRuntime, &ReleaseInRuntime, nullptr});
  for (const auto& [low, size] : kSharedHeaps) ImportRuntimeRange(low, size);
  // The title as the runtime loaded it: XamGetCurrentTitleId, RtlImageXexHeaderField's callers and the variables
  // (XexExecutableModuleHandle, ExLoadedImageName...) answer from these.
  direct_handle_base = options.handle_base;
  direct_handle_count = any360::sys::ObjectManager::handle_range();
  any360::sys::SetShutdownHook(&UpdateDirectCalls);
  g_started = true;
  UpdateDirectCalls();
  any360::sys::XamState().host().procedure = &HostSystemProcedure;
  auto module = kernel->GetExecutableModule();
  any360::sys::TitleSettings& title = any360::sys::XamState().title();
  if (module) title.xex_header = module->guest_xex_header();
  title.system_version = options.title_system_version ? any360::sys::XamState().XexSystemVersionMin({g_base}, title.xex_header) : 0;
  if (options.title_system_version && options.log) {
    char line[64];
    std::snprintf(line, sizeof line, "system version announced: %08X", title.system_version);
    options.log(line);
  }
  if (module) {
    any360::sys::FillTimeZoneFromHost();
    title.module_handle = module->hmodule_ptr();
    title.title_id = module->title_id();
    // A thread created with no stack size gets the title's default, as the console's kernel gives it.
    any360::sys::Threads().SetDefaultStackSize(module->stack_size());
    // One KPROCESS for the title, the runtime's: its main thread's TLS slots and any360::sys's threads' come from the
    // same bitmap.
    any360::sys::Threads().SetProcess(kernel->GetTitleProcess());
    rex::xex2_opt_tls_info* tls = nullptr;
    if (XSUCCEEDED(module->GetOptHeader(rex::XEX_HEADER_TLS_INFO, &tls)) && tls) {
      any360::sys::Threads().SetTls(tls->slot_count, tls->raw_data_address, tls->raw_data_size, tls->data_size);
    }
    const std::string& path = module->path();
    const size_t slash = path.find_last_of("\\/:");
    title.module_name = slash == std::string::npos ? path : path.substr(slash + 1);
    any360::sys::XamHost& host = any360::sys::XamState().host();
    host.controller_connected = &HostControllerConnected;
    host.controller_state = &HostControllerState;
    host.controller_family = &HostControllerFamily;
    host.vibrate = &HostVibrate;
    host.load_module = &HostLoadModule;
    host.module_procedure = &HostModuleProcedure;
    if (auto* profile = kernel->user_profile()) {
      title.xuid = profile->xuid();
      title.gamertag = profile->name();
    }
    if (!options.user_data_root.empty()) {
      char xuid[17], title_id[9];
      std::snprintf(xuid, sizeof xuid, "%016llX", static_cast<unsigned long long>(title.xuid));
      std::snprintf(title_id, sizeof title_id, "%08X", title.title_id);
      const std::filesystem::path root(options.user_data_root);
      title.content_root = root / xuid / title_id;
      title.marketplace_root = root / "0000000000000000" / title_id;
      title.profile_root = root / title_id / "profile" / title.gamertag;
      any360::sys::Files().MountKept("\\Device\\Harddisk0\\Partition0", root / title_id / "cache" / "Partition0.sectors");
      any360::sys::Files().MountVolume("\\Device\\Harddisk0\\Cache0", root / title_id / "cache" / "Cache0",
                                       any360::sys::kCachePartitionBytes, "\\Device\\cache0");
      any360::sys::Files().MountVolume("\\Device\\Harddisk0\\Cache1", root / title_id / "cache" / "Cache1",
                                       any360::sys::kCachePartitionBytes, "\\Device\\cache1");
      if (g_log) {
        g_log("XAM content at " + title.content_root.string() + ", Marketplace content at " +
              title.marketplace_root.string() + ", profile settings at " + title.profile_root.string() +
              ", cache partitions at " + (root / title_id / "cache").string() + ", profile " + title.gamertag);
      }
    }
  }
  return true;
}

}  // namespace any360::host::rexglue
