# Any360: working rules

[AGENTS.md](AGENTS.md) holds the rules shared by every agent, whatever tool runs it: read it too.

Rules the owner set for every session working in this repository. A new session follows them as written; when the
owner adds a rule, it goes here (or into a skill under `.claude/skills/`) in the same change.

## Language

- Talk to the owner in French. Code, comments, docs and commit messages in English.

## What Any360 is

- A generic toolkit for rewriting Xbox 360 titles. The games (Crackdown, The Simpsons Game, Test Drive Unlimited,
  Call of Duty: Black Ops) are test benches, not targets: native functions are written for every title, never tuned
  to or presented around one title, and a title never keeps its own copy beside the shared one.
- Generic first. Per-title code only where a feature cannot work without it (a title adapter), and title-specific
  extras (preloads, remaster work) only in a later fine-tuning phase.
- The goal is every title on `any360::sys` and native code, with ReXGlue only as an oracle: keep hybrid glue thin and
  clearly temporary.
- Current graphics direction (docs/D3D.md): replace each title's XDK D3D runtime with native code that writes no PM4,
  Crackdown first, toward a native Vulkan renderer whose primary target is small hardware (Steam Deck class).

## Porting a title

- Titles are migrated one at a time, never several in parallel: each new or existing port goes through the whole
  migration before the next one starts. Goal: 0 ReXGlue in every port.
- The order for each title: a full decompilation (REA / Ghidra, `docs/PIPELINE.md`: import, inventory, decompile),
  then every library function Any360 has a native for is recognised and bound (D3D, CRT, XAPI, XAudio...), and the
  title moves onto `any360::sys` / `any360::gfx` in place of ReXGlue; only then test runs and measurements; then, as
  on Crackdown, the slow parts of the title's own code are found through the decompilation and the profile and
  rewritten as native code in the port.
- A port tracks three numbers: library functions with a known address not yet bound, functions in the title not yet
  recognised, and library functions with no Any360 native yet (ranked by calls, for the library owner), plus what it
  still takes from ReXGlue (`tools/coverage.py`).
- No game run that does not measure a change or prove a status step.
- Every function a port finds that is not the title's own (XDK libraries, D3DX, middleware such as Havok, Lua, Bink,
  zlib, libpng: anything another title can link) goes into Any360's database and is ported in Any360 under the same
  rules as every native (`docs/NATIVE_FUNCTIONS.md`: 100x, or a measured proof of its limit), never written in the port.
  Only the title's own code is rewritten in the port.
- A studio's engine code that several of its titles share (Lionhead's `lhaudio`, Unreal Engine 3, RAGE, EA's
  engines...) is ported in Any360 too, kept apart from the XDK and the shared middleware: `layer/engines/<engine>/`,
  keyed by the engine and its version, never by a title, under the same native rules and database. A title binds it
  like any other native.
- One migration at a time, but no idle port: while the active port waits on Any360 work (a native, a fix, a proof),
  the ports handler gives the static part of the next ports (decompilation, library recognition, inventory, input and
  glyph study) to their sessions, and their builds and runs fill the machine's free slots behind the active port.
- Ports migrated before this rule (Crackdown, The Simpsons Game, Test Drive Unlimited, Call of Duty: Black Ops,
  Mirror's Edge, Split/Second, SmackDown vs. Raw 2009...) get the same treatment: bind every native Any360 already
  has, and a new REA/Ghidra pass to find the library functions the first port missed, which go into the database.
- Each port's README carries its status (non-functional, alpha, beta) and its session moves it, with the evidence
  (route reached, verify and self-test results, Any360 version). A release only with the owner's OK.
- Input and glyphs are part of every port's migration: the title reads its controllers, keyboard and mouse through
  `any360::sys`'s input (the bindings file and `InputMapper`, device detection, nothing hard-wired to a physical
  control), and its button prompts go through Any360's glyphs (`docs/GLYPHS.md`: a title adapter on the mechanism its
  title needs, glyph pages, tokens or a declared prompt function), so the prompts follow the player's device and
  bindings.
