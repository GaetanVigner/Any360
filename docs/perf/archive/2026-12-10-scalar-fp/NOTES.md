# Scalar floating point: translated instructions against ReXGlue's, and the host's floor

Group 1 of the 100x-or-limit pass on the translated scalar and FP instructions: the arithmetic and fused forms
(fadd/fsub/fmul, fmadd/fmsub/fnmadd/fnmsub and their single forms). Next groups, in `histogram.md` order: fmr/fneg/fabs,
fcmpu, frsp, fcfid, fdivs, fsel, fctiwz/fctidz, fsqrts, the FPSCR/CR1 updates, then the integer divides and carry chains.

## Method

- `tools/scalar_bench.py` writes, for each instruction, its PowerPC words as a dependency chain of 64 and 128
  instructions and over eight independent registers (64 and 128). `tools/ppc_translate.py --bench-cases` translates them
  (Any360's code). The tool also writes ReXGlue's statements for the same words, as they stand in a title's generated code,
  and stops if the two differ. They are equal in all 70 blocks, including the `ctx.fpscr.disableFlushMode()` that
  starts each block.
- `cpu_scalar_bench` (layer/cpu/tests) times ns an instruction = (t(128) - t(64)) / 64. Each value is the fastest of 15
  interleaved samples of about 10 ms. Runs were pinned to logical CPU 8 (mask 0x100) with its sibling idle, lane A
  (`machine-lock.ps1`, cores 0x0F00), on a Ryzen 7 7800X3D (Zen 4).
- Columns:
  - original: ReXGlue's statements.
  - Any360: the translation, both built with `-msse4.1` on `PPCContext` as titles build them.
  - FMA3: the same translation built with `-mfma -ffp-contract=off` (the archived runs; the blocks are now built `target("fma")`, see Hazards found).
  - floor: the block's operations on host locals (no `PPCContext`), each statement a single host operation.
- Three runs are kept (`cpu_scalar_bench_run*.txt`). The table below gives their medians.
- Chain rows vary up to about 20% between runs: the CPU boost clock drifts on a 3-cycle chain. Independent rows agree
  within 2%.

| instruction | original ns | Any360 ns | FMA3 ns | floor ns | speed | FMA3 speed | ceiling |
|---|---:|---:|---:|---:|---:|---:|---:|
| fadd (chain) | 0.808 | 0.752 | 0.767 | 0.649 | 1.07x | 1.05x | 1.24x |
| fadd (independent) | 0.078 | 0.078 | 0.075 | 0.076 | 1.00x | 1.04x | 1.03x |
| fsub (chain) | 0.795 | 0.750 | 0.775 | 0.755 | 1.06x | 1.03x | 1.05x |
| fsub (independent) | 0.076 | 0.075 | 0.076 | 0.076 | 1.01x | 1.00x | 1.00x |
| fmul (chain) | 0.687 | 0.741 | 0.679 | 0.619 | 0.93x | 1.01x | 1.11x |
| fmul (independent) | 0.076 | 0.075 | 0.076 | 0.076 | 1.01x | 1.00x | 1.00x |
| fmadd (chain) | 1.056 | 1.049 | 0.814 | 0.820 | 1.01x | 1.30x | 1.29x |
| fmadd (independent) | 1.094 | 1.072 | 0.101 | 0.101 | 1.02x | 10.83x | 10.83x |
| fmsub (chain) | 1.055 | 1.049 | 1.074 | 0.914 | 1.01x | 0.98x | 1.15x |
| fmsub (independent) | 1.069 | 1.075 | 0.102 | 0.102 | 0.99x | 10.48x | 10.48x |
| fnmsub (chain) | 1.078 | 1.058 | 0.834 | 0.907 | 1.02x | 1.29x | 1.19x |
| fnmsub (independent) | 1.101 | 1.095 | 0.102 | 0.101 | 1.01x | 10.79x | 10.90x |
| fnmadd (chain) | 1.124 | 1.100 | 0.829 | 0.812 | 1.02x | 1.36x | 1.38x |
| fnmadd (independent) | 1.115 | 1.098 | 0.101 | 0.102 | 1.02x | 11.04x | 10.93x |
| fadds (chain) | 1.901 | 1.852 | 2.150 | 1.827 | 1.03x | 0.88x | 1.04x |
| fadds (independent) | 0.240 | 0.235 | 0.334 | 0.245 | 1.02x | 0.72x | 0.98x |
| fsubs (chain) | 1.872 | 2.190 | 2.195 | 1.978 | 0.85x | 0.85x | 0.95x |
| fsubs (independent) | 0.235 | 0.240 | 0.337 | 0.245 | 0.98x | 0.70x | 0.96x |
| fmuls (chain) | 2.429 | 1.843 | 1.846 | 1.834 | 1.32x | 1.32x | 1.32x |
| fmuls (independent) | 0.252 | 0.234 | 0.375 | 0.280 | 1.08x | 0.67x | 0.90x |
| fmadds (chain) | 2.022 | 2.031 | 2.039 | 2.044 | 1.00x | 0.99x | 0.99x |
| fmadds (independent) | 1.119 | 1.180 | 0.396 | 0.366 | 0.95x | 2.83x | 3.06x |
| fmsubs (chain) | 2.028 | 2.026 | 2.538 | 2.556 | 1.00x | 0.80x | 0.79x |
| fmsubs (independent) | 1.160 | 1.103 | 0.365 | 0.354 | 1.05x | 3.18x | 3.28x |
| fnmsubs (chain) | 2.222 | 2.228 | 2.055 | 2.049 | 1.00x | 1.08x | 1.08x |
| fnmsubs (independent) | 1.126 | 1.123 | 0.397 | 0.368 | 1.00x | 2.84x | 3.06x |
| fnmadds (chain) | 2.229 | 2.239 | 2.047 | 2.066 | 1.00x | 1.09x | 1.08x |
| fnmadds (independent) | 1.139 | 1.125 | 0.362 | 0.460 | 1.01x | 3.15x | 2.48x |

Allocations: 0 bytes and 0 allocations an instruction on every row.

## Limit proof

The translation's statements equal ReXGlue's, so compiled with the same flags the speed is 1x by construction. A
ceiling above 1x needs host code that does less work than one host operation per PowerPC instruction.

- **fadd, fsub, fmul (double).** Each instruction compiles to exactly one `addsd`/`subsd`/`mulsd`, with registers
  promoted across the block (`asm.txt`, `fmul_chain_64`). There is one load per input at the top, one store at the end,
  and no extra uops.
  - Chain floor: 3 cycles latency on Zen 4, 0.62 ns at the 4.8-5.0 GHz boost. That is what the floor column shows on
    its fastest runs.
  - Independent floor: two FP pipes, so 2 ops a cycle. The compiler packs pairs into `addpd`/`mulpd` (SLP), and all
    three columns measure the same 0.075-0.078 ns.
  - This is a 1-instruction mapping with no extra uops: the limit. The ceiling is 1.0-1.2x, and the spread is clock noise.
- **fadds, fsubs, fmuls (single).** The single forms round the exact result to single precision and keep it in a
  double register. Translated (and ReXGlue): `addsd; cvtsd2ss; cvtss2sd` per instruction.
  - Chain: 3 + 4 + 3 cycles, about 10 cycles or 1.8-2.0 ns.
  - Independent: 3 uops on 2 pipes, about 0.24 ns.
  - The two conversions cannot go:
    - The guest register holds a double, and the guest reads it back as a double (`fmr`, `stfd`, double ops).
    - Doing the op in `addss` would only be exact when both inputs are already single-representable. A PowerPC single
      op is allowed double inputs, so that is not known at translation time.
  - The floor column runs the same three instructions, so the ceiling is about 1x.
- **fmadd family (double).** Translated (and ReXGlue): `std::fma(a, c, b)`. Titles build with `-msse4.1`, so that is a
  call to the C runtime's `fma` (`asm.txt`, `fmadd_chain_64`: `callq` per instruction, xmm6/xmm7 kept across the calls).
  It costs about 1.07 ns per instruction, chain or independent: the call cannot overlap.
  - With the host FMA unit (`vfmadd213sd`, one instruction per PowerPC instruction, `asm.txt`, `translated_fma`):
    - chain 0.81-0.83 ns (4 cycles latency), 1.3x;
    - independent 0.10 ns (2 a cycle, packed 4-wide in ymm by SLP), 10.5-11x.
  - The negated forms fold into `vfnmadd`/`vfmsub`/`vfnmsub`: still one instruction. The floor equals FMA3, so FMA3 is
    the limit: 1.3x latency, about 11x throughput.
  - That gain needs the FMA instruction, which `-msse4.1` does not allow.
- **fmadds family (single).** It is the fused op plus `cvtsd2ss; cvtss2sd` (double rounding, as the ISA tests note).
  - Chain: 4 + 4 + 3 cycles, about 2.0 ns, the same with or without FMA3 (the conversions dominate).
  - Independent: the C runtime call's 1.1 ns becomes 0.36-0.40 ns, 2.8-3.2x. The VEX conversions' false dependency on
    the destination costs about 0.1 ns against the SSE build on fadds/fsubs/fmuls (FMA3 column 0.33 vs 0.24 ns). A
    per-block choice would keep the non-fused single ops in the SSE build.

No row reaches 100x. Every row is either a 1-instruction mapping (the limit), or limited by the FMA instruction
the build does not allow. That is the decision taken to the owner (below).

## Bit-exactness (`cpu_scalar_fma_tests.txt`)

`cpu_scalar_fma_tests` runs each fused form alone on 28 values:
- zeros, ±1, 0.5, 3, 1/3, 1±ulp;
- denormals, DBL_MIN/MAX, 2^±1000, FLT_MAX/MIN, 2^-149;
- infinities, quiet NaNs with payloads (one negative), signalling NaNs.

That is 28³ cases each, 396,800 in all. Each case runs through the C runtime build and the FMA3 build. MXCSR flags are
cleared before and compared after (the host's side of the FPSCR exception bits). For non-NaN inputs, whole
64-instruction chains and independent blocks are compared too, every register and the flags.

- Numbers and flags: 0 differ, every value, overflow, underflow and denormal included.
- NaN results: the sign and payload differ in 280-2640 cases a form. Neither build gives the ISA's NaN every time:
  - PowerPC keeps frA's NaN, then frB's, then frC's, quietened.
  - x86 FMA keeps its first operand's NaN.
  - The C runtime keeps its own order.
  - The negated forms negate the NaN on the host but not in the ISA.

  The per-form counts are in the test output: FMA3 matches the ISA more often for fmadd/fmsub, the C runtime for
  fnmsub. Titles already run with the C runtime's NaNs. Exact ISA NaNs would need a NaN check per op in either build.

## Hazards found

- Inline functions of the same name in units built with different flags are merged by the linker (ODR). The first floor
  run showed 1.07 ns on the FMA floor because the linker kept the SSE copy. The opposite case is the dangerous one: on a
  host without FMA, a baseline unit that calls the kept -mfma copy faults. The -mfma units also emitted their own copy
  of the inline `ppc_model::detail::kHostHasFma` initializer.
  - Fix: the FMA units are no longer built with `-mfma`. They pre-include every header the blocks use (built for the
    baseline), then include the generated blocks under `#pragma clang attribute push(target("fma"))`. The blocks are
    `static inline` (internal linkage). Only the generated functions carry FMA code, and none can be merged into a
    baseline unit. The FMA build is unchanged: 1928 FMA instructions, ymm packing, no C runtime calls.
  - Test: `cpu_scalar_vex_isolation` (ctest, in the suite) runs `tools/check_vex_isolation.py` over the tables' objects.
    It fails if any function with VEX code is an external or COMDAT symbol. Before the fix: 126 external. After: 0
    external, 140 local. The baseline units have no VEX instruction at all.
  - A bind-time FMA variant of translated code in a title needs the same shape (target("fma") on the generated
    functions only, internal linkage), checked by the same tool over the title's objects.
- `-ffp-contract=off` is required on the FMA build. Without it the compiler fuses `a * c + b` written as two statements
  (fmul then fadd), which the guest rounds twice.

## Question for the owner

Should titles build their translated code for x86-64-v3 (AVX2 + FMA; Haswell 2013, Zen 1 and later, Steam Deck, N100)?

- What it gives: fused ops 1.07 ns down to 0.10 ns an instruction (about 11x) in independent code, and 1.3x in chains.
  The fused forms are 59,045 of the static FP instructions in the five titles (`histogram.md`).
- The cost of `-ffp-contract=off` with `-mfma`: 0 numbers and flags differ. The NaN sign and payload change in 3-31% of
  NaN results, against an order neither build matches.
- Alternative without a baseline change: a CPUID-checked second copy of each translated function. Doubling the code is
  where the ODR hazard above comes in.
