# 2026-12-01: Any360's PowerPC translator, the last scalar instructions and call cycles

The scalar instructions the first scalar-rest batch (docs/perf/archive/2026-11-27-cpu-scalar-rest/) left out that the
titles use: `mffs` and `mtfsf` (5 of each a title, all `mtfsf 255,fB`). And a defect of `translate_tree` the handler
session found: a function translated inside a call cycle whose other member then failed stayed translated, its body
calling a function that was never translated. Nothing is bound in a title yet; no instruction id is marked native.

Machine: cores 8-13 (`start "" /affinity 3F00`, `ninja -j 2`), shared with the other CPU batch sessions; clang 22.1
-O2 (RelWithDebInfo), Windows 11.

## mffs / mtfsf

The guest's floating-point status word is not modelled beyond its rounding mode. ReXGlue keeps only RN (FPSCR bits
30-31) and maps it onto the host's (MXCSR RC): `mffs` reads the host's mode back as RN (every other FPSCR bit 0),
`mtfsf 255,fB` sets the host's mode from fB's RN. `ppc_model.h`'s `Fpscr` gains the same two members
(`loadFromHost`, `storeFromGuest`, nearest / toward zero / up / down to RC 0 / 3 / 2 / 1), so the recompiled reference
and the translation run the same code. Neither changes the flush mode (ReXGlue writes no flush change for them).

Known differences from the ISA, checked by name in `cpu_isa_tests`:

- `mtfsf 255` of 0xF9 then `mffs`: 1, only RN kept; the ISA keeps every field (0xF9: the exception enables).
- `mtfsf` with another field mask reads FM from the other end: `mtfsf 1,fB` (field 7, which holds RN) writes field 0's
  bits and leaves RN as it was; the ISA sets RN. No title uses a mask other than 255.

The ISA case `rounding` (`mtfsf 255,f1; mffs f4; fctiw f3,f2`) checks that the mode reaches the host: f1's RN 0-3,
f2 halves and values that round apart (2.5, -2.5, 2.7, 2147483646.5, -2147483648.5 ...), fctiw's result against the
ISA's rounding in each mode (nearest even, toward zero, up, down), and `mffs` reading RN back.

## Call cycles in translate_tree

`translate_tree` marks a function done before its callees, so that a call cycle ends. When A calls B, B calls A and A
then fails on another callee, A was discarded but B stayed in `order` and `done`, with a body calling `sub_A`: 9
functions in Mirror's Edge and 14 in Crackdown on main before this change (the handler's count). Now a failed function
also drops every function translated since it was entered whose body calls a function that is not done, until none
does (`drop_dependents`); a callee outside the cycle (one that calls nothing dropped) is kept. `tools/test_ppc_translate.py`
(run by `layer\sys\test.ps1`) builds a made-up image with that cycle: after A fails only C (A's leaf callee) is
kept, B as a root fails too, and the same cycle without the failing call translates A, B and C. With
`drop_dependents` replaced by nothing, the test fails its 4 checks.

`translate_tree`'s count and the strict count (`share-scripts/share_strict.py`: a function counts when its own code
and all its callees do, to a fixpoint) now agree exactly on both titles.

## What is translated (strict count, imports counted)

| | before (main with vmx128-1, strict) | after |
|---|---:|---:|
| Mirror's Edge functions | 31,436 of 53,832 (58.4%) | 31,457 (58.4%) |
| Mirror's Edge instructions in them | 33.0% | 33.1% |
| Crackdown functions | 16,257 of 41,219 (39.4%) | 16,265 (39.5%) |
| Crackdown instructions in them | 21.4% | 21.4% |
| mnemonics covered | 295 | 297 (every scalar mnemonic the titles use) |

Before the rebase on vmx128-1 (on the scalar rest alone), the same change took Mirror's Edge from 30,898 to 30,919
functions and Crackdown from 14,818 to 14,826 (strict counts).

## Tests

- `cpu_isa_tests.txt` (after the rebase on vmx128-1): 142 cases, 581,632 states, all match the ISA; the earlier batches' named differences and the two
  above.
- `cpu_e2e_tests.txt` (after the rebase on vmx128-1): Mirror's Edge, 449 functions (300 spread over the image, 49 for
  the runtime hooks, 100 with vector instructions; 15,970 instructions, 755 with their callees) of the 27,277 both
  versions take, 28,736 runs, 2,004 stopped at their bound, 8,758,104 indirect calls, 2,791,986 import calls, 242,912
  global lock checks / enters / leaves: all match the reference. In the whole suite after the rebase on the e2e
  coverage batch, with its aimed states: Mirror's Edge 449 functions, 74,816 runs, and Crackdown 462 functions (27,550
  instructions), 95,616 runs, all match (`cpu_e2e_tests.txt`). Before the rebases: 348 functions, 14,865
  instructions, all match. No function of that set holds `mffs` or `mtfsf` (5 of each a title). An aimed set
  (made locally, not kept: every function both tools take that holds one of them) gives 4 functions in each title
  (77 instructions, the same code in both), 256 runs each: all match, the host's floating-point mode word included.
- `tools/test_ppc_translate.py`: 0 failing checks. Whole suite (`layer\sys	est.ps1`, mask 0x3F00): all pass.

## Benchmark

`cpu_e2e_bench_run1-3.txt`, `cpu_e2e_bench 5`, mask 0x3F00 (cores 8-13, shared with the other CPU batch sessions),
after the rebase on vmx128-1: the 449 functions (443 timed), up to 16 states each, 64 rounds, fastest of 5, the
versions without steps.

| run | Any360 ns (sum of a call of each) | ReXGlue ns | speed | geometric mean of the 443 speeds | B / allocations a call |
|---|---:|---:|---:|---:|---|
| baseline: empty function, same context copy and call | 22.7 - 38.8 | | | | 0 / 0 |
| 1 | 41,280.7 | 41,696.5 | 1.01x | 1.005x | 0 / 0 |
| 2 | 41,782.7 | 41,762.2 | 1.00x | 0.999x | 0 / 0 |
| 3 | 39,362.0 | 39,329.4 | 1.00x | 0.999x | 0 / 0 |
| best of 3 per function | 37,032.0 | 36,963.5 | 1.00x | 0.999x | 0 / 0 |

Parity: 3 functions below 0.95x, none above 1.05x in the best of 3. Before the rebase (348 functions): best of 3
118,153.9 ns against 116,649.4 ns, 0.99x, geometric mean 1.000x. The totals are not comparable with the first
scalar-rest batch's: the set changed with the translator and the vector batch, and the machine split changed (cores
8-13 shared by four sessions); the baseline (an empty call with the context copy) grew with the vector registers in
the context.

## Choices

- `mffs` / `mtfsf` as the recompilation has them (RN only, FM read reversed for partial masks): the e2e test, the
  bench and the in-game check are defined against it, and the titles only move the rounding mode. Modelling the whole
  FPSCR (exception flags and enables) is a decision for the binding.
- The cycle fix keeps the depth-first walk and drops dependents on failure, rather than translating by strongly
  connected components: same result, a smaller change to a function the other batches also edit.

## Next

No scalar instruction is left in the titles. What blocks the most calls (Mirror's Edge): functions that run into the
next one, the vector unit, branches into another function, jump tables whose targets are not labels.
