# Rows #11 (pipeline lookup) and #14 (Present): results and limit proofs, 2026-12-11

Branch gpu-fn-rthread-v2 (owner gpu-fn-rthread), on Any360 0.1.652 (0f3e2c9) plus gpu-fn-packets' change. Machine:
7800X3D, lane A = RTX 5070 Ti with cores 8-11 (0x0F00), lane B = Radeon iGPU with the small profile 0x5000. Bench
`--bench v2 --scale 2`, uncapped, 3000 frames, 5 alternating runs a variant a scene unless said otherwise. Every lows
A/B ran under `-Lane AB` with no `-Cores` (whole lane, builds paused).

## Row #11: pipeline lookup (`BytesHash<PipelineKey>`, `pipelines_`, `GetPipeline`)

Change: `BytesHash` (layer/gfx/include/any360/gfx/bytes_hash.h) mixes the key's 16-byte pairs independently (a 64x64->128
multiply fold a pair, the pair's position mixed in) instead of FNV-1a over 32-bit words (30 multiplies, each waiting on
the last). Same maps, same keys; `warmed_keys_` and `surfaces_` (row #12) use the same hash.

Tests: `gfx_bytes_hash_tests` (in test.ps1): equal keys equal, all 960 single-bit flips change the hash (32.1 of 64 bits
on average), swapped pairs apart, spread over 1024 and 1031 buckets (at most 11 a bucket), short keys distinct, an
unordered_map of 4096 keys finds each and none of 8192 others. Replays of the reference captures, old hash against new:
city.a360cap 21 of 21 swaps identical, interior.a360cap 70 of 70 identical (`gfx_replay --swaps`, both read).

Micro (`gfx_bytes_hash_tests --bench`, lane A, median of 7 passes, 3 runs in micro/): a 120-byte key,

| keys | hash before | hash now | find before | find now | key == last (floor loop) |
|---|---|---|---|---|---|
| 64 | 20.4-22.9 ns | 6.6-8.6 | 35.7-39.7 | 18.8-21.0 | 10.8-11.3 |
| 512 | 18.8-22.4 | 5.8-8.7 | 40.8-42.5 | 23.8-24.5 | 10.8-11.0 |
| 4096 | 22.2-27.1 | 8.6-9.4 | 46.4-50.6 | 32.5-36.5 | 10.9-11.2 |

Row #12's 16-byte key (micro16-*.txt): hash 1.45 -> 1.08 ns, find unchanged within noise (16 keys 2.9-3.4 -> 3.3-4.6,
256 keys 5.2-5.6 -> 4.6-5.1).

In situ (`ab11-lookups.txt`: pipelines ms x 1e6 / pipeline_lookups, both variants with the diag Timer's two clock reads):
the gpu scene (1504 lookups a frame, those `target_memo_` misses) 38 -> 30 ns a lookup on A, 27 -> 17 ns on B; the
light scenes (3-10 lookups a frame, cold caches) 64-128 -> 47-88 ns. The per-frame drop from the row's 0.056 ms (22 ns x
2500 draws, measured at 0.1.622) to 3 lookups a frame on city belongs to `target_memo_` (07d410d4), not to this change;
claimed here: the cost of each lookup that still happens.

Frame rates and lows (ab11-summary.md, new/base): lane B all 13 scenes within +-1.3% on FPS and lows. Lane A within +-5%
but xma (1% low 0.91) and stream / kernel (+10%). xma rechecked twice: the same order again (ab-recheck: 1% low 611 ->
597, one slow run each side) and the order swapped, new first (ab-swapped-windowed: base 541, new 604). The deficit
follows the slot that runs first, not the binary: harness noise; the renderer's own times are equal (draws 1.344 /
1.349 ms, renderer thread 1.500 / 1.508).

