#include "any360/gfx/command_processor.h"
#include "any360/xdk/d3d_records.h"

#include "any360/gfx/capture.h"

#ifdef _WIN32
#include <intrin.h>
#else
#include <cpuid.h>
#include <x86intrin.h>
#endif

#include <algorithm>

#include <atomic>
#include <bit>
#include <chrono>
#include <cstring>
#include <future>

#include "any360/sys/wait_lanes.h"
#include "any360/sys/objects.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#pragma comment(lib, "synchronization.lib")
#elif defined(__linux__)
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace any360::gfx {
namespace record = any360::xdk::record;

namespace {
constexpr int kMaxIndirectDepth = 8;
// D3D writes this to a query's ZPass (or, in older runtimes, ZFail) pair when the query ends.
constexpr uint32_t kQueryFinished = 0xFFFFFEED;
// What an ended occlusion query reports: something was drawn.
constexpr uint32_t kFakeSampleCount = 1000;

// Threads blocked on a word of guest memory (WaitOnAddress, a futex: a title's GPU waits made to block instead of
// spinning) wake when the GPU writes it, as they would see it change on the console.
void WakeWaiters(uint32_t* word) {
#if defined(_WIN32)
  WakeByAddressAll(word);
#elif defined(__linux__)
  syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, INT32_MAX, nullptr, nullptr, 0);
#else
  (void)word;
#endif
}

#if defined(__x86_64__) || defined(_M_X64)
__attribute__((target("ssse3"))) void SwapWordsSsse3(uint32_t* target, const uint32_t* source, uint32_t n) {
  const __m128i order = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  uint32_t i = 0;
  for (; i + 4 <= n; i += 4) {
    const __m128i words = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + i));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(target + i), _mm_shuffle_epi8(words, order));
  }
  for (; i < n; ++i) target[i] = std::byteswap(source[i]);
}
bool HasSsse3() {
#if defined(_MSC_VER) || defined(_WIN32)
  int info[4];
  __cpuid(info, 1);
  return (info[2] >> 9) & 1;
#else
  unsigned a, b, c, d;
  return __get_cpuid(1, &a, &b, &c, &d) && ((c >> 9) & 1);
#endif
}
const bool g_ssse3 = HasSsse3();
#endif

// `n` big-endian words from `source` into `target` in the host's order.
inline void SwapWords(uint32_t* target, const uint32_t* source, uint32_t n) {
#if defined(__x86_64__) || defined(_M_X64)
  if (n >= 32 && g_ssse3) return SwapWordsSsse3(target, source, n);
#endif
  for (uint32_t i = 0; i < n; ++i) target[i] = std::byteswap(source[i]);
}

// Whether the `n` words at `a` and `b` are the same.
inline bool SameWords(const uint32_t* a, const uint32_t* b, uint32_t n) {
  uint32_t i = 0;
#if defined(__x86_64__) || defined(_M_X64)
  __m128i difference = _mm_setzero_si128();
  for (; i + 4 <= n; i += 4) {
    difference = _mm_or_si128(difference, _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i)),
                                                         _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i))));
  }
  if (_mm_movemask_epi8(_mm_cmpeq_epi32(difference, _mm_setzero_si128())) != 0xFFFF) return false;
#endif
  for (; i < n; ++i) {
    if (a[i] != b[i]) return false;
  }
  return true;
}

uint64_t Fnv1a(const std::vector<uint32_t>& words) {
  uint64_t hash = 0xCBF29CE484222325ull;
  for (uint32_t w : words) {
    for (int i = 0; i < 4; ++i) hash = (hash ^ ((w >> (8 * i)) & 0xFF)) * 0x100000001B3ull;
  }
  return hash;
}

bool Compare(uint32_t function, uint32_t value, uint32_t reference) {
  switch (function & 7) {
    case 0: return false;  // never
    case 1: return value < reference;
    case 2: return value <= reference;
    case 3: return value == reference;
    case 4: return value != reference;
    case 5: return value >= reference;
    case 6: return value > reference;
    default: return true;  // always
  }
}
}  // namespace

uint32_t GpuSwap(uint32_t value, Endian endian) {
  switch (endian) {
    case Endian::k8in16: return ((value << 8) & 0xFF00FF00) | ((value >> 8) & 0x00FF00FF);
    case Endian::k8in32: return std::byteswap(value);
    case Endian::k16in32: return (value >> 16) | (value << 16);
    default: return value;
  }
}

CommandProcessor::CommandProcessor(uint8_t* physical) : physical_(physical), registers_(reg::kRegisterCount, 0) {
  // The gamma ramps' defaults (linear), as the reference starts with them.
  for (uint32_t i = 0; i < 256; ++i) {
    const uint32_t v = i * 0x3FF / 0xFF;
    gamma_table_[i] = v | v << 10 | v << 20;
  }
  for (uint32_t i = 0; i < 128; ++i) {
    const uint32_t entry = ((i * 0xFFFF / 0x7F) & ~0x3Fu) | (i < 0x7F ? 0x200u : 0u) << 16;
    for (uint32_t j = 0; j < 3; ++j) gamma_pwl_[i * 3 + j] = entry;
  }
}

CommandProcessor::~CommandProcessor() { Stop(); }

uint32_t CommandProcessor::LoadRaw(uint32_t address) const {
  return std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(Host(address & ~3u))).load(std::memory_order_acquire);
}
void CommandProcessor::StoreRaw(uint32_t address, uint32_t value) {
  uint32_t* word = reinterpret_cast<uint32_t*>(Host(address & ~3u));
  std::atomic_ref<uint32_t>(*word).store(value, std::memory_order_release);
  WakeWaiters(word);
  if (memory_written_) memory_written_(address & 0x1FFFFFFC, (address & 0x1FFFFFFC) + 4);
}
uint32_t CommandProcessor::LoadBig(uint32_t address) const { return std::byteswap(LoadRaw(address)); }
void CommandProcessor::StoreBig(uint32_t address, uint32_t value) { StoreRaw(address, std::byteswap(value)); }

uint32_t CommandProcessor::reg(uint32_t index) const {
  if (index >= reg::kRegisterCount) return 0;
  return std::atomic_ref<const uint32_t>(registers_[index]).load(std::memory_order_acquire);
}

void CommandProcessor::InitializeRingBuffer(sys::Guest, uint32_t base, uint32_t size_log2) {
  // RB_BUFSZ: log2 of the size in quadwords.
  ring_base_ = base & 0x1FFFFFFF;
  ring_dwords_ = (1u << (size_log2 + 3)) / 4;
  read_index_ = 0;
  write_index_ = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    direct_.clear();  // handed over against the old ring
    has_direct_.store(false, std::memory_order_release);
  }
  SetRegister(reg::CP_RB_BASE, ring_base_);
  SetRegister(reg::CP_RB_CNTL, size_log2);
}

void CommandProcessor::EnableReadPointerWriteBack(sys::Guest, uint32_t address, uint32_t block_log2) {
  write_back_ = address & 0x1FFFFFFF;
  write_back_block_log2_ = block_log2;
  SetRegister(reg::CP_RB_RPTR_ADDR, write_back_);
}

void CommandProcessor::WriteRegister(uint32_t index, uint32_t value) {
  if (index >= reg::kRegisterCount) return;
  std::atomic_ref<uint32_t>(registers_[index]).store(value, std::memory_order_release);
  mmio_dirty_[index >> 9].fetch_or(1ull << ((index >> 3) & 63), std::memory_order_acq_rel);
  mmio_any_.store(true, std::memory_order_release);
  if (index >= reg::DC_LUT_RW_INDEX && index <= reg::DC_LUT_30_COLOR) GammaRampWrite(index);
  NotifyProgress();
  if (index == reg::CP_RB_WPTR) {
    ring_writes_.fetch_add(1, std::memory_order_relaxed);
    sys::NoteKick();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      write_index_ = ring_dwords_ ? value % ring_dwords_ : value;
    }
    kicked_.notify_all();
  }
}

