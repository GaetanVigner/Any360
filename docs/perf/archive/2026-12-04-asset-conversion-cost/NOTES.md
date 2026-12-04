# opt2: what converting console-format assets costs at runtime (bench-waits session, 2026-12-04)

Bench at main 1ceb8d3 + the new `--preconverted` option (branch bench-preconverted). 1440p (`--scale 2`), 6000
frames, uncapped. 5 alternating runs a variant, lane lock held. Medians of the runs' figures.

## 1. Texture conversion: on the CPU, not in a GPU shader

Any360's renderer has no texture-load shader. The untiling and the endian swap happen on the CPU, in
TextureCache::LoadLevel (SSE word shuffles), and their time is the "textures" part of the bench's draws line. The GPU
only copies the converted texels from a staging buffer into the image: the "texture copies" GPU ms.

| scene, profile | uploads a frame | MB a frame | CPU "textures", normal | CPU "textures", preconverted | GPU texture copies |
|---|---:|---:|---:|---:|---:|
| city, small 0x3 | 1.02 | about 1 | 0.187 ms | 0.131 ms | 0.017 ms |
| city, lane A 0xFF | 1.02 | about 1 | 0.133 ms | 0.104 ms | 0.013 ms |
| stream, small | 2.00 | about 1.25 | 0.235 ms | 0.156 ms | 0.020 ms |
| stream, lane A | 2.00 | about 1.25 | 0.191 ms | 0.140 ms | 0.019 ms |

The MB a frame are a 512x512 8888 texture (1 MB) plus, in stream, a 512x512 DXT5 (256 KB).

- **Conversion share.** The untile and swap themselves are the difference between the two CPU columns: 0.03-0.08 ms
  a frame. The rest of "textures" is the content hash, the copy into staging and the bookkeeping, which a
  preconverted asset still pays.
- **Initial load.** The bench has no load screen, so there is nothing to sum. Its textures are made by the title at
  setup and the stream pack is built once and reused, so the conversion happens frame by frame as textures change.
  A title's level load would pay the same, about 0.05-0.2 ms a texture of 1 MB, once a texture.

## 2. LZX and NtReadFile (stream scene)

The LZX decompression runs on the title's main thread, StreamFrame's LDIDecompress: one 256 KB texture a frame in
2 chunks.

| profile | LDIDecompress a frame | NtReadFile a frame (4 reads, 620 KB) | waiting for the reads |
|---|---:|---:|---:|
| small 0x3 | 0.459-0.475 ms (about 540-560 MB/s out) | 0.55-0.56 ms | 0.002 ms |
| lane A 0xFF | 0.399-0.402 ms (about 640 MB/s out) | 0.42-0.44 ms | 0.002 ms |

The reads run synchronously inside the call on main; overlapped reads are on branch sys-async-io.

## 3. Upper bound: assets already converted (A/B 5 v 5)

`--preconverted` writes the CPU textures and the stream pack's textures as PC assets: linear and little-endian,
fetched untiled with no swap. The same path runs, minus the renderer's untiling and swap.

| scene, profile | FPS normal -> preconverted | 10% low | 1% low | rank test |
|---|---|---|---|---|
| city, small | 168.6 -> 168.5 | 149.0 -> 148.8 | 130.9 -> 131.8 | n.s. (GPU-bound at 1440p) |
| stream, small | 169.1 -> 169.1 | 148.9 -> 149.5 | 131.9 -> 131.6 | n.s. (GPU-bound) |
| city, lane A | 811.1 -> 870.0 (+7.3%) | 629.0 -> 673.8 (+7.1%) | 525.5 -> 575.2 (+9.5%) | FPS z 2.40, 10% low z 2.19 |
| stream, lane A | 685.9 -> 706.6 (+3.0%) | 589.2 -> 600.1 | 520.7 -> 536.9 | n.s. |

Load time (title start to its first frame, then 120 warm-up frames) does not move: 7-10 ms of setup either way, and a
warm-up of 155-174 ms on lane A and 610 ms on small.

**LZX stored decompressed: see the section below.** My first try at it was wrong. With `raw_dxt`, BuildPack made slot 1 a blob ("slot == 0 ? kStreamRawTexture : kStreamBlob"), so the title never put that data in the texture. The missing re-upload was that, not Any360 (found by opt1). With slot 1 kept a texture, both memcpy and NtReadFile give 1.99 uploads a frame, the same as LZX. The fair A/B of that variant follows the texture hash item.

## LZX stored decompressed (bench `--stream-uncompressed`, 2026-12-04)

The pack's LZX texture is stored decompressed and read straight into its texture with the other one. The uploads are
the same as with LZX (1.98 a frame). 5 v 5, uncapped (stream-uncompressed/):

| profile, resolution | FPS LZX -> stored decompressed | 10% low | 1% low | title main thread a frame |
|---|---|---|---|---|
| lane A 0xFF, 1440p | 603.1 -> 616.4 (n.s.) | 537.5 -> 530.7 | 466.3 -> 452.9 | 1.13 -> 0.73 ms |
| small 0x3, 1440p | 168.2 -> 168.3 (GPU-bound) | 148.4 -> 148.5 | 127.6 -> 130.3 (z 1.57) | 1.35 -> 0.96 ms |
| small 0x3, 720p | 243.4 -> 261.4 (+7.4%, z 2.40) | 196.4 -> 222.5 (+13%, z 2.61) | 164.6 -> 186.8 (+13%, z 1.78) | 1.37 -> 0.89 ms |

Decompressing ahead of time takes about 0.4 ms a frame off the title's main thread, LZX's measured cost. On two
cores, where the CPU limits (720p), that buys 7% FPS and 13% on both lows. At 1440p the GPU limits and nothing moves.
A zstd 19 pack (2026-12-04-codec-ratio-decode) would keep most of that time saved: about 0.1-0.15 ms against LZX's
0.4-0.48 ms. It would also keep the read size about where LZX's is, not 4x.

## Sizing an AOT conversion

| what | saves | where |
|---|---|---|
| Textures pre-untiled and pre-swapped | 0.03-0.08 ms a frame of CPU for a 1 MB texture changed every frame | up to +7% FPS on lane A city (proven); nothing at 1440p on the small lane, which is GPU-bound |
| LZX pre-decompressed | 0.40-0.48 ms a frame of main-thread CPU for one 256 KB stream a frame | at the cost of 4x the read bytes |

The bigger lever is the decompression, though overlapped reads (sys-async-io) already take the read off the main
thread.

## Correction

The "stale DXT texture" reported here earlier was a bug in my repro (slot 1 stored as a blob), not in the renderer. Branch repro-stale-dxt carries that bug; it is not an Any360 issue.

## The option

`--preconverted` and the load-time line ("load: X ms from the title's start to its first frame, Y ms of warm-up")
are on branch bench-preconverted. They go to main if the suite is green.
