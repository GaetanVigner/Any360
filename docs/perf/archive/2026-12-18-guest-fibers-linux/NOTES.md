# Guest fibers on Linux: the rexglue binding (2026-12-18)

The guest fibers (any360/sys/fibers.h, POSIX ucontext) and XAPI's fiber functions bound on them
(any360/host/guest_fibers.h) built and run on Linux against the reference runtime's shared library, the same
`host_guest_fibers_tests` as on Windows: both titles' shapes, the whole register file, 1000 fibers (100,000 runs, 0
register or stack differences), deletion, a fiber's self-delete. `layer/host/rexglue/CMakeLists.txt` now builds the
test off Windows when `ANY360_REFERENCE_SDK` holds `lib/librexruntime.so`.

Run: WSL Ubuntu 20.04 (kernel 6.6.87.2-microsoft-standard-WSL2), clang 20.1.8, glibc 2.31, Release, the Crackdown
Linux SDK (ReXGlue 0.10.0 f5337cd), Any360 4e994c0a, pinned to cores 8-11 under lane A. Output: `linux.txt`.

| Platform | A switch | Host allocations a switch |
|---|---:|---:|
| Windows (2026-12-17-guest-fibers) | 73-82 ns | 0 |
| Linux | 321.7 ns | 0 |

## The bound

`switch_floor.cpp` (same machine, same lane, clang 20 -O2) times glibc's `swapcontext` alone and a register-only switch
(the callee-saved registers, MXCSR and the x87 control word, no signal mask): `switch_floor.txt`.

| Switch | ns |
|---|---:|
| Any360 guest fiber switch (host_guest_fibers_tests) | 321.7 |
| glibc `swapcontext` alone | 245.1 |
| register-only switch (the floor) | 7.7 |

76% of the Linux switch is `swapcontext` itself, which glibc makes save and restore the signal mask through the `rt_sigprocmask` system call (not measured apart here). The fibers are not
at their limit on Linux: a register-only switch is 32x below `swapcontext`. Open: replace `swapcontext` on POSIX with
a register-only switch (x86-64 and arm64), keeping `makecontext` only to build the first frame, then re-measure
against this floor.
