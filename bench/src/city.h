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
  // The exports scene's buffers of even and odd frames: (a) the points' vertices, (b) the CPU's reads, (c) the
  // large range the CPU writes around the export.
  uint32_t exports_a[2] = {}, exports_b[2] = {}, exports_c[2] = {};
  uint32_t exports_marker = 0;  // the frame number + 1, written by the GPU once it has taken (c)'s export
  uint32_t stream = 0;          // exports-stream: the declared stream (kStreamExportElements)
  // gpu: the shaders' microcode (IM_LOAD), the object slots' physical addresses (LOAD_ALU_CONSTANT), the fence word.
  uint32_t shader_blob = 0, slots[2] = {}, gpu_fence = 0;
  uint32_t gpu_geometry = 0;  // gpu: the boxes' vertices and indices in the titles' layouts (kGpuGeometryBytes)
  // gpu: the texture probe's textures, its depth resolve and the probe's resolve (kGpuTextureBytes, City::CheckProbe).
  uint32_t gpu_textures = 0;
};
uint32_t GeometryBytes();
constexpr uint32_t kRectBytes = 64;

struct CityOptions {
  uint32_t objects = 2000;
  // The guest frame. One larger than EDRAM (1920x1080) is drawn in predicated bands: another command stream than the
  // 1280x720 frame's, whatever the resolution scale of either.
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
  // The exports scene (bench v2): memexport draws and the three ways a title consumes what they wrote.
  // (a) kExportDrawsA draws a frame each write kExportPointsA vertices, drawn right after as points (the GPU reads them:
  //     no CPU readback); (b) kExportsB small exports the CPU reads after the frame's fence; (c) one export of
  //     kExportWindowC elements into a stream of kExportRangeC elements while the CPU writes the rest of that stream
  //     (Call of Duty: Black Ops's streamed textures): only the exported words may change. The CPU writes once the GPU
  //     has taken the export (exports_marker), before the export's data is back in guest memory where that is
  //     asynchronous.
  bool exports = false;
  // The exports-stream scene (bench v2): kStreamExports memexport draws a frame each declaring the same large stream
  // (kStreamExportElements, as Split/Second's 66 MB one) and writing kStreamExportWrite elements of it at its own
  // offset (a few KB). The first kStreamExportsDrawn write vertices drawn right after as points (the GPU reads them),
  // the rest the CPU reads after the frame's fence; once the GPU has taken the frame's exports (exports_marker) the
  // CPU writes kStreamGuard elements after every window, which must stay as it wrote them.
  bool exports_stream = false;
  // The gpu scene (bench v2): the city submitted as the titles submit theirs: shaders loaded by address (IM_LOAD),
  // the boxes' matrices by LOAD_ALU_CONSTANT from the object slots, INVALIDATE_STATE, the LO/HI bin packets, REG_RMW,
  // and a WAIT_REG_MEM on a MEM_WRITE fence each frame; the same picture as the city's.
  bool gpu = false;
};
constexpr uint32_t kShaderBlobBytes = 64 * 1024, kGpuGeometryBytes = 8192;
// gpu: the boxes split by object index into the ways the titles draw them (City::WriteFrame).
constexpr uint32_t kGpuBoxVariants = 5;
// gpu: the texture probe's cells (64x64 texels each, eight a row in a 512x128 target: its resolve, 256 KB, is one the
// renderer reads back into guest memory for the CPU) and its memory.
constexpr uint32_t kGpuProbeCells = 16, kGpuProbeSize = 64, kGpuProbeWidth = 512, kGpuProbeHeight = 128;
// gpu: the render-target probe's cells: k_8_8_8_8, k_2_10_10_10, k_16_16_16_16_FLOAT (three targets of one draw),
// k_32_FLOAT (the fourth, fetched as a texture), D24S8 read as k_8_8_8_8.
constexpr uint32_t kGpuRtCells = 5;
constexpr uint32_t kGpuTextureBytes = 0x100000;
constexpr uint32_t kStreamExports = 130, kStreamExportsDrawn = 20, kStreamExportWrite = 128, kStreamGuard = 16;
constexpr uint32_t kStreamExportElements = 2u << 20, kStreamExportBytes = kStreamExportElements * 16;  // 32 MB
// The element export k of frame `frame` starts at: even frames in the first half, odd in the second.
inline uint32_t StreamExportOffset(uint32_t frame, uint32_t k) {
  return (frame & 1) * (kStreamExportElements / 2) + k * 8000 + (frame / 2 % 4) * 256;  // within its half
}
constexpr uint32_t kExportDrawsA = 120, kExportPointsA = 64, kExportBytesA = kExportDrawsA * kExportPointsA * 16;
constexpr uint32_t kExportsB = 4, kExportElementsB = 64, kExportBytesB = kExportsB * kExportElementsB * 16;
constexpr uint32_t kExportRangeC = 65536, kExportWindowC = 256, kExportBytesC = kExportRangeC * 16;
// The element the exports scene's (c) export starts at in frame `frame`.
inline uint32_t ExportWindowC(uint32_t frame) { return 4096 + (frame % 7) * 1024; }
// (a): draw k's first point in frame `frame` and the step between points, in clip space.
inline void ExportPointsA(uint32_t frame, uint32_t k, float origin[2], float step[2]) {
  origin[0] = -0.95f + float(k % 12) * 0.16f + float(frame % 4) * 0.01f, origin[1] = 0.9f - float(k / 12) * 0.18f;
  step[0] = 0.0016f, step[1] = -0.0016f;
}
// (c): the word the CPU writes at word `index` of the range in frame `frame`.
inline uint32_t ExportPatternC(uint32_t frame, uint32_t index) { return (frame * 2654435761u) ^ (index * 40503u) ^ 0x5A5A5A5Au; }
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
  // depth band within EDRAM's 10 MB: 2 bands at 2x, 3 at 4x). At 1x one band of the whole height, or as many as the
  // size needs (2 at 1920x1080).
  uint32_t Bands() const;
  void Band(uint32_t k, uint32_t& top, uint32_t& rows) const;
  // Whether the scene of `options` can be drawn at their size: any at 1280x720, those of the plain city at others.
  static bool Fits(const CityOptions& options);
  // The front buffer's bytes (its tiled rows padded to 32 in bands).
  uint32_t FrontBytes() const;
  // The physical address of query `group`'s block for band `band` in the set of `frame` (end: its end block).
  static uint32_t QueryBlock(const CityMemory& m, uint32_t frame, uint32_t band, uint32_t group, bool end);
  // Polls `frame`'s queries as D3D's GetData does: the end blocks the GPU has written and their counts.
  QueryResults ReadQueries(const CityMemory& m, uint32_t frame) const;
  // gpu: the texture probe's resolve of frame `last_frame` against what each cell's texture held then: the texels
  // wrong in each cell into `wrong`, their sum returned.
  uint32_t CheckProbe(const CityMemory& m, uint32_t last_frame, uint32_t wrong[kGpuProbeCells]) const;
  // gpu: the render-target probe's texels of the last frame wrong, by cell (kGpuRtCells); their total.
  uint32_t CheckRt(const CityMemory& m, uint32_t last_frame, uint32_t wrong[kGpuRtCells]) const;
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
  uint32_t band_rows_ = 0;  // at 1x, a frame larger than EDRAM: the rows of a band
  std::vector<uint32_t> vs_, ps_tint_, ps_plain_, ps_constant_, vs_memexport_, vs_points_;
  std::vector<uint32_t> vs_gpu_[kGpuBoxVariants];  // gpu: each box variant's vertex shader (its vertex formats)
  std::vector<uint32_t> ps_probe_[3];  // gpu: the probe's pixel shaders, 2D, cube and 3D fetches
  std::vector<uint32_t> ps_mrt_;       // gpu: the render-target probe's, oC0-oC3 = c4-c7
};

}  // namespace any360::bench
