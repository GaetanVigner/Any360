// gfx_replay: replays a frame capture (capture.h) through any360::gfx's command processor and Vulkan renderer and
// reports what a real title's frames need: the draws the renderer cannot make yet and why, the PM4 packets the frames
// use, and how far each presented frame is from the reference's. Captures hold a title's data: they are made and
// replayed on the same machine, never committed.
//
//   gfx_replay CAPTURE [--gpu NAME] [--out DIR]
//     --gpu NAME  a substring of the device to use ("NVIDIA", "Radeon")
//     --out DIR   writes each compared frame as DIR/frame_N_ours.png and DIR/frame_N_reference.png
//     --swaps DIR writes each presented frame as DIR/swap_N.png (a capture without reference frames too)
//     --digest    prints an FNV-1a hash of each presented frame's pixels (two replays of a capture must print the same)
//     --present WxH  with --swaps, also each frame as the window path presents it into a WxH window:
//                 DIR/swap_N_linear.png (the linear blit) and DIR/swap_N_fsr1_<sharpness>.png (FSR 1)
//     --fsr-sharpness A[,B...]  the FSR 1 sharpness values (stops) --present writes (0.2 by default)
//     --trace     prints the frames' structure: runs of draws by render target (drawn, skipped, failed), each
//                 resolve and each swap, in order
//     --dump-resolves DIR  with --trace, writes each 32-bit resolve's destination as DIR/resolve_N.png (and depth
//                 resolves' words as DIR/resolve_N.bin); other colour resolves' source surfaces as DIR/resolve_N_surface.png, at the
//                 host's resolution
//     --watch ADDR    with --trace, prints the texture fetch constants that read the 4 KB page at ADDR (hex)
//     --scale N   renders at N x N host pixels a guest pixel (resolution scale); frames are averaged down to the
//                 reference's size to be compared
//     --msaa N    draws with N samples a host pixel (host MSAA: 2, 4, 8)
//     --guest-msaa-one-sample  draws the title's 2x MSAA as one sample (sample 0)
//     --pipeline-cache FILE  keeps the pipelines in FILE across runs (the time spent creating them is printed)
//     --poll-queries  after each kick that ended occlusion queries, waits for their counts as a title's GetData
//                 polls them (spinning on the end blocks) and reports, per such kick, the time from the kick to the
//                 counts (the command processor's share apart), the polls, and the renderer's stages of each query
//     --pick X,Y  with --trace, prints each draw that changes colour target 0's pixel at (X, Y) (host pixels, at --scale too):
//                 its number, the new value, its shaders and vertex fetch constant 0, each shader's microcode once and
//                 the texture fetch constants set (slow)
//     --dump-textures DIR  with --pick, writes the first levels of each texture those draws read, as loaded, as
//                 DIR/tex_<base>_fmt<format>_L<level>.png (8-bit RGBA and the BC formats; the swizzle not applied)
#include <algorithm>
#include <atomic>
#include <thread>
#include <chrono>
#include <bit>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "any360/gfx/png.h"
#include "any360/gfx/async_renderer.h"
#include "any360/gfx/capture.h"
#include "any360/gfx/command_processor.h"
#include "any360/gfx/vulkan/renderer.h"
#include "any360/sys/alloc_meter.h"

#include <rex/graphics/pipeline/shader/spirv.h>

// After any360's headers: windows.h defines macros (Yield) that clash with their names.
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#include <timeapi.h>
#else
#include <sys/mman.h>
#endif

using any360::gfx::WritePng;

