#include "unit_counts.h"

#include <algorithm>
#include <bit>
#include <cstring>

#include <rex/graphics/format/ucode.h>
#include <rex/graphics/pipeline/shader/spirv.h>
#include <rex/graphics/xenos.h>

namespace any360::bench {

namespace uc = rex::graphics::ucode;
namespace xenos = rex::graphics::xenos;

namespace {

constexpr const char* kAluVector = "shader ALU vector";
constexpr const char* kAluScalar = "shader ALU scalar";
constexpr const char* kControlFlow = "shader control flow";
constexpr const char* kFetch = "shader fetch";
constexpr const char* kVertexFormats = "vertex formats";
constexpr const char* kTextureFormats = "texture formats";
constexpr const char* kTargetFormats = "render target formats";
constexpr const char* kPrimitives = "primitive types";
constexpr const char* kFeatures = "render features";
constexpr uint32_t kColorInfo[4] = {0x2001, 0x2003, 0x2004, 0x2005};
constexpr uint32_t kBlendControl[4] = {0x2201, 0x2209, 0x220A, 0x220B};
constexpr const char* kRamp = "gamma ramp";
constexpr uint32_t kFetchConstants = 0x4800, kPlainBlend = 0x00010001, kCompareAlways = 7;

std::string Id(const char* family, uint32_t value) { return std::string(family) + "#" + std::to_string(value); }

// The instructions of a shader's microcode (host-order dwords), by unit: control flow, fetches, and the ALU operations
// that write something (an operation with no destination is the encoding's idle form; the kills and predicate sets act
// without one).
UnitCounts Instructions(const std::vector<uint32_t>& words) {
  UnitCounts counts;
  uint32_t pairs = uint32_t(words.size() / 3);
  for (uint32_t pair = 0; pair < pairs; ++pair) {
    uc::ControlFlowInstruction cf[2];
    uc::UnpackControlFlowInstructions(words.data() + 3 * pair, cf);
    for (const uc::ControlFlowInstruction& c : cf) {
      ++counts[Id(kControlFlow, uint32_t(c.opcode()))];
      if (!uc::IsControlFlowOpcodeExec(c.opcode())) continue;
      const uint32_t address = c.dword_0 & 0xFFF, count = (c.dword_0 >> 12) & 7, sequence = (c.dword_0 >> 16) & 0xFFF;
      if (count && address < pairs) pairs = address;
      for (uint32_t i = 0; i < count; ++i) {
        const size_t at = 3 * size_t(address + i);
        if (at + 3 > words.size()) break;
        const uint32_t w0 = words[at], w2 = words[at + 2];
        if (sequence >> (2 * i) & 1) {
          ++counts[Id(kFetch, w0 & 0x1F)];
          continue;
        }
        const uint32_t vector = (w2 >> 24) & 0x1F, scalar = w0 >> 26;
        const bool vector_acts = (vector >= uint32_t(uc::AluVectorOpcode::kSetpEqPush) &&
                                  vector <= uint32_t(uc::AluVectorOpcode::kKillNe)) ||
                                 vector == uint32_t(uc::AluVectorOpcode::kMaxA);
        if ((w0 >> 16 & 0xF) || vector_acts) ++counts[Id(kAluVector, vector)];
        if ((w0 >> 20 & 0xF) || scalar != uint32_t(uc::AluScalarOpcode::kRetainPrev)) ++counts[Id(kAluScalar, scalar)];
      }
    }
  }
  return counts;
}

}  // namespace

const std::vector<std::string>& CountedFamilies() {
  static const std::vector<std::string> families = {"command processor", kAluVector,      kAluScalar,     kControlFlow, kFetch,
                                                    kVertexFormats,      kTextureFormats, kTargetFormats, kPrimitives,  kFeatures};
  return families;
}

struct UnitCounter::Parsed {
  explicit Parsed(const gfx::Shader& s)
      : shader(s.type ? xenos::ShaderType::kPixel : xenos::ShaderType::kVertex, s.hash, s.microcode.data(), s.microcode.size(),
               std::endian::native),
        instructions(Instructions(s.microcode)) {
    rex::string::StringBuffer text;
    shader.AnalyzeUcode(text);
  }
  rex::graphics::SpirvShader shader;
  UnitCounts instructions;
};

UnitCounter::UnitCounter(gfx::Renderer& target) : target_(target) {}
UnitCounter::~UnitCounter() = default;

UnitCounts UnitCounter::Take() const {
  std::lock_guard lock(mutex_);
  return counts_;
}

const UnitCounter::Parsed& UnitCounter::Of(const gfx::Shader& shader) {
  auto& slot = shaders_[shader.hash ^ (uint64_t(shader.type) << 63)];
  if (!slot) slot = std::make_unique<Parsed>(shader);
  return *slot;
}

void UnitCounter::Feature(const char* name, bool used) {
  if (used) ++counts_[std::string(kFeatures) + ":" + name];
}

void UnitCounter::Numbered(const char* family, uint32_t value) { ++counts_[Id(family, value)]; }

void UnitCounter::Draw(const gfx::DrawCall& draw) {
  {
    std::lock_guard lock(mutex_);
    const uint32_t* r = draw.registers;
    const uint32_t surface = r[0x2000], pitch = surface & 0x3FFF, msaa = (surface >> 16) & 3;
    const uint32_t depth = r[0x2200], raster = r[0x2205], colour = r[0x2202], mask = r[0x2104];
    const bool drawn = draw.edram_mode == 4 || draw.edram_mode == 5;
    Numbered(kPrimitives, draw.primitive_type);
    Feature("point sprites", draw.primitive_type == uint32_t(xenos::PrimitiveType::kPointList) && drawn);
    Feature("index buffers (DMA)", draw.source == gfx::DrawSource::kDma);
    Feature("immediate indices", draw.source == gfx::DrawSource::kImmediate);
    Feature("auto indices", draw.source == gfx::DrawSource::kAuto);
    Feature("primitive restart", raster >> 21 & 1);
    Feature("tessellation", (r[0x2284] & 3) == uint32_t(xenos::VGTOutputPath::kTessellationEnable));
    if (drawn) {
      Feature("viewport transform", r[0x2206] & 0x3F);
      Feature("window offset", r[0x2080] != 0);
      Feature("window scissor", (r[0x2081] & 0x7FFF7FFF) || (r[0x2082] & 0x7FFF) < pitch);
      Feature("screen scissor", (r[0x200E] & 0x7FFF7FFF) || (r[0x200F] & 0x7FFF) < pitch);
      Feature("depth test", (depth & 2) && (depth >> 4 & 7) != kCompareAlways);
      Feature("depth write", (depth & 2) && (depth & 4));
      Feature("stencil front", depth & 1);
      Feature("stencil back", (depth & 1) && (depth >> 7 & 1));
      Feature("culling", raster & 3);
      Feature("front face", raster >> 2 & 1);
      Feature("wireframe fill", raster >> 3 & 3);
      Feature("polygon offset", raster >> 11 & 7);
      Feature("user clip planes", r[0x2204] & 0x3F);
      Feature("alpha test", colour >> 3 & 1);
      Feature("alpha to coverage", colour >> 4 & 1);
      Feature("MSAA 2x", msaa == 1);
      Feature("MSAA 4x", msaa == 2);
      Feature("render targets from RB_* registers");
      if (depth & 3) {
        const bool float24 = r[0x2002] >> 16 & 1;
        ++counts_[std::string(kTargetFormats) + (float24 ? ":kD24FS8" : ":kD24S8")];
        Feature("float24 depth", float24);
      }
    }
    uint32_t targets = 0;
    if (draw.edram_mode == 4 && draw.pixel_shader) {
      const uint32_t written = Of(*draw.pixel_shader).shader.writes_color_targets();
      bool blends = false, constants = false, partial = false, biased = false, gamma = false;
      for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t components = mask >> (4 * i) & 0xF, info = r[kColorInfo[i]], blend = r[kBlendControl[i]];
        if (!components || !(written >> i & 1)) continue;
        ++targets;
        const uint32_t format = info >> 16 & 0xF;
        Numbered(kTargetFormats, format);
        gamma |= format == uint32_t(xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA);
        partial |= components != 0xF;
        biased |= (info >> 20 & 0x3F) != 0;
        blends |= (blend & 0x1FFF1FFF) != kPlainBlend;
        for (const uint32_t shift : {0u, 8u, 16u, 24u}) constants |= (blend >> shift & 0x1F) >= 12 && (blend >> shift & 0x1F) <= 15;
      }
      Feature("blending", blends);
      Feature("blend constants", constants);
      Feature("colour write mask", partial);
      Feature("colour exponent bias", biased);
      Feature("gamma render targets", gamma);
      Feature("multiple render targets", targets > 1);
    }
    bool floats = false, flags = false, dynamic = false, fetches = false, memexport = false;
    for (const gfx::Shader* stage : {draw.vertex_shader, draw.pixel_shader}) {
      if (!stage || stage->microcode.empty()) continue;
      const Parsed& p = Of(*stage);
      for (const auto& [unit, n] : p.instructions) counts_[unit] += n;
      const auto& map = p.shader.constant_register_map();
      floats |= map.float_count != 0 || map.float_dynamic_addressing;
      dynamic |= map.float_dynamic_addressing;
      flags |= map.loop_bitmap != 0;
      for (const uint32_t bits : map.bool_bitmap) flags |= bits != 0;
      memexport |= p.shader.memexport_eM_written() != 0;
      for (const auto& binding : p.shader.vertex_bindings()) {
        for (const auto& attribute : binding.attributes) {
          Numbered(kVertexFormats, uint32_t(attribute.fetch_instr.attributes.data_format));
          fetches = true;
        }
      }
      Feature("vertex textures", !stage->type && !p.shader.texture_bindings().empty());
      for (const auto& binding : p.shader.texture_bindings()) {
        xenos::xe_gpu_texture_fetch_t t;
        std::memcpy(&t, r + kFetchConstants + 6 * binding.fetch_constant, sizeof(t));
        const uint32_t dimension = t.dword_5 >> 9 & 3;
        Numbered(kTextureFormats, uint32_t(t.format));
        Feature("textures (2D)", dimension == 1 && !t.stacked);
        Feature("texture arrays", dimension == 1 && t.stacked);
        Feature("textures (3D)", dimension == 2);
        Feature("cube textures", dimension == 3);
        Feature("texture filtering", uint32_t(t.mag_filter) == 1 || uint32_t(t.min_filter) == 1);
        Feature("anisotropic filtering", uint32_t(t.aniso_filter) >= 2 && uint32_t(t.aniso_filter) <= 5);
        Feature("texture tiling (untile)", t.tiled);
        Feature("mip maps", t.mip_max_level != 0);
      }
    }
    Feature("shader constants (float)", floats);
    Feature("shader constants (bool / loop)", flags);
    Feature("dynamic constant addressing", dynamic);
    Feature("vertex fetch (shared memory)", fetches);
    Feature("memexport", memexport);
    if (draw.vertex_shader && draw.pixel_shader && drawn) {
      const uint32_t control = r[0x2181] >> 2 & 3;
      const bool interpolates = Of(*draw.vertex_shader).shader.writes_interpolators() != 0;
      Feature("interpolators", interpolates);
      Feature("centroid interpolation", interpolates && msaa && (control == 0 || (control == 2 && r[0x2182] >> 16 != 0xFFFF)));
    }
  }
  target_.Draw(draw);
}

