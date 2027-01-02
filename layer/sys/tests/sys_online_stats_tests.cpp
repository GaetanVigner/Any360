// The statistics messages over an in-memory online::Stats: XSessionWriteStats (0xB0025) through a title's stats views
// (an SPA's 'XVC2' entry built here), XUserReadStats (0xB0021) byte for byte and walked by its view, row and column
// strides, results too small, XUserResetStatsView (0xB0020) and XSessionModifySkill (0xB001F); then the four through
// the XGI table.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "any360/sys/guest.h"
#include "any360/sys/online.h"
#include "any360/sys/online_stats.h"
#include "any360/sys/xam.h"
#include "any360/sys/xam_messages.h"

using namespace any360::sys;
using namespace any360::sys::online;

namespace {

int g_failures = 0;
#define CHECK(condition)                                              \
  do {                                                                \
    if (!(condition)) {                                               \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);     \
      ++g_failures;                                                   \
    }                                                                 \
  } while (0)

std::vector<uint8_t> g_memory(0x20000);
const Guest g{g_memory.data()};
std::vector<std::string> g_log;

constexpr uint32_t kTitle = 0x4D5307DC, kOtherTitle = 0x41560855;
constexpr uint64_t kXuid = 0xE000000000000001ull, kRemote = 0x0009000000000042ull;
constexpr uint32_t kMessage = 0x100, kXuids = 0x200, kSpecs = 0x1000, kWriteViews = 0x3000, kProperties = 0x4000,
                   kText = 0x6000, kResults = 0x8000;
constexpr uint32_t kResultsBytes = 0x4000;
constexpr uint8_t kFill = 0xCD;

constexpr uint32_t kRankProperty = 0x10008001, kGamertagProperty = 0x40008002, kRatingProperty = 0x20000003,
                   kLastProperty = 0x10000004, kSumProperty = 0x10000005, kMinProperty = 0x20000006,
                   kStringProperty = 0x40000007;

const StatsConsole kConsole{kTitle, kXuid, "Player"};

// --- The SPA.

void Put(std::vector<uint8_t>& out, uint64_t value, int bytes) {
  for (int i = bytes - 1; i >= 0; --i) out.push_back(uint8_t(value >> (8 * i)));
}

void Layout(std::vector<uint8_t>& out, const std::vector<StatsViewColumn>& columns, uint32_t extras) {
  Put(out, columns.size(), 2);
  Put(out, extras, 2);
  Put(out, 0, 8);
  auto record = [&](uint32_t property, uint16_t column, uint16_t flags) {
    Put(out, 0x20, 4);
    Put(out, property, 4);
    Put(out, 0, 4);
    Put(out, column, 2);
    Put(out, 0, 2);
    Put(out, flags, 2);
    Put(out, 0, 2);
    Put(out, 0, 8);
    Put(out, 0, 4);
  };
  for (const StatsViewColumn& c : columns) record(c.property, c.column, c.flags);
  for (uint32_t i = 0; i < extras; ++i) record(0, 0, 0x8001);
  Put(out, 0x5850424D, 4);  // 'XPBM'
  Put(out, 1, 4);
  Put(out, 16, 4);
  Put(out, 0, 8);
}

// Views 1 and 2 with the same seven columns, view 0xFFFF0000 with none.
std::vector<uint8_t> Spa() {
  std::vector<uint8_t> views;
  Put(views, 0x58564332, 4);  // 'XVC2'
  Put(views, 1, 4);
  Put(views, 0, 4);
  Put(views, 2, 2);
  Layout(views,
         {{kStatsColumnRank, kRankProperty, 0x8001},
          {kStatsColumnGamertag, kGamertagProperty, 0x8001},
          {kStatsColumnRating, kRatingProperty, 0x800B},
          {1, kLastProperty, 0x8001},
          {2, kSumProperty, 0x8003},
          {3, kMinProperty, 0x8009},
          {4, kStringProperty, 0x8001}},
         1);
  Layout(views, {}, 0);
  Put(views, 3, 2);
  const std::vector<std::pair<uint32_t, uint32_t>> entries{{1, 0}, {2, 0}, {0xFFFF0000u, 1}};
  for (const auto& [id, layout] : entries) {
    Put(views, id, 4);
    Put(views, 0, 4);
    Put(views, layout, 2);
    Put(views, 0, 2);
    Put(views, 0, 4);
  }

  std::vector<uint8_t> spa;
  Put(spa, 0x58444246, 4);  // 'XDBF'
  Put(spa, 0x10000, 4);
  Put(spa, 1, 4);  // entries
  Put(spa, 1, 4);  // used
  Put(spa, 0, 4);  // free entries
  Put(spa, 0, 4);
  Put(spa, 1, 2);  // metadata
  Put(spa, 0x58564332, 8);
  Put(spa, 0, 4);
  Put(spa, views.size(), 4);
  spa.insert(spa.end(), views.begin(), views.end());
  return spa;
}

