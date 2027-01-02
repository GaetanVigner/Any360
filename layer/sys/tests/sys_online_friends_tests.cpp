// XFriendsCreateEnumerator and XInviteGetAcceptedInfo (online_friends.h): the argument list as the XDK wrappers
// build it, every byte written, no friend and several, the starting index and the count, the refused calls, an
// invite present, absent and asked for twice; the expectations of a filled list and of a present invite do not hold
// for E_FAIL. The in-memory store's limits; then both messages through the Live table, with no friends source and
// with one, the enumerator the console makes read back with XEnumerate, an empty one too, with and without an
// overlapped.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "any360/sys/guest.h"
#include "any360/sys/objects.h"
#include "any360/sys/online.h"
#include "any360/sys/online_friends.h"
#include "any360/sys/xam.h"
#include "any360/sys/xam_messages.h"

using namespace any360::sys;

namespace {

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kBytes = 0x10000, kRequest = 0x400, kList = 0x1000, kNumbers = 0x2000, kSizeOut = 0x2100,
                   kHandleOut = 0x2110, kInfo = 0x3000;
constexpr uint8_t kUntouched = 0xCD;
constexpr uint32_t kHandle = 0xF8000044;
constexpr uint64_t kInvitee = 0xE000000012345678ull;

struct Memory {
  std::vector<uint8_t> bytes = std::vector<uint8_t>(kBytes, kUntouched);
  Guest g{bytes.data()};
};

// The wrapper's argument list: the type 4 and the sign-extended address of each argument, their count at +512.
void Arguments(Guest g, const std::vector<uint32_t>& addresses) {
  for (uint32_t i = 0; i < addresses.size(); ++i) {
    g.Store32(kList + 16 * i, 4);
    g.Store64(kList + 16 * i + 8, uint64_t(int64_t(int32_t(addresses[i]))));
  }
  g.Store32(kList + 512, uint32_t(addresses.size()));
}

void FriendsCall(Guest g, uint32_t user, uint32_t start, uint32_t count) {
  g.Store32(kNumbers, user);
  g.Store32(kNumbers + 4, start);
  g.Store32(kNumbers + 8, count);
  Arguments(g, {kNumbers, kNumbers + 4, kNumbers + 8, kSizeOut, kHandleOut});
}

void InviteCall(Guest g, uint32_t user) {
  g.Store32(kNumbers, user);
  Arguments(g, {kNumbers, kInfo});
}

// What the enumerator was made with.
struct Made {
  uint32_t calls = 0, item_size = 0, per_call = 0, handle = kHandle;
  std::vector<std::vector<uint8_t>> items;
  online::EnumeratorCreator Creator() {
    return [this](Guest, uint32_t size, uint32_t per, std::vector<std::vector<uint8_t>> made) {
      ++calls;
      item_size = size;
      per_call = per;
      items = std::move(made);
      return handle;
    };
  }
};

online::Friend Friend(uint32_t n) {
  online::Friend f;
  f.xuid = 0x0009000001020300ull + n;
  f.gamertag = "Friend" + std::to_string(n);
  f.state = 0x11;  // online, joinable
  f.title_id = 0x4D5307DC;
  for (uint32_t i = 0; i < 8; ++i) f.session[i] = uint8_t(0xA0 + n + i);
  return f;
}

std::vector<uint8_t> ExpectedFriend(const online::Friend& f) {
  std::vector<uint8_t> item(196, 0);
  for (uint32_t i = 0; i < 8; ++i) item[i] = uint8_t(f.xuid >> (56 - 8 * i));
  std::memcpy(item.data() + 8, f.gamertag.data(), f.gamertag.size() < 15 ? f.gamertag.size() : 15);
  for (uint32_t i = 0; i < 4; ++i) item[24 + i] = uint8_t(f.state >> (24 - 8 * i));
  std::memcpy(item.data() + 28, f.session.data(), 8);
  for (uint32_t i = 0; i < 4; ++i) item[36 + i] = uint8_t(f.title_id >> (24 - 8 * i));
  return item;
}

// Only [at, at + size) of each range differs between the two memories.
bool OnlyWritten(const Memory& after, const Memory& before, const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
  for (uint32_t at = 0; at < kBytes; ++at) {
    bool written = false;
    for (const auto& [first, size] : ranges) written = written || (at >= first && at < first + size);
    if (!written && after.bytes[at] != before.bytes[at]) return false;
  }
  return true;
}

void Items() {
  const std::vector<online::Friend> three = {Friend(0), Friend(1), Friend(2)};
  CHECK(online::FriendItems({}, 0, 100).empty());
  const auto all = online::FriendItems(three, 0, 100);
  CHECK(all.size() == 3);
  for (uint32_t i = 0; i < all.size(); ++i) CHECK(all[i] == ExpectedFriend(three[i]));
  const auto one = online::FriendItems(three, 1, 1);
  CHECK(one.size() == 1 && one[0] == ExpectedFriend(three[1]));
  CHECK(online::FriendItems(three, 3, 100).empty());
  CHECK(online::FriendItems(three, 0xFFFFFFFF, 100).empty());
  CHECK(online::FriendItems(three, 0, 0).empty());
  online::Friend longer = Friend(3);
  longer.gamertag = "ABCDEFGHIJKLMNOPQRST";
  const auto cut = online::FriendItems({longer}, 0, 1);
  CHECK(cut.size() == 1 && cut[0] == ExpectedFriend(longer) && cut[0][22] == 'O' && cut[0][23] == 0);
}

// The answer to a user with two friends: success, the size, the handle, the two items.
bool FriendsAnswered(bool today) {
  online::MemoryFriends friends;
  friends.Add(0, Friend(0));
  friends.Add(0, Friend(1));
  Made made;
  Memory m;
  FriendsCall(m.g, 0, 0, 100);
  const Memory before = m;
  const Guest after = m.g;
  const uint32_t result = today ? xmsg::Fail(after, kRequest, kList)
                                : online::FriendsCreateEnumerator(after, kRequest, kList, friends, made.Creator());
  return result == xmsg::kHrSuccess && after.Load32(kSizeOut) == 19600 && after.Load32(kHandleOut) == kHandle &&
         made.calls == 1 && made.item_size == 196 && made.per_call == 100 && made.items.size() == 2 &&
         made.items[0] == ExpectedFriend(Friend(0)) && made.items[1] == ExpectedFriend(Friend(1)) &&
         OnlyWritten(m, before, {{kSizeOut, 4}, {kHandleOut, 4}});
}

void Enumerators() {
  CHECK(FriendsAnswered(false));
  CHECK(!FriendsAnswered(true));

  online::MemoryFriends friends;
  const auto none = [&](uint32_t start) {
    Made made;
    Memory m;
    FriendsCall(m.g, 0, start, 100);
    const Memory before = m;
    CHECK(online::FriendsCreateEnumerator(m.g, kRequest, kList, friends, made.Creator()) == xmsg::kHrSuccess);
    CHECK(made.calls == 1 && made.item_size == 196 && made.per_call == 100 && made.items.empty());
    CHECK(m.g.Load32(kSizeOut) == 19600 && OnlyWritten(m, before, {{kSizeOut, 4}, {kHandleOut, 4}}));
  };
  none(0);  // no friend
  friends.Add(0, Friend(0));
  friends.Add(0, Friend(1));
  none(2);  // none from the starting index
  {  // from the starting index, one at a time
    Made made;
    Memory m;
    FriendsCall(m.g, 0, 1, 1);
    CHECK(online::FriendsCreateEnumerator(m.g, kRequest, kList, friends, made.Creator()) == xmsg::kHrSuccess);
    CHECK(made.per_call == 1 && made.items.size() == 1 && made.items[0] == ExpectedFriend(Friend(1)));
    CHECK(m.g.Load32(kSizeOut) == 196);
  }
}

void RefusedEnumerators() {
  online::MemoryFriends friends;
  friends.Add(0, Friend(0));
  friends.Add(1, Friend(1));
  const auto refused = [&](auto prepare, uint32_t list, uint32_t handle, uint32_t calls) {
    Made made;
    made.handle = handle;
    Memory m;
    FriendsCall(m.g, 0, 0, 100);
    prepare(m.g);
    const Memory before = m;
    CHECK(online::FriendsCreateEnumerator(m.g, kRequest, list, friends, made.Creator()) == xmsg::kHrFail);
    CHECK(made.calls == calls);
    CHECK(m.bytes == before.bytes);
  };
  refused([](Guest) {}, 0, kHandle, 0);
  refused([](Guest g) { g.Store32(kList + 512, 2); }, kList, kHandle, 0);
  for (uint32_t i = 0; i < 5; ++i) refused([i](Guest g) { g.Store64(kList + 16 * i + 8, 0); }, kList, kHandle, 0);
  refused([](Guest g) { g.Store32(kNumbers, 1); }, kList, kHandle, 0);  // a user not signed in
  refused([](Guest g) { g.Store32(kNumbers, 4); }, kList, kHandle, 0);
  refused([](Guest g) { g.Store32(kNumbers + 8, 0); }, kList, kHandle, 0);
  refused([](Guest g) { g.Store32(kNumbers + 8, 101); }, kList, kHandle, 0);
  refused([](Guest) {}, kList, 0, 1);  // no handle to give
}

online::Invite Invitation() {
  online::Invite invite;
  invite.from_xuid = 0x0009000099887766ull;
  invite.from_gamertag = "Host";
  invite.title_id = 0x4D5307DC;
  // The XNADDR's address bytes (ina, inaOnline, wPortOnline, abEnet) are zero.
  for (uint32_t i = 0; i < invite.info.size(); ++i) invite.info[i] = i >= 8 && i < 24 ? 0 : uint8_t(i + 1);
  return invite;
}

std::vector<uint8_t> ExpectedInfo(const online::Invite& invite) {
  std::vector<uint8_t> info(84, 0);
  for (uint32_t i = 0; i < 8; ++i) info[i] = uint8_t(kInvitee >> (56 - 8 * i));
  for (uint32_t i = 0; i < 8; ++i) info[8 + i] = uint8_t(invite.from_xuid >> (56 - 8 * i));
  for (uint32_t i = 0; i < 4; ++i) info[16 + i] = uint8_t(invite.title_id >> (24 - 8 * i));
  std::memcpy(info.data() + 20, invite.info.data(), 60);
  info[83] = 1;
  return info;
}

// The answer to a user with an accepted invite: success, the 84 bytes, the invite taken.
bool InviteAnswered(bool today) {
  online::MemoryFriends friends;
  friends.Accept(0, Invitation());
  Memory m;
  InviteCall(m.g, 0);
  const Memory before = m;
  const uint32_t result = today ? xmsg::Fail(m.g, kRequest, kList)
                                : online::InviteGetAcceptedInfo(m.g, kRequest, kList, friends, kInvitee);
  const std::vector<uint8_t> expected = ExpectedInfo(Invitation());
  return result == xmsg::kHrSuccess && std::memcmp(m.g.host(kInfo), expected.data(), expected.size()) == 0 &&
         OnlyWritten(m, before, {{kInfo, 84}}) && !friends.AcceptedInvite(0);
}

void Invites() {
  CHECK(InviteAnswered(false));
  CHECK(!InviteAnswered(true));

  online::MemoryFriends friends;
  const auto refused = [&](auto prepare, uint32_t user, uint32_t list) {
    Memory m;
    InviteCall(m.g, user);
    prepare(m.g);
    const Memory before = m;
    CHECK(online::InviteGetAcceptedInfo(m.g, kRequest, list, friends, kInvitee) == xmsg::kHrFail);
    CHECK(m.bytes == before.bytes);
  };
  refused([](Guest) {}, 0, kList);  // none accepted

  friends.Accept(1, Invitation());
  refused([](Guest) {}, 0, kList);  // another user's
  refused([](Guest) {}, 4, kList);
  refused([](Guest) {}, 1, 0);
  refused([](Guest g) { g.Store32(kList + 512, 5); }, 1, kList);
  refused([](Guest g) { g.Store64(kList + 8, 0); }, 1, kList);
  refused([](Guest g) { g.Store64(kList + 24, 0); }, 1, kList);
  CHECK(friends.AcceptedInvite(1).has_value());

  {  // taken once; the second call finds none
    Memory m;
    InviteCall(m.g, 1);
    CHECK(online::InviteGetAcceptedInfo(m.g, kRequest, kList, friends, kInvitee) == xmsg::kHrSuccess);
    CHECK(!friends.AcceptedInvite(1));
  }
  refused([](Guest) {}, 1, kList);
}

void StoreLimits() {
  online::MemoryFriends friends;
  online::Friend longer = Friend(0);
  longer.gamertag = "ABCDEFGHIJKLMNOPQRST";
  friends.Add(0, longer);
  CHECK(friends.List(0).size() == 1 && friends.List(0)[0].gamertag == "ABCDEFGHIJKLMNO");
  for (uint32_t i = 1; i < 120; ++i) friends.Add(0, Friend(i));
  CHECK(friends.List(0).size() == online::MemoryFriends::kMaxFriends);
  CHECK(friends.List(0).back().xuid == Friend(99).xuid);
  friends.Add(4, Friend(0));
  CHECK(friends.List(4).empty() && friends.List(1).empty());

  for (uint32_t at = 8; at < 24; ++at) {
    online::Invite addressed = Invitation();
    addressed.info[at] = 1;
    friends.Accept(0, addressed);
    CHECK(!friends.AcceptedInvite(0));
  }
  online::Invite named = Invitation();
  named.from_gamertag = "ABCDEFGHIJKLMNOPQRST";
  friends.Accept(0, named);
  CHECK(friends.AcceptedInvite(0) && friends.AcceptedInvite(0)->from_gamertag == "ABCDEFGHIJKLMNO");
}

// XFriendsCreateEnumerator (0x58020) and XInviteGetAcceptedInfo (0x58023) through the Live table, as
// XMsgInProcessCall reaches them.
void Table() {
  constexpr uint32_t kHeap = 0x10000, kBuffer = 0x4000, kEnumerated = 0x5000;
  std::vector<uint8_t> bytes(0x80000, kUntouched);
  const Guest g{bytes.data()};
  std::memset(bytes.data() + kHeap, 0, 0x8000);
  Objects().SetKernelHeap(kHeap, 0x8000);
  Objects().SetGuest(g);
  Objects().Reset();
  XamState().Reset();
  XamState().title().xuid = kInvitee;
  std::vector<std::string> log;
  const auto send = [&](uint32_t id) { return xmsg::Dispatch(g, xmsg::kAppLiveBase, id, kRequest, kList); };
  const auto logged = [&](const char* id, const char* name) {
    return std::string("xam: message ") + id + " to app 0xFC: " + name + ": no source for the console's answer, kept as before";
  };

  CHECK(online::Online().friends == nullptr);
  xmsg::SetLog([&](const std::string& line) { log.push_back(line); });
  FriendsCall(g, 0, 0, 100);
  std::vector<uint8_t> before = bytes;
  CHECK(send(0x58020) == xmsg::kHrFail && bytes == before);
  InviteCall(g, 0);
  before = bytes;
  CHECK(send(0x58023) == xmsg::kHrFail && bytes == before);
  CHECK(log.size() == 2 && log[0] == logged("0x00058020", "XFriendsCreateEnumerator") &&
        log[1] == logged("0x00058023", "XInviteGetAcceptedInfo"));

  online::MemoryFriends friends;
  friends.Add(0, Friend(0));
  friends.Add(0, Friend(1));
  friends.Accept(0, Invitation());
  online::Online().friends = &friends;

  FriendsCall(g, 0, 0, 100);
  CHECK(send(0x58020) == xmsg::kHrSuccess && g.Load32(kSizeOut) == 19600);
  const uint32_t handle = g.Load32(kHandleOut);
  CHECK(XamState().Enumerate(g, handle, 0, kEnumerated, 19600, kBuffer, 0) == 0 && g.Load32(kBuffer) == 2);
  for (uint32_t i = 0; i < 2; ++i) {
    CHECK(std::memcmp(g.host(kEnumerated + 196 * i), ExpectedFriend(Friend(i)).data(), 196) == 0);
  }
  CHECK(XamState().Enumerate(g, handle, 0, kEnumerated, 19600, kBuffer, 0) != 0 && g.Load32(kBuffer) == 0);
  CHECK(Objects().Close(handle) == 0);

  // A user with no friend: success, an enumerator of no item, ERROR_NO_MORE_FILES at once, with and without an
  // overlapped.
  constexpr uint32_t kOverlapped = 0x6000;
  online::MemoryFriends lonely;
  online::Online().friends = &lonely;
  for (const bool overlapped : {false, true}) {
    FriendsCall(g, 0, 0, 100);
    CHECK(send(0x58020) == xmsg::kHrSuccess && g.Load32(kSizeOut) == 19600);
    const uint32_t empty = g.Load32(kHandleOut);
    CHECK(empty != 0);
    std::memset(g.host(kOverlapped), 0, 0x1C);
    g.Store32(kBuffer, 0xFFFFFFFF);
    if (overlapped) {
      CHECK(XamState().Enumerate(g, empty, 0, kEnumerated, 19600, kBuffer, kOverlapped) == kErrorIoPending);
      CHECK(g.Load32(kOverlapped) == kErrorNoMoreFiles && g.Load32(kOverlapped + 4) == 0 &&
            g.Load32(kOverlapped + 0x18) == (0x80070000u | kErrorNoMoreFiles));
    } else {
      CHECK(XamState().Enumerate(g, empty, 0, kEnumerated, 19600, kBuffer, 0) == kErrorNoMoreFiles);
      CHECK(g.Load32(kBuffer) == 0);
    }
    CHECK(Objects().Close(empty) == 0);
  }
  online::Online().friends = &friends;

  InviteCall(g, 0);
  CHECK(send(0x58023) == xmsg::kHrSuccess);
  CHECK(std::memcmp(g.host(kInfo), ExpectedInfo(Invitation()).data(), 84) == 0);
  before = bytes;
  CHECK(send(0x58023) == xmsg::kHrFail && bytes == before);

  online::Online().friends = nullptr;
  xmsg::SetLog({});
  XamState().Reset();
}

}  // namespace

int main() {
  Items();
  Enumerators();
  RefusedEnumerators();
  Invites();
  StoreLimits();
  Table();
  std::printf("sys_online_friends_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
