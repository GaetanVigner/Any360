# Half-float targets resolved to k_2_10_10_10 on the GPU

A k_2_10_10_10_FLOAT or k_16_16_16_16_FLOAT target (their AS_ forms too) resolved to k_2_10_10_10, with its exponent bias
and red/blue swap, is converted by the resolve compute pass. Before, the renderer waited for the card, read the target
back and converted the pixels on the processor.

## Where it was found

Forza Motorsport 2's race, 0.1.1294, RTX at x1: 14 to 20 frames a second, about 39 ms a frame in these resolves (ms a
frame, forza2_060.log, 13:46:28):

| Target format | Size | Samples | Bias | ms |
|---|---|---|---|---|
| 12 | 1280x512 | averaged | no | 14.12 |
| 12 | 1280x512 | averaged | yes | 10.88 |
| 12 | 1280x208 | averaged | no | 5.68 |
| 12 | 1280x208 | averaged | yes | 4.49 |
| 3 | 320x184 | one | no | 0.93 |
| 3 | 320x184, twice | one | yes | 2.02 |
| 3 | 64x32 | one | yes | 0.26 |
| 3 | 16x8 | one | yes | 0.16 |

These times hold the wait for the card's earlier work, not the conversion alone.

The logs of the titles' runs were searched for every resolve still done on the processor. From a half-float target, two
destination formats appear: k_8_8_8_8 (on the GPU since 20f18942) and k_2_10_10_10, Forza Motorsport 2 only. No other
output format was added.

## Rounding and bounds

No console documentation and no title code was found that gives the rounding of this conversion. The CPU path follows the
reference runtime's resolve shader (archive 2026-12-18-resolve-k8-k2101010), which is not a proof of what the console
does. The pass keeps the CPU path's result: samples summed, times 2^bias / samples, clamped to 0...1, times 1023 (3 for
the alpha), plus 0.5, rounded down. A NaN has no defined result on either path and is not tested.

## Also changed

`EnsureResolveImage` took a spare image up again by format and size only. A k_2_10_10_10 image made by a blit has no
storage usage, so the pass could have written to an image that does not allow it. The spare must now have every usage asked
for. The scale 2 test goes through that order: a k_2_10_10_10 target, then k_8_8_8_8, then half floats to k_2_10_10_10, at
one address.

## Limits

- One sample of a 2x surface stays on the processor (no title's log shows it).
- With the red/blue swap, a front buffer is presented from guest memory instead of the resolve's image (no title's log
  shows such a resolve).
- A device without storage writes on A2B10G10R10 keeps the CPU path.

## Checked

Under the Vulkan validation layer with synchronization validation, NVIDIA RTX 5070 Ti and AMD Radeon iGPU, the same result
on both, 0 validation errors, 0 failing checks (`gfx_render_tests`):

- against the CPU path at x1, 180 cases (108 to k_2_10_10_10), rectangles off the corner and not a multiple of 8 among
  them: 0 of 3,317,760 bytes differ;
- at scale 2 with 1 and with 4 host samples, 16 cases each (8 to k_2_10_10_10), against the half-float resolve of the same
  target: 0 of 196,608 texels differ.

`gfx_resolve_bench` compares every texel at Forza Motorsport 2's sizes: 0 differ in the 8 cases, on both cards.
Control, with the usage check on spare images taken out: `gfx_render_tests` on NVIDIA has 2 failing checks and the layer
reports VUID-VkWriteDescriptorSet-descriptorType-00339 (a storage write to an image made without that usage).
`gfx_resolve_cpu_tests`: 40 checks, 0 failures. The full suite has not been run on this branch.

## Microbenchmark

`gfx_resolve_bench`, both lanes of the machine held, no validation layer, 14:15:13 to 14:19:43 (bench-timed.ps1,
bench-timed.txt). 83 runs, none with more than one core of other processes. Below, the calling thread's ms a resolve over
groups of 8 (41 groups on the NVIDIA, 40 on the Radeon): the median of the groups' medians, then the longest resolve, on the
CPU path (before) and by the compute pass (after); last, the compute pass's ms on the card in the run of 200.

| Case | NVIDIA before | after | on the card | Radeon before | after | on the card |
|---|---|---|---|---|---|---|
| 1280x512 2x | 11.55, 17.5 | 0.012, 0.03 | 0.014 | 13.19, 19.1 | 0.011, 0.03 | 0.269 |
| 1280x512 2x, bias | 11.58, 17.5 | 0.012, 0.06 | 0.017 | 13.37, 18.9 | 0.011, 0.13 | 0.269 |
| 1280x208 2x | 4.81, 10.5 | 0.011, 0.06 | 0.014 | 6.24, 12.1 | 0.011, 0.04 | 0.121 |
| 1280x208 2x, bias | 4.83, 10.0 | 0.012, 0.09 | 0.014 | 6.24, 12.2 | 0.010, 0.05 | 0.119 |
| 320x184 | 0.95, 3.6 | 0.009, 0.02 | 0.047 | 1.02, 2.3 | 0.008, 0.04 | 0.038 |
| 320x184, bias | 0.99, 2.9 | 0.009, 0.05 | 0.033 | 1.01, 2.0 | 0.007, 0.41 | 0.039 |
| 64x32, bias | 0.16, 6.1 | 0.008, 0.02 | 0.006 | 0.17, 1.1 | 0.006, 0.16 | 0.004 |
| 16x8, bias | 0.14, 3.9 | 0.008, 0.07 | 0.006 | 0.14, 1.1 | 0.006, 0.02 | 0.003 |
| The race's nine a frame, medians added | 36.0 | 0.09 | 0.18 | 42.4 | 0.08 | 0.90 |

- The whole PC stops about every 594 ms (6.8 ms on average without a game). The bench does not date its resolves, so a stop
  is told by size only: a group whose longest resolve is 6 ms or more over the case's median is left out of the longest
  above. That leaves out 61 of 648 groups on the CPU path, where stops of that length would touch about 48, and none of 648
  by the compute pass. With them, the longest resolve is 33.2 ms before and 0.41 ms after.
- The card's time before is not measured: that copy is submitted apart from the marked batches.
- Allocations a resolve: 3 on both paths (192 to 288 bytes).
- In the run of 200, a resolve from the ring to the card's end takes 12.9 ms before and 0.05 after at 1280x512 on the
  NVIDIA, 14.3 and 0.30 on the Radeon.
- The bench's target holds little earlier work: a game waits longer for the card on the CPU path, and pays that work anyway
  after. This is not a measure of the frame rate.

## Not done

- Frame rate in Forza Motorsport 2: below, measured by the port.

## In game (published in 0.1.1413)

Forza Motorsport 2, the race route, RTX, render scale 1, no MSAA, 4 threads (0xF00), vsync off, 0 frames presented on every
side, 2 launches a variant, alternating: 0.1.1391 against 0.1.1391 plus this change (520c36e1).

| | 0.1.1391 | with the change |
|---|---|---|
| FPS | 16.9 / 16.7 | 78.8 / 77.8 |
| 10% low | 14.2 / 10.8 | 78.3 / 76.1 |
| 1% low | 9.3 / 8.4 | 18.7 / 18.3 |
| resolves, calling thread | 47.9 ms | 1.4 ms |
| private memory | 2842 / 2776 MB | 2817 / 2754 MB |

The 1% low stays far below the average: frames of 52 to 128 ms remain, their cause not settled at this date.
Not measured: render scale 2 with MSAA 4x, and the Radeon in game. `race_table.txt`, `launches.txt`,
`race_table.py`: the table, the launches and the script that reads their logs (kept in the port).
