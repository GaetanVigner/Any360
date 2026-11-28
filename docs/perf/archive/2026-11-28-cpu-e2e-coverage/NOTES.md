# 2026-11-28: the CPU translator's e2e test, its coverage measured and raised

The batch "e2e coverage" of the translator's parallel work (docs/CPU.md). Every mutation campaign so far missed most of
its mutants on lines no made-up state reaches (slice 2: 5 of 8 missed; runtime hooks: 7 of 7 on the hooks' lines).
This step makes the e2e test measure the share of the translated blocks its states reach, raises it with states aimed
at the blocks left, and draws mutants from reached lines only. The translator itself is unchanged; nothing is bound in
a title.

Machine: cores 0-1 (`start /affinity 3`, ninja -j 2), clang 22.1 -O2 (RelWithDebInfo), Windows 11, other sessions
building on the other cores; the last runs on cores 8-13 (`start /affinity 3F00`) shared with the other cpu sessions.
Three sets, as the other batches landed: the first measurements on main 1bb8e99 (319 pairs, 458 functions, 3,374
blocks), the mutation campaigns after the bctr batch (320 pairs, 474 functions, 3,132 blocks; `mutants_*.txt`), and the
final measure after the scalar-rest batch (348 pairs, 681 functions, 7,035 blocks; `blocks_*.txt`,
`cpu_e2e_tests.txt`).

## Measuring

- `tools/cpu_e2e.py` writes `ANY360_CPU_BLOCK(n)` into a copy of the stepped translated header (`cpu_e2e_blocks.h`) at
  the start of each block: the entry and each label (after their steps), and the statement after each call (`sub_`,
  indirect, import) or branch that may leave (`if (...) goto / return`). A block after an unconditional branch or a
  jump table's switch with no label in between is dead (no branch leads to it) and not counted (2 in the last two
  sets). The table lists the blocks with their statements' lines in `cpu_e2e_translated.h`, the header compared and
  mutated, which carries no marks.
- `cpu_e2e_tests` runs each state first on the marked copy (from the same memory, its results only for the reach),
  then the two versions compared, and prints the share of blocks reached, before and after the aimed states, and how
  many functions still leave blocks. `blocks=<file>` writes every block's lines and state
  (`blocks_plain.txt`, `blocks_aimed.txt`), `plain` runs the pairs' states only.

## Raising it

After the 64 states of every pair, each translated function (root or callee: 458 in the set) whose own blocks are not
all reached runs 192 aimed states, its two versions called directly (both exist in the headers: callees were only ever
run with what their callers pass):

- the constants its tree compares against or masks with (compare immediates, `rlwinm` / `andi.` masks, trap bounds),
  48 at most, most frequent first, 0, 1 and all ones left out, from `cpu_e2e.py` into the table;
- registers: about half of r3-r31 (r13 apart) a variant of one of them, the rest as the plain draw;
- memory: every page committed during the run takes 5 words in 16 from them (in place of 5 of the 6 zeros of the plain
  fill), both spaces alike;
- a variant is the value, one more, one less, some of its bits, or the value (or one more, one less) replicated into
  every byte or both halfwords of the word, so that byte and halfword loads at any offset read it (`Load8` of a
  string compared with 61 is common).

Same bounds (16,384 steps, 256 calls deep), same comparison of every register, byte and hook call.

First set, step by step:

| | blocks reached (of 3,374) | runs | test time (2 loaded cores) |
|---|---:|---:|---:|
| the pairs' 64 states (before) | 2,209 (65.5%) | 20,416 | 5 s |
| + 192 aimed states, constants in full words, pairs' trees only | 2,412 (71.5%) | 50,176 | |
| + byte / halfword replicated variants | 2,455 (72.8%) | 50,176 | |
| + every function called directly (kept) | 2,772 to 2,786 (82.2% to 82.6%) | 56,704 | 58 s |
| same with 384 aimed states | 2,816 (83.5%) | 92,992 | 114 s |

