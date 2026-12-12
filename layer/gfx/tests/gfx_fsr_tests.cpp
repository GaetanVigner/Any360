// FSR 1 as the renderer runs it, against references:
// - vk::Fsr1Setup's layout: AMD's FsrEasuCon con0-con3 in easu[0-15] and the output size in easu[16-17], FsrRcasCon's
//   con in rcas[0-3] and the output size in rcas[4-5], word for word, at several input, image and output sizes;
// - the EASU and RCAS compute shaders against the C++ model of fsr1_reference.h, on images of edges, gradients and
//   noise, at 2x, 1.5x and 1280x720 -> 1920x1080: EASU's output against the model's EASU of the same input, and RCAS
//   run on the model's EASU output against the model's RCAS of it (each pass on the same input as its model), within
//   kTolerance of 255 a channel; and the two passes chained on the GPU against the model chained, within
//   kChainTolerance. Sharpness 0 (the sharpest) and 0.2 (the default).
//
//   gfx_fsr_tests [GPU]   (GPU: a substring of the device name)
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <math.h>
#include <stdlib.h>

#include "any360/gfx/vulkan/device.h"
#include "any360/gfx/vulkan/renderer.h"
#include "fsr1_harness.h"
#include "fsr1_reference.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wignored-qualifiers"
#define A_CPU 1
#include "ffx_a.h"
#include "ffx_fsr1.h"
#pragma clang diagnostic pop

namespace vk = any360::gfx::vk;
namespace model = any360::gfx::fsr1_reference;

namespace {

int g_failures = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    if (!(c)) {                                                          \
      std::printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
      ++g_failures;                                                      \
    }                                                                    \
  } while (0)

// Of 255 a channel: a pass against its model, and the two passes chained against the model chained.
constexpr int kTolerance = 1;
constexpr int kChainTolerance = 7;

uint32_t Pack(uint32_t r, uint32_t g, uint32_t b) { return (r & 0xFF) | (g & 0xFF) << 8 | (b & 0xFF) << 16 | 0xFFu << 24; }

std::vector<uint32_t> Edges(uint32_t w, uint32_t h) {
  std::vector<uint32_t> p(size_t(w) * h);
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      const bool check = ((x / 8) + (y / 8)) & 1;
      const bool diagonal = (x + 2 * y) % 23 < 3;
      const bool thin = x % 17 == 0 || y % 13 == 0;
      uint32_t c = check ? Pack(230, 40, 20) : Pack(20, 60, 210);
      if (diagonal) c = Pack(255, 255, 255);
      if (thin) c = Pack(0, 0, 0);
      p[size_t(y) * w + x] = c;
    }
  }
  return p;
}

std::vector<uint32_t> Gradients(uint32_t w, uint32_t h) {
  std::vector<uint32_t> p(size_t(w) * h);
  for (uint32_t y = 0; y < h; ++y) {
    for (uint32_t x = 0; x < w; ++x) {
      const float dx = float(x) - w / 2.0f, dy = float(y) - h / 2.0f;
      const uint32_t radial = uint32_t(std::min(255.0f, std::sqrt(dx * dx + dy * dy) * 255.0f / (w / 2.0f)));
      p[size_t(y) * w + x] = Pack(x * 255 / (w - 1), y * 255 / (h - 1), radial);
    }
  }
  return p;
}

std::vector<uint32_t> Noise(uint32_t w, uint32_t h) {
  std::vector<uint32_t> p(size_t(w) * h);
  uint32_t state = 0x12345678u;
  for (uint32_t& v : p) {
    state = state * 1664525u + 1013904223u;
    v = (state >> 8) | 0xFF000000u;
  }
  return p;
}

struct Diff {
  int max = 0;
  size_t pixels = 0;  // pixels with any channel different
};

Diff Compare(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
  Diff d;
  for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
    int worst = 0;
    for (uint32_t shift = 0; shift < 24; shift += 8) {
      worst = std::max(worst, std::abs(int((a[i] >> shift) & 0xFF) - int((b[i] >> shift) & 0xFF)));
    }
    d.max = std::max(d.max, worst);
    d.pixels += worst != 0;
  }
  return d;
}

