// The xma scene's sound engine (bench/src/xma_voices.h) on any360::sys, its system calls made through any360::sys's
// exports as the title makes them, decoded by XmaDecoder: every voice has its 256 samples every audio frame, the
// streaming voices refill their buffers and play their clip round and round, the looping voices play their loop on,
// each voice's samples within an SNR bound of its clip at the decoder's delay, and two runs mix the same frames.
#include <rex/ppc.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "any360/sys/audio.h"
#include "any360/sys/exports.h"
#include "any360/sys/memory.h"
#include "any360/sys/xma.h"
#include "guest_memory.h"
#include "xma_voices.h"

using namespace any360;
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

constexpr int64_t kContextDelay = 512 - 192;  // as xma_encoder_tests: a frame late, less the decoder's start padding
constexpr uint32_t kFrames = 600;

using Fn = void (*)(PPCContext& ctx, uint8_t* base);

void CityMix(uint64_t first, uint8_t* out) {
  for (uint32_t c = 0; c < 6; ++c) {
    for (uint32_t j = 0; j < 256; ++j) {
      const double t = double(first + j) / 48000.0;
      const float v = c == 0 ? float(0.3 * std::sin(2 * 3.141592653589793 * 330.0 * t) * std::exp(-std::fmod(t, 0.25) * 8)) : 0.0f;
      uint32_t bits;
      std::memcpy(&bits, &v, 4);
      bits = std::byteswap(bits);
      std::memcpy(out + 4 * (c * 256 + j), &bits, 4);
    }
  }
}

struct Run {
  std::vector<std::vector<float>> voices;
  uint64_t hash = 0xCBF29CE484222325ull;
  float peak = 0;
  XmaVoices::Stats stats;
};

Run Play(sys::Guest g, Fn (&imports)[XmaVoices::kImportCount], XmaVoices& engine) {
  alignas(64) PPCContext ctx{};
  const XmaVoices::Call call = [&](XmaVoices::Import i, std::initializer_list<uint32_t> args) {
    PPCRegister* const r[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6};
    uint32_t n = 0;
    for (uint32_t v : args) r[n++]->u64 = v;
    imports[i](ctx, g.base);
    return ctx.r3.u32;
  };
  const XmaVoices::Allocate allocate = [&](uint32_t bytes) {
    return sys::Memory().AllocatePhysical(g, 0, (bytes + 0xFFFF) & ~0xFFFFu, sys::kPageReadWrite | sys::kMemLargePages, 0,
                                          0xFFFFFFFF, 0x10000);
  };
  Run run;
  CHECK(engine.Setup(g, call, allocate, &CityMix));
  std::vector<uint8_t> frame(6 * 256 * 4);
  for (uint32_t f = 0; f < kFrames; ++f) {
    std::fill(frame.begin(), frame.end(), uint8_t(0));
    std::vector<std::vector<float>> got;
    engine.Render(g, call, frame.data(), &got);
    run.voices.resize(got.size());
    for (size_t v = 0; v < got.size(); ++v) run.voices[v].insert(run.voices[v].end(), got[v].begin(), got[v].end());
    for (uint8_t b : frame) run.hash = (run.hash ^ b) * 0x100000001B3ull;
    for (uint32_t i = 0; i < 6 * 256; ++i) {
      uint32_t bits;
      std::memcpy(&bits, frame.data() + 4 * i, 4);
      float v;
      bits = std::byteswap(bits);
      std::memcpy(&v, &bits, 4);
      run.peak = std::max(run.peak, std::fabs(v));
    }
  }
  run.stats = engine.stats();
  engine.Release(call);
  return run;
}

double Snr(const std::vector<float>& got, const std::vector<float>& expected, size_t from) {
  double signal = 0, noise = 0;
  for (size_t i = from; i < got.size() && i < expected.size(); ++i) {
    signal += double(expected[i]) * expected[i];
    noise += (double(got[i]) - expected[i]) * (double(got[i]) - expected[i]);
  }
  return signal > 0 ? 10 * std::log10(signal / std::max(noise, 1e-30)) : 0.0;
}

}  // namespace

