// any360::gfx's command processor: the GPU's front end, behind any360::sys's GpuBackend. It executes what the title's
// D3D runtime writes, the primary ring (kicked through CP_RB_WPTR) and the indirect buffers it calls: register and
// constant writes into the register file, the synchronisation the CPU waits on (WAIT_REG_MEM, MEM_WRITE, the fence
// events, scratch registers, coherency, interrupts), shader microcode loads and bin predication. Draws, EDRAM
// resolves and swaps go to a Renderer. Nothing here depends on a graphics API: the Vulkan renderer is one Renderer.
//
// Memory is the guest's physical memory as the GPU sees it: packets and constants are big-endian; what the GPU
// writes and polls is little-endian, swapped by the endianness in the address's low two bits (as on the console).
// The host is little-endian.
#pragma once

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "any360/gfx/diagnostics.h"
#include "any360/gfx/interrupt_queue.h"
#include "any360/sys/graphics.h"
#include "registers.h"

namespace any360::gfx {

namespace capture {
class Writer;
}

enum class Endian : uint32_t { kNone = 0, k8in16 = 1, k8in32 = 2, k16in32 = 3 };
uint32_t GpuSwap(uint32_t value, Endian endian);

struct Shader {
  uint32_t type = 0;     // 0 vertex, 1 pixel
  uint32_t address = 0;  // guest physical address of the microcode (inside the packet for an immediate load)
  std::vector<uint32_t> microcode;  // host-order dwords
  uint64_t hash = 0;     // FNV-1a over the microcode: the key of the translated shader cache
};

enum class DrawSource : uint32_t { kDma = 0, kImmediate = 1, kAuto = 2 };

// 32-bit words another object holds, valid during the call they are passed to.
struct WordSpan {
  const uint32_t* words = nullptr;
  uint32_t count = 0;
  const uint32_t* data() const { return words; }
  size_t size() const { return count; }
  bool empty() const { return count == 0; }
  const uint32_t* begin() const { return words; }
  const uint32_t* end() const { return words + count; }
};

struct DrawCall {
  uint32_t primitive_type = 0;  // VGT_DRAW_INITIATOR bits 0-5
  uint32_t index_count = 0;
  DrawSource source = DrawSource::kAuto;
  bool index_32 = false;
  bool major_mode_explicit = false;
  uint32_t edram_mode = 4;   // RB_MODECONTROL: 4 colour and depth, 5 depth only, 0 ignore
  uint32_t index_base = 0;   // kDma: guest physical address of the indices
  uint32_t index_bytes = 0;  // kDma: their length
  Endian index_endian = Endian::kNone;
  WordSpan immediate;  // kImmediate: the packet's index dwords, host order
  const Shader* vertex_shader = nullptr;
  const Shader* pixel_shader = nullptr;
  const uint32_t* registers = nullptr;  // the register file at the draw (reg::kRegisterCount dwords)
};

class Renderer {
 public:
  virtual ~Renderer() = default;
  virtual void ShaderLoaded(const Shader&) {}
  virtual void Draw(const DrawCall&) {}
  // A draw in EDRAM copy mode: resolve the render target as the RB_COPY_* registers say.
  virtual void Copy(const uint32_t* /*registers*/) {}
  // A swap (XE_SWAP): the front buffer is the texture fetch constant 0 of `registers` describes (VdSwap writes it).
  virtual void Swap(uint32_t /*frontbuffer*/, uint32_t /*width*/, uint32_t /*height*/, const uint32_t* /*registers*/) {}
  // Sends what is recorded so far to the GPU (without waiting for it).
  virtual void Flush() {}
  // GPU progress the CPU sees (a fence, a memory write, an interrupt): `action` once every draw so far has run (the
  // CPU may then reuse what they read). A renderer with work in flight runs it later, on a thread of its own.
  virtual void WhenDone(std::function<void()> action) {
    Flush();
    action();
  }
  // Counting (CommandProcessor::SetCountWaits), in stream order: a write of WAIT_UNTIL; a signal of the GPU's progress about
  // to go to the CPU, through WhenDone (`after_draws`) or at once.
  enum class Signal : uint32_t { kInterrupt, kMemoryWrite, kFence };
  virtual void WaitUntilSeen(uint32_t /*value*/) {}
  virtual void SignalSeen(Signal /*signal*/, bool /*after_draws*/) {}
  // `action` once the small resolves recorded so far that go to guest memory are there; when none is on its way, as
  // WhenDone (`after_draws`) or at once. In stream order with WhenDone's.
  virtual void WhenCopied(std::function<void()> action, bool after_draws) {
    if (after_draws) return WhenDone(std::move(action));
    action();
  }
  // The CPU is given a signal of the stream's progress, for a report of the small resolves it may read too early. `held`:
  // given by WhenCopied.
  virtual void SignalGiven(Signal /*signal*/, bool /*held*/) {}
  // A line for the log (any thread).
  virtual void Note(const std::string& /*line*/) {}
  // The CPU wrote [base, base + size) (COHER_*_HOST): cached copies of that memory are stale.
  virtual void Invalidate(uint32_t /*base*/, uint32_t /*size*/) {}
  // CPU writes the host's watch reported: CpuWriteMark (any thread) counts those reported so far, and
  // CpuWritesVisible(mark), in stream order, makes the ones before `mark` visible to the draws that follow. The
  // command processor marks each kick as it starts running it, and each wait on memory as it passes.
  virtual uint64_t CpuWriteMark() const { return 0; }
  virtual void CpuWritesVisible(uint64_t /*mark*/) {}
  // The display gamma ramp at a swap, before Swap: the 256-entry table (DC_LUT_30_COLOR values: 10-bit blue, green,
  // red from bit 0) and the piecewise linear one (128 entries of red, green, blue DC_LUT_PWL_DATA values).
  virtual void GammaRamp(const uint32_t* /*table*/, const uint32_t* /*pwl*/) {}
  // Occlusion queries (EVENT_WRITE_ZPD). A renderer that counts samples itself is told where a query begins and where
  // it ends, with the guest address of its counts (RB_SAMPLE_COUNT_ADDR, D3D's end block): it writes the counts there
  // once the draws in between have run (until then D3D's markers there say the query is not done). Otherwise the
  // command processor reports a fixed count at once.
  virtual bool CountsSamples() const { return false; }
  virtual void OcclusionQuery(bool /*end*/, uint32_t /*address*/) {}
  // Called (any thread) once guest memory the renderer writes on its own, apart from the stream's fences and writes,
  // has landed: occlusion counts. The command processor sets it to wake the threads waiting on its progress.
  virtual void SetProgressListener(std::function<void()> /*listener*/) {}
  // What the renderer keeps of earlier frames that guest memory lacks (resolves kept on the GPU, the textures read
  // from them), for a capture to start from: saved once every draw so far has run (opaque to the capture; empty:
  // nothing to save) with a summary of it, and put back by a replay into a fresh renderer before its first kick
  // (false with the reason in `summary` when it cannot be, else the summary of what it now holds).
  virtual std::vector<uint8_t> SaveState(std::string& /*summary*/) { return {}; }
  virtual bool RestoreState(const std::vector<uint8_t>& /*state*/, std::string& summary) {
    summary = "the renderer keeps no state";
    return false;
  }
};

// A 64-bit key's bits mixed, for hash maps looked up per shader load or draw (std::hash hashes it a byte at a time).
struct WordHash {
  size_t operator()(uint64_t v) const { return size_t((v ^ (v >> 29)) * 0xBF58476D1CE4E5B9ull >> 16); }
};

class CommandProcessor : public sys::GpuBackend {
 public:
  // `physical`: the guest's 512 MB of physical memory; an address is masked with 0x1FFFFFFF.
  explicit CommandProcessor(uint8_t* physical);
  ~CommandProcessor() override;

