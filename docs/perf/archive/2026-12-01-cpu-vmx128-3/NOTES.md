# 2026-12-01: Any360's PowerPC translator, vector unit, third batch (vmx128-3)

The vector instructions still blocking calls after vmx128-2 (`callees_imports.py` of the handler's notes, on main
2d9f63e): Mirror's Edge `vcmpeqfp128` 404, opcode 4 word 0x00C0104 68, `vcmpgtfp128.` 20, `vcfpuxws128` 19, word
0x1695AC6 12; Crackdown word 0x14050C6 192, word 0x00C0104 79, `vcmpeqfp128` 47, `vpkd3d128` 46, word 0x12048C6 27.
The opcode 4 words, named by ReXGlue's disassembler table: 0x00C0104 `vslb`, 0x14050C6 and 0x12048C6 `vcmpeqfp`,
0x1695AC6 `vcmpgtfp.` (VMX's, not VMX128's: VXR forms, the record bit in bit 10 of the extended opcode). Nothing is
bound in a title yet; no instruction id is marked native (docs/CPU.md, "Done").

Titles: the batch asked for every title whose `titles/<t>/pipeline.json` has an image and generated code. Two have
both: Mirror's Edge and Crackdown. The Simpsons Game's names an image that is not there
(`F:/Crackdown/TheSimpsonsGameRewrite/simpsons/extracted/default_image.bin`), Call of Duty's has no `image`, Test Drive
Unlimited has no pipeline.json.

Machine: cores 8-13 (`start /affinity 3F00`, `ninja -j 2`), shared with the other CPU sessions; clang 22.1 -O2
(RelWithDebInfo), Windows 11. Measured on main 2d9f63e + this batch, then rebased onto main 005f6ee (function extents 1
and 2, setjmp / longjmp, reservation sections) and counted again there.

## What is translated

Whole functions translatable, strict (a function with all its callees; `translate_tree` over every function start,
`share2.py` of the extents-2 archive):

| | main 005f6ee (before) | vmx128-3 (after) |
|---|---:|---:|
| Mirror's Edge functions | 51,756 of 53,832 (96.1%) | 52,045 (96.7%) |
| Mirror's Edge instructions in them | 87.6% | 89.7% |
| Crackdown functions | 38,808 of 41,219 (94.2%) | 40,091 (97.3%) |
| Crackdown instructions in them | 83.3% | 92.8% |
| mnemonics covered | 327 | 341 |
| vector mnemonics covered (of the 138 used) | 75 (96.5% of the vector occurrences) | 89 (97.7%) |

On main 2d9f63e, before the extents batches, the same mnemonics took Mirror's Edge from 31,519 to 31,554 functions and
Crackdown from 16,489 to 16,760 (`share_strict.py`): most functions with these instructions were cut short by the
function table's extents then.

14 mnemonics, all used by the titles (2,797 static occurrences): `vcmpeqfp`, `vcmpgefp`, `vcmpgtfp`, `vcmpbfp`,
`vcmpequw` (with their record forms) and their 128 forms, `vslb`, `vctuxs`, `vcfpuxws128`, `vpkd3d128` (formats 0-5;
format 6, NORMPACKED64, stays `Unsupported`: no title uses it).

## How

- Statements: ReXGlue's current builders, with its helpers as ppc_model.h's: `Cr::setFromMask` (the record forms'
  cr6), `SllvEpi8` (`vslb`'s `simde_mm_sllv_epi8`), `Vctuxs`, `kPack2101010_*` (`vpkd3d128`'s 2:10:10:10 bounds);
  `ppc_model.py` maps the same.
- One departure from ReXGlue's statements: `vpkd3d128`'s shorts (formats 1 and 4) compute `element - 0x40400000` as an
  int32, which overflows (undefined behaviour) for an element far from 3.0. clang compiled it in the translation as the
  exact difference, where the ISA test's first expectation wrapped it: 0x8001 against 0x7FFF for -1.0. The
  translation now computes the difference in 64 bits and saturates it (the exact value, what a pack saturating its
  input means); the reference keeps ReXGlue's statement, and the e2e sets match.