- Frame-rate targets for every title (owner, 2026-12-24): at least 60 FPS on the Radeon at render scale x2 with
  MSAA 4x, and 500 FPS on the RTX at the same settings, both playable (a title whose simulation steps once per frame
  is decoupled from rendering in the port). Both targets apply to the 1% low, not the average: 90 FPS with a 1% low
  at 20 is stutter and unplayable, and frame stutters count against the target directly. Every port measures both GPUs at those settings (FPS with its 1% / 10% lows,
  archived as below). A title under target ships a measured proof that Any360 cannot go further, the same standard as
  a native's limit: only replacing Any360 with title-specific hand-written assembly would be faster. The way there:
  everything bound to Any360, then the bottlenecks found and rewritten in the title's own code (the port's work);
  Any360 function and GPU work goes to the library owner.
- **Fixed simulation step, variable display** (owner, 2026-12-26). The game loop and physics are decoupled from
  rendering:
  - **Simulation:** advances only by the title's own fixed step. It never depends on the frame rate, so physics, AI
    and replays behave the same at 30 or 500 FPS.
  - **Display:** presents the latest simulated state as soon as an image is ready, at its own variable rate. Between
    two steps it may draw the same state again; no interpolated or invented images.
  - **Camera** (owner, 2027-01-01): separate from the simulation. The view is updated at every displayed image, from
    the latest simulated state and the local player's input, outside the fixed step. It never changes the simulation
    or the input exchanged between players in lockstep.
  - **Catch-up:** when rendering falls behind, the next image runs as many fixed steps as needed to bring game time
    back to real time. Never slow motion. A cap applies only after a long stall (loading, freeze), and the dropped
    time is logged.
  - Use the library owner's common catch-up helper once it exists, not a per-title copy.
- Keep the tools current (owner, 2026-12-24): the latest Clang and toolchain, and the latest ReXGlue SDK base. The
  library owner moves Any360 and the SDK series first and compares old and new side by side; once it is proven, the
  ports handler rebuilds the titles on it one at a time, each with its verify.

## Doing the work

- A feature is done right or left out (switched off): no half version that still costs and gives little.
- Every native function follows `docs/NATIVE_FUNCTIONS.md` and the `any360-native-function` skill: a reference model,
  unit tests against it, a benchmark, the in-game check (0 different) and the in-game measure before it is bound;
  optimizations are kept only when the benchmark confirms them and the tests still pass.
- Every native must be at least as fast as the title's original (1x or better) and allocate as little as possible.
- A native slower than a title's code is a native to speed up in Any360, not one to leave unbound: it gets a row in
  the tracking list (below) until it is at least 1x there.
- What proves a bind in a title, and only on that title's own code: its in-game verify with the native called and 0
  different; a D3D self-test case of its own at 0 different in that title (`--any360_d3d_selftest`); or the library
  owner's automatic test on that title's copy. Reading the code is not proof (owner, 2026-12-24). A bind the routes
  never call is not proven, and
  matching another title's instructions proves nothing. A D3D handler bind needs its own self-test case; a verify
  count proves a bind only when exactly one bound address sits under that count in the title.
