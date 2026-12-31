// The kernel side of the graphics: what the Vd* calls set up between a title and its GPU. The command ring buffer and
// its read-pointer write-back are handed to a GpuBackend (the command processor and renderer: any360::gfx, or the
// reference's GPU while stage 0 lasts); the title's interrupt callback is run on a guest context of its own at
// dispatch level, for vertical blanks (source 0) and command-processor interrupts (source 1) the backend raises.
// A host whose guest threads are still the reference runtime's (a title bound to the layer for its graphics only)
// runs the callback on one of those instead, through an interrupt dispatch.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>

#include "guest.h"
#include "scheduler.h"
#include "instance.h"

namespace any360::sys {

class GpuBackend {
 public:
  virtual ~GpuBackend() = default;
  // The primary ring buffer: 2^size_log2 bytes at `base` (a physical-view address).
  virtual void InitializeRingBuffer(Guest g, uint32_t base, uint32_t size_log2) = 0;
  // Where the GPU writes its read pointer back, every 2^block_log2 bytes it consumes.
  virtual void EnableReadPointerWriteBack(Guest g, uint32_t address, uint32_t block_log2) = 0;
  // The GPU registers as the CPU sees them: MMIO at 0x7FC80000 + 4 * index (the title kicks the ring by writing
  // CP_RB_WPTR there).
  virtual void WriteRegister(uint32_t /*index*/, uint32_t /*value*/) {}
  // A command buffer the title kicks without the ring (docs/D3D.md, D6): `position` is the title's ring write index,
  // which must be the one it last kicked (no ring words of its own waiting); the buffer runs once the ring's read
  // reaches it, after everything kicked before, and takes no ring dword: the title's ring and its write index stay
  // its own. False: not taken (no direct submission, unkicked ring words, a capture of the ring): the title writes
  // the ring.
  virtual bool SubmitIndirect(uint32_t /*position*/, uint32_t /*address*/, uint32_t /*dwords*/) { return false; }
  // A bin mask or select (SET_BIN_MASK_LO 0, _HI 1, SET_BIN_SELECT_LO 2, _HI 3 in `which`) the title would write
  // into the ring, handed over as SubmitIndirect hands a buffer: applied in order, taking no ring dword.
  virtual bool SubmitBins(uint32_t /*position*/, uint32_t /*which*/, uint32_t /*value*/) { return false; }
  virtual uint32_t ReadRegister(uint32_t /*index*/) { return 0; }
  // A vertical blank, before the title's interrupt callback runs (the GPU's vblank counter moves).
  virtual void Vblank() {}
  // After the vertical blank's callback has run: what the GPU waits on in memory may have changed.
  virtual void GuestProgress() {}
};

// The GPU register index an MMIO address (0x7FC80000 - 0x7FCFFFFF) names.
constexpr uint32_t GpuRegisterIndex(uint32_t address) { return (address & 0xFFFF) / 4; }
constexpr bool IsGpuMmio(uint32_t address) { return (address & 0xFFF80000) == 0x7FC80000; }

class GraphicsKernel {
 public:
  // A callback dispatched elsewhere (SetInterruptDispatch) has returned: what the GPU waits on may have changed.
  void GuestProgress() {
    if (backend_) backend_->GuestProgress();
  }
  void Reset();
  void SetBackend(GpuBackend* backend) { backend_ = backend; }
  // Runs the title's interrupt callback (`callback(source, user_data)`) on a guest thread of the host's, at dispatch
  // level as the host's kernel does it, current on processor `cpu`; null: on the layer's own context (the default).
  using InterruptDispatch = void (*)(uint32_t callback, uint32_t source, uint32_t user_data, uint32_t cpu, void* user);
  void SetInterruptDispatch(InterruptDispatch dispatch, void* user) {
    dispatch_ = dispatch;
    dispatch_user_ = user;
  }

