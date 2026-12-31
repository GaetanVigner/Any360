# 2026-12-30: translated instructions give the console's results

The translator's statements give the console's result where a document settles it, and no longer ReXGlue's. The rules are
in [docs/CPU.md](../../../CPU.md), "The console's results"; each difference and its source is in
`layer/cpu/tests/isa_differences.json`. Bounds and what the bench does not represent: [LIMITS.md](LIMITS.md).

## What changed

- Scalar floating point (`ppc_console.h`): one rounding in `fmadds` and its three relatives, the sign and the choice of a NaN,
  `stfs` cutting a value that is not a single, `fctid` / `fctidz` of 2^63.
- `sraw` / `srad`: CA for a shift by the width or more. `mtfsf`: FM read from field 0.
- Vector floating point (`ppc_console_vmx.h`): the NaN kept, `vmaxfp` / `vminfp` of two zeros, `vcmpbfp`, `vexptefp`, `vlogefp`.
- `stwcx.` / `stdcx.` (`ppc_reservation.h`): nothing stored without a reservation on that address.
- Vector integer (`ppc_vector_integer.h`) and the forms ReXGlue has no statement for (the OE forms, `rldcl`, `rldcr`, `mfxer`, `mcrxr`).

Documents: PEM (pem8, 2003) for the scalar and integer rules, AltiVec PEM chapter 6, and Power ISA 2.06 and the IBM VMX PEM as
quoted in docs/CPU.md and docs/VMX_FLOAT.md; the last two were not read again for this step.

## isa_differences.json

| Group | Entries | Distinct ids | Meaning |
|---|---:|---:|---|
| `expected` | 17 | 49 | Any360 gives the console's result, ReXGlue another |
| `differs` | 3 | 6 | not given yet: `mffs`, `mtfsf` (only the rounding mode kept), `stwcx.`, `stdcx.` (a store of the same value), `mfmsr`, `mtmsrd` (the runtime's lock) |
| `unknown` | 17 | 73 | no document at hand settles it, or the architecture leaves it undefined |

89 ids in all. An id can be in several groups: 36 are in `expected` and `unknown`, 2 in `expected` and `differs`, 3 in `differs`
and `unknown`.

Not kept: VSCR[NJ] (denormals are always flushed, as with NJ set) and VSCR[SAT]. No saturating instruction records SAT; that
belongs with `mfvscr` / `mtvscr`, which are not translated.

## Measured

`cpu_instruction_bench`, 101 interleaved runs, twice, lane R cores (2026-12-31): 514 rows, 401 with a ReXGlue statement; 0
bytes and 0 allocations in all. Not timed by it: the control-flow ids (branches, calls, traps), what calls the runtime or
changes the host's rounding, and `stwcx.` / `stdcx.` alone. `cpu_reservation_bench` times the reservation as a section (one
run): an atomic add on one thread is 3.5 ns, 4.2 without the check, 18.7 under the global lock.

The bench's guest memory now has the 0x1000 offset at 0xE0000000, and the partial vector loads and stores take an address
8 bytes into a block (before: nothing stored by `stvrx`). The runs of 2026-12-30 are kept as `before_bench_memory_fix_run*`.

## Tried and dropped

- Single fused multiply-adds with one test on the usual path (`attempt_fused_one_test_run*`): exact on every test, slower
  (`fnmadds` 0.75 ns against 0.62). The two-step helpers are back.
- `sync` as `mfence`: 12.0 ns against 1.7 ns for a locked no-op on the stack, which `sync` now is. `ZeroPages`, the one
  non-temporal writer of guest memory, ends with `sfence`; `cpu_instruction_bench_run3_sync` / `run4_sync` time the change.

`sync` as nothing, as ReXGlue has it, lets both loads of a two-thread store-then-load test miss the other store (43,447 of
400,000 rounds, `cpu_reservation_tests`); with the full fence (`mfence` or `lock or`) none does.

## Slower than ReXGlue

ns, the run with Any360's lower median. The console's result is the reason unless said otherwise. No figure is compared for
`vmaddfp`, `vnmsubfp`, `vmsum*` and `vrsqrtefp`: their ReXGlue column runs Any360's model of ReXGlue's helper.

