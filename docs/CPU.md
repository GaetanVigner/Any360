# CPU: Any360's PowerPC translator

The titles' code runs today as ReXGlue recompiled it: every CPU instruction id is `reference` on the progress page,
which counts as not migrated (CLAUDE.md). Any360's own translator reads a title's functions from the PowerPC words of
its XEX image and writes them as C++ on `any360/xdk/ppc_model.h`'s context (`Ctx`: the registers; `Memory`: the guest
memory), with ReXGlue's recompilation kept only as the oracle its output is compared with.

- `tools/ppc_translate.py`: the translator: the command, and what the other tools import. `--image` / `--functions` translate functions of a title (with
  their callees; `--xex` names the libraries of its calls to imports); `--cases` translates the instruction test cases.
- `tools/ppc/`: its parts, one module a family of `db/instructions.json`: `integer`, `compare`, `branch`, `memory` (loads,
  stores, cache), `floating`, `vector`, `system`; `instruction` asks each in turn for a word's statements, `flow` holds the
  control flow around them (extents, jump tables, helpers, imports, calls), `common` what they share.
- `tools/cpu_e2e.py`: the end-to-end set: a title's functions both versions take, translated by Any360 and recompiled
  by ReXGlue (`tools/ppc_model.py`), written into the build folder (nothing of the title is kept in the repository).
- `layer/cpu`: the tests and the benchmark, built with `layer/sys` and run by `layer\sys\test.ps1`.

## What is translated

Whole functions are what a title can run translated, so the share that counts is theirs: a function is translated
only when all its instructions are covered and every function it calls is translated too.

| | slice 1 (2026-11-26) | slice 2 (2026-11-27) | runtime hooks (2026-11-27) | bctr (2026-11-27) | scalar rest (2026-11-28) | vmx128-1 (2026-11-28) | `mffs` / `mtfsf`, cycles (2026-12-01) | vmx128-2 (2026-12-01) | extents (2026-12-01) | extents 2 (2026-12-02) | open tables (2026-12-03) | vmx128-3 (2026-12-04) | vmx128-4 (2026-12-13) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Mirror's Edge functions | 6,514 of 53,832 (12.1%) | 15,644 (29.1%) | 16,272 (30.2%) | 17,321 (32.2%) | 30,907 (57.4%) | 31,436 (58.4%) | 31,457 (58.4%) | 31,519 (58.6%) | 50,787 (94.3%) | 50,874 (94.5%) | 51,909 (96.4%) | 52,199 (97.0%) | 53,821 (100.0%) |
| Mirror's Edge instructions in them | 2.4% | 13.9% | 14.7% | 15.3% | 32.6% | 33.0% | 33.1% | 33.3% | 81.9% | 82.2% | 88.9% | 91.0% | 99.97% |
| Crackdown functions | 4,631 of 41,219 (11.2%) | 11,567 (28.1%) | 12,156 (29.5%) | 13,138 (31.9%) | 14,832 (36.0%) | 16,257 (39.4%) | 16,265 (39.5%) | 16,489 (40.0%) | 29,557 (71.7%) | 36,102 (87.6%) | 38,923 (94.4%) | 40,211 (97.6%) | 41,203 (100.0%) |
| Crackdown instructions in them | 1.3% | 10.6% | 11.4% | 12.3% | 17.4% | 21.4% | 21.4% | 22.3% | 54.5% | 75.2% | 84.4% | 93.9% | 99.95% |
| mnemonics covered (of the 352 the titles use) | 52 | 120 | 125 | 128 | 243 | 295 | 297 | 327 | 327 | 327 | 327 | 341 | +38 vector (127 of the 139 vector ones) |
| their static occurrences in the titles | 86.7% | 96.9% | 97.0% | 97.0% | 97.6% | 99.9% | 99.9% | 99.9% | 99.9% | 99.9% | 99.9% | 99.9% |

The extents column is the function bounds found from the code (below, "Beside the instructions"), on top of everything
before it: the instruction count of the function tables had cut short or broken up most functions with a `nop`, a jump
table or code a branch jumps over. The `mffs` column counts strictly (a function with all its callees, to a fixpoint;
`vmx128-1` so counted: 31,436 and 16,257); since the call-cycle fix, `translate_tree` takes exactly those functions
(before it, a cycle member could stay translated after its partner failed).

The extents 2 column ends a function whose last block ends in a call after that call, as the recompilation does (see
"Where the translation differs"): 98 Crackdown functions so cut short blocked 6,545 others. The open tables column
reads the jump tables without a bound check as the recompilation does (below), on top of the setjmp / longjmp calls
(runtime hooks, 837cce0): 51,756 (96.1%) Mirror's Edge and 38,808 (94.2%) Crackdown functions without it.

What keeps the other functions out, by the calls from otherwise translated functions it blocks (Mirror's Edge, after
the extents): blocks that end without a branch (582; most end in a call to a function that does not return, which the
recompilation lets fall off the C function), `lvsl` (558) and the rest of the vector unit (`vupkd3d128` 46, `vslw128`
26, `vrefp128` 16 ...), jump tables without a bound check (27), setjmp / longjmp and their callers (19).

The vector batch (vmx128-1) covers 51 of the 138 vector mnemonics the titles use, 93.9% of their vector occurrences.
The whole-function share grows less than that: most functions with vector code also hold scalar instructions other
batches add (update forms, `lwarx`, `fcfid` ...). After it the vector unit is out of the first ten (what is left of
it, `vupkd3d128`, `vslw128`, the compares ..., goes with vmx128-2). vmx128-2 adds 27 more by the calls they blocked
(`lvsl` / `lvsr`, `stvrx`, `vrsqrtefp`, `vupkd3d128`, `vspltisb`, the vector shifts, `vrefp`, `vmaxfp` / `vminfp`,
`vcfux`, `vctsxs` and their 128 forms): 75 of the 138, 96.5% of the vector occurrences. vmx128-3 adds the compares
(`vcmpeqfp`, `vcmpgefp`, `vcmpgtfp`, `vcmpbfp`, `vcmpequw`, their record forms and 128 forms), `vslb`, `vctuxs` /
`vcfpuxws128` and `vpkd3d128`: 89 of the 138, 97.7%. Its column is counted on main a419690f, on top of the open tables column; on main 005f6ee (setjmp / longjmp and the
reservation sections in, open tables out) the batch took Mirror's Edge from 51,756 (96.1%) to 52,045 (96.7%) and
Crackdown from 38,808 (94.2%) to 40,091 (97.3%).

vmx128-4 (2026-12-13) adds 38 vector mnemonics (127 of the 139 vector mnemonics the titles use; the 12 left are in no function the strict count misses) and ends a function at a `b` to an import thunk (a tail call), which freed 387 Crackdown functions: Mirror's Edge 100.0% and Crackdown 100.0% of whole functions (strict; 11 and 16 left: setjmp / longjmp, short jump tables, a block falling off its end). See [perf/archive/2026-12-13-cpu-vmx128-4](perf/archive/2026-12-13-cpu-vmx128-4/) (NOTES.md).