Limit proof. 100x of the row's 22 ns is 0.22 ns, about one cycle: less than one L1 load (4-5 cycles), and a lookup must
read the 120-byte key at least once (two cache lines, four 32-byte loads and compares) to hash it and once more to
compare it with the bucket's key. The new hash's dependent chain is 8 independent multiplies (each 3-4 cycles, run in
parallel) plus the final fold: ~6-9 ns measured including the key's loads; find adds the bucket's pointer chase and the
120-byte compare (19-21 ns at 64 keys, more at 4096 keys from cache misses on the nodes). The only route past this is
not looking up at all: `target_memo_` (already on main) and opt1's Draw skip, which own those draws; opt1 reports its
gain as calls avoided x this row's after-cost (30 ns A / 17 ns B hot, 47-88 ns cold, 19-36 ns in the micro).
Verdict: at limit, 2.5-3x on the hash, 1.4-2x on the lookup.

Where the 30 / 17 ns go, and how often. GetPipeline calls a draw (bench, pipeline_lookups / draws): 0.0012 on city,
xma, stream, jobs, records, kernel, xdk and load (3 a frame of ~2480 draws), 0.0036 on msaa and hdr, 0.0015 on the
exports scenes, 0.59 on gpu (1504 of 2550: that scene changes state between draws on purpose). Draw's `target_memo_`
answers the rest without a lookup (opt1 measures 68-89% hits on the title captures, so 0.11-0.32 lookups a draw there).
A lookup that remains is, at its floor: the hash (6.6-9.4 ns in the micro, the 120-byte key's four loads included), one
bucket probe (the bucket's node pointer, a load that misses only when the map is cold) and one 120-byte compare with
the node's key (the micro's key == last loop, 11 ns with its branch mispredicted half the time). Hash + compare ~ 18-20
ns is the micro's find at 64 keys (18.8-21.0 ns): nothing else is left in it. In situ the diag Timer adds its two clock
reads to both variants (30 ns on A = ~20 ns of find + the reads; B's cores clock differently). A lookup cannot be
skipped when the memo misses: a miss means the 28-word target key changed, and with it, in the gpu scene, the shaders
or the state; telling whether the pipeline is the same as one made before is exactly the hash, probe and compare above
(a last-key memo in front of it would add a 120-byte compare to every miss and hit only when the state repeats).

## Row #14: Present (`Swap` and the presenter)

`Swap`'s timer now covers the frame's end (housekeeping included): 0.0003-0.0007 ms a frame on both lanes, all scenes.
The bench times the presenter's `Present` (`present`) and the part before the frame's blit is recorded (`present_wait`:
the slot's fence, the acquire and its fence). Headless runs present nothing (0). Windowed, `--present-immediate`
(uncapped), city (ab-swapped-windowed, 3 runs a variant):

| lane | FPS | present ms | of which waits | own + driver |
|---|---|---|---|---|
| A (NVIDIA) | 601-621 | 0.139 | 0.007 | 0.132 |
| B (Radeon 0x5000) | 137-138 | 6.02-6.08 | 5.91-5.96 | ~0.11 |

B's present is the GPU-bound frame's back-pressure (the slot fence waits for the Radeon). A's 0.13 ms sampled
(prof-present-windowed-immediate.txt, 20 s, 3.09 processors, ~600 FPS): Present's and RecordFrameBlit's own lines 0.0%;
their calls into the driver 0.5% (presenter.cpp:307, the queue mutex and vkQueueSubmit, 0.4%; :318 vkQueuePresentKHR,
0.1%) = 0.026 ms of CPU a frame; the rest is the calling thread blocked in the driver.

Limit proof: what Present runs of its own (recording a barrier, a clear, a blit and a barrier into one command buffer)
is below the profile's resolution (< 0.001 ms); the cost is the two driver calls a frame needs (one submit, one
present), which no recording change removes. 100x of the row (0.13 ms -> 1.3 us) is below one vkQueuePresentKHR.
Verdict: at limit. Open, not this row: the queue mutex shared with the renderer's submits (0.4%) could be measured for
contention once the submit thread changes.
