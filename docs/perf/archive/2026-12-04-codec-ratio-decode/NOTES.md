# 2026-12-04: compression ratio against decode speed, LZX and Zstandard, for ahead-of-time asset packs

The question: which format compresses the most for the least decompression work, given that compression happens once,
ahead of time, and may cost anything.

## How it was measured

`bench_codecs.cpp`, built by `build.ps1` against Any360's own LZX decoder (any360_sys, the decoder LDIDecompress
uses) and Zstandard 1.5.6, compiled with clang -O3 and its assembly off.

- **Units.** 256 KB, what a title streams at a time; the bench's 8888 textures are whole 1 MB textures.
- **LZX.** Compressed by cabinet.dll at 2^15 and 2^17 windows.
- **Zstandard.** Compressed at levels -5 to 22.
- **Decoding.** Single thread, pinned to processor 2 (lane A) at high priority, with the lane lock held. Median of 7
  passes, 2 runs (result-1.txt, result-2.txt).
- **Data.**
  - The bench stream pack's DXT5 textures (synthetic: hashed indices, close to incompressible) and its 8888 textures
    (console layout).
  - Crackdown's French font, Crackdown_Font.dds (10.9 MB, a real texture).
  - 8 MB of x64 code.
  - 1.7 MB of text: the repository's documentation.

LZ4 1.10.0 (its official source, downloaded with the owner's agreement) was added after: lz4-result-1.txt and lz4-result-2.txt hold the full runs, with every codec again.

## Results (the median of the 2 runs)

| data | LZX 2^17: ratio, decode | zstd 19: ratio, decode | zstd 9 | zstd 1 | zstd -5 |
|---|---|---|---|---|---|
| font DDS (real texture) | 11.98, 616 MB/s | 11.94, 4168 MB/s (6.8x) | 11.30, 4577 MB/s | 9.76, 4078 MB/s | 7.01, 4864 MB/s |
| x64 code | 4.17, 445 MB/s | 4.20, 1488 MB/s (3.3x) | 3.96, 1720 MB/s | 3.31, 1660 MB/s | 2.44, 2146 MB/s |
| text | 4.24, 570 MB/s | 4.34, 1571 MB/s (2.8x) | 4.09, 1713 MB/s | 3.50, 1810 MB/s | 2.45, 2186 MB/s |
| bench 8888 textures | 5.26, 484 MB/s | 4.40, 964 MB/s (2.0x) | 3.98, 1078 MB/s | 3.24, 1114 MB/s | 2.58, 1276 MB/s |
| bench DXT5 (synthetic) | 1.21, 271 MB/s | 1.18, 1814 MB/s (6.7x) | 1.17, 2242 MB/s | 1.02, 2250 MB/s | 1.00 (stored) |

In time a 256 KB unit, LZX 2^17 against zstd 19:

| data | LZX 2^17 | zstd 19 |
|---|---:|---:|
| font | 0.43 ms | 0.06 ms |
| code | 0.59 ms | 0.18 ms |
| text | 0.46 ms | 0.17 ms |
| 8888 textures | 0.54 ms | 0.27 ms |
| DXT5 | 0.97 ms | 0.14 ms |

## Reading

- **zstd 19 against LZX.** Its ratio matches LZX's within about 2% on the real texture, the code and the text, and it
  decodes 2.8-6.8 times faster. The one exception is the bench's console-layout 8888 textures: LZX packs them 20%
  tighter (5.26 against 4.40), and zstd still decodes twice as fast.
- **Levels 19 and 22** give the same ratio on 256 KB units. 22 buys nothing at this size.
- **Decode speed hardly depends on the level.** zstd 9 decodes as fast as zstd 1 and packs much tighter. With
  compression done ahead of time, the high levels' ratio is free at runtime.
- **The DXT5 blocks** compress little with either, as real BCn data does. Storing them raw or at a low level costs
  little ratio.

## LZ4 (lz4-result-*.txt, the median of 2 runs)

| data | LZX 2^17 | zstd 19 | zstd 9 | lz4hc 12 | lz4 |
|---|---|---|---|---|---|
| font DDS | 11.98, 620 MB/s | 11.94, 4204 MB/s | 11.30, 4492 MB/s | 9.43, 13230 MB/s | 7.15, 11494 MB/s |
| x64 code | 4.17, 442 MB/s | 4.20, 1464 MB/s | 3.96, 1694 MB/s | 3.28, 5278 MB/s | 2.48, 5220 MB/s |
| text | 4.24, 578 MB/s | 4.34, 1464 MB/s | 4.09, 1657 MB/s | 3.27, 6082 MB/s | 2.41, 6280 MB/s |
| bench 8888 | 5.26, 484 MB/s | 4.40, 1023 MB/s | 3.98, 1123 MB/s | 2.67, 4714 MB/s | 2.21, 4837 MB/s |
| bench DXT5 | 1.21, 274 MB/s | 1.18, 1740 MB/s | 1.17, 2132 MB/s | 1.11, 6586 MB/s | 1.04, 6657 MB/s |

LZ4-HC 12 decodes 3-4 times faster than zstd 19, in 0.02-0.06 ms a 256 KB unit. It packs 20-40% less tightly: on the
real texture, the code and the text its ratio is 9.43 / 3.28 / 3.27, against zstd 19's 11.94 / 4.20 / 4.34. As
with zstd, its high levels cost nothing at decode: LZ4-HC 12 decodes as fast as plain LZ4 and packs 20-30% tighter.

**Which one.** The effective rate is about min(read rate x ratio, decode rate).
- **Slow storage** (a microSD card, about 100 MB/s): zstd 19 delivers 400-1200 MB/s, LZ4-HC 300-940 MB/s, so zstd
  wins.
- **NVMe** (2-3 GB/s): both decode faster than they are fed. zstd 19 still delivers more per byte read, while LZ4-HC
  takes a quarter of the CPU.
- **On a CPU-bound handheld,** LZ4-HC trades 20-40% more storage and reads for about 0.1 ms a 256 KB unit less than
  zstd 19.

## For an AOT pack format

zstd at level 19, on units of a few hundred KB (with a dictionary for small assets), is the balance asked for: about
the ratio of the titles' LZX, at a third to a seventh of its decode time. In the bench's stream scene, its 256 KB LZX
texture took 0.40-0.48 ms a frame on the main thread; with zstd 19 that would be about 0.1-0.15 ms.
