// Command recording and submission (VulkanRenderer: the draws' hand-off to the recording threads, RecordJob, Flush,
// Submit) on a real driver. Hand-written PM4 runs through the command processor: thousands of draws, each with its
// own scissor, colour constant, blend constants and stencil reference, strips and indexed lists alternating.
//
// Checks (skipped without a Vulkan 1.3 device):
// - pixels: the target equals a CPU model of the draws (each fills its scissor rectangle, the last one wins), with
//   0, 2 and 4 recording threads;
// - command stream: every vkCmd* call is logged through the device's function table; the stream as the GPU runs it
//   (secondary command buffers spliced in where they execute, handles numbered by first use) is reduced to what each
//   draw sees (pipeline, sets and dynamic offsets, viewport, scissor, depth bias, blend constants, stencil, index
//   buffer, counts) plus the render passes and barriers around them; it must be the same with 0, 2 and 4 recording
//   threads, and its hash the one pinned below (the stream of Any360 0.1.628, before any change to recording);
// - host allocations: none a frame once warm;
// - the draw's split for the recording threads (a 256-byte core, its texture handles beside it): textured draws
//   among untextured ones give the CPU model's pixels with 0, 2 and 4 recording threads.
// - texture sets kept across batches by the recording threads: cycles of textured draws, the textures evicted after
//   each (their view handles free for later views), give the CPU model's pixels with 0, 2 and 4 threads and with a
//   cap of 16 kept sets; the kept sets are dropped after each eviction.
// - memory exports without rasterization between a pass's draws: recorded before the pass when no draw of it reads
//   what they write (the pass kept open), ending it otherwise; pixels and exported elements checked.
//
// --bench: the same scene without the log, 2500 draws a frame: ns a draw of the hand-off, the flush, the submitting
// thread and the recording threads, allocations and bytes a frame, for 0, 2 and 4 recording threads; then the
// driver's floor: ns a vkCmd* call (state calls into a primary command buffer) and an empty vkQueueSubmit.
#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

#include "any360/gfx/command_processor.h"
#include "any360/gfx/diagnostics.h"
#include "any360/gfx/vulkan/renderer.h"
#include "any360/sys/alloc_meter.h"
#include "ucode_encode.h"

namespace {

using namespace any360::gfx;
using pm4::Type0;
using pm4::Type3;
namespace t = any360::gfx::test;
namespace uc = rex::graphics::ucode;

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kMemory = 0x200000, kRing = 0x10000, kVertices = 0x40000, kIndices = 0x48000, kSize = 256;
uint8_t* const g_memory = [] {
  auto* p = static_cast<uint8_t*>(::operator new(kMemory, std::align_val_t(65536)));
  std::memset(p, 0, kMemory);
  return p;
}();

void SetBig(uint32_t address, uint32_t value) {
  value = std::byteswap(value);
  std::memcpy(g_memory + address, &value, 4);
}
uint32_t Bits(float f) { return std::bit_cast<uint32_t>(f); }
uint32_t Rgba(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return a << 24 | b << 16 | g << 8 | r; }

constexpr uint32_t kTriangleList = 4, kTriangleStrip = 6;

struct Scene {
  CommandProcessor& cp;
  uint32_t write = 0;
  void Put(uint32_t dword) {
    SetBig(kRing + 4 * write, dword);
    write = (write + 1) % 8192;
  }
  void Put(std::initializer_list<uint32_t> dwords) {
    for (uint32_t d : dwords) Put(d);
  }
  void Reg(uint32_t index, uint32_t value) { Put({Type0(index, 1), value}); }
  void Shader(uint32_t type, const std::vector<uint32_t>& words) {
    Put({Type3(pm4::IM_LOAD_IMMEDIATE, 2 + uint32_t(words.size())), type, uint32_t(words.size())});
    for (uint32_t w : words) Put(w);
  }
  void Color(uint32_t rgba) {
    Put({Type3(pm4::SET_CONSTANT, 5), 0u << 16 | 1024, Bits((rgba & 0xFF) / 255.0f), Bits(((rgba >> 8) & 0xFF) / 255.0f),
         Bits(((rgba >> 16) & 0xFF) / 255.0f), Bits((rgba >> 24) / 255.0f)});
  }
  void Vertices() { Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kVertices | 3, 2u | 16u << 2}); }
  void DrawAuto(uint32_t primitive, uint32_t count) { Put({Type3(pm4::DRAW_INDX_2, 1), count << 16 | 2u << 6 | primitive}); }
  void DrawIndexed16(uint32_t primitive, uint32_t count) {
    Put({Type3(pm4::DRAW_INDX, 4), 0, count << 16 | 0u << 6 | primitive, kIndices, 1u << 30 | count});
  }
  void Defaults() {
    Put({Type0(0x2000, 3), kSize, 0u << 16 | 0, 0u << 16 | 2048});
    Reg(0x2208, 4);
    Put({Type0(0x2100, 4), 0xFFFFFF, 0, 0, 0});
    Reg(0x2206, 0x3F | 1u << 10);
    Put({Type0(0x210F, 6), Bits(kSize / 2.0f), Bits(kSize / 2.0f), Bits(-float(kSize) / 2.0f), Bits(kSize / 2.0f), Bits(1), Bits(0)});
    Put({Type0(0x200E, 2), 0, kSize << 16 | kSize});
    Put({Type0(0x2080, 3), 0, 0, kSize << 16 | kSize});
    Reg(0x2200, 0);                                                 // RB_DEPTHCONTROL: no depth or stencil
    Reg(0x2201, 0x00010001);                                        // RB_BLENDCONTROL0: no blending
    Put({Type0(0x2209, 3), 0x00010001, 0x00010001, 0x00010001});
    Reg(0x2104, 0xF);
    Reg(0x2205, 0);
  }
  void Run() {
    cp.WriteRegister(reg::CP_RB_WPTR, write);
    CHECK(cp.Execute());
  }
};

// The draws of a frame: rectangle i with its colour; strips (auto-indexed) and indexed lists alternate in runs, so
// pipelines change now and then and the constant offsets, scissor, blend constants and stencil reference every draw.
struct Rect {
  uint32_t x0, y0, x1, y1, color;
  bool indexed;
};
std::vector<Rect> MakeRects(uint32_t count, uint32_t seed) {
  std::vector<Rect> rects;
  uint32_t s = seed;
  auto next = [&] { return s = s * 1664525u + 1013904223u; };
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t x0 = next() % (kSize - 8), y0 = next() % (kSize - 8);
    const uint32_t w = 1 + next() % 64, h = 1 + next() % 64;
    rects.push_back({x0, y0, std::min(kSize, x0 + w), std::min(kSize, y0 + h), (next() & 0x00FFFFFF) | 0xFF000000u,
                     ((i / 7) & 1) != 0});
  }
  return rects;
}
void Frame(Scene& s, const std::vector<Rect>& rects) {
  s.Defaults();
  uint32_t in_run = 0;
  for (size_t i = 0; i < rects.size(); ++i) {
    const Rect& r = rects[i];
    s.Put({Type0(0x2081, 2), r.x0 | r.y0 << 16, r.x1 | r.y1 << 16});  // PA_SC_WINDOW_SCISSOR_TL/BR
    s.Color(r.color);
    s.Put({Type0(0x2105, 4), Bits(float(i & 255) / 255.0f), Bits(0.25f), Bits(0.5f), Bits(1.0f)});  // blend constants
    s.Reg(0x210D, uint32_t(i & 0xFF) | 0xFFu << 8 | 0xFFu << 16);   // RB_STENCILREFMASK
    if (r.indexed) {
      s.DrawIndexed16(kTriangleList, 6);
    } else {
      s.DrawAuto(kTriangleStrip, 4);
    }
    if (++in_run == 200) {  // the ring holds 8192 dwords: run it before it wraps over what is not executed yet
      s.Run();
      in_run = 0;
    }
  }
  s.Run();
}
std::vector<uint32_t> Model(const std::vector<Rect>& rects) {
  std::vector<uint32_t> p(kSize * kSize, Rgba(0, 0, 0, 255));
  for (const Rect& r : rects) {
    for (uint32_t y = r.y0; y < r.y1; ++y) {
      for (uint32_t x = r.x0; x < r.x1; ++x) p[y * kSize + x] = r.color;
    }
  }
  return p;
}

