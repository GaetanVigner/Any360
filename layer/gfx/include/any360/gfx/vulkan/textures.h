// Textures of any360::gfx's Vulkan renderer: what a texture fetch constant (6 dwords of the register file) describes,
// read from guest memory, endian-swapped, untiled and uploaded into a host image, viewed with the guest swizzle; and
// the samplers fetch constants and fetch instructions ask for.
//
// First step, deliberately narrow: 2D textures, base level only (no mips, no packed mip tail: textures of 16 texels or
// less a side are refused), unsigned components, the formats a host image can hold as they are (8, 8_8, 8_8_8_8,
// 2_10_10_10, DXT1/3/5, 16-bit and 32-bit float); untiling and conversion on the CPU, a texture uploaded again only
// when its memory changed (hashed per use). Cube, 3D, stacked, signed and mip-mapped textures are later steps.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "any360/gfx/diagnostics.h"
#include "any360/gfx/span_index.h"
#include "any360/gfx/texture_patches.h"
#include "device.h"

namespace any360::gfx::vk {

struct TextureFormatInfo {
  VkFormat format;
  uint32_t block_bytes;  // bytes a block (a texel, or a 4x4 block for DXT) takes
  uint32_t block_size;   // texels a block spans in x and y (1, or 4 for DXT)
  uint32_t swizzle;      // the format's own component swizzle (Xenos 3-bit codes: 0-3 RGBA, 4 zero, 5 one)
  // How each texel is converted for the host format (kNone: copied as it is): 32-bit depth words to float, or
  // 16-bit 5:6:5 and 1:5:5:5 with red and blue exchanged (the guest's red is in the low bits, the host's in the
  // high bits); 32-bit 10:11:11 or 11:11:10 (red in the low bits) unpacked to 16-bit normalized RGBA (8 bytes).
  // 6:5:5 rotated to 5:6:5 (red stays, the 6-bit blue in the host's green, read back by the swizzle); DXT3A blocks
  // (4-bit alpha) and CTX1 blocks (two-channel) decoded to texels; DXT3A_AS_1_1_1_1 blocks decoded to RGBA8 texels
  // whose components are the 4-bit value's bits (red bit 3, green bit 2, blue bit 1, alpha bit 0).
  enum Convert : uint32_t {
    kNone, kDepthUnorm24, kDepthFloat24, kSwapRedBlue565, kSwapRedBlue1555, kUnpack10_11_11, kUnpack11_11_10,
    kRotate655, kDecodeDxt3a, kDecodeCtx1, kDecodeGbgr, kDecodeBgrg, kDecodeDxt3aAs1111
  } convert = kNone;
  // The format a view reads signed components with (the same bits as signed normalized; float formats are signed
  // already), VK_FORMAT_UNDEFINED when there is none yet.
  VkFormat signed_format = VK_FORMAT_UNDEFINED;
  uint32_t block_height = 0;  // texels a block spans in y when not `block_size` (the 4:2:2 formats' 2x1 blocks)
  uint32_t block_rows() const { return block_height ? block_height : block_size; }
};

// Xenos float24 depth (20e4: 4 exponent bits, bias 15, 20 mantissa bits, no sign) to and from float, as the
// reference converts it (round to nearest even; negative and NaN give 0, too large the largest value).
float Float20e4ToFloat(uint32_t f24);
// Bytes a texel of a resolve takes in guest memory, by its image's format: the four-component 16-bit formats 8, R8
// (k_8) 1, R16_UINT (k_1_5_5_5) 2, the others 4.
constexpr uint32_t ResolveTexelBytes(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R16G16B16A16_UNORM:
    case VK_FORMAT_R16G16B16A16_SNORM: return 8;
    case VK_FORMAT_R16_UINT: return 2;
    case VK_FORMAT_R8_UNORM: return 1;
    default: return 4;
  }
}
uint32_t FloatTo20e4(float value);
// Xenos 7e3 (the k_2_10_10_10_FLOAT colour target's 10-bit components: 3 exponent bits, bias 3, 7 mantissa bits, no
// sign) to float, as the reference decodes a colour clear value (xenos::Float7e3To32).
float Float7e3ToFloat(uint32_t f10);
// The host format of a Xenos texture format, or nullptr when it is not handled yet.
const TextureFormatInfo* GuestTextureFormat(uint32_t xenos_format);

// The byte offset of block (x, y) in a tiled 2D surface `pitch` blocks wide (Xenos 32x32-block tiling).
int32_t TiledOffset2D(int32_t x, int32_t y, uint32_t pitch, uint32_t bytes_per_block_log2);
// The byte offset of block (x, y, z) in a tiled 3D texture `pitch` blocks wide and `height` blocks high (32x32x4
// tiles, as XGRAPHICS::TileVolume lays them).
int32_t TiledOffset3D(int32_t x, int32_t y, int32_t z, uint32_t pitch, uint32_t height, uint32_t bytes_per_block_log2);

