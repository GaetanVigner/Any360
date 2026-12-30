// The native replacements of a title's own functions, written in its port, bound and proven as the library functions are
// (xdk_natives.h): `sub_<address>` runs the native, the function's own code when the native declines a call.
//
//   #include "any360/host/title_natives.h"
//   // False, with nothing changed, for a call the native does not cover.
//   bool EraseEvents(PPCContext& ctx, uint8_t* base);
//   // The guest memory the function may write, from its registers at the call.
//   void EraseEventsWrites(const PPCContext& ctx, uint8_t* base, any360::host::rexglue::title::Writes& writes) {
//     writes.Add(ctx.r3.u32, 8);
//   }
//   ANY360_TITLE_BIND(8269EB80, EraseEvents, EraseEventsWrites)
//
// Settings: any360_xdk_natives off runs every function's own code; any360_title_skip names the addresses left to it
// ("8269EB80,8270A590", or "all"); any360_xdk_verify runs both on every call and compares, the function's own result
// kept. A call is the same when the memory `Writes` names, r3 and f1, the registers a call keeps (r1, r2, r13-r31,
// f14-f31, v64-v127) and the guest's floating-point control bits are, and neither side wrote within 256 bytes of a named range.
// r3 or f1 that no caller reads: ANY360_TITLE_BIND_VOID.
//
// The verify runs the function twice: only for one whose whole effect is memory it names (no kernel call, lock,
// allocation or callback under it).
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "image_local.h"
#include "rexglue.h"

ANY360_IMAGE_LOCAL_BEGIN
namespace any360::host::rexglue::title {

class Writes {
 public:
  void Add(uint32_t at, uint32_t size) {
    if (size) ranges.emplace_back(at, size);
  }
  std::vector<std::pair<uint32_t, uint32_t>> ranges;
};
using Native = bool (*)(PPCContext& ctx, uint8_t* base);
using NativeWrites = void (*)(const PPCContext& ctx, uint8_t* base, Writes& writes);

enum class Mode : uint32_t { kUnresolved, kNative, kOriginal, kVerify };
struct Counts {
  uint64_t declined = 0, verified = 0, different = 0;
};

// One bound function; made by ANY360_TITLE_BIND when its image loads.
struct Bound {
  Bound(uint32_t address, const char* name, GuestFunction original, Native native, NativeWrites writes, bool returns);
  const uint32_t address;
  const char* const name;
  const GuestFunction original;
  const Native native;
  const NativeWrites writes;
  const bool returns;
  std::atomic<Mode> mode{Mode::kUnresolved};
  std::atomic<uint64_t> declined{0}, verified{0}, different{0};
  Counts counts() const { return {declined.load(), verified.load(), different.load()}; }
};

// The calls that are not plain native ones: the settings read at the first, the function's own code, or both compared.
void RunSlow(Bound& bound, PPCContext& ctx, uint8_t* base);

inline void Run(Bound& bound, PPCContext& ctx, uint8_t* base) {
  if (bound.mode.load(std::memory_order_relaxed) != Mode::kNative) [[unlikely]] return RunSlow(bound, ctx, base);
  if (bound.native(ctx, base)) [[likely]] return;
  bound.declined.fetch_add(1, std::memory_order_relaxed);
  bound.original(ctx, base);
}

// Every bound function's mode and counts so far, a line; empty when the title binds none. The frame report and the
// verify log it.
std::string Report();

}  // namespace any360::host::rexglue::title
ANY360_IMAGE_LOCAL_END

#define ANY360_TITLE_BIND_AS(address, native, writes, returns)                                                 \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                             \
  static ::any360::host::rexglue::title::Bound any360_title_bound_##address(                                   \
      0x##address##u, #native, reinterpret_cast<::any360::host::rexglue::GuestFunction>(&__imp__sub_##address), \
      &native, &writes, returns);                                                                              \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                                   \
    ::any360::host::rexglue::title::Run(any360_title_bound_##address, ctx, base);                              \
  }
#define ANY360_TITLE_BIND(address, native, writes) ANY360_TITLE_BIND_AS(address, native, writes, true)
#define ANY360_TITLE_BIND_VOID(address, native, writes) ANY360_TITLE_BIND_AS(address, native, writes, false)
