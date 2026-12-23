#include "any360/gfx/vulkan/resolve_cpu.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <thread>
#include <utility>

#include "any360/gfx/command_processor.h"
#include "any360/gfx/vulkan/textures.h"
#include "any360/gfx/vulkan/write_back.h"

namespace any360::gfx::vk {

uint16_t FloatToHalf(float f) {
  // Round-to-nearest-even IEEE half (finite values; the resolve path carries what the target holds).
  const uint32_t b = std::bit_cast<uint32_t>(f);
  const uint32_t sign = (b >> 16) & 0x8000;
  int32_t exponent = int32_t((b >> 23) & 0xFF) - 127 + 15;
  uint32_t mantissa = b & 0x7FFFFF;
  if (exponent <= 0) return uint16_t(sign);
  if (exponent >= 31) return uint16_t(sign | 0x7C00);
  uint32_t half = sign | uint32_t(exponent) << 10 | mantissa >> 13;
  const uint32_t rest = mantissa & 0x1FFF;
  if (rest > 0x1000 || (rest == 0x1000 && (half & 1))) ++half;
  return uint16_t(half);
}

float HalfToFloat(uint16_t h) {
  const uint32_t sign = uint32_t(h & 0x8000) << 16, exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
  if (!exponent) return std::bit_cast<float>(sign) + (sign ? -1.0f : 1.0f) * float(mantissa) / 16777216.0f;
  if (exponent == 31) return std::bit_cast<float>(sign | 0x7F800000 | mantissa << 13);
  return std::bit_cast<float>(sign | (exponent - 15 + 127) << 23 | mantissa << 13);
}

void TenBitToUnorm8(const uint32_t* words, uint32_t count, float factor, uint8_t* out) {
  float sum[4] = {};
  for (uint32_t s = 0; s < count; ++s) {
    for (uint32_t c = 0; c < 3; ++c) sum[c] += float((words[s] >> (10 * c)) & 0x3FF) * (1.0f / 1023.0f);
    sum[3] += float(words[s] >> 30) * (1.0f / 3.0f);
  }
  for (uint32_t c = 0; c < 4; ++c) out[c] = uint8_t(std::floor(std::clamp(sum[c] * factor, 0.0f, 1.0f) * 255.0f + 0.5f));
}

namespace {

// Endian128 of RB_COPY_DEST_INFO on a 32- or 64-bit element (as little-endian bytes in `bytes`).
void SwapElement(uint8_t* bytes, uint32_t size, uint32_t endian) {
  if (endian >= 1 && endian <= 3) {
    for (uint32_t i = 0; i < size; i += 4) {
      uint32_t v;
      std::memcpy(&v, bytes + i, 4);
      v = GpuSwap(v, Endian(endian));
      std::memcpy(bytes + i, &v, 4);
    }
  } else if (endian == 4 && size == 8) {  // 8 in 64
    std::reverse(bytes, bytes + 8);
  }
}

// The conversion the resolve takes, from the host format and the destination format.
struct Modes {
  uint32_t dest_bytes = 0, source_bytes = 0;
  bool fixed16 = false, fixed_convert = false, ten_to_8 = false, unorm_convert = false;
};

bool ModesOf(ResolveHost host, uint32_t dest_format, Modes& m) {
  m.fixed16 = dest_format == 26 && host == ResolveHost::kRgba16Snorm;
  m.fixed_convert = host == ResolveHost::kRgba16Snorm && (dest_format == 32 || dest_format == 6);
  m.ten_to_8 = dest_format == 6 && host == ResolveHost::kRgb10A2;
  const bool half_to_8 = dest_format == 6 && host == ResolveHost::kRgba16Float;
  m.unorm_convert = !m.fixed_convert &&
                    (((dest_format == 2 || dest_format == 3 || dest_format == 7 || dest_format == 26) &&
                      (host == ResolveHost::kRgba8 || host == ResolveHost::kRgba16Float)) ||
                     half_to_8);
  if (m.unorm_convert) {
    m.dest_bytes = dest_format == 2 ? 1 : dest_format == 3 ? 2 : dest_format == 26 ? 8 : 4;
    m.source_bytes = host == ResolveHost::kRgba8 ? 4 : 8;
  } else if (m.fixed16) {
    m.dest_bytes = 8, m.source_bytes = 8;
  } else if (m.fixed_convert) {
    m.dest_bytes = dest_format == 32 ? 8 : 4, m.source_bytes = 8;
  } else if ((dest_format == 6 && host == ResolveHost::kRgba8) || m.ten_to_8) {
    m.dest_bytes = 4, m.source_bytes = 4;
  } else if (dest_format == 32 && host == ResolveHost::kRgba16Float) {
    m.dest_bytes = 8, m.source_bytes = 8;
  } else {
    return false;
  }
  return true;
}

}  // namespace

bool CpuResolveSizes(ResolveHost host, uint32_t dest_format, uint32_t& dest_bytes, uint32_t& source_bytes,
                     bool* unorm_convert) {
  Modes m;
  if (!ModesOf(host, dest_format, m)) return false;
  dest_bytes = m.dest_bytes, source_bytes = m.source_bytes;
  if (unorm_convert) *unorm_convert = m.unorm_convert;
  return true;
}

void CpuResolveToGuestReference(uint8_t* physical_, uint32_t mirror_bytes_, const CpuResolve& r, uint32_t max_threads) {
  Modes m;
  if (!ModesOf(r.host, r.dest_format, m)) return;
  const uint32_t dest_bytes = m.dest_bytes, source_bytes = m.source_bytes;
  const bool fixed16 = m.fixed16, fixed_convert = m.fixed_convert, ten_to_8 = m.ten_to_8, unorm_convert = m.unorm_convert;
  const uint32_t width = r.width, height = r.height, host_x = r.host_x, host_y = r.host_y, scale_ = r.scale;
  const uint32_t first_sample = r.first_sample, sample_count = r.sample_count;
  const uint32_t dest_format = r.dest_format, dest_endian = r.dest_endian, dest_base = r.dest_base, dest_pitch = r.dest_pitch;
  const int32_t dest_bias = r.dest_bias, x0 = int32_t(r.x0), y0 = int32_t(r.y0);
  const bool dest_swap = r.dest_swap;
  const uint32_t samples_wide = width * host_x;
  std::vector<uint8_t> resolved;
  if (unorm_convert) {
    const uint8_t* samples = r.samples;
    const float factor = std::ldexp(1.0f, dest_bias) / float(sample_count);
    const uint32_t bpp_log2 = dest_bytes == 1 ? 0 : dest_bytes == 2 ? 1 : dest_bytes == 4 ? 2 : 3;
    for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
        float value[4] = {};
        for (uint32_t s = 0; s < sample_count; ++s) {
          const uint32_t sample = first_sample + s;
          const uint8_t* texel = samples + (size_t(y * host_y + (sample & 1) * scale_) * samples_wide + x * host_x +
                                            (sample >> 1) * scale_) * source_bytes;
          for (uint32_t c = 0; c < 4; ++c) {
            if (source_bytes == 4) {
              value[c] += float(texel[c]) * (1.0f / 255.0f);
            } else {
              uint16_t half;
              std::memcpy(&half, texel + 2 * c, 2);
              value[c] += HalfToFloat(half);
            }
          }
        }
        for (float& v : value) v = std::clamp(v * factor, 0.0f, 1.0f);
        if (dest_swap) std::swap(value[0], value[2]);
        const uint32_t address = dest_base + uint32_t(TiledOffset2D(int32_t(uint32_t(x0) + x), int32_t(uint32_t(y0) + y),
                                                                    dest_pitch, bpp_log2));
        if (dest_format == 2) {
          if (address < mirror_bytes_) physical_[address] = uint8_t(std::floor(value[0] * 255.0f + 0.5f));
          continue;
        }
        const auto unorm = [&](uint32_t c, float max) { return uint32_t(std::floor(value[c] * max + 0.5f)); };
        uint8_t element[8];
        if (dest_format == 3) {
          const uint16_t packed = uint16_t(unorm(0, 31.0f) | unorm(1, 31.0f) << 5 | unorm(2, 31.0f) << 10 | unorm(3, 1.0f) << 15);
          std::memcpy(element, &packed, 2);
        } else if (dest_format == 26) {
          for (uint32_t c = 0; c < 4; ++c) {
            const uint16_t word = uint16_t(unorm(c, 65535.0f));
            std::memcpy(element + 2 * c, &word, 2);
          }
        } else if (dest_format == 6) {
          for (uint32_t c = 0; c < 4; ++c) element[c] = uint8_t(unorm(c, 255.0f));
        } else {
          const uint32_t packed = unorm(0, 1023.0f) | unorm(1, 1023.0f) << 10 | unorm(2, 1023.0f) << 20 | unorm(3, 3.0f) << 30;
          std::memcpy(element, &packed, 4);
        }
        // A 16-bit element swaps 8-in-16 on its own; 8-in-32 and 16-in-32 span two texels (below).
        if (dest_bytes != 2 || dest_endian == 1) SwapElement(element, dest_bytes, dest_endian);
        if (address + dest_bytes <= mirror_bytes_) std::memcpy(physical_ + address, element, dest_bytes);
      }
    }
    if (dest_bytes == 2 && (dest_endian == 2 || dest_endian == 3)) {
      // Each 32-bit word, two texels side by side (an even x and the next, consecutive in the tiled layout; a
      // resolve's rectangle starts at a multiple of 8).
      for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x + 1 < width; x += 2) {
          const uint32_t address = dest_base + uint32_t(TiledOffset2D(int32_t(uint32_t(x0) + x), int32_t(uint32_t(y0) + y),
                                                                      dest_pitch, 1));
          if (address + 4 > mirror_bytes_) continue;
          uint32_t word;
          std::memcpy(&word, physical_ + address, 4);
          word = GpuSwap(word, Endian(dest_endian));
          std::memcpy(physical_ + address, &word, 4);
        }
      }
    }
  } else if (fixed_convert) {
    // Each selected sample's word times 32/32767, no lower than -1, the samples summed in order, times 2^bias /
    // samples; to half floats, or clamped to 0...1 and rounded to 8 bits; red and blue swapped when asked.
    const uint8_t* samples = r.samples;
    const float factor = std::ldexp(1.0f, dest_bias) / float(sample_count);
    for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
        float value[4] = {};
        for (uint32_t s = 0; s < sample_count; ++s) {
          const uint32_t sample = first_sample + s;
          const uint8_t* texel = samples + (size_t(y * host_y + (sample & 1) * scale_) * samples_wide + x * host_x +
                                            (sample >> 1) * scale_) * source_bytes;
          for (uint32_t c = 0; c < 4; ++c) {
            int16_t word;
            std::memcpy(&word, texel + 2 * c, 2);
            value[c] += std::max(float(word) * (32.0f / 32767.0f), -1.0f);
          }
        }
        for (float& v : value) v *= factor;
        if (dest_swap) std::swap(value[0], value[2]);
        uint8_t element[8];
        if (dest_format == 32) {
          for (uint32_t c = 0; c < 4; ++c) {
            const uint16_t half = FloatToHalf(value[c]);
            std::memcpy(element + 2 * c, &half, 2);
          }
        } else {
          for (uint32_t c = 0; c < 4; ++c) element[c] = uint8_t(std::floor(std::clamp(value[c], 0.0f, 1.0f) * 255.0f + 0.5f));
        }
        SwapElement(element, dest_bytes, dest_endian);
        const uint32_t address = dest_base + uint32_t(TiledOffset2D(int32_t(uint32_t(x0) + x), int32_t(uint32_t(y0) + y),
                                                                    dest_pitch, dest_bytes == 8 ? 3 : 2));
        if (address + dest_bytes <= mirror_bytes_) std::memcpy(physical_ + address, element, dest_bytes);
      }
    }
  } else if (ten_to_8) {
    const uint8_t* samples = r.samples;
    const float factor = std::ldexp(1.0f, dest_bias) / float(sample_count);
    resolved.resize(size_t(width) * height * 4);
    for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
        uint32_t words[4] = {};
        for (uint32_t s = 0; s < sample_count; ++s) {
          const uint32_t sample = first_sample + s;
          std::memcpy(&words[s], samples + (size_t(y * host_y + (sample & 1) * scale_) * samples_wide + x * host_x +
                                            (sample >> 1) * scale_) * 4, 4);
        }
        TenBitToUnorm8(words, sample_count, factor, resolved.data() + (size_t(y) * width + x) * 4);
      }
    }
  } else if (host_x * host_y > 1) {
    const uint8_t* samples = r.samples;
    resolved.resize(size_t(width) * height * source_bytes);
    for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
        const uint8_t* taken[4];
        for (uint32_t s = 0; s < sample_count; ++s) {
          const uint32_t sample = first_sample + s;
          taken[s] = samples + (size_t(y * host_y + (sample & 1) * scale_) * samples_wide + x * host_x +
                                (sample >> 1) * scale_) * source_bytes;
        }
        uint8_t* out = resolved.data() + (size_t(y) * width + x) * source_bytes;
        if (source_bytes == 4) {
          for (uint32_t c = 0; c < 4; ++c) {
            uint32_t sum = 0;
            for (uint32_t s = 0; s < sample_count; ++s) sum += taken[s][c];
            out[c] = uint8_t((sum + sample_count / 2) / sample_count);
          }
        } else if (fixed16) {
          for (uint32_t c = 0; c < 4; ++c) {
            int32_t sum = 0;
            for (uint32_t s = 0; s < sample_count; ++s) {
              int16_t word;
              std::memcpy(&word, taken[s] + 2 * c, 2);
              sum += word;
            }
            const int16_t word = int16_t(std::lround(float(sum) / float(sample_count)));
            std::memcpy(out + 2 * c, &word, 2);
          }
        } else {
          for (uint32_t c = 0; c < 4; ++c) {
            float sum = 0.0f;
            for (uint32_t s = 0; s < sample_count; ++s) {
              uint16_t half;
              std::memcpy(&half, taken[s] + 2 * c, 2);
              sum += HalfToFloat(half);
            }
            const uint16_t half = FloatToHalf(sum / float(sample_count));
            std::memcpy(out + 2 * c, &half, 2);
          }
        }
      }
    }
  }
  if (!fixed_convert && !unorm_convert) {
    const uint8_t* src = resolved.empty() ? r.samples : resolved.data();
    const float scale = std::ldexp(1.0f, dest_bias);
    const uint32_t bpp_log2 = dest_bytes == 8 ? 3 : 2;
    if (dest_bytes == 4 && !dest_bias && !dest_swap) {
      // The common case (a 32-bit target copied as it is): in the Xenos tiling, 4 texels starting at a multiple of
      // 4 in x are contiguous, so rows go 16 bytes at a time; the rows are spread over threads.
      auto rows = [&](uint32_t first, uint32_t last) {
        for (uint32_t y = first; y < last; ++y) {
          const uint32_t ty = uint32_t(y0) + y;
          for (uint32_t x = 0; x + 4 <= width; x += 4) {
            const uint32_t address = dest_base + uint32_t(TiledOffset2D(int32_t(uint32_t(x0) + x), int32_t(ty), dest_pitch, 2));
            if (address + 16 > mirror_bytes_) continue;
            uint32_t run[4];
            std::memcpy(run, src + (size_t(y) * width + x) * 4, 16);
            for (uint32_t& v : run) v = GpuSwap(v, Endian(dest_endian <= 3 ? dest_endian : 0));
            std::memcpy(physical_ + address, run, 16);
          }
        }
      };
      const uint32_t threads = std::clamp<uint32_t>(std::thread::hardware_concurrency(), 1, std::max(max_threads, 1u));
      std::vector<std::thread> workers;
      const uint32_t step = (height + threads - 1) / threads;
      for (uint32_t t = 1; t < threads && t * step < height; ++t) workers.emplace_back(rows, t * step, std::min(height, (t + 1) * step));
      rows(0, std::min(height, step));
      for (std::thread& w : workers) w.join();
    } else for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
        uint8_t element[8];
        const uint8_t* texel = src + (size_t(y) * width + x) * source_bytes;
        if (dest_bytes == 4) {
          uint8_t c[4];
          for (int i = 0; i < 4; ++i) {
            // (A converted 10-bit texel has its bias already.)
            c[i] = dest_bias && !ten_to_8 ? uint8_t(std::clamp(std::lround(texel[i] * scale), 0L, 255L)) : texel[i];
          }
          if (dest_swap) std::swap(c[0], c[2]);
          std::memcpy(element, c, 4);  // component 0 in the low byte, as the GPU writes
        } else {
          uint16_t c[4];
          std::memcpy(c, texel, 8);
          if (fixed16) {
            // The guest value (-32...32, a 32nd of it held) times 2^bias, written as 16-bit unorm: 0...1 to 0...65535.
            for (uint16_t& w : c) {
              const float value = float(int16_t(w)) * (32.0f / 32767.0f) * scale;
              w = uint16_t(std::lround(std::clamp(value, 0.0f, 1.0f) * 65535.0f));
            }
          } else if (dest_bias) {
            for (uint16_t& h : c) h = FloatToHalf(HalfToFloat(h) * scale);
          }
          if (dest_swap) std::swap(c[0], c[2]);
          std::memcpy(element, c, 8);
        }
        SwapElement(element, dest_bytes, dest_endian);
        const uint32_t tx = uint32_t(x0) + x, ty = uint32_t(y0) + y;
        const uint32_t address = dest_base + uint32_t(TiledOffset2D(int32_t(tx), int32_t(ty), dest_pitch, bpp_log2));
        if (address + dest_bytes <= mirror_bytes_) std::memcpy(physical_ + address, element, dest_bytes);
      }
    }
  }
}

