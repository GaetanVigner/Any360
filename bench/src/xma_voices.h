// The xma scene's sound engine, title code: 32 mono voices on XMA contexts, fed and mixed the way a game's sound
// engine drives the hardware decoder. Streaming voices hold two small input buffers each and refill the one the
// decoder has consumed from their clip's packets, round and round; looping voices play their clip once and then its
// loop forever (XMASetLoopData). Each audio frame (256 samples) every voice is kicked (XMAEnableContext), then 256 of
// its samples are taken from its output ring and mixed into the frame. The clips are procedural, encoded at setup by
// the bench's own XMA2 encoder.
#pragma once

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <vector>

#include "any360/sys/guest.h"
#include "xma_encoder.h"

namespace any360::bench {

constexpr uint32_t kXmaVoices = 32, kXmaStreamingVoices = 16;
constexpr uint32_t kXmaStreamPackets = 1;      // packets in each of a streaming voice's two input buffers
constexpr uint32_t kXmaOutputBlocks = 8;       // a voice's output ring: 8 blocks of 256 bytes (128 mono samples)
constexpr uint32_t kXmaSubframeDecodeCount = 2;

class XmaVoices {
 public:
  // The system calls the engine makes, as a title's import thunks make them (arguments in r3 onwards, r3 returned).
  enum Import : uint32_t {
    kXMACreateContext, kXMAReleaseContext, kXMAInitializeContext, kXMASetInputBuffer0, kXMASetInputBuffer1,
    kXMASetInputBuffer0Valid, kXMASetInputBuffer1Valid, kXMAIsInputBuffer0Valid, kXMAIsInputBuffer1Valid,
    kXMAEnableContext, kXMADisableContext, kXMAGetOutputBufferReadOffset, kXMAGetOutputBufferWriteOffset,
    kXMASetOutputBufferReadOffset, kXMAIsOutputBufferValid, kXMASetOutputBufferValid, kXMASetLoopData, kImportCount
  };
  static const char* const kImportNames[kImportCount];
  using Call = std::function<uint32_t(Import, std::initializer_list<uint32_t>)>;
  // Physical memory the title allocates (a virtual address in a physical view).
  using Allocate = std::function<uint32_t(uint32_t bytes)>;
  // `mix`: the city's audio (256 samples of 6 big-endian float channels from sample `first`), one of the clips.
  using CityMix = void (*)(uint64_t first, uint8_t* out);

  struct Clip {
    std::vector<float> pcm;
    XmaStream stream;
    uint32_t packets = 0;  // guest virtual address of the encoded packets
    bool loop = false;     // played once, then frames [1, last - 1] forever
  };
  struct Voice {
    uint32_t clip = 0, context = 0, init = 0, output = 0, buffers[2] = {}, next_packet = 0, first_packet = 0;
    float gain = 0, left = 0, right = 0;
  };
  struct Stats {
    uint64_t frames = 0;     // audio frames rendered
    uint64_t short_reads = 0;  // voices that had fewer than 256 samples ready when read
    uint64_t refills = 0;    // input buffers a streaming voice refilled
    uint64_t kick_ns = 0, mix_ns = 0;  // inside XMAEnableContext (the decode), and the mix with its conversions
  };

  // The clips, encoded; the contexts created and initialized, their input set and valid.
  bool Setup(sys::Guest g, const Call& call, const Allocate& allocate, CityMix city_mix);
  // One audio frame: every voice kicked and its next 256 samples added to `frame` (6 channels of 256 big-endian
  // floats, channel after channel). `per_voice`: each voice's samples appended (tests).
  void Render(sys::Guest g, const Call& call, uint8_t* frame, std::vector<std::vector<float>>* per_voice = nullptr);
  // The contexts disabled and released.
  void Release(const Call& call);

  const std::vector<Clip>& clips() const { return clips_; }
  const std::vector<Voice>& voices() const { return voices_; }
  const Stats& stats() const { return stats_; }

 private:
  void Refill(sys::Guest g, const Call& call, Voice& v, uint32_t buffer);

  std::vector<Clip> clips_;
  std::vector<Voice> voices_;
  Stats stats_;
};

}  // namespace any360::bench
