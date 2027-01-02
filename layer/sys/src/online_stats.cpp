#include "any360/sys/online_stats.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <mutex>
#include <string>

#include "any360/sys/xam_messages.h"

namespace any360::sys::online {
namespace {

constexpr uint32_t kSpecBytes = 136, kSpecColumns = 64, kResultsBytes = 8, kViewBytes = 16, kRowBytes = 48,
                   kColumnBytes = 24, kWriteViewBytes = 12, kPropertyBytes = 24, kGamertagBytes = 16;
// Bounds on what a buffer names.
constexpr uint32_t kMostViews = 256, kMostProperties = 256, kMostBlobBytes = 4096;

constexpr uint32_t kXdbfMagic = 0x58444246, kXvc2Magic = 0x58564332, kXpbmMagic = 0x5850424D;
constexpr uint64_t kXvc2Id = kXvc2Magic;
constexpr uint16_t kMetadata = 1;

uint16_t Be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t Be64(const uint8_t* p) { return uint64_t(Be32(p)) << 32 | Be32(p + 4); }

// 'XVC2': magic, version, size, layout count (16 bits); a layout is {column count, extra count, 8 bytes}, its columns
// and extras of 32 bytes (property +4, column id +12, flags +16) and an 'XPBM' block (size +8, counted from +4); then
// the view count (16 bits) and 16 bytes a view (id +0, layout index +8).
StatsViews ParseXvc2(const uint8_t* data, size_t size) {
  if (size < 14 || Be32(data) != kXvc2Magic) return {};
  std::vector<std::vector<StatsViewColumn>> layouts(Be16(data + 12));
  size_t at = 14;
  for (auto& layout : layouts) {
    if (size - at < 12) return {};
    const size_t columns = Be16(data + at), records = columns + Be16(data + at + 2);
    at += 12;
    if ((size - at) / 32 < records) return {};
    for (size_t i = 0; i < columns; ++i) {
      const uint8_t* record = data + at + 32 * i;
      layout.push_back({Be16(record + 12), Be32(record + 4), Be16(record + 16)});
    }
    at += 32 * records;
    if (size - at < 12 || Be32(data + at) != kXpbmMagic) return {};
    const size_t block = size_t(Be32(data + at + 8)) + 4;
    if (block < 12 || block > size - at) return {};
    at += block;
  }
  if (size - at < 2) return {};
  const size_t count = Be16(data + at);
  at += 2;
  if ((size - at) / 16 < count) return {};
  StatsViews views;
  for (size_t i = 0; i < count; ++i) {
    const uint8_t* view = data + at + 16 * i;
    const size_t layout = Be16(view + 8);
    if (layout >= layouts.size()) return {};
    views.Add(Be32(view), layouts[layout]);
  }
  return views;
}

bool Integral(uint8_t type) {
  return type == kUserDataContext || type == kUserDataInt32 || type == kUserDataInt64 || type == kUserDataDateTime;
}
bool Real(uint8_t type) { return type == kUserDataDouble || type == kUserDataFloat; }
// A value of 4 bytes sits in the first 4 of the 8 value bytes.
int64_t Integer(const UserData& d) {
  return d.type == kUserDataContext || d.type == kUserDataInt32 ? int64_t(int32_t(d.value >> 32)) : int64_t(d.value);
}
double Number(const UserData& d) {
  return d.type == kUserDataFloat ? double(std::bit_cast<float>(uint32_t(d.value >> 32))) : std::bit_cast<double>(d.value);
}

UserData Join(const UserData& kept, const UserData& written, uint16_t how) {
  if (kept.type != written.type || !(Integral(written.type) || Real(written.type))) return written;
  UserData joined = written;
  switch (how) {
    case kStatsSum:
      if (written.type == kUserDataInt32) {
        joined.value = uint64_t(uint32_t(kept.value >> 32) + uint32_t(written.value >> 32)) << 32;
      } else if (written.type == kUserDataFloat) {
        const float sum = std::bit_cast<float>(uint32_t(kept.value >> 32)) +
                          std::bit_cast<float>(uint32_t(written.value >> 32));
        joined.value = uint64_t(std::bit_cast<uint32_t>(sum)) << 32;
      } else if (written.type == kUserDataDouble) {
        joined.value = std::bit_cast<uint64_t>(Number(kept) + Number(written));
      } else {
        joined.value = kept.value + written.value;
      }
      return joined;
    case kStatsMin:
      return (Integral(written.type) ? Integer(kept) < Integer(written) : Number(kept) < Number(written)) ? kept : written;
    case kStatsMax:
      return (Integral(written.type) ? Integer(kept) > Integer(written) : Number(kept) > Number(written)) ? kept : written;
    default:
      return written;
  }
}

int64_t Rating(const UserData& d) {
  if (Integral(d.type)) return Integer(d);
  if (!Real(d.type)) return 0;
  const double n = Number(d);
  return n >= -9.2e18 && n <= 9.2e18 ? int64_t(n) : 0;
}

UserData LoadData(Guest g, uint32_t at) {
  UserData d;
  d.type = g.Load8(at);
  if (d.type == kUserDataUnicode || d.type == kUserDataBinary) {
    const uint32_t bytes = g.Load32(at + 8), address = g.Load32(at + 12);
    if (bytes > kMostBlobBytes || (bytes && !address)) {
      d.type = kUserDataNull;
    } else if (bytes) {
      d.blob.assign(g.host(address), g.host(address) + bytes);
    }
  } else {
    d.value = g.Load64(at + 8);
  }
  return d;
}

// A UTF-16BE string's first 15 characters; one past ASCII becomes '?'.
std::string Gamertag(const std::vector<uint8_t>& text) {
  std::string name;
  for (size_t i = 0; i + 1 < text.size() && name.size() < kGamertagBytes - 1; i += 2) {
    const uint16_t c = Be16(text.data() + i);
    if (!c) break;
    name.push_back(c < 0x80 ? char(c) : '?');
  }
  return name;
}

void Zero(Guest g, uint32_t at, uint32_t bytes) { std::memset(g.host(at), 0, bytes); }

struct View {
  uint32_t id = 0;
  std::vector<uint16_t> columns;
  std::vector<StatsRow> rows;
};

}  // namespace

const std::vector<StatsViewColumn>* StatsViews::Find(uint32_t view) const {
  for (const auto& [id, columns] : views_) {
    if (id == view) return &columns;
  }
  return nullptr;
}

StatsViews ParseStatsViews(const uint8_t* spa, size_t size) {
  if (!spa || size < 24 || Be32(spa) != kXdbfMagic) return {};
  // XDBF: a 24-byte header, entries of 18 bytes (section, id, offset, length), free entries of 8, then the data.
  const uint32_t entries = Be32(spa + 8), used = Be32(spa + 12), free_entries = Be32(spa + 16);
  const uint64_t content = 24 + uint64_t(entries) * 18 + uint64_t(free_entries) * 8;
  if (used > entries || content > size) return {};
  for (uint32_t i = 0; i < used; ++i) {
    const uint8_t* entry = spa + 24 + size_t(i) * 18;
    if (Be16(entry) != kMetadata || Be64(entry + 2) != kXvc2Id) continue;
    const uint64_t at = content + Be32(entry + 10), length = Be32(entry + 14);
    if (at + length > size) return {};
    return ParseXvc2(spa + at, size_t(length));
  }
  return {};
}

uint32_t ReadStats(Guest g, uint32_t buffer, uint32_t length, const Stats& stats, const StatsConsole& console) {
  if (!buffer || length != 28) return xmsg::kHrSuccess;
  const uint32_t title = g.Load32(buffer), xuid_count = g.Load32(buffer + 4), xuids = g.Load32(buffer + 8),
                 count = g.Load32(buffer + 12), specs = g.Load32(buffer + 16), given = g.Load32(buffer + 20),
                 results = g.Load32(buffer + 24);
  if (!results || !specs) return xmsg::kHrSuccess;
  const uint64_t size = std::min<uint64_t>(given, 0x100000000ull - results);
  if (size < kResultsBytes) return xmsg::kHrSuccess;
  if (count > kMostViews || count > (size - kResultsBytes) / kViewBytes) {
    xmsg::LogLineOnce("xam: XUserReadStats with results too small for its views: answered with none");
    g.Store32(results, 0);
    g.Store32(results + 4, 0);
    return xmsg::kHrSuccess;
  }

  std::vector<uint64_t> asked;
  if (xuids && xuid_count <= size / kRowBytes) {
    for (uint32_t i = 0; i < xuid_count; ++i) asked.push_back(g.Load64(xuids + 8 * i));
  } else if (xuid_count) {
    xmsg::LogLineOnce("xam: XUserReadStats with XUIDs its results cannot hold: views answered with no rows");
  }

  std::vector<View> views(count);
  uint64_t needed = kResultsBytes + uint64_t(count) * kViewBytes;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t spec = specs + kSpecBytes * i;
    View& view = views[i];
    view.id = g.Load32(spec);
    const uint32_t columns = std::min(g.Load32(spec + 4), kSpecColumns);
    for (uint32_t c = 0; c < columns; ++c) view.columns.push_back(g.Load16(spec + 8 + 2 * c));
    if (!asked.empty()) view.rows = stats.Read(title ? title : console.title_id, view.id, asked);
    needed += uint64_t(view.rows.size()) * (kRowBytes + kColumnBytes * columns);
  }
  if (needed > size) {
    xmsg::LogLineOnce("xam: XUserReadStats with results too small for its rows: views answered with no rows");
    for (View& view : views) view.rows.clear();
    needed = kResultsBytes + uint64_t(count) * kViewBytes;
  }

