// The layer's own writes into guest memory for the title (a file read's bytes, a decompression's output): the host
// is told each range before it is written. A host that watches guest memory (a renderer that takes textures and vertex
// buffers from it and protects those pages to see the title write them again) reports the range as written once and
// opens it for writing, so the layer writes straight in: no write fault a page, and no host kernel read refused by a
// protected page. Without a hook (the default) nothing is told.
#pragma once

#include <atomic>
#include <cstdint>

namespace any360::sys {

// [address, address + length) in guest addresses (virtual, or a physical view's), before the layer writes it.
using GuestWriteHook = void (*)(uint32_t address, uint32_t length, void* user);

struct GuestWrites {
  std::atomic<GuestWriteHook> hook{nullptr};
  std::atomic<void*> user{nullptr};
  std::atomic<uint64_t> told{0};  // ranges told to the hook
};

inline GuestWrites& GuestWriteState() {
  static GuestWrites state;
  return state;
}

// Set by the host before the title runs; nullptr removes it.
inline void SetGuestWriteHook(GuestWriteHook hook, void* user) {
  GuestWrites& s = GuestWriteState();
  s.user.store(user, std::memory_order_relaxed);
  s.hook.store(hook, std::memory_order_release);
}

// Called by the layer before it writes [address, address + length) for the title.
inline void BeforeGuestWrite(uint32_t address, uint32_t length) {
  GuestWrites& s = GuestWriteState();
  const GuestWriteHook hook = s.hook.load(std::memory_order_acquire);
  if (!hook || !length) return;
  s.told.fetch_add(1, std::memory_order_relaxed);
  hook(address, length, s.user.load(std::memory_order_relaxed));
}

// Called by the layer after it wrote [address, address + length) past the host's watch (Guest::unwatched).
inline void TellGuestWritten(uint32_t address, uint32_t length) { BeforeGuestWrite(address, length); }

}  // namespace any360::sys
