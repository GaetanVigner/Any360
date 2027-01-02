// any360::host::rexglue, the system calls: a ReXGlue title runs its kernel on any360::sys a group at a time
// (docs/SYS_BINDING.md), every call of a group switched together. Usage in the title:
//
//   #include "any360/host/system.h"
//   #define ANY360_REXGLUE_SKIP_XamInputGetState  // a call the title hooks itself: left out of the overrides
//   #include "any360/host/system_exports.inc"     // once, at namespace scope: an override per call
//
//   // Once the runtime is set up and the title loaded, before its first instruction:
//   std::string error;
//   if (any360::host::rexglue::StartSystem({}, error)) {
//     any360::host::rexglue::EnableSystemGroup(any360::host::rexglue::SysGroup::kStateless, true);
//     any360::host::rexglue::BindVariables();  // the variables of the groups switched
//   }
//
// A group left off (the default) calls the runtime's own exports, so one build runs either way. The video calls are
// the graphics binding's (rexglue.h).
#pragma once

#include <rex/chrono/clock.h>
#include <rex/ppc.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "any360/host/rexglue.h"
#include "any360/sys/threading_inline.h"

namespace rex::runtime {
class FunctionDispatcher;
}

namespace any360::host::rexglue {

// The groups, in the order the plan switches them.
enum class SysGroup : uint32_t { kStateless, kFiles, kObjects, kThreads, kMemory, kXam, kInput, kAudio, kCount };

// "stateless", "files", "objects", "threads", "memory", "xam", "input", "audio": the names a title's settings use.
const char* SysGroupName(SysGroup group);
bool ParseSysGroup(const std::string& name, SysGroup& group);

// A device of the title's file system and the links to it, mirrored on any360::sys's.
struct SystemMount {
  std::string device;  // \Device\Harddisk0\Partition1
  std::string host;    // the host directory
  bool read_only = true;
  std::vector<std::string> links;  // game:, d:
};

struct SystemOptions {
  // Bytes of the runtime's system heap given to any360::sys's object manager as its kernel heap (the objects,
  // threads' KTHREADs, PCRs and stacks, the variables it creates).
  uint32_t kernel_heap_size = 64 << 20;
  // Where the binding reports, with `trace_calls`: the first time each call goes to any360::sys (the calls a title
  // really makes of the groups switched). None: nothing reported.
  std::function<void(const std::string&)> log;
  bool trace_calls = false;
  // Every call that goes to any360::sys, reported with its first eight arguments and its result (r3), a path call with its path, for finding the
  // call whose answer a title did not expect. Slow: for a debugging run.
  bool trace_every_call = false;
  // The groups `trace_every_call` reports (empty: all), to keep a long run's log on the calls looked into.
  std::vector<SysGroup> trace_groups;
  // And, when not empty, only these calls.
  std::vector<std::string> trace_names;
  // Calls left to the runtime though their group is switched, for finding which call of a group a title disagrees
  // with (the calls sharing its state must go with it). Calls routed by handle or path follow their handle or path.
  std::vector<std::string> runtime_calls;
  // Where any360::sys's handles start: apart from the runtime's (0xF8000000 up), so a handle names its owner.
  uint32_t handle_base = 0xF8100000;
  // The id of any360::sys's first thread: apart from the runtime's own, which it numbers from 1 (Scheduler::SetFirstThreadId).
  uint32_t first_thread_id = 0x1000;
  // The devices the runtime mounted (the title's files, its cache partition...), mounted the same on any360::sys.
  std::vector<SystemMount> mounts;
  // The runtime's user data folder: when set, any360::sys's XAM keeps the title's content packages (saves) and binary
  // profile settings where the runtime keeps them (<root>/<XUID>/<title id>/<type>/<name> and
  // <root>/<title id>/profile/<profile name>/<setting id>), so either side reads what the other wrote, and answers as
  // the runtime's signed-in profile (its XUID, its name).
  std::string user_data_root;
  // Any360 decides which input device is which player (players.h: stable split-screen slots, each pad's family for
  // its bindings and glyphs); false: the runtime's own assignment.
  bool player_slots = true;
  // XamGetSystemVersion answers the minimum the title's XEX header asks for, not 0: its paths for newer systems. Off
  // until each title is checked in game.
  bool title_system_version = false;
  // One player (players.h, SetOnePlayer): every pad and the keyboard feed user 0. Nothing without player_slots.
  bool one_player = false;
};

// Prepares any360::sys inside the running runtime: the guest memory, the kernel heap, the dispatcher its scheduler
// runs guest code through, the title's settings (its module, XEX header, title id). False with `error` when the runtime is not set up or the heap cannot
// be had: nothing is switched then.
bool StartSystem(const SystemOptions& options, std::string& error);
// The audio group's hardware on the host: any360::sys's XMA decoder (FFmpeg's xmaframes) and an SDL3 output, the
// audio kernel's clients pumped on a guest thread. Called after StartSystem, before the title's first audio call, when
// the audio group is switched; false with `error` (no decoder linked, no device) leaves audio silent. Defined only
// when the binding is built with any360_sys_xma (ANY360_REXGLUE_AUDIO).
bool StartAudio(std::string& error);
// Stops what StartAudio started (the clients' pump, the decoder's thread): before the runtime frees the guest memory
// and its threads at shutdown. Nothing when audio was not started.
void StopAudio();
// Switches a group to Any360 (or back). Meant once, before the title's first call of the group: calls of a group
// share state, which does not move from one side to the other.
void EnableSystemGroup(SysGroup group, bool enabled);
bool SystemGroupEnabled(SysGroup group);

// The calls that go straight to any360::sys, one word read inline by every override: bit `group` when the binding
// is started, the group on, no call traced and none kept on the runtime, and not shutting down; bit kDirectHandles
// when started, no call traced and not shutting down (a handle then names its side by its range: any360::sys's are
// the `direct_handle_count` from `direct_handle_base`). any360::sys's BeginShutdown clears the word.
inline constexpr uint32_t kDirectHandles = 31;
extern std::atomic<uint32_t> direct_calls;
extern uint32_t direct_handle_base, direct_handle_count;
inline bool DirectCall(SysGroup group) {
  return direct_calls.load(std::memory_order_relaxed) >> uint32_t(group) & 1;
}
inline bool DirectHandleCall(SysGroup group, uint32_t handle) {
  const uint32_t bits = direct_calls.load(std::memory_order_relaxed);
  if (handle >= 0xFFFFFFF0) return bits >> uint32_t(group) & 1;
  return (bits >> kDirectHandles & 1) && handle - direct_handle_base < direct_handle_count;
}

// One call: Any360's when its group is on or the runtime has no such export, the runtime's otherwise. Until StartSystem
// every call is the runtime's.
void CallSystemExport(SysGroup group, const char* name, GuestFunction any360, GuestFunction reference, PPCContext& ctx,
                      uint8_t* base);
// A call taking a handle: the side that made the handle (pseudo handles: as the group says).
void CallHandleExport(SysGroup group, const char* name, GuestFunction any360, GuestFunction reference, uint32_t handle,
                      PPCContext& ctx, uint8_t* base);
// A call naming a path: Any360's when its group is on and its file system knows the path's device.
enum class PathKind { kAttributes, kString };
void CallPathExport(SysGroup group, const char* name, GuestFunction any360, GuestFunction reference, PathKind kind,
                    uint32_t path, PPCContext& ctx, uint8_t* base);
// A call both sides must see: with its group on, Any360's (its answer) and then the runtime's.
void CallBothExport(SysGroup group, const char* name, GuestFunction any360, GuestFunction reference, PPCContext& ctx,
                    uint8_t* base);
// A display call (display_exports.inc): Any360's while the graphics are bound (GraphicsBound), the runtime's
// otherwise, or Any360's when the runtime has no such export.
void CallDisplayExport(const char* name, GuestFunction any360, GuestFunction reference, PPCContext& ctx, uint8_t* base);

// any360::sys's Dispatcher on the runtime: runs the guest function at `address` (the runtime's function table) on the
// calling host thread, with r1 = `stack_top`, r13 = `pcr` and r3 onwards = `args`; returns r3, 0 for an address with
// no function.
uint64_t DispatchGuest(uint32_t address, uint32_t stack_top, uint32_t pcr, const uint64_t* args, uint32_t count, void* user);

// Points the executable's variable imports any360::sys provides at its variables, for the groups switched on: each
// variable belongs to the group whose calls read it (the time stamp bundle to the threads, the loaded image's names to
// XAM, the console's constants to the stateless calls). The object types stay the runtime's: its Ob* calls compare
// against them for the handles it keeps, any360::sys's never look. Call after EnableSystemGroup; returns the number
// pointed.
uint32_t BindVariables();
// The group a variable belongs to; false for a name the binding does not provide.
bool VariableGroup(const char* name, SysGroup& group);

// The runtime's input system takes one caller at a time (each of its calls refreshes its device list, a vector it
// clears and refills, without a lock): the title's input calls that reach the runtime hold this lock, and so does
// any360::sys when it reads the host's gamepads. A title's host code that calls the runtime's input system itself (an
// overlay asking which device is in use) holds it around its call, and calls none of the title's input exports
// meanwhile.
std::unique_lock<std::mutex> LockHostInput();

// Every bound export, by name: what XexGetProcedureAddress hands a title for a system module's ordinal is the same
// function its import table calls.
bool RegisterBoundExport(const char* name, void (*function)(PPCContext&, uint8_t*));
// A guest address the title calls `name` at, for the module of `caller`; 0 when `name` is not bound.
uint32_t BoundExportThunk(::rex::runtime::FunctionDispatcher& dispatcher, const char* name, uint32_t caller);

}  // namespace any360::host::rexglue