bool CommandProcessor::SubmitDirect(const Direct& d) {
  if (!ring_dwords_) return false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    // A capture replays the ring (the title writes it then); ring words the title has not kicked yet come first.
    if (capture_ || capture_requested_.load(std::memory_order_acquire) || d.position % ring_dwords_ != write_index_)
      return false;
    direct_.push_back(d);
    direct_.back().position %= ring_dwords_;
    sys::NoteKick();
    has_direct_.store(true, std::memory_order_release);
  }
  NotifyProgress();
  kicked_.notify_all();
  return true;
}

bool CommandProcessor::SubmitIndirect(uint32_t position, uint32_t address, uint32_t dwords) {
  return SubmitDirect({position, address, dwords});
}

bool CommandProcessor::SubmitBins(uint32_t position, uint32_t which, uint32_t value) {
  return which <= 3 && SubmitDirect({position, which, value, true});
}

bool CommandProcessor::DirectAt(uint32_t offset) {
  return has_direct_.load(std::memory_order_acquire) && !direct_.empty() && direct_.front().position == offset;
}

uint32_t CommandProcessor::ReadRegister(uint32_t index) {
  switch (index) {
    case reg::RB_EDRAM_TIMING: return 0x08100748;
    case reg::RB_BC_CONTROL: return 0x0000200E;
    case reg::D1MODE_V_COUNTER: return display_ & 0xFFFF;  // in the blank: the last visible line
    case reg::D1MODE_INTERRUPT_STATUS: return 1;            // a vertical blank
    case reg::D1MODE_VIEWPORT_SIZE: return display_;
    case reg::CP_RB_RPTR: return read_index_;
    case reg::CP_RB_WPTR: return write_index_;
    default: return reg(index);
  }
}

void CommandProcessor::Vblank() { ++counter_; }

void CommandProcessor::StoreAfterDraws(uint32_t address, std::vector<uint32_t> raw_values, bool fence) {
  address &= ~3u;
  const bool after_draws = fence ? fences_after_draws_ : writes_after_draws_, held = SignalsHeld();
  const Renderer::Signal signal = fence ? Renderer::Signal::kFence : Renderer::Signal::kMemoryWrite;
  NoteSignal(signal, held);
  if (renderer_ && count_waits_ && !held) renderer_->SignalSeen(signal, after_draws);
  if (!held && (!renderer_ || !after_draws)) {
    // Now, in stream order.
    for (uint32_t i = 0; i < raw_values.size(); ++i) StoreRaw((address + 4 * i) & 0x1FFFFFFF, raw_values[i]);
    NotifyProgress();  // a thread of the title may sleep until this write (WaitProgress)
    return;
  }
  uint64_t first;
  {
    std::lock_guard<std::mutex> lock(queued_mutex_);
    first = queued_sequence_ + 1;
    for (uint32_t i = 0; i < raw_values.size(); ++i) queued_[(address + 4 * i) & 0x1FFFFFFF] = {raw_values[i], ++queued_sequence_};
  }
  std::function<void()> land = [this, address, first, raw_values = std::move(raw_values)] {
    std::lock_guard<std::mutex> lock(queued_mutex_);
    for (uint32_t i = 0; i < raw_values.size(); ++i) {
      const uint32_t at = (address + 4 * i) & 0x1FFFFFFF;
      StoreRaw(at, raw_values[i]);
      landed_[at] = std::chrono::steady_clock::now();
      // Written: no longer queued, unless a later write to it is.
      if (const auto q = queued_.find(at); q != queued_.end() && q->second.sequence == first + i) queued_.erase(q);
    }
    NotifyProgress();
  };
  if (held) {
    Hold(std::move(land), after_draws);
  } else {
    renderer_->WhenDone(std::move(land));
  }
}

void CommandProcessor::Hold(std::function<void()> action, bool after_draws) {
  held_signals_.fetch_add(1, std::memory_order_relaxed);
  renderer_->WhenCopied([this, request = idle_requests_, action = std::move(action)] {
    const RendererSignalScope scope;
    action();
    idle_landed_.store(request, std::memory_order_release);
    held_signals_.fetch_sub(1, std::memory_order_release);
    NotifyProgress();
  }, after_draws);
}

void CommandProcessor::NoteCopy() {
  const uint32_t size = reg(reg::RB_COPY_DEST_PITCH);
  const uint32_t format = reg(reg::RB_COPY_DEST_INFO) >> 7 & 0x3F;
  const uint32_t bytes = format == 26 || format == 32 ? 8 : format == 2 ? 1 : format == 3 ? 2 : 4;
  if (uint64_t(size & 0x3FFF) * (size >> 16 & 0x3FFF) * bytes > kSmallCopyBytes) return;
  small_copy_ = true;
  if (count_waits_) signals_to_note_ = 7;
}

void CommandProcessor::WaitUntil(uint32_t value) {
  if (!renderer_ || !(wait_until_idle_ || count_waits_)) return;
  if (wait_until_idle_ && (value & reg::WAIT_UNTIL_3D_IDLECLEAN) && small_copy_) {
    small_copy_ = false;
    ++idle_requests_;
  }
  const uint32_t unknown = value & ~reg::WAIT_UNTIL_3D_IDLECLEAN & ~wait_until_noted_;
  if (!unknown) return;
  wait_until_noted_ |= unknown;
  char line[96];
  std::snprintf(line, sizeof(line), "Any360: WAIT_UNTIL %08X: bits %08X not handled", value, unknown);
  renderer_->Note(line);
}

bool CommandProcessor::Queued(uint32_t address, uint32_t& raw_value) {
  std::lock_guard<std::mutex> lock(queued_mutex_);
  const auto q = queued_.find(address & 0x1FFFFFFF);
  if (q == queued_.end()) return false;
  raw_value = q->second.raw;
  return true;
}

std::vector<std::string> CommandProcessor::TakeWaitTraces() {
  std::lock_guard<std::mutex> lock(wait_sites_mutex_);
  wait_traces_taken_ = 0;  // a few more for the next report
  return std::move(wait_traces_);
}

std::vector<CommandProcessor::WaitSite> CommandProcessor::TakeWaitSites() {
  std::lock_guard<std::mutex> lock(wait_sites_mutex_);
  std::vector<WaitSite> sites;
  for (const auto& [key, site] : wait_sites_) sites.push_back(site);
  wait_sites_.clear();
  return sites;
}

void CommandProcessor::WaitProgress(uint64_t seen, std::chrono::microseconds timeout) {
  std::unique_lock<std::mutex> lock(progress_mutex_);
  progress_cv_.wait_for(lock, timeout, [&] { return progress_ != seen || stopping_; });
}

void CommandProcessor::NotifyProgress() {
  {
    std::lock_guard<std::mutex> lock(progress_mutex_);
    ++progress_;
  }
  progress_cv_.notify_all();
}

void CommandProcessor::Interrupt(uint32_t source, uint32_t cpu) {
  if (interrupt_) {
    interrupt_(source, cpu);
  } else {
    sys::Graphics().RaiseInterrupt(sys::Objects().guest(), source, cpu);
  }
}

void CommandProcessor::SetRegister(uint32_t index, uint32_t value) {
  if (index >= reg::kRegisterCount) return;
  std::atomic_ref<uint32_t>(registers_[index]).store(value, std::memory_order_release);
  MarkDirty(index);
  if (index >= reg::DC_LUT_RW_INDEX && index <= reg::DC_LUT_30_COLOR) {
    GammaRampWrite(index);
    return;
  }
  if (index >= reg::SCRATCH_REG0 && index <= reg::WAIT_UNTIL) {
    if (index < reg::SCRATCH_REG0 + 8) {
      // A scratch register the CPU watches: mirrored to memory when its bit of SCRATCH_UMSK is set.
      const uint32_t n = index - reg::SCRATCH_REG0;
      if (reg(reg::SCRATCH_UMSK) & (1u << n)) {
        const uint32_t address = reg(reg::SCRATCH_ADDR) + 4 * n;
        StoreAfterDraws(address, {std::byteswap(value)});
      }
    } else if (index == reg::WAIT_UNTIL) {
      if (renderer_ && count_waits_) renderer_->WaitUntilSeen(value);
      WaitUntil(value);
    }
  } else if (index == reg::COHER_STATUS_HOST) {
    // A coherency request: pending (bit 31) until a WAIT_REG_MEM on this register completes it.
    std::atomic_ref<uint32_t>(registers_[index]).fetch_or(0x80000000u, std::memory_order_acq_rel);
  }
}

