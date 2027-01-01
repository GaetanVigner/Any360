# FlushShaders: a limit proof for three kinds of call, a faster copy, no proof for the copy (1 January 2027)

No game was launched. Nothing is bound or unbound here. Measured on a Ryzen 7 7800X3D, PM4 output.

## Result

- No dirty bit, shader control, both shaders: 100x is out of reach. The bound leaves 47.3x at most in any one state; the
  slowest title call of any state over the shortest least work of any other is 71.3x at most. This shows a ceiling under
  100x, not a native near its bound: a call takes 5 to 36 times its least work, 1.2x to 2.1x faster than the title's code
  (medians). Their speed did not move: 0.98x to 1.02x the earlier native (medians by module, in each set of cores).
- A vertex shader copied into the command buffer, linked to the pixel shader: 2.15x to 2.37x faster than the native of
  0.1.1578 (median of the states, by module), 3.84x to 4.75x the title's code. The bound leaves 27x to 252x: **no limit
  proof**.
- The same copy without a link (the patched copy still read by the GPU): up to 2.9x faster where the copy is made, up to
  4.9x the title's code. The bound leaves up to 183x in Crackdown and Forza 2, and up to 98.7x in the others, too near 100x
  for a claim on 8 states: **no limit proof**.

| module | state | title ns | old native ns | native ns | old / native, median (least) | title / native, median (range) | title / least | states at 100x or more |
|---|---|---|---|---|---|---|---|---|
| burnoutparadise 825C9F28 | no dirty bit | 33.6 to 55.1 | 23.0 to 44.5 | 22.3 to 54.7 | 1.00x (0.96x) | 1.31x (0.96 to 1.54) | 9.1 to 27.7x | 0 of 8 |
| burnoutparadise 88698678 | no dirty bit | 34.0 to 56.2 | 23.0 to 69.9 | 23.0 to 44.1 | 0.97x (0.96x) | 1.31x (1.24 to 1.59) | 9.2 to 27.4x | 0 of 8 |
| crackdown 826C6C48 | no dirty bit | 29.3 to 76.2 | 16.8 to 33.6 | 16.8 to 53.1 | 0.98x (0.97x) | 1.53x (1.33 to 1.74) | 8.1 to 41.0x | 0 of 8 |
| forza2 82383A70 | no dirty bit | 29.3 to 45.7 | 16.4 to 33.6 | 16.8 to 57.8 | 0.96x (0.89x) | 1.45x (0.66 to 1.77) | 9.0 to 24.6x | 0 of 8 |
| gta4 829DAD70 | no dirty bit | 33.6 to 83.2 | 22.3 to 71.9 | 22.7 to 59.8 | 0.99x (0.98x) | 1.34x (1.10 to 1.58) | 9.0 to 28.3x | 0 of 8 |
| simpsons 8245FA00 | no dirty bit | 31.2 to 88.7 | 20.7 to 64.8 | 20.7 to 64.8 | 1.00x (0.97x) | 1.39x (1.25 to 1.51) | 9.4 to 28.0x | 0 of 8 |
| burnoutparadise 825C9F28 | shader control | 43.8 to 65.6 | 23.8 to 42.6 | 23.4 to 53.1 | 0.99x (0.97x) | 1.69x (1.13 to 1.88) | 10.8 to 29.4x | 0 of 8 |
| burnoutparadise 88698678 | shader control | 43.0 to 67.2 | 23.8 to 41.8 | 23.0 to 43.0 | 0.97x (0.93x) | 1.71x (1.55 to 1.87) | 10.8 to 29.8x | 0 of 8 |
| crackdown 826C6C48 | shader control | 39.8 to 55.5 | 18.4 to 33.6 | 18.4 to 34.8 | 0.98x (0.95x) | 2.07x (1.59 to 2.18) | 8.4 to 30.1x | 0 of 8 |
| forza2 82383A70 | shader control | 40.6 to 56.6 | 18.4 to 38.3 | 18.8 to 60.2 | 0.95x (0.90x) | 2.02x (0.69 to 2.21) | 9.2 to 30.1x | 0 of 8 |
| gta4 829DAD70 | shader control | 45.3 to 105.5 | 24.2 to 52.0 | 23.8 to 68.0 | 1.01x (0.99x) | 1.77x (1.46 to 1.97) | 10.8 to 32.1x | 0 of 8 |
| simpsons 8245FA00 | shader control | 45.7 to 64.8 | 24.6 to 43.8 | 24.6 to 43.8 | 1.00x (0.98x) | 1.66x (1.44 to 1.94) | 10.5 to 32.2x | 0 of 8 |
| burnoutparadise 825C9F28 | both shaders | 75.8 to 124.2 | 57.8 to 166.0 | 57.4 to 128.5 | 1.00x (0.94x) | 1.19x (0.97 to 1.46) | 15.3 to 36.1x | 0 of 8 |
| burnoutparadise 88698678 | both shaders | 75.4 to 123.0 | 56.2 to 190.6 | 57.8 to 112.9 | 0.98x (0.96x) | 1.18x (1.06 to 1.45) | 14.8 to 37.0x | 0 of 8 |
| crackdown 826C6C48 | both shaders | 74.6 to 145.3 | 52.3 to 120.3 | 53.9 to 134.8 | 1.01x (0.96x) | 1.20x (1.08 to 1.43) | 18.1 to 47.3x | 0 of 8 |
| forza2 82383A70 | both shaders | 73.4 to 138.7 | 52.7 to 116.4 | 54.3 to 148.0 | 0.99x (0.92x) | 1.17x (0.82 to 1.41) | 19.2 to 38.9x | 0 of 8 |
| gta4 829DAD70 | both shaders | 75.4 to 181.2 | 57.8 to 113.3 | 58.2 to 148.0 | 0.98x (0.96x) | 1.19x (1.05 to 1.42) | 15.3 to 38.5x | 0 of 8 |
| simpsons 8245FA00 | both shaders | 85.5 to 131.6 | 65.6 to 144.1 | 66.8 to 103.1 | 1.00x (0.98x) | 1.28x (1.03 to 1.49) | 16.1 to 34.9x | 0 of 8 |
| burnoutparadise 825C9F28 | both shaders, copy busy | 93.8 to 1582.4 | 73.0 to 1067.6 | 72.7 to 388.7 | 1.62x (1.02x) | 3.50x (0.96 to 4.58) | 16.4 to 85.4x | 0 of 8 |
| burnoutparadise 88698678 | both shaders, copy busy | 94.9 to 1610.9 | 71.5 to 1070.3 | 73.8 to 381.2 | 1.65x (0.98x) | 3.60x (1.05 to 4.90) | 17.4 to 88.5x | 0 of 8 |
| crackdown 826C6C48 | both shaders, copy busy | 69.1 to 1594.5 | 39.1 to 932.8 | 39.5 to 369.5 | 1.02x (0.96x) | 1.43x (1.08 to 4.53) | 25.4 to 179.5x | 1 of 8 |
| forza2 82383A70 | both shaders, copy busy | 69.5 to 1582.8 | 39.8 to 919.5 | 40.2 to 372.7 | 1.00x (0.97x) | 1.40x (0.94 to 4.56) | 14.6 to 182.8x | 1 of 8 |
| gta4 829DAD70 | both shaders, copy busy | 93.0 to 1596.5 | 73.0 to 1089.8 | 75.0 to 385.5 | 1.70x (0.97x) | 3.58x (1.07 to 4.55) | 16.2 to 85.9x | 0 of 8 |
| simpsons 8245FA00 | both shaders, copy busy | 102.7 to 1532.4 | 85.9 to 1080.5 | 85.9 to 383.6 | 1.46x (1.00x) | 3.30x (1.12 to 4.49) | 16.3 to 98.7x | 0 of 8 |
| burnoutparadise 825C9F28 | both shaders, linked | 516.0 to 2113.7 | 369.9 to 1370.3 | 191.8 to 560.5 | 2.36x (1.90x) | 3.95x (2.51 to 4.53) | 37.4 to 240.5x | 1 of 8 |
| burnoutparadise 88698678 | both shaders, linked | 516.0 to 2129.7 | 364.8 to 1344.9 | 191.0 to 571.9 | 2.37x (1.88x) | 4.04x (2.59 to 4.75) | 47.4 to 252.0x | 2 of 8 |
| crackdown 826C6C48 | both shaders, linked | 688.7 to 1969.5 | 180.5 to 999.2 | 121.1 to 350.0 | 2.26x (1.45x) | 4.75x (3.63 to 5.90) | 27.5 to 209.5x | 6 of 8 |
| forza2 82383A70 | both shaders, linked | 688.3 to 1989.5 | 182.0 to 994.9 | 123.8 to 351.6 | 2.24x (1.39x) | 4.71x (3.25 to 5.87) | 29.4 to 208.4x | 4 of 8 |
| gta4 829DAD70 | both shaders, linked | 517.2 to 2126.2 | 372.3 to 1365.2 | 196.5 to 549.6 | 2.34x (1.92x) | 4.02x (2.63 to 4.52) | 34.0 to 250.1x | 2 of 8 |
| simpsons 8245FA00 | both shaders, linked | 525.4 to 1948.0 | 191.8 to 1258.2 | 148.8 to 501.2 | 2.15x (1.28x) | 3.84x (3.36 to 4.40) | 27.2 to 131.4x | 2 of 8 |