  void SetRenderer(Renderer* renderer) {
    renderer_ = renderer;
    if (renderer) renderer->SetProgressListener([this] { NotifyProgress(); });
  }
  Renderer* renderer() const { return renderer_; }
  // Interrupts the command stream raises (source 1, once per CPU in INTERRUPT's mask) and vertical blanks (source 0,
  // CPU 2). The default runs the title's callback through sys::Graphics().
  using InterruptHandler = std::function<void(uint32_t source, uint32_t cpu)>;
  void SetInterruptHandler(InterruptHandler handler) { interrupt_ = std::move(handler); }
  // Told of the guest memory [begin, end) the command processor writes itself (fences, MEM_WRITE, query counts, the
  // read pointer): what a renderer keeps of that memory (textures, vertices in video memory) is stale then, and a
  // title's write watch does not see these writes. Any thread (fences land from the renderer's).
  void SetMemoryWrittenHook(std::function<void(uint32_t, uint32_t)> hook) { memory_written_ = std::move(hook); }
  void SetDisplaySize(uint32_t width, uint32_t height) { display_ = width << 16 | height; }

  // GpuBackend.
  void InitializeRingBuffer(sys::Guest g, uint32_t base, uint32_t size_log2) override;
  void EnableReadPointerWriteBack(sys::Guest g, uint32_t address, uint32_t block_log2) override;
  void WriteRegister(uint32_t index, uint32_t value) override;
  bool SubmitIndirect(uint32_t position, uint32_t address, uint32_t dwords) override;
  bool SubmitBins(uint32_t position, uint32_t which, uint32_t value) override;
  uint32_t ReadRegister(uint32_t index) override;
  void Vblank() override;
  void GuestProgress() override { NotifyProgress(); }

