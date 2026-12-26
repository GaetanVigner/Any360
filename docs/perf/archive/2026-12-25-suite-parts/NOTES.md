# The suite in parts: the cards' locks held only for the tests that use a card

`layer/sys/test.ps1` held the locks of both graphics cards for 82 minutes a landing (0.1.1439's run, `landing-6`, 21:43 to
23:05), a rebuild included, while most of its tests never open a card. It now runs as two parts, `-Part Cpu` and
`-Part Gpu`; `-Part All`, the default, runs the same commands in the same order as before.

## The classes

A test's class is a CTest label set beside its registration (`cmake/any360_test_class.cmake`):

- `gpu`: the program creates a Vulkan device (or a hardware Direct3D 11 one, `host_diagnostics_tests`).
- `cpu`: it creates none, though its executable carries a graphics loader's name: linked with `gfx` or the reference
  runtime, or SDL's strings.
- no label: a processor test. An unlabelled program that names a graphics loader (vulkan-1, d3d9, d3d11, d3d12, dxgi,
  opengl32, in either character set) fails the suite, so a new GPU test cannot land unlabelled in the Cpu part.

Each class was read in the sources. A GPU test without a device prints "skipped" and exits 0, so a wrong class would pass
in silence. Two checks at run time stand against that: the Cpu part hides the Vulkan drivers and makes the loader write
to the test's output, and fails when any test loaded it; the Gpu part first checks that each card asked for answers, and
that the default one is the NVIDIA card. What the static check cannot see: a loader opened by a DLL (`rexruntimerd.dll`)
rather than by the test's own executable; for Vulkan the run-time check covers it.

## No test lost

`suite_coverage.ps1`, on every run and after the build, before any lock: each registered test in exactly one part, every
`*_tests` executable run by a registered test. After each part: every test of the part ran and passed (CTest's JUnit
report for the ones run through it). A processor test that skips itself (exit 77: the title has no such function here) is
named in the part's last line and its report; a skipped GPU test, a missing executable or a disabled test fails the part. After the landing: every registered test is in one of
the reports, all of one commit. The selftest has the cases that must fail: no label, both labels, a test dropped, in two
parts, not registered, a program without a registration, a report missing, failed, of another commit, or short of a test.

Six Python tests that only `test.ps1` named are now registered with CTest too; All still runs them once.

## What runs side by side

Label `parallel`, set test by test after reading what each writes: no fixed file, port or lock shared with another test,
no time checked. Everything else stays serial, among them the timer, processor, stop signal, window and fiber tests, the
command processor tests (one checks its own duration), the race tests and the `--check` runs of benches that start the
reference runtime. The tests that run a build inside (`PROCESSORS 2`) use 2 jobs at most. The serial list is a
second `ctest -j 1` of `test.ps1`, not a CTest property: `ctest -j` by hand on the build folder does not keep to it.

- `tools/ppc_model.py` replaced its index in the temp folder with `os.replace`, which Windows refuses while another process
  has the file open: it now keeps the other process's copy.
- The Cpu part has a temp folder of its own (`any360-suite-<hash of the build folder>`, removed at the end): several tests
  write fixed names there, and with the cards' locks no longer held two sessions' suites can run at the same time.

## Differences from one long run

- The Radeon's part makes its own capture for `gfx_replay_determinism` (`gfx_render_tests Radeon --copy --capture`), where
  the long run replayed the default card's: the part needs nothing from the NVIDIA one.
- The tests run both by name and again by CTest in All (`host_d3d_layout_tests`, 292 s each time) run once.
- The Cpu part runs on lot C below normal priority, and is suspended while an exclusive window or low memory asks for it.
  A test that times out or checks a duration can fail for that: the part is run again alone, never retried by itself,
  since a retry would hide a real hang.
- `-NoBuild` refuses a build of another commit (`any360-suite-build.txt`), where the long run built again under the lock:
  `landing-6` was built on af5e5c89 and tested on 51e335dc.

## Checks

- The commands of All, traced with stand-in programs (each writes its name, arguments and environment): 159 calls, the
  same bytes before and after the change. The NVIDIA part's and the Radeon part's calls are All's, with the card check and
  the Radeon's capture added.
- `landing_suite2.ps1` on the same stand-ins: a failed part, a part run again alone, a dirty tree, a new commit, another
  commit's reports, a build missing: each refused; exit 0 with the four parts on one commit.
