# Any360: rules for every agent

The rules shared by every agent that works here, whatever tool runs it. Details, steps and sources are in
[CONTRIBUTING.md](CONTRIBUTING.md); when the two disagree, CONTRIBUTING.md and the document it names win, and the
disagreement is a bug to report.

## The work now: phase 1, migration

- Migrate every system call, GPU unit, library function and processor instruction. No game launch, replay or in-game
  verify in this phase: what needs a running title goes to [docs/PARKED.md](docs/PARKED.md) for phase 2.
- One item is done when it has all of these, in the same change:
  1. a model of the expected result, written from the console's documentation or the title's own code;
  2. unit tests of every byte written and every value returned, registered with CTest;
  3. a microbenchmark against the original (ns, bytes and allocations a call);
  4. 100x the original, or an archived limit proof (`docs/perf/archive/<date>-<step>/LIMITS.md`);
  5. its database entry.
- The console is the reference, not ReXGlue. When nothing says what the console does, write "unknown", keep the safer
  behaviour and log a line.
- A bug gets a test that fails before its fix. Report failures and unmeasured cases as they are.
- Report when a batch is complete, not at each step.

## Behaviour a port must keep

- The simulation advances only by the title's own fixed step; the display runs at its own variable rate and shows the
  latest simulated state, with no interpolated image.
- The camera is separate from the simulation: the view is updated at every displayed image, from the latest simulated
  state and the local player's input, outside the fixed step. It never changes the simulation or the input exchanged
  between players in lockstep.
- When rendering falls behind, the next image runs as many steps as needed: never slow motion. A cap applies only after a
  long stall, and the dropped time is logged.

## Never in the repository

- No game code, data, image, sound or official asset (button glyphs of a console maker included), from a console or a PC
  version. Names, addresses, signatures and your own notes are allowed.
- No removal or bypass of a protection. Disc images and game folders are read only.
- No AI attribution: no `Co-Authored-By` line for an AI, no "Generated with" line.
- Work of an outside contributor is credited in the commit that lands it.

## The database

- Edit the sources (`db/xdk_seed.json`, `db/native_proofs.json`, `layer/sys/native.json`, `titles/<title>/`), then run
  their generators. Never edit a generated page by hand (ROADMAP.md, NATIVES.md, FUNCTIONS.md, the progress page,
  `coverage/`, `db/libs/QUEUE-*.md`). [CONTRIBUTING.md, section 7](CONTRIBUTING.md#7-the-database) has the order.

## Trees and landing

- Work in your own git worktree under `F:\Any360`, on your own branch from `origin/main`. Never pull, check out, edit or
  build in `F:\Any360\any360`, and never touch another session's tree, branch or processes.
- Commit your own files only. No bare `git stash`. Work branches stay local.
- Only the integrator lands on main, with `python -I tools/push.py`, after its review and the full suite. Hand over a
  commit, its results table and its archive folder.

## Coordination

- `F:\Any360\coordination\REGISTRE.md` says who works on what: read it first, edit only your own rows.
- `lots/<id>.md` describes a lot; `messages/` is append only, dated and signed.
- A file someone else owns is changed only after they agree there.

## The machine

- Load `F:\Crackdown\tools\machine-lock.ps1` and run every build, test and measurement through it:
  - builds and untimed tests: `Invoke-Unlocked -Lot C` (Any360) or `-Lot P` (ports);
  - anything timed: `Invoke-WithMachineLock -Lot G` (NVIDIA side) or `-Lot R` (Radeon side), one series at a time. Announce
    an exclusive window (`-Lane AB`) beforehand.
- Hold a lock 10 minutes at most, and give each process under it its own time limit. `-TimeoutMinutes` only limits the
  wait for the lock.
- Scratch files go to `F:\Crackdown\scratch\<session>`, never %TEMP%. Ad-hoc scripts stay under 4 GB of memory, and
  F: keeps more than 30 GB free. One Ghidra at a time.

## Effort

- A strong model for decisions, reviews, hard designs and limit proofs only; a medium one to implement a clear
  specification; the cheapest for mechanical work.
- Do not measure or read again what an archive already answers.

## Language

- French with the owner, in short plain sentences. English in code, comments, docs, database and commits.