namespace {

// The destination element of a texel the final step takes as it is (dest_bytes == source_bytes): the exponent bias,
// k_16_16_16_16's unorm from the fixed-point target, the red/blue swap; no byte order (the tiled write applies it).
inline void FinalElement(const uint8_t* texel, uint8_t* element, const Modes& m, const CpuResolve& r, float scale) {
  if (m.dest_bytes == 4) {
    uint8_t c[4];
    for (int i = 0; i < 4; ++i) {
      c[i] = r.dest_bias && !m.ten_to_8 ? uint8_t(std::clamp(std::lround(texel[i] * scale), 0L, 255L)) : texel[i];
    }
    if (r.dest_swap) std::swap(c[0], c[2]);
    std::memcpy(element, c, 4);
  } else {
    uint16_t c[4];
    std::memcpy(c, texel, 8);
    if (m.fixed16) {
      for (uint16_t& w : c) {
        const float value = float(int16_t(w)) * (32.0f / 32767.0f) * scale;
        w = uint16_t(std::lround(std::clamp(value, 0.0f, 1.0f) * 65535.0f));
      }
    } else if (r.dest_bias) {
      for (uint16_t& h : c) h = FloatToHalf(HalfToFloat(h) * scale);
    }
    if (r.dest_swap) std::swap(c[0], c[2]);
    std::memcpy(element, c, 8);
  }
}

// The packed destination element of a unorm conversion from its components' integer values (each within 0...max).
inline void PackUnorm(const uint32_t* q, uint32_t dest_format, uint8_t* element) {
  if (dest_format == 3) {
    const uint16_t packed = uint16_t(q[0] | q[1] << 5 | q[2] << 10 | q[3] << 15);
    std::memcpy(element, &packed, 2);
  } else if (dest_format == 26) {
    for (uint32_t c = 0; c < 4; ++c) {
      const uint16_t word = uint16_t(q[c]);
      std::memcpy(element + 2 * c, &word, 2);
    }
  } else if (dest_format == 6) {
    for (uint32_t c = 0; c < 4; ++c) element[c] = uint8_t(q[c]);
  } else {
    const uint32_t packed = q[0] | q[1] << 10 | q[2] << 20 | q[3] << 30;
    std::memcpy(element, &packed, 4);
  }
}

constexpr float UnormMax(uint32_t dest_format, uint32_t c) {
  return dest_format == 2 || dest_format == 6 ? 255.0f
         : dest_format == 3                   ? (c == 3 ? 1.0f : 31.0f)
         : dest_format == 26                  ? 65535.0f
                                              : (c == 3 ? 3.0f : 1023.0f);
}

}  // namespace

