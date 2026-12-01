# 2026-12-01: Any360's PowerPC translator, function extents from block discovery

The translator took a function as a contiguous run of words from its start, as many as the function table's
`instructions` column. That column (tools/inventory.py) counts the instructions the recompiled code emits with code:
it leaves out `nop` and the other instructions that emit nothing, and it is no extent at all for a function whose
blocks are not contiguous (case blocks past `.pdata`, code a branch jumps over). Functions were cut short ("falls off
its end": 707 calls blocked in Mirror's Edge) or branched past their cut ("branch out of the function": 904).

Now each function's instructions are found from its code, as the titles' recompilation finds them (ReXGlue's
`discoverBlocks`, `isBlockTerminator`, `computeCodeRegions` in its codegen): from the entry, a block runs to a return
(`blr`), an unconditional branch, a `bctr` or a word 0 / 0xFFFFFFFF; every internal branch target and jump table target
starts a block; a target is internal when it lies within the function's `.pdata` length (read from the image's PE
headers; without `.pdata`, its code region: the executable sections cut at two or more words 0 / 0xFFFFFFFF) and is no
other function's start; a jump table target past that end extends it. The instructions are emitted in address order,
as the recompilation emits its blocks. Nothing of a title's config is read: the function table only gives the starts.

## What is translated (`share.txt`)

| | before (main) | with the extents |
|---|---:|---:|
| on main 0b02103 (scalar rest): Mirror's Edge functions | 30,907 (57.4%) | 49,403 (91.8%) |
| Mirror's Edge instructions in them | 32.6% | 78.1% |
| Crackdown functions | 14,832 (36.0%) | 26,422 (64.1%) |
| Crackdown instructions in them | 17.4% | 42.5% |
| on main 0e6be71 (+ vmx128-1, e2e coverage, `mffs`): Mirror's Edge functions | 31,457 (58.4%) | 50,362 (93.6%) |
| Mirror's Edge instructions in them | 33.1% | 80.3% |
| Crackdown functions | 16,265 (39.5%) | 28,974 (70.3%) |
| Crackdown instructions in them | 21.4% | 51.7% |
| on main 2d9f63e (+ vmx128-2): Mirror's Edge functions | 31,519 (58.6%) | 50,787 (94.3%) |
| Mirror's Edge instructions in them | 33.3% | 81.9% |
| Crackdown functions | 16,489 (40.0%) | 29,557 (71.7%) |
| Crackdown instructions in them | 22.3% | 54.5% |

