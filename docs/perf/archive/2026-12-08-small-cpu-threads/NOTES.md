# Guest hardware threads on small hosts (2026-12-08)

## What reached the processor switch

On a host with fewer than 6 logical processors the runtime's thread processor switch logs "Too few processor cores"
on every call. Calls still reaching it with every `--any360_sys_groups` group on:

- the interrupt thread, which switched itself to processor 2 on every interrupt (about 60 a second from vblank): now
  only when it is not already on 2, so once;
- each thread creation (once a thread, inside the runtime's thread creation, which every Any360 thread runs through):
  one line a created thread remains on such hosts.

`KeSetAffinityThread` in the threads group never reached it (the scheduler writes the KTHREAD and PCR only).

## Behaviour

`any360::sys::Processors()` (`layer/sys/src/processors.cpp`): with fewer than 6 processors in the process affinity,
a guest thread's hardware thread is hinted to one allowed processor when the thread starts and when it sets its own
affinity. Pairs (0,1) (2,3) (4,5) share a processor: 3-5 processors take the first three, 2 split 2-1 (0-3 on the
first, 4-5 on the second), 1 takes all. The hint is the Windows ideal processor; Linux (the N100's Docker host) has no
hint and the system places the threads. One log line names the mapping. With 6 or more nothing is set.

## Tests

`sys_processor_tests`: mapping for 1-7 processors and past hardware thread 5, one log line over 32 threads, refused
hint, the real process mask. `sys_object_tests` (scheduler): a thread created on hardware thread 4 and moved to 0 by
`KeSetAffinityThread` is hinted 9 then 8 on a faked 0x300 host.

## A/B on mask 0x300 (1 physical core + SMT: logical 8 and 9 are one core's two hardware threads), Crackdown dfab703, 3 v 3, 110 s, city route)

`runs.txt`. Inconclusive: every launch of both builds ends with the same access violation about 50 s in (same stack
on both sides, not from this change), so each has one or two city samples and `frame_lows.py` finds no period in play.

| launch | build | city FPS (samples) | CPU |
|---|---|---|---|
| 001 | before | 24.6, 41.8 | 55% |
| 003 | before | 40.9 | 58% |
| 005 | before | 42.5, 44.8 | 56% |
| 002 | after | 38.6, 42.9 | 62% |
| 004 | after | did not reach the city | 57% |
| 006 | after | 40.1, 37.5 | 58% |

This 16-thread machine reports 16 processors to the runtime, so it never logged the warning on either side; the log
removal is to be seen on the N100. The "after" logs carry the single mapping line
`2 processor(s) ... (0->8, 1->8, 2->8, 3->8, 4->9, 5->9)`.
