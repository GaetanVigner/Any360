# 2026-12-03: setjmp / longjmp as the host's, and reservation sections that share a failure path

The batch "longjmp" of the translator's parallel work (docs/CPU.md): the functions that call the C runtime's setjmp or
longjmp were refused, since setjmp and longjmp themselves store and load r1 off the stack (Crackdown: 30 calls of
otherwise translated functions blocked). Then the global lock sections the reservation-sections batch left locked (5
in Mirror's Edge, 10 in Crackdown).

Machine: cores 8-13 (`start "" /affinity 3F00`, ninja -j 2), shared with the other cpu sessions; clang 22.1 -O2
(RelWithDebInfo), Windows 11.

## setjmp and longjmp

`tools/ppc_translate.py` recognizes the XDK C runtime's setjmp and longjmp by their first words (`JUMPS`,
`find_jump`), as it does the ABI's save and restore helpers: the same code in the three titles known (Mirror's Edge
setjmp 82B5C120 / longjmp 82B5BE00, Crackdown 82AC2330 / 82AC1CA0, Call of Duty: Black Ops 825FB3A0 / 825FB7A0), the
hook address in setjmp's first two words and longjmp's branch displacements masked. A call to one becomes the host's,
keyed by the guest buffer's address, the statements the titles' recompilation writes when its manifest names them:

    ctx.lr = <return>; env = ctx; temp.s64 = ANY360_CPU_SETJMP(ctx.r3.u32); if (temp.s64 != 0) ctx = env; ctx.r3 = temp;
    ctx.lr = <return>; ANY360_CPU_LONGJMP(ctx, base, ctx.r3.u32, ctx.r4.s32);

