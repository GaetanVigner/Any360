# 2026-12-31: multiple and string loads and stores, FPSCR bit forms, VSCR moves

Twelve instructions translated (`tools/ppc/status_string.py`, `any360/xdk/ppc_status.h`). Cases: `isa_cases.txt`, checked
by `cpu_isa_tests`. No title known to Any360 has been run with them.

## Source of each

PEM = IBM, The Programming Environments Manual (pem8, 10 June 2003), chapter 8, the entry under the mnemonic. AltiVec =
Motorola, AltiVec PEM, chapter 6, the entry under the mnemonic.

| Instruction | Source | Not as the console, or unknown |
|---|---|---|
| `lmw`, `stmw` | PEM | an address not a multiple of 4: unknown, access made and logged once; rA in the loaded range refused |
| `lswi`, `stswi` | PEM | rA in the loaded range refused |
| `lswx`, `stswx` | PEM | XER's byte count kept per host thread, not in the context (lost by setjmp / fiber copies; ReXGlue's code does not set it); count 0: rD kept, unknown; rD = rA or rB refused |
| `mtfsb0`, `mtfsb1`, `mtfsfi`, `mcrfs` | PEM | only RN is kept; other bits read 0; record forms refused |
| `mfvscr` | AltiVec | NJ read set and SAT clear; which NJ state the titles run in is unknown |
| `mtvscr` | AltiVec | no effect; logged once when it clears NJ |

## Limits of the translation

- The new accesses are plain loads and stores: none goes through the memory-mapped I/O macros (`mark_mmio`).
- A refused form raises `Unsupported` at translation, as any form the translator does not take.
- `cpu_isa_tests` does not reset the byte count between cases; the two cases that read it set it first.
- `db/instructions.json` (2026-12-31): no known title uses any of the twelve; `mtxer` has 13 uses in 12 titles. The
  reference column reads `handled` for `stmw`, `missing` for the other eleven.

## Measured

`cpu_instruction_bench` (101 runs, twice, lane R cores): 0 bytes, 0 allocations. None has a ReXGlue statement or a hand
form, and none is claimed at its limit: all open. The block gives `lswx` / `stswx` a count of 12.

`mtxer` with the count kept reads 0.96 and 0.48 ns against ReXGlue's 0.75 and 0.38 (the bench rows are the kept form).
With `--whole-title` and no reader in the title it emits the same statements as before this change and as under
`--rexglue-rules` (checked in `tools/test_ppc_translate.py`), so its time is the earlier one. The executable sections
of the 14 images named by `titles/*/pipeline.json` hold no `lswx`, `stswx` or `mfxer` (2026-12-31); a title's other
modules were not looked at. No build passes `--whole-title` yet, so titles keep the store until one does.
`mfxer` ors the count in. In one earlier run `lmw` and `lswi` read 1.1 ns, in the three others 2.1: unstable, cause not found.