The times cover the four rounds. Old / native compares the medians of each state: for Forza 2 they hold one slow run of the
new native (last point of "Not verified"); the twelve runs apart give 0.99x, 1.00x and 0.99x for its first three kinds.

## Why the copy has no proof

The bound counts loads and stores only. The title spends its time deciding: each fetch remade from the vertex
declaration, sorted and merged, each export looked up. That work grows with the fetches; the words hardly do. The states
over 100x are those with many fetches or exports for a short microcode. To reach 100x there the whole call would have to
take the time of its loads and stores alone, which nobody has shown possible or impossible.

Not used as a bound: a compare and a branch for each word read (the earlier design note). A vector compare checks eight words
at once, so an implementation can do less than that.

Not written: a table of finished copies, each input compared again on a hit. It is the one lever left that could
bring a large gain. It needs the share of linked copies that repeat in a game, which no profile gives, and costs memory
and cache in every title. It would not give a proof either.

## What changed in the native

- The fetches and the link are worked out once a call. The check before the first write did it, then the write did it again.
- The link's check keeps what it would write, 192 instructions at most; a longer list is walked again, as before.
- A fetch finds its vertex element through a table of 256 usages, its four swizzle fields are made together, and ranges
  already checked are read through one host pointer.
- The state byte in a fetch's third word is read when the fetch is written. The flush writes device bytes in between: the
  first version read it in the check, and the tests gave 212 different calls of 61,430 in Crackdown.
