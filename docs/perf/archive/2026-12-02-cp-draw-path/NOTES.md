# A draw's way through the command processor, measured (2026-12-02)

`gfx_cp_tests` gains `CpDrawPath`. It is the bench title's per-draw cost (about 0.2 us a draw with native records)
as a unit benchmark:
- per draw, a block of 8 constant registers, VGT_INDX_OFFSET and DRAW_INDX_2, 64 draws a kick, run through the
  ring;
- the packets decoded, the registers marked, the draw started and handed to `AsyncRenderer`;
- timed as the minimum and median of 5 passes of 38,400 draws.
A check follows: each draw must see the registers written before it, including a block an MMIO write marked from
another thread between kicks. The model starts from the command processor's registers.

## Tried and rejected: a summary mask of the dirty register words

`TakeDirtyBlocks` returned a mask of the words with bits set, and `SendRegisters` scanned only those, instead of all
41 words twice a draw. Both executables were frozen and run alternately, 30 v 30, on cores 8-13 with no build on the
machine:

| | original | mask | rank test z (mask vs original) |
|---|---|---|---|
| draw path, ns a draw (minimum of 5 passes), median | 248.4 | 231.1 | -0.24 |
| handoff alone (`AsyncDrawHandoff`), median | 93.8 | 90.0 | -1.16 |

No difference beyond the spread: not kept.

## What the spread says

The draw path is bimodal, about 170 or about 250 ns a draw, in both variants. The two modes most likely match where
the scheduler puts the command processor's thread and the renderer's worker (two cores, or two SMT threads of one).
Not checked: no measure of thread placement was taken. That effect is larger than any producer-side change tried
here (batched announce, shader cache, dirty mask). The next lead is the worker's and the command processor's
placement and affinity (a pacing/scheduler question), not the copy itself.

Raw: the 30 + 30 values are in this file's commit message.

## Pinned layouts (ANY360_CP_PINNED=1)

`CpDrawPath(here, there)` pins the command processor's thread (the caller) and the renderer's worker. Five runs on
cores 8-13, no build on the machine:
- processors 8 and 9 (two SMT threads of one core): 221.7-226.5 ns a draw at the minimum, stable;
- processors 8 and 10 (two cores of one CCD): 170.2 to 314.8 ns, medians up to 607 ns.
Other sessions use cores 8-13, so the separate-core layout catches their threads. Inside the full suite both pinned
layouts measured 5-6 us a draw, so they run only when ANY360_CP_PINNED=1 asks for them on a quiet machine. Producer-
side A/Bs from here on use the 8/9 layout.
