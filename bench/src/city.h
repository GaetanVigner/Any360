// The city scene's content and command stream: procedural geometry, textures and shaders, and the PM4 of a frame the
// way an XDK D3D runtime writes it (registers, constants, fetch constants, indexed draws, resolves). Pure data
// generation over guest memory: no thread, no system call, no GPU. The title code (title.cpp) owns the memory and
// decides when each piece runs.
#pragma once

#include <cstdint>
#include <vector>

namespace any360::bench {

constexpr uint32_t kTextureSize = 256, kMinimapSize = 256, kTextureCount = 16;
constexpr uint32_t kBoxVertices = 24, kBoxIndices = 36, kQuadVertices = 4, kQuadIndices = 6;
constexpr uint32_t kVertexFloats = 6;  // position xyzw, texcoord uv
constexpr uint32_t kMatrixWords = 16;
constexpr uint32_t kMinimapObjects = 512;

enum class TextureKind : uint32_t { k8888, kDxt1, kDxt5 };
TextureKind KindOf(uint32_t texture);
// The CPU textures (and the stream pack's) written as a PC asset: linear and little-endian, fetched untiled with
// no endian swap. Set before any texture is written.
void SetPreconvertedTextures(bool on);
bool PreconvertedTextures();
uint32_t TextureBytes(uint32_t texture);

// Guest memory the title allocated for the scene: physical addresses (the GPU's) and the host pointer of physical 0.
struct CityMemory {
  uint8_t* physical = nullptr;
  uint32_t geometry = 0;  // box, ground quad, billboard quad vertices, then their indices
  uint32_t textures[kTextureCount] = {};
  uint32_t minimap = 0;  // the minimap pass's resolve destination, sampled by the billboard
  uint32_t front = 0;    // the front buffer
  uint32_t rects = 0;    // the resolve rectangles (main, minimap, then the bands')
  uint32_t depth = 0;    // msaa: the main pass's depth resolved, band by band
  uint32_t queries = 0;  // msaa: the occlusion queries' blocks (QueryBlock)
  uint32_t hdr_scene = 0;               // hdr: the HDR pass's resolve (HdrSize, 8 bytes a texel, tiled)
  uint32_t bloom[4] = {};               // hdr: the bloom chain's resolves (BloomSize)
  uint32_t memexport[2] = {};           // --memexport: the buffers of even and odd frames (kMemexportBytes each)
};
uint32_t GeometryBytes();
constexpr uint32_t kRectBytes = 64;

struct CityOptions {
  uint32_t objects = 2000;
  uint32_t width = 1280, height = 720;
  // 1: the city scene. 2 or 4: the msaa scene, the main pass at that MSAA in predicated tiles (Bands).
  uint32_t samples = 1;
  // The billboard reads the minimap's resolve through memory (a linear fetch over its destination) instead of the
  // resolve's image: each frame's texture read waits for the resolve's write into guest memory.
  bool read_resolves = false;
  // The hdr scene: 0 none; 1 the city into a k_2_10_10_10_FLOAT target; 2 into a k_16_16_16_16 one (960x544, which
  // EDRAM holds at 8 bytes a pixel with its depth). Resolved with an exponent bias, a bloom chain of 4 downsampling
  // passes each resolved and sampled back, then a tonemap pass into the 8888 front buffer.
  uint32_t hdr = 0;
  // The records scene: the frame's commands written as Any360's native D3D records (0x7E packets) instead of PM4.
  bool records = false;
  // --memexport: a vertex shader writes kMemexportElements elements into a buffer through memexport each frame (drawn
  // without rasterization), which the title reads back once the frame's fence has passed.
  bool memexport = false;
};
constexpr uint32_t kMemexportElements = 1024, kMemexportBytes = kMemexportElements * 16;
constexpr uint32_t kBloomLevels = 4;

// The msaa scene's occlusion queries: one a texture's buildings and a band, begin and end blocks of 32 bytes (D3D's
// layout: Total, ZFail, ZPass, StencilFail; A and B), two sets used by alternate frames.
constexpr uint32_t kMaxBands = 3, kQueryGroups = kTextureCount, kQueryBlockBytes = 0x40;
constexpr uint32_t kQueryBytes = 2 * kMaxBands * kQueryGroups * 2 * kQueryBlockBytes;
// What the title read of a frame's queries.
struct QueryResults {
  uint32_t answered = 0;  // end blocks the GPU had written
  uint64_t samples = 0;   // their ZPass counts summed
};

// Per object, written by the workers each frame: visible (main view), the main and minimap matrices (rows of
// clip = M * position), big-endian words as a title keeps them, ready to copy into SET_CONSTANT packets.
struct ObjectSlot {
  uint32_t visible;  // big-endian 0/1
  uint32_t texture;  // big-endian
  uint32_t tint;     // big-endian packed RGBA8, expanded by the render thread
  uint32_t bins;     // big-endian: the bands (msaa) its box reaches on screen, bit per band
  uint32_t main[kMatrixWords];
  uint32_t minimap[kMatrixWords];
};
static_assert(sizeof(ObjectSlot) == 144);

class City {
 public:
  explicit City(const CityOptions& options);
  const CityOptions& options() const { return options_; }