namespace {

using namespace any360::gfx;

constexpr uint64_t kPhysicalBytes = 512ull << 20;

// The guest's physical memory: zero pages, backed by the system as the replay touches them.
uint8_t* AllocatePhysical() {
#ifdef _WIN32
  return static_cast<uint8_t*>(VirtualAlloc(nullptr, kPhysicalBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
#else
  void* p = mmap(nullptr, kPhysicalBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p);
#endif
}


// --poll-queries: forwards everything; keeps where each occlusion query ending in the current kick has its counts,
// and what its end block held there then (D3D's marker).
class QueryWatch : public Renderer {
 public:
  QueryWatch(Renderer& inner, const uint8_t* physical) : r_(inner), physical_(physical) {}
  void ShaderLoaded(const Shader& shader) override { r_.ShaderLoaded(shader); }
  void Draw(const DrawCall& draw) override { r_.Draw(draw); }
  void Copy(const uint32_t* registers) override { r_.Copy(registers); }
  void Swap(uint32_t frontbuffer, uint32_t width, uint32_t height, const uint32_t* registers) override {
    r_.Swap(frontbuffer, width, height, registers);
  }
  void Flush() override { r_.Flush(); }
  void WhenDone(std::function<void()> action) override { r_.WhenDone(std::move(action)); }
  void WaitUntilSeen(uint32_t value) override { r_.WaitUntilSeen(value); }
  void SignalSeen(Signal signal, bool after_draws) override { r_.SignalSeen(signal, after_draws); }
  void WhenCopied(std::function<void()> action, bool after_draws) override { r_.WhenCopied(std::move(action), after_draws); }
  void SignalGiven(Signal signal, bool held) override { r_.SignalGiven(signal, held); }
  void Note(const std::string& line) override { r_.Note(line); }
  void Invalidate(uint32_t base, uint32_t size) override { r_.Invalidate(base, size); }
  uint64_t CpuWriteMark() const override { return r_.CpuWriteMark(); }
  void CpuWritesVisible(uint64_t mark) override { r_.CpuWritesVisible(mark); }
  void GammaRamp(const uint32_t* table, const uint32_t* pwl) override { r_.GammaRamp(table, pwl); }
  bool CountsSamples() const override { return r_.CountsSamples(); }
  void OcclusionQuery(bool end, uint32_t address) override {
    if (end) {
      uint32_t marker;
      std::memcpy(&marker, physical_ + (address & 0x1FFFFFFF) + 16, 4);
      ends_.push_back({address & 0x1FFFFFFF, marker});
    }
    r_.OcclusionQuery(end, address);
  }
  void SetProgressListener(std::function<void()> listener) override { r_.SetProgressListener(std::move(listener)); }
  std::vector<uint8_t> SaveState(std::string& summary) override { return r_.SaveState(summary); }
  bool RestoreState(const std::vector<uint8_t>& state, std::string& summary) override { return r_.RestoreState(state, summary); }
  struct End {
    uint32_t address, marker;
  };
  std::vector<End> ends_;

 private:
  Renderer& r_;
  const uint8_t* physical_;
};

// --trace: forwards to the renderer and prints the order of things, draws grouped in runs of the same targets.
class TracingRenderer : public Renderer {
 public:
  TracingRenderer(vk::VulkanRenderer& renderer, const uint8_t* physical, std::string dump, uint32_t watch,
                  int32_t pick_x = -1, int32_t pick_y = -1)
      : r_(renderer), physical_(physical), dump_(std::move(dump)), watch_(watch), pick_x_(pick_x), pick_y_(pick_y) {}
  ~TracingRenderer() override { EndRun(); }
  void ShaderLoaded(const Shader& shader) override { r_.ShaderLoaded(shader); }
  void Invalidate(uint32_t base, uint32_t size) override { r_.Invalidate(base, size); }
  void Flush() override { r_.Flush(); }
  void WaitUntilSeen(uint32_t value) override { r_.WaitUntilSeen(value); }
  void SignalSeen(Signal signal, bool after_draws) override { r_.SignalSeen(signal, after_draws); }
  void WhenCopied(std::function<void()> action, bool after_draws) override { r_.WhenCopied(std::move(action), after_draws); }
  void SignalGiven(Signal signal, bool held) override { r_.SignalGiven(signal, held); }
  void Note(const std::string& line) override { r_.Note(line); }
  void Draw(const DrawCall& draw) override {
    const uint32_t* regs = draw.registers;
    // RB_SURFACE_INFO (pitch, MSAA), RB_COLOR_INFO 0-3, RB_DEPTH_INFO, RB_MODECONTROL, RB_COLOR_MASK.
    const std::array<uint32_t, 8> key = {regs[0x2000], regs[0x2001], regs[0x2003], regs[0x2004], regs[0x2005],
                                         regs[0x2002], regs[0x2208] & 7, regs[0x2104]};
    if (!run_ || key != key_) {
      EndRun();
      run_ = true;
      key_ = key;
    }
    if (watch_) {
      // The texture fetch constants that read the watched address.
      for (uint32_t fc = 0; fc < 32; ++fc) {
        const uint32_t* d = regs + 0x4800 + 6 * fc;
        if ((d[0] & 3) == 2 && (d[1] & 0x1FFFF000) == watch_) {
          std::printf("    fetch %u reads %08X: %08X %08X %08X %08X %08X %08X (format %u)\n", fc, watch_, d[0], d[1], d[2], d[3],
                      d[4], d[5], d[1] & 0x3F);
        }
      }
    }
    if (features_) Fingerprint(draw);
    const vk::RendererStats before = r_.stats();
    r_.Draw(draw);
    ++draws_;
    // A draw skipped with targets bound and colour written: the scissors it had (the first few).
    if (r_.stats().skipped != before.skipped && (regs[0x2208] & 7) == 4 && (regs[0x2104] & 0xF) && skips_shown_ < 8) {
      ++skips_shown_;
      std::printf("    skipped draw %u: window offset %08X, window scissor %08X-%08X, screen scissor %08X-%08X, "
                  "viewport scale %g %g offset %g %g, surface %08X colour0 %08X, vs %016llX ps %016llX\n",
                  draws_, regs[0x2080], regs[0x2081], regs[0x2082], regs[0x200E], regs[0x200F],
                  std::bit_cast<float>(regs[0x210F]), std::bit_cast<float>(regs[0x2111]),
                  std::bit_cast<float>(regs[0x2110]), std::bit_cast<float>(regs[0x2112]), regs[0x2000], regs[0x2001],
                  (unsigned long long)(draw.vertex_shader ? draw.vertex_shader->hash : 0),
                  (unsigned long long)(draw.pixel_shader ? draw.pixel_shader->hash : 0));
    }
    if (pick_x_ >= 0 && (regs[0x2208] & 7) == 5) {
      // Depth-only draws: what they write into the EDRAM other surfaces may alias (base 0 too: a depth clear there
      // lands on the colour targets drawn at tile 0).
      std::printf("    depth draw %u: surface %08X depth %08X depthcontrol %08X stencilref %08X stencilref_bf %08X "
                  "colour mask %08X, vs %016llX ps %016llX, prim %u, %u indices, viewport z scale %g offset %g\n",
                  draws_, regs[0x2000], regs[0x2002], regs[0x2200], regs[0x210D], regs[0x210C], regs[0x2104],
                  draw.vertex_shader ? (unsigned long long)draw.vertex_shader->hash : 0ull,
                  draw.pixel_shader ? (unsigned long long)draw.pixel_shader->hash : 0ull, draw.primitive_type,
                  draw.index_count, std::bit_cast<float>(regs[0x2113]), std::bit_cast<float>(regs[0x2114]));
      if (draw.vertex_shader) {  // its first vertex (a clear's depth is its z)
        rex::graphics::SpirvShader parsed(rex::graphics::xenos::ShaderType::kVertex, draw.vertex_shader->hash,
                                          draw.vertex_shader->microcode.data(), draw.vertex_shader->microcode.size(),
                                          std::endian::native);
        rex::string::StringBuffer text;
        parsed.AnalyzeUcode(text);
        for (const auto& binding : parsed.vertex_bindings()) {
          const uint32_t* f = regs + 0x4800 + 2 * binding.fetch_constant;
          const uint32_t base = f[0] & 0x1FFFFFFC, endian = f[1] & 3;
          std::printf("      first vertex at %08X:", base);
          for (uint32_t w = 0; w < binding.stride_words && w < 16; ++w) {
            uint32_t v;
            std::memcpy(&v, physical_ + base + 4 * w, 4);
            v = endian == 2 ? std::byteswap(v) : endian == 1 ? ((v << 8) & 0xFF00FF00) | ((v >> 8) & 0x00FF00FF) : v;
            std::printf(" %g", std::bit_cast<float>(v));
          }
          std::printf("\n");
        }
      }
    }
    if (pick_x_ >= 0 && (regs[0x2208] & 7) == 4 && (regs[0x2104] & 0xF)) {
      const uint32_t pitch = regs[0x2000] & 0x3FFF;
      const vk::SurfaceKey key{regs[0x2001] & 0xFFF, pitch, (regs[0x2001] >> 16) & 0xF, 0};
      std::vector<uint8_t> bytes;
      if (pitch * r_.resolution_scale() > uint32_t(pick_x_) && r_.ReadBack(key, uint32_t(pick_x_) + 1, uint32_t(pick_y_) + 1, bytes) &&
          bytes.size() >= size_t(pick_x_ + 1) * (pick_y_ + 1) * 4) {
        // A texel of 4 or 8 bytes (the 64-bit targets: half floats, k_16_16_16_16), as the host holds the target.
        const size_t texel = bytes.size() / (size_t(pick_x_ + 1) * (pick_y_ + 1));
        uint64_t value = 0;
        std::memcpy(&value, bytes.data() + (size_t(pick_y_) * (pick_x_ + 1) + pick_x_) * texel, std::min<size_t>(texel, 8));
        const uint64_t key64 = uint64_t(key.base) << 32 | key.format;
        if (picked_[key64] != value || !picked_seen_.count(key64)) {
          picked_seen_.insert(key64);
          const uint32_t* vf = regs + 0x4800;  // vertex fetch constant 0 (fetch slot 0, its first two dwords)
          std::printf("    pick draw %u: target %03X format %u pixel %016llX -> %016llX; vs %016llX ps %016llX, prim %u, %u indices, "
                      "vfetch0 %08X %08X, blend %08X, depth %08X\n",
                      draws_, key.base, key.format, (unsigned long long)picked_[key64], (unsigned long long)value,
                      draw.vertex_shader ? (unsigned long long)draw.vertex_shader->hash : 0ull,
                      draw.pixel_shader ? (unsigned long long)draw.pixel_shader->hash : 0ull, draw.primitive_type,
                      draw.index_count, vf[0], vf[1], regs[0x2201], regs[0x2200]);
          picked_[key64] = value;
          // Each shader's microcode once, and the texture fetch constants its fetches name.
          for (const Shader* shader : {draw.vertex_shader, draw.pixel_shader}) {
            if (!shader || !disassembled_.insert(shader->hash).second) continue;
            rex::graphics::SpirvShader parsed(shader->type ? rex::graphics::xenos::ShaderType::kPixel
                                                           : rex::graphics::xenos::ShaderType::kVertex,
                                              shader->hash, shader->microcode.data(), shader->microcode.size(),
                                              std::endian::native);
            rex::string::StringBuffer text;
            parsed.AnalyzeUcode(text);
            std::printf("    shader %016llX:\n%s\n", (unsigned long long)shader->hash, parsed.ucode_disassembly().c_str());
          }
          std::printf("      SQ_PROGRAM_CNTL %08X SQ_CONTEXT_MISC %08X SQ_INTERPOLATOR_CNTL %08X VGT_INDX_OFFSET %08X\n",
                      regs[0x2180], regs[0x2181], regs[0x2182], regs[0x2102]);
          // The first words of each vertex stream the vertex shader reads, as floats in the stream's byte order.
          rex::graphics::SpirvShader vs_parsed(rex::graphics::xenos::ShaderType::kVertex, draw.vertex_shader->hash,
                                               draw.vertex_shader->microcode.data(), draw.vertex_shader->microcode.size(),
                                               std::endian::native);
          rex::string::StringBuffer vs_text;
          vs_parsed.AnalyzeUcode(vs_text);
          for (const auto& binding : vs_parsed.vertex_bindings()) {
            const uint32_t vf = binding.fetch_constant;
            const uint32_t* f = regs + 0x4800 + 2 * vf;
            const uint32_t base = f[0] & 0x1FFFFFFC, endian = f[1] & 3;
            std::printf("      vertex fetch %u (stride %u words) at %08X (%u words, endian %u):", vf, binding.stride_words, base,
                        (f[1] >> 2) & 0xFFFFFF, endian);
            for (uint32_t w = 0; w < 2 * binding.stride_words && w < 32; ++w) {
              uint32_t v;
              std::memcpy(&v, physical_ + base + 4 * w, 4);
              v = endian == 2 ? std::byteswap(v) : endian == 1 ? ((v << 8) & 0xFF00FF00) | ((v >> 8) & 0x00FF00FF) : v;
              std::printf(" %g", std::bit_cast<float>(v));
            }
            std::printf("\n");
          }
          // The pixel shader's float constants (c0-c255 of its half, registers 0x4400 on), those not all zero.
          for (uint32_t c = 0; c < 256; ++c) {
            const uint32_t* v = regs + 0x4400 + 4 * c;
            if (!(v[0] | v[1] | v[2] | v[3])) continue;
            std::printf("      ps c%u: %g %g %g %g\n", c, std::bit_cast<float>(v[0]), std::bit_cast<float>(v[1]),
                        std::bit_cast<float>(v[2]), std::bit_cast<float>(v[3]));
          }
          for (uint32_t fc = 0; fc < 32; ++fc) {
            const uint32_t* d = regs + 0x4800 + 6 * fc;
            if ((d[0] & 3) == 2 && d[1]) {
              std::printf("      texture fetch %u: %08X %08X %08X %08X %08X %08X\n", fc, d[0], d[1], d[2], d[3], d[4], d[5]);
              // --dump-textures: its first levels as this replay loads them, once a texture.
              if (dump_textures_.empty() || !r_.texture_cache() || !textures_dumped_.insert(d[1]).second) continue;
              uint32_t first_level = 0, last_level = 0;
              vk::TextureFetch::Parse(d).Levels(first_level, last_level);
              for (uint32_t level = first_level; level <= last_level; ++level) {
                uint32_t w = 0, h = 0;
                std::vector<uint32_t> pixels;
                std::string error;
                if (!r_.texture_cache()->DecodeRGBA8(d, level, w, h, pixels, error)) {
                  std::printf("        level %u not dumped: %s\n", level, error.c_str());
                  break;
                }
                char name[64];
                std::snprintf(name, sizeof(name), "/tex_%08X_fmt%u_L%u.png", d[1] & 0xFFFFF000, d[1] & 0x3F, level);
                WritePng(dump_textures_ + name, w, h, pixels.data());
                std::printf("        level %u written to %s%s\n", level, dump_textures_.c_str(), name);
              }
            }
          }
        }
      }
    }
    const vk::RendererStats& after = r_.stats();
    if (after.failed != before.failed) {
      ++failed_;
      reasons_[r_.last_error()]++;
    } else if (after.skipped != before.skipped) {
      ++skipped_;
    } else {
      ++drawn_;
    }
  }
  // --features: the GPU features a capture's draws and resolves use, counted (one line each, at the end).
  bool features_ = false;
  std::map<std::string, uint32_t> feature_counts_;
  std::map<uint64_t, std::unique_ptr<rex::graphics::SpirvShader>> parsed_;
  void Feature(const char* fmt, ...) {
    char text[160];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    ++feature_counts_[text];
  }
  rex::graphics::SpirvShader* Parsed(const Shader* shader) {
    if (!shader || shader->microcode.empty()) return nullptr;
    auto& slot = parsed_[shader->hash ^ (uint64_t(shader->type) << 63)];
    if (!slot) {
      slot = std::make_unique<rex::graphics::SpirvShader>(
          shader->type ? rex::graphics::xenos::ShaderType::kPixel : rex::graphics::xenos::ShaderType::kVertex, shader->hash,
          shader->microcode.data(), shader->microcode.size(), std::endian::native);
      rex::string::StringBuffer text;
      slot->AnalyzeUcode(text);
    }
    return slot.get();
  }
  void Fingerprint(const DrawCall& draw) {
    const uint32_t* regs = draw.registers;
    const uint32_t mode = regs[0x2208] & 7, msaa = (regs[0x2000] >> 16) & 3, dc = regs[0x2200];
    {
      // The geometry: the vertex shader's first vertex fetch constant and the indices, to pair a depth-only draw with
      // the colour draw over the same vertices.
      uint32_t vbase = 0;
      if (rex::graphics::SpirvShader* vp = Parsed(draw.vertex_shader); vp && !vp->vertex_bindings().empty()) {
        vbase = regs[0x4800 + 2 * vp->vertex_bindings()[0].fetch_constant] & 0x1FFFFFFC;
      }
      std::printf("geom: draw %u mode %u vs %016llX ps %016llX vbase %08X ibase %08X count %u depthcontrol %08X surface %08X\n", draws_,
                  mode, draw.vertex_shader ? (unsigned long long)draw.vertex_shader->hash : 0ull,
                  draw.pixel_shader ? (unsigned long long)draw.pixel_shader->hash : 0ull, vbase, draw.index_base,
                  draw.index_count, dc, regs[0x2000]);
    }
    Feature("draw mode %u msaa %u prim %u source %u", mode, msaa, draw.primitive_type, uint32_t(draw.source));
    if (dc & 3) Feature("depth format %u func %u write %u", (regs[0x2002] >> 16) & 1, (dc >> 4) & 7, (dc >> 2) & 1);
    if (dc & 1) Feature("stencil func %u ops %u/%u/%u backface %u", (dc >> 8) & 7, (dc >> 11) & 7, (dc >> 14) & 7, (dc >> 17) & 7, (dc >> 7) & 1);
    if (regs[0x2081] >> 31) Feature("window offset disable on scissor");
    if (regs[0x2080]) Feature("window offset nonzero");
    if ((regs[0x2204] >> 16) & 1) Feature("clip disabled");
    if (regs[0x2204] & 0x3F) Feature("user clip planes");
    Feature("vte %03X", regs[0x2206] & 0x73F);
    const uint32_t sc = regs[0x2205];
    if (sc & 3) Feature("cull %u face %u", sc & 3, (sc >> 2) & 1);
    if ((sc >> 11) & 7) Feature("poly offset enables %u", (sc >> 11) & 7);
    if ((sc >> 3) & 3) Feature("poly mode %u", (sc >> 3) & 3);
    if ((sc >> 21) & 1) Feature("primitive reset");
    const uint32_t cc = regs[0x2202];
    if ((cc >> 3) & 1) Feature("alpha test func %u", cc & 7);
    if ((cc >> 4) & 1) Feature("alpha to coverage");
    if (mode == 4) {
      static const uint32_t kInfo[4] = {0x2001, 0x2003, 0x2004, 0x2005};
      for (uint32_t i = 0; i < 4; ++i) {
        if (!((regs[0x2104] >> (4 * i)) & 0xF)) continue;
        Feature("colour target %u format %u mask %X blend %08X", i, (regs[kInfo[i]] >> 16) & 0xF, (regs[0x2104] >> (4 * i)) & 0xF,
                regs[i ? 0x2209 + i - 1 : 0x2201]);
        if ((regs[kInfo[i]] >> 20) & 0x3F) Feature("colour exp bias %d", int32_t(regs[kInfo[i]] << 6) >> 26);
      }
    }
    for (const Shader* sh : {draw.vertex_shader, draw.pixel_shader}) {
      rex::graphics::SpirvShader* p = Parsed(sh);
      if (!p) continue;
      const char* stage = sh->type ? "ps" : "vs";
      if (p->writes_depth()) Feature("%s writes depth", stage);
      if (p->kills_pixels()) Feature("%s kills", stage);
      if (p->memexport_eM_written()) Feature("%s memexport", stage);
      if (p->uses_texture_fetch_instruction_results()) {
        for (const auto& b : p->texture_bindings()) {
          const uint32_t* d = regs + 0x4800 + 6 * b.fetch_constant;
          Feature("%s texture format %u dim %u tiled %u signs %X exp %d packed %u", stage, d[1] & 0x3F, (d[5] >> 9) & 3, d[0] >> 31,
                  (d[0] >> 2) & 0xFF, int32_t(d[3] << 13) >> 26, (d[4] >> 0) & 1);
        }
      }
      for (const auto& vb : p->vertex_bindings()) {
        for (const auto& a : vb.attributes) Feature("vertex format %u", uint32_t(a.fetch_instr.attributes.data_format));
      }
    }
  }
  void PrintFeatures() const {
    for (const auto& [text, count] : feature_counts_) std::printf("feature: %s x%u\n", text.c_str(), count);
  }
  void Copy(const uint32_t* regs) override {
    if (features_) {
      const uint32_t info = regs[0x231B];
      Feature("resolve source %u msaa %u dest format %u endian %u exp bias %d clear %u", regs[0x2318] & 7, (regs[0x2000] >> 16) & 3,
              (info >> 7) & 0x3F, info & 7, int32_t(info << 10) >> 26, (regs[0x2318] >> 8) & 3);
      if ((regs[0x2318] & 7) < 4) Feature("resolve colour format %u", (regs[0x2001 + ((regs[0x2318] & 7) ? 1 + (regs[0x2318] & 7) : 0)] >> 16) & 0xF);
    }
    EndRun();
    const uint32_t failed = r_.stats().failed;
    r_.Copy(regs);
    std::printf("  resolve: control %08X from surface %08X colour0 %08X depth %08X to %08X info %08X pitch %08X clear %08X/%08X%s%s%s",
                regs[0x2318], regs[0x2000], regs[0x2001], regs[0x2002], regs[0x2319], regs[0x231B], regs[0x231A],
                regs[0x231E], regs[0x231D],
                r_.stats().failed != failed ? " FAILED: " : "", r_.stats().failed != failed ? r_.last_error().c_str() : "",
                "\n");
    // The destination as the title will read it: tiled 32-bit texels, 8-in-32 swapped (R in the low byte after).
    const uint32_t info = regs[0x231B], format = (info >> 7) & 0x3F;
    const uint32_t width = regs[0x231A] & 0x3FFF, height = (regs[0x231A] >> 16) & 0x3FFF;
    if (!dump_.empty() && format == 6 && !(regs[0x2318] & 0x8) && width && height) {
      // A resolve kept on the GPU: in guest memory first (what this replay made, not the capture's bytes).
      r_.WriteBackForTools(regs[0x2319]);
      std::vector<uint32_t> pixels(size_t(width) * height);
      for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
          uint32_t raw;
          const uint32_t at = (regs[0x2319] & 0x1FFFFFFF) + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), width, 2));
          std::memcpy(&raw, physical_ + at, 4);
          pixels[size_t(y) * width + x] = ((info & 7) == 2 ? std::byteswap(raw) : raw) | 0xFF000000u;
        }
      }
      const std::string name = dump_ + "/resolve_" + std::to_string(resolves_) + ".png";
      if ((regs[0x2318] & 7) >= 4) {
        // Depth: the words as they are (depth << 8 | stencil), alpha would hide the top byte in the PNG.
        if (std::FILE* raw = std::fopen((dump_ + "/resolve_" + std::to_string(resolves_) + ".bin").c_str(), "wb")) {
          std::vector<uint32_t> words(pixels.size());
          for (uint32_t y = 0; y < height; ++y) {
            for (uint32_t x = 0; x < width; ++x) {
              uint32_t w;
              std::memcpy(&w, physical_ + (regs[0x2319] & 0x1FFFFFFF) + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), width, 2)), 4);
              words[size_t(y) * width + x] = (info & 7) == 2 ? std::byteswap(w) : w;
            }
          }
          std::fwrite(words.data(), 4, words.size(), raw);
          std::fclose(raw);
        }
      }
      // The destination's bytes as stored too, to compare replays byte for byte.
      if (std::FILE* raw = std::fopen((dump_ + "/resolve_" + std::to_string(resolves_) + "_fmt6_" + std::to_string(width) +
                                       "x" + std::to_string(height) + ".bin").c_str(), "wb")) {
        uint32_t span = 0;
        for (uint32_t y = 0; y < height; ++y) {
          for (uint32_t x = 0; x < width; ++x) span = std::max(span, uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), width, 2)) + 4);
        }
        std::fwrite(physical_ + (regs[0x2319] & 0x1FFFFFFF), 1, span, raw);
        std::fclose(raw);
      }
      // At a resolution scale, the image the GPU holds too (guest memory has one texel a guest texel of it).
      uint32_t gpu_width = 0, gpu_height = 0;
      std::vector<uint32_t> gpu;
      if (r_.resolution_scale() > 1 && r_.ReadResolvedForTools(regs[0x2319], gpu_width, gpu_height, gpu) && !gpu.empty()) {
        WritePng(dump_ + "/resolve_" + std::to_string(resolves_) + "_gpu.png", gpu_width, gpu_height, gpu.data());
      }
      ++resolves_;
      WritePng(name, width, height, pixels.data());
      std::printf("    written to %s\n", name.c_str());
    } else if (!dump_.empty() && (format == 26 || format == 32) && width && height) {
      // A 64-bit resolve (k_16_16_16_16, k_16_16_16_16_FLOAT): the destination's texels as the title reads them
      // (tiled, as stored), raw, to compare replays (--msaa, --scale) byte for byte. A resolve kept on the GPU (an
      // exponent bias applied there) in guest memory first, as the 32-bit ones are.
      r_.WriteBackForTools(regs[0x2319]);
      const uint32_t base = regs[0x2319] & 0x1FFFFFFF;
      uint32_t span = 0;
      for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
          span = std::max(span, uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), width, 3)) + 8);
        }
      }
      // At a resolution scale, the image the GPU holds too, its texels as stored.
      uint32_t gpu_width = 0, gpu_height = 0, gpu_bytes = 0;
      std::vector<uint8_t> gpu;
      if (r_.resolution_scale() > 1 && r_.ReadResolvedRawForTools(regs[0x2319], gpu_width, gpu_height, gpu_bytes, gpu)) {
        if (std::FILE* raw = std::fopen((dump_ + "/resolve_" + std::to_string(resolves_) + "_gpu_" + std::to_string(gpu_width) +
                                         "x" + std::to_string(gpu_height) + "x" + std::to_string(gpu_bytes) + ".bin").c_str(), "wb")) {
          std::fwrite(gpu.data(), 1, gpu.size(), raw);
          std::fclose(raw);
        }
      }
      const std::string name = dump_ + "/resolve_" + std::to_string(resolves_++) + "_fmt" + std::to_string(format) + "_" +
                               std::to_string(width) + "x" + std::to_string(height) + ".bin";
      if (std::FILE* raw = std::fopen(name.c_str(), "wb")) {
        std::fwrite(physical_ + base, 1, span, raw);
        std::fclose(raw);
        std::printf("    written to %s\n", name.c_str());
      }
    } else if (!dump_.empty() && format == 7 && !(regs[0x2318] & 0x8) && width && height &&
               r_.stats().failed == failed) {
      // A k_2_10_10_10 resolve (HDR chains resolve half-float targets to it on the CPU): its texels as the title
      // reads them, the 10-bit components shown at 8 bits (the 2-bit alpha left out).
      r_.WriteBackForTools(regs[0x2319]);
      std::vector<uint32_t> pixels(size_t(width) * height);
      for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
          uint32_t v;
          const uint32_t at = (regs[0x2319] & 0x1FFFFFFF) + uint32_t(vk::TiledOffset2D(int32_t(x), int32_t(y), width, 2));
          std::memcpy(&v, physical_ + at, 4);
          v = (info & 7) == 2 ? std::byteswap(v) : (info & 7) == 1 ? ((v & 0x00FF00FFu) << 8 | (v >> 8) & 0x00FF00FFu) : v;
          pixels[size_t(y) * width + x] = ((v >> 2) & 0xFF) | ((v >> 12) & 0xFF) << 8 | ((v >> 22) & 0xFF) << 16 | 0xFF000000u;
        }
      }
      const std::string name = dump_ + "/resolve_" + std::to_string(resolves_++) + "_fmt7.png";
      WritePng(name, width, height, pixels.data());
      std::printf("    written to %s\n", name.c_str());
    } else if (!dump_.empty() && (regs[0x2318] & 7) == 0 && width && height) {
      // A colour 0 resolve in another format (k_2_10_10_10: The Simpsons Game) is often left on the GPU: its source
      // surface read back instead, as the host keeps it (8-bit components for k_2_10_10_10 targets).
      const uint32_t color_info = regs[0x2001];
      const vk::SurfaceKey key{color_info & 0xFFF, regs[0x2000] & 0x3FFF, (color_info >> 16) & 0xF, 0};
      std::vector<uint8_t> bytes;
      const VkFormat host = vk::ColorTargetFormat(key.format);
      // The whole surface as the host holds it (resolution scaled).
      const uint32_t surface_width = width * r_.resolution_scale(), surface_height = height * r_.resolution_scale();
      if ((host == VK_FORMAT_A8B8G8R8_UNORM_PACK32 || host == VK_FORMAT_A2B10G10R10_UNORM_PACK32) &&
          r_.ReadBack(key, surface_width, surface_height, bytes)) {
        std::vector<uint32_t> pixels(size_t(surface_width) * surface_height);
        for (size_t i = 0; i < pixels.size(); ++i) {
          uint32_t v;
          std::memcpy(&v, bytes.data() + 4 * i, 4);
          if (host == VK_FORMAT_A2B10G10R10_UNORM_PACK32) {  // 10-bit components shown at 8 bits
            v = ((v >> 2) & 0xFF) | ((v >> 12) & 0xFF) << 8 | ((v >> 22) & 0xFF) << 16;
          }
          pixels[i] = v | 0xFF000000u;
        }
        const std::string name = dump_ + "/resolve_" + std::to_string(resolves_++) + "_surface.png";
        WritePng(name, surface_width, surface_height, pixels.data());
        std::printf("    source surface written to %s\n", name.c_str());
      }
    }
  }
  void Swap(uint32_t frontbuffer, uint32_t width, uint32_t height, const uint32_t* regs) override {
    EndRun();
    r_.Swap(frontbuffer, width, height, regs);
    std::printf("  swap: front buffer %08X %ux%u (fetch %08X %08X)\n", frontbuffer, width, height, regs[0x4800],
                regs[0x4801]);
  }

 private:
  void EndRun() {
    if (!run_) return;
    run_ = false;
    std::printf("  draws: surface %08X colour %08X %08X %08X %08X depth %08X mode %u mask %04X: %u drawn, %u skipped, %u failed",
                key_[0], key_[1], key_[2], key_[3], key_[4], key_[5], key_[6], key_[7], drawn_, skipped_, failed_);
    for (const auto& [why, n] : reasons_) std::printf(" [%u %s]", n, why.c_str());
    std::printf("\n");
    drawn_ = skipped_ = failed_ = 0;
    reasons_.clear();
  }
  vk::VulkanRenderer& r_;
  const uint8_t* physical_;
  std::string dump_;
  uint32_t resolves_ = 0;
  uint32_t watch_ = 0;
  int32_t pick_x_ = -1, pick_y_ = -1;
  uint32_t skips_shown_ = 0;
 public:
  std::string dump_textures_;

 private:
  std::set<uint32_t> textures_dumped_;
  std::set<uint64_t> disassembled_;
  uint32_t draws_ = 0;
  std::map<uint64_t, uint64_t> picked_;
  std::set<uint64_t> picked_seen_;
  bool run_ = false;
  std::array<uint32_t, 8> key_{};
  uint32_t drawn_ = 0, skipped_ = 0, failed_ = 0;
  std::map<std::string, uint32_t> reasons_;
};

}  // namespace

