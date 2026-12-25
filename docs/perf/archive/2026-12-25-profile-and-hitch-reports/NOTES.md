# Function profile, verify report and hitch tracer

- **Function profile, times:** threads that wake on the clock tick and run in short bursts were credited a whole 2 ms round
  at each catch. A thread's samples are now scaled to the processor time it used. Test, a thread in 0.5 ms bursts every
  2 ms, three runs: used 63.6 / 52.2 / 61.8 ms, reported 62.9 / 51.7 / 61.2 ms. Profiles of 0.1.1324 to 0.1.1390 overstate
  such threads, by 8 to 12 times where it was measured. The shares inside one thread still come from the tick's samples.
- **Function profile, callers:** `profile.csv` has one `edge,<callee>,<caller>,<own ms>,<total ms>` row a pair of title functions.
- **Verify report by address:** the periodic report names the address of every kind called. A kind with one known address was
  only named at exit, which a launch stopped by a script never reaches.
- **Hitch tracer:** `--any360_hitch_trace_after=<seconds>` arms it from that time on, at most one report every 2 s. Without it, it
  arms after 300 frames in a row under half the threshold, which a title with a steady stutter never gives.

Checked by `host_diagnostics_tests` and `host_xdk_crt_tests` in the full suite of the landing (2026-12-25). Off by default, except
the verify report, which only exists under `--any360_xdk_verify`. The cost of the profile's cycle reads was not timed.
