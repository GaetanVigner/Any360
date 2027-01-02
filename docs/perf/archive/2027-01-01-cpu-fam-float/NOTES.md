# 2027-01-01: the FPSCR and VSCR moves

## Change

The translation kept RN only. The other FPSCR bits and VSCR are now two per-thread words in
`any360/xdk/ppc_status.h`, read and written by `mffs`, `mtfsf`, `mtfsfi`, `mtfsb0`, `mtfsb1`, `mcrfs`, `mfvscr` and
`mtvscr` alone. No arithmetic statement changed. Under `--rexglue-rules`, `mffs` and `mtfsf` keep ReXGlue's
statements.

Source: PEM of 10 June 2003, chapter 8 (the moves' pages), and the AltiVec PEM chapter 6. The chapters that define the
FPSCR's bits, FEX and VX are not on this machine: the bit positions follow the fields `mcrfs` lists, the FEX / VX rule
the Power ISA's.

Only `mtfsb0` becomes translated. The others keep a difference (`layer/cpu/tests/isa_differences.json`), because they
read or depend on bits arithmetic sets on the console, or enable a behaviour that is not applied.

## What arithmetic would cost (estimates, not measured)

- OX, UX, ZX, XX from the host's MXCSR sticky flags, read by `mffs`: free for arithmetic, not exact. Vector code,
  natives and the runtime set the same flags, `ppc_console.h`'s multi-step sequences raise their own, the VX causes
  cannot be told apart, and there is no FPRF, FR or FI.
- FPRF alone, classified at the read from the last result: one store a floating-point instruction.
- Every bit exact: the class, the rounding residual (FR, FI) and the cause after each instruction, several times the
  cost of the operation itself.
- VSCR[SAT]: a compare and an OR a saturating vector instruction.

Anchors, derived and not measured for this purpose: `fadd` is 0.50 ns (`2026-12-30-cpu-console-results`), a move
that only touches a thread-local word 0.2 to 0.25 ns (`mfvscr`, `mtvscr` below). One such access an instruction would
add about half of an `fadd`; exact tracking several `fadd`s.

None is implemented.

ARM / NEON: the kept words are plain C++. `ctx.fpscr`'s host access would map to FPCR, and FPSR's sticky flags stand
where MXCSR's do, with the same inexactness.

## fre, frin, frim, friz, frip, frsqrtes

The 2003 PEM does not describe them, the reference's encoding table gives them to POWER5 (a flag bit it shares with
VMX128) and no known title has them. No document at hand says the console's processor has them: recorded as unknown,
not translated.

## Verification

`cpu_isa_tests` and `cpu_isa_tests_rex`: 218 cases, all match, with the new `fpscr_sticky` case and the changed
`fpscr_bits`, `vscr` and `rounding` expectations. `cpu_instruction_tests`: passed. `tools/test_ppc_translate.py`: 0
failing. `tools/test_cpu_tested.py`: `test_state_is_the_rules` fails until `db/` is rebuilt (`mtfsb0`, beside `t`,
`ti`, `trap`, which were already missing).

## Times

`cpu_instruction_bench`, 15 interleaved runs, twice, lane R, ns an instruction; before: `2026-12-31-cpu-missing-forms`
(another session, not an A/B).

| | before | now |
|---|---:|---:|
| `mtfsb0` (bit 30, writes RN) | 9.52 | 10.15 |
| `mtfsb1` (bit 31, writes RN) | 9.50 | 10.2 |
| `mtfsfi` (field 7) | 1.78 | 1.81 |
| `mcrfs` (field 7) | 5.6 | 8.1 |
| `mffs` | not timed | 6.15 |
| `mtfsf 255` | not timed | 1.78 |
| `mfvscr` | 0.30 | 0.20 |
| `mtvscr` | 0.39 | 0.24 |

`mcrfs` costs 2.5 ns more: it reads the kept word, makes the summaries and clears the field.

Same session, on the merged families, 101 interleaved runs, one core of lot R:

- `mffs`, `mtfsf` against ReXGlue's statements (`mffs_run1.txt`, `_run2.txt`): `mffs` 5.90 ns against 5.34, 0.90x:
  it now returns the kept bits the console has, ReXGlue's the rounding mode alone. `mtfsf 255` 1.78 ns against 1.76,
  the same. Titles use both.
- before (no float change, `fpscr_before_run*.txt`) and after (`fpscr_after_run*.txt`): `mtfsb0` 9.2 to 9.7 ns,
  `mtfsb1` 9.3 to 9.9, `mtfsfi` 1.75 to 1.77, `mcrfs` 5.5 to 7.9.

No limit claimed.
