#include "any360/sys/online_search.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include "any360/sys/xam_messages.h"

namespace any360::sys::online {
namespace {

constexpr uint32_t kHeaderBytes = 8;  // XSESSION_SEARCHRESULT_HEADER
constexpr uint32_t kRecordBytes = 92, kPropertyBytes = 24, kContextBytes = 8;
constexpr uint32_t kSearchLength = 32, kSearchExLength = 36, kByIdLength = 20;
constexpr uint32_t kIdsLogged = 16;

// Where one result's variable data goes. `whole` false: the record alone, without properties nor contexts.
struct Place {
  bool whole = false;
  uint32_t properties = 0, contexts = 0;
  std::vector<uint32_t> blobs;  // one a string or binary property, in their order
};

bool HasBlob(const UserData& data) { return data.type == kUserDataUnicode || data.type == kUserDataBinary; }

uint64_t Align(uint64_t at, uint64_t to) { return (at + to - 1) & ~(to - 1); }

// Places `advert`'s data from `cursor` and moves it, when all of it ends at or before `end`.
Place PlaceData(const Advert& advert, uint64_t& cursor, uint64_t end) {
  Place place;
  uint64_t at = cursor;
  if (!advert.properties.empty()) {
    at = Align(at, 8);
    place.properties = uint32_t(at);
    at += uint64_t(kPropertyBytes) * advert.properties.size();
  }
  if (!advert.contexts.empty()) {
    at = Align(at, 4);
    place.contexts = uint32_t(at);
    at += uint64_t(kContextBytes) * advert.contexts.size();
  }
  for (const Property& property : advert.properties) {
    if (!HasBlob(property.data)) continue;
    at = Align(at, 2);
    place.blobs.push_back(uint32_t(at));
    at += uint64_t(property.data.blob.size()) + (property.data.type == kUserDataUnicode ? 2 : 0);
  }
  if (at > end) return {};
  place.whole = true;
  cursor = at;
  return place;
}

void WriteResult(Guest g, uint32_t record, const Advert& advert, const Place& place) {
  std::ranges::copy(advert.info, g.host(record));
  g.Store32(record + 60, advert.open_public);
  g.Store32(record + 64, advert.open_private);
  g.Store32(record + 68, advert.filled_public);
  g.Store32(record + 72, advert.filled_private);
  g.Store32(record + 76, place.whole ? uint32_t(advert.properties.size()) : 0);
  g.Store32(record + 80, place.whole ? uint32_t(advert.contexts.size()) : 0);
  g.Store32(record + 84, place.properties);
  g.Store32(record + 88, place.contexts);
  if (!place.whole) return;
  uint32_t at = place.properties;
  size_t blob = 0;
  for (const Property& property : advert.properties) {
    const UserData& data = property.data;
    g.Store32(at, property.id);
    g.Store32(at + 4, 0);
    g.Store64(at + 8, uint64_t(data.type) << 56);
    if (HasBlob(data)) {
      const uint32_t bytes = place.blobs[blob++], size = uint32_t(data.blob.size());
      g.Store32(at + 16, size);
      g.Store32(at + 20, bytes);
      std::ranges::copy(data.blob, g.host(bytes));
      if (data.type == kUserDataUnicode) g.Store16(bytes + size, 0);
    } else {
      g.Store64(at + 16, data.value);
    }
    at += kPropertyBytes;
  }
  at = place.contexts;
  for (const Context& context : advert.contexts) {
    g.Store32(at, context.id);
    g.Store32(at + 4, context.value);
    at += kContextBytes;
  }
}

// Writes the first `asked` of `found` that `size` holds: the layout is complete before the first write.
uint32_t Answer(Guest g, uint32_t results, uint32_t size, uint32_t asked, const std::vector<AdvertRef>& found) {
  if (!results) return xmsg::kHrSuccess;
  const uint64_t room = std::min<uint64_t>(size, 0x100000000ull - results);
  if (room < kHeaderBytes) return xmsg::kHrSuccess;
  const uint32_t count = uint32_t(std::min<uint64_t>(
      {uint64_t(asked), uint64_t(found.size()), (room - kHeaderBytes) / kRecordBytes}));
  uint64_t cursor = uint64_t(results) + kHeaderBytes + uint64_t(kRecordBytes) * count;
  std::vector<Place> places;
  places.reserve(count);
  for (uint32_t i = 0; i < count; ++i) places.push_back(PlaceData(*found[i], cursor, results + room));
  g.Store32(results, count);
  g.Store32(results + 4, count ? results + kHeaderBytes : 0);
  for (uint32_t i = 0; i < count; ++i) {
    if (!places[i].whole) {
      xmsg::LogLineOnce("online: session search results too small for a session's properties: sent without them");
    }
    WriteResult(g, results + kHeaderBytes + kRecordBytes * i, *found[i], places[i]);
  }
  return xmsg::kHrSuccess;
}

// The ids of `count` entries of `stride` bytes at `address`, the id first.
void AppendIds(Guest g, std::string& line, uint32_t address, uint32_t count, uint32_t stride) {
  if (!address || !count) {
    line += " none";
    return;
  }
  for (uint32_t i = 0; i < std::min(count, kIdsLogged); ++i) {
    char id[16];
    std::snprintf(id, sizeof id, " 0x%08X", g.Load32(address + stride * i));
    line += id;
  }
  if (count > kIdsLogged) line += " ...";
}

// Whether the query of `procedure` is logged for the first time: once each procedure below 256, once for all others.
bool FirstQuery(uint32_t procedure) {
  static std::array<std::atomic<bool>, 257> logged{};
  std::atomic<bool>& flag = logged[std::min<uint32_t>(procedure, 256)];
  return !flag.load(std::memory_order_relaxed) && !flag.exchange(true, std::memory_order_relaxed);
}

void LogQuery(Guest g, uint32_t buffer) {
  if (!FirstQuery(g.Load32(buffer))) return;
  std::string line = "online: session search procedure " + std::to_string(g.Load32(buffer)) + " not applied, properties";
  AppendIds(g, line, g.Load32(buffer + 16), g.Load16(buffer + 12), kPropertyBytes);
  line += ", contexts";
  AppendIds(g, line, g.Load32(buffer + 20), g.Load16(buffer + 14), kContextBytes);
  xmsg::LogLineOnce(line);
}

}  // namespace

uint32_t Search(Guest g, uint32_t buffer, uint32_t length, const Directory& directory, uint32_t title_id) {
  if (!buffer || length != kSearchLength) return xmsg::kHrSuccess;
  LogQuery(g, buffer);
  const uint32_t asked = g.Load32(buffer + 8);
  return Answer(g, g.Load32(buffer + 28), g.Load32(buffer + 24), asked, directory.Search(title_id, asked));
}

uint32_t SearchEx(Guest g, uint32_t buffer, uint32_t length, const Directory& directory, uint32_t title_id) {
  if (!buffer || length != kSearchExLength) return xmsg::kHrSuccess;
  LogQuery(g, buffer);
  const uint32_t users = g.Load32(buffer + 32);
  const uint32_t asked = g.Load32(buffer + 8);
  return Answer(g, g.Load32(buffer + 28), g.Load32(buffer + 24), asked, directory.Search(title_id, asked, users));
}

uint32_t SearchById(Guest g, uint32_t buffer, uint32_t length, const Directory& directory, uint32_t title_id) {
  if (!buffer || length != kByIdLength) return xmsg::kHrSuccess;
  SessionId id{};
  std::copy_n(g.host(buffer + 4), id.size(), id.begin());
  std::vector<AdvertRef> found;
  if (AdvertRef advert = directory.Find(id); advert && advert->title_id == title_id) {
    found.push_back(std::move(advert));
  }
  return Answer(g, g.Load32(buffer + 16), g.Load32(buffer + 12), 1, found);
}

}  // namespace any360::sys::online