// ---- The command log: every vkCmd* through the device's function table. ----
vk::Functions g_real;
std::mutex g_log_mutex;
bool g_logging = false;
struct Item {
  enum Kind { kText, kExecute } kind;
  std::string text;                     // kText: the command with what it binds or draws (handles as @<raw>)
  std::vector<VkCommandBuffer> secondaries;  // kExecute
};
std::unordered_map<VkCommandBuffer, std::vector<Item>> g_buffers;
std::vector<std::string> g_stream;     // the commands as the GPU runs them, in submission order
uint64_t g_calls = 0;                  // vkCmd* calls (all command buffers)

// --bench: one frame's secondary command buffers captured raw (the calls and their arguments), then recorded again
// with no renderer code between the calls: the driver's floor for exactly that stream.
enum RawOp : uint8_t { kPipeline, kSets, kViewport, kScissor, kBias, kBlend, kStencilCompare, kStencilWrite, kStencilRef,
                       kIndexBuffer, kDraw, kDrawIndexed };
struct RawCmd {
  RawOp op;
  VkPipelineBindPoint point;
  VkPipeline pipeline;
  VkPipelineLayout layout;
  uint32_t first, count, ndyn;
  VkDescriptorSet sets[4];
  uint32_t dyn[8];
  VkViewport viewport;
  VkRect2D rect;
  float f[4];
  uint32_t u[4];
  int32_t vertex_offset;
  VkBuffer buffer;
  VkDeviceSize offset;
  VkIndexType type;
};
struct RawSecondary {
  VkFormat formats[4] = {};
  VkFormat depth = VK_FORMAT_UNDEFINED, stencil = VK_FORMAT_UNDEFINED;
  VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
  uint32_t view_mask = 0, color_count = 0;
  VkCommandBufferUsageFlags flags = 0;
  std::vector<RawCmd> cmds;
};
bool g_capturing = false;
std::vector<RawSecondary> g_raw;                       // in the order they were begun
std::unordered_map<VkCommandBuffer, size_t> g_raw_open;  // a command buffer being recorded: its entry
void Raw(VkCommandBuffer cb, const RawCmd& cmd) {
  if (!g_capturing) return;
  std::lock_guard lock(g_log_mutex);
  auto it = g_raw_open.find(cb);
  if (it != g_raw_open.end()) g_raw[it->second].cmds.push_back(cmd);
}

std::string H(uint64_t handle) { return "@" + std::to_string(handle); }
template <typename T>
std::string H(T* handle) { return H(uint64_t(reinterpret_cast<uintptr_t>(handle))); }
template <typename T>
  requires std::is_integral_v<T>
std::string H(T handle) { return H(uint64_t(handle)); }
std::string F(float f) {
  char b[32];
  std::snprintf(b, sizeof b, "%.6g", f);
  return b;
}
void Log(VkCommandBuffer cb, std::string text) {
  if (!g_logging) return;
  std::lock_guard lock(g_log_mutex);
  ++g_calls;
  g_buffers[cb].push_back({Item::kText, std::move(text), {}});
}

