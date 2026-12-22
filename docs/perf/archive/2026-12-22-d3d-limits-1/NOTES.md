# d3d-limits-1: the D3D runtime's state natives, first batch of proofs

The D3D runtime natives the titles bind whose proof was open or unmeasured: the render and sampler state field setters
and getters (`Field<F>`), the render state setters and getters with their own code, the blend fields, the shader
constants, the resource binders, the viewport and scissor setters, the texture sizes. Their only measures were the
in-game self-test's (2026-11-19-d3d-state-fields, -texture-sizes; 1.25 ns timer, 3,000 calls), too coarse to prove a
2-14 instruction function, and the field rows of 2026-12-10-xdk-limits-fields, whose bound the index joined to the
in-game time. The owner's rule: 100x, or within 1.5x of a measured bound, or the measured reason a row can get neither
(docs/perf/README.md).

## The bench

`host_d3d_limit_bench` (layer/host/rexglue/tests/host_d3d_limit_bench.cpp, rows in `d3d_limit_rows.inc`): each row is
one of Crackdown's `D3dState<Kind>` bindings, its self-test name (the index's), its address and the self-test's
inputs (`d3d_cases.h`). Three or four sides through the binding's signature `(PPCContext&, uint8_t* base)`, called
through a function pointer as a hook is, the argument registers put back before each call from one 72-byte record a
call (the same array for every side):

- the title: its recompiled code, a model `tools/d3d_reference_models.py` makes into the build folder from the
  title's generated sources (`ppc_model.py`, as the CRT bench does);
- Any360: `D3dState<Kind>` exactly as the binding runs it (mode check, the native, the title's code as the fallback:
  here a stub that counts, so a declined call is reported and never timed as the native's);
- the call floor: an empty function of the same signature in the same loop;
- the work floor, for the `Field<F>` rows: the field's own work (its word read, changed and stored and its dirty bits
  ORed in, or its value read into r3) with none of the handler's checks (mode, the device's memory, the stage).