StatsViews Views() {
  const std::vector<uint8_t> spa = Spa();
  return ParseStatsViews(spa.data(), spa.size());
}

// --- The messages, as the XDK wrappers build them.

struct Value {
  uint32_t property;
  uint8_t type;
  uint64_t value;  // the 8 value bytes
};
Value Int32(uint32_t property, int32_t v) { return {property, kUserDataInt32, uint64_t(uint32_t(v)) << 32}; }
Value Int64(uint32_t property, int64_t v) { return {property, kUserDataInt64, uint64_t(v)}; }

uint32_t Send(uint32_t id, uint32_t length) { return xmsg::Dispatch(g, xmsg::kAppXgi, id, kMessage, length); }

size_t Lines(const char* text) {
  size_t n = 0;
  for (const std::string& line : g_log) n += line.find(text) != std::string::npos;
  return n;
}
void ClearLog() {
  g_log.clear();
  xmsg::SetLog([](const std::string& line) { g_log.push_back(line); });
}

struct Written {
  uint32_t view;
  std::vector<Value> values;
};

void BuildWrite(uint64_t xuid, const std::vector<Written>& views) {
  uint32_t property = kProperties;
  for (size_t i = 0; i < views.size(); ++i) {
    const uint32_t view = kWriteViews + 12 * uint32_t(i);
    g.Store32(view, views[i].view);
    g.Store32(view + 4, uint32_t(views[i].values.size()));
    g.Store32(view + 8, property);
    for (const Value& v : views[i].values) {
      std::memset(g.host(property), 0, 24);
      g.Store32(property, v.property);
      g.Store8(property + 8, v.type);
      g.Store64(property + 16, v.value);
      property += 24;
    }
  }
  g.Store32(kMessage, 0x12345678);  // the session object
  g.Store32(kMessage + 4, 0);
  g.Store64(kMessage + 8, xuid);
  g.Store32(kMessage + 16, uint32_t(views.size()));
  g.Store32(kMessage + 20, kWriteViews);
}

uint32_t Write(Stats& stats, uint64_t xuid, const std::vector<Written>& views) {
  BuildWrite(xuid, views);
  const std::vector<uint8_t> before = g_memory;
  const uint32_t result = WriteStats(g, kMessage, 24, stats, Views(), kConsole);
  CHECK(g_memory == before);
  return result;
}

struct Spec {
  uint32_t view;
  std::vector<uint16_t> columns;
};

void BuildRead(const std::vector<uint64_t>& xuids, const std::vector<Spec>& specs, uint32_t size = kResultsBytes,
               uint32_t title = 0) {
  std::memset(g.host(kResults), kFill, kResultsBytes);
  for (size_t i = 0; i < xuids.size(); ++i) g.Store64(kXuids + 8 * uint32_t(i), xuids[i]);
  for (size_t i = 0; i < specs.size(); ++i) {
    const uint32_t at = kSpecs + 136 * uint32_t(i);
    std::memset(g.host(at), 0, 136);
    g.Store32(at, specs[i].view);
    g.Store32(at + 4, uint32_t(specs[i].columns.size()));
    for (size_t c = 0; c < specs[i].columns.size(); ++c) g.Store16(at + 8 + 2 * uint32_t(c), specs[i].columns[c]);
  }
  g.Store32(kMessage, title);
  g.Store32(kMessage + 4, uint32_t(xuids.size()));
  g.Store32(kMessage + 8, kXuids);
  g.Store32(kMessage + 12, uint32_t(specs.size()));
  g.Store32(kMessage + 16, kSpecs);
  g.Store32(kMessage + 20, size);
  g.Store32(kMessage + 24, kResults);
}