VKAPI_ATTR VkResult VKAPI_CALL HookBegin(VkCommandBuffer cb, const VkCommandBufferBeginInfo* info) {
  if (g_logging) {
    std::lock_guard lock(g_log_mutex);
    g_buffers[cb].clear();
  }
  if (g_capturing && info->pInheritanceInfo) {
    const auto* r = static_cast<const VkCommandBufferInheritanceRenderingInfo*>(info->pInheritanceInfo->pNext);
    if (r && r->sType == VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO) {
      std::lock_guard lock(g_log_mutex);
      g_raw_open[cb] = g_raw.size();
      RawSecondary& raw = g_raw.emplace_back();
      raw.color_count = std::min(4u, r->colorAttachmentCount);
      for (uint32_t i = 0; i < raw.color_count; ++i) raw.formats[i] = r->pColorAttachmentFormats[i];
      raw.depth = r->depthAttachmentFormat, raw.stencil = r->stencilAttachmentFormat;
      raw.samples = r->rasterizationSamples, raw.view_mask = r->viewMask, raw.flags = info->flags;
    }
  }
  return g_real.vkBeginCommandBuffer(cb, info);
}
VKAPI_ATTR void VKAPI_CALL HookBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint point, VkPipeline p) {
  if (g_logging) Log(cb, "pipeline " + std::to_string(point) + " " + H(p));
  if (g_capturing) { RawCmd c{}; c.op = kPipeline; c.point = point; c.pipeline = p; Raw(cb, c); }
  g_real.vkCmdBindPipeline(cb, point, p);
}
VKAPI_ATTR void VKAPI_CALL HookBindSets(VkCommandBuffer cb, VkPipelineBindPoint point, VkPipelineLayout layout,
                                        uint32_t first, uint32_t count, const VkDescriptorSet* sets, uint32_t dynamic_count,
                                        const uint32_t* dynamic) {
  if (g_logging) {
    std::string text = "sets " + std::to_string(point) + " " + H(layout) + " " + std::to_string(first);
    for (uint32_t i = 0; i < count; ++i) text += " " + H(sets[i]);
    text += " /";
    for (uint32_t i = 0; i < dynamic_count; ++i) text += " " + std::to_string(dynamic[i]);
    Log(cb, std::move(text));
  }
  if (g_capturing) { RawCmd c{}; c.op = kSets; c.point = point; c.layout = layout; c.first = first; c.count = std::min(4u, count); c.ndyn = std::min(8u, dynamic_count); std::copy(sets, sets + c.count, c.sets); std::copy(dynamic, dynamic + c.ndyn, c.dyn); Raw(cb, c); }
  g_real.vkCmdBindDescriptorSets(cb, point, layout, first, count, sets, dynamic_count, dynamic);
}
VKAPI_ATTR void VKAPI_CALL HookViewport(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkViewport* v) {
  if (g_logging) Log(cb, "viewport " + F(v->x) + " " + F(v->y) + " " + F(v->width) + " " + F(v->height) + " " + F(v->minDepth) + " " + F(v->maxDepth));
  if (g_capturing) { RawCmd c{}; c.op = kViewport; c.viewport = *v; Raw(cb, c); }
  g_real.vkCmdSetViewport(cb, first, count, v);
}
VKAPI_ATTR void VKAPI_CALL HookScissor(VkCommandBuffer cb, uint32_t first, uint32_t count, const VkRect2D* r) {
  if (g_logging) Log(cb, "scissor " + std::to_string(r->offset.x) + " " + std::to_string(r->offset.y) + " " + std::to_string(r->extent.width) +
              " " + std::to_string(r->extent.height));
  if (g_capturing) { RawCmd c{}; c.op = kScissor; c.rect = *r; Raw(cb, c); }
  g_real.vkCmdSetScissor(cb, first, count, r);
}
VKAPI_ATTR void VKAPI_CALL HookDepthBias(VkCommandBuffer cb, float c_, float clamp, float slope) {
  if (g_logging) Log(cb, "bias " + F(c_) + " " + F(clamp) + " " + F(slope));
  if (g_capturing) { RawCmd c{}; c.op = kBias; c.f[0] = c_, c.f[1] = clamp, c.f[2] = slope; Raw(cb, c); }
  g_real.vkCmdSetDepthBias(cb, c_, clamp, slope);
}
VKAPI_ATTR void VKAPI_CALL HookBlend(VkCommandBuffer cb, const float b[4]) {
  if (g_logging) Log(cb, "blend " + F(b[0]) + " " + F(b[1]) + " " + F(b[2]) + " " + F(b[3]));
  if (g_capturing) { RawCmd c{}; c.op = kBlend; std::copy(b, b + 4, c.f); Raw(cb, c); }
  g_real.vkCmdSetBlendConstants(cb, b);
}
VKAPI_ATTR void VKAPI_CALL HookStencilCompare(VkCommandBuffer cb, VkStencilFaceFlags face, uint32_t v) {
  if (g_logging) Log(cb, "stencil_compare " + std::to_string(face) + " " + std::to_string(v));
  if (g_capturing) { RawCmd c{}; c.op = kStencilCompare; c.u[0] = face, c.u[1] = v; Raw(cb, c); }
  g_real.vkCmdSetStencilCompareMask(cb, face, v);
}
VKAPI_ATTR void VKAPI_CALL HookStencilWrite(VkCommandBuffer cb, VkStencilFaceFlags face, uint32_t v) {
  if (g_logging) Log(cb, "stencil_write " + std::to_string(face) + " " + std::to_string(v));
  if (g_capturing) { RawCmd c{}; c.op = kStencilWrite; c.u[0] = face, c.u[1] = v; Raw(cb, c); }
  g_real.vkCmdSetStencilWriteMask(cb, face, v);
}
VKAPI_ATTR void VKAPI_CALL HookStencilRef(VkCommandBuffer cb, VkStencilFaceFlags face, uint32_t v) {
  if (g_logging) Log(cb, "stencil_ref " + std::to_string(face) + " " + std::to_string(v));
  if (g_capturing) { RawCmd c{}; c.op = kStencilRef; c.u[0] = face, c.u[1] = v; Raw(cb, c); }
  g_real.vkCmdSetStencilReference(cb, face, v);
}
VKAPI_ATTR void VKAPI_CALL HookIndexBuffer(VkCommandBuffer cb, VkBuffer b, VkDeviceSize offset, VkIndexType type) {
  if (g_logging) Log(cb, "indices " + H(b) + " " + std::to_string(offset) + " " + std::to_string(type));
  if (g_capturing) { RawCmd c{}; c.op = kIndexBuffer; c.buffer = b; c.offset = offset; c.type = type; Raw(cb, c); }
  g_real.vkCmdBindIndexBuffer(cb, b, offset, type);
}
VKAPI_ATTR void VKAPI_CALL HookDraw(VkCommandBuffer cb, uint32_t n, uint32_t inst, uint32_t first, uint32_t first_inst) {
  if (g_logging) Log(cb, "draw " + std::to_string(n) + " " + std::to_string(inst) + " " + std::to_string(first) + " " + std::to_string(first_inst));
  if (g_capturing) { RawCmd c{}; c.op = kDraw; c.u[0] = n, c.u[1] = inst, c.u[2] = first, c.u[3] = first_inst; Raw(cb, c); }
  g_real.vkCmdDraw(cb, n, inst, first, first_inst);
}
VKAPI_ATTR void VKAPI_CALL HookDrawIndexed(VkCommandBuffer cb, uint32_t n, uint32_t inst, uint32_t first, int32_t offset,
                                           uint32_t first_inst) {
  if (g_logging) Log(cb, "draw_indexed " + std::to_string(n) + " " + std::to_string(inst) + " " + std::to_string(first) + " " +
              std::to_string(offset) + " " + std::to_string(first_inst));
  if (g_capturing) { RawCmd c{}; c.op = kDrawIndexed; c.u[0] = n, c.u[1] = inst, c.u[2] = first, c.u[3] = first_inst; c.vertex_offset = offset; Raw(cb, c); }
  g_real.vkCmdDrawIndexed(cb, n, inst, first, offset, first_inst);
}
std::atomic<uint32_t> g_begin_rendering{0};
VKAPI_ATTR void VKAPI_CALL HookBeginRendering(VkCommandBuffer cb, const VkRenderingInfo* r) {
  g_begin_rendering.fetch_add(1, std::memory_order_relaxed);
  if (g_logging) {
    std::string text = "begin_rendering " + std::to_string(r->renderArea.extent.width) + "x" +
                       std::to_string(r->renderArea.extent.height) + " views " + std::to_string(r->viewMask);
    for (uint32_t i = 0; i < r->colorAttachmentCount; ++i) {
      text += " c" + H(r->pColorAttachments[i].imageView) + "/" + std::to_string(r->pColorAttachments[i].loadOp);
    }
    if (r->pDepthAttachment) text += " d" + H(r->pDepthAttachment->imageView);
    Log(cb, std::move(text));
  }
  g_real.vkCmdBeginRendering(cb, r);
}
VKAPI_ATTR void VKAPI_CALL HookEndRendering(VkCommandBuffer cb) {
  if (g_logging) Log(cb, "end_rendering");
  g_real.vkCmdEndRendering(cb);
}
VKAPI_ATTR void VKAPI_CALL HookBarrier(VkCommandBuffer cb, const VkDependencyInfo* d) {
  if (g_logging) {
    std::string text = "barrier m" + std::to_string(d->memoryBarrierCount) + " b" + std::to_string(d->bufferMemoryBarrierCount);
    for (uint32_t i = 0; i < d->imageMemoryBarrierCount; ++i) {
      const VkImageMemoryBarrier2& b = d->pImageMemoryBarriers[i];
      text += " i" + H(b.image) + ":" + std::to_string(b.oldLayout) + ">" + std::to_string(b.newLayout);
    }
    Log(cb, std::move(text));
  }
  g_real.vkCmdPipelineBarrier2(cb, d);
}
VKAPI_ATTR void VKAPI_CALL HookExecute(VkCommandBuffer cb, uint32_t count, const VkCommandBuffer* secondaries) {
  if (g_logging) {
    std::lock_guard lock(g_log_mutex);
    ++g_calls;
    g_buffers[cb].push_back({Item::kExecute, {}, std::vector<VkCommandBuffer>(secondaries, secondaries + count)});
  }
  g_real.vkCmdExecuteCommands(cb, count, secondaries);
}
void Splice(VkCommandBuffer cb, std::vector<std::string>& out) {
  auto it = g_buffers.find(cb);
  if (it == g_buffers.end()) return;
  for (const Item& item : it->second) {
    if (item.kind == Item::kText) {
      out.push_back(item.text);
    } else {
      for (VkCommandBuffer s : item.secondaries) Splice(s, out);
    }
  }
}
VKAPI_ATTR VkResult VKAPI_CALL HookSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
  if (g_logging) {
    std::lock_guard lock(g_log_mutex);
    for (uint32_t s = 0; s < count; ++s) {
      for (uint32_t i = 0; i < submits[s].commandBufferCount; ++i) Splice(submits[s].pCommandBuffers[i], g_stream);
    }
  }
  return g_real.vkQueueSubmit(queue, count, submits, fence);
}

void InstallHooks(vk::Device& device) {
  vk::Functions& f = device.mutable_fn_for_tests();
  if (f.vkBeginCommandBuffer == HookBegin) return;  // installed already
  g_real = f;
  f.vkBeginCommandBuffer = HookBegin;
  f.vkCmdBindPipeline = HookBindPipeline;
  f.vkCmdBindDescriptorSets = HookBindSets;
  f.vkCmdSetViewport = HookViewport;
  f.vkCmdSetScissor = HookScissor;
  f.vkCmdSetDepthBias = HookDepthBias;
  f.vkCmdSetBlendConstants = HookBlend;
  f.vkCmdSetStencilCompareMask = HookStencilCompare;
  f.vkCmdSetStencilWriteMask = HookStencilWrite;
  f.vkCmdSetStencilReference = HookStencilRef;
  f.vkCmdBindIndexBuffer = HookIndexBuffer;
  f.vkCmdDraw = HookDraw;
  f.vkCmdDrawIndexed = HookDrawIndexed;
  f.vkCmdBeginRendering = HookBeginRendering;
  f.vkCmdEndRendering = HookEndRendering;
  f.vkCmdPipelineBarrier2 = HookBarrier;
  f.vkCmdExecuteCommands = HookExecute;
  f.vkQueueSubmit = HookSubmit;
}

void UninstallHooks(vk::Device& device) { device.mutable_fn_for_tests() = g_real; }

