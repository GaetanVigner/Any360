# Guest heap profile: a per-thread size-class pool for the titles' heaps is a no-go

Question: would a per-thread size-class pool behind the titles' allocators (the XDK heap: RtlAllocateHeap,
RtlFreeHeap, RtlReAllocateHeap, RtlSizeHeap; the C runtime's malloc/free/realloc; XMemAlloc/XMemFree), the pattern of
the FFmpeg pool (2026-12-13-xma-ffmpeg-heap), gain anything in game?

Answer: no. Over a launch the three titles spend at most 5 ms in all of those together, and no two threads were ever
inside one of them at once. What does cost is the physical allocation under XPhysicalAlloc and XMemAlloc
(MmAllocatePhysicalMemoryEx, any360::sys MemoryManager::AllocatePhysical): 45-100 us a call, about 160 ms of Crackdown's
loading and 90 ms of TDU's start. That is the next item; this archive closes the pool.

## How it was measured

A counter wrapped around each allocator entry of each title (tools/heap_probe.cpp, the addresses in
tools/<title>_table.inc, found from the call graph with tools/entries.py: the three titles link the same XDK heap code).
Each entry gets, second by second: calls, nanoseconds inside (the original function timed around), calls that found
another thread already inside (overlap), calls over 20 us, a log2 size histogram, the threads and heap handles seen.
The probe was added to each title's own build settings in a separate build folder (tools/build_probe.ps1,
tools/build_sim_probe.ps1, CMAKE_PROJECT_<title>_INCLUDE: no title source changed), against Any360 0.1.799, one
launch a title (tools/probe_run.ps1, lane A). tools/summarize.py makes the summaries. The wall time around each call
includes the counter's two clock reads (~40 ns).

Earlier sampling profiles (2026-12-12 study, branch guest-heap-study-dropped) had found the XDK heap and the C runtime
below 0.03 ms/s in Crackdown and absent from TDU's menus; Simpsons could not be measured then (the profiler crash fixed
in 0.1.799). The counters confirm it and add the loading screens and Simpsons.

## Per title (raw: <title>/heap_probe.tsv, summary: <title>/summary.txt)

Simpsons, 210 s, from start through the loading screens into gameplay (60 FPS, ~21k draws a second):
- RtlAllocateHeap 27 calls (~1.5 us), RtlFreeHeap 5, RtlReAllocateHeap 4, RtlSizeHeap 378 (at start, 41 ns);
  C runtime malloc 11, free 5 (those go through RtlAllocateHeap/RtlFreeHeap and are part of the counts above).
- ~30 heap calls over the whole launch: the game serves its allocations from its own heap.
- malloc/free themselves take 20-400 us a call against ~1.5 us for the heap call inside (something in the C runtime's
  wrapper); at 11 calls it costs nothing here, noted for a title that calls malloc often.

Crackdown, 150 s, start, loading (to ~45 s) and city gameplay at 60 FPS:
- RtlAllocateHeap 703 calls (7.2 us mean, one slow call; median ~130 ns), RtlFreeHeap 598 (250 ns), RtlReAllocateHeap 8,
  RtlSizeHeap 2346 (29 ns); malloc 691, free 595, realloc 8 (on top of the heap calls). All during loading:
  ~5 ms in all. None in gameplay.
- The game's own allocator (82381650 alloc, 82380C78 free; title code, not the XDK's): 129k allocations during
  loading (250 ns), 1.66M frees (133 ns, most on null or pooled blocks); in gameplay ~1550 frees a second
  (~26 a frame, 0.2 ms/s).
- XPhysicalAlloc: 2035 calls during loading, 80 us mean (1847 of them over 20 us), ~160 ms; ~2 a second in gameplay
  at 45 us (0.1 ms/s).

TDU, 150 s, start and menus:
- RtlAllocateHeap 3458 calls (390 ns), RtlFreeHeap 2685 (320 ns), RtlReAllocateHeap 3, RtlSizeHeap 204: ~2 ms in all.
- XMemAlloc 966 calls, ~97 ms, nearly all of it in the first seconds and in the calls that go to
  MmAllocatePhysicalMemoryEx (the large ones); XMemFree 7.
- The game's allocator (8244DFF0, 8244DF80): 2.9k calls, ~2 ms.

Lock contention: the overlap counter stayed at 0 on every XDK heap and C runtime entry in the three titles (40 overlaps
in 1.66M of Crackdown's own frees).

## Verdict

Pool: the ceiling of the gain is the time spent, under 5 ms a launch and under 0.01 ms/s in gameplay on all three
titles; no contention to remove. No-go, no code.

Next: MmAllocatePhysicalMemoryEx (any360::sys) at 45-100 us a call.
