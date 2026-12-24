# D3D_TextureLevelBytes in the two forms the titles have

State: written and parsed; nothing compiled to a program, no test program run, no time measured.

## The fault

`D3dTextureLevelBytes` aligned a line texture's height (dimension 0) to 1 block and the others' to 32, Crackdown's form.
Test Drive Unlimited's 826710D0 and Need for Speed: Most Wanted's 82588068, the same 67 instructions, align it to 32
blocks for every dimension (`rlwinm r10,r10,5,0,26`, no test of the dimension). A title of that form bound to the native
read a line's height and bytes wrong; Test Drive Unlimited's self-test found it.

## The titles' forms, read from their code

| Form | Functions |
| --- | --- |
| by kind (`TextureLevelBytes`) | Crackdown 826AD108, Fable II 821FB090, Forza 2 8236A460, GTA IV 829D1BE0, Mirror's Edge 828107C0, The Simpsons Game 8243E520, Sonic the Hedgehog 82538F78, SvR 2009 82253470, Black Ops 824A0498, Far Cry 3 836558B8, Burnout Paradise 825BC708 and 88689EF0, Split/Second 9804CF50 and 888D1C48 |
| always 32 (`TextureLevelBytes32`) | Test Drive Unlimited 826710D0, Need for Speed: Most Wanted 82588068 |

## The change

- `any360::xdk::D3dLevelRows` is a parameter of `D3dTextureLevelBytes` and of `detail::TextureLevelBytes`
  (`d3d_texture.h`); the older form has its own reference model, `reference::resource::TextureLevelBytes32`.
- The form comes from the digest of the function's instructions (`tools/d3d_textures.py` `LEVEL_ROWS`), never from the
  title's name. `tools/d3d_level_bytes.py --check-binds` runs in every title's build beside the vmaddfp check: a bind of
  the other form, of a function whose code is of no form read, or with no address stops it with the line to use.
- `detail::TextureLevelBytes` has two callers, both in `D3dTextureLayoutOf` (CreateTexture's base level and its mips). In
  Test Drive Unlimited a line texture is declined before them (`line_as_2d`), and the two forms agree on every other
  dimension; Need for Speed: Most Wanted has no CreateTexture binding. No result there changes.
  `tools/d3d_textures.py` now refuses a CreateTexture whose level bytes are of the older form without that decline.

## The tests

- `xdk_d3d_level_builds_tests`: every module's own function, 80,000 calls over dimensions 0 to 3, against the native of
  its form, the reference model and `detail::TextureLevelBytes`; the other form must differ on lines and only there. The
  format block function each one calls: formats 0 to 255 and 10 past, outputs apart, equal, and 2 bytes over each other
  either way.
- `tools_d3d_level_bytes_tests`: the check accepts, refuses and reports; every title's function on this machine has a form
  (run: pass). `tools_xaudio_check_build_tests` builds the check in a project (run: pass). `tools_d3d_textures_tests`
  (run: pass).

A binding to add in Test Drive Unlimited and Need for Speed: Most Wanted once the tests have run:

```cpp
ANY360_XDK_BIND(826710D0, D3dState<::any360::host::rexglue::xdk::d3d_state::TextureLevelBytes32>)  // Test Drive Unlimited
ANY360_XDK_BIND(82588068, D3dState<::any360::host::rexglue::xdk::d3d_state::TextureLevelBytes32>)  // Need for Speed: Most Wanted
```
