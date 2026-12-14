# gpu-limits-simpsons (dropped, archived for later)

Uncommitted change from worktree any360-simpsons-limits (branch gpu-limits-simpsons, base 26350dd2, snapshot ref
snapshot/1214-1905/gpu-limits-simpsons): gfx_replay's tracing renderer also prints the loop constants
(registers 0x4908+, count/start/step) and the boolean constant words (0x4900+) per draw.

Why dropped: trace output for an investigation, never run as a test, no bench numbers. Archived under the freeze
(2026-12-14) so nothing is lost.