- The title's function for the constant lists runs between the check and the write. A hook there that changed the vertex
  declaration or the shader's lists would not be seen; the earlier native's checks relied on that too.

Tried and taken out: the exchange sort without branches ([rejected](rejected/)). Crackdown's median went from 4.21x to
3.87x the title's code, and Simpsons' longest linked call from 602 to 631 ns. `sort-*` has it, `single-*` is the same code
without it.

## What changed in the bench

- Title and native are timed in one loop that puts back only the words the call changes, one pair of clock reads a batch of
  256. Before, each call was timed alone with a 100 ns clock after a copy of 64 KB, and compared with a bound timed in a hot
  loop. The figures of 30 December are not comparable with these.
- Eight states a kind instead of one, and a new kind: the patched copy still read by the GPU.
- Each fetch and export has an instruction of its own, in a microcode that holds them all. The check's random states name
  the same instruction several times, which a shader cannot. The states stay synthetic: no game's shaders were used.
- The least work's time in that loop is printed but not used: the processor overlaps it with the words put back.

`tools/perf_index.py` reads the new runs (`times/flush-*.txt`), so the calls are in FUNCTIONS.md. It marks
the three kinds with a bound "open", since their time is more than 1.5 times the bound, and the copies have no bound there.

## Tests

`ctest -R "host_d3d_flush_shaders|host_d3d_layout_tests|host_d3d_own_draw"`: 37 of 37 ([tests.txt](tests.txt)).

- FlushShaders against the title's own code, PM4 and records: 60,218 to 61,442 calls compared a module, 0 different, every
  control seen. 537 to 554 of them link an export list longer than the native keeps.
- D3D_PatchVertexFetches called directly: 17,500 calls a module, 0 different.
- The link called directly with byte 8 at 7 in Crackdown: 1,773 of 2,000 different, as before. Its flush never makes that
  call (archive 2026-12-26-flush-shaders-forms).

## Not verified

- The whole suite, and every other target that includes `d3d_draw.h`: not built, on the integrator's order.
- In game: no verify, no self-test, no frame rate. How often a game links a copy is not known.
- Speed as records. Bytes and allocations a call: not metered; the code has no heap allocation.
- Two processes of 24 ran the cheap kinds slow on the native side only (Forza 2: 0.66x to 1.13x the title's code; Burnout
  Paradise: 0.96x at the least). Twelve more runs of the old and of the new native in Forza 2 ([repeat](repeat/)) did not
  show it: 1.07x or more in all. The earlier native had such a run too, in Crackdown (0.70x at the least,
  [repeat/earlier-old-crackdown-1.txt](repeat/earlier-old-crackdown-1.txt)). The cause is not known.
