// The messages a title sends to XAM's system apps (XMsgInProcessCall, XMsgSystemProcessCall, XMsgStartIORequest and
// XMsgStartIORequestEx), and the answer of a console with one local profile signed in and no Xbox Live: one table
// per app, one row per message id. A row's handler writes the message's outputs and returns its X_HRESULT.
//
// - XSessionCreate, Delete, Join, Leave, Start, End, Modify and GetDetails: the local session table (sessions.h).
// - XSessionSearch, SearchEx and SearchByID: the online directory's sessions of the running title (online_search.h).
// - Accept: success, nothing written (arbitration, stats, contexts, the music player, presence).
// - XLiveBaseGetLogonId and XOnlineGetNatType write 1 at the buffer; XOnlineGetServiceInfo answers 0x80151802.
// - XFriendsCreateEnumerator and XInviteGetAcceptedInfo: the console's friends source (online_friends.h); E_FAIL while
//   there is none.
// - Where no source gives the console's answer to an XSession, XUser, XLive, XOnline, XFriends or XInvite row, one log
//   line for the app and id says so.
// - An id no row names, of a known app: E_FAIL, and one log line for the app and id.
// - An app XAM does not have: E_NOTFOUND from the dispatcher (the XMsg calls turn it into their own answers).
// A row's handler can be replaced by one that keeps state (an XSessionCreate writing XSESSION_INFO, a search filling
// its results); it runs on the calling guest thread and may use the XAM state.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "guest.h"

namespace any360::sys::xmsg {

// X_HRESULT values.
constexpr uint32_t kHrSuccess = 0, kHrFail = 0x80004005, kHrNotFound = 0x80070490, kHrInvalidArg = 0x80070057,
                   kHrConnectionInvalid = 0x80151802;
// The system apps.
constexpr uint32_t kAppXmp = 0xFA, kAppXgi = 0xFB, kAppLiveBase = 0xFC, kAppXam = 0xFE;

// A message's answer: (guest memory, buffer, buffer length; XMsgInProcessCall's two parameters) -> X_HRESULT.
using Handler = uint32_t (*)(Guest g, uint32_t buffer, uint32_t length);

struct Message {
  uint32_t id;
  Handler handler;
  const char* name;
};

// The handlers the rows share.
uint32_t Accept(Guest g, uint32_t buffer, uint32_t length);             // success, nothing written
uint32_t Fail(Guest g, uint32_t buffer, uint32_t length);               // E_FAIL, nothing written
uint32_t WriteOne(Guest g, uint32_t buffer, uint32_t length);           // 1 at buffer (when there is one), success
uint32_t ConnectionInvalid(Guest g, uint32_t buffer, uint32_t length);  // 0x80151802, nothing written

bool KnownApp(uint32_t app);
// The row of `id` in `app`'s table; nullptr when it has none (or the app is unknown).
const Message* Find(uint32_t app, uint32_t id);
// An app's rows, sorted by id (count in `count`); nullptr for an unknown app.
const Message* Rows(uint32_t app, uint32_t* count);
// The answer: the row's handler; E_FAIL for an id without a row of a known app, E_NOTFOUND for an unknown app; both
// logged once per app and id.
uint32_t Dispatch(Guest g, uint32_t app, uint32_t id, uint32_t buffer, uint32_t length);
// One line to the same log; LogLineOnce drops a line already written this run.
void LogLine(const std::string& line);
void LogLineOnce(std::string_view line);
// Where the log lines go (default: stderr). Setting it forgets the ids and lines already logged.
void SetLog(std::function<void(const std::string&)> log);

}  // namespace any360::sys::xmsg
