# Arena / memory pool, second look (measurement only)

Question: with the natives added since 0.1.751, does the no-go of
[2026-12-13-gfx-frame-arena](../2026-12-13-gfx-frame-arena/NOTES.md) still hold?

**Verdict: no arena and no pool, but its "~3 us a frame" does not hold for real titles.** That figure came from the
synthetic bench. Real frames make 911-5,069 host allocations in replays (118-152 on the bench), and in game the host's
heap takes at most 0.11-0.59 ms a frame: all threads, the driver and the reference runtime are in that figure. On
Fable II it is too large to dismiss as noise. The next step there is a
count by call site, then buffers kept across draws. The guest heap stays a no-go. The largest memory finding is not a
heap question: Black Ops grew from 3.9 to 8.9 GB in 3 minutes on 0.1.1152.

No product code was changed and no pool was written. Main: 41e6d584 (its code is 520c36e1's; the commits between are docs).

| candidate | cost now | expected gain | verdict |
|---|---|---|---|
| Renderer temporaries, Fable II | 5,069 allocations a replayed frame; host heap 0.59 ms a frame in game, all threads and the driver included (64.8 FPS, RTX) | at most 0.59 ms, 3.9% of a frame, if every host heap call were ours, removed and on the limiting thread; 0.12 ms at the micro-bench's 23 ns (computed, indicative) | arena no-go for now; **open**: count by site, then reuse buffers |
| Renderer temporaries, other titles | 911-3,466 a replayed frame; host heap 0.11-0.45 ms a frame in game, 0.5-1.4% of the frame | at most the in-game figure; 0.02-0.08 ms at 23 ns (computed, indicative) | arena no-go; gains from the same buffer reuse |
| Sleeping waits (`WaitForObject`, `WaitForObjects`, `WaitForSection`) | 1.5-110 slept waits a frame, 2 list nodes each: 3-220 allocations; at most ~880 on Split/Second if every wait taken at once were a `WaitForSection` | 0.07-5 us a frame at 23 ns (computed), ~20 us in that worst case | no-go, holds |
| `WaitForHandles` | 1 allocation a call, satisfied at once or not; calls not counted | unknown, one small allocation a call | not measured |
| CRT, D3D, XAudio natives | 0 allocations a call | 0 | no-go, holds |
| XMA decode | 0.02 allocations a decoded frame (2026-12-13-xma-ffmpeg-heap) | 0 | no-go, holds (already pooled) |
| `CreateFiber` | 2 allocations a fiber (2026-12-17-guest-fibers) | 0 in a steady frame unless a title creates fibers in play (not counted) | no-go, holds |
| Overlapped reads | a queue entry a read; off by default | 0 | no-go, holds |
| Files, content, sockets (table below) | 1-346 allocations a call, on calls that cost 0.06-990 us | allocation is a small part of the call | no-go, holds |
| XDK heap: Fable II, GTA IV, Crackdown | 0 samples in 40-120 s of play | below one sample: under 0.001 ms a frame | no-go, holds |
| XDK heap: Mirror's Edge | 3.6 ms in 40 s: 0.0007 ms a frame | the same | no-go, holds |
| XDK heap: SmackDown 2009 | 0 samples in 150 s (verify run) | below one sample | no-go, holds |
| XDK heap: Simpsons, TDU | under 5 ms a launch (counters, 0.1.799) | 0 in play | no-go, holds |
| XDK heap: Black Ops, Sonic 06 | heap addresses not identified | unknown | not measured |
| XDK heap: Forza 2, Far Cry 3, Split/Second, NFS MW, Burnout | no profile file found (Forza 2's and Far Cry 3's 0.1.938 profiles are described in 2026-12-19-profiles-backlog; their files were not found) | unknown | not measured |
| Studio allocators | Crackdown: ~26 frees a frame, 3.5 us (0.1.799). Other titles: addresses not identified | Crackdown at most 3.5 us a frame | Crackdown no-go; others not measured |
| Memory growth | Black Ops 3.9 -> 8.9 GB in 181 s (0.1.1152); the others in the table below | a pool of host blocks would not address it | separate item: find the owner |
| Fragmentation | nothing measures it | unknown | not measured |

## 1. Host allocations in real titles

**The meter is in the title builds, but nothing prints it.** `any360_sys` links `any360_alloc_meter` publicly;
`any360_alloc_meter.lib` is in GTA IV's `build.ninja`, and `d3d_selftest.cpp` calls it (its "allocated per call"
column). The frame report has no allocation figure. Smallest way to get one: a diagnostic build with one more value in
the period line of `layer/host/rexglue/src/rexglue.cpp`, the difference of `ProcessAllocations()` over the frames of
the period. It would not see `rexruntime.dll`, the Vulkan driver or direct `malloc` calls; those need ETW heap stacks.

