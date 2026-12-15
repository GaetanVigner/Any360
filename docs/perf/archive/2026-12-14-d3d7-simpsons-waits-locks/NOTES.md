# D7 Simpsons: the ring's waits and locks native (2026-12-14/15)

Any360 0.1.773 (branch simpsons-d3d7), The Simpsons Game branch simpsons-d3d7, NVIDIA, 1280x720, menus.

## What runs natively

| Function | Simpsons | Any360 native |
|---|---|---|
| D3D_RingMakeSpace (the kick) | sub_82457CC8 | `d3d_draw::Kick` |
| D3D_BlockOnFence | sub_824574B8 | `d3d_draw::BlockOnFence` |
| D3D_BlockUntilIdle | sub_82458080 | `d3d_draw::BlockUntilIdle` |
| D3DVertexBuffer_Lock | sub_824418A0 | `d3d_draw::VertexBufferLock` (Any360's `ResourceLock` on the title's D3dLayout) |
| resource unlock | sub_82441470 | `any360::xdk::D3dResourceUnlock` (fx-xdk's native, reused) |
| D3DVertexBuffer_Unlock | sub_824419A0 | `any360::xdk::D3dVertexBufferUnlock` (fx-xdk's native, reused) |

D3DResource_LockCpu (sub_82441238) called directly is not bound: 0.95x in game (median 420 against 400 ns, two
10-ns ticks over ~3,200 calls a side; the run before this one gave 520 against 480). Its native `ResourceLock` runs
inside D3DVertexBuffer_Lock, where the lock is 1.60x. The direct calls' time is a GPU fence wait both sides make.

The layout: main's `owner_thread` / `pending_range` fields (Simpsons 10888 / 11816) replace this branch's former
`lock_thread`; `titles/*/d3d_layout.json` renamed to match and the generated layouts regenerated.

## In-game bench (`ingame/ring_bench.txt`)

`--simpsons_ring_bench`: each outermost call runs the native or the title's code, drawn at random; the calls it
makes run on the same side; times are TSC (4.2 GHz) with the nested calls' bookkeeping removed, keyed by caller.
Medians are multiples of 10 ns (the bench's tick), so ratios near 1 are a tick or two. The counters keep the first
262,144 samples a side.

| Function (caller) | Title ns | Any360 ns | Ratio |
|---|---:|---:|---:|
| RingMakeSpace (none) | 2690 | 2459 | 1.09x |
| BlockOnFence (none) | 130 | 40 | 3.25x |
| D3DVertexBuffer_Lock (none) | 80 | 50 | 1.60x |
| resource unlock (none) | 130 | 40 | 3.25x |
| D3DVertexBuffer_Unlock (none) | 50 | 10 | 5.02x |
| KickOff (RingMakeSpace) | 2000 | 1810 | 1.10x |
| SegmentClose (RingMakeSpace) | 310 | 230 | 1.35x |
| AddCallsToPrimaryBuffer (KickOff) | 170 | 90 | 1.89x |
| LockCpu (none), not bound | 400 | 420 | 0.95x |

BlockUntilIdle ran once in 150 s, on the title's side: its native is checked by `host_d3d_ring_tests` (6000
cases against the title's model, 2759 wait steps), not yet in game.

`ingame/ring_bench-vb-lock-copy.txt` is the run before the VertexBufferLock fix: it copied the whole PPCContext
for the inner lock; it now sets the registers in place and puts them back if the lock declines.

| D3DVertexBuffer_Lock | Micro-bench (ns) | In game, title / Any360 (ns) | Ratio in game | Output bytes | Host allocations |
|---|---:|---:|---:|---:|---:|
| Before (PPCContext copy) | 56.86 | 130 / 140 | 0.93x | 16 | 0 |
| After (registers in place) | 17.26 | 80 / 50 | 1.60x | 16 | 0 |

Micro-bench: host_d3d_ring_bench, VertexBuffer lock (merge), bound 3.28 ns; in game: 262,144 calls a side each
run (the title's side moved between the two runs; the ratio is the measure).

## Kicks with natives on and off (`ingame/kicks-on-off.txt`)

Two 70 s launches, ring natives on then off: 24.7-26.8 kicks a frame on, 28.0-28.8 off, 30 FPS both. The
natives hand the segments to the command processor directly (62.6 command buffers a frame) instead of through the
title's ring; they add no kicks.

## Memory

The natives allocate nothing (stack and guest memory only). Output bytes per call: `bench/` (bytes column).

## Tests

`host_d3d_ring_tests.txt`: 170,676 checks, 0 failed (Kick, BlockOnFence, BlockUntilIdle 6000 cases each; LockCpu,
VertexBuffer_Lock, unlock, VertexBuffer_Unlock 1500 each, 114 kicks, 110 merges, 857 flushes).

## Limit proofs

### Method

`host_d3d_ring_bench` (rows added here: Resource lock merge/packet, VertexBuffer lock, BlockOnFence passed), three
runs under the lane-A lock on cores 8-11 (`bench/ring-bench-{1,2,3}.txt`), median of 3. Bound = call floor + the
output bytes in 32-byte AVX2 stores, as in 2026-12-10-d3d-ring-limits. The bench now passes one static D3dLayout
instead of building one a call (Segment end 13.6 -> 6.9 ns, BlockOnFence 13.8 -> 5.0 ns: that was the bench).

| Row | Any360 (ns) | Bound (ns) |
|---|---:|---:|
| BlockOnFence (passed) | 5.04 | 1.06 |
| Resource lock (merge) | 13.07 | 2.55 |
| Resource lock (packet) | 27.11 | 3.48 |
| VertexBuffer lock (merge) | 17.26 | 3.28 |

### Ceilings

Ceiling = title time in game (the table above, 10-ns ticks) / bound:

| Function | Title (ns) | Bound (ns) | Ceiling | Verdict |
|---|---:|---:|---:|---|
| RingMakeSpace (the kick) | 2690 | 2040 | 1.3x | limit < 100x |
| D3DVertexBuffer_Lock | 80 | 3.28 | 24x | open: 17.26 ns, 5x its bound |
| BlockOnFence | 130 | 1.06 | 123x | open: the title's 130 ns is a median over passed and pending fences (a pending one waits on the GPU); on a passed fence the native is 5.04 ns |
| BlockUntilIdle | GPU drain | GPU drain | 1x | a wait on the GPU |

The locks stay above their bound by their atomics: the lock count's CAS and, on the merge path, the pending
range's 64-bit CAS (fx-xdk measured one CAS at 3.9 ns); the bound's plain stores leave them out.

- The kick must call KickOff and SegmentClose (2026-12-03 / 2026-12-10 proofs), which take 1810 + 230 ns of the
  native's 2459 in game: with no time of its own it could not go under 2040 ns.
- BlockUntilIdle writes a fence and waits for the GPU to pass it: its time is the GPU's, whatever the CPU side.
- BlockOnFence's title time is a median over passed and pending fences; on a pending fence the wait is the GPU's.
- The resource unlock and D3DVertexBuffer_Unlock reuse fx-xdk's natives, at their floor
  (2026-12-12-xdk-vertex-buffer-unlock: one CAS).
