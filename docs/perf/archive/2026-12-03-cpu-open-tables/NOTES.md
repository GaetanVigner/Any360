# 2026-12-03 (runs 2026-12-09): Any360's PowerPC translator, jump tables without a bound check

The second extents batch: a `bctr` dispatch whose index has no bound check before it (no `cmplwi` / `clrlwi` the scan
back finds) was refused, and so was every function that held one. The translator now reads such a table as the
recompilation does (ReXGlue's `detectJumpTable` / `scanForBounds`, `src/codegen/function_scanner.cpp` of the
reference SDK). Measured on Any360 v0.1.609 (branch rebased on origin/main 50d56e1). Nothing is bound in a title.

Machine: cores 8-13 (affinity 0x3F00, `ninja -j 2`) under the machine lock (`F:\Crackdown\any360-machine.lock`),
shared with the other sessions; clang -O2 (RelWithDebInfo), Windows 11.

## The rule

- Without a bound, the entries are read up to 512, stopping at the first that is not a word-aligned address in the
  function's code region at or after its start, and at the first at or past the function's end (its `.pdata`
  length, else its code region's end). The last rule is not in `scanForBounds`; the reference generation stops
  there all the same: without it Crackdown 0x827999CC read past 17 entries and Mirror's Edge 0x82AC7F5C past its
  end, with it both match.
- An entry on a word 0 or 0xFFFFFFFF reads as 0: the case traps (`case n: __builtin_trap();`), as the recompilation's
  sentinel. A target outside the code region that lands on such a word is the same sentinel and the read goes on.
- An offset table (`lbzx` / `lhzx`) without a base takes its code region's start.
- A bounded table shorter than its bound is still refused (one table: Crackdown 0x826C3F40).
- `layout()` places its code regions at the image base it is given (the instruction cases use 0x10000).

Against the truth pickle of the reference's switch detection: Crackdown 767 switches and 501 tail calls match (the
one refused table above apart), Mirror's Edge 408 switches and 828 tail calls match.

## The e2e trap

With unbounded tables, random states reach the `default:` (and null-entry) traps, on both sides: the e2e test died on
an illegal instruction (0xC000001D) before printing anything. `tools/cpu_e2e.py` now writes `__builtin_trap()` of
the stepped headers as `ANY360_CPU_UNREACHABLE()`, which `cpu_e2e_steps.h` turns into the step bound's stop: both
versions must stop at the same point, the run counts as stopped, the bench drops that state. The plain headers keep
`__builtin_trap()`. Checked in `tools/test_cpu_e2e.py`.

## Results

- share_strict (`share_strict.py`: a function counts when its own code translates and so does every callee, to a
  fixpoint): Mirror's Edge 51,756 -> 51,909 of 53,832 (96.1% -> 96.4%, 87.6% -> 88.9% of instructions); Crackdown
  38,808 -> 38,923 of 41,219 (94.2% -> 94.4%, 83.3% -> 84.4%) (`share_strict.txt`, before = origin/main's tools).
- ISA: 169 cases, 692,224 states, all match (`isa.txt`); the case header is the same as origin/main's.
- e2e, all match the reference (0 FAILED):
  - standard set (Mirror's Edge, 576 functions, 422,976 runs) `e2e_std.txt`;
  - Crackdown's open-table set: the 10 functions with an unbounded table that are not hooked by the title, with
    their callees (647 functions translated), 115,264 runs `e2e_cd.txt`;
  - Mirror's Edge's: 8 functions (63 with callees), 12,608 runs `e2e_me.txt`.
  The open sets come from `cpu_e2e_open.py` (tools/cpu_e2e.py keeping the roots with a table without a bound check).
- Bench, total a call (Any360 against ReXGlue), 3 runs each, 0 B and 0 allocations a call:
  standard 1.004x / 0.998x / 1.009x; Crackdown open 1.009x / 0.995x / 1.004x; Mirror's Edge open 0.999x / 1.004x /
  1.003x: parity (`bench_*_run*.txt`).
- Discovery mutants: 12 of 12 caught (`mut_discover.py`, `mutants_discover.txt`), among them reading past the
  function's end, a word 0 entry ending the table, and refusing open tables again.