| Instruction | ReXGlue | Any360 | Reason |
|---|---:|---:|---|
| `fadd` / `fsub` / `fmul` | 0.275 / 0.203 / 0.206 | 0.500 / 0.294 / 0.244 | NaN rules |
| `fadds` / `fsubs` / `fmuls` | 0.356 / 0.309 / 0.225 | 0.628 / 0.409 / 0.316 | NaN rules |
| `fmadd` / `fmsub` / `fnmadd` / `fnmsub` | 0.409 / 0.306 / 2.831 / 0.309 | 0.631 / 0.347 / 3.031 / 0.419 | NaN rules |
| `fmadds` / `fmsubs` / `fnmadds` / `fnmsubs` | 0.309 / 0.309 / 0.309 / 0.322 | 0.622 / 0.622 / 0.625 / 0.625 | one rounding, NaN rules |
| `fsqrt` | 1.981 | 2.134 | NaN rules |
| `stfs` / `stfsx` / `stfsu` | 0.100 / 0.103 / 0.512 | 0.362 / 0.366 / 0.834 | the value cut, not rounded; the first two against a hoisted conversion |
| `srad` | 0.419 | 0.669 | CA |
| `lwarx` / `ldarx` | 0.419 / 0.425 | 0.619 / 0.616 | the reservation's address kept |
| `vaddfp` / `vsubfp` / `vmulfp128` | 0.206 / 0.203 / 0.203 | 0.309 / 0.306 / 0.309 | NaN rules |
| `vmaxfp` / `vminfp` | 0.203 / 0.203 | 0.387 / 0.387 | NaN and zero rules |
| `vcmpbfp.` | 2.644 | 2.737 | both bits for a NaN, cr6 |
| `vexptefp` / `vexptefp128` | 1.537 / 12.075 | 2.022 / 13.112 | the operand held in range |
| `vlogefp` / `vlogefp128` | 7.200 / 7.684 | 9.431 / 8.491 | special values; four scalar library calls in both forms |
| `sync` | 0.000 | 1.663 | a full fence, where ReXGlue emits nothing |
| `vsr`, `vslo`, `vsro` | 0.319 / 0.247 / 0.241 | 0.366 / 0.297 / 0.294 | none from the console: one instruction more, and ReXGlue leaves early for these operands' shift of 0 |

The other rows below 1x (92 in all with those above) have no console rule; LIMITS.md says row by row whether the machine
code is ReXGlue's.

## An AArch64 build

From the headers and general knowledge of the architecture; nothing was built or tested.

- **Vector float**: the default NaN already has sign 0, but the order in which operand NaNs are kept must be checked against
  vA, vB, vC. FPCR.FZ replaces the MXCSR flush mode. `vmaddfp` is FMLA; the x86 assembly statements need other forms.
- **Vector integer**: most have one NEON instruction; `vperm` is TBL on two registers, with the byte order reversed as here.
  The AVX2 `vpermd` table of `vrsqrtefp` becomes TBL.
- **Vector memory**: LDR / STR of a Q register and REV64 + EXT for the byte order; `lvlx` / `lvrx` a TBL.
- **Integer**: CLZ, ROR, UMULH and SMULH exist; the carry goes through ADDS and CSET. Division by zero gives 0 without a test.
- **Load/store**: LDR + REV in place of `movbe`.
- **Scalar float**: FMADD rounds once, but on doubles the round-to-odd path uses MXCSR and x86 assembly and must be rewritten on
  FPCR / FPSR. FCVTZS saturates, and gives 0 for a NaN where the console gives the most negative value.
- **Compare/CR**: CMP or FCMP and CSET; packing the four bytes for one store is worth trying there too.
- **System**: `lwsync` and `eieio` emit nothing here (x86-64's order covers them), `sync` is a locked no-op; AArch64 needs a DMB for
  each. The
  store conditional needs an ordered CAS or LDXR / STXR and must not be taken for a full fence as the locked x86 one is.

## Loads not explained

`lvlx`, `lvlx128`, `lvrx`, `lvrx128`, `lvxl`, `lwa`, `lwz`, `lfsu`, `lfsx` read 0.003 to 0.11 ns above ReXGlue's form; the two
forms do the same work in another order (`movbe` against `mov` + `bswap`), cause not found. `stvlx` / `stvlx128` are 0.74 ns
above (209 instructions), cause not found. No load or store speed is claimed as a gain. The bench's Any360 accesses are
still not volatile.