uint32_t Read(const Stats& stats, const std::vector<uint64_t>& xuids, const std::vector<Spec>& specs,
              uint32_t size = kResultsBytes, uint32_t title = 0) {
  BuildRead(xuids, specs, size, title);
  return ReadStats(g, kMessage, 28, stats, kConsole);
}

// --- Reading back as a title does: views 16 bytes apart, rows 48, columns 24.

struct Column {
  uint16_t id;
  uint8_t type;
  uint64_t value;
};
struct Row {
  uint64_t xuid;
  uint32_t rank;
  int64_t rating;
  std::string gamertag;
  std::vector<Column> columns;
};

std::vector<Row> Walk(uint32_t view_index = 0) {
  const uint32_t view = g.Load32(kResults + 4) + 16 * view_index;
  const uint32_t count = g.Load32(view + 8), rows = g.Load32(view + 12);
  std::vector<Row> out;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t at = rows + 48 * i;
    Row row{g.Load64(at), g.Load32(at + 8), int64_t(g.Load64(at + 16)),
            std::string(reinterpret_cast<const char*>(g.host(at + 24))), {}};
    const uint32_t columns = g.Load32(at + 40), first = g.Load32(at + 44);
    for (uint32_t c = 0; c < columns; ++c) {
      const uint32_t column = first + 24 * c;
      row.columns.push_back({g.Load16(column), g.Load8(column + 8), g.Load64(column + 16)});
    }
    out.push_back(std::move(row));
  }
  return out;
}

bool Untouched(uint32_t from) {
  for (uint32_t i = from; i < kResultsBytes; ++i) {
    if (g_memory[kResults + i] != kFill) return false;
  }
  return true;
}

// --- Tests.

void Parses() {
  const StatsViews views = Views();
  CHECK(views.size() == 3);
  CHECK(views.Find(1) && views.Find(1)->size() == 7);
  CHECK(views.Find(2) && views.Find(2)->size() == 7);
  CHECK(views.Find(0xFFFF0000u) && views.Find(0xFFFF0000u)->empty());
  CHECK(!views.Find(9));
  if (views.Find(1) && views.Find(1)->size() == 7) {
    const StatsViewColumn& rating = (*views.Find(1))[2];
    CHECK(rating.column == kStatsColumnRating && rating.property == kRatingProperty && rating.flags == 0x800B);
  }
  const std::vector<uint8_t> spa = Spa();
  CHECK(ParseStatsViews(spa.data(), spa.size() - 1).size() == 0);
  CHECK(ParseStatsViews(spa.data(), 23).size() == 0);
  CHECK(ParseStatsViews(nullptr, 0).size() == 0);
}

// XUserReadStats' row in today's table answers no rows after a write.
void WriteThenReadEveryByte() {
  MemoryStats stats;
  CHECK(Write(stats, kXuid, {{1, {Int64(kRatingProperty, 700), Int32(kLastProperty, -5)}}}) == xmsg::kHrSuccess);
  CHECK(Read(stats, {kRemote, kXuid}, {{1, {1, kStatsColumnRating, 99}}}) == xmsg::kHrSuccess);

  std::vector<uint8_t> want;
  Put(want, 1, 4);              // views
  Put(want, kResults + 8, 4);
  Put(want, 1, 4);              // view id
  Put(want, 1, 4);              // total rows
  Put(want, 1, 4);              // rows
  Put(want, kResults + 24, 4);
  Put(want, kXuid, 8);
  Put(want, 0, 4);              // rank
  Put(want, 0, 4);
  Put(want, 700, 8);            // rating
  for (const char c : std::string("Player")) want.push_back(uint8_t(c));
  for (int i = 0; i < 10; ++i) want.push_back(0);
  Put(want, 3, 4);              // columns
  Put(want, kResults + 72, 4);
  const auto column = [&](uint16_t id, uint8_t type, uint64_t value) {
    Put(want, id, 2);
    Put(want, 0, 6);
    want.push_back(type);
    Put(want, 0, 7);
    Put(want, value, 8);
  };
  column(1, kUserDataInt32, uint64_t(0xFFFFFFFBu) << 32);
  column(kStatsColumnRating, kUserDataInt64, 700);
  column(99, kUserDataNull, 0);
  CHECK(want.size() == 144);
  CHECK(std::memcmp(g.host(kResults), want.data(), want.size()) == 0);
  CHECK(Untouched(144));
}

