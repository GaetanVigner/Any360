// The bench's guest address space, laid out as a title's host lays it out: 4 GB reserved, the virtual part
// (0x00000000-0x9FFFFFFF) committed page by page on first touch, the physical memory (512 MB) seen through the
// three physical views (0xA0000000 64 KB pages, 0xC0000000 16 MB pages, 0xE0000000 4 KB pages, its guest address
// 0x1000 bytes further on the host), plus a fourth view for the GPU side that the write watch never protects.
// The write watch: physical pages armed read-only in the CPU's views. Spans (the texture cache's arms: a texture) open
// whole at their first CPU write and go to the hook as one range; exact arms (the renderer's) open and report the page
// written (any360/gfx/watch_spans.h).
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>

namespace any360::gfx {
class WatchSpans;
}

namespace any360::bench {

class GuestSpace {
 public:
  static constexpr uint32_t kPhysicalBytes = 0x20000000, kPhysicalHostOffset = 0x1000;
  static GuestSpace& Get();

  bool Create();
  uint8_t* base() const { return base_; }
  uint8_t* physical() const { return gpu_view_; }

  // Arms the one-shot write watch over physical [begin, end): a span (opened and reported whole at its first write)
  // or exact pages.
  void Watch(uint32_t begin, uint32_t end, bool span);
  // A CPU write opened [begin, end) (every consumer that takes whole ranges is told); `exact`: the written page
  // [page, page + 4 KB) goes to the consumers of exact pages too.
  using WriteHook = std::function<void(uint32_t begin, uint32_t end, uint32_t page, bool exact)>;
  void SetWriteHook(WriteHook hook) { hook_ = std::move(hook); }
  // any360::sys's guest write hook (any360/sys/guest_writes.h): the watched pages of guest [address, address + length)
  // opened for writing before the layer writes them, each opening reported to the write hook as a write fault's is.
  void BeforeLayerWrite(uint32_t address, uint32_t length);
  uint64_t write_faults() const { return faults_.load(std::memory_order_relaxed); }
  uint64_t layer_writes() const { return layer_writes_.load(std::memory_order_relaxed); }  // ranges BeforeLayerWrite reported
  uint64_t committed_pages() const { return committed_.load(std::memory_order_relaxed); }

 private:
  GuestSpace() = default;
  static long __stdcall Handler(void* info);
  bool OnFault(uint8_t* address, bool write);

  uint8_t* base_ = nullptr;
  uint8_t* gpu_view_ = nullptr;
  void* mapping_ = nullptr;
  uint8_t* views_[3] = {};
  gfx::WatchSpans* watched_ = nullptr;  // for the process's life, as the space
  std::mutex watch_mutex_;  // orders the watch's table with the protection changes
  WriteHook hook_;
  std::atomic<uint64_t> faults_{0}, committed_{0}, layer_writes_{0};
};

}  // namespace any360::bench
