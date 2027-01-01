# The wait for the 3D engine kept for small resolves (opt-in)

Blocker "GPU done signalled before a small resolve reaches guest memory". The mechanism and its counter were written on
2026-12-26 (`wait-until-count`, `wait-until-idle`) and are reapplied here on 0.1.1575's main. Results and commands are below.

## Known from 2026-12-26

- The counter (6b695e59) was built and counted 22 captures of 8 titles on the Radeon (the blocker's figures).
- On `wait-until-idle` only `gfx_cp_packet_tests` has a build and a run on record: no build of the Vulkan side of the wait
  or of its tests was found.
- The 22 captures hold no register run over 0x580-0x5C7 other than the write of 0x5C8 alone.

## Changed since 2026-12-26

- With both switches off: no resolve is looked at, no signal is noted, nothing is logged, and the watched register range
  of a register run ends at the last scratch register, as on main.
- The log of small resolves comes with `any360_count_waits` instead of always.
- `RendererStats`: signals held, batches held, time from the first signal held on a batch to its end.
- `gfx_replay`: `--wait-until-idle`, and `--signals-when-read` (memory writes and interrupts given when read, as the
  ports do: the side to compare with).
- GPU interrupts are posted since 0.1.1575. A held interrupt is posted after the write-back has landed, so the title's
  callback runs after it. Nothing in the hold waits for the callback.

## What a replay does not show

- A replay has no title thread: what a title loses by getting its signals later is not timed.
- A replay waits for the GPU between two pieces of a capture: a resolve and its signal in two pieces hold nothing, so
  the held counts and the cost are low bounds.
- The stream flushes its batch at a held signal: the added batches are the part a replay does see.

## The interrupt queue

A held interrupt is posted by the thread that completes batches, and `InterruptThread::Raise` waited once 1024 were
still to run: a title callback waiting for the GPU then waited on that thread. Main had the same wait with
`writes_after_draws`. `gfx::InterruptQueue` now applies the bound to the stream's thread only. `gfx_cp_tests` fails with
the former wait (1 check) and passes with the queue.

`gfx_render_tests` passes on both cards, and fails 6 checks on each without `++idle_requests_;` (`render.txt`).

## Results (2027-01-01)

`before` is main e673d0982, `after` main plus this change and the other lots of `abcd-check`, which touch no file of
`layer/gfx`. Medians of eight alternated runs a side, the kicks of the last of five passes, ms a frame. A full test
suite ran on other cores meanwhile. Every run is in `table.txt` and `replays.txt`.

### Switches off

| Capture (replay) | NVIDIA before / after | Radeon before / after |
|---|---|---|
| Far Cry 3 trails | 16.10 / 15.96 | 56.89 / 56.84 |
| Crackdown interior | 7.04 / 7.00 | 49.88 / 50.01 |

| Packet bench, ns a packet (best of 8 launches) | before | after |
|---|---|---|
| LOAD_ALU_CONSTANT (16 dwords) | 12.10 | 11.98 |
| LOAD_ALU_CONSTANT (64 dwords) | 15.89 | 15.31 |
| SET_CONSTANT (16 dwords) | 9.91 | 9.93 |
| SET_CONSTANT (4 dwords) | 9.15 | 9.10 |
| SET_CONSTANT (64 dwords) | 13.55 | 13.39 |
| SET_CONSTANT 16 + DRAW_INDX (asynchronous renderer) | 56.27 | 56.37 |

A first form read `PlainRun`'s register bound from a member: about 1 ns a SET_CONSTANT
(`packets-member-bound.txt`). The bound is a constant, and the switch is read only for a run that overlaps 0x580-0x5C8.

### Switch on

`read` is `--signals-when-read` (memory writes and interrupts given when read, as the ports do), `kept` is
`--wait-until-idle`. `read` is the baseline because a run with no switch holds every signal for the draws, which is not
a port's setting and gives other batches (73.83 a frame on Far Cry 3 trails against 59.23).

| Capture | signals held (NVIDIA, one run) | NVIDIA read / kept | Radeon read / kept |
|---|---|---|---|
| Crackdown city | 548 | 6.83 / 6.80 | 51.49 / 51.70 |
| Crackdown interior | 1701 | 7.10 / 7.25 | 50.75 / 50.69 |
| Far Cry 3 0.1.1025 | 2106 | 21.20 / 20.34 | 65.50 / 64.19 |
| Far Cry 3 trails | 8476 | 18.92 / 18.47 | 59.50 / 59.39 |
| Split/Second main menu (natives off) | 657 | 7.86 / 7.99 | 42.10 / 42.01 |
| Split/Second race | 439 | 43.93 / 43.14 | 133.79 / 134.11 |
| Test Drive Unlimited drive (NVIDIA fast mode, 3 and 5 runs) | 44 | 10.55 / 10.85 | 63.03 / 62.95 |

Exact two-sided Mann-Whitney on the kicks of each capture and card (`rank.py`, `rank.txt`): one of the 18 comparisons is
under 0.05, Crackdown interior on the RTX (7.10 / 7.25, +2.1%, p 0.028, `kept` higher in 6 of 8 alternated pairs); the
Radeon shows -0.1% on it, and with 18 comparisons one such value is expected by chance. It is neither established nor
excluded. No other capture shows a cost.

Test Drive Unlimited on the RTX has two modes, with every GPU kind about three times slower in the slow one: by the GPU
time, 5 of 8 `read` runs and 3 of 8 `kept` runs, and 6 of 14 on each side with the pilots, so the mode does not follow
the switch. Its cause is not established. In the fast mode `kept` is 2.8% higher (p 0.57, one more batch a frame).

A pilot of two runs a side (`replays-pilot.txt`) showed Crackdown city 11% slower on both cards: eight runs a side do
not. `ss_mainmenu.a360cap` ends in "truncated chunk" after its first pass and is not counted.

A replay has no title thread: the delay a title would see is not in these figures.

The captures' held counts are in `held.txt` (15 of 17 hold signals).

### The interrupt queue, always on

`gfx::InterruptQueue` replaces `InterruptThread`'s own queue whatever the switches. `host_rexglue_tests` of `abcd-check`
without and with `5d889ea88` and the register bound (`ib.ps1`, `interrupts.txt`), XDK D3D's fence with its acknowledged
interrupt, eight alternated runs a side. Median of the runs' medians, us, with their range, then the range of the 99th
centiles (`ibtable.py`):

| card | draws | fences | work (us) | before median (99th) | after median (99th) |
|---|---|---|---|---|---|
| NVIDIA | 0 | 1 | 0 | 17.6, 16.3-18.2 (32-61) | 17.8, 17.0-18.3 (33-63) |
| NVIDIA | 0 | 1 | 300 | 317.4, 316.0-317.7 (332-365) | 317.3, 316.9-317.9 (333-699) |
| NVIDIA | 0 | 2 | 0 | 19.8, 18.2-20.1 (36-76) | 19.3, 18.7-19.8 (39-56) |
| NVIDIA | 0 | 2 | 300 | 617.8, 616.6-617.9 (668-4289) | 617.9, 617.4-618.2 (3252-3809) |
| NVIDIA | 50 | 1 | 0 | 23.4, 22.5-23.7 (46-58) | 23.2, 23.0-23.5 (39-180) |
| NVIDIA | 50 | 1 | 300 | 322.9, 322.3-324.1 (340-486) | 322.6, 322.1-323.1 (350-457) |
| NVIDIA | 50 | 2 | 0 | 24.4, 23.6-24.8 (44-174) | 24.4, 24.2-25.0 (44-201) |
| NVIDIA | 50 | 2 | 300 | 623.1, 622.5-623.8 (716-4126) | 623.5, 623.0-624.0 (770-3626) |
| Radeon | 0 | 1 | 0 | 25.8, 23.6-26.7 (54-315) | 26.1, 24.7-27.0 (48-126) |
| Radeon | 0 | 1 | 300 | 323.9, 322.4-325.6 (438-737) | 324.4, 323.5-325.6 (566-3566) |
| Radeon | 0 | 2 | 0 | 30.5, 27.6-31.6 (63-136) | 31.2, 30.0-34.4 (69-241) |
| Radeon | 0 | 2 | 300 | 630.7, 628.9-633.5 (4127-6863) | 631.1, 628.6-632.8 (3994-7637) |
| Radeon | 50 | 1 | 0 | 33.5, 32.5-34.3 (58-353) | 33.8, 32.2-34.6 (66-294) |
| Radeon | 50 | 1 | 300 | 333.2, 331.8-334.4 (360-4314) | 333.2, 331.5-334.1 (455-751) |
| Radeon | 50 | 2 | 0 | 35.6, 34.3-40.0 (75-3351) | 35.1, 33.9-37.8 (65-291) |
| Radeon | 50 | 2 | 300 | 638.6, 637.8-640.3 (4662-7576) | 638.4, 637.0-640.8 (4787-8117) |

No difference beyond the spread.

## Dates

The costs, the runs that fail without the fix and the commit hashes named here date from before the branch was put on
0.1.1577 (base e673d0982). The tests were run again after it, on both cards; the costs were not.

## Commands

The scripts run here are kept beside this file: `measure.ps1` (phases `count`, `tests`, `packets`, `off`, `on`; one
machine lock a run), `again.ps1` (the runs above) and `table.py` (the table). They read executables from `before`,
`after` and `nofix` folders beside themselves: `before` is main at the branch's base, `after` the branch, `nofix` the
branch with `++idle_requests_;` removed from `command_processor.cpp`.

`rank.py` is the rank test. `ib.ps1` runs `signal_order_before.exe` and `signal_order_after.exe`: copies of
`host_rexglue_tests.exe` built in `any360-fn-drawbuild` on `abcd-check` without and with
`git diff 4a5fac407 5d889ea88 -- layer` plus the register bound of `134028bc2`, removed after the runs.