void Aggregates() {
  MemoryStats stats;
  Write(stats, kXuid, {{1, {Int64(kRatingProperty, 50), Int32(kLastProperty, 1), Int32(kSumProperty, 10),
                            Int64(kMinProperty, 900)}}});
  Write(stats, kXuid, {{1, {Int64(kRatingProperty, 40), Int32(kLastProperty, 2), Int32(kSumProperty, -3),
                            Int64(kMinProperty, -1)}}});
  Read(stats, {kXuid}, {{1, {1, 2, 3}}});
  std::vector<Row> rows = Walk();
  CHECK(rows.size() == 1);
  if (rows.size() == 1 && rows[0].columns.size() == 3) {
    CHECK(rows[0].rating == 50);
    CHECK(rows[0].columns[0].value == uint64_t(2) << 32);
    CHECK(rows[0].columns[1].value == uint64_t(7) << 32);
    CHECK(int64_t(rows[0].columns[2].value) == -1);
  } else {
    CHECK(false);
  }
  // A write without the rating property keeps the rating.
  Write(stats, kXuid, {{1, {Int32(kLastProperty, 3)}}});
  Read(stats, {kXuid}, {{1, {1}}});
  rows = Walk();
  CHECK(rows.size() == 1 && rows[0].rating == 50);
}

// A spec's column order, two views, a remote player's row, a row the view has no column for.
void ViewsAndPlayers() {
  MemoryStats stats;
  Write(stats, kXuid, {{1, {Int32(kLastProperty, 11)}}, {2, {Int32(kLastProperty, 22), Int32(kSumProperty, 5)}}});
  Write(stats, kRemote, {{1, {Int32(kLastProperty, 33)}}});
  Read(stats, {kRemote, kXuid}, {{2, {2, 1}}, {1, {1}}, {7, {1}}});
  CHECK(g.Load32(kResults) == 3);
  const std::vector<Row> second = Walk(0), first = Walk(1), none = Walk(2);
  CHECK(second.size() == 1 && second[0].xuid == kXuid);
  if (second.size() == 1 && second[0].columns.size() == 2) {
    CHECK(second[0].columns[0].id == 2 && second[0].columns[0].value == uint64_t(5) << 32);
    CHECK(second[0].columns[1].id == 1 && second[0].columns[1].value == uint64_t(22) << 32);
  } else {
    CHECK(false);
  }
  CHECK(first.size() == 2 && first[0].xuid == kRemote && first[0].gamertag.empty() && first[1].xuid == kXuid);
  CHECK(none.empty());
  const uint32_t view = g.Load32(kResults + 4) + 32;
  CHECK(g.Load32(view) == 7 && g.Load32(view + 4) == 0 && g.Load32(view + 8) == 0 && g.Load32(view + 12) == 0);
}

void NotKept() {
  MemoryStats stats;
  g_log.clear();
  xmsg::SetLog([](const std::string& line) { g_log.push_back(line); });
  CHECK(Write(stats, kXuid, {{9, {Int32(kLastProperty, 1)}}}) == xmsg::kHrSuccess);
  CHECK(g_log.size() == 1);
  CHECK(Write(stats, kXuid, {{0xFFFF0000u, {Int32(kLastProperty, 1)}}, {1, {Int32(0x10000099, 1)}}}) ==
        xmsg::kHrSuccess);
  CHECK(stats.Read(kTitle, 9, {kXuid}).empty());
  CHECK(stats.Read(kTitle, 0xFFFF0000u, {kXuid}).empty());
  CHECK(stats.Read(kTitle, 1, {kXuid}).empty());
}

// Rows kept with ranks are read back unranked, each view's total the rows it returns, the rank column without a value.
void NoRanking() {
  MemoryStats stats;
  const uint64_t xuids[] = {kXuid, kRemote, kRemote + 1};
  uint32_t rank = 1;
  for (const uint64_t xuid : xuids) {
    StatsRow row;
    row.xuid = xuid;
    row.rank = rank++;
    row.columns = {{kStatsColumnRank, {kUserDataInt32, uint64_t(7) << 32, {}}}};
    stats.Write(kTitle, 1, row);
  }
  CHECK(Read(stats, {kXuid, kRemote, kRemote + 1, kRemote + 2}, {{1, {kStatsColumnRank}}}) == xmsg::kHrSuccess);
  const uint32_t view = g.Load32(kResults + 4);
  CHECK(g.Load32(view + 4) == 3 && g.Load32(view + 8) == 3);
  const std::vector<Row> rows = Walk();
  CHECK(rows.size() == 3);
  for (const Row& row : rows) {
    CHECK(row.rank == 0);
    CHECK(row.columns.size() == 1 && row.columns[0].type == kUserDataNull && row.columns[0].value == 0);
  }
}

