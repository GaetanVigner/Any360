#include "any360/sys/online_friends.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "any360/sys/xam_messages.h"

namespace any360::sys::online {
namespace {

constexpr uint32_t kArgumentBytes = 16, kArgumentCountAt = 512, kUsers = 4;

// The argument list holds `count` arguments.
bool Holds(Guest g, uint32_t list, uint32_t count) { return list && g.Load32(list + kArgumentCountAt) == count; }

// Argument `index`'s address: the low word of its 64-bit value.
uint32_t Argument(Guest g, uint32_t list, uint32_t index) { return g.Load32(list + kArgumentBytes * index + 12); }

// `value` big-endian in `size` bytes at `to`.
void Put(uint8_t* to, uint64_t value, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) to[i] = uint8_t(value >> (8 * (size - 1 - i)));
}

std::vector<uint8_t> FriendItem(const Friend& f) {
  std::vector<uint8_t> item(kFriendBytes, 0);
  Put(item.data(), f.xuid, 8);
  std::memcpy(item.data() + 8, f.gamertag.data(), std::min<size_t>(f.gamertag.size(), 15));
  Put(item.data() + 24, f.state, 4);
  std::memcpy(item.data() + 28, f.session.data(), f.session.size());
  Put(item.data() + 36, f.title_id, 4);
  return item;
}

}  // namespace

std::vector<std::vector<uint8_t>> FriendItems(const std::vector<Friend>& friends, uint32_t start, uint32_t count) {
  std::vector<std::vector<uint8_t>> items;
  for (size_t i = start; i < friends.size() && items.size() < count; ++i) items.push_back(FriendItem(friends[i]));
  return items;
}

uint32_t FriendsCreateEnumerator(Guest g, uint32_t, uint32_t length, const Friends& friends,
                                 const EnumeratorCreator& create) {
  if (!Holds(g, length, 5)) return xmsg::kHrFail;
  const uint32_t user_ptr = Argument(g, length, 0), start_ptr = Argument(g, length, 1),
                 count_ptr = Argument(g, length, 2), size_out = Argument(g, length, 3),
                 handle_out = Argument(g, length, 4);
  if (!user_ptr || !start_ptr || !count_ptr || !size_out || !handle_out) return xmsg::kHrFail;
  const uint32_t user = g.Load32(user_ptr), start = g.Load32(start_ptr), count = g.Load32(count_ptr);
  if (user || !count || count > kMaxFriendsPerCall) {
    xmsg::LogLineOnce("xam: XFriendsCreateEnumerator with a user or count of unknown console answer: E_FAIL");
    return xmsg::kHrFail;
  }
  std::vector<std::vector<uint8_t>> items = FriendItems(friends.List(user), start, count);
  if (items.empty()) {
    xmsg::LogLineOnce("xam: XFriendsCreateEnumerator with no friend to list: an enumerator of no friend");
  }
  const uint32_t handle = create(g, kFriendBytes, count, std::move(items));
  if (!handle) return xmsg::kHrFail;
  g.Store32(size_out, count * kFriendBytes);
  g.Store32(handle_out, handle);
  return xmsg::kHrSuccess;
}

uint32_t InviteGetAcceptedInfo(Guest g, uint32_t, uint32_t length, Friends& friends, uint64_t invitee_xuid) {
  if (!Holds(g, length, 2)) return xmsg::kHrFail;
  const uint32_t user_ptr = Argument(g, length, 0), info = Argument(g, length, 1);
  if (!user_ptr || !info) return xmsg::kHrFail;
  const uint32_t user = g.Load32(user_ptr);
  if (user >= kUsers) return xmsg::kHrFail;
  const std::optional<Invite> invite = friends.TakeAcceptedInvite(user);
  if (!invite) return xmsg::kHrFail;
  g.Store64(info, invitee_xuid);
  g.Store64(info + 8, invite->from_xuid);
  g.Store32(info + 16, invite->title_id);
  std::memcpy(g.host(info + 20), invite->info.data(), invite->info.size());
  g.Store32(info + 80, 1);
  return xmsg::kHrSuccess;
}

}  // namespace any360::sys::online