int main() {
  const sys::Guest g{any360::test::GuestMemory::Get().base()};
  sys::Memory().Reset();
  sys::Audio().Reset();
  sys::XmaDecoder decoder;
  sys::Audio().SetXmaBackend(&decoder);
  Fn imports[XmaVoices::kImportCount] = {};
  for (uint32_t i = 0; i < XmaVoices::kImportCount; ++i) {
    for (unsigned e = 0; e < sys::kExportCount; ++e)
      if (!std::strcmp(sys::kExports[e].name, XmaVoices::kImportNames[i])) imports[i] = sys::kExports[e].function;
    CHECK(imports[i] != nullptr);
    if (!imports[i]) return 1;
  }

  XmaVoices engine;
  const Run first = Play(g, imports, engine);
  CHECK(first.voices.size() == kXmaVoices);
  CHECK(first.stats.frames == kFrames && first.stats.short_reads == 0);
  CHECK(first.stats.refills > 2 * kXmaStreamingVoices);
  CHECK(first.peak > 0.05f && first.peak < 1.0f);
  std::printf("xma_voices_tests: %u voices, %u audio frames: %llu short reads, %llu buffer refills, mix peak %.3f\n",
              kXmaVoices, kFrames, (unsigned long long)first.stats.short_reads, (unsigned long long)first.stats.refills,
              first.peak);

  // Each voice against its clip: a streaming voice plays its frames from the first starting in its first packet,
  // round and round (the clip padded to its frames); a looping voice plays its tone on.
  double worst_stream = 1e9, worst_loop = 1e9;
  for (uint32_t v = 0; v < kXmaVoices; ++v) {
    const XmaVoices::Voice& voice = engine.voices()[v];
    const XmaVoices::Clip& clip = engine.clips()[voice.clip];
    const std::vector<float>& got = first.voices[v];
    CHECK(got.size() == size_t(kFrames) * 256);
    std::vector<float> expected(got.size());
    if (clip.loop) {
      const size_t period = clip.pcm.size() - kXmaFrameSamples;
      for (size_t i = 0; i < expected.size(); ++i) {
        const int64_t t = int64_t(i) - kContextDelay;
        expected[i] = t < 0 ? 0.0f : clip.pcm[size_t(t) % period];
      }
    } else {
      const std::vector<uint32_t>& offsets = clip.stream.frame_offsets;
      const size_t start = std::lower_bound(offsets.begin(), offsets.end(), voice.first_packet * kXmaPacketBits) - offsets.begin();
      const int64_t period = int64_t(offsets.size()) * kXmaFrameSamples;
      for (size_t i = 0; i < expected.size(); ++i) {
        int64_t t = (int64_t(start) - 1) * kXmaFrameSamples + int64_t(i) + 192;
        t = ((t % period) + period) % period;
        expected[i] = size_t(t) < clip.pcm.size() ? clip.pcm[size_t(t)] : 0.0f;
      }
    }
    const double snr = Snr(got, expected, 1024);
    (clip.loop ? worst_loop : worst_stream) = std::min(clip.loop ? worst_loop : worst_stream, snr);
    if (snr < (clip.loop ? 40.0 : 30.0)) std::printf("xma_voices_tests: voice %u (clip %u): SNR %.1f dB\n", v, voice.clip, snr);
    CHECK(snr >= (clip.loop ? 40.0 : 30.0));
  }
  std::printf("xma_voices_tests: lowest SNR against the clips: streaming voices %.1f dB, looping voices %.1f dB\n",
              worst_stream, worst_loop);

  // The same frames again from a fresh setup.
  const Run second = Play(g, imports, engine);
  CHECK(second.hash == first.hash);
  std::printf("xma_voices_tests: mix hash %016llx, again %016llx\n", (unsigned long long)first.hash,
              (unsigned long long)second.hash);

  sys::Audio().SetXmaBackend(nullptr);
  std::printf("xma_voices_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
