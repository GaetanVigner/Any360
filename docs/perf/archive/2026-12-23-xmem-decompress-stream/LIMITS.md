# XMemDecompressStream: the bound

The stream's work is LZX decoding: a bit-serial Huffman decoder whose every symbol depends on the bits the last one
consumed. The native stream adds only the chunk framing, the stash of a chunk cut across calls and the copy of a
frame cut across output blocks, so its bound is Any360's LZX decoder alone on the same chunks (LzxDecoder in its
XMem mode, one 32 KiB frame buffer reused). Both columns come from one bench, `sys_xmem_stream_tests --bench`
(sys_xmem_stream_run*.txt, the median of 3 locked runs): "Any360" is the stream in 32 KiB reads into one destination,
"Bound" the decoder alone. That decoder is at its own limit: 1.00-1.04x cabinet.dll's FDI on text and code
(2026-11-19-sys-step12-misc), its two optimizations measured and rejected (the four-word refill, 0.72-0.79x on
texture blocks, 2026-12-01-stack-ab; two literals a lookup, 0.69-1.04x, 2026-12-03-lzx-literal-pairs).

The stream runs at the decoder alone's rate: 0.90-1.05x of it, within the runs' spread (a stream faster than the
decoder alone is noise: it does the decoder's work and more). 100x the title's code is out of reach: 100x the title's
555 MB/s on random data would be 55 GB/s, beyond the host's memory bandwidth, and on text 27.7 GB/s for a decoder
whose best on text is under 1 GB/s.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---|---|---|
| XMemDecompressStream (gta4, text, 200000 bytes) | through the ABI | 206761 | 208898 | the LZX decoder alone: stream 967.3 MB/s, decoder 957.4 MB/s |
| XMemDecompressStream (gta4, code, 150000 bytes) | through the ABI | 435793 | 457317 | the LZX decoder alone: stream 344.2 MB/s, decoder 328.0 MB/s |
| XMemDecompressStream (gta4, repeats, 300000 bytes) | through the ABI | 132077 | 138825 | the LZX decoder alone: stream 2271.4 MB/s, decoder 2161.0 MB/s |
| XMemDecompressStream (gta4, texture blocks, 131849 bytes) | through the ABI | 439937 | 444985 | the LZX decoder alone: stream 299.7 MB/s, decoder 296.3 MB/s |
| XMemDecompressStream (gta4, random, 70000 bytes) | through the ABI | 25638 | 24746 | the LZX decoder alone: stream 2730.3 MB/s, decoder 2828.7 MB/s |
| XMemDecompressStream (gta4, one frame, 32768 bytes) | through the ABI | 31273 | 28007 | the LZX decoder alone: stream 1047.8 MB/s, decoder 1170.0 MB/s |
| XMemDecompressStream (gta4, small, 1000 bytes) | through the ABI | 3899 | 4034 | the LZX decoder alone: stream 256.5 MB/s, decoder 247.9 MB/s |

The rows are named as the PowerPC ABI bench names them (xdk_xmem_stream_run*.txt); in that bench only the title's
side goes through the ABI, the native side calls `XMemStream::Decompress` directly (the host handler's own cost, the
two size words read and written back, is a few nanoseconds a call against tens of microseconds a stream).
