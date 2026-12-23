// A texture file's clean form and the recipe that gives its exact original bytes back.
//
// Clean: the levels one after the other, each its blocks (texels, or 4x4 blocks) row after row from the top in host byte
// order, untiled, with no padding between rows, each level starting on 16 bytes: what a copy to an image takes. The bits
// a block holds are not changed: a format the renderer converts is converted when it is used.
// Recipe: where the texels lie in the original (the fetch constant), the file's header, and the padding that is not
// zero.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace any360::assets {

struct TextureRecipe {
  uint32_t head = 0;                  // the file's bytes before its texels
  uint32_t first = 0, last = 0;       // the levels the file holds
  uint32_t origin = 0;                // the address, in `fetch`'s terms, of the byte after the header (4 KB aligned, not 0)
  uint32_t payload = 0;               // the file's bytes after the header
  uint32_t clean_bytes = 0;           // the clean form's size
  uint32_t fetch[6] = {};
  struct Run {
    uint32_t at, size;                // of the payload
  };
  std::vector<uint64_t> level_hashes;  // TextureMemoryHash of each level's guest memory, padding included
  std::vector<uint8_t> head_bytes;
  std::vector<Run> runs;               // payload bytes no texel holds that are not zero
  std::vector<uint8_t> run_bytes;      // theirs, one run after the other
};

// Fills `recipe`'s sizes, header, hashes and padding from the file's bytes, and `clean`. The caller has set head, first,
// last, origin and fetch. Null, or why the file has no clean form (then neither output is valid). `scratch` is reused.
const char* ConvertTexture(std::span<const uint8_t> file, TextureRecipe& recipe, std::vector<uint8_t>& clean,
                           std::vector<uint8_t>& scratch);

// The file's bytes [offset, offset + out.size()) from its clean form. The range lies in the file; `clean` holds
// recipe.clean_bytes.
void RebuildTexture(const TextureRecipe& recipe, const uint8_t* clean, uint32_t offset, std::span<uint8_t> out);

// Where level `level`'s blocks start in the clean form, and their bytes.
struct CleanLevel {
  uint32_t at = 0, bytes = 0, width = 0, height = 0;  // width and height in texels
};
CleanLevel FindCleanLevel(const TextureRecipe& recipe, uint32_t level);

// The recipe as a pack holds it (little-endian, a multiple of 16 bytes), appended to `out`; read back into `recipe`,
// whose buffers are reused. False when the bytes are not one that RebuildTexture can follow.
void SaveRecipe(const TextureRecipe& recipe, std::vector<uint8_t>& out);
bool LoadRecipe(std::span<const uint8_t> in, TextureRecipe& recipe);

}  // namespace any360::assets
