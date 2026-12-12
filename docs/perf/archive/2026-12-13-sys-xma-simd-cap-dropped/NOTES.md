# 2026-12-13: sys-xma-simd-cap dropped (FFmpeg's XMA path capped at SSE4.2)

## What the branch did

`ANY360_XMA_SIMD=sse|full|c` chooses the instruction sets FFmpeg's XMA path may use; the branch made `sse` (up to
SSE4.2, AVX/AVX2/FMA/XOP/AVX-512 left out) the default. Main keeps `full` (everything the processor has). The code is
the branch's one commit, cherry-picked here on main f1050a87 with its 2026-12-03 archive.

## Bench on main f1050a87's parent (branch rebased on 7ecc489f, head ecd42987)

The bench's xma scene (32 XMA voices over the city) at `--scale 2` (2560x1440), FFmpeg's x86 assembly built in
(NASM), one exe for both variants (`--xma-simd full|sse`), 6 alternating launches a variant on lane AB (NVIDIA).
`xma_tests` green (default flags 0xE13DB, 0 failing checks). Exe hashes in `binaries.txt`; every launch in
`summary.txt`.

| variant | FPS (mean of 6) | 1% low (mean) | decode, the voices' kicks (ms an audio frame, mean) |
|---|---|---|---|
| full | 1033.2 | 608.7 | 0.119 (0.108-0.141) |
| sse | 1004.0 | 576.3 | 0.127 (0.112-0.138) |

## Why dropped

SSE does not win: its decode is 7% slower than full and its 1% low and FPS are lower, as in the 2026-12-03 runs
(full 0.170 against sse 0.189-0.191 ms at 1440p). The cap guarded against a lane-A drop that 2026-12-03 already
traced to lane noise. Main keeps full; the switch and its test stay here for later (a CPU whose AVX clocks down).
