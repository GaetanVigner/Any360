#include <algorithm>
#include "any360/host/d3d_draw.h"

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(any360_d3d_native_draws, true, "GPU",
                    "Any360: the D3D runtime's draw flushes run natively (docs/D3D.md, D2); off: the runtime's own code");
REXCVAR_DEFINE_BOOL(any360_d3d_records, true, "GPU",
                    "Any360: native draws write Any360's draw record instead of DRAW_INDX (any360/xdk/d3d_records.h)");

REXCVAR_DEFINE_BOOL(any360_direct_submit, true, "GPU",
                    "Any360: the title's kicks go to the command processor directly, not through the ring (docs/D3D.md, D6)");

REXCVAR_DEFINE_BOOL(any360_native_segments, true, "GPU",
                    "Any360: the kick's segments (their end packets, submit, chaining, the next one opened) native "
                    "(docs/D3D.md, D6)");

REXCVAR_DEFINE_BOOL(any360_d3d_check_tile_lists, false, "GPU",
                    "Any360: the tiled recording's +12960 list walked as the tile ops walk it, once ended and at each "
                    "interrupt; the first broken walk logged (a diagnostic)");

REXCVAR_DEFINE_BOOL(any360_native_tiling, true, "GPU",
                    "Any360: the tiled recording (its segment lists opened and closed, each tile's bin select handed to "
                    "the command processor) native (docs/D3D.md, D6)");

REXCVAR_DEFINE_BOOL(any360_d3d_native_refcounts, true, "GPU",
                    "Any360: D3D resources' reference counts (AddRef, Release) native (docs/D3D.md, D1)");

REXCVAR_DEFINE_BOOL(any360_d3d_native_draw_helpers, true, "GPU",
                    "Any360: native draws call the title's shader, state, misc and wait helpers (off: those draws are the "
                    "runtime's own code; a diagnostic)");

#include <array>
#include <atomic>
#include <cstdio>
#include <mutex>

