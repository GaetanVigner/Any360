// Compression ratio against decode speed for streamed assets: LZX (any360::sys's decoder, the data from cabinet.dll at
// 2^15 and 2^17 windows) and Zstandard at several levels, on 256 KB units (what a title streams at a time).
//   bench_codecs <stream.pak> <font.dds> <code.exe> <text file>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "any360/sys/ldi.h"
#include "lzx_cab.h"
#include "zstd.h"
#include "lz4.h"
#include "lz4hc.h"

using Bytes = std::vector<uint8_t>;
namespace cab = any360::test::cab;

namespace {

Bytes ReadFile(const std::string& path, size_t offset = 0, size_t max = ~size_t(0)) {
  std::ifstream f(path, std::ios::binary);
  f.seekg(0, std::ios::end);
  const size_t size = size_t(f.tellg());
  if (offset >= size) return {};
  const size_t n = std::min(max, size - offset);
  Bytes b(n);
  f.seekg(std::streamoff(offset));
  f.read(reinterpret_cast<char*>(b.data()), std::streamsize(n));
  return b;
}

uint32_t Get32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;
}

struct Corpus {
  std::string name;
  std::vector<Bytes> units;
};

// The bench's stream pack: slot 0 (8888 textures, console layout, stored raw), slot 1 (DXT5 textures, LZX, decoded
// here), the blobs (slots 2 and 3).
void FromPack(const Bytes& pack, Corpus& tex8888, Corpus& dxt5, Corpus& blobs) {
  const uint32_t count = Get32(pack.data() + 12);
  any360::sys::LzxDecoder lzx;
  lzx.Init(15);
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* e = pack.data() + 16 + 24 * i;
    const uint32_t offset = Get32(e), stored = Get32(e + 4), raw = Get32(e + 8), kind = Get32(e + 12), chunks = Get32(e + 20);
    if (kind == 0) {
      tex8888.units.emplace_back(pack.begin() + offset, pack.begin() + offset + raw);
    } else if (kind == 2) {
      blobs.units.emplace_back(pack.begin() + offset, pack.begin() + offset + raw);
    } else {
      Bytes out(raw);
      lzx.Reset();
      size_t at = offset, to = 0;
      for (uint32_t c = 0; c < chunks; ++c) {
        uint16_t sizes[2];
        std::memcpy(sizes, pack.data() + at, 4);
        lzx.Decompress(pack.data() + at + 4, sizes[0], out.data() + to, sizes[1]);
        at += 4 + sizes[0], to += sizes[1];
      }
      (void)stored;
      dxt5.units.push_back(std::move(out));
    }
  }
}

Corpus Split(const std::string& name, const Bytes& data, size_t unit = 256 * 1024, size_t max_units = 32) {
  Corpus c{name, {}};
  for (size_t at = 0; at + unit <= data.size() && c.units.size() < max_units; at += unit) {
    c.units.emplace_back(data.begin() + at, data.begin() + at + unit);
  }
  return c;
}

template <class F>
double MedianMs(F&& f, int passes = 7) {
  std::vector<double> t;
  for (int p = 0; p < passes; ++p) {
    const auto start = std::chrono::steady_clock::now();
    f();
    t.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  }
  std::sort(t.begin(), t.end());
  return t[t.size() / 2];
}

void Row(const char* corpus, const char* codec, size_t raw, size_t packed, double decode_ms) {
  std::printf("  %-12s %-14s ratio %5.2f  decode %7.0f MB/s  (%.3f ms a 256 KB unit)\n", corpus, codec,
              double(raw) / double(packed), double(raw) / 1e6 / (decode_ms / 1e3),
              decode_ms / (double(raw) / (256.0 * 1024.0)));
}