void CommandProcessor::GammaRampWrite(uint32_t index) {
  // As the reference keeps the ramps: DC_LUT_RW_INDEX selects an entry (and restarts at red); DC_LUT_SEQ_COLOR and
  // DC_LUT_PWL_DATA take red, green, blue in turn, then move to the next entry; DC_LUT_30_COLOR takes a whole entry.
  // DC_LUT_WRITE_EN_MASK enables blue, green, red (bits 0-2).
  const uint32_t rw_index = reg(reg::DC_LUT_RW_INDEX), enable = reg(reg::DC_LUT_WRITE_EN_MASK) & 7;
  auto next_index = [&](uint32_t value) {
    std::atomic_ref<uint32_t>(registers_[reg::DC_LUT_RW_INDEX]).store(value, std::memory_order_release);
    gamma_component_ = 0;
  };
  switch (index) {
    case reg::DC_LUT_RW_INDEX:
      gamma_component_ = 0;
      break;
    case reg::DC_LUT_SEQ_COLOR: {
      if (enable & (1u << (2 - gamma_component_))) {
        const uint32_t shift = 10 * (2 - gamma_component_), value = ((reg(reg::DC_LUT_SEQ_COLOR) & 0xFFFF) >> 6) & 0x3FF;
        uint32_t& entry = gamma_table_[rw_index & 0xFF];
        entry = (entry & ~(0x3FFu << shift)) | value << shift;
      }
      if (++gamma_component_ >= 3) next_index((rw_index & ~0xFFu) | ((rw_index + 1) & 0xFF));
      break;
    }
    case reg::DC_LUT_PWL_DATA: {
      if (enable & (1u << (2 - gamma_component_))) {
        gamma_pwl_[(rw_index & 0x7F) * 3 + gamma_component_] = reg(reg::DC_LUT_PWL_DATA) & 0xFFC0FFC0u;
      }
      if (++gamma_component_ >= 3) next_index((rw_index & ~0x7Fu) | ((rw_index + 1) & 0x7F));
      break;
    }
    case reg::DC_LUT_30_COLOR: {
      uint32_t& entry = gamma_table_[rw_index & 0xFF];
      const uint32_t value = reg(reg::DC_LUT_30_COLOR);
      for (uint32_t c = 0; c < 3; ++c) {
        if (enable & (1u << c)) entry = (entry & ~(0x3FFu << (10 * c))) | (value & (0x3FFu << (10 * c)));
      }
      next_index((rw_index & ~0xFFu) | ((rw_index + 1) & 0xFF));
      break;
    }
    default:
      break;
  }
}

void CommandProcessor::RestoreGammaRamp(const uint32_t* table, const uint32_t* pwl) {
  std::copy(table, table + 256, gamma_table_.begin());
  std::copy(pwl, pwl + 128 * 3, gamma_pwl_.begin());
}

void CommandProcessor::MakeCoherent() {
  const uint32_t status = reg(reg::COHER_STATUS_HOST);
  if (!(status & 0x80000000)) return;
  if (renderer_) renderer_->Invalidate(reg(reg::COHER_BASE_HOST), reg(reg::COHER_SIZE_HOST));
  std::atomic_ref<uint32_t>(registers_[reg::COHER_STATUS_HOST]).store(0, std::memory_order_release);
}

bool CommandProcessor::Test(uint32_t wait_info, uint32_t poll, uint32_t reference, uint32_t mask, bool coherent) {
  uint32_t value;
  if (wait_info & 0x10) {
    uint32_t raw;
    if (!Queued(poll & ~3u, raw)) raw = LoadRaw(poll & ~3u);
    value = GpuSwap(raw, Endian(poll & 3));
  } else {
    // The register file itself, not the MMIO view.
    if (coherent && poll == reg::COHER_STATUS_HOST) MakeCoherent();
    value = reg(poll);
  }
  return Compare(wait_info, value & mask, reference);
}

bool CommandProcessor::Wait(uint32_t wait_info, uint32_t poll, uint32_t reference, uint32_t mask, uint32_t interval) {
  bool submitted = false;
  const auto wait_start = std::chrono::steady_clock::now();
  struct WaitTime {
    std::atomic<uint64_t>& total;
    std::chrono::steady_clock::time_point start;
    sys::WaitLane* waits;
    ~WaitTime() {
      const auto end = std::chrono::steady_clock::now();
      total += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
      if (waits) waits->End(sys::WaitClock(end));
    }
  } wait_time{ns_waiting_, wait_start, sys::MyWaits()};
  if (wait_time.waits && !wait_time.waits->Begin(sys::WaitCause::kRegister, sys::WaitClock(wait_start))) wait_time.waits = nullptr;
  // For diagnostics, by site: held how long, and whether a queued write met it.
  struct Site {
    CommandProcessor* cp;
    uint32_t wait_info, poll, reference;
    std::chrono::steady_clock::time_point start;
    bool ahead = false;
    const bool on = Diagnosing();
    ~Site() {
      if (!on) return;
      const uint64_t ns =
          uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
      if ((wait_info & 0x10) && ns > 500000) {
        std::chrono::steady_clock::time_point landed{};
        {
          std::lock_guard<std::mutex> lock(cp->queued_mutex_);
          if (const auto l = cp->landed_.find(poll & 0x1FFFFFFC); l != cp->landed_.end()) landed = l->second;
        }
        std::lock_guard<std::mutex> lock(cp->wait_sites_mutex_);
        if (cp->wait_traces_taken_ < 3) {
          ++cp->wait_traces_taken_;
          char text[160];
          std::snprintf(text, sizeof(text), "wait %08X==%08X held %.3f ms, queued write %s, landed %.3f ms after the wait began; before:",
                        poll, reference, ns / 1e6, ahead ? "yes" : "no",
                        landed > start ? std::chrono::duration<double, std::milli>(landed - start).count() : -1.0);
          std::string trace = text;
          for (uint32_t i = 0; i < cp->recent_.size(); ++i) {
            const Recent& p = cp->recent_[(cp->recent_next_ + i) % cp->recent_.size()];
            std::snprintf(text, sizeof(text), " %02X(%08X %08X)", p.opcode, p.first, p.second);
            trace += text;
          }
          cp->wait_traces_.push_back(std::move(trace));
        }
      }
      std::lock_guard<std::mutex> lock(cp->wait_sites_mutex_);
      WaitSite& s = cp->wait_sites_[uint64_t(wait_info & 0x17) << 32 | poll];
      s.wait_info = wait_info, s.poll = poll, s.reference = reference;
      ++s.count, s.ns += ns, s.ahead += ahead;
    }
  } site{this, wait_info, poll, reference, wait_start};
  if (site.on && (wait_info & 0x10)) {
    uint32_t raw;
    site.ahead = Queued(poll & ~3u, raw);
  }
  // The interval (1/256 ms) is only a hint: sleeping it out would hold the ring long after the value is there.
  constexpr uint32_t kYieldPolls = 16;
  uint32_t polls = 0;
  for (;;) {
    const uint64_t progress = progress_.load(std::memory_order_acquire);
    if (Test(wait_info, poll, reference, mask, true)) {
      // A wait on memory the CPU may have written: its writes before that value are visible to what follows.
      if (renderer_ && (wait_info & 0x10)) renderer_->CpuWritesVisible(renderer_->CpuWriteMark());
      return true;
    }
    // What the wait may depend on (a fence written after earlier draws) starts on the GPU first.
    if (!submitted && renderer_) renderer_->Flush(), submitted = true;
    if (stopping_) return false;
    if (replaying_) {
      ++replay_skipped_waits_;
      return true;
    }
    if (interval < 0x100 || polls < kYieldPolls || spin_waits_) {
      ++polls;
      std::this_thread::yield();
    } else {
      // Progress since the test above is not lost: the count has moved.
      std::unique_lock<std::mutex> lock(progress_mutex_);
      progress_cv_.wait_for(lock, std::chrono::milliseconds(1), [&] { return progress_ != progress || stopping_; });
    }
  }
}