void UnitCounter::Copy(const uint32_t* registers) {
  {
    std::lock_guard lock(mutex_);
    const uint32_t control = registers[0x2318], source = control & 7;
    Feature("resolve colour", source < 4);
    Feature("resolve depth", source == 4);
    Feature("resolve with clear", control >> 8 & 3);
    if (source < 4) Numbered(kTargetFormats, registers[kColorInfo[source]] >> 16 & 0xF);
  }
  target_.Copy(registers);
}

void UnitCounter::Swap(uint32_t frontbuffer, uint32_t width, uint32_t height, const uint32_t* registers) {
  {
    std::lock_guard lock(mutex_);
    Feature("swap / present");
  }
  target_.Swap(frontbuffer, width, height, registers);
}

void UnitCounter::GammaRamp(const uint32_t* table, const uint32_t* pwl) {
  {
    std::lock_guard lock(mutex_);
    if (ramp_.empty()) ramp_.assign(table, table + 256);
    Feature(kRamp, !std::equal(ramp_.begin(), ramp_.end(), table));
    ramp_.assign(table, table + 256);
  }
  target_.GammaRamp(table, pwl);
}

void UnitCounter::OcclusionQuery(bool end, uint32_t address) {
  {
    std::lock_guard lock(mutex_);
    Feature("occlusion queries", end);
  }
  target_.OcclusionQuery(end, address);
}

}  // namespace any360::bench
