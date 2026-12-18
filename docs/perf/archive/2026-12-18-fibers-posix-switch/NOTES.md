# Guest fibers on POSIX x86-64: a register-only host switch (2026-12-18)

`layer/sys/src/fibers.cpp` switches host fibers on ELF x86-64 with `any360_fiber_swap`: it pushes rbp, rbx, r12-r15,
MXCSR and the x87 control word, stores the stack pointer in the leaving fiber, loads the other's and pops the same
frame. A started fiber's first frame is built on its mmap'd stack: MXCSR and the x87 control word of the thread that
starts it, rbx the fiber, r12 the entry, and `any360_fiber_entry` as the return address (16-byte aligned stack at the
call). glibc's `swapcontext` (before) also saves and restores the signal mask with the `rt_sigprocmask` system call at
every switch; guest fibers never change the signal mask, so nothing needs it. Other POSIX targets (arm64, macOS) keep
`swapcontext`; Windows keeps its fibers.

Tests: `sys_fiber_tests` gains the host state a switch keeps (each fiber's MXCSR and x87 control word, a started
fiber's 16-byte stack alignment and the starting thread's MXCSR, values held across switches), on both platforms.
`host_guest_fibers_tests` now prints its floors off Windows too (the bare switch is `fibers::Switch` between two host
fibers there).

Linux run (`linux.txt`; WSL Ubuntu 20.04, kernel 6.6.87.2, clang 20.1.8, glibc 2.31, Release, cores 8-11 under lane
A), XapiSwitchToFiber through the ABI, host memory 0 B and 0 allocations a switch on both:

| | ns a switch |
|---|---:|
| Before: on `swapcontext` (2026-12-18-guest-fibers-linux) | 321.7 |
| After: on `any360_fiber_swap` | 57.4 |
| Floor: bare host switch (`fibers::Switch`) | 10.5 |
| Floor: bare switch + the whole register file (2688 B) copied out and in | 46.3 |
| Floor: bare switch + the non-volatile set (1616 B) copied out and in | 48.4 |
| Raw register-only switch alone (2026-12-18-guest-fibers-linux/switch_floor.txt) | 7.7 |

5.6x faster. The switch is at 1.24x of the floor that keeps the guest's registers (within 1.5x): limit. What is left
above the bare switch is the copy of the guest register file every XAPI switch must keep; the switch itself is now
10.5 ns against a 7.7 ns raw swap (the guest token store and the counter).

A started fiber's first MXCSR differs by platform: off Windows it is the starting thread's (the frame built above);
a Windows fiber made by CreateFiberEx starts with the system's default. Each fiber keeps its own across switches on
both (sys_fiber_tests checks it). The binding (any360/host/guest_fibers.h) now sets the host's rounding and flush
bits to the context's when a fiber first runs (Any360 0.1.910): the runtime keeps those bits cached in the context
and skips writing MXCSR when the cache says they are already set, so a Windows fiber started from a thread in flush
mode ran its first stretch without it (host_guest_fibers_tests reproduces it).

Windows (`host_guest_fibers_windows_run1.txt`, same lane, the suite's build): unchanged switch code, the same bench after this change: 75.0 ns a
switch, floors 22.4 ns (bare SwitchToFiber), 56.3 ns (+ the register file), 57.1 ns (+ the non-volatile set); 1.34x of
the floor with the register file (limit), 0 allocations a switch.