// The stream reduced to what each draw sees: state commands only update the current state; a draw emits it all.
// Render passes and barriers are kept in order. Handles are numbered by first use, by kind.
std::vector<std::string> Effective(const std::vector<std::string>& stream) {
  std::map<std::string, std::string> state;  // by command name
  std::map<std::string, uint32_t> numbers;
  auto normalize = [&](const std::string& text) {
    std::string out;
    size_t i = 0;
    while (i < text.size()) {
      if (text[i] == '@') {
        size_t j = i + 1;
        while (j < text.size() && std::isdigit(uint8_t(text[j]))) ++j;
        const std::string raw = text.substr(i, j - i);
        auto [it, added] = numbers.try_emplace(raw, uint32_t(numbers.size()));
        out += "#" + std::to_string(it->second);
        i = j;
      } else {
        out += text[i++];
      }
    }
    return out;
  };
  std::vector<std::string> out;
  for (const std::string& raw : stream) {
    const std::string text = normalize(raw);
    const std::string name = text.substr(0, text.find(' '));
    if (name == "draw" || name == "draw_indexed") {
      std::string line = text;
      for (const auto& [key, value] : state) {
        if (name == "draw" && key == "indices") continue;
        line += " | " + value;
      }
      out.push_back(std::move(line));
    } else if (name == "begin_rendering" || name == "end_rendering" || name == "barrier") {
      out.push_back(text);
    } else if (name == "stencil_compare" || name == "stencil_write" || name == "stencil_ref") {
      state[name + text.substr(name.size(), 2)] = text;  // by face
    } else if (name == "sets") {
      // "sets <point> <layout> <first> <set>... / <offsets>": each set index keeps its own set (a set bound once stays
      // bound until replaced); the dynamic offsets go with the bind that gives them.
      std::vector<std::string> words;
      for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find(' ', at), text.size());
        words.push_back(text.substr(at, end - at));
        at = end + 1;
      }
      const uint32_t first = uint32_t(std::stoul(words[3]));
      size_t i = 4;
      for (uint32_t index = first; i < words.size() && words[i] != "/"; ++i, ++index) {
        state["set" + std::to_string(index)] = "set" + std::to_string(index) + " " + words[i];
      }
      state["layout"] = "layout " + words[2];
      if (i + 1 < words.size()) {
        std::string offsets = "offsets";
        for (++i; i < words.size(); ++i) offsets += " " + words[i];
        state["offsets"] = offsets;
      }
    } else {
      state[name] = text;
    }
  }
  return out;
}

uint64_t Hash(const std::vector<std::string>& lines) {
  uint64_t h = 1469598103934665603ull;
  for (const std::string& line : lines) {
    for (char c : line) h = (h ^ uint8_t(c)) * 1099511628211ull;
    h = (h ^ '\n') * 1099511628211ull;
  }
  return h;
}

struct Variant {
  std::unique_ptr<vk::VulkanRenderer> renderer;
  std::unique_ptr<CommandProcessor> cp;
  std::unique_ptr<Scene> scene;
};
Variant MakeVariant(vk::Device& device, uint32_t threads) {
  Variant v;
  v.renderer = std::make_unique<vk::VulkanRenderer>(device, g_memory, kMemory);
  CHECK(v.renderer->Initialize());
  v.renderer->SetRecordThreads(threads);
  v.cp = std::make_unique<CommandProcessor>(g_memory);
  v.cp->SetRenderer(v.renderer.get());
  v.cp->InitializeRingBuffer({}, kRing, 12);
  v.scene = std::make_unique<Scene>(Scene{*v.cp});
  v.scene->Shader(0, t::BuildFetchPositionShader());
  v.scene->Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
  v.scene->Vertices();
  return v;
}

void WriteGeometry() {
  // A quad over the whole target in strip order, and its six list indices (16-bit, swapped 8-in-16).
  const float quad[4][4] = {{-1, -1, 0.5f, 1}, {1, -1, 0.5f, 1}, {-1, 1, 0.5f, 1}, {1, 1, 0.5f, 1}};
  for (uint32_t i = 0; i < 4; ++i) {
    for (uint32_t c = 0; c < 4; ++c) SetBig(kVertices + 16 * i + 4 * c, Bits(quad[i][c]));
  }
  const uint16_t indices[6] = {0, 1, 2, 1, 3, 2};
  for (uint32_t i = 0; i < 6; ++i) {
    const uint16_t big = uint16_t(indices[i] << 8 | indices[i] >> 8);
    std::memcpy(g_memory + kIndices + 2 * i, &big, 2);
  }
}

// The effective stream of the pinned scene (300 draws, seed 1) before any change to recording (Any360 0.1.628), by
// vendor: the constant ring's dynamic offsets follow the device's uniform buffer alignment. Another vendor: only the
// streams of 0, 2 and 4 recording threads are compared.
uint64_t PinnedStream(const vk::Device& device) {
  switch (device.properties().vendorID) {
    case 0x10DE: return 0x635196defeab6c97ull;  // NVIDIA (RTX 5070 Ti)
    case 0x1002: return 0x78cd51fefcb71b33ull;  // AMD (Radeon iGPU)
    default: return 0;
  }
}

int RunChecks(vk::Device& device) {
  InstallHooks(device);
  const vk::SurfaceKey color0{0, kSize, 0, 0};
  const std::vector<Rect> rects = MakeRects(300, 1);
  const std::vector<uint32_t> model = Model(rects);
  std::vector<std::string> reference;
  for (uint32_t threads : {0u, 2u, 4u}) {
    Variant v = MakeVariant(device, threads);
    const float black[4] = {0, 0, 0, 1};
    CHECK(v.renderer->ClearColor(color0, black));
    v.renderer->Flush();
    v.renderer->WaitIdle();
    {
      std::lock_guard lock(g_log_mutex);
      g_stream.clear();
      g_buffers.clear();
      g_calls = 0;
    }
    g_logging = true;
    Frame(*v.scene, rects);
    v.renderer->Flush();
    v.renderer->WaitIdle();
    g_logging = false;
    std::vector<uint8_t> bytes;
    CHECK(v.renderer->ReadBack(color0, kSize, kSize, bytes));
    uint32_t wrong = 0;
    if (bytes.size() == model.size() * 4) {
      for (size_t i = 0; i < model.size(); ++i) {
        uint32_t p;
        std::memcpy(&p, bytes.data() + 4 * i, 4);
        wrong += p != model[i];
      }
    } else {
      wrong = uint32_t(model.size());
    }
    const std::vector<std::string> effective = Effective(g_stream);
    size_t draws = 0;
    for (const std::string& line : effective) draws += line.rfind("draw", 0) == 0;
    std::printf("gfx_submit_tests: %u recording thread(s): %u pixels wrong, %zu draws in the stream, %llu vkCmd calls, "
                "stream hash %016llx\n",
                threads, wrong, draws, (unsigned long long)g_calls, (unsigned long long)Hash(effective));
    CHECK(wrong == 0);
    CHECK(draws == rects.size());
    if (v.renderer->stats().failed) std::printf("gfx_submit_tests: %s\n", v.renderer->last_error().c_str());
    CHECK(v.renderer->stats().failed == 0);
    if (threads == 0) {
      reference = effective;
      if (const uint64_t pinned = PinnedStream(device)) CHECK(Hash(effective) == pinned);
    } else {
      CHECK(effective == reference);
      if (effective != reference) {
        for (size_t i = 0; i < std::min(effective.size(), reference.size()); ++i) {
          if (effective[i] != reference[i]) {
            std::printf("  first difference at %zu:\n  0 threads: %s\n  %u threads: %s\n", i, reference[i].c_str(), threads,
                        effective[i].c_str());
            break;
          }
        }
      }
    }
    if (std::getenv("ANY360_SUBMIT_DUMP")) {
      for (const std::string& line : effective) std::printf("    %s\n", line.c_str());
    }
    // Once warm (every batch of the ring used): the host allocations a frame on the renderer's path.
    for (int i = 0; i < 12; ++i) {
      Frame(*v.scene, rects);
      v.renderer->Flush();
    }
    v.renderer->WaitIdle();
    const auto before = any360::sys::ProcessAllocations();
    const auto before_main = any360::sys::ThreadAllocations();
    for (int i = 0; i < 4; ++i) {
      Frame(*v.scene, rects);
      v.renderer->Flush();
    }
    v.renderer->WaitIdle();
    const auto spent = any360::sys::ProcessAllocations() - before;
    const auto spent_main = any360::sys::ThreadAllocations() - before_main;
    std::printf("gfx_submit_tests: %u recording thread(s): %.1f allocations (%.0f bytes) a frame once warm, %.1f of them "
                "on the thread that draws\n", threads, spent.count / 4.0, spent.bytes / 4.0, spent_main.count / 4.0);
  }
  return 0;
}

