# Bounds of the watched-write path (#3) and the resolve write-back (#4)

Draft. The rows below are what the micro-benches and the in-situ bench mode show. Two runs are still queued and can
change the verdict: the full bench on both lanes, and TDU's clean CPU% check (parked CPU 72 -> 77% of a core on one
launch a side, being retested with builds paused). Details and method in NOTES.md.

Bound = the larger of (a) the same bytes moved by memcpy (same core, same warm or cold state), and (b) the function's
own core loop alone (same tables, same stores, nothing else) for #4; the detection floor (exception round trip +
protection changes in 3 views) for #3. Write-back numbers: 600a2589, micro-wbab/wbab-600a.txt and wbab3-600a.txt,
3 unlocked runs, the quietest first with the range of the others; µs a call.

| Function | Case | Bound | Any360 (600a2589) | Main (d3649ab) | At bound? | Basis |
|---|---|---:|---:|---:|---|---|
| WriteBackTiled | 1280x720 colour, warm | 120 µs (memcpy) | 88 (88-125) | 362 (362-535) | yes, 0.73-1.01x | bytes |
| WriteBackTiled | 1280x720 colour, cold | 135 µs (memcpy) | 188 (188-423) | 395 (395-641) | 1.40x | bytes (DRAM, 27 GB/s) |
| WriteBackTiled | 256x256 colour, warm | 5.0 µs (core loop) | 6.8 (6.8-10.8) | 29.6 (29.6-46.7) | 1.1-1.35x core | instructions |
| WriteBackTiled | 256x256 colour, cold | 6.8 µs (memcpy) | 9.2 (9.2-34.6) | 30.2 (30.2-48.8) | 1.35x | bytes |
| WriteBackTiled | 512x128 colour, warm | 5.0 µs (core loop) | 6.4 (6.4-9.4) | 26.9 (26.9-41.7) | 1.1-1.35x core | instructions |
| WriteBackTiled | 64x64 colour, warm | 0.31 µs (core loop) | 0.61 (0.60-1.10) | 2.63 (2.63-4.18) | no: +40 cycles a row pair | row-pair setup, ≤2.4 µs a frame in situ |
| WriteBackTiled | 64x64 8-byte, warm | - | 1.01 (1.01-1.71) | 5.24 (5.24-7.99) | as 64x64 colour | row-pair setup |
| WriteBackTiled | 64x64 float24 depth, warm | - | 1.64 (1.64-2.78) | 9.14 (9.14-15.4) | conversion-bound | 4 values a group, scalar edge lanes |
| WriteBackTiled | 1280x720 unorm24 depth, warm | 120 µs (memcpy) | 301 (296-449) | 2177 (2177-3348) | 2.4x bytes | conversion (7.2-11x main) |
| WriteBackTiled | 16x16 | - | 0.42-0.54 | 0.39-0.70 | per-call overhead | parts of a row, bounds |
| Watched write | one exact page | 4.42 µs (arm + fault + open, 3 views) | 4.4 µs | 4.4 µs | yes | detection floor |
| Watched write | 256 KB texture rewritten a frame | 35 µs (protect RO + RW, 3 views) | 36.6 µs (one span fault) | 200 µs (64 page faults) | yes, 1.04-1.06x | detection floor |

In situ (bench mode, lane B, 48bffe6, before 600a2589's inlining): write-back CPU a frame, gpu 71-74 -> 47-50 µs,
exports 39-41 -> 25-31, city 31-33 -> 24-29. Watched writes a frame: bench 64-80 -> 1-3; Simpsons and TDU gameplay
1.3-6.2, all exact pages (unchanged, each a page by necessity).

Open, not part of these rows:
- #4 GPU copy on Radeon: 40-80 µs for 256 KB, under the iGPU's bandwidth; its fixed floor (a tiny copy's timestamp)
  is not measured yet.
- Source prefetch for cold mid-size write-backs: micro gain, in-situ A/B pending, not shipped.
- Faults on pages none of our watches armed (Simpsons and TDU loading and menus, 31-96 a frame): another source.

Pending before the verdict is final: the full bench, lanes A and B (FULL_BENCH in NOTES.md), and TDU's CPU% check.