A branch to setjmp (it would return from the frame it saves) is left out; a branch to longjmp is a call that does not
return. setjmp and longjmp themselves stay untranslated (nothing calls them once their callers call the host's).
`tools/ppc_model.py` maps the recompilation's `ppc_setjmp`, `ppc_longjmp` and `PPCContext env` to the same macros and
`Ctx`.

Whole functions translated (`share.txt`, every function of the tables, imports included):

| title | without setjmp / longjmp | with them | calls translated |
|---|---:|---:|---:|
| Crackdown | 36,102 of 41,219 (87.59%), 75.18% of the instructions | 38,808 (94.15%), 83.34% | 38 |
| Mirror's Edge | 50,874 of 53,832 (94.51%), 82.18% | 51,756 (96.14%), 87.55% | 26 |
| Call of Duty: Black Ops | 11,108 of 18,915 (58.73%), 44.01% | 11,164 (59.02%), 44.15% | 5 |

The gain is larger than the 30 calls the handler counted: those were the calls into the refused functions; every
function above them waited on them too (Crackdown +2,706 functions, +8.2 points of its instructions).

### A finding about the ports

Only Crackdown's ReXGlue manifest names setjmp and longjmp (`setjmp_address`, `longjmp_address`). Mirror's Edge's,
Call of Duty's and Test Drive Unlimited's do not: their recompilation runs the C runtime's setjmp and longjmp as
recompiled guest code, where longjmp restores r1, lr and the registers from the buffer and returns to its own caller
instead of to setjmp's: the recompiled caller goes on after its call with setjmp's r1, so a longjmp in those ports
does not come back to setjmp. The e2e test leaves out the functions whose
recompilation calls them that way (`cpu_e2e.py`: 'it runs setjmp / longjmp as guest code'); the first run without that
rule failed exactly there (Mirror's Edge sub_82D8B998, sub_82DC0E98: r1 from the buffer in the reference). Fixing the
ports' manifests is the ports' business (reported to the handler).

## Sections that share a failure path

Of the 15 sections the reservation-sections batch kept locked in Mirror's Edge and Crackdown, 14 are compare and swap
loops in pairs whose failure branches (`bne cr6`) lead to one shared failure block (`stwcx.` of the read value, the
closing `mtmsrd`): each section's region was entered from the other's branch, so neither passed the "nothing else
enters it" rule. `reservation_sections` now groups the sections whose regions overlap and frees a group when every
section in it is pure, they all save into the same register (the shared closing `mtmsrd rX,1` restores it for each)
and nothing but their own `mfmsr` enters the group. The last one (Mirror's Edge sub_82E64E70) stores and syncs inside
its section: it keeps the lock, rightly.

| title | sections | without the lock (before) | without the lock (now) |
|---|---:|---:|---:|
| Mirror's Edge | 199 | 194 | 198 |
| Crackdown | 98 | 88 | 98 |
| Call of Duty: Black Ops | 700 | 699 | 699 |

CoD's remaining one is sub_82546470's section whose closing lies past the end the function table gives it (unchanged).

## Tests

- `cpu_isa_tests.txt`: 168 cases, 688,128 states, all match. New cases, expectations written by hand, every hook call
  compared in order (`cpu_hooks.h` records setjmp, longjmp and setjmp's second return):
  - `setjmp_longjmp`: setjmp (returns 0), registers changed, longjmp on the same buffer with 7: setjmp returns 7 with
    the context it saw; `setjmp_longjmp_zero`: longjmp with 0, setjmp returns 1;
  - `shared_failure`, `shared_failure_hit`: two compare-and-store sections sharing their failure path, run without the
    lock, the first compare failing (random operand) and both holding (operand loaded first).
- `cpu_e2e_tests_crackdown.txt` (Crackdown, whose recompilation names setjmp and longjmp): 485 pairs, 7 with setjmp
  and 16 with longjmp aimed, all match the reference, registers, memory and the hooks in order: 2,898 setjmp and
  28,066 longjmp calls in the runs (a longjmp to a buffer no live setjmp filled ends the run in both). The handlers are
  the host's setjmp and longjmp; each call's frame is on the steps' frame stack, so a longjmp to a setjmp whose function
  has returned is caught instead of jumping to a dead frame.
- `cpu_e2e_tests.txt` (Mirror's Edge): all match; 880 functions left out because their recompilation runs setjmp /
  longjmp as guest code (above), so none with them in the set; the shared-failure sections are in it (5,537,298 lock
  states read by sections without the lock).
- The e2e generation's filter was first written with a literal backspace in place of `\b` (a shell here-document), so
  it matched nothing: the first runs kept two Mirror's Edge functions whose reference longjmps as guest code and failed
  on them. Found by tracing the filter inside `main()`; the files were scanned for other control characters (none).

## Benchmark

`cpu_e2e_bench_crackdown_run1-3.txt` (`cpu_e2e_bench_crackdown 5`, cores 8-13 shared): 428 functions timed, the
versions without steps; the same handlers on both sides (a setjmp buffer table cleared before each call, so that no
longjmp reaches a buffer an earlier call left).

| | Any360 ns (sum of a call of each) | ReXGlue ns | speed | geometric mean | B / allocations a call |
|---|---:|---:|---:|---:|---|
| run 1 | 28,302,774.4 | 28,264,090.1 | 0.999x | 1.005x | 3.47 / 0.0114 |
| run 2 | 27,441,185.2 | 26,762,487.5 | 0.975x | 1.005x | 3.47 / 0.0114 |
| run 3 | 27,142,048.9 | 28,181,302.0 | 1.038x | 1.004x | 3.47 / 0.0114 |
| best of 3 per function | 27,137,835.1 | 26,756,642.9 | 0.986x | 1.006x | |
| the 20 with setjmp / longjmp in their tree | 8,809.0 | 9,058.1 | 1.028x | 1.027x | |

Parity: the statements are the recompilation's, the setjmp and longjmp the same host calls on both sides. The bytes
and allocations a call are the test handler's buffer table (an `unordered_map` entry a new setjmp buffer), on both
sides alike; a title's runtime keeps its own table (the recompilation's is a thread-local `unordered_map` too).

## Choices

- setjmp / longjmp by signature, not by a per-title address: the code is the XDK's, the same in every title known, as
  the save and restore helpers are; a title whose C runtime differs keeps its callers refused, nothing is mistaken.
- The host's setjmp keyed by the guest buffer, with the whole context saved and put back, as the recompilation does:
  the e2e test compares against it, and the behaviour a guest longjmp gives (non-volatile registers, r1, lr and cr from
  the buffer) is a subset of it for any code that follows the C rules on setjmp.
- In the tests, setjmp and longjmp are the host's too (`cpu_hooks.h`); a longjmp to a buffer no live setjmp filled
  (made-up data does that) ends the run in both versions, as running out of steps does, instead of jumping to a dead
  frame: each call's frame is on a stack the step bound already keeps.
