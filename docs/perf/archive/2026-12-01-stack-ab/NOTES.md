# 2026-12-01: stream stack A/B, micro-benchmarks, jobs baseline

Lane A (0xFF + NVIDIA) and the small profile (0x3 + Radeon), 5 alternating runs a variant, 6000 frames, uncapped,
AboveNormal priority, lane lock held, no build running. Rank test: Mann-Whitney z on the end-of-run lines.

Variants:

- before: stack with ldi.cpp and files.cpp as on 104dc6c (stream scene only);
- after: + LZX four-word refill (ea409de) + file lookups (45ca78e);
- hook: + guest write hook (f5b2290), `--sync-io`;
- async: + overlapped reads (bb2df90).

## Micro-benchmarks (lane A, 2 runs each, averaged)

`sys_object_tests --bench-files` (files-*.txt):

| call | before ns | after ns | speed | allocations / bytes |
|---|---:|---:|---:|---|
| NtQueryFullAttributesFile, there | 64 719 | 22 017 | 2.9x | 10 / 718 both |
| NtQueryFullAttributesFile, another case | 65 411 | 22 372 | 2.9x | 10 / 718 both |
| NtQueryFullAttributesFile, missing | 93 130 | 38 396 | 2.4x | 142 / 5348 -> 11 / 782 |
| NtCreateFile (open) + close | 85 635 | 23 695 | 3.6x | 21 / 1710 both |

`sys_ldi_tests --bench` (ldi-*.txt), MB/s, after/before: texture blocks 0.72-0.79x on every size and window, random
2^15 0.73-0.76x, text 64 KB 0.85-0.90x, the rest 0.96-1.17x. The four-word refill loses where the stream scene spends
its LZX time (texture blocks): ldi.cpp goes back to the one-word refill; the short-stream and texture-block tests stay.

## Stream scene (FPS median, 1% low median; z against the row above)

| variant | small FPS | small 1% low | lane A FPS | lane A 1% low |
|---|---:|---:|---:|---:|
| before | 282.8 | 171.8 | 690.7 | 564.6 |
| after | 290.4 (z +1.57) | 192.3 (z +1.98) | 706.5 (z +1.98) | 561.8 (z +0.31) |
| hook (--sync-io) | 306.4 (z +2.61) | 207.0 (z +2.61) | 719.4 (z +1.57) | 545.3 (z -0.73) |
| async | 313.9 (z +1.36) | 205.1 (z -0.10) | 741.1 (z +0.73) | 550.2 (z +0.31) |

The "after" row includes the LZX refill, since dropped; its gain is the file lookups'. The guest write hook is the
clear gain on the small profile (FPS +5.5%, 1% low +7.6%, every run above every "after" run). Overlapped reads add
+2.4% FPS on small and +3% on lane A, not proven at 5 runs.

## Jobs scene baseline

| profile | FPS | median ms | 10% low | 1% low |
|---|---:|---:|---:|---:|
| small | 291.5 | 3.4 | 226.2 | 191.0 |
| lane A | 738.2 | 1.3 | 607.5 | 525.2 |

The first `--check` runs failed "every job's result the same": the host reference was computed with the frame count
before it was filled (0 frames). Fixed (the reference counts the frames whose jobs were all done); the check passes
(check-jobs-fix.txt, on 0x3F00). Call table: jobs-*/jobs-*.log.

Top costs (run 1, calls a frame / ns a call / ms a frame; waits are time blocked, summed over threads):

| call | small | lane A |
|---|---|---|
| NtWaitForSingleObjectEx (workers, timer) | 4.9 / 3 287 370 / 16.2 | 4.6 / 1 272 454 / 5.9 |
| KeWaitForSingleObject (frame, jobs done) | 5.0 / 1 876 192 / 9.4 | 5.0 / 628 093 / 3.1 |
| KeDelayExecutionThread (zero-interval spins) | 6440 / 567 / 3.7 | 3903 / 290 / 1.1 |
| NtReleaseSemaphore (wakes 4 workers) | 1.0 / 366 822 / 0.37 | under 0.02 ms |
| ExAllocatePool | 64 / 1 093 / 0.07 | 64 / 2 161 / 0.14 |

Next targets: NtReleaseSemaphore at 0.37 ms a call on two cores (the releasing thread loses its core to the workers it
wakes), and the zero-interval delays (6440 a frame on small).
