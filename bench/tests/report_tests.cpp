// The bench without a GPU: the switches (--set), the report's JSON pieces, the bands of each frame size, the command
// stream of a 1920x1080 frame, and the units UnitCounter reads from draws and resolves.
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "any360/gfx/registers.h"
#include "city.h"
#include "json_text.h"
#include "switches.h"
#include "ucode_encode.h"
#include "unit_counts.h"

using namespace any360;
using namespace any360::bench;

namespace {

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

void TestSwitches() {
  Switches s;
  std::string error;
  for (const Switch& w : Switches::All()) CHECK(s.values().at(w.name) == w.bench_value);
  CHECK(s.Set("sys_spin_pacing=1", error) && s.values().at("sys_spin_pacing") == 1);
  CHECK(s.Set("sys_spin_pacing=false", error) && s.values().at("sys_spin_pacing") == 0);
  CHECK(s.Set("sys_wait_look_ms=16", error) && s.values().at("sys_wait_look_ms") == 16);
  for (const char* bad : {"sys_none=1", "sys_spin_pacing", "sys_spin_pacing=", "sys_spin_pacing=2", "sys_wait_look_ms=0",
                          "sys_wait_look_ms=4x", "=1", ""}) {
    error.clear();
    CHECK(!s.Set(bad, error) && !error.empty());
  }
  s.AsTitles();
  for (const Switch& w : Switches::All()) CHECK(s.values().at(w.name) == w.title_value);
}

void TestJson() {
  CHECK(JsonString("a\"b\\c\n") == "\"a\\\"b\\\\c\\u000a\"");
  CHECK(JsonMap(std::map<std::string, int>{{"a", 1}, {"b", 2}}) == "{\"a\": 1, \"b\": 2}");
  CHECK(JsonMap(std::map<std::string, std::string>{{"a", "x"}}) == "{\"a\": \"x\"}");
  const std::string calls = JsonCalls({{"NtClose", 2, 30, 4, 1}}, 7);
  CHECK(calls == "{\"frames\": 7, \"calls\": [\n    {\"name\": \"NtClose\", \"count\": 2, \"ns\": 30, \"bytes\": 4, \"allocations\": 1}]}");
  CHECK(JsonCalls({}, 0) == "{\"frames\": 0, \"calls\": []}");
}

CityOptions Sized(uint32_t width, uint32_t height, uint32_t samples = 1) {
  CityOptions o;
  o.width = width, o.height = height, o.samples = samples;
  return o;
}

void TestBands() {
  CHECK(City(Sized(1280, 720)).Bands() == 1);
  CHECK(City(Sized(1280, 720)).FrontBytes() == 1280 * 720 * 4);
  CHECK(City(Sized(1280, 720, 2)).Bands() == 2);
  CHECK(City(Sized(1280, 720, 4)).Bands() == 3);
  CHECK(City(Sized(1920, 1080)).Bands() == 2);
  CHECK(City(Sized(1920, 1080)).FrontBytes() == 1920 * 1088 * 4);
  constexpr uint32_t kSizes[][2] = {{640, 360}, {960, 544}, {1600, 720}, {1920, 1080}, {2560, 1440}};
  for (const auto& [width, height] : kSizes) {
    const City city(Sized(width, height));
    CHECK(City::Fits(city.options()) && city.Bands() <= kMaxBands);
    uint32_t next = 0;
    for (uint32_t k = 0; k < city.Bands(); ++k) {
      uint32_t top = 0, rows = 0;
      city.Band(k, top, rows);
      CHECK(top == next && rows > 0 && top % 32 == 0);
      CHECK((width + 79) / 80 * ((rows + 15) / 16) * 2 <= 1920);  // colour and depth, below the minimap's tiles
      next = top + rows;
    }
    CHECK(next == height);
  }
  CHECK(!City::Fits(Sized(1920, 1080, 2)));
  CHECK(!City::Fits(Sized(1930, 1080)) && !City::Fits(Sized(1952, 1080)));
  CityOptions gpu = Sized(1920, 1080);
  gpu.gpu = true;
  CHECK(!City::Fits(gpu));
}

uint32_t Word(const std::vector<uint8_t>& bytes, size_t at) {
  uint32_t v;
  std::memcpy(&v, bytes.data() + 4 * at, 4);
  return std::byteswap(v);
}

// The frame's packets: each band selected and resolved once, no occlusion query, the object draws predicated.
void TestFrame() {
  const CityOptions options = [] {
    CityOptions o = Sized(1920, 1080);
    o.objects = 64;
    return o;
  }();
  const City city(options);
  std::vector<uint8_t> memory(16u << 20);
  CityMemory m;
  m.physical = memory.data();
  uint32_t at = 0x10000;
  auto take = [&](uint32_t bytes) {
    const uint32_t base = at;
    at += (bytes + 0xFFFF) & ~0xFFFFu;
    return base;
  };
  m.geometry = take(GeometryBytes()), m.rects = take(0x1000), m.minimap = take(kMinimapSize * kMinimapSize * 4);
  for (uint32_t i = 0; i < kTextureCount; ++i) m.textures[i] = take(TextureBytes(i));
  m.front = take(city.FrontBytes());
  CHECK(at <= memory.size());
  city.Build(m);
  std::vector<ObjectSlot> slots(options.objects);
  city.Animate(3, 0, options.objects, slots.data());
  std::vector<uint8_t> stream(4 * size_t(city.MaxFrameDwords()));
  const uint32_t dwords = city.WriteFrame(3, m, slots.data(), stream.data());
  CHECK(dwords > 0 && dwords <= city.MaxFrameDwords());
  uint32_t selects = 0, queries = 0, predicated = 0, resolves = 0;
  uint32_t offset = 0;
  while (offset < dwords) {
    const uint32_t header = Word(stream, offset), count = ((header >> 16) & 0x3FFF) + 1, opcode = header >> 8 & 0x7F;
    if (header >> 30 == 3) {
      selects += opcode == gfx::pm4::SET_BIN_SELECT;
      queries += opcode == gfx::pm4::EVENT_WRITE_ZPD;
      predicated += opcode == gfx::pm4::DRAW_INDX && (header & 1);
    } else {
      resolves += (header & 0x7FFF) == 0x2318;
    }
    offset += 1 + count;
  }
  CHECK(offset == dwords);
  CHECK(selects == city.Bands() + 1 && queries == 0 && resolves == city.Bands() + 1);
  CHECK(predicated >= 3 * city.Bands());
}

struct Target : gfx::Renderer {
  uint32_t draws = 0, copies = 0, swaps = 0, queries = 0;
  void Draw(const gfx::DrawCall&) override { ++draws; }
  void Copy(const uint32_t*) override { ++copies; }
  void Swap(uint32_t, uint32_t, uint32_t, const uint32_t*) override { ++swaps; }
  bool CountsSamples() const override { return true; }
  void OcclusionQuery(bool, uint32_t) override { ++queries; }
};

void TestUnitCounts() {
  Target target;
  UnitCounter counter(target);
  std::vector<uint32_t> r(gfx::reg::kRegisterCount);
  gfx::Shader vertex, pixel;
  vertex.microcode = gfx::test::BuildTexturedVertexShader(), vertex.hash = 1;
  pixel.type = 1, pixel.microcode = gfx::test::BuildTexturedPixelShader(1), pixel.hash = 2;
  gfx::DrawCall draw;
  draw.primitive_type = 4, draw.index_count = 3, draw.source = gfx::DrawSource::kDma, draw.edram_mode = 4;
  draw.vertex_shader = &vertex, draw.pixel_shader = &pixel, draw.registers = r.data();
  r[0x2000] = 1280, r[0x200F] = r[0x2082] = 720u << 16 | 1280;
  r[0x2001] = 2u << 16;                       // k_2_10_10_10
  r[0x2104] = 0xF, r[0x2201] = 0x00010001;    // every component, one and zero
  r[0x2200] = 1u << 1 | 1u << 2 | 3u << 4;    // depth test (less or equal) and write
  r[0x4806] = 2u | 1u << 31;                  // texture fetch constant 1: tiled
  r[0x4807] = 18;                             // k_DXT1
  r[0x480B] = 1u << 9;                        // 2D
  counter.Draw(draw);
  UnitCounts counts = counter.Take();
  auto count = [&](const char* unit) {
    const auto it = counts.find(unit);
    return it == counts.end() ? uint64_t(0) : it->second;
  };
  CHECK(target.draws == 1 && counter.CountsSamples());
  for (const char* unit : {"primitive types#4", "texture formats#18", "render target formats#2", "render target formats:kD24S8",
                           "render features:depth test", "render features:depth write", "render features:textures (2D)",
                           "render features:texture tiling (untile)", "render features:index buffers (DMA)",
                           "render features:vertex fetch (shared memory)", "render features:interpolators",
                           "shader fetch#0", "shader fetch#1", "shader control flow#12"}) {
    if (!count(unit)) std::printf("not counted: %s\n", unit);
    CHECK(count(unit) > 0);
  }
  for (const char* unit : {"render features:blending", "render features:alpha test", "render features:stencil front",
                           "render features:window scissor", "render features:screen scissor", "render features:mip maps",
                           "render features:multiple render targets", "render features:MSAA 4x", "render features:vertex textures",
                           "render features:cube textures", "render features:tessellation", "primitive types#8"}) {
    if (count(unit)) std::printf("counted: %s\n", unit);
    CHECK(count(unit) == 0);
  }
  r[0x2201] = 0x07060706;                     // source alpha, one minus source alpha
  r[0x2202] = 1u << 3 | 4, r[0x2000] = 1280 | 2u << 16, r[0x2200] = 7u << 4 | 1u << 1;
  draw.primitive_type = 6, draw.source = gfx::DrawSource::kAuto;
  counter.Draw(draw);
  r[0x2318] = 4u | 1u << 9;                   // depth, cleared after
  counter.Copy(r.data());
  counter.Swap(0, 1280, 720, r.data());
  counter.OcclusionQuery(false, 0), counter.OcclusionQuery(true, 0);
  counts = counter.Take();
  CHECK(target.copies == 1 && target.swaps == 1 && target.queries == 2);
  CHECK(count("render features:blending") == 1 && count("render features:alpha test") == 1);
  CHECK(count("render features:MSAA 4x") == 1 && count("render features:depth test") == 1);
  CHECK(count("render features:auto indices") == 1 && count("primitive types#6") == 1);
  CHECK(count("render features:resolve depth") == 1 && count("render features:resolve with clear") == 1);
  CHECK(count("render features:resolve colour") == 0 && count("render features:swap / present") == 1);
  CHECK(count("render features:occlusion queries") == 1);
  for (const auto& [unit, n] : counts) {
    const std::string family = unit.substr(0, unit.find_first_of("#:"));
    const auto& families = CountedFamilies();
    CHECK(n > 0 && std::find(families.begin(), families.end(), family) != families.end());
  }
}

}  // namespace

int main() {
  TestSwitches();
  TestJson();
  TestBands();
  TestFrame();
  TestUnitCounts();
  std::printf("bench_report_tests: %d failures\n", g_failures);
  return g_failures ? 1 : 0;
}
