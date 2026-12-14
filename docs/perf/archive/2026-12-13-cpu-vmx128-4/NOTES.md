# 2026-12-13 cpu-vmx128-4: the vector unit's last blockers, import thunk tail calls

Any360's PowerPC translator (`tools/ppc_translate.py`), fourth vector batch. The work list came from the titles: each
function the strict count still left out, with what its own body could not translate (`rank_vec.py`, `rank_vec.txt`).
Of Mirror's Edge's 1,633 and Crackdown's 1,008 left out (strict, on main 0.1.738), a few hundred held an untranslated
vector instruction themselves; the rest only called one. One Crackdown function blocked 387 more (below).

## What it adds

- 38 vector mnemonics, every one the titles use but 12 (`lvehx`, `lvewx`, `lvewx128`, `vaddshs`, `vaddsws`,
  `vcmpgtuw`, `vpkshus`, `vpkuwus`, `vslo`, `vsubshs`, `vsubsws`, `vsubuws`, in no function the strict count misses):
  - modulo adds and subtracts `vaddubm`, `vadduhm`, `vadduwm`, `vsubuhm`; saturated `vaddubs`, `vadduws`; `vmaxsw`;
    the signed averages `vavgsb`, `vavgsh`; `vcmpgtuh`;
  - byte and halfword merges `vmrghb`, `vmrghh`, `vmrglb`, `vmrglh`; splats `vspltb`, `vsplth`;
  - unpacks `vupkhsb`, `vupklsb`, `vupkhsh`, `vupklsh` and `vupkhsb128` / `vupklsb128` (vA 96: the halfword forms,
    else the byte ones);
  - `vsr` (the whole register right by the low three bits of the guest's byte 15);
  - `vrfin`, `vrfiz`, `vrfip`, `vrfim` and their 128 forms (the host's `roundps`, with the vector flush mode);
  - `vexptefp`, `vlogefp` and their 128 forms: the reference recompilation's estimate (a degree 5 polynomial of the
    fraction, each step rounded) and the host's `log2f`;
  - the saturating packs `vpkswss`, `vpkswss128`, `vpkuhus128`, `vpkuwus128`;
  - `stvehx`.
  The helpers the reference recompilation calls for these (`vsr`, `adds_epu32`, `avg_epi8` / `avg_epi16`,
  `cmpgt_epu16`) are ported to `ppc_model.h` bit for bit (`Vsr`, `AddsEpu32`, `AvgEpi8`, `AvgEpi16`, `CmpgtEpu16`,
  plus `Vexptefp`, `Vlogefp`), and `tools/ppc_model.py` maps the reference's calls to them.
- A branch (`b`) to an import thunk ends the function: a tail call to the import. A function with no `.pdata` length
  (its code region as its end) used to take the thunk's loader words for more of its body: Crackdown's
  sub_82AD6B68 (`b` to DbgBreakPoint's thunk) failed on the word 0 after it, and with it 387 functions that call it
  directly or not. `tools/test_ppc_translate.py` covers it on a made-up image.

## Whole functions translatable (strict count, `share2.py` of 2026-12-02-cpu-extents-2)

| | main 0.1.738 | vmx128-4 |
|---|---:|---:|
| Mirror's Edge functions | 52,199 of 53,832 (97.0%) | 53,821 (100.0%) |
| Mirror's Edge instructions in them | 91.0% | 99.97% |
| Crackdown functions | 40,211 of 41,219 (97.6%) | 41,203 (100.0%) |
| Crackdown instructions in them | 93.9% | 99.95% |

The vector mnemonics alone (before the thunk fix) took Crackdown to 40,816 (99.0%); the thunk fix the other 387.
What is left: Mirror's Edge 11 (setjmp / longjmp 10, a block that falls off its end 1), Crackdown 16 (setjmp /
longjmp 10, jump tables shorter than their bound check 5, a block that falls off its end 1) (`why_tree.py`).

## Tests

- Suite (`test.ps1 -Gpus NVIDIA`, lane A, on 41d6beb6 plus this branch): exit 0, no failure (`suite.log`).
- `cpu_e2e_tests`: Mirror's Edge 578 functions (38,786 instructions, 470 vector ones with their callees; 2,771
  translated with callees), Crackdown 552 (81,039, 19,983 vector; 7,412 with callees): all match the reference, on
  Any360's context and on the runtime's PPCContext. Crackdown's set now has 159,649 blocks, so the block marks grow to
  2^18 (`cpu_e2e_steps.h`).

- `cpu_isa_tests`: 9 new cases (vector_integer, vector_merge_bytes, vector_splat_bytes, vector_unpack, vsr,
  vector_round, vector_estimates, vector_pack_saturate, stvehx), each against the ISA in the guest's element order:
  193 cases, 790,528 states, all match, on Any360's context and on the runtime's PPCContext with volatile memory.
  `vexptefp` checked by name against 2^x over [-126, 127) in steps of 1/4096: relative error at most 2.03e-7 (the
  ISA allows 1/16).
- Mutation campaign (`mut4.py`, `mut4.txt`): 16 mutants of the new translations and helpers, 14 caught by
  `cpu_isa_tests`. Missed: the `vpkuhus128` clamp at 0x1FF instead of 0xFF (equivalent: `packus` saturates to 255
  anyway) and a `Vexptefp` coefficient one unit off (the case reads the same helper; the e2e test compares it with
  the reference's own polynomial).

## Benchmark

`cpu_e2e_bench` and `cpu_e2e_bench_crackdown`, fastest of 5 runs a function, 3 runs each (lane A, cores 8-11):

| run | Mirror's Edge Any360 / ReXGlue ns (speed, geomean) | Crackdown Any360 / ReXGlue ns (speed, geomean) |
|---|---|---|
| 1 | 66,358.6 / 65,846.3 (0.992x, 0.999x) | 228,899.9 / 226,859.7 (0.991x, 1.000x) |
| 2 | 65,041.4 / 64,998.6 (0.999x, 1.004x) | 231,645.7 / 229,728.9 (0.992x, 1.000x) |
| 3 | 65,830.3 / 66,046.8 (1.003x, 1.005x) | 233,023.7 / 231,407.4 (0.993x, 1.003x) |

Parity, as in vmx128-3: the new translations emit the intrinsics the reference recompilation emits, so the same
machine code. The gain of this batch is coverage (above), not speed; nothing is bound in a title yet. A function
over 100x needs a native, not a translation (the vector rows' limit proofs and natives were the next step, stopped
by the 2026-12-14 freeze).