inline __attribute__((always_inline)) uint32_t CommandProcessor::Next(Reader& r) const {
  // The offset stays below twice the capacity (a reader starts inside it and reads at most all of it): no division.
  const uint32_t at = r.offset >= r.capacity ? r.offset - r.capacity : r.offset;
  const uint32_t value = std::byteswap(*reinterpret_cast<const uint32_t*>(Host(r.base + 4 * at)));
  ++r.offset;
  --r.remaining;
  return value;
}

inline __attribute__((always_inline)) uint32_t CommandProcessor::NextRaw(Reader& r) const {
  const uint32_t at = r.offset >= r.capacity ? r.offset - r.capacity : r.offset;
  const uint32_t value = *reinterpret_cast<const uint32_t*>(Host(r.base + 4 * at));
  ++r.offset;
  --r.remaining;
  return value;
}

bool CommandProcessor::Execute() {
  const uint32_t write = write_index_;
  const uint32_t read = read_index_;
  if (!ring_dwords_) return true;
  if (write == read) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!DirectAt(read)) return true;
  }
  busy_ = true;
  ++kicks_;
  if (renderer_) renderer_->CpuWritesVisible(renderer_->CpuWriteMark());
  const auto busy_start = std::chrono::steady_clock::now();
  struct BusyTime {
    std::atomic<uint64_t>& total;
    std::chrono::steady_clock::time_point start;
    ~BusyTime() {
      total += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
    }
  } busy_time{ns_busy_, busy_start};
  if (capture_requested_.load(std::memory_order_acquire)) {
    std::function<void()> start;
    {
      std::lock_guard<std::mutex> lock(capture_request_mutex_);
      start.swap(capture_request_);
      capture_requested_ = false;
    }
    if (start) start();
  }
  if (capture_) {
    if (renderer_) {
      // What the renderer still writes into guest memory for the kicks before (resolves read back on its own thread,
      // write-backs once the GPU ran) lands before the pages are hashed: else the capture holds memory as it was a
      // kick or so earlier, and its replay writes that over the replay's own resolves (Mirror's Edge's HDR scene,
      // captured on a renderer running behind, replayed with its first 512 rows of an older frame).
      std::promise<void> done;
      std::future<void> landed = done.get_future();
      renderer_->WhenDone([&done] { done.set_value(); });
      landed.wait();
    }
    capture_->Kick(ring_base_, ring_dwords_, read, write);
  }
  Reader r{ring_base_, ring_dwords_, read, (write + ring_dwords_ - read) % ring_dwords_};
  bool ok = true;
  for (;;) {
    // A direct submission where the read reaches the ring's write index it was handed over at: run there, taking no
    // ring dword.
    if (has_direct_.load(std::memory_order_acquire)) {
      Direct d{};
      bool here = false;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (DirectAt(r.offset % ring_dwords_)) {
          d = direct_.front(), here = true;
          direct_.pop_front();
          has_direct_.store(!direct_.empty(), std::memory_order_release);
        }
      }
      if (here && d.bins) {
        ++direct_bins_;
        uint64_t& bins = d.address < 2 ? bin_mask_ : bin_select_;
        bins = (d.address & 1) ? (bins & 0xFFFFFFFFull) | uint64_t(d.dwords) << 32
                               : (bins & 0xFFFFFFFF00000000ull) | d.dwords;
        continue;
      }
      if (here) {
        ++direct_kicks_;
        if (renderer_) renderer_->CpuWritesVisible(renderer_->CpuWriteMark());
        RunIndirect(d.address, d.dwords, 0);
        if (stopping_) break;
        continue;
      }
    }
    if (!r.remaining || !ok) break;
    ok = ExecutePacket(r, 0);
    if (stopping_) break;
  }
  if (capture_ && capture_kicks_left_ && --capture_kicks_left_ == 0) {
    capture_ = nullptr;  // the producer closes the writer once it sees this
    capture_done_ = true;
  }
  const bool stopped = stopping_;
  if (!stopped) {
    read_index_ = write;
    SetRegister(reg::CP_RB_RPTR, write);
    // The commands it passed were read (constants, indices and microcode copied as they were): no draw to wait for.
    if (write_back_) StoreBig(write_back_, write);
    NotifyProgress();  // the CPU may be waiting for ring space
    if (renderer_) renderer_->Flush();  // what this kick recorded starts on the GPU
  }
  busy_ = false;
  return !stopped;
}

void CommandProcessor::ExecuteIndirect(uint32_t address, uint32_t dwords) {
  if (!dwords) return;
  Reader r{address & 0x1FFFFFFF, dwords, 0, dwords};
  while (r.remaining && ExecutePacket(r, 1) && !stopping_) {
  }
}

__attribute__((noinline)) bool CommandProcessor::ExecuteType0(Reader& r, uint32_t packet) {
  // Consecutive registers from `first`, or every value to the one register.
  const uint32_t count = ((packet >> 16) & 0x3FFF) + 1, first = packet & 0x7FFF;
  const bool one_register = packet & 0x8000;
  if (count > r.remaining) return false;
  const bool timing = Diagnosing();
  const uint64_t start = timing ? __rdtsc() : 0;
  // A run of registers none of which the command processor acts on, not wrapping the ring: copied at once.
  const uint32_t at = r.offset >= r.capacity ? r.offset - r.capacity : r.offset;
  if (!one_register && at + count <= r.capacity && PlainRun(first, count)) {
    SwapWords(registers_.data() + first, reinterpret_cast<const uint32_t*>(Host(r.base + 4 * at)), count);
    MarkDirty(first, count);
    CountSwapped(g_swapped.registers, 4 * uint64_t(count));
    r.offset += count;
    r.remaining -= count;
    if (timing) AddTicks(128, __rdtsc() - start);
    return true;
  }
  for (uint32_t i = 0; i < count; ++i) SetRegister(one_register ? first : first + i, Next(r));
  CountSwapped(g_swapped.registers, 4 * uint64_t(count));
  if (timing) AddTicks(128, __rdtsc() - start);
  return true;
}

bool CommandProcessor::ExecutePacket(Reader& r, int depth) {
  const uint32_t packet = Next(r);
  if (packet == 0) return true;  // a zero dword is padding, not a type-0 write of register 0
  switch (packet >> 30) {
    case 0:
      return ExecuteType0(r, packet);
    case 1: {
      if (r.remaining < 2) return false;  // the reference reads past the end; this stops instead
      const uint32_t first = Next(r), second = Next(r);
      SetRegister(packet & 0x7FF, first);
      SetRegister((packet >> 11) & 0x7FF, second);
      return true;
    }
    case 2:
      return true;
    default: {
      const uint32_t opcode = (packet >> 8) & 0x7F;
      if (!Diagnosing()) {
        return opcode == pm4::SET_CONSTANT && !(packet & 1) ? SetConstant(r, packet) : ExecuteType3(r, packet, depth);
      }
      if (opcode == pm4::INDIRECT_BUFFER || opcode == pm4::INDIRECT_BUFFER_PFD) return ExecuteType3(r, packet, depth);
      const uint64_t start = __rdtsc();
      const bool ok = ExecuteType3(r, packet, depth);
      AddTicks(opcode, __rdtsc() - start);
      return ok;
    }
  }
}