// The content hash the cache keeps of a texture's guest memory (equal bytes, equal hash), exposed for its tests: `path`
// -1 as the cache picks it, 0 its SSE2 form, 1 its AVX2 form (SSE2 without AVX2); every form gives the same hash.
uint64_t TextureMemoryHash(const uint8_t* data, size_t size, int path = -1);

// A texture fetch constant's fields this module uses.
struct TextureFetch {
  uint32_t type = 0, signs = 0, clamp_x = 0, clamp_y = 0, clamp_z = 0, pitch = 0, tiled = 0;
  uint32_t format = 0, endian = 0, base = 0;  // base in bytes
  uint32_t width = 0, height = 0, depth = 0;
  uint32_t swizzle = 0, mag_filter = 0, min_filter = 0, mip_filter = 0, aniso = 0;
  uint32_t border_color = 0, dimension = 0, packed_mips = 0;
  uint32_t mip_min = 0, mip_max = 0, mip_address = 0;  // the mip levels' range, their storage (0: none)
  static TextureFetch Parse(const uint32_t dwords[6]);
  // The levels the texture has, as the reference reads them from the fetch constant: [first, last], level 0 from
  // the base address, levels 1 and up from the mip address.
  void Levels(uint32_t& first, uint32_t& last) const;
  // Slices of a 2D array or cube (1 for others).
  uint32_t slices() const { return dimension != 0 ? depth : 1; }  // stacked layers, cube faces or 3D z slices
  // The slices of a level: a 3D texture's z slices halve with each level, as its width and height do.
  uint32_t level_slices(uint32_t level) const { return dimension == 2 ? std::max(depth >> level, 1u) : slices(); }
};

// Where a level's texels are in guest memory (texture_util::GetGuestTextureLayout): the base level at the base
// address with the fetch constant's pitch; levels 1 and up one after the other at the mip address, each sized from
// the base rounded to powers of two; rows and columns aligned to 32 blocks, slices to 4 KB; the levels whose shorter
// side is 16 texels or less packed into the tail level's tile at their own offsets. A 3D texture's levels each hold
// the base's depth aligned to 4 in z slices (the level's own depth used, the rest unused), the whole aligned to 4 KB.
struct LevelPlacement {
  uint32_t address = 0, pitch_blocks = 0, row_pitch = 0, slice_stride = 0, x = 0, y = 0, z = 0;
  uint32_t z_rows = 0;      // a 3D level's block rows a z slice (tile-aligned): the 3D tiling's height
  uint32_t level_bytes = 0;  // the stored level, every slice: where the next one starts
  uint32_t extent_bytes = 0;  // what the level's data spans from its address
};
LevelPlacement PlaceLevel(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level);
// The bytes of a level's blocks, row after row and slice after slice with nothing between them.
size_t LevelBytes(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level);
// A level's blocks from guest memory (`mirror_bytes` of it at `physical`) in host byte order into `out` (LevelBytes of
// them), each written once and none read back, before any format conversion; zero past guest memory.
bool LoadGuestLevel(const uint8_t* physical, uint32_t mirror_bytes, const TextureFetch& t, const TextureFormatInfo& info,
                    uint32_t level, uint8_t* out, std::string& error);
// The inverse, for a 2D texture (one slice): the guest bytes in [begin, end) that the level's `blocks` hold, written at
// `out` (the byte of address `begin`), tiled and in the fetch constant's byte order. The bytes no block holds are left.
void StoreGuestLevel(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level, const uint8_t* blocks,
                     uint8_t* out, uint32_t begin, uint32_t end);

class TextureCache {
 public:
  TextureCache(Device& device, const uint8_t* physical, uint32_t mirror_bytes);
  ~TextureCache();

  // The view types the translated shaders declare: 2D and stacked textures as 2D arrays, 3D, cube.
  enum class ViewType { k2DArray, k3D, kCube };
  // A view of `type` of the texture `fetch` describes, with its swizzle, uploaded and ready for sampling; null with
  // `error` when it is not handled yet. A shader declares a 2D-array and a 3D binding for a fetch that can be either
  // and picks one at run time: the binding the texture's dimension does not match gets an empty texture.
  // `is_signed`: the view the shader's signed binding reads (the texture's signed format).
  VkImageView View(const uint32_t fetch[6], ViewType type, std::string& error, bool is_signed = false);
  // The sampler for `fetch` with a fetch instruction's filters (3 / 7: take the fetch constant's).
  VkSampler Sampler(const uint32_t fetch[6], uint32_t mag, uint32_t min, uint32_t mip, uint32_t aniso);

