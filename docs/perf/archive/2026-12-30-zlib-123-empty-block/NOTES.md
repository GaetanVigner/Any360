# zlib 1.2.3 inflate_fast: the call that ends its block at its first symbol

The native was 0.92x the title on that call (35.6-36.9 ns against 32.5-34.4). `InflateFast123Form` now reads the
first symbol's entry after the state and, when it is the end of the block, leaves through
`InflateFast123Empty` (cold, out of line) before the output and window checks.

`times/`: two alternating rounds a build, Forza 2 and Fable II images, `old` without the early exit (17b685a8),
`new` with it. Each line: title ns -> native ns.

| Call | old ns | new ns | new against the title |
|---|---|---|---|
| empty block, the three mixes | 35.6-36.9 | 27.5-30.6 | 1.12x-1.20x |
| "mostly literals", 1 symbol, Forza 2 | 40.0-42.5 | 41.9-45.0 | 0.99x-1.05x |
| "mostly literals", 1 symbol, Fable II | 43.1-43.8 | 43.8-45.0 | 0.92x-0.94x |

Every other row of 8 symbols or fewer is above 1x; most pay 0 to 8 ns for the look at the first symbol.

Open: Fable II's one-literal call is under 1x with and without the early exit.

A first form, the whole exit inlined before the checks (a90c899f), cost the non-empty calls 3 to 9 ns and put the
one-literal call at 0.87x-0.96x; it was replaced.

Tests: 15/15 zlib tests, with 2000 calls that end at their first symbol.
