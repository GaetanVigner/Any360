# Asset packs, stage 1: format, texture recipe, converter, rebuild

`layer/assets` (docs/ASSET_PACKS.md). Offline only: no runtime hook, no title bound, no codec but "stored".

**Status: not built, not run.** The code has had a compiler syntax check only. The tables below are filled from the build slot.

## What changed outside `layer/assets`

`textures.cpp`: the placement of a level and the CPU untiling are callable without a `TextureCache` (`PlaceLevel`,
`LevelBytes`, `LoadGuestLevel`; the member function forwards to it), and `StoreGuestLevel` is their inverse for any byte
range. The renderer's own path is meant to be unchanged: `gfx_texture_load_tests` and its bench have to show it.

## Why

- The library links the renderer instead of having its own untiling: one definition of the guest layout.
- The rebuild works by ranges, since a title reads its files in parts.
- Every texture is rebuilt and compared at conversion: a texture that would come back different is stored as it is.
- A texture with no clean form is kept with its original bytes and named, never skipped silently.
- Format 10 (k_8_8, 16 bits a texel) was left out of the prototype; the store handles blocks of 1, 2, 4, 8 and 16 bytes.
- Units use the texture cache's hash, not a second one; the test pins its value, since a change breaks existing packs.

## Known limits

- The load-time gain is unknown until a title's load is profiled; the pack is extra disk beside the game's files.
- A conversion that is stopped starts again from nothing.
- Archives without entry names are not handled.

## To measure

`asset_pack_tests --bench` (rebuild whole and by 32 KB, against the renderer's untiling and a plain copy: ns, GB/s,
allocations) and `gfx_texture_load_tests --bench` before and after (no regression of the untiling).
