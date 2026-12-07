# The v2 xdk scene: the library functions the titles contain and any360::xdk replaces (2026-12-07)

Any360 0.1.581 + this change (bench v2, `--scene xdk`).

## The scene

The natives come from Bench v2 coverage, section 0: the any360::xdk natives that 4-7 of the 7 ported titles contain
and the bench never called. The main thread makes 220 calls a frame, around the city:

- memcpy/memmove/memset (64 B to 16 KB, both overlap directions)
- XMemCpy/XMemSet
- str* (strlen, strcmp, _stricmp, strncmp, strchr, strrchr, strstr, strncpy, strncat) and toupper/tolower
- wcs* (wcslen, wcscmp, wcsncpy, wcscpy) and mbtowc
- _finite/_isnan/_get_exp
- XAPI SetLastError/GetLastError
- D3D resource AddRef/Release (a surface held by its volume texture)
- D3D resource types, texture sizes (2D, array, cube, volume, line) and the 64 format blocks

`bench/src/xdk_calls.cpp` holds the calls. Each group runs twice:

- **Natives.** They run on one half of a 256 KB scratch block, timed as one batch under one clock pair.
- **Reference.** The reference models (any360::xdk::reference, the titles' code as it reads) run on the other half,
  which is laid out the same way.

The answers and the bytes written are then compared, and known answers are checked too: 21 checks a frame. A native
that declines counts as a failure.

- **Frame unchanged.** The scene's frame and audio are the city's: the command stream 1ccb7ca5dab86db3 and audio
  d690b21f714a3ae8. `expected/xdk.txt` is checked by the ctest any360_bench_xdk.
- **Result.** 63000 checks a run, 0 wrong and 0 declined.

## Measure

Lane A: processors 0-7, NVIDIA, `--scale 2`, uncapped, under the lane lock. 3000 frames, 5 alternating runs a
variant. Files: summary.txt, rank.txt, groups.txt, and the run lines (city-N.txt, xdk-N.txt).

| | city | xdk |
|---|---:|---:|
| FPS (median of runs) | 718.0 | 757.8 |
| 10% low | 566.8 | 624.1 |
| 1% low | 509.6 | 575.1 |
| CPU (% of a core) | 326 | 352 |
| GPU (system) | 16% | 17% |
| private MB | 998 | 999 |
| host allocations a frame | 44.6 (2793 bytes) | 44.3 (2910 bytes) |
| title main ms a frame | 0.815 | 0.851 |

- **The machine was slower in this session than in the kernel A/B.** The city ran at 718 FPS here and 848 there.
- **The lows lean towards xdk** (10% low z -1.98, 1% low z -2.19). The scene only adds work, so this is the
  machine's drift across the runs, not a gain. FPS z -0.94.
- **The natives cost 0.006 ms a frame and no host allocations.** The reference models and the checks add 0.09 ms on
  the main thread (title main +0.036 ms).

By group (the median of the 5 runs):

| group | calls a frame | ns a call |
|---|---:|---:|
| memcpy/memmove/memset | 20 | 70 |
| XMemCpy/XMemSet | 15 | 179 |
| str* and toupper/tolower | 49 | 16 |
| wcs* and mbtowc | 10 | 22 |
| _finite/_isnan/_get_exp | 24 | 3 |
| XAPI last error | 16 | 6 |
| D3D resource AddRef/Release | 10 | 20 |
| D3D types, sizes, format blocks | 76 | 3 |

XMemCpy/XMemSet cost the most per call, because their sizes reach 16 KB.

## Not covered

These natives need a title's D3D device layout (`D3dLayout`) or its command buffer, so the bench's own D3D state
cannot drive them:
- the GPU wait step
- SetRenderState_ViewportEnable
- the dirty words and SetShaderConstants
- LinkShaders, DrawVerticesUP and CreateTexture

Also not covered: zlib inflate_fast and png_read_filter_row (2 titles each), and the XAudio fills (3 titles).
