// The bench's XMA2 encoder (bench/src/xma_encoder.h) against any360::sys's decoder: streams of tones, noise and a
// mix decoded frame by frame (XmaFrameDecoder) and through a context the way a title feeds one (XmaDecoder: packets,
// frames spanning packets, two input buffers, a loop played several times), each output within an SNR bound of its
// source at its fixed delay.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <random>
#include <string>
#include <vector>

#include "any360/sys/xma.h"
#include "guest_memory.h"
#include "xma_encoder.h"

using namespace any360::sys;
using namespace any360::bench;

namespace {

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr double kRate = 48000.0;
// Where a source sample comes out: frame f's output is the overlap of blocks f - 1 and f, samples [(f - 1) * 512,
// f * 512), one frame late; a context's output runs the decoder's start padding (192 samples) earlier.
constexpr int64_t kFrameDelay = 512, kContextDelay = kFrameDelay - 192;
constexpr uint32_t kRateId = 3;

std::vector<float> Tone(size_t samples, double hz, double amplitude) {
  std::vector<float> out(samples);
  for (size_t i = 0; i < samples; ++i) out[i] = float(amplitude * std::sin(2 * std::numbers::pi * hz * double(i) / kRate));
  return out;
}

std::vector<float> Noise(size_t samples, double amplitude, uint32_t seed) {
  std::mt19937 rng(seed);
  std::uniform_real_distribution<double> d(-amplitude, amplitude);
  std::vector<float> out(samples);
  for (float& v : out) v = float(d(rng));
  return out;
}

std::vector<float> Mix(size_t samples) {
  std::vector<float> out = Tone(samples, 110.0, 0.3), a = Tone(samples, 660.0, 0.15), n = Noise(samples, 0.08, 7);
  for (size_t i = 0; i < samples; ++i) {
    const double gate = 0.5 + 0.5 * std::sin(2 * std::numbers::pi * 3.0 * double(i) / kRate);
    out[i] += float(a[i] * gate + n[i]);
  }
  return out;
}

// The SNR of `decoded` against `source` delayed by `delay` samples, over the source's samples [from, to).
double Snr(const std::vector<float>& source, const std::vector<float>& decoded, int64_t delay, size_t from, size_t to) {
  double signal = 0, noise = 0;
  for (size_t i = from; i < to; ++i) {
    const int64_t at = int64_t(i) + delay;
    const double y = at >= 0 && size_t(at) < decoded.size() ? decoded[size_t(at)] : 0.0;
    signal += double(source[i]) * source[i];
    noise += (y - source[i]) * (y - source[i]);
  }
  return 10 * std::log10(signal / std::max(noise, 1e-30));
}

// The delay that lines `decoded` up best with `source`, and the gain there.
int64_t BestDelay(const std::vector<float>& source, const std::vector<float>& decoded, double* gain) {
  int64_t best = 0;
  double best_c = -1e300;
  for (int64_t d = 0; d <= 2048; ++d) {
    double c = 0;
    for (size_t i = 0; i < source.size(); ++i) {
      const int64_t at = int64_t(i) + d;
      if (at >= 0 && size_t(at) < decoded.size()) c += double(source[i]) * decoded[size_t(at)];
    }
    if (c > best_c) best_c = c, best = d;
  }
  double xx = 0;
  for (float v : source) xx += double(v) * v;
  if (gain) *gain = best_c / xx;
  return best;
}

float Sample(const uint8_t* be) { return float(int16_t(uint16_t(be[0] << 8 | be[1]))) / 32767.0f; }

// Frame by frame through XmaFrameDecoder: each frame's bits taken out of the packets.
std::vector<float> DecodeFrames(const XmaStream& stream) {
  XmaFrameDecoder decoder;
  CHECK(decoder.Prepare(kRateId, false) == 1);
  std::vector<float> out;
  std::vector<uint8_t> frame(8192), pcm(1024);
  for (uint32_t offset : stream.frame_offsets) {
    auto bit = [&](uint32_t at) { return (stream.packets[at >> 3] >> (7 - (at & 7))) & 1; };
    uint32_t at = offset, length = 0;
    for (uint32_t i = 0; i < 15; ++i) {
      if (at % kXmaPacketBits == 0) at += kXmaPacketHeaderBits;
      length = length << 1 | bit(at++);
    }
    std::fill(frame.begin(), frame.end(), uint8_t(0));
    at = offset;
    for (uint32_t i = 0; i < length; ++i) {
      if (at % kXmaPacketBits == 0) at += kXmaPacketHeaderBits;
      if (bit(at++)) frame[1 + (i >> 3)] |= uint8_t(0x80 >> (i & 7));
    }
    CHECK(length > 0 && length <= kXmaMaxFrameBits);
    const bool decoded = decoder.Decode(frame.data(), length, 0, false, pcm.data());
    CHECK(decoded);
    for (uint32_t i = 0; i < kXmaFrameSamples; ++i) out.push_back(decoded ? Sample(&pcm[2 * i]) : 0.0f);
  }
  return out;
}

uint32_t Word(Guest g, uint32_t at, uint32_t index) { return g.Load32(at + 4 * index); }
void SetWord(Guest g, uint32_t at, uint32_t index, uint32_t value) { g.Store32(at + 4 * index, value); }

// The hardware's view of physical memory: the 0xA0000000 range.
uint8_t* Physical(Guest g, uint32_t address) { return g.host(0xA0000000u | address); }

struct ContextRun {
  std::vector<uint8_t> first, second;  // the input buffers (second empty: one buffer)
  uint32_t loop_start = 0, loop_end = 0, loop_count = 0;
};

// Through a context, as a title's sound engine drives one: its words set up, kicked, its output ring drained after
// each kick, until the input is consumed and no output comes.
std::vector<float> DecodeContext(const ContextRun& run, uint32_t* kicks) {
  const Guest g{any360::test::GuestMemory::Get().base()};
  constexpr uint32_t context = 0xA0020000, output = 0x00080000, in0 = 0x00100000, in1 = 0x00600000;
  constexpr uint32_t kBlocks = 16, kBlockBytes = 256;
  std::memcpy(Physical(g, in0), run.first.data(), run.first.size());
  if (!run.second.empty()) std::memcpy(Physical(g, in1), run.second.data(), run.second.size());
  XmaDecoder decoder;
  decoder.ContextAllocated(g, context);
  std::memset(g.host(context), 0, 64);
  decoder.ContextInitialized(g, context);
  const uint32_t p0 = uint32_t(run.first.size() / kXmaPacketBytes), p1 = uint32_t(run.second.size() / kXmaPacketBytes);
  SetWord(g, context, 0, p0 | (run.loop_count << 12) | (1u << 20) | (uint32_t(p1 != 0) << 21) | (kBlocks << 22));
  SetWord(g, context, 1, p1 | (3u << 14) | (4u << 20) | (1u << 24) | (kRateId << 27) | (1u << 31));
  SetWord(g, context, 2, kXmaPacketHeaderBits);
  SetWord(g, context, 3, run.loop_start);
  SetWord(g, context, 4, run.loop_end);
  SetWord(g, context, 5, in0);
  SetWord(g, context, 6, p1 ? in1 : 0);
  SetWord(g, context, 7, output);
  SetWord(g, context, 9, 0);
  std::vector<float> out;
  uint32_t idle = 0;
  *kicks = 0;
  while (idle < 3 && *kicks < 100000) {
    decoder.ContextEnabled(g, context);
    ++*kicks;
    const uint32_t write = Word(g, context, 0) >> 27, read = Word(g, context, 9) & 31;
    uint32_t blocks = (write + kBlocks - read) % kBlocks;
    for (uint32_t b = 0; b < blocks; ++b) {
      const uint8_t* block = Physical(g, output) + ((read + b) % kBlocks) * kBlockBytes;
      for (uint32_t i = 0; i < kBlockBytes / 2; ++i) out.push_back(Sample(block + 2 * i));
    }
    SetWord(g, context, 9, write);
    SetWord(g, context, 1, Word(g, context, 1) | (1u << 31));
    const bool inputs = (Word(g, context, 0) >> 20 & 3) != 0;
    idle = blocks == 0 && !inputs ? idle + 1 : 0;
  }
  decoder.ContextReleased(g, context);
  return out;
}

struct Case {
  const char* name;
  std::vector<float> pcm;
  double min_snr;     // 0: silence, decoded to exact zeros
  bool periodic = false;  // a tone: its best alignment is ambiguous by whole periods
};

}  // namespace

