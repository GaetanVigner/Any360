// The statistics messages (app 0xFB): XUserReadStats 0xB0021, XSessionWriteStats 0xB0025, XUserResetStatsView 0xB0020
// and XSessionModifySkill 0xB001F, over online::Stats. Each takes the message's buffer as the XDK wrapper builds it and
// returns its X_HRESULT. XSessionFlushStats has nothing to flush (xmsg::Accept) and XSessionArbitrationRegister keeps
// its row in xam_messages.cpp.
//
// A title writes properties (32-bit ids) and reads columns (16-bit ids). The title's stats views, in its SPA's 'XVC2'
// section, give each view's columns: the column id, the property that feeds it and how a new value joins the kept one.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

#include "guest.h"
#include "online.h"

namespace any360::sys::online {

// Column ids the views reserve.
constexpr uint16_t kStatsColumnRank = 0xFFFF, kStatsColumnRating = 0xFFFE, kStatsColumnGamertag = 0xFFFD;
// The XUSER_DATA type bytes of a context and of no value (online.h has the others).
constexpr uint8_t kUserDataContext = 0, kUserDataNull = 0xFF;
// The low four bits of a view column's flags.
constexpr uint16_t kStatsLast = 1, kStatsSum = 3, kStatsMin = 9, kStatsMax = 0xB;

struct StatsViewColumn {
  uint16_t column = 0;
  uint32_t property = 0;
  uint16_t flags = 0;
};

// A title's stats views: the columns of each view id.
class StatsViews {
 public:
  void Add(uint32_t view, std::vector<StatsViewColumn> columns) { views_.emplace_back(view, std::move(columns)); }
  // nullptr for a view the title does not list.
  const std::vector<StatsViewColumn>* Find(uint32_t view) const;
  size_t size() const { return views_.size(); }

 private:
  std::vector<std::pair<uint32_t, std::vector<StatsViewColumn>>> views_;
};

// The views of an SPA (an XDBF file's bytes): its metadata entry 'XVC2'. Empty when there is none or it does not fit
// its bounds.
StatsViews ParseStatsViews(const uint8_t* spa, size_t size);

// The running title and the local profile (user 0).
struct StatsConsole {
  uint32_t title_id = 0;
  uint64_t xuid = 0;
  std::string_view gamertag;
};

// XUserReadStats, 28 bytes: title id (0: the running title) +0, XUID count +4 and address +8, spec count +12 and
// address +16 (136 bytes each: view id, column count, 64 column ids), results size +20 and address +24. Writes
// XUSER_STATS_READ_RESULTS {view count, views}, the views (16 bytes: id, total rows, row count, rows), a view's rows
// (48 bytes) and their columns (24 bytes, in the spec's order), then the bytes of string and binary values. A view
// holds the kept rows of the XUIDs asked for. The rows are this console's, not a ranking: every row has rank 0, the
// rank column has type 0xFF and a view's total rows is the number of rows returned. A column a row lacks has type 0xFF.
uint32_t ReadStats(Guest g, uint32_t buffer, uint32_t length, const Stats& stats, const StatsConsole& console);

// XSessionWriteStats, 24 bytes: session object +0, XUID +8, view count +16 and address +20 (12 bytes each: view id,
// property count, properties of 24 bytes: id +0, XUSER_DATA +8). Each property a column of the view takes joins the
// XUID's kept row; the others are dropped.
uint32_t WriteStats(Guest g, uint32_t buffer, uint32_t length, Stats& stats, const StatsViews& views,
                    const StatsConsole& console);

// XUserResetStatsView, 8 bytes: user index +0, view id +4. Removes the local profile's row of the view.
uint32_t ResetStatsView(Guest g, uint32_t buffer, uint32_t length, Stats& stats, const StatsConsole& console);

// XSessionModifySkill: success, no skill kept, one log line.
uint32_t ModifySkill(Guest g, uint32_t buffer, uint32_t length);

}  // namespace any360::sys::online