// The draw's split for the recording threads (DrawJobCore handed over, its texture handles beside it in the task's
// bindings, at its own index): runs of textured draws (16 solid-colour textures, two sampler states) between runs of
// untextured ones, so the draws' binding indices skip those with none. Each draw fills its scissor rectangle with
// its texture's colour (or its constant colour); the target must equal the CPU model with 0, 2 and 4 threads.
// Memory exports drawn without rasterization between the draws of one pass: with recording threads, each recorded
// before the pass (its prologue) when no draw of the pass reads what it writes, so the pass is not ended for it; an
// export over vertices a draw of the open pass fetched ends the pass first. Three exports of (i, 10, 20, 30) for
// i < 4: two into streams no draw reads, then one into the vertices the third rectangle was drawn from. The target
// equals the CPU model of the rectangles, every stream holds its elements, and the passes begun are 1 with threads
// (the third export ends it), 3 without (each export ends the pass).
void RunMemExportPrologueChecks(vk::Device& device) {
  InstallHooks(device);
  const vk::SurfaceKey color0{0, kSize, 0, 0};
  constexpr uint32_t kStreams[3] = {0x1F0000, 0x1F1000, 0x1F2000}, kWarmUp = 0x1F3000;
  std::vector<uint32_t> words;
  t::VertexFetch position;
  t::PushVertexFetch(words, position);
  t::Alu out_position;
  out_position.vector_mask = 0b1111, out_position.is_export = true;
  out_position.dest = uint32_t(uc::ExportRegister::kVSPosition), out_position.src1 = out_position.src2 = {1, true};
  t::PushAlu(words, out_position);
  const uint32_t xxxx = 0 | 3u << 2 | 2u << 4 | 1u << 6;
  t::Alu address, data;
  address.vector = data.vector = uc::AluVectorOpcode::kMad;
  address.vector_mask = data.vector_mask = 0b1111, address.is_export = data.is_export = true;
  address.dest = uint32_t(uc::ExportRegister::kExportAddress), data.dest = uint32_t(uc::ExportRegister::kExportData0);
  address.src1 = data.src1 = {0, true}, address.src1_swizzle = data.src1_swizzle = xxxx;
  address.src2 = {0, false}, address.src3 = {1, false};
  data.src2 = {3, false}, data.src3 = {4, false};
  t::PushAlu(words, address);
  t::PushAlu(words, data);
  const std::vector<uint32_t> exporter = t::BuildCfShader({t::CfAlloc(uc::AllocType::kVsPosition, 0),
                                                           t::CfExec(uc::ControlFlowOpcode::kExec, 2, 2, 0b0001),
                                                           t::CfAlloc(uc::AllocType::kMemory, 0),
                                                           t::CfExec(uc::ControlFlowOpcode::kExecEnd, 4, 2, 0)},
                                                          words);
  const Rect rects[3] = {{0, 0, kSize, kSize, Rgba(40, 80, 120, 255), false},
                         {16, 16, 96, 96, Rgba(200, 30, 60, 255), false},
                         {128, 128, 240, 200, Rgba(10, 220, 90, 255), false}};
  // Saturated: more vertex ranges read in the pass than it keeps apart (64), the first where the second export writes.
  constexpr uint32_t kSaturated = 0x1E0000, kSaturatedDraws = 70;
  for (const bool saturated : {false, true})
  for (uint32_t threads : {0u, 2u}) {
    const std::vector<uint32_t> model =
        saturated ? Model({rects[0], rects[2], rects[1]}) : Model({rects[0], rects[1], rects[2]});
    const uint32_t streams[3] = {kStreams[0], saturated ? kSaturated : kStreams[1], kStreams[2]};
    // The vertices read where an export writes: the full-target quad, copied there.
    std::memcpy(g_memory + kStreams[2], g_memory + kVertices, 64);
    for (uint32_t i = 0; i < kSaturatedDraws; ++i) std::memcpy(g_memory + kSaturated + 0x100 * i, g_memory + kVertices, 64);
    for (uint32_t i : {0u, 1u}) {
      if (streams[i] != kSaturated) std::memset(g_memory + streams[i], 0xCD, 64);
    }
    Variant v = MakeVariant(device, threads);
    const float black[4] = {0, 0, 0, 1};
    CHECK(v.renderer->ClearColor(color0, black));
    v.renderer->Flush();
    v.renderer->WaitIdle();
    Scene& s = *v.scene;
    auto rect = [&](const Rect& r, uint32_t vertices) {
      s.Put({Type0(0x2081, 2), r.x0 | r.y0 << 16, r.x1 | r.y1 << 16});
      s.Color(r.color);
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, vertices | 3, 2u | 16u << 2});
      s.DrawAuto(kTriangleStrip, 4);
    };
    auto memexport = [&](uint32_t dest) {
      s.Shader(0, exporter);
      s.Put({Type3(pm4::SET_CONSTANT, 21), 0u << 16 | 0, Bits(0), Bits(1), Bits(0), Bits(0),
             1u << 30 | dest >> 2, 0x4B000000u, 0x4B0u << 20 | 7u << 16 | 38u << 8, 0x96u << 23 | 4u,
             0, 0, 0, 0, Bits(1), Bits(0), Bits(0), Bits(0), Bits(0), Bits(10), Bits(20), Bits(30)});
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kVertices | 3, 2u | 16u << 2});
      s.Reg(0x2208, 0);
      s.DrawAuto(1, 4);
      s.Reg(0x2208, 4);
      s.Shader(0, t::BuildFetchPositionShader());
    };
    // A memexport seen first: the passes' reads are tracked from then on.
    s.Defaults();
    memexport(kWarmUp);
    s.Run();
    v.renderer->Flush();
    v.renderer->WaitIdle();
    const vk::RendererStats before = v.renderer->stats();
    g_begin_rendering = 0;
    rect(rects[0], kVertices);
    if (saturated) {
      for (uint32_t i = 0; i < kSaturatedDraws; ++i) rect(rects[2], kSaturated + 0x100 * i);
      memexport(kStreams[0]);
      memexport(kSaturated);
      rect(rects[1], kVertices);
    } else {
      memexport(kStreams[0]);
      rect(rects[1], kVertices);
      memexport(kStreams[1]);
      rect(rects[2], kStreams[2]);
      memexport(kStreams[2]);
    }
    s.Run();
    v.renderer->Flush();
    v.renderer->WaitIdle();
    const uint32_t passes = g_begin_rendering.load();
    const vk::RendererStats after = v.renderer->stats();
    std::vector<uint8_t> bytes;
    CHECK(v.renderer->ReadBack(color0, kSize, kSize, bytes));
    uint32_t wrong = bytes.size() == model.size() * 4 ? 0 : uint32_t(model.size());
    for (size_t i = 0; !wrong && i < model.size(); ++i) {
      uint32_t p;
      std::memcpy(&p, bytes.data() + 4 * i, 4);
      wrong += p != model[i];
    }
    uint32_t streams_ok = 0;
    for (uint32_t k = 0; k < (saturated ? 2u : 3u); ++k) {
      bool ok = true;
      for (uint32_t i = 0; i < 4; ++i) {
        float e[4];
        std::memcpy(e, g_memory + streams[k] + 16 * i, 16);
        ok = ok && e[0] == float(i) && e[1] == 10 && e[2] == 20 && e[3] == 30;
      }
      streams_ok |= uint32_t(ok) << k;
    }
    const uint32_t hoisted = after.memexports_before_pass - before.memexports_before_pass;
    std::printf("gfx_submit_tests: memexports between draws%s, %u recording thread(s): %u before the pass, %u passes, "
                "streams %X, %u pixels wrong\n", saturated ? " (saturated reads)" : "", threads, hoisted, passes,
                streams_ok, wrong);
    CHECK(wrong == 0 && streams_ok == (saturated ? 3u : 7u));
    if (saturated) {
      CHECK(hoisted == (threads ? 1u : 0u) && passes == 2u);
    } else {
      CHECK(hoisted == (threads ? 2u : 0u) && passes == (threads ? 1u : 3u));
    }
    CHECK(after.failed == before.failed);
  }
  UninstallHooks(device);
}