// One override: the title's generated code calls `__imp__<name>`, which a definition in the title takes from the
// runtime's import library. The runtime's own export is looked up once.
#define ANY360_REXGLUE_REGISTER_EXPORT(name) \
  [[maybe_unused]] static const bool any360_bound_##name = ::any360::host::rexglue::RegisterBoundExport(#name, &__imp__##name);

#define ANY360_REXGLUE_BIND_SYSTEM(name, group)                                                                    \
  extern "C" void any360_##name(PPCContext& ctx, uint8_t* base);                                                    \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {                                        \
    if (::any360::host::rexglue::DirectCall(::any360::host::rexglue::SysGroup::group)) [[likely]]                   \
      return any360_##name(ctx, base);                                                                              \
    static const ::any360::host::rexglue::GuestFunction reference =                                                 \
        ::any360::host::rexglue::ReferenceExport("__imp__" #name);                                                  \
    ::any360::host::rexglue::CallSystemExport(::any360::host::rexglue::SysGroup::group, #name, &any360_##name, reference, \
                                              ctx, base);                                                                \
  }                                                                                                                \
  ANY360_REXGLUE_REGISTER_EXPORT(name)

// KeTlsGetValue (ctx.r13 the PCR, ctx.r3 the slot and the result): with its group called directly and the TLS bound
// published, the override reads the slot itself (threading_inline.h); any360_<name> is its route otherwise.
#define ANY360_REXGLUE_BIND_TLS_GET(name, group)                                                                    \
  extern "C" void any360_##name(PPCContext& ctx, uint8_t* base);                                                    \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {                                        \
    if (::any360::host::rexglue::DirectCall(::any360::host::rexglue::SysGroup::group)) [[likely]] {                 \
      const uint32_t tls_bytes = ::any360::sys::published_tls_bytes.load(std::memory_order_relaxed);                \
      if (tls_bytes != ::any360::sys::kTlsBytesUnpublished) [[likely]] {                                            \
        ctx.r3.u64 = ::any360::sys::ReadTlsSlot({base}, ctx.r13.u32, ctx.r3.u32, tls_bytes);                       \
        return;                                                                                                     \
      }                                                                                                             \
    }                                                                                                               \
    static const ::any360::host::rexglue::GuestFunction reference =                                                 \
        ::any360::host::rexglue::ReferenceExport("__imp__" #name);                                                  \
    ::any360::host::rexglue::CallSystemExport(::any360::host::rexglue::SysGroup::group, #name, &any360_##name, reference, \
                                              ctx, base);                                                           \
  }                                                                                                                 \
  ANY360_REXGLUE_REGISTER_EXPORT(name)