- Mirror's Edge's older recompiler packs halves through an IEEE half's range (65504): `OLDER_RECOMPILER` takes that
  form too (131 Mirror's Edge functions left out in all now, 0 Crackdown).
- Decoder: every vector word of both titles (114,728 checked) decodes to the recompiled comment's mnemonic and
  operands, 0 different.

## Tests

- `cpu_isa_tests`: 184 cases (15 new), 753,664 states, all match the ISA. Expectations on the guest's elements: the
  compares as relations on the flushed values (a NaN false), cr6 lt when all four hold, eq when none does;
  `vcmpbfp` bit 31 above vB, bit 30 below -vB; `vslb` by the low three bits; `vctuxs` truncated and saturated to
  [0, 2^32 - 1]; `vpkd3d128` from the formats (D3DCOLOR as A R G B, shorts as the exact difference saturated to
  +-32767, 2:10:10:10, the GPU's halves from `frexp`: truncated, no denormal, saturated to 0x7FFF), in place too.
- Known differences, checked by name: `vcmpbfp` of a NaN against 1.0 gives 0 (the host's compares), the ISA
  0xC0000000; `vcmpbfp.` of 3.0 against 1.0 sets cr6 lt (every element out of bounds), the ISA leaves lt 0.
- `cpu_e2e_tests`: Mirror's Edge, 449 functions (16,607 instructions, 269 vector ones), all match, 5 NaN payloads
  chosen by the host compiler (sub_82C36B28, as before); Crackdown, 462 functions (33,001 instructions, 8,040 vector
  ones), all match, 0. The new mnemonics in them: `vcmpgtfp` 25, `vcmpeqfp` 22, `vcmpgefp` 11, `vcmpeqfp128` 9,
  `vcmpgtfp.` 3, `vcmpbfp` 2, `vcmpequw128` 2, `vcmpequw`, `vcmpgtfp128`, `vpkd3d128` 1 each; `vslb`, `vctuxs`,
  `vcfpuxws128` are in no function both versions take yet.
- After the rebase onto main 005f6ee (the e2e sets picked anew from the new extents): Mirror's Edge 474 functions
  (27,198 instructions, 719 vector ones with their callees), Crackdown 500 (64,378, 13,658 vector), all match, 0 NaN
  payloads; the mutation campaign and the benchmark below ran before the rebase.
- After the rebase onto main 85df97f (open tables in), and the same on main a419690f (lane A suite green): Mirror's Edge 576 functions (38,218 instructions, 732 vector
  ones with their callees), Crackdown 549 (72,186, 13,267 vector), all match, 0 NaN payloads; strict share Mirror's Edge
  51,909 -> 52,199 (97.0%), Crackdown 38,923 -> 40,211 (97.6%).
- Mutation campaign (`mutants.txt`, `mutants.py <build> _crackdown 20 7`): 20 mutants of the vector statements of
  Crackdown's set, 11 caught. Of the 9 missed (`reach.txt`, `reach.py`), 4 are on lines no state reaches (in
  sub_822B1058, sub_829B6510, sub_829B58D8, sub_829B1700); 5 are reached and the made-up data does not tell them
  apart: in sub_8233B948, sub_8233CCF0, sub_8225F910, sub_8233D518 and sub_8233E8E0, each on vectors loaded from guest
  memory (mostly zero there: a `vmaddfp` turned into `vnmsubfp` whose product is 0, a half conversion of a zero half,
  a register renamed between two equal ones, a load into a register nothing reads before it is written again).

## Benchmark

`cpu_e2e_bench 5`, three runs a title (`cpu_e2e_bench_run1-3.txt`, `cpu_e2e_bench_crackdown_run1-3.txt`), cores 8-13
(mask 0x3F00) shared with the other CPU sessions:

| set | run | Any360 ns (sum of a call of each) | ReXGlue ns | speed | geometric mean | B / allocations a call |
|---|---|---:|---:|---:|---:|---|
| Mirror's Edge, 440 timed (baseline 32.03 ns) | 1 | 47,518.8 | 47,824.9 | 1.01x | 1.012x | 0 / 0 |
| | 2 | 40,082.3 | 43,167.5 | 1.08x | 1.040x | 0 / 0 |
| | 3 | 41,615.7 | 41,735.1 | 1.00x | 1.000x | 0 / 0 |
| | best of 3 per function | 38,690.1 | 39,029.3 | 1.01x | 1.009x | 0 / 0 |
| Crackdown, 444 timed (baseline 18.26 ns) | 1 | 21,671,460.9 | 21,340,860.6 | 0.98x | 1.001x | 2.97 / 0.0000 |
| | 2 | 21,983,110.7 | 21,862,883.7 | 0.99x | 1.001x | 2.97 / 0.0000 |
| | 3 | 19,750,518.6 | 19,636,638.3 | 0.99x | 1.000x | 2.97 / 0.0000 |
| | best of 3 per function | 19,746,137.5 | 19,632,362.1 | 0.99x | | |
| | the same without sub_823321B8 | 118,646.2 | 119,388.2 | 1.01x | | |

Parity. Crackdown's total is one function, sub_823321B8 (19.6 ms a call, new in the set), 0.99x. The 2.97 bytes a call
are counted over both versions' timed calls together (under one allocation per 20,000 calls; 0 in vmx128-2's set):
which side allocates was not measured. Below
0.9x best of 3: Mirror's Edge's sub_82709808 (0.70x) is one ReXGlue run (115 ns against 165-167 in the two others, and
1.00x in each run on its own); Crackdown's sub_82988BB0 (0.81x in every run) and sub_82209618 (0.78-0.82x, 1.00x in
vmx128-2) use no instruction of this batch, and their translated and recompiled versions compile to the same machine
code (`llvm-objdump` of both in `cpu_e2e_bench.cpp.obj`, names and addresses left out: no difference, 701 and 1,833
lines). As in vmx128-1 and -2, the gap is where the code and its data land, not what the translation computes.
