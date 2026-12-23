# XAudio limits (dropped work in progress, 2026-12-22)

State: not landed. The handler was retired before the full suite could run (lot C/P slots and the RAM start gate
held the builds for over 2 h). Branch `xaudio-limits-dropped`.

Landed 2026-12-23 under 2026-12-22-xaudio-frame (fn-handler), on Any360 0.1.1120: the full `layer\sys\test.ps1` passed
there (107 of 107 ctest and the named tests, the mix builds tests included). The A/B against main and LIMITS.md are
still to do.

## What it is
- I3DL2 reverb: channel stages (tap delays, all-passes, crossfades) as array loops; the two low-passes in one pass;
  the late reverb (blocks case) as per-unit array loops with the 4 self-fed histories run side by side; frame
  variants (FMA, plain) not inlined into the dispatch.
- Stage timer `xdk_xaudio_i3dl2_stages_bench` (rdtsc, build A, split).
- Mix builds bench: timed in batches of calls (argument 4, default 16) instead of one call at a time.

## Checked
- `xdk_xaudio_i3dl2_tests` and the 9 `xdk_xaudio_i3dl2_builds_tests_<title>` passed (ctest_i3dl2.txt): bit-exact on
  all 9 titles. Not run: the mix tests on this build, `host_xdk_xaudio_i3dl2_tests` (host target not built), the
  full `layer\sys\test.ps1`.

## Bench (lots G and R, 6 runs each, 0 B and 0 allocations a call)
Reverb native median (min of run medians) against v0.1.1065 (2026-12-22-xaudio-builds):

| title | v0.1.1065 | this, G | this, R |
|---|---|---|---|
| crackdown | 15.5 us | 14.7 us (5.69x) | 14.9 us (5.60x) |
| fable2 | 15.5 us | 15.1 us (5.67x) | 14.9 us (5.97x) |
| forza2 | 15.3-19.0 us | 15.1 us (5.54x) | 14.7 us (5.60x) |
| tdu | 15.5 us | 14.8 us (5.55x) | 14.9 us (5.51x) |

About 3% faster, inside run-to-run noise: no proven gain, not an A/B on the same lanes.

Stage profile of one frame (lane G, ns, median of 2000 frames, run 3, total 8,340): late reverb 3,700; channel b
rest 960; low-passes a+b 720; tail crossfades 680; tail all-passes 540; inputs and crossfades 360; all-pass 256+512
270; taps 512/2048/1024 a 220/210/170; early mix 180; output mix 200; all-pass 128 a 130; flush switch 10.
The late reverb is 44% of the frame, the low-pass recurrence (true IIR, about 0.36 us a channel) 9%.

## Mix timing method (before/after)
Native median ns a call, one call a timing vs 16 calls a timing (QPC resolution 100 ns inflates the first):

| title | lane | batch 1 | batch 16 |
|---|---|---|---|
| crackdown | G | 300 (8.67x) | 231 (10.73x) |
| crackdown | R | 300 (8.67x) | 244 (10.23x) |
| forza2 | G | 400 (6.50x) | 238 (10.39x) |
| forza2 | R | 400 (6.50x) | 238 (10.29x) |

The old 5.9-8.9x mix figures were measured with batch 1; with batch 16 the mix is 10.2-10.7x. Against the samples
floor of xdk_xaudio_mix_bench (96.6 ns for 6 entries, 188 ns for 12) the native is about 1.3-2.4x above the floor.

## Left
- Full suite and mix tests on this build; an A/B against main on the same lanes.
- The late reverb (44%): bound is its 4 self-fed histories plus the feed-forward work (ops floor 2.78 us).
- Bound proof (LIMITS.md) not written.