void CheckConstants() {
  struct Case {
    uint32_t fw, fh, iw, ih, ow, oh;
    float sharpness;
  };
  const Case cases[] = {{64, 64, 64, 64, 128, 128, 0.0f},       {64, 64, 64, 64, 96, 96, 0.2f},
                        {1280, 720, 1280, 720, 1920, 1080, 0.2f}, {1280, 720, 1280, 720, 1280, 800, 1.0f},
                        {1152, 640, 1280, 720, 2560, 1440, 0.5f}, {1280, 720, 1280, 720, 3840, 2160, 2.0f},
                        {853, 480, 853, 480, 1366, 768, 0.2f}};
  for (const Case& c : cases) {
    const vk::Fsr1Constants got = vk::Fsr1Setup(c.fw, c.fh, c.iw, c.ih, c.ow, c.oh, c.sharpness);
    AU1 con0[4], con1[4], con2[4], con3[4], rcas[4];
    FsrEasuCon(con0, con1, con2, con3, AF1(c.fw), AF1(c.fh), AF1(c.iw), AF1(c.ih), AF1(c.ow), AF1(c.oh));
    FsrRcasCon(rcas, c.sharpness);
    bool same = got.easu[16] == c.ow && got.easu[17] == c.oh && got.rcas[4] == c.ow && got.rcas[5] == c.oh;
    for (int i = 0; i < 4; ++i) {
      same = same && got.easu[i] == con0[i] && got.easu[4 + i] == con1[i] && got.easu[8 + i] == con2[i] &&
             got.easu[12 + i] == con3[i] && got.rcas[i] == rcas[i];
    }
    if (!same) std::printf("gfx_fsr_tests: Fsr1Setup %ux%u in %ux%u -> %ux%u differs from FsrEasuCon/FsrRcasCon\n", c.fw, c.fh, c.iw, c.ih, c.ow, c.oh);
    CHECK(same);
  }
  std::printf("gfx_fsr_tests: Fsr1Setup's layout of FsrEasuCon/FsrRcasCon: %zu cases checked\n", std::size(cases));
}

}  // namespace

int main(int argc, char** argv) {
  CheckConstants();
  vk::DeviceOptions options;
  if (argc > 1) options.prefer = argv[1];
  vk::Device device;
  if (!device.Create(options)) {
    std::printf("gfx_fsr_tests: no Vulkan 1.3 device (%s): GPU checks skipped\n", device.error().c_str());
    return g_failures ? 1 : 0;
  }
  std::printf("gfx_fsr_tests: %s\n", device.properties().deviceName);
  any360::gfx::fsr1_harness::Passes passes(device);
  CHECK(passes.Create());
  struct Scale {
    uint32_t w, h, ow, oh;
  };
  const Scale scales[] = {{64, 64, 128, 128}, {64, 64, 96, 96}, {1280, 720, 1920, 1080}};
  struct Picture {
    const char* name;
    std::vector<uint32_t> (*make)(uint32_t, uint32_t);
  };
  const Picture pictures[] = {{"edges", Edges}, {"gradients", Gradients}, {"noise", Noise}};
  for (const Scale& s : scales) {
    for (const Picture& picture : pictures) {
      for (const float sharpness : {0.0f, 0.2f}) {
        const std::vector<uint32_t> in = picture.make(s.w, s.h);
        const vk::Fsr1Constants c = vk::Fsr1Setup(s.w, s.h, s.w, s.h, s.ow, s.oh, sharpness);
        std::vector<uint32_t> model_easu, model_out;
        model::Upscale(in.data(), s.w, s.h, s.ow, s.oh, c.easu, c.rcas[0], model_easu, model_out);
        std::vector<uint32_t> gpu_easu, gpu_rcas_of_model, chain_easu, chain_out;
        const bool ran = passes.Run(in.data(), s.w, s.h, s.ow, s.oh, sharpness, gpu_easu, gpu_rcas_of_model, model_easu.data()) &&
                         passes.Run(in.data(), s.w, s.h, s.ow, s.oh, sharpness, chain_easu, chain_out);
        CHECK(ran);
        if (!ran) continue;
        const Diff easu = Compare(gpu_easu, model_easu), rcas = Compare(gpu_rcas_of_model, model_out),
                   chain = Compare(chain_out, model_out);
        std::printf("gfx_fsr_tests: %-9s %4ux%-4u -> %4ux%-4u sharpness %.1f: EASU max %d (%zu px), RCAS max %d (%zu px), "
                    "chained max %d (%zu px) of %zu\n",
                    picture.name, s.w, s.h, s.ow, s.oh, sharpness, easu.max, easu.pixels, rcas.max, rcas.pixels, chain.max,
                    chain.pixels, model_out.size());
        CHECK(easu.max <= kTolerance);
        CHECK(rcas.max <= kTolerance);
        CHECK(chain.max <= kChainTolerance);
      }
    }
  }
  std::printf("gfx_fsr_tests: %s\n", g_failures ? "FAILED" : "all checks passed");
  return g_failures ? 1 : 0;
}