  // The interrupt callback running now, marked by whoever runs it, for a stall line.
  void InterruptBegins(uint32_t callback, uint32_t source, uint32_t cpu) {
    running_source_ = source;
    running_cpu_ = cpu;
    running_since_ = std::chrono::steady_clock::now().time_since_epoch().count();
    running_callback_ = callback;
  }
  void InterruptEnds() { running_callback_ = 0; }
  std::string DescribeInterrupt() const {
    const uint32_t callback = running_callback_;
    if (!callback) return {};
    const std::chrono::steady_clock::duration ran(std::chrono::steady_clock::now().time_since_epoch().count() - running_since_);
    char text[128];
    std::snprintf(text, sizeof text, "; interrupt %08X source %u on processor %u for %.1f s", callback, unsigned(running_source_),
                  unsigned(running_cpu_), std::chrono::duration<double>(ran).count());
    return text;
  }

  uint32_t InitializeEngines();
  void InitializeRingBuffer(Guest g, uint32_t base, uint32_t size_log2);
  void EnableReadPointerWriteBack(Guest g, uint32_t address, uint32_t block_log2);
  void SetInterruptCallback(Guest g, uint32_t callback, uint32_t user_data);
  // VdPersistDisplay: keeps the image `image` describes (its first word: the physical copy of the front buffer the title
  // allocated; 0 or no block: none), and hands the one kept before back at `previous_out` with 1, for the title to free
  // with MmFreePhysicalMemory; 0 with nothing written when none was kept or there is no `previous_out`.
  uint32_t PersistDisplay(Guest g, uint32_t image, uint32_t previous_out);
  // VdSwap: 64 dwords at `buffer` (in the ring) the GPU runs as a swap: the front buffer's texture fetch constant
  // (from `fetch`, its base made physical) into fetch constant 0, then XE_SWAP with the front buffer and its size,
  // then type-2 padding. False when the front buffer has no physical address.
  bool Swap(Guest g, uint32_t buffer, uint32_t fetch, uint32_t frontbuffer_ptr, uint32_t width_ptr, uint32_t height_ptr);

  // MMIO, handed to the backend (0 without one).
  void WriteRegister(uint32_t index, uint32_t value) {
    if (backend_) backend_->WriteRegister(index, value);
  }
  uint32_t ReadRegister(uint32_t index) { return backend_ ? backend_->ReadRegister(index) : 0; }
  bool SubmitIndirect(uint32_t position, uint32_t address, uint32_t dwords) {
    return backend_ && backend_->SubmitIndirect(position, address, dwords);
  }
  bool SubmitBins(uint32_t position, uint32_t which, uint32_t value) {
    return backend_ && backend_->SubmitBins(position, which, value);
  }

  // Runs the title's interrupt callback for `source` (0 vertical blank, 1 command processor) on hardware thread `cpu`
  // (the one an INTERRUPT packet names; the vertical blank's is 2): the callback reads it from its PCR. Returns false
  // when no callback is set.
  static constexpr uint32_t kVblankCpu = 2;
  bool RaiseInterrupt(Guest g, uint32_t source, uint32_t cpu = kVblankCpu);
  // A host thread raising vertical-blank interrupts at `hz` until StopVblank.
  void StartVblank(double hz);
  void StopVblank();
  // The running vertical blanks' rate from now on (a title whose videos advance a frame a vertical blank: their
  // rate while one plays, the unlocked one after).
  void SetVblankHz(double hz) {
    if (hz > 0.0) vblank_hz_.store(hz, std::memory_order_relaxed);
  }

  uint32_t ring_base() const { return ring_base_; }
  uint32_t ring_size_log2() const { return ring_size_log2_; }
  uint32_t write_back() const { return write_back_; }
  uint32_t interrupt_callback() const { return callback_; }

 private:
  GpuBackend* backend_ = nullptr;
  InterruptDispatch dispatch_ = nullptr;
  void* dispatch_user_ = nullptr;
  uint32_t ring_base_ = 0, ring_size_log2_ = 0, write_back_ = 0, write_back_block_log2_ = 0;
  uint32_t callback_ = 0, user_data_ = 0;
  uint32_t persisted_ = 0;
  std::atomic<uint32_t> running_callback_{0}, running_source_{0}, running_cpu_{0};
  std::atomic<std::chrono::steady_clock::rep> running_since_{0};
  std::atomic<bool> no_image_logged_{false};
  GuestContext context_{};
  std::atomic<bool> vblank_running_{false};
  std::atomic<double> vblank_hz_{60.0};
  std::thread vblank_;
};

inline GraphicsKernel& Graphics() { return Instance<GraphicsKernel>::Get(); }

}  // namespace any360::sys
