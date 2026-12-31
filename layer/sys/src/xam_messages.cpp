#include "any360/sys/xam_messages.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <mutex>
#include <vector>

#include "any360/sys/sessions.h"

namespace any360::sys::xmsg {
namespace {

// A session message: the local session table's answer (sessions.h).
template <uint32_t (Sessions::*call)(Guest, uint32_t, uint32_t)>
uint32_t Session(Guest g, uint32_t buffer, uint32_t length) {
  return (LocalSessions().*call)(g, buffer, length);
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
    {0x7001B, Accept, "XMPGetPlaybackController"}, {0x70029, Accept, "XMPGetPlaybackBehavior"},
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
    {0xB0016, Accept, "XSessionSearch"},
    {0xB0018, Session<&Sessions::Modify>, "XSessionModify"},
    {0xB0019, Accept, "XSessionGetInvitationData"},
    {0xB001A, Accept, "XSessionArbitrationRegister"},
    {0xB001B, Accept, "XSessionSearchByID"},
    {0xB001C, Accept, "XSessionSearchEx"},
    {0xB001D, Session<&Sessions::GetDetails>, "XSessionGetDetails"},
    {0xB001E, Accept, "XSessionMigrateHost"},
    {0xB001F, Accept, "XSessionModifySkill"},
    {0xB0020, Accept, "XUserResetStatsView"},
    {0xB0021, Accept, "XUserReadStats"},
    {0xB0025, Accept, "XSessionWriteStats"},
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
    {0x58020, Fail, "XFriendsCreateEnumerator"},
    {0x58023, Fail, "XInviteGetAcceptedInfo"},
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

void LogOnce(uint32_t app, uint32_t id, const char* what) {
  Logged& l = Log();
  const uint64_t key = uint64_t(app) << 32 | id;
  std::lock_guard lock(l.mutex);
  if (std::find(l.keys.begin(), l.keys.end(), key) != l.keys.end()) return;
  l.keys.push_back(key);
  char line[160];
  std::snprintf(line, sizeof line, "xam: message 0x%08X to app 0x%02X: %s", id, app, what);
  Write(l, line);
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
  if (const Message* row = Find(app, id)) return row->handler(g, buffer, length);
  if (!KnownApp(app)) {
    LogOnce(app, id, "no such app, E_NOTFOUND as the reference");
    return kHrNotFound;
  }
  LogOnce(app, id, "not known, E_FAIL as the reference");
  return kHrFail;
}

void SetLog(std::function<void(const std::string&)> log) {
  Logged& l = Log();
  std::lock_guard lock(l.mutex);
  l.log = std::move(log);
  l.keys.clear();
  l.lines.clear();
}

}  // namespace any360::sys::xmsg