// The title id of the buffer; 0 is the running title.
void TitleIds() {
  MemoryStats stats;
  Write(stats, kXuid, {{1, {Int32(kLastProperty, 1)}}});
  Read(stats, {kXuid}, {{1, {1}}}, kResultsBytes, kTitle);
  CHECK(Walk().size() == 1);
  Read(stats, {kXuid}, {{1, {1}}}, kResultsBytes, kOtherTitle);
  CHECK(Walk().empty());
}

void Strings() {
  MemoryStats stats;
  const uint8_t text[] = {0, 'G', 0, 'o', 0, 0};
  std::memcpy(g.host(kText), text, sizeof text);
  const uint64_t string = uint64_t(sizeof text) << 32 | kText;
  Write(stats, kRemote, {{1, {{kStringProperty, kUserDataUnicode, string},
                              {kGamertagProperty, kUserDataUnicode, string}}}});
  // 8 + 16 + 48 + 24 bytes of structures, the string after them and a wide NUL after the string.
  Read(stats, {kRemote}, {{1, {4}}}, uint32_t(96 + sizeof text + 2));
  std::vector<Row> rows = Walk();
  CHECK(rows.size() == 1 && rows[0].gamertag == "Go");
  if (rows.size() == 1 && rows[0].columns.size() == 1) {
    CHECK(rows[0].columns[0].type == kUserDataUnicode);
    CHECK(rows[0].columns[0].value == (uint64_t(sizeof text) << 32 | (kResults + 96)));
    CHECK(std::memcmp(g.host(kResults + 96), text, sizeof text) == 0);
    CHECK(g.Load16(kResults + 96 + sizeof text) == 0);
  } else {
    CHECK(false);
  }
  CHECK(Untouched(96 + sizeof text + 2));
  Read(stats, {kRemote}, {{1, {4}}}, uint32_t(96 + sizeof text));
  rows = Walk();
  CHECK(rows.size() == 1 && rows[0].columns.size() == 1 && rows[0].columns[0].type == kUserDataNull);
  CHECK(Untouched(96));
  Read(stats, {kRemote}, {{1, {4}}}, 96);
  rows = Walk();
  CHECK(rows.size() == 1 && rows[0].columns.size() == 1 && rows[0].columns[0].type == kUserDataNull);
  CHECK(Untouched(96));
}

void TooSmall() {
  MemoryStats stats;
  Write(stats, kXuid, {{1, {Int32(kLastProperty, 1)}}});
  // The views do not fit: no view.
  CHECK(Read(stats, {kXuid}, {{1, {1}}, {2, {1}}}, 39) == xmsg::kHrSuccess);
  CHECK(g.Load32(kResults) == 0 && g.Load32(kResults + 4) == 0 && Untouched(8));
  // The rows do not fit: the views, without rows.
  CHECK(Read(stats, {kXuid}, {{1, {1}}}, 95) == xmsg::kHrSuccess);
  CHECK(g.Load32(kResults) == 1 && g.Load32(kResults + 4) == kResults + 8);
  CHECK(g.Load32(kResults + 8) == 1 && g.Load32(kResults + 12) == 0);
  CHECK(g.Load32(kResults + 16) == 0 && g.Load32(kResults + 20) == 0 && Untouched(24));
  // The second view's rows overflow: neither view has rows.
  Write(stats, kXuid, {{2, {Int32(kLastProperty, 2)}}});
  Read(stats, {kXuid}, {{1, {1}}, {2, {1}}}, 183);
  CHECK(Walk(0).empty() && Walk(1).empty() && Untouched(40));
  // Exactly enough.
  Read(stats, {kXuid}, {{1, {1}}}, 96);
  CHECK(Walk().size() == 1 && Untouched(96));
  // Under the header: nothing.
  Read(stats, {kXuid}, {{1, {1}}}, 7);
  CHECK(Untouched(0));
}

