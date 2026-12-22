// The pipeline recipe store (any360/gfx/vulkan/recipe_store.h), launch after launch through its file: a launch warms
// only the entries drawn with its own settings; an entry not drawn for kUnusedLaunches launches is dropped, one drawn
// in time stays; past kMaxEntries the least recently drawn go first; a store of the first format becomes this
// launch's settings, drawn last launch; the shaders of dropped entries leave the file. No GPU.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "any360/gfx/vulkan/recipe_store.h"

namespace {

using any360::gfx::vk::PipelineRecipe;
using any360::gfx::vk::PipelineRecipeStore;

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint64_t kMsaa4 = 4 | 1ull << 16, kNoMsaa = 1 | 1ull << 16;  // two settings signatures

PipelineRecipe Recipe(uint32_t n) {
  PipelineRecipe r{};
  r.vs_type = 0, r.vs_hash = 1000 + n, r.ps_type = 1, r.ps_hash = 2000 + n;
  r.topology = 3, r.depth_control = n;
  return r;
}
const std::vector<uint32_t> kVs = {1, 2, 3}, kPs = {4, 5};

// The recipes this launch warms (their depth_control, as Recipe numbered them).
std::set<uint32_t> Warmed(const PipelineRecipeStore& s) {
  std::set<uint32_t> out;
  for (size_t i : s.warm()) out.insert(s.entry(i).recipe.depth_control);
  return out;
}

// A launch: opens the store, draws `drawn`, closes it.
void Launch(const std::string& path, uint64_t settings, const std::vector<uint32_t>& drawn, PipelineRecipeStore& s) {
  CHECK(s.Load(path, settings));
  for (uint32_t n : drawn) s.Record(Recipe(n), kVs, &kPs);
  CHECK(s.Save(path));
}

}  // namespace