  g.Store32(results, count);
  g.Store32(results + 4, results + kResultsBytes);
  uint32_t next = results + kResultsBytes + kViewBytes * count;
  uint64_t blob_at = needed;
  for (uint32_t i = 0; i < count; ++i) {
    const View& view = views[i];
    const uint32_t at = results + kResultsBytes + kViewBytes * i;
    const uint32_t rows = uint32_t(view.rows.size()), columns = uint32_t(view.columns.size());
    const uint32_t first = rows ? next : 0;
    g.Store32(at, view.id);
    g.Store32(at + 4, rows);
    g.Store32(at + 8, rows);
    g.Store32(at + 12, first);
    uint32_t column_at = next + kRowBytes * rows;
    for (uint32_t r = 0; r < rows; ++r) {
      const StatsRow& row = view.rows[r];
      const uint32_t out = first + kRowBytes * r;
      Zero(g, out, kRowBytes);
      g.Store64(out, row.xuid);
      g.Store64(out + 16, uint64_t(row.rating));
      std::memcpy(g.host(out + 24), row.gamertag.data(), std::min<size_t>(row.gamertag.size(), kGamertagBytes - 1));
      g.Store32(out + 40, columns);
      g.Store32(out + 44, columns ? column_at : 0);
      for (const uint16_t id : view.columns) {
        Zero(g, column_at, kColumnBytes);
        g.Store16(column_at, id);
        g.Store8(column_at + 8, kUserDataNull);
        const auto kept = std::find_if(row.columns.begin(), row.columns.end(),
                                       [&](const StatsColumn& c) { return c.id == id; });
        if (id != kStatsColumnRank && kept != row.columns.end()) {
          const UserData& d = kept->data;
          if (d.type != kUserDataUnicode && d.type != kUserDataBinary) {
            g.Store8(column_at + 8, d.type);
            g.Store64(column_at + 16, d.value);
          } else if (const uint64_t bytes = d.blob.size() + (d.type == kUserDataUnicode ? 2 : 0);
                     bytes <= size - blob_at) {
            g.Store8(column_at + 8, d.type);
            g.Store32(column_at + 16, uint32_t(d.blob.size()));
            if (bytes) {
              const uint32_t to = uint32_t(results + blob_at);
              g.Store32(column_at + 20, to);
              std::memcpy(g.host(to), d.blob.data(), d.blob.size());
              if (d.type == kUserDataUnicode) Zero(g, to + uint32_t(d.blob.size()), 2);
              blob_at = std::min<uint64_t>(size, (blob_at + bytes + 7) & ~uint64_t(7));
            }
          } else {
            xmsg::LogLineOnce("xam: XUserReadStats with no room for a string value: answered with none");
          }
        }
        column_at += kColumnBytes;
      }
    }
    next = column_at;
  }
  return xmsg::kHrSuccess;
}