  // Writes the meshes, every texture and the resolve rectangles into guest memory.
  void Build(const CityMemory& m) const;
  // Objects [begin, end) for `frame`: visibility and matrices into `slots` (host pointer to guest memory).
  void Animate(uint32_t frame, uint32_t begin, uint32_t end, ObjectSlot* slots) const;
  // Texture `texture`'s bytes for `seed` (its guest layout: tiled, big-endian texels, 16-bit-swapped DXT blocks) into
  // `out` (TextureBytes(texture) bytes), as Build and Stream write them.
  static void TextureContent(uint32_t texture, uint32_t seed, uint8_t* out);
  // The CPU's texture writes of `frame` (a dynamic texture every frame, a compressed one every 60): the byte ranges
  // written, as physical [begin, end) pairs.
  void Stream(uint32_t frame, const CityMemory& m, std::vector<uint32_t>& written) const;
  // The frame's PM4 into `out` (host pointer to the command buffer, big-endian dwords); returns its dwords. `slots`
  // as Animate left them.
  uint32_t WriteFrame(uint32_t frame, const CityMemory& m, const ObjectSlot* slots, uint8_t* out) const;
  // An upper bound of WriteFrame's dwords.
  uint32_t MaxFrameDwords() const;
  // The msaa scene's predicated tiles: how many, and band `k`'s first row and rows (32-row aligned, each colour and
  // depth band within EDRAM's 10 MB: 2 bands at 2x, 3 at 4x). One band of the whole height at 1x.
  uint32_t Bands() const;
  void Band(uint32_t k, uint32_t& top, uint32_t& rows) const;
  // The physical address of query `group`'s block for band `band` in the set of `frame` (end: its end block).
  static uint32_t QueryBlock(const CityMemory& m, uint32_t frame, uint32_t band, uint32_t group, bool end);
  // Polls `frame`'s queries as D3D's GetData does: the end blocks the GPU has written and their counts.
  QueryResults ReadQueries(const CityMemory& m, uint32_t frame) const;
  // hdr: the HDR pass's size; bloom level `level`'s size and its resolve's pitch (texels, a multiple of 32).
  void HdrSize(uint32_t& width, uint32_t& height) const;
  static void BloomSize(uint32_t level, uint32_t& width, uint32_t& height, uint32_t& pitch);
  // The bytes of the hdr scene's resolve and of a bloom level's (8 bytes a texel, rows padded to 32).
  uint32_t HdrSceneBytes() const;
  static uint32_t BloomBytes(uint32_t level);
  // The swap's front buffer fetch constant (6 dwords, the front buffer's virtual address), as a title gives VdSwap.
  void FrontBufferFetch(uint32_t front_virtual, uint32_t out[6]) const;

  // Audio: 256 samples of 6 channels (channel after channel, big-endian floats) starting at sample `first`.
  static void Mix(uint64_t first, uint8_t* out);

 private:
  CityOptions options_;
  uint32_t grid_ = 0;
  std::vector<uint32_t> vs_, ps_tint_, ps_plain_, ps_constant_, vs_memexport_;
};

}  // namespace any360::bench
