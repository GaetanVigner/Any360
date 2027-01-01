#include "any360/gfx/async_renderer.h"

#include <bit>
#include <chrono>
#include <cstring>

#include "any360/sys/wait_lanes.h"

namespace any360::gfx {

namespace {
constexpr uint32_t kBlockWords = CommandProcessor::kBlockRegisters;
constexpr uint32_t kBlocks = CommandProcessor::kDirtyWords * 64;
constexpr uint32_t Align8(uint32_t bytes) { return (bytes + 7) & ~7u; }

// A draw's command: this, then the register runs written since the last call (register_bytes of them, as kRegisters
// carries them), then the immediate indices.
struct DrawPayload {
  uint32_t register_bytes, primitive_type, index_count, source, index_32, major_mode_explicit, edram_mode, index_base,
      index_bytes, index_endian, immediate_count, unused;
  const Shader* vertex_shader;
  const Shader* pixel_shader;
};
}  // namespace

AsyncRenderer::AsyncRenderer(CommandProcessor& cp, Renderer& target, size_t queue_bytes)
    : cp_(cp), target_(target), queue_((queue_bytes + 7) & ~size_t(7)), shadow_(size_t(kBlocks) * kBlockWords) {
  // The worker starts from the register file as it is now.
  std::memcpy(shadow_.data(), cp_.registers(), reg::kRegisterCount * 4);
  uint64_t taken[CommandProcessor::kDirtyWords];
  cp_.TakeDirtyBlocks(taken);
  worker_ = std::thread([this] { Run(); });
}

AsyncRenderer::~AsyncRenderer() {
  Announce();
  stopping_ = true;
  {
    std::lock_guard lock(mutex_);
  }
  work_.notify_all();
  if (worker_.joinable()) worker_.join();
}

void AsyncRenderer::Drain() {
  Announce();
  WaitConsumed(produced_);
}

void AsyncRenderer::WaitConsumed(size_t target) {
  for (uint32_t spins = 0; spins < 256; ++spins) {
    if ((consumed_seen_ = consumed_.load(std::memory_order_acquire)) >= target) return;
    std::this_thread::yield();
  }
  // The worker frees room only from what it was told about.
  Announce();
  std::unique_lock lock(mutex_);
  room_wanted_.store(target, std::memory_order_seq_cst);
  // Woken by the worker once it is done with `target` bytes (WakeProducer); the timeout only bounds a missed wake.
  while ((consumed_seen_ = consumed_.load(std::memory_order_seq_cst)) < target) {
    room_.wait_for(lock, std::chrono::milliseconds(2));
  }
  room_wanted_.store(0, std::memory_order_relaxed);
}

void AsyncRenderer::WakeProducer() {
  {
    std::lock_guard lock(mutex_);
  }
  room_.notify_one();
}

uint8_t* AsyncRenderer::Reserve(uint32_t bytes) {
  const size_t size = queue_.size();
  auto wait_for_room = [&](size_t need) {
    if (produced_ + need - consumed_seen_ <= size) return;  // room, without reading the worker's line
    WaitConsumed(produced_ + need - size);
  };
  // A command never wraps: the rest of the queue is skipped with a wrap marker when it does not fit.
  const size_t at = write_ % size;
  if (size - at < bytes) {
    wait_for_room(size - at);
    Publish(queue_.data() + at, Op::kWrap, uint32_t(size - at - sizeof(Header)));
  }
  wait_for_room(bytes);
  return queue_.data() + write_ % size;
}

void AsyncRenderer::Publish(uint8_t* at, Op op, uint32_t payload_bytes) {
  const Header header{op, payload_bytes};
  std::memcpy(at, &header, sizeof(header));
  const uint32_t bytes = Align8(uint32_t(sizeof(Header)) + payload_bytes);
  write_ += bytes;
  produced_ += bytes;
  // Draws and their registers are announced to the worker a few kilobytes at a time (each announcement moves the
  // line the worker watches between the two threads); every other call, a sleeping worker and Drain announce at once.
  if ((op == Op::kDraw || op == Op::kRegisters) && produced_ - announced_ < kAnnounceBytes &&
      !worker_waiting_.load(std::memory_order_relaxed)) {
    return;
  }
  Announce();
}

void AsyncRenderer::Announce() {
  if (announced_ == produced_) return;
  announced_ = produced_;
  // A plain release store (a full barrier at every call stalls this thread on its pending stores): the worker going
  // to sleep just then may miss it, and then looks again within a millisecond (the next call wakes it anyway).
  published_.store(produced_, std::memory_order_release);
  // Wake the worker only when it sleeps (it checks again under the lock before sleeping).
  if (worker_waiting_.load(std::memory_order_relaxed)) {
    std::lock_guard lock(mutex_);
    work_.notify_one();
  }
}

uint32_t AsyncRenderer::CollectRuns() {
  uint64_t dirty[CommandProcessor::kDirtyWords];
  const uint64_t words = cp_.TakeDirtyBlocks(dirty);
  run_count_ = 0;
  if (!words) return 0;
  // Runs of consecutive written blocks, found by set bits (most draws write a few blocks).
  uint32_t (&runs)[kBlocks][2] = runs_;
  uint32_t run_count = 0, payload = 0;
  for (uint64_t word_bits = words; word_bits; word_bits &= word_bits - 1) {
    const uint32_t w = uint32_t(std::countr_zero(word_bits));
    for (uint64_t bits = dirty[w]; bits;) {
      const uint32_t first = std::countr_zero(bits);
      const uint32_t length = std::countr_one(bits >> first);  // < 64 ones from first, or to the word's end
      const uint32_t block = 64 * w + first;
      if (run_count && runs[run_count - 1][0] + runs[run_count - 1][1] == block) {
        runs[run_count - 1][1] += length;  // continues a run from the previous word
      } else {
        runs[run_count][0] = block, runs[run_count][1] = length, ++run_count;
      }
      payload += length * kBlockWords * 4;
      bits = first + length >= 64 ? 0 : bits & ~(((uint64_t(1) << length) - 1) << first);
    }
  }
  run_count_ = run_count;
  return run_count ? payload + 8 * run_count : 0;
}

uint8_t* AsyncRenderer::WriteRuns(uint8_t* out) const {
  const uint32_t (&runs)[kBlocks][2] = runs_;
  const uint32_t* registers = cp_.registers();
  for (uint32_t r = 0; r < run_count_; ++r) {
    std::memcpy(out, runs[r], 8);
    out += 8;
    // The file's last block runs past its end: what is beyond stays zero.
    const uint32_t first = runs[r][0] * kBlockWords, words = runs[r][1] * kBlockWords;
    const uint32_t copied = first >= reg::kRegisterCount ? 0 : std::min(words, reg::kRegisterCount - first);
    if (copied == words && words <= 4 * kBlockWords) {
      for (uint32_t b = 0; b < words; b += kBlockWords) std::memcpy(out + 4 * b, registers + first + b, 4 * kBlockWords);
    } else {
      std::memcpy(out, registers + first, size_t(copied) * 4);
      if (copied < words) std::memset(out + size_t(copied) * 4, 0, size_t(words - copied) * 4);
    }
    out += size_t(words) * 4;
  }
  return out;
}

void AsyncRenderer::SendRegisters() {
  const uint32_t payload = CollectRuns();
  if (!payload) return;
  uint8_t* at = Reserve(Align8(uint32_t(sizeof(Header)) + payload));
  WriteRuns(at + sizeof(Header));
  Publish(at, Op::kRegisters, payload);
}

void AsyncRenderer::ApplyRuns(const uint8_t* payload, uint32_t bytes) {
  for (const uint8_t* p = payload; p < payload + bytes;) {
    uint32_t run[2];
    std::memcpy(run, p, 8);
    const size_t words = size_t(run[1]) * kBlockWords;
    std::memcpy(shadow_.data() + size_t(run[0]) * kBlockWords, p + 8, words * 4);
    p += 8 + words * 4;
  }
}

const Shader* AsyncRenderer::Stable(const Shader* shader) {
  if (!shader) return nullptr;
  const uint64_t key = shader->hash ^ (uint64_t(shader->type & 1) << 63);
  RecentShader& recent = recent_shaders_[(key * 0x9E3779B97F4A7C15ull) >> (64 - kRecentShadersLog2)];
  if (recent.shader && recent.key == key) return recent.shader;
  auto& slot = shaders_[key];
  if (!slot) slot = std::make_unique<Shader>(*shader);
  recent = {key, slot.get()};
  return slot.get();
}

void AsyncRenderer::ShaderLoaded(const Shader& shader) {
  // Kept (a load per draw is common, mostly the same shaders): the target gets each with the draws that use it.
  Stable(&shader);
}

const Shader* AsyncRenderer::StableLast(const Shader* shader, LastShader& last) {
  if (!shader) return nullptr;
  if (shader->hash == last.hash && shader->type == last.type && last.stable) return last.stable;
  last = {shader->hash, shader->type, Stable(shader)};
  return last.stable;
}

void AsyncRenderer::Draw(const DrawCall& draw) {
  // One command: the register blocks written since the last call, then the draw.
  const uint32_t register_bytes = CollectRuns();
  const DrawPayload p{register_bytes, draw.primitive_type, draw.index_count, uint32_t(draw.source), draw.index_32,
                      draw.major_mode_explicit, draw.edram_mode, draw.index_base, draw.index_bytes,
                      uint32_t(draw.index_endian), uint32_t(draw.immediate.size()), 0,
                      StableLast(draw.vertex_shader, last_shaders_[0]), StableLast(draw.pixel_shader, last_shaders_[1])};
  const uint32_t payload = uint32_t(register_bytes + sizeof(p) + draw.immediate.size() * 4);
  uint8_t* at = Reserve(Align8(uint32_t(sizeof(Header)) + payload));
  uint8_t* out = at + sizeof(Header);
  std::memcpy(out, &p, sizeof(p));
  out += sizeof(p);
  if (register_bytes) out = WriteRuns(out);
  if (!draw.immediate.empty()) std::memcpy(out, draw.immediate.data(), draw.immediate.size() * 4);
  Publish(at, Op::kDraw, payload);
}

void AsyncRenderer::Copy(const uint32_t*) {
  SendRegisters();
  Publish(Reserve(sizeof(Header)), Op::kCopy, 0);
}

void AsyncRenderer::Swap(uint32_t frontbuffer, uint32_t width, uint32_t height, const uint32_t*) {
  SendRegisters();
  const uint32_t p[3] = {frontbuffer, width, height};
  uint8_t* at = Reserve(Align8(sizeof(Header) + sizeof(p)));
  std::memcpy(at + sizeof(Header), p, sizeof(p));
  Publish(at, Op::kSwap, sizeof(p));
}

void AsyncRenderer::Flush() { Publish(Reserve(sizeof(Header)), Op::kFlush, 0); }

void AsyncRenderer::WaitUntilSeen(uint32_t value) {
  const uint32_t p[2] = {value, 0};
  uint8_t* at = Reserve(Align8(sizeof(Header) + sizeof(p)));
  std::memcpy(at + sizeof(Header), p, sizeof(p));
  Publish(at, Op::kWaitUntilSeen, sizeof(p));
}

void AsyncRenderer::SignalSeen(Signal signal, bool after_draws) {
  const uint32_t p[2] = {uint32_t(signal), uint32_t(after_draws)};
  uint8_t* at = Reserve(Align8(sizeof(Header) + sizeof(p)));
  std::memcpy(at + sizeof(Header), p, sizeof(p));
  Publish(at, Op::kSignalSeen, sizeof(p));
}

void AsyncRenderer::WhenDone(std::function<void()> action) {
  auto* held = new std::function<void()>(std::move(action));
  uint8_t* at = Reserve(Align8(sizeof(Header) + sizeof(held)));
  std::memcpy(at + sizeof(Header), &held, sizeof(held));
  Publish(at, Op::kWhenDone, sizeof(held));
}

void AsyncRenderer::WhenCopied(std::function<void()> action, bool after_draws) {
  auto* held = new std::function<void()>(std::move(action));
  const uint64_t after = after_draws;
  uint8_t* at = Reserve(Align8(sizeof(Header) + sizeof(held) + sizeof(after)));
  std::memcpy(at + sizeof(Header), &held, sizeof(held));
  std::memcpy(at + sizeof(Header) + sizeof(held), &after, sizeof(after));
  Publish(at, Op::kWhenCopied, sizeof(held) + sizeof(after));
}

void AsyncRenderer::SignalGiven(Signal signal, bool held) {
  const uint32_t p[2] = {uint32_t(signal), uint32_t(held)};
  uint8_t* at = Reserve(Align8(sizeof(Header) + sizeof(p)));
  std::memcpy(at + sizeof(Header), p, sizeof(p));
  Publish(at, Op::kSignal, sizeof(p));
}

void AsyncRenderer::Invalidate(uint32_t base, uint32_t size) {
  const uint32_t p[2] = {base, size};
  uint8_t* at = Reserve(Align8(sizeof(Header) + sizeof(p)));
  std::memcpy(at + sizeof(Header), p, sizeof(p));
  Publish(at, Op::kInvalidate, sizeof(p));
}

void AsyncRenderer::CpuWritesVisible(uint64_t mark) {
  if (mark <= cpu_mark_sent_) return;
  cpu_mark_sent_ = mark;
  uint8_t* at = Reserve(Align8(sizeof(Header) + sizeof(mark)));
  std::memcpy(at + sizeof(Header), &mark, sizeof(mark));
  Publish(at, Op::kCpuWritesVisible, sizeof(mark));
}

void AsyncRenderer::OcclusionQuery(bool end, uint32_t address) {
  SendRegisters();
  const uint32_t p[2] = {uint32_t(end), address};
  uint8_t* at = Reserve(Align8(sizeof(Header) + sizeof(p)));
  std::memcpy(at + sizeof(Header), p, sizeof(p));
  Publish(at, Op::kQuery, sizeof(p));
}

void AsyncRenderer::GammaRamp(const uint32_t* table, const uint32_t* pwl) {
  const uint32_t payload = (256 + 128 * 3) * 4;
  uint8_t* at = Reserve(Align8(sizeof(Header) + payload));
  std::memcpy(at + sizeof(Header), table, 256 * 4);
  std::memcpy(at + sizeof(Header) + 256 * 4, pwl, 128 * 3 * 4);
  Publish(at, Op::kGammaRamp, payload);
}

void AsyncRenderer::Run() {
  const size_t size = queue_.size();
  size_t position = 0;
  std::chrono::steady_clock::time_point idle_since{};
  for (;;) {
    if (published_.load(std::memory_order_acquire) == position) {
      // Nothing queued: a short spin (the next call usually follows soon), then sleep until published.
      bool ready = false;
      const uint32_t spin_limit = spin_.load(std::memory_order_relaxed) ? 2000 : 0;
      for (uint32_t spins = 0; spins < spin_limit && !ready; ++spins) {
        ready = published_.load(std::memory_order_acquire) != position;
        if (!ready) std::this_thread::yield();
      }
      if (!ready) {
        std::unique_lock lock(mutex_);
        worker_waiting_.store(true, std::memory_order_seq_cst);
        while (!work_.wait_for(lock, std::chrono::milliseconds(1),
                               [&] { return published_.load(std::memory_order_seq_cst) != position || stopping_; })) {
        }
        worker_waiting_.store(false, std::memory_order_seq_cst);
      }
      if (published_.load(std::memory_order_acquire) == position) {
        if (stopping_) return;
        continue;
      }
    }
    // Everything published, at once.
    const auto start = std::chrono::steady_clock::now();
    if (sys::WaitLane* waits = sys::MyWaits(); waits && idle_since.time_since_epoch().count()) {
      waits->Add(sys::WaitCause::kIdle, sys::WaitClock(idle_since), sys::WaitClock(start));
    }
    for (const size_t end = published_.load(std::memory_order_acquire); position != end;) {
      Header header;
      const uint8_t* at = queue_.data() + position % size;
      std::memcpy(&header, at, sizeof(header));
      Execute(header.op, at + sizeof(Header), header.bytes);
      position += Align8(uint32_t(sizeof(Header)) + header.bytes);
      consumed_.store(position, std::memory_order_release);
      const size_t wanted = room_wanted_.load(std::memory_order_relaxed);
      if (wanted && position >= wanted) WakeProducer();
    }
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (room_wanted_.load(std::memory_order_relaxed)) WakeProducer();
    idle_since = std::chrono::steady_clock::now();
    busy_ns_.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(idle_since - start).count()),
                       std::memory_order_relaxed);
  }
}