  // WAIT_REG_MEM polls, then sleeps until the guest makes progress (a vertical blank's callback, a CPU register
  // write, a fence written after draws), at most 1 ms. Spinning: it only yields, never sleeps (as ReXGlue without
  // vsync: the lowest latency for the most CPU).
  void SetSpinWaits(bool spin) { spin_waits_ = spin; }
  // What the CPU sees of the GPU's progress (fences, memory writes, interrupts): once the draws before them have run
  // (true, the default), or as the stream reaches them (false, as the reference: no GPU round trip per fence).
  void SetWritesAfterDraws(bool after) { writes_after_draws_ = after; }
  // The renderer told of WAIT_UNTIL's writes and of the signals after them, to count them (off by default).
  void SetCountWaits(bool on) {
    count_waits_ = on;
    WatchWaitUntil();
  }
  // EVENT_WRITE_SHD fences apart (true by default): as on the console, they land once the shaders before them are
  // done, while the other writes and interrupts happen when the stream reaches them. A title reuses its vertex and
  // constant memory after such a fence; the GPU reads that memory in place, so the fence must wait for the draws.
  void SetFencesAfterDraws(bool after) { fences_after_draws_ = after; }
  // WAIT_UNTIL with the 3D engine's idle and clean bit, after a small resolve: the fences, memory writes and interrupts
  // that follow come once that resolve is in guest memory (false, the default: WAIT_UNTIL does nothing).
  void SetWaitUntilIdle(bool on) {
    wait_until_idle_ = on;
    WatchWaitUntil();
  }
  void NotifyProgress();
  // For the CPU side: a count that moves after every write the guest can see of the GPU's progress (the read
  // pointer written back, a fence, a memory write, a query's counts, an interrupt's callback), and a wait for it to
  // move, at most `timeout`. A title's own wait loops (the D3D runtime polling the read pointer or a fence) sleep
  // on it instead of spinning: a thread that read the count before it looked at its word misses no write.
  uint64_t Progress() const { return progress_.load(std::memory_order_acquire); }
  void WaitProgress(uint64_t seen, std::chrono::microseconds timeout);

  // Executes the ring from the read pointer to the write pointer; false when stopped in a wait.
  bool Execute();
  void ExecuteIndirect(uint32_t address, uint32_t dwords);
  // A worker thread executing the ring whenever the write pointer moves.
  void Start();
  void Stop();
  // The worker thread's native handle (for a sampling profiler).
  std::thread::native_handle_type worker_handle() { return worker_.native_handle(); }
  bool Idle() const { return !busy_ && read_index_ == write_index_; }

