// A minimal XMA2 encoder for the bench's own audio: mono PCM into 2048-byte XMA2 packets that FFmpeg's xmaframes
// decoder (any360::sys's XmaDecoder) plays back. Each frame is one 512-sample WMA Pro subframe: a sine-windowed MDCT,
// one quantiser step for the whole frame, flat scale factors, every coefficient vector-coded with the WMA Pro tables.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace any360::bench {

constexpr uint32_t kXmaPacketBytes = 2048, kXmaPacketBits = kXmaPacketBytes * 8, kXmaPacketHeaderBits = 32;
constexpr uint32_t kXmaFrameSamples = 512;
// The largest frame written: a frame then starts in every packet and spans at most two.
constexpr uint32_t kXmaMaxFrameBits = 16000;

struct XmaStream {
  std::vector<uint8_t> packets;         // whole packets
  std::vector<uint32_t> frame_offsets;  // each frame's first bit from the start of `packets` (loop_start / loop_end)
  uint32_t packet_count() const { return uint32_t(packets.size() / kXmaPacketBytes); }
};

struct XmaEncodeOptions {
  uint32_t rate_id = 3;       // 0-3: 24, 32, 44.1, 48 kHz (the scale factor bands follow the rate)
  int32_t quant_step = 72;    // the quantiser's step in dB (59-120), raised for a frame until it fits kXmaMaxFrameBits
};

// `samples` mono samples in [-1, 1]. Frame f is the MDCT block over samples [(f - 1) * 512, (f + 1) * 512): there are
// ceil(samples / 512) + 1 frames, the last one ending the overlap.
XmaStream EncodeXma(const float* pcm, size_t samples, const XmaEncodeOptions& options = {});

// The stream's packets split at a packet boundary, for a context's two input buffers.
struct XmaSplit {
  std::vector<uint8_t> first, second;
};
XmaSplit SplitXma(const XmaStream& stream, uint32_t first_packets);

}  // namespace any360::bench
