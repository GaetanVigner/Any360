# Fable II: the recognised library functions proven against its own code

Fable II's library functions that `tools/native_recognise.py` found with the same instructions as natives bound in
other titles (CRT, XAPI's last error, the D3D runtime's state setters), never checked on Fable II's build. Each is
run here through the PowerPC ABI against Fable II's recompiled code (models made by `tools/crt_reference_models.py
fable2` and `tools/d3d_reference_models.py fable2` from `F:/Fable2/Fable2Rewrite/generated/default`, on its image
`out/image/default_image.bin`). Every register returned, every destination byte and the stack around the frame are
compared. No game run: the in-game counts below come from port-fable-2's own verify run.

Benches: `xdk_crt_limit_bench_fable2` (ctest `xdk_crt_limit_bench_fable2_check`) and `host_d3d_limit_bench_fable2`
(ctest `host_d3d_limit_bench_fable2_check`). Timings: lane A (cores 8-11, `Invoke-WithMachineLock -Lane A`), 2 runs
each, the CRT bench fastest of 7 and the D3D bench 9 runs. Any360 base v0.1.1074 (a34a49d3), rebased by push.py.

## Results

Speeds are the range over the two runs. A size column gives the string length (elements or bytes), 1 for a call.

| Function | Fable II address | Original (ns) | Native (ns) | Speed | Bytes / allocs a call | 0 different | Bindable |
|---|---|---|---|---|---|---|---|
| wcslen | 8217AB30 | 2.95 (0) - 1750 (2048) | 1.58 - 118 | 1.76-14.9x | 0 / 0 | yes | yes |
| wcscpy | 82CAAB60 | 3.40 (0), 5.1 (1), 2890 (2048) | 5.9, 5.5-6.1, 160 | **0.57x (0), 0.83-0.93x (1)**, 1.7-18x from 4 | 0 / 0 | yes | **no: under 1x** |
| strncpy (count past the end) | 822CD828 | 5.5 (0) - 4670 (2048) | 3.0 - 88 | 1.84-52.9x | 0 / 0 | yes | yes |
| _finite | 82200D48 | 2.53 | 1.26 | 2.01-2.06x | 0 / 0 | yes | yes |
| _isnan | 822050E0 | 4.53 | 1.44 | 3.15x | 0 / 0 | yes | yes |
| _get_exp | 821FE2F0 | 2.38 | 1.26 | 1.89-1.95x | 0 / 0 | yes | yes |
| floor | 8222C3E8 | 3.90 | 1.25 | 2.96-3.13x | 0 / 0 | yes (every bit pattern) | yes (unchecked gate) |
| ceil | 822955C0 | 3.94 | 1.45 | 2.45-2.71x | 0 / 0 | yes (every bit pattern) | yes (unchecked gate) |
| atoi | 82CA3B30 | 30.6 (1 digit) - 56.2 (9) | 12.0 - 18.9 | 2.44-2.98x | 0 / 0 | yes | yes |
| strtol (base 16, end pointer) | 82CA62E0 | 33.8 - 56.3 | 14.1 - 21.1 | 2.35-2.67x | 0 / 0 | yes | yes |
| strtol (edge strings, bases 0-36) | 82CA62E0 / core 82CA5FF0 | 48.7 | 30.3 | 1.61-1.69x | 0 / 0 | yes | yes |
| GetLastError | 82CC1C70 | 3.54 | 3.02 | 1.17-1.20x | 0 / 0 | yes (a DPC running or not) | yes |
| SetLastError | 82CC1C20 | 3.59 | 3.03 | 1.18-1.21x | 0 / 0 | yes (a DPC running or not) | yes |
| blend enable | 821DC600 | 9.1-10.0 | 4.2-4.4 | 2.19-2.25x | 0 / 0 | yes | yes (layout fix) |
| separate alpha blend | 82B908D0 | 8.2-8.3 | 4.0-4.2 | 1.93-2.09x | 0 / 0 | yes | yes (layout fix) |
| ViewportEnable | 82B90FC0 | 5.3-5.5 | 3.8-3.9 | 1.40-1.41x | 0 / 0 | yes | yes |
| SetRenderState_ZWriteEnable | 8226B018 | 3.0 | 2.35 | 1.28-1.29x | 0 / 0 | yes | yes |
| SetIndices | 822225C8 | 2.7-3.0 | 2.3 | 1.17-1.30x | 0 / 0 | yes | yes (layout fix) |
| D3DResource GetType | 821FABA0 | 3.9 | 3.0-3.2 | 1.21-1.30x | 0 / 0 | yes | yes |
| Format block | 821FAFF8 | 5.0-5.5 | 3.3-3.6 | 1.50-1.51x | 0 / 0 | yes | yes |
| Texture dimensions | 821FAA08 | 5.5-5.9 | 4.5-4.7 | 1.23-1.25x | 0 / 0 | yes | yes |
| SetRenderState_PrimitiveResetIndex | 82B91278 | 3.2 | 2.3 | 1.36-1.41x | 0 / 0 | yes | yes (layout fix) |
| SetRenderState_ZFunc | 821BFFF0 | 3.6 | 2.3-2.5 | 1.45-1.55x | 0 / 0 | yes | yes |
| SetRenderState_TwoSidedStencilMode | 82B90B18 | 3.6-3.8 | 2.3 | 1.54-1.64x | 0 / 0 | yes | yes |
| SetRenderState_StencilFunc | 822A5F40 | 3.0-3.1 | 2.5 | 1.22-1.24x | 0 / 0 | yes | yes |
| SetRenderState_StencilFail | 82188388 | 3.6 | 2.3-2.4 | 1.51-1.54x | 0 / 0 | yes | yes |
| SetRenderState_StencilPass | 8229A778 | 3.0-3.1 | 2.4-2.5 | 1.21-1.28x | 0 / 0 | yes | yes |
| SetRenderState_StencilZFail | 821883B0 | 3.6 | 2.5 | 1.42-1.46x | 0 / 0 | yes | yes |
| SetRenderState_CCW_StencilFunc | 82B90B90 | 3.2 | 2.4-2.5 | 1.28-1.31x | 0 / 0 | yes | yes |
| SetRenderState_CCW_StencilFail | 82B90BC0 | 3.6-3.7 | 2.5 | 1.44-1.50x | 0 / 0 | yes | yes |
| SetRenderState_CCW_StencilPass | 82B90C30 | 2.8-2.9 | 2.3 | 1.23x | 0 / 0 | yes | yes |
| SetRenderState_CCW_StencilZFail | 82B90BF8 | 3.6 | 2.5 | 1.43-1.44x | 0 / 0 | yes | yes |
| D3D_SetHiZControlByte1 | 822C0948 | 2.7-3.0 | 2.3 | 1.19-1.32x | 0 / 0 | yes (layout fix) | yes (layout fix) |
| SetRenderState_Wrap0 | 822C08C0 | 2.9 | 2.3-2.5 | 1.15-1.24x | 0 / 0 | yes | yes |
| SetRenderState_Wrap7 | 821884C0 | 3.0 | 2.5 | 1.19-1.21x | 0 / 0 | yes | yes |
| the getters (GetRenderState_*, the Field getters, GetSamplerState_BorderColor) | 82B90760... | 2.05-2.85 | 2.1-3.6 | 0.80-1.02x | 0 / 0 | yes | no: kept on the title's code (not bound, as in every title) |

The host's own C library on the same inputs (atoi, strtol: 8.2-16.4 ns) is in the raw files.

In game (port-fable-2, Any360 0.1.1073, lot G, 330 s in Bowerstone, Fable2Rewrite 8d63eca, all 0 different under
its verify; log `F:\Crackdown\scratch\port-fable-2\verify-1073.log`):
- strncpy: 70,947 calls
- wcslen: 48,129 calls
- GetLastError: 16,027 calls
- SetLastError: 17,000 calls
- ResourceType: 2,146,464 calls
- FormatBlock: 3,216,897 calls
- TextureDimensions: 1,060,484 calls
- ZWriteEnable and ViewportEnable: 107,163 calls together
- wcscpy: 0 calls (it was not bound)

## Changes

- `d3d_state.h`: `D3dSetIndices`, `D3dSetField` and `D3dGetField` decline a field the layout leaves unknown
  (0xFFFFFFFF).
- `xdk_natives.h`: `RenderStateField` and `Field` decline it too (Native and Writes). Before this change, Fable II's
  binding layout (index_buffer unknown) made SetIndices write at device + 0xFFFFFFFF: the bench crashed on it (access
  violation) and Fable II's build bound it. `TestUnknownFieldsDecline` in `xdk_d3d_state_tests` covers this.
- `titles/fable2/d3d_layout_read.json` (new): fields read by hand in Fable II's runtime. Each field has its functions
  and evidence in the file.
  - index_buffer 11820, blend_flags 11852 and reset_index 10456: these were unknown.
  - depth_word 10560: the pairing gave 10568, which was mode_control's word. That made the two fields collide, and
    D3D_SetHiZControlByte1 gave 255 of 256 different.
  - mode_control 10568.
  - fetch_constants 1152: the pairing's 1024 came from sub_82B9FD98, whose r3 is not the device, so
    GetSamplerState_BorderColor gave 103 of 256 different.
- `titles/fable2/d3d_layout.json` and the test layouts (`d3d_layout_header.py --tests`) are regenerated.
  `tools/d3d_layout_map.py` now derives blend_extent after the hand-read fields, so a hand-read blend_flags gives it
  (11856).
- The D3D bench's models now depend on the title's `d3d_layout.json` (CMake), so a layout change rebuilds them.
- The fable2 entries of `xdk_d3d_state_tests`' title bindings now include blend enable, separate alpha blend and
  HiZControlByte1.
- The fable2 CRT bench is built from `crt_reference_models.py fable2`, with these cases added:
  - edge doubles for _finite, _isnan and _get_exp;
  - strncpy at edge counts;
  - GetLastError and SetLastError, timed and with a DPC running or not.
  - Fable II's locale pointer (0x832EF368) for strtol.
- Cherry-picked from `fable2map-dropped` and finished: `tools/native_recognise.py` (with its test),
  `host_d3d_limit_bench_fable2`, the per-key `xdk_crt_limit_bench`, and `titles/fable2/d3d_names.json`.
- `db/xdk_seed.json`: Fable II's addresses and notes for each function above.

## Not bound, and why

- **wcscpy 82CAAB60**: 0 different, but under 1x for strings of 0 and 1 elements (0.57x and 0.83-0.93x). The native
  costs about 6 ns at its fixed entry, where the title's copy of 0-1 elements costs 3.4-5.1 ns. It needs a shorter
  path for short strings in `xdk::CrtWcscpy` before Fable II binds it.
- **The getters**: 0.80-1.02x. They are left on the title's code, as in every title.
- **floor and ceil**: proven, but `CrtFloorNative` and `CrtCeilNative` run only with `--any360_xdk_unchecked`, as in
  every title.
- **strtol, atoi and the strtol core**: `tools/xdk_crt.py` does not match Fable II's build. Its locale pointer is
  loaded through address-half offsets the signature does not normalise. Fable II binds them through the hand lines
  in proven.md. The seed's older note on the strtol core says it was checked in game with any360_xdk_verify; this
  change did not verify that claim.
- **No off-game harness**, so not proven here: DrawVerticesUP 82265C98, ResourceAddRef/ReleaseOrOriginal
  821FC048/821FC1F0, LinkShaders 82B9D618, D3dDirtyWords 8221C908 (it needs a command cursor in the layout).

## Collision with the dropped query branch

`origin/d3d-query-fable2-dropped` (ba2546a0) also creates `titles/fable2/d3d_layout_read.json`. Its fields
(query_status, query_frame, query_blocks, query_block_count, query_bytes, query_now_mask, depth_info) do not overlap
the ones here, so a revival merges the two files' fields. That branch warns that mode_control and depth_word collide
at 10568; this change separates them (10568 and 10560), and D3D_SetHiZControlByte1 is 0 different on it.

## Raw files

- `xdk_crt_limit_bench_fable2_run1.txt`, `xdk_crt_limit_bench_fable2_run2.txt`: the CRT timings.
- `host_d3d_limit_bench_run1.txt`, `host_d3d_limit_bench_run2.txt`: the D3D timings (Fable II).
- `check_crt.txt`, `check_d3d.txt`: the check runs.