uint32_t WriteStats(Guest g, uint32_t buffer, uint32_t length, Stats& stats, const StatsViews& schema,
                    const StatsConsole& console) {
  if (!buffer || length != 24) return xmsg::kHrSuccess;
  const uint64_t xuid = g.Load64(buffer + 8);
  const uint32_t count = g.Load32(buffer + 16), views = g.Load32(buffer + 20);
  if (!views || count > kMostViews) return xmsg::kHrSuccess;

  struct Written {
    uint32_t view = 0;
    const std::vector<StatsViewColumn>* columns = nullptr;
    std::vector<Property> properties;
  };
  std::vector<Written> written;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t view = views + kWriteViewBytes * i;
    const uint32_t id = g.Load32(view), property_count = g.Load32(view + 4), properties = g.Load32(view + 8);
    const std::vector<StatsViewColumn>* columns = schema.Find(id);
    if (!columns) {
      xmsg::LogLineOnce("xam: XSessionWriteStats for a view the title's stats views do not list: not kept");
      continue;
    }
    if (!properties || property_count > kMostProperties) continue;
    Written& w = written.emplace_back(Written{id, columns, {}});
    for (uint32_t p = 0; p < property_count; ++p) {
      const uint32_t at = properties + kPropertyBytes * p, property = g.Load32(at);
      if (std::none_of(columns->begin(), columns->end(),
                       [&](const StatsViewColumn& c) { return c.property == property; })) {
        continue;
      }
      std::erase_if(w.properties, [&](const Property& kept) { return kept.id == property; });
      w.properties.push_back({property, LoadData(g, at + 8)});
    }
  }

  static std::mutex merging;
  const std::lock_guard lock(merging);
  for (const Written& w : written) {
    StatsRow row;
    row.xuid = xuid;
    const std::vector<StatsRow> kept = stats.Read(console.title_id, w.view, {xuid});
    if (!kept.empty()) row = kept.front();

    bool changed = false;
    for (const StatsViewColumn& column : *w.columns) {
      const auto found = std::find_if(w.properties.begin(), w.properties.end(),
                                      [&](const Property& p) { return p.id == column.property; });
      const Property* property = found == w.properties.end() ? nullptr : &*found;
      if (!property || property->data.type == kUserDataNull) continue;
      const UserData& data = property->data;
      auto it = std::find_if(row.columns.begin(), row.columns.end(),
                             [&](const StatsColumn& c) { return c.id == column.column; });
      if (it == row.columns.end()) {
        row.columns.push_back({column.column, data});
        it = row.columns.end() - 1;
      } else {
        it->data = Join(it->data, data, column.flags & 0xF);
      }
      if (column.column == kStatsColumnRating) row.rating = Rating(it->data);
      if (column.column == kStatsColumnGamertag && data.type == kUserDataUnicode) row.gamertag = Gamertag(data.blob);
      changed = true;
    }
    if (!changed) continue;
    if (xuid == console.xuid) row.gamertag = std::string(console.gamertag.substr(0, kGamertagBytes - 1));
    stats.Write(console.title_id, w.view, row);
  }
  return xmsg::kHrSuccess;
}

uint32_t ResetStatsView(Guest g, uint32_t buffer, uint32_t length, Stats& stats, const StatsConsole& console) {
  if (!buffer || length != 8) return xmsg::kHrSuccess;
  const uint32_t user = g.Load32(buffer), view = g.Load32(buffer + 4);
  if (user == 0) {
    stats.Reset(console.title_id, view, console.xuid);
  } else {
    xmsg::LogLineOnce("xam: XUserResetStatsView for a user not signed in: nothing removed");
  }
  return xmsg::kHrSuccess;
}

uint32_t ModifySkill(Guest, uint32_t, uint32_t) {
  xmsg::LogLineOnce("xam: XSessionModifySkill: how the service rates players is not known: no skill kept");
  return xmsg::kHrSuccess;
}

}  // namespace any360::sys::online
