#include "any360/sys/xam_messages.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <iterator>
#include <map>
#include <mutex>
#include <vector>

#include "any360/sys/online.h"
#include "any360/sys/online_friends.h"
#include "any360/sys/online_search.h"
#include "any360/sys/online_stats.h"
#include "any360/sys/sessions.h"
#include "any360/sys/title_name.h"
#include "any360/sys/xam.h"

namespace any360::sys::xmsg {
namespace {

// A session message: the local session table's answer (sessions.h).
template <uint32_t (Sessions::*call)(Guest, uint32_t, uint32_t)>
uint32_t Session(Guest g, uint32_t buffer, uint32_t length) {
  return (LocalSessions().*call)(g, buffer, length);
}

// A session search: the online directory's adverts of the running title (online_search.h).
template <uint32_t (*call)(Guest, uint32_t, uint32_t, const online::Directory&, uint32_t)>
uint32_t Matchmaking(Guest g, uint32_t buffer, uint32_t length) {
  return call(g, buffer, length, *online::Online().directory, XamState().TitleId(g));
}

// Named XUserMuteListQuery from the shape of its arguments alone (user, XUID and the BOOL the answer goes to, which
// comes in the place of the length of an in-process call): no header or document gives the id. Nobody is muted. A small
// value there is a length, not an address.
uint32_t NotMuted(Guest g, uint32_t, uint32_t muted) {
  LogLineOnce("xam: message 0x5800E taken for XUserMuteListQuery from the shape of its arguments: nobody muted");
  if (muted >= 0x10000) g.Store32(muted, 0);
  return kHrSuccess;
}

// XMPGetPlaybackController: {client, controller out, locked out}. 0 and 0: the title has playback control, nothing else
// plays. Not mirrored from XMPSetPlaybackController: no code shows what its other values answer here.
uint32_t TitleHasPlayback(Guest g, uint32_t buffer, uint32_t) {
  if (!buffer) return kHrSuccess;
  for (const uint32_t at : {4u, 8u}) {
    if (const uint32_t out = g.Load32(buffer + at)) g.Store32(out, 0);
  }
  return kHrSuccess;
}

// XSessionArbitrationRegister, 32 bytes, the results at +24: no registrant.
uint32_t NoRegistrants(Guest g, uint32_t buffer, uint32_t length) {
  const uint32_t results = buffer && length == 32 ? g.Load32(buffer + 24) : 0;
  if (results) g.Store32(results, 0), g.Store32(results + 4, 0);
  return kHrSuccess;
}

// XUserReadStats with no stats store, 28 bytes: the specs' count at +12 and address at +16 (136 bytes each, the view id
// first), the results' size at +20 and address at +24. Each view asked for is answered with no rows:
// XUSER_STATS_READ_RESULTS {count, views}, the views (16 bytes: id, total rows, rows, row address) after it.
uint32_t NoStats(Guest g, uint32_t buffer, uint32_t length) {
  if (!buffer || length != 28) return kHrSuccess;
  const uint32_t count = g.Load32(buffer + 12), specs = g.Load32(buffer + 16), size = g.Load32(buffer + 20),
                 results = g.Load32(buffer + 24);
  if (!results || !specs || size < 8) return kHrSuccess;
  if (count > (size - 8) / 16) {
    // The titles' wrapper answers ERROR_INSUFFICIENT_BUFFER itself, without sending: no code shows what the message
    // would answer. No view, rather than the results left as they were.
    LogLineOnce("xam: XUserReadStats with results too small for its views: answered with none");
    g.Store32(results, 0);
    g.Store32(results + 4, 0);
    return kHrSuccess;
  }
  g.Store32(results, count);
  g.Store32(results + 4, results + 8);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t view = results + 8 + 16 * i;
    g.Store32(view, g.Load32(specs + 136 * i));
    for (uint32_t at = 4; at < 16; at += 4) g.Store32(view + at, 0);
  }
  return kHrSuccess;
}

// The running title and the local profile.
online::StatsConsole Console(Guest g) {
  const TitleSettings& title = XamState().title();
  return {XamState().TitleId(g), title.xuid, title.gamertag};
}

// The stats views of a title's SPA, parsed once the title's SPA is found; empty (not kept) while it is not.
online::StatsViews TitleViews(Guest g, uint32_t title_id) {
  static std::mutex mutex;
  static std::map<uint32_t, online::StatsViews> parsed;
  {
    std::lock_guard lock(mutex);
    if (const auto found = parsed.find(title_id); found != parsed.end()) return found->second;
  }
  const auto [address, size] = XexSpa(g, XamState().title().xex_header, title_id);
  if (!size) return {};
  online::StatsViews views = online::ParseStatsViews(g.host(address), size);
  std::lock_guard lock(mutex);
  return parsed.try_emplace(title_id, std::move(views)).first->second;
}

// The statistics messages over the console's stats store (online_stats.h); with none, the answers of a console that
// keeps no stats: no rows, the rest accepted.
uint32_t ReadStats(Guest g, uint32_t buffer, uint32_t length) {
  online::Stats* stats = online::Online().stats;
  return stats ? online::ReadStats(g, buffer, length, *stats, Console(g)) : NoStats(g, buffer, length);
}
uint32_t WriteStats(Guest g, uint32_t buffer, uint32_t length) {
  online::Stats* stats = online::Online().stats;
  if (!stats) return kHrSuccess;
  const online::StatsConsole console = Console(g);
  return online::WriteStats(g, buffer, length, *stats, TitleViews(g, console.title_id), console);
}
uint32_t ResetStatsView(Guest g, uint32_t buffer, uint32_t length) {
  online::Stats* stats = online::Online().stats;
  return stats ? online::ResetStatsView(g, buffer, length, *stats, Console(g)) : kHrSuccess;
}
uint32_t ModifySkill(Guest g, uint32_t buffer, uint32_t length) {
  return online::Online().stats ? online::ModifySkill(g, buffer, length) : kHrSuccess;
}

// The friends and invite messages over the console's friends source (online_friends.h); with none, E_FAIL.
uint32_t FriendsEnumerator(Guest g, uint32_t buffer, uint32_t length) {
  const online::Friends* friends = online::Online().friends;
  if (!friends) return Fail(g, buffer, length);
  return online::FriendsCreateEnumerator(
      g, buffer, length, *friends,
      [](Guest guest, uint32_t item_size, uint32_t per_call, std::vector<std::vector<uint8_t>> items) {
        return XamState().CreateEnumerator(guest, item_size, per_call, std::move(items));
      });
}
uint32_t AcceptedInvite(Guest g, uint32_t buffer, uint32_t length) {
  online::Friends* friends = online::Online().friends;
  return friends ? online::InviteGetAcceptedInfo(g, buffer, length, *friends, XamState().title().xuid)
                 : Fail(g, buffer, length);
}

}  // namespace

