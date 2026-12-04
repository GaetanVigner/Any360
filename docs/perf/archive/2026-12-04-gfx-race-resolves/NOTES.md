# 2026-12-04: Split/Second in a race: resolves that write nothing, stacked slices from resolves, one sample on the GPU

## Why

Split/Second's race (capture `ss_race.a360cap`, 30 kicks, 5 swaps, Any360 af7ecc0) drew in vertical stripes, and in
game ran at 0.9 FPS: 1156 of 1159 ms a frame in CP `WAIT_REG_MEM`. `gfx_replay --gpu NVIDIA --features`
(`replay_before.txt`, its summary lines and failures by reason):

- 75 resolves failed: "resolve from host format 92 to format 0 (not yet)" (k_1_REVERSE);
- textures over GPU resolves, not using them: the lighting pass's stacked G-buffer (k_8_8_8_8, two slices of 1280x672,
  each a 2x sample, each in three bands of 256 rows), its stacked depth (format 23), format 18; each read forced the
  large resolves under it to be written back to memory.

## Change

See docs/GFX.md, "Split/Second in a race: resolves to formats that write nothing, stacked slices from resolves, one
sample of 2x on the GPU". Non-resolvable destination formats are skipped as the reference's `GetResolveInfo` does
(clears kept); the band path takes each slice of a stacked texture; a slice inside a joined resolve image is copied
from its rows; a resolve forgets the sources starting inside the rows it wrote; a texture's base and mips are checked
as separate ranges; one sample of a 2x target is resolved on the GPU by row blits.

## Results

Replay on the NVIDIA RTX 5070 Ti (one run each):

| | before | after |
|---|---|---|
| draws failed | 75 | 0 |
| resolves made | 385 | 460 |
| renderer resolve time | 811.8 ms | 66.6 ms |
| texture uploads | 520 | 498 |
| kinds of texture over a resolve not using it | 7 | 4 (all the 768x384 bloom texture's mips) |
| whole replay | 27786.0 ms | 12541.8 ms |

The whole-replay and draw times are not comparable: the before run spent 18540.7 ms creating pipelines (cold cache),
the after run 443.5 ms. The resolve time is: the G-buffer and depth resolves stay on the GPU and are copied into the
textures instead of being read back. The frame (swap 4, before | after) is kept outside the repository: the stripes
are gone.

Tests: `gfx_render_tests` on NVIDIA and Radeon, 0 failing checks, 0 validation messages
(`gfx_render_tests-NVIDIA.log`, `gfx_render_tests-Radeon.log`); `layer/sys/test.ps1 -Gpus NVIDIA,Radeon`
(`test_ps1-NVIDIA-Radeon.txt`).

Not done: the 768x384 texture's mip levels over resolves (read from memory), the 18954 EDRAM alias copies, the CPU
one-sample path over 2x surfaces drawn as layers. In-game FPS to be measured by the port.
