# gfx per-frame host temporaries: arena or pool study (measurement only)

Verdict: **no-go** for a per-frame arena or a buffer pool. The steady-state host allocations of the msaa scene cost
about 3 us a frame (0.15% of a lane A frame, 0.01% of a lane B frame), below the bench's noise; an arena cannot gain
more than that. The work was frozen to measurement only (2026-12-14): no pool was written and no renderer or resolve
code was changed.

| cost now | expected gain | go / no-go |
|---|---|---|
| 118-152 host allocations and 15-28 KB a frame (msaa 4x / 2x, 1440p, both GPUs); 23 ns a new+delete pair, so ~3 us a frame | <= 3 us a frame (<= 0.2% on lane A, 0.01% on lane B); bytes too small to matter for memory | no-go |

Build: main 41d6beb6 (Any360 0.1.751), `any360_bench --bench v2 --scale 2` (1440p; the bench's `--scale` is an
integer, so 1080p is not available), uncapped, 1800 frames, one launch a scene. Lane A = RTX 5070 Ti, cores 0x0F00;
lane B = Radeon iGPU, cores 0x5000. Counts from `any360/sys/alloc_meter.h` (`per_frame.host_allocations`,
`per_frame.host_allocated_bytes`); the C runtime's direct malloc and the Vulkan driver's allocations are not counted.

## Allocations a frame (steady state, the run's summary line)

| scene | lane A FPS | lane A allocs / bytes | lane B FPS | lane B allocs / bytes | peak private MB A / B |
|---|---|---|---|---|---|
| msaa 4x | 540.5 | 118.3 / 19,170 | 36.8 | 118.5 / 19,217 | 1105 / 1053 |
| msaa 2x | 398.9 | 152.5 / 28,222 | 25.0 | 150.1 / 17,763 | 1327 / 1263 |
| city | 715.7 | 32.0 / 9,519 | 164.8 | 35.0 / 9,606 | 1053 / 1008 |

Only the first report period, warm-up included, is larger (msaa 2x lane B: 412 allocations, 844 KB a frame).

The "~500 allocations, 14.8 MB a frame" that started this study is not per frame: 14.7 MB is one allocation,
`VulkanRenderer::ReadImageRGBA8` from `ReadFrame` (the end-of-run picture check reading the 1440p frame once), and
the 500 is the warm-up period.

## Where they come from (msaa 4x, lane B, 1,488 frames after an 8 s warm-up skip)

A local diagnostic hook in `alloc_meter.cpp` (never committed: `sites/alloc_meter-diag.patch`,
`sites/alloc_sites.inc`) hashed each allocation's first six return addresses; `sites/sites.py` symbolized them
(`sites/summary-msaa4-B.txt`, raw table `sites/sites-msaa4-B.txt`). 116.6 allocations a frame, matching the meter.
Lane A's two diagnostic launches ended before the warm-up skip (1,800 frames in ~5 s) and recorded nothing; its
meter counts are the same as lane B's (table above).

| site | a frame | bytes each | owner |
|---|---|---|---|
| `VulkanRenderer::Draw` renderer.cpp:3491, `query_parts_.push_back` (the vector swapped into each query, so it regrows) | 57.7 | ~5 | renderer |
| `TextureCache::ViewMiss` textures.cpp:1358, `std::vector<int32_t> owner(t.height)` | 14.6 | 1,024 | texcache |
| `TextureCache::ViewMiss` textures.cpp:1294-1295, `sources` / `source_rows` growth | 12.0 | 4-8 | texcache |
| `VulkanRenderer::Copy` renderer.cpp:5751, `resolve_paths_[path]` (only while diagnosing) | 7.0 | 78 | resolve path |
| `ObjectManager::WaitForObject` objects.cpp:932 | 6.0 | 32 | sys |
| `ClearColourOverDepth` renderer.cpp:934/947/999 | 8.0 | 24-40 | renderer |
| `SyncDepthIntoColour`, `Complete`, `SetGpuSource`, `StoreAfterDraws`, `LoadShader` | ~10 | 12-360 | renderer / command processor |

## Cost of one allocation

`sites/mallocbench.cpp` (clang-cl /O2 /MD, the C runtime heap the meter forwards to), pinned to each lane's cores:
a new+delete pair costs 22.4-23.9 ns at 4 B to 1 KB on both lanes; 116 blocks a frame with one in seven of 1 KB
costs 2.97-3.22 us a frame. At the measured counts the msaa scene spends ~3 us a frame (msaa 2x: ~3.5 us) in the
allocator: lane A frame 1.85-2.5 ms, so 0.15%; lane B frame 27-40 ms, so 0.01%.

## Candidate 2: the per-resolve read-back buffer (measured only)

The resolve path is being rewritten by the HDR resolves session (resolve copies 193 -> 58), so it was not touched.
Its whole CPU time a frame bounds the read-back buffer's creation: `resolves` 0.085 / 0.070 ms (lane A, msaa 4x / 2x),
0.13 / 0.08-0.09 ms (lane B), 0.042 ms (city, lane A). The buffer is a Vulkan allocation, so it is in none of the
counts above. If it matters, it is at most these figures; to be measured again on main once the HDR resolves changes
land.

## Cheap fixes if wanted later (not done: freeze)

- `query_parts_`: keep its capacity across queries (reserve, or swap with a pooled vector) - 58 of the 117
  allocations a frame, ~1.3 us.
- `ViewMiss`'s `owner` vector: a member scratch vector - texcache's file, its owner's call.
Neither changes FPS measurably on these scenes; worth it only for small-RAM targets with a fragmented heap.