  uint32_t reg(uint32_t index) const;
  const uint32_t* registers() const { return registers_.data(); }
  // Registers written since the last TakeDirtyBlocks, by block of 8 (bit b of word w: registers 8 * (64w + b) on):
  // what a renderer on another thread needs copied (blocks of 8: draws write constants sparsely, and larger blocks
  // copied three times what was written). Written on the command processor's thread (and MMIO writes from others,
  // kept apart, looked at only when there are some); taken on the command processor's thread.
  static constexpr uint32_t kBlockRegisters = 8;
  static constexpr uint32_t kDirtyWords = (reg::kRegisterCount + 64 * kBlockRegisters - 1) / (64 * kBlockRegisters);
  // Returns the words of `blocks` with a bit set (bit w: word w); only those words of `blocks` are written.
  uint64_t TakeDirtyBlocks(uint64_t (&blocks)[kDirtyWords]) {
    static_assert(kDirtyWords <= 64);
    uint64_t words = dirty_words_;
    dirty_words_ = 0;
    for (uint64_t bits = words; bits; bits &= bits - 1) {
      const uint32_t w = uint32_t(std::countr_zero(bits));
      blocks[w] = dirty_[w];
      dirty_[w] = 0;
    }
    if (mmio_any_.load(std::memory_order_acquire) && mmio_any_.exchange(false, std::memory_order_acq_rel)) {
      for (uint32_t w = 0; w < kDirtyWords; ++w) {
        const uint64_t mmio = mmio_dirty_[w].exchange(0, std::memory_order_acq_rel);
        if (!mmio) continue;
        blocks[w] = (words >> w & 1 ? blocks[w] : 0) | mmio;
        words |= 1ull << w;
      }
    }
    return words;
  }
  uint32_t counter() const { return counter_; }
  uint32_t read_pointer() const { return read_index_; }
  uint32_t ring_dwords() const { return ring_dwords_; }
  const Shader& shader(uint32_t type) const { return shaders_[type & 1]; }
  // The guest physical memory's size (512 MB on the console): a shader load whose microcode would run past it is
  // declined (the slot keeps its shader) and counted. A test with a smaller memory sets its size.
  static constexpr uint32_t kPhysicalBytes = 0x20000000;
  void SetPhysicalBytes(uint32_t bytes) { physical_bytes_ = bytes; }
  uint64_t declined_shader_loads() const { return declined_shader_loads_; }

  // Frame captures (capture.h): each kick of the ring is recorded into `writer` before it runs (null: none). With
  // `kicks`, the command processor lets go of the writer itself once that many kicks have run (CaptureDone()), so the
  // producer can close it without waiting for the command processor to be idle at a kick, which a title that always
  // has a wait queued never is (Call of Duty: Black Ops, Test Drive Unlimited).
  void SetCapture(capture::Writer* writer, uint32_t kicks = 0) {
    capture_done_ = false;
    capture_kicks_left_ = kicks;
    capture_ = writer;
  }
  bool CaptureDone() const { return capture_done_; }
  // A capture started on the command processor's own thread, before the next kick it runs: `start` (which calls
  // SetCapture) runs there with every kick before it done and the registers as the next one finds them. For a title
  // whose command processor is never idle at a kick (always a wait queued, or the bottleneck): Call of Duty: Black
  // Ops in a level.
  void RequestCapture(std::function<void()> start) {
    std::lock_guard<std::mutex> lock(capture_request_mutex_);
    capture_request_ = std::move(start);
    capture_requested_ = true;
  }
  // Replay of a capture: the register file and the shaders as it starts, then each kick it recorded. A wait that is
  // not met when reached (on the CPU, absent from a replay) passes, counted in replay_skipped_waits().
  void Restore(const uint32_t* registers, uint32_t count);
  void RestoreShader(uint32_t type, std::vector<uint32_t> microcode);
  bool Replay(uint32_t ring_base, uint32_t ring_dwords, uint32_t read, uint32_t write);
  uint32_t replay_skipped_waits() const { return replay_skipped_waits_; }
  // Where its time goes (nanoseconds, summed; the rest it had nothing to run): executing the ring (draws included),
  // and within that, held in WAIT_REG_MEM by the CPU; and the kicks.
  uint64_t ns_busy() const { return ns_busy_; }
  uint64_t ns_waiting() const { return ns_waiting_; }
  uint64_t kicks() const { return kicks_; }
  uint64_t direct_kicks() const { return direct_kicks_; }  // direct submissions run (SubmitIndirect)
  uint64_t direct_bins() const { return direct_bins_; }    // bin writes handed over (SubmitBins), applied
  uint64_t ring_writes() const { return ring_writes_; }    // the title's CP_RB_WPTR writes (its ring kicks)
  // For diagnostics: the WAIT_REG_MEM packets by what they poll (bit 4 of wait_info: memory), how often, how long
  // they held the ring, and how many a write queued after earlier draws satisfied ahead of the GPU. Taken and reset.
  struct WaitSite {
    uint32_t wait_info, poll, reference, count;
    uint64_t ns;
    uint32_t ahead;
  };
  std::vector<WaitSite> TakeWaitSites();
  // For diagnostics: the first slow memory waits (over 0.5 ms), each with the packets before it and when the write
  // queued at its address landed. Taken.
  std::vector<std::string> TakeWaitTraces();
  // The display gamma ramp the title wrote through DC_LUT_* (the reference's defaults until it does).
  const uint32_t* gamma_table() const { return gamma_table_.data(); }
  const uint32_t* gamma_pwl() const { return gamma_pwl_.data(); }
  void RestoreGammaRamp(const uint32_t* table, const uint32_t* pwl);
  // Type-3 packets executed, by opcode: what a title's frames use.
  const std::array<uint64_t, 128>& opcode_counts() const { return opcode_counts_; }
  // For diagnostics: time-stamp counter ticks spent in each type-3 opcode (indirect buffers excluded: their packets
  // count by their own opcodes) and, at 128, in type-0/1 register writes.
  uint64_t opcode_ticks(uint32_t opcode) const { return opcode_ticks_[opcode].load(std::memory_order_relaxed); }

