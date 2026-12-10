# D3D ring/segment natives: limit proofs (2026-12-10)

## Method

- `host_d3d_ring_bench` (ctest, `layer/host/rexglue/tests/host_d3d_ring_bench.cpp`) runs each native on a 16 MB
  guest arena, 2^21 calls per run, median of 9 runs; the per-call state reset is timed alone and subtracted.
- The bench diffs guest memory to find the bytes each native writes; a check replays those stores and compares
  them with the native's memory (22 checks, 0 failed).
- Bound = call floor (an empty native called through a pointer, reading r3/r4, writing r3) + the same output bytes
  written with 32-byte AVX2 load/store pairs. No native can do less work than that: it must be called and it must
  write its packet.
- Three quiet runs under the lane-A machine lock (`bench/bench-{1,2,3}.txt`); LIMITS.md uses the median.

## Ceilings

Ceiling = title time (index) / bound. The best possible native stays under 100x for every row:

| Function | Title (ns) | Bound (ns) | Ceiling |
|---|---:|---:|---:|
| Chain segment | 12.5 | 2.99 | 4.2x |
| Fence (PM4) | 28.8 | 2.18 | 13.2x |
| Fence (records) | 28.8 | 2.44 | 11.8x |
| Segment end (PM4) | 33.8 | 3.30 | 10.2x |
| Segment end (records) | 25.0 | 3.30 | 7.6x |
| Swap packet (PM4) | 60.0 | 5.48 | 10.9x |
| Swap packet (records) | 60.0 | 5.86 | 10.2x |
| RingAlloc | 11.3 | 1.95 | 5.8x |

100x would need calls under 0.6 ns, below the cost of one indirect call.

## Harness note

The index title/native times come from the in-game self-test (`d3d_selftest`), which times 8 calls with a 1.25 ns
clock grain and a register-restore overhead; the micro-bench times 2^21 calls. Native times differ between the two
(e.g. Swap PM4 35-46 ns in game, 26.6 ns in the bench): the bench is the precise one, the self-test is the
against-the-title reference. The ceilings use the index title time against the bench bound.

## In-game check

`selftest/rec-{false,true}-{1,2}.txt`: Crackdown, NVIDIA, records off and on, twice each. Swap packet, Fence,
Segment end and Chain segment: 3000 calls each, 0 different. Swap packet declines 170-176 calls when make_room
returns a segment too short (it then leaves the call to the title).

## Open

- Swap packet runs at ~5x its bound and Segment end at ~3x; rewriting them as straight stores of a prebuilt packet
  could move them toward "at limit". Not needed for the rule (ceiling < 100x).
- Make-room (sub_826BB408) is the title's function, not a native here; it has no index row.