**Counts (measured, replay).** `gfx_replay` built at 520c36e1, Radeon, `--bench --async --scale 2`, one run at
`--repeat 1` and one at `--repeat 3`; (repeat 3 - repeat 1) / 2 / frames a pass, so the load is excluded.
Files: `replay/`, `replay-summary.txt`.

| capture | frames a pass | allocations a frame | x 23 ns (computed) |
|---|---|---|---|
| Fable II, Bowerstone | 14 | 5,069 | 117 us |
| Simpsons, coop | 2 | 3,466 | 80 us |
| Far Cry 3, in game | 8 | 2,580 | 59 us |
| Split/Second, race | 5 | 2,056 | 47 us |
| TDU, drive | 1 | 1,642 | 38 us |
| Black Ops, lamp | 2 | 1,055 | 24 us |
| Mirror's Edge, elevator | 12 | 1,011 | 23 us |
| Crackdown, city | 21 | 911 | 21 us |

A replay is not the game: it restores the capture's memory each pass and has no audio or system calls. Texture uploads
a warm frame, from the same logs: Crackdown and Black Ops 0, Mirror's Edge 0.3, Fable II 3 (2-3 in play), Simpsons 2,
TDU 11, Split/Second 22, Far Cry 3 69: the last three upload far more than a settled scene, so their counts are the
least like play. Its MB a frame (9-337) follow the capture's size and are left out. The 23 ns is the previous
study's new + delete pair on one thread at 1 KB or less, so the last column is indicative, not a bound.

Computed from two measures (in-game heap time over replay count x FPS): 80-250 ns an allocation on Fable II, Mirror's
Edge, Black Ops and Crackdown. It charges the driver's and the runtime's heap use to our allocations and the scenes
differ, so it is not a unit cost either; it says 23 ns alone does not explain the time in game.

**Time in game (measured, sampling profiles).** Time whose innermost function is the host's heap (`RtlFreeHeap`,
`RtlAllocateHeap`, the `RtlSizeHeap` bucket, malloc / free, operator new / delete), over the FPS of the same window.
File: `prof.txt`.

| title | run | FPS | host heap, % of CPU time | ms a frame, all threads | % of the frame if all on one thread |
|---|---|---|---|---|---|
| Fable II | 0.1.1413, RTX | 64.8 | 2.15 | 0.59 | 3.9 |
| Fable II | 0.1.1326, uncapped test, RTX | 66.7 | 2.08 | 0.41 | 2.8 |
| GTA IV | RTX | 24.0 | 0.60 | 0.42 | 1.0 |
| GTA IV | Radeon | 12.1 | 0.49 | 0.45 | 0.5 |
| Sonic 06 | 0.1.1391, Radeon | 13.5 | 2.80 | 0.43 | 0.6 |
| Crackdown | 0.1.1324, Radeon, 2 runs | 25.2 | 0.62-0.71 | 0.19-0.23 | 0.5-0.6 |
| Black Ops | 0.1.1152, RTX | 59.4 | 0.31 | 0.19 | 1.1 |
| Mirror's Edge | bench2, RTX | 127.2 | 0.51 | 0.11 | 1.4 |
| SmackDown 2009 | verify run, RTX | 60.0 | 11.61 | 0.69 | 4.2 |

SmackDown's figure is from a verify run (natives and originals both run), so it is not the cost in play.
The profile does not keep the thread or the caller of a host function: how much is Any360's, the reference runtime's
or the driver's, and how much is on the limiting thread, is **not known**. On Fable II the vectors' destructors and
regrowth add 659 ms over the 120 s (0.08 ms a frame, computed), outside the heap figure.

**"RtlSizeHeap" is not the titles' RtlSizeHeap.** The titles' functions appear in a profile by guest address; this name
is the host's ntdll. It is also a nearest-export label: without symbols, the unnamed functions between `RtlSizeHeap` and
`RtlReAllocateHeap` (34 KB) all take it. Disassembled on this machine, `RtlFreeHeap` and `RtlAllocateHeap` call into
that range, so it is the host heap's inside. The earlier Crackdown finding (1.1% of CPU) was host allocations.

