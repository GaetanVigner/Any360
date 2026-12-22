# d3d-limits-2: the D3D state getters are not bound; the rows with more work than a field

Follows 2026-12-22-d3d-limits-1 (same bench, `host_d3d_limit_bench`, same method: NOTES.md there). The owner's rule:
every native at least 1x the title's own code. In d3d-limits-1, 46 of the 51 getters (the field getters
`Field<kGet*>` and `GetRenderState<S>`; GetRenderState_BlendFactor apart) were 0.1-0.3 ns slower than the title on
both lanes, the other four at parity, and their check-free work floor was already at or above the title's time.

## Part 1: the getters

### The experiment: the layout as a constant of the build

The native reads the device's field offsets from the title's layout, set at run time (`g_d3d_layout`), where the
title's code has them as constants. To test whether constants close the gap, the bench built every getter a second
time with the layout as a compile-time constant (`Field<F, &kBuildLayout>`, `GetRenderState<S, &kBuildLayout>`, the
offsets folded into the code: the form a generator emitting each title's handlers from its d3d_layout.json would
give) and its check-free work floor the same way, plus the title side's call floor (an empty model through
`RunModel`) and the bench built with `-falign-functions=64` against code-placement noise. Both getters checked 0
different on 256 calls (`check-build-layout.txt`). Five runs on each lane (`experiment-laneA-*.txt`: cores 0x0F00;
`experiment-laneB-*.txt`: cores 0x5000), the fastest run's median against the title's in the same run, geomean over
the 50 getters of the five runs' medians:

| Lane | Run-time layout: slower than the title | geomean | Constant layout: slower than the title | geomean |
|---|---:|---:|---:|---:|
| A | 44 of 50 | 0.949x | 47 of 50 | 0.948x |
| B | 40 of 50 | 0.947x | 37 of 50 | 0.945x |

The constant layout gains nothing. What sets the time is the call itself: the native's call floor (an empty handler
of the binding's signature, about 2.1 ns) sits 0.1-0.3 ns above the title model's call floor (about 1.95 ns), the
size of the deficit, and the getter's work (one load, a byte swap, a shift and a mask) hides under it. Rows with the
same code shape (Field_GetRenderState_Wrap1 ... Wrap7) spread from 0.93x to 1.06x from one run to the next: at
parity the per-row rule falls on either side by chance. A getter at parity gains nothing over the title's code.

### The change

