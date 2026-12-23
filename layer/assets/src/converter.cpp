#include "any360/assets/converter.h"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

#include "any360/assets/turn10_textures.h"

namespace any360::assets {

namespace {

std::vector<std::string> ZipsUnder(const std::filesystem::path& root, const std::string& only, std::error_code& failed) {
  std::vector<std::string> paths;
  for (std::filesystem::recursive_directory_iterator it(root, failed), end; !failed && it != end; it.increment(failed)) {
    std::string extension = it->path().extension().string();
    for (char& c : extension) c = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
    if (extension != ".zip" || !it->is_regular_file()) continue;
    std::string relative = it->path().lexically_relative(root).generic_string();
    if (relative.find(only) != std::string::npos) paths.push_back(std::move(relative));
  }
  std::sort(paths.begin(), paths.end());
  return paths;
}

// One archive's units shared out to the workers, their results written in the archive's order.
struct Archive {
  Archive(std::filesystem::path p, std::string r, PackWriter& w, ConvertReport& c)
      : path(std::move(p)), relative(std::move(r)), writer(w), report(c) {}
  std::filesystem::path path;
  std::string relative;
  std::vector<size_t> textures;  // units
  PackWriter& writer;
  ConvertReport& report;
  std::mutex mutex;
  std::condition_variable turn;
  size_t taken = 0, written = 0;
  std::string write_error;
};

void Convert(Archive& a) {
  std::string error;
  const std::unique_ptr<Container> zip = OpenZip(a.path, error);
  std::vector<uint8_t> packed, unit, partner, clean, scratch, recipe_bytes, stored;
  const Codec& codec = *FindCodec(kStored);
  for (;;) {
    size_t mine;
    {
      std::lock_guard lock(a.mutex);
      if (a.taken == a.textures.size()) return;
      mine = a.taken++;
    }
    const size_t index = a.textures[mine];
    TextureRecipe recipe;
    std::string failure = zip ? "" : error, refusal;
    uint64_t padding = 0;
    if (zip && !zip->Unpack(index, packed, unit, failure) && failure.empty()) failure = "unpacking";
    if (failure.empty()) {
      if (ReadTurn10Texture(*zip, index, unit, recipe, packed, partner, refusal) == TextureKind::kTexture) {
        if (const char* why = ConvertTexture(unit, recipe, clean, scratch)) refusal = why;
      } else if (refusal.empty()) {
        refusal = "not a texture file";
      }
      if (refusal.empty()) {
        scratch.assign(unit.size(), 0xA5);
        RebuildTexture(recipe, clean.data(), 0, scratch);
        if (scratch != unit) refusal = "the rebuilt bytes differ";
      }
      recipe_bytes.clear(), stored.clear();
      if (refusal.empty()) {
        SaveRecipe(recipe, recipe_bytes);
        codec.Compress(clean, stored);
        padding = recipe.run_bytes.size();
      } else {
        codec.Compress(unit, stored);
      }
    }
    std::unique_lock lock(a.mutex);
    a.turn.wait(lock, [&] { return a.written == mine; });
    if (!failure.empty()) {
      ++a.report.failed;
      const std::string name = zip ? zip->units()[index].name : std::string("unit ") + std::to_string(index);
      a.report.messages.push_back(a.relative + ": " + name + ": not read: " + failure);
    } else {
      const ContainerUnit& u = zip->units()[index];
      const bool texture = refusal.empty();
      if (texture) {
        ++a.report.textures;
        a.report.original_bytes += unit.size(), a.report.clean_bytes += clean.size(), a.report.padding_bytes += padding;
      } else {
        ++a.report.refused[refusal];
        a.report.messages.push_back(a.relative + ": " + u.name + ": kept as it is: " + refusal);
      }
      if (a.write_error.empty()) {
        a.writer.Add(u.name, texture ? UnitType::kTexture : UnitType::kOpaque, {u.at, u.packed_bytes, u.unpacked_bytes, u.crc},
                     recipe_bytes, stored, uint32_t(texture ? clean.size() : unit.size()), codec, a.write_error);
      }
    }
    ++a.written;
    a.turn.notify_all();
  }
}

}  // namespace

bool ConvertZips(const std::filesystem::path& root, const std::filesystem::path& pack, const ConvertOptions& options,
                 ConvertReport& report, std::string& error) {
  report = {};
  std::error_code failed;
  const std::vector<std::string> paths = ZipsUnder(root, options.only, failed);
  if (failed) return error = "cannot list " + root.string() + ": " + failed.message(), false;
  PackWriter writer;
  if (!writer.Open(pack, error)) return false;
  for (const std::string& relative : paths) {
    std::string why;
    const std::unique_ptr<Container> zip = OpenZip(root / relative, why);
    if (!zip) {
      ++report.failed;
      report.messages.push_back(relative + ": not read: " + why);
      continue;
    }
    ++report.archives;
    Archive a(root / relative, relative, writer, report);
    for (size_t i = 0; i < zip->units().size(); ++i) {
      if (IsTurn10Texture(zip->units()[i].name)) {
        a.textures.push_back(i);
      } else {
        ++report.others;
      }
    }
    if (a.textures.empty()) continue;
    if (!writer.AddSource(relative, zip->file_bytes(), zip->index_hash(), error)) return false;
    const size_t count = std::clamp<size_t>(options.threads, 1, a.textures.size());
    std::vector<std::thread> threads;
    for (size_t i = 1; i < count; ++i) threads.emplace_back([&a] { Convert(a); });
    Convert(a);
    for (std::thread& t : threads) t.join();
    if (!a.write_error.empty()) return error = a.write_error, false;
  }
  return writer.Finish(error);
}

bool VerifyZips(const std::filesystem::path& pack, const std::filesystem::path& root, VerifyReport& report, std::string& error) {
  report = {};
  PackReader reader;
  if (!reader.Open(pack, error)) return false;
  std::vector<uint8_t> packed, original, rebuilt;
  PackUnit unit;
  for (size_t s = 0; s < reader.sources().size(); ++s) {
    const std::string relative(reader.String(reader.sources()[s].path_at));
    std::string why;
    const std::unique_ptr<Container> zip = OpenZip(root / relative, why);
    if (!zip || reader.CheckSource(relative, zip->file_bytes(), zip->index_hash()) != PackReader::Result::kOk) {
      const uint32_t units = uint32_t(std::count_if(reader.entries().begin(), reader.entries().end(), [&](const PackEntry& e) { return e.source == s; }));
      (zip ? report.stale : report.unread) += units;
      report.messages.push_back(relative + ": " + (zip ? "changed since the pack was made" : why));
      continue;
    }
    for (size_t i = 0; i < zip->units().size(); ++i) {
      const ContainerUnit& u = zip->units()[i];
      const UnitSource source{u.at, u.packed_bytes, u.unpacked_bytes, u.crc};
      PackReader::Result result;
      const PackEntry* e = reader.Find(relative, u.name, &source, result);
      if (!e && result == PackReader::Result::kMissing) continue;
      if (!e) {
        ++report.stale;
        report.messages.push_back(relative + ": " + u.name + ": " + ResultName(result));
        continue;
      }
      if (!zip->Unpack(i, packed, original, why)) {
        ++report.unread;
        report.messages.push_back(relative + ": " + u.name + ": " + why);
        continue;
      }
      result = reader.Load(*e, unit);
      rebuilt.assign(original.size(), 0xA5);
      if (result == PackReader::Result::kOk && unit.bytes == original.size() && unit.Read(0, rebuilt) && rebuilt == original) {
        ++report.same;
      } else {
        ++report.different;
        report.messages.push_back(relative + ": " + u.name + ": " + (result == PackReader::Result::kOk ? "different bytes" : ResultName(result)));
      }
    }
  }
  return true;
}

}  // namespace any360::assets
