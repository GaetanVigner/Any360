## Conditions

- **2026-12-01 runs:** both lanes measured with no build running.
- **2026-12-02 update (lane a, cores 0-7 + NVIDIA):** measured under the lane lock. Other sessions' builds on cores
  8-15 were not excluded.
- **2026-12-02 update (small lane, cores 0-1 + Radeon):** builds never stopped on the shared machine, so the
  no-build condition was skipped. The runs made during another session's suite (from 20:55) were dropped and
  measured again after it, from 22:04 to 22:17, with no build running at the start or the end.
- **a4d2d83 on the small lane:** one run hung on the Radeon (the build has no `--timeout`) and was stopped.
  `run` now stops a run that goes past its timeout + 60 s.
