// The asset pack tool: makes a title's pack from its installed files, lists one, checks one against the files.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "any360/assets/converter.h"

namespace {

using namespace any360::assets;

int Usage() {
  std::printf(
      "any360_asset_pack convert GAME_DIR PACK [--only TEXT] [--threads N]\n"
      "any360_asset_pack list PACK\n"
      "any360_asset_pack verify PACK GAME_DIR\n"
      "GAME_DIR is only read. PACK must lie outside it.\n");
  return 2;
}

int Fail(const std::string& error) {
  std::printf("failed: %s\n", error.c_str());
  return 1;
}

// Whether `path` lies in `folder`.
bool Inside(const std::filesystem::path& path, const std::filesystem::path& folder) {
  std::error_code ignored;
  const auto relative = std::filesystem::weakly_canonical(path, ignored).lexically_relative(std::filesystem::weakly_canonical(folder, ignored));
  return !relative.empty() && *relative.begin() != "..";
}

int ConvertCommand(int argc, char** argv) {
  ConvertOptions options;
  for (int i = 4; i < argc; i += 2) {
    if (i + 1 == argc) return Usage();
    if (!std::strcmp(argv[i], "--only")) {
      options.only = argv[i + 1];
    } else if (!std::strcmp(argv[i], "--threads")) {
      options.threads = unsigned(std::max(1, std::atoi(argv[i + 1])));
    } else {
      return Usage();
    }
  }
  if (Inside(argv[3], argv[2])) return Fail("the pack would be written into the game's folder");
  ConvertReport r;
  std::string error;
  const bool written = ConvertZips(argv[2], argv[3], options, r, error);
  for (const std::string& m : r.messages) std::printf("%s\n", m.c_str());
  if (!written) return Fail(error);
  std::printf("%u archives: %u textures clean (%.1f MB from %.1f MB, %llu bytes of padding kept), %u other files left alone\n",
              r.archives, r.textures, double(r.clean_bytes) / 1e6, double(r.original_bytes) / 1e6,
              static_cast<unsigned long long>(r.padding_bytes), r.others);
  for (const auto& [why, n] : r.refused) std::printf("%u textures kept as they are: %s\n", n, why.c_str());
  if (r.failed) std::printf("%u not read: the title keeps using its own files for them\n", r.failed);
  return r.failed ? 1 : 0;
}

int List(const char* pack) {
  PackReader reader;
  std::string error;
  if (!reader.Open(pack, error)) return Fail(error);
  for (const PackEntry& e : reader.entries()) {
    const std::string_view archive = reader.String(reader.sources()[e.source].path_at), name = reader.String(e.name_at);
    const Codec* codec = FindCodec(e.codec);
    std::printf("%.*s\t%.*s\t%s\t%s\t%u\t%u\t%u\n", int(archive.size()), archive.data(), int(name.size()), name.data(),
                e.type == UnitType::kTexture ? "texture" : "original", codec ? codec->name() : "?", e.unit_bytes, e.clean_bytes, e.stored_bytes);
  }
  std::printf("%zu units of %zu archives\n", reader.entries().size(), reader.sources().size());
  return 0;
}

int Verify(const char* pack, const char* root) {
  VerifyReport r;
  std::string error;
  if (!VerifyZips(pack, root, r, error)) return Fail(error);
  for (const std::string& m : r.messages) std::printf("%s\n", m.c_str());
  std::printf("%u identical, %u different, %u stale, %u not read\n", r.same, r.different, r.stale, r.unread);
  return r.different || r.stale || r.unread ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 4 && !std::strcmp(argv[1], "convert")) return ConvertCommand(argc, argv);
  if (argc == 3 && !std::strcmp(argv[1], "list")) return List(argv[2]);
  if (argc == 4 && !std::strcmp(argv[1], "verify")) return Verify(argv[2], argv[3]);
  return Usage();
}