void RunTextureChecks(vk::Device& device) {
  CHECK(vk::VulkanRenderer::DrawJobCoreBytes() <= 256);  // the bytes a draw hands over
  constexpr uint32_t kTextures = 16, kTextureBase = 0x100000, kTextureStride = 0x2000, kQuad = kVertices + 0x400;
  const float v[4][6] = {{-1, -1, 0.5f, 1, 0, 1}, {1, -1, 0.5f, 1, 1, 1}, {-1, 1, 0.5f, 1, 0, 0}, {1, 1, 0.5f, 1, 1, 0}};
  for (uint32_t i = 0; i < 4; ++i) {
    for (uint32_t c = 0; c < 6; ++c) SetBig(kQuad + 24 * i + 4 * c, Bits(v[i][c]));
  }
  uint32_t colors[kTextures];
  for (uint32_t k = 0; k < kTextures; ++k) {
    colors[k] = Rgba(16 * k + 8, 255 - 16 * k, (k * 97) & 0xFF, 255);
    for (uint32_t y = 0; y < 32; ++y) {  // 32x32 linear k_8_8_8_8, rows 256 bytes apart
      for (uint32_t x = 0; x < 32; ++x) SetBig(kTextureBase + k * kTextureStride + y * 256 + x * 4, colors[k]);
    }
  }
  std::vector<Rect> rects = MakeRects(300, 7);
  auto textured = [](size_t i) { return (i % 8) < 5; };  // five textured draws, then three untextured
  for (size_t i = 0; i < rects.size(); ++i) {
    if (textured(i)) rects[i].color = colors[(i * 5) % kTextures];
  }
  const std::vector<uint32_t> model = Model(rects);
  const vk::SurfaceKey color0{0, kSize, 0, 0};
  for (uint32_t threads : {0u, 2u, 4u}) {
    Variant v = MakeVariant(device, threads);
    const float black[4] = {0, 0, 0, 1};
    CHECK(v.renderer->ClearColor(color0, black));
    Scene& s = *v.scene;
    s.Defaults();
    bool was_textured = false;
    for (size_t i = 0; i < rects.size(); ++i) {
      const Rect& r = rects[i];
      if (i == 0 || textured(i) != was_textured) {
        was_textured = textured(i);
        if (was_textured) {
          s.Shader(0, t::BuildTexturedVertexShader());
          s.Shader(1, t::BuildTexturedPixelShader(1));
          s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kQuad | 3, 2u | 24u << 2});
        } else {
          s.Shader(0, t::BuildFetchPositionShader());
          s.Shader(1, t::BuildSingleExportShader(uc::AllocType::kPsColors, uint32_t(uc::ExportRegister::kPSColor0), {0, false}));
          s.Vertices();
        }
      }
      s.Put({Type0(0x2081, 2), r.x0 | r.y0 << 16, r.x1 | r.y1 << 16});
      if (was_textured) {
        // Fetch constant 1: the draw's texture; clamped or wrapped by turns (two samplers).
        const uint32_t clamp = (i / 3) & 1 ? 2u : 0u;
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | clamp << 10 | clamp << 13 | 1u << 22,
               6u | 2u << 6 | (kTextureBase + uint32_t((i * 5) % kTextures) * kTextureStride), 31u | 31u << 13,
               0x688u << 1, 0, 1u << 9});
      } else {
        s.Color(r.color);
      }
      s.DrawAuto(kTriangleStrip, 4);
      if (i % 40 == 39) s.Run();
    }
    s.Run();
    v.renderer->Flush();
    v.renderer->WaitIdle();
    std::vector<uint8_t> bytes;
    CHECK(v.renderer->ReadBack(color0, kSize, kSize, bytes));
    uint32_t wrong = 0;
    if (bytes.size() == model.size() * 4) {
      for (size_t i = 0; i < model.size(); ++i) {
        uint32_t p;
        std::memcpy(&p, bytes.data() + 4 * i, 4);
        wrong += p != model[i];
      }
    } else {
      wrong = uint32_t(model.size());
    }
    std::printf("gfx_submit_tests: textured draws, %u recording thread(s): %u pixels wrong (%s)\n", threads, wrong,
                v.renderer->last_error().c_str());
    CHECK(wrong == 0);
    CHECK(v.renderer->stats().failed == 0);
  }
}

// Texture sets the recording threads keep across batches: cycles of textured draws over new contents of the same 16
// texture addresses, every texture evicted after its cycle (its views freed once that batch has run, so the driver
// may give their handles to a later cycle's views). Each cycle's target must equal the CPU model with 0, 2 and 4
// recording threads, and with 2 threads keeping at most 16 sets (dropped within a batch); the threads drop their kept
// sets after each eviction.
void RunKeptSetChecks(vk::Device& device) {
  constexpr uint32_t kTextures = 16, kTextureBase = 0x100000, kTextureStride = 0x2000, kQuad = kVertices + 0x400;
  constexpr uint32_t kCycles = 12, kDraws = 120;
  const float v[4][6] = {{-1, -1, 0.5f, 1, 0, 1}, {1, -1, 0.5f, 1, 1, 1}, {-1, 1, 0.5f, 1, 0, 0}, {1, 1, 0.5f, 1, 1, 0}};
  for (uint32_t i = 0; i < 4; ++i) {
    for (uint32_t c = 0; c < 6; ++c) SetBig(kQuad + 24 * i + 4 * c, Bits(v[i][c]));
  }
  const vk::SurfaceKey color0{0, kSize, 0, 0};
  struct Case {
    uint32_t threads, kept;
  };
  for (const Case c : {Case{0, 8192}, Case{2, 8192}, Case{4, 8192}, Case{2, 16}}) {
    Variant var = MakeVariant(device, c.threads);
    var.renderer->SetKeptTextureSets(c.kept);
    Scene& s = *var.scene;
    uint32_t wrong = 0;
    for (uint32_t cycle = 0; cycle < kCycles; ++cycle) {
      uint32_t colors[kTextures];
      for (uint32_t k = 0; k < kTextures; ++k) {
        colors[k] = Rgba((16 * k + 40 * cycle + 8) & 0xFF, (255 - 16 * k + 23 * cycle) & 0xFF, (k * 97 + cycle * 31) & 0xFF, 255);
        for (uint32_t y = 0; y < 32; ++y) {  // 32x32 linear k_8_8_8_8, rows 256 bytes apart
          for (uint32_t x = 0; x < 32; ++x) SetBig(kTextureBase + k * kTextureStride + y * 256 + x * 4, colors[k]);
        }
      }
      std::vector<Rect> rects = MakeRects(kDraws, 11 + cycle);
      for (size_t i = 0; i < rects.size(); ++i) rects[i].color = colors[(i * 5 + cycle) % kTextures];
      const std::vector<uint32_t> model = Model(rects);
      const float black[4] = {0, 0, 0, 1};
      CHECK(var.renderer->ClearColor(color0, black));
      s.Defaults();
      s.Shader(0, t::BuildTexturedVertexShader());
      s.Shader(1, t::BuildTexturedPixelShader(1));
      s.Put({Type3(pm4::SET_CONSTANT, 3), 1u << 16 | 0, kQuad | 3, 2u | 24u << 2});
      for (size_t i = 0; i < rects.size(); ++i) {
        const Rect& r = rects[i];
        s.Put({Type0(0x2081, 2), r.x0 | r.y0 << 16, r.x1 | r.y1 << 16});
        const uint32_t clamp = (i / 3) & 1 ? 2u : 0u;
        s.Put({Type3(pm4::SET_CONSTANT, 7), 1u << 16 | 6, 2u | clamp << 10 | clamp << 13 | 1u << 22,
               6u | 2u << 6 | (kTextureBase + uint32_t((i * 5 + cycle) % kTextures) * kTextureStride), 31u | 31u << 13,
               0x688u << 1, 0, 1u << 9});
        s.DrawAuto(kTriangleStrip, 4);
        if (i % 40 == 39) s.Run(), var.renderer->Flush();
      }
      s.Run();
      var.renderer->Flush();
      var.renderer->WaitIdle();
      std::vector<uint8_t> bytes;
      CHECK(var.renderer->ReadBack(color0, kSize, kSize, bytes));
      if (bytes.size() == model.size() * 4) {
        for (size_t i = 0; i < model.size(); ++i) {
          uint32_t p;
          std::memcpy(&p, bytes.data() + 4 * i, 4);
          wrong += p != model[i];
        }
      } else {
        wrong += uint32_t(model.size());
      }
      var.renderer->texture_cache()->NewFrame();
      var.renderer->EvictTextures(0);
    }
    const vk::RendererStats& st = var.renderer->stats();
    std::printf("gfx_submit_tests: kept texture sets, %u recording thread(s), %u kept at most: %u cycles, %u pixels wrong "
                "(%s); %llu sets looked up, %llu made, %llu flushes\n",
                c.threads, c.kept, kCycles, wrong, var.renderer->last_error().c_str(), (unsigned long long)st.texture_sets,
                (unsigned long long)st.texture_sets_made, (unsigned long long)st.texture_set_flushes);
    CHECK(wrong == 0);
    CHECK(st.failed == 0);
    CHECK(st.texture_sets == uint64_t(kCycles) * kDraws);
    if (c.threads) CHECK(st.texture_set_flushes >= kCycles - 1);
    if (c.kept < 32) CHECK(st.texture_set_flushes > 2 * kCycles);
  }
}

