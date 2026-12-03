#include "xma_voices.h"

#include <chrono>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>
#include <random>

namespace any360::bench {

namespace {

constexpr double kRate = 48000.0;
constexpr uint32_t kRateId = 3;
constexpr uint32_t kFrameSamples = 256, kBlockBytes = 256, kBlockSamples = kBlockBytes / 2;
constexpr uint32_t kBlocksAFrame = kFrameSamples / kBlockSamples;
constexpr uint32_t kInitStride = 0x40;  // XMA_CONTEXT_INIT is 0x38 bytes
constexpr uint32_t kStreamingClips = 4, kLoopClips = 4;

float BeFloat(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return std::bit_cast<float>(std::byteswap(v));
}
void StoreBeFloat(uint8_t* p, float f) {
  const uint32_t v = std::byteswap(std::bit_cast<uint32_t>(f));
  std::memcpy(p, &v, 4);
}

std::vector<float> CityClip(XmaVoices::CityMix mix, size_t samples) {
  std::vector<float> out(samples);
  uint8_t frame[6 * kFrameSamples * 4];
  for (size_t first = 0; first < samples; first += kFrameSamples) {
    mix(first, frame);
    for (uint32_t j = 0; j < kFrameSamples && first + j < samples; ++j) out[first + j] = BeFloat(frame + 4 * j);
  }
  return out;
}

std::vector<float> NoiseBursts(size_t samples) {
  std::mt19937 rng(0x58A2);
  std::vector<float> out(samples);
  for (size_t i = 0; i < samples; ++i) {
    const float white = float(rng() >> 8) / float(1u << 23) - 1.0f;
    out[i] = 0.5f * white * std::exp(-float(i % 7200) / 1200.0f);
  }
  return out;
}

std::vector<float> Chirp(size_t samples, double from, double to) {
  std::vector<float> out(samples);
  double phase = 0;
  for (size_t i = 0; i < samples; ++i) {
    phase += 2 * std::numbers::pi * (from + (to - from) * double(i) / double(samples)) / kRate;
    out[i] = float(0.4 * std::sin(phase));
  }
  return out;
}

std::vector<float> Pluck(size_t samples, double hz) {
  std::vector<float> out(samples);
  for (size_t i = 0; i < samples; ++i) {
    const double t = double(i) / kRate, decay = std::exp(-3.0 * t);
    double v = 0;
    for (int h = 1; h <= 6; ++h) v += std::sin(2 * std::numbers::pi * hz * h * t) / h;
    out[i] = float(0.3 * decay * v);
  }
  return out;
}

// A loop clip: `loop_frames` frames that repeat exactly (whole periods of its tone and its tremolo), plus a frame
// either side for the transform's overlap.
std::vector<float> LoopTone(uint32_t loop_frames, uint32_t cycles, uint32_t tremolo_cycles) {
  const size_t samples = size_t(loop_frames + 1) * kXmaFrameSamples;
  const double length = double(loop_frames) * kXmaFrameSamples;
  std::vector<float> out(samples);
  for (size_t i = 0; i < samples; ++i) {
    const double x = double(i) / length;
    const double tremolo = 0.7 + 0.3 * std::sin(2 * std::numbers::pi * tremolo_cycles * x);
    out[i] = float(0.35 * tremolo * std::sin(2 * std::numbers::pi * cycles * x));
  }
  return out;
}

}  // namespace

const char* const XmaVoices::kImportNames[kImportCount] = {
    "XMACreateContext", "XMAReleaseContext", "XMAInitializeContext", "XMASetInputBuffer0", "XMASetInputBuffer1",
    "XMASetInputBuffer0Valid", "XMASetInputBuffer1Valid", "XMAIsInputBuffer0Valid", "XMAIsInputBuffer1Valid",
    "XMAEnableContext", "XMADisableContext", "XMAGetOutputBufferReadOffset", "XMAGetOutputBufferWriteOffset",
    "XMASetOutputBufferReadOffset", "XMAIsOutputBufferValid", "XMASetOutputBufferValid", "XMASetLoopData"};

bool XmaVoices::Setup(sys::Guest g, const Call& call, const Allocate& allocate, CityMix city_mix) {
  clips_.clear(), voices_.clear(), stats_ = {};
  clips_.resize(kStreamingClips + kLoopClips);
  clips_[0].pcm = CityClip(city_mix, 48000);
  clips_[1].pcm = NoiseBursts(28800);
  clips_[2].pcm = Chirp(19200, 200.0, 2400.0);
  clips_[3].pcm = Pluck(38400, 196.0);
  const uint32_t loops[kLoopClips][3] = {{8, 75, 1}, {12, 160, 2}, {16, 140, 1}, {24, 330, 3}};
  for (uint32_t i = 0; i < kLoopClips; ++i) {
    clips_[kStreamingClips + i].pcm = LoopTone(loops[i][0], loops[i][1], loops[i][2]);
    clips_[kStreamingClips + i].loop = true;
  }
  uint32_t packet_bytes = 0;
  for (Clip& c : clips_) {
    c.stream = EncodeXma(c.pcm.data(), c.pcm.size(), {kRateId, 72});
    packet_bytes += uint32_t(c.stream.packets.size());
  }

  // Guest memory: the clips' packets, the voices' output rings and streaming buffers, the init blocks.
  const uint32_t streaming_bytes = kXmaStreamingVoices * 2 * kXmaStreamPackets * kXmaPacketBytes;
  const uint32_t ring_bytes = kXmaVoices * kXmaOutputBlocks * kBlockBytes;
  const uint32_t packets = allocate(packet_bytes), streaming = allocate(streaming_bytes), rings = allocate(ring_bytes),
                 blocks = allocate(kXmaVoices * kInitStride + 4);
  if (!packets || !streaming || !rings || !blocks) return false;
  uint32_t at = packets;
  for (Clip& c : clips_) {
    c.packets = at;
    std::memcpy(g.host(at), c.stream.packets.data(), c.stream.packets.size());
    at += uint32_t(c.stream.packets.size());
  }
  std::memset(g.host(rings), 0, ring_bytes);
  std::memset(g.host(streaming), 0, streaming_bytes);
  std::memset(g.host(blocks), 0, kXmaVoices * kInitStride + 4);
  const uint32_t context_out = blocks + kXmaVoices * kInitStride;

  voices_.resize(kXmaVoices);
  for (uint32_t i = 0; i < kXmaVoices; ++i) {
    Voice& v = voices_[i];
    const bool streaming_voice = i < kXmaStreamingVoices;
    v.clip = streaming_voice ? i % kStreamingClips : kStreamingClips + i % kLoopClips;
    const Clip& c = clips_[v.clip];
    v.gain = streaming_voice ? 0.05f : 0.035f;
    const float pan = float(i % 8) / 7.0f;
    v.left = 1.0f - pan, v.right = pan;
    v.output = rings + i * kXmaOutputBlocks * kBlockBytes;
    v.init = blocks + i * kInitStride;
    if (call(kXMACreateContext, {context_out}) != 0) return false;
    v.context = g.Load32(context_out);
    if (!v.context) return false;
    const uint32_t clip_packets = c.stream.packet_count();
    if (streaming_voice) {
      v.buffers[0] = streaming + (2 * i) * kXmaStreamPackets * kXmaPacketBytes;
      v.buffers[1] = v.buffers[0] + kXmaStreamPackets * kXmaPacketBytes;
      v.first_packet = v.next_packet = (i / kStreamingClips * 3) % clip_packets;
    }
    // XMA_CONTEXT_INIT: input buffers and packet counts, read offset, output buffer and blocks, work buffer, subframes
    // decoded a kick, channels, rate, then XMA_LOOP_DATA (start, end, count, subframe end, subframe skip).
    const uint32_t b = v.init;
    g.Store32(b + 0x00, streaming_voice ? v.buffers[0] : c.packets);
    g.Store32(b + 0x04, streaming_voice ? kXmaStreamPackets : clip_packets);
    g.Store32(b + 0x08, streaming_voice ? v.buffers[1] : 0);
    g.Store32(b + 0x0C, streaming_voice ? kXmaStreamPackets : 0);
    g.Store32(b + 0x10, kXmaPacketHeaderBits);
    g.Store32(b + 0x14, v.output);
    g.Store32(b + 0x18, kXmaOutputBlocks);
    g.Store32(b + 0x1C, 0);
    g.Store32(b + 0x20, kXmaSubframeDecodeCount);
    g.Store32(b + 0x24, 0);
    g.Store32(b + 0x28, kRateId);
    if (c.loop) {
      const size_t frames = c.stream.frame_offsets.size();
      g.Store32(b + 0x2C, c.stream.frame_offsets[1]);
      g.Store32(b + 0x30, c.stream.frame_offsets[frames - 2]);
      g.Store8(b + 0x34, 255);  // forever
      g.Store8(b + 0x35, 3);    // the loop's last frame whole
      g.Store8(b + 0x36, 0);
    }
    if (call(kXMAInitializeContext, {v.context, b}) != 0) return false;
    if (c.loop) call(kXMASetLoopData, {v.context, b + 0x2C});
    if (streaming_voice) {
      Refill(g, call, v, 0);
      Refill(g, call, v, 1);
    } else {
      call(kXMASetInputBuffer0Valid, {v.context});
    }
    call(kXMASetOutputBufferValid, {v.context});
  }
  return true;
}

void XmaVoices::Refill(sys::Guest g, const Call& call, Voice& v, uint32_t buffer) {
  const Clip& c = clips_[v.clip];
  const uint32_t clip_packets = c.stream.packet_count();
  for (uint32_t p = 0; p < kXmaStreamPackets; ++p) {
    std::memcpy(g.host(v.buffers[buffer] + p * kXmaPacketBytes), g.host(c.packets + v.next_packet * kXmaPacketBytes),
                kXmaPacketBytes);
    v.next_packet = (v.next_packet + 1) % clip_packets;
  }
  call(buffer ? kXMASetInputBuffer1 : kXMASetInputBuffer0, {v.context, v.buffers[buffer], kXmaStreamPackets});
  call(buffer ? kXMASetInputBuffer1Valid : kXMASetInputBuffer0Valid, {v.context});
  ++stats_.refills;
}

void XmaVoices::Render(sys::Guest g, const Call& call, uint8_t* frame, std::vector<std::vector<float>>* per_voice) {
  float mix[6][kFrameSamples];
  for (uint32_t ch = 0; ch < 6; ++ch)
    for (uint32_t j = 0; j < kFrameSamples; ++j) mix[ch][j] = BeFloat(frame + 4 * (ch * kFrameSamples + j));
  if (per_voice) per_voice->resize(voices_.size());
  for (uint32_t i = 0; i < voices_.size(); ++i) {
    Voice& v = voices_[i];
    if (i < kXmaStreamingVoices) {
      for (uint32_t b = 0; b < 2; ++b)
        if (!call(b ? kXMAIsInputBuffer1Valid : kXMAIsInputBuffer0Valid, {v.context})) Refill(g, call, v, b);
    }
    const auto kick = std::chrono::steady_clock::now();
    call(kXMAEnableContext, {v.context});
    stats_.kick_ns += uint64_t((std::chrono::steady_clock::now() - kick).count());
    const uint32_t read = call(kXMAGetOutputBufferReadOffset, {v.context});
    const uint32_t write = call(kXMAGetOutputBufferWriteOffset, {v.context});
    uint32_t ready = (write + kXmaOutputBlocks - read) % kXmaOutputBlocks;
    if (ready == 0 && !call(kXMAIsOutputBufferValid, {v.context})) ready = kXmaOutputBlocks;  // full
    const uint32_t take = std::min(ready, kBlocksAFrame);
    if (take < kBlocksAFrame) ++stats_.short_reads;
    const auto mixing = std::chrono::steady_clock::now();
    for (uint32_t k = 0; k < take; ++k) {
      const uint8_t* block = g.host(v.output + ((read + k) % kXmaOutputBlocks) * kBlockBytes);
      for (uint32_t s = 0; s < kBlockSamples; ++s) {
        const float x = float(int16_t(uint16_t(block[2 * s] << 8 | block[2 * s + 1]))) / 32768.0f;
        const uint32_t j = k * kBlockSamples + s;
        const float y = x * v.gain;
        mix[0][j] += y * v.left, mix[1][j] += y * v.right;
        mix[2][j] += 0.5f * y, mix[4][j] += 0.25f * y * v.left, mix[5][j] += 0.25f * y * v.right;
        if (per_voice) (*per_voice)[i].push_back(x);
      }
    }
    stats_.mix_ns += uint64_t((std::chrono::steady_clock::now() - mixing).count());
    call(kXMASetOutputBufferReadOffset, {v.context, (read + take) % kXmaOutputBlocks});
    call(kXMASetOutputBufferValid, {v.context});
  }
  for (uint32_t ch = 0; ch < 6; ++ch)
    for (uint32_t j = 0; j < kFrameSamples; ++j) StoreBeFloat(frame + 4 * (ch * kFrameSamples + j), mix[ch][j]);
  ++stats_.frames;
}

void XmaVoices::Release(const Call& call) {
  for (Voice& v : voices_) {
    call(kXMADisableContext, {v.context});
    call(kXMAReleaseContext, {v.context});
    v.context = 0;
  }
}

}  // namespace any360::bench
