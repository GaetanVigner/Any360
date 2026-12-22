# XAPI CreateFiber and ConvertThreadToFiber native (2026-12-22)

## What they are

The last two of XAPI's fiber family (SwitchToFiber, DeleteFiber and ConvertFiberToThread have been native since
2026-12-17-guest-fibers). Neither only wraps a kernel export, so both are natives of the XDK layer and not
`any360::sys` system calls:

- CreateFiber(size, start, parameter): a 2640-byte structure from the title's allocator (XMemAlloc, tag
  0x64830000 from `lis r4,25731`), a kernel stack (MmCreateKernelStack, xboxkrnl 187: the size rounded up to 4 KB,
  0 means the process's default at KTHREAD + 132 then + 28, 16 KB at least; none: the structure freed with the
  allocator's free and SetLastError(8)), the 80 bytes under the stack top zeroed with the title's memset, and the
  structure filled: +0 the parameter, +4 and +8 the top, +12 the limit, +48 0 and +52 the first r1 (top - 80),
  +288 0 and +292 the start routine (r31 of the first switch), +28 the lr slot XAPI's start thunk.
- ConvertThreadToFiber(parameter): SetLastError(1280, ERROR_ALREADY_FIBER) when KTHREAD + 356 has a fiber; else the
  structure from the allocator (SetLastError(8) when none), +0 the parameter, +4, +8 and +12 the thread's +208, +92
  and +96, and the structure made the thread's fiber.

Both save what their frames save (CreateFiber `__savegprlr_27` and a 128-byte frame, ConvertThreadToFiber lr,
r30, r31 and a 112-byte frame) and pass the callees the registers their code has at each call: the callees store
them in their own frames, so they are part of the guest bytes written.

## Titles

`tools/xapi_fibers.py` over the 14 titles' generated code (every module of Burnout Paradise and Split/Second):
only Forza Motorsport 2 and Far Cry 3 link them, the two titles that already bind the rest of the family.

| Title | CreateFiber | ConvertThreadToFiber | allocator / free | SetLastError | memset | start thunk |
|---|---|---|---|---|---|---|
| Forza Motorsport 2 | 0x82754DB0 | 0x82754CD0 | 0x82364A10 / 0x82364340 | 0x824117C8 | 0x82414530 | 0x82756580 |
| Far Cry 3 | 0x8362B1C0 | 0x8362B0E0 | 0x82342460 / 0x823425D0 | 0x82346BF0 | 0x8360DD80 | 0x8363CE40 |

ConvertThreadToFiber is the same instructions in both; CreateFiber's last stores come in two orders (Forza: +292,
+288, +28; Far Cry 3: +28 first). Fable II's `li r3,2640` in 0x827D7218 is not a fiber function.

## The change

- `layer/xdk/include/any360/xdk/xapi.h`: the pieces (XapiFiberStackSize, XapiCreateFiberFill, XapiThreadFiberFill
  and their readability checks); `xapi_reference.h`: step-by-step models of both functions over a call table.