void CpuResolveToGuest(uint8_t* physical, uint32_t mirror_bytes, const CpuResolve& r, std::vector<uint8_t>& scratch) {
  Modes m;
  if (!ModesOf(r.host, r.dest_format, m) || !r.width || !r.height) return;
  const uint32_t dest_bytes = m.dest_bytes, source_bytes = m.source_bytes;
  const uint32_t bpp_log2 = dest_bytes == 1 ? 0 : dest_bytes == 2 ? 1 : dest_bytes == 4 ? 2 : 3;
  // Every texel's address within guest memory and below 2^32: the rows of 32-row tiles the rectangle reaches.
  const uint32_t pitch = (r.dest_pitch + 31) & ~31u;
  // 1- and 2-byte elements: the macro tile's low bits move into the bank bits, up to 4 KB past the tiles' bytes.
  const uint64_t extent = (uint64_t(pitch) * ((uint64_t(r.y0) + r.height + 31) & ~uint64_t(31)) << bpp_log2) +
                          (bpp_log2 < 2 ? 4096 : 0);
  if (uint64_t(r.x0) + r.width > pitch || uint64_t(r.dest_base) + extent > mirror_bytes) {
    return CpuResolveToGuestReference(physical, mirror_bytes, r, 1);
  }

  const bool final_step = !m.fixed_convert && !m.unorm_convert;
  // A 32-bit copy as it is writes whole runs of 4 texels only.
  const uint32_t width = final_step && dest_bytes == 4 && !r.dest_bias && !r.dest_swap ? r.width & ~3u : r.width;
  if (!width) return;
  const uint32_t samples_wide = r.width * r.host_x;
  WriteBack w;
  w.base = r.dest_base, w.x = r.x0, w.pitch = r.dest_pitch, w.endian = r.dest_endian, w.element = dest_bytes;
  w.width = width;
  const auto write = [&](const uint8_t* rows, uint32_t y, uint32_t count) {
    w.y = r.y0 + y, w.height = count;
    if (dest_bytes == 2) {
      WriteTiledSmall(physical, mirror_bytes, rows, w);
    } else {
      WriteBackTiled(physical, mirror_bytes, rows, w);
    }
  };

  // The target's texels as they are, only the byte order to apply: written straight from the read-back.
  if (final_step && !m.ten_to_8 && r.host_x * r.host_y == 1 && !m.fixed16 && !r.dest_bias && !r.dest_swap && width == r.width) {
    write(r.samples, 0, r.height);
    return;
  }

  const size_t row_bytes = size_t(width) * dest_bytes;
  if (scratch.size() < 2 * row_bytes) scratch.resize(2 * row_bytes);
  const auto texel_at = [&](uint32_t x, uint32_t y, uint32_t sample) {
    return r.samples + (size_t(y * r.host_y + (sample & 1) * r.scale) * samples_wide + x * r.host_x + (sample >> 1) * r.scale) *
                           source_bytes;
  };
  const float factor = std::ldexp(1.0f, r.dest_bias) / float(r.sample_count);
  const float scale = std::ldexp(1.0f, r.dest_bias);
  // One sample of 8-bit components to a unorm destination: each component's value a function of its byte alone (a
  // table of 256 when the rectangle has more texels than that several times over).
  const bool lut = m.unorm_convert && source_bytes == 4 && r.sample_count == 1 && uint64_t(width) * r.height >= 1024;
  uint32_t table[4][256];
  uint32_t component[4] = {0, 1, 2, 3};  // the source component of each destination one
  if (r.dest_swap) component[0] = 2, component[2] = 0;
  if (lut) {
    for (uint32_t t = 0; t < 256; ++t) {
      float v = 0.0f;
      v += float(uint8_t(t)) * (1.0f / 255.0f);
      v = std::clamp(v * factor, 0.0f, 1.0f);
      for (uint32_t c = 0; c < 4; ++c) table[c][t] = uint32_t(std::floor(v * UnormMax(r.dest_format, c) + 0.5f));
    }
  }
  // One sample of a 10-bit target to 8 bits: each component's byte a function of its 10 (alpha 2) bits alone.
  const bool ten_lut = m.ten_to_8 && r.sample_count == 1 && uint64_t(width) * r.height >= 4096;
  uint8_t ten_table[1024], alpha_table[4];
  if (ten_lut) {
    for (uint32_t t = 0; t < 1024; ++t) {
      float v = 0.0f;
      v += float(t) * (1.0f / 1023.0f);
      ten_table[t] = uint8_t(std::floor(std::clamp(v * factor, 0.0f, 1.0f) * 255.0f + 0.5f));
    }
    for (uint32_t t = 0; t < 4; ++t) {
      float v = 0.0f;
      v += float(t) * (1.0f / 3.0f);
      alpha_table[t] = uint8_t(std::floor(std::clamp(v * factor, 0.0f, 1.0f) * 255.0f + 0.5f));
    }
  }

  const auto convert_row = [&](uint32_t y, uint8_t* out) {
    if (lut) {
      const uint8_t* texel = texel_at(0, y, r.first_sample);
      const size_t step = size_t(r.host_x) * 4;
      if (r.dest_format == 2) {
        const uint32_t* t0 = table[0];
        const uint32_t c0 = component[0];
        for (uint32_t x = 0; x < width; ++x, texel += step) out[x] = uint8_t(t0[texel[c0]]);
        return;
      }
      for (uint32_t x = 0; x < width; ++x, texel += step) {
        uint32_t q[4];
        for (uint32_t c = 0; c < 4; ++c) q[c] = table[c][texel[component[c]]];
        PackUnorm(q, r.dest_format, out + size_t(x) * dest_bytes);
      }
    } else if (m.unorm_convert && r.dest_format == 2) {
      // k_8: the one component it keeps (the third with the swap).
      const uint32_t c0 = component[0];
      if (source_bytes == 4) {
        const uint8_t* p[4];
        for (uint32_t s = 0; s < r.sample_count; ++s) p[s] = texel_at(0, y, r.first_sample + s) + c0;
        const size_t step = size_t(r.host_x) * 4;
        for (uint32_t x = 0; x < width; ++x) {
          float v = 0.0f;
          for (uint32_t s = 0; s < r.sample_count; ++s) v += float(p[s][x * step]) * (1.0f / 255.0f);
          v = std::clamp(v * factor, 0.0f, 1.0f);
          out[x] = uint8_t(std::floor(v * 255.0f + 0.5f));
        }
      } else {
        for (uint32_t x = 0; x < width; ++x) {
          float v = 0.0f;
          for (uint32_t s = 0; s < r.sample_count; ++s) {
            uint16_t half;
            std::memcpy(&half, texel_at(x, y, r.first_sample + s) + 2 * c0, 2);
            v += HalfToFloat(half);
          }
          v = std::clamp(v * factor, 0.0f, 1.0f);
          out[x] = uint8_t(std::floor(v * 255.0f + 0.5f));
        }
      }
    } else if (m.unorm_convert) {
      for (uint32_t x = 0; x < width; ++x) {
        float value[4] = {};
        for (uint32_t s = 0; s < r.sample_count; ++s) {
          const uint8_t* texel = texel_at(x, y, r.first_sample + s);
          for (uint32_t c = 0; c < 4; ++c) {
            if (source_bytes == 4) {
              value[c] += float(texel[c]) * (1.0f / 255.0f);
            } else {
              uint16_t half;
              std::memcpy(&half, texel + 2 * c, 2);
              value[c] += HalfToFloat(half);
            }
          }
        }
        for (float& v : value) v = std::clamp(v * factor, 0.0f, 1.0f);
        if (r.dest_swap) std::swap(value[0], value[2]);
        if (r.dest_format == 2) {
          out[x] = uint8_t(std::floor(value[0] * 255.0f + 0.5f));
          continue;
        }
        uint32_t q[4];
        for (uint32_t c = 0; c < 4; ++c) q[c] = uint32_t(std::floor(value[c] * UnormMax(r.dest_format, c) + 0.5f));
        PackUnorm(q, r.dest_format, out + size_t(x) * dest_bytes);
      }
    } else if (m.fixed_convert) {
      for (uint32_t x = 0; x < width; ++x) {
        float value[4] = {};
        for (uint32_t s = 0; s < r.sample_count; ++s) {
          const uint8_t* texel = texel_at(x, y, r.first_sample + s);
          for (uint32_t c = 0; c < 4; ++c) {
            int16_t word;
            std::memcpy(&word, texel + 2 * c, 2);
            value[c] += std::max(float(word) * (32.0f / 32767.0f), -1.0f);
          }
        }
        for (float& v : value) v *= factor;
        if (r.dest_swap) std::swap(value[0], value[2]);
        uint8_t* element = out + size_t(x) * dest_bytes;
        if (r.dest_format == 32) {
          for (uint32_t c = 0; c < 4; ++c) {
            const uint16_t half = FloatToHalf(value[c]);
            std::memcpy(element + 2 * c, &half, 2);
          }
        } else {
          for (uint32_t c = 0; c < 4; ++c) element[c] = uint8_t(std::floor(std::clamp(value[c], 0.0f, 1.0f) * 255.0f + 0.5f));
        }
      }
    } else if (ten_lut) {
      const uint8_t* p = texel_at(0, y, r.first_sample);
      const size_t step = size_t(r.host_x) * 4;
      const uint32_t c0 = r.dest_swap ? 20 : 0, c2 = r.dest_swap ? 0 : 20;
      for (uint32_t x = 0; x < width; ++x) {
        uint32_t w;
        std::memcpy(&w, p + x * step, 4);
        uint8_t* o = out + 4 * size_t(x);
        o[0] = ten_table[(w >> c0) & 0x3FF], o[1] = ten_table[(w >> 10) & 0x3FF], o[2] = ten_table[(w >> c2) & 0x3FF];
        o[3] = alpha_table[w >> 30];
      }
    } else if (!m.ten_to_8 && r.host_x * r.host_y == 1 && source_bytes == 4 && !r.dest_bias) {
      // 8-bit components as they are, red and blue swapped.
      const uint8_t* p = r.samples + size_t(y) * r.width * 4;
      std::memcpy(out, p, size_t(width) * 4);
      if (r.dest_swap) {
        for (uint32_t x = 0; x < width; ++x) std::swap(out[4 * size_t(x)], out[4 * size_t(x) + 2]);
      }
    } else if (!m.ten_to_8 && r.host_x * r.host_y > 1 && source_bytes == 4) {
      // 8-bit components averaged as integers, a row at a time; then the bias or the swap.
      const uint8_t* p[4];
      for (uint32_t s = 0; s < r.sample_count; ++s) p[s] = texel_at(0, y, r.first_sample + s);
      const size_t bytes = size_t(width) * 4;
      if (r.sample_count == 1) {
        if (r.host_x == 1) {
          std::memcpy(out, p[0], bytes);
        } else {
          for (uint32_t x = 0; x < width; ++x) std::memcpy(out + 4 * size_t(x), p[0] + size_t(x) * r.host_x * 4, 4);
        }
      } else if (r.sample_count == 2 && r.host_x == 1) {
        const uint8_t* a = p[0];
        const uint8_t* b = p[1];
        for (size_t i = 0; i < bytes; ++i) out[i] = uint8_t((uint32_t(a[i]) + b[i] + 1) >> 1);
      } else {
        const uint32_t n = r.sample_count, half = n / 2;
        const size_t step = size_t(r.host_x) * 4;
        for (uint32_t x = 0; x < width; ++x) {
          for (uint32_t c = 0; c < 4; ++c) {
            uint32_t sum = 0;
            for (uint32_t s = 0; s < n; ++s) sum += p[s][x * step + c];
            out[4 * size_t(x) + c] = uint8_t((sum + half) / n);
          }
        }
      }
      if (r.dest_bias) {
        for (uint32_t x = 0; x < width; ++x) FinalElement(out + 4 * size_t(x), out + 4 * size_t(x), m, r, scale);
      } else if (r.dest_swap) {
        for (uint32_t x = 0; x < width; ++x) std::swap(out[4 * size_t(x)], out[4 * size_t(x) + 2]);
      }
    } else {
      for (uint32_t x = 0; x < width; ++x) {
        alignas(8) uint8_t texel[8];
        const uint8_t* from = texel;
        if (m.ten_to_8) {
          uint32_t words[4] = {};
          for (uint32_t s = 0; s < r.sample_count; ++s) std::memcpy(&words[s], texel_at(x, y, r.first_sample + s), 4);
          TenBitToUnorm8(words, r.sample_count, factor, texel);
        } else if (r.host_x * r.host_y > 1) {
          const uint8_t* taken[4];
          for (uint32_t s = 0; s < r.sample_count; ++s) taken[s] = texel_at(x, y, r.first_sample + s);
          if (source_bytes == 4) {
            for (uint32_t c = 0; c < 4; ++c) {
              uint32_t sum = 0;
              for (uint32_t s = 0; s < r.sample_count; ++s) sum += taken[s][c];
              texel[c] = uint8_t((sum + r.sample_count / 2) / r.sample_count);
            }
          } else if (m.fixed16) {
            for (uint32_t c = 0; c < 4; ++c) {
              int32_t sum = 0;
              for (uint32_t s = 0; s < r.sample_count; ++s) {
                int16_t word;
                std::memcpy(&word, taken[s] + 2 * c, 2);
                sum += word;
              }
              const int16_t word = int16_t(std::lround(float(sum) / float(r.sample_count)));
              std::memcpy(texel + 2 * c, &word, 2);
            }
          } else {
            for (uint32_t c = 0; c < 4; ++c) {
              float sum = 0.0f;
              for (uint32_t s = 0; s < r.sample_count; ++s) {
                uint16_t half;
                std::memcpy(&half, taken[s] + 2 * c, 2);
                sum += HalfToFloat(half);
              }
              const uint16_t half = FloatToHalf(sum / float(r.sample_count));
              std::memcpy(texel + 2 * c, &half, 2);
            }
          }
        } else {
          from = r.samples + (size_t(y) * r.width + x) * source_bytes;
        }
        FinalElement(from, out + size_t(x) * dest_bytes, m, r, scale);
      }
    }
    if (dest_bytes == 2 && r.dest_endian == 1) {
      for (uint32_t x = 0; x < width; ++x) std::swap(out[2 * x], out[2 * x + 1]);
    } else if (dest_bytes == 2 && (r.dest_endian == 2 || r.dest_endian == 3)) {
      for (uint32_t x = 0; x + 1 < width; x += 2) {
        uint32_t word;
        std::memcpy(&word, out + 2 * size_t(x), 4);
        word = GpuSwap(word, Endian(r.dest_endian));
        std::memcpy(out + 2 * size_t(x), &word, 4);
      }
    }
  };

  // Row pairs (the destination's rectangle starts at an even row): a 64-byte line of the tiling holds both rows.
  uint8_t* rows = scratch.data();
  for (uint32_t y = 0; y < r.height;) {
    const uint32_t count = y + 1 < r.height && ((r.y0 + y) & 1) == 0 ? 2 : 1;
    for (uint32_t i = 0; i < count; ++i) convert_row(y + i, rows + i * row_bytes);
    write(rows, y, count);
    y += count;
  }
}

}  // namespace any360::gfx::vk