void Resets() {
  MemoryStats stats;
  Write(stats, kXuid, {{1, {Int32(kLastProperty, 1)}}, {2, {Int32(kLastProperty, 2)}}});
  g.Store32(kMessage, 1);  // a user not signed in
  g.Store32(kMessage + 4, 1);
  std::vector<uint8_t> before = g_memory;
  CHECK(ResetStatsView(g, kMessage, 8, stats, kConsole) == xmsg::kHrSuccess);
  CHECK(g_memory == before);
  CHECK(stats.Read(kTitle, 1, {kXuid}).size() == 1);
  g.Store32(kMessage, 0);
  before = g_memory;
  CHECK(ResetStatsView(g, kMessage, 8, stats, kConsole) == xmsg::kHrSuccess);
  CHECK(g_memory == before);
  CHECK(stats.Read(kTitle, 1, {kXuid}).empty());
  CHECK(stats.Read(kTitle, 2, {kXuid}).size() == 1);
}

void Skill() {
  g_log.clear();
  xmsg::SetLog([](const std::string& line) { g_log.push_back(line); });
  const std::vector<uint8_t> before = g_memory;
  CHECK(ModifySkill(g, kMessage, 24) == xmsg::kHrSuccess);
  CHECK(ModifySkill(g, kMessage, 24) == xmsg::kHrSuccess);
  CHECK(g_memory == before);
  CHECK(g_log.size() == 1);
}

// XUserReadStats (0xB0021), XUserResetStatsView (0xB0020), XSessionModifySkill (0xB001F) and XSessionWriteStats
// (0xB0025) of a title without an SPA, through the XGI table over the console's rows.
void TableWithoutSpa() {
  XamState().title().xex_header = 0;
  MemoryStats store;
  Online().stats = &store;
  Stats& stats = store;
  const uint64_t xuid = XamState().title().xuid;
  StatsRow row;
  row.xuid = xuid;
  row.rating = 12;
  row.columns = {{1, {kUserDataInt32, uint64_t(5) << 32, {}}}};
  stats.Write(0, 5, row);

  BuildRead({xuid}, {{5, {1}}});
  CHECK(Send(0xB0021, 28) == xmsg::kHrSuccess);
  std::vector<Row> rows = Walk();
  CHECK(rows.size() == 1 && rows[0].rating == 12 && rows[0].columns.size() == 1 &&
        rows[0].columns[0].value == uint64_t(5) << 32);

  g.Store32(kMessage, 0);
  g.Store32(kMessage + 4, 5);
  CHECK(Send(0xB0020, 8) == xmsg::kHrSuccess);
  CHECK(stats.Read(0, 5, {xuid}).empty());

  ClearLog();
  CHECK(Send(0xB001F, 24) == xmsg::kHrSuccess);
  CHECK(Lines("XSessionModifySkill: how the service rates players") == 1);

  ClearLog();
  BuildWrite(xuid, {{5, {Int32(kLastProperty, 1)}}});
  CHECK(Send(0xB0025, 24) == xmsg::kHrSuccess);
  CHECK(Lines("XSessionWriteStats for a view the title's stats views do not list") == 1);
  CHECK(stats.Read(0, 5, {xuid}).empty());
  Online().stats = nullptr;
}

// With no stats store (the default) the four messages answer as a console that keeps no stats: XUserReadStats
// (0xB0021) each view with no rows, XUserResetStatsView (0xB0020), XSessionModifySkill (0xB001F) and
// XSessionWriteStats (0xB0025) success, nothing written, no line but the table's own.
void TableOff() {
  CHECK(Online().stats == nullptr);
  XamState().title().xex_header = 0;
  const uint64_t xuid = XamState().title().xuid;
  BuildRead({xuid}, {{5, {1}}, {9, {1, 2}}});
  CHECK(Send(0xB0021, 28) == xmsg::kHrSuccess);
  CHECK(g.Load32(kResults) == 2 && g.Load32(kResults + 4) == kResults + 8);
  for (uint32_t i = 0; i < 2; ++i) {
    const uint32_t view = kResults + 8 + 16 * i;
    CHECK(g.Load32(view) == (i ? 9u : 5u));
    CHECK(g.Load32(view + 4) == 0 && g.Load32(view + 8) == 0 && g.Load32(view + 12) == 0);
  }
  CHECK(Untouched(8 + 2 * 16));

  ClearLog();
  g.Store32(kMessage, 0);
  g.Store32(kMessage + 4, 5);
  std::vector<uint8_t> before = g_memory;
  CHECK(Send(0xB0020, 8) == xmsg::kHrSuccess);
  CHECK(Send(0xB001F, 24) == xmsg::kHrSuccess);
  CHECK(g_memory == before);
  BuildWrite(xuid, {{5, {Int32(kLastProperty, 1)}}});
  before = g_memory;
  CHECK(Send(0xB0025, 24) == xmsg::kHrSuccess);
  CHECK(g_memory == before);
  CHECK(Lines("no source for the console's answer, kept as before") == g_log.size());
}

