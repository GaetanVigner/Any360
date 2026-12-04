# 2026-12-04: reservation sections in the titles (bind lists)

The batch "reservation-bind" of the translator's parallel work. Until now the reservation sections that run without the
global lock (docs/perf/archive/2026-12-02-cpu-reservation-sections, 2026-12-03-cpu-longjmp) existed only in the
translator's tests: no title ran them, and tools/ppc_bind.py (binding part 1, 0756079) translated bound functions with
`KEEP_GLOBAL_LOCK`, since its runtime header did not define the lock-state read yet. This step lets a title run them:
its bind list goes through the translator with the sections freed, and the title's build links the translations in
place of its recompiled functions.

Machine: cores 8-13 (`start "" /affinity 3F00`, ninja -j 2), shared with the other cpu sessions.

## What changes

- `tools/ppc_bind.py` no longer forces `KEEP_GLOBAL_LOCK`: a bound function's reservation sections run without the
  lock, `mfmsr` reads `ANY360_CPU_GLOBAL_LOCK_STATE()`, which `any360/cpu/rexglue_bind.h` maps onto the runtime's lock
  count (837cce0). It now stops with a clear message when `docs/data/functions-<title>.json` (not kept in the
  repository, made by tools/inventory.py) is missing in the checkout a title builds from.
- `titles/<title>/cpu_bind.txt`, one per title, the list a title passes to `any360_cpu_bind(<target> TITLE <title>
  LIST <list> PCH <title's generated pch>)` (one CMake line in the title's build):
  - Call of Duty: Black Ops: the six functions of hitches 2, 4 and 5 (sub_825450A8, sub_82545308, sub_82546470,
    sub_82546628, sub_825462F8, sub_825463E0), first, for the hitch A/B; all 21 of their sections run without the lock
    (sub_82546470's third one too: the function's extent from the extents batches now reaches its closing `mtmsrd`).
    The title has 388 functions with such sections, all of which bind; they wait for the A/B.
  - Mirror's Edge: the 131 functions whose own code holds a freed section; Crackdown: the 62. All bind (0 left out);
    none is overridden by the port (REX_HOOK / *_BIND / own `sub_X` in `port_src`).
- `titles/codbo/pipeline.json` gains `image` (CoD's image, which ppc_bind reads).
- `tools/cpu_e2e.py` adds every function a title binds (that both tools take) to the title's e2e set, so the e2e test
  always checks the translations a title runs.

## Why it is safe to run without the lock

The console's `mtmsrd r13,1` turns external interrupts off on one core and excludes no other core: guest code that
updates a word by a reservation pair is atomic by the reservation alone. What the lock could also have serialized is
runtime code that changes the same guest words under it with plain loads and stores. Checked in both runtimes:

- ReXGlue (sdk-pristine): the kernel's only global-lock section on guest data is the DPC queue
  (KeInsertQueueDpc / KeRemoveQueueDpc), which no title pool touches; SList (InterlockedPush/Pop/FlushSList) and spin
  locks (KfAcquireSpinLock, KeTryToAcquireSpinLockAtRaisedIrql ...) use host compare-and-swap. The other holders
  (file system, audio, graphics, object table, MMIO) guard host structures.
- any360::sys: no global-lock holder; SList through `std::atomic_ref` compare-exchange, spin locks by
  compare-exchange.
- Nothing reads `ctx.msr` in either runtime, so the msr bits a freed section writes (from the lock state, which does
  not wait) change nothing outside the guest code.

## Tests

- `cpu_e2e_tests` on CoD (cpu_e2e_tests_codbo.txt): 475 functions, its six hitch functions among them, all match the
  reference; 44,909,600 lock states read by reservation sections without the lock.
- `cpu_bind_tests` on CoD (cpu_bind_tests_codbo.txt): 238 bound functions, all match the reference.
- The three lists' bind files compile against each title's own generated header (bind_compile.txt; ppc_bind.txt for
  the generator's counts: CoD 6, Mirror's Edge 131, Crackdown 62, 0 left out).
- Whole suite on cores 8-13 (suite.txt): every test green.

## In game

Not run in this step: each title's build adds the CMake line itself (its own session, the sole writer of its checkout),
then runs a short launch with the list. CoD comes first, with the hitch A/B (hitches 2, 4 and 5); Mirror's Edge and
Crackdown next. What to watch: the frame and the logs match the recompiled run; a difference means halving the list.