// The current frame as the window path (RecordFrameBlit) presents it into a width x height RGBA8 image, read back.
bool PresentFrame(vk::Device& device, vk::VulkanRenderer& renderer, uint32_t width, uint32_t height,
                  std::vector<uint32_t>& pixels) {
  const auto& f = device.fn();
  vk::Image target;
  vk::Buffer readback;
  bool ok = vk::CreateImage2D(device, width, height, VK_FORMAT_R8G8B8A8_UNORM,
                              VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                              target) &&
            vk::CreateBuffer(device, VkDeviceSize(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, readback);
  const auto barrier = [&](VkCommandBuffer cb, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = target.image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    f.vkCmdPipelineBarrier2(cb, &dep);
  };
  ok = ok && device.Submit([&](VkCommandBuffer cb) {
    barrier(cb, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    renderer.RecordFrameBlit(cb, target.image, {0, 0, 0}, {int32_t(width), int32_t(height), 1});
    barrier(cb, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {width, height, 1};
    f.vkCmdCopyImageToBuffer(cb, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
  });
  if (ok) {
    const uint32_t* mapped = static_cast<const uint32_t*>(readback.mapped);
    pixels.assign(mapped, mapped + size_t(width) * height);
    for (uint32_t& p : pixels) p |= 0xFF000000u;
  }
  vk::DestroyImage(device, target);
  vk::DestroyBuffer(device, readback);
  return ok;
}

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // a crash keeps what was printed
#ifdef _WIN32
  // A crash reports where it happened (the module offset, for llvm-symbolizer).
  SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG {
    const auto address = reinterpret_cast<uintptr_t>(e->ExceptionRecord->ExceptionAddress);
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    std::printf("gfx_replay: exception %08lX at %p (gfx_replay.exe+0x%llX)\n", e->ExceptionRecord->ExceptionCode,
                e->ExceptionRecord->ExceptionAddress, (unsigned long long)(address - base));
    return EXCEPTION_EXECUTE_HANDLER;
  });
#endif
  std::string path, out, swaps;
  bool trace = false;
  bool features = false;  // --features: the GPU features the capture uses, counted
  int repeat = 1;  // --repeat N: the capture replayed N times, the timings of the last (warm caches, as in a game)
  std::string dump, dump_textures;
  uint32_t watch = 0;
  int32_t pick_x = -1, pick_y = -1;
  bool bench = false;
  bool resolve_times = false;
  bool async = false;
  bool late_reads = false;
  bool count_waits = false;  // --count-waits: WAIT_UNTIL's writes and the signals after them, given when read as the ports do
  bool signals_when_read = false;  // --signals-when-read: memory writes and interrupts given when read, as the ports do
  bool wait_until_idle = false;  // --wait-until-idle: signals after a wait held for the small resolves, given when read as the ports do
  bool no_state = false;  // --no-state: the renderer's state a capture starts from is ignored (as before it was kept)
  bool digest = false;  // --digest: an FNV-1a hash of each presented frame's pixels, one line a frame
  bool audit = false;  // --audit: GPU-side writes landing on compressed textures, printed at the end  // --late-reads: textures over resolves kept on the GPU read the frame before (as titles may set)
  uint32_t record_threads = 0;  // --threads N: draws recorded on N threads (secondary command buffers)  // --async: the renderer on a thread of its own (AsyncRenderer), as in a title  // --bench: as in a title (diagnostics off, textures watched instead of hashed), kick time only
  std::string profile;  // --profile FILE: the main thread's instruction pointer sampled during the last pass
  uint32_t scale = 1;
  bool profile_cp = false;
  bool poll_queries = false;
  bool fences_after_gpu = false;  // --fences-after-gpu: fences once the GPU ran the batches before (not once captured)  // --profile-cp: with --async, the command processor's thread sampled (else the renderer's)
  vk::DeviceOptions options;
  std::string pipeline_cache;
  std::string bindings;  // --bindings FILE: the device's still-bound address ranges at the end (ANY360_GPU_CHECKPOINTS=1)
  uint32_t msaa = 1;
  bool guest_one_sample = false;  // --guest-msaa-one-sample
  uint32_t present_width = 0, present_height = 0;
  std::vector<std::string> fsr_sharpness = {"0.2"};
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--gpu") && i + 1 < argc) options.prefer = argv[++i];
    else if (!std::strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
    else if (!std::strcmp(argv[i], "--swaps") && i + 1 < argc) swaps = argv[++i];
    else if (!std::strcmp(argv[i], "--digest")) digest = true;
    else if (!std::strcmp(argv[i], "--bindings") && i + 1 < argc) bindings = argv[++i];
    else if (!std::strcmp(argv[i], "--present") && i + 1 < argc) std::sscanf(argv[++i], "%ux%u", &present_width, &present_height);
    else if (!std::strcmp(argv[i], "--fsr-sharpness") && i + 1 < argc) {
      fsr_sharpness.clear();
      for (std::string list = argv[++i]; !list.empty();) {
        const size_t comma = list.find(',');
        fsr_sharpness.push_back(list.substr(0, comma));
        list = comma == std::string::npos ? std::string() : list.substr(comma + 1);
      }
    }
    else if (!std::strcmp(argv[i], "--trace")) trace = true;
    else if (!std::strcmp(argv[i], "--repeat") && i + 1 < argc) repeat = std::max(1, std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--dump-resolves") && i + 1 < argc) dump = argv[++i];
    else if (!std::strcmp(argv[i], "--profile") && i + 1 < argc) profile = argv[++i];
    else if (!std::strcmp(argv[i], "--profile-cp")) profile_cp = true;
    else if (!std::strcmp(argv[i], "--bench")) bench = true;
    else if (!std::strcmp(argv[i], "--resolve-times")) resolve_times = true;
    else if (!std::strcmp(argv[i], "--fences-after-gpu")) fences_after_gpu = true;
    else if (!std::strcmp(argv[i], "--poll-queries")) poll_queries = true;
    else if (!std::strcmp(argv[i], "--async")) async = true;
    else if (!std::strcmp(argv[i], "--late-reads")) late_reads = true;
    else if (!std::strcmp(argv[i], "--count-waits")) count_waits = true;
    else if (!std::strcmp(argv[i], "--wait-until-idle")) wait_until_idle = true;
    else if (!std::strcmp(argv[i], "--signals-when-read")) signals_when_read = true;
    else if (!std::strcmp(argv[i], "--no-state")) no_state = true;
    else if (!std::strcmp(argv[i], "--audit")) audit = true;
    else if (!std::strcmp(argv[i], "--pipeline-cache") && i + 1 < argc) pipeline_cache = argv[++i];
    else if (!std::strcmp(argv[i], "--msaa") && i + 1 < argc) msaa = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--guest-msaa-one-sample")) guest_one_sample = true;
    else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) scale = uint32_t(std::clamp(std::atoi(argv[++i]), 1, 4));
    else if (!std::strcmp(argv[i], "--threads") && i + 1 < argc) record_threads = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--watch") && i + 1 < argc) watch = uint32_t(std::strtoul(argv[++i], nullptr, 16)) & 0x1FFFF000;
    else if (!std::strcmp(argv[i], "--pick") && i + 1 < argc) std::sscanf(argv[++i], "%d,%d", &pick_x, &pick_y);
    else if (!std::strcmp(argv[i], "--dump-textures") && i + 1 < argc) dump_textures = argv[++i];
    else if (!std::strcmp(argv[i], "--features")) features = trace = true;
    else path = argv[i];
  }
  if (path.empty()) {
    std::printf("usage: gfx_replay CAPTURE [--gpu NAME] [--out DIR] [--swaps DIR] [--trace] [--dump-resolves DIR] [--watch ADDR]\n");
    return 2;
  }
  vk::Device device;
  if (!device.Create(options)) {
    std::printf("gfx_replay: no Vulkan 1.3 device (%s)\n", device.error().c_str());
    return 1;
  }
  uint8_t* physical = AllocatePhysical();
  if (!physical) {
    std::printf("gfx_replay: cannot reserve %llu MB of guest memory\n", (unsigned long long)(kPhysicalBytes >> 20));
    return 1;
  }
  vk::VulkanRenderer renderer(device, physical, uint32_t(kPhysicalBytes), scale);
  renderer.SetPipelineCache(pipeline_cache);
  renderer.SetMsaa(msaa);
  renderer.SetGuestMsaaOneSample(guest_one_sample);
  if (!renderer.Initialize()) {
    std::printf("gfx_replay: renderer: %s\n", renderer.last_error().c_str());
    return 1;
  }
  renderer.SetRecordThreads(record_threads);
  renderer.SetFencesWhenCaptured(!fences_after_gpu);
  renderer.SetLateResolveReads(late_reads);
  renderer.SetAuditWrites(audit);
  CommandProcessor cp(physical);
  if (count_waits) {
    cp.SetCountWaits(true);
    renderer.SetCountWaits(true);
  }
  if (wait_until_idle) {
    cp.SetWaitUntilIdle(true);
    renderer.SetSmallCopiesWritten(true);
  }
  if (count_waits || wait_until_idle || signals_when_read) cp.SetWritesAfterDraws(false);
  TracingRenderer tracing(renderer, physical, dump, watch, pick_x, pick_y);
  tracing.dump_textures_ = dump_textures;
  tracing.features_ = features;
  Renderer* target = trace ? static_cast<Renderer*>(&tracing) : &renderer;
  std::unique_ptr<AsyncRenderer> async_renderer;
  if (async) async_renderer = std::make_unique<AsyncRenderer>(cp, *target);
  Renderer* fed = async_renderer ? static_cast<Renderer*>(async_renderer.get()) : target;
  QueryWatch query_watch(*fed, physical);
  cp.SetRenderer(poll_queries ? static_cast<Renderer*>(&query_watch) : fed);
  cp.SetMemoryWrittenHook([&renderer](uint32_t begin, uint32_t end) {
    renderer.GuestMemoryWritten(begin, end);
  });
  uint64_t drain_ns = 0;  // waiting for the renderer's thread (part of the work with --async)
  uint64_t last_swap = 0;
  uint32_t swap_files = 0;
  auto drain = [&] {
    const auto start = std::chrono::steady_clock::now();
    if (async_renderer) async_renderer->Drain();
    // What the batches write into guest memory (resolves read back, which fences no longer wait for) lands before
    // the replay rewrites that memory, as a title's own later writes would.
    renderer.Flush();
    renderer.WaitIdle();
    if ((!swaps.empty() || digest) && renderer.frame().number != last_swap) {
      // Each presented frame as it is, with or without a reference (--swaps, --digest).
      last_swap = renderer.frame().number;
      std::vector<uint32_t> pixels;
      if (renderer.ReadFrame(pixels) && !pixels.empty()) {
        if (digest) {
          uint64_t h = 0xCBF29CE484222325ull;
          for (uint32_t p : pixels) h = (h ^ p) * 0x100000001B3ull;
          std::printf("gfx_replay: swap %u %ux%u digest %016llx\n", swap_files, renderer.frame().width, renderer.frame().height,
                      (unsigned long long)h);
        }
        if (!swaps.empty()) {
          WritePng(swaps + "/swap_" + std::to_string(swap_files) + ".png", renderer.frame().width, renderer.frame().height,
                   pixels.data());
          if (present_width && present_height) {
            const std::string stem = swaps + "/swap_" + std::to_string(swap_files);
            std::printf("gfx_replay: swap %u, %ux%u, %s frame, presented into %ux%u\n", swap_files, renderer.frame().width,
                        renderer.frame().height, renderer.frame().on_gpu ? "GPU" : "CPU", present_width, present_height);
            renderer.SetUpscale(vk::VulkanRenderer::Upscale::kLinear);
            if (PresentFrame(device, renderer, present_width, present_height, pixels)) {
              WritePng(stem + "_linear.png", present_width, present_height, pixels.data());
            }
            for (const std::string& sharpness : fsr_sharpness) {
              renderer.SetUpscale(vk::VulkanRenderer::Upscale::kFsr1, std::strtof(sharpness.c_str(), nullptr));
              if (PresentFrame(device, renderer, present_width, present_height, pixels)) {
                WritePng(stem + "_fsr1_" + sharpness + ".png", present_width, present_height, pixels.data());
              }
            }
            renderer.SetUpscale(vk::VulkanRenderer::Upscale::kLinear);
          }
        }
        ++swap_files;
      }
    }
    drain_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
  };
  cp.SetInterruptHandler([](uint32_t, uint32_t) {});

  uint32_t compared = 0, frame_index = 0;
  auto on_frame = [&](uint32_t width, uint32_t height, const uint32_t* reference) {
    drain();  // the frame is read on this thread
    const uint32_t n = frame_index++;
    std::vector<uint32_t> ours;
    if (!renderer.ReadFrame(ours) || ours.empty()) {
      std::printf("gfx_replay: frame %u: reference %ux%u, nothing presented here\n", n, width, height);
      return;
    }
    const vk::VulkanRenderer::Frame& frame = renderer.frame();
    if (scale > 1 && frame.width == width * scale && frame.height == height * scale) {
      // A scaled frame: each guest pixel's scale x scale pixels averaged, as the reference's single pixel.
      std::vector<uint32_t> down(size_t(width) * height);
      for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
          uint32_t sum[4] = {};
          for (uint32_t sy = 0; sy < scale; ++sy) {
            for (uint32_t sx = 0; sx < scale; ++sx) {
              const uint32_t p = ours[size_t(y * scale + sy) * frame.width + x * scale + sx];
              for (int c = 0; c < 4; ++c) sum[c] += p >> (8 * c) & 0xFF;
            }
          }
          uint32_t& d = down[size_t(y) * width + x];
          d = 0;
          for (int c = 0; c < 4; ++c) d |= (sum[c] + scale * scale / 2) / (scale * scale) << (8 * c);
        }
      }
      if (!out.empty()) WritePng(out + "/frame_" + std::to_string(n) + "_scaled.png", frame.width, frame.height, ours.data());
      ours.swap(down);
    }
    if (ours.size() != size_t(width) * height) {
      std::printf("gfx_replay: frame %u: reference %ux%u, ours %ux%u\n", n, width, height, frame.width, frame.height);
    } else {
      // Pixels off by more than 8 in red, green or blue, and the mean difference per channel (a presented frame has no
      // alpha: the reference's is RGBX).
      uint64_t off = 0, sum = 0;
      for (size_t i = 0; i < ours.size(); ++i) {
        int worst = 0;
        for (int c = 0; c < 3; ++c) {
          const int d = std::abs(int(ours[i] >> (8 * c) & 0xFF) - int(reference[i] >> (8 * c) & 0xFF));
          sum += d;
          worst = std::max(worst, d);
        }
        off += worst > 8;
      }
      ++compared;
      std::printf("gfx_replay: frame %u: %ux%u, %.2f%% of pixels off, mean difference %.2f per channel\n", n, width, height,
                  100.0 * double(off) / double(ours.size()), double(sum) / (3.0 * double(ours.size())));
    }
    if (!out.empty()) {
      const std::string base = out + "/frame_" + std::to_string(n);
      WritePng(base + "_ours.png", ours.size() == size_t(width) * height ? width : frame.width,
               ours.size() == size_t(width) * height ? height : frame.height, ours.data());
      WritePng(base + "_reference.png", width, height, reference);
    }
  };
  capture::ReplayStats stats;
  std::string error;
  bool ok = true;
  vk::RendererStats before;
  auto replay_start = std::chrono::steady_clock::now();
#ifdef _WIN32
  // A sampling profiler: another thread suspends this one about every millisecond and records where it was (module
  // offsets of this executable; elsewhere: 0), for llvm-symbolizer.
  std::atomic<bool> sampling{false}, sampler_done{false};
  std::vector<uint64_t> samples;
  std::map<std::string, uint32_t> outside;  // samples in other modules, by module name
  HANDLE main_thread = nullptr;
  DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &main_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
  // With --async, the renderer's thread is the one sampled.
  if (async_renderer && !profile_cp) {
    CloseHandle(main_thread);
    DuplicateHandle(GetCurrentProcess(), HANDLE(async_renderer->worker_handle()), GetCurrentProcess(), &main_thread, 0, FALSE,
                    DUPLICATE_SAME_ACCESS);
  }
  std::thread sampler;
  if (!profile.empty()) {
    sampler = std::thread([&] {
      timeBeginPeriod(1);
      const auto base = reinterpret_cast<uint64_t>(GetModuleHandleA(nullptr));
      MODULEINFO info{};
      GetModuleInformation(GetCurrentProcess(), GetModuleHandleA(nullptr), &info, sizeof(info));
      while (!sampler_done) {
        // About every 100 us (spinning: Sleep would wait a millisecond or more).
        const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(100);
        while (std::chrono::steady_clock::now() < until) YieldProcessor();
        if (!sampling || (!capture::g_replaying_kick && !async_renderer)) continue;
        if (SuspendThread(main_thread) == DWORD(-1)) continue;
        CONTEXT context{};
        context.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(main_thread, &context)) {
          const bool own = context.Rip >= base && context.Rip < base + info.SizeOfImage;
          // Outside: the first caller in this executable (unwound), marked with bit 63.
          uint64_t caller = 0;
          if (!own) {
            CONTEXT walk = context;
            for (int depth = 0; depth < 32 && walk.Rip; ++depth) {
              if (walk.Rip >= base && walk.Rip < base + info.SizeOfImage) {
                caller = (walk.Rip - base - 1) | (1ull << 63);
                break;
              }
              DWORD64 image = 0;
              PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(walk.Rip, &image, nullptr);
              if (!entry) {
                walk.Rip = *reinterpret_cast<DWORD64*>(walk.Rsp);  // a leaf: the return address on top
                walk.Rsp += 8;
                continue;
              }
              void* handler_data = nullptr;
              DWORD64 frame = 0;
              RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, walk.Rip, entry, &walk, &handler_data, &frame, nullptr);
            }
          }
          samples.push_back(own ? context.Rip - base : caller);
          if (!own) {
            HMODULE module = nullptr;
            char name[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(context.Rip), &module)) {
              GetModuleBaseNameA(GetCurrentProcess(), module, name, sizeof(name));
            }
            ++outside[name];
          }
        }
        ResumeThread(main_thread);
      }
      timeEndPeriod(1);
    });
  }