// The title's own mftb: its recompiled code calls the runtime's guest clock (REX_QUERY_TIMEBASE), which this definition
// in the title takes from the runtime's import library, as the overrides above. Every mftb of the title, the natives'
// QueryPerformanceCounter and the kernel's clocks then read one time base.
#define ANY360_REXGLUE_BIND_TIME_BASE() \
  uint64_t rex::chrono::Clock::QueryGuestTickCount() { return ::any360::host::rexglue::GuestTimeBase(); }

// The display calls of display_exports.inc: the same override, routed by CallDisplayExport.
#define ANY360_REXGLUE_BIND_DISPLAY(name)                                                                       \
  extern "C" void any360_##name(PPCContext& ctx, uint8_t* base);                                                \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {                                    \
    static const ::any360::host::rexglue::GuestFunction reference =                                             \
        ::any360::host::rexglue::ReferenceExport("__imp__" #name);                                              \
    ::any360::host::rexglue::CallDisplayExport(#name, &any360_##name, reference, ctx, base);                    \
  }

#define ANY360_REXGLUE_SYSTEM_REFERENCE(name)                                \
  static const ::any360::host::rexglue::GuestFunction reference =          \
      ::any360::host::rexglue::ReferenceExport("__imp__" #name)

#define ANY360_REXGLUE_BIND_HANDLE(name, group, reg)                                                                    \
  extern "C" void any360_##name(PPCContext& ctx, uint8_t* base);                                                         \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {                                             \
    if (::any360::host::rexglue::DirectHandleCall(::any360::host::rexglue::SysGroup::group, ctx.reg.u32)) [[likely]]     \
      return any360_##name(ctx, base);                                                                                   \
    ANY360_REXGLUE_SYSTEM_REFERENCE(name);                                                                               \
    ::any360::host::rexglue::CallHandleExport(::any360::host::rexglue::SysGroup::group, #name, &any360_##name, reference, \
                                              ctx.reg.u32, ctx, base);                                                   \
  }                                                                                                                     \
  ANY360_REXGLUE_REGISTER_EXPORT(name)

#define ANY360_REXGLUE_BIND_HANDLE_AT(name, group, reg)                                                                 \
  extern "C" void any360_##name(PPCContext& ctx, uint8_t* base);                                                         \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {                                             \
    uint32_t handle = 0;                                                                                                 \
    if (ctx.reg.u32) handle = __builtin_bswap32(*reinterpret_cast<const uint32_t*>(base + ctx.reg.u32));                 \
    if (::any360::host::rexglue::DirectHandleCall(::any360::host::rexglue::SysGroup::group, handle)) [[likely]]          \
      return any360_##name(ctx, base);                                                                                   \
    ANY360_REXGLUE_SYSTEM_REFERENCE(name);                                                                               \
    ::any360::host::rexglue::CallHandleExport(::any360::host::rexglue::SysGroup::group, #name, &any360_##name, reference, \
                                              handle, ctx, base);                                                        \
  }                                                                                                                     \
  ANY360_REXGLUE_REGISTER_EXPORT(name)