namespace {
constexpr uint32_t kConstantBase[] = {reg::kAluConstants, reg::kFetchConstants, reg::kBoolConstants, reg::kLoopConstants,
                                      reg::kContextRegisters};
}  // namespace

template <class ValueAt>
void CommandProcessor::WriteConstants(uint32_t type, uint32_t index, uint32_t n, ValueAt value_at) {
  if (type > 4) return;
  const uint32_t first = kConstantBase[type] + index;
  if (PlainRun(first, n)) {
    for (uint32_t i = 0; i < n; ++i) registers_[first + i] = value_at(i);
    if (n) MarkDirty(first, n);
    return;
  }
  for (uint32_t i = 0; i < n; ++i) SetRegister(first + i, value_at(i));
}

void CommandProcessor::WriteConstantWords(uint32_t type, uint32_t index, const uint32_t* source, uint32_t n) {
  if (type > 4 || !n) return;
  const uint32_t first = kConstantBase[type] + index;
  if (PlainRun(first, n)) {
    SwapWords(registers_.data() + first, source, n);
    MarkDirty(first, n);
    return;
  }
  for (uint32_t i = 0; i < n; ++i) SetRegister(first + i, std::byteswap(source[i]));
}

void CommandProcessor::LoadConstants(uint32_t type, uint32_t index, uint32_t address, uint32_t dwords) {
  const uint32_t start = address & 0x1FFFFFFC;
  if (uint64_t(start) + 4ull * dwords <= 0x20000000) {
    WriteConstantWords(type, index, reinterpret_cast<const uint32_t*>(Host(start)), dwords);
  } else {
    WriteConstants(type, index, dwords, [&](uint32_t i) { return LoadBig(address + 4 * i); });
  }
}

bool CommandProcessor::SetConstant(Reader& r, uint32_t packet) {
  const uint32_t count = ((packet >> 16) & 0x3FFF) + 1;
  if (count > r.remaining) return false;
  ++opcode_counts_[pm4::SET_CONSTANT];
  const uint32_t end = r.offset + count;
  const uint32_t offset_type = Next(r), n = end - r.offset;
  const uint32_t at = r.offset >= r.capacity ? r.offset - r.capacity : r.offset;
  if (at + n <= r.capacity) {
    WriteConstantWords((offset_type >> 16) & 0xFF, offset_type & 0x7FF, reinterpret_cast<const uint32_t*>(Host(r.base + 4 * at)), n);
    r.remaining -= n;
    r.offset = end;
  } else {
    WriteConstants((offset_type >> 16) & 0xFF, offset_type & 0x7FF, n, [&](uint32_t) { return Next(r); });
    if (r.offset < end) {  // a constant type past the last: nothing read
      r.remaining -= end - r.offset;
      r.offset = end;
    }
  }
  return true;
}