  // The texture `fetch` describes as RGBA8 pixels, swizzled as the guest asks (a front buffer to present; k_8_8_8_8
  // only for now).
  bool ReadRGBA8(const uint32_t fetch[6], uint32_t& width, uint32_t& height, std::vector<uint32_t>& pixels,
                 std::string& error) const;
  // For diagnostics: a level of the texture as this module loads it, decoded to RGBA8 (R in the low byte; the
  // fetch's swizzle not applied): 8-bit RGBA and the BC formats (DXT1-5, DXN, DXT5A).
  bool DecodeRGBA8(const uint32_t fetch[6], uint32_t level, uint32_t& width, uint32_t& height, std::vector<uint32_t>& pixels,
                   std::string& error) const;

  // The base level's blocks as uploads load them (host order, the format's conversion done): for checks and timings.
  bool LoadBlocks(const uint32_t fetch[6], std::vector<uint8_t>& blocks, std::string& error) const;
  // Level `level` of the texture `fetch` describes (any dimension), as uploads load it: for checks and timings.
  bool LoadLevelBlocks(const uint32_t fetch[6], uint32_t level, std::vector<uint8_t>& blocks, std::string& error) const;
  // The same level written straight into `out` (`bytes` long) as uploads of unconverted formats write their staging
  // memory; false for a format that needs a conversion or a size that does not match.
  bool LoadLevelInto(const uint32_t fetch[6], uint32_t level, uint8_t* out, size_t bytes, std::string& error) const;

  uint32_t uploads() const { return uploads_; }
  // Uploads of patched textures (texture_patches.h): a patch set or the guest's content under it changed.
  uint32_t patched_uploads() const { return patched_uploads_; }
  // The patches this cache applies (TexturePatches::Global() unless a test gives its own).
  void SetPatches(const TexturePatches* patches) { patches_ = patches; patches_seen_ = ~0ull; }
  // Changes when a patch is set or removed: a sampler chosen before (Sampler) may no longer fit its texture.
  uint64_t patches_generation() const { return patches_->generation(); }
  // Time spent hashing texture memory and loading levels for uploads (untiling, conversion), in nanoseconds.
  uint64_t ns_hash() const { return ns_hash_; }
  uint64_t ns_upload_copy() const { return ns_upload_copy_; }  // the uploads' copies into staging memory
  uint64_t ns_load() const { return ns_load_; }
  // Texture images created (vkCreateImage, its memory allocated and bound) and staging buffers made (none free fit):
  // counts, time (ns) and bytes, for what a frame that stalls spent (cumulative; read between frames).
  uint32_t images_created() const { return images_created_; }
  uint64_t ns_create() const { return ns_create_; }
  uint32_t staging_created() const { return staging_created_; }
  uint64_t staging_created_bytes() const { return staging_created_bytes_; }
  uint64_t ns_staging() const { return ns_staging_; }
  // The textures uploaded while diagnosing, by (base, format, width, height, layout: bit 0 tiled, bits 1-2 the
  // endianness, bits 3-4 the dimension): how many times and how long loading them took (all, the slowest), for
  // finding what is uploaded again and again and what costs.
  struct UploadStats {
    uint32_t count = 0;
    uint64_t ns = 0, ns_max = 0;
  };
  std::map<std::array<uint32_t, 5>, UploadStats>& upload_log() { return upload_log_; }
  // When guest memory may have changed, so a texture's content is hashed again before its next use (at most once
  // between two such events): a new frame (the CPU may have written anywhere), or [begin, end) written by the GPU
  // (a resolve) or reported by the title (coherency).
  void NewFrame() { ++epoch_; }
  // What a view returned earlier stays valid for (the renderer remembers views by fetch constant): the same epoch
  // (unless memory is watched), the same version, and no change queued.
  uint64_t epoch() const { return epoch_; }
  uint64_t version() const { return version_; }
  bool changes_queued() const {
    // Patches set or removed, or a patched image just composed (once: the draws ask again and pick it up), too.
    return any_changed_.load(std::memory_order_acquire) || CpuWritesDue() || patches_->generation() != patches_seen_ ||
           patch_job_done_->load(std::memory_order_acquire);
  }
  // A host that can watch guest memory for CPU writes (the reference runtime's physical memory access callbacks):
  // `watch(begin, end)` arms a one-shot watch, and the host reports writes with QueueCpuWrite. Watched textures
  // are hashed again only after such a write, not at every frame.
  void SetMemoryWatch(std::function<void(uint32_t, uint32_t)> watch) { watch_ = std::move(watch); }
  bool watching() const { return bool(watch_); }
  size_t texture_count() const { return textures_.size(); }
  // The frame the texture of the last view View returned was last used in, for a caller that reuses the view without
  // asking again to keep it marked (valid while version() is unchanged); null for an empty texture.
  uint64_t* last_used() const { return last_used_; }
  // The textures unused for more than `frames` frames, dropped: their images and views go to the caller, to destroy
  // once no batch reads them. Views returned before are invalid then (version() changes).
  void Evict(uint64_t frames, std::vector<Image>& images, std::vector<VkImageView>& views);
  void MemoryChanged(uint32_t begin, uint32_t end);
  // Several ranges at once (sorted and merged in place): a lookup a range when they are few against the textures,
  // else one pass over the textures.
  void MemoryChanged(std::vector<std::pair<uint32_t, uint32_t>>& ranges);
  // How the textures over an address range are found (MemoryChanged, CachedOver, CompressedOver, a CPU write over a GPU
  // source): kIndex by the index of their spans, kLinear by walking every texture, kCheck both, the walk's result
  // applied and every difference counted (index_mismatches; the first 16 and a total at destruction on stderr).
  // ANY360_TEXTURE_INDEX=linear or =check at construction.
  enum class SpanLookup { kIndex, kLinear, kCheck };
  void SetSpanLookup(SpanLookup lookup) { span_lookup_ = lookup; }
  SpanLookup span_lookup() const { return span_lookup_; }
  uint64_t index_mismatches() const { return index_mismatches_; }
  // Where uploads are recorded: the renderer's open batch (outside rendering), so an upload is one more command in it
  // rather than a submission waited for; draws recorded before it still read the old content, in GPU order. Without
  // one, each upload is submitted and waited for. BatchDone: the batch ran, its staging buffers are free.
  void SetRecorder(std::function<VkCommandBuffer()> recorder) { recorder_ = std::move(recorder); }
  // The staging buffers of the uploads recorded since the last call, for the batch that reads them to free.
  void TakeStaging(std::vector<Buffer>& out);
  // Staging buffers back from a batch that has run (any thread): kept for later uploads instead of freed.
  void RecycleStaging(std::vector<Buffer>& buffers);
  // MemoryChanged from another thread (the renderer's completion thread): applied before the next texture use.
  void QueueMemoryChanged(uint32_t begin, uint32_t end);
  // A CPU write the host's watch reported (any thread). It is applied before the next texture use once
  // CpuWritesVisible has been given a mark taken after it (CpuWriteMark), so draws kicked before the write keep the
  // content they were kicked with. Until CpuWritesVisible is first called, every reported write is applied at once.
  void QueueCpuWrite(uint32_t begin, uint32_t end);
  // The number of CPU writes reported so far (any thread).
  uint64_t CpuWriteMark() const { return cpu_reported_.load(std::memory_order_acquire); }
  // The CPU writes before `mark` are visible to the textures used from now on (the renderer's thread).
  void CpuWritesVisible(uint64_t mark) {
    cpu_visible_ = std::max({cpu_visible_ == UINT64_MAX ? 0 : cpu_visible_, cpu_applied_, mark});
  }
  // CPU writes reported but not yet visible (waiting for a mark).
  uint64_t cpu_writes_waiting() const {
    const uint64_t reported = CpuWriteMark();
    return reported - std::min(reported, std::max(cpu_applied_, cpu_visible_));
  }

