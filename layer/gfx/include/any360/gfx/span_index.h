// An index of items by the guest memory span [begin, end) each covers, answering "which items have begin < query end
// and query begin < end" (the overlap test the texture cache's walks make, for any values: empty or reversed spans and
// queries are tested as they are) without walking every item.
//
// Items sorted by begin, with a max-of-end tree over them: the items with begin < query end are a prefix, and only the
// subtrees whose largest end is past the query begin are descended. Items added or moved since the last merge wait in a
// short unsorted list (checked one by one); an item removed from the sorted part leaves a hole (end 0: matches nothing)
// until the next merge. The item keeps its place in the index in its own `Slot` member (kNone: not indexed).
//
// No allocation per query; none per change once the arrays have grown to the item count.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace any360::gfx {

template <typename T, uint32_t T::*Slot>
class SpanIndex {
 public:
  static constexpr uint32_t kNone = UINT32_MAX;
  static constexpr size_t kPendingMax = 64;

  SpanIndex() { pending_.reserve(kPendingMax + 1); }

  // Indexes `item` over [begin, end), or moves it there (nothing done when its span is unchanged).
  void Set(T* item, uint32_t begin, uint32_t end) {
    const uint32_t slot = item->*Slot;
    if (slot != kNone) {
      const Entry& entry = (slot & kPendingBit) ? pending_[slot & ~kPendingBit] : sorted_[slot];
      if (entry.begin == begin && entry.end == end) return;
      Remove(item);
    }
    item->*Slot = kPendingBit | uint32_t(pending_.size());
    pending_.push_back({begin, end, item});
    if (pending_.size() > kPendingMax) Merge();
  }

  void Remove(T* item) {
    const uint32_t slot = item->*Slot;
    if (slot == kNone) return;
    item->*Slot = kNone;
    if (slot & kPendingBit) {
      const size_t i = slot & ~kPendingBit;
      pending_[i] = pending_.back();
      pending_.pop_back();
      if (i < pending_.size()) pending_[i].item->*Slot = kPendingBit | uint32_t(i);
      return;
    }
    sorted_[slot].item = nullptr;
    sorted_[slot].end = 0;
    size_t node = leaves_ + slot;
    tree_[node] = 0;
    for (node >>= 1; node; node >>= 1) tree_[node] = std::max(tree_[2 * node], tree_[2 * node + 1]);
    if (2 * ++holes_ > sorted_.size()) Merge();
  }

  void Clear() {
    for (const Entry& e : pending_) e.item->*Slot = kNone;
    for (const Entry& e : sorted_) {
      if (e.item) e.item->*Slot = kNone;
    }
    pending_.clear(), sorted_.clear(), tree_.clear();
    leaves_ = 0, holes_ = 0;
  }

  size_t size() const { return pending_.size() + sorted_.size() - holes_; }

  // Calls `visit(item)` once for each item with begin < `end` and `begin` < its end; `visit` returns true to stop.
  // Returns whether it was stopped.
  template <typename F>
  bool Visit(uint64_t begin, uint64_t end, F&& visit) const {
    for (const Entry& e : pending_) {
      if (e.begin < end && begin < e.end && visit(e.item)) return true;
    }
    if (sorted_.empty()) return false;
    const size_t limit = size_t(std::partition_point(sorted_.begin(), sorted_.end(), [&](const Entry& e) { return e.begin < end; }) -
                                sorted_.begin());
    if (!limit || tree_[1] <= begin) return false;
    return Descend(1, 0, leaves_, limit, begin, visit);
  }

  // Whether any item overlaps [begin, end).
  bool Any(uint64_t begin, uint64_t end) const {
    return Visit(begin, end, [](T*) { return true; });
  }

 private:
  static constexpr uint32_t kPendingBit = 0x80000000u;
  struct Entry {
    uint32_t begin, end;
    T* item;
  };

  template <typename F>
  bool Descend(size_t node, size_t lo, size_t width, size_t limit, uint64_t begin, F& visit) const {
    if (lo >= limit || tree_[node] <= begin) return false;
    if (width == 1) return visit(sorted_[lo].item);
    const size_t half = width >> 1;
    return Descend(2 * node, lo, half, limit, begin, visit) || Descend(2 * node + 1, lo + half, half, limit, begin, visit);
  }

  void Merge() {
    std::sort(pending_.begin(), pending_.end(), [](const Entry& a, const Entry& b) { return a.begin < b.begin; });
    merged_.clear();
    merged_.reserve(sorted_.size() - holes_ + pending_.size());
    size_t p = 0;
    for (const Entry& e : sorted_) {
      if (!e.item) continue;
      while (p < pending_.size() && pending_[p].begin < e.begin) merged_.push_back(pending_[p++]);
      merged_.push_back(e);
    }
    merged_.insert(merged_.end(), pending_.begin() + ptrdiff_t(p), pending_.end());
    pending_.clear();
    sorted_.swap(merged_);
    holes_ = 0;
    leaves_ = 1;
    while (leaves_ < sorted_.size()) leaves_ <<= 1;
    tree_.assign(2 * leaves_, 0);
    for (size_t i = 0; i < sorted_.size(); ++i) {
      sorted_[i].item->*Slot = uint32_t(i);
      tree_[leaves_ + i] = sorted_[i].end;
    }
    for (size_t node = leaves_ - 1; node; --node) tree_[node] = std::max(tree_[2 * node], tree_[2 * node + 1]);
  }

  std::vector<Entry> pending_, sorted_, merged_;
  std::vector<uint32_t> tree_;  // max end: node 1 the root, leaves from leaves_
  size_t leaves_ = 0, holes_ = 0;
};

}  // namespace any360::gfx
