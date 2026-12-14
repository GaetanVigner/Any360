# gpu-fn-rthread-v2: backup during the freeze; suite green; waits for batch 3, then lands via push.py

Branch gpu-fn-rthread-v2 at 2cd09fb5 (on main 667cb8ce), pushed as gpu-fn-rthread-v2-dropped on 2026-12-14 as a backup
while the 2026-12-14 freeze holds in-game batch 3. The local branch stays and lands through tools/push.py once batch 3
clears it.

- Suite on NVIDIA and Radeon, exit 0, 0 validation messages; replay city 21/21 and interior 70/70 swaps identical
  between the old and the new BytesHash.
- Contains the same changes as hw-bindless' copies e842311f (= 895cdebc), 1473fa38 (= ae6ae8ea), b0cae763 (= e8cb93d8),
  54a6cae5 (= ab61714c), e51f2337 (= 5915c0cf): code identical; the only differences are docs (row #6 kept as main
  has it, the stale 913e85c index line removed).
- Bench numbers: rows #3/#8 in [../2026-12-10-gpu-fn-rthread/NOTES.md](../2026-12-10-gpu-fn-rthread/NOTES.md), rows #11/#14
  in [NOTES.md](NOTES.md).