  // Guest memory a resolve left on the GPU (its texels at their coordinates in `image`, the renderer's): a texture
  // that reads exactly that destination (same base, pitch, host format and endianness; tiled 2D, one level) is
  // sampled from the image itself when it is one slice of the image's exact size in a format a view can show the
  // bytes in (SetSourceView), else copied from it on the GPU (rows past the image, within its last 32-row tile, as
  // zeros), instead of being read from memory, which a large resolve does not write. A new resolve to the base
  // replaces it (with a new generation); DropGpuSources forgets those in a range.
  struct GpuSource {
    VkImage image = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t base = 0, pitch = 0, endian = 0, width = 0, height = 0;
    uint64_t generation = 0;
    bool depth = false;  // a depth resolve (R32F depth values): read by the depth formats (k_24_8, k_24_8_FLOAT)
    uint32_t scale = 1;  // host texels a guest texel along each axis (a resolution-scaled resolve)
    // The generation of its last write into the image (SetGpuSource): a trim of its rows (another generation) keeps it.
    uint64_t written = 0;
    uint64_t order = 0;  // when it was set among the sources (a trimmed one keeps it): the newest wins rows two hold
    bool overlaid = false;  // a newer resolve wrote over its first rows (only its rows below are its own)
    // Guest rows from its base the resolve wrote (its rectangle's bottom, with what earlier resolves there left
    // unwritten): the memory it wrote over, which may be less than its image holds (an image kept for the
    // destination, larger from an earlier resolve). 0: the image's rows.
    uint32_t written_rows = 0;
    uint64_t epoch = 0;  // the frame it was set in (SetGpuSource): for diagnostics, a miss's age
  };
  void SetGpuSource(const GpuSource& source);
  // The sources as they are, for a capture's start state (`order`: the last order given, `trimmed`: the last
  // generation a trim gave; each source's epoch becomes its age in frames), and put back as they were into a cache
  // that holds none (a replay's, before its first kick): no trim, no drop. The CPU writes reported before (the
  // capture's first pages: memory as the sources' resolves left it) are applied first, so they do not drop them.
  std::vector<GpuSource> SaveGpuSources(uint64_t& order, uint64_t& trimmed) const;
  void RestoreGpuSources(const std::vector<GpuSource>& sources, uint64_t order, uint64_t trimmed);
  // The source at `base` (nullptr: none).
  const GpuSource* FindGpuSource(uint32_t base) const {
    const auto it = gpu_sources_.find(base);
    return it == gpu_sources_.end() ? nullptr : &it->second;
  }
  // A depth resolve stored a second time straight into each texture that samples it among other resolves (bands one
  // under the other, stacked slices), so those textures need no copy out of them: each texture's image, a storage
  // view of its layer, and where the resolve's texel (0, 0) lands in it (texels outside [0, width) x [0, height) are
  // not stored). Learned from the copies such a texture made (the first sampling copies), at most kFusedTargets a
  // resolve. The images are in SHADER_READ_ONLY_OPTIMAL and to be left so.
  struct FusedTarget {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t layer = 0;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
  };
  static constexpr size_t kFusedTargets = 4;
  void FusedDepthTargets(uint32_t base, uint32_t pitch, VkImage image, std::vector<FusedTarget>& targets);
  // After the resolve at `base` was stored into its FusedDepthTargets: the generation SetGpuSource gave it, and the
  // rectangle it covered in its source (all of the source: the texture holds it whatever it held before), and the
  // resolve's image (the textures that took it were stored into, its source at `base` kept or not).
  void FusedDepthWritten(uint32_t base, uint64_t generation, int32_t x0, int32_t y0, uint32_t width, uint32_t height,
                         uint32_t source_width, uint32_t source_height, VkImage image);
  uint32_t fused_skips() const { return fused_skips_; }  // copies out of depth resolves not made: stored in place
  // Sampling a source's image itself instead of a copy (the renderer owns the image and its layout): a 2D-array view
  // of `source.image` in `format` with `components`, the image put in SHADER_READ_ONLY_OPTIMAL before the draws
  // recorded next. VK_NULL_HANDLE: copied instead (the image is no longer the destination's).
  void SetSourceView(std::function<VkImageView(const GpuSource&, VkFormat, VkComponentMapping)> source_view) {
    source_view_ = std::move(source_view);
  }
  // Before a copy out of a source: its image put in TRANSFER_SRC_OPTIMAL (it may be sampled in place since).
  void SetSourceForCopy(std::function<void(const GpuSource&)> source_for_copy) { source_for_copy_ = std::move(source_for_copy); }
  // A k_8_8_8_8 texture over a depth resolve kept on the GPU (the same base, pitch and byte order): its texels the
  // guest's depth words (depth << 8, stencil 0) as a write-back would leave them in memory. `prepare` (before the
  // copy is recorded: it may flush) says whether it can; `record` writes `width` x `height` of them from the source's
  // image (TRANSFER_SRC_OPTIMAL) into `image`'s first layer (TRANSFER_DST_OPTIMAL).
  void SetDepthWords(std::function<bool(const GpuSource&, uint32_t, uint32_t)> prepare,
                     std::function<void(VkCommandBuffer, const GpuSource&, VkImage, uint32_t, uint32_t)> record) {
    depth_words_prepare_ = std::move(prepare), depth_words_record_ = std::move(record);
  }
  uint32_t depth_word_copies() const { return depth_word_copies_; }  // textures made of a depth resolve's words
  // Whether the last view View returned is a source's own image: valid only for the draws recorded next (its layout
  // changes with the next resolve or write-back), so not to be kept by fetch constant.
  bool last_view_direct() const { return last_view_direct_; }
  uint32_t direct_views() const { return direct_views_; }
  // Called before a texture's memory [begin, end) is read on the CPU: the renderer writes there what a resolve left
  // on the GPU only, when the texture does not read it as it is (another layout, stacked slices...).
  void SetBeforeMemoryRead(std::function<void(uint32_t, uint32_t)> callback) { before_read_ = std::move(callback); }
  const std::function<void(uint32_t, uint32_t)>& BeforeMemoryRead() const { return before_read_; }
  // `cause` for diagnostics; `memory_holds_it`: guest memory holds the data now (a resolve on the CPU wrote it), so a
  // texture reading memory there is no miss.
  void DropGpuSources(uint32_t begin, uint32_t end, const char* cause = "dropped", bool memory_holds_it = false);
  // Forgets the sources whose rows a CPU write covers, in part or whole: the title's data is in memory there now, so a
  // texture over them reads memory, not what the resolve left in its image (its write-back landed or not).
  void DropGpuSourcesWritten(const std::vector<std::pair<uint32_t, uint32_t>>& writes);
  bool CachedOver(uint64_t begin, uint64_t end) const;
  // For diagnostics: the cached compressed texture (DXT, DXN, CTX1, 5:6:5) over [begin, end) used last: its base,
  // format and the frames since it was used (0: this frame). Called on the cache's own thread.
  bool CompressedOver(uint32_t begin, uint32_t end, uint32_t& base, uint32_t& format, uint64_t& age) const;
  // Whether the last view View returned is of a resolution-scaled texture (copied from a scaled GPU source: scale x
  // scale texels a guest texel), which the shaders sample with the scale taken into account.
  bool last_view_scaled() const { return last_view_scaled_; }
  // Whether the last view View returned is of a patched texture (texture_patches.h): enlarged, with detail of its
  // own past the guest's resolution.
  bool last_view_patched() const { return last_view_patched_; }
  uint32_t gpu_copies() const { return gpu_copies_; }
  // GPU sources (resolves kept on the GPU, write-back landed or not) a CPU write covered: textures read memory there.
  uint64_t cpu_dropped_sources() const { return cpu_dropped_sources_; }
  // For diagnostics: textures over a GPU source that could not use it (read from guest memory instead), by what they
  // are, the source and why it was not used; with when it happened and what guest memory held of the source then.
  struct SourceMiss {
    uint32_t count = 0;
    uint64_t first_frame = 0, last_frame = 0;  // NewFrame's count
    uint64_t min_age = UINT64_MAX, max_age = 0;  // frames since the source was set (SetGpuSource)
    uint64_t min_resolves = UINT64_MAX, max_resolves = 0;  // resolves set since it
    // Per miss, what guest memory held of the source then (SourceState): kSourceStates' order.
    std::array<uint32_t, 5> states{};
    std::string detail;  // at its first miss: every source over the texture, the sources dropped there lately
  };
  static constexpr const char* kSourceStates[5] = {"no resolve there", "kept on the GPU only", "write-back pending",
                                                   "write-back landed", "memory holds another resolve"};
  static constexpr size_t kSourceMissesMax = 64;  // distinct misses kept between two reads (more: counted only)
  std::map<std::string, SourceMiss>& source_misses() { return source_misses_; }
  uint64_t source_misses_over() const { return source_misses_over_; }
  // One miss as a log line (after the "not using it:" prefix).
  static std::string FormatSourceMiss(const std::string& why, const SourceMiss& miss);
  // For diagnostics: what guest memory holds of the resolve at a destination base (an index into kSourceStates).
  void SetSourceState(std::function<uint32_t(uint32_t)> state) { source_state_ = std::move(state); }
  // The frames counted so far (NewFrame).
  uint64_t frame() const { return epoch_; }
  // For diagnostics: copies out of a GPU source that were not sampled in place instead, by reason (and texels).
  std::map<std::string, std::pair<uint32_t, uint64_t>>& source_copies() { return source_copies_; }