void AsyncRenderer::Execute(Op op, const uint8_t* payload, uint32_t bytes) {
  switch (op) {
    case Op::kWrap:
      break;
    case Op::kRegisters:
      ApplyRuns(payload, bytes);
      break;
    case Op::kShaderLoaded: {
      const Shader* shader;
      std::memcpy(&shader, payload, sizeof(shader));
      target_.ShaderLoaded(*shader);
      break;
    }
    case Op::kDraw: {
      DrawPayload p;
      std::memcpy(&p, payload, sizeof(p));
      payload += sizeof(p);
      if (p.register_bytes) ApplyRuns(payload, p.register_bytes);
      payload += p.register_bytes;
      DrawCall draw;
      draw.primitive_type = p.primitive_type;
      draw.index_count = p.index_count;
      draw.source = DrawSource(p.source);
      draw.index_32 = p.index_32;
      draw.major_mode_explicit = p.major_mode_explicit;
      draw.edram_mode = p.edram_mode;
      draw.index_base = p.index_base;
      draw.index_bytes = p.index_bytes;
      draw.index_endian = Endian(p.index_endian);
      draw.immediate = {reinterpret_cast<const uint32_t*>(payload), p.immediate_count};
      draw.vertex_shader = p.vertex_shader;
      draw.pixel_shader = p.pixel_shader;
      draw.registers = shadow_.data();
      target_.Draw(draw);
      break;
    }
    case Op::kCopy:
      target_.Copy(shadow_.data());
      break;
    case Op::kSwap: {
      uint32_t p[3];
      std::memcpy(p, payload, sizeof(p));
      target_.Swap(p[0], p[1], p[2], shadow_.data());
      break;
    }
    case Op::kFlush:
      target_.Flush();
      break;
    case Op::kWaitUntilSeen:
    case Op::kSignalSeen: {
      uint32_t p[2];
      std::memcpy(p, payload, sizeof(p));
      if (op == Op::kWaitUntilSeen) {
        target_.WaitUntilSeen(p[0]);
      } else {
        target_.SignalSeen(Signal(p[0]), p[1] != 0);
      }
      break;
    }
    case Op::kWhenDone: {
      std::function<void()>* held;
      std::memcpy(&held, payload, sizeof(held));
      target_.WhenDone(std::move(*held));
      delete held;
      break;
    }
    case Op::kWhenCopied: {
      std::function<void()>* held;
      std::memcpy(&held, payload, sizeof(held));
      uint64_t after;
      std::memcpy(&after, payload + sizeof(held), sizeof(after));
      target_.WhenCopied(std::move(*held), after != 0);
      delete held;
      break;
    }
    case Op::kSignal: {
      uint32_t p[2];
      std::memcpy(p, payload, sizeof(p));
      target_.SignalGiven(Signal(p[0]), p[1] != 0);
      break;
    }
    case Op::kInvalidate: {
      uint32_t p[2];
      std::memcpy(p, payload, sizeof(p));
      target_.Invalidate(p[0], p[1]);
      break;
    }
    case Op::kCpuWritesVisible: {
      uint64_t mark;
      std::memcpy(&mark, payload, sizeof(mark));
      target_.CpuWritesVisible(mark);
      break;
    }
    case Op::kGammaRamp: {
      const uint32_t* words = reinterpret_cast<const uint32_t*>(payload);
      target_.GammaRamp(words, words + 256);
      break;
    }
    case Op::kQuery: {
      uint32_t p[2];
      std::memcpy(p, payload, sizeof(p));
      target_.OcclusionQuery(p[0] != 0, p[1]);
      break;
    }
  }
}

}  // namespace any360::gfx
