# 2026-12-23: XMemDecompressStream native (GTA IV's 829A4418)

The XDK's XMemDecompressStream, which GTA IV runs for all its resources, on Any360's LZX decoder: `any360::sys::
XMemStream` (layer/sys/include/any360/sys/xmem_stream.h), one per guest context in `XMemDecompressStreams()`, bound
through the host handlers `XMemCreateDecompressionContext`, `XMemResetDecompressionContext`,
`XMemDestroyDecompressionContext` and `XMemDecompressStream` (layer/host/rexglue/src/xdk_natives.cpp).

## What the title's code does (read instruction by instruction)

- 829A4418 checks the context's codec word (+4) is 1, else returns 0x80004005; then 829B01E0 maps the stream layer's
  result: 0 -> 0, 1 -> 0x8007000E, 6 -> 0x81DE2001, anything else -> 0x80004005. The stream layer (829B09E0) always
  returns 0 and ignores its chunk decoder's result, so every path past the codec check returns 0: the end of the
  data, a small output and bad data show only in the two sizes written back. (The queue's note had the map's codes
  the other way round.)
- 829B09E0: output pending from the last call's chunk goes first (none read meanwhile); a call with no input and a
  stash of at most one byte ends there; a chunk is decoded only once whole (an incomplete one is stashed, its header
  included, and counted as read); a chunk whose frame fits the room left is decoded into the destination, else into
  the context's 32 KiB frame, what fits given and the rest kept. State at ctx+20+12264..12280 (pending buffer,
  offset, count, stash buffer of 32768 + 6149 bytes, stash count).
- The decoder (829B0ED0 -> 829B15B8) reads 16-bit words through a 32-bit buffer; after an uncompressed block it
  stores the input pointer right after the block's bytes (829B1998) and reads the next block's bits from there
  (829B1828): **no padding byte after an uncompressed block of odd length**, where CAB writes and skips one. The
  first lockstep runs differed exactly there (a cabinet.dll stream whose odd block the title then misread);
  LzxDecoder gained `set_odd_block_padding(false)` for XMem streams (CAB stays the default), and the tests' streams
  have cabinet.dll's padding bytes taken out (`xmem_stream_data.h`: at the end of each literal run, a byte the CAB
  decoder ignores whichever bit is flipped).
- Create 829A4490 (codec r3, params r4, flags r5, &context r6): the size from 829B0178 -> 829B0D98, memory from
  XMemAlloc (8218BF20, attributes 0x24830000; failure 0x8007000E), 829B0130 lays out magic 0x76C3F251, codec, flags
  | 0x40000000, the window at +24 (params default {0, 0x20000, 0x80000}; GTA IV's 82801028 passes codec 1, flags 1,
  those params). Reset 829A43F0 -> 829B0180 -> 829B0960 (the same codec check and map; GTA IV's 82801070 resets before
  each resource). Destroy 829A4440: 8272BFE8 for codec 1, the memory freed through 8218C018 when flag 0x40000000 is
  set.
- MmQueryAddressProtect (import 82A027FC, ordinal 196) sets a flag (ctx+20+12260, protect & 0x600) that makes the
  frame's finish (829B2B00) go through scratch and XMemCpy: the same bytes either way (both protections tested).

## The native

- State per context, host side: the title's create, reset and destroy run first (the guest context stays the title's,
  as its own code made it), then the registry makes, restarts or forgets the host stream (`XMemStreams`: a mutex held
  only to find, add or forget; forgotten streams kept for reuse). A context whose window LzxDecoder does not cover
  (not a power of two in 2^15..2^21) gets no stream and runs the title's code.
- Never declines mid-stream: a stream's first call on memory that is not plain hands the whole stream to the title's
  code (until the next reset); a later such call fails (0x80004005, both sizes 0) rather than mixing two decoders'
  state.
- Corrupt data: a chunk the decoder fails (or a frame over 32 KiB) gives no output, is read whole and resets the
  decoder. The title's code then keeps its decoder's state and, when the chunk went to its own frame, gives that
  frame's stale bytes with a pending count below zero: nothing a title can rely on, not reproduced. The sizes agree
  with the title's on the corrupt chunk tested, which goes straight to the destination (`xdk_xmem_stream_builds_tests`
  CorruptTests, room 0x10000); one that goes through the frame differs in the bytes written, and the verify mode
  would count it different (only corrupt data takes that path).
- Matches reach back into the stream's own window, never into the destination; nothing is allocated by a call.
- Native mode only with `--any360_xdk_unchecked=true`; the verify mode decodes into a thread-local scratch, runs the
  title's code and compares r3, both sizes and every destination byte.

## Tests

- `sys_xmem_stream_tests`: hand-built streams (every input cut, output blocks of 1-600 bytes and around the frame,
  a byte a call), odd uncompressed blocks without padding, corrupt chunks (bad block type, frames 0 and 0x9000, random
  junk inside bounds), the registry (no allocation on reuse), cabinet.dll streams cut at every position near the
  chunk headers and at every position of the small ones, two contexts interleaved and on two threads, resets.