 private:
  // A level's blocks in host order, slice after slice (level 0: the base).
  bool LoadLevel(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level, std::vector<uint8_t>& blocks,
                 std::string& error) const;
  // Its parts: the blocks in host byte order written once into `out` (LevelBlockBytes; write-combined memory will do),
  // then the format's conversion in place (none for TextureFormatInfo::kNone).
  static size_t LevelBlockBytes(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level);
  bool LoadLevelRaw(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level, uint8_t* out, std::string& error) const;
  bool ConvertLevel(const TextureFetch& t, const TextureFormatInfo& info, uint32_t level, std::vector<uint8_t>& blocks) const;

  VkImageView ViewMiss(const uint32_t fetch[6], ViewType type, std::string& error, bool is_signed,
                       const std::array<uint32_t, 8>& fast_key);
  VkImageView PatchedView(const uint32_t fetch[6], const TextureFetch& t, const TextureFormatInfo& info,
                          const TexturePatch& patch, const std::array<uint32_t, 8>& fast_key, bool is_signed, std::string& error);

  struct Texture {
    Image image;  // the view member is unused: views are per swizzle
    uint64_t content_hash = 0;
    uint64_t validated = 0;       // the epoch its content was last hashed in
    uint32_t begin = 0, end = 0;  // the guest memory its levels span
    uint64_t gpu_generation = 0;  // the GPU source generation it was copied from (0: from memory)
    std::vector<uint64_t> source_generations;  // for diagnostics: each source's generation at the last copy
    // Each depth resolve (by base) whose texels this image holds as resolved: the generation stored (by a copy, or
    // by the resolve itself: FusedDepthWritten). Emptied when the image is loaded from memory.
    struct FusedMark {
      uint64_t generation = 0;
      int32_t y = 0;
      uint32_t layer = 0;
      uint64_t seq = 0;  // when the image last took this source's texels (fused_seq): a later write of another
                         // source may lie over them
    };
    uint64_t fused_seq = 0;  // writes into the image (copies, stores), counted
    std::map<uint32_t, FusedMark> fused_written;  // and where in the image (the row of its top, the layer)
    uint64_t used = 0;            // the epoch (frame) it was last used in
    std::map<uint32_t, VkImageView> views;  // by host swizzle, bit 16: signed
    uint32_t index_slot = UINT32_MAX;  // its place in span_index_
    const std::array<uint32_t, 5>* key = nullptr;  // its key in textures_ (set with its span)
  };
  // The span a texture's levels cover, set and indexed.
  void SetSpan(const std::array<uint32_t, 5>& key, Texture& texture, uint32_t begin, uint32_t end);
  // Calls `visit(texture)` for each texture with begin < `end` and `begin` < its end (as span_lookup_ says), until it
  // returns true; returns whether it did.
  template <typename F>
  bool ForEachOver(uint64_t begin, uint64_t end, F&& visit) const;

