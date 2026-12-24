#include "any360/sys/pool.h"

#include <algorithm>
#include <cstring>

#include "any360/sys/memory.h"

namespace any360::sys {

namespace {

constexpr uint32_t kFirstHeader = 8;

int ClassOf(uint32_t size) {
  if (size > PoolAllocator::kMaxSmall) return -1;
  const uint32_t need = size + PoolAllocator::kHeaderBytes;
  const auto& s = PoolAllocator::kStrides;
  return int(std::lower_bound(s.begin(), s.end(), need) - s.begin());
}

}  // namespace

PoolAllocator& Pool() {
  static PoolAllocator pool;
  return pool;
}

PoolAllocator::Slab* PoolAllocator::SlabOf(uint32_t address) {
  const auto it = by_page_.find(address >> 12);
  return it == by_page_.end() ? nullptr : &slabs_[it->second];
}

bool PoolAllocator::AddSlab(Guest g, uint8_t cls) {
  const uint32_t base = Memory().AllocatePages(g, kSlabBytes, true);
  if (!base) return false;
  uint32_t index = 0;
  while (index < slabs_.size() && slabs_[index].base) ++index;
  if (index == slabs_.size()) slabs_.emplace_back();
  Slab& s = slabs_[index];
  s.base = base, s.stride = kStrides[cls], s.cls = cls, s.used = 0;
  s.slots = (kSlabBytes - kFirstHeader) / s.stride;
  s.live.assign((s.slots + 63) / 64, 0);
  for (uint32_t p = 0; p < kSlabBytes / 0x1000; ++p) by_page_[(base >> 12) + p] = index;
  Class& c = classes_[cls];
  c.free.reserve(c.free.size() + s.slots);
  for (uint32_t i = s.slots; i-- > 0;) c.free.push_back(base + kFirstHeader + i * s.stride);
  ++c.empty_slabs;
  ++stats_.slabs;
  return true;
}

void PoolAllocator::ReleaseSlab(uint32_t index) {
  Slab& s = slabs_[index];
  Class& c = classes_[s.cls];
  const uint32_t lo = s.base, hi = s.base + kSlabBytes;
  std::erase_if(c.free, [&](uint32_t a) { return a >= lo && a < hi; });
  --c.empty_slabs;
  for (uint32_t p = 0; p < kSlabBytes / 0x1000; ++p) by_page_.erase((s.base >> 12) + p);
  Memory().FreePages(s.base);
  s.base = 0;
  s.live.clear();
  s.live.shrink_to_fit();
  --stats_.slabs;
}

uint32_t PoolAllocator::Allocate(Guest g, uint32_t size, uint32_t tag, uint32_t type) {
  const int cls = ClassOf(size);
  if (cls < 0) {
    const uint32_t address = Memory().AllocatePages(g, size);
    if (address) {
      std::lock_guard lock(mutex_);
      ++stats_.allocations;
    }
    return address;
  }
  std::lock_guard lock(mutex_);
  Class& c = classes_[cls];
  if (c.free.empty() && !AddSlab(g, uint8_t(cls))) return 0;
  const uint32_t header = c.free.back();
  c.free.pop_back();
  Slab& s = *SlabOf(header);
  const uint32_t slot = (header - s.base - kFirstHeader) / s.stride;
  if (s.used++ == 0) --c.empty_slabs;
  s.live[slot / 64] |= 1ull << (slot % 64);
  uint8_t* h = g.host(header);
  h[0] = uint8_t(slot ? s.stride / 8 : 0);
  h[1] = 0;
  h[2] = uint8_t(s.stride / 8);
  h[3] = uint8_t(type + 1);
  g.Store32(header + 4, tag);
  std::memset(h + kHeaderBytes, 0, s.stride - kHeaderBytes);
  ++stats_.allocations;
  ++stats_.small_in_use;
  return header + kHeaderBytes;
}

void PoolAllocator::Free(Guest g, uint32_t address) {
  {
    std::lock_guard lock(mutex_);
    if (Slab* s = SlabOf(address)) {
      const uint32_t first = s->base + kFirstHeader;
      const uint32_t slot = address < first ? s->slots : (address - first) / s->stride;
      if (slot >= s->slots || !(s->live[slot / 64] & (1ull << (slot % 64)))) {
        ++stats_.double_frees;
        return;
      }
      s->live[slot / 64] &= ~(1ull << (slot % 64));
      const uint32_t header = first + slot * s->stride;
      g.host(header)[3] = 0;
      Class& c = classes_[s->cls];
      c.free.push_back(header);
      ++stats_.frees;
      --stats_.small_in_use;
      if (--s->used == 0 && ++c.empty_slabs > 1) ReleaseSlab(uint32_t(s - slabs_.data()));
      return;
    }
    ++stats_.frees;
  }
  Memory().FreePages(address & ~0xFFFu);
}

void PoolAllocator::Trim() {
  std::lock_guard lock(mutex_);
  for (uint32_t i = 0; i < slabs_.size(); ++i) {
    if (slabs_[i].base && slabs_[i].used == 0) ReleaseSlab(i);
  }
}

void PoolAllocator::Reset() {
  std::lock_guard lock(mutex_);
  for (Class& c : classes_) c = Class{};
  slabs_.clear();
  by_page_.clear();
  stats_ = Stats{};
}

PoolAllocator::Stats PoolAllocator::stats() const {
  std::lock_guard lock(mutex_);
  return stats_;
}

uint32_t PoolAllocator::SlotBytes(uint32_t address) const {
  std::lock_guard lock(mutex_);
  const auto it = by_page_.find(address >> 12);
  return it == by_page_.end() ? 0 : slabs_[it->second].stride;
}

}  // namespace any360::sys
