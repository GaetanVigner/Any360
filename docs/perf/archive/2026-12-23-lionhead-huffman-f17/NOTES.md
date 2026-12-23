# The Lionhead engine's Huffman block image decoders (task F17)

Fable II's streaming decoder thread (82B8F568) decodes the engine's compressed textures with two functions, both
called from 82B8E320 on the streaming object's 36-byte table objects (this+4 ... this+292, the heap at this+328):

- **82B8C1C8** (1844 B), the colour image: a 16-bit width and height, then the code-length bytes of three tables
  (256, 62 and 122 symbols; weight `(v & 15) << (v >> 4)`), three Huffman trees built through the engine's own
  binary heap (82B8F860 push, 82B8F9F8 pop, 82B8BC08 build, 82B8BB60 codes), then one DXT1 block per 4x4 texels:
  a kind from the 62-symbol table (0x83316898: two raw colours, or a block copied from up to 5 blocks left / up,
  with one or both colours moved by a 565 delta from the 122-symbol table, 0x833162E0), the four index bytes from
  the 256-symbol table, or zeros when both colours are equal.
- **82B8D010**, the alpha image (2.0 s own of 60 s in the profile, the hottest of the thread): a 16-bit width and
  height, a value width (4 or 8 bits), the three alpha tables of the build (0x834BE188, 64 / 32 / 64 symbols) and a
  32-symbol run table; runs of blocks that are zero, full, one value, or DXT5-style (two levels from a 64-entry table,
  sixteen 3-bit indices), written as A4 texels (format 1), byte-swapped DXT5 alpha blocks (format 2) or A8 texels.
  Its level tables (0x83491F10, 0x83491E10, 0x83491F70) are made once by 82B8BEA0 behind the guard byte 0x834BEA44.