Sites the previous study named that are still in the code (read, not counted): `query_parts_` swapped into each query
(renderer.cpp:6550) and `ViewMiss`'s vectors (textures.cpp:1255-1262, 1399).

## 2. Natives that allocate

`docs/perf/FUNCTIONS.md` has 1,566 rows with a count; 21 are not 0, none of them a CRT, D3D or XAudio native. The
self-tests of Black Ops and GTA IV on 0.1.1391 (187 lines) also show 0 for every native.

The three play logs searched (Fable II, Split/Second, GTA IV) have no line naming NtCreateFile or NetDll_select, so the
calls a frame below are not available from them.

| native | allocations a call | calls a frame |
|---|---|---|
| NtCreateFile + NtClose | 12 | not counted |
| NetDll_select | 3 | not counted |
| NetDll_socket, WSAWaitForMultipleEvents, XamNotifyCreateListener | 1 | not counted |
| XamContentCreateEnumeratorInternal | 30 (2 entries), 346 (32) | not counted |
| XamContentGetMetaData / SetThumbnail / GetAttributes | 9 / 6 / 3 | not counted |
| XamProfileCreateEnumerator | 1 | not counted |
| two folder dates (a cache's check) | 5 | not counted |
| LDI stream; CPU translation total | 0.11; 0.01 | not counted |

Read in `objects.cpp`: a wait that sleeps adds one node to `waiters_` and one to `thread_waits_`; a single-object wait
satisfied at once adds none. `WaitForSection` registers before it tries, so it allocates even when taken at once; the
log does not count it apart. `WaitForHandles` builds a vector every call.
Slept waits a frame (measured, `waits.txt`): Split/Second 110, Burnout 98, GTA IV 88, Sonic 59, Forza 2 44, NFS MW 17,
Black Ops 15, Fable II 12, Crackdown 8, SmackDown 7, Mirror's Edge 6.5, Simpsons 1.5. TDU's log has no such line.

## 3. The guest heap

It had been studied: [2026-12-15-guest-heap-profile](../2026-12-15-guest-heap-profile/NOTES.md) counted every call on
Simpsons, Crackdown and TDU: nothing in play, no two threads inside at once.

This study adds Fable II, GTA IV, Mirror's Edge, SmackDown and a newer Crackdown. HeapAlloc was found as malloc's
callee and compared with Crackdown's instruction by instruction (0.86-1.00 alike; `heap_addr.json`):

| title | HeapAlloc | HeapFree | HeapReAlloc |
|---|---|---|---|
| Fable II | 82238790 | 82239468 | 82CBFC80 |
| GTA IV | 829A64C0 | not looked up | not looked up |
| Mirror's Edge | 829FF3E8 | 829FFCB8 | 829FFFA8 |
| SmackDown 2009 | 82250890 | 82251160 | 82251450 |
| Far Cry 3 | 82345710 | 82346008 | not looked up |

All samples in the address range around these functions were summed. Only Mirror's Edge has any (HeapAlloc, 3.6 ms in
40 s). No time was sampled in the lock under them. The profiles give neither calls nor threads per function; the 0.1.799
counters do (Crackdown, loading: HeapAlloc 703 calls, HeapFree 598 at 253 ns, 5-6 threads). These addresses are not
in the database; that is a separate change.

