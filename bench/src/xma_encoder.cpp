#include "xma_encoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include "../../layer/sys/third_party/ffmpeg/libavcodec/wmaprodata.h"

namespace any360::bench {

namespace {

constexpr uint32_t kPacketDataBits = kXmaPacketBits - kXmaPacketHeaderBits;
constexpr uint32_t kFrameLengthBits = 15, kMinFrameStartRoom = kFrameLengthBits;
constexpr uint32_t kN = kXmaFrameSamples;  // coefficients a frame; the MDCT block is 2N samples
constexpr int32_t kBaseQuantStep = 90;     // 90 * bits_per_sample (16) >> 4
constexpr int32_t kMinQuantStep = kBaseQuantStep - 31, kMaxQuantStep = kBaseQuantStep + 30;
constexpr uint32_t kSfDeltaZero = 60;  // the scale factor code for "same as the previous band"
// The coefficients' scale: the decoder's inverse transform multiplies by -2 / N / 2^15.
constexpr double kCoefficientScale = -32768.0;

class BitWriter {
 public:
  void Put(uint32_t value, uint32_t bits) {
    for (uint32_t i = bits; i-- > 0;) PutBit((value >> i) & 1);
  }
  void PutBit(uint32_t bit) {
    if ((size_ & 7) == 0) bytes_.push_back(0);
    if (bit) bytes_.back() |= uint8_t(0x80 >> (size_ & 7));
    ++size_;
  }
  void Patch(uint32_t at, uint32_t value, uint32_t bits) {
    for (uint32_t i = 0; i < bits; ++i) {
      const uint32_t bit = (value >> (bits - 1 - i)) & 1, pos = at + i;
      uint8_t& byte = bytes_[pos >> 3];
      const uint8_t mask = uint8_t(0x80 >> (pos & 7));
      byte = bit ? uint8_t(byte | mask) : uint8_t(byte & ~mask);
    }
  }
  uint32_t size() const { return size_; }
  uint32_t Bit(uint32_t at) const { return (bytes_[at >> 3] >> (7 - (at & 7))) & 1; }
  void Clear() { bytes_.clear(), size_ = 0; }