  Device& device_;
  const uint8_t* physical_;
  uint32_t mirror_bytes_;
  std::map<std::array<uint32_t, 5>, std::unique_ptr<Texture>> textures_;
  SpanIndex<Texture, &Texture::index_slot> span_index_;  // the textures of textures_ whose span is set
  SpanLookup span_lookup_ = SpanLookup::kIndex;
  // MemoryChanged with several ranges looks each range up while textures >= ranges x this, else walks the textures once.
  static constexpr size_t kRangesPerTextureLookup = 16;
  mutable uint64_t index_mismatches_ = 0, index_checks_ = 0;
  mutable std::vector<Texture*> check_walk_, check_index_;  // kCheck's two results
  std::map<std::array<uint32_t, 10>, VkSampler> samplers_;
  std::vector<uint8_t> scratch_;
  Image empty_[3];  // 1x1 black textures by ViewType, made on first use
  VkImageView Empty(ViewType type, std::string& error);
  // Whether the device samples `format` in optimal tiling and copies into it (asked once a format).
  bool Sampleable(VkFormat format);
  std::vector<std::pair<VkFormat, bool>> sampleable_;
  uint32_t uploads_ = 0, patched_uploads_ = 0;
  const TexturePatches* patches_ = &TexturePatches::Global();
  uint64_t patches_seen_ = 0;
  // A patched texture's host image being composed on a thread of its own: the hash it shows, its levels' texels.
  struct PatchJob {
    uint64_t hash = 0;
    std::promise<void> promise;
    std::shared_future<void> ready;
    std::vector<uint8_t> blocks;
    std::vector<VkBufferImageCopy> regions;
  };
  std::map<std::array<uint32_t, 5>, std::shared_ptr<PatchJob>> patch_jobs_;
  // A patched texture's guest memory hash (its slot's content hash also holds the patch's version).
  std::map<std::array<uint32_t, 5>, uint64_t> patch_memory_hashes_;
  // Set by a job when its image is ready (shared: a job outlives the cache if it must).
  std::shared_ptr<std::atomic<bool>> patch_job_done_ = std::make_shared<std::atomic<bool>>(false);
  uint64_t ns_hash_ = 0, ns_load_ = 0, ns_upload_copy_ = 0;
  uint32_t images_created_ = 0, staging_created_ = 0;
  uint64_t ns_create_ = 0, staging_created_bytes_ = 0, ns_staging_ = 0;
  std::map<std::array<uint32_t, 5>, UploadStats> upload_log_;
  uint64_t epoch_ = 1;
  std::function<void(uint32_t, uint32_t)> watch_;
  uint64_t source_order_ = 0;
  uint64_t trimmed_generation_ = uint64_t(1) << 62;  // generations of trimmed sources (apart from the renderer's)
  // Views already checked, by fetch constant, view type and signedness: valid until the next frame or the next change
  // of guest memory or GPU sources (version_), so most draws skip parsing, placing and hashing.
  uint64_t version_ = 1;
  struct FastView {
    VkImageView view;
    uint64_t epoch, version;
    bool scaled;
    bool patched;
    uint64_t* used;
  };
  bool last_view_scaled_ = false, last_view_direct_ = false, last_view_patched_ = false;
  uint32_t direct_views_ = 0;
  std::function<VkImageView(const GpuSource&, VkFormat, VkComponentMapping)> source_view_;
  std::function<void(const GpuSource&)> source_for_copy_;
  std::function<bool(const GpuSource&, uint32_t, uint32_t)> depth_words_prepare_;
  std::function<void(VkCommandBuffer, const GpuSource&, VkImage, uint32_t, uint32_t)> depth_words_record_;
  uint64_t* last_used_ = nullptr;
  struct FastKeyHash {
    size_t operator()(const std::array<uint32_t, 8>& key) const {
      uint64_t h = 0xCBF29CE484222325ull;
      for (uint32_t v : key) h = (h ^ v) * 0x100000001B3ull;
      return size_t(h ^ (h >> 31));
    }
  };
  std::unordered_map<std::array<uint32_t, 8>, FastView, FastKeyHash> fast_;
  std::function<VkCommandBuffer()> recorder_;
  std::vector<Buffer> pending_staging_;  // staging buffers of uploads recorded in the open batch
  // Staging buffers free for uploads (a video plane each frame would otherwise allocate device memory each frame).
  bool AcquireStaging(VkDeviceSize size, Buffer& out);
  std::mutex staging_mutex_;
  std::vector<Buffer> free_staging_;
  VkDeviceSize free_staging_bytes_ = 0;
  // Reused by each upload: the levels' blocks and copy regions.
  std::vector<uint8_t> upload_blocks_, upload_level_;
  std::vector<VkBufferImageCopy> upload_regions_;
  std::mutex changed_mutex_;
  std::vector<std::pair<uint32_t, uint32_t>> changed_;  // queued MemoryChanged ranges
  std::vector<std::pair<uint32_t, uint32_t>> changed_taken_;  // reused to apply them
  std::vector<std::pair<uint32_t, uint32_t>> cpu_taken_;  // the CPU writes among them (DropGpuSourcesWritten)
  uint64_t cpu_dropped_sources_ = 0;  // GPU sources a CPU write covered
  std::atomic<bool> any_changed_{false};  // checked by each View without the lock
  // CPU writes in report order: cpu_writes_[i] is write number cpu_applied_ + i.
  std::vector<std::pair<uint32_t, uint32_t>> cpu_writes_;
  std::atomic<uint64_t> cpu_reported_{0};
  uint64_t cpu_applied_ = 0, cpu_visible_ = UINT64_MAX;
  bool CpuWritesDue() const { return cpu_visible_ > cpu_applied_ && cpu_reported_.load(std::memory_order_acquire) > cpu_applied_; }
  void TakeChanges();
  std::map<uint32_t, GpuSource> gpu_sources_;  // by base
  std::function<void(uint32_t, uint32_t)> before_read_;
  uint32_t gpu_copies_ = 0;
  std::map<std::string, SourceMiss> source_misses_;
  uint64_t source_misses_over_ = 0;
  std::function<uint32_t(uint32_t)> source_state_;
  // For diagnostics: the GPU sources dropped lately (the last kSourceDrops), what dropped them and when.
  struct SourceDrop {
    uint32_t begin = 0, end = 0;  // the memory its rows covered
    uint64_t frame = 0;
    const char* cause = nullptr;
    bool memory_holds_it = false;
  };
  static constexpr size_t kSourceDrops = 32;
  std::array<SourceDrop, kSourceDrops> source_drops_{};
  size_t source_drops_next_ = 0;
  void NoteSourceDrop(uint32_t base, const GpuSource& s, const char* cause, bool memory_holds_it = false);
  // A texture reading guest memory where a GPU source is, or one was dropped lately: noted in source_misses_.
  void NoteSourceMiss(const TextureFetch& t, const TextureFormatInfo& info, uint32_t first_level, uint32_t last_level,
                      const std::pair<uint32_t, uint32_t>* ranges, size_t range_count);
  std::map<std::string, std::pair<uint32_t, uint64_t>> source_copies_;
  // Depth resolves stored straight into a texture (FusedDepthTarget), by the resolve's base: the texture's key, the
  // row and layer the resolve's top row lands on, the resolve's pitch.
  struct Fused {
    std::array<uint32_t, 5> key{};
    int32_t y = 0;
    uint32_t layer = 0, pitch = 0;
    // The source as the texture last held it, taken by FusedDepthTarget: the resolve stored into the texture
    // carries it on only from there (any other write to the source in between: the texture copies again).
    uint64_t generation = 0;
    VkImage image = VK_NULL_HANDLE;
  };
  std::map<uint32_t, std::vector<Fused>> fused_;
  bool FusedDepthTarget(uint32_t base, uint32_t pitch, VkImage image, Fused& entry, FusedTarget& target);
  void FusedWritten(Fused& entry, Texture& texture, uint32_t base, uint64_t generation, int32_t x0, int32_t y0,
                    uint32_t width, uint32_t height, uint32_t source_width, uint32_t source_height);
  uint32_t fused_skips_ = 0;
  uint32_t depth_word_copies_ = 0;
  bool fused_off_ = false;  // ANY360_NO_FUSED_DEPTH=1: every such texture copies (the A/B and image checks)
};

}  // namespace any360::gfx::vk