// XSessionWriteStats (0xB0025) through the table takes the views of the running title's SPA, found through its XEX
// header: the execution info's title id and the resource named after it.
void TableWithSpa() {
  MemoryStats store;
  Online().stats = &store;
  constexpr uint32_t kXex = 0xD000, kSpa = 0xE000;
  std::memset(g.host(kXex), 0, 0x400);
  g.Store32(kXex + 0x14, 2);
  g.Store32(kXex + 0x18, 0x00040006);  // execution info, at an offset
  g.Store32(kXex + 0x1C, 0x100);
  g.Store32(kXex + 0x20, 0x000002FF);  // resource info, at an offset
  g.Store32(kXex + 0x24, 0x200);
  g.Store32(kXex + 0x100 + 12, kTitle);
  const std::vector<uint8_t> spa = Spa();
  std::memcpy(g.host(kSpa), spa.data(), spa.size());
  g.Store32(kXex + 0x200, 4 + 16);
  std::memcpy(g.host(kXex + 0x204), "4D5307DC", 8);
  g.Store32(kXex + 0x20C, kSpa);
  g.Store32(kXex + 0x210, uint32_t(spa.size()));
  XamState().title().xex_header = kXex;
  const uint64_t xuid = XamState().title().xuid;

  // The resource info not there yet: nothing kept, and the title's views not settled by it.
  g.Store32(kXex + 0x14, 1);
  BuildWrite(xuid, {{1, {Int32(kLastProperty, 9)}}});
  CHECK(Send(0xB0025, 24) == xmsg::kHrSuccess);
  CHECK(store.Read(kTitle, 1, {xuid}).empty());
  g.Store32(kXex + 0x14, 2);

  BuildWrite(xuid, {{1, {Int32(kLastProperty, 9)}}});
  CHECK(Send(0xB0025, 24) == xmsg::kHrSuccess);
  const std::vector<StatsRow> rows = store.Read(kTitle, 1, {xuid});
  CHECK(rows.size() == 1 && rows[0].gamertag == XamState().title().gamertag && rows[0].columns.size() == 1 &&
        rows[0].columns[0].id == 1 && rows[0].columns[0].data.value == uint64_t(9) << 32);
  XamState().title().xex_header = 0;
  Online().stats = nullptr;
}

}  // namespace

// The in-memory store keeps at most kMaxStatsRows rows: a new one past it is dropped, a kept one still updates.
void StoreCapped() {
  online::MemoryStats store;
  const size_t cap = online::MemoryStats::kMaxStatsRows;
  for (uint64_t xuid = 1; xuid <= cap + 1; ++xuid) store.Write(1, 2, online::StatsRow{xuid, 0, 0, {}, {}});
  CHECK(store.Read(1, 2, {uint64_t(cap)}).size() == 1);
  CHECK(store.Read(1, 2, {uint64_t(cap + 1)}).empty());
  store.Write(1, 2, online::StatsRow{1, 0, 7, {}, {}});
  const auto kept = store.Read(1, 2, {1});
  CHECK(kept.size() == 1 && kept[0].rating == 7);
}

int main() {
  StoreCapped();
  xmsg::SetLog([](const std::string& line) { g_log.push_back(line); });
  Parses();
  WriteThenReadEveryByte();
  Aggregates();
  ViewsAndPlayers();
  NoRanking();
  NotKept();
  TitleIds();
  Strings();
  TooSmall();
  Resets();
  Skill();
  TableOff();
  TableWithoutSpa();
  TableWithSpa();
  std::printf("sys_online_stats_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
