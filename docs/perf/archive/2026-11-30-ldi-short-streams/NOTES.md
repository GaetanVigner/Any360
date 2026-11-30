# LZX in the stream scene: why 175 MB/s, and the bit reader's refill (2026-11-30)

The stream baseline's second cost (`../2026-11-30-bench-stream-baseline/`): `LDIDecompress` took 0.37 ms for a 64 KB
texture (about 175 MB/s) into unwatched memory, against the 380-400 MB/s `sys_step12_bench` measured on 1 MiB streams
(`../2026-11-19-sys-step12-misc/`).

## What the code says (no timing pass: the owner paused benchmark runs)

- A new stream's setup is already small. `LzxDecoder::Reset` clears only the trees' code lengths the last stream wrote
  (`main_dirty_`, `length_dirty_`), keeps the window (never cleared; matches never reach before the stream's start), and
  allocates nothing; `Init` reallocates the window only when a larger one is asked. The context registry keeps its
  entries and decoders. A block header builds the main and length trees (two 4096-entry lookup tables filled, the
  pretree three times): a few microseconds a 32 KB frame.
- The 1 MiB figure is of other data: text and x86-like code (long matches: few symbols a byte) and random bytes
  (uncompressed blocks: a memcpy). The stream scene's DXT5 textures are mostly literals (64 KB compress to about 36 KB):
  one Huffman symbol a byte. So the gap is more likely the kind of data than the stream's length; the micro-benchmark
  below separates the two once timing passes are allowed.
- On literal-heavy data the decoder's per-symbol cost is the bit reader: `Reader::Fill` added one 16-bit word at a time
  with a bounds check each, three or four times every refill (a refill every few symbols).

## The change

- `Reader::Fill`: when eight bytes of the chunk are left, the next four words are loaded at once and as many added to
  the buffer as fit (three, four on an empty buffer); near the chunk's end, the word-by-word path as before. Same bits,
  same order: output byte-identical.

## Tests (sys_ldi_tests, against cabinet.dll's encoder)

- New data: texture blocks (DXT5-like: smooth endpoints, random indices), 64 KB and 400 KB, every window from 2^15 to
  2^21.
- New: sixteen 64 KB texture streams on one decoder with a reset before each; a reset in the middle of a stream (its
  first chunk decoded) before another stream, then the first stream again whole.
- 94 streams decoded byte for byte (66 with the E8 translation), every hand-built and context test passing; ctest
  without the bench (39 tests) passes on 0x3F00.

## Not measured yet

`sys_ldi_tests --bench` (written, not run): MB/s (median of 7 passes) and host allocations a stream by kind (text, code,
texture blocks, random), stream size (64 KB, 256 KB, 1 MiB) and window (2^15, 2^17), a reset before each stream. To run
before and after this change once benchmark runs resume, with the stream scene's A/B.