 private:
  struct Reader {
    uint32_t base, capacity, offset, remaining;  // dwords, wrapping at capacity
  };
  uint32_t Next(Reader& r) const;
  // The next dword as it is in memory (an Any360 record's words are in the host's byte order: d3d_records.h).
  uint32_t NextRaw(Reader& r) const;
  bool ExecutePacket(Reader& r, int depth);
  bool ExecuteType0(Reader& r, uint32_t packet);
  bool ExecuteType3(Reader& r, uint32_t packet, int depth);
  // A SET_CONSTANT packet that is not predicated (ExecuteType3's case, without its frame).
  bool SetConstant(Reader& r, uint32_t packet);
  // An indirect buffer run as INDIRECT_BUFFER runs it (`depth` the caller's).
  void RunIndirect(uint32_t address, uint32_t dwords, int depth);
  void SetRegister(uint32_t index, uint32_t value);
  void GammaRampWrite(uint32_t index);  // after a DC_LUT_* register write
  bool Wait(uint32_t wait_info, uint32_t poll, uint32_t reference, uint32_t mask, uint32_t interval);
  bool Test(uint32_t wait_info, uint32_t poll, uint32_t reference, uint32_t mask, bool coherent);
  void MakeCoherent();
  void Draw(Reader& r, uint32_t opcode, uint32_t end);
  // EVENT_WRITE, EVENT_WRITE_SHD, EVENT_WRITE_EXT, EVENT_WRITE_ZPD (or the event record of one): its `n` words.
  void Event(uint32_t opcode, const uint32_t* w, uint32_t n);
  // An Any360 record (any360/xdk/d3d_records.h): registers or a draw.
  bool ExecuteRecord(Reader& r, uint32_t end, int depth);  // false: stopped (a wait)
  // A draw's initiator taken (VGT_DRAW_INITIATOR) and its call started; then, its indices set, it goes to the
  // renderer unless the visibility query kills it (or as a copy in EDRAM copy mode).
  struct DrawCall StartDraw(uint32_t initiator);
  void SetDrawIndices(struct DrawCall& draw, uint32_t base, uint32_t size);
  void SubmitDraw(struct DrawCall& draw);
  // `words`: the guest (big-endian) microcode when it is not contiguous at `address` (an immediate load wrapping
  // around the ring's end, gathered).
  void LoadShader(uint32_t type, uint32_t address, uint32_t dwords, const uint32_t* words = nullptr);
  // SET_CONSTANT's and LOAD_ALU_CONSTANT's write: `n` values (value_at(i)) to the constants of `type` (0 ALU,
  // 1 fetch, 2 bool, 3 loop, 4 registers) from `index` on.
  template <class ValueAt>
  void WriteConstants(uint32_t type, uint32_t index, uint32_t n, ValueAt value_at);
  // As WriteConstants, the `n` values big-endian at `source`.
  void WriteConstantWords(uint32_t type, uint32_t index, const uint32_t* source, uint32_t n);
  // LOAD_ALU_CONSTANT and its kin: `dwords` big-endian values from guest memory at `address`.
  void LoadConstants(uint32_t type, uint32_t index, uint32_t address, uint32_t dwords);
  // Registers [first, first + count) inside the file and none the command processor acts on: written as plain values.
  // With SetCountWaits or SetWaitUntilIdle, SCRATCH_REG0 to WAIT_UNTIL is one range: a run over the plain registers between
  // them is written one at a time.
  bool PlainRun(uint32_t first, uint32_t count) const {
    const uint64_t last = uint64_t(first) + count;
    auto touches = [&](uint32_t lo, uint32_t hi) { return first < hi && lo < last; };
    return last <= reg::kRegisterCount && !touches(reg::DC_LUT_RW_INDEX, reg::DC_LUT_30_COLOR + 1) &&
           !touches(reg::SCRATCH_REG0, reg::SCRATCH_REG0 + 8) && !touches(reg::COHER_STATUS_HOST, reg::COHER_STATUS_HOST + 1) &&
           !(touches(reg::SCRATCH_REG0 + 8, reg::WAIT_UNTIL + 1) && watches_wait_until_);
  }
  // Ticks of a timed opcode, added by the command processor's thread alone.
  void AddTicks(uint32_t opcode, uint64_t ticks) {
    opcode_ticks_[opcode].store(opcode_ticks_[opcode].load(std::memory_order_relaxed) + ticks, std::memory_order_relaxed);
  }
  std::vector<uint32_t> wrapped_shader_;  // an immediate load gathered across the ring's end
  std::vector<uint32_t> immediate_;       // the immediate indices of the draw being submitted (DrawCall::immediate)
  void Interrupt(uint32_t source, uint32_t cpu);