#endif
  renderer.SetResolveTiming(resolve_times);
  if (bench) {
    g_diagnostics = false;
    // Watched: textures are checked again only when the replay rewrites their memory (as a title's write watch).
    if (renderer.texture_cache()) renderer.texture_cache()->SetMemoryWatch([](uint32_t, uint32_t) {});
    if (std::getenv("ANY360_NO_TRACK") == nullptr) renderer.SetMemoryWatch([](uint32_t, uint32_t) {});
  }
  // ANY360_LOG_ALLOCATIONS=1: every GPU buffer and image created, with its caller (as in a title).
  if (const char* allocations = std::getenv("ANY360_LOG_ALLOCATIONS"); allocations && *allocations == '1') {
    vk::SetAllocationLog([](const std::string& line) { std::printf("gfx_replay: %s\n", line.c_str()); });
  }
  std::vector<std::array<double, 4>> poll_kicks;  // --poll-queries, a kick each: queries, CP us, us waited, polls
  uint32_t poll_timeouts = 0;
  std::vector<vk::VulkanRenderer::QueryTiming> query_timings;
  uint64_t query_timings_dropped = 0;
  for (int pass = 0; pass < repeat && ok; ++pass) {
    if (poll_queries) poll_kicks.clear(), poll_timeouts = 0, renderer.TakeQueryTimings(query_timings, query_timings_dropped);
    if (pass == repeat - 1) {
      before = renderer.stats();
      replay_start = std::chrono::steady_clock::now();
    }
#ifdef _WIN32
    sampling = !profile.empty() && pass >= repeat / 2;  // the warm half
#endif
    stats = {};
    drain_ns = 0;
    // With --bench, pages the replay changes are reported as a title's write watch would (textures, vertices).
    uint64_t kick_ns_before = 0;
    const auto poll_kick = [&] {
      const uint64_t cp_ns = stats.ns_kicks - kick_ns_before;
      kick_ns_before = stats.ns_kicks;
      if (query_watch.ends_.empty()) return;
      const auto cp_done = std::chrono::steady_clock::now();
      uint64_t polls = 0;
      bool timed_out = false;
      for (const QueryWatch::End& e : query_watch.ends_) {
        for (;;) {
          ++polls;
          uint32_t word;
          std::memcpy(&word, physical + e.address + 16, 4);
          if (word != e.marker) break;
          if (std::chrono::steady_clock::now() - cp_done > std::chrono::seconds(2)) {
            timed_out = true;
            break;
          }
        }
      }
      const double waited_us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - cp_done).count();
      poll_kicks.push_back({double(query_watch.ends_.size()), cp_ns / 1e3, waited_us, double(polls)});
      poll_timeouts += timed_out;
      query_watch.ends_.clear();
    };
    ok = capture::Replay(path, cp, physical, kPhysicalBytes, on_frame, stats, error, drain,
                         bench ? std::function<void(uint32_t, uint32_t)>([&](uint32_t begin, uint32_t end) {
                           if (renderer.texture_cache()) renderer.texture_cache()->QueueMemoryChanged(begin, end);
                           renderer.GuestMemoryWritten(begin, end);
                         })
                               : std::function<void(uint32_t, uint32_t)>(),
                         !no_state, poll_queries ? std::function<void()>(poll_kick) : std::function<void()>());
    drain();
    // The renderer's start state (resolves kept on the GPU, the textures read from them), put back in the first pass:
    // later ones start from what the pass before left.
    if (pass == 0 && stats.state) {
      std::printf("gfx_replay: renderer state (%llu KB): %s%c", (unsigned long long)(stats.state_bytes >> 10),
                  no_state ? "ignored (--no-state)" : stats.state_restored ? "put back" : "not put back", 10);
      size_t at = 0;
      while (at < stats.state_summary.size()) {
        const size_t end = stats.state_summary.find(10, at);
        std::printf("gfx_replay: state: %s%c", stats.state_summary.substr(at, end - at).c_str(), 10);
        if (end == std::string::npos) break;
        at = end + 1;
      }
    }
    if (bench) {
      // A frame: a reference frame of the capture, or a presented one when it holds none.
      static uint64_t last_presented = 0;
      const uint64_t presented = renderer.frame().number - last_presented;
      last_presented = renderer.frame().number;
      const uint32_t pass_frames = stats.frames ? stats.frames : uint32_t(presented);
      {
        static uint64_t last_gpu = 0, last_upload = 0, last_bytes = 0, last_uploads = 0, last_untimed = 0;
        const vk::RendererStats& g = renderer.stats();
        const double frames = std::max(1u, pass_frames);
        const uint64_t uploads = g.gpu_uploads - last_uploads, untimed = g.gpu_uploads_untimed - last_untimed;
        std::printf("gfx_replay: pass %d: GPU %.3f ms a frame running batches, %.3f copying %.2f MB of guest memory "
                    "(%llu of %llu copies timed)%c",
                    pass, (g.ns_gpu - last_gpu) / 1e6 / frames, (g.ns_gpu_upload - last_upload) / 1e6 / frames,
                    (g.guest_upload_bytes - last_bytes) / 1e6 / frames, (unsigned long long)(uploads - untimed),
                    (unsigned long long)uploads, 10);
        last_gpu = g.ns_gpu, last_upload = g.ns_gpu_upload, last_bytes = g.guest_upload_bytes;
        last_uploads = g.gpu_uploads, last_untimed = g.gpu_uploads_untimed;
        // By kind of work (vk::GpuKind order).
        static uint64_t last_kind[vk::kGpuKinds] = {};
        static const char* const kKindNames[vk::kGpuKinds] = {"other", "draws", "resolves", "MSAA resolves",
                                                              "depth resolves", "texture copies", "write-backs",
                                                              "2x layer copies", "memexports"};
        std::printf("gfx_replay: pass %d: GPU ms a frame by kind:", pass);
        for (int k = 0; k < vk::kGpuKinds; ++k) {
          std::printf(" %s %.3f", kKindNames[k], (g.ns_gpu_kind[k] - last_kind[k]) / 1e6 / frames);
          last_kind[k] = g.ns_gpu_kind[k];
        }
        std::printf("%c", 10);
        // --resolve-times: each resolve path's GPU time in this pass, ms a frame (its parts after " |").
        if (resolve_times) {
          static std::map<std::string, uint64_t> last_paths;
          const std::map<std::string, uint64_t> paths = renderer.ResolvePathGpuNs();
          for (const auto& [name, ns] : paths) {
            const uint64_t delta = ns - last_paths[name];
            if (delta) std::printf("gfx_replay: pass %d: resolve GPU %.3f ms a frame: %s%c", pass, delta / 1e6 / frames, name.c_str(), 10);
          }
          last_paths = paths;
        }
      }
      if (async_renderer) {
        static uint64_t last_busy = 0, last_bytes = 0;
        const uint64_t busy = async_renderer->busy_ns(), bytes = async_renderer->queued_bytes();
        std::printf("gfx_replay: pass %d: %.2f MB queued a frame%c", pass, (bytes - last_bytes) / 1e6 / std::max(1u, pass_frames), 10);
        last_bytes = bytes;
        std::printf("gfx_replay: pass %d: %.3f ms a frame on the command processor's thread, %.3f on the renderer's, %.3f waiting for it%c",
                    pass, stats.ns_kicks / 1e6 / std::max(1u, pass_frames), (busy - last_busy) / 1e6 / std::max(1u, pass_frames),
                    drain_ns / 1e6 / std::max(1u, pass_frames), 10);
        last_busy = busy;
      }
      stats.ns_kicks += drain_ns;  // with --async: the kicks and the waits for the renderer's thread to finish them
      std::printf("gfx_replay: pass %d: %.2f ms running the kicks (%.3f ms a frame over %u frames)\n", pass, stats.ns_kicks / 1e6,
                  pass_frames ? stats.ns_kicks / 1e6 / pass_frames : 0.0, pass_frames);
    }
    renderer.Flush();
    renderer.WaitIdle();
  }