## Instructions covered

| Instructions | Encoding | Translation |
|---|---|---|
| `addi`, `li`, `addis`, `lis` | D, opcodes 14 / 15 | `rD = rA + SIMM` (64-bit, SIMM << 16 for `addis`), `rD = SIMM` when rA is 0 |
| `addic`, `addic.`, `subfic`, `mulli` | D, opcodes 12 / 13, 8, 7 | the 64-bit sum, difference or product; CA the carry out of the low word |
| `ori`, `oris`, `xori`, `andi.` (`nop`) | D, opcodes 24-26, 28 | 64-bit; `andi.` sets cr0; `ori 0,0,0` is nothing |
| `lbz`, `lhz`, `lwz`, `stb`, `sth`, `stw`, `stwu` | D, opcodes 34, 40, 32, 38, 44, 36, 37 | big-endian loads (zero-extended) and stores; `stwu` writes the address back into rA's low word |
| `ld`, `std` | DS, opcodes 58 / 62 | big-endian 64-bit load / store |
| `lfs`, `lfd`, `stfs`, `stfd` | D, opcodes 48, 50, 52, 54 | single to double on load, double to single on store (a value that is not a single is cut, not rounded), doubles as their bits |
| `lwzx`, `lbzx`, `lhzx`, `stwx`, `stbx`, `sthx`, `lfsx`, `stfsx` | X, opcode 31 | as the D forms, the address rA + rB (rB when rA is 0) |
| `cmpwi`, `cmplwi`, `cmpdi`, `cmpldi`, `cmpw`, `cmplw`, `cmpd`, `cmpld` | D opcodes 11 / 10, X opcode 31 xo 0 / 32 | the field's lt / gt / eq, so from XER |
| `rlwinm` (`clrlwi`, `rotlwi` ...), `rlwimi` | M, opcodes 21 / 20 | the low word rotated in a doubled 64-bit value, masked by MASK(mb + 32, me + 32); `rlwimi` keeps rA outside the mask |
| `rldicl` (`clrldi`, `rotldi`), `rldicr`, `rldimi` | MD, opcode 30 | the 64-bit rotation masked by MASK(mb, 63), MASK(0, me), MASK(mb, 63 - sh) |
| `or`, `mr`, `and`, `andc`, `xor`, `nor`, `not` | X, opcode 31 | 64-bit |
| `add`, `subf`, `neg`, `mullw`, `addze` | XO, opcode 31 | 64-bit; `mullw` the product of the signed low words; `addze` adds CA, CA the carry out of the low word |
| `extsb`, `extsh`, `extsw`, `cntlzw` | X, opcode 31 | sign extension; the leading zeros of the low word |
| `slw`, `srw`, `srawi` | X, opcode 31 | the low word shifted, 0 for amounts 32-63; `srawi` sets CA when a negative value loses one bits |
| record forms (`.`) of the above | Rc = 1 | cr0 from the low word as a signed compare with 0, so from XER |
| `sync` | X, opcode 31 | a full fence (a `lock or` of nothing on the stack): x86-64 alone lets a later load pass a store |
| `dcbt`, `dcbf`, `dcbfl`, `icbi`, `dst`, `dstt`, `dstst`, `dststt`, `dss`, `dssall`, `lwsync`, `eieio`, `isync` | X, opcode 31 | nothing (cache and stream hints; for the barriers, `isync` included, x86-64's order covers them and a compiler barrier is emitted) |
| `fmr`, `fneg`, `fabs`, `frsp` | X, opcode 63 | the bits, the sign flipped or cleared; rounded to single |
| `fcmpu` | X, opcode 63 xo 0 | lt / gt / eq, so set when unordered (a NaN) |
| `fadds`, `fsubs`, `fmuls`, `fdivs`, `fadd`, `fsub`, `fmul`, `fdiv` | A, opcodes 59 / 63 | the double result, rounded to single for the `s` forms |
| `fmadds`, `fmsubs`, `fnmsubs`, `fmadd`, `fmsub` | A, opcodes 59 / 63 | `std::fma` (one rounding to double), then rounded to single for the `s` forms |
| `mflr`, `mtlr`, `mfctr`, `mtctr` | XFX, opcode 31 xo 339 / 467 | lr / ctr |
| `b`, `bl`, `ba`, `bla` | I, opcode 18 | a jump inside the function (AA: to the sign-extended address itself); `bl` sets lr and calls the callee's translation, a `bl` to the next instruction only sets lr |
| `bc` forms (`beq`, `bne`, `blt` ..., `bdnz`, `bdz`, `bdnzf`, `bdnzt`, `bdzf` ...), with `a` and `l` | B, opcode 16 | the condition of BO / BI (its ignored and hint bits left aside); when BO asks, ctr (64-bit) decremented first and its low word tested; with LK a conditional call, lr set whether it is taken or not |
| `bclr` forms (`blr`, `beqlr` ..., `bdzlr`) | XL, opcode 19 xo 16 | a return, conditional as above; with LK (`blrl`, `beqlrl` ...) the old lr kept, lr set, then the indirect call under the condition |
| `bcctr` forms (`beqctr`, `bnectrl` ...) that leave CTR alone | XL, opcode 19 xo 528 | the condition, then the tail call (LK 0) or, lr set, the call (LK 1); one that decrements CTR is an invalid form and leaves the function out |
| `lbzu`, `lhzu`, `lhau`, `lwzu`, `ldu`, `stbu`, `sthu`, `stdu`, `lfsu`, `lfdu`, `stfsu`, `stfdu` | D / DS, opcodes 35, 41, 43, 33, 58, 39, 45, 62, 49, 51, 53, 55 | the access at rA + d, then that address into rA's low word (rA 0, and rA = rD for loads, left out as invalid forms) |
| `lbzux`, `lhzux`, `lhaux`, `lwzux`, `lwaux`, `ldux`, `stbux`, `sthux`, `stwux`, `stdux`, `lfsux`, `lfdux`, `stfsux`, `stfdux` | X, opcode 31 | as the D forms, the address rA + rB |
| `lha`, `lhax`, `lwa`, `lwax`, `ldx`, `stdx`, `lfdx`, `stfdx`, `stfiwx` | D / DS / X | the algebraic loads sign-extended; `stfiwx` stores frS's low word |
| `lwbrx`, `lhbrx`, `stwbrx`, `sthbrx` | X, opcode 31 | little-endian access (the loads zero-extended) |
| `lwarx`, `ldarx`, `stwcx.`, `stdcx.` | X, opcode 31 | the reserving load keeps the word, as it lies in memory, in `ctx.reserved`; the conditional store is a compare-and-swap of that value with rS, cr0 = 0, 0, stored, so |
| `dcbz`, `dcbzl`, `dcbtst`, `dcbst`; `or rN,rN,rN` (`db16cyc`, `cctpl`, `cctpm`) | X, opcode 31 | zero the 32-byte block, the 128-byte line; the others nothing |
| `andis.`, `xoris`, `orc`, `eqv`, `nand` | D / X | 64-bit; `andis.` sets cr0 |
| `sld`, `srd`, `sraw`, `srad`, `sradi`, `cntlzd` | X / XS, opcode 31 | 0 for amounts 64-127; `sraw` / `srad` take amounts over 31 / 63 as 31 / 63, CA set when a negative value loses one bits |
| `rlwnm` (`rotlw`), `rldic` | M opcode 23, MD opcode 30 | the low word rotated by rB's low 5 bits, masked; the 64-bit rotation masked by MASK(mb, 63 - sh) |
| `addc`, `adde`, `addme`, `subfc`, `subfe`, `subfme`, `subfze` | XO, opcode 31 | the 64-bit sum; CA the carry out of the low word, carry in included |
| `mulhw`, `mulhwu`, `mulhd`, `mulhdu`, `mulld` | XO, opcode 31 | the high word sign- / zero-extended; the high doubleword of the 128-bit product |
| `divw`, `divwu`, `divd`, `divdu` | XO, opcode 31 | the quotient (the word ones zero-extended); 0 for a zero divisor and for the most negative value by -1 |
| `mcrf`, `crand`, `crandc`, `creqv`, `crnand`, `crnor`, `cror`, `crorc`, `crxor`, `mfcr`, `mfocrf`, `mtcrf` (`mtcr`), `mtxer` | XL opcode 19, XFX opcode 31 | the fields and bits of the condition register; `mfocrf` the first field FXM names, the other bits 0 |
| `mffs`, `mtfsf` | X / XFL, opcode 63 | RN is the host's rounding mode (MXCSR RC); the other bits are kept per thread beside the context (`any360/xdk/ppc_status.h`) and only the FPSCR's moves read or write them, FEX and VX made when read |
| `fcfid`, `fctiw`, `fctiwz`, `fctid`, `fctidz` | X, opcode 63 | the conversions; a NaN gives the most negative integer (as a 32-bit value zero-extended for the word ones), values over the largest integer it (over or equal for the word ones) |
| `fsqrt`, `fsqrts`, `fres`, `frsqrte`, `fsel`, `fnabs`, `fnmadd`, `fnmadds`, `fnmsub` | A / X, opcodes 59 / 63 | `std::sqrt`; the reciprocal and reciprocal square root exact and rounded to single; frA >= 0 ? frC : frB; the sign set; `-std::fma` |
| `bctrl` | XL, opcode 19 xo 528 | lr set, then `ANY360_CPU_CALL_INDIRECT(ctx, base, ctr)`: the title's function table in a title, a recorded handler in the tests |
| `mfmsr` | X, opcode 31 xo 83 | a full fence, then rD = the msr's EE (0x8000), the thread's own; no lock |
| `mtmsrd rS,1` | X, opcode 31 xo 178, L = 1 | a full fence, msr's bits 0x8020 from rS, then `ANY360_CPU_ENTER_GLOBAL_LOCK()` when rS is r13, else `ANY360_CPU_LEAVE_GLOBAL_LOCK()`; from r13 EE is cleared whatever r13 holds |
| `mfvrsave`, `mtvrsave` | XFX, opcode 31 xo 339 / 467, SPR 256 | the host thread's copy of VRSAVE (`ppc_status::t_vrsave`): `mtvrsave` keeps rS's low word, `mfvrsave` zero-extends it; before any write, 0 and a line logged (the console's value for a new thread is unknown) |
| `mftb`, `mftbu` | XFX, opcode 31 xo 371, TBR 268 / 269 | rD = `ANY360_CPU_QUERY_TIMEBASE()` (the guest's 50 MHz time base), its high word for `mftbu` |
| `tw`, `twi`, `td`, `tdi` (`twllei`, `twlgei`, `tdllei`, `tdlgei` ...) | X opcode 31 xo 4 / 68, D opcodes 3 / 2 | `ANY360_CPU_TRAP(ctx, base, 0)` when one of the TO field's conditions holds (signed <, >, ==, unsigned <, >; the low words for `tw` / `twi`), nothing for TO 0, always for TO 31; `twi 31,r0,imm` passes imm as the trap's type |
| `bctr` through a jump table | XL, opcode 19 xo 528 | `switch` on the table's index register, a `goto` to each entry's label, `__builtin_trap()` outside the table (see below) |
| other `bctr` | XL, opcode 19 xo 528 | a tail call: `ANY360_CPU_CALL_INDIRECT(ctx, base, ctr)`, then a return |
| `lvx`, `stvx`, `lvx128`, `stvx128` | X opcode 31 xo 103 / 231; VX128_1 opcode 4 | the 16-byte block at (rA + rB) & ~15, its bytes reversed into the host register (`VectorMaskL`) |
| `lvlx`, `lvrx`, `lvlxl`, `lvrxl`, `lvlx128`, `lvrx128`, `lvlxl128`, `lvrxl128` | X opcode 31 xo 519 / 551; VX128_1 | the bytes from the address to its block's end, then zeros (`lvlx`); zeros, then the bytes from the block's start up to the address (`lvrx`, all zeros when aligned) |
| `stvewx`, `stvewx128`, `stvlx`, `stvlxl`, `stvlx128` | X opcode 31 xo 199 / 647; VX128_1 | the element the address selects, at the address & ~3; the first bytes up to the block's end |
| `vaddfp`, `vsubfp`, `vaddfp128`, `vsubfp128`, `vmulfp128` | VX opcode 4; VX128 opcode 5 | per element, flush mode on |
| `vmaddfp`, `vnmsubfp`, `vmaddfp128`, `vmaddcfp128`, `vnmsubfp128` | VA opcode 4; VX128 opcode 5 | per element, rounded once (`Vmaddfp`: FMA3, or its emulation rounded to odd); `vnmsubfp` the sign of `vA * vC - vB` flipped; the 128 forms accumulate in vD (`vmaddcfp128`: vA * vD + vB) |
| `vmsum3fp128`, `vmsum4fp128` | VX128 opcode 5 | the products and sums in double ((x + z) + y, (x + z) + (y + w)) rounded once into every element; a single overflow gives the default NaN |
| `vcfsx`, `vcsxwfp128` | VX opcode 4; VX128_3 opcode 6 | each signed word to single, times 2^-UIMM |
| `vor`, `vxor`, `vand`, `vandc`, `vnor`, `vsel` and their 128 forms | VX / VA opcode 4; VX128 opcode 5 | bitwise; `vor vD,vA,vA` a copy, `vxor vD,vA,vA` zero; `vsel128` takes its mask from vD |
| `vmrghw`, `vmrglw`, `vspltw`, `vspltisw` and their 128 forms | VX opcode 4; VX128 / VX128_3 opcode 6 | merges, a word or a sign-extended 5-bit value in every element |
| `vpermwi128`, `vrlimi128` | VX128_P / VX128_4 opcode 6 | elements picked by an 8-bit selector; vB rotated by whole elements and inserted where the 4-bit mask says |
| `vsldoi`, `vsldoi128`, `vperm`, `vperm128` | VA opcode 4; VX128_5 opcode 4, VX128_2 opcode 5 | 16 bytes of vA then vB, from a byte offset or by a control vector (`PermEpi8`) |
| `lvsl`, `lvsr` and their 128 forms | X opcode 31 xo 6 / 38; VX128_1 | the permute control for the address's low four bits (`VectorShiftTableL` / `R`) |
| `stvrx`, `stvrxl`, `stvrx128`, `stvrxl128` | X opcode 31 xo 679; VX128_1 | the last bytes of vS, from the block's start up to the address (none when aligned) |
| `vspltisb`, `vspltish` | VX opcode 4 | a sign-extended 5-bit value in every byte or halfword |
| `vrefp`, `vrsqrtefp` and their 128 forms | VX opcode 4; VX128_3 opcode 6 | 1 / x rounded once; the vector unit's reciprocal square root estimate table (`Vrsqrtefp`) |
| `vmaxfp`, `vminfp` and their 128 forms | VX opcode 4; VX128 opcode 6 | the host's `maxps` / `minps` |
| `vslw`, `vsrw`, `vsraw` and their 128 forms | VX opcode 4; VX128 opcode 6 | each word shifted by the low five bits of vB's |
| `vcfux`, `vcuxwfp128`, `vctsxs`, `vcfpsxws128` | VX opcode 4; VX128_3 opcode 6 | unsigned words to single times 2^-UIMM; singles times 2^UIMM to signed words, truncated and saturated (NaN 0) |
| `vcmpeqfp`, `vcmpgefp`, `vcmpgtfp`, `vcmpbfp`, `vcmpequw`, their record forms (`.`) and 128 forms | VXR opcode 4; VX128 opcode 6 | each element all ones when the relation holds (`vcmpbfp`: bit 31 above vB, bit 30 below -vB); the record forms set cr6: lt when every element's sign bit is set (with bit 30 for `vcmpbfp.`), eq when none is |
| `vslb` | VX opcode 4 | each byte shifted left by the low three bits of vB's |
| `vctuxs`, `vcfpuxws128` | VX opcode 4; VX128_3 opcode 6 | singles times 2^UIMM to unsigned words, truncated and saturated (NaN and negatives 0) |
| `vpkd3d128` | VX128_4 opcode 6 | vB packed into a D3D vertex format, into element 3 - shift of vD: 0 D3DCOLOR, 1 / 4 two / four shorts (3.0 + x, the exact difference saturated to +-32767), 2 2:10:10:10, 3 / 5 two / four GPU halves (truncated, saturated); format 6 is left out |
| `vupkd3d128` | VX128_3 opcode 6 | the D3D vertex formats 0 (D3DCOLOR), 1 (two shorts), 2 (2:10:10:10), 3 (two halves), 5 (four halves) into x, y, z, w; formats 4 and 6 are left out |
| `lmw`, `stmw` | D, opcodes 46 / 47 | rD / rS to r31, a word each, loads zero-extended; rA in the range loaded is not translated; an address not a multiple of 4 is accessed and logged once (console behaviour unknown) |
| `lswi`, `stswi`, `lswx`, `stswx` | X, opcode 31 xo 597 / 725 / 533 / 661 | bytes from the left of each low word, r31 wrapping to r0, a partial last register zero-filled; NB 0 is 32; the X forms take the count `mtxer` kept (`t_xer_byte_count`, which `mfxer` returns; `--whole-title` with every other code module in `--module` drops `mtxer`'s store when no executable section has `lswx`, `stswx` or `mfxer`; a bind takes both from `code_modules` in the title's `pipeline.json`, and only a list marked complete, with every image there, drops it); `lswx` of 0 bytes keeps rD and logs once |
| `mtfsb0`, `mtfsb1`, `mtfsfi`, `mcrfs` | X, opcode 63 xo 70 / 38 / 134 / 64 | the same kept bits: `mtfsb1` sets FX with an exception bit that was clear, `mcrfs` clears the exception bits it copies; no arithmetic instruction sets them; the record forms are not translated |
| `mfvscr`, `mtvscr` | VX opcode 4, 1540 / 1604 | VSCR kept per thread, NJ set at first; `mtvscr` writes it and logs once when it clears NJ (not applied), no saturating instruction sets SAT |
| `rotld`, `crclr`, `crset`, `crmove`, `crnot`; `db8cyc`, `db10cyc`, `db12cyc` | MDS, XL, X | `rldcl` with mb 0, the one-operand forms of `crxor`, `creqv`, `cror`, `crnor`; the delay hints nothing. `a`, `sub`, `subc`, `subi`, `subic`, `cmp`, `cmpi`, `cmpl`, `cmpli` are the words of `addc`, `subf`, `subfc`, `addi`, `addic` and the word or doubleword compares. Not translated (`isa_differences.json`): `rfi` (differs), and as unknown `sc`, `svca`, `rfid`, `hrfid`, the SLB and TLB instructions, `attn`, `popcntb`, `rac` |

Beside the instructions:

- Jump tables are found from the words before each `bctr`, back to the first unconditional branch, as the titles'
  recompilation finds them: the `mtctr` of the target; for tables of offsets the `add` of a base and the `rlwinm` that
  scales the offset; the indexed load (`lwzx`: a table of addresses; `lhzx` / `lbzx`: offsets from the base); the
  `slwi` that scales the index, followed back to the index register; the `lis` / `addi` (or `ori`) pairs of the base
  and of the table. The entry count is the index's bound check before the `bctr` (`cmplwi` / `cmpwi` index,n: n + 1;
  `clrlwi` index,n: 2^(32 - n)); a table without one is read up to 512 entries and stops at the first entry at or
  past the function's end (its `.pdata` length, else its code region). Either way the table stops at the first entry
  that is not a word-aligned address in the function's code region at or after its start (none: a tail call through
  ctr); an entry on a word 0 / 0xFFFFFFFF is a case that traps, and a table of offsets without a base takes its code
  region's start. Over every `bctr` of Mirror's Edge (1,264) and Crackdown (1,319) this gives the recompilation's
  switch (same index register, same targets) or its tail call, except for the one table read shorter than its bound
  check (Crackdown), which is left out (the function is not translated): an index within the bound has no code to go
  to.
- A function's instructions are found from its code (`discover`), as the recompilation finds them: from the entry, a
  block runs to a `blr`, an unconditional branch or a `bctr`, or stops before a word 0 / 0xFFFFFFFF, and every
  internal branch or jump table target starts a block. A target is internal when it lies within the function's
  `.pdata` length (read from the image's PE headers; without `.pdata`, its code region: the executable sections cut at
  two or more words 0 / 0xFFFFFFFF) and is no other function's start; a jump table target past that end extends it to
  the target + 4. The instructions are translated in address order, words no block reaches left out. The function
  table gives only the starts. Over every function of Mirror's Edge and Crackdown this gives the recompilation's
  instructions and labels, but for the refused jump tables and one data word the tables list as a function.
- A function whose last block ends in a call ends after that call, as the recompilation's C function does (see "Where
  the translation differs"). Any other block that does not end in a branch (the function's last, or one followed by
  words no block reaches) leaves the function out: the recompilation lets its C function end there or run into the
  next block, the PowerPC does not.