What would make a replacement risky (read in Crackdown's code): HeapSize reads the block's header at -10, -11, -16 and
-24, so header bytes are part of the behaviour; HeapAlloc, HeapFree and HeapReAlloc check the process type and can stop
the title, HeapAlloc and HeapReAlloc can raise an exception; HeapReAlloc compares fill patterns. Whether a title reads
headers itself or relies on addresses was not checked.

## 4. Memory

The report's "diagnostics off" line prints the process's private MB, with the number of textures, targets and kept
resolves. It does not split guest memory, GPU buffers and host heap. `ANY360_LOG_ALLOCATIONS=1` logs each GPU buffer
and image and the private memory at each step of the start. Nothing measures fragmentation.
One log a title (`mem.txt`; 2-3 logs for most):

| title | version | seconds | first MB | last MB | max MB | second half, MB a minute |
|---|---|---|---|---|---|---|
| Black Ops | 0.1.1152 | 181 | 3,932 | 8,881 | 9,072 | +2,536 |
| Fable II | 0.1.1413 | 331 | 2,510 | 4,767 | 5,326 | +51 before the profile was written |
| Split/Second | 0.1.1391 | 221 | 1,944 | 5,235 | 5,827 | -203 |
| GTA IV, Radeon | 0.1.1324 | 287 | 2,400 | 5,410 | 5,437 | +179 |
| GTA IV, RTX | 0.1.1391 | 351 | 1,945 | 3,354 | 3,372 | +18 |
| Sonic 06, Radeon | 0.1.1324 | 263 | 2,939 | 4,538 | 4,538 | +14 |
| Crackdown | 0.1.1324 | 120 | 3,572 | 4,385 | 4,456 | -159 to +160 over three launches |
| Far Cry 3 | 0.1.1025 | 460 | 2,593 | 3,261 | 3,261 | +28 |
| Mirror's Edge | 0.1.1224 | 160 | 2,299 | 2,909 | 3,061 | -1 |
| Forza 2 | 0.1.1294 | 1,186 | 2,058 | 2,841 | 2,841 | 0 |
| SmackDown 2009 | 0.1.1204 | 160 | 1,980 | 2,687 | 2,692 | +36 |
| Burnout Paradise | 0.1.1025 | 551 | 1,936 | 2,610 | 2,637 | +26 |
| NFS MW | 0.1.1019 | 401 | 1,822 | 2,504 | 2,579 | +28 |
| Simpsons | 0.1.729 | 351 | 1,390 | 1,444 | 1,461 | +2 |
| TDU | - | - | - | - | - | no such line in the 14 newest logs |

These are different scenes, versions and GPUs: they do not rank the titles, and a run of 2-6 minutes that still loads
its level does not prove a leak.

- **Black Ops.** The memory does not follow the live textures: 1,141 textures at 4,653 MB, then 1,356 at 7,642 MB
  90 s later. Two other launches of that day reached 6.1-6.3 GB. On 0.1.1391 a verify run on another route stayed at
  3.6-4.8 GB with 942 textures, so it is **not known** whether the growth is still there.
  **Checked the same day on 0.1.1415** (route 1, no verify, no profiler, RTX, scale 2, 200 s): 3.1 GB at 13 s, 5.6 GB at
  most, 4.7 GB at the end: the growth did not come back. The 0.1.1152 launch had the profiler on from 85 to 145 s and its
  largest jumps came during and after it, so the profiler or the older code explains it; not told apart.
- **Fable II.** 4,430 -> 4,557 MB in 150 s of play while textures went 642 -> 892. The last +210 MB came right after
  the profile was written, so they are most likely the profiler's: the 0.1.1326 launch jumps by
  220 MB at the same moment.
- **Split, read, old build** ([2026-11-28-batch-rings](../2026-11-28-batch-rings/NOTES.md), Simpsons): of 1,040 MB the
  renderer added, 512 MB were guest memory's copy in video memory, counted as private, and 384 MB the batches' rings,
  since made to grow on demand. Neither is the host heap.

## What is missing

1. Host allocations by site and thread in game: Fable II, a diagnostic build with the meter's line and the site hook of
   2026-12-13 (`sites/alloc_meter-diag.patch`), or ETW heap stacks, which also show the driver.
2. Black Ops on 0.1.1413 or later, no verify, the route of `codbo_014.log`, 180 s, `ANY360_LOG_ALLOCATIONS=1`.
3. Thread and caller of host functions in the profile's CSV (a change to `profiler.cpp`).
4. Forza 2 and Mirror's Edge A/B logs on 0.1.1413: not there yet when this was written.
5. Heap addresses of Black Ops and Sonic 06; profiles of the five titles that have none; the studio allocators.

## Conditions

Replays ran on lot R under the machine lock with nothing queued on that lane, while an untimed GTA IV launch ran on the
other one. A folder size scan of this session ran from 17:36:19 to at most 17:38:26 on 2026-12-25 and overlapped the
last ~25 s of Fable II's profile (17:34:43-17:36:43). It touched neither the FPS window (120-200 s) nor another
process's files, but it may have slowed that end of the profile. The earlier Fable II profile gives the same share (2.08%).
`tools/` has the scripts.
