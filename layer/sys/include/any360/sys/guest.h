// Guest memory as the system layer sees it: a flat big-endian address space behind a host base pointer. The layer
// never keeps host pointers to guest objects; every function takes guest addresses and the base, so the same code
// serves a static recompilation (stage 0/1), a decompiled title (stage 2) and a test harness.
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>

namespace any360::sys {

// Where the guest addresses from 0xE0000000 up (the physical memory's 4 KB view) sit past `base + address` on the host:
// a runtime on a host whose mapping granularity is coarser than 4 KB (Windows' 64 KB) maps that view 0x1000 bytes
// further, and its title's code adds the same. 0 (one flat space) unless the binder sets it.
inline uint32_t g_physical_host_offset = 0;
inline void SetPhysicalHostOffset(uint32_t offset) { g_physical_host_offset = offset; }
// The runtime's mapping of physical memory (512 MB, physical address 0 first), the bytes every view of a physical page
// shows; null (the 0xA0000000 view then) unless the binder sets it.
inline uint8_t* g_physical_membase = nullptr;
inline void SetPhysicalMembase(uint8_t* membase) { g_physical_membase = membase; }

struct Guest {
  uint8_t* base;

  uint8_t* host(uint32_t address) const { return base + address + (address >= 0xE0000000u ? g_physical_host_offset : 0u); }
  // A physical address (what MmGetPhysicalAddress gives, what the audio and GPU hardware read) as the host sees it.
  uint8_t* physical(uint32_t address) const {
    address &= 0x1FFFFFFFu;
    return g_physical_membase ? g_physical_membase + address : host(0xA0000000u | address);
  }

  // Where a store to `address` lands without passing a host's watch on its page: a physical view's address through the
  // runtime's mapping of physical memory (the view at 0xE0000000 starts at physical 0x1000), any other address where
  // host() puts it.
  uint8_t* unwatched(uint32_t address) const {
    if (address < 0xA0000000u || !g_physical_membase) return host(address);
    const uint32_t offset = (address & 0x1FFFFFFFu) + (address >= 0xE0000000u ? 0x1000u : 0u);
    return offset <= 0x1FFFFFF8u ? g_physical_membase + offset : host(address);
  }

  uint8_t Load8(uint32_t address) const { return *host(address); }
  void Store8(uint32_t address, uint8_t value) const { *host(address) = value; }

  uint16_t Load16(uint32_t address) const {
    uint16_t value;
    std::memcpy(&value, host(address), sizeof(value));
    return std::byteswap(value);
  }
  void Store16(uint32_t address, uint16_t value) const {
    value = std::byteswap(value);
    std::memcpy(host(address), &value, sizeof(value));
  }

  uint32_t Load32(uint32_t address) const {
    uint32_t value;
    std::memcpy(&value, host(address), sizeof(value));
    return std::byteswap(value);
  }
  void Store32(uint32_t address, uint32_t value) const {
    value = std::byteswap(value);
    std::memcpy(host(address), &value, sizeof(value));
  }

  uint64_t Load64(uint32_t address) const {
    uint64_t value;
    std::memcpy(&value, host(address), sizeof(value));
    return std::byteswap(value);
  }
  void Store64(uint32_t address, uint64_t value) const {
    value = std::byteswap(value);
    std::memcpy(host(address), &value, sizeof(value));
  }

  // Length of the NUL-terminated byte string at `address`.
  uint32_t StringLength(uint32_t address) const {
    return uint32_t(std::strlen(reinterpret_cast<const char*>(host(address))));
  }
  // Length in characters of the NUL-terminated 16-bit string at `address`.
  uint32_t WideLength(uint32_t address) const {
    uint32_t n = 0;
    while (Load16(address + 2 * n) != 0) ++n;
    return n;
  }
};

}  // namespace any360::sys
