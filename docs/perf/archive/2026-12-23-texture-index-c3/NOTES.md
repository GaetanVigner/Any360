# C3: the texture cache's walks by address become an index lookup (2026-12-23)

Branch `texture-index-c3`, from `copy-cpu-c1b` (353ba82f). Generic: no title code.

## Why

Fable II's profile (Any360 0.1.1116) has `TextureCache::MemoryChanged` at 0.8 s of 93 s CPU. Each call walked every
texture of the cache (`std::map` of heap-allocated textures: a node and a texture visited per entry) to find the ones
whose guest memory span overlaps the range: a CPU write a page at a time, a resolve's destination, a title's coherency
report. The same walk was in `CachedOver` (asked per resolve), `CompressedOver` (diagnostics) and in
`DropGpuSourcesWritten` (each CPU write over a GPU source).

## Design

`layer/gfx/include/any360/gfx/span_index.h`: `SpanIndex<T, Slot>`, header-only, no Vulkan types.

- Answers "items with `begin < query end` and `query begin < end`", the walks' own test, for any values: empty or
  reversed spans and queries, 64-bit query ends (`CachedOver`). Nothing is filtered out before the test, so an empty
  or reversed query inside a texture still finds it as the walk did (`renderer.cpp`'s `base + first, base + last` is
  passed unchecked).
- Items sorted by begin, with a max-of-end segment tree over them. The items with `begin < query end` are a prefix
  (one binary search); only the subtrees whose largest end is past the query begin are descended. Cost O(log n + k log n)
  for k items found, against n for the walk.
- Changes: an item added or moved (rebased: its span changed) goes to a short unsorted list (at most 64, checked one by
  one at each query); past 64 it is merged into the sorted part (sort the 64, merge, rebuild the tree: O(n)). An item
  removed from the sorted part leaves a hole (end 0, matches nothing, tree path updated in O(log n)); the holes are
  dropped at the next merge, or once they are half the sorted part. Each item holds its place (`Texture::index_slot`),
  so a move or removal finds its entry in O(1).
- No allocation per query; none per change once the arrays have grown to the item count (they keep their capacity).

`TextureCache` (`textures.cpp`, `textures.h`):

- The index is kept in step with the cache at the only places a texture's span is written or a texture goes away:
  `ViewMiss` and `PatchedView` set the span through `SetSpan` (same place as before, after the memory was read, so the
  `before_read_` / `watch_` callbacks that run in between and re-enter the walks see the old span, as before; a slot not
  yet filled is not in the index, as the walk skipped it), and `Evict` removes the texture before erasing it. A span set
  again unchanged is one compare.
- `ForEachOver(begin, end, visit)` replaces the four walks: `MemoryChanged` (one range), `CachedOver`, `CompressedOver`,
  the inner walk of `DropGpuSourcesWritten`.
- `MemoryChanged` with several ranges (a watched write is reported a page at a time): after the merge as before, each
  range is looked up while the textures are at least 16 times the ranges, else the one pass over the textures as before.
  A reversed range in the input always takes the pass (its merge does not give sorted ends; the pass is kept exactly).