 private:
  std::vector<uint8_t> bytes_;
  uint32_t size_ = 0;
};

// The WMA Pro tables turned around: a value pattern to its code index (-1: none).
struct Tables {
  std::array<int16_t, 1 << 16> vec4;
  std::array<int16_t, 256> vec2;
  std::array<double, 2 * kN> window;
  std::vector<double> cosines;  // [k * 2N + n]
  Tables() {
    vec4.fill(-1), vec2.fill(-1);
    for (int i = 0; i < HUFF_VEC4_SIZE - 1; ++i) vec4[symbol_to_vec4[i]] = int16_t(i);
    for (int i = 0; i < HUFF_VEC2_SIZE - 1; ++i) vec2[symbol_to_vec2[i]] = int16_t(i);
    for (uint32_t n = 0; n < 2 * kN; ++n) window[n] = std::sin((n + 0.5) * std::numbers::pi / (2 * kN));
    cosines.resize(size_t(kN) * 2 * kN);
    for (uint32_t k = 0; k < kN; ++k)
      for (uint32_t n = 0; n < 2 * kN; ++n)
        cosines[size_t(k) * 2 * kN + n] = std::cos(std::numbers::pi / kN * (n + 0.5 + kN / 2.0) * (k + 0.5));
  }
  static const Tables& Get() {
    static const Tables tables;
    return tables;
  }
};

// The scale factor bands of a full-length subframe, as the decoder derives them from the rate.
uint32_t BandCount(uint32_t rate_id) {
  static constexpr int kRates[4] = {24000, 32000, 44100, 48000};
  const int rate = kRates[std::min<uint32_t>(rate_id, 3)];
  int offsets[30] = {0};
  int band = 1;
  for (int x = 0; x < 28 && offsets[band - 1] < int(kN); ++x) {
    int offset = (int(kN) * 2 * critical_freq[x]) / rate + 2;
    offset &= ~3;
    if (offset > offsets[band - 1]) offsets[band++] = offset;
    if (offset >= int(kN)) break;
  }
  return uint32_t(band - 1);
}

void PutLargeValue(BitWriter& w, uint32_t v) {
  if (v < (1u << 8)) w.Put(0, 1), w.Put(v, 8);
  else if (v < (1u << 16)) w.Put(0b10, 2), w.Put(v, 16);
  else if (v < (1u << 24)) w.Put(0b110, 3), w.Put(v, 24);
  else w.Put(0b111, 3), w.Put(std::min<uint32_t>(v, (1u << 31) - 1), 31);
}

void PutVec1(BitWriter& w, uint32_t v) {
  constexpr uint32_t kEscape = HUFF_VEC1_SIZE - 1;
  const uint32_t code = std::min(v, kEscape);
  w.Put(vec1_huffcodes[code], vec1_huffbits[code]);
  if (code == kEscape) PutLargeValue(w, v - kEscape);
}

void PutCoefficients(BitWriter& w, const int32_t* q) {
  const Tables& t = Tables::Get();
  w.Put(0, 1);  // vlctable (only the run-level part uses it)
  for (uint32_t i = 0; i < kN; i += 4) {
    uint32_t mag[4];
    for (int j = 0; j < 4; ++j) mag[j] = uint32_t(std::abs(q[i + j]));
    int index = -1;
    if (mag[0] < 16 && mag[1] < 16 && mag[2] < 16 && mag[3] < 16)
      index = t.vec4[(mag[0] << 12) | (mag[1] << 8) | (mag[2] << 4) | mag[3]];
    if (index >= 0) {
      w.Put(vec4_huffcodes[index], vec4_huffbits[index]);
    } else {
      w.Put(vec4_huffcodes[HUFF_VEC4_SIZE - 1], vec4_huffbits[HUFF_VEC4_SIZE - 1]);
      for (int j = 0; j < 4; j += 2) {
        int pair = -1;
        if (mag[j] < 16 && mag[j + 1] < 16) pair = t.vec2[(mag[j] << 4) | mag[j + 1]];
        if (pair >= 0) {
          w.Put(vec2_huffcodes[pair], vec2_huffbits[pair]);
        } else {
          w.Put(vec2_huffcodes[HUFF_VEC2_SIZE - 1], vec2_huffbits[HUFF_VEC2_SIZE - 1]);
          PutVec1(w, mag[j]);
          PutVec1(w, mag[j + 1]);
        }
      }
    }
    for (int j = 0; j < 4; ++j)
      if (mag[j]) w.Put(q[i + j] < 0 ? 0 : 1, 1);
  }
}

// One frame without its trailer bit's final value: length, tile header, frame header, the subframe, the end bits.
void EncodeFrame(BitWriter& w, const double* coefficients, uint32_t bands, int32_t quant_step) {
  const double step = std::pow(10.0, quant_step / 20.0);
  int32_t q[kN];
  for (uint32_t k = 0; k < kN; ++k) {
    const double v = std::round(coefficients[k] / step);
    q[k] = int32_t(std::clamp(v, -2.0e9, 2.0e9));
  }
  w.Clear();
  w.Put(0, kFrameLengthBits);  // patched below
  w.Put(1, 1);                 // one tiling for every channel
  w.Put(0, 1);                 // a single subframe of the full length
  w.Put(0, 8);                 // drc gain
  w.Put(0, 1);                 // no start or end skip
  w.Put(0, 1);                 // no extended subframe header
  w.Put(0, 1);                 // the reserved bit
  w.Put(1, 1);                 // coefficients transmitted
  w.Put(1, 1);                 // the vector-coded count transmitted: all of them
  w.Put(kN / 4, 8);
  w.Put(uint32_t(quant_step - kBaseQuantStep) & 0x3F, 6);
  w.Put(0, 2);  // scale factor step 1
  for (uint32_t b = 0; b < bands; ++b) w.Put(scale_huffcodes[kSfDeltaZero], scale_huffbits[kSfDeltaZero]);
  PutCoefficients(w, q);
  w.Put(0, 1);  // the bit the decoder skips before the trailer
  w.Put(0, 1);  // the trailer: another frame in this packet (set when packed)
  w.Patch(0, w.size(), kFrameLengthBits);
}

class PacketWriter {
 public:
  explicit PacketWriter(XmaStream* stream) : stream_(stream) { NewPacket(); }

