# Asset packs

`layer/assets`: a title's textures in a clean form (little-endian, untiled, no padding), made once from the user's own
installed files, and the recipes that give the exact original bytes back. **Nothing in the runtime uses it yet**: this is
the format, the converter and the rebuild.

- The pack is **extra disk** beside the game's files, which stay the fallback. With the only codec there is today,
  "stored", Forza Motorsport 2's textures take about 10.5 GB: use `--only` for a part of them.
- The gain in **load time is unknown** until a title's load is profiled.
- The title's own copy in guest memory stays big-endian and tiled while its code is recompiled. Meshes, animation and
  the rest of the title's data are not converted.

## Tool

    any360_asset_pack convert GAME_DIR PACK [--only TEXT] [--threads N]
    any360_asset_pack list PACK
    any360_asset_pack verify PACK GAME_DIR

`convert` reads the `.zip` archives of Forza Motorsport 2 (its `.xds` and `.bix` textures). Each texture is unpacked, its
CRC checked, converted, rebuilt and compared before it is kept. One with no clean form is named with the reason and kept
with its original bytes. One that cannot be read is named, left out, and makes the exit code 1. The pack is written to
`PACK.tmp` and renamed at the end; it is the same whatever the thread count. `verify` rebuilds every unit and compares it
with the title's files.

## Clean textures

The levels one after the other, each starting on 16 bytes: rows from the top, block by block (a texel, or 4x4 texels for
the DXT formats), in host byte order. A block's bits are not changed: formats the renderer converts (1:5:5:5, CTX1...)
are converted when used. Every 2D format the renderer reads is handled, from 1 to 16 bytes a block; 3D, cube and stacked
textures are refused by name.

The recipe holds the fetch constant and the level range, the file's header as little-endian words, the padding bytes that
are not zero, and the renderer's content hash of each level's guest memory.

## Format, version 1

Little-endian (`layer/assets/include/any360/assets/pack.h`):

| part | content |
|---|---|
| header, 64 bytes | `A360PACK`, version, header size, units, archives, where the tables are, their hash |
| units, on 64 bytes | recipe (textures), then the clean bytes through the codec |
| index, 64 bytes a unit, by key | key (archive path + unit name, case ignored), place and hash of the stored bytes, place, sizes and CRC-32 of the unit in its archive, sizes, type, codec |
| archives, 24 bytes each | path, file size, hash of the archive's directory |
| strings | the paths and names |

A unit is served only when its archive is the one the pack was made from, its own size, place and CRC match, its stored
bytes have their hash and its codec is known. Anything else gives no unit, and the title reads its original file.

The codec is one interface (`codec.h`) with one form, `stored`. The hash is the texture cache's
(`TextureMemoryHash`): a change to it needs a new pack version.
