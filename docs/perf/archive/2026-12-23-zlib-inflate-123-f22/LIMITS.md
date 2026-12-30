# zlib 1.2.3's inflate_fast: the lower bound

A Huffman code's place in the input is known only once the code before it has been looked up. So the lookups of a call
follow one another whatever a decoder does at once: a load from the first-level cache, a shift by the bits it gives, a
mask. `layer/xdk/tests/xdk_zlib_123_floor.h` runs that chain alone, on the same tables and the same bits, with
everything else known beforehand (which table each lookup reads, the extra bits): no output, no copy, no branch on the
input. The same bench times it beside the two sides.

The native is 1.5x that bound on 512 symbols of mostly literals, 2.2x to 2.7x with matches, 4.5x to 7.4x on calls of 8
symbols. What it has over it: the branches that depend on the data (a literal or a match, a copy's length), which
no processor predicts on random symbols; the copies; and in a short call the plain loop, which takes a call's last
symbols, and the checks and the state read and written around the loop. The title's code over the bound is 6.3x to 21.7x: 100x is out of reach on every shape.

Forza 2's copy (`xdk_zlib_123_bench_forza2_82802458_run<N>.txt`), the best of two runs; the other builds are within a few
percent (NOTES.md).

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| zlib 1.2.3 inflate_fast, mostly literals | 8 symbols, against the recompiled code | 101.9 | 22.5 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 6.8x |
| zlib 1.2.3 inflate_fast, mostly literals | 64 symbols, against the recompiled code | 217.5 | 108.1 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 7.5x |
| zlib 1.2.3 inflate_fast, mostly literals | 512 symbols, against the recompiled code | 1765.8 | 1159.5 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 6.3x |
| zlib 1.2.3 inflate_fast, mostly literals | 4096 symbols, against the recompiled code | 16615.8 | 7303.8 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 7.3x |
| zlib 1.2.3 inflate_fast, half matches | 8 symbols, against the recompiled code | 176.3 | 23.8 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 14.5x |
| zlib 1.2.3 inflate_fast, half matches | 64 symbols, against the recompiled code | 421.3 | 153.1 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 15.7x |
| zlib 1.2.3 inflate_fast, half matches | 512 symbols, against the recompiled code | 2581.4 | 1149.5 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 14.6x |
| zlib 1.2.3 inflate_fast, half matches | 4096 symbols, against the recompiled code | 39335.3 | 9570.2 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 17.6x |
| zlib 1.2.3 inflate_fast, mostly matches | 8 symbols, against the recompiled code | 171.9 | 26.9 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 21.0x |
| zlib 1.2.3 inflate_fast, mostly matches | 64 symbols, against the recompiled code | 668.2 | 216.9 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 18.1x |
| zlib 1.2.3 inflate_fast, mostly matches | 512 symbols, against the recompiled code | 3871.6 | 1440.1 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 19.5x |
| zlib 1.2.3 inflate_fast, mostly matches | 4096 symbols, against the recompiled code | 58003.5 | 13073.0 | dependency chain: the table lookups alone, each waiting for the one before (load, shift, mask), the input refilled every other one; the title's own code over it 21.7x |
