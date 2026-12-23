// The asset pack without a game: synthetic textures of every handled format, byte order and layout (tiled, linear, mip
// levels, packed tails, odd sizes, padding zero and not) whose clean form is compared with a block-by-block reference
// and whose rebuilt bytes, whole and by random ranges, are compared with the originals; the recipes and formats that are
// refused, by name; Turn 10's two texture files; zip archives, sound and damaged; packs missing, stale, cut at every
// length, with every byte changed; the converter and its check end to end, the same pack whatever the thread count.
// `--bench`: the rebuild against the untiling and a plain copy, ns, GB/s and allocations a call.
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "any360/assets/converter.h"
#include "any360/assets/turn10_textures.h"
#include "any360/gfx/vulkan/textures.h"
#include "any360/sys/alloc_meter.h"

namespace {

using namespace any360;
using namespace any360::assets;
using Bytes = std::vector<uint8_t>;

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

uint64_t g_rng = 0x9E3779B97F4A7C15ull;
uint32_t Rand() {
  g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17;
  return uint32_t(g_rng >> 16);
}
void Fill(Bytes& b) {
  for (uint8_t& v : b) v = uint8_t(Rand());
}

constexpr uint32_t kFormats[] = {2,  3,  4,  5,  6,  7,  8,  10, 11, 12, 15, 16, 17, 18, 19, 20, 22, 23, 24, 25, 26,
                                 27, 28, 29, 30, 31, 32, 36, 37, 38, 49, 50, 51, 52, 53, 54, 55, 56, 58, 59, 60, 61};
constexpr uint32_t kBase = 0x1000;

struct Shape {
  uint32_t format = 6, endian = 2, tiled = 1, width = 64, height = 64, levels = 1, packed = 1, pitch = 0;
};
std::string Describe(const Shape& s) {
  char b[160];
  std::snprintf(b, sizeof(b), "format %u endian %u tiled %u %ux%u levels %u packed %u pitch %u", s.format, s.endian, s.tiled, s.width,
                s.height, s.levels, s.packed, s.pitch);
  return b;
}

// The fetch constant of a texture at kBase, its mips on the next 4 KB after the base level; `end`: past its last byte.
void MakeFetch(const Shape& s, uint32_t (&d)[6], uint32_t& mips, uint32_t& end) {
  const uint32_t pitch = s.pitch ? s.pitch : (s.width + 31) & ~31u;
  d[0] = 2u | pitch / 32 << 22 | s.tiled << 31;
  d[1] = s.format | s.endian << 6 | kBase;
  d[2] = (s.width - 1) | (s.height - 1) << 13;
  d[3] = 0xD10;
  d[4] = (s.levels - 1) << 6;
  d[5] = 1u << 9 | s.packed << 11;
  const gfx::vk::TextureFormatInfo& info = *gfx::vk::GuestTextureFormat(s.format);
  const gfx::vk::LevelPlacement base = PlaceLevel(gfx::vk::TextureFetch::Parse(d), info, 0);
  mips = end = kBase + base.extent_bytes;
  if (s.levels > 1) d[5] |= mips;
  for (uint32_t level = 1; level < s.levels; ++level) {
    const gfx::vk::LevelPlacement p = PlaceLevel(gfx::vk::TextureFetch::Parse(d), info, level);
    end = std::max(end, p.address + p.extent_bytes);
  }
}

uint32_t LevelsOf(uint32_t width, uint32_t height) { return 32 - uint32_t(std::countl_zero(std::max(width, height))); }

// A level's blocks read one byte at a time: the reference for the clean form.
Bytes ReferenceLevel(const uint8_t* payload, uint32_t origin, const uint32_t (&d)[6], uint32_t level) {
  const gfx::vk::TextureFetch t = gfx::vk::TextureFetch::Parse(d);
  const gfx::vk::TextureFormatInfo& info = *gfx::vk::GuestTextureFormat(t.format);
  const gfx::vk::LevelPlacement p = PlaceLevel(t, info, level);
  const uint32_t bpb = info.block_bytes, bw = (std::max(t.width >> level, 1u) + info.block_size - 1) / info.block_size;
  const uint32_t bh = (std::max(t.height >> level, 1u) + info.block_rows() - 1) / info.block_rows();
  static constexpr uint32_t kFlip[4] = {0, 1, 3, 2};  // the byte order's effect on a byte's place in its word
  Bytes out;
  for (uint32_t y = 0; y < bh; ++y) {
    for (uint32_t x = 0; x < bw; ++x) {
      const uint32_t offset = t.tiled ? uint32_t(gfx::vk::TiledOffset2D(int32_t(x + p.x), int32_t(y + p.y), p.pitch_blocks, uint32_t(std::countr_zero(bpb))))
                                      : (y + p.y) * p.row_pitch + (x + p.x) * bpb;
      for (uint32_t i = 0; i < bpb; ++i) out.push_back(payload[((p.address + offset + i) ^ kFlip[t.endian]) - origin]);
    }
  }
  return out;
}

bool SameRecipe(const TextureRecipe& a, const TextureRecipe& b) {
  if (a.runs.size() != b.runs.size()) return false;
  for (size_t i = 0; i < a.runs.size(); ++i) {
    if (a.runs[i].at != b.runs[i].at || a.runs[i].size != b.runs[i].size) return false;
  }
  return a.head == b.head && a.first == b.first && a.last == b.last && a.origin == b.origin && a.payload == b.payload &&
         a.clean_bytes == b.clean_bytes && !std::memcmp(a.fetch, b.fetch, sizeof(a.fetch)) && a.level_hashes == b.level_hashes &&
         a.head_bytes == b.head_bytes && a.run_bytes == b.run_bytes;
}

uint32_t g_textures = 0, g_ranges = 0;

// `file`: a header of `head` bytes and the levels [first, last] of the texture, from the address `origin`.
void CheckTexture(const Shape& s, const Bytes& file, const uint32_t (&d)[6], uint32_t head, uint32_t origin, uint32_t first,
                  uint32_t last, bool zero_padding) {
  TextureRecipe r;
  r.head = head, r.origin = origin, r.first = first, r.last = last;
  std::memcpy(r.fetch, d, sizeof(r.fetch));
  Bytes clean, scratch;
  const char* why = ConvertTexture(file, r, clean, scratch);
  if (why) {
    std::printf("%s: refused: %s\n", Describe(s).c_str(), why);
    ++g_failures;
    return;
  }
  ++g_textures;
  bool good = clean.size() == r.clean_bytes && r.level_hashes.size() == last - first + 1;
  const gfx::vk::TextureFetch t = gfx::vk::TextureFetch::Parse(d);
  for (uint32_t level = first; level <= last && good; ++level) {
    const CleanLevel c = FindCleanLevel(r, level);
    const Bytes want = ReferenceLevel(file.data() + head, origin, d, level);
    good = c.at % 16 == 0 && c.bytes == want.size() && c.at + c.bytes <= clean.size() && !std::memcmp(&clean[c.at], want.data(), want.size());
    const gfx::vk::LevelPlacement p = PlaceLevel(t, *gfx::vk::GuestTextureFormat(t.format), level);
    good = good && r.level_hashes[level - first] == gfx::vk::TextureMemoryHash(file.data() + head + (p.address - origin), p.extent_bytes);
  }
  if (!good) std::printf("%s: clean form differs from the reference\n", Describe(s).c_str()), ++g_failures;
  if (zero_padding && (!r.runs.empty() || !r.run_bytes.empty())) std::printf("%s: zero padding kept\n", Describe(s).c_str()), ++g_failures;

  Bytes saved;
  SaveRecipe(r, saved);
  TextureRecipe loaded;
  if (saved.size() % 16 || !LoadRecipe(saved, loaded) || !SameRecipe(r, loaded)) {
    std::printf("%s: recipe not read back\n", Describe(s).c_str()), ++g_failures;
    return;
  }
  // Whole, then ranges: every byte in the range right, none outside touched.
  for (int k = 0; k < 9; ++k) {
    const uint32_t size = uint32_t(file.size());
    uint32_t from = 0, bytes = size;
    if (k == 1) bytes = std::min(size, 28u);
    if (k > 1) from = Rand() % size, bytes = k < 5 ? Rand() % (size - from + 1) : std::min(size - from, Rand() % 40);
    if (k == 8) from = Rand() % size & ~4095u, bytes = std::min(size - from, 4096u);
    Bytes out(bytes + 64, 0xC3);
    RebuildTexture(loaded, clean.data(), from, std::span(out).subspan(32, bytes));
    const bool guards = std::all_of(out.begin(), out.begin() + 32, [](uint8_t v) { return v == 0xC3; }) &&
                        std::all_of(out.end() - 32, out.end(), [](uint8_t v) { return v == 0xC3; });
    if (!guards || (bytes && std::memcmp(&out[32], &file[from], bytes))) {
      std::printf("%s: bytes [%u, +%u) of %u differ%s\n", Describe(s).c_str(), from, bytes, size, guards ? "" : ", written outside");
      ++g_failures;
      return;
    }
    ++g_ranges;
  }
}

void CheckShape(const Shape& s) {
  uint32_t d[6], mips, end;
  MakeFetch(s, d, mips, end);
  // Random texels and padding, the whole texture after a header.
  constexpr uint32_t kHead = 52;
  Bytes file(kHead + (end - kBase));
  Fill(file);
  CheckTexture(s, file, d, kHead, kBase, 0, s.levels - 1, false);
  // The same with its padding zero.
  TextureRecipe r;
  r.head = kHead, r.origin = kBase, r.first = 0, r.last = s.levels - 1;
  std::memcpy(r.fetch, d, sizeof(d));
  Bytes clean, scratch;
  if (ConvertTexture(file, r, clean, scratch)) return;
  r.runs.clear(), r.run_bytes.clear();
  Bytes zero(file.size(), 0xA5);
  RebuildTexture(r, clean.data(), 0, zero);
  CheckTexture(s, zero, d, kHead, kBase, 0, s.levels - 1, true);
  // The base level alone, and the mips alone.
  if (s.levels > 1) {
    const Bytes base(file.begin() + kHead, file.begin() + kHead + (mips - kBase)), rest(file.begin() + kHead + (mips - kBase), file.end());
    CheckTexture(s, base, d, 0, kBase, 0, 0, false);
    CheckTexture(s, rest, d, 0, mips, 1, s.levels - 1, false);
  }
}

void TextureTests() {
  constexpr uint32_t kSizes[][2] = {{128, 128}, {64, 32}, {37, 21}, {200, 12}, {5, 130}, {16, 16}, {4, 4}, {1, 1}, {33, 65}};
  for (uint32_t format : kFormats) {
    CHECK(gfx::vk::GuestTextureFormat(format));
    for (uint32_t tiled = 0; tiled < 2; ++tiled) {
      for (uint32_t endian = 0; endian < 4; ++endian) {
        for (const auto& size : kSizes) {
          Shape s{.format = format, .endian = endian, .tiled = tiled, .width = size[0], .height = size[1]};
          CheckShape(s);
          s.levels = LevelsOf(s.width, s.height);
          if (s.levels > 1) CheckShape(s);
          s.packed = 0;
          if (s.levels > 1) CheckShape(s);
        }
      }
      CheckShape({.format = format, .endian = 1, .tiled = tiled, .width = 100, .height = 90, .pitch = 256});
    }
  }
  CheckShape({.format = 20, .width = 1024, .height = 512, .levels = 11});
  CheckShape({.format = 10, .endian = 1, .width = 512, .height = 512, .levels = 10});
  CheckShape({.format = 2, .endian = 2, .width = 300, .height = 300, .levels = 9});
  std::printf("%u textures, %u ranges rebuilt\n", g_textures, g_ranges);
}

// What has no clean form is refused with its reason.
void RefusalTests() {
  const Shape s;
  uint32_t d[6], mips, end;
  MakeFetch(s, d, mips, end);
  const Bytes file(end - kBase, 7);
  auto refused = [&](int word, uint32_t value, uint32_t last = 0, uint32_t origin = kBase, size_t cut = 0) {
    TextureRecipe r;
    r.origin = origin, r.last = last;
    std::memcpy(r.fetch, d, sizeof(d));
    if (word >= 0) r.fetch[word] = value;
    Bytes clean, scratch;
    const char* why = ConvertTexture(std::span(file).first(file.size() - cut), r, clean, scratch);
    return std::string(why ? why : "");
  };
  CHECK(refused(-1, 0).empty());
  CHECK(refused(0, d[0] & ~3u) == "not a texture fetch constant");
  CHECK(refused(1, (d[1] & ~63u) | 63) == "unknown texture format");
  CHECK(refused(1, d[1] & ~63u) == "unknown texture format");
  CHECK(refused(5, (d[5] & ~(3u << 9)) | 2u << 9) == "not a 2D texture");
  CHECK(refused(5, d[5] | 3u << 9) == "not a 2D texture");
  CHECK(refused(-1, 0, 16) == "level range");
  CHECK(refused(-1, 0, 0, 0) == "payload address");
  CHECK(refused(-1, 0, 0, 0x1004) == "payload address");
  CHECK(refused(-1, 0, 0, 0x2000) == "levels past the file's end");
  CHECK(refused(-1, 0, 0, kBase, 1) == "levels past the file's end");

  TextureRecipe r;
  r.origin = kBase;
  std::memcpy(r.fetch, d, sizeof(d));
  Bytes clean, scratch, saved;
  CHECK(!ConvertTexture(file, r, clean, scratch));
  SaveRecipe(r, saved);
  TextureRecipe loaded;
  CHECK(LoadRecipe(saved, loaded));
  for (size_t n = 0; n < saved.size(); ++n) CHECK(!LoadRecipe(std::span(saved).first(n), loaded));
  for (size_t word : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u}) {
    Bytes bad = saved;
    bad[4 * word + 3] ^= 0x7F;
    LoadRecipe(bad, loaded);  // refused or readable, never out of its bytes
  }
}

