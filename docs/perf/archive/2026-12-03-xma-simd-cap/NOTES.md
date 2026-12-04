# 2026-12-03: FFmpeg's instruction sets on the XMA path capped at SSE4.2 by default

## Change (branch sys-xma-simd-cap)

`ANY360_XMA_SIMD` chooses which instruction sets FFmpeg's XMA path may use. It is set before any codec opens:

- `sse`, the default: up to SSE4.2. The flags in `XmaFrameDecoder::kWideSimdFlags` (AVX, AVXSLOW, XOP, FMA4, AVX2,
  FMA3, AVX-512) are left out.
- `full`: everything the processor has, the previous behaviour.
- `c`: FFmpeg's C versions, the same as `ANY360_XMA_NO_SIMD=1`.

The bench takes `--xma-simd c|sse|full`. The setting matters only in builds with FFmpeg's x86 assembly (NASM found).
The titles' builds have it; the bench's and the suite's builds without NASM decode in C either way.

xma_tests checks that, by default, no wide flag is left: the asm build gives 0xE13DB, against 0x1FD3DB with `full`.
The decode is bit-exact in every mode (the xma scene's audio hash, xma_tests).

## Why

2026-12-03-xma-callback-split measured the asm build against the C build. The asm build decoded faster, but lane A
lost about 10% FPS and, at 1440p, its 1% low.

## A/B: C build / asm full / asm SSE

5 alternating runs a variant. FPS, then 1% low, then the kicks (the decode, in ms a frame of audio, xma only).

| scene, profile, resolution | C | asm full | asm SSE |
|---|---|---|---|
| xma, small, 720p | 274.8, 173.9, 0.210 | 281.9, 191.0, 0.170 | 276.7, 183.9, 0.189 |
| xma, lane A, 720p | 745.7, 569.4, 0.111 | 722.1, 551.3, 0.093 | 730.7, 567.9, 0.096 |
| xma, small, 1440p | 157.4, 120.5, 0.191 | 158.7, 122.2, 0.148 | 158.7, 124.9, 0.148 |
| xma, lane A, 1440p | 626.5, 419.1, 0.182 | 686.9, 435.4, 0.170 | 669.7, 408.8, 0.191 |
| city, small, 720p (no XMA decode) | 276.4, 193.8 | 284.7, 197.8 | 284.2, 196.9 |
| city, lane A, 720p (no XMA decode) | 700.7, 516.2 | 670.1, 410.7 | 661.8, 451.2 |
| city, small, 1440p (no XMA decode) | 157.6, 123.3 | 158.4, 122.8 | 157.9, 125.6 |
| city, lane A, 1440p (no XMA decode) | 737.2, 508.5 | 761.2, 523.6 | 741.2, 538.1 |

**Rank tests against C.** No low is proven different in any set (|z| up to 1.57). On city small at 720p, both asm
builds have a higher FPS (z 1.46-2.19) and the full build's 1% low is higher (z 2.19).

**SSE against C.**
- 1% low: equal or higher in 6 of 8 sets. It is lower in two lane A sets, xma at 1440p (-2.5%) and city at 720p, and
  neither is proven.
- Decode: faster in three of the four xma sets. Lane A at 1440p is the exception, within noise.

**Lane A is noisy.** City decodes no XMA, yet its lane A sets move as much between builds (1% low 516 / 411 / 451 at
720p) as the xma sets do. The asm build's lane A drop on 2026-12-03 (c100b40) was therefore not the decode's AVX:
it is the lane's spread between launches.

## Decision

SSE is the default, behind `ANY360_XMA_SIMD`: no proven low lost against the C build, and a decode 10-23% faster
where it shows. The cost is giving up AVX's last few percent. It stays on its branch for the in-game check, because
the titles ship with the asm build.