- Order. The textures are visited in begin order rather than key order. The writes of `MemoryChanged` and
  `DropGpuSourcesWritten` (fields set to 0) and `CachedOver`'s answer do not depend on order, and `++version_` happens
  once a call as before. `CompressedOver` picks the most recently used compressed texture, and the walk kept the first
  in key order among equal ages: the index version breaks ties on the key (`Texture::key`, the map node's key), so it
  picks the same one.
- Switch (`ANY360_TEXTURE_INDEX`, read at construction, or `SetSpanLookup`): unset = index; `linear` = the walk as it
  was; `check` = both, the walk's result applied, each difference counted (`index_mismatches()`), the first 16 printed
  and `texture index check: <n> lookups, <m> mismatches` printed on stderr when the cache is destroyed. In `check`, the
  several-ranges `MemoryChanged` compares the union of the index's lookups a range against its one pass on every call
  (whichever side of the 16x threshold), so a cache with few textures is checked too.
- CTest `gfx_render_tests_texture_index_check`, `gfx_texture_watch_tests_texture_index_check`,
  `gfx_resource_tests_texture_index_check` (`tests/texture_index_check.cmake`): each test run with
  `ANY360_TEXTURE_INDEX=check`; it fails when the test fails, when a lookup differed, when no summary line is printed,
  when a summary reports a mismatch, or when the lookups add up to 0; a test that finds no device is reported skipped.
  The script was checked on fake outputs (pass, mismatch, no summary, 0 lookups, skipped, failing test: the expected
  result each). Registered like `gfx_render_tests_checkpoints`: plain CTest entries, run by the suite's CTest pass on
  the default device (the per-GPU `-Gpus` loop runs the base tests under validation, not these).
  Where each makes its lookups: `gfx_render_tests` resolves (`MemoryChanged` of the
  destination, `CachedOver`) and calls `MemoryChanged` itself; `gfx_texture_watch_tests` reports CPU writes and
  `QueueMemoryChanged` (the several-ranges `MemoryChanged`, checked on every call in `check`); `gfx_resource_tests`
  resolves into guest memory every frame and evicts textures.

## Tests

`layer/gfx/tests/gfx_span_index_tests.cpp` (CTest `gfx_span_index_tests`, no GPU). The cache cannot make a texture
without a Vulkan device: `ViewMiss` and `PatchedView` create the image (`vkCreateImage`) before the span is set, and
the cache's CPU-only test (`gfx_texture_load_tests`, a default `Device`) reaches only the load paths
(`LoadBlocks`, `LoadLevelBlocks`), never `View`; `gfx_texture_watch_tests` skips without a device. So the test drives
the index on a model of the cache's map
(`std::map<std::array<uint32_t, 5>, std::unique_ptr<Item>>`, 200-byte items) and compares it with the walks as the
cache had them (copied):

- Random: 160,000 operations (inserts with keys that collide, moves to another span or the same one, removals,
  queries; at most 4,000 items) and an eviction every 8,000 (30-90% of the items removed in a row, as `Evict` does:
  holes, then the merge once they are half the sorted part), over spans and queries anywhere in 32 bits: empty,
  reversed, on items' edges and one off, at 0 and 0xFFFFFFFF, the cache's never-set (0, 0), query ends past 4 GB.
  The same items as the walk, once each; `Any` the same as the walk's "found one"; the `CompressedOver` pick (most
  recently used compressed texture) the same base and age, most picks among textures of equal age (the key-order
  tie-break). Figures of the run: 67,267 queries (12.6 M items found), 42,326 picks (30,139 among ties), 20 evictions of 18,302 items.
- Ranges: 3,000 calls of 1-64 ranges (pages, empty ones, anywhere), merged as `MemoryChanged` merges them: the union of
  a lookup a range is the set the one pass finds.
- Allocations: 0 over 40,000 queries; 0 over 17,000 moves and 2,000 removals put back once the index has grown to its
  5,000 items.
- 364,804 checks, 0 failures, 2.4 s (`gfx_span_index_tests.txt`; the bench run, `gfx_span_index_tests_bench.txt`, came
  from the same code with a 400,000-operation random phase: 908,140 checks, 0 failures).

## Bench (CPU only, lot C)

`gfx_span_index_tests --bench`, ns a call, best of 7 runs. Textures over 512 MB of guest memory, 4 KB to 4 MB each,
1 in 50 with its mips up to 64 MB past its base. Walk = the cache's loop over the map; index = `SpanIndex::Visit`.

| textures | case | walk (ns) | index (ns) | speed |
|---:|---|---:|---:|---:|
| 100 | MemoryChanged, one page | 228.3 | 43.5 | 5.2x |
| 100 | MemoryChanged, a 720p resolve (3.5 MB) | 232.7 | 49.5 | 4.7x |
| 100 | CachedOver, nothing there | 222.6 | 13.5 | 16.5x |
| 100 | MemoryChanged, 4 pages at once | 316.5 | 130.4 | 2.4x |
| 100 | 64 pages at once (raw lookup a range) | 648.5 | 2,407.9 | 0.3x (the cache keeps the walk here) |
| 1,000 | MemoryChanged, one page | 3,356.9 | 83.3 | 40.3x |
| 1,000 | MemoryChanged, a 720p resolve | 3,441.3 | 107.1 | 32.1x |
| 1,000 | CachedOver, nothing there | 3,250.8 | 12.0 | 270.4x |
| 1,000 | MemoryChanged, 4 pages at once | 4,838.6 | 256.9 | 18.8x |
| 1,000 | 64 pages at once (raw lookup a range) | 8,382.3 | 4,965.7 | 1.7x (the cache keeps the walk: 64 x 16 > 1,000) |
| 10,000 | MemoryChanged, one page | 61,006.0 | 473.7 | 128.8x |
| 10,000 | MemoryChanged, a 720p resolve | 62,805.5 | 714.2 | 87.9x |
| 10,000 | CachedOver, nothing there | 48,827.5 | 28.6 | 1,704.3x |
| 10,000 | MemoryChanged, 4 pages at once | 96,458.5 | 1,533.5 | 62.9x |
| 10,000 | 64 pages at once (raw lookup a range) | 112,267.0 | 27,825.5 | 4.0x |