double NowNs() { return double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }

// Records the captured secondaries again into fresh command buffers of a pool of this thread (never submitted):
// the best of 7 rounds, ns in all for the frame.
double ReplayRaw(vk::Device& device, uint64_t& calls, uint64_t& draws) {
  const vk::Functions& f = device.fn();
  VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
  pool_info.queueFamilyIndex = device.queue_family();
  VkCommandPool pool = VK_NULL_HANDLE;
  f.vkCreateCommandPool(device.device(), &pool_info, nullptr, &pool);
  std::vector<VkCommandBuffer> cbs(g_raw.size());
  VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  alloc.commandPool = pool;
  alloc.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
  alloc.commandBufferCount = uint32_t(cbs.size());
  if (!cbs.empty()) f.vkAllocateCommandBuffers(device.device(), &alloc, cbs.data());
  std::vector<const RawSecondary*> raws;
  for (const RawSecondary& raw : g_raw) raws.push_back(&raw);
  calls = 0;
  for (const RawSecondary* raw : raws) calls += raw->cmds.size() + 2;
  draws = 0;
  for (const RawSecondary* raw : raws) {
    for (const RawCmd& c : raw->cmds) draws += c.op == kDraw || c.op == kDrawIndexed;
  }
  double best = 1e30;
  for (int round = 0; round < 7; ++round) {
    f.vkResetCommandPool(device.device(), pool, 0);
    const double t0 = NowNs();
    for (size_t k = 0; k < raws.size(); ++k) {
      const RawSecondary& raw = *raws[k];
      const VkCommandBuffer cb = cbs[k];
      VkCommandBufferInheritanceRenderingInfo rendering{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO};
      rendering.colorAttachmentCount = raw.color_count;
      rendering.pColorAttachmentFormats = raw.formats;
      rendering.depthAttachmentFormat = raw.depth;
      rendering.stencilAttachmentFormat = raw.stencil;
      rendering.rasterizationSamples = raw.samples;
      rendering.viewMask = raw.view_mask;
      VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, &rendering};
      VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      begin.flags = raw.flags;
      begin.pInheritanceInfo = &inheritance;
      f.vkBeginCommandBuffer(cb, &begin);
      for (const RawCmd& c : raw.cmds) {
        switch (c.op) {
          case kPipeline: f.vkCmdBindPipeline(cb, c.point, c.pipeline); break;
          case kSets: f.vkCmdBindDescriptorSets(cb, c.point, c.layout, c.first, c.count, c.sets, c.ndyn, c.dyn); break;
          case kViewport: f.vkCmdSetViewport(cb, 0, 1, &c.viewport); break;
          case kScissor: f.vkCmdSetScissor(cb, 0, 1, &c.rect); break;
          case kBias: f.vkCmdSetDepthBias(cb, c.f[0], c.f[1], c.f[2]); break;
          case kBlend: f.vkCmdSetBlendConstants(cb, c.f); break;
          case kStencilCompare: f.vkCmdSetStencilCompareMask(cb, c.u[0], c.u[1]); break;
          case kStencilWrite: f.vkCmdSetStencilWriteMask(cb, c.u[0], c.u[1]); break;
          case kStencilRef: f.vkCmdSetStencilReference(cb, c.u[0], c.u[1]); break;
          case kIndexBuffer: f.vkCmdBindIndexBuffer(cb, c.buffer, c.offset, c.type); break;
          case kDraw: f.vkCmdDraw(cb, c.u[0], c.u[1], c.u[2], c.u[3]); break;
          case kDrawIndexed: f.vkCmdDrawIndexed(cb, c.u[0], c.u[1], c.u[2], c.vertex_offset, c.u[3]); break;
        }
      }
      f.vkEndCommandBuffer(cb);
    }
    best = std::min(best, NowNs() - t0);
  }
  f.vkDestroyCommandPool(device.device(), pool, nullptr);
  return best;
}