void Put16(Bytes& b, uint32_t v) { b.push_back(uint8_t(v)), b.push_back(uint8_t(v >> 8)); }
void Put32(Bytes& b, uint32_t v) { Put16(b, v), Put16(b, v >> 16); }
void PutBe(Bytes& b, uint32_t v) { Put32(b, std::byteswap(v)); }

struct File {
  std::string name;
  Bytes bytes;
  uint32_t method = 8, flags = 0;
};

// A raw deflate stream of stored blocks.
Bytes Deflate(const Bytes& in) {
  Bytes out;
  size_t at = 0;
  do {
    const size_t n = std::min<size_t>(in.size() - at, 65535);
    out.push_back(at + n == in.size());
    Put16(out, uint32_t(n)), Put16(out, ~uint32_t(n));
    out.insert(out.end(), in.begin() + std::ptrdiff_t(at), in.begin() + std::ptrdiff_t(at + n));
    at += n;
  } while (at < in.size());
  return out;
}

Bytes MakeZip(const std::vector<File>& files) {
  Bytes zip, directory;
  for (const File& f : files) {
    const uint32_t at = uint32_t(zip.size()), crc = Crc32(f.bytes.data(), f.bytes.size());
    const Bytes data = f.method == 8 ? Deflate(f.bytes) : f.bytes;
    auto common = [&](Bytes& b) {
      Put16(b, 20), Put16(b, f.flags), Put16(b, f.method), Put32(b, 0), Put32(b, crc), Put32(b, uint32_t(data.size()));
      Put32(b, uint32_t(f.bytes.size())), Put16(b, uint32_t(f.name.size()));
    };
    Put32(zip, 0x04034B50), common(zip), Put16(zip, 3);
    zip.insert(zip.end(), f.name.begin(), f.name.end());
    zip.insert(zip.end(), {1, 2, 3});  // an extra field
    zip.insert(zip.end(), data.begin(), data.end());
    Put32(directory, 0x02014B50), Put16(directory, 20), common(directory);
    Put16(directory, 0), Put16(directory, 0), Put16(directory, 0), Put16(directory, 0), Put32(directory, 0), Put32(directory, at);
    directory.insert(directory.end(), f.name.begin(), f.name.end());
  }
  const uint32_t at = uint32_t(zip.size());
  zip.insert(zip.end(), directory.begin(), directory.end());
  Put32(zip, 0x06054B50), Put32(zip, 0), Put16(zip, uint32_t(files.size())), Put16(zip, uint32_t(files.size()));
  Put32(zip, uint32_t(directory.size())), Put32(zip, at), Put16(zip, 0);
  return zip;
}