  // Places a frame, setting its trailer bit when the next frame will start in the same packet.
  void Place(BitWriter& frame, bool last) {
    if (kPacketDataBits - offset_ < kMinFrameStartRoom) NewPacket();
    if (!started_[packet_]) {
      started_[packet_] = true;
      first_[packet_] = offset_;
    }
    ++counts_[packet_];
    stream_->frame_offsets.push_back(packet_ * kXmaPacketBits + kXmaPacketHeaderBits + offset_);
    const uint32_t end_packet = packet_ + (offset_ + frame.size()) / kPacketDataBits;
    const uint32_t end_offset = (offset_ + frame.size()) % kPacketDataBits;
    const bool next_here = !last && end_packet == packet_ && kPacketDataBits - end_offset >= kMinFrameStartRoom;
    frame.Patch(frame.size() - 1, next_here ? 1 : 0, 1);
    for (uint32_t i = 0; i < frame.size(); ++i) PutBit(frame.Bit(i));
  }

  void Finish() {
    for (size_t p = 0; p < counts_.size(); ++p) {
      uint8_t* h = stream_->packets.data() + p * kXmaPacketBytes;
      const uint32_t offset = started_[p] ? first_[p] : 0x7FFF;
      h[0] = uint8_t((counts_[p] << 2) | ((offset >> 13) & 3));
      h[1] = uint8_t(offset >> 5);
      h[2] = uint8_t(((offset & 0x1F) << 3) | 1);
      h[3] = started_[p] ? 0 : 0xFF;
    }
  }

 private:
  void NewPacket() {
    if (!stream_->packets.empty() || packet_ != 0 || offset_ != 0) ++packet_;
    stream_->packets.resize(size_t(packet_ + 1) * kXmaPacketBytes, 0);
    counts_.push_back(0), first_.push_back(0), started_.push_back(false);
    offset_ = 0;
  }
  void PutBit(uint32_t bit) {
    if (offset_ == kPacketDataBits) NewPacket();
    if (bit) {
      const uint32_t at = kXmaPacketHeaderBits + offset_;
      stream_->packets[size_t(packet_) * kXmaPacketBytes + (at >> 3)] |= uint8_t(0x80 >> (at & 7));
    }
    ++offset_;
  }

  XmaStream* stream_;
  uint32_t packet_ = 0, offset_ = 0;
  std::vector<uint32_t> counts_, first_;
  std::vector<bool> started_;
};

}  // namespace

XmaStream EncodeXma(const float* pcm, size_t samples, const XmaEncodeOptions& options) {
  const Tables& t = Tables::Get();
  const uint32_t bands = BandCount(options.rate_id);
  const size_t frames = (samples + kN - 1) / kN + 1;
  XmaStream stream;
  stream.frame_offsets.reserve(frames);
  PacketWriter packets(&stream);
  std::vector<double> block(2 * kN);
  double coefficients[kN];
  BitWriter frame;
  for (size_t f = 0; f < frames; ++f) {
    for (uint32_t n = 0; n < 2 * kN; ++n) {
      const int64_t at = int64_t(f) * kN - kN + n;
      const double x = at >= 0 && size_t(at) < samples ? pcm[at] : 0.0;
      block[n] = x * t.window[n];
    }
    for (uint32_t k = 0; k < kN; ++k) {
      const double* c = t.cosines.data() + size_t(k) * 2 * kN;
      double sum = 0;
      for (uint32_t n = 0; n < 2 * kN; ++n) sum += block[n] * c[n];
      coefficients[k] = sum * kCoefficientScale;
    }
    int32_t quant_step = std::clamp(options.quant_step, kMinQuantStep, kMaxQuantStep);
    for (;;) {
      EncodeFrame(frame, coefficients, bands, quant_step);
      if (frame.size() <= kXmaMaxFrameBits || quant_step >= kMaxQuantStep) break;
      ++quant_step;
    }
    packets.Place(frame, f + 1 == frames);
  }
  packets.Finish();
  return stream;
}

XmaSplit SplitXma(const XmaStream& stream, uint32_t first_packets) {
  const size_t at = std::min<size_t>(size_t(first_packets) * kXmaPacketBytes, stream.packets.size());
  return {std::vector<uint8_t>(stream.packets.begin(), stream.packets.begin() + at),
          std::vector<uint8_t>(stream.packets.begin() + at, stream.packets.end())};
}

}  // namespace any360::bench
