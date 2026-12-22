# Mirror's Edge: ReXGlue's registers as locals, A/B (dropped)

The CPU breakdown (2026-12-22-cpu-deck-breakdown) attributed ~30% of the translated code's samples to the register
file in memory (ctx 18-20%, CR bytes 10-12%). ReXGlue's codegen can keep some registers in C++ locals instead of the
`PPCContext` (`*_as_local` in the manifest, all false by default in every title). This measures whether that pays.

## Variants

Both from `git archive` of MirrorsEdgeRewrite 4c68704, the same rexglue (`F:\Any360\rexglue-sdk\win-amd64`, codegen
patch 0003, x86-64-v3, `-ffp-contract=off`) and Any360 v0.1.1007; 54,069 functions each.

- me-a: `config/locals.toml` with every `*_as_local` false (the default). Executable 88,158,208 bytes.
- me-b: `cr_as_local`, `ctr_as_local`, `xer_as_local`, `reserved_as_local` true. Executable 79,313,408 bytes (-10%).
  0 `ctx.cr`/`ctx.ctr`/`ctx.xer`/`ctx.reserved` uses left (me-a: 503,758 / 96,213 / 254,571 / 664).

Left out:
- `non_argument_as_local` breaks the title: a caller computes r12 into its own local, and `__savevmx_*` /
  `__savefpr_*` then read their own zero-initialised r12.
- `non_volatile_as_local`: setjmp/longjmp and fibers read the non-volatile registers from the context.

Equivalence was not proven:
- With xer as a local, XER.SO is no longer carried across calls (33,188 compares read SO first; 283 o-form writes).
- sub_82B5C120, the title's own setjmp-like function (mfcr), saves CR as 0 with cr as a local.
- scripts/read_before_write.py is the linear scan used for these checks.

## Bench

- Lane A, NVIDIA, `--any360_cpu_affinity=0xFF` (4 cores / 8 threads, Deck class).
- Uncapped: `--mirrorsedge_frame_rate=0`, `--any360_gpu_vblank_hz=1000`.
- route2 input replay, minimized, 5 alternating launches a variant (scripts/ab_me.ps1, with the deck_profile.ps1 of
  2026-12-22-cpu-deck-breakdown/scripts with `-NoProfile`).
- No RAM-guard kill. Periods in play: per-frame draws at or above 1000 (`tools/frame_lows.py --draws 1000`,
  frame_lows.txt).
- me-a-3 had no period in play; me-a-4 had one 6.4 s frame.

| | me-a (default) | me-b (locals) | rank test z |
|---|---|---|---|
| 1% low, mean (median) | 108.3 (105.7) | 100.5 (102.0) | +0.76 |
| 10% low | 141.1 (135.1) | 139.0 (135.6) | -0.04 |
| FPS | 176.9 (169.3) | 176.1 (170.7) | +0.05 |
| CPU % of a core | 343 | 352 | -3.15 |
| GPU % | 46 | 51 | -2.35 |
| FPS per CPU% | 0.52 | 0.50 | +0.46 |
| private memory MB | 2899 | 2961 | |

## Result

- No measurable frame-rate or lows gain.
- The variant uses slightly more CPU and GPU in the same periods; the CPU and GPU usage z-scores are significant, the
  per-CPU% efficiency is not.
- The register traffic the breakdown attributed is not on the frame's critical path: the frame is bound elsewhere
  (renderer, driver, waits), so a 10% smaller executable buys nothing.
- Dropped: not proposed to the title, and no branch (the change was only the manifest's `locals.toml`, in scratch).
