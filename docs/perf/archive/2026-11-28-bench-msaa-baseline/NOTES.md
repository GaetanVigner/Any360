# any360_bench msaa: first baseline (2026-11-28)

The bench's second scene (docs/BENCH.md). It is the city with its main pass at 2x or 4x MSAA, larger than EDRAM, so
it runs in predicated tiles the way the XDK splits it:
- 2 bands at 2x (384 + 336 rows), 3 at 4x (256 + 256 + 208);
- each band selects its bin, clears its rows with a far-plane rectangle, and draws every building predicated by the
  bins its projected box reaches (SET_BIN_MASK per draw);
- 16 occlusion queries a band, one around each texture's buildings;
- then the band's depth (k_24_8) and colour are resolved to its rows of the depth and front buffers.

The title polls the queries as D3D's GetData does. The raw lines are in `runs-whole.txt` and `runs-small.txt`: 3
launches each of 2x and 4x, alternating, `--frames 1200`, headless, uncapped.

## Medians of 3

| | whole, 2x | whole, 4x | small, 2x | small, 4x |
|---|---|---|---|---|
| FPS | 26.3 | 45.2 | 7.8 | 5.8 |
| median frame | 38.2 ms | 22.1 ms | 104 ms | 147 ms |
| 10% / 1% low | 23.4 / 15.3 FPS | 40.9 / 36.7 FPS | 4.8 / 2.8 FPS | 3.6 / 2.0 FPS |
| CPU (100 = a core) / GPU (system) | 166% / 37% | 208% / 7% | 91% / 10% | 87% / 4% |
| renderer's thread, ms a frame | 38.1 | 22.1 | 128 | 172 |
| resolves, ms a frame (renderer's thread) | 29.7 | 13.8 | 114 | 159 |
| swaps, ms a frame | 6.5 | 6.1 | 8.4 | 8.8 |
| draws, ms a frame (2,958 / 2,784 draws) | 2.47 | 1.90 | 5.09 | 3.60 |
| command processor, ms a frame | 1.00 | 1.13 | 1.11 | 1.44 |
| GPU, ms a frame (draws) | 14.8 (13.9) | 0.59 (0.37) | 9.1 (1.8) | 5.5 (3.0) |
| resolves read back a frame | 3 | 4 | 3 | 4 |
| 2x as views: layers into rows, host pixels a frame | 5.5 M | 0 | 5.5 M | 0 |
| host allocations a frame | 518 (14.8 MB) | 516 (14.8 MB) | 507 (14.8 MB) | 503 (14.8 MB) |
| private memory | 1,029 MB | 962 MB | 962 MB | 905 MB |
| occlusion queries a frame, read; samples passed | 32; 3.9 M | 48; 7.8 M | 32; 3.9 M | 48; 7.8 M |

"Whole" is the usual machine: 16 threads and the RTX 5070 Ti, shared with other sessions. "Small" is
`--any360_cpu_affinity=0x3 --any360_gpu_device=Radeon`. The city scene runs at 600-750 FPS on the whole machine and
150-215 FPS on the small one at the same commit.

Occlusion queries: every query is answered and read two frames later. The "none answered one frame later" measured
here came from the title's polling order (see the addendum below).

## The top 3 costs (the next optimisation tasks)

1. **The band resolves go through the CPU.** The colour resolves to each band's rows of the front buffer (bases
   offset into the 1280x720 surface) and the depth resolves are not kept on the GPU: a resolve stays a GPU source only
   for a texture of exactly its base. So 3-4 resolves a frame are read back and written into guest memory on the
   renderer's thread: 13.8-29.7 ms a frame on the whole machine, 114-159 ms on the small one, and most of the 14.8 MB
   of host allocations a frame (read-back buffers). A band written at an offset of a larger destination needs to stay
   on the GPU, as a region of the destination's image.
2. **The swap reads the front buffer from guest memory**: 6.1-6.5 ms a frame (8.4-8.8 on the small configuration).
   The front buffer is assembled from band resolves, so no single GPU resolve matches it, and the swap uploads it.
   This goes with point 1.
3. **2x MSAA drawn as views is costly on the GPU.** On NVIDIA, 13.9 ms of draws a frame at 2x against 0.37 ms at 4x,
   for the same scene. The renderer also copies 5.5 M host pixels a frame between the 2x surfaces' layers and rows,
   some of them row by row. The multiview pass, or the layer copies around the band resolves, is where to look.

## Found and fixed on the way

Occlusion queries inside the 2x multiview pass used one query index per draw where Vulkan takes one per view
(VUID-vkCmdBeginQuery-None-00807 on both GPUs): fixed in 3cad4e1, with a gfx_render_tests scenario.

## Checks

`bench/expected/msaa2.txt` and `msaa4.txt`: `--check` passes on NVIDIA (largest difference 0 of 255) and on the Radeon
(1 of 255). They also check that every occlusion query was answered and read. Registered in `layer\sys\test.ps1`,
plainly and under the validation layer on each GPU (0 validation messages). The city's command stream and expected
file are unchanged.

## Addendum (2026-11-30)

- Costs 1 and 2 above came from the bench's own encoding, not the renderer. The colour resolves asked for sample 0
  of the multisampled surface (RB_COPY_CONTROL copy_sample_select 0). The renderer keeps a colour resolve on the GPU
  for one sample of a 1x surface or all samples averaged, and D3D resolves a multisampled target averaged. Resolved
  that way (`../2026-11-30-bench-msaa-resolves/`), every band stays on the GPU: the bands are placed into one image
  of the front buffer, which the swap presents from the GPU. The CPU path remains for a single sample of an MSAA
  colour surface, and no game log shows that path.
- Occlusion queries: "none answered one frame later" was the bench title's polling order, not a delay in Any360. The
  title polled frame N's queries right after kicking frame N, before its draws could run. It now polls them after
  writing and kicking N+1, as titles poll a frame later. Uncapped, the title still runs up to two frames ahead of the
  renderer, so few are answered at that poll; the renderer's own latency is short (end to result median 0.67 ms at 4x
  on NVIDIA, the counter refresh-codbo added in 4f4926f). Before reusing a set of query blocks, the title polls the
  frame before's queries until every one is answered: their counts land with their draws' batch, and a frame's fence
  can pass before that (`SetFencesWhenCaptured`, on by default, as the console's GPU passes a fence once it has fetched
  what precedes it).
