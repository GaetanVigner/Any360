# 2026-12-02: Any360's PowerPC translator, extents 2: functions that end in a call, blocks before a null word

After the extents batch (2026-12-01-cpu-extents), the non-vector reasons that kept functions out were ranked by how
many whole functions each would let in once fixed (a fixpoint over the call graph, `rank.py` / `rank.txt`):

| reason | Crackdown | Mirror's Edge |
|---|---:|---:|
| falls off its end (98 / 89 functions) | +6,545 | +87 |
| r1 saved or loaded off the stack: setjmp / longjmp (3 / 3) | +902 | +58 |
| jump table without a bound check (10 / 10) | +57 | +127 |
| a word 0 inside a block (2 / 1) | +61 | +1 |

## What is translated (`share.txt`, main efbb4e1)

| | before | after |
|---|---:|---:|
| Mirror's Edge functions (of 53,832) | 50,787 (94.3%) | 50,874 (94.5%) |
| Mirror's Edge instructions in them | 81.9% | 82.2% |
| Crackdown functions (of 41,219) | 29,557 (71.7%) | 36,102 (87.6%) |
| Crackdown instructions in them | 54.5% | 75.2% |

After it (`rank2.txt`, whole functions each would let in): setjmp / longjmp +2,716 Crackdown, +892 Mirror's Edge;
jump tables without a bound check +98 / +127; a word 0 inside a block +60 Crackdown; the rest is the vector unit.

Machine: cores 8-13 (`start /affinity 3F00`) shared with the other CPU batch sessions; clang 22.1 -O2
(RelWithDebInfo), Windows 11.

## Functions that end in a call

All 98 Crackdown functions (and the Mirror's Edge ones) that "fell off their end" end in a `bl` (`falls.py`): 94 to
a function of the title, 4 to an import. What follows is another function's start (52) or words no function lists
(42); the callees are throws and fatal-error paths. `falls2.py` checks the callees by their code: most can reach a
`blr` (an error path that returns to a handler), so no rule from the code alone proves they do not return.

The recompilation ends its C function after such a call (an implicit return), and the titles run that today. The
translation does the same for a function's last block, and docs/CPU.md lists it among the differences from the ISA:
the PowerPC would run on into the next words if the callee returned. A block followed by words no block reaches that
does not end in a branch is still refused, call or not.

## Blocks stop before a null word

A block now stops before a word 0 or 0xFFFFFFFF instead of taking it in (the recompilation emits nothing for it). The
discovery's agreement with the recompilation's instruction count went from 53,821 to 53,822 of 53,832 Mirror's Edge
functions and from 41,206 to 41,207 of 41,219 Crackdown functions (`discover_check.txt`; the rest: refused jump
tables and one data word listed as a function).

## Tests

- `tools/test_ppc_discover.py` (in the suite): three new functions, a last block that ends in a call (the
  translation ends after the call), a call followed by a null word and a block further on (refused: falls off a
  block), a call followed by a null word (the block stops before it). 0 failing checks. `mutants_discover.txt`: 9
  mutants of `discover` / `jump_table` / `function_body` (the 6 of the extents batch, a last call not ending the
  function, any call before a gap ending its block, a null word taken into its block): 9 caught.
- `cpu_e2e_tests.txt`: the standard set regenerated on main efbb4e1 + this batch, 451 functions (25,505 instructions),
  all match.
- `cpu_e2e_calls_crackdown.txt`, `cpu_e2e_calls_mirrorsedge.txt` (`cpu_e2e_calls.py`: `tools/cpu_e2e.py` with the
  roots among the functions whose last block ends in a call, without those whose recompiled tree calls a port's
  mid-asm hook; the tool adds its vector and runtime hook roots): Crackdown 126 functions (15,022 instructions; 26
  that end in a call), Mirror's Edge 107 (3,296; 7 that end in a call); all match.

## Benchmark (`cpu_e2e_bench 5`, three runs a set, cores 8-13 shared)

| set | functions timed | Any360 ns (sum, best of 3 a function) | ReXGlue ns | speed | geometric mean | B / allocations a call |
|---|---:|---:|---:|---:|---:|---|
| baseline: empty function, same context copy and call | | 21.5 - 25.3 | | | | 0 / 0 |
| standard | 416 | 40,294.5 | 40,308.5 | 1.00x | 1.002x | 0 / 0 |
| ends in a call, Crackdown | 119 | 43,937.1 | 43,867.1 | 1.00x | 0.993x | 0 / 0 |
| ends in a call, Mirror's Edge | 104 | 5,999.7 | 6,076.2 | 1.01x | 1.001x | 0 / 0 |

Parity: the function after its last call is the recompilation's C function, statement for statement.

## Not in this batch

- setjmp / longjmp: the recompilation turns calls to them into `ppc_setjmp` / `ppc_longjmp` (host setjmp over the
  guest buffer) only where a title's config names them (Crackdown's manifest; Mirror's Edge has none and recompiles
  its setjmp as an ordinary function). A translation needs a runtime hook (`ANY360_CPU_SETJMP` / `LONGJMP`) and an e2e
  harness that keeps a jump buffer only while its frame lives; Mirror's Edge's reference cannot be compared. Its own
  batch: Crackdown +2,716 whole functions, Mirror's Edge +892 after this batch (`rank2.txt`).
- Jump tables without a bound check (+98 / +127): their entry count is a guess on both sides.
