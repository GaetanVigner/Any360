#include "any360/assets/texture_recipe.h"

#include <algorithm>
#include <bit>
#include <cstring>

#include "any360/gfx/vulkan/textures.h"

namespace any360::assets {

using gfx::vk::GuestTextureFormat;
using gfx::vk::LevelBytes;
using gfx::vk::LevelPlacement;
using gfx::vk::PlaceLevel;
using gfx::vk::TextureFetch;
using gfx::vk::TextureFormatInfo;

namespace {

constexpr uint32_t kMaxLevels = 16, kSavedWords = 16;

uint32_t Align16(size_t bytes) { return uint32_t((bytes + 15) & ~size_t(15)); }

// Why the recipe's texture has no clean form, or null: then every level lies in the payload and `clean_bytes` is set.
const char* CheckLayout(TextureRecipe& r) {
  const TextureFetch t = TextureFetch::Parse(r.fetch);
  const TextureFormatInfo* info = GuestTextureFormat(t.format);
  if (t.type != 2) return "not a texture fetch constant";
  if (!info) return "unknown texture format";
  if (t.dimension != 1 || t.depth != 1) return "not a 2D texture";
  if (r.first > r.last || r.last >= kMaxLevels) return "level range";
  if (!r.origin || r.origin & 4095 || uint64_t(r.origin) + r.payload > 0x20000000u) return "payload address";
  uint64_t clean = 0;
  for (uint32_t level = r.first; level <= r.last; ++level) {
    const LevelPlacement p = PlaceLevel(t, *info, level);
    if (p.address < r.origin || uint64_t(p.address) - r.origin + p.extent_bytes > r.payload) return "levels past the file's end";
    clean += (LevelBytes(t, *info, level) + 15) & ~size_t(15);
  }
  if (clean > UINT32_MAX) return "size";
  r.clean_bytes = uint32_t(clean);
  return nullptr;
}

void Put32(std::vector<uint8_t>& out, uint32_t v) {
  const uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
  out.insert(out.end(), b, b + 4);
}
uint32_t Get32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

}  // namespace

const char* ConvertTexture(std::span<const uint8_t> file, TextureRecipe& r, std::vector<uint8_t>& clean,
                           std::vector<uint8_t>& scratch) {
  if (file.size() > UINT32_MAX || r.head >= file.size() || r.head % 4) return "header size";
  r.payload = uint32_t(file.size()) - r.head;
  if (const char* why = CheckLayout(r)) return why;
  const TextureFetch t = TextureFetch::Parse(r.fetch);
  const TextureFormatInfo& info = *GuestTextureFormat(t.format);

  // The payload where the fetch constant says it is.
  scratch.resize(size_t(r.origin) + r.payload);
  std::memcpy(scratch.data() + r.origin, file.data() + r.head, r.payload);
  clean.assign(r.clean_bytes, 0);
  r.level_hashes.clear();
  std::string error;
  uint32_t at = 0;
  for (uint32_t level = r.first; level <= r.last; ++level) {
    const LevelPlacement p = PlaceLevel(t, info, level);
    if (!LoadGuestLevel(scratch.data(), uint32_t(scratch.size()), t, info, level, clean.data() + at, error)) return "level load";
    r.level_hashes.push_back(gfx::vk::TextureMemoryHash(scratch.data() + p.address, p.extent_bytes));
    at += Align16(LevelBytes(t, info, level));
  }

  r.head_bytes.assign(file.begin(), file.begin() + r.head);
  r.runs.clear(), r.run_bytes.clear();
  scratch.resize(file.size());
  RebuildTexture(r, clean.data(), 0, scratch);
  const uint8_t *a = file.data() + r.head, *b = scratch.data() + r.head;
  for (uint32_t i = 0; i < r.payload;) {
    if (r.payload - i >= 64 && !std::memcmp(a + i, b + i, 64)) {
      i += 64;
      continue;
    }
    if (a[i] == b[i]) {
      ++i;
      continue;
    }
    // Up to 8 equal bytes stay in a run (a run costs 8 bytes of its own).
    uint32_t last = i;
    for (uint32_t k = i + 1; k < r.payload && k - last <= 8; ++k) {
      if (a[k] != b[k]) last = k;
    }
    r.runs.push_back({i, last + 1 - i});
    r.run_bytes.insert(r.run_bytes.end(), a + i, a + last + 1);
    i = last + 1;
  }
  return nullptr;
}

void RebuildTexture(const TextureRecipe& r, const uint8_t* clean, uint32_t offset, std::span<uint8_t> out) {
  uint8_t* to = out.data();
  uint32_t bytes = uint32_t(out.size());
  if (offset < r.head) {
    const uint32_t n = std::min(bytes, r.head - offset);
    if (n) std::memcpy(to, r.head_bytes.data() + offset, n);
    to += n, bytes -= n, offset += n;
  }
  if (!bytes) return;
  const uint32_t begin = offset - r.head, end = begin + bytes;  // of the payload
  const TextureFetch t = TextureFetch::Parse(r.fetch);
  const TextureFormatInfo& info = *GuestTextureFormat(t.format);
  uint64_t texels = 0;
  for (uint32_t level = r.first; level <= r.last; ++level) texels += LevelBytes(t, info, level);
  if (texels != r.payload) std::memset(to, 0, bytes);
  for (uint32_t level = r.first; level <= r.last; ++level) {
    StoreGuestLevel(t, info, level, clean, to, r.origin + begin, r.origin + end);
    clean += Align16(LevelBytes(t, info, level));
  }
  const uint8_t* from = r.run_bytes.data();
  for (const TextureRecipe::Run& run : r.runs) {
    const uint32_t a = std::max(run.at, begin), z = std::min(run.at + run.size, end);
    if (a < z) std::memcpy(to + (a - begin), from + (a - run.at), z - a);
    from += run.size;
  }
}

CleanLevel FindCleanLevel(const TextureRecipe& r, uint32_t level) {
  const TextureFetch t = TextureFetch::Parse(r.fetch);
  const TextureFormatInfo& info = *GuestTextureFormat(t.format);
  CleanLevel c;
  for (uint32_t i = r.first; i < level; ++i) c.at += Align16(LevelBytes(t, info, i));
  c.bytes = uint32_t(LevelBytes(t, info, level));
  c.width = std::max(t.width >> level, 1u), c.height = std::max(t.height >> level, 1u);
  return c;
}

// 16 words: head, first, last, origin, payload, clean_bytes, runs, run bytes, the fetch constant's 6, two zero; the
// levels' hashes (low word first); the header, its big-endian words as little-endian ones; the runs (at, size); their
// bytes; zero up to 16 bytes.
void SaveRecipe(const TextureRecipe& r, std::vector<uint8_t>& out) {
  const size_t start = out.size();
  for (uint32_t v : {r.head, r.first, r.last, r.origin, r.payload, r.clean_bytes, uint32_t(r.runs.size()), uint32_t(r.run_bytes.size())}) Put32(out, v);
  for (uint32_t v : r.fetch) Put32(out, v);
  Put32(out, 0), Put32(out, 0);
  for (uint64_t h : r.level_hashes) Put32(out, uint32_t(h)), Put32(out, uint32_t(h >> 32));
  for (uint32_t i = 0; i < r.head; i += 4) Put32(out, std::byteswap(Get32(&r.head_bytes[i])));
  for (const TextureRecipe::Run& run : r.runs) Put32(out, run.at), Put32(out, run.size);
  out.insert(out.end(), r.run_bytes.begin(), r.run_bytes.end());
  while ((out.size() - start) % 16) out.push_back(0);
}

bool LoadRecipe(std::span<const uint8_t> in, TextureRecipe& r) {
  if (in.size() < kSavedWords * 4) return false;
  const uint8_t* p = in.data();
  r.head = Get32(p), r.first = Get32(p + 4), r.last = Get32(p + 8), r.origin = Get32(p + 12), r.payload = Get32(p + 16);
  const uint32_t clean_bytes = Get32(p + 20), runs = Get32(p + 24), run_bytes = Get32(p + 28);
  for (uint32_t i = 0; i < 6; ++i) r.fetch[i] = Get32(p + 32 + 4 * i);
  if (r.head % 4 || CheckLayout(r) || r.clean_bytes != clean_bytes) return false;
  const uint32_t levels = r.last - r.first + 1;
  const uint64_t used = kSavedWords * 4 + 8ull * levels + r.head + 8ull * runs + run_bytes;
  if (in.size() != ((used + 15) & ~15ull)) return false;
  p += kSavedWords * 4;
  r.level_hashes.resize(levels);
  for (uint64_t& h : r.level_hashes) h = Get32(p) | uint64_t(Get32(p + 4)) << 32, p += 8;
  r.head_bytes.resize(r.head);
  for (uint32_t i = 0; i < r.head; i += 4, p += 4) {
    const uint32_t v = std::byteswap(Get32(p));
    std::memcpy(&r.head_bytes[i], &v, 4);
  }
  r.runs.resize(runs);
  uint64_t total = 0;
  for (TextureRecipe::Run& run : r.runs) {
    run = {Get32(p), Get32(p + 4)}, p += 8;
    if (uint64_t(run.at) + run.size > r.payload) return false;
    total += run.size;
  }
  if (total != run_bytes) return false;
  r.run_bytes.assign(p, p + run_bytes);
  return true;
}

}  // namespace any360::assets