uint32_t Accept(Guest, uint32_t, uint32_t) { return kHrSuccess; }
uint32_t Fail(Guest, uint32_t, uint32_t) { return kHrFail; }
uint32_t WriteOne(Guest g, uint32_t buffer, uint32_t) {
  if (buffer) g.Store32(buffer, 1);
  return kHrSuccess;
}
uint32_t ConnectionInvalid(Guest, uint32_t, uint32_t) { return kHrConnectionInvalid; }

namespace {

// Each table sorted by id; ids without a known name by number.
constexpr Message kXmp[] = {
    {0x70002, Accept, "XMP 0x70002"},          {0x70003, Accept, "XMP 0x70003"},
    {0x70004, Accept, "XMP 0x70004"},          {0x70005, Accept, "XMP 0x70005"},
    {0x70006, Accept, "XMP 0x70006"},          {0x70007, Accept, "XMP 0x70007"},
    {0x70008, Accept, "XMPSetPlaybackBehavior"}, {0x70009, Accept, "XMP 0x70009"},
    {0x7000B, Accept, "XMPGetVolume"},         {0x7000C, Accept, "XMPSetVolume"},
    {0x7000D, Accept, "XMP 0x7000D"},          {0x7000E, Accept, "XMP 0x7000E"},
    {0x70013, Accept, "XMP 0x70013"},          {0x7001A, Accept, "XMPSetPlaybackController"},
    {0x7001B, TitleHasPlayback, "XMPGetPlaybackController"}, {0x70029, Accept, "XMPGetPlaybackBehavior"},
    {0x7002E, Accept, "XMP 0x7002E"},          {0x7003D, Accept, "XMPCaptureOutput"},
};

constexpr Message kXgi[] = {
    {0xB0006, Accept, "XUserSetContextEx"},
    {0xB0007, Accept, "XUserSetPropertyEx"},
    {0xB0008, Accept, "XUserWriteAchievements"},
    {0xB0010, Session<&Sessions::Create>, "XSessionCreate"},
    {0xB0011, Session<&Sessions::Delete>, "XSessionDelete"},
    {0xB0012, Session<&Sessions::Join>, "XSessionJoin"},
    {0xB0013, Session<&Sessions::Leave>, "XSessionLeave"},
    {0xB0014, Session<&Sessions::Start>, "XSessionStart"},
    {0xB0015, Session<&Sessions::End>, "XSessionEnd"},
    {0xB0016, Matchmaking<online::Search>, "XSessionSearch"},
    {0xB0018, Session<&Sessions::Modify>, "XSessionModify"},
    {0xB0019, Accept, "XSessionGetInvitationData"},
    {0xB001A, NoRegistrants, "XSessionArbitrationRegister"},
    {0xB001B, Matchmaking<online::SearchById>, "XSessionSearchByID"},
    {0xB001C, Matchmaking<online::SearchEx>, "XSessionSearchEx"},
    {0xB001D, Session<&Sessions::GetDetails>, "XSessionGetDetails"},
    {0xB001E, Session<&Sessions::MigrateHost>, "XSessionMigrateHost"},
    {0xB001F, ModifySkill, "XSessionModifySkill"},
    {0xB0020, ResetStatsView, "XUserResetStatsView"},
    {0xB0021, ReadStats, "XUserReadStats"},
    {0xB0025, WriteStats, "XSessionWriteStats"},
    {0xB0026, Accept, "XSessionFlushStats"},
    {0xB003D, Accept, "XUserGetANID"},
    {0xB0060, Accept, "XSessionSearchByIds"},
    {0xB0065, Accept, "XGI 0xB0065"},
    {0xB0071, Accept, "XGI 0xB0071"},
};

constexpr Message kLiveBase[] = {
    {0x58004, WriteOne, "XLiveBaseGetLogonId"},
    {0x58006, WriteOne, "XOnlineGetNatType"},  // 1: XONLINE_NAT_OPEN
    {0x58007, ConnectionInvalid, "XOnlineGetServiceInfo"},
    {0x5800E, NotMuted, "XUserMuteListQuery"},
    {0x58020, FriendsEnumerator, "XFriendsCreateEnumerator"},
    {0x58023, AcceptedInvite, "XInviteGetAcceptedInfo"},
    {0x58037, Accept, "XPresenceInitialize"},
    {0x58046, Accept, "XLiveBase 0x58046"},
};

constexpr Message kXam[] = {
    {0x2000E, Accept, "XamApp 0x2000E"},
    {0x20021, Accept, "XamApp 0x20021"},
    {0x21012, Accept, "XamApp 0x21012"},
    {0x22005, Accept, "XamApp 0x22005"},
};

template <size_t N>
constexpr bool Sorted(const Message (&rows)[N]) {
  for (size_t i = 1; i < N; ++i)
    if (rows[i - 1].id >= rows[i].id) return false;
  return true;
}
static_assert(Sorted(kXmp) && Sorted(kXgi) && Sorted(kLiveBase) && Sorted(kXam), "message tables must be sorted by id");

struct Logged {
  std::mutex mutex;
  std::vector<uint64_t> keys;  // app << 32 | id, logged once each
  std::vector<std::string> lines;  // LogLineOnce's
  std::function<void(const std::string&)> log;
};
Logged& Log() {
  static Logged logged;
  return logged;
}

void Write(const Logged& l, const char* line) {
  if (l.log) {
    l.log(line);
  } else {
    std::fprintf(stderr, "any360::sys: %s\n", line);
  }
}

void LogOnce(uint32_t app, uint32_t id, const char* what, const char* tail) {
  Logged& l = Log();
  const uint64_t key = uint64_t(app) << 32 | id;
  std::lock_guard lock(l.mutex);
  if (std::find(l.keys.begin(), l.keys.end(), key) != l.keys.end()) return;
  l.keys.push_back(key);
  char line[200];
  std::snprintf(line, sizeof line, "xam: message 0x%08X to app 0x%02X: %s%s", id, app, what, tail);
  Write(l, line);
}

// The keys already logged, read without the lock; a slot another key took only costs a look in the log.
std::atomic<uint64_t> g_generation{1};
std::atomic<uint64_t> g_seen[256];

void LogFirst(uint32_t app, uint32_t id, const char* what, const char* tail = "") {
  const uint64_t key = g_generation.load(std::memory_order_relaxed) << 40 | uint64_t(app & 0xFF) << 32 | id;
  std::atomic<uint64_t>& slot = g_seen[(id ^ app) & 0xFF];
  if (slot.load(std::memory_order_relaxed) == key) return;
  LogOnce(app, id, what, tail);
  slot.store(key, std::memory_order_relaxed);
}

// The XSession, XUser, XLive, XOnline, XFriends and XInvite rows whose console answer no source gives.
bool Uncertain(uint32_t app, uint32_t id) {
  if (app == kAppXgi) return id >= 0xB0010 && id <= 0xB0026 && id != 0xB0019;
  return app == kAppLiveBase && id != 0x58037 && id != 0x58046;
}

}  // namespace