#ifdef _WIN32
  sampling = false;
  sampler_done = true;
  if (sampler.joinable()) sampler.join();
  if (!profile.empty()) {
    if (FILE* f = std::fopen(profile.c_str(), "w")) {
      for (uint64_t s : samples) std::fprintf(f, "0x%llX\n", (unsigned long long)s);
      std::fclose(f);
    }
    for (const auto& [name, count] : outside) std::printf("gfx_replay: outside: %s %u\n", name.c_str(), count);
    std::printf("gfx_replay: %zu samples written to %s\n", samples.size(), profile.c_str());
  }
#endif
  const double replay_ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - replay_start).count();

  std::printf("gfx_replay: %s\n", stats.info.empty() ? path.c_str() : stats.info.c_str());
  {
    // ANY360_DRAW_TIMING: the pixel shaders that took the GPU's time, all passes together.
    const auto times = renderer.shader_times();
    if (!times.empty()) {
      std::vector<std::pair<uint64_t, uint64_t>> by_time;  // ns, pixel shader hash
      uint64_t total = 0;
      for (const auto& [hash, st] : times) by_time.push_back({st.ns, hash}), total += st.ns;
      std::sort(by_time.rbegin(), by_time.rend());
      std::printf("gfx_replay: draw time by pixel shader (%.2f ms in all, %zu shaders):\n", total / 1e6, times.size());
      for (size_t i = 0; i < std::min<size_t>(25, by_time.size()); ++i) {
        const auto& st = times.at(by_time[i].second);
        std::printf("gfx_replay:   ps %016llX (vs %016llX) %6.2f%% %8.3f ms %6llu draws %7.2f us a draw, %.0f indices a draw\n",
                    (unsigned long long)by_time[i].second, (unsigned long long)st.vertex_hash,
                    100.0 * by_time[i].first / std::max<uint64_t>(1, total), by_time[i].first / 1e6,
                    (unsigned long long)st.draws, st.draws ? by_time[i].first / 1e3 / st.draws : 0.0,
                    st.draws ? double(st.indices) / double(st.draws) : 0.0);
      }
    }
  }
  std::printf("gfx_replay: %u kicks (%u stopped early), %u pages (%u outside), %u reference frames, %u compared, %llu presented\n",
              stats.kicks, stats.failed_kicks, stats.pages, stats.pages_outside, stats.frames, compared,
              (unsigned long long)renderer.frame().number);
  if (cp.replay_skipped_waits()) std::printf("gfx_replay: %u waits on the CPU passed\n", cp.replay_skipped_waits());
  if (poll_queries) {
    renderer.TakeQueryTimings(query_timings, query_timings_dropped);
    const auto median = [](std::vector<double> v, double at = 0.5) {
      std::sort(v.begin(), v.end());
      return v.empty() ? 0.0 : v[std::min(v.size() - 1, size_t(double(v.size()) * at))];
    };
    std::vector<double> column[4];
    for (const auto& k : poll_kicks) {
      for (int c = 0; c < 4; ++c) column[c].push_back(k[c]);
    }
    std::vector<double> kick_to_counts;
    for (const auto& k : poll_kicks) kick_to_counts.push_back(k[1] + k[2]);
    std::printf("gfx_replay: queries polled: %zu kicks with query ends (%.0f ends a kick), kick to counts median %.0f us "
                "(p90 %.0f), of it the command processor's run %.0f us and then waiting %.0f us (p90 %.0f), %.0f polls; "
                "%u waits over 2 s\n",
                poll_kicks.size(), median(column[0]), median(kick_to_counts), median(kick_to_counts, 0.9), median(column[1]),
                median(column[2]), median(column[2], 0.9), median(column[3]), poll_timeouts);
    std::vector<double> stage[4];
    for (const auto& t : query_timings) {
      stage[0].push_back(t.total), stage[1].push_back(t.to_submit), stage[2].push_back(t.on_gpu), stage[3].push_back(t.to_write);
    }
    std::printf("gfx_replay: queries' renderer stages (%zu, last pass): end to counts median %.0f us (p90 %.0f): to submit %.0f, "
                "on the GPU %.0f (p90 %.0f), to write %.0f\n",
                query_timings.size(), median(stage[0]), median(stage[0], 0.9), median(stage[1]), median(stage[2]),
                median(stage[2], 0.9), median(stage[3]));
  }
  const vk::RendererStats& r = renderer.stats();
  {
    // Where the time goes in the last pass (the frames' comparisons and PNGs included in the total).
    const double ms = 1e6;
    vk::RendererStats d = r;
    d.draws -= before.draws;
    for (auto [field, base] : {std::pair{&d.ns_draws, before.ns_draws}, {&d.ns_draw_setup, before.ns_draw_setup},
                               {&d.ns_textures, before.ns_textures}, {&d.ns_draw_targets, before.ns_draw_targets},
                               {&d.ns_draw_constants, before.ns_draw_constants}, {&d.ns_draw_record, before.ns_draw_record},
                               {&d.ns_draw_indices, before.ns_draw_indices}, {&d.ns_texture_hash, before.ns_texture_hash},
                               {&d.ns_submit, before.ns_submit}, {&d.ns_resolves, before.ns_resolves},
                               {&d.ns_swaps, before.ns_swaps}}) {
      *field -= base;
    }
    std::printf("gfx_replay: %.1f ms in all; renderer ms: draws %.1f (setup %.1f with textures %.1f and their hashing %.1f, targets %.1f, "
                "constants %.1f with indices %.1f, record %.1f), submit %.1f, resolves %.1f, swaps %.1f; %.2f us a draw\n",
                replay_ms, d.ns_draws / ms, d.ns_draw_setup / ms, d.ns_textures / ms, d.ns_texture_hash / ms,
                d.ns_draw_targets / ms,
                d.ns_draw_constants / ms, d.ns_draw_indices / ms, d.ns_draw_record / ms, d.ns_submit / ms, d.ns_resolves / ms, d.ns_swaps / ms,
                d.draws ? d.ns_draws / 1e3 / d.draws : 0.0);
    // The last pass's texture sets (a pass presents the capture's frames once).
    const uint64_t sets = r.texture_sets - before.texture_sets, made = r.texture_sets_made - before.texture_sets_made;
    const double pass_frames = double(renderer.frame().number) / repeat;
    std::printf("gfx_replay: texture sets: %llu looked up, %llu made (%.1f%%), %.1f made a frame; %llu flushes of the recording "
                "threads' kept sets\n",
                (unsigned long long)sets, (unsigned long long)made, sets ? 100.0 * double(made) / double(sets) : 0.0,
                pass_frames ? double(made) / pass_frames : 0.0, (unsigned long long)(r.texture_set_flushes - before.texture_set_flushes));
  }
  std::printf("gfx_replay: %s: %u draws, %u skipped, %u failed; %u resolves, %u shaders, %u pipelines, %u render targets, "
              "%u texture uploads; %.1f ms creating pipelines; %u sample resolves (%.1f Mpixels), %u surfaces back to "
              "one sample (%u given samples again, %u of them from the pool); %u EDRAM alias copies (%u depth into colour, %u between colour formats, %u colour clears into depth, %u rectangles); "
              "%u draw extents from their vertices (%.3f ms); 2x as views: layers loaded %u times, copied back %u (%.1f Mpixels; %u copies a row), %u resolves from the layers\n",
              device.properties().deviceName, r.draws, r.skipped, r.failed, r.resolves, r.translations, r.pipelines,
              r.render_targets, r.texture_uploads, r.ns_pipelines / 1e6, r.sample_resolves, r.sample_resolve_pixels / 1e6,
              r.samples_dropped, r.samples_given_back, r.samples_reused, r.edram_alias_copies, r.edram_depth_to_colour, r.edram_colour_formats, r.edram_colour_clears_into_depth, r.edram_colour_clear_rects, r.extents_estimated, r.ns_extents / 1e6,
              r.view_loads, r.view_resolves, r.view_resolve_pixels / 1e6, r.view_copies_by_rows, r.view_direct_resolves);
  const double all_frames = std::max<double>(1.0, double(renderer.frame().number));
  std::printf("gfx_replay: a frame over every pass: %.2f batches, %.2f layers loaded, %.2f copied back; %.2f depth and stencil "
              "draws, %.2f colour draws, %.2f through the buffer (%.2f with the pool full)\n", r.flushes / all_frames,
              r.view_loads / all_frames, r.view_resolves / all_frames, r.depth_copy_draws / all_frames,
              r.colour_copy_draws / all_frames, r.view_copies_buffer / all_frames, r.view_copies_pool_full / all_frames);
  if (count_waits) {
    const uint32_t frames = stats.frames ? stats.frames : uint32_t(renderer.frame().number / repeat);
    std::printf("gfx_replay: %u frames, %u resolves: %s\n", frames, r.resolves - before.resolves,
                vk::WaitUntilReport(r, before, std::max(1u, frames)).c_str());
  }
  if (wait_until_idle) {
    std::printf("gfx_replay: held for small resolves, the last pass: %u signals on %u batches, %.2f ms from the first signal "
                "held on a batch to its end\n", r.signals_held - before.signals_held, r.batches_held - before.batches_held,
                (r.held_ns - before.held_ns) / 1e6);
  }
  std::printf("gfx_replay: memexports %u (last pass %u): %u logged (%llu stores), %u waits for logged exports, %u written again after an upload, %u idle waits\n",
              r.memexports, r.memexports - before.memexports, r.memexports_logged - before.memexports_logged,
              (unsigned long long)(r.memexport_logged_stores - before.memexport_logged_stores),
              r.memexport_waits - before.memexport_waits, r.memexport_reapplied - before.memexport_reapplied, r.idle_waits - before.idle_waits);
  std::printf("gfx_replay: synchronous memexports (last pass): %u drawn, %u unbounded, %u oversized\n",
              r.memexport_sync_drawn - before.memexport_sync_drawn, r.memexport_sync_unbounded - before.memexport_sync_unbounded,
              r.memexport_sync_oversized - before.memexport_sync_oversized);
  std::printf("gfx_replay: synchronous memexport cost (last pass): drawn %.2f ms, %.1f MB (%u from pixel shaders, %u "
              "from textured vertex shaders); compute %.2f ms, %.1f MB\n",
              (r.ns_memexport_sync_drawn - before.ns_memexport_sync_drawn) / 1e6,
              (r.memexport_sync_drawn_bytes - before.memexport_sync_drawn_bytes) / 1048576.0,
              r.memexport_sync_drawn_pixel - before.memexport_sync_drawn_pixel,
              r.memexport_sync_drawn_textured - before.memexport_sync_drawn_textured,
              (r.ns_memexport_sync_compute - before.ns_memexport_sync_compute) / 1e6,
              (r.memexport_sync_compute_bytes - before.memexport_sync_compute_bytes) / 1048576.0);
  std::printf("gfx_replay: synchronous memexport phases (last pass): prepare %.2f ms, flush %.2f, wait %.2f, write-back "
              "%.2f; largest oversized log %.1f MB (%u invocations x %u stores x 3 dwords; a batch region %.1f MB, grown %u time(s))\n",
              (r.ns_memexport_sync_prepare - before.ns_memexport_sync_prepare) / 1e6,
              (r.ns_memexport_sync_flush - before.ns_memexport_sync_flush) / 1e6,
              (r.ns_memexport_sync_wait - before.ns_memexport_sync_wait) / 1e6,
              (r.ns_memexport_sync_writeback - before.ns_memexport_sync_writeback) / 1e6,
              r.memexport_oversized_log_dwords * 4 / 1048576.0, r.memexport_oversized_vertices, r.memexport_oversized_stride,
              r.memexport_log_batch_dwords * 4 / 1048576.0, r.memexport_log_grows);
  {  // host heap allocations of the whole run (alloc_meter.h) and the process's memory, for A/Bs
    const auto allocs = any360::sys::ProcessAllocations();
    double peak_mb = 0, private_mb = 0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
      peak_mb = pmc.PeakWorkingSetSize / 1048576.0;
      private_mb = pmc.PeakPagefileUsage / 1048576.0;
    }
