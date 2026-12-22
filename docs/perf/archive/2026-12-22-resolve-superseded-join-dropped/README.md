# A resolve joined into a superseded image (Far Cry 3's bottom band): dropped, 2026-12-22

Stopped at a regression, by decision (the session is retired). Not on main.

## The bug
Far Cry 3, 0.1.1025 capture, NVIDIA, scale 1: a band of noise and a green glow over the bottom rows.
- Written back in full (`--dump-resolves`), both vanish: a resolve-mapping bug, not the EDRAM restore.
- Without the change the replay says the 640x352 light buffer at 142D4000 "holds rows 0-320 of the texture's 352".
- `JoinContainingResolve` joins the 320x176 resolve at 1448C000, right after that buffer, into an older 320-wide image
  at 14464000 that the buffer had partly overwritten. The whole old image is a source again and trims the buffer.

## The change
Join only an image whose texture source still exists and holds the rows above the join. The environment variable
`ANY360_TMP_OLDJOIN` turns the rule off, to compare both with one executable: remove it before landing.

## Result (`results.txt`, `fc3-1025-without-with.jpg`: left without, right with; swaps 0, 3 and 6)
- `gfx_render_tests` "a resolve after a newer one, over an older image": fails without the rule (the newer resolve
  holds 256 rows of 288), passes with it, on NVIDIA and Radeon. 0 failing checks with it.
- Replay: the band and the glow are gone in the 7 swaps, and so are the 142D4000 and 13884000 (fmt 26 640x352) misses.
- **Regression:** from swap 1 on, the picture below row 352 is wrong: the character's arm shows another texture and
  the right edge is white. Rows 0-351 do not change. So the rule also refuses a join the game needs.

Not run: the full suite, the frames of the other titles, any timing.

## Where to look
The fmt 54 1280x704 texture at 13514000 reads memory in both runs, but the resolve over its lower part differs:
- without the rule: source 13668000, 640x1248 (k_8_8_8_8), 848 rows written;
- with it: source 136CC000, 640x704, 688 rows written, now apart from 13668000.

A likely cause, not verified: that second resolve no longer joins the first, which changes what is written back over the
texture's lower half, or in which order. A rule that refuses the join only when the rows above now belong to another
resolve that is still live, or a join that registers only the rows it wrote, may keep both cases right.

The run of 21:48 the same day is void (failed build, old executables).