namespace any360::host::rexglue::d3d_draw {

bool NativeDraws() { return REXCVAR_GET(any360_d3d_native_draws); }
// Records while Any360's graphics are bound; the runtime's PM4 while the runtime's GPU runs.
bool DrawRecords() { return REXCVAR_GET(any360_d3d_records) && GraphicsBound(); }
bool DrawHelpers() { return REXCVAR_GET(any360_d3d_native_draw_helpers); }
bool DirectSubmit() { return REXCVAR_GET(any360_direct_submit); }
bool NativeSegments() { return REXCVAR_GET(any360_native_segments); }
bool NativeTiling() { return REXCVAR_GET(any360_native_tiling); }
bool NativeRefCounts() { return REXCVAR_GET(any360_d3d_native_refcounts); }

namespace {
std::atomic<uint64_t> g_brackets[2], g_tile_runs[2];
}  // namespace
void CountBracket(bool native) { g_brackets[native ? 1 : 0].fetch_add(1, std::memory_order_relaxed); }
void CountTileRun(bool native) { g_tile_runs[native ? 1 : 0].fetch_add(1, std::memory_order_relaxed); }


namespace {
// A block: its address, its first word (its end), the word the walk takes as the next block.
using Block = std::array<uint32_t, 3>;
struct TileListCheck {
  std::mutex mutex;
  const any360::xdk::Memory* m = nullptr;
  uint32_t device = 0, head = 0;
  uint64_t ended = 0, walks = 0;
  std::vector<Block> blocks;
  bool reported = false, walked = false, walk_reported = false;
};
TileListCheck g_tile_list;

std::string Hex(uint32_t v) {
  char text[16];
  std::snprintf(text, sizeof(text), "%08X", v);
  return text;
}
bool Readable(uint32_t address) { return address >= 0xA0000000u && address <= 0xDFFFFFFCu && !(address & 3); }
// From `head`: a block's first word its end, 16-byte records from its second word, the word where they stop the next
// block, 0xC0000000 the list's end. Empty `why` when it ends.
std::vector<Block> WalkTileList(const any360::xdk::Memory& m, uint32_t head, std::string& why) {
  std::vector<Block> blocks;
  uint32_t block = head;
  for (int n = 0; n < 256; ++n) {
    if (!Readable(block)) {
      why = "block " + Hex(block) + " outside the physical views";
      return blocks;
    }
    const uint32_t end = detail::At32(m.Host(block));
    uint32_t at = block + 4;
    if (at < end) {
      if (end - at > 0x10000) {
        why = "block " + Hex(block) + " ends at " + Hex(end);
        blocks.push_back({block, end, 0});
        return blocks;
      }
      at += (end - at + 15) & ~15u;
    }
    if (!Readable(at)) {
      why = "block " + Hex(block) + " next word at " + Hex(at);
      blocks.push_back({block, end, 0});
      return blocks;
    }
    const uint32_t next = detail::At32(m.Host(at));
    blocks.push_back({block, end, next});
    if (next == 0xC0000000u) return blocks;
    block = next;
  }
  why = "more than 256 blocks";
  return blocks;
}
std::string Describe(const std::vector<Block>& blocks) {
  std::string text;
  for (const Block& b : blocks) text += " [" + Hex(b[0]) + " end " + Hex(b[1]) + " next " + Hex(b[2]) + "]";
  return text;
}
}  // namespace

void CheckTileList(const any360::xdk::Memory& m, uint32_t device) {
  if (!REXCVAR_GET(any360_d3d_check_tile_lists)) return;
  const uint32_t list = detail::At32(m.Host(device + 12960));
  if (!list) return;
  const uint32_t head = detail::GpuAddress(list, 0x1FFFFFFFu) - 0x40000000u;
  std::string why;
  std::vector<Block> blocks = WalkTileList(m, head, why);
  std::lock_guard lock(g_tile_list.mutex);
  ++g_tile_list.ended;
  if (!why.empty() && !g_tile_list.reported) {
    g_tile_list.reported = true;
    REXLOG_ERROR("Any360 tile list: ended #{} broken ({}), head {}:{}", g_tile_list.ended, why, Hex(head),
                 Describe(blocks));
  }
  g_tile_list.m = &m, g_tile_list.device = device, g_tile_list.head = head, g_tile_list.blocks = std::move(blocks);
  g_tile_list.walked = false;
}

void CheckTileListWalk(const any360::xdk::Memory& m, uint32_t head) {
  if (!REXCVAR_GET(any360_d3d_check_tile_lists)) return;
  std::string why;
  const std::vector<Block> now = WalkTileList(m, head, why);
  std::lock_guard lock(g_tile_list.mutex);
  ++g_tile_list.walks;
  const bool last = g_tile_list.m && head == g_tile_list.head;
  if (last) g_tile_list.walked = true;
  if (why.empty() || g_tile_list.walk_reported) return;
  g_tile_list.walk_reported = true;
  REXLOG_ERROR("Any360 tile list: walk #{} of head {} broken ({}), last ended #{} head {}{}; at its end:{}; now:{}",
               g_tile_list.walks, Hex(head), why, g_tile_list.ended, Hex(g_tile_list.head),
               last ? " (this one)" : "", last ? Describe(g_tile_list.blocks) : std::string(" -"), Describe(now));
}

void CursorPastLimit(int line, uint32_t cursor, uint32_t limit, uint32_t room) {
  if (!REXCVAR_GET(any360_d3d_check_tile_lists)) return;
  static std::mutex mutex;
  static std::vector<int> seen;
  std::lock_guard lock(mutex);
  if (std::find(seen.begin(), seen.end(), line) != seen.end() || seen.size() >= 64) return;
  seen.push_back(line);
  REXLOG_ERROR("Any360 cursor past the segment's limit: d3d_draw.h:{} cursor {} limit {} room {}", line, Hex(cursor),
               Hex(limit), Hex(room));
}

void CheckTileListAgain(const char* where) {
  if (!REXCVAR_GET(any360_d3d_check_tile_lists)) return;
  std::lock_guard lock(g_tile_list.mutex);
  if (!g_tile_list.m || g_tile_list.reported || g_tile_list.walked) return;
  std::string why;
  const std::vector<Block> now = WalkTileList(*g_tile_list.m, g_tile_list.head, why);
  if (why.empty()) return;
  g_tile_list.reported = true;
  const uint8_t* d = g_tile_list.m->Host(g_tile_list.device);
  std::string device;
  for (const uint32_t at : {48u, 52u, 56u, 10872u, 12944u, 12948u, 13000u, 13004u, 13008u, 13012u, 13020u, 13024u, 13028u,
                            13032u, 14532u, 14540u, 14544u, 14548u, 14552u})
    device += " +" + std::to_string(at) + " " + Hex(detail::At32(d + at));
  REXLOG_ERROR("Any360 tile list: ended #{} broken, seen after {} ({}), head {}; at its end:{}; now:{}; device:{}",
               g_tile_list.ended, where, why, Hex(g_tile_list.head), Describe(g_tile_list.blocks), Describe(now), device);
}

std::vector<std::string> TileListNotes() {
  std::vector<std::string> lines;
  std::unique_lock lock(g_tile_list.mutex, std::try_to_lock);
  if (!lock.owns_lock()) return {"tile list: busy"};
  if (!g_tile_list.m) return {"tile list: none ended (any360_d3d_check_tile_lists off?)"};
  lines.push_back("tile list: ended #" + std::to_string(g_tile_list.ended) + ", head " + Hex(g_tile_list.head) +
                  ", at its end:" + Describe(g_tile_list.blocks));
  std::string now;
  for (const Block& b : g_tile_list.blocks) {
    const uint32_t end = detail::At32(g_tile_list.m->Host(b[0]));
    uint32_t at = b[0] + 4;
    if (at < end && end - at <= 0x10000) at += (end - at + 15) & ~15u;
    now += " [" + Hex(b[0]) + " end " + Hex(end) + " next " + (Readable(at) ? Hex(detail::At32(g_tile_list.m->Host(at))) : "?") + "]";
  }
  lines.push_back("tile list: those blocks now:" + now);
  return lines;
}
}  // namespace any360::host::rexglue::d3d_draw

namespace any360::host::rexglue {
uint64_t TilingBrackets(bool native) { return d3d_draw::g_brackets[native ? 1 : 0].load(std::memory_order_relaxed); }
uint64_t TileOpRuns(bool native) { return d3d_draw::g_tile_runs[native ? 1 : 0].load(std::memory_order_relaxed); }

}  // namespace any360::host::rexglue::d3d_draw