Bytes and allocations a call: 0 B and 0 allocations on both sides for every lookup (the walk reads the map; the index
reads its arrays). Keeping the index in step costs 32.2 / 94.5 / 647.5 ns for 4 changes (a move, a move back, a
removal, an add) at 100 / 1,000 / 10,000 textures, the merge's O(n) every 64 changes included; 2 allocations in all
over the 70,000+ timed calls (arrays growing to their size once), 0 in steady state (the Allocations test). A span set
again unchanged (every `ViewMiss` of a texture already cached) is one compare.

How many textures Fable II's cache holds is not known here: `renderer.cpp` evicts only textures unused for 1,200
frames, and only once more than 1,024 are cached, which is no cap. The rows above bracket it.

Several ranges at once: a lookup a range costs about log n plus the textures found, the one pass about n; measured, the
index wins up to about one range for 10 textures (2.4x at 25 textures a range, 1.7x at 15.6, 0.3x at 1.6). `MemoryChanged` looks the
ranges up while textures >= 16 x ranges (`kRangesPerTextureLookup`), else keeps the one pass: never slower than before
on these figures.

## Check mode on a GPU

`ANY360_TEXTURE_INDEX=check`, every lookup made by the index and by the walk and compared, on the RTX 5070 Ti and on
the Radeon (the Radeon run in the landing slot, with the full suite on both GPUs after it):

| run | caches | lookups (RTX) | mismatches (RTX) | lookups (Radeon) | mismatches (Radeon) |
|---|---:|---:|---:|---:|---:|
| `gfx_render_tests` | 46 | 1,958 | 0 | 1,958 | 0 |
| `gfx_texture_watch_tests` | 4 | 586 | 0 | 586 | 0 |
| `gfx_resource_tests` | 1 | 8,974 | 0 | 8,983 | 0 |
| replay, Fable II (Bowerstone, 14 swaps) | 1 | 1,943 | 0 | 1,943 | 0 |
| replay, Crackdown (city, 21 swaps) | 1 | 40,181 | 0 | 40,153 | 0 |
| replay, Mirror's Edge (me_ref, 2 swaps) | 1 | 171 | 0 | 171 | 0 |

On the RTX, the three replays give the same images in `check`, `linear` and `index`. Their whole run takes the same time in
`linear` and `index` (1.3-1.6 s, two runs each): a replay is too short to show the lookup.

## Not verified here

- In game: the 0.8 s of Fable II's profile is not re-measured, and which overload it is spent in is not known. Under a
  memory watch the CPU's writes arrive through `TakeChanges` into the several-ranges overload, where the index is used
  only while textures >= 16 x ranges after the merge: the gain on those 0.8 s depends on the ranges a call there.
- No slot is replaced while it holds a span: `ViewMiss` and `PatchedView` make a texture only under `if (!slot)`, and
  `Evict` is the only erase (checked by reading `textures.cpp`, not by a test).

## The GPU commands

```powershell
. F:\Crackdown\tools\machine-lock.ps1
Set-Location F:\Any360\any360-fn-c3
# The suite with the GPU tests under the validation layer on both GPUs:
Invoke-WithMachineLock -Lot G -Name 'c3 suite' -ScriptBlock { & powershell -NoProfile -ExecutionPolicy Bypass -File .\layer\sys\test.ps1 -Gpus NVIDIA,Radeon -Nasm 'F:\Crackdown\tools\nasm\nasm-2.16.03\nasm.exe' }
# The texture tests with the index checked against the walk on every lookup (also run by the suite's CTest pass):
$ctest = 'F:/VisualStudio/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe'
Invoke-WithMachineLock -Lot G -Name 'c3 check' -ScriptBlock { & $ctest --test-dir out\sys -R '_texture_index_check$' --output-on-failure }
$env:ANY360_TEXTURE_INDEX = 'check'
# A replay of a capture (any title's; Fable II's for the profile) the same way:
Invoke-WithMachineLock -Lot G -Name 'c3 replay check' -ScriptBlock { .\out\sys\gfx\gfx_replay.exe <capture> }
Remove-Item Env:\ANY360_TEXTURE_INDEX
```

The `_texture_index_check` CTest entries fail on a mismatch. Run by hand (the replay), a mismatch shows only on stderr
and does not change the exit code: read `texture index check: <n> lookups, <m> mismatches` and require m = 0.

Then Fable II's profile again (Ports handler: game runs are theirs), `TextureCache::MemoryChanged` and `CachedOver`
against 0.1.1116's 0.8 s, and an A/B with `ANY360_TEXTURE_INDEX=linear` as the before.
