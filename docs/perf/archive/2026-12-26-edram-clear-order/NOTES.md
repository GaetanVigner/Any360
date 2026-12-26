# A colour clear over other EDRAM surfaces is one write

## Fault

A resolve's colour clear puts its 32-bit word into every surface over the tiles it covers. Each surface was marked with a
newer version of its own, so the last one visited, in a hash table's order, was taken as the newest and the others were
converted from it. When that was a D24FS8 surface held in the host's D24, the word came back altered (7FFFFF81 as
80000081). On the RTX 5070 Ti the word was right at 20 and at 0 of 24 bases (depth of pitch 80, of the clear's own pitch).
Found through PR 2: kte122 reported two failures of this check under Linux.

## Change

All the surfaces that took the word, and the cleared colour, hold it at one version: none is converted from another.
Right at 24 and 24 of 24 bases on both cards (`gfx_render_tests`). Limit: a row the clear covers in part whose newest
content is in a D24 depth surface is still read through that surface's host format.

## Cost

Mirror's Edge's elevator capture (`gfx_replay --bench`): main's own program, the fix, and the fix again with an unused
environment variable (the control). 12 launches each, the order drawn at random in each round, both lanes held, 1 launch
of 144 disturbed and dropped. Median ms a frame; 95% bootstrap interval of the medians' ratio; p by 20,000 permutations.

| Card, scale | | main | fix | control | fix against main | p | control against fix |
|---|---|---|---|---|---|---|---|
| RTX, 1 | frame | 9.085 | 8.868 | 9.067 | -2.4% (-10.8 to +1.9) | 0.16 | +2.2% |
| RTX, 1 | GPU | 3.529 | 3.287 | 3.262 | -6.9% (-15.4 to -2.1) | 0.003 | -0.8% |
| RTX, 2 | frame | 16.397 | 15.609 | 15.579 | -4.8% (-10.7 to -3.1) | < 0.001 | -0.2% |
| RTX, 2 | GPU | 9.241 | 8.442 | 8.458 | -8.7% (-8.9 to -8.4) | < 0.001 | +0.2% |
| Radeon, 1 | frame | 49.486 | 48.116 | 48.350 | -2.8% (-3.9 to -0.6) | 0.004 | +0.5% |
| Radeon, 1 | GPU | 37.775 | 36.698 | 36.590 | -2.9% (-3.1 to -2.5) | < 0.001 | -0.3% |
| Radeon, 2 | frame | 154.380 | 150.721 | 151.055 | -2.4% (-3.6 to -1.5) | < 0.001 | +0.2% |
| Radeon, 2 | GPU | 136.390 | 132.637 | 132.578 | -2.8% (-3.0 to -2.4) | < 0.001 | 0.0% |

The gain is conversions no longer made: 52 copies between surfaces over the same EDRAM instead of 74 in that replay.

## Pictures

Six captures (Crackdown's city, Mirror's Edge's elevator, Split/Second's race, Far Cry 3's trails, TDU's drive, Black
Ops' lamp), scales 1 and 2, both cards: 0 of 284 frames differ from main's, nor between two replays of main.

Not measured: a game, Linux, the N100.