The decomp read for this: `F:\Crackdown\scratch\fn-handler\f17\` (sub_82B8C1C8.c, sub_82B8D010.c, the bit reader
82B8BA00, the vector resize 82B8BA70, the tree build 82B8BC08) and the recompiled statements themselves.

## What was made

- `layer/engines/lionhead/include/any360/engines/lionhead/huffman_image.h`: `lionhead::HuffmanDxt1Image` and
  `lionhead::HuffmanAlphaImage`, the natives, on the guest memory with the build's globals
  (`lionhead::HuffmanImageBuild`). Each reads the header and the weights, builds its trees on the host (the same heap,
  the same order of pops and pushes, so the same tree, nodes, codes and heap contents as the title's; the trees of a
  call built side by side), and only then checks the call and writes: the tables (entries, nodes, the heap's contents,
  the vectors' ends, the root, the current-table word 0x83491BCC), then the image. Symbols are decoded through an 8-bit
  lookup table and a 64-bit bit buffer, the tree walked only past 8 bits. A call declines (returns false having
  written nothing: the binding then runs the title's code) when a vector would grow (the title's code would allocate),
  when a vector is not whole, when the level tables are not made yet, and when any range it writes overlaps another
  it writes or reads or leaves plain guest memory. With a `Ranges*` it only checks the call and gives back those
  ranges (the binding's verify mode and the tests use it).
- `huffman_image_reference.h`: the reference model, the recompiled code's steps on guest memory one for one.
- `layer/host/rexglue/include/any360/host/engine_natives.h`, `src/engine_natives.cpp`: the host binding for engine
  natives (below), beside `xdk_natives.h` and in a file of its own.
- Tests: `lionhead_huffman_image_tests` (title-free, native against the model), `lionhead_huffman_image_builds_tests_fable2`
  (native and model against Fable II's recompiled 82B8C1C8 and 82B8D010 through the ABI on Fable II's image) and
  `host_engine_lionhead_tests` (the binding). Streams come from the model's encoder side: no captured input exists.
- Bench: `lionhead_huffman_image_builds_tests_fable2 <image> bench [runs]`.

## Declines: the stream's bound (second pass)

What remains: a colour image still has to sit past the stream's bound, which is several times the stream for large
images with long codes (256x256 in the bench: 125 KB clear after a 24 KB stream); a colour image closer than that
goes to the title's code. Alpha images can sit right after their stream's bytes (below).

The first pass took the stream's bound as every code 255 bits long (662 KB for a 256x256 colour image). Now the trees
are built before the check, so the bound is the header plus each block at its longest with the trees' real longest
codes: colour `L62 + max(32, 2 x L122) + 4 x L256` bits a block, alpha `L32 + 7 + 8 + LA + LB + 8 x LC`, plus the
16 bytes the 64-bit buffer can read ahead. With the bench's weights (no title input was captured; the encoder's
weight shapes, a few codes long) the bound against the stream's own bytes is: colour 460 / 444 bytes (no blocks), 882 / 528 (16x16),
8,172 / 1,748 (64x64), 124,876 / 24,088 (256x256); alpha 214 / 200, 536 / 236, 6,678 / 2,132, 106,198 / 2,328
(lionhead_huffman_bench_run*.txt). The first pass's bound was 662 KB for the 256x256 colour image.

When an alpha call's bound meets another range, the native walks the blocks' symbols on the host (nothing written;
no read of the alpha decoder depends on what it writes) and checks again with the stream's exact end: an alpha image
right after its stream's bytes is taken (12 calls against Fable II's code, 12 against the model, placement
kAfterStream). The colour decoder cannot do the same: whether a block reads index symbols depends on the colours it
copies from blocks it wrote, so its stream's end is known only by decoding; a colour image inside the bound declines
(the title's code runs it).

Tests place the stream and the image side by side at every weight shape (title-free: 40 calls; against Fable II's
code: 24 calls, 64x40 images, plus the 12 alpha calls above and 24 more at the stream's exact end: the image at
the first 8-byte step after it taken and the same as the title's, 8 bytes before that declined, the exact end
checked to cover the stream's words): the image right after the bound and the stream right after the image are accepted
and compared byte for byte; the image 64 bytes inside the bound and the image from the middle of the stream on are
declined with every byte left as it was (and the title's code, run on the same memory, gives the title's result).

## Coverage (second pass)

The builds test now also runs 256x256, 256x64, 64x256, 128x32 and 36x200 images for both functions (78 colour and
156 alpha calls, formats 1, 2, 3 and 0), plus the 60 placement calls: 294 calls against Fable II's code, 991 checks,
0 failing. The bench compares the two sides' memory after each size's last timed call (0 different); it puts back
the image and the frames below r1 before each call (see "Stack leftovers").

## Registers the caller can read (second pass)

Both functions are called only from 82B8E320 (four call sites: 82B8C1C8 returning to 82B8E744, 82B8D010 returning
to 82B8E94C, 82B8E988 and 82B8EAE0); 82B8E320 is called only from 82B8F568, the streaming thread's routine, which
has no caller (a thread entry). What the two functions and everything they call on the native's paths write, from
their generated code: r0, r3-r12, cr0, cr6, ctr, lr, xer's carry; no floating-point or vector register, no xer
summary overflow. 82B8BEA0 (the level setup 82B8D010 calls first) clears the flush mode (`fpscr.disableFlushMode()`)
on every call, the ready path included, and writes f0-f13 only on the path that makes the tables (the native
declines that call: the guard 0x834BEA44 not set).

The register flow: `register_flow.py` (in this folder; `python -I register_flow.py <Fable II generated> sub_82B8E320
sub_82B8C1C8 sub_82B8D010`, its output `register_flow.txt`) walks 82B8E320's generated code from each call with every
register the calls write marked as left by them, through its labels, gotos, switches (the switches on the format,
r5 at entry and [r1 + 308] after, fixed to each format 0-12), the functions it calls and its returns into 82B8F568,
and reports every statement that reads a marked register before writing it. Findings:

- One register is read: r5, at 82B8E9B4 (`addi r11,r5,-4`, the switch on the format 4-11, trap otherwise). After a
  call, 82B8E320 reaches it through 82B8E988 (r20 + 1 < 2: the loop's second pass) -> 82B8E634 (the switch on the
  format at r1 + 308: 1 and 2 to 82B8E690, 3 to 82B8E6A8) -> 82B8E6B8 (the switch on the second entry's type,
  [r19 + 12] - 1: 3, 4, 6, 7, 8 and 9 go to 82B8E9B4). So the caller reads the r5 a decoder leaves when the call is
  in the loop's first pass (r20 = 0), the format is 1, 2 or 3, and the second entry's type is 4, 5, 7, 8, 9 or 10.
  The value is whatever the decoder's last r5 write was (data-dependent); the binding leaves such a call to the
  title's code (`LionheadHuffmanCallerReadsR5`), and any call from a return address it does not know.
- Formats 0 and 12 leave the loop at 82B8E988 (`cmpwi` 0 / 12 -> 82B8EBB8: r3 = 1, return): no read. The tool's
  output lists r5 reads for them too: it fixes switches on the format but not 82B8E988's compare chain, so it walks
  that loop on; read by hand, the path does not exist.
- Formats 4-11 reach only the call returning to 82B8EAE0, in the loop 82B8EA5C-82B8EBA4, whose every path writes r5
  (`li r5,3`, `mr r5,r16`, a byte load) before reading it: no read.
- r3: 82B8E320 sets it (1 or 0) before each return; 82B8F568 reads nothing else left by the calls.
- cr, ctr, xer, lr: written before read on every path (the tool reports none). No floating-point or vector register
  is written by the calls, so none can be read as theirs; the flush mode is the one floating-point state they change,
  and the alpha binding clears it as 82B8BEA0 does.

The binding's verify mode compares, after both sides, every byte the native writes and the non-volatile registers
(r1, r2, r13-r31, f14-f31) and the guest-owned fpscr bits.

## Binding (second pass): Any360 offers it

`any360/host/engine_natives.h` (a file of its own, beside `xdk_natives.h`; built into the settings library with
`xdk_natives.cpp`): `ANY360_ENGINE_BIND_LIONHEAD_HUFFMAN_DXT1(address, build)` and
`ANY360_ENGINE_BIND_LIONHEAD_HUFFMAN_ALPHA(address, build)` define `sub_<address>` the way `ANY360_XDK_BIND` does,
with the function's own code as the fallback. The modes follow the XDK natives' settings: `any360_xdk_natives` off
runs the title's code, `any360_xdk_skip` names `LionheadHuffmanDxt1Image` / `LionheadHuffmanAlphaImage`,
`any360_xdk_verify` runs both sides on every call (the title's code first, its result kept; the native on the same
bytes, the frame below r1 it reads put back) and compares every byte the native writes plus r1, r2, r13-r31,
f14-f31 and the guest-owned fpscr bits. A call goes to the title's code when its caller would read r5
(`LionheadHuffmanCallerReadsR5`) or is unknown, or when the native declines. The alpha binding clears the flush mode
as 82B8BEA0 does. The frame report (`rexglue.cpp`, the diagnostics-off line) adds one line a period when there were
calls: calls, calls left to the title's code (for the caller, declined by the native), and in verify mode the calls
verified and different. `host_engine_lionhead_tests`: the native path (every byte against the model, the flush mode
cleared), the r5 case (title's code, its r5 kept), the cases the r5 rule lets through (another entry type, format 0,
the second pass), an unknown return address, the overlap decline, verify mode (0 different for the model, 1 for a
stand-in that writes one byte wrong, its byte kept), the report's counts: 33 checks, 0 failing.

The Fable II port's lines (for the Ports handler; the port is not edited here):

```
#include "any360/host/engine_natives.h"
constexpr any360::host::rexglue::engines::LionheadHuffmanBuild kHuffman{
    {0x83491BCC,   // heap_table: the heap's current table
     0x834BEA44,   // levels_ready: 82B8BEA0's guard
     0x83491F10,   // alpha_levels (64 B)
     0x83491E10,   // nibble_levels (256 B)
     0x83491F70,   // small_levels (16 B)
     0x834BE188,   // alpha_tables (three 36-byte tables)
     0x83316898,   // block_kinds (62 x 12 B)
     0x833162E0},  // colour_deltas (122 x 12 B)
    {0x82B8E744, 0x82B8E94C, 0x82B8E988, 0x82B8EAE0},  // 82B8E320's return addresses
    308,                                                // the format at 82B8E320's r1 + 308
    0x3D8};                                             // entry types 4, 5, 7, 8, 9, 10 (bit t: type t + 1)