- A bind not proven yet lives on the port's work branch, marked unverified, and reaches the port's main once proven.
- No bind is removed and forgotten (owner, 2026-12-24). A native found wrong is fixed in Any360 while the port keeps it
  bound on its work branch and waits for the fix; a native no route calls is proven another way (a self-test case, a
  test on the title's copy), not dropped; a bind already on a port's main stays there while its proof is pending.
  Every Any360 native a title does not run (not bound, bound but unproven, behind a switch off by default, wrong for
  that title's XDK, slower than its code) has a row in `docs/NATIVES_TRACKING.md`: title, address, function, reason,
  who fixes or proves it, the Any360 version that brings it back, status. A native bound behind a switch that is off
  by default counts as not bound. When a version brings a native back, every title on its rows binds it in its next
  build and closes the row with the version and the verify or self-test result.
- Every block checked in game gets an automatic unit test registered with the suite (behaviour, memory, CPU/GPU,
  leaks) in the same change.
- Every function ported to Any360 (a native of a title's code, a system call of `any360::sys`, a D3D or library
  function), in the same change: unit tests of its outputs (every byte it writes and every value it returns, against
  a reference: the original, a standard's test vectors, or the documented behaviour) registered with the suite, and a
  benchmark (time a call and host memory a call, bytes and allocations, against the original when there is one and
  against what the host already offers when it does the same work), with its results saved in the repository under
  `docs/perf/archive/<date>-<step>/` and listed in `docs/perf/README.md`. A function without both is not done.
  The original is always timed, through the PowerPC ABI a title calls it by, even when the reference runtime only
  stubs it (`sys_abi_bench` for system calls); the comparison table (original, Any360, host when it has the same
  work: ns, bytes and allocations a call, speed) is shown to the owner in the report of the change, not only saved.
- Prefer pooled and reused buffers to allocations: RAM is limited on the target devices.
- Register new natives in the database (`db/xdk_seed.json`, `layer/sys/native.json`, `titles/<title>/d3d_names.json`,
  one entry a line), then run `python -I tools/build_db.py` and `python -I tools/progress_page.py`.
- Anything that still runs through ReXGlue (purple on the progress page: a system call, CPU instruction, XDK function or
  GPU unit handled by the reference) counts as not migrated, the same as missing (red). The goal is to leave ReXGlue,
  not to lean on it.
- Migration work is ordered by calls: what titles call most comes first. `docs/ROADMAP.md` (generated by
  `tools/native_roadmap.py`) ranks every unit not yet native by measured calls where a profile exists, else by its
  static occurrences in the known titles; it says which of the two each rank comes from.
- Every port has an end-to-end test in code beside its unit tests: the port run the way a title runs it (through the
  ABI, on a real function's inputs, or a replayed capture), its results compared with the original's, registered with
  the suite.
- No justification comments in code. Code and comments state what the code does; why it was chosen, what was
  measured, which source it follows and what was rejected go in the change's NOTES.md and its commit message. Needing
  to justify a piece of code in a comment is a sign it is not the right solution.
- Every measured function stays findable later: `docs/perf/FUNCTIONS.md` (generated by `tools/perf_index.py` from the
  archives) lists each function with its latest time, bytes and allocations a call and the archive folder they come
  from.

## Measuring and reporting (the `any360-perf-step` skill)

- At every step, report the original against the native: time per call and memory per call (bytes and allocations,
  BenchmarkDotNet style), and in game the frame rate with its median and 10% / 1% lows plus the process's private
  memory. Never trade 1% lows for the average: lows are stutter.
- A/B in game with enough launches (5 or more a variant, alternating, same route), on the report's periods without
  diagnostics (`tools/frame_lows.py`), with a rank test before calling a difference real.
- Timed series run one at a time, in an exclusive window of the machine lock (`F:\Crackdown\tools\machine-lock.ps1`,
  a lane held with no cores so title builds pause), with the other sessions warned ahead; the busiest processes are
  logged every 10 s and a launch with more than one core of outside load is marked DISTURBED and not counted.
- Benchmarks run with the frame rate uncapped on every variant, lifted the same way on each: the game's own limiter,
  the vblank rate the title waits on, and the present vsync. A capped run (30/30, 60/60) compares nothing. Check in
  the logs that no variant sits on a cap.
- Report efficiency, not only frame rate: the process CPU% and the GPU%, and the frame rate per CPU% and per GPU%. Run
  every benchmark on two machines' worth of resources: the usual one, and a small one (2 cores, the AMD Radeon iGPU)
  standing in for a weaker PC. Any360 has to run well on every kind of system.
- Publish the comparison at the end of each step (`tools/d3d_perf.py` -> docs/D3D_PERF.md) and archive every
  before/after (raw reports, A/B outputs) under `docs/perf/archive/` with the date and the step: they are kept for
  later optimization passes.

## Repository and sessions

- Several sessions share these checkouts. Push only with `python -I tools/push.py`: it fetches, rebases on
  `origin/main`, tags the commit with its version and pushes the commit and the tag together (never a plain
  `git push`). Never stash, commit or revert files another session left (for example
  `docs/GLYPHS.md` while it is untracked). Commit only your own files.
- Commit messages carry no "Co-Authored-By: Claude" line and no "Generated with Claude Code" line (owner,
  2026-12-15), in Any360 and in every port.
- Versions: every push is a version, `MAJOR.MINOR.N` with `MAJOR.MINOR` from `VERSION` and `N` the number of
  commits (`python -I tools/any360_version.py`), tagged `vMAJOR.MINOR.N`. A build reports it
  (`any360::sys::Version()`, the "Any360 <version> (<commit>)" log line, the window title; a port that sets its
  own window title builds it with `any360::sys::WindowTitle`, which also drops the runtime's build stamp). Every
  title port records the Any360 version it was built and tested with (its commit messages, its README/progress
  page, its title bundle).
  `VERSION` changes only by the owner's decision, for a milestone.
- Title builds always use the latest Any360: before every title build, bring the Any360 checkout it builds from
  (`<TITLE>_ANY360_DIR`) up to `origin/main` (an A/B's variants: main, and main plus the change measured). Any360
  checkouts live under `F:\Any360` (never `F:\Crackdownny360*`, gone since 2026-12-03). The title's window reads
  "<title> | Any360 <version> (<commit>)": check it against `python -I tools/any360_version.py origin/main` before
  reporting a result.
- Run the whole suite (`layer\sys\test.ps1`) before committing; say so if anything fails. GPU changes run it with
  `-Gpus NVIDIA,Radeon`: the GPU tests run again under the Vulkan validation layer on each GPU and must give 0
  validation messages (one driver lets through what another refuses).
- When the owner splits the machine between sessions, each keeps to the cores and the GPU it was given (for
  example the GPU session: cores 8-15, the AMD Radeon): builds and tests through `start /affinity <mask>`, game
  launches with `tools/any360-ab.ps1 -Affinity <mask> -Device <name>`, and its own worktree and build folders so
  that builds, executables and logs never collide.
- Delete captures, dumps and replay outputs once they are no longer needed; keep only reference captures.
- Shared machine limits: at most 3 game runs at once; one Ghidra at a time (`F:\Crackdown\scratch\ghidra.lock`) and
  only with more than 14 GB of free RAM; keep more than 30 GB free on F:; ad-hoc scripts stay under 4 GB of memory;
  scratch files under `F:\Crackdown\scratch\<session>`, never in %TEMP%. The disc images (M:\ISO) and game data are
  never moved, changed or deleted, and no game data goes into any repository.
- No official game asset in any repository or package (owner, 2026-12-30): no image extracted from a disc or an
  executable (the title icon, achievement icons, dashboard art), in Any360, a title port, the launcher or a release.
  The game's icon is read from the player's own disc when the launcher activates it, into the title bundle, and set
  on the window at run time (docs/RELEASE.md, "The game icon"). Every image a repository keeps is named with its
  origin in its allowlist (`tools/images_allowed.txt` here, `.images_allowed.txt` elsewhere), and
  `tools/official_assets.py` refuses the rest (push.py, ctest).
- For rendering decisions, show side-by-side images (original | before | after, same crop), not only percentages.

## Game launches

- Batch as many checks as possible into each launch; bisect by halves when something fails.
- Warn the owner before a visible launch. Minimized launches are for measuring only (they get no gamepad input).
- Never capture the screen to grab a game window (it captured the owner's desktop once).
- Give a launch its processors with `--any360_cpu_affinity=<mask>` (both runtimes): the runtime opens the process to
  every processor while it starts, so a mask a launch script sets from outside does not hold. Check the mask in the
  frame report's usage ("... allowed (mask 0xFF)").
- After each run, stop only the stray processes your own launch arguments identify.
- Slow frames: `--any360_hitch_trace_ms=<ms>` writes per-thread stack samples of frames over the threshold
  (`hitch_<n>.txt` in the logs); the report's slowest-frame line also says what `any360::sys` did in that frame.
- How to build and launch each title: the title repository's docs (Crackdown: `docs/ANY360.md` in its repository,
  `F:\Crackdown\crackdown-any360-sys` here, with `tools/any360-ab.ps1` for A/B launches).
