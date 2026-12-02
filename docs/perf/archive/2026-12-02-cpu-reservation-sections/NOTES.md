# 2026-12-02: reservation sections run without the global lock

The batch "reservation sections" of the translator's parallel work (docs/CPU.md), from the handler's analysis of Call
of Duty: Black Ops' hitches 2, 4 and 5 (about 65 of 105 s of title CPU in a 25 s window in six title functions, all
lock-free pools). Their `lwarx` / `ldarx` ... `stwcx.` / `stdcx.` retry loops sit inside interrupt-off brackets,
`mfmsr rX; mtmsrd r13,1` ... `mtmsrd rX,1`, which the titles' recompilation, and Any360's translation until now, turn
into the process-wide recursive global lock: every attempt takes the mutex for `mfmsr`, again for `mtmsrd r13,1`, and
releases it at `mtmsrd rX,1`. On the console, turning external interrupts off on one core excludes no other core: the
atomicity between cores comes from the reservation alone. So a section that holds nothing but the reservation can run
without the lock and stay what the hardware does.

Nothing is bound in a title yet: the CoD gain is measured at the binding (CoD runs ReXGlue's code until then).

Machine: cores 8-13 (`start "" /affinity 3F00`, ninja -j 2), shared with the other cpu sessions; clang 22.1 -O2
(RelWithDebInfo), Windows 11.

## What changes

`tools/ppc_translate.py` (`reservation_sections`, `free_reservation_sections`, run by `function_body`): a section is
`mfmsr rX` followed by `mtmsrd r13,1`, and every instruction reached from there (falling through or branching) up to
each `mtmsrd rX,1` that closes it. It runs without the lock when:

- it holds a reservation pair (`lwarx` or `ldarx`, and `stwcx.` or `stdcx.`);
- everything else in it is register arithmetic, compares and branches to its own instructions: no other load or store,
  no call, no return, no fence, no floating-point or vector instruction, no jump table, no other runtime hook;
- nothing outside it branches or falls into it (only the `mfmsr` before the opening).

Then `mfmsr rX` becomes `rX = ANY360_CPU_GLOBAL_LOCK_STATE()` (the lock's state as `mfmsr` reads it, 0x8000 when this
thread does not hold it, without waiting for it), and the opening and closing `mtmsrd` keep their fence and msr update
but no longer call `ANY360_CPU_ENTER_GLOBAL_LOCK()` / `ANY360_CPU_LEAVE_GLOBAL_LOCK()`. Every other section keeps the
lock. `--keep-global-lock` translates every section with the lock (the bench's original).

The sections of the titles (`sections.txt`, every function of the tables, decoded whether it translates or not):

| title | functions with sections | sections | without the lock | keep it |
|---|---:|---:|---:|---:|
| Mirror's Edge | 134 | 199 | 194 | 5 |
| Crackdown | 68 | 98 | 88 | 10 |
| Call of Duty: Black Ops | 397 | 700 | 699 | 1 |

CoD's six hitch functions: sub_825450A8 7 of 7 sections without the lock, sub_82545308 7 of 7, sub_825462F8 1 of 1,
sub_825463E0 1 of 1, sub_82546628 2 of 2, sub_82546470 2 of 3: its third section's failure branch leads past the end
the function table gives it (to the `stdcx.` at 0x82546618, its closing `mtmsrd` beyond), so the translator does not
see the section close and keeps the lock. The other sections kept fail one of the rules above (one
Mirror's Edge section stores, fences and rotates between `ldarx` and `stdcx.`).

## Tests

- `cpu_isa_tests.txt`: 164 cases, 671,744 states, all match. New cases, against expectations written by hand, every
  hook call compared in order (the global lock's calls too):
  - `lockfree_add`: `lwarx / addi / stwcx.` in a section with its retry branch: no lock call, the lock state read;
  - `lockfree_cas`, `lockfree_cas_hit`: `ldarx / cmpd / bne / stdcx.` with the failure path's own `stdcx.` and closing
    `mtmsrd`, the compare failing (random operand) and holding (the operand loaded first);
  - `locked_store`: a `stw` inside the section keeps the lock (check, enter, leave);
  - `entered_section`: a branch from outside into the section keeps the lock.
- `cpu_e2e_tests.txt` (Mirror's Edge) and `cpu_e2e_tests_crackdown.txt`: all match the reference, registers, msr,
  reserved word, memory and the other hooks. The reference keeps its lock calls, so for a function whose tree has a
  section without the lock the global lock's calls are left out of the comparison (they now fold into their own trace,
  `g_lock_trace`; the time base, traps and imports stay compared). The set aims 16 functions with such sections
  (`cpu_e2e.py`'s hooks now include `ANY360_CPU_GLOBAL_LOCK_STATE`). Mirror's Edge: 453 pairs (2,116 functions with
  their callees), 315,648 runs, 5,667,389 lock states read by sections without the lock, 6,901,561 checks of the lock
  by the sections that keep it; Crackdown: 632,941 and 1,895,275.

## Benchmark (`cpu_reservation_bench_run1-3.txt`)

`cpu_reservation_bench`: the cases' sections translated both ways, the original's hooks as the reference runtime's
(`mfmsr`: take and release the process-wide `std::recursive_mutex`; `mtmsrd r13,1`: take it and count; `mtmsrd rX,1`:
uncount and release), Any360's lock state a thread-local depth. 1, 2, 4 and 6 host threads run 200,000 sections each
on one guest word, alone and beside a thread that takes the lock for 20 us every 200 us (the runtime's other users).
Time of the slowest thread, best of 3 a run; the final word counts every atomic add in every run.

Run 1 (runs 2 and 3 in their files, the same picture):

| section | threads | lock holder | original ns | Any360 ns | speed | original / s | Any360 / s | B / allocations |
|---|---:|---|---:|---:|---:|---:|---:|---|
| atomic add | 1 | no | 18.1 | 6.6 | 2.76x | 55.1 M | 152.0 M | 0 / 0 |
| atomic add | 2 | no | 46.1 | 28.3 | 1.63x | 43.3 M | 70.7 M | 0 / 0 |
| atomic add | 4 | no | 153.8 | 67.2 | 2.29x | 26.0 M | 59.6 M | 0 / 0 |
| atomic add | 6 | no | 335.9 | 120.4 | 2.79x | 17.9 M | 49.8 M | 0 / 0 |
| atomic add | 6 | yes | 312.4 | 117.9 | 2.65x | 19.2 M | 50.9 M | 0 / 0 |
| compare and swap | 1 | no | 19.1 | 6.4 | 2.97x | 52.3 M | 155.2 M | 0 / 0 |
| compare and swap | 4 | no | 162.2 | 73.3 | 2.21x | 24.7 M | 54.5 M | 0 / 0 |
| compare and swap | 6 | no | 319.8 | 114.6 | 2.79x | 18.8 M | 52.4 M | 0 / 0 |
| compare and swap | 6 | yes | 334.1 | 113.5 | 2.94x | 18.0 M | 52.9 M | 0 / 0 |

1.6x to 3x, 0 B and 0 allocations. With 2 threads and more the time is the contention on the word's cache line (both
versions pay it); the original adds the mutex's, which serializes the pool's threads with each other and with every
other user of the lock. The holder thread here takes the lock 10% of the time; in a title the runtime's audio, file
system and graphics take it as they need, and each of their holds stalls every section of the original.

## Choices

- The rule is the hardware's (EE off excludes no other core), so it is generic: every title, every section of that
  shape, no list of functions. A section that does anything else keeps the lock, the recompilation's behaviour, as do
  sections whose shape the translator cannot see whole (a closing past the function table's end).
- `mfmsr` still gives the lock's state (`ANY360_CPU_GLOBAL_LOCK_STATE()`, the same value the check gives), so the
  registers match the recompilation's and code that tests the saved value behaves the same; a title defines it from
  the lock's per-thread depth, without the mutex.
- The fences and msr updates stay: the CAS is a full barrier on x86 already, so dropping the fences is a possible
  later gain (single thread: 6.6 ns a section today), to measure on its own.
- The e2e test leaves the lock's calls out of the comparison only for the functions whose tree has a freed section;
  everywhere else they stay compared, and the ISA cases compare them always.

## Next

The binding: a title's definition of `ANY360_CPU_GLOBAL_LOCK_STATE` beside the other lock hooks, and CoD's hitches 2, 4
and 5 measured in game with these functions translated.