void Measure(const Corpus& c) {
  size_t raw = 0;
  for (const Bytes& u : c.units) raw += u.size();
  for (uint32_t bits : {15u, 17u}) {
    std::vector<std::vector<cab::Chunk>> packed;
    size_t bytes = 0;
    for (const Bytes& u : c.units) {
      packed.push_back(cab::CabChunks(u, bits));
      for (const cab::Chunk& k : packed.back()) bytes += 4 + k.data.size();
    }
    any360::sys::LzxDecoder lzx;
    lzx.Init(bits);
    Bytes out(256 * 1024 + 64);
    const double ms = MedianMs([&] {
      for (size_t i = 0; i < packed.size(); ++i) {
        lzx.Reset();
        size_t to = 0;
        for (const cab::Chunk& k : packed[i]) {
          if (out.size() < to + k.frame) out.resize(to + k.frame);
          lzx.Decompress(k.data.data(), k.data.size(), out.data() + to, k.frame);
          to += k.frame;
        }
      }
    });
    char name[32];
    std::snprintf(name, sizeof name, "LZX 2^%u", bits);
    Row(c.name.c_str(), name, raw, bytes, ms);
  }
  ZSTD_DCtx* d = ZSTD_createDCtx();
  ZSTD_CCtx* z = ZSTD_createCCtx();
  for (int level : {-5, -1, 1, 3, 9, 19, 22}) {
    std::vector<Bytes> packed;
    size_t bytes = 0;
    for (const Bytes& u : c.units) {
      Bytes p(ZSTD_compressBound(u.size()));
      ZSTD_CCtx_reset(z, ZSTD_reset_session_and_parameters);
      ZSTD_CCtx_setParameter(z, ZSTD_c_compressionLevel, level);
      const size_t n = ZSTD_compress2(z, p.data(), p.size(), u.data(), u.size());
      p.resize(n);
      bytes += n;
      packed.push_back(std::move(p));
    }
    size_t largest = 0;
    for (const Bytes& u : c.units) largest = std::max(largest, u.size());
    Bytes out(largest);
    const double ms = MedianMs([&] {
      for (size_t i = 0; i < packed.size(); ++i) {
        ZSTD_decompressDCtx(d, out.data(), out.size(), packed[i].data(), packed[i].size());
      }
    });
    char name[32];
    std::snprintf(name, sizeof name, "zstd %d", level);
    Row(c.name.c_str(), name, raw, bytes, ms);
  }
  ZSTD_freeCCtx(z);
  ZSTD_freeDCtx(d);
  // LZ4: the fast compressor (acceleration 1), then LZ4-HC at levels 9 and 12 (its best).
  for (int level : {0, 9, 12}) {
    std::vector<Bytes> packed;
    size_t bytes = 0;
    for (const Bytes& u : c.units) {
      Bytes p(size_t(LZ4_compressBound(int(u.size()))));
      const int n = level == 0 ? LZ4_compress_default(reinterpret_cast<const char*>(u.data()), reinterpret_cast<char*>(p.data()),
                                                      int(u.size()), int(p.size()))
                               : LZ4_compress_HC(reinterpret_cast<const char*>(u.data()), reinterpret_cast<char*>(p.data()),
                                                 int(u.size()), int(p.size()), level);
      p.resize(size_t(n));
      bytes += size_t(n);
      packed.push_back(std::move(p));
    }
    size_t largest = 0;
    for (const Bytes& u : c.units) largest = std::max(largest, u.size());
    Bytes out(largest);
    const double ms = MedianMs([&] {
      for (size_t i = 0; i < packed.size(); ++i) {
        LZ4_decompress_safe(reinterpret_cast<const char*>(packed[i].data()), reinterpret_cast<char*>(out.data()),
                            int(packed[i].size()), int(c.units[i].size()));
      }
    });
    char name[32];
    std::snprintf(name, sizeof name, level == 0 ? "lz4" : "lz4hc %d", level);
    Row(c.name.c_str(), name, raw, bytes, ms);
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 5) {
    std::printf("usage: bench_codecs <stream.pak> <font.dds> <code.exe> <text>\n");
    return 2;
  }
  Corpus tex8888{"bench 8888", {}}, dxt5{"bench DXT5", {}}, blobs{"bench blobs", {}};
  FromPack(ReadFile(argv[1]), tex8888, dxt5, blobs);
  tex8888.units.resize(std::min<size_t>(tex8888.units.size(), 16));
  std::vector<Corpus> corpora = {dxt5, tex8888, Split("font DDS", ReadFile(argv[2])),
                                 Split("x64 code", ReadFile(argv[3], 16u << 20, 8u << 20)), Split("text", ReadFile(argv[4]))};
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  std::printf("compression ratio and single-thread decode speed (median of 7 passes), 256 KB units:\n");
  for (const Corpus& c : corpora) {
    if (!c.units.empty()) Measure(c);
  }
  return 0;
}