Guest memory is 4 GB reserved with pages committed on first touch (the title's image there). Before timing, each row
runs both sides on the same memory for 256 calls on a device of random words: every byte of guest memory (but the
callee's own frame below r1) and r3 when returned must be the same. Timing: 64 inputs, each set up on the memory the
ones before left (a call either side would not run whole is left out), 2^20 calls a run, the sides alternating, 9
runs; the table gives the median, the mean and the fastest. A row has 60 s of wall clock (checked in its loops and
by a watchdog thread for a call that does not return): past it the run stops with exit code 4. The device sits at
0x40010000 (Crackdown's is at 0x40259D00 in its self-test logs: the heap, below the GPU's register window); an
optional fourth argument puts it elsewhere.

Left out: SetRenderTarget and SetDepthStencilSurface (they call the title's viewport function, which writes the
command buffer: the first check run followed a random device's pointers past 128 MB of touched pages), SetPixelShader
and SetVertexShader (their link walks the shader's lists: on the memory the calls before left, a timed call did not
return), DrawVerticesUp (the draw path, waiting for the GPU sessions' interface), FlushCpuRange (no work).

`host_d3d_limit_bench_check` (the 256-call comparison of every row) and `host_d3d_limit_bench_check_high` (the same
with the device at 0xA0010000) run in the suite.

## Results

143 rows checked, 136 timed (7 declined some timed calls on the memory the calls before left and are printed
untimed: SetTexture, SetStreamSource, SetVertexDeclaration, ApplyScissor, the two SetViewport, Viewport of a surface).
0 bytes and 0 allocations a call on every row. Lane A (cores 0x0F00), fastest of five runs with the title's time from
the same run, as `tools/perf_index.py` reads them (`LIMITS.md`):

| Verdict | Rows | Which |
|---|---:|---|
| limit | 61 | all 51 field setters (render and sampler state, the HiZ control bits and byte, ForceBorderWToMax), the field getters GetSamplerState MaxAnisotropy, MaxMipLevel and BorderColor, the render state setters CullMode, AlphaTestEnable, AlphaFunc, ZWriteEnable, ClipPlaneEnable and SetIndices, GetRenderState_CullMode; the native 1.00-1.50x its bound |
| open, slower than the title | 47 | the other getters (field getters and GetRenderState_*): 2.13-2.33 ns against the title's 1.96-2.29 ns; the field getters' work floor alone, with no check, is already at or above the title's time: the offsets read from the title's layout at run time where the title's code has them as constants. One blend field (color operation, 3.31 against 3.25) |
| open | 28 | the rows with more work than a field (blend fields, shader constants, DepthBias, the blend factor, clip plane, LOD and anisotropy samplers, texture sizes, resource type, filters) and SetRenderState_ZEnable: 1.1-4.6x faster than the title, but their only bound in this bench is the call floor (1.66 ns); their work floors are the next batch |
| not timed | 7 | above |

The rows near a line move with the run: between the first set of runs of this change (before the device range below
was widened) and these, blend alpha destination and SetRenderState_ZEnable went from limit to open (2.69 ns against
a 1.5x line of 2.49; 2.54 against 2.49) and GetRenderState_CullMode from slower to limit (2.14 against the title's
2.16).

Lane B (cores 0x5000, two cores, the small machine; `laneB-*.txt`): 62 limit, 46 slower, 28 open; four rows on the
other side of a line (blend color operation, SetRenderState_ZEnable, GetRenderState_CullMode / BlendEnable). Speed
against the title geomean 1.23x on both lanes; lane A 0.88-4.55x.

Speed against the title, lane A: geomean 1.23x; the largest: pixel float constants 4.6x (51.8 -> 11.4 ns), Texture
level bytes 3.6x, the bool constants 3.3x (158 -> 48 ns), blend color source / destination / enable 2.1-2.2x. Nothing
reaches 100x: the titles' own functions are 2-160 ns.

Three rows are bimodal from one process to the next, on both sides: pixel float constants, DepthBias and
SlopeScaleDepthBias run either at 11 / 9 / 10 ns or at about twice that, title and native together, for the whole
process (DepthBias: lane A runs 1-5 fast, ab-main-1 and -2 slow, lane B run 1 slow). Their rows use the fastest run.

The device at 0xA0010000 (`host_d3d_limit_bench_device_A0010000-*.txt`, two runs, lane A): the native 1.015x the
low device's time geomean (0.94-1.11x).

llvm-mca (`llvm-mca.txt`, znver4: the 7800X3D of both lanes; each function's code from its entry to its first `ret`
as laid out, so the branches over the cold paths count as executed: an upper bound): the empty handler 1 instruction;
a field getter's work floor 8-9 instructions, block reciprocal throughput 2.0 cycles; its handler 27-28 laid out
(21 on the path a low device takes: the frame, the mode test, the device's one compare, the layout's offset, the
load, bswap, shift, mask, the store to r3), 4.5-4.7 cycles. The measured times are the dependency chain through the
call and the argument record, not the issue width: 2.1-2.3 ns is 10-11 cycles at 4.88 GHz.

## What changed in the natives

Kept (A/B against origin/main's d3d_state.h, same bench source, same lane, `ab-main-*.txt` against
`host_d3d_limit_bench_run1-3.txt`):

- `detail::DeviceHost`: the device's host pointer from one or two compares when its fields lie below the GPU's
  register window or between it and the physical view (`device + device_bytes <= 0x7F000000`, or `device >=
  0x80000000` and `device + device_bytes <= 0xE0000000`: `base + device`), else `DeviceAccepts` and `Memory::Host` as
  before; null where `DeviceAccepts` refuses. The field setters and getters, the render state getters and the seven
  render state setters with a plain device check use it. Before, each call paid `IsPlainMemory`'s three range tests
  and `Host`'s physical view select.
- `detail::Or64(uint8_t*, bits)`: the dirty words ORed through the device's host pointer (in the setters that
  accepted the device), not through `Memory::Host(device + offset)` again.

A/B, three pairs on lane A, each pair in one lock hold (origin/main's header first), fastest of three: the native
1.18x faster geomean over the 136 rows (115 faster by more than 3%, none slower), the field rows 1.24x (1.09-1.61x,
e.g. SetRenderState_ZFunc 3.12 -> 2.30 ns, SetSamplerState_AddressU 3.56 -> 2.49 ns, GetRenderState_ZFunc 2.49 ->
2.17 ns), the render state setters and getters 1.16x, the other rows 1.02x (unchanged code). With origin/main's
header 12 rows were at their limit and 86 slower than the title; with the change 61 and 47.

Not tried: dropping the null test the fast path does not need. The field getters' work floor alone (8 instructions,
no check) is already at or above the title's time; what is left is the layout read at run time.

## Checks

- The 256-call check of all 143 rows, the device at 0x40010000 and at 0xA0010000: 0 different, 0 bytes and 0
  allocations a call. DepthBias: 11 calls differ in the float stored at the polygon offset when r4 holds a signaling
  NaN: the model (its registers in memory) quiets it through a double, the native keeps the payload as the title's
  `lfs`/`stfs` do (the in-game self-test, against the title's real code: 3,000 calls, 0 different). The bench counts
  these apart (`SignalingNan`), not as failures.
- New `TestDeviceHost` in xdk_d3d_state_tests: devices around every edge of plain memory (0x7F000000, 0x80000000,
  0xE0000000, 2^32) on two layouts, the decision and the host address the same as `DeviceAccepts` and
  `Memory::Host`, with the low, high, physical and declined cases each reached over 1000 times.
- `layer\sys\test.ps1` (whole suite, lane A, after the rebase on origin/main): 54 of 54 CTest tests passed, every
  named test program 0 failing (xdk_d3d_tests, xdk_d3d_state_tests 2,114,426 checks, host_d3d_layout_tests,
  host_d3d_limit_bench_check and _check_high among them).

## Files

- `host_d3d_limit_bench_run1-5.txt`: lane A (cores 0x0F00), five runs of the change, what the index reads.
- `laneB-host_d3d_limit_bench-1-5.txt`: lane B (cores 0x5000, two cores: the small machine), five runs.
- `ab-main-1-3.txt`: lane A, the same bench built with origin/main's d3d_state.h, each run just before the
  change's run of the same number.
- `host_d3d_limit_bench_device_A0010000-1-2.txt`: lane A, the change with the device at 0xA0010000.
- `llvm-mca.txt`: llvm-mca on every handler, work floor and the empty handler of the bench's object.
- `LIMITS.md`: the proof rows.
