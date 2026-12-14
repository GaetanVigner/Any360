# 4-byte compact function table: notes

## Decision: adopt the 4-byte format

Adopted on 2026-12-11, weighing the gains against the loss:
- **Loss:** on vtable calls with the table in cache, the 4-byte table costs about 1 cycle more (0.7-2.3%).
- **Gains:**
  - cold calls are 4-13% faster;
  - TDU runs about 1 FPS faster, with a better 1% low;
  - each title's table is half the size (Crackdown 20.7 → 10.4 MB, Mirror's Edge 25.3 → 12.7 MB, Simpsons 22.3 → 11.2 MB). The runtime commits and zeroes the whole table, so it is resident; it lives in guest memory (a shared mapping), so the gain shows in the working set, not in private memory. Simpsons at 1440p: peak working set -10.6 MB with no overlap across 5+5 launches; at 2 cores the peak working set, sampled every 2 s, moves by about ±10 MB from launch to launch and hides it (20 launches, 1645.0 → 1644.1 MB).

## Microbench: 8-byte vs 4-byte table, warm and cold

All results come from one binary in one lane A ticket on cores 8-11 (`tools/dispatch_archive_runs.ps1`), 3 runs × Crackdown and Mirror's Edge layouts. The bench's two loops differ only in the table load and its decode, plus register renaming; no spill or reload remains (`asm/`, `*_8byte_vs_4byte.diff`). Neither table allocates (0 allocations, 0 bytes a call).

Warm (table in cache): 8-byte / 4-byte time, median of 6 runs (`tools/warm_ratios.py`):

| Distinct targets | Register target | Vtable target |
|---|---|---|
| 1 | 0.998 | 0.999 |
| 16 | 1.070 | 0.977 |
| 1,024 | 1.080 | 0.993 |
| 65,536 | 1.052 | 0.981 |

- **Register targets:** the 4-byte table is 5-8% faster.
- **Vtable targets:** the 4-byte table is still 0.7-2.3% slower, at most about 0.25 ns, or 1 cycle. That is the cost of decoding the entry (sign-extending load, then adding the anchor), and it sits on the vtable load's dependency chain.

An earlier binary showed 5-9% here, but that came from a bench spill, now fixed.

Cold (table from DRAM, a 192 MB read before each batch), 256 alternating pairs a run, 8-byte minus 4-byte:

| Targets | Register target | Vtable target |
|---|---|---|
| The title's own function entries | +1.7 .. +2.3 ns (+8.6 .. +11.6%) | +1.27 .. +1.47 ns (+3.6 .. +4.0%) |
| Uniform over 65,536 | +2.5 .. +2.6 ns (+12.3 .. +13.3%) | +1.5 .. +1.9 ns (+4.3 .. +5.0%) |

All 12 cold pairs show the 4-byte table ahead. Halving the table halves the cache lines a cold call touches.

Limit (LIMITS.md): the floor is a host pointer call with no table, which cannot be reached because the guest keeps 32-bit guest addresses. Ceiling of the 8-byte reference over that floor: 1.16-2.13x warm, 3.17-3.58x cold, under 100x in every row.

## In-game A/B

TDU (`ab_tdu.txt`): table format 8 vs 4 bytes, same patched runtime. 5 launches a side, lane AB, cores 0xFF, 1440p uncapped, 300 s each, steady periods after 185 s:

| | 8-byte | 4-byte | z |
|---|---|---|---|
| Average FPS | 89.6 | 90.6 | -6.1 |
| 10% low | 84.0 | 85.6 | -6.6 |
| 1% low | 70.9 | 71.4 | -1.9 |
| Private memory (log) | 4,047 MB | 4,045 MB | |

There were no crashes and no table entry out of the anchor's reach. Load time from table set-up to the next log line: 48 ms vs 49 ms (median).

Simpsons, 1440p (`ab_simpsons.txt`): stock fork (8-byte table, stock runtime) vs patched fork (4-byte table, patched runtime), on the fork's committed generated code plus `tools/simpsons_compact_transform.py`, built against Any360 0.1.738 (`tools/simpsons_build.ps1`, Invoke-Build + Assert-FreshBuild). 5 launches a side, lane AB (builds paused), cores 0xFF, 1440p uncapped, 300 s each, steady periods after 185 s:

