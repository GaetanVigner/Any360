// A capture's start state: what the renderer keeps of earlier frames that guest memory lacks. Resolves kept on the GPU
// (too large to read back each frame) and the texture cache's GPU sources over them are where a texture's texels come
// from; a capture that starts mid-run without them replays a texture read from memory that holds something else (or
// zeros), and a source layout that grew over many frames (images joined over several resolves, resolves of other
// pitches trimmed or dropped) is never made again. Saved once every batch has run, put back verbatim into a renderer
// that holds none: no resolve path, no trim, no join.
#include "any360/gfx/vulkan/renderer.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>

namespace any360::gfx::vk {
namespace {

constexpr uint32_t kStateMagic = 0x53523341;  // "A3RS"
constexpr uint32_t kStateVersion = 1;

// Bytes a texel of the formats resolves are kept in (0: not saved).
uint32_t TexelBytes(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8_UINT:
    case VK_FORMAT_R8_UNORM:
      return 1;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R16_UNORM:
    case VK_FORMAT_R16_SNORM:
    case VK_FORMAT_R16_SFLOAT:
    case VK_FORMAT_R16_UINT:
    case VK_FORMAT_R5G6B5_UNORM_PACK16:
    case VK_FORMAT_B5G6R5_UNORM_PACK16:
    case VK_FORMAT_R4G4B4A4_UNORM_PACK16:
    case VK_FORMAT_A1R5G5B5_UNORM_PACK16:
      return 2;
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R32_UINT:
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SNORM:
    case VK_FORMAT_R8G8B8A8_UINT:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R16G16_UNORM:
    case VK_FORMAT_R16G16_SNORM:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32:
      return 4;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R16G16B16A16_UNORM:
    case VK_FORMAT_R16G16B16A16_SNORM:
    case VK_FORMAT_R32G32_SFLOAT:
      return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
      return 16;
    default:
      return 0;
  }
}

struct Out {
  std::vector<uint8_t>& bytes;
  void u32(uint32_t v) { raw(&v, 4); }
  void i32(int32_t v) { raw(&v, 4); }
  void u64(uint64_t v) { raw(&v, 8); }
  void u8(bool v) { bytes.push_back(v ? 1 : 0); }
  void raw(const void* p, size_t n) {
    const auto* b = static_cast<const uint8_t*>(p);
    bytes.insert(bytes.end(), b, b + n);
  }
};

struct In {
  const uint8_t* p;
  const uint8_t* end;
  bool ok = true;
  bool take(void* to, size_t n) {
    if (!ok || size_t(end - p) < n) return ok = false;
    std::memcpy(to, p, n);
    p += n;
    return true;
  }
  uint32_t u32() {
    uint32_t v = 0;
    take(&v, 4);
    return v;
  }
  int32_t i32() { return int32_t(u32()); }
  uint64_t u64() {
    uint64_t v = 0;
    take(&v, 8);
    return v;
  }
  bool u8() {
    uint8_t v = 0;
    take(&v, 1);
    return v != 0;
  }
};

}  // namespace