Few functions change their own instructions (592 Mirror's Edge, 490 Crackdown both tools take), but they are hubs:
most functions call one of them. What blocks the most calls now (Mirror's Edge, `blockers_mirrorsedge.txt`): blocks
that end without a branch (582, most a call to a function that does not return), `lvsl` (558) and the rest of the
vector unit, jump tables without a bound check (27), setjmp / longjmp (19).

Machine: cores 8-13 (`start /affinity 3F00`), shared with the other CPU batch sessions; clang 22.1 -O2
(RelWithDebInfo), Windows 11. The first measures and the bctr-era checks ran on cores 2-3 (mask 0xC), before the
machine rule changed.

## Against the recompilation (`discover_check.txt`, `discover_check.py`)

Every function of both titles: the number of instructions discovered against the number of instruction comments of
its recompiled body (code or not), and (a first pass, `discover.py`) its labels against the recompiled body's `loc_`.

| | Mirror's Edge | Crackdown |
|---|---:|---:|
| functions | 53,832 | 41,219 |
| same instructions, contiguous | 53,518 | 40,572 |
| same instructions, in blocks with gaps | 303 | 634 |
| refused: jump table without a bound check (bctr batch) | 10 | 10 |
| refused: jump table shorter than its bound check (new) | 0 | 1 |
| different | 1 | 2 |

The three different ones are data the function tables list as functions (a word 0 inside, decoded as opcode 0: the
translator refuses them). Labels: the same set for every function of the first pass but the refused ones.

## Choices

- Follow the recompilation's discovery, quirks included: a jump table target past `.pdata` extends the function to
  that target + 4 only (the case block then runs to its first branch within that end); the tests compare against
  that code.
- A block that does not end in a branch (the last one, or one followed by a gap) is refused ("falls off"): the
  recompilation lets the C function end there (an implicit return) or run into the next emitted block, which the
  PowerPC does not. Allowing it would add 5 Mirror's Edge and 3 Crackdown functions; not worth the difference.
- A jump table read shorter than its bound check (an entry that is no code address) is refused: an index within the
  bound would trap where the PowerPC jumps. It is the 64-entry table of Crackdown's 0x826C3F40 (16 read), whose trap
  stopped the first Crackdown e2e run.
- A function that stores r1 to, or loads it from, memory other than the stack is refused (setjmp / longjmp: a second
  return or a return to another frame is not a structured call). The recompilation replaces calls to them with
  `ppc_longjmp` / `ppc_setjmp` from a per-title config (`longjmp_address` in Crackdown's manifest); the translator
  finds them from the code. Crackdown's 0x82AC1CA0 / 0x82AC2330 and their callers stay out (66.2% -> 64.1%).
- `tail_calls` and `function_body` take the function's instructions, not an end address: a branch is internal when
  it lands on one of them.

## Tests

- `tools/test_ppc_discover.py` (in the suite): a made-up PE image (`.text`, `.pdata`, `.data`) with functions for
  each rule: blocks and the words left out, a tail call to a function outside and one inside the range, `.pdata` and
  code region bounds, case blocks past `.pdata`, a table shorter than its bound check, `stw` / `lwz` of r1 off the
  stack, a block that falls off; the translation of each. 0 failing checks. `mutants_discover.txt`: 6 mutants of
  `discover` / `jump_table` (no table extension, another function's start internal, conditional target not followed,
  region end instead of `.pdata`, short tables kept, an unconditional branch not ending its block): 6 caught.
- `cpu_isa_tests`: unchanged cases, all match (120 cases on main 0b02103, 142 after the rebase).
- `cpu_e2e_tests.txt`: the standard set, 351 functions (21,250 instructions; 1,962 with their callees), 22,464 runs, all
  match (main 0b02103 + this batch).
- `cpu_e2e_extents_mirrorsedge.txt`, `cpu_e2e_extents_crackdown.txt` (`cpu_e2e_ext.py`: `tools/cpu_e2e.py` with the
  roots taken, spread, among the functions whose discovered instructions differ from their listed range; for Crackdown
  without the functions whose recompiled code calls the port's mid-asm hooks, `extern bool crackdown_...`, which the
  reference model cannot compile): 400 functions each, Mirror's Edge 78,901 instructions, Crackdown 71,060; 25,600 runs
  each; all match. The first Crackdown run stopped on a trap: the switch of a table read shorter than its bound
  (refused since); a second found the two versions of setjmp / longjmp's callers differing in their steps (refused
  since).

## Benchmark (`cpu_e2e_bench 5`, three runs a set, cores 8-13 shared with other sessions)

| set | functions timed | Any360 ns (sum, best of 3 a function) | ReXGlue ns | speed | geometric mean | B / allocations a call |
|---|---:|---:|---:|---:|---:|---|
| baseline: empty function, same context copy and call | | 7.5 - 13.2 | | | | 0 / 0 |
| standard | 320 | 41,450.1 | 41,421.5 | 1.00x | 0.999x | 0 / 0 |
| extents, Mirror's Edge | 363 | 49,926.2 | 49,793.2 | 1.00x | 0.999x | 0 / 0 |
| extents, Crackdown | 365 | 50,035.9 | 50,191.0 | 1.00x | 1.003x | 0 / 0 |

Parity: a function's statements are the recompilation's in the same order; the extents change which functions are
translated, not how.

## Next

- Blocks that end in a call to a function that does not return (582 calls): the recompilation ends the C function
  there; following it would need the callee known not to return (an attribute from its code: it never reaches `blr`).
- The vector unit's rest (vmx128-2), the tables without a bound check, setjmp / longjmp (a runtime hook, as the
  recompilation's `ppc_setjmp` / `ppc_longjmp`).
- `tools/cpu_e2e.py` does not skip functions whose recompiled code calls a port's mid-asm hook; a standard set that
  picks one stops the build (none does today).
