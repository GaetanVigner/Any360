#include "any360/sys/memory.h"

#include "any360/sys/activity.h"
#include "any360/sys/pool.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <utility>

#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
#include <emmintrin.h>
#endif

namespace any360::sys {

namespace {

constexpr uint32_t kStatusSuccess = 0, kStatusInvalidParameter = 0xC000000D, kStatusNoMemory = 0xC0000017,
                   kStatusBufferTooSmall = 0xC0000023;
constexpr uint8_t kFree = 0, kReserved = 1, kCommitted = 3;

uint32_t RoundUp(uint32_t value, uint32_t to) { return (value + to - 1) / to * to; }

// The protection the manager keeps: NOACCESS / READONLY / READWRITE plus the cache bits, as the kernel reports it.
uint32_t Normalize(uint32_t protect) {
  uint32_t result;
  if (protect & (kPageReadOnly | kPageExecuteRead)) result = kPageReadOnly;
  else if (protect & (kPageReadWrite | kPageExecuteReadWrite)) result = kPageReadWrite;
  else result = kPageNoAccess;
  return result | (protect & (kPageNoCache | kPageWriteCombine));
}

}  // namespace


MemoryManager::MemoryManager() { Reset(); }

void MemoryManager::Reset() {
  std::lock_guard lock(mutex_);
  Reset({{0x00000000, 0x40000000, 0x1000, false},
         {0x40000000, 0x3F000000, 0x10000, false},
         {0xA0000000, 0x20000000, 0x10000, true},
         {0xC0000000, 0x20000000, 0x1000000, true},
         {0xE0000000, 0x1FD00000, 0x1000, true},
         {0x8C000000, 0x04000000, 0x10000, false, true}});
}

void MemoryManager::Reset(const std::vector<HeapSpec>& specs) {
  Pool().Reset();
  std::lock_guard lock(mutex_);
  heaps_.clear();
  physical_space_ = 0;
  for (const HeapSpec& spec : specs) {
    Heap heap;
    heap.spec = spec;
    heap.shift = uint32_t(std::countr_zero(spec.page_size));
    heap.pages.resize(spec.size / spec.page_size);
    heap.taken.assign((heap.pages.size() + 63) / 64, 0);
    heaps_.push_back(std::move(heap));
    if (spec.physical) physical_space_ = std::max(physical_space_, spec.size + (spec.base >= 0xE0000000 ? 0x1000u : 0u));
  }
  physical_pages_.assign((physical_space_ / 0x1000 + 1 + 63) / 64, 0);
}

const MemoryManager::Heap* MemoryManager::Find(uint32_t address) const {
  for (const Heap& heap : heaps_) {
    if (address >= heap.spec.base && address - heap.spec.base < heap.spec.size) return &heap;
  }
  return nullptr;
}

MemoryManager::Heap* MemoryManager::ByPageSize(bool physical, uint32_t page_size) {
  for (Heap& heap : heaps_) {
    if (heap.spec.physical == physical && !heap.spec.encrypted && heap.spec.page_size == page_size) return &heap;
  }
  return nullptr;
}

uint32_t MemoryManager::PhysicalAddress(uint32_t address) const {
  const Heap* heap = Find(address);
  if (!heap || !heap->spec.physical) return 0xFFFFFFFF;
  return address - heap->spec.base + (heap->spec.base >= 0xE0000000 ? 0x1000 : 0);
}

namespace {

// Bits [first, first + count) of `bits` set or cleared, a word at a time.
void SetBits(std::vector<uint64_t>& bits, uint64_t first, uint64_t count, bool value) {
  const uint64_t end = std::min<uint64_t>(first + count, uint64_t(bits.size()) * 64);
  while (first < end) {
    const uint64_t word = first / 64, low = first % 64, n = std::min<uint64_t>(64 - low, end - first);
    const uint64_t mask = (n == 64 ? ~0ull : ((1ull << n) - 1)) << low;
    bits[word] = value ? bits[word] | mask : bits[word] & ~mask;
    first += n;
  }
}

// The 64 bits of `bits` from bit `first` (bits past the end read as 0).
uint64_t BitsAt(const std::vector<uint64_t>& bits, uint64_t first) {
  const uint64_t word = first / 64, low = first % 64;
  const uint64_t a = word < bits.size() ? bits[word] : 0, b = word + 1 < bits.size() ? bits[word + 1] : 0;
  return low ? (a >> low) | (b << (64 - low)) : a;
}

// Whether any of bits [first, first + count) is set.
bool AnyBit(const std::vector<uint64_t>& bits, uint64_t first, uint64_t count) {
  for (uint64_t at = first; at < first + count; at += 64) {
    const uint64_t n = std::min<uint64_t>(64, first + count - at);
    if (BitsAt(bits, at) & (n == 64 ? ~0ull : ((1ull << n) - 1))) return true;
  }
  return false;
}

// Whole pages zeroed; from 1 MB with stores that bypass the caches.
void ZeroPages(uint8_t* p, uint32_t size) {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
  if (size >= 0x100000 && reinterpret_cast<uintptr_t>(p) % 64 == 0 && size % 64 == 0) {
    const __m128i zero = _mm_setzero_si128();
    for (uint32_t i = 0; i < size; i += 64) {
      _mm_stream_si128(reinterpret_cast<__m128i*>(p + i), zero);
      _mm_stream_si128(reinterpret_cast<__m128i*>(p + i + 16), zero);
      _mm_stream_si128(reinterpret_cast<__m128i*>(p + i + 32), zero);
      _mm_stream_si128(reinterpret_cast<__m128i*>(p + i + 48), zero);
    }
    _mm_sfence();
    return;
  }
#endif
  std::memset(p, 0, size);
}

}  // namespace

bool MemoryManager::PhysicalFree(uint32_t physical, uint32_t size) const {
  const uint64_t first = physical / 0x1000, end = std::max<uint64_t>(first, (uint64_t(physical) + size) / 0x1000);
  return !AnyBit(physical_pages_, first, end - first);
}

void MemoryManager::MarkPhysical(uint32_t physical, uint32_t size, bool used) {
  const uint64_t first = physical / 0x1000, end = std::max<uint64_t>(first, (uint64_t(physical) + size) / 0x1000);
  SetBits(physical_pages_, first, end - first, used);
}

void MemoryManager::MarkTaken(Heap& heap, uint32_t start, uint32_t count, bool taken) {
  SetBits(heap.taken, start, std::min<uint64_t>(count, heap.pages.size() > start ? heap.pages.size() - start : 0), taken);
}

uint64_t MemoryManager::TakenWord(const Heap& heap, uint32_t word) const {
  uint64_t bits = heap.taken[word];
  if (!heap.spec.physical) return bits;
  const uint64_t per_page = heap.spec.page_size / 0x1000, physical_first = PhysicalAddress(heap.spec.base) / 0x1000;
  if (per_page == 1) return bits | BitsAt(physical_pages_, physical_first + uint64_t(word) * 64);
  for (uint32_t i = 0; i < 64; ++i) {
    if (!(bits >> i & 1) && AnyBit(physical_pages_, physical_first + (uint64_t(word) * 64 + i) * per_page, per_page)) bits |= 1ull << i;
  }
  return bits;
}

uint32_t MemoryManager::FreeAtOrBelow(const Heap& heap, uint32_t page) const {
  if (page >= heap.pages.size()) page = uint32_t(heap.pages.size() - 1);
  for (int64_t word = page / 64; word >= 0; --word) {
    uint64_t free = ~TakenWord(heap, uint32_t(word));
    if (word == page / 64 && page % 64 != 63) free &= (2ull << (page % 64)) - 1;
    if (free) return uint32_t(word * 64 + 63 - std::countl_zero(free));
  }
  return kNoPage;
}

uint32_t MemoryManager::FreeAtOrAbove(const Heap& heap, uint32_t page) const {
  for (uint64_t word = page / 64; word * 64 < heap.pages.size(); ++word) {
    uint64_t free = ~TakenWord(heap, uint32_t(word));
    if (word == page / 64) free &= ~0ull << (page % 64);
    if (free) {
      const uint64_t found = word * 64 + std::countr_zero(free);
      return found < heap.pages.size() ? uint32_t(found) : kNoPage;
    }
  }
  return kNoPage;
}

bool MemoryManager::AllocRange(Heap& heap, uint32_t low, uint32_t high, uint32_t size, uint32_t alignment, uint8_t state,
                               uint32_t protect, bool top_down, uint32_t& address) {
  const uint32_t pages = size >> heap.shift, align_pages = std::max<uint32_t>(1, alignment >> heap.shift);
  const uint32_t first = (low - heap.spec.base) >> heap.shift, last = (high - heap.spec.base) >> heap.shift;
  if (pages == 0 || pages > heap.pages.size()) return false;
  constexpr uint32_t kFits = 0xFFFFFFFF, kOutside = 0xFFFFFFFE;  // kOutside: past the heap or the range
  // kFits, or a page of the window [start, start + pages) that is taken (in the heap, or its physical page in another
  // view of the physical space): the lowest one searching down, the highest one searching up, so the search can skip
  // every window holding it instead of trying them one alignment step at a time (a full heap took seconds).
  const uint32_t physical_base = heap.spec.physical ? PhysicalAddress(heap.spec.base) : 0;
  auto blocking = [&](uint32_t start) -> uint32_t {
    if (start + pages > heap.pages.size() || start + pages - 1 > last) return kOutside;
    uint32_t found = kFits;
    for (uint32_t p = start; p < start + pages; ++p) {
      if (heap.pages[p].state != kFree) {
        found = p;
        if (top_down) return p;  // the lowest
      }
    }
    if (found != kFits) return found;  // the highest
    if (heap.spec.physical) {
      const uint32_t physical = physical_base + (start << heap.shift);
      const uint32_t begin = physical / 0x1000, end = std::min<uint32_t>((physical + size) / 0x1000, uint32_t(physical_pages_.size() * 64));
      for (uint32_t q = begin; q < end; ++q) {
        if (physical_pages_[q / 64] >> (q % 64) & 1) {
          found = start + ((q * 0x1000 - physical) >> heap.shift);
          if (top_down) return found;
        }
      }
    }
    return found;
  };
  auto take = [&](uint32_t start) {
    for (uint32_t p = start; p < start + pages; ++p) {
      heap.pages[p] = {start, pages, state, uint16_t(protect), uint16_t(protect)};
    }
    MarkTaken(heap, start, pages, true);
    if (heap.spec.physical) MarkPhysical(PhysicalAddress(heap.spec.base + (start << heap.shift)), size, true);
    address = heap.spec.base + (start << heap.shift);
    return true;
  };
  // Heaps that do not start at zero skip their first page, as the kernel does, so no allocation is at a heap's base
  // that could be mistaken for a null or an image address; the low heap skips page 0 (null).
  const uint32_t start_min = std::max<uint32_t>(first, 1);
  if (top_down && pages <= 64) {
    // A word of the page map at a time: the starts of every free window of `pages` pages in the word (the free bits
    // anded with themselves shifted down, the next word up supplying the window's end), kept when aligned and in
    // range; the highest is the window a page-by-page search would reach first.
    const uint32_t end = std::min<uint32_t>(last, uint32_t(heap.pages.size() - 1));
    if (end + 1 < pages) return false;
    int64_t limit = (end + 1 - pages) / align_pages * align_pages;
    const uint64_t words = (heap.pages.size() + 63) / 64;
    auto free_word = [&](uint64_t word) -> uint64_t {
      if (word >= words) return 0;
      uint64_t free = ~TakenWord(heap, uint32_t(word));
      const uint64_t past = heap.pages.size() - word * 64;
      return past >= 64 ? free : free & ((1ull << past) - 1);
    };
    while (limit >= int64_t(start_min)) {
      const uint64_t word = uint64_t(limit) / 64;
      const unsigned __int128 x = (unsigned __int128)free_word(word) | ((unsigned __int128)free_word(word + 1) << 64);
      unsigned __int128 y = x;
      for (uint32_t i = 1; i < pages; ++i) y &= x >> i;
      uint64_t starts = uint64_t(y);
      const uint32_t top_bit = uint32_t(uint64_t(limit) % 64);
      if (top_bit != 63) starts &= (2ull << top_bit) - 1;
      if (word * 64 < start_min) starts &= ~0ull << (start_min - word * 64);
      if (align_pages > 1) {
        uint64_t aligned = 0;
        for (uint64_t at = (word * 64 + align_pages - 1) / align_pages * align_pages; at < word * 64 + 64; at += align_pages) {
          aligned |= 1ull << (at - word * 64);
        }
        starts &= aligned;
      }
      if (!starts) {
        limit = int64_t(word * 64) - 1;
        continue;
      }
      const uint32_t candidate = uint32_t(word * 64 + 63 - std::countl_zero(starts));
      if (blocking(candidate) == kFits && Claim(heap, candidate, pages, protect)) return take(candidate);
      limit = int64_t(candidate) - 1;  // refused: what the other side holds is marked now
    }
    return false;
  }
  if (top_down) {
    uint32_t start = std::min<uint32_t>(last, uint32_t(heap.pages.size() - 1));
    start = start + 1 >= pages ? (start + 1 - pages) / align_pages * align_pages : 0;
    for (;;) {
      uint32_t next = start - std::min(start, align_pages);  // one step down
      if (start >= start_min) {
        const uint32_t taken = blocking(start);
        if (taken == kFits) {
          if (Claim(heap, start, pages, protect)) return take(start);
        } else if (taken >= start && taken < start + pages) {
          // Every window holding `taken` fails: the next one ends below it.
          const uint32_t free = FreeAtOrBelow(heap, taken);
          if (free == kNoPage || free + 1 < pages) return false;
          next = std::min(next, (free + 1 - pages) / align_pages * align_pages);
        }
      }
      if (start < align_pages || start < start_min) break;
      start = next;
    }
    return false;
  }
  for (uint32_t start = RoundUp(start_min, align_pages); start + pages <= heap.pages.size();) {
    uint32_t next = start + align_pages;
    const uint32_t taken = blocking(start);
    if (taken == kFits) {
      if (Claim(heap, start, pages, protect)) return take(start);
    } else if (taken >= start && taken < start + pages) {
      const uint32_t free = FreeAtOrAbove(heap, taken + 1);
      if (free == kNoPage) return false;
      next = std::max(next, RoundUp(free, align_pages));  // every window starting below the next free page holds a taken one
    }
    start = next;
  }
  return false;
}

bool MemoryManager::AllocFixed(Heap& heap, uint32_t address, uint32_t size, uint8_t state, uint32_t protect) {
  const uint32_t start = (address - heap.spec.base) >> heap.shift, pages = size >> heap.shift;
  if (start + pages > heap.pages.size() || pages == 0) return false;
  // Reserving needs free pages; committing needs free or reserved ones (committed pages stay as they are).
  for (uint32_t p = start; p < start + pages; ++p) {
    if (state == kReserved && heap.pages[p].state != kFree) return false;
  }
  // The runs of free pages are new here: claimed from the shared owner, all or none.
  std::vector<std::pair<uint32_t, uint32_t>> claimed;
  for (uint32_t p = start; p < start + pages;) {
    if (heap.pages[p].state != kFree) {
      ++p;
      continue;
    }
    uint32_t q = p;
    while (q < start + pages && heap.pages[q].state == kFree) ++q;
    if (!Claim(heap, p, q - p, protect)) {
      for (const auto& [first, count] : claimed) {
        if (owner_.release) owner_.release(heap.spec.base + (first << heap.shift), owner_.user);
      }
      return false;
    }
    claimed.push_back({p, q - p});
    p = q;
  }
  for (uint32_t p = start; p < start + pages; ++p) {
    Page& page = heap.pages[p];
    if (page.state == kFree) {
      page = {start, pages, state, uint16_t(protect), uint16_t(protect)};
    } else if (state == kCommitted && page.state == kReserved) {
      page.state = kCommitted;
      page.protect = uint16_t(protect);
    }
  }
  MarkTaken(heap, start, pages, true);
  return true;
}

bool MemoryManager::Release(Heap& heap, uint32_t address, uint32_t* size) {
  const uint32_t start = (address - heap.spec.base) >> heap.shift;
  if (start >= heap.pages.size() || heap.pages[start].state == kFree || heap.pages[start].region_start != start) return false;
  if (heap.spec.base == 0 && start == 0) return false;
  const uint32_t pages = heap.pages[start].region_pages;
  if (size) *size = pages << heap.shift;
  if (heap.spec.physical) MarkPhysical(PhysicalAddress(address), pages << heap.shift, false);
  for (uint32_t p = start; p < start + pages && p < heap.pages.size(); ++p) heap.pages[p] = {};
  MarkTaken(heap, start, pages, false);
  if (owner_.release) owner_.release(address, owner_.user);
  return true;
}

bool MemoryManager::Decommit(Heap& heap, uint32_t address, uint32_t size) {
  const uint32_t start = (address - heap.spec.base) >> heap.shift, pages = size >> heap.shift;
  if (start + pages > heap.pages.size()) return false;
  for (uint32_t p = start; p < start + pages; ++p) {
    if (heap.pages[p].state == kCommitted) heap.pages[p].state = kReserved;
  }
  return true;
}

bool MemoryManager::Claim(Heap& heap, uint32_t start, uint32_t pages, uint32_t protect) {
  if (!owner_.claim) return true;
  const uint32_t address = heap.spec.base + (start << heap.shift);
  if (owner_.claim(address, pages << heap.shift, protect, owner_.user)) return true;
  // The other side holds part of the range; its binder marks what it holds. Should it mark nothing, the first page is
  // taken as the other side's, so a search moves on.
  bool unmarked = true;
  for (uint32_t p = start; p < start + pages && unmarked; ++p) unmarked = heap.pages[p].state == kFree;
  if (unmarked) MarkForeign(address, heap.spec.page_size);
  return false;
}

void MemoryManager::SetSharedOwner(const SharedOwner& owner) {
  std::lock_guard lock(mutex_);
  owner_ = owner;
}

void MemoryManager::MarkForeign(uint32_t address, uint32_t size) {
  std::lock_guard lock(mutex_);
  Heap* heap = Find(address);
  if (!heap || !size) return;
  const uint32_t start = (address - heap->spec.base) >> heap->shift;
  const uint32_t end = std::min<uint32_t>(uint32_t(heap->pages.size()), (address - heap->spec.base + size - 1) / heap->spec.page_size + 1);
  for (uint32_t p = start; p < end; ++p) {
    if (heap->pages[p].state != kFree) continue;
    heap->pages[p] = {start, end - start, kCommitted, uint16_t(kPageReadWrite), uint16_t(kPageReadWrite)};
  }
  MarkTaken(*heap, start, end - start, true);
  if (heap->spec.physical) MarkPhysical(PhysicalAddress(heap->spec.base + (start << heap->shift)), (end - start) << heap->shift, true);
}

bool MemoryManager::QueryRegion(uint32_t address, RegionInfo& info) const {
  std::lock_guard lock(mutex_);
  const Heap* heap = Find(address);
  if (!heap) return false;
  const uint32_t start = (address - heap->spec.base) >> heap->shift;
  const Page& first = heap->pages[start];
  info = {};
  info.base_address = address;
  if (first.state != kFree) {
    info.allocation_base = heap->spec.base + (first.region_start << heap->shift);
    info.allocation_protect = first.allocation_protect;
    info.allocation_size = first.region_pages << heap->shift;
    info.state = first.state == kCommitted ? kMemCommit : kMemReserve;
    info.protect = first.protect;
    for (uint32_t p = start; p < first.region_start + first.region_pages && p < heap->pages.size(); ++p) {
      const Page& page = heap->pages[p];
      if (page.region_start != first.region_start || page.state != first.state || page.protect != first.protect) break;
      info.region_size += heap->spec.page_size;
    }
  } else {
    info.state = kMemFree;
    for (uint32_t p = start; p < heap->pages.size() && heap->pages[p].state == kFree; ++p) info.region_size += heap->spec.page_size;
  }
  return true;
}

uint32_t MemoryManager::AllocateVirtual(Guest g, uint32_t base_ptr, uint32_t size_ptr, uint32_t allocation_type, uint32_t protect,
                                        uint32_t) {
  std::lock_guard lock(mutex_);
  if (!base_ptr || !size_ptr || !g.Load32(size_ptr)) return kStatusInvalidParameter;
  if (!(allocation_type & (kMemCommit | kMemReset | kMemReserve))) return kStatusInvalidParameter;
  if ((allocation_type & kMemReset) && (allocation_type & ~kMemReset)) return kStatusInvalidParameter;
  const uint32_t base = g.Load32(base_ptr), requested = g.Load32(size_ptr);
  uint32_t page_size;
  Heap* heap = nullptr;
  if (base) {
    heap = Find(base);
    if (!heap || heap->spec.physical || heap->spec.encrypted) return kStatusInvalidParameter;
    page_size = heap->spec.page_size;
  } else {
    page_size = (allocation_type & kMemLargePages) ? 0x10000 : 0x1000;
    heap = ByPageSize(false, page_size);
    if (!heap) return kStatusInvalidParameter;
  }
  const uint32_t adjusted_base = base - base % page_size;
  const uint32_t size = RoundUp(int32_t(requested) < 0 ? uint32_t(-int32_t(requested)) : requested, adjusted_base ? page_size : 0x10000);
  const uint8_t state = (allocation_type & kMemCommit) ? kCommitted : kReserved;
  const uint32_t kept = Normalize(protect);
  uint32_t address = 0;
  // The pages this call commits: only they read as zeros afterwards. A page already committed keeps its contents
  // (a heap committing a range over its committed part must not lose its blocks).
  std::vector<uint32_t> newly_committed;
  if (adjusted_base) {
    if (allocation_type & kMemCommit) {
      const uint32_t first = (adjusted_base - heap->spec.base) >> heap->shift, count = size >> heap->shift;
      for (uint32_t p = first; p < first + count && p < heap->pages.size(); ++p) {
        if (heap->pages[p].state != kCommitted) newly_committed.push_back(p);
      }
    }
    if (!AllocFixed(*heap, adjusted_base, size, state, kept)) return kStatusNoMemory;
    address = adjusted_base;
  } else if (!AllocRange(*heap, heap->spec.base, heap->spec.base + heap->spec.size - 1, size, page_size, state, kept,
                         (allocation_type & kMemTopDown) != 0, address)) {
    return kStatusNoMemory;
  }
  if ((allocation_type & kMemCommit) && !(allocation_type & kMemNoZero)) {
    if (!adjusted_base) {
      std::memset(g.host(address), 0, size);
    } else {
      for (uint32_t p : newly_committed) std::memset(g.host(heap->spec.base + (p << heap->shift)), 0, 1u << heap->shift);
    }
  }
  g.Store32(base_ptr, address);
  g.Store32(size_ptr, size);
  return kStatusSuccess;
}

uint32_t MemoryManager::FreeVirtual(Guest g, uint32_t base_ptr, uint32_t size_ptr, uint32_t free_type, uint32_t) {
  std::lock_guard lock(mutex_);
  if (!base_ptr || !size_ptr) return kStatusInvalidParameter;
  uint32_t address = g.Load32(base_ptr), size = g.Load32(size_ptr);
  if (!address) return kStatusMemoryNotAllocated;
  Heap* heap = Find(address);
  if (!heap || heap->spec.physical) return kStatusInvalidParameter;
  bool ok;
  if (free_type == kMemDecommit) {
    size = RoundUp(size, heap->spec.page_size);
    ok = Decommit(*heap, address, size);
  } else {
    ok = Release(*heap, address, &size);
  }
  if (!ok) return kStatusUnsuccessful;
  g.Store32(base_ptr, address);
  g.Store32(size_ptr, size);
  return kStatusSuccess;
}

uint32_t MemoryManager::QueryVirtual(Guest g, uint32_t address, uint32_t info_ptr, uint32_t region_type) {
  std::lock_guard lock(mutex_);
  if (region_type > 2) return kStatusInvalidParameter;
  RegionInfo info;
  if (!QueryRegion(address, info)) return kStatusInvalidParameter;
  g.Store32(info_ptr + 0, info.base_address);
  g.Store32(info_ptr + 4, info.allocation_base);
  g.Store32(info_ptr + 8, info.allocation_protect);
  g.Store32(info_ptr + 12, info.region_size);
  g.Store32(info_ptr + 16, info.state);
  g.Store32(info_ptr + 20, info.protect);
  g.Store32(info_ptr + 24, kMemPrivate);
  return kStatusSuccess;
}

uint32_t MemoryManager::AllocatePhysical(Guest g, uint32_t, uint32_t size, uint32_t protect, uint32_t min_address,
                                         uint32_t max_address, uint32_t alignment) {
  Activity& activity = SysActivity();
  activity.memory_allocs.fetch_add(1, std::memory_order_relaxed);
  const ActivityTimer timer(activity.memory_ns);
  std::lock_guard lock(mutex_);
  if (!(protect & (kPageReadOnly | kPageReadWrite))) return 0;
  const uint32_t page_size = (protect & kMemLargePages) ? 0x10000 : (protect & kMem16MbPages) ? 0x1000000 : 0x1000;
  Heap* heap = ByPageSize(true, page_size);
  if (!heap) return 0;
  const uint32_t adjusted_size = RoundUp(size, page_size), adjusted_alignment = RoundUp(alignment, page_size);
  // The range is given in physical addresses; the heap's view starts at its own physical offset.
  const uint32_t offset = PhysicalAddress(heap->spec.base);
  const uint32_t low = heap->spec.base + std::min(min_address > offset ? min_address - offset : 0, heap->spec.size - 1);
  const uint32_t high = heap->spec.base + std::min(max_address > offset ? max_address - offset : 0, heap->spec.size - 1);
  uint32_t address = 0;
  if (!AllocRange(*heap, low, high, adjusted_size, adjusted_alignment, kCommitted, Normalize(protect), true, address)) return 0;
  ZeroPages(g.host(address), adjusted_size);
  return address;
}

void MemoryManager::FreePhysical(uint32_t, uint32_t address) {
  std::lock_guard lock(mutex_);
  if (Heap* heap = Find(address)) Release(*heap, address, nullptr);
}

uint32_t MemoryManager::QueryProtect(uint32_t address) const {
  std::lock_guard lock(mutex_);
  const Heap* heap = Find(address);
  if (!heap) return 0;
  const Page& page = heap->pages[(address - heap->spec.base) >> heap->shift];
  return page.state == kFree ? 0 : page.protect;
}

void MemoryManager::SetProtect(uint32_t address, uint32_t size, uint32_t protect) {
  std::lock_guard lock(mutex_);
  const uint32_t required = kPageNoAccess | kPageReadOnly | kPageReadWrite | kPageExecuteRead | kPageExecuteReadWrite;
  if (std::popcount(protect & required) != 1) return;
  Heap* heap = Find(address);
  if (!heap) return;
  const uint32_t start = (address - heap->spec.base) >> heap->shift, pages = RoundUp(size, heap->spec.page_size) >> heap->shift;
  for (uint32_t p = start; p < start + pages && p < heap->pages.size(); ++p) {
    if (heap->pages[p].state != kFree) heap->pages[p].protect = uint16_t(Normalize(protect));
  }
}

uint32_t MemoryManager::ProtectVirtual(Guest g, uint32_t base_ptr, uint32_t size_ptr, uint32_t protect, uint32_t old_protect_ptr) {
  std::lock_guard lock(mutex_);
  constexpr uint32_t kStatusNotCommitted = 0xC000002D, kStatusInvalidPageProtection = 0xC0000045;
  if (!base_ptr || !size_ptr || !g.Load32(size_ptr)) return kStatusInvalidParameter;
  if (protect & (kPageExecuteRead | kPageExecuteReadWrite | 0x10 | 0x80)) return kStatusInvalidPageProtection;
  const uint32_t required = kPageNoAccess | kPageReadOnly | kPageReadWrite;
  if (std::popcount(protect & required) != 1) return kStatusInvalidPageProtection;
  const uint32_t address = g.Load32(base_ptr);
  Heap* heap = Find(address);
  if (!heap || heap->spec.physical) return kStatusInvalidParameter;
  const uint32_t start = (address - heap->spec.base) >> heap->shift;
  const uint64_t end_address = uint64_t(address) + g.Load32(size_ptr);
  const uint32_t end = uint32_t((end_address - heap->spec.base + heap->spec.page_size - 1) >> heap->shift);
  if (end > heap->pages.size()) return kStatusNotCommitted;
  for (uint32_t p = start; p < end; ++p) {
    if (heap->pages[p].state != kCommitted) return kStatusNotCommitted;
  }
  if (old_protect_ptr) g.Store32(old_protect_ptr, heap->pages[start].protect);
  for (uint32_t p = start; p < end; ++p) heap->pages[p].protect = uint16_t(Normalize(protect));
  g.Store32(base_ptr, heap->spec.base + (start << heap->shift));
  g.Store32(size_ptr, (end - start) << heap->shift);
  return kStatusSuccess;
}

uint32_t MemoryManager::QueryAllocationSize(uint32_t address) const {
  std::lock_guard lock(mutex_);
  const Heap* heap = Find(address);
  if (!heap) return 0;
  const Page& page = heap->pages[(address - heap->spec.base) >> heap->shift];
  return page.state == kFree ? 0 : page.region_pages << heap->shift;
}

uint32_t MemoryManager::QueryStatistics(Guest g, uint32_t stats) const {
  std::lock_guard lock(mutex_);
  if (!stats) return kStatusInvalidParameter;
  if (g.Load32(stats) != 104) return kStatusBufferTooSmall;
  uint32_t used_physical_pages = 0, reserved_virtual_bytes = 0;
  for (uint64_t word : physical_pages_) used_physical_pages += uint32_t(std::popcount(word));
  for (const Heap& heap : heaps_) {
    if (heap.spec.physical) continue;
    for (const Page& page : heap.pages) {
      if (page.state != kFree) reserved_virtual_bytes += heap.spec.page_size;
    }
  }
  std::memset(g.host(stats), 0, 104);
  g.Store32(stats + 0, 104);
  g.Store32(stats + 4, 0x20000);   // 512 MB of 4 KB pages
  g.Store32(stats + 8, 0x100);     // kernel pages
  g.Store32(stats + 12, 0x20000 - 0x100 - used_physical_pages);  // title: available pages
  g.Store32(stats + 16, 0x2FFE0000);
  g.Store32(stats + 20, reserved_virtual_bytes);
  g.Store32(stats + 24, 0x1000);
  for (uint32_t field = 28; field <= 56; field += 4) g.Store32(stats + field, field == 28 ? 0x10 : 0x100);
  return kStatusSuccess;
}

uint32_t MemoryManager::XamAlloc(Guest g, uint32_t, uint32_t size, uint32_t out_ptr) {
  std::lock_guard lock(mutex_);
  if (!out_ptr) return kStatusInvalidParameter;
  Heap* heap = ByPageSize(false, 0x1000);
  uint32_t address = 0;
  if (!heap || !AllocRange(*heap, heap->spec.base, heap->spec.base + heap->spec.size - 1, RoundUp(std::max<uint32_t>(size, 1), 0x1000),
                           0x1000, kCommitted, kPageReadWrite, false, address)) {
    return kStatusNoMemory;
  }
  std::memset(g.host(address), 0, RoundUp(std::max<uint32_t>(size, 1), 0x1000));
  g.Store32(out_ptr, address);
  return kStatusSuccess;
}

uint32_t MemoryManager::AllocatePages(Guest g, uint32_t size, bool top_down) {
  std::lock_guard lock(mutex_);
  Heap* heap = ByPageSize(false, 0x1000);
  const uint32_t bytes = RoundUp(std::max<uint32_t>(size, 1), 0x1000);
  uint32_t address = 0;
  if (!heap || !AllocRange(*heap, heap->spec.base, heap->spec.base + heap->spec.size - 1, bytes, 0x1000, kCommitted, kPageReadWrite,
                           top_down, address)) {
    return 0;
  }
  std::memset(g.host(address), 0, bytes);
  return address;
}

void MemoryManager::FreePages(uint32_t address) {
  std::lock_guard lock(mutex_);
  if (Heap* heap = Find(address)) Release(*heap, address, nullptr);
}

uint32_t MemoryManager::XamAllocEx(Guest g, uint32_t physical_flags, uint32_t flags, uint32_t size, uint32_t out_ptr) {
  if (!(flags & 0x40000000)) return XamAlloc(g, flags, size, out_ptr);
  static constexpr uint32_t kProtect[4] = {kPageReadOnly, kPageReadWrite | kPageNoCache, kPageReadWrite,
                                           kPageReadWrite | kPageWriteCombine};
  // No alignment given: 4 KB (1 << 12).
  const uint32_t remapped = (physical_flags & 0x0F000000) ? physical_flags : 0x0C000000 | (physical_flags & 0xF0FFFFFF);
  // Physical pages come zeroed (bit 30 of the physical flags asks for it).
  const uint32_t address = AllocatePhysical(g, 2, size, kProtect[(remapped >> 28) & 3], 0, 0xFFFFFFFF,
                                            1u << ((remapped >> 24) & 0xF));
  g.Store32(out_ptr, address);
  return address ? 0 : 0x8007000E;
}

uint32_t MemoryManager::XamFree(Guest, uint32_t address) {
  std::lock_guard lock(mutex_);
  if (Heap* heap = Find(address)) Release(*heap, address, nullptr);
  return kStatusSuccess;
}

uint32_t MemoryManager::IsAddressValid(uint32_t address) const {
  std::lock_guard lock(mutex_);
  RegionInfo info;
  return QueryRegion(address, info) && info.state == kMemCommit && info.protect && !(info.protect & 0x01 /* PAGE_NOACCESS */) ? 1 : 0;
}

uint32_t MemoryManager::CreateKernelStack(Guest g, uint32_t size) {
  std::lock_guard lock(mutex_);
  const uint32_t aligned = (size + 0xFFF) & ~0xFFFu;
  const uint32_t base = AllocatePages(g, aligned);
  return base ? base + aligned : 0;
}

uint32_t MemoryManager::DeleteKernelStack(uint32_t stack_end) {
  std::lock_guard lock(mutex_);
  if (!QueryAllocationSize(stack_end)) return 0xC0000001;
  FreePages(stack_end);
  return 0;
}

uint32_t MemoryManager::AllocateEncrypted(Guest g, uint32_t size, uint32_t base_out) {
  std::lock_guard lock(mutex_);
  if (!size) return kStatusInvalidParameter;
  const uint32_t bytes = RoundUp(size, 0x10000);
  if (bytes > 0x1000000) return kStatusInvalidParameter;
  for (Heap& heap : heaps_) {
    if (!heap.spec.encrypted) continue;
    uint32_t address = 0;
    if (!AllocRange(heap, heap.spec.base, heap.spec.base + heap.spec.size - 1, bytes, 0x10000, kCommitted, kPageReadWrite, false,
                    address)) {
      return kStatusNoMemory;
    }
    std::memset(g.host(address), 0, bytes);
    if (base_out) g.Store32(base_out, address);
    return 0;
  }
  return kStatusUnsuccessful;
}

uint32_t MemoryManager::FreeEncrypted(Guest g, uint32_t base_ptr) {
  std::lock_guard lock(mutex_);
  if (!base_ptr) return kStatusInvalidParameter;
  const uint32_t address = g.Load32(base_ptr);
  const Heap* heap = Find(address);
  if (!heap || !heap->spec.encrypted || !QueryAllocationSize(address)) return kStatusInvalidParameter;
  FreePages(address);
  return 0;
}

uint32_t MemoryManager::ImagePageTableEntry(uint32_t address) {
  if (address >= 0x80000000 && address < 0x90000000) return ((address - 0x80000000) >> 16) & 0x400FFFFF;
  if (address >= 0x90000000 && address < 0xA0000000) return (((address - 0x90000000) >> 12) | 0x40000000) & 0x400FFFFF;
  return 0;
}

}  // namespace any360::sys
