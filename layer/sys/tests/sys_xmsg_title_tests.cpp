// The XSession, XLiveBase, XUser, XFriends and XInvite messages the known titles send, by the names db/system_calls.json
// gives them: results, overlapped completion, last error, bytes written and the bytes around them, log lines.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "any360/sys/memory.h"
#include "any360/sys/net.h"
#include "any360/sys/objects.h"
#include "any360/sys/sessions.h"
#include "any360/sys/win32.h"
#include "any360/sys/xam.h"
#include "any360/sys/xam_messages.h"
#include "guest_memory.h"

#if defined(_WIN32)
#undef CreateEvent
#undef CreateMutant
#undef CreateSemaphore
#endif

namespace {

using namespace any360::sys;

int g_failures = 0;
const char* g_call = "";

#define CHECK(condition)                                                          \
  do {                                                                            \
    if (!(condition)) {                                                           \
      std::printf("%s:%d: %s: %s\n", __FILE__, __LINE__, g_call, #condition);     \
      ++g_failures;                                                               \
    }                                                                             \
  } while (0)

constexpr uint32_t kThread = 0x40001000, kBuf = 0x40010000, kOut = 0x40011000, kOv = 0x40012000, kPh = 0x40013000,
                   kPobj = 0x40013004, kInfo = 0x40014000, kNonce = 0x40014100, kList = 0x40015000, kFlags = 0x40015100,
                   kSize = 0x40015200, kDetails = 0x40016000, kSpecs = 0x40017000, kResults = 0x40018000,
                   kEnd = 0x40019000, kHeap = 0x40100000;
constexpr uint8_t kFill = 0xEE;
constexpr uint32_t kFillWord = 0xEEEEEEEE, kSentinel = 0x1234, kFailedLength = 0xFFFFFFFF;

Guest G() { return Guest{any360::test::GuestMemory::Get().base()}; }
void Clear() { any360::test::GuestMemory::Get().Fill(kBuf, kEnd - kBuf, kFill); }

bool Filled(uint32_t at, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) {
    if (G().Load8(at + i) != kFill) return false;
  }
  return true;
}
// Everything from kBuf to kEnd is the fill but the ranges given.
bool OnlyWritten(std::initializer_list<std::pair<uint32_t, uint32_t>> ranges) {
  for (uint32_t at = kBuf; at < kEnd; ++at) {
    if (G().Load8(at) == kFill) continue;
    bool inside = false;
    for (const auto& [from, size] : ranges) inside = inside || (at >= from && at - from < size);
    if (!inside) {
      std::printf("%s: byte 0x%08X written\n", g_call, at);
      return false;
    }
  }
  return true;
}
void Words(uint32_t at, std::initializer_list<uint32_t> words) {
  for (const uint32_t w : words) G().Store32(at, w), at += 4;
}

std::vector<std::string> g_lines;
uint32_t g_event = 0;

// The message through each way a title sends it: the answer, and through an overlapped structure its completion.
void Answers(uint32_t app, uint32_t id, uint32_t buffer, uint32_t length, uint32_t want) {
  const Guest g = G();
  CHECK(XamState().MsgInProcessCall(g, app, id, buffer, length) == want);
  CHECK(XamState().MsgSystemProcessCall(g, app, id, buffer, length) == want);
  SetWin32LastError(g, kThread, kSentinel);
  CHECK(XamState().MsgStartIORequest(g, app, id, 0, buffer, length, kThread) == want);
  CHECK(Win32LastError(g, kThread) == (want ? kSentinel : 0));
  any360::test::GuestMemory::Get().Fill(kOv, 0x1C, kFill);
  g.Store32(kOv + 0x0C, g_event);
  CHECK(Objects().NtClearEvent(g, g_event) == 0);
  CHECK(XamState().MsgStartIORequest(g, app, id, kOv, buffer, length, kThread) == kErrorIoPending);
  CHECK(g.Load32(kOv) == want && g.Load32(kOv + 4) == (want ? kFailedLength : 0) && g.Load32(kOv + 0x18) == want);
  CHECK(Filled(kOv + 8, 4) && Filled(kOv + 0x10, 8) && g.Load32(kOv + 0x0C) == g_event);
  const int64_t zero = 0;
  CHECK(Objects().WaitForHandle(g, g_event, kThread, &zero) == 0);
  CHECK(Win32LastError(g, kThread) == 0);
  any360::test::GuestMemory::Get().Fill(kOv, 0x1C, kFill);
}

size_t Lines(const char* text) {
  size_t n = 0;
  for (const std::string& line : g_lines) n += line.find(text) != std::string::npos;
  return n;
}

// A call that answers without state: its status whatever the pointers and the length, the bytes it writes, one line
// naming it.
void Answered(const char* name, uint32_t app, uint32_t id, const char* logged, uint32_t want, uint32_t written = 0) {
  g_call = name;
  Clear();
  g_lines.clear();
  xmsg::SetLog([](const std::string& line) { g_lines.push_back(line); });
  const uint32_t lengths[] = {0, 4, 16, 28, 0x10000, 0xFFFFFFFF, kOut};
  for (const uint32_t length : lengths) Answers(app, id, kBuf, length, want);
  Answers(app, id, 0, 0, want);
  Answers(app, id, 0, kOut, want);
  CHECK(OnlyWritten({{kBuf, written}}));
  if (written) CHECK(G().Load32(kBuf) == 1);
  CHECK(Lines(logged) == 1 && g_lines.size() == 1);
}

void StatelessCalls() {
  constexpr uint32_t kOk = xmsg::kHrSuccess, kNo = xmsg::kHrFail;
  // XLiveBase.
  Answered("XLiveBaseGetLogonId (0x58004)", 0xFC, 0x58004, "XLiveBaseGetLogonId: no source", kOk, 4);
  Answered("XOnlineGetNatType (0x58006)", 0xFC, 0x58006, "XOnlineGetNatType: no source", kOk, 4);
  Answered("XOnlineGetServiceInfo (0x58007)", 0xFC, 0x58007, "XOnlineGetServiceInfo: no source",
           xmsg::kHrConnectionInvalid);
  Answered("XFriendsCreateEnumerator (0x58020)", 0xFC, 0x58020, "XFriendsCreateEnumerator: no source", kNo);
  Answered("XInviteGetAcceptedInfo (0x58023)", 0xFC, 0x58023, "XInviteGetAcceptedInfo: no source", kNo);
  // Ids with no source for what they are.
  Answered("XLiveBase message (0x58009)", 0xFC, 0x58009, "0x00058009", kNo);
  Answered("XLiveBase message (0x58017)", 0xFC, 0x58017, "0x00058017", kNo);
  Answered("XLiveBase message (0x58019)", 0xFC, 0x58019, "0x00058019", kNo);
  Answered("XLiveBase message (0x5801E)", 0xFC, 0x5801E, "0x0005801E", kNo);
  Answered("XLiveBase message (0x58032)", 0xFC, 0x58032, "0x00058032", kNo);
  Answered("XLiveBase message (0x58035)", 0xFC, 0x58035, "0x00058035", kNo);
  Answered("XLiveBase message (0x58044)", 0xFC, 0x58044, "0x00058044", kNo);
  // XGI: matchmaking, skill and the stats store.
  Answered("XSessionSearch (0xB0016)", 0xFB, 0xB0016, "XSessionSearch: no source", kOk);
  Answered("XSessionSearchByID (0xB001B)", 0xFB, 0xB001B, "XSessionSearchByID: no source", kOk);
  Answered("XSessionSearchEx (0xB001C)", 0xFB, 0xB001C, "XSessionSearchEx: no source", kOk);
  Answered("XSessionModifySkill (0xB001F)", 0xFB, 0xB001F, "XSessionModifySkill: no source", kOk);
  Answered("XUserResetStatsView (0xB0020)", 0xFB, 0xB0020, "XUserResetStatsView: no source", kOk);
  Answered("XSessionWriteStats (0xB0025)", 0xFB, 0xB0025, "XSessionWriteStats: no source", kOk);
  Answered("XSessionFlushStats (0xB0026)", 0xFB, 0xB0026, "XSessionFlushStats: no source", kOk);
}

// 32 bytes, the results at +24: no registrant.
void Arbitration() {
  g_call = "XSessionArbitrationRegister (0xB001A)";
  const Guest g = G();
  Clear();
  Words(kBuf, {0, 0, 0, 0, 0, 0, kResults, 0});
  Answers(0xFB, 0xB001A, kBuf, 32, xmsg::kHrSuccess);
  CHECK(g.Load32(kResults) == 0 && g.Load32(kResults + 4) == 0);
  CHECK(OnlyWritten({{kBuf, 32}, {kResults, 8}}));
  Clear();
  Words(kBuf, {0, 0, 0, 0, 0, 0, kResults, 0});
  Answers(0xFB, 0xB001A, kBuf, 28, xmsg::kHrSuccess);
  Answers(0xFB, 0xB001A, 0, 32, xmsg::kHrSuccess);
  g.Store32(kBuf + 24, 0);
  Answers(0xFB, 0xB001A, kBuf, 32, xmsg::kHrSuccess);
  CHECK(OnlyWritten({{kBuf, 32}}));
}

// {user, XUID, 0}; the BOOL's address in the place of the length. The wrapper returns the third word, left as sent.
void MuteList() {
  g_call = "XLiveBase message (0x5800E)";
  const Guest g = G();
  constexpr uint32_t kMuted = kOut + 0x40;
  for (const uint32_t user : {0u, 1u, 0xFFu}) {
    Clear();
    Words(kBuf, {user, 0});
    g.Store64(kBuf + 8, 0x0009000000000001ull);
    g.Store32(kBuf + 16, 0);
    Answers(0xFC, 0x5800E, kBuf, kMuted, xmsg::kHrSuccess);
    CHECK(g.Load32(kMuted) == 0 && g.Load32(kBuf) == user && g.Load32(kBuf + 16) == 0);
    CHECK(OnlyWritten({{kBuf, 20}, {kMuted, 4}}));
  }
  // No address, or a length in its place: success, nothing written.
  Clear();
  Answers(0xFC, 0x5800E, kBuf, 0, xmsg::kHrSuccess);
  Answers(0xFC, 0x5800E, kBuf, 16, xmsg::kHrSuccess);
  Answers(0xFC, 0x5800E, 0, 0xFFFF, xmsg::kHrSuccess);
  CHECK(OnlyWritten({}));
}

// {..., count +12, specs +16, results' size +20, results +24}.
void ReadStats() {
  g_call = "XUserReadStats (0xB0021)";
  const Guest g = G();
  auto send = [&](uint32_t count, uint32_t specs, uint32_t size, uint32_t results, uint32_t want, uint32_t length = 28) {
    Words(kBuf, {0, 0, 0, count, specs, size, results});
    Answers(0xFB, 0xB0021, kBuf, length, want);
  };
  Clear();
  g.Store32(kSpecs, 0x11), g.Store32(kSpecs + 136, 0x22);
  send(2, kSpecs, 40, kResults, xmsg::kHrSuccess);
  CHECK(g.Load32(kResults) == 2 && g.Load32(kResults + 4) == kResults + 8);
  CHECK(g.Load32(kResults + 8) == 0x11 && g.Load32(kResults + 24) == 0x22);
  for (const uint32_t at : {12u, 16u, 20u, 28u, 32u, 36u}) CHECK(!g.Load32(kResults + at));
  CHECK(OnlyWritten({{kBuf, 28}, {kSpecs, 4}, {kSpecs + 136, 4}, {kResults, 40}}));
  Clear();
  send(0, kSpecs, 8, kResults, xmsg::kHrSuccess);
  CHECK(g.Load32(kResults) == 0 && OnlyWritten({{kBuf, 28}, {kResults, 8}}));
  // Too small for the views or a count that would overflow: no view.
  for (const auto& [count, size] : {std::pair{2u, 39u}, {0x10000000u, 40u}, {0xFFFFFFFFu, 40u}}) {
    Clear();
    send(count, kSpecs, size, kResults, xmsg::kHrSuccess);
    CHECK(g.Load32(kResults) == 0 && g.Load32(kResults + 4) == 0 && OnlyWritten({{kBuf, 28}, {kResults, 8}}));
  }
  // No room for the header, no specs, no results, another length, no buffer: success, nothing written.
  Clear();
  send(1, kSpecs, 7, kResults, xmsg::kHrSuccess);
  send(1, 0, 40, kResults, xmsg::kHrSuccess);
  send(1, kSpecs, 40, 0, xmsg::kHrSuccess);
  send(1, kSpecs, 40, kResults, xmsg::kHrSuccess, 24);
  send(1, kSpecs, 40, kResults, xmsg::kHrSuccess, 32);
  Answers(0xFB, 0xB0021, 0, 28, xmsg::kHrSuccess);
  CHECK(OnlyWritten({{kBuf, 28}}));
}

void LocalSessionCalls() {
  const Guest g = G();
  Clear();
  XamState().Reset();
  Net().Reset();
  CHECK(Objects().CreateEvent(g, kPh, 0, 0, 0) == 0);
  g_event = g.Load32(kPh);
  auto new_object = [&] {
    CHECK(XamState().SessionCreateHandle(g, kPh) == 0 && XamState().SessionRefObjByHandle(g, g.Load32(kPh), kPobj) == 0);
    return g.Load32(kPobj);
  };
  auto send = [&](uint32_t id, uint32_t length, std::initializer_list<uint32_t> words) {
    any360::test::GuestMemory::Get().Fill(kBuf, 64, 0);
    Words(kBuf, words);
    return XamState().MsgInProcessCall(g, 0xFB, id, kBuf, length);
  };
  const uint32_t object = new_object(), other = object + 0x1000;
  auto read = [&](uint32_t size) {
    any360::test::GuestMemory::Get().Fill(kDetails, 0x300, kFill);
    g.Store32(kSize, size);
    return send(0xB001D, 24, {object, kSize, kDetails});
  };

  g_call = "XSessionCreate (0xB0010)";
  g_lines.clear();
  xmsg::SetLog([](const std::string& line) { g_lines.push_back(line); });
  any360::test::GuestMemory::Get().Fill(kInfo, 0x108, kFill);
  CHECK(send(0xB0010, 28, {0, 0x21, 2, 1, 0, kInfo, kNonce}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB0010, 28, {object, 0x21, 2, 1, 0, 0, kNonce}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB0010, 28, {object, 0x21, 2, 1, 0, kInfo, 0}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB0010, 24, {object, 0x21, 2, 1, 0, kInfo, kNonce}) == 0);
  CHECK(send(0xB0010, 28, {other, 0x21, 2, 1, 0, kInfo, kNonce}) == xmsg::kHrFail);
  CHECK(XamState().MsgInProcessCall(g, 0xFB, 0xB0010, 0, 28) == 0);
  CHECK(Filled(kInfo, 60) && Filled(kNonce, 8));
  CHECK(send(0xB0010, 28, {object, 0x21, 2, 1, 0, kInfo, kNonce}) == 0);
  CHECK(g.Load32(kInfo + 8) == 0x7F000001 && g.Load64(kNonce) != 0xEEEEEEEEEEEEEEEEull);
  CHECK(Filled(kInfo + 60, 64) && Filled(kNonce + 8, 8));

  g_call = "XSessionGetDetails (0xB001D)";
  CHECK(read(128) == 0 && g.Load32(kDetails + 12) == 0x21 && g.Load32(kDetails + 16) == 2 && g.Load32(kDetails + 40) == 0);
  CHECK(Filled(kDetails + 128, 0x180));
  CHECK(read(127) == xmsg::kHrInvalidArg && Filled(kDetails, 0x300));
  CHECK(send(0xB001D, 24, {object, 0, kDetails}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB001D, 24, {object, kSize, 0}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB001D, 20, {object, kSize, kDetails}) == 0 && Filled(kDetails, 0x300));
  g.Store32(kSize, 128);
  CHECK(send(0xB001D, 24, {other, kSize, kDetails}) == xmsg::kHrFail && Filled(kDetails, 0x300));

  g_call = "XSessionJoin (0xB0012)";
  Words(kList, {0}), Words(kFlags, {0, 1});
  CHECK(send(0xB0012, 20, {object, 1, 0, kList, kFlags}) == 0 && read(256) == 0 && g.Load32(kDetails + 32) == 1);
  CHECK(Filled(kDetails + 144, 0x200));
  Words(kList, {1});
  CHECK(send(0xB0012, 20, {object, 1, 0, kList, kFlags}) == 0 && read(128) == 0 && g.Load32(kDetails + 32) == 1);
  Words(kList, {0, 1});  // one signed in and already a member, one not signed in: none added
  CHECK(send(0xB0012, 20, {object, 2, 0, kList, kFlags}) == 0 && read(128) == 0 && g.Load32(kDetails + 32) == 1);
  g.Store64(kList, 0x0009000000000001ull);
  CHECK(send(0xB0012, 20, {object, 1, kList, 0, kFlags}) == 0 && read(128) == 0 && g.Load32(kDetails + 32) == 2);
  g.Store64(kList, 0x0009000000000002ull), g.Store64(kList + 8, 0x0009000000000003ull);
  CHECK(send(0xB0012, 20, {object, 2, kList, 0, 0}) == xmsg::kHrFail && read(128) == 0 && g.Load32(kDetails + 32) == 2);
  CHECK(send(0xB0012, 20, {object, 0, kList, 0, 0}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB0012, 20, {object, 33, kList, 0, 0}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB0012, 20, {object, 1, 0, 0, 0}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB0012, 16, {object, 1, kList, 0}) == 0);
  CHECK(send(0xB0012, 20, {other, 1, kList, 0, 0}) == xmsg::kHrFail);

  g_call = "XSessionLeave (0xB0013)";
  g.Store64(kList, 0x0009000000000001ull);
  CHECK(send(0xB0013, 20, {object, 0, kList, 0}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB0013, 20, {object, 33, kList, 0}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB0013, 20, {object, 1, 0, 0}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB0013, 16, {object, 1, kList, 0}) == 0);
  CHECK(send(0xB0013, 20, {other, 1, kList, 0}) == xmsg::kHrFail && read(128) == 0 && g.Load32(kDetails + 32) == 2);
  CHECK(send(0xB0013, 20, {object, 1, kList, 0}) == 0 && read(128) == 0 && g.Load32(kDetails + 32) == 1);

  g_call = "XSessionEnd (0xB0015)";
  CHECK(send(0xB0015, 16, {object}) == 0 && read(128) == 0 && g.Load32(kDetails + 40) == 0);
  g_call = "XSessionStart (0xB0014)";
  CHECK(send(0xB0014, 12, {object, 0}) == 0 && send(0xB0014, 16, {other, 0}) == xmsg::kHrFail);
  CHECK(send(0xB0014, 16, {0, 0}) == xmsg::kHrFail && read(128) == 0 && g.Load32(kDetails + 40) == 0);
  CHECK(send(0xB0014, 16, {object, 0}) == 0 && read(128) == 0 && g.Load32(kDetails + 40) == 2);
  CHECK(send(0xB0014, 16, {object, 0}) == 0 && read(128) == 0 && g.Load32(kDetails + 40) == 2);
  g_call = "XSessionEnd (0xB0015)";
  CHECK(send(0xB0015, 12, {object}) == 0 && send(0xB0015, 16, {other}) == xmsg::kHrFail);
  CHECK(send(0xB0015, 16, {object}) == 0 && read(128) == 0 && g.Load32(kDetails + 40) == 3);

  g_call = "XSessionModify (0xB0018)";
  CHECK(send(0xB0018, 12, {object, 0x08, 4}) == 0 && send(0xB0018, 16, {other, 0x08, 4, 2}) == xmsg::kHrFail);
  CHECK(send(0xB0018, 16, {object, 0x08, 4, 2}) == 0 && read(128) == 0 && g.Load32(kDetails + 12) == 0x29 &&
        g.Load32(kDetails + 16) == 4 && g.Load32(kDetails + 20) == 2);

  g_call = "XSessionMigrateHost (0xB001E)";
  constexpr uint32_t kMoved = kInfo + 0x80;
  any360::test::GuestMemory::Get().Fill(kMoved, 64, kFill);
  CHECK(send(0xB001E, 24, {object, 0, 0}) == xmsg::kHrInvalidArg);
  CHECK(send(0xB001E, 20, {object, kMoved, 0}) == 0 && send(0xB001E, 24, {other, kMoved, 0}) == xmsg::kHrFail);
  CHECK(Filled(kMoved, 64));
  CHECK(send(0xB001E, 24, {object, kMoved, 0}) == 0 && std::memcmp(g.host(kMoved), g.host(kInfo), 8) == 0 &&
        g.Load32(kMoved + 8) == 0x7F000001 && Filled(kMoved + 60, 4));

  g_call = "XSessionDelete (0xB0011)";
  CHECK(send(0xB0011, 12, {object}) == 0 && send(0xB0011, 16, {other}) == xmsg::kHrFail);
  CHECK(send(0xB0011, 16, {0}) == xmsg::kHrFail && read(128) == 0);
  CHECK(send(0xB0011, 16, {object}) == 0 && read(128) == xmsg::kHrFail && send(0xB0011, 16, {object}) == xmsg::kHrFail);

  // Through an overlapped structure, a session call's success and failure complete like any message's.
  g_call = "XSessionCreate (0xB0010)";
  any360::test::GuestMemory::Get().Fill(kBuf, 64, 0);
  Words(kBuf, {object, 0x21, 2, 1, 0, kInfo, kNonce});
  Answers(0xFB, 0xB0010, kBuf, 28, xmsg::kHrSuccess);
  g_call = "XSessionStart (0xB0014)";
  Words(kBuf, {other, 0, 0, 0});
  Answers(0xFB, 0xB0014, kBuf, 16, xmsg::kHrFail);
  g_call = "XSessionDelete (0xB0011)";
  Words(kBuf, {object, 0, 0, 0});
  CHECK(XamState().MsgStartIORequest(g, 0xFB, 0xB0011, 0, kBuf, 16, kThread) == 0);
  // Each session call says once that no source gives the console's answers.
  for (const char* name : {"XSessionCreate", "XSessionDelete", "XSessionJoin", "XSessionLeave", "XSessionStart",
                           "XSessionEnd", "XSessionModify", "XSessionGetDetails", "XSessionMigrateHost"}) {
    g_call = name;
    CHECK(Lines((std::string(name) + ": no source").c_str()) == 1);
  }
  CHECK(Objects().Close(g.Load32(kPh)) == 0);
  XamState().Reset();
}

}  // namespace

int main() {
  const Guest g = G();
  Objects().SetKernelHeap(kHeap, 0x100000);
  Objects().SetGuest(g);
  Objects().Reset();
  XamState().Reset();
  Clear();
  CHECK(Objects().CreateEvent(g, kPh, 0, 0, 0) == 0);
  g_event = g.Load32(kPh);
  StatelessCalls();
  xmsg::SetLog([](const std::string& line) { g_lines.push_back(line); });
  g_lines.clear();
  Arbitration();
  CHECK(Lines("XSessionArbitrationRegister: no source") == 1);
  MuteList();
  ReadStats();
  CHECK(Lines("XUserReadStats: no source") == 1);
  LocalSessionCalls();
  xmsg::SetLog(nullptr);
  std::printf("sys_xmsg_title_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
