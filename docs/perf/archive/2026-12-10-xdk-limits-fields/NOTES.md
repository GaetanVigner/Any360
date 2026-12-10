# 2026-12-10: XDK natives at their limit (state fields, XAudio fill, rows under 100 call floors)

Rule: each function is at least 100x faster than its reference (here the title's own code, timed by the in-game
D3D self-test), or an archived proof shows that 100x cannot be reached. This archive holds the proof for 179 rows of
the "D3D native against the title" measure; LIMITS.md is read by `tools/perf_index.py`.

## Method

`xdk_limit_bench` (layer/xdk/tests/xdk_limit_bench.cpp), RelWithDebInfo, clang -O3, Ryzen 7 7800X3D, pinned to
cores 8-11 under the machine lock (lane A), 2^21 calls a run, best of 7 runs, 0 allocations.

- **Call floor.** An empty non-inlined function with the natives' signature, called through the same function
  pointer: 1.006 ns (4.98 cycles at the measured 4.95 GHz). No native bound in place of a title function can cost
  less than the call that reaches it.
- **Work.** Per field shape, the loads, stores and ops the semantics need (read the word, insert the bits, write it,
  set the dirty bit), over the core's widths: 3 loads, 2 stores, 6 ops a cycle. It stays under the floor for every
  shape (0.14 to 0.54 ns).
- **Bound** = max(call floor, work). **Ceiling** = title ns / bound: the most speed any rewrite could reach.
- **Bandwidth (XAudio fill).** Bytes written / the fastest in-cache store rate the host reaches (best of memset,
  16-byte and 32-byte store loops): 149-156 B/ns.

## Results

- **94 state fields** (render, sampler, wrap, HiZ setters and getters): 1.7-2.9 ns against the 1.006 ns floor. The
  title's times are 2.5-6.3 ns, so the ceiling is 2.5-6.3x: 100x cannot be reached. Skipping the dirty-bit store
  when the bits are already set measured no gain and was dropped.
- **XAudio fill** (4-byte pattern over 256-4096 floats): 32-byte stores, aligned to 32 bytes past the first, when
  the host has AVX and FMA (unaligned 32-byte loop for an address not 4-byte aligned; the scalar loop otherwise).

  | floats | before (ns) | after (ns) | bound (ns) | % of bound | title (ns) | ceiling |
  |---:|---:|---:|---:|---:|---:|---:|
  | 256 | 17.5 | 19.2 | 6.9 | 36 | 236.3 | 34x |
  | 512 | 26.6 | 17.8 | 13.5 | 76 | 476.3 | 35x |
  | 1024 | 69.2 | 35.2 | 26.7 | 76 | 985.0 | 37x |
  | 2048 | 140.8 | 62.7 | 52.7 | 84 | 1923.8 | 36x |
  | 4096 | 285.2 | 116.4 | 107.6 | 92 | 3787.6 | 35x |

  2.4x faster at 4096 on the host (xdk_limit_bench_before_fill.txt is the run before the change). The in-game
  speed in the index (15.7x) is the self-test's measure of the old code until the next in-game run.
  Tests: xdk_xaudio_tests 15355 checks, 0 failing, with a new case over offsets 0-35 and counts 0-69 (tails, head
  alignment, unaligned addresses).
- **80 rows under 100 call floors** (title time under 100.6 ns): their ceiling is under 100x whatever the code.
  Any360 ns comes from the in-game self-test row of the index. Some of these sit well above the floor (ApplyScissor
  30 ns against 1 ns) and stay candidates for speed work, but the rule is met.

## Left out

- CRT rows inside the D3D measure (`_add_exp`, `_finite`, `_isnan`, `_sptype`, `wcscmp`): fx-crt.
- Ring and segment natives (Chain segment, Segment end, Fence, Swap packet, RingAlloc): cd-linux-freeze.
- 22 rows with a title time over 100 floors (Vertex fetch patch, Replay, Resolve, dirty constants and words, Clear
  target, uploads, Draw*, Shader link, bool constants): next step, each with its own bound.