- A function that stores r1 to, or loads it from, memory other than the stack (setjmp, longjmp) is left out, and so
  are its callers: its second return, or its return to another frame, is not a structured call. The recompilation
  replaces calls to them with `ppc_setjmp` / `ppc_longjmp` from a per-title config.
- Each `switch` case is a label of the function: a table entry outside it or on another function's start leaves the
  function out.

- LK sets lr to the next address whether the branch is taken or not. Unknown for a branch not taken: the PEM's text on
  bc, bclr and bcctr ("If LK = 1, ... is placed into the link register", LR affected if LK = 1) names no condition, its
  pseudo-code sets LR inside the condition, and no other document is at hand (`isa_differences.json`, "unknown").
- A conditional call to setjmp or longjmp leaves the function out.

- A branch to another function's start (a tail call, `b` or a conditional branch) becomes that function's translation
  and a return. A branch to the function's own start is a loop.
- A call or branch to the ABI's register save and restore helpers (`__savegprlr_n`, `__restgprlr_n`, `__savefpr_n`,
  `__restfpr_n`), which no function table lists, is recognized by their code and becomes `SaveGprLr` / `RestGprLr` /
  `SaveFpr` / `RestFpr` of ppc_model.h.
- A call or branch to an import's thunk (the XEX loader's words `0x01LLOOOO 0x02LLOOOO`, then `mtctr r11; bctr`:
  library LL of the XEX's import libraries header, ordinal OOOO) becomes `ANY360_CPU_CALL_IMPORT(ctx, base, <library>,
  <ordinal>)`, for example `ANY360_CPU_CALL_IMPORT(ctx, base, xboxkrnl, 304)` (`RtlLeaveCriticalSection`): a title binds
  it to `any360::sys` by library and ordinal. `--xex` gives the translator the library names; without it, calls to
  imports are left out as before.
- A call to the XDK C runtime's `setjmp` or `longjmp`, recognized by their first words (the same in every title known:
  `setjmp`'s check of its hook, `mflr` / `mfcr` and the stores of f14 on; `longjmp`'s frame, value and buffer checks),
  becomes the host's, keyed by the guest buffer's address, as the titles' recompilation does from the addresses its
  manifest gives: `env = ctx; temp = ANY360_CPU_SETJMP(r3); if (temp != 0) ctx = env; r3 = temp` (the context setjmp saw
  comes back when it returns from a longjmp), and `ANY360_CPU_LONGJMP(ctx, base, r3, r4)`. A branch to `setjmp` (it
  would return from the frame it saves) is left out; a branch to `longjmp` is a call that does not return. The two
  functions themselves, which load or store r1 off the stack, stay untranslated.
- What needs the runtime is a macro the including code defines, like `ANY360_CPU_CALL_INDIRECT`:
  `ANY360_CPU_CALL_IMPORT`, `ANY360_CPU_CHECK_GLOBAL_LOCK`, `ANY360_CPU_ENTER_GLOBAL_LOCK`,
  `ANY360_CPU_LEAVE_GLOBAL_LOCK`, `ANY360_CPU_GLOBAL_LOCK_STATE`, `ANY360_CPU_QUERY_TIMEBASE`, `ANY360_CPU_TRAP`,
  `ANY360_CPU_SETJMP`, `ANY360_CPU_LONGJMP`. The tests define them as recorded
  handlers (`layer/cpu/tests/cpu_hooks.h`) whose every call and argument, in order, both versions must match.
  `tools/ppc_model.py` turns the recompiled code's `__imp__<name>(ctx, base)` (library and ordinal from
  `db/system_calls.json`), `REX_*_GLOBAL_LOCK()`, `REX_QUERY_TIMEBASE()`, `ppc_trap(ctx, base, n)`, `ppc_setjmp` and
  `ppc_longjmp` (and `PPCContext env` into `Ctx env`) into the same macros, so both versions call the same handlers.
- The floating-point flush mode follows the titles' recompilation: the scalar unit runs with the host's MXCSR keeping
  denormals, the vector unit with it flushing them (denormals-are-zero and flush-to-zero: VMX's non-Java mode). The
  translation knows the mode after each instruction (unknown after a label, a call or an indirect call) and sets it
  before a floating-point instruction (scalar loads and stores included) that needs the other one:
  `fpscr.disableFlushMode()` / `enableFlushMode()` when the mode is unknown (they test the bit first),
  `disableFlushModeUnconditional()` / `enableFlushModeUnconditional()` when it is known to be the other one.
- Vector registers: `Ctx` has v0-v127 (VMX128's 128 registers; the VX128 forms split their numbers over the word's
  fields). A register holds the guest's 16 bytes reversed: guest element i (big-endian word i in memory) is host lane
  3 - i, so loads and stores shuffle with `VectorMaskL` and every element index is mirrored.
- The vector unit's register save and restore helpers (`__savevmx_n` / `__restvmx_n`: v_n..v31 or v_n..v127 at r12
  minus 16 a register, r11 left at -16) are recognized by their code too and become `SaveVmx` / `RestVmx`.
- Vector words are named as ReXGlue's disassembler names them (its VMX128 table, in its order:
  `VMX128_FORMS` of `tools/ppc/vector.py`). Every vector word of Mirror's Edge's and Crackdown's functions checked (110,000)
  decodes to the mnemonic and operands of the recompiled code's comment.

`tools/ppc_translate.py --cases` stops the build when a mnemonic of `COVERED_MNEMONICS` (the list the roadmap marks
`translated`) has no case in `isa_cases.txt`; `tools/cpu_e2e.py` stops it when a function the translator takes names an
instruction that is not in that list, or when the two versions of a function differ in their steps or their
flush-mode changes.

The other special-register moves are not translated, and `isa_differences.json` lists each under `unknown` with its reason: the supervisor SPRs (the titles' code contains `mfmsr` / `mtmsrd`, which are supervisor-level, but no document at hand says whether titles run privileged or lists the SPRs of the console's processor), the SPR names of other processors, the segment register moves and `mtmsr`.

### The console's results

The console is the reference, not ReXGlue. Where a document settles a result the translation gives the console's, and
`layer/cpu/tests/isa_differences.json` says, one instruction at a time, how the three relate: `expected` (the
translation gives the console's result and ReXGlue another), `differs` (the translation does not give it yet) and
`unknown` (no document at hand settles it; never counted as a pass). `cpu_instruction_tests` takes a difference from
ReXGlue as expected only when a reference written apart from both (`float_reference.h`, integers only;
`vmx_float_reference.h`) gives every bit of the translation's result. The rules are in `any360/xdk/ppc_console.h` and
`ppc_console_vmx.h`; `any360/xdk/ppc_model.h` keeps ReXGlue's, which the natives' proofs run on. What changed on
2026-12-30, with the sources in `layer/cpu/tests/isa_differences.json`:

- `fmadds`, `fmsubs`, `fnmadds`, `fnmsubs` round once (641 x 6700417 x 2^-56 + 1: 0x3F800001; ReXGlue 0x3F800000).
- A NaN an operation makes has sign 0 (0x7FF8000000000000, 0x7FC00000 in the vector unit; ReXGlue the host's, sign 1).
- Of several NaN operands the first of frA, frB, frC (vA, vB, vC) is kept, made quiet; the negated multiply-adds do not
  negate it.
- `stfs` of a value that is not a single cuts it (1/3: 0x3EAAAAAA; ReXGlue rounds, 0x3EAAAAAB).
- `sraw` / `srad` by the width or more set CA to the sign. `fctid` / `fctidz` of 2^63 give 2^63 - 1.
- `mtfsf` reads FM from field 0 on.
- `vmaxfp` / `vminfp` keep a NaN, and give +0 / -0 for two zeros of different signs; `vcmpbfp` sets both bits for a NaN
  and its record form never sets cr6's lt; `vexptefp` of an infinity and `vlogefp` of a negative denormal give the
  manual's values.

`tools/ppc_translate.py --rexglue-rules` gives ReXGlue's results: `tools/cpu_e2e.py` compares whole functions with it
(0 different), and the console's results are checked one instruction at a time. `cpu_isa_tests` prints each by name.

### Where the translation differs from the ISA

- `mtmsrd rS,1` copies the bits 0x8020 of rS into msr (EE and IR), where the ISA copies EE and RI (0x8002); the
  interrupts it enables or disables are the runtime's global lock instead, taken when rS is r13 (the kernel's
  `mtmsrd r13,1` that disables interrupts, r13 holding the processor block's address) and released for any other
  register (the `mtmsrd rX,1` that puts back what `mfmsr rX` read). `mfmsr` reads the thread's own EE: a section
  another thread holds does not show, and the host clears EE while it runs an interrupt callback (`any360/xdk/ppc_msr.h`); recompiled code reads the lock's
  count, which reads enabled there. A section
  ReXGlue's code opened does not clear r13's EE, so a translated `mfmsr` inside it reads enabled: the value read
  changes, the exclusion does not.
  `--rexglue-rules` keeps ReXGlue's forms (`mfmsr` reads the lock).
- A section `mfmsr rX; mtmsrd r13,1` ... `mtmsrd rX,1` that holds only a reservation pair (`lwarx` / `ldarx` ...
  `stwcx.` / `stdcx.`), register arithmetic, compares and branches to its own instructions, and that nothing outside
  enters, runs without the global lock (sections that share code, such as a failure path two of them branch to, go
  together, when they save into the same register and nothing else enters them): `mfmsr rX` waits for no lock (the thread's own EE; under `--rexglue-rules`
  `ANY360_CPU_GLOBAL_LOCK_STATE()`, the lock's value without waiting for it), the two `mtmsrd` keep their msr update; none of the three keeps its fence (`mfmsr` /
  `mtmsrd` order no storage access on the console, the guest's `sync` / `lwsync` / `eieio` do, and the store
  conditional is a locked compare and swap, a full fence on x86-64). On the console turning interrupts off
  excludes no other core: the reservation alone makes the update atomic. Every other section keeps the lock, as the
  recompilation does (Mirror's Edge 194 of 199 sections without it, Crackdown 88 of 98, Call of Duty: Black Ops 699
  of 700; `--keep-global-lock` keeps it everywhere).

- `bctr` through a jump table with an index outside the table: `__builtin_trap()`, as the recompilation; the ISA
  jumps to whatever address the word past the table holds. The bound check before a table keeps the index inside on
  the titles' paths; a table without one (10 in each title) ends, as the recompilation's, at its first entry past the
  function's end, so an index the title's own logic keeps in a longer table would trap. An entry on a word 0 /
  0xFFFFFFFF traps too, as the recompilation; the ISA runs that word.
- No floating-point arithmetic instruction sets an FPSCR status bit (FX, the exception bits, FPRF, FR, FI), and no
  saturating vector instruction sets VSCR[SAT]: `mffs`, `mcrfs` and `mfvscr` read what the moves wrote. The exception
  enables, NI and a cleared VSCR[NJ] are kept and not applied.
- `stwcx.` / `stdcx.` take "no other processor has stored there" from a compare and swap with the value loaded
  (`any360/xdk/ppc_reservation.h`): a store of the same value back by another thread does not end the reservation,
  and the thread's own store of another value there does.
- A section run without the global lock keeps that rule: between its `lwarx` and `stwcx.` another core can change
  the word and put the old value back, and the store then succeeds where the console's fails (ABA). It matters only
  where the word's value is not the whole state the update depends on, such as the head of a lock-free list whose
  next pointer was read between the two and whose node was popped and pushed back; a lock, a counter or a
  reference count is unaffected. The bound form is off by default (no title's build binds a reservation list).
- `vrefp`: 1 / x rounded once; the ISA's is an estimate within 1/4096 (`vrsqrtefp` is the hardware's estimate table:
  within 1.96e-4 of 1 / sqrt(x) over a million inputs, above it for most).

Where the ISA leaves a result undefined, the translation gives the recompilation's, which the tests take as expected:
the quotient of a division by zero or of the most negative value by -1 (0), the high words of `divw`, `divwu`,
`mulhw`, `mulhwu`, `fctiw`, `fctiwz`, the bits of `mfocrf` outside its field (0). An `mtocrf` whose mask does not name exactly one field writes every field it names, as `mtcrf`. `fres` and `frsqrte` give the exact
result rounded to single, an estimate the ISA allows (the console's own estimate tables give other values).


- A function whose last block ends in a call (`bl`, `bctrl`, `blrl`) ends after it, as the recompilation: the PowerPC
  would run on into the words after it if the callee returned. In the titles these calls are to functions that do
  not return (exception throws, fatal errors: the next word is another function's start or data), so the paths do
  not meet; but no rule here proves the callee does not return.

The vector unit's own rules are kept and checked by name too: denormals flushed (non-Java mode: 0x00000001 + 0 gives
0, entered with the flush mode off), `vmaddfp` rounded once ((1 + 2^-12)^2 - 1: 0x3A000400; rounded twice:
0x3A000000).

The recompilers differ as well: Mirror's Edge was recompiled by an older ReXGlue, whose `vmaddfp` / `vnmsubfp` round
twice and whose `vmsum3fp128` / `vmsum4fp128` round after every step (`dpps`). The translation follows the current one
(Crackdown's, and the ISA's single rounding); `tools/cpu_e2e.py` leaves out the Mirror's Edge functions whose
reference has those statements (12).

### Where the recompilation differs from the ISA

The stock ReXGlue 0.10.0 codegen writes some vector instructions into vD one lane at a time while still reading the
sources, so with vD the same register as vA or vB a later statement reads bytes an earlier one overwrote:

- `vpkuhus` / `vpkuwus` and their 128 forms: `vpkuhus vD,vD,vZero` gives guest elements 4-7 as 0 (Burnout Paradise's
  VP6 IDCT and colour packers: the green chroma streaks over its videos).
- `vpkd3d128` formats 3, 4 and 5 packed into their own source; its half formats (3, 5) also encoded IEEE halves
  (denormals, a saturation at 65504) where the VMX128 unit writes GPU halves (no denormal, truncated, the extended
  range up to 131008).

Both are fixed in Any360's ReXGlue patch series (`sdk/rexglue-sdk/patches`, [SDK.md](SDK.md)): `0001` for
`vpkd3d128`, `0002` for the unsigned saturating packs.

The translation reads both sources first (`vector_pack_unsigned` in the ISA cases: vD = vA, vD = vB, all three
equal). `tools/vector_alias_check.py` finds every such instruction in a title's generated code (a lane read after
another lane of the same register was written by the same instruction); `tools_vector_alias_tests` runs it on every
title whose generated code is on the machine, against `tools/vector_alias_pending.json` (the most sites each
title may have until it is regenerated with the shared SDK; more fail the suite, fewer are reported so the entry is
lowered).

## Tests

- `tools/test_ppc_discover.py` (run by the suite): the function discovery on a made-up image (PE headers, `.text`,
  `.pdata`): blocks and the words left out, tail calls to a function inside and outside the range, the `.pdata` and
  the code region bounds, case blocks past `.pdata`, a table shorter than its bound check, a table without a bound
  check (an entry on a word 0, an entry past the function's end), setjmp / longjmp, a block
  that falls off, a function that ends in a call, a block that stops before a null word; the translation of each.
- `cpu_isa_tests`: each case of `layer/cpu/tests/isa_cases.txt` (184 cases, encoded words ending in `blr`; `import`
  lines make addresses import thunks for the cases) translated at build time, against the ISA's definition of the
  same instructions written by hand in the test (Power ISA 2.06 Book I; VMX128 as the Xbox 360's vector unit defines
  it; the runtime hooks' calls, in order, as the recorded handlers see them), on 4,096 register states each (753,664
  in all), integer edge values included, and edge operands the forced registers do not reach put in the cases
  themselves (`li` of a zero or -1 divisor, of shift amounts 0 to 127); floating-point cases draw their operands from
  edge values (zeros, infinities, a NaN, denormals, values that round or overflow); vector registers draw each element
  from eighths, data words and edge values (zeros, ones, infinities, quiet and signalling NaNs, denormals, the
  smallest normal, the largest single), and the vector cases are written on the guest's elements. Each floating-point
  instruction is the first one of a case, so that its flush-mode change is checked (`flush_switch` checks the changes
  between the two units). A carry an instruction sets is read by the next one (or captured with `addze`), so that no
  carry goes unchecked. Every register (v0-v127 included) and every byte of guest memory compared. A line
  `@<address> <words>` of the cases file is data (a jump table) the translator reads and the test writes into guest
  memory (`kCaseData` in the generated header): the `bctr` cases expect the ISA's jump to the address read from the
  table, against the translation's `switch` on the index.
- `cpu_e2e_tests` (Mirror's Edge), `cpu_e2e_tests_crackdown` and `cpu_e2e_tests_codbo`: the end-to-end sets (the titles of
  `ANY360_CPU_E2E_TITLES`): 300 of the functions both versions take, spread over the image, up to 16 more for each
  runtime hook, of the functions whose own code calls it, and 100 more among those with vector instructions (one for
  each vector mnemonic they hold, the rest spread), each run from 64 register states on two guest spaces that start
  with the same memory; every register and every byte either version touched, and every runtime hook's call in order,
  must match. Runs on made-up
  data are bounded: both versions pass `ANY360_CPU_STEP()` at each function entry and label and `ANY360_CPU_ENTER()` at
  each entry, and a run that passes 16,384 steps or nests 256 calls stops there, in both at the same point. Built only
  where the title's files are (`titles/<title>/pipeline.json`: `image`, `generated`, `xex`); a title without them
  shows as a disabled test (`Not Run`). A checkout without `docs/data/functions-<title>.json` (not kept in the
  repository) makes it at configure time (`tools/inventory.py`).
  Two labels. `e2e_landing`, at every landing: `cpu_e2e_tests` runs the 64 states of every pair and, for a title
  with a `cpu_reservation.txt`, the aimed states of the functions it lists (`list=<file>`); `cpu_e2e_tests_rex`
  the same; `cpu_bind_tests`. `e2e_full`, when `tools/ppc` or `layer/cpu` changes: `cpu_e2e_tests_part_<k>`, the
  plain states and one part in 12 of the aimed ones (`part=<k>/12`; 40 for Crackdown, `part=<k>/40`), and `cpu_e2e_tests_parts`, which checks that
  the parts add up to every function left (`tools/cpu_e2e_parts.py`). Each entry has a 300 s limit.
  The tests and the bench build with SSE4.1, as the titles' recompiled code does.
- Its coverage: a copy of the translated header (`cpu_e2e_blocks.h`, run first on each state; the compared header has no marks, which moved float conversions around the flush-mode changes) marks each block of its functions with `ANY360_CPU_BLOCK(n)` (the entry, each
  label, and the statement after each call or branch that may leave; a block after an unconditional branch with no
  label is dead and not counted), and the test prints the share of blocks its states reach. After the 64 states a
  pair, every translated function (root or callee) whose blocks are not all reached runs 192 aimed states, both
  versions called directly: about half of r3-r31 (r13 apart) and 5 words in 16 of every page drawn from the constants
  its tree compares against or masks with (compare immediates, `rlwinm` / `andi.` masks, trap bounds; `cpu_e2e.py`
  writes them in the table), as the value, one more, one less, some of its bits, or replicated into every byte or
  halfword of the word for byte and halfword loads. Mirror's Edge: 112,514 blocks in 4,874 translated functions,
  14.8% reached by the pairs' states (2026-12-31). `cpu_e2e_tests 64 plain` runs the pairs' states only, `blocks=<file>` writes
  each block's lines and state (the mutation campaigns draw from the reached lines).
  `tools/test_cpu_e2e.py` tests the markers and the constants, `cpu_isa_tests` the aimed draws. A `__builtin_trap()`
  (a jump table's out-of-range index or null entry) is `ANY360_CPU_UNREACHABLE()` in the stepped headers: the run
  stops there as at its bound, in both versions.
- `cpu_e2e_bench` (and `cpu_e2e_bench_crackdown`): each function of the set, Any360's translation against ReXGlue's recompilation, without the steps:
  64 rounds over the states on one memory, every timed run starting from the same memory, on the states whose every
  call of the rounds ends within the bounds; ns a call and host allocations a call.

## Binding

What a title needs to run translated functions in place of its recompiled ones, built and tested without a game
launch (docs/perf/archive/2026-12-01-cpu-binding-1/, NOTES.md there for what the in-game check still has to watch):

- Context: the generated headers take their context type from `ANY360_CPU_CONTEXT` (ppc_model's `Ctx` by default, the
  runtime's `PPCContext` in a title) and their vector temporaries' type from its members; the save and restore helpers
  work on either by member. `ANY360_CPU_VOLATILE_MEMORY` makes every load and store volatile, as the runtime's
  `REX_LOAD` / `REX_STORE` (a loop polling a word another thread writes reads it each time). `cpu_isa_tests_rex` (with
  volatile memory) and `cpu_e2e_tests_rex` run the same cases and functions compiled on PPCContext, through a copy of
  the test's context into a `PPCContext` and back (tests/cpu_bridge.h). With volatile memory, which NaN a product of
  two NaN operands of different payloads returns can differ from the recompiled code's (the host's operand order is
  the compiler's choice).
- Memory-mapped I/O: the translator marks the loads and stores whose base may hold an address of the GPU's register
  window as the recompiler does (lis of 0x7FC8-0x7FCF or 0x7FEA, oris of one, copied by or / mr / ori, an eieio right
  after the access), and writes them as `ANY360_CPU_MM_LOADn` / `ANY360_CPU_MM_STOREn`; checked against every
  `REX_MM_` access of Mirror's Edge and Crackdown (0 disagreements), and in the e2e sets, which now take the functions
  with I/O accesses.
- Imports: `ANY360_CPU_CALL_IMPORT(ctx, base, library, ordinal)` runs any360::sys's export of that import, found by
  (library, ordinal) in a table generated from db/system_calls.json (tools/cpu_imports.py) at compile time and by name
  in `kExports` once a call site (any360/cpu/imports.h; `cpu_imports_tests`).
- Indirect calls: `ANY360_CPU_CALL_INDIRECT` expands to the title's `REX_CALL_INDIRECT_FUNC`, its function table and
  fallback lookup, so a call reaches the bound translation or the recompiled function alike.
- The function table's format is Any360's (`any360/sys/dispatch_table.h`): 4 bytes a 4-byte guest code slot, the host
  function's offset from the module's anchor (a function in its own host image), 0 for none or out of 32-bit reach
  (another module more than 2 GB away: the resolve path finds it in the dispatcher's map and never writes it back).
  A module declares its anchor at load (`rex::memory::DeclareCompactFunctionTable`, from its generated init); one that
  does not keeps 8-byte host pointers, so a runtime with the format serves regenerated and older titles alike. The
  runtime writes every entry through `Memory::SetFunction`, overrides included (`host_dispatch_table_tests`: near, far,
  near again and cleared at one address; `sys_dispatch_table_tests`: the format). Half the table: Crackdown 20.7 to
  10.4 MB, Mirror's Edge 25.3 to 12.7 MB. A bctrl is otherwise a table load and an indirect call: its floor is the
  call itself (perf/archive/2026-12-11-cpu-dispatch-compact, the limit proof).
- Bind list: `tools/ppc_bind.py` translates a list of a title's functions (a file of addresses) with every callee
  outside the list called as the title's own `sub_<address>` (natives and bindings already in place keep running) and
  writes `extern "C" sub_<address>` overrides of the title's weak symbols, which its direct calls and its function
  table reach; the runtime hooks expand to the title's runtime (any360/cpu/rexglue_bind.h), and reservation sections
  run without the global lock, `mfmsr` reading the runtime's lock count. It needs the title's function table
  (`docs/data/functions-<title>.json`, made by tools/inventory.py) in the checkout the title builds from. The CMake
  function `any360_cpu_bind(<target> TITLE <title> LIST <file> PCH <title>_pch.h)` adds it to a title's build; each
  title's list is `titles/<title>/cpu_bind.txt` (CoD: its six hitch functions; Mirror's Edge, Crackdown: every function
  with a lock-free section). `cpu_bind_tests` runs the e2e set's bind list (every other function bound, calls out of
  the list to the reference) against the reference; the e2e set includes every function a title's list binds;
  `cpu_bind_compile` compiles that list as a bind file against Mirror's Edge's own generated header and the runtime's
  headers.
- Reservation list: the interlocked functions of a title change over together, so `titles/<title>/cpu_reservation.txt`
  holds every function with a `lwarx` / `ldarx` / `stwcx.` / `stdcx.` (`tools/cpu_reservation_list.py --title <title>
  --out <file>`). The e2e set takes those both tools translate and binds them, and `cpu_reservation_compile` compiles
  the whole list as a bind file. CoD: Black Ops: 391 functions, all bound and compiled; all run bound against the
  recompiled code; 338 also run whole, 53 cannot (a callee holds statements of an older recompiler). No title's build
  binds the list.

## Done

An instruction id turns `native` only when Any360's translation of it runs in a title: the title's functions bound to
their translations, checked in game (0 different) and measured there. Before that it can be `translated`, a state of its own
on the progress page (cyan) and in `db/instructions.json`, which does not count as native. `tools/cpu_tested.py` fills
it, never a hand: a word of a case `cpu_isa_tests` checks has that id, an archived run of `cpu_instruction_bench` has its row,
and `layer/cpu/tests/isa_differences.json` lists it neither under `differs` nor under `unknown`. No run of that
benchmark is archived yet, so by these rules no id has the state (2026-12-30). The roadmap marks the others the translator decodes `decoded by the
translator`. The binding above is ready for that check; the in-game step is a title's build with `any360_cpu_bind` and
a list, halved until the frame and the logs match the recompiled run.

## Measures

The results are in [perf/archive/2026-11-26-cpu-translator-slice1](perf/archive/2026-11-26-cpu-translator-slice1/),
[perf/archive/2026-11-27-cpu-translator-slice2](perf/archive/2026-11-27-cpu-translator-slice2/),
[perf/archive/2026-11-27-cpu-runtime-hooks](perf/archive/2026-11-27-cpu-runtime-hooks/),
[perf/archive/2026-11-27-cpu-bctr](perf/archive/2026-11-27-cpu-bctr/),
[perf/archive/2026-11-27-cpu-scalar-rest](perf/archive/2026-11-27-cpu-scalar-rest/),
[perf/archive/2026-11-27-cpu-vmx128-1](perf/archive/2026-11-27-cpu-vmx128-1/),
[perf/archive/2026-11-28-cpu-e2e-coverage](perf/archive/2026-11-28-cpu-e2e-coverage/),
[perf/archive/2026-12-01-cpu-scalar-rest-2](perf/archive/2026-12-01-cpu-scalar-rest-2/),
[perf/archive/2026-12-01-cpu-vmx128-2](perf/archive/2026-12-01-cpu-vmx128-2/),
[perf/archive/2026-12-01-cpu-extents](perf/archive/2026-12-01-cpu-extents/),
[perf/archive/2026-12-02-cpu-extents-2](perf/archive/2026-12-02-cpu-extents-2/),
[perf/archive/2026-12-03-cpu-open-tables](perf/archive/2026-12-03-cpu-open-tables/),
[perf/archive/2026-12-11-cpu-dispatch-compact](perf/archive/2026-12-11-cpu-dispatch-compact/),
[perf/archive/2026-12-02-cpu-reservation-sections](perf/archive/2026-12-02-cpu-reservation-sections/) and
[perf/archive/2026-12-01-cpu-vmx128-3](perf/archive/2026-12-01-cpu-vmx128-3/) (NOTES.md), and indexed in
[perf/FUNCTIONS.md](perf/FUNCTIONS.md).
