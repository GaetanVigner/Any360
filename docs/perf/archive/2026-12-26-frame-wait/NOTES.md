# WaitForFrame: one frame rate limit wait for every title

A limit made of slower vertical blanks holds a frame that misses its blank until the next one. Fable II, drawing about 40
frames a second: 23.5 and 24.1 FPS with a limit of 60 made that way, 39.7 and 39.9 with no limit (930e21f, one launch
each, two readings; the game's speed was right in all). Forza Motorsport 2's D3D swap callback (8236C4F0) does the same
from its code: a late frame waits for the next blank, except at the "immediate" interval.

`any360::sys::WaitForFrame(rate)`, called once a frame after the present, waits until one period after the frame before
was due. A late frame waits for nothing; up to a quarter of a period of lateness is made up on the next frames, and a
long stall is not followed by short frames. `any360::host::WaitForFrame()` gives it the player's `any360_frame_rate`.

## Tests

- `sys_frame_pacer_tests`: on a clock of its own (a 47 FPS title under a limit of 60 keeps every frame's own length; a
  stall; 20,000 random frames; a rate changed while playing), then on the host's clock: never faster than the limit, no
  allocation. 0 failing checks.
- `host_one_player_tests` (the setting's side): 137 checks, 0 failing.

## The rate on this PC

The test's loop with no work gives 53 to 55 FPS at a limit of 60. `freeze.exe`, a few minutes later: every processor stops
every 594 ms, for 37.5 ms on average and 49.7 at most. A loop that logs its sleeps shows the same spacing, the sleep
coming back 40 to 90 ms late; between these stops each frame is on time. Those stops are not made up, on purpose.

## Not measured here

The gain in a title: Fable II measures it at 60, at 30 and with no limit once it calls the wait.
