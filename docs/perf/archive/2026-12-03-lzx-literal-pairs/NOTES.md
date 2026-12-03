# 2026-12-03: LZX, two literals per table lookup (rejected)

## Tried

The main tree's 12-bit table got a second table, `pairs`. Each index whose first code is a literal and whose next
code is also a literal fitting the remaining bits gives both literals and their combined length. The table is rebuilt
with each block's main tree.

DecodeRun reads it first and writes two bytes on a hit. On a miss it falls back to the one-symbol lookup.

The patch is in this folder (pairs.patch). The 94 streams still decode byte for byte against cabinet.dll.

## Measured

`sys_ldi_tests --bench`, lane A (0xFF), 3 alternating runs a build, median of the runs. The figure is the "after"
speed against "before".

| data | after / before |
|---|---|
| texture blocks (the stream scene's LZX data) | 0.70-0.83x |
| random, 2^15 window | 0.69-0.75x |
| text | 0.69-0.99x |
| code | 0.80-0.96x |
| random, 2^17 window | 0.94-1.04x |

## Decision

It is slower on every kind of data, so the code is dropped. The extra branch, the 16 KB second table and its rebuild
for each block cost more than the half of the lookups they save.

Like the four-word refill (2026-11-30-ldi-short-streams), the one-symbol table decoder stays as it is. LZX is about
250-300 MB/s on texture blocks, 0.50 ms a frame in the stream scene.
