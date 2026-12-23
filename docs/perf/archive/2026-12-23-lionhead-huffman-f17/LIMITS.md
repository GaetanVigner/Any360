# Limits: the Lionhead engine's Huffman block image decoders (a floor estimate, every row open)

Bound = a floor for a faithful serial replay with one symbol a lookup: a counted chain of dependent steps x the
host's dependent load latency (a pointer chase through 4 KB, in L1, measured by the bench itself: 1.023 ns in run 2).
The steps are counted, not timed; the bench counts them from each call's own weights and stream
(lionhead_huffman_bench_run*.txt):

- the longest of the call's tree builds, as the sum of the heap levels its pops sift through (the engine's heap
  order fixes which nodes are merged; the heap's contents, the nodes and their order are written to guest memory).
  The other trees build side by side (the native does so) and are left out;
- every symbol decoded, one load each (each lookup's bit position needs the previous symbol's length).

This is not a lower bound, and 100x is not shown out of reach:

- successive pops can overlap (pop n + 1's first levels need only pop n's first levels), so the build's true chain
  is shorter than the summed levels: counted as 3 steps a merge (the first pass's estimate), the ceiling was 117x
  for the 16x16 colour image and 159x for the 16x16 alpha image;
- a lookup that decodes two symbols at once (not tried) would shorten the decode chain;
- the guest reads and writes (the tables, whatever the image size, and the image) and the checks are left out of
  the count, not measured as a floor.

Ceiling = original / bound: 33-84x on this estimate. The native is 2.6-10.9x above it: that is a gap, and every row
is open (perf_index counts a row at its limit only within 1.5x of its bound). Where the gap is (stage counters,
NOTES.md "Speed"): for a small colour call the heap replay is about 9 us of the 13 us (the bound's build chain:
2.7 us), the stores 1.3 us, the codes and lookups 2 us; for the 256x256 colour image the 25,500 decodes (28 us of
bound) take most of the 74 us. Lot C (cores 4-7, shared with other CPU work), run 2; final lane bench to come.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| Lionhead HuffmanDxt1Image 0x0 | through the ABI | 13200 | 2726.6 | measured floor: the longest tree build's pop levels and every symbol decoded, one dependent load each (1.023 ns on this host); ceiling 37x; Any360 at 4.8x the estimate; open |
| Lionhead HuffmanAlphaImage 0x0 | through the ABI | 4800 | 438.9 | measured floor: the longest tree build's pop levels and every symbol decoded, one dependent load each (1.023 ns on this host); ceiling 84x; Any360 at 10.9x the estimate; open |
| Lionhead HuffmanDxt1Image 16x16 | through the ABI | 13400 | 2858.5 | measured floor: the longest tree build's pop levels and every symbol decoded, one dependent load each (1.023 ns on this host); ceiling 36x; Any360 at 4.7x the estimate; open |
| Lionhead HuffmanAlphaImage 16x16 | through the ABI | 5000 | 501.3 | measured floor: the longest tree build's pop levels and every symbol decoded, one dependent load each (1.023 ns on this host); ceiling 77x; Any360 at 10.0x the estimate; open |
| Lionhead HuffmanDxt1Image 64x64 | through the ABI | 16600 | 4263.3 | measured floor: the longest tree build's pop levels and every symbol decoded, one dependent load each (1.023 ns on this host); ceiling 34x; Any360 at 3.9x the estimate; open |
| Lionhead HuffmanAlphaImage 64x64 | through the ABI | 10400 | 2964.9 | measured floor: the longest tree build's pop levels and every symbol decoded, one dependent load each (1.023 ns on this host); ceiling 42x; Any360 at 3.5x the estimate; open |
| Lionhead HuffmanDxt1Image 256x256 | through the ABI | 74100 | 28907.7 | measured floor: the longest tree build's pop levels and every symbol decoded, one dependent load each (1.023 ns on this host); ceiling 33x; Any360 at 2.6x the estimate; open |
| Lionhead HuffmanAlphaImage 256x256 | through the ABI | 17900 | 3609.5 | measured floor: the longest tree build's pop levels and every symbol decoded, one dependent load each (1.023 ns on this host); ceiling 49x; Any360 at 5.0x the estimate; open |
