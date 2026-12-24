// The kernel pool (ExAllocatePool*, ExFreePool). Blocks up to kMaxSmall bytes come from 64 KB slabs of fixed-size
// slots, one size class a slab, each class keeping a stack of its free slots and at most one slab with no block in
// use; a block is 16-byte aligned and its 8 bytes before hold an NT pool header (previous size and block size in
// 8-byte units, pool index, pool type + 1 while allocated and 0 once freed, the tag). Larger blocks are whole pages
// with no header. Blocks come zeroed. A small block is freed by any address inside it, a large one by an address in
// its first page; freeing a free small block is counted and ignored.
#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "guest.h"

namespace any360::sys {

class PoolAllocator {
 public:
  static constexpr uint32_t kSlabBytes = 0x10000, kHeaderBytes = 8, kMaxSmall = 2032 - kHeaderBytes;
  static constexpr uint32_t kTagNone = 0x656E6F4E;  // 'None', the tag of ExAllocatePool

  uint32_t Allocate(Guest g, uint32_t size, uint32_t tag = kTagNone, uint32_t type = 0);
  void Free(Guest g, uint32_t address);
  // Every slab with no block in use given back to the memory manager (a class keeps one otherwise).
  void Trim();
  // Every slab forgotten, with the memory manager's own reset.
  void Reset();

  struct Stats {
    uint64_t allocations = 0, frees = 0, double_frees = 0, small_in_use = 0;
    uint32_t slabs = 0;
  };
  Stats stats() const;
  // The block's size class (its slot's bytes, header included) for a small block's address, 0 otherwise.
  uint32_t SlotBytes(uint32_t address) const;

  // The size classes: a slot's bytes, header included. A slab's slot i has its header at base + 8 + i * stride.
  static constexpr std::array<uint16_t, 23> kStrides = {32,  48,  64,  80,  96,  112,  128,  160,  192,  224,  256, 320,
                                                        384, 448, 512, 640, 768, 896, 1024, 1280, 1536, 1792, 2032};

 private:
  struct Slab {
    uint32_t base = 0, stride = 0, slots = 0, used = 0;
    uint8_t cls = 0;
    std::vector<uint64_t> live;  // one bit a slot
  };
  struct Class {
    std::vector<uint32_t> free;  // slot addresses (the header's), last freed on top
    uint32_t empty_slabs = 0;
  };
  Slab* SlabOf(uint32_t address);
  bool AddSlab(Guest g, uint8_t cls);
  void ReleaseSlab(uint32_t index);

  mutable std::mutex mutex_;
  std::array<Class, kStrides.size()> classes_;
  std::vector<Slab> slabs_;                          // a released slab's entry is reused (base 0 while unused)
  std::unordered_map<uint32_t, uint32_t> by_page_;   // 4 KB page number -> slab index
  Stats stats_;
};

PoolAllocator& Pool();

}  // namespace any360::sys
