# The one-shot XMemDecompress: the bound

The work is LZX decoding. The native adds only the chunk walk and a pooled decoder, so its bound is Any360's LZX
decoder alone over the same chunks, the basis of XMemDecompressStream (2026-12-23-xmem-decompress-stream/LIMITS.md,
where that decoder's own limit is argued). Means of the two runs of this folder; a native faster than the decoder
alone is the spread between runs.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---|---|---|
| XMemDecompress (fable2, text, 200000 bytes) | through the ABI | 217740.0 | 215695.0 | the LZX decode itself: Any360's decoder alone over the same chunks, no context, no chunk walk |
| XMemDecompress (fable2, code, 150000 bytes) | through the ABI | 449541.0 | 426107.5 | the LZX decode itself: Any360's decoder alone over the same chunks, no context, no chunk walk |
| XMemDecompress (fable2, repeats, 300000 bytes) | through the ABI | 177688.5 | 172746.0 | the LZX decode itself: Any360's decoder alone over the same chunks, no context, no chunk walk |
| XMemDecompress (fable2, texture blocks, 131849 bytes) | through the ABI | 446766.0 | 456547.0 | the LZX decode itself: Any360's decoder alone over the same chunks, no context, no chunk walk |
| XMemDecompress (fable2, random, 70000 bytes) | through the ABI | 21941.5 | 24971.0 | the LZX decode itself: Any360's decoder alone over the same chunks, no context, no chunk walk |
| XMemDecompress (fable2, one frame, 32768 bytes) | through the ABI | 27940.0 | 25313.0 | the LZX decode itself: Any360's decoder alone over the same chunks, no context, no chunk walk |
| XMemDecompress (fable2, two frames, 65536 bytes) | through the ABI | 165077.5 | 167643.0 | the LZX decode itself: Any360's decoder alone over the same chunks, no context, no chunk walk |
| XMemDecompress (fable2, small, 1000 bytes) | through the ABI | 4200.0 | 4081.0 | the LZX decode itself: Any360's decoder alone over the same chunks, no context, no chunk walk |