  uint8_t* Host(uint32_t address) const { return physical_ + (address & 0x1FFFFFFF); }
  // What the CPU sees of the GPU's progress, once the draws so far have run (the renderer decides when).
  void AfterDraws(std::function<void()> action) {
    const bool held = SignalsHeld();
    if (renderer_ && count_waits_ && !held) renderer_->SignalSeen(Renderer::Signal::kInterrupt, writes_after_draws_);
    NoteSignal(Renderer::Signal::kInterrupt, held);
    if (held) {
      Hold(std::move(action), writes_after_draws_);
    } else if (renderer_ && writes_after_draws_) {
      renderer_->WhenDone([this, action = std::move(action)] {
        const RendererSignalScope scope;
        action();
        NotifyProgress();
      });
    } else {
      action();
      NotifyProgress();
    }
  }
  // WAIT_UNTIL written: its value.
  void WaitUntil(uint32_t value);
  // A resolve just given to the renderer: whether into a small texture.
  void NoteCopy();
  // The largest texture a small resolve goes to (the renderer writes no larger resolve back for the CPU).
  static constexpr uint64_t kSmallCopyBytes = 256 * 1024;
  void WatchWaitUntil() {
    watches_wait_until_ = count_waits_ || wait_until_idle_;
  }
  // Whether a signal of the stream's progress waits for the small resolves before the last WAIT_UNTIL: from that write
  // until a signal given after it has run, and while one held is still to run (they keep their order).
  bool SignalsHeld() const {
    return idle_requests_ && renderer_ && (idle_landed_.load(std::memory_order_acquire) != idle_requests_ ||
                                           held_signals_.load(std::memory_order_acquire) != 0);
  }
  void Hold(std::function<void()> action, bool after_draws);
  // Tells the renderer of the first signal of each kind after a small resolve.
  void NoteSignal(Renderer::Signal signal, bool held) {
    const uint32_t bit = 1u << uint32_t(signal);
    if (!(signals_to_note_ & bit)) return;
    signals_to_note_ &= ~bit;
    if (renderer_) renderer_->SignalGiven(signal, held);
  }
  uint32_t LoadRaw(uint32_t address) const;
  void StoreRaw(uint32_t address, uint32_t value);
  uint32_t LoadBig(uint32_t address) const;
  void StoreBig(uint32_t address, uint32_t value);
  // Guest memory the stream writes after earlier draws (fences, MEM_WRITE, REG_TO_MEM...): queued here as it is
  // recorded, until written. A wait in the same stream on one of them compares against the queued value: the GPU
  // runs its commands in order, so what follows the wait still runs after those draws.
  void StoreAfterDraws(uint32_t address, std::vector<uint32_t> raw_values, bool fence = false);
  // Packets' work kept out of ExecuteType3 (which then holds no object to destroy): INTERRUPT's interrupts, one
  // word stored after the draws (REG_TO_MEM, COND_WRITE), MEM_WRITE's words.
  [[gnu::noinline]] void QueueInterrupts(uint32_t cpus);
  [[gnu::noinline]] void StoreWordAfterDraws(uint32_t address, uint32_t raw_value);
  [[gnu::noinline]] void MemWrite(Reader& r, uint32_t end);
  bool Queued(uint32_t address, uint32_t& raw_value);
  struct QueuedWrite {
    uint32_t raw;
    uint64_t sequence;
  };
  std::mutex queued_mutex_;
  std::unordered_map<uint32_t, QueuedWrite> queued_;
  uint64_t queued_sequence_ = 0;
  std::mutex wait_sites_mutex_;
  std::map<uint64_t, WaitSite> wait_sites_;
  struct Recent {
    uint32_t opcode, first, second;
  };
  std::array<Recent, 12> recent_{};
  uint32_t recent_next_ = 0;
  std::unordered_map<uint32_t, std::chrono::steady_clock::time_point> landed_;  // under queued_mutex_
  std::vector<std::string> wait_traces_;  // under wait_sites_mutex_
  uint32_t wait_traces_taken_ = 0;