int main() {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "any360_recipe_store_tests";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  const std::string path = (dir / "pipelines.recipes").string();
  PipelineRecipeStore s;

  // A launch with 4x host MSAA draws recipes 0-9, one without draws 100-109: each warms only its own.
  Launch(path, kMsaa4, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, s);
  Launch(path, kNoMsaa, {100, 101, 102, 103, 104, 105, 106, 107, 108, 109}, s);
  CHECK(s.Load(path, kMsaa4));
  CHECK(s.size() == 20 && s.warm().size() == 10);
  CHECK(Warmed(s) == (std::set<uint32_t>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}));
  CHECK(s.Load(path, kNoMsaa) && Warmed(s).size() == 10 && *Warmed(s).begin() == 100);
  // A launch with settings of its own none (2x): it warms the settings drawn most recently (no MSAA), and only them.
  CHECK(s.Load(path, 2 | 1ull << 16) && Warmed(s).size() == 10 && *Warmed(s).begin() == 100);
  // The same recipe drawn with both settings: an entry for each.
  Launch(path, kNoMsaa, {0}, s);
  CHECK(s.Load(path, kNoMsaa) && Warmed(s).count(0) == 1 && s.size() == 21);

  // Launches with 4x drawing recipes 0-4 only: 5-9 (and the other settings' entries) are dropped once they have not
  // been drawn for kUnusedLaunches launches; 0-4 stay. A warmed entry that is drawn (MarkDrawn) stays too.
  for (uint32_t i = 0; i < PipelineRecipeStore::kUnusedLaunches + 2; ++i) {
    CHECK(s.Load(path, kMsaa4));
    for (size_t index : s.warm()) {
      const uint32_t n = s.entry(index).recipe.depth_control;
      if (n == 3) s.MarkDrawn(index);  // warmed, then drawn
    }
    for (uint32_t n : {0u, 1u, 2u, 4u}) s.Record(Recipe(n), kVs, &kPs);
    CHECK(s.Save(path));
  }
  CHECK(s.Load(path, kMsaa4));
  std::printf("gfx_recipe_store_tests: after %u launches drawing 5 of the 4x recipes: %zu entries, %zu warmed, %zu "
              "dropped at this launch\n",
              PipelineRecipeStore::kUnusedLaunches + 2, s.size(), s.warm().size(), s.dropped());
  CHECK(Warmed(s) == (std::set<uint32_t>{0, 1, 2, 3, 4}));
  CHECK(s.size() == 5);
  // The dropped entries' shaders left the file with them.
  const auto small = std::filesystem::file_size(path);

  // The bound: more distinct recipes than kMaxEntries, drawn over launches; the most recently drawn stay.
  const uint32_t extra = uint32_t(PipelineRecipeStore::kMaxEntries) + 500;
  std::vector<uint32_t> first, second;
  for (uint32_t n = 0; n < extra / 2; ++n) first.push_back(10000 + n);
  for (uint32_t n = extra / 2; n < extra; ++n) second.push_back(10000 + n);
  Launch(path, kMsaa4, first, s);
  Launch(path, kMsaa4, second, s);
  CHECK(s.Load(path, kMsaa4));
  std::printf("gfx_recipe_store_tests: %u more recipes over two launches: %zu entries kept (bound %zu), %zu dropped\n",
              extra, s.size(), PipelineRecipeStore::kMaxEntries, s.dropped());
  CHECK(s.size() == PipelineRecipeStore::kMaxEntries);
  {
    size_t newest = 0;
    for (size_t i = 0; i < s.size(); ++i) newest += s.entry(i).last_launch == s.launch() - 1 ? 1 : 0;
    CHECK(newest == second.size());  // the last launch's are all kept
  }
  CHECK(std::filesystem::file_size(path) > small);

  // A store of the first format (no settings, no launches): its recipes become this launch's settings, drawn last
  // launch, and are warmed.
  {
    const std::string v1 = (dir / "v1.recipes").string();
    std::FILE* f = std::fopen(v1.c_str(), "wb");
    const char magic[8] = {'A', '3', '6', '0', 'R', 'C', 'P', '1'};
    const uint32_t bytes = sizeof(PipelineRecipe), shaders = 2, count = 3;
    std::fwrite(magic, 1, 8, f), std::fwrite(&bytes, 4, 1, f), std::fwrite(&shaders, 4, 1, f);
    for (uint32_t type : {0u, 1u}) {
      const uint64_t hash = type ? 2000 : 1000;
      const uint32_t words = 2, code[2] = {7, 8};
      std::fwrite(&type, 4, 1, f), std::fwrite(&hash, 8, 1, f), std::fwrite(&words, 4, 1, f), std::fwrite(code, 4, 2, f);
    }
    std::fwrite(&count, 4, 1, f);
    for (uint32_t n = 0; n < count; ++n) {
      const PipelineRecipe r = Recipe(n);
      std::fwrite(&r, sizeof(r), 1, f);
    }
    std::fclose(f);
    PipelineRecipeStore old;
    CHECK(old.Load(v1, kMsaa4));
    CHECK(old.size() == 3 && old.warm().size() == 3 && old.launch() == 1 && old.entry(0).last_launch == 0);
    CHECK(old.shader(0, 1000) && old.shader(0, 1000)->size() == 2);
    CHECK(old.Save(v1));
    PipelineRecipeStore again;
    CHECK(again.Load(v1, kMsaa4) && again.size() == 3 && again.launch() == 2);
  }

  // A store written before the texture specialization (128-byte recipes): read with the specialization zero (every
  // texture unsigned and 2D), its settings and launches kept.
  {
    const std::string old_path = (dir / "v2-128.recipes").string();
    std::FILE* f = std::fopen(old_path.c_str(), "wb");
    const char magic[8] = {'A', '3', '6', '0', 'R', 'C', 'P', '2'};
    const uint32_t bytes = 128, launch = 4, shaders = 0, count = 2;
    std::fwrite(magic, 1, 8, f), std::fwrite(&bytes, 4, 1, f), std::fwrite(&launch, 4, 1, f), std::fwrite(&shaders, 4, 1, f);
    std::fwrite(&count, 4, 1, f);
    for (uint32_t n = 0; n < count; ++n) {
      const PipelineRecipe r = Recipe(n);
      const uint64_t settings = kMsaa4;
      const uint32_t last = 4, pad = 0;
      std::fwrite(&r, bytes, 1, f), std::fwrite(&settings, 8, 1, f), std::fwrite(&last, 4, 1, f), std::fwrite(&pad, 4, 1, f);
    }
    std::fclose(f);
    PipelineRecipeStore old;
    CHECK(old.Load(old_path, kMsaa4));
    CHECK(old.size() == 2 && old.launch() == 5 && old.warm().size() == 2);
    for (uint32_t n = 0; n < 2; ++n) {
      PipelineRecipe expected = Recipe(n);
      std::memset(reinterpret_cast<char*>(&expected) + 128, 0, sizeof(expected) - 128);
      CHECK(std::memcmp(&old.entry(n).recipe, &expected, sizeof(expected)) == 0 && old.entry(n).last_launch == 4);
    }
    std::printf("gfx_recipe_store_tests: a store of 128-byte recipes read with the texture specialization zero\n");
  }

  // An unreadable file: an empty store, Load false.
  {
    const std::string bad = (dir / "bad.recipes").string();
    std::FILE* f = std::fopen(bad.c_str(), "wb");
    std::fwrite("A360RCP2", 1, 8, f);
    std::fclose(f);
    PipelineRecipeStore broken;
    CHECK(!broken.Load(bad, kMsaa4) && broken.size() == 0 && broken.warm().empty());
  }

  std::filesystem::remove_all(dir);
  std::printf("gfx_recipe_store_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
