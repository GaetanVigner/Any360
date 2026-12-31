#include "any360/sys/sessions.h"

#include <algorithm>
#include <cstring>

#include "any360/sys/net.h"
#include "any360/sys/objects.h"
#include "any360/sys/xam.h"
#include "any360/sys/xam_messages.h"

namespace any360::sys {
namespace {

using xmsg::kHrFail;
using xmsg::kHrInvalidArg;
using xmsg::kHrSuccess;

// XSESSION_CREATE flags and XSESSION_STATE, as the XDK names them.
constexpr uint32_t kHost = 0x01, kPeerNetwork = 0x20;
constexpr uint32_t kLobby = 0, kRegistration = 1, kInGame = 2, kReporting = 3;
constexpr uint32_t kNoUser = 0xFE;  // XUSER_INDEX_NONE
// XSESSION_INFO: XNKID (8), XNADDR (36), XNKEY (16).
constexpr uint32_t kInfoAddress = 8, kInfoKey = 44;
// XSESSION_LOCAL_DETAILS and XSESSION_MEMBER.
constexpr uint32_t kDetailsSize = 128, kMemberSize = 16, kMemberPrivate = 0x1;

uint32_t Refuse(const char* why) {
  xmsg::LogLineOnce(why);
  return kHrFail;
}

// What the console answers is not known: success, as before the sessions were kept.
uint32_t Ignore(const char* why) {
  xmsg::LogLineOnce(why);
  return kHrSuccess;
}

// Another length than the XDK wrappers send: nothing is read or written.
bool OtherLayout(uint32_t buffer, uint32_t length, uint32_t expected) {
  if (buffer && length == expected) return false;
  xmsg::LogLineOnce("xam: session message of a layout not known, accepted with nothing done");
  return true;
}

}  // namespace

Sessions::Session* Sessions::Find(Guest g, uint32_t buffer) {
  const uint32_t object = g.Load32(buffer);
  if (!object) return nullptr;
  for (Session& s : sessions_) {
    if (s.object == object) return &s;
  }
  return nullptr;
}

uint32_t Sessions::Used(const Session& s, bool is_private) const {
  uint32_t n = 0;
  for (uint32_t i = 0; i < s.members; ++i) n += s.member[i].is_private == is_private;
  return n;
}

void Sessions::Release(Session& s) {
  if (s.key_registered) Net().ForgetKey(s.info.data());  // the XNKID is the info's first 8 bytes
  s = Session{};
}

uint32_t Sessions::Create(Guest g, uint32_t buffer, uint32_t length) {
  if (OtherLayout(buffer, length, 28)) return kHrSuccess;
  const uint32_t object = g.Load32(buffer), flags = g.Load32(buffer + 4), info = g.Load32(buffer + 20),
                 nonce = g.Load32(buffer + 24);
  if (!object || !info || !nonce) return kHrInvalidArg;
  // Before the table's lock: the object manager's comes first, and it calls OnFree under it.
  Objects().AddFreeHook([](uint32_t freed) { return LocalSessions().OnFree(freed); });
  if (!Objects().ClearHint(object)) return Refuse("xam: XSessionCreate of a session object not known");
  if (flags & kHost) {
    // The host makes the id, key and nonce and tells its address; a console without Live creates system link ids only.
    XamState().XNetCreateKey(g, info, info + kInfoKey);
    Net().XNetGetTitleXnAddr(g, info + kInfoAddress);
    XamState().XNetRandom(g, nonce, 8);
  }
  std::lock_guard lock(mutex_);
  // The entry of the same object (a session made again) or a free one.
  Session* entry = nullptr;
  for (Session& s : sessions_) {
    if (s.object == object) {
      entry = &s;
      break;
    }
    if (!entry && !s.object) entry = &s;
  }
  if (!entry) return Refuse("xam: XSessionCreate with the session table full");
  Session& s = *entry;
  Release(s);
  s.object = object;
  s.flags = flags;
  s.public_slots = g.Load32(buffer + 8);
  s.private_slots = g.Load32(buffer + 12);
  s.user = g.Load32(buffer + 16);
  std::memcpy(s.info.data(), g.host(info), s.info.size());
  s.nonce = g.Load64(nonce);
  if (flags & kPeerNetwork) s.key_registered = Net().XNetRegisterKey(g, info, info + kInfoKey) == 0;
  return kHrSuccess;
}

uint32_t Sessions::Delete(Guest g, uint32_t buffer, uint32_t length) {
  if (OtherLayout(buffer, length, 16)) return kHrSuccess;
  std::lock_guard lock(mutex_);
  Session* s = Find(g, buffer);
  if (!s) return Refuse("xam: XSessionDelete of a session not known");
  Release(*s);
  return kHrSuccess;
}

uint32_t Sessions::Join(Guest g, uint32_t buffer, uint32_t length) {
  if (OtherLayout(buffer, length, 20)) return kHrSuccess;
  const uint32_t count = g.Load32(buffer + 4), xuids = g.Load32(buffer + 8), users = g.Load32(buffer + 12),
                 privates = g.Load32(buffer + 16);
  if (!count || count > kMembers || (!xuids && !users)) return kHrInvalidArg;
  std::lock_guard lock(mutex_);
  Session* s = Find(g, buffer);
  if (!s) return Refuse("xam: XSessionJoin of a session not known");
  // All or none: the new members are counted against the slots before any is added.
  Session joined = *s;
  for (uint32_t i = 0; i < count; ++i) {
    Member m{0, kNoUser, privates && g.Load32(privates + 4 * i) != 0};
    if (xuids) {
      m.xuid = g.Load64(xuids + 8 * i);
    } else {
      m.user = g.Load32(users + 4 * i);
      if (m.user != 0) {
        xmsg::LogLineOnce("xam: XSessionJoin of a user not signed in, not added");
        continue;
      }
      m.xuid = XamState().title().xuid;
    }
    const auto end = joined.member.begin() + joined.members;
    if (std::any_of(joined.member.begin(), end, [&](const Member& o) { return o.xuid == m.xuid; })) continue;
    const uint32_t slots = m.is_private ? joined.private_slots : joined.public_slots;
    if (joined.members == kMembers || Used(joined, m.is_private) >= slots) {
      return Refuse("xam: XSessionJoin with no slot left");
    }
    joined.member[joined.members++] = m;
  }
  *s = joined;
  return kHrSuccess;
}

uint32_t Sessions::Leave(Guest g, uint32_t buffer, uint32_t length) {
  if (OtherLayout(buffer, length, 20)) return kHrSuccess;
  const uint32_t count = g.Load32(buffer + 4), xuids = g.Load32(buffer + 8), users = g.Load32(buffer + 12);
  if (!count || count > kMembers || (!xuids && !users)) return kHrInvalidArg;
  std::lock_guard lock(mutex_);
  Session* s = Find(g, buffer);
  if (!s) return Refuse("xam: XSessionLeave of a session not known");
  for (uint32_t i = 0; i < count; ++i) {
    const uint64_t xuid = xuids ? g.Load64(xuids + 8 * i) : g.Load32(users + 4 * i) == 0 ? XamState().title().xuid : 0;
    const auto end = s->member.begin() + s->members;
    const auto it = std::find_if(s->member.begin(), end, [&](const Member& m) { return m.xuid == xuid; });
    if (it == end) continue;  // not a member: nothing to remove
    std::move(it + 1, end, it);
    --s->members;
  }
  return kHrSuccess;
}

uint32_t Sessions::Start(Guest g, uint32_t buffer, uint32_t length) {
  if (OtherLayout(buffer, length, 16)) return kHrSuccess;
  std::lock_guard lock(mutex_);
  Session* s = Find(g, buffer);
  if (!s) return Refuse("xam: XSessionStart of a session not known");
  if (s->state == kInGame) return Ignore("xam: XSessionStart of a session already in game, nothing done");
  if (s->state == kReporting) xmsg::LogLineOnce("xam: XSessionStart of an ended session, taken as a new round");
  s->state = kInGame;
  return kHrSuccess;
}

uint32_t Sessions::End(Guest g, uint32_t buffer, uint32_t length) {
  if (OtherLayout(buffer, length, 16)) return kHrSuccess;
  std::lock_guard lock(mutex_);
  Session* s = Find(g, buffer);
  if (!s) return Refuse("xam: XSessionEnd of a session not known");
  if (s->state != kInGame) return Ignore("xam: XSessionEnd of a session not in game, nothing done");
  s->state = kReporting;
  return kHrSuccess;
}

uint32_t Sessions::Modify(Guest g, uint32_t buffer, uint32_t length) {
  if (OtherLayout(buffer, length, 16)) return kHrSuccess;
  std::lock_guard lock(mutex_);
  Session* s = Find(g, buffer);
  if (!s) return Refuse("xam: XSessionModify of a session not known");
  // Who hosts and how the session talks stay as created.
  s->flags = (g.Load32(buffer + 4) & ~(kHost | kPeerNetwork)) | (s->flags & (kHost | kPeerNetwork));
  s->public_slots = g.Load32(buffer + 8);
  s->private_slots = g.Load32(buffer + 12);
  return kHrSuccess;
}

uint32_t Sessions::GetDetails(Guest g, uint32_t buffer, uint32_t length) {
  if (OtherLayout(buffer, length, 24)) return kHrSuccess;
  const uint32_t size_ptr = g.Load32(buffer + 4), out = g.Load32(buffer + 8);
  if (!size_ptr || !out) return kHrInvalidArg;
  const uint32_t size = g.Load32(size_ptr);
  if (size < kDetailsSize) return kHrInvalidArg;
  std::lock_guard lock(mutex_);
  Session* s = Find(g, buffer);
  if (!s) return Refuse("xam: XSessionGetDetails of a session not known");
  // The members follow the structure when the buffer has room for all of them.
  const bool listed = s->members && size - kDetailsSize >= s->members * kMemberSize;
  std::memset(g.host(out), 0, kDetailsSize);
  const uint32_t words[11] = {s->flags & kHost ? s->user : kNoUser,
                              0,  // game type and mode: the user contexts are not kept
                              0,
                              s->flags,
                              s->public_slots,
                              s->private_slots,
                              s->public_slots - std::min(s->public_slots, Used(*s, false)),
                              s->private_slots - std::min(s->private_slots, Used(*s, true)),
                              s->members,
                              listed ? s->members : 0,
                              s->state};
  for (uint32_t i = 0; i < 11; ++i) g.Store32(out + 4 * i, words[i]);
  g.Store64(out + 48, s->nonce);
  std::memcpy(g.host(out + 56), s->info.data(), s->info.size());
  // +116: the arbitration's XNKID, none here.
  g.Store32(out + 124, listed ? out + kDetailsSize : 0);
  for (uint32_t i = 0; listed && i < s->members; ++i) {
    const uint32_t at = out + kDetailsSize + i * kMemberSize;
    g.Store64(at, s->member[i].xuid);
    g.Store32(at + 8, s->member[i].user);
    g.Store32(at + 12, s->member[i].is_private ? kMemberPrivate : 0);
  }
  return kHrSuccess;
}

// {object, XSESSION_INFO, user, ...}. A local user takes the hosting: the info, with this console's address, goes back
// to the title, which sends it to its peers; the id and key stay the session's (what the console gives a new host is not
// known). No local user (XUSER_INDEX_NONE): the new host's info comes from the title.
uint32_t Sessions::MigrateHost(Guest g, uint32_t buffer, uint32_t length) {
  if (OtherLayout(buffer, length, 24)) return kHrSuccess;
  const uint32_t info = g.Load32(buffer + 4), user = g.Load32(buffer + 8);
  if (!info) return kHrInvalidArg;
  std::lock_guard lock(mutex_);
  Session* s = Find(g, buffer);
  if (!s) return Refuse("xam: XSessionMigrateHost of a session not known");
  const bool local = user < 4;
  if (local) {
    std::memcpy(g.host(info), s->info.data(), s->info.size());
    Net().XNetGetTitleXnAddr(g, info + kInfoAddress);
    std::memcpy(s->info.data(), g.host(info), s->info.size());
    s->flags |= kHost;
  } else {
    if (s->key_registered) Net().ForgetKey(s->info.data());
    std::memcpy(s->info.data(), g.host(info), s->info.size());
    s->key_registered = s->key_registered && Net().XNetRegisterKey(g, info, info + kInfoKey) == 0;
    s->flags &= ~kHost;
  }
  s->user = user;
  return kHrSuccess;
}

bool Sessions::OnFree(uint32_t object) {
  std::lock_guard lock(mutex_);
  for (Session& s : sessions_) {
    if (s.object != object) continue;
    Release(s);
    return true;
  }
  return false;
}

void Sessions::Reset() {
  std::lock_guard lock(mutex_);
  for (Session& s : sessions_) Release(s);
}

}  // namespace any360::sys