- `xdk_xmem_stream_builds_tests_gta4`: GTA IV's own create / reset / decompress code (`tools/ppc_model.py` at build
  time) against the native in lockstep through the PowerPC ABI, every r3, size and destination byte: cuts, both
  protections, two contexts interleaved and threaded, resets between streams, a corrupt chunk: 2,157 checks, 0
  different (the suite's run: cuts within 8 bytes of every chunk header and every cut of the small streams). Run
  once with `every`, every cut of every stream into two calls with random output blocks: 706,799 checks, 0 different,
  6 min 25 s (xdk_xmem_stream_every_cut.txt).
- `host_xdk_xmem_tests`: the four handlers (creates kept and refused, native mode cut anywhere, the codec check,
  memory that is not plain at the first call and later, verify mode with three wrong variants, destroy), the title's
  stand-ins leaving r4-r12 clobbered (the handlers read their arguments before the title's code): 256,515 checks.
- GTA IV's caller (828010C0) passes as the room what is left of its destination buffer (16(r31), less the bytes
  written after each call), so the plain-memory check on dest + room covers only the real buffer.

## Measured

Lane A (Invoke-WithMachineLock -Lot G), 3 runs, 32 KiB reads into one destination, a reset before each stream, the
median of 7 passes a run, the median of the 3 runs here (xdk_xmem_stream_run*.txt). Title = GTA IV's recompiled code
through the PowerPC ABI; host = cabinet.dll's FDI on the same data as a cabinet.

| data | bytes | title (ns) | native (ns) | speed | host FDI (ns) | native vs host | MB/s title / native / host |
|---|---:|---:|---:|---:|---:|---:|---|
| text | 200,000 | 721,375 | 213,350 | 3.38x | 324,915 | 1.52x | 277 / 937 / 616 |
| code | 150,000 | 1,251,893 | 420,678 | 2.98x | 468,570 | 1.11x | 120 / 357 / 320 |
| repeats | 300,000 | 484,600 | 124,077 | 3.91x | 231,500 | 1.87x | 619 / 2418 / 1296 |
| texture blocks | 131,849 | 1,195,697 | 433,242 | 2.76x | 549,177 | 1.27x | 110 / 304 / 240 |
| random | 70,000 | 126,047 | 23,264 | 5.42x | 66,053 | 2.84x | 555 / 3009 / 1060 |
| one frame | 32,768 | 117,473 | 25,441 | 4.62x | 53,444 | 2.10x | 279 / 1288 / 613 |
| small | 1,000 | 14,186 | 3,805 | 3.73x | 5,684 | 1.49x | 70 / 263 / 176 |

Host memory a stream: 0 bytes, 0 allocations (the first run's fractional counts were the bench's own timing vector
growing inside the measured window; reserved since).

The bench's native side calls `XMemStream::Decompress` directly; only the title's side goes through the PowerPC ABI
(the host handler adds the two size words read and written back, a few nanoseconds a call).

The stream against the decoder alone (sys_xmem_stream_run*.txt, medians of the 3 runs): 0.90-1.05x on every kind
of data, so the native is at the LZX decoder's own rate; 100x is out of reach, the bound and its basis in LIMITS.md.

LDIDecompress before and after the padding switch (ldi-before-*.txt, ldi-after-*.txt, sys_ldi_tests --bench, the
binary before the change kept and run alternately under the same lock, 8 runs each, medians): geomean 1.021 over the
24 rows, rows 0.955-1.104 (random 64 KiB at 2^17, the uncompressed path the switch sits on, read 0.69 in the first 3
runs and 0.955 over 8: the runs' spread).

## Fable II

Fable II's 82CBD490 -> 82CC8AE0 -> 82CCA920 -> 82CCAF80 -> 82CCD388 is the same decoder core but the one-shot
XMemDecompress (the source size by value, no pending output, no stash), not XMemDecompressStream: a separate
function in the database (`XMemDecompress`, fable2 0x82CBD490), not native yet. Its callers: 823971C8 <- 82310D70 <-
822C5390.

## Bindings

The GTA IV port binds the group with `ANY360_XDK_BIND(829A4490, XMemCreateDecompressionContext)`,
`ANY360_XDK_BIND(829A43F0, XMemResetDecompressionContext)`, `ANY360_XDK_BIND(829A4440,
XMemDestroyDecompressionContext)` and `ANY360_XDK_BIND(829A4418, XMemDecompressStream)` (the whole group: the
decompress handler finds its stream only through the create binding). The in-game check (verify mode, 0 different)
and measure are the Ports handler's.

## Share of GTA IV's load time

Not known yet: no profile of GTA IV's loading exists (no game run in this step, none archived before that names
829A4418 or its decoder 829B15B8). The bound function measures it in the Ports handler's run: with
`--any360_xdk_bench=true` the handler times the title's code and the native on each call, by input size, and the
report comes at the 200,000th timed call and every 2,000,000 after (a count shared with the other bound natives);
against the load's wall time (to its first frame after a load screen) that gives the share, and the native's saving
at 2.76-5.42x the title's code on these streams.
