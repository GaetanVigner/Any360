# Guest heap study (arenas and pools, candidate 1): no-go, measured

## Question

Do the XDK's heap (RtlAllocateHeap / RtlFreeHeap / RtlReAllocateHeap / RtlSizeHeap), XMemAlloc / XMemFree and the title CRT's malloc / free / realloc cost enough to justify a native on any360::sys?

They run as translated PPC under their own locks in every title. None of them is imported from xam (`db/system_calls.json`: no title imports them), so each title links its own copy.

## Where they are (`tools/callgraph.py`, `tools/query.py`)

The call graph comes from each title's generated C++. `*/heap_candidates.txt` lists the functions that call the virtual and physical memory exports, then the functions with the most distinct callers whose callees take a critical section.

| | Crackdown | Simpsons | TDU |
|---|---|---|---|
| RtlAllocateHeap (critical section, NtAllocateVirtualMemory, KeBugCheckEx; 1160 lines) | 82749258 (6 callers) | 824371F0 (17) | 82699550 (8) |
| RtlFreeHeap | 82749B40 (5) | 824384B0 (14) | 8269A810 (5) |
| RtlReAllocateHeap | 82749E28 (2) | 82438A58 (5) | 8269ADB8 (4) |
| CRT malloc / free / realloc | 82ABB658 (24) / 82AB81A0 (35) / 82AC18F8 | 82A3E6D0 (73) / 82A3EA40 (63) | through 8269B978 / 8269BA10 (XMemAlloc / XMemFree shape, 60 / 84 callers) |
| The game's own allocator | 82381650 (1500 callers), 82380A78 / 82380C78 (own critical section) | operator new 822377E8 (571 callers) over the CRT | 8244DFF0 (1145 callers, own critical section) |

The XDK heap has few direct callers in every title: CRT wrappers and a handful of game sites. The allocations that matter go through each game's own allocator.

## What they cost

The function profiler (`--any360_profile_seconds`, every thread's stack every 2 ms) was run on short launches, with their own user data, under the machine lock (lane AB). `tools/profile_titles.ps1` launches them and `tools/analyze.py` reads the profiles. Each family's own time is summed per function, so no function is counted twice.

- **Crackdown**, city route, seconds 60-140, build crackdown-fxxdk of 2026-12-11 (`crackdown/families.txt`; title functions 492 ms/s of one core):
  - XDK heap (82747400-8274A800) and CRT malloc / free / realloc: never sampled, so under 0.03 ms/s (one sample is 2 ms over 80 s).
  - XPhysicalAlloc / free / protect: 0.04 ms/s.
  - The game's allocator: 0.63 ms/s, 0.13% of the title's time.
  - The 2026-11-19 profile of the same route (`families_2026-11-19_run1.txt`) agrees: game allocator 0.47-0.71 ms/s.
  - Its call counts (docs/perf/archive/2026-11-19-profile) give alloc 82380A78 1540 calls/s and free 82380C78 1577 calls/s. That is about 25 a frame at 63 FPS, about 270 ns a call.
- **TDU**, menus and the trailer, seconds 40-100 (`tdu/families.txt`; title functions 189 ms/s): no allocator function was sampled.
  - TDU has no scripted route into a race: gameplay needs someone driving.
- **Simpsons**: not measured.
  - On the recomp-win build of 2026-12-10, the profiler crashed the title twice, 35-40 s into its window, on the profiler's own thread: access violation at simpsons.exe+0xFA690.
  - A 25 s window completed (`simpsons/profile.*`), but symbolized nothing: no title function, and the kernel's waits were not recognised, so every sample counted as running.
  - Offline symbolization needs the image base of that run, which was not logged.
  - Separate follow-up: the profiler on Simpsons builds.

## Decision: no-go

| Measured now | Expected gain | Verdict |
|---|---|---|
| Crackdown: XDK heap + CRT under 0.03 ms/s, physical allocations 0.04 ms/s; TDU menus: nothing sampled | At most the time measured: under 0.01% of a frame | no-go |

- **Not built:** the lock contention and size histograms the study also asked for. They only matter for a "go", and building them needs a counting build of each title.
- **Where the allocation time is:** in each game's own allocator, title code under the title's own lock (0.13% of Crackdown's title time). It is not a generic XDK function, so it is outside any360::sys's scope (natives are for every title).
- **Simpsons is the open risk.** Its operator new goes through the CRT heap (82A3E6D0 → 824371F0), so it is the title where the XDK heap could show up. Measure it once the profiler works there.