Final set (after the bctr batch): the pairs' states reach 2,349 of 3,132 blocks (75.0%), with the aimed states 2,724
(87.0%), 31,488 aimed runs on 164 functions, 13.5 s; 2 dead blocks (after a jump table's switch) not counted; 111 of
474 functions still leave blocks.

384 states give 0.9 point for twice the time: 192 kept. The aimed runs all match the reference; the functions still
leaving blocks fell from 189 to 142 of 458. What was left in the 82.6% run, by the block's way in: after a conditional
branch 346, a label 204, after a call 38. Read by hand, the samples are byte-by-byte string compares against a known
string, chains of pointers to specific objects, and indirect calls whose stand-in returns a value the caller tests.

## Mutation campaigns, reached lines only (`mutants.py`, seed 3)

Mutants (one integer constant + 1) drawn only from the lines of reached blocks, each run with the pairs' states only
(`plain`) and with the aimed states:

| mutants drawn from | set | lines | caught, pairs' states | caught, with aimed states |
|---|---|---:|---:|---:|
| lines the pairs' states reach (`mutants_plain_reached.txt`) | final | 14,487 | 19 of 20 | 19 of 20 |
| lines only the aimed states reach (`mutants_newly_reached.txt`) | final | 1,846 | 0 of 20 | 16 of 20 |
| lines the pairs' states reach | first | 13,790 | 16 of 20 | 17 of 20 |
| lines only the aimed states reach | first | 2,917 | 0 of 20 | 13 of 20 |

Before, campaigns drawn from every line caught 12 (slice 2), 11 (runtime hooks) of 20, most misses on unreached lines.
On reached lines the test catches 16 to 19 of 20; the lines the aimed states add catch 13 to 16 of 20 more. The misses
on reached lines are mutants the data does not tell apart: an `addi` of -1 into a value tested only for sign, a rotate
amount + 1 under a mask that keeps the same bits on the values drawn, a compare with 65 against bytes that are 65 or
far from it, flags masked with 0x1 / 0x10 whose next bit is never set in the data, a frame offset the run never
reads back.

## Tests added

- `tools/test_cpu_e2e.py` (suite: `tools_cpu_e2e_tests`): the block markers (where they go, their lines, a dead block
  after `goto`, nothing on declarations or steps) and the constants (compares, masks, trap bounds, the limit).
- `cpu_isa_tests`: the aimed draws: `Replicated`, the 8 variants of a value, two spaces aimed alike fill the same page
  and differ from the plain fill, the plain fill back after `Aim(nullptr)`, an aimed state draws registers from the
  values and keeps r1 / r13, and without values is the plain state.

## Final set (after the scalar-rest batch, cores 8-13)

348 pairs, 681 functions, 7,035 blocks (the global lock functions now in the set: 2,194,540 lock checks / enters /
leaves in the runs): the pairs' states reach 4,498 (63.9%), with 54,528 aimed states on 284 functions 5,616 (79.8%);
76,800 compared runs, all match the reference; 197 of 681 functions still leave blocks.

After the vmx128-1 batch (the suite's run that went with the push, e2e on both titles, cores 8-13):

| title | functions (with callees) | blocks | reached, pairs' states | with aimed states | compared runs |
|---|---:|---:|---:|---:|---:|
| Mirror's Edge | 449 (751) | 5,945 | 3,812 (64.1%) | 4,785 (80.5%) | 77,504, all match |
| Crackdown | 462 (777) | 7,311 | 4,656 (63.7%) | 5,891 (80.6%) | 95,424, all match |

## A defect found on the way: the marks changed what the compared code computes

With the marks in the compared header (as in the first two sets), the run after the scalar-rest rebase failed 3
functions on the pairs' states alone (8 with the aimed ones): bytes of memory in sub_82A57048 and sub_82B73FB0 (whose
blocks store floats with `stfs`), f1 / f8 off by a rounding in sub_82A71C10. Without the marks the same 22,272 runs all match. A store to a host
global between the translated statements lets clang place the float conversions differently relative to the MXCSR
writes of `fpscr.disableFlushMode()` (`_mm_setcsr`, which the default floating-point model does not order against
arithmetic). So the compared header now carries no marks, and the reach comes from a marked copy run first on the same
state. The underlying fragility belongs to the translation and the recompilation both (they agree today because they
compile alike): flush mode set through `_mm_setcsr` with no ordering of the conversions around it. Reported to the
handler as its own follow-up (a strict floating-point model or an ordering barrier around the mode change, with a test
that inserts unrelated stores and expects the same bits).

## Choices

- Blocks only in a copy of the translated header: the mutants and the reach that matters are the translation's, and
  the compared code stays exactly what the bench times and a title would run; the reference keeps its steps, so the
  steps' check between the versions is unchanged.
- Aimed states run on the function itself, not only through its callers' pairs: reaching a callee's block through a
  caller needs the caller's path and the callee's at once.
- Constants as found in the code rather than solving the branch conditions: cheap, generic, and the same draw for
  every title; a solver (symbolic paths to each unreached block) is the next step if the remaining 17.8% matters.
- No bench: the translated and reference code the bench times (`cpu_e2e_plain_*.h`) is unchanged.