#endif
    std::printf("gfx_replay: host allocations %llu (%.1f MB requested); process peak working set %.0f MB, peak private %.0f MB\n",
                (unsigned long long)allocs.count, allocs.bytes / 1048576.0, peak_mb, private_mb);
  }
  if (features) tracing.PrintFeatures();
  // Textures over a resolve kept on the GPU that could not copy from it, and why (they read guest memory instead).
  if (renderer.texture_cache()) {
    for (const auto& [why, miss] : renderer.texture_cache()->source_misses()) {
      std::printf("gfx_replay: texture over a GPU resolve, not using it: %s\n",
                  vk::TextureCache::FormatSourceMiss(why, miss).c_str());
    }
    if (renderer.texture_cache()->source_misses_over()) {
      std::printf("gfx_replay: texture over a GPU resolve, not using it: %llu more\n",
                  (unsigned long long)renderer.texture_cache()->source_misses_over());
    }
    {
#ifdef _WIN32
      const auto module = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
#else
      const uintptr_t module = 0;
#endif
      for (auto* sites : {&renderer.flush_sites(), &renderer.idle_wait_sites()}) {
        std::vector<std::pair<uint64_t, uintptr_t>> order;
        for (const auto& [address, site] : *sites) order.push_back({site.count, address});
        std::sort(order.rbegin(), order.rend());
        for (const auto& [count, address] : order) {
          std::printf("gfx_replay: %s from gfx_replay+0x%llX x%llu, %.3f ms in them\n",
                      sites == &renderer.flush_sites() ? "flushes" : "idle waits", (unsigned long long)(address - module),
                      (unsigned long long)count, (*sites)[address].ns / 1e6);
        }
      }
    }
    for (const auto& [key, wait] : renderer.read_waits()) {
      std::printf("gfx_replay: texture read at %08X waited for the resolve at %08X x%llu (%llu flushed), %.3f ms\n",
                  key.second, key.first, (unsigned long long)wait.count, (unsigned long long)wait.flushes, wait.ns / 1e6);
    }
    for (const auto& [path, count] : renderer.resolve_paths()) {
      std::printf("gfx_replay: resolve path %s x%u, %.3f ms\n", path.c_str(), count, renderer.resolve_path_ns()[path] / 1e6);
    }
    // --resolve-times: each path's GPU time over the whole run (every pass).
    for (const auto& [path, ns] : renderer.ResolvePathGpuNs()) {
      const auto count = renderer.resolve_paths().find(path.substr(0, path.find(" |")));
      const uint32_t n = count == renderer.resolve_paths().end() ? 0 : count->second;
      std::printf("gfx_replay: resolve path GPU %s: %.3f ms over %u, %.1f us each\n", path.c_str(), ns / 1e6, n,
                  n ? ns / 1e3 / n : 0.0);
    }
    // The textures uploaded most often from guest memory (whole run): base, format, size, uploads, load time.
    std::vector<std::pair<uint32_t, std::array<uint32_t, 5>>> uploaded;
    uint64_t upload_ns = 0;
    for (const auto& [key, u] : renderer.texture_cache()->upload_log()) uploaded.push_back({u.count, key}), upload_ns += u.ns;
    std::sort(uploaded.rbegin(), uploaded.rend());
    std::printf("gfx_replay: texture uploads by texture (%zu textures, %.1f ms loading):", uploaded.size(), upload_ns / 1e6);
    for (size_t i = 0; i < uploaded.size() && i < 12; ++i) {
      const auto& k = uploaded[i].second;
      std::printf(" %08X fmt %u %ux%u x%u;", k[0], k[1], k[2], k[3], uploaded[i].first);
    }
    std::printf("\n");
    for (const auto& [why, entry] : renderer.texture_cache()->source_copies()) {
      std::printf("gfx_replay: copied out of a GPU resolve, not sampled in place: %s x%u (%.1f Mtexels)\n", why.c_str(),
                  entry.first, entry.second / 1e6);
    }
    std::printf("gfx_replay: depth resolves stored in place, copies not made: %u\n", renderer.texture_cache()->fused_skips());
  }
  if (!renderer.failures().empty()) {
    std::vector<std::pair<uint32_t, std::string>> reasons;
    for (const auto& [why, count] : renderer.failures()) reasons.push_back({count, why});
    std::sort(reasons.rbegin(), reasons.rend());
    std::printf("gfx_replay: not drawn, by reason:\n");
    for (const auto& [count, why] : reasons) std::printf("  %8u  %s\n", count, why.c_str());
  }
  for (const std::string& line : renderer.TakeAuditLog()) std::printf("gfx_replay: %s\n", line.c_str());
  if (audit) {
    std::printf("gfx_replay: audited writes over compressed textures: %llu, over one in use %llu\n",
                (unsigned long long)renderer.audit_hits_.load(), (unsigned long long)renderer.audit_hits_in_use_.load());
  }
  std::vector<std::pair<uint64_t, uint32_t>> opcodes;
  for (uint32_t op = 0; op < 128; ++op) {
    if (cp.opcode_counts()[op]) opcodes.push_back({cp.opcode_counts()[op], op});
  }
  std::sort(opcodes.rbegin(), opcodes.rend());
  std::printf("gfx_replay: PM4 packets executed:\n");
  for (const auto& [count, op] : opcodes) {
    const char* name = pm4::OpcodeName(op);
    if (name) std::printf("  %8llu  %s\n", (unsigned long long)count, name);
    else std::printf("  %8llu  unknown opcode 0x%02X\n", (unsigned long long)count, op);
  }
  if (!bindings.empty()) {
    std::printf("gfx_replay: address bindings %s %s\n", device.DumpBindings(bindings.c_str()) ? "written to" : "not written to (no binding report: ANY360_GPU_CHECKPOINTS=1)",
                bindings.c_str());
  }
  if (!ok) std::printf("gfx_replay: %s\n", error.c_str());
  return ok ? 0 : 1;
}
