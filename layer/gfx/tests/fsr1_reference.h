// A CPU model of FSR 1 as the renderer's shaders run it (layer/gfx/src/vulkan/shaders/fsr1_{easu,rcas}.comp over
// AMD's ffx_fsr1.h, 32-bit float paths FsrEasuF and FsrRcasF): the same operations in the same order, the same
// approximations (APrxLoRcpF1, APrxLoRsqF1, APrxMedRcpF1 bit tricks), the constants from vk::Fsr1Setup, the source
// read as the shaders read it (textureGather of a clamp-to-edge RGBA8 image, texelFetch clamped to the image) and
// each pass's output stored to RGBA8 (round to nearest). The position of a pixel's 'f' tap and the gather positions
// are fused multiply-adds. Pixels are RGBA8, red in the low byte; alpha is written as 255.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

namespace any360::gfx::fsr1_reference {

inline float F(uint32_t bits) { return std::bit_cast<float>(bits); }
inline uint32_t U(float value) { return std::bit_cast<uint32_t>(value); }
// min and max of the shaders: a NaN operand gives the other one (IEEE minNum / maxNum).
inline float Min(float a, float b) { return std::fmin(a, b); }
inline float Max(float a, float b) { return std::fmax(a, b); }
inline float PrxLoRcp(float a) { return F(0x7ef07ebbu - U(a)); }
inline float PrxMedRcp(float a) {
  const float b = F(0x7ef19fffu - U(a));
  return b * (-b * a + 2.0f);
}
inline float PrxLoRsq(float a) { return F(0x5f347d74u - (U(a) >> 1)); }
inline float Sat(float a) { return Min(1.0f, Max(0.0f, a)); }
inline float Min3(float a, float b, float c) { return Min(a, Min(b, c)); }
inline float Max3(float a, float b, float c) { return Max(a, Max(b, c)); }

struct Rgb {
  float r = 0, g = 0, b = 0;
};

// An RGBA8 image read as unorm floats.
struct Image {
  uint32_t width = 0, height = 0;
  const uint32_t* pixels = nullptr;
  Rgb At(int x, int y) const {
    x = std::clamp(x, 0, int(width) - 1);
    y = std::clamp(y, 0, int(height) - 1);
    const uint32_t p = pixels[size_t(y) * width + x];
    return {float(p & 0xFF) / 255.0f, float((p >> 8) & 0xFF) / 255.0f, float((p >> 16) & 0xFF) / 255.0f};
  }
  // textureGather at normalized `u, v` of every channel: x (i0, j1), y (i1, j1), z (i1, j0), w (i0, j0).
  void Gather(float u, float v, Rgb out[4]) const {
    const int i0 = int(std::floor(u * float(width) - 0.5f)), j0 = int(std::floor(v * float(height) - 0.5f));
    out[0] = At(i0, j0 + 1);
    out[1] = At(i0 + 1, j0 + 1);
    out[2] = At(i0 + 1, j0);
    out[3] = At(i0, j0);
  }
};

inline uint32_t Store(const Rgb& c) {
  const auto q = [](float v) { return uint32_t(std::lround(Sat(v) * 255.0f)); };
  return q(c.r) | q(c.g) << 8 | q(c.b) << 16 | 0xFFu << 24;
}

inline void EasuTap(Rgb& ac, float& aw, float offx, float offy, float dirx, float diry, float lenx, float leny, float lob,
                    float clp, const Rgb& c) {
  float vx = offx * dirx + offy * diry;
  float vy = offx * -diry + offy * dirx;
  vx *= lenx;
  vy *= leny;
  float d2 = vx * vx + vy * vy;
  d2 = Min(d2, clp);
  float wb = (2.0f / 5.0f) * d2 + -1.0f;
  float wa = lob * d2 + -1.0f;
  wb *= wb;
  wa *= wa;
  wb = (25.0f / 16.0f) * wb + -(25.0f / 16.0f - 1.0f);
  const float w = wb * wa;
  ac.r += c.r * w;
  ac.g += c.g * w;
  ac.b += c.b * w;
  aw += w;
}

inline void EasuSet(float& dirx, float& diry, float& len, float ppx, float ppy, int corner, float la, float lb, float lc,
                    float ld, float le) {
  float w = 0.0f;
  if (corner == 0) w = (1.0f - ppx) * (1.0f - ppy);
  if (corner == 1) w = ppx * (1.0f - ppy);
  if (corner == 2) w = (1.0f - ppx) * ppy;
  if (corner == 3) w = ppx * ppy;
  const float dc = ld - lc, cb = lc - lb;
  float lenx = Max(std::fabs(dc), std::fabs(cb));
  lenx = PrxLoRcp(lenx);
  const float dirX = ld - lb;
  dirx += dirX * w;
  lenx = Sat(std::fabs(dirX) * lenx);
  lenx *= lenx;
  len += lenx * w;
  const float ec = le - lc, ca = lc - la;
  float leny = Max(std::fabs(ec), std::fabs(ca));
  leny = PrxLoRcp(leny);
  const float dirY = le - la;
  diry += dirY * w;
  leny = Sat(std::fabs(dirY) * leny);
  leny *= leny;
  len += leny * w;
}

// FsrEasuF at output pixel (x, y), with `con` the first 16 words of Fsr1Constants::easu.
inline Rgb EasuPixel(const Image& in, uint32_t x, uint32_t y, const uint32_t* con) {
  float ppx = std::fma(float(x), F(con[0]), F(con[2])), ppy = std::fma(float(y), F(con[1]), F(con[3]));
  const float fpx = std::floor(ppx), fpy = std::floor(ppy);
  ppx -= fpx;
  ppy -= fpy;
  const float p0x = std::fma(fpx, F(con[4]), F(con[6])), p0y = std::fma(fpy, F(con[5]), F(con[7]));
  Rgb bczz[4], ijfe[4], klhg[4], zzon[4];
  in.Gather(p0x, p0y, bczz);
  in.Gather(p0x + F(con[8]), p0y + F(con[9]), ijfe);
  in.Gather(p0x + F(con[10]), p0y + F(con[11]), klhg);
  in.Gather(p0x + F(con[12]), p0y + F(con[13]), zzon);
  const auto luma = [](const Rgb& c) { return c.b * 0.5f + (c.r * 0.5f + c.g); };
  const float bL = luma(bczz[0]), cL = luma(bczz[1]);
  const float iL = luma(ijfe[0]), jL = luma(ijfe[1]), fL = luma(ijfe[2]), eL = luma(ijfe[3]);
  const float kL = luma(klhg[0]), lL = luma(klhg[1]), hL = luma(klhg[2]), gL = luma(klhg[3]);
  const float oL = luma(zzon[2]), nL = luma(zzon[3]);
  float dirx = 0.0f, diry = 0.0f, len = 0.0f;
  EasuSet(dirx, diry, len, ppx, ppy, 0, bL, eL, fL, gL, jL);
  EasuSet(dirx, diry, len, ppx, ppy, 1, cL, fL, gL, hL, kL);
  EasuSet(dirx, diry, len, ppx, ppy, 2, fL, iL, jL, kL, nL);
  EasuSet(dirx, diry, len, ppx, ppy, 3, gL, jL, kL, lL, oL);
  float dirR = dirx * dirx + diry * diry;
  const bool zro = dirR < 1.0f / 32768.0f;
  dirR = PrxLoRsq(dirR);
  dirR = zro ? 1.0f : dirR;
  dirx = zro ? 1.0f : dirx;
  dirx *= dirR;
  diry *= dirR;
  len = len * 0.5f;
  len *= len;
  const float stretch = (dirx * dirx + diry * diry) * PrxLoRcp(Max(std::fabs(dirx), std::fabs(diry)));
  const float len2x = 1.0f + (stretch - 1.0f) * len, len2y = 1.0f + -0.5f * len;
  const float lob = 0.5f + float((1.0 / 4.0 - 0.04) - 0.5) * len;
  const float clp = PrxLoRcp(lob);
  const Rgb& f = ijfe[2];
  const Rgb& g = klhg[3];
  const Rgb& j = ijfe[1];
  const Rgb& k = klhg[0];
  const Rgb mn{Min(Min3(f.r, g.r, j.r), k.r), Min(Min3(f.g, g.g, j.g), k.g), Min(Min3(f.b, g.b, j.b), k.b)};
  const Rgb mx{Max(Max3(f.r, g.r, j.r), k.r), Max(Max3(f.g, g.g, j.g), k.g), Max(Max3(f.b, g.b, j.b), k.b)};
  Rgb ac;
  float aw = 0.0f;
  EasuTap(ac, aw, 0.0f - ppx, -1.0f - ppy, dirx, diry, len2x, len2y, lob, clp, bczz[0]);  // b
  EasuTap(ac, aw, 1.0f - ppx, -1.0f - ppy, dirx, diry, len2x, len2y, lob, clp, bczz[1]);  // c
  EasuTap(ac, aw, -1.0f - ppx, 1.0f - ppy, dirx, diry, len2x, len2y, lob, clp, ijfe[0]);  // i
  EasuTap(ac, aw, 0.0f - ppx, 1.0f - ppy, dirx, diry, len2x, len2y, lob, clp, ijfe[1]);   // j
  EasuTap(ac, aw, 0.0f - ppx, 0.0f - ppy, dirx, diry, len2x, len2y, lob, clp, ijfe[2]);   // f
  EasuTap(ac, aw, -1.0f - ppx, 0.0f - ppy, dirx, diry, len2x, len2y, lob, clp, ijfe[3]);  // e
  EasuTap(ac, aw, 1.0f - ppx, 1.0f - ppy, dirx, diry, len2x, len2y, lob, clp, klhg[0]);   // k
  EasuTap(ac, aw, 2.0f - ppx, 1.0f - ppy, dirx, diry, len2x, len2y, lob, clp, klhg[1]);   // l
  EasuTap(ac, aw, 2.0f - ppx, 0.0f - ppy, dirx, diry, len2x, len2y, lob, clp, klhg[2]);   // h
  EasuTap(ac, aw, 1.0f - ppx, 0.0f - ppy, dirx, diry, len2x, len2y, lob, clp, klhg[3]);   // g
  EasuTap(ac, aw, 1.0f - ppx, 2.0f - ppy, dirx, diry, len2x, len2y, lob, clp, zzon[2]);   // o
  EasuTap(ac, aw, 0.0f - ppx, 2.0f - ppy, dirx, diry, len2x, len2y, lob, clp, zzon[3]);   // n
  const float rw = 1.0f / aw;
  return {Min(mx.r, Max(mn.r, ac.r * rw)), Min(mx.g, Max(mn.g, ac.g * rw)),
          Min(mx.b, Max(mn.b, ac.b * rw))};
}

// FsrRcasF at pixel (x, y) of `in` (the EASU output), with `con0` Fsr1Constants::rcas[0].
inline Rgb RcasPixel(const Image& in, int x, int y, uint32_t con0) {
  const Rgb b = in.At(x, y - 1), d = in.At(x - 1, y), e = in.At(x, y), f = in.At(x + 1, y), h = in.At(x, y + 1);
  const auto lobe_of = [](float bc, float dc, float ec, float fc, float hc) {
    const float mn4 = Min(Min3(bc, dc, fc), hc), mx4 = Max(Max3(bc, dc, fc), hc);
    const float hit_min = Min(mn4, ec) * (1.0f / (4.0f * mx4));
    const float hit_max = (1.0f - Max(mx4, ec)) * (1.0f / (4.0f * mn4 + -4.0f));
    return Max(-hit_min, hit_max);
  };
  const float lobe_r = lobe_of(b.r, d.r, e.r, f.r, h.r), lobe_g = lobe_of(b.g, d.g, e.g, f.g, h.g),
              lobe_b = lobe_of(b.b, d.b, e.b, f.b, h.b);
  const float lobe = Max(-(0.25f - 1.0f / 16.0f), Min(Max3(lobe_r, lobe_g, lobe_b), 0.0f)) * F(con0);
  const float rcp = PrxMedRcp(4.0f * lobe + 1.0f);
  return {(lobe * b.r + lobe * d.r + lobe * h.r + lobe * f.r + e.r) * rcp,
          (lobe * b.g + lobe * d.g + lobe * h.g + lobe * f.g + e.g) * rcp,
          (lobe * b.b + lobe * d.b + lobe * h.b + lobe * f.b + e.b) * rcp};
}

// EASU of `in` (`width` x `height` RGBA8) into `easu` (out_width x out_height RGBA8), then RCAS of that into `out`.
// `easu_con` and `rcas_con0` as vk::Fsr1Setup gives them for an image of the input's size.
inline void Upscale(const uint32_t* in, uint32_t width, uint32_t height, uint32_t out_width, uint32_t out_height,
                    const uint32_t* easu_con, uint32_t rcas_con0, std::vector<uint32_t>& easu, std::vector<uint32_t>& out) {
  const Image source{width, height, in};
  easu.resize(size_t(out_width) * out_height);
  for (uint32_t y = 0; y < out_height; ++y) {
    for (uint32_t x = 0; x < out_width; ++x) easu[size_t(y) * out_width + x] = Store(EasuPixel(source, x, y, easu_con));
  }
  const Image upscaled{out_width, out_height, easu.data()};
  out.resize(easu.size());
  for (uint32_t y = 0; y < out_height; ++y) {
    for (uint32_t x = 0; x < out_width; ++x) out[size_t(y) * out_width + x] = Store(RcasPixel(upscaled, int(x), int(y), rcas_con0));
  }
}

}  // namespace any360::gfx::fsr1_reference