- `layer/host/rexglue/include/any360/host/xdk_natives.h`: `XapiFiberBuild` (the title's callees, tag, start thunk
  and the two addresses), `fiber::CreateFiber` / `fiber::ConvertThreadToFiber` and the handlers
  `XapiCreateFiber` / `XapiConvertThreadToFiber`; `xdk_natives.cpp`: `RunFiberSlow`, the verify and bench modes.
  The functions are not idempotent (they allocate), so verify runs the original, puts back the thread's fiber word,
  the last error and the frame, runs the native on the entry registers, compares the result, r12, the frame, the last
  error, the thread's fiber word and the structure (each against its own stack top), then frees the native's
  structure and stack (MmDeleteKernelStack, the allocator's free) and keeps the original's results.
- `tools/xapi_fibers.py`: recognises both functions by their instructions (the targets and the tag constant
  normalised), cross-checks the callees between them (one allocator, its free, one setter, MmCreateKernelStack, a
  memset recognised as one, one tag, the start thunk) and refuses on any mismatch or a function without its pair.
  The generated file declares the callees' `sub_` symbols (hookable: a native bound on the allocator runs) and binds
  both with `ANY360_XDK_BIND_WITH`. The SwitchToFiber variants (Forza's v14-v31 VMX save set, Far Cry 3's full
  VMX128) are unchanged: forza2_xapi_fibers.cpp.txt and farcry3_xapi_fibers.cpp.txt are the files each title's next
  build gets.
- `tools/ppc_model.py --external <address>`: a callee left out of a model and called through
  `ANY360_PPC_MODEL_EXTERNAL`; `tools/xapi_fiber_models.py` builds both titles' functions as models with their
  allocator and free external, for the end-to-end test.

## Tests

- `xdk_xapi_tests`: the composed native against the model, 3,000 calls (sizes 0, under and over 16 KB, rounding,
  the allocator or the stack failing, a thread already a fiber): every byte of the arena, the value returned and
  the calls made. 1,815,301 checks, 0 failing.
- `host_xapi_fiber_create_tests` (end to end, through the ABI): the handlers against both titles' recompiled
  functions (models of the generated code), each side in its own 8 MB arena with stand-in callees that write frames
  as XMemAlloc and its free do: 400 calls a function a title (CreateFiber 305 made and 95 refused,
  ConvertThreadToFiber 125 refused: a thread already a fiber or no structure), every byte of the arena, r1, r3,
  r12, r13, r27-r31 and lr, and the calls' logs; the unchecked switch and the verify mode
  (a spoiled native gives 1 different and is released). 16,650 checks, 0 failing.
- `tools_xapi_fibers_tests`: both orders, the refusals (one instruction changed, a memset that is not one, two
  allocators, one function without the other), a family without them. 9 tests.
- The generated bindings of both titles compile (`host_xapi_fibers_forza2`, `host_xapi_fibers_farcry3`).
- `layer\sys\test.ps1` (lane A, cores 0x0F00): every test passed but `tools_library_progress_tests`, which failed
  only on the four perf aliases this archive adds (CreateFiber / ConvertThreadToFiber (forza2 / farcry3) not yet in
  docs/perf/functions.json); it passes after `tools/perf_index.py`.

## Measure

`host_xapi_fiber_create_tests --bench 1000000`: ns a call, best of 5 runs of 1,000,000 calls, the original (the
title's recompiled function through the ABI), the native and the bound alternating run by run; each call from the
same state (heap, kernel stacks, the thread's fiber word reset) and the same inputs. 5 runs on lane A (cores
0x0F00) and 5 on lane B (0xF000), host_xapi_fiber_create_run_lane*.txt, the same native and original in both; the
lane A runs print the earlier bound (the callees alone), the lane B runs the bound below. Medians of the 5 runs (the
speed's range over the runs in brackets):

| Function | Lane | Original (ns) | Any360 (ns) | B / call | allocs / call | Speed | Bound (ns) | Any360 / bound | Verdict |
|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| CreateFiber (forza2) | A | 38.33 | 18.05 | 0 | 0 | 2.12x (1.82-2.29) | (7.72, callees alone) | | |
| CreateFiber (forza2) | B | 39.35 | 18.40 | 0 | 0 | 2.14x (1.38-2.28) | 13.97 | 1.32x | limit |
| CreateFiber (farcry3) | A | 41.42 | 18.20 | 0 | 0 | 2.28x (1.86-2.46) | (7.90, callees alone) | | |
| CreateFiber (farcry3) | B | 42.26 | 17.47 | 0 | 0 | 2.42x (1.47-2.45) | 13.93 | 1.25x | limit |
| ConvertThreadToFiber (forza2) | A | 15.04 | 14.10 | 0 | 0 | 1.07x (0.99-1.12) | (6.43, callees alone) | | |
| ConvertThreadToFiber (forza2) | B | 15.64 | 14.07 | 0 | 0 | 1.11x (1.08-1.20) | 10.62 | 1.32x | limit |
| ConvertThreadToFiber (farcry3) | A | 15.11 | 13.98 | 0 | 0 | 1.08x (1.05-1.14) | (6.43, callees alone) | | |
| ConvertThreadToFiber (farcry3) | B | 15.21 | 13.75 | 0 | 0 | 1.11x (1.08-1.18) | 10.64 | 1.29x | limit |

ConvertThreadToFiber is 1.1x at the median; one run of the ten is 0.99x (forza2, lane A, a run where both sides
were slow: 17.1 / 17.3 ns). The single slow CreateFiber runs (1.38x, 1.47x) are the native's run disturbed (28 ns
against 17-18 in the others), not the original's.

0 bytes and 0 allocations a call on the host in every run.

The bound is what any implementation has to do, with no check of its inputs: the callees (the stand-ins, through the
same function pointers), the loads it needs (the thread, its fiber word, the process's default size) and every guest
byte it writes (the frame, the structure with its 80 zeroed bytes, the thread's fiber word). The native's rest is
its checks (the frame, control region, thread and process are plain memory) and keeping the context's registers
as the function leaves them.

The original's time here is its own statements; in a title the callees are the real XMemAlloc and
MmCreateKernelStack, which cost more than the stand-ins and the same on both sides.

## Measured and rejected on the way

- The first two passes copied the whole 2.6 KB context into each call (both sides): 20 ns of copy a call hid the
  functions (ConvertThreadToFiber 30-33 ns both, 0.93-1.02x). The bench now sets the inputs in a context kept from
  call to call.
- Guest words read and written a byte at a time in xapi.h (`StoreBig32`, `GuestWord`) became one byte-swapped load
  or store; the stand-ins are kept out of line on both sides so that neither side inlines them.
- calls_only_bound/: lane B runs of the same native with the bound as the callees alone (6.4 and 7.7 ns), as the
  lane A runs print it: every native at about 2.2x it (an open row against that bound), most of the difference the
  guest bytes any implementation must write; the bound above counts them.

## In-game check (pending, no game launched here)

Each title rebuilt on this main (its `any360_bind_xapi_fibers` line gets both bindings), then:

- `--any360_xdk_verify=true` through play that makes fibers, 0 different for CreateFiber and ConvertThreadToFiber
  in the log's verified counts: Forza Motorsport 2 menus and a race (its coroutines convert and create on every
  coroutine thread), Far Cry 3 past the boot's 13 s when the Dunia job threads convert and create theirs.
- then `--any360_xdk_bench=true` on the same route for the in-game time a call.
- until then the natives run as host routines only with `--any360_xdk_unchecked=true`.
