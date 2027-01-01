# 2027-01-01: forms no title uses yet

`fcmpo`, `bdnzlr`, `mtocrf` and `stvebx` enter the translator's covered list. `fcmpo` with a condition field is translated
as `fcmpu`: the two differ only in FPSCR bits, which are not kept. Cases: `isa_cases.txt`,
checked by `cpu_isa_tests`. No title known to Any360 has been run with them.

## Source of each

PEM = IBM, The Programming Environments Manual (pem8, 10 June 2003), chapter 8. AltiVec = Motorola, AltiVec PEM,
chapter 6.

| Instruction | Source | Not as the console, or unknown |
|---|---|---|
| `fcmpo` | PEM, `fcmpo` and `fcmpu`: the same condition field | FPSCR keeps only the rounding mode: FPCC, VXSNAN and VXVC are not set |
| `bdnzlr` | PEM, `bclr` | none known |
| `stvebx` | AltiVec, `stvebx` | none known |
| `mtocrf` | none at hand; one field in the mask is tested as `mtcrf` | several fields, or none: unknown |

## Measured

Two runs each, 15 interleaved runs, lane R cores, whole `layer/sys` build without debug information.

- `cpu_flow_bench`: the 47 trap forms no title uses (trap not taken), `mfctr`, `bdnzlr`.
- `cpu_instruction_bench`: `lhaux`, `lwaux`, `stfdux`, `lvebx`, `stvebx`, `vrfip`, `fcmpo`, `mtocrf`; 0 bytes, 0
  allocations. No hand form for these eight rows.

Any360 reads between 0.99x and 1.06x of ReXGlue in `cpu_instruction_bench`, and the same as ReXGlue for the traps
within the noise of a run. `mfctr` reads 0.41 ns against ReXGlue's 0.205 in both runs although the two rows hold the
same C++ (`ctx.r9.u64 = ctx.ctr.u64;`). The compiled `row_91_rexglue` and `row_91_any360` are the same four
instructions (`llvm-objdump` on the object file): the difference is where the code sits, not what runs. None of these rows is claimed at its limit:
all open.

`attn` is not translated: what the console does with it is unknown.
