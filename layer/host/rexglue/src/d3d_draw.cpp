#include "any360/host/d3d_draw.h"

#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(any360_d3d_native_draws, true, "GPU",
                    "Any360: the D3D runtime's draw flushes run natively (docs/D3D.md, D2); off: the runtime's own code");
REXCVAR_DEFINE_BOOL(any360_d3d_records, true, "GPU",
                    "Any360: native draws write Any360's draw record instead of DRAW_INDX (any360/xdk/d3d_records.h)");

REXCVAR_DEFINE_BOOL(any360_direct_submit, true, "GPU",
                    "Any360: the title's kicks go to the command processor directly, not through the ring (docs/D3D.md, D6)");

REXCVAR_DEFINE_BOOL(any360_native_segments, true, "GPU",
                    "Any360: the kick's segments (their end packets, submit, chaining, the next one opened) native "
                    "(docs/D3D.md, D6)");

REXCVAR_DEFINE_BOOL(any360_native_tiling, true, "GPU",
                    "Any360: the tiled recording (its segment lists opened and closed, each tile's bin select handed to "
                    "the command processor) native (docs/D3D.md, D6)");

REXCVAR_DEFINE_BOOL(any360_d3d_native_refcounts, true, "GPU",
                    "Any360: D3D resources' reference counts (AddRef, Release) native (docs/D3D.md, D1)");

REXCVAR_DEFINE_BOOL(any360_d3d_native_draw_helpers, true, "GPU",
                    "Any360: native draws call the title's shader, state, misc and wait helpers (off: those draws are the "
                    "runtime's own code; a diagnostic)");

#include <atomic>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace any360::host::rexglue::d3d_draw {

bool NativeDraws() { return REXCVAR_GET(any360_d3d_native_draws); }
bool DrawRecords() { return REXCVAR_GET(any360_d3d_records); }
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

}  // namespace any360::host::rexglue::d3d_draw

namespace any360::host::rexglue {
uint64_t TilingBrackets(bool native) { return d3d_draw::g_brackets[native ? 1 : 0].load(std::memory_order_relaxed); }
uint64_t TileOpRuns(bool native) { return d3d_draw::g_tile_runs[native ? 1 : 0].load(std::memory_order_relaxed); }
std::string TakeNativeFallbacks(double frames) {
  static std::map<const d3d_draw::FallbackCounter*, uint64_t> last;  // the report's thread only
  std::vector<std::pair<double, const char*>> rates;
  for (const d3d_draw::FallbackCounter* c = d3d_draw::g_fallback_counters.load(std::memory_order_acquire); c; c = c->next) {
    const uint64_t now = c->count.load(std::memory_order_relaxed);
    uint64_t& before = last[c];
    if (now != before && frames > 0) rates.push_back({double(now - before) / frames, c->name});
    before = now;
  }
  std::sort(rates.begin(), rates.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  std::string text;
  char item[96];
  for (const auto& [rate, name] : rates) {
    std::snprintf(item, sizeof(item), "%s%s %.2f", text.empty() ? "" : ", ", name, rate);
    text += item;
  }
  static uint64_t last_calls = 0, last_ns = 0;
  const uint64_t calls = d3d_draw::g_room_calls.load(std::memory_order_relaxed), ns = d3d_draw::g_room_ns.load(std::memory_order_relaxed);
  char room[200];
  std::snprintf(room, sizeof(room), "; the allocator (native SegmentClose): %.2f calls, %.3f ms a frame; ring %08X-%08X (%u KB), callback %08X",
                frames > 0 ? double(calls - last_calls) / frames : 0.0, frames > 0 ? double(ns - last_ns) / frames / 1e6 : 0.0,
                d3d_draw::g_ring_start.load(std::memory_order_relaxed), d3d_draw::g_ring_end.load(std::memory_order_relaxed),
                (d3d_draw::g_ring_end.load(std::memory_order_relaxed) - d3d_draw::g_ring_start.load(std::memory_order_relaxed)) / 1024,
                d3d_draw::g_ring_callback.load(std::memory_order_relaxed));
  last_calls = calls, last_ns = ns;
  char where[200];
  std::snprintf(where, sizeof(where), "; at the last: cursor %08X, +52 %08X, limit %08X, +14540 %08X, +14552 %08X -> cursor %08X, limit %08X",
                d3d_draw::g_room_before[0].load(), d3d_draw::g_room_before[1].load(), d3d_draw::g_room_before[2].load(),
                d3d_draw::g_room_before[3].load(), d3d_draw::g_room_before[4].load(), d3d_draw::g_room_after[0].load(),
                d3d_draw::g_room_after[1].load());
  return (text.empty() ? std::string("none") : text) + room + where;
}

}  // namespace any360::host::rexglue::d3d_draw