void LogLine(const std::string& line) {
  Logged& l = Log();
  std::lock_guard lock(l.mutex);
  Write(l, line.c_str());
}

void LogLineOnce(std::string_view line) {
  Logged& l = Log();
  std::lock_guard lock(l.mutex);
  if (std::find(l.lines.begin(), l.lines.end(), line) != l.lines.end()) return;
  l.lines.emplace_back(line);
  Write(l, l.lines.back().c_str());
}

const Message* Rows(uint32_t app, uint32_t* count) {
  switch (app) {
    case kAppXmp: *count = uint32_t(std::size(kXmp)); return kXmp;
    case kAppXgi: *count = uint32_t(std::size(kXgi)); return kXgi;
    case kAppLiveBase: *count = uint32_t(std::size(kLiveBase)); return kLiveBase;
    case kAppXam: *count = uint32_t(std::size(kXam)); return kXam;
    default: *count = 0; return nullptr;
  }
}

bool KnownApp(uint32_t app) { return app == kAppXmp || app == kAppXgi || app == kAppLiveBase || app == kAppXam; }

const Message* Find(uint32_t app, uint32_t id) {
  uint32_t count = 0;
  const Message* rows = Rows(app, &count);
  const Message* end = rows + count;
  const Message* row = std::lower_bound(rows, end, id, [](const Message& m, uint32_t v) { return m.id < v; });
  return row != end && row->id == id ? row : nullptr;
}

uint32_t Dispatch(Guest g, uint32_t app, uint32_t id, uint32_t buffer, uint32_t length) {
  if (const Message* row = Find(app, id)) {
    if (Uncertain(app, id)) LogFirst(app, id, row->name, ": no source for the console's answer, kept as before");
    return row->handler(g, buffer, length);
  }
  if (!KnownApp(app)) {
    LogFirst(app, id, "no such app, E_NOTFOUND as the reference");
    return kHrNotFound;
  }
  LogFirst(app, id, "not known, E_FAIL as the reference");
  return kHrFail;
}

void SetLog(std::function<void(const std::string&)> log) {
  Logged& l = Log();
  std::lock_guard lock(l.mutex);
  l.log = std::move(log);
  l.keys.clear();
  l.lines.clear();
  g_generation.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace any360::sys::xmsg
