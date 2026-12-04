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

**Not measured: LZX stored decompressed.** That variant is in the option's history, not kept. With the pack's LZX
texture stored decompressed and read straight into the texture (or copied into it), the renderer re-uploaded that
texture no more. Uploads dropped from 2 to 1 a frame, and the watched writes dropped by the decompressor's 15.8 a
frame. An A/B with it would have counted a missing upload as a gain. The upper bound of an AOT decompression is
therefore its measured cost, 0.40-0.48 ms a frame on the main thread, minus the extra read of about 256 KB a frame.

## Sizing an AOT conversion

| what | saves | where |
|---|---|---|
| Textures pre-untiled and pre-swapped | 0.03-0.08 ms a frame of CPU for a 1 MB texture changed every frame | up to +7% FPS on lane A city (proven); nothing at 1440p on the small lane, which is GPU-bound |
| LZX pre-decompressed | 0.40-0.48 ms a frame of main-thread CPU for one 256 KB stream a frame | at the cost of 4x the read bytes |

The bigger lever is the decompression, though overlapped reads (sys-async-io) already take the read off the main
thread.

## Follow-up found on the way

Data written into a DXT texture's memory by NtReadFile, or by a plain host memcpy from the title, did not make the
renderer re-upload it, whereas LDIDecompress's writes did. Repro: stream scene, a pack whose LZX texture is stored
raw and read straight into the texture. That is worth a check by the renderer/texture-watch owner: a title streaming
uncompressed DXT textures straight from disk would show stale textures.

## The option

`--preconverted` and the load-time line ("load: X ms from the title's start to its first frame, Y ms of warm-up")
are on branch bench-preconverted. They go to main if the suite is green.