int main() {
  CHECK(XmaDecoder::Available());
  const size_t kSamples = 48000;
  std::vector<Case> cases;
  cases.push_back({"noise", Noise(kSamples, 0.3, 1), 32.0});
  cases.push_back({"tone 440 Hz", Tone(kSamples, 440.0, 0.5), 45.0, true});
  cases.push_back({"tone 5 kHz", Tone(kSamples, 5000.0, 0.25), 42.0, true});
  cases.push_back({"mix", Mix(kSamples), 35.0});
  cases.push_back({"silence", std::vector<float>(kSamples, 0.0f), 0.0});

    for (const Case& c : cases) {
    const XmaStream stream = EncodeXma(c.pcm.data(), c.pcm.size(), {kRateId, 72});
    CHECK(stream.frame_offsets.size() == (kSamples + 511) / 512 + 1);
    // The packet headers: the frames starting in each packet add up to the stream's, each first frame where the
    // stream has one.
    {
      uint32_t counted = 0, index = 0;
      for (uint32_t p = 0; p < stream.packet_count(); ++p) {
        const uint8_t* h = stream.packets.data() + p * kXmaPacketBytes;
        const uint32_t count = h[0] >> 2, first = ((h[0] & 3u) << 13 | h[1] << 5 | h[2] >> 3) + kXmaPacketHeaderBits;
        CHECK((h[2] & 7) == 1 && h[3] == 0 && count > 0);
        CHECK(index < stream.frame_offsets.size() && stream.frame_offsets[index] == p * kXmaPacketBits + first);
        counted += count, index += count;
      }
      CHECK(counted == stream.frame_offsets.size());
    }
    const std::vector<float> frames = DecodeFrames(stream);
    const bool silent = c.min_snr == 0.0;
    double gain = 0;
    const int64_t delay = silent ? kFrameDelay : BestDelay(c.pcm, frames, &gain);
    const double snr = silent ? 0.0 : Snr(c.pcm, frames, kFrameDelay, 1024, kSamples - 1024);
    double peak = 0;
    for (float v : frames) peak = std::max(peak, double(std::fabs(v)));
    std::printf("xma_encoder_tests: %-12s %3u packets, %3zu frames, %6.1f kbit/s; frames: delay %lld, gain %.4f, SNR %.1f dB",
                c.name, stream.packet_count(), stream.frame_offsets.size(),
                stream.packets.size() * 8 / (kSamples / kRate) / 1000.0, (long long)delay, gain, snr);
    if (silent) {
      CHECK(peak == 0.0);
    } else {
      CHECK(delay == kFrameDelay || c.periodic);
      CHECK(std::fabs(gain - 1.0) < 0.02 || c.periodic);
      CHECK(snr >= c.min_snr);
    }

    uint32_t kicks = 0;
    const std::vector<float> one = DecodeContext({stream.packets, {}, 0, 0, 0}, &kicks);
    const int64_t cdelay = silent ? kContextDelay : BestDelay(c.pcm, one, nullptr);
    const double csnr = silent ? 0.0 : Snr(c.pcm, one, kContextDelay, 1024, kSamples - 1024);
    std::printf("; context: %zu samples in %u kicks, delay %lld, SNR %.1f dB", one.size(), kicks, (long long)cdelay, csnr);
    if (!silent) {
      CHECK(cdelay == kContextDelay || c.periodic);
      CHECK(csnr >= c.min_snr);
    }
    CHECK(one.size() >= kSamples);

    // Two input buffers: the packets split in the middle, a frame spanning the split.
    const XmaSplit split = SplitXma(stream, stream.packet_count() / 2);
    const uint32_t boundary = stream.packet_count() / 2 * kXmaPacketBits;
    const auto after = std::upper_bound(stream.frame_offsets.begin(), stream.frame_offsets.end(), boundary);
    CHECK(after != stream.frame_offsets.begin() && *after > boundary + kXmaPacketHeaderBits);  // a frame spans it
    const std::vector<float> two = DecodeContext({split.first, split.second, 0, 0, 0}, &kicks);
    const double tsnr = silent ? 0.0 : Snr(c.pcm, two, kContextDelay, 1024, kSamples - 1024);
    std::printf("; two buffers: %zu samples, SNR %.1f dB\n", two.size(), tsnr);
    CHECK(two.size() == one.size());
    if (!silent) CHECK(tsnr >= c.min_snr);
  }

  // A loop: frames [8, 39] (32 frames, 16384 samples) of a tone with a whole number of periods in them, played three
  // more times: the output is the tone running on, a quarter longer for every pass.
  {
    const uint32_t first = 8, last = 39, loops = 3;
    const size_t samples = 48 * 512;
    const double hz = 48000.0 / 16384.0 * 300;  // 300 periods a pass
    std::vector<float> pcm = Tone(samples, hz, 0.5);
    const XmaStream stream = EncodeXma(pcm.data(), pcm.size(), {kRateId, 72});
    uint32_t kicks = 0;
    const std::vector<float> looped =
        DecodeContext({stream.packets, {}, stream.frame_offsets[first], stream.frame_offsets[last], loops}, &kicks);
    const std::vector<float> once = DecodeContext({stream.packets, {}, 0, 0, 0}, &kicks);
    const size_t pass = size_t(last - first + 1) * 512;
    std::printf("xma_encoder_tests: loop of %zu samples x%u: %zu samples out (once: %zu)", pass, loops, looped.size(),
                once.size());
    CHECK(looped.size() == once.size() + loops * pass);
    const std::vector<float> longer = Tone(samples + loops * pass, hz, 0.5);
    const double snr = Snr(longer, looped, kContextDelay, 1024, samples + loops * pass - 1024);
    std::printf(", SNR against the tone running on %.1f dB\n", snr);
    CHECK(snr >= 45.0);
  }

  std::printf("xma_encoder_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