bool CommandProcessor::ExecuteType3(Reader& r, uint32_t packet, int depth) {
  const uint32_t opcode = (packet >> 8) & 0x7F, count = ((packet >> 16) & 0x3FFF) + 1;
  if (count > r.remaining) return false;
  const uint32_t end = r.offset + count;
  auto skip_rest = [&] {
    if (r.offset < end) {
      r.remaining -= end - r.offset;
      r.offset = end;
    }
  };
  // Bin (tile) predication: a predicated packet runs only for the selected bins; a predicated swap never runs.
  if ((packet & 1) && (!(bin_select_ & bin_mask_) || opcode == pm4::XE_SWAP)) {
    skip_rest();
    return true;
  }
  ++opcode_counts_[opcode];
  if (Diagnosing()) {
    const uint32_t at = r.offset >= r.capacity ? r.offset - r.capacity : r.offset;
    const uint32_t after = at + 1 >= r.capacity ? at + 1 - r.capacity : at + 1;
    recent_[recent_next_] = {opcode, count > 0 && r.remaining > 0 ? LoadBig(r.base + 4 * at) : 0,
                             count > 1 && r.remaining > 1 ? LoadBig(r.base + 4 * after) : 0};
    recent_next_ = recent_next_ + 1 == recent_.size() ? 0 : recent_next_ + 1;
  }
  auto has = [&](uint32_t n) { return end - r.offset >= n; };
  auto write_constants = [&](uint32_t type, uint32_t index, uint32_t n, auto value_at) {
    WriteConstants(type, index, n, value_at);
  };

  // What the CPU can observe of the GPU's progress (fences, memory writes, interrupts) happens once the draws before
  // it have run (AfterDraws), without holding the stream. Not the occlusion query and screen extent reports: their
  // values are fixed (as the reference's), not results of the draws.
  switch (opcode) {
    case pm4::ME_INIT:
    case pm4::NOP:
    case pm4::VIZ_QUERY:
    case pm4::WAIT_FOR_IDLE:
    // Waits for memory reads and indirect buffer prefetches to complete: this command processor reads memory as it
    // goes, nothing is ever in flight.
    case pm4::WAIT_UNTIL_READ:
    case pm4::WAIT_IB_PFD_COMPLETE:
    case pm4::CONTEXT_UPDATE:
    case pm4::INVALIDATE_STATE:
      break;
    case pm4::INTERRUPT:
      if (has(1)) {
        QueueInterrupts(Next(r));
      }
      break;
    case pm4::XE_SWAP:
      if (has(4)) {
        Next(r);  // 'SWAP'
        const uint32_t frontbuffer = Next(r), width = Next(r), height = Next(r);
        if (renderer_) {
          renderer_->GammaRamp(gamma_table_.data(), gamma_pwl_.data());
          renderer_->Swap(frontbuffer & 0x1FFFFFFF, width, height, registers_.data());
        }
        ++counter_;  // the counter fences read moves with swaps as well as vertical blanks
      }
      break;
    case pm4::INDIRECT_BUFFER:
    case pm4::INDIRECT_BUFFER_PFD:
      if (has(2)) {
        const uint32_t address = Next(r), dwords = Next(r);
        RunIndirect(address, dwords, depth);
      }
      break;
    case pm4::WAIT_REG_MEM:
      if (has(5)) {
        const uint32_t wait_info = Next(r), poll = Next(r), reference = Next(r), mask = Next(r), interval = Next(r);
        if (!Wait(wait_info, poll, reference, mask, interval)) return false;
      }
      break;
    // WAIT_REG_EQ / WAIT_REG_GTE: register, reference, mask, interval (as Mesa's a2xx driver emits them: RBBM_STATUS,
    // 0, the busy bits, 1): WAIT_REG_MEM on a register with the equal or greater-or-equal function.
    case pm4::WAIT_REG_EQ:
    case pm4::WAIT_REG_GTE:
      if (has(4)) {
        const uint32_t poll = Next(r), reference = Next(r), mask = Next(r), interval = Next(r);
        if (!Wait(opcode == pm4::WAIT_REG_EQ ? 3 : 5, poll, reference, mask, interval)) return false;
      }
      break;
    // A new partition of the sequencer's instruction memory between vertex and pixel shaders: shaders are kept apart
    // here (each load its own microcode), so nothing changes.
    case pm4::SET_SHADER_BASES:
      break;
    case pm4::REG_RMW:
      if (has(3)) {
        const uint32_t info = Next(r), and_mask = Next(r), or_mask = Next(r);
        uint32_t value = reg(info & 0x1FFF);
        value &= (info >> 31) ? reg(and_mask & 0x1FFF) : and_mask;
        value |= ((info >> 30) & 1) ? reg(or_mask & 0x1FFF) : or_mask;
        SetRegister(info & 0x1FFF, value);
      }
      break;
    case pm4::REG_TO_MEM:
      if (has(2)) {
        const uint32_t index = Next(r), address = Next(r);
        StoreWordAfterDraws(address, GpuSwap(reg(index), Endian(address & 3)));
      }
      break;
    case pm4::MEM_WRITE:
      if (has(1)) MemWrite(r, end);
      break;
    case pm4::COND_WRITE:
      if (has(6)) {
        const uint32_t wait_info = Next(r), poll = Next(r), reference = Next(r), mask = Next(r), target = Next(r),
                       data = Next(r);
        if (Test(wait_info, poll, reference, mask, false)) {
          if (wait_info & 0x100) {
            StoreWordAfterDraws(target, GpuSwap(data, Endian(target & 3)));
          } else {
            SetRegister(target, data);
          }
        }
      }
      break;
    case pm4::EVENT_WRITE:
    case pm4::EVENT_WRITE_SHD:
    case pm4::EVENT_WRITE_EXT:
    case pm4::EVENT_WRITE_ZPD: {
      uint32_t w[3] = {}, n = 0;
      while (n < 3 && r.offset < end) w[n++] = Next(r);
      Event(opcode, w, n);
      break;
    }
    case pm4::DRAW_INDX:
    case pm4::DRAW_INDX_2:
    case pm4::DRAW_INDX_BIN:
      Draw(r, opcode, end);
      break;
    case record::kOpcode:
      if (!ExecuteRecord(r, end, depth)) return false;
      break;
    case pm4::SET_CONSTANT:
      if (has(1)) {
        const uint32_t offset_type = Next(r), n = end - r.offset;
        const uint32_t at = r.offset >= r.capacity ? r.offset - r.capacity : r.offset;
        if (at + n <= r.capacity) {
          WriteConstantWords((offset_type >> 16) & 0xFF, offset_type & 0x7FF,
                             reinterpret_cast<const uint32_t*>(Host(r.base + 4 * at)), n);
        } else {
          write_constants((offset_type >> 16) & 0xFF, offset_type & 0x7FF, n, [&](uint32_t) { return Next(r); });
        }
      }
      break;
    case pm4::SET_CONSTANT2:
    case pm4::SET_SHADER_CONSTANTS:
      if (has(1)) {
        const uint32_t index = Next(r) & 0xFFFF;
        for (uint32_t i = 0; r.offset < end; ++i) SetRegister(index + i, Next(r));
      }
      break;
    case pm4::LOAD_ALU_CONSTANT:
      if (has(3)) {
        const uint32_t address = Next(r) & 0x3FFFFFFF, offset_type = Next(r), dwords = Next(r) & 0xFFF;
        LoadConstants((offset_type >> 16) & 0xFF, offset_type & 0x7FF, address, dwords);
      }
      break;
    // As LOAD_ALU_CONSTANT, the memory a context image: the values at the address plus the offset (Mesa's a2xx driver
    // reads PA_SC_SCREEN_SCISSOR_BR, offset 15, from byte 60 of its buffer).
    case pm4::LOAD_CONSTANT_CONTEXT:
      if (has(3)) {
        const uint32_t address = Next(r) & 0x3FFFFFFF, offset_type = Next(r), dwords = Next(r) & 0xFFF;
        const uint32_t offset = offset_type & 0x7FF;
        LoadConstants((offset_type >> 16) & 0xFF, offset, address + 4 * offset, dwords);
      }
      break;
    case pm4::IM_LOAD:
      if (has(2)) {
        const uint32_t address_type = Next(r), start_size = Next(r);
        if ((address_type & 3) > 1) return false;  // neither vertex nor pixel: the buffer stops
        LoadShader(address_type & 3, address_type & ~3u, start_size & 0xFFFF);
      }
      break;
    case pm4::IM_LOAD_IMMEDIATE:
      if (has(2)) {
        const uint32_t type = Next(r), start_size = Next(r);
        const uint32_t dwords = start_size & 0xFFFF;
        if (type > 1) return false;
        // The microcode follows in the packet, gathered when it wraps around the ring's end.
        if (has(dwords)) {
          const uint32_t start = r.offset % r.capacity;
          if (start + dwords <= r.capacity) {
            LoadShader(type, r.base + 4 * start, dwords);
          } else {
            const uint32_t first = r.capacity - start;
            wrapped_shader_.resize(dwords);
            std::memcpy(wrapped_shader_.data(), Host(r.base + 4 * start), 4 * size_t(first));
            std::memcpy(wrapped_shader_.data() + first, Host(r.base), 4 * size_t(dwords - first));
            LoadShader(type, r.base + 4 * start, dwords, wrapped_shader_.data());
          }
        }
      }
      break;
    case pm4::SET_BIN_MASK:
      if (has(2)) {
        const uint64_t high = Next(r);
        bin_mask_ = high << 32 | Next(r);
      }
      break;
    case pm4::SET_BIN_SELECT:
      if (has(2)) {
        const uint64_t high = Next(r);
        bin_select_ = high << 32 | Next(r);
      }
      break;
    case pm4::SET_BIN_MASK_LO:
      if (has(1)) bin_mask_ = (bin_mask_ & 0xFFFFFFFF00000000ull) | Next(r);
      break;
    case pm4::SET_BIN_MASK_HI:
      if (has(1)) bin_mask_ = (bin_mask_ & 0xFFFFFFFFull) | uint64_t(Next(r)) << 32;
      break;
    case pm4::SET_BIN_SELECT_LO:
      if (has(1)) bin_select_ = (bin_select_ & 0xFFFFFFFF00000000ull) | Next(r);
      break;
    case pm4::SET_BIN_SELECT_HI:
      if (has(1)) bin_select_ = (bin_select_ & 0xFFFFFFFFull) | uint64_t(Next(r)) << 32;
      break;
    default:
      // An opcode the title's runtime does not emit: skipped, and the rest of the buffer with it.
      skip_rest();
      return false;
  }
  skip_rest();
  return true;
}

void CommandProcessor::QueueInterrupts(uint32_t cpus) {
  for (uint32_t cpu = 0; cpu < 6; ++cpu) {
    if (cpus & (1u << cpu)) AfterDraws([this, cpu] { Interrupt(1, cpu); });
  }
}

void CommandProcessor::StoreWordAfterDraws(uint32_t address, uint32_t raw_value) { StoreAfterDraws(address, {raw_value}); }

void CommandProcessor::MemWrite(Reader& r, uint32_t end) {
  const uint32_t target = Next(r);
  std::vector<uint32_t> values;
  while (r.offset < end) values.push_back(GpuSwap(Next(r), Endian(target & 3)));
  StoreAfterDraws(target, std::move(values));
}

void CommandProcessor::Event(uint32_t opcode, const uint32_t* w, uint32_t n) {
  switch (opcode) {
    case pm4::EVENT_WRITE:
      if (n >= 1) SetRegister(reg::VGT_EVENT_INITIATOR, w[0] & 0x3F);
      break;
    case pm4::EVENT_WRITE_SHD:
      if (n >= 3) {
        // A fence: the value, or the vertical blank counter, written once the shaders are done.
        const uint32_t initiator = w[0], address = w[1], value = w[2];
        SetRegister(reg::VGT_EVENT_INITIATOR, initiator & 0x3F);
        const uint32_t fence = GpuSwap((initiator >> 31) ? counter_.load() : value, Endian(address & 3));
        StoreAfterDraws(address, {fence}, true);
      }
      break;
    case pm4::EVENT_WRITE_EXT:
      if (n >= 2) {
        // The screen extents of the previous draws, as big-endian halves: the whole surface.
        const uint32_t initiator = w[0], address = w[1] & ~3u;
        SetRegister(reg::VGT_EVENT_INITIATOR, initiator & 0x3F);
        static constexpr uint16_t kExtents[] = {0 >> 3, 8192 >> 3, 0 >> 3, 8192 >> 3, 0, 1};
        for (uint32_t i = 0; i < 6; ++i) {
          const uint16_t big = std::byteswap(kExtents[i]);
          std::memcpy(Host(address + 2 * i), &big, 2);
        }
        if (memory_written_) memory_written_(address & 0x1FFFFFFF, (address & 0x1FFFFFFF) + 12);
      }
      break;
    case pm4::EVENT_WRITE_ZPD:
      if (n >= 1) {
        // An occlusion query: counts at RB_SAMPLE_COUNT_ADDR (Total, ZFail, ZPass, StencilFail; A and B each).
        SetRegister(reg::VGT_EVENT_INITIATOR, w[0] & 0x3F);
        const uint32_t counts = reg(reg::RB_SAMPLE_COUNT_ADDR) & 0x1FFFFFFF;
        const bool ended = LoadBig(counts + 16) == kQueryFinished || LoadBig(counts + 20) == kQueryFinished ||
                           LoadBig(counts + 8) == kQueryFinished || LoadBig(counts + 12) == kQueryFinished;
        if (renderer_ && renderer_->CountsSamples()) {
          // D3D subtracts a begin block from an end block: the begin reads zero, the end waits for the renderer.
          if (!ended) {
            std::memset(Host(counts), 0, 32);
            if (memory_written_) memory_written_(counts, counts + 32);
          }
          renderer_->OcclusionQuery(ended, counts);
          break;
        }
        std::memset(Host(counts), 0, 32);
        if (memory_written_) memory_written_(counts, counts + 32);
        if (ended) {
          StoreRaw(counts + 0, kFakeSampleCount);   // Total_A
          StoreRaw(counts + 16, kFakeSampleCount);  // ZPass_A
          NotifyProgress();
        }
      }
      break;
    default:
      break;
  }
}