  uint8_t* physical_;
  uint32_t physical_bytes_ = kPhysicalBytes;
  uint64_t declined_shader_loads_ = 0;
  Renderer* renderer_ = nullptr;
  std::function<void(uint32_t, uint32_t)> memory_written_;
  InterruptHandler interrupt_;
  std::vector<uint32_t> registers_;
  uint32_t display_ = 1280u << 16 | 720u;
  uint32_t ring_base_ = 0, ring_dwords_ = 0, write_back_ = 0, write_back_block_log2_ = 0;
  std::atomic<uint32_t> read_index_{0}, write_index_{0}, counter_{0};
  std::atomic<uint64_t> ns_busy_{0}, ns_waiting_{0}, kicks_{0};
  std::atomic<bool> busy_{false}, stopping_{false};
  uint64_t bin_mask_ = ~0ull, bin_select_ = ~0ull;
  Shader shaders_[2];
  capture::Writer* capture_ = nullptr;
  uint32_t capture_kicks_left_ = 0;
  std::atomic<bool> capture_done_{false};
  std::mutex capture_request_mutex_;
  std::function<void()> capture_request_;
  std::atomic<bool> capture_requested_{false};
  bool replaying_ = false;
  uint32_t replay_skipped_waits_ = 0;
  std::array<uint64_t, 128> opcode_counts_{};
  std::array<uint32_t, 256> gamma_table_{};
  std::array<uint32_t, 128 * 3> gamma_pwl_{};
  uint32_t gamma_component_ = 0;  // the next red, green or blue of DC_LUT_SEQ_COLOR / DC_LUT_PWL_DATA
  std::mutex mutex_;
  std::condition_variable kicked_;
  // Direct submissions (SubmitIndirect, SubmitBins) in ring order, under mutex_; has_direct_ when any waits. Each runs
  // where the ring's read reaches `position`, the ring's write index when it was handed over, taking no ring dword. A
  // bin write: `bins` set, `address` which one (as the kBins record's argument), `dwords` its value.
  struct Direct {
    uint32_t position, address, dwords;
    bool bins = false;
  };
  bool SubmitDirect(const Direct& d);
  bool DirectAt(uint32_t offset);  // under mutex_: the next direct submission runs at this ring offset
  std::deque<Direct> direct_;
  std::atomic<bool> has_direct_{false};
  std::atomic<uint64_t> direct_kicks_{0};
  std::atomic<uint64_t> direct_bins_{0};
  std::atomic<uint64_t> ring_writes_{0};
  std::mutex progress_mutex_;
  std::condition_variable progress_cv_;
  std::atomic<uint64_t> progress_{0};
  std::atomic<bool> spin_waits_{false};
  std::array<std::atomic<uint64_t>, 129> opcode_ticks_{};
  void MarkDirty(uint32_t index) {
    dirty_[index >> 9] |= 1ull << ((index >> 3) & 63);
    dirty_words_ |= 1ull << (index >> 9);
  }
  __attribute__((always_inline)) void MarkDirty(uint32_t first, uint32_t count) {
    if (!count) return;
    const uint32_t first_block = first >> 3, last_block = (first + count - 1) >> 3;
    if (first_block >> 6 == last_block >> 6) {
      dirty_[first_block >> 6] |= (~0ull >> (63 - (last_block & 63))) & (~0ull << (first_block & 63));
      dirty_words_ |= 1ull << (first_block >> 6);
      return;
    }
    for (uint32_t w = first_block >> 6; w <= last_block >> 6; ++w) {
      const uint32_t lo = w == first_block >> 6 ? first_block & 63 : 0, hi = w == last_block >> 6 ? last_block & 63 : 63;
      dirty_[w] |= (~0ull >> (63 - hi)) & (~0ull << lo);
      dirty_words_ |= 1ull << w;
    }
  }
  uint64_t dirty_[kDirtyWords] = {};
  uint64_t dirty_words_ = 0;  // bit w: dirty_[w] has a bit set
  std::array<std::atomic<uint64_t>, kDirtyWords> mmio_dirty_{};
  std::atomic<bool> mmio_any_{false};  // some mmio_dirty_ bit set
  // Shaders loaded before, by address: their guest bytes as they were and their hash. A load of the same bytes reuses
  // them (titles load the same shaders many times a frame) instead of swapping and hashing the microcode again.
  struct LoadedShader {
    std::vector<uint32_t> raw;  // guest order
    std::vector<uint32_t> microcode;  // moved into a shader slot while that slot shows it (lent_)
    uint64_t hash;
  };
  std::unordered_map<uint64_t, LoadedShader, WordHash> loaded_shaders_;
  // The last shaders found in loaded_shaders_, by their key's hash (a map's elements stay where they are until it is
  // cleared): most loads are found here without hashing into the map.
  struct KnownSlot {
    uint64_t key = ~0ull;
    LoadedShader* shader = nullptr;
  };
  static constexpr uint32_t kKnownSlotsLog2 = 6;
  std::array<KnownSlot, 1u << kKnownSlotsLog2> known_slots_{};
  // The known shader whose microcode a slot holds (moved in, given back when the slot shows another): none, or one.
  LoadedShader* lent_[2] = {};
  void ReturnMicrocode(uint32_t type);
  // Slot `type` shows `known`'s microcode and hash.
  void Show(uint32_t type, LoadedShader& known);
  bool writes_after_draws_ = true, fences_after_draws_ = true;
  bool count_waits_ = false;
  bool wait_until_idle_ = false;
  bool watches_wait_until_ = false;  // PlainRun leaves out the registers from the scratch ones to WAIT_UNTIL
  bool small_copy_ = false;        // a resolve into a small texture since the last WAIT_UNTIL
  uint32_t signals_to_note_ = 0;   // a bit a Renderer::Signal, set at such a resolve
  uint32_t wait_until_noted_ = 0;  // WAIT_UNTIL bits told in the log
  uint64_t idle_requests_ = 0;     // WAIT_UNTIL writes that hold signals
  std::atomic<uint64_t> idle_landed_{0};  // the last of them a signal has run after
  std::atomic<uint32_t> held_signals_{0};
  std::thread worker_;
};

}  // namespace any360::gfx
