# Half-float targets resolved to k_8_8_8_8 on the GPU

A k_2_10_10_10_FLOAT or k_16_16_16_16_FLOAT target resolved to k_8_8_8_8, with its exponent bias and red/blue swap, is
converted by the resolve compute pass with the arithmetic of the CPU path (samples summed, times 2^bias / samples,
clamped, rounded). Before, the renderer waited for the card and converted the pixels on the processor.
Found on Sonic the Hedgehog (one 1280x720 resolve a frame) and GTA IV (one HDR resolve a frame).

In the same change: a texture patch set by a CPU address in the view at 0xE0000000 is kept at its physical address,
4 KB further than the masked one. Sonic's prompt font page (0xFE4EA000) never matched before.

## Checked

`gfx_render_tests`, NVIDIA and Radeon, 0 validation messages:

- against the CPU path, 48 cases: 0 of 1,032,192 bytes differ;
- at scale 2, with 1 and 4 host samples, against the half-float resolve of the same target: 0 of 98,304 texels differ.

## GTA IV's capture replayed (17 frames, main 0.1.1333 against this change)

The same program run twice gives the same images. No draw fails.

| Card, scale | Resolves, whole replay, before | after | Frames that differ |
|---|---|---|---|
| NVIDIA x1 | 583 ms | 220 ms | 1 of 17 |
| Radeon x1 | 553 ms | 100 ms | 1 of 17 |
| NVIDIA x2 | 416 ms | 116 ms | 17 of 17 |

The times are indicative: other work ran on the machine.

- x1: in the frame that differs, the new image matches that frame's screen resolve on 100.00 % of its pixels, the old one
  on 90.46 %: the old one was a stale front buffer. Why the CPU path showed it is suspected (the first presentation of a
  front buffer writes back an older GPU resolve), not proven, and not corrected here for the other CPU resolves.
- x2: 52 to 55 % of the pixels change, mostly by 1 level. The old images have a white first row and a black and white first
  column; the new ones agree there with x1 within 1 to 2 levels. Inside the image, 736 of 13,904 blocks of 8x8 pixels
  move by more than 1 level, most of all around the minimap, whose stray lines are still there.

## Not done

- The replay on the Radeon at x2: it needs 13 GB of free memory, never reached. The tests above cover scale 2 on that card.
- Frame rates in Sonic and GTA IV: measured by the ports on the version that has this change.
