# any360::assets: asset packs (docs/ASSET_PACKS.md): a title's textures in a clean form, made from its own installed files,
# and the recipes that give the original bytes back. No runtime uses it yet.
add_library(any360_assets STATIC src/codec.cpp src/texture_recipe.cpp src/zip.cpp src/turn10_textures.cpp src/pack.cpp src/converter.cpp)
target_include_directories(any360_assets PUBLIC include)
target_link_libraries(any360_assets PUBLIC any360_gfx_vulkan any360_sys)  # the texture layouts, inflate
target_compile_options(any360_assets PRIVATE -Wall -Wextra)

# The converter: any360_asset_pack convert GAME_DIR PACK.
add_executable(any360_asset_pack src/main.cpp)
target_link_libraries(any360_asset_pack PRIVATE any360_assets)
target_compile_options(any360_asset_pack PRIVATE -Wall -Wextra)

# On synthetic textures and archives, no GPU and no game file: the rebuilt bytes over every format and layout, whole and
# by ranges, damaged, stale and cut packs, the converter; --bench times the rebuild against the untiling.
add_executable(asset_pack_tests tests/asset_pack_tests.cpp)
target_link_libraries(asset_pack_tests PRIVATE any360_assets)
target_compile_options(asset_pack_tests PRIVATE -Wall -Wextra)
add_test(NAME asset_pack_tests COMMAND asset_pack_tests)