| | 8-byte | 4-byte |
|---|---|---|
| Average FPS | 477.4 | 478.4 |
| Median FPS | 478.8 | 478.9 |
| 10% low | 466.8 | 468.0 |
| 1% low | 400.7 | 408.1 |
| Private memory (log) | 2,624 MB | 2,624 MB |
| CPU, % of the 8 allowed | 20 | 20 |

No crashes. The scene is GPU-bound (GPU 97-100 %, CPU 20 % of the 8 cores), so this run cannot show the dispatch cost: no difference beyond noise. A 2-core run (CPU-bound) follows.

Simpsons, 2 cores (`ab_simpsons_2c_10x10.txt`, CPU-bound: CPU 91-92 % of the 2 allowed cores, GPU 74 %): same binaries, affinity 0x03, 10 launches a side in two alternating sets of 5+5, steady periods after 185 s. Per launch, 4-byte minus 8-byte (`tools/per_launch_t.py`):

| | 8-byte | 4-byte | per-launch t |
|---|---|---|---|
| Average FPS | 354.6 | 355.3 | +0.13 |
| Median FPS | 358.6 | 356.9 | -0.30 |
| 10% low | 272.7 | 275.0 | +0.89 |
| 1% low | 221.8 | 228.2 | +1.64 |
| Peak working set (runner) | 1645.0 MB | 1644.1 MB | |

No crashes. FPS is neutral (every per-launch t within ±1.7); the 8-byte side has the two worst dips (111 and 159 FPS 1% low in one period). Decision: the 4-byte table lands in the SDK runtime for its memory (11 MB smaller by construction, measured at 1440p), FPS neutral.

Smoke runs: Mirror's Edge with the 4-byte table, clean (30 FPS at the title's cap, peak working set 1,673 MB). WWE built with the 4-byte table but was not launched.

## Tests

- `host_dispatch_table_tests` (with the private SDK install as reference SDK) places a function beyond ±2 GB of the anchor and checks that it falls back to the resolve path: 0 failing checks.
- `sys_dispatch_table_tests` checks the entry format: near functions round-trip through their offset, far and null functions get no entry, and the compact table is half the 8-byte one. 0 failing checks.
- `host_dispatch_table_tests` also checks override coherence: entries written through the reference runtime's `SetFunction` decode back to their functions.

## The patched runtime's 8-byte path costs the same as the stock one

This is needed to read the TDU A/B, which runs both sides on the patched runtime (BUILDS.md).

The per-call path does not go through the runtime DLL. `bctr`/`bctrl` dispatch is the `REX_CALL_INDIRECT_FUNC` macro, which is expanded into the title executable. The DLL is entered only:
- at set-up, through `InitializeFunctionTable` and `SetFunction`;
- on a table miss, through `ResolveIndirectFunction`.

Comparing what each of these runs for an 8-byte module (from 0133-compact-function-table.patch):

| Code | Stock | Patched, 8-byte module |
|---|---|---|
| `REX_CALL_INDIRECT_FUNC` / `REX_LOOKUP_FUNC` (in the exe) | 8-byte load | unchanged: the stock macro is kept verbatim in the `#else` branch of `_indirect_call.inja`, and `REX_COMPACT_DISPATCH` is defined only in a compact module's pch |
| Generated code | stock | identical: TDU's 8-byte tdu_init.cpp / tdu_pch.h contain no compact-table reference |
| `ResolveIndirectFunction` (table miss) | stock | unchanged (not touched by the patch) |
| `InitializeFunctionTable` (once a module) | table size | + one anchor lookup under a mutex, in a list with one entry for each compact module |
| `SetFunction` (once a function, at load) | 8-byte store | + one `if (anchor)` test |

The microbench (`cpu_dispatch_bench`) builds this same call sequence into its own executable and does not load the runtime DLL. Running it against the stock and patched DLLs would measure the same code twice, so the comparison above replaces that run.

The patched path adds work only at load: one test for each function registered, plus one lookup for each module. The per-call 8-byte cost is the same instruction sequence in both runtimes.
