# Guest fibers on host fibers, generic (2026-12-17)

## The bug

In recompiled code a guest XAPI SwitchToFiber returns to its host caller instead of jumping into the target fiber:
its own code saves the caller's registers in the current fiber (KTHREAD + 356), loads the target's and tail-branches to
KeSetCurrentStackPointers, then its `blr` goes back to the host frame that called it, now with the target's r1, lr and
registers. Forza Motorsport 2 (coroutines) and Far Cry 3 (every Dunia job thread, 13 s after boot: lr 0x8363CE40, r1
0x0002FFB0) stop at their first switch.

## The fix

- `any360::sys` (layer/sys/include/any360/sys/fibers.h): the host-fiber model, no runtime type. Each guest fiber runs on
  a host fiber of its own (Windows fibers; POSIX ucontext). A host thread's own execution becomes a host fiber at its
  first switch. A fiber that left through Switch() holds a token in its lr slot (bit 0 set: never code; a slot of a
  global table and its generation): the switch finds the target with one guest load and one table load, no lock, no
  map. A structure whose lr slot holds a code address (CreateFiber's start thunk) has no host fiber yet: Start() makes
  one. DeleteFiber frees a suspended fiber's host fiber and stack; ConvertFiberToThread detaches the running one; an
  exception that leaves a fiber's guest code (a thread's exit on a fiber stack, DeleteFiber of the running fiber) ends
  it: the thread's own fiber resumes with the exception and frees the ended host fiber; a host thread's end frees every
  host fiber it started. A switch to a fiber another host thread owns calls a handler (default: message, terminate).
- `any360::host::rexglue::xdk` (any360/host/guest_fibers.h): the thin binding. SwitchToFiber copies the whole
  PPCContext into the leaving fiber's context block (r0-r31, f0-f31, v0-v127, cr, lr, ctr, xer, fpscr), stores its r1
  in the structure, sets KTHREAD + 356 and the stack pointers (KeSetCurrentStackPointers through the threads group),
  switches, and copies the context back. A fiber's first run loads r14-r31, f14-f31, cr and the VMX registers of the
  title's variant from the structure and calls the guest code at the lr slot (XAPI's start thunk: `mr r3,r31` passes
  the start routine to the dispatcher). DeleteFiber and ConvertFiberToThread wrap the functions' own code.
- `tools/xapi_fibers.py` + `any360_bind_xapi_fibers(<target> <generated>)`: finds SwitchToFiber (and its variant),
  DeleteFiber, ConvertFiberToThread, CreateFiber (with its start thunk) and ConvertThreadToFiber in a title's generated
  code by their instructions and writes the bindings at build time: a port adds no address. Far Cry 3: 0x8363CE50
  (v64-v127), 0x8362B2A0, 0x8362B170; Forza Motorsport 2: 0x82756590 (v14-v31), 0x82754E90, 0x82754D60. The 7 other
  titles at hand link no fiber function.

Why in any360::sys: the model (host fibers, tokens, ownership, freeing) is runtime-free and portable; only the register
copy and the guest call need PPCContext, which stay in the rexglue binding.

## The register set

Both titles' structure is XAPI's 2640-byte fiber, v_n at +592 + 16 n; their SwitchToFiber differ only in the VMX
registers they keep: Forza 2 v14-v31, Far Cry 3 v64-v127 (FiberLayout kXapiFiberVmx14 / kXapiFiberVmx64, picked by
the tool per title). A switch keeps the whole register file, a superset of both and of the coordinator's v0-v127.
fpscr is not loaded at a fiber's first run (CreateFiber never writes it).

## Cross-thread resume

Far Cry 3's Dunia workers (thread loop sub_8237F620) convert their own thread, create their fibers, switch only among
them and delete them on exit: no fiber is resumed by another thread (static reading). A host fiber holds its thread's
frames and PPCContext, so a resume from another host thread is refused (counter `foreign`, handler; ctest).

## Measured (host_guest_fibers_before_after.txt, Ryzen 7 7800X3D, lock A cores 0x0F00, 200000 round trips, best of 5, 3 runs each)

| | run 1 | run 2 | run 3 | --bench (2,000,000) |
|---|---:|---:|---:|---:|
| before: forza2-fibers 7ca5fc14 (mutex + map, PPCContext copies), ns a switch | 134.3 | 116.7 | 115.9 | |
| after: Any360 XapiSwitchToFiber, ns a switch | 73.3 | 81.7 | 74.4 | 88.7 |
| floor: bare host fiber switch | 23.1 | 24.0 | 23.0 | 25.6 |
| floor: + the whole register file (2688 B) copied out and in | 56.6 | 59.5 | 56.2 | 66.3 |
| floor: + the non-volatile set (1616 B, PPCContext::SaveNonVolatiles) copied out and in | 56.9 | 60.3 | 55.3 | 68.7 |
| after / floor with the whole register file | 1.30x | 1.38x | 1.33x | 1.34x |

The stack pointer call (KeSetCurrentStackPointers, which the title's own SwitchToFiber also makes) is a stub in these
runs. Host allocations: 0 a switch, 0 B a switch (any360/sys/alloc_meter.h over every run). Memory a fiber, 1000
fibers started and run once: 2816 B of host heap in 2 allocations (the record and its 2688 B context block), 16 MB of
host stack reserved, 84 KB private in the runs above with 64 KB committed at a start. The committed start is 16 KB
from this change on: 35.9 KB private a fiber in the run with the suite's build (host_guest_fibers_suite.txt, after the
full suite passed). That run gave 89.2 ns a switch against 58.4 ns for the whole-file floor (1.53x, 22.5 ns bare), with
the non-volatile floor at 64.5 ns above the whole-file one, a noisier run than the A/B above; the committed size is set
once at a fiber's start and is not on the switch path. The copy of the non-volatile set alone costs the
same as the whole file (the piecewise copies of SaveNonVolatiles against one memcpy), so keeping v0-v127 as the
coordinator asked costs nothing measurable.

Before -> after: the map lookup under a mutex left the hot path (the token in the lr slot), the guest's fiber
structure is no longer re-keyed, and nothing allocates.

## Limit

The original cannot switch (it returns to its host caller), so there is no original time to compare. Floor = a bare
host fiber switch plus the copy out and in of the registers a switch must keep (LIMITS.md): Any360 sits at 1.30-1.38x of
it. What is left above the floor: three calls into any360::sys (Current, Find, Switch: two thread-local reads, one
table load), the guest stores of the protocol (the lr token, r1, KTHREAD + 356), the stack pointer call through a
function pointer, and the host MXCSR set from the restored fpscr.

## Untested

In game (builds handed to the two ports). POSIX: the model's ucontext path built and passed sys_fiber_tests on Linux
(WSL Ubuntu 22.04, g++ 11 with a std::byteswap shim, scratch build); the rexglue binding was not built on Linux.
