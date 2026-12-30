---
name: any360-perf-step
description: How to measure, compare and publish the performance of an Any360 step - time and memory a call against the original, then in game the frame rate with median and 1%/10% lows, process memory and CPU/GPU efficiency - and archive every before/after. Use at the end of every step that touches native code or the renderer, and whenever the owner asks for performance figures.
---

# Measuring and publishing an Any360 step

Every step that lands or changes native code or the renderer ends with these measurements, reported to the owner in
French and published in the repository. The owner reads lows and memory as closely as averages. Rules:
CLAUDE.md "Measuring and reporting", `docs/perf/README.md`.

## 1. Per call, out of game first

- Bench the function off-game before any launch: the `xdk_*_bench` / `*_limit_bench_<title>` programs, `sys_abi_bench`
  for system calls, the D3D self-test's per-case report. Each gives ns a call and host bytes and allocations a call
  for the original (through the PowerPC ABI, on the title's own code) and the native, and the host's function when it
  does the same work.
- Bar: 0 different; at least 1x to bind; 100x on every measure, or a limit proof (`LIMITS.md` row), to close the
  function. 0 bytes and 0 allocations a call in steady state, or the reason.
- The in-game D3D self-test (`--any360_d3d_selftest=true`, `--any360_d3d_selftest_only=<names, comma separated>`)
  runs each case the title's way and Any360's on the same inputs; its report (`d3d_selftest.txt`) gives calls,
  declined, different, median ns of each side, and bytes and allocations a call.

## 2. In game: frame rate, lows, memory, efficiency

- Only when the step can change a frame, and only by the session that owns game launches.
- Check the build's version first: the window reads "<title> | Any360 <version> (<commit>)"; compare it with
  `python -I tools/any360_version.py origin/main`.
- Launches (CLAUDE.md: 5 or more a variant, within the bench budget the owner sets): alternating variants, same route, minimized, `--any360_cpu_affinity=<mask>` (check the
  mask in the frame report).
- Uncapped on every variant, lifted the same way: the game's limiter, the vblank rate it waits on, `--vsync=false`.
  Check in the logs that no variant sits on a cap and that every launch presents (compare the "N frames presented"
  counts).
- Timed series run one at a time in an exclusive window of the machine lock
  (`. F:\Crackdown\tools\machine-lock.ps1; Invoke-WithMachineLock -Lane AB ...`), the other sessions warned; the
  busiest processes logged every 10 s; a launch with more than one core of outside load is DISTURBED and not counted.
- Run on the usual machine and on the small one (2 cores, the Radeon iGPU) when the step's scope calls for the full
  bench.
- Analyze with `python -I tools/frame_lows.py <runs file> <logs dir>`: FPS, median, 10% / 1% lows, the dips, private
  memory, and a rank test (z past about 2 is a real difference). Report the process CPU% and GPU%, and frame rate per
  CPU% and per GPU%. A change that raises the average and lowers the 1% low is a regression.

## 3. Publish and archive

- `python -I tools/d3d_perf.py <title> <d3d_selftest.txt> --note "..." --archive <step-label>` regenerates
  `docs/D3D_PERF.md` and copies it with the raw report into `docs/perf/archive/<date>-<step-label>/`.
- Put the runs file, the `frame_lows.py` output, NOTES.md (why, what was measured, what was rejected) and LIMITS.md
  at the top level of that folder (`tools/perf_index.py` reads only there, under its `SOURCES` names); add the folder's
  line to `docs/perf/README.md`; run `python -I tools/perf_index.py`.
- Land with `python -I tools/push.py` after the suite; no "Co-Authored-By: Claude" line.
- Tell the owner the before/after: ns, bytes and allocations a call (original, Any360, host), FPS with median and
  lows, memory, CPU% and GPU%.