void Write(const std::filesystem::path& path, const Bytes& b) {
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
}
Bytes ReadAll(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), {});
}

// An .xds of `s`: the D3DTexture, then random texels and padding.
Bytes MakeXds(const Shape& s) {
  uint32_t d[6], mips, end;
  MakeFetch(s, d, mips, end);
  d[1] -= kBase;
  if (s.levels > 1) d[5] -= kBase;
  Bytes b;
  for (uint32_t v : {3u, 1u, 0u, 0u, 0u, 0xFFFF0000u, 0xFFFF0000u}) PutBe(b, v);
  for (uint32_t v : d) PutBe(b, v);
  Bytes texels(end - kBase);
  Fill(texels);
  b.insert(b.end(), texels.begin(), texels.end());
  return b;
}

// The two files of a .bix of `s`.
void MakeBix(const Shape& s, Bytes& mips_file, Bytes& base_file) {
  uint32_t d[6], mips, end;
  MakeFetch(s, d, mips, end);
  base_file.assign(mips - kBase, 0);
  Fill(base_file);
  mips_file.clear();
  const uint32_t format = s.format | s.endian << 6 | s.tiled << 8 | 0x1A200000;
  for (uint32_t v : {0x42495830u, s.width, s.height, s.levels, format, end - kBase, mips - kBase}) PutBe(mips_file, v);
  Bytes texels(end - mips);
  Fill(texels);
  mips_file.insert(mips_file.end(), texels.begin(), texels.end());
}