std::string VulkanRenderer::ResolveLayout() const {
  std::map<VkImage, int> numbers;
  auto number = [&](VkImage image) {
    if (!image) return -1;
    const auto [it, added] = numbers.emplace(image, int(numbers.size()));
    return it->second;
  };
  auto landed = [](const Resolved& r) {
    const uint64_t at = r.write_back->landed.load(std::memory_order_acquire);
    return !at ? "none" : at == r.Signature() ? "its own" : "another";
  };
  std::string out;
  char line[512];
  for (const auto& [base, r] : resolved_) {
    const int image = number(r.image.image), stencil = number(r.stencil.image);
    std::snprintf(line, sizeof(line),
                  "resolve %08X: image %d %ux%u format %d, pitch %u endian %u, rect %u,%u %ux%u, scale %u%s%s%s%s, "
                  "memory holds %s, stencil %d%s\n",
                  base, image, r.image.width, r.image.height, int(r.image.format), r.pitch, r.endian, r.x, r.y, r.width,
                  r.height, r.scale, r.stale ? ", stale" : "", r.depth ? ", depth" : "", r.float24 ? ", float24" : "",
                  r.d3d_centres ? ", d3d centres" : "", landed(r), stencil, r.stencil_valid ? " valid" : "");
    out += line;
  }
  if (textures_) {
    uint64_t order = 0, trimmed = 0;
    for (const TextureCache::GpuSource& s : textures_->SaveGpuSources(order, trimmed)) {
      const auto it = numbers.find(s.image);
      std::snprintf(line, sizeof(line),
                    "source %08X: image %d, %ux%u pitch %u format %d endian %u, scale %u, written rows %u, order %llu, "
                    "generation %llu written %llu%s%s\n",
                    s.base, it == numbers.end() ? -1 : it->second, s.width, s.height, s.pitch, int(s.format), s.endian,
                    s.scale, s.written_rows, (unsigned long long)s.order, (unsigned long long)s.generation,
                    (unsigned long long)s.written, s.overlaid ? ", overlaid" : "", s.depth ? ", depth" : "");
      out += line;
    }
  }
  return out;
}