ANY360_ENGINE_BIND_LIONHEAD_HUFFMAN_DXT1(82B8C1C8, kHuffman)
ANY360_ENGINE_BIND_LIONHEAD_HUFFMAN_ALPHA(82B8D010, kHuffman)
```

Then the in-game check (verify mode, 0 different, and the report's decline counts) and the in-game measure.

## Stack leftovers (open)

The engine's tree builder copies three bytes of a local node and its second-child word, never written before the
first node, into every leaf (pad bytes and the leaf's second child): the title reads leftover stack. The natives read
the same slots, so one call against the title's code is exact (every test). But the natives do not leave below r1
what the title's code leaves there (its builder's last node; the saves of the push, pop and codes functions under
it), so in native mode the next call's leaves can get other pad bytes and second-child words than the title's code
would have written. The bench met it (8 of 8 sizes different on those bytes when the frames were not put back); the
tests and verify mode do not (they start each side from the same frames). No code reads those bytes: the node
vectors are read only by the four decoders that build them (82B8C1C8, 82B8C900, 82B8D010, 82B8DFA0 are the only
callers of the builder 82B8BC08, which rewrites every node first), the decode walk stops at a leaf's flag and the
codes recursion reads a leaf's first child only. Exact leftovers would mean writing the title's frames' last state
for the slots each decoder reads (both decoders' slots, after either one); not done.

## Speed (second pass)

Each idea timed alone in the variants bench (lionhead_huffman_variants.cpp: copies of the header, title-free calls,
native only, checked against the model first; lionhead_huffman_variants_run1.txt, _run2.txt), kept only when it won:

| Idea | Result | Kept |
|---|---|---|
| 64-bit bit buffer (no bit-by-bit walk at word ends) | colour 256x256 145.9 -> 63.8 us, alpha 92.9 -> 57.7 us | yes |
| {weight, node} heap keys (no indirect weight loads) | colour 0x0 17.5 -> 13.9 us | yes |
| trees built side by side | alpha 0x0 5.8 -> 4.7 us, colour within noise | yes |
| 10-bit lookup for the 256-symbol table | within noise (colour 256x256 64.9 vs 63.8 us; alpha, which does not use it, moved 4%) | no (8 bits) |
| branchless heap pop | within noise (colour 0x0 13.0 vs 13.2 us) | no |
| word stores (bswap) for entries, nodes, blocks | not timed alone: the same bytes in fewer statements | yes |
| two symbols a lookup | not tried: at the bench's weights most 256-table codes are 7-9 bits, so an 8- or 10-bit window rarely holds two; it would shorten the decode chain (LIMITS.md) | no |
| tables filled straight from code lengths | not tried: the codes and lookups take about 2 us of a 13 us call, the heap replay about 9 us; the heap's order is written to guest memory, so the heap stays | no |

Where a 16x16 colour call goes (stage counters, ticks): header and weights 1.5k, tree builds 52k (of which, after
the kept ideas, heaps 39-40k, codes 3.4k, lookups 4.8k), bound and checks 1.1k, stores 5.6k, the 16 blocks 1.9k.
The heaps are most of a small call: 255 + 121 + 61 merges replayed in the engine's order.

## Results on an exclusive lane (cores 8-11, nothing else timed or built)

`lionhead_huffman_bench_lane_run1.txt` and `_run2.txt`, 17 checks and 0 failing in each. Run 1, ns a call, 0 B and 0
allocations a call for the native; run 2 is within 4%.

| Function | Original | Any360 | Speed |
|---|---:|---:|---:|
| HuffmanDxt1Image 0x0 | 101,400 | 13,100 | 7.74x |
| HuffmanAlphaImage 0x0 | 37,300 | 4,800 | 7.77x |
| HuffmanDxt1Image 16x16 | 103,000 | 13,300 | 7.74x |
| HuffmanAlphaImage 16x16 | 38,700 | 5,000 | 7.74x |
| HuffmanDxt1Image 64x64 | 145,500 | 16,400 | 8.87x |
| HuffmanAlphaImage 64x64 | 121,400 | 10,300 | 11.79x |
| HuffmanDxt1Image 256x256 | 973,100 | 74,900 | 12.99x |
| HuffmanAlphaImage 256x256 | 174,400 | 18,000 | 9.69x |

Not measured in game yet, and not verified in game (`--any360_xdk_verify`).

## Results on lot C (run 2; cores 4-7 shared with other CPU work)

Tests: `lionhead_huffman_image_tests` 452 calls against the model, codes up to 255 bits, 991 checks, 0 failing;
`lionhead_huffman_image_builds_tests_fable2` 294 calls against Fable II's code, 991 checks, 0 failing;
`host_engine_lionhead_tests` 33 checks, 0 failing; the bench 17 checks (each size's result the same as the title's),
0 failing.

| Function | Original (ns) | Any360 (ns) | Bytes | Allocations | Speed | Estimate (ns) | Any360 / estimate |
|---|---:|---:|---:|---:|---:|---:|---:|
| Lionhead HuffmanDxt1Image 0x0 | 100,700 | 13,200 | 0 | 0 | 7.63x | 2,727 | 4.8x |
| Lionhead HuffmanAlphaImage 0x0 | 36,800 | 4,800 | 0 | 0 | 7.67x | 439 | 10.9x |
| Lionhead HuffmanDxt1Image 16x16 | 102,300 | 13,400 | 0 | 0 | 7.63x | 2,859 | 4.7x |
| Lionhead HuffmanAlphaImage 16x16 | 38,500 | 5,000 | 0 | 0 | 7.70x | 501 | 10.0x |
| Lionhead HuffmanDxt1Image 64x64 | 144,100 | 16,600 | 0 | 0 | 8.68x | 4,263 | 3.9x |
| Lionhead HuffmanAlphaImage 64x64 | 123,700 | 10,400 | 0 | 0 | 11.89x | 2,965 | 3.5x |
| Lionhead HuffmanDxt1Image 256x256 | 960,200 | 74,100 | 0 | 0 | 12.96x | 28,908 | 2.6x |
| Lionhead HuffmanAlphaImage 256x256 | 177,100 | 17,900 | 0 | 0 | 9.89x | 3,610 | 5.0x |

Run 1 gave the same figures within 3%; first pass, for
comparison: 18.5 us (colour 16x16), 7.6 us (alpha 16x16), 148.1 us (colour 256x256).

Limit (LIMITS.md): an estimate, not a proof. A floor for a faithful serial replay with one symbol a lookup (the
longest tree build's summed heap levels plus every symbol decoded, one dependent load each, 1.0 ns here) is 33-84x
under the original, and the native is 2.6-10.9x above it: a gap, every row open. 100x is not shown out of reach:
pops can overlap (counted as 3 steps a merge, the first pass's ceilings for the 16x16 images were 117x and 159x), a
two-symbol lookup would shorten the decode chain, and the guest reads and writes are left out of the count. Most of
the gap on small calls is the heap replay (about 9 us of a colour call's 13 us, against 2.7 us of estimate): the
engine's exact heap order is kept, since the heap's contents, the nodes and their order are written to guest
memory.

## Database

The minimal engine schema: a seed record in `db/xdk_seed.json` like a library function, `"library": "Lionhead"` and
one more field, `"engine": {"name": "lionhead", "version": "2008"}` (the engine and its build, never the title),
the title addresses under `titles`, the bench rows under `perf`; the name in `layer/sys/native.json`'s list.
`tools/build_db.py` passes `engine` through to `db/xdk.json`.

Any360 base: d8030b87, branch lionhead-huffman-f17.

## Declines in game

Fable II declines 5 to 10 colour-decoder calls a launch, all in the first streaming burst (about 20 s in) and none
later: the first call on each new set of tables, whose entry vectors the setup (82B8BA70) still has to grow through
the allocator (82B8FCA8). The native leaves that call to the title's code, which grows them; expected, no fault.