void CommandProcessor::Draw(Reader& r, uint32_t opcode, uint32_t end) {
  auto has = [&](uint32_t n) { return end - r.offset >= n; };
  if (opcode == pm4::DRAW_INDX || opcode == pm4::DRAW_INDX_BIN) {
    if (!has(1)) return;
    Next(r);  // the visibility query
  }
  if (!has(1)) return;
  const uint32_t initiator = Next(r);
  // DRAW_INDX_BIN: two dwords of binning data after the initiator (Mesa's a2xx driver turns it into a DRAW_INDX by
  // dropping them); every bin is drawn here.
  if (opcode == pm4::DRAW_INDX_BIN) {
    if (!has(2)) return;
    Next(r), Next(r);
  }
  DrawCall draw = StartDraw(initiator);
  if (draw.source == DrawSource::kDma) {
    if (!has(2)) return;
    const uint32_t base = Next(r), size = Next(r);
    SetDrawIndices(draw, base, size);
  } else if (draw.source == DrawSource::kImmediate) {
    // Indices inside the packet (no known title emits them; the reference does not draw them): the renderer stages
    // them as DMA indices.
    immediate_.clear();
    while (r.offset < end) immediate_.push_back(Next(r));
    draw.immediate = {immediate_.data(), uint32_t(immediate_.size())};
  } else if (draw.source != DrawSource::kAuto) {
    return;
  }
  SubmitDraw(draw);
}

static_assert(reg::VGT_DMA_BASE + 1 == reg::VGT_DMA_SIZE && reg::VGT_DMA_SIZE + 1 == reg::VGT_DRAW_INITIATOR &&
              reg::VGT_DMA_BASE > reg::DC_LUT_30_COLOR && reg::VGT_DMA_BASE > reg::COHER_STATUS_HOST &&
              reg::VGT_DMA_BASE > reg::SCRATCH_REG0 + 8 && reg::VGT_DRAW_INITIATOR < reg::kRegisterCount);

DrawCall CommandProcessor::StartDraw(uint32_t initiator) {
  registers_[reg::VGT_DRAW_INITIATOR] = initiator;
  MarkDirty(reg::VGT_DRAW_INITIATOR);
  DrawCall draw;
  draw.primitive_type = initiator & 0x3F;
  draw.source = DrawSource((initiator >> 6) & 3);
  draw.major_mode_explicit = ((initiator >> 8) & 3) != 0;
  draw.index_32 = (initiator >> 11) & 1;
  draw.index_count = initiator >> 16;
  return draw;
}

void CommandProcessor::SetDrawIndices(DrawCall& draw, uint32_t base, uint32_t size) {
  registers_[reg::VGT_DMA_BASE] = base;
  registers_[reg::VGT_DMA_SIZE] = size;
  MarkDirty(reg::VGT_DMA_BASE, 2);
  draw.index_base = base & 0x1FFFFFFF & ~(draw.index_32 ? 3u : 1u);
  draw.index_endian = Endian(size >> 30);
  draw.index_bytes = (size & 0x00FFFFFF) * (draw.index_32 ? 4 : 2);
}

void CommandProcessor::RunIndirect(uint32_t address, uint32_t dwords, int depth) {
  address &= 0x1FFFFFFF, dwords &= 0xFFFFF;
  if (depth >= kMaxIndirectDepth || !dwords) return;
  Reader ib{address, dwords, 0, dwords};
  while (ib.remaining && ExecutePacket(ib, depth + 1) && !stopping_) {
  }
}

bool CommandProcessor::ExecuteRecord(Reader& r, uint32_t end, int depth) {
  if (r.offset >= end) return true;
  const uint32_t head = NextRaw(r), kind = head & 0xFF, argument = head >> 8;
  switch (kind) {
    case record::kRegisters: {
      const uint32_t count = end - r.offset;
      if (argument + count > reg::kRegisterCount) return true;
      // Registers the command processor does not act on, not wrapping the ring: copied at once, already in the host's
      // order (the type-0 path's copy without its byte swap).
      const uint32_t last = argument + count, at = r.offset >= r.capacity ? r.offset - r.capacity : r.offset;
      auto touches = [&](uint32_t lo, uint32_t hi) { return argument < hi && lo < last; };
      if (at + count <= r.capacity && !touches(reg::DC_LUT_RW_INDEX, reg::DC_LUT_30_COLOR + 1) &&
          !touches(reg::SCRATCH_REG0, reg::SCRATCH_REG0 + 8) && !touches(reg::COHER_STATUS_HOST, reg::COHER_STATUS_HOST + 1) &&
          !(touches(reg::SCRATCH_REG0 + 8, reg::WAIT_UNTIL + 1) && watches_wait_until_)) {
        std::memcpy(registers_.data() + argument, Host(r.base + 4 * at), 4 * size_t(count));
        MarkDirty(argument, count);
        r.offset += count;
        r.remaining -= count;
        return true;
      }
      for (uint32_t i = 0; i < count; ++i) SetRegister(argument + i, NextRaw(r));
      return true;
    }
    case record::kDraw: {
      if (r.offset >= end) return true;
      DrawCall draw = StartDraw(NextRaw(r));
      if (draw.source == DrawSource::kDma) {
        if (end - r.offset < 2) return true;
        const uint32_t base = NextRaw(r), size = NextRaw(r);
        SetDrawIndices(draw, base, size);
      } else if (draw.source != DrawSource::kAuto) {
        return true;
      }
      SubmitDraw(draw);
      return true;
    }
    case record::kBins: {
      if (r.offset >= end || argument > 3) return true;
      const uint64_t value = NextRaw(r);
      uint64_t& bins = argument < 2 ? bin_mask_ : bin_select_;
      bins = (argument & 1) ? (bins & 0xFFFFFFFFull) | value << 32 : (bins & 0xFFFFFFFF00000000ull) | value;
      return true;
    }
    case record::kEvent: {
      if (argument != pm4::EVENT_WRITE && argument != pm4::EVENT_WRITE_SHD && argument != pm4::EVENT_WRITE_EXT &&
          argument != pm4::EVENT_WRITE_ZPD)
        return true;
      uint32_t w[3] = {}, n = 0;
      while (n < 3 && r.offset < end) w[n++] = NextRaw(r);
      Event(argument, w, n);
      return true;
    }
    case record::kShader: {
      // The microcode as in memory, gathered when it wraps around the ring's end (as IM_LOAD_IMMEDIATE's).
      const uint32_t dwords = end - r.offset, at = r.offset % r.capacity;
      if (argument > 1) return true;
      if (at + dwords <= r.capacity) {
        LoadShader(argument, r.base + 4 * at, dwords);
      } else {
        const uint32_t first = r.capacity - at;
        wrapped_shader_.resize(dwords);
        std::memcpy(wrapped_shader_.data(), Host(r.base + 4 * at), 4 * size_t(first));
        std::memcpy(wrapped_shader_.data() + first, Host(r.base), 4 * size_t(dwords - first));
        LoadShader(argument, r.base + 4 * at, dwords, wrapped_shader_.data());
      }
      r.remaining -= dwords;
      r.offset += dwords;
      return true;
    }
    case record::kInvalidate:
      return true;  // as INVALIDATE_STATE: nothing kept here to invalidate
    case record::kShaderLoad: {
      if (end - r.offset < 2) return true;
      const uint32_t address_type = NextRaw(r), start_size = NextRaw(r);
      if ((address_type & 3) <= 1) LoadShader(address_type & 3, address_type & ~3u, start_size & 0xFFFF);
      return true;
    }
    case record::kIndirect: {
      // As INDIRECT_BUFFER: the buffer run in place, PM4 and records alike.
      if (end - r.offset < 2) return true;
      const uint32_t address = NextRaw(r), dwords = NextRaw(r);
      RunIndirect(address, dwords, depth);
      return true;
    }
    case record::kInterrupt: {
      if (r.offset >= end) return true;
      const uint32_t cpus = NextRaw(r);
      for (uint32_t cpu = 0; cpu < 6; ++cpu) {
        if (cpus & (1u << cpu)) AfterDraws([this, cpu] { Interrupt(1, cpu); });
      }
      return true;
    }
    case record::kConstantLoad: {
      if (end - r.offset < 3) return true;
      const uint32_t address = NextRaw(r) & 0x3FFFFFFF, offset_type = NextRaw(r), dwords = NextRaw(r) & 0xFFF;
      LoadConstants((offset_type >> 16) & 0xFF, offset_type & 0x7FF, address, dwords);
      return true;
    }
    case record::kWait: {
      if (end - r.offset < 5) return true;
      uint32_t w[5];
      for (uint32_t& v : w) v = NextRaw(r);
      return Wait(w[0], w[1], w[2], w[3], w[4]);
    }
    default:
      return true;  // a kind this build does not know: skipped
  }
}

