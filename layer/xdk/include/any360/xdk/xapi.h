// any360::xdk: native replacements of functions of the XDK's XAPI library (xapilib), as crt.h has the C runtime's.
// The rule they follow: docs/NATIVE_FUNCTIONS.md.
#pragma once

#include <cstdint>
#include <cstring>

#include "crt.h"

namespace any360::xdk {

// The XDK's vector copy (r3 destination, r4 source, r5 size; returns the destination): the function the three titles
// read carry next to XAPI, which copies 16-byte vectors, asks for the source's cache lines ahead (dcbt) and zeroes
// the destination's 128-byte cache lines ahead of writing them (dcbz128). Its name is not in the titles; what it
// does is XMemCpy's, the name used here.
//
// For two ranges that do not overlap it writes exactly the `size` bytes of the destination, a forward copy. When
// they overlap the lines it zeroes ahead can be the source's own bytes, not read yet: the result is neither
// memcpy's nor memmove's, and the function's own code keeps those calls. Below 16 bytes its code copies the last
// bytes in a loop that subtracts a global of the title from the count (1 in the titles read): `small_sizes` says
// the caller has checked that global, without which those sizes are the function's own code's too.
inline bool XMemCpyAccepts(uint32_t dest, uint32_t source, uint32_t size, bool small_sizes) {
  if (size < 16 && !small_sizes) return false;
  // From 16 bytes the function reads aligned source vectors and stores aligned destination vectors: with the two 1 to 3
  // mod 4 apart no copy of crt.h keeps both sides whole (its copy for them reads the source unaligned), so the
  // function's own code keeps those calls.
  if (size >= 16 && ((dest - source) & 3) != 0) return false;
  const bool apart = dest >= source ? dest - source >= size : source - dest >= size;
  return apart && detail::ArePlain(dest, source, size);
}

// The copy reads the source in aligned pieces and writes whole destination words and doublewords (crt.h's
// MoveAscending), as the function's aligned vectors do.
inline bool XMemCpy(const Memory& memory, uint32_t dest, uint32_t source, uint32_t size, bool small_sizes) {
  if (!XMemCpyAccepts(dest, source, size, small_sizes)) return false;
  detail::MoveAscending(memory.Host(dest), memory.Host(source), size);
  return true;
}

// The XDK's vector fill (r3 destination, r4 the byte, r5 size; returns the destination), XMemCpy's counterpart: the
// function writes the low byte of r4 into the `size` bytes of the destination, memset's result. Below 16 bytes it
// stores them one by one; from 16 on, the bytes up to the next 16 (stvlx), 16-byte vectors up to the next 128, the
// 128-byte cache lines zeroed (dcbz128) then filled, the last vectors and the last bytes (stvrx). The vectors it
// stores apart from the cache lines are placed by a global of the title added to the address after each one (16 in
// the titles read: `vector_step_16` says the caller has checked it): sizes from 16 on are the function's own code
// without it. Its name is not in the titles; what it does is XMemSet's, the name used here. Its register save (r28-
// r31 and the return address below r1) is a frame no caller can see, as XMemCpy's.
inline bool XMemSetAccepts(uint32_t dest, uint32_t size, bool vector_step_16) {
  return (size < 16 || vector_step_16) && IsPlainMemory(dest, size);
}
inline bool XMemSet(const Memory& memory, uint32_t dest, uint32_t byte, uint32_t size, bool vector_step_16) {
  if (!XMemSetAccepts(dest, size, vector_step_16)) return false;
  std::memset(memory.Host(dest), int(byte & 0xFF), size);
  return true;
}

// QueryPerformanceCounter: the time base (mftb) stored at r3, 64 bits in the guest's order, r3 1. `clock()` is one mftb.
// Two builds: one mftb, or a second one when the first's low half is 0 (`rereads_zero`). Declines a counter that is not
// plain memory, before it reads the clock.
template <typename Clock>
bool XapiQueryPerformanceCounter(const Memory& memory, uint32_t counter, bool rereads_zero, uint64_t& r3, Clock&& clock) {
  if (!IsPlainMemory(counter, 8)) return false;
  uint64_t ticks = clock();
  if (rereads_zero && !uint32_t(ticks)) ticks = clock();
  detail::StoreBig64(memory.Host(counter), ticks);
  r3 = 1;
  return true;
}

// GetLastError and SetLastError: the thread's last error, a 32-bit field of the kernel's thread (+352) that the
// processor's control region (r13) names at +256. While that region's field at +336 is not zero (a DPC runs: there
// is no thread to speak of) GetLastError gives 0 and SetLastError stores nothing. Both decline a control region or
// a thread that is not plain memory. SetLastError leaves r3 as it came; its plan says what it writes.
namespace detail {
inline uint32_t LoadBig32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
// Whether the control region can be read, and where the thread's last error is (0: a DPC runs, nowhere).
inline bool LastErrorField(const Memory& memory, uint32_t pcr, uint32_t& field) {
  field = 0;
  if (!IsPlainMemory(pcr, 340)) return false;
  if (LoadBig32(memory.Host(pcr + 336))) return true;
  field = LoadBig32(memory.Host(pcr + 256)) + 352;
  return IsPlainMemory(field, 4);
}
}  // namespace detail
inline bool XapiGetLastError(const Memory& memory, uint32_t pcr, uint64_t& r3) {
  uint32_t field;
  if (!detail::LastErrorField(memory, pcr, field)) return false;
  r3 = field ? detail::LoadBig32(memory.Host(field)) : 0;
  return true;
}
inline bool XapiSetLastErrorPlan(const Memory& memory, uint32_t pcr, Range& write) {
  uint32_t field;
  write = {0, 0};
  if (!detail::LastErrorField(memory, pcr, field)) return false;
  if (field) write = {field, 4};
  return true;
}
inline bool XapiSetLastError(const Memory& memory, uint32_t pcr, uint32_t error) {
  Range write;
  if (!XapiSetLastErrorPlan(memory, pcr, write)) return false;
  if (write.size) {
    uint8_t* to = memory.Host(write.at);
    to[0] = uint8_t(error >> 24), to[1] = uint8_t(error >> 16), to[2] = uint8_t(error >> 8), to[3] = uint8_t(error);
  }
  return true;
}

// CreateFiber (r3 stack size, r4 start routine, r5 parameter) and ConvertThreadToFiber (r3 parameter): XAPI's fiber
// is a 2640-byte structure from the title's allocator (XMemAlloc, its tag in r4). These are the functions' own work
// between their calls (the allocator, MmCreateKernelStack, the allocator's free, SetLastError), which the binding
// (any360/host/xdk_natives.h) makes as the functions do.
constexpr uint32_t kXapiFiberSize = 2640;
constexpr uint32_t kXapiFiberLeastStack = 16384;
// The thread (the word at r13 + 256): its fiber at +356, its stack's base and limits at +208, +92, +96, its process
// at +132, whose +28 is the default stack size.
constexpr uint32_t kXapiThreadFiber = 356, kXapiThreadProcess = 132, kXapiProcessStackSize = 28;

namespace detail {
inline void StoreBig32(const Memory& memory, uint32_t at, uint32_t v) { Store32(memory.Host(at), __builtin_bswap32(v)); }
inline uint32_t GuestWord(const Memory& memory, uint32_t at) {
  uint32_t v;
  std::memcpy(&v, memory.Host(at), 4);
  return __builtin_bswap32(v);
}
}  // namespace detail

// Whether CreateFiber's reads can be made: the thread's word in the control region (r13 + 256), and for a stack size
// of 0 the thread's process (+132) and the process's default stack size (+28).
inline bool XapiCreateFiberReadable(const Memory& memory, uint32_t pcr, uint32_t requested) {
  if (requested) return true;
  if (!IsPlainMemory(pcr + 256, 4)) return false;
  const uint32_t thread = detail::GuestWord(memory, pcr + 256);
  if (!IsPlainMemory(thread + kXapiThreadProcess, 4)) return false;
  return IsPlainMemory(detail::GuestWord(memory, thread + kXapiThreadProcess) + kXapiProcessStackSize, 4);
}
// The kernel stack CreateFiber asks for: the size rounded up to 4 KB (in 32 bits), 0 the process's default, and 16 KB
// at least. The caller has checked XapiCreateFiberReadable.
inline uint32_t XapiFiberStackSize(const Memory& memory, uint32_t pcr, uint32_t requested) {
  uint32_t size;
  if (requested) {
    size = (requested + 4095u) & 0xFFFFF000u;
  } else {
    const uint32_t thread = detail::GuestWord(memory, pcr + 256);
    size = detail::GuestWord(memory, detail::GuestWord(memory, thread + kXapiThreadProcess) + kXapiProcessStackSize);
  }
  return size < kXapiFiberLeastStack ? kXapiFiberLeastStack : size;
}
// CreateFiber's stores once it has the structure and the stack (`top`, from MmCreateKernelStack, `size` bytes): +0
// the parameter, +4 and +8 the top, +12 the limit (top - size), the 80 bytes below the top zeroed, +48 the fiber's
// r1 (top - 80) and +288 its r31 (the start routine) as doublewords, +28 its lr (the start thunk). Each word is placed
// as the function's own stores place it (the physical view's offset taken per word).
inline void XapiCreateFiberFill(const Memory& memory, uint32_t fiber, uint32_t top, uint32_t size, uint32_t parameter,
                                uint32_t start, uint32_t thunk) {
  using detail::StoreBig32;
  StoreBig32(memory, fiber + 4, top);
  StoreBig32(memory, fiber + 8, top);
  StoreBig32(memory, fiber + 0, parameter);
  StoreBig32(memory, fiber + 12, top - size);
  const uint32_t frame = top - 80;
  if (IsPlainMemory(frame, 80)) {
    std::memset(memory.Host(frame), 0, 80);
  } else {
    for (uint32_t i = 0; i < 80; ++i) *memory.Host(frame + i) = 0;
  }
  StoreBig32(memory, fiber + 48, 0);
  StoreBig32(memory, fiber + 52, frame);
  StoreBig32(memory, fiber + 288, 0);
  StoreBig32(memory, fiber + 292, start);
  StoreBig32(memory, fiber + 28, thunk);
}
// Whether ConvertThreadToFiber's reads and its thread's store can be made: the control region's thread word, and the
// thread from +92 to its fiber word at +356.
inline bool XapiThreadFiberReadable(const Memory& memory, uint32_t pcr) {
  if (!IsPlainMemory(pcr + 256, 4)) return false;
  return IsPlainMemory(detail::GuestWord(memory, pcr + 256) + 92, kXapiThreadFiber + 4 - 92);
}
// ConvertThreadToFiber's stores once it has the structure: +0 the parameter, +4, +8 and +12 the thread's +208, +92
// and +96, and the structure made the thread's fiber (+356).
inline void XapiThreadFiberFill(const Memory& memory, uint32_t thread, uint32_t fiber, uint32_t parameter) {
  using detail::GuestWord;
  using detail::StoreBig32;
  StoreBig32(memory, fiber + 0, parameter);
  StoreBig32(memory, fiber + 4, GuestWord(memory, thread + 208));
  StoreBig32(memory, fiber + 8, GuestWord(memory, thread + 92));
  StoreBig32(memory, fiber + 12, GuestWord(memory, thread + 96));
  StoreBig32(memory, thread + kXapiThreadFiber, fiber);
}

}  // namespace any360::xdk