std::vector<File> Textures() {
  std::vector<File> files;
  files.push_back({"readme.xml", Bytes(100, 'x')});
  files.push_back({"linear.xds", MakeXds({.format = 6, .tiled = 0, .width = 64, .height = 64}), 0});
  files.push_back({"dxt5.xds", MakeXds({.format = 20, .endian = 1, .width = 256, .height = 128, .levels = 9})});
  for (uint32_t format : {59u, 20u, 18u, 6u, 60u, 10u}) {  // 10: 16 bits a texel
    File mips{"t" + std::to_string(format) + ".bix", {}}, base{"t" + std::to_string(format) + "_B.bix", {}};
    MakeBix({.format = format, .endian = format == 6 ? 2u : 1u, .width = 128, .height = 128, .levels = 8}, mips.bytes, base.bytes);
    files.push_back(std::move(mips)), files.push_back(std::move(base));
  }
  return files;
}

struct Folder {
  std::filesystem::path path;
  Folder() {
    path = std::filesystem::temp_directory_path() / ("any360_asset_pack_tests_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(path);
  }
  ~Folder() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

void ZipTests(const Folder& folder) {
  const std::filesystem::path path = folder.path / "a.zip";
  Bytes big(200000);
  Fill(big);
  const std::vector<File> files = {{"stored", Bytes(1000, 5), 0}, {"deflated", big}, {"empty", {}, 0}, {"secret", Bytes(10, 1), 8, 1}, {"other", Bytes(10, 1), 12}};
  const Bytes zip = MakeZip(files);
  Write(path, zip);
  std::string error;
  Bytes packed, out;
  {
    const auto z = OpenZip(path, error);
    CHECK(z && z->units().size() == files.size() && z->file_bytes() == zip.size());
    if (!z) return;
    for (size_t i = 0; i < 3; ++i) CHECK(z->Unpack(i, packed, out, error) && out == files[i].bytes);
    CHECK(!z->Unpack(3, packed, out, error) && error == "encrypted");
    CHECK(!z->Unpack(4, packed, out, error) && error == "zip method 12");
    CHECK(z->Find("deflated") == 1 && z->Find("Deflated") == -1);
  }
  Bytes bad = zip;
  bad[30 + 6 + 3 + 500] ^= 1;  // a byte of the first file
  Write(path, bad);
  {
    const auto z = OpenZip(path, error);
    CHECK(z && !z->Unpack(0, packed, out, error) && error == "CRC" && z->Unpack(1, packed, out, error));
  }
  CHECK(!OpenZip(folder.path / "none.zip", error) && error == "cannot open");
  for (size_t cut : {size_t(1), size_t(22), size_t(60), zip.size() - 5, zip.size()}) {
    Write(path, Bytes(zip.begin(), zip.end() - std::ptrdiff_t(cut)));
    CHECK(!OpenZip(path, error));
  }
  bad = zip;
  bad[bad.size() - 22 + 16] ^= 4;  // the directory's place
  Write(path, bad);
  CHECK(!OpenZip(path, error) && error == "damaged directory");
  Write(path, MakeZip({{"twice", {}, 0}, {"twice", {}, 0}}));
  CHECK(!OpenZip(path, error) && error == "two entries named twice");
}

void Turn10Tests(const Folder& folder) {
  const std::filesystem::path path = folder.path / "t.zip";
  std::vector<File> files = Textures();
  File alone{"alone_B.bix", files[4].bytes}, small{"small.xds", Bytes(20, 0)}, cut = files[3];
  cut.name = "cut.bix", cut.bytes.pop_back();
  File moved = files[1];
  moved.name = "moved.xds", moved.bytes[28 + 6] |= 0x10;  // a base address
  for (File* f : {&alone, &small, &cut, &moved}) files.push_back(*f);
  Write(path, MakeZip(files));
  std::string error, why;
  const auto z = OpenZip(path, error);
  CHECK(z);
  if (!z) return;
  Bytes packed, unit, partner, clean, scratch;
  auto kind = [&](size_t i, TextureRecipe& r) {
    CHECK(z->Unpack(i, packed, unit, error));
    why.clear();
    return ReadTurn10Texture(*z, i, unit, r, packed, partner, why);
  };
  TextureRecipe r;
  CHECK(kind(0, r) == TextureKind::kNotTexture);
  for (size_t i = 1; i < files.size() - 4; ++i) {
    TextureRecipe texture;
    CHECK(kind(i, texture) == TextureKind::kTexture);
    CHECK(!ConvertTexture(unit, texture, clean, scratch));
    Bytes rebuilt(unit.size());
    RebuildTexture(texture, clean.data(), 0, rebuilt);
    CHECK(rebuilt == files[i].bytes);
    if (files[i].name.ends_with(".bix")) CHECK(texture.fetch[3] == 0xD10 && !(texture.fetch[0] >> 2 & 0xFF));
  }
  const size_t n = files.size();
  CHECK(kind(n - 4, r) == TextureKind::kRefused && why == "its header file is missing");
  CHECK(kind(n - 3, r) == TextureKind::kRefused && why == "not a D3DTexture");
  CHECK(kind(n - 2, r) == TextureKind::kRefused && why == "file size");
  CHECK(kind(n - 1, r) == TextureKind::kRefused && why == "base address not 0");
}

void PackTests(const Folder& folder) {
  // The hash and the key version 1 is made with: a change to either needs a new version.
  Bytes pattern(200);
  for (size_t i = 0; i < pattern.size(); ++i) pattern[i] = uint8_t(i * 7);
  CHECK(kPackVersion == 1 && gfx::vk::TextureMemoryHash(pattern.data(), pattern.size()) == 0x5C281C57E1840508ull);
  CHECK(UnitKey("A\\b.zip", "T") == 0xF4806EF4AC47D42ull);
  const std::filesystem::path path = folder.path / "small.a360pack";
  std::string error;
  Shape s{.format = 10, .endian = 1, .width = 40, .height = 20};
  uint32_t d[6], mips, end;
  MakeFetch(s, d, mips, end);
  Bytes file(end - kBase), clean, scratch, recipe_bytes, opaque(300);
  Fill(opaque);
  TextureRecipe r;
  r.origin = kBase;
  std::memcpy(r.fetch, d, sizeof(d));
  Fill(file);
  CHECK(!ConvertTexture(file, r, clean, scratch));
  r.runs.clear(), r.run_bytes.clear();
  RebuildTexture(r, clean.data(), 0, file);  // padding zero: a small pack
  CHECK(!ConvertTexture(file, r, clean, scratch));
  SaveRecipe(r, recipe_bytes);
  const UnitSource texture_source{123, 456, uint32_t(file.size()), Crc32(file.data(), file.size())};
  const UnitSource opaque_source{9, 300, 300, Crc32(opaque.data(), opaque.size())};
  const Codec& codec = *FindCodec(kStored);
  CHECK(!FindCodec(1));
  {
    PackWriter w;
    CHECK(w.Open(path, error));
    CHECK(w.AddSource("Media/a.zip", 1000, 77, error));
    CHECK(w.Add("T.bix", UnitType::kTexture, texture_source, recipe_bytes, clean, uint32_t(clean.size()), codec, error));
    CHECK(w.Add("x.bin", UnitType::kOpaque, opaque_source, {}, opaque, uint32_t(opaque.size()), codec, error));
    CHECK(!std::filesystem::exists(path));
    CHECK(w.Finish(error));
  }
  CHECK(std::filesystem::exists(path) && !std::filesystem::exists(folder.path / "small.a360pack.tmp"));
  {
    PackWriter w;  // left without Finish
    CHECK(w.Open(folder.path / "left.a360pack", error));
  }
  CHECK(!std::filesystem::exists(folder.path / "left.a360pack.tmp") && !std::filesystem::exists(folder.path / "left.a360pack"));
  {
    PackWriter w;
    CHECK(w.Open(folder.path / "twice.a360pack", error) && w.AddSource("a", 1, 1, error));
    for (int i = 0; i < 2; ++i) CHECK(w.Add("n", UnitType::kOpaque, opaque_source, {}, opaque, uint32_t(opaque.size()), codec, error));
    CHECK(!w.Finish(error) && error == "two units with one key");
  }

  using Result = PackReader::Result;
  Bytes out;
  // The two units as the title would get them; false when either one is refused, a failure when one is wrong.
  auto both = [&](PackReader& reader) {
    bool all = true;
    for (bool texture : {true, false}) {
      Result result;
      const PackEntry* e = reader.Find("media\\A.zip", texture ? "t.BIX" : "x.bin", texture ? &texture_source : &opaque_source, result);
      PackUnit unit;
      if (!e || reader.Load(*e, unit) != Result::kOk) {
        all = false;
        continue;
      }
      const Bytes& want = texture ? file : opaque;
      out.assign(want.size(), 0);
      CHECK(unit.bytes == want.size() && unit.Read(0, out) && out == want);
      CHECK(unit.Read(5, std::span(out).first(9)) && !std::memcmp(out.data(), &want[5], 9));
      CHECK(!unit.Read(1, out) && !unit.Read(unit.bytes + 1, {}) && unit.Read(unit.bytes, {}));
    }
    return all;
  };
  {
    PackReader reader;
    CHECK(!reader.Open(folder.path / "none", error) && error == "no pack");
    CHECK(reader.Open(path, error) && both(reader));
    CHECK(reader.CheckSource("media/a.ZIP", 1000, 77) == Result::kOk);
    CHECK(reader.CheckSource("Media/a.zip", 1001, 77) == Result::kStale && reader.CheckSource("Media/a.zip", 1000, 78) == Result::kStale);
    CHECK(reader.CheckSource("Media/b.zip", 1000, 77) == Result::kMissing);
    Result result;
    CHECK(!reader.Find("Media/a.zip", "u.bix", nullptr, result) && result == Result::kMissing);
    for (int k = 0; k < 4; ++k) {
      UnitSource stale = texture_source;
      (k == 0 ? stale.crc : k == 1 ? stale.packed_bytes : stale.unpacked_bytes) += k < 3;
      stale.at += k == 3;
      CHECK(!reader.Find("Media/a.zip", "T.bix", &stale, result) && result == Result::kStale);
    }
    // A unit loaded again into the same buffers: no allocation.
    const PackEntry* e = reader.Find("Media/a.zip", "T.bix", nullptr, result);
    CHECK(e);
    if (e) {
      PackUnit unit;
      out.resize(file.size());
      CHECK(reader.Load(*e, unit) == Result::kOk);
      const auto before = sys::ThreadAllocations();
      const bool good = reader.Load(*e, unit) == Result::kOk && unit.Read(0, out);
      const auto spent = sys::ThreadAllocations() - before;
      CHECK(good && spent.count == 0);
    }
  }
  // Cut at every length, then every byte changed: refused, or the units it leaves whole still right.
  const Bytes pack = ReadAll(path);
  const std::filesystem::path damaged = folder.path / "damaged.a360pack";
  for (size_t n = 0; n < pack.size(); n += n < 200 || pack.size() - n < 600 ? 1 : 97) {
    Write(damaged, Bytes(pack.begin(), pack.begin() + std::ptrdiff_t(n)));
    PackReader reader;
    CHECK(!reader.Open(damaged, error));
  }
  uint32_t refused = 0, tried = 0;
  for (size_t n = 0; n < pack.size(); n += n < 300 || pack.size() - n < 600 ? 1 : 53) {
    Bytes bad = pack;
    bad[n] ^= uint8_t(1 + Rand() % 255);
    Write(damaged, bad);
    PackReader reader;
    ++tried, refused += !reader.Open(damaged, error) || !both(reader);
  }
  CHECK(refused > tried / 2);
  Bytes longer = pack;
  longer.push_back(0);
  Write(damaged, longer);
  PackReader reader;
  CHECK(!reader.Open(damaged, error));
  Bytes version = pack;
  version[8] = 2;
  Write(damaged, version);
  CHECK(!reader.Open(damaged, error) && error == "version 2");
  // A codec this build has not: the unit is refused, its neighbour served.
  Bytes other = pack;
  PackHeader h;
  std::memcpy(&h, other.data(), sizeof(h));
  other[size_t(h.index_at) + offsetof(PackEntry, codec)] = 200;
  h.tables_hash = gfx::vk::TextureMemoryHash(&other[size_t(h.index_at)], other.size() - size_t(h.index_at));
  std::memcpy(other.data(), &h, sizeof(h));
  Write(damaged, other);
  CHECK(reader.Open(damaged, error));
  uint32_t served = 0;
  for (const PackEntry& e : reader.entries()) {
    PackUnit unit;
    served += reader.Load(e, unit) == Result::kOk;
  }
  CHECK(served == 1);
}

void ConverterTests(const Folder& folder) {
  const std::filesystem::path game = folder.path / "game", pack = folder.path / "game.a360pack";
  std::filesystem::create_directories(game / "Media" / "cars");
  std::vector<File> files = Textures();
  const size_t textures = files.size() - 1;
  // A texture of a format with no clean form: kept as it is, and named.
  File unknown{"unknown.xds", files[1].bytes};
  unknown.bytes[28 + 7] = (unknown.bytes[28 + 7] & 0xC0) | 63;
  files.push_back(unknown);
  Write(game / "Media" / "a.zip", MakeZip(files));
  Write(game / "Media" / "cars" / "b.ZIP", MakeZip({{"b.xds", MakeXds({.format = 18, .endian = 1, .width = 512, .height = 512})}}));
  Write(game / "Media" / "text.zip", MakeZip({{"a.txt", Bytes(5, 'a')}}));
  Write(game / "Media" / "broken.zip", Bytes(100, 1));
  std::string error;
  Bytes first;
  for (unsigned threads : {1u, 4u, 9u}) {
    ConvertReport r;
    CHECK(ConvertZips(game, pack, {.threads = threads, .only = ""}, r, error));
    CHECK(r.archives == 3 && r.textures == textures + 1 && r.others == 2 && r.failed == 1 && r.padding_bytes > 0);
    CHECK(r.refused.size() == 1 && r.refused["unknown texture format"] == 1);
    const auto named = [&](const std::string& m) { return std::find(r.messages.begin(), r.messages.end(), m) != r.messages.end(); };
    CHECK(named("Media/a.zip: unknown.xds: kept as it is: unknown texture format"));
    CHECK(named("Media/broken.zip: not read: not a zip file"));
    if (first.empty()) first = ReadAll(pack);
    CHECK(ReadAll(pack) == first);
  }
  VerifyReport v;
  CHECK(VerifyZips(pack, game, v, error) && v.same == textures + 2 && !v.different && !v.stale && !v.unread);
  {
    PackReader reader;
    PackReader::Result result;
    CHECK(reader.Open(pack, error));
    const PackEntry* e = reader.Find("Media/a.zip", "unknown.xds", nullptr, result);
    CHECK(e && e->type == UnitType::kOpaque);
    e = reader.Find("Media/a.zip", "t10_B.bix", nullptr, result);
    CHECK(e && e->type == UnitType::kTexture);
    CHECK(!reader.Find("Media/a.zip", "readme.xml", nullptr, result));
  }
  ConvertReport one;
  CHECK(ConvertZips(game, folder.path / "one.a360pack", {.threads = 2, .only = "cars/"}, one, error) && one.archives == 1 && one.textures == 1);
  // One archive changed after the pack was made: its units are stale, the others still served.
  Write(game / "Media" / "cars" / "b.ZIP", MakeZip({{"b.xds", MakeXds({.format = 18, .endian = 1, .width = 512, .height = 512})}}));
  CHECK(VerifyZips(pack, game, v, error) && v.same == textures + 1 && v.stale == 1 && !v.different);
  CHECK(!VerifyZips(folder.path / "none", game, v, error));
}

template <typename F>
void Time(const char* what, size_t bytes, F&& f) {
  using Clock = std::chrono::steady_clock;
  double best = 1e99;
  f();
  const auto before = sys::ThreadAllocations();
  constexpr int kRounds = 60;
  for (int i = 0; i < kRounds; ++i) {
    const auto t = Clock::now();
    f();
    best = std::min(best, std::chrono::duration<double, std::nano>(Clock::now() - t).count());
  }
  const auto spent = sys::ThreadAllocations() - before;
  std::printf("  %-28s %12.0f ns  %7.2f GB/s  %5.1f allocations %8.0f B\n", what, best, double(bytes) / best, double(spent.count) / kRounds,
              double(spent.bytes) / kRounds);
}

void Bench() {
  const Shape shapes[] = {{.format = 6, .width = 1024, .height = 1024}, {.format = 6, .tiled = 0, .width = 1024, .height = 1024},
                          {.format = 6, .width = 2048, .height = 2048, .levels = 12}, {.format = 18, .endian = 1, .width = 512, .height = 512},
                          {.format = 20, .endian = 1, .width = 1024, .height = 1024, .levels = 11}, {.format = 20, .endian = 1, .width = 64, .height = 64},
                          {.format = 59, .endian = 1, .width = 256, .height = 256, .levels = 9}, {.format = 10, .endian = 1, .width = 256, .height = 256}};
  for (const Shape& s : shapes) {
    uint32_t d[6], mips, end;
    MakeFetch(s, d, mips, end);
    TextureRecipe r;
    r.origin = kBase, r.last = s.levels - 1;
    std::memcpy(r.fetch, d, sizeof(d));
    Bytes file(end - kBase), clean, scratch;
    Fill(file);
    if (ConvertTexture(file, r, clean, scratch)) return void(++g_failures);
    r.runs.clear(), r.run_bytes.clear();
    Bytes memory(end), out(clean.size());
    RebuildTexture(r, clean.data(), 0, std::span(memory).subspan(kBase));
    const gfx::vk::TextureFetch t = gfx::vk::TextureFetch::Parse(d);
    const gfx::vk::TextureFormatInfo& info = *gfx::vk::GuestTextureFormat(t.format);
    std::string error;
    std::printf("%s: %zu bytes, %zu clean\n", Describe(s).c_str(), file.size(), clean.size());
    Time("rebuild", file.size(), [&] { RebuildTexture(r, clean.data(), 0, std::span(memory).subspan(kBase)); });
    Time("rebuild by 32 KB", file.size(), [&] {
      for (uint32_t at = 0; at < file.size(); at += 32768) {
        RebuildTexture(r, clean.data(), at, std::span(memory).subspan(kBase + at, std::min<size_t>(32768, file.size() - at)));
      }
    });
    Time("untile (the renderer's)", file.size(), [&] {
      for (uint32_t level = 0; level < s.levels; ++level) {
        LoadGuestLevel(memory.data(), uint32_t(memory.size()), t, info, level, out.data() + FindCleanLevel(r, level).at, error);
      }
    });
    Time("copy of the clean levels", clean.size(), [&] { std::memcpy(out.data(), clean.data(), clean.size()); });
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && !std::strcmp(argv[1], "--bench")) {
    Bench();
    return g_failures != 0;
  }
  const Folder folder;
  TextureTests();
  RefusalTests();
  ZipTests(folder);
  Turn10Tests(folder);
  PackTests(folder);
  ConverterTests(folder);
  if (g_failures) {
    std::printf("asset_pack_tests: %d failures\n", g_failures);
  } else {
    std::printf("asset_pack_tests: passed\n");
  }
  return g_failures != 0;
}