void CommandProcessor::SubmitDraw(DrawCall& draw) {
  // A visibility query that kills the pixels draws nothing.
  const uint32_t viz = reg(reg::PA_SC_VIZ_QUERY);
  if ((viz & 1) && (viz & 0x80)) return;
  // RB_MODECONTROL's EDRAM mode 6 is a copy (a resolve); every other mode is a draw the renderer judges.
  const uint32_t mode = reg(reg::RB_MODECONTROL) & 7;
  if (!renderer_) return;
  if (mode == 6) {
    renderer_->Copy(registers_.data());
    if (wait_until_idle_ || count_waits_) NoteCopy();
  } else {
    draw.edram_mode = mode;
    draw.vertex_shader = &shaders_[0];
    draw.pixel_shader = &shaders_[1];
    draw.registers = registers_.data();
    renderer_->Draw(draw);
  }
}

void CommandProcessor::ReturnMicrocode(uint32_t type) {
  if (!lent_[type]) return;
  std::swap(shaders_[type].microcode, lent_[type]->microcode);
  lent_[type] = nullptr;
}

void CommandProcessor::Show(uint32_t type, LoadedShader& known) {
  Shader& shader = shaders_[type];
  if (lent_[type] != &known) {
    ReturnMicrocode(type);
    if (lent_[type ^ 1] == &known) {
      shader.microcode = shaders_[type ^ 1].microcode;
    } else {
      std::swap(shader.microcode, known.microcode);
      lent_[type] = &known;
    }
  }
  shader.hash = known.hash;
}

void CommandProcessor::LoadShader(uint32_t type, uint32_t address, uint32_t dwords, const uint32_t* words) {
  if (type > 1) return;
  if (!words && uint64_t(address & 0x1FFFFFFF) + 4 * uint64_t(dwords) > physical_bytes_) {
    ++declined_shader_loads_;
    return;
  }
  Shader& shader = shaders_[type];
  shader.type = type;
  shader.address = address & 0x1FFFFFFF;
  const uint32_t* guest = words ? words : reinterpret_cast<const uint32_t*>(Host(shader.address));
  const uint64_t key = uint64_t(shader.address) << 16 | dwords;
  KnownSlot& slot = known_slots_[(key * 0x9E3779B97F4A7C15ull) >> (64 - kKnownSlotsLog2)];
  if (slot.key != key) {
    if (loaded_shaders_.size() > 4096) {  // immediate loads land all over the ring
      lent_[0] = lent_[1] = nullptr;  // each slot keeps the microcode it holds
      loaded_shaders_.clear();
      known_slots_.fill({});
    }
    slot = {key, &loaded_shaders_[key]};
  }
  LoadedShader& known = *slot.shader;
  if (known.raw.size() == dwords && SameWords(known.raw.data(), guest, dwords)) {
    // The same shader loaded before (most loads): its microcode moved into the slot, nothing copied.
    Show(type, known);
  } else {
    ReturnMicrocode(type);
    if (lent_[type ^ 1] == &known) lent_[type ^ 1] = nullptr;  // the other slot keeps the old microcode as its own
    known.microcode.resize(dwords);
    SwapWords(known.microcode.data(), guest, dwords);
    CountSwapped(g_swapped.shaders, 4 * uint64_t(dwords));
    known.hash = Fnv1a(known.microcode);
    known.raw.assign(guest, guest + dwords);
    Show(type, known);
  }
  if (renderer_) renderer_->ShaderLoaded(shader);
}

void CommandProcessor::Restore(const uint32_t* registers, uint32_t count) {
  for (uint32_t i = 0; i < count && i < reg::kRegisterCount; ++i) {
    std::atomic_ref<uint32_t>(registers_[i]).store(registers[i], std::memory_order_release);
  }
  MarkDirty(0, reg::kRegisterCount);
  ring_base_ = reg(reg::CP_RB_BASE) & 0x1FFFFFFF;
  // A pending coherency request was the CPU's: done by now.
  std::atomic_ref<uint32_t>(registers_[reg::COHER_STATUS_HOST]).store(0, std::memory_order_release);
}

void CommandProcessor::RestoreShader(uint32_t type, std::vector<uint32_t> microcode) {
  if (type > 1 || microcode.empty()) return;
  ReturnMicrocode(type);
  Shader& shader = shaders_[type];
  shader.type = type;
  shader.address = 0;
  shader.microcode = std::move(microcode);
  shader.hash = Fnv1a(shader.microcode);
  if (renderer_) renderer_->ShaderLoaded(shader);
}

bool CommandProcessor::Replay(uint32_t ring_base, uint32_t ring_dwords, uint32_t read, uint32_t write) {
  ring_base_ = ring_base & 0x1FFFFFFF;
  ring_dwords_ = ring_dwords;
  read_index_ = read;
  write_index_ = write;
  write_back_ = 0;  // the CPU is not there to read it
  replaying_ = true;
  const bool ok = Execute();
  replaying_ = false;
  return ok;
}

void CommandProcessor::Start() {
  Stop();
  stopping_ = false;
  worker_ = std::thread([this] {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
      const auto ready = [this] { return stopping_ || write_index_ != read_index_ || DirectAt(read_index_); };
      if (!ready()) {
        sys::WaitLane* waits = sys::MyWaits();
        if (waits) sys::g_wait_lanes.SetProcessor(sys::MyWaitLane());
        if (waits && !waits->Begin(sys::WaitCause::kIdle, sys::WaitClock())) waits = nullptr;
        kicked_.wait(lock, ready);
        if (waits) waits->End(sys::WaitClock(), sys::g_wait_lanes.kicker());
      }
      if (stopping_) break;
      lock.unlock();
      Execute();
      lock.lock();
    }
  });
}

void CommandProcessor::Stop() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
  }
  kicked_.notify_all();
  NotifyProgress();
  if (worker_.joinable()) worker_.join();
  stopping_ = false;
}

}  // namespace any360::gfx