std::vector<uint8_t> VulkanRenderer::SaveState(std::string& summary) {
  std::vector<uint8_t> bytes;
  if (!textures_) {
    summary = "no texture cache";
    return bytes;
  }
  Flush();
  WaitIdle();  // the write-backs in flight landed: none pending in the state
  uint64_t order = 0, trimmed = 0;
  const std::vector<TextureCache::GpuSource> sources = textures_->SaveGpuSources(order, trimmed);
  // The images: each resolve's, its stencil, and the spares a source still reads.
  struct Entry {
    Image* image;
    VkImageLayout* layout;
  };
  std::vector<Entry> images;
  std::map<VkImage, int32_t> index;
  auto add = [&](Image& image, VkImageLayout& layout) -> int32_t {
    if (!image.image) return -1;
    const auto [it, added] = index.emplace(image.image, int32_t(images.size()));
    if (added) images.push_back({&image, &layout});
    return it->second;
  };
  std::map<VkImage, bool> read_by_source;
  for (const auto& s : sources) read_by_source[s.image] = true;
  Out out{bytes};
  out.u32(kStateMagic);
  out.u32(kStateVersion);
  out.u32(scale_);
  out.u64(resolve_generation_);
  out.u64(order);
  out.u64(trimmed);
  // The resolves first (their image numbers), the images' texels after.
  std::vector<uint8_t> resolves;
  Out r_out{resolves};
  r_out.u32(uint32_t(resolved_.size()));
  for (auto& [base, r] : resolved_) {
    r_out.u32(base);
    r_out.i32(add(r.image, r.layout));
    for (uint32_t v : {r.pitch, r.endian, r.x, r.y, r.width, r.height, r.scale}) r_out.u32(v);
    for (bool v : {r.stale, r.depth, r.float24, r.d3d_centres, r.stencil_valid}) r_out.u8(v);
    r_out.u64(r.write_back->landed.load(std::memory_order_acquire));
    r_out.i32(add(r.stencil, r.stencil_layout));
    uint32_t spares = 0;
    for (auto& spare : r.spares) spares += read_by_source.count(spare.image.image) ? 1 : 0;
    r_out.u32(spares);
    for (auto& spare : r.spares) {
      if (!read_by_source.count(spare.image.image)) continue;
      r_out.i32(add(spare.image, spare.layout));
      r_out.u32(spare.scale);
    }
  }
  r_out.u32(uint32_t(sources.size()));
  for (const auto& s : sources) {
    const auto it = index.find(s.image);
    r_out.i32(it == index.end() ? -1 : it->second);
    for (uint32_t v : {s.base, uint32_t(s.format), s.pitch, s.endian, s.width, s.height, s.scale, s.written_rows}) {
      r_out.u32(v);
    }
    for (uint64_t v : {s.generation, s.written, s.order, s.epoch}) r_out.u64(v);
    r_out.u8(s.depth);
    r_out.u8(s.overlaid);
  }
  uint64_t texel_bytes = 0;
  uint32_t unsaved = 0;
  out.u32(uint32_t(images.size()));
  for (const Entry& e : images) {
    Image& image = *e.image;
    const uint32_t texel = TexelBytes(image.format);
    const VkDeviceSize size = VkDeviceSize(image.width) * image.height * texel;
    Buffer readback;
    const bool read = size && CreateBuffer(device_, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, readback) &&
                      device_.Submit([&](VkCommandBuffer cb) {
                        Transition(cb, image, *e.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
                        VkBufferImageCopy region{};
                        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                        region.imageExtent = {image.width, image.height, 1};
                        device_.fn().vkCmdCopyImageToBuffer(cb, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                                            readback.buffer, 1, &region);
                      });
    out.u32(uint32_t(image.format));
    out.u32(read ? image.width : 0);
    out.u32(read ? image.height : 0);
    out.u32(uint32_t(image.usage));
    if (read) {
      out.raw(readback.mapped, size_t(size));
      texel_bytes += size;
    } else {
      ++unsaved;
    }
    DestroyBuffer(device_, readback);
  }
  out.raw(resolves.data(), resolves.size());
  char head[256];
  std::snprintf(head, sizeof(head), "renderer state: scale %u, %zu resolves, %zu GPU sources, %zu images (%llu KB of texels, %u not saved)\n",
                scale_, resolved_.size(), sources.size(), images.size(), (unsigned long long)(texel_bytes >> 10), unsaved);
  summary = head + ResolveLayout();
  return bytes;
}

bool VulkanRenderer::RestoreState(const std::vector<uint8_t>& state, std::string& summary) {
  In in{state.data(), state.data() + state.size()};
  if (in.u32() != kStateMagic || in.u32() != kStateVersion) return summary = "not a state this renderer saves", false;
  const uint32_t scale = in.u32();
  if (scale != scale_) {
    return summary = "saved at resolution scale " + std::to_string(scale) + ", replayed at " + std::to_string(scale_) +
                     ": not put back (replay at the capture's scale)",
           false;
  }
  if (!textures_ || !resolved_.empty()) return summary = "the renderer already holds resolves: not put back", false;
  const uint64_t generation = in.u64(), order = in.u64(), trimmed = in.u64();
  Flush();
  WaitIdle();
  struct Made {
    Image image;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool owned = false;
  };
  const uint32_t image_count = in.u32();
  if (!in.ok || image_count > 65536) return summary = "damaged state", false;
  std::vector<Made> made(image_count);
  uint32_t unmade = 0;
  for (Made& m : made) {
    const VkFormat format = VkFormat(in.u32());
    const uint32_t width = in.u32(), height = in.u32();
    const VkImageUsageFlags usage = in.u32();
    const size_t size = size_t(width) * height * TexelBytes(format);
    if (!in.ok || size_t(in.end - in.p) < size) return summary = "damaged state", false;
    const uint8_t* texels = in.p;
    in.p += size;
    if (!size) {
      ++unmade;
      continue;
    }
    Buffer staging;
    if (!CreateImage2D(device_, width, height, format, usage, VK_IMAGE_ASPECT_COLOR_BIT, m.image) ||
        !CreateBuffer(device_, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, staging)) {
      DestroyImage(device_, m.image);
      m.image = {};
      DestroyBuffer(device_, staging);
      ++unmade;
      continue;
    }
    std::memcpy(staging.mapped, texels, size);
    device_.Submit([&](VkCommandBuffer cb) {
      Transition(cb, m.image, m.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageExtent = {width, height, 1};
      device_.fn().vkCmdCopyBufferToImage(cb, staging.buffer, m.image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                          &region);
    });
    DestroyBuffer(device_, staging);
  }
  auto take = [&](int32_t i, Image& image, VkImageLayout& layout) {
    if (i < 0 || uint32_t(i) >= made.size() || !made[i].image.image || made[i].owned) return false;
    image = made[i].image;
    layout = made[i].layout;
    made[i].owned = true;
    return true;
  };
  const uint32_t resolve_count = in.u32();
  for (uint32_t k = 0; k < resolve_count && in.ok; ++k) {
    const uint32_t base = in.u32();
    const int32_t image = in.i32();
    Resolved r;
    r.pitch = in.u32(), r.endian = in.u32(), r.x = in.u32(), r.y = in.u32(), r.width = in.u32(), r.height = in.u32();
    r.scale = in.u32();
    r.stale = in.u8(), r.depth = in.u8(), r.float24 = in.u8(), r.d3d_centres = in.u8(), r.stencil_valid = in.u8();
    const uint64_t landed = in.u64();
    const int32_t stencil = in.i32();
    const uint32_t spares = in.u32();
    std::vector<std::pair<int32_t, uint32_t>> spare_images;
    for (uint32_t i = 0; i < spares && in.ok; ++i) {
      const int32_t si = in.i32();
      spare_images.push_back({si, in.u32()});
    }
    if (!in.ok) break;
    Resolved& placed = resolved_[base];
    placed.pitch = r.pitch, placed.endian = r.endian, placed.x = r.x, placed.y = r.y, placed.width = r.width;
    placed.height = r.height, placed.scale = r.scale, placed.stale = r.stale, placed.depth = r.depth;
    placed.float24 = r.float24, placed.d3d_centres = r.d3d_centres;
    placed.write_back->landed.store(landed, std::memory_order_release);
    take(image, placed.image, placed.layout);
    placed.stencil_valid = take(stencil, placed.stencil, placed.stencil_layout) && r.stencil_valid;
    for (const auto& [si, spare_scale] : spare_images) {
      Resolved::Spare spare;
      if (take(si, spare.image, spare.layout)) {
        spare.scale = spare_scale;
        placed.spares.push_back(std::move(spare));
      }
    }
  }
  std::vector<TextureCache::GpuSource> sources;
  uint32_t dropped = 0;
  const uint32_t source_count = in.u32();
  for (uint32_t k = 0; k < source_count && in.ok; ++k) {
    TextureCache::GpuSource s;
    const int32_t image = in.i32();
    s.base = in.u32(), s.format = VkFormat(in.u32()), s.pitch = in.u32(), s.endian = in.u32(), s.width = in.u32();
    s.height = in.u32(), s.scale = in.u32(), s.written_rows = in.u32();
    s.generation = in.u64(), s.written = in.u64(), s.order = in.u64(), s.epoch = in.u64();
    s.depth = in.u8(), s.overlaid = in.u8();
    // Its image is a resolve's (or a spare's) put back above: one that was not made is not a source.
    if (image < 0 || uint32_t(image) >= made.size() || !made[image].image.image || !made[image].owned) {
      ++dropped;
      continue;
    }
    s.image = made[image].image.image;
    sources.push_back(s);
  }
  for (Made& m : made) {
    if (m.image.image && !m.owned) DestroyImage(device_, m.image);
  }
  if (!in.ok) return summary = "damaged state (what came before it was put back)", false;
  textures_->RestoreGpuSources(sources, order, trimmed);
  resolve_generation_ = std::max(resolve_generation_, generation);
  char head[256];
  std::snprintf(head, sizeof(head), "renderer state put back: %u resolves, %zu GPU sources (%u dropped), %u images (%u not made)\n",
                resolve_count, sources.size(), dropped, image_count, unmade);
  summary = head + ResolveLayout();
  return true;
}

}  // namespace any360::gfx::vk