void RunBench(vk::Device& device, uint32_t frames) {
  const std::vector<Rect> rects = MakeRects(2500, 7);
  for (bool diag : {true, false}) {
    g_diagnostics.store(diag);
    for (uint32_t threads : {0u, 2u, 4u}) {
      Variant v = MakeVariant(device, threads);
      for (int i = 0; i < 20; ++i) Frame(*v.scene, rects), v.renderer->Flush();  // warm: pipelines, rings
      v.renderer->WaitIdle();
      const vk::RendererStats a = v.renderer->stats();
      const auto alloc_before = any360::sys::ProcessAllocations();
      const double t0 = NowNs();
      for (uint32_t i = 0; i < frames; ++i) Frame(*v.scene, rects), v.renderer->Flush();
      v.renderer->WaitIdle();
      const double wall = (NowNs() - t0) / frames;
      const vk::RendererStats& b = v.renderer->stats();
      const auto spent = any360::sys::ProcessAllocations() - alloc_before;
      const double draws = double(b.draws - a.draws), n = frames;
      if (diag) {
        std::printf("gfx_submit_tests --bench: %u thread(s), %.0f draws a frame: hand-off %.1f ns a draw (%.4f ms a frame); "
                    "flush %.4f ms (fence wait %.4f, upload %.4f, end rendering %.4f, pools reset %.4f); submit thread %.4f ms (record wait %.4f, vkQueueSubmit %.4f "
                    "x %.1f); recording threads %.1f ns a draw (%.4f ms, %.1f tasks); draws %.1f ns a draw; %.1f allocations "
                    "(%.0f bytes) a frame; frame %.3f ms\n",
                    threads, draws / n, ((b.ns_submit - b.ns_flush) - (a.ns_submit - a.ns_flush)) / draws, ((b.ns_submit - b.ns_flush) - (a.ns_submit - a.ns_flush)) / n / 1e6,
                    (b.ns_flush - a.ns_flush) / n / 1e6, (b.ns_flush_wait - a.ns_flush_wait) / n / 1e6,
                    (b.ns_flush_upload - a.ns_flush_upload) / n / 1e6, (b.ns_flush_end_rendering - a.ns_flush_end_rendering) / n / 1e6,
                    (b.ns_flush_reset - a.ns_flush_reset) / n / 1e6, (b.ns_submit_thread - a.ns_submit_thread) / n / 1e6,
                    (b.ns_submit_record_wait - a.ns_submit_record_wait) / n / 1e6, (b.ns_queue_submit - a.ns_queue_submit) / n / 1e6,
                    double(b.queue_submits - a.queue_submits) / n, (b.ns_record_threads - a.ns_record_threads) / draws,
                    (b.ns_record_threads - a.ns_record_threads) / n / 1e6, double(b.record_tasks - a.record_tasks) / n,
                    (b.ns_draws - a.ns_draws) / draws, spent.count / n, spent.bytes / n, wall / 1e6);
        if (threads) {
          // The same frame captured raw and recorded again: the driver's floor for this stream.
          v.renderer->WaitIdle();
          InstallHooks(device);
          {
            std::lock_guard lock(g_log_mutex);
            g_raw.clear();
            g_raw_open.clear();
          }
          g_capturing = true;
          Frame(*v.scene, rects);
          v.renderer->Flush();
          v.renderer->WaitIdle();
          g_capturing = false;
          UninstallHooks(device);
          uint64_t calls = 0, raw_draws = 0;
          const double floor_ns = ReplayRaw(device, calls, raw_draws);
          const double per = double(std::max<uint64_t>(1, raw_draws));
          std::printf("gfx_submit_tests --bench floor: the frame's %zu secondary command buffers (%llu draws) recorded again "
                      "from the raw calls (%llu calls, %.1f a draw): %.1f ns a draw (%.4f ms a frame) on one thread\n",
                      g_raw.size(), (unsigned long long)raw_draws, (unsigned long long)calls, double(calls) / per,
                      floor_ns / per, floor_ns / 1e6);
        }
      } else {
        std::printf("gfx_submit_tests --bench: %u thread(s), diagnostics off: frame %.3f ms (%.1f ns a draw, command "
                    "processor included); %.1f allocations a frame\n",
                    threads, wall / 1e6, wall / std::max(1.0, draws / n), spent.count / n);
      }
    }
  }
  g_diagnostics.store(true);

  // The driver's floor: state calls into a primary command buffer (valid outside a render pass), and an empty submit.
  const vk::Functions& f = device.fn();
  VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pool_info.queueFamilyIndex = device.queue_family();
  VkCommandPool pool = VK_NULL_HANDLE;
  f.vkCreateCommandPool(device.device(), &pool_info, nullptr, &pool);
  VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  alloc.commandPool = pool;
  alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  alloc.commandBufferCount = 1;
  VkCommandBuffer cb = VK_NULL_HANDLE;
  f.vkAllocateCommandBuffers(device.device(), &alloc, &cb);
  const uint32_t kCalls = 10000;
  auto time_calls = [&](const char* name, auto&& call) {
    double best = 1e30;
    for (int round = 0; round < 7; ++round) {
      f.vkResetCommandBuffer(cb, 0);
      VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      f.vkBeginCommandBuffer(cb, &begin);
      const double t0 = NowNs();
      for (uint32_t i = 0; i < kCalls; ++i) call(i);
      best = std::min(best, (NowNs() - t0) / kCalls);
      f.vkEndCommandBuffer(cb);
    }
    std::printf("gfx_submit_tests --bench floor: %s %.1f ns a call\n", name, best);
    return best;
  };
  time_calls("vkCmdSetViewport", [&](uint32_t i) {
    const VkViewport vp{0, 0, float(64 + (i & 63)), 64, 0, 1};
    f.vkCmdSetViewport(cb, 0, 1, &vp);
  });
  time_calls("vkCmdSetScissor", [&](uint32_t i) {
    const VkRect2D r{{int32_t(i & 63), 0}, {64, 64}};
    f.vkCmdSetScissor(cb, 0, 1, &r);
  });
  time_calls("vkCmdSetBlendConstants", [&](uint32_t i) {
    const float c[4] = {float(i & 255) / 255.0f, 0.25f, 0.5f, 1};
    f.vkCmdSetBlendConstants(cb, c);
  });
  time_calls("vkCmdSetStencilReference", [&](uint32_t i) { f.vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_BIT, i & 255); });
  {
    // A secondary command buffer's fixed cost: begun with the render pass's formats inherited and ended, empty
    // (its pool reset once per 64, as the recording threads' pools are reset per batch); and vkCmdExecuteCommands of
    // one inside a render pass of a primary is not recordable without attachments, so it is left to the frame's
    // numbers.
    VkCommandPoolCreateInfo secondary_pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    secondary_pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    secondary_pool_info.queueFamilyIndex = device.queue_family();
    VkCommandPool secondary_pool = VK_NULL_HANDLE;
    f.vkCreateCommandPool(device.device(), &secondary_pool_info, nullptr, &secondary_pool);
    std::vector<VkCommandBuffer> secondaries(64);
    VkCommandBufferAllocateInfo secondary_alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    secondary_alloc.commandPool = secondary_pool;
    secondary_alloc.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
    secondary_alloc.commandBufferCount = 64;
    f.vkAllocateCommandBuffers(device.device(), &secondary_alloc, secondaries.data());
    const VkFormat formats[4] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED};
    double best = 1e30;
    for (int round = 0; round < 50; ++round) {
      f.vkResetCommandPool(device.device(), secondary_pool, 0);
      const double t0 = NowNs();
      for (VkCommandBuffer secondary : secondaries) {
        VkCommandBufferInheritanceRenderingInfo rendering{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO};
        rendering.colorAttachmentCount = 4;
        rendering.pColorAttachmentFormats = formats;
        rendering.depthAttachmentFormat = VK_FORMAT_D24_UNORM_S8_UINT;
        rendering.stencilAttachmentFormat = VK_FORMAT_D24_UNORM_S8_UINT;
        rendering.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, &rendering};
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
        begin.pInheritanceInfo = &inheritance;
        f.vkBeginCommandBuffer(secondary, &begin);
        f.vkEndCommandBuffer(secondary);
      }
      best = std::min(best, (NowNs() - t0) / 64);
    }
    std::printf("gfx_submit_tests --bench floor: empty secondary command buffer begun and ended %.1f ns\n", best);
    // A primary's: reset, begun and ended, empty.
    best = 1e30;
    for (int round = 0; round < 200; ++round) {
      const double t0 = NowNs();
      f.vkResetCommandBuffer(cb, 0);
      VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      f.vkBeginCommandBuffer(cb, &begin);
      f.vkEndCommandBuffer(cb);
      best = std::min(best, NowNs() - t0);
    }
    std::printf("gfx_submit_tests --bench floor: empty primary command buffer reset, begun and ended %.1f ns\n", best);
    f.vkDestroyCommandPool(device.device(), secondary_pool, nullptr);
  }
  {
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence = VK_NULL_HANDLE;
    f.vkCreateFence(device.device(), &fence_info, nullptr, &fence);
    // Empty primaries (ended with nothing in them), submitted 0, 1, 4 and 16 at a time.
    std::vector<VkCommandBuffer> primaries(16);
    VkCommandBufferAllocateInfo primary_alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    primary_alloc.commandPool = pool;
    primary_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    primary_alloc.commandBufferCount = 16;
    f.vkAllocateCommandBuffers(device.device(), &primary_alloc, primaries.data());
    for (uint32_t count : {0u, 1u, 4u, 16u}) {
      double best = 1e30, total = 0;
      const int kSubmits = 300;
      for (int i = 0; i < kSubmits; ++i) {
        for (uint32_t k = 0; k < count; ++k) {
          VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
          begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
          f.vkBeginCommandBuffer(primaries[k], &begin);
          f.vkEndCommandBuffer(primaries[k]);
        }
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = count;
        submit.pCommandBuffers = primaries.data();
        const double t0 = NowNs();
        f.vkQueueSubmit(device.queue(), 1, &submit, fence);
        const double spent = NowNs() - t0;
        best = std::min(best, spent), total += spent;
        f.vkWaitForFences(device.device(), 1, &fence, VK_TRUE, UINT64_MAX);
        f.vkResetFences(device.device(), 1, &fence);
      }
      std::printf("gfx_submit_tests --bench floor: vkQueueSubmit of %u empty command buffer(s) with a fence %.1f ns best, "
                  "%.1f ns mean\n", count, best, total / kSubmits);
    }
    f.vkDestroyFence(device.device(), fence, nullptr);
  }
  f.vkDestroyCommandPool(device.device(), pool, nullptr);
  {
    // The hand-off's bytes: a draw's job zeroed, filled and copied into the task's list, as the renderer does, over a
    // frame of 2500 draws (the list reused): bytes over the cache's bandwidth.
    const size_t bytes = vk::VulkanRenderer::DrawJobBytes();
    std::vector<uint8_t> job(bytes), list(bytes * 2500);
    double best = 1e30;
    for (int round = 0; round < 50; ++round) {
      const double t0 = NowNs();
      for (uint32_t i = 0; i < 2500; ++i) {
        std::memset(job.data(), 0, bytes);
        job[i % bytes] = uint8_t(i);
        std::memcpy(list.data() + size_t(i) * bytes, job.data(), bytes);
      }
      best = std::min(best, (NowNs() - t0) / 2500);
      if (list[size_t(round) % list.size()] == 0xFE) std::printf(" ");
    }
    std::printf("gfx_submit_tests --bench floor: DrawJob %zu bytes (%zu handed to the recording threads); zeroed and copied "
                "into the list %.1f ns a draw\n", bytes, vk::VulkanRenderer::DrawJobCoreBytes(), best);
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  bool bench = false;
  uint32_t frames = 300;
  vk::DeviceOptions options;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--bench")) bench = true;
    else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = uint32_t(std::atoi(argv[++i]));
    else options.prefer = argv[i];
  }
  vk::Device device;
  if (!device.Create(options)) {
    std::printf("gfx_submit_tests: skipped (%s)\n", device.error().c_str());
    return 0;
  }
  std::printf("gfx_submit_tests: %s\n", device.properties().deviceName);
  WriteGeometry();
  if (bench) {
    RunBench(device, frames);
  } else {
    RunChecks(device);
    RunTextureChecks(device);
    RunKeptSetChecks(device);
    RunMemExportPrologueChecks(device);
  }
  if (g_failures) {
    std::printf("gfx_submit_tests: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("gfx_submit_tests: passed\n");
  return 0;
}
