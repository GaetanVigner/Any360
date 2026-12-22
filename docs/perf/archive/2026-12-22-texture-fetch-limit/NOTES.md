# Limit: translated full-screen passes with texture fetches, against tap bandwidth (Radeon iGPU)

Rows: "Texture fetch specialization" and "Full-screen passes ranked by GPU ms" (docs/perf/gpu-functions.md). The
change itself is in ../2026-12-22-texture-specialization.

## The device's floors

Measured by `rates/gpu_rates.cpp` on the Radeon iGPU (7800X3D, RDNA2, 2 CUs), Windows driver 32.0.21042.62,
2560x1440 (Crackdown's 1280x720 at `--scale 2`), `rates/rates-B.txt`:

| floor | rate |
|---|---|
| texture taps (RGBA8, RGBA16F, R32F; point or bilinear) | 17.2-17.6 Gtaps/s, 0.211 ms a tap a pixel |
| FMA | 281.8 G FMA/s, 0.0131 ms an FMA a pixel |
| empty full-screen pass (writes only) | 0.217 ms |

## The passes

Guest microcode in ucode/; AMD ISA before and after in isa/ (VALU and image instructions, static counts):

| pass | guest fetches | guest ALU instructions (+ co-issued scalar) | host image ops before -> now | host VALU before -> now | GPU us a draw before -> now |
|---|---|---|---|---|---|
| Crackdown B3D1B16292C5D46B | 10 | 25 (+1) | 20 -> 10 | 1206 -> 310 | 9744 -> 5552 |
| Crackdown F97FFAB436756000 | 15 | 83 (+37) | 78 -> 27 | 1933 -> 1102 | 9917 -> 8873 |
| Crackdown 914787DFDA3B1D07 | 6 | 61 (+25) | 6 -> 6 | 1250 -> 844 | 5530 -> 3560 |

Floor a pass = the largest of: the empty pass, its taps (one a guest fetch, every fetch taken), and its guest ALU (at
least one FMA-equivalent an instruction):

| pass | empty | taps | ALU (lower bound) | floor | now | before | best total speedup possible |
|---|---|---|---|---|---|---|---|
| B3D1 | 0.217 | 2.11 | 0.34 | 2.11 ms | 5.55 ms | 9.74 ms | 4.6x |
| F97F | 0.217 | 3.16 | 1.57 | 3.16 ms | 8.87 ms | 9.92 ms | 3.1x |
| 9147 | 0.217 | 1.27 | 1.13 | 1.27 ms | 3.56 ms | 5.53 ms | 4.4x |

## Conclusion

- 100x is out of reach for all three. A hundredth of each pass's time before (0.055-0.099 ms) is below the empty
  full-screen pass (0.217 ms), so even removing every instruction could not reach it. The taps the guest asks for
  cap the passes at 3.1-4.6x over the translation before this change.
- What is left is not at its floor:
  - B3D1 runs 2.6x above its tap floor.
  - Its 310 VALU against 25 guest ALU instructions are still translation work: texture coordinate normalization and
    offsets, the zero-multiply comparisons on the Windows AMD driver, and swizzles.
  - F97F still issues 27 image ops for 15 guest fetches.
- These stay open on the rows as the next pass. They are bounded by the floors above.