The getters are not bound: `Field<F>` with a reading descriptor (`F.Reads()`) and `GetRenderState<S>` say
`kTitleCode`, and `D3dState<Kind>` of such a kind is the title's own function (`return original(ctx, base)`, in every
mode), through the names the titles already bind. The titles' bindings (`REX_HOOK_RAW` with the original as a
constant) inline to a direct jump to the title's code. The natives stay in `d3d_state.h` with their unit tests
(`xdk_d3d_state_tests`) and the bench keeps timing them on their own (its Bound column: "no (the title's code runs)";
`tools/perf_index.py` gives these rows the status "not bound"; `tools/library_progress.py` no longer counts them as
bound: Crackdown 50 fewer, TDU 3 fewer). GetRenderState_BlendFactor (11.1 against the title's 14.2 ns, 1.26-1.28x)
stays bound. The build-layout parameter was not kept (no gain). `-falign-functions=64` on the bench is kept: it
takes code placement out of the comparison.

### Getters, before and after

Before: d3d-limits-1's runs (lane A `host_d3d_limit_bench_run1-5.txt`, lane B `laneB-*`), the fastest run's median
against the title's from the same run; constant layout: this change's lane B experiment. After: the binding runs the
title's code (1x).

| Getter | A: title (ns) | A: native (ns) | A: speed | B: title (ns) | B: native (ns) | B: speed | A: constant layout (ns) | A: speed | B: constant layout (ns) | B: speed | after |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| GetRenderState_CullMode | 2.16 | 2.14 | 1.01x | 2.18 | 2.28 | 0.96x | 2.12 | 0.99x | 2.42 | 0.95x | not bound: the title's code |
| GetRenderState_AlphaTestEnable | 2.00 | 2.20 | 0.91x | 2.11 | 2.28 | 0.92x | 2.27 | 0.95x | 2.50 | 0.91x | not bound: the title's code |
| GetRenderState_BlendEnable | 2.09 | 2.18 | 0.96x | 2.25 | 2.23 | 1.01x | 2.27 | 0.94x | 2.45 | 0.91x | not bound: the title's code |
| GetRenderState_SrcBlend | 2.02 | 2.17 | 0.93x | 2.08 | 2.28 | 0.91x | 2.20 | 0.94x | 2.59 | 0.89x | not bound: the title's code |
| GetRenderState_DestBlend | 1.99 | 2.20 | 0.91x | 1.99 | 2.28 | 0.87x | 2.23 | 0.95x | 2.38 | 0.94x | not bound: the title's code |
| GetRenderState_AlphaFunc | 2.03 | 2.17 | 0.94x | 2.18 | 2.29 | 0.95x | 2.14 | 1.01x | 2.30 | 0.97x | not bound: the title's code |
| GetRenderState_ZWriteEnable | 2.00 | 2.18 | 0.92x | 2.17 | 2.28 | 0.95x | 2.27 | 0.97x | 2.64 | 0.92x | not bound: the title's code |
| Field_GetRenderState_PrimitiveResetEnable | 2.14 | 2.21 | 0.97x | 2.16 | 2.20 | 0.98x | 2.16 | 0.99x | 2.26 | 0.94x | not bound: the title's code |
| Field_GetRenderState_FillMode | 2.06 | 2.26 | 0.91x | 2.15 | 2.28 | 0.94x | 2.26 | 0.93x | 2.43 | 0.99x | not bound: the title's code |
| Field_GetRenderState_MultiSampleAntiAlias | 2.16 | 2.21 | 0.98x | 2.14 | 2.19 | 0.98x | 2.28 | 0.96x | 2.25 | 1.08x | not bound: the title's code |
| Field_GetRenderState_PrimitiveResetIndex | 2.06 | 2.25 | 0.92x | 2.12 | 2.27 | 0.93x | 2.28 | 0.91x | 2.46 | 0.97x | not bound: the title's code |
| Field_GetRenderState_ZFunc | 2.13 | 2.17 | 0.98x | 2.17 | 2.29 | 0.94x | 2.26 | 0.92x | 2.23 | 1.14x | not bound: the title's code |
| Field_GetRenderState_TwoSidedStencilMode | 2.07 | 2.24 | 0.92x | 2.16 | 2.27 | 0.95x | 2.25 | 0.94x | 2.29 | 0.94x | not bound: the title's code |
| Field_GetRenderState_StencilFunc | 2.06 | 2.26 | 0.91x | 2.15 | 2.27 | 0.94x | 2.27 | 0.94x | 2.40 | 0.94x | not bound: the title's code |
| Field_GetRenderState_StencilFail | 2.15 | 2.19 | 0.98x | 2.15 | 2.23 | 0.96x | 2.29 | 0.87x | 2.43 | 1.24x | not bound: the title's code |
| Field_GetRenderState_StencilPass | 2.12 | 2.25 | 0.94x | 2.15 | 2.27 | 0.95x | 2.27 | 0.92x | 2.58 | 0.90x | not bound: the title's code |
| Field_GetRenderState_StencilZFail | 2.07 | 2.18 | 0.95x | 2.15 | 2.20 | 0.98x | 2.26 | 0.92x | 2.73 | 1.11x | not bound: the title's code |
| Field_GetRenderState_CCW_StencilFunc | 2.05 | 2.26 | 0.91x | 2.08 | 2.27 | 0.92x | 2.29 | 0.96x | 2.50 | 1.06x | not bound: the title's code |
| Field_GetRenderState_CCW_StencilFail | 2.02 | 2.16 | 0.94x | 2.15 | 2.21 | 0.97x | 2.23 | 0.95x | 2.68 | 1.06x | not bound: the title's code |
| Field_GetRenderState_CCW_StencilPass | 2.15 | 2.18 | 0.98x | 2.16 | 2.27 | 0.95x | 2.19 | 0.99x | 2.29 | 0.95x | not bound: the title's code |
| Field_GetRenderState_CCW_StencilZFail | 2.14 | 2.15 | 0.99x | 2.22 | 2.29 | 0.97x | 2.25 | 0.96x | 2.32 | 0.94x | not bound: the title's code |
| Field_GetRenderState_AlphaToMaskEnable | 2.01 | 2.14 | 0.94x | 2.15 | 2.27 | 0.95x | 2.30 | 1.00x | 2.14 | 0.99x | not bound: the title's code |
| Field_D3D_GetHiZControlBit3 | 2.13 | 2.24 | 0.95x | 2.16 | 2.22 | 0.97x | 2.27 | 0.91x | 2.24 | 0.96x | not bound: the title's code |
| Field_D3D_GetHiZControlBit2 | 2.03 | 2.26 | 0.90x | 2.17 | 2.28 | 0.95x | 2.28 | 0.94x | 2.29 | 0.97x | not bound: the title's code |
| Field_D3D_GetHiZControlBit5 | 2.05 | 2.19 | 0.93x | 2.15 | 2.26 | 0.95x | 2.30 | 0.94x | 2.27 | 0.94x | not bound: the title's code |
| Field_GetRenderState_ZEnable | 2.00 | 2.26 | 0.88x | 2.15 | 2.28 | 0.94x | 2.27 | 0.92x | 2.28 | 0.93x | not bound: the title's code |
| Field_GetRenderState_StencilEnable | 1.97 | 2.17 | 0.90x | 2.12 | 2.27 | 0.93x | 2.27 | 0.92x | 2.29 | 0.93x | not bound: the title's code |
| Field_GetRenderState_ScissorTestEnable | 1.99 | 2.19 | 0.91x | 2.10 | 2.27 | 0.92x | 2.27 | 0.94x | 2.33 | 0.95x | not bound: the title's code |
| Field_GetRenderState_ColorWriteEnable | 2.01 | 2.23 | 0.90x | 2.10 | 2.27 | 0.92x | 2.29 | 0.93x | 2.51 | 0.94x | not bound: the title's code |
| Field_GetRenderState_ColorWriteEnable1 | 2.00 | 2.26 | 0.88x | 2.02 | 2.29 | 0.88x | 2.27 | 0.90x | 2.39 | 1.04x | not bound: the title's code |
| Field_GetRenderState_ColorWriteEnable2 | 1.96 | 2.18 | 0.90x | 2.12 | 2.23 | 0.95x | 2.28 | 0.92x | 2.31 | 0.92x | not bound: the title's code |
| Field_GetRenderState_ColorWriteEnable3 | 2.01 | 2.17 | 0.93x | 1.97 | 2.22 | 0.89x | 2.27 | 0.91x | 2.28 | 0.95x | not bound: the title's code |
| Field_GetRenderState_HighPrecisionBlendEnable | 1.99 | 2.25 | 0.89x | 2.15 | 2.28 | 0.94x | 2.28 | 0.91x | 2.29 | 0.95x | not bound: the title's code |
| Field_GetRenderState_HighPrecisionBlendEnable1 | 1.98 | 2.19 | 0.90x | 2.07 | 2.27 | 0.91x | 2.30 | 0.92x | 2.37 | 0.98x | not bound: the title's code |
| Field_GetRenderState_HighPrecisionBlendEnable2 | 2.12 | 2.13 | 0.99x | 2.14 | 2.27 | 0.94x | 2.27 | 0.94x | 2.30 | 0.92x | not bound: the title's code |
| Field_GetRenderState_HighPrecisionBlendEnable3 | 2.01 | 2.18 | 0.92x | 2.13 | 2.27 | 0.94x | 2.28 | 0.94x | 2.29 | 0.96x | not bound: the title's code |
| Field_GetRenderState_BlendOp | 2.06 | 2.17 | 0.95x | 1.99 | 2.28 | 0.88x | 2.27 | 0.92x | 2.28 | 0.95x | not bound: the title's code |
| Field_GetRenderState_BlendOpAlpha | 2.00 | 2.25 | 0.89x | 2.10 | 2.29 | 0.92x | 2.27 | 0.94x | 2.32 | 0.93x | not bound: the title's code |
| Field_GetSamplerState_AddressU | 2.12 | 2.24 | 0.95x | 2.10 | 2.27 | 0.92x | 2.29 | 0.93x | 2.32 | 0.94x | not bound: the title's code |
| Field_GetSamplerState_AddressV | 2.11 | 2.26 | 0.93x | 2.13 | 2.28 | 0.93x | 2.29 | 0.94x | 2.31 | 0.97x | not bound: the title's code |
| Field_GetSamplerState_AddressW | 2.16 | 2.22 | 0.97x | 2.19 | 2.27 | 0.96x | 2.35 | 0.92x | 2.36 | 1.10x | not bound: the title's code |
| Field_GetSamplerState_MipFilter | 2.10 | 2.23 | 0.94x | 2.13 | 2.26 | 0.94x | 2.29 | 0.95x | 2.31 | 0.94x | not bound: the title's code |
| Field_GetSamplerState_BorderColor | 2.29 | 2.25 | 1.02x | 2.27 | 2.24 | 1.01x | 2.33 | 0.99x | 2.41 | 1.10x | not bound: the title's code |
| Field_GetSamplerState_MaxAnisotropy | 2.46 | 2.26 | 1.09x | 2.48 | 2.27 | 1.09x | 2.27 | 1.11x | 2.34 | 1.08x | not bound: the title's code |
| Field_GetSamplerState_MaxMipLevel | 2.45 | 2.26 | 1.09x | 2.49 | 2.28 | 1.09x | 2.25 | 1.10x | 2.50 | 1.08x | not bound: the title's code |
| Field_GetRenderState_Wrap1 | 2.12 | 2.20 | 0.96x | 2.12 | 2.27 | 0.94x | 2.27 | 0.95x | 2.48 | 0.99x | not bound: the title's code |
| Field_GetRenderState_Wrap2 | 2.09 | 2.23 | 0.94x | 2.14 | 2.18 | 0.98x | 2.28 | 0.93x | 2.26 | 0.98x | not bound: the title's code |
| Field_GetRenderState_Wrap3 | 2.00 | 2.15 | 0.93x | 2.08 | 2.26 | 0.92x | 2.27 | 0.95x | 2.39 | 1.08x | not bound: the title's code |
| Field_GetRenderState_Wrap5 | 2.07 | 2.13 | 0.97x | 2.00 | 2.27 | 0.88x | 2.26 | 0.97x | 2.26 | 1.02x | not bound: the title's code |
| Field_GetRenderState_Wrap7 | 2.15 | 2.18 | 0.99x | 2.17 | 2.28 | 0.95x | 2.52 | 0.86x | 2.34 | 0.96x | not bound: the title's code |
| GetRenderState_BlendFactor | 14.18 | 11.07 | 1.28x | 13.99 | 11.12 | 1.26x | - | - | - | - | bound (faster) |


Before, slower than the title: lane A 46, lane B 46 of 51 (GetRenderState_BlendFactor among the 51, faster).

### How the titles bind them (read-only; for whoever has write access)

| Title | Getters bound | Binding | On by default |
|---|---|---|---|
| Crackdown (crackdown-any360-sys 5db2453) | 51: GetRenderState CullMode, AlphaTestEnable, BlendEnable, SrcBlend, DestBlend, AlphaFunc, ZWriteEnable, GetBlendFactor, 43 `Field<kGet*>` | `CRACKDOWN_BIND_ANY360` in src/guest_bindings_base.cpp (REX_HOOK_RAW, unconditional) | yes (mode native) |
| Test Drive Unlimited (TDURewrite ea62690) | 4: GetBlendFactor, kGetHiZControlBit5, kGetAddressU, kGetAddressV | `TDU_BIND_D3D` in src/xdk_natives.cpp, gated by `tdu_d3d_natives` | no (`tdu_d3d_natives` false) |
| Call of Duty: Black Ops (CoDBoRewrite 7c50a92) | none | `CODBO_BIND_UNCHECKED` (ResourceType, FormatBlock, TextureDimensions, ViewportEnable, BlendEnable, SeparateAlphaBlend, the HiZ control byte setter) | - |
| Fable II (Fable2Rewrite d9a9408) | none | `ANY360_XDK_BIND` (ViewportEnable) | - |
| Mirror's Edge (MirrorsEdgeRewrite 4c68704) | none | ResourceType, FormatBlock, ViewportEnable, DrawVerticesUp | - |

With this change those bindings run the title's code with nothing to edit. Lines a title may delete as dead
bindings: Crackdown src/guest_bindings_base.cpp lines 93-99 (GetRenderState_*) and the `Field<kGet*>` lines 273,
274, 275, 277, 288-297, 300, 305-307, 314-326, 336-342, 359-363 (keep line 100, GetBlendFactor); TDU
src/xdk_natives.cpp lines 129-131 (keep line 117, GetBlendFactor).

Blend color operation (3.31 against 3.25 ns in d3d-limits-1) is a setter with more work than a field: part 2.

### All rows after part 1

Five runs on each lot with this change (`host_d3d_limit_bench_run1-5.txt`: lot G, lane A, cores 0x0F00;
`laneB-host_d3d_limit_bench-1-5.txt`: lot R, lane B, cores 0xF000), LIMITS.md from lot G:

| Verdict | Lot G | Lot R |
|---|---:|---:|
| limit | 59 | 61 |
| not bound (the getters) | 50 | 50 |
| open (more work than a field: part 2) | 26 | 24 |
| open, slower than the title: blend color operation (3.32 against 3.18 ns; lot R 3.31 against 3.28) | 1 | 1 |
| not timed (part 2) | 7 | 7 |

Every timed row: 0.00 B and 0 allocations a call. Per row, `summary.md`: the title's and Any360's mean, median
and low (the slowest of the five run medians: with five runs the 10% and 1% lows are that one run) on lot G and
lot R. CPU: the bench is one thread; each run used 88-95% of one core over its wall time (`cpu.txt`), but lot R's
fifth run 54% (92 s wall for 50 s of CPU: the lane was shared for part of it).

### Checks

- The 256-call check of all 143 rows, the device at 0x40010000 and at 0xA0010000: 0 failures, 0 different (the
  unbound getters' natives checked on their own), 0 bytes and 0 allocations a call. With the constant-layout
  handlers (the experiment's build): 0 different too (`check-build-layout.txt`).
- xdk_d3d_state_tests: 2,114,426 checks, 0 failing.
- The suite: the machine's lanes were held by other sessions' benches and launches for hours, so not the whole
  `layer\sys\test.ps1` run: `test.ps1 -BuildOnly` (every target built; lot C) and the xdk_* and host_* CTest tests
  (42): 41 passed; host_clock_tests failed once in that run (0.08 s, a clock read under the build machine's load) and
  passed on three reruns.

## Files

- `host_d3d_limit_bench_run1-5.txt`, `laneB-host_d3d_limit_bench-1-5.txt`: the change, all 143 rows (lot G, lot R).
- `experiment-laneA-1-5.txt`, `experiment-laneB-1-5.txt`: the getters with the constant-layout handlers beside them
  (`Build (ns)`, `Build work (ns)`, `Model floor (ns)` columns), lane A cores 0x0F00, lane B cores 0x5000.
- `check-build-layout.txt`: the 256-call check of every row, the constant-layout getters included.
- `LIMITS.md`: the proof rows; `summary.md`: per row mean / median / low on both lots; `cpu.txt`: CPU a run.
