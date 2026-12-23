// Turn 10's texture files (Forza Motorsport 2): where their texels lie.
//   .xds    a D3DTexture as the title's tools wrote it (13 big-endian words, the fetch constant from byte 28, its
//           addresses from 0), then the levels.
//   X.bix   "BIX0", width, height, levels, D3DFORMAT, the bytes of all levels, those of the base level (big-endian
//           words), then the levels from 1; the base level alone is the file X_B.bix.
#pragma once

#include <string>
#include <vector>

#include "container.h"
#include "texture_recipe.h"

namespace any360::assets {

enum class TextureKind { kNotTexture, kTexture, kRefused };

// What unit `unit` of `archive` is, by its name and its bytes `file`. kTexture: `recipe` is ready for ConvertTexture.
// kRefused: a texture file this reader cannot place, `why` says so. An X_B.bix reads X.bix's header (`packed` and
// `partner` are reused).
TextureKind ReadTurn10Texture(Container& archive, size_t unit, std::span<const uint8_t> file, TextureRecipe& recipe,
                              std::vector<uint8_t>& packed, std::vector<uint8_t>& partner, std::string& why);
// Whether a unit's name is one of theirs.
bool IsTurn10Texture(std::string_view name);

}  // namespace any360::assets