#define ANY360_REXGLUE_BIND_PATH(name, group, reg, kind)                                                                \
  extern "C" void any360_##name(PPCContext& ctx, uint8_t* base);                                                         \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {                                             \
    ANY360_REXGLUE_SYSTEM_REFERENCE(name);                                                                               \
    ::any360::host::rexglue::CallPathExport(::any360::host::rexglue::SysGroup::group, #name, &any360_##name, reference,   \
                                            ::any360::host::rexglue::PathKind::kind, ctx.reg.u32, ctx, base);            \
  }                                                                                                                     \
  ANY360_REXGLUE_REGISTER_EXPORT(name)

#define ANY360_REXGLUE_BIND_BOTH(name, group)                                                                           \
  extern "C" void any360_##name(PPCContext& ctx, uint8_t* base);                                                         \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {                                             \
    if (::any360::host::rexglue::DirectCall(::any360::host::rexglue::SysGroup::group)) [[likely]]                        \
      return any360_##name(ctx, base);                                                                                   \
    ANY360_REXGLUE_SYSTEM_REFERENCE(name);                                                                               \
    ::any360::host::rexglue::CallBothExport(::any360::host::rexglue::SysGroup::group, #name, &any360_##name, reference,   \
                                            ctx, base);                                                                  \
  }                                                                                                                     \
  ANY360_REXGLUE_REGISTER_EXPORT(name)
