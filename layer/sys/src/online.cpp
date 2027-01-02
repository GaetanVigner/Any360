#include "any360/sys/online.h"

#include <algorithm>
#include <utility>

#include "any360/sys/xam_messages.h"

namespace any360::sys::online {
namespace {

// XNADDR in XSESSION_INFO: ina (4), inaOnline (4), wPortOnline (2), abEnet (6), then abOnline.
constexpr size_t kAddressBegin = 8, kAddressEnd = 24;
// A gamertag: 15 characters and the NUL.
constexpr size_t kMaxStringCharacters = kMaxStringBytes / 2 - 1;

bool CarriesAddress(const SessionInfo& info) {
  return std::any_of(info.begin() + kAddressBegin, info.begin() + kAddressEnd, [](uint8_t byte) { return byte != 0; });
}

const char* Wrong(const Property& property) {
  const UserData& data = property.data;
  if (data.type < kUserDataInt32 || data.type > kUserDataDateTime) return "unknown property type";
  if ((property.id >> 28) != data.type) return "property type other than its id's";
  if (data.type == kUserDataBinary) return data.blob.size() > kMaxBinaryBytes ? "binary property too large" : nullptr;
  if (data.type != kUserDataUnicode) return data.blob.empty() ? nullptr : "number property with a blob";
  if (data.blob.size() % 2) return "string property of an odd size";
  if (data.blob.size() > kMaxStringBytes) return "string property too large";
  size_t characters = 0;
  while (2 * characters < data.blob.size() && (data.blob[2 * characters] || data.blob[2 * characters + 1])) ++characters;
  return characters > kMaxStringCharacters ? "string property of more than 15 characters" : nullptr;
}

const char* Wrong(const Advert& advert) {
  if (CarriesAddress(advert.info)) return "its XNADDR carries an address";
  for (const uint32_t slots : {advert.open_public, advert.open_private, advert.filled_public, advert.filled_private}) {
    if (slots > kMaxSlots) return "a slot count over 255";
  }
  if (advert.properties.size() > kMaxProperties) return "too many properties";
  if (advert.contexts.size() > kMaxContexts) return "too many contexts";
  for (const Property& property : advert.properties) {
    if (const char* why = Wrong(property)) return why;
  }
  return nullptr;
}

}  // namespace

SessionId Advert::id() const {
  SessionId id{};
  std::copy_n(info.begin(), id.size(), id.begin());
  return id;
}

bool ValidAdvert(const Advert& advert, std::string* why) {
  const char* wrong = Wrong(advert);
  if (wrong && why) *why = wrong;
  return !wrong;
}

void MemoryDirectory::Publish(const Advert& advert) {
  std::string why;
  if (!ValidAdvert(advert, &why)) {
    xmsg::LogLineOnce("online: advert refused: " + why);
    return;
  }
  std::lock_guard lock(mutex_);
  const SessionId id = advert.id();
  std::erase_if(adverts_, [&](const AdvertRef& a) { return a->id() == id; });
  if (adverts_.size() >= kMaxAdverts) adverts_.erase(adverts_.begin());
  adverts_.push_back(std::make_shared<const Advert>(advert));
}

void MemoryDirectory::Withdraw(const SessionId& id) {
  std::lock_guard lock(mutex_);
  std::erase_if(adverts_, [&](const AdvertRef& a) { return a->id() == id; });
}

std::vector<AdvertRef> MemoryDirectory::Search(uint32_t title_id, uint32_t limit, uint64_t open_slots) const {
  std::lock_guard lock(mutex_);
  std::vector<AdvertRef> found;
  for (auto it = adverts_.rbegin(); it != adverts_.rend() && found.size() < limit; ++it) {
    const Advert& a = **it;
    if (a.title_id == title_id && uint64_t(a.open_public) + a.open_private >= open_slots) found.push_back(*it);
  }
  return found;
}

AdvertRef MemoryDirectory::Find(const SessionId& id) const {
  std::lock_guard lock(mutex_);
  for (const AdvertRef& a : adverts_) {
    if (a->id() == id) return a;
  }
  return nullptr;
}

void MemoryFriends::Add(uint32_t user, Friend f) {
  if (user >= friends_.size()) return;
  if (f.gamertag.size() > kMaxStringCharacters) f.gamertag.resize(kMaxStringCharacters);
  std::lock_guard lock(mutex_);
  if (friends_[user].size() >= kMaxFriends) {
    xmsg::LogLineOnce("online: friends list full, a new friend not kept");
    return;
  }
  friends_[user].push_back(std::move(f));
}

void MemoryFriends::Accept(uint32_t user, Invite invite) {
  if (user >= invites_.size()) return;
  if (CarriesAddress(invite.info)) {
    xmsg::LogLineOnce("online: invite refused: its XNADDR carries an address");
    return;
  }
  if (invite.from_gamertag.size() > kMaxStringCharacters) invite.from_gamertag.resize(kMaxStringCharacters);
  std::lock_guard lock(mutex_);
  invites_[user] = std::move(invite);
}

std::vector<Friend> MemoryFriends::List(uint32_t user) const {
  if (user >= friends_.size()) return {};
  std::lock_guard lock(mutex_);
  return friends_[user];
}

std::optional<Invite> MemoryFriends::AcceptedInvite(uint32_t user) const {
  if (user >= invites_.size()) return std::nullopt;
  std::lock_guard lock(mutex_);
  return invites_[user];
}

std::optional<Invite> MemoryFriends::TakeAcceptedInvite(uint32_t user) {
  if (user >= invites_.size()) return std::nullopt;
  std::lock_guard lock(mutex_);
  return std::exchange(invites_[user], std::nullopt);
}

std::vector<StatsRow> MemoryStats::Read(uint32_t title_id, uint32_t view, const std::vector<uint64_t>& xuids) const {
  std::lock_guard lock(mutex_);
  std::vector<StatsRow> rows;
  for (const uint64_t xuid : xuids) {
    for (const auto& [key, row] : rows_) {
      if (key.title_id == title_id && key.view == view && key.xuid == xuid) rows.push_back(row);
    }
  }
  return rows;
}

void MemoryStats::Write(uint32_t title_id, uint32_t view, const StatsRow& row) {
  std::lock_guard lock(mutex_);
  for (auto& [key, kept] : rows_) {
    if (key.title_id == title_id && key.view == view && key.xuid == row.xuid) {
      for (const StatsColumn& column : row.columns) {
        auto it = std::find_if(kept.columns.begin(), kept.columns.end(),
                               [&](const StatsColumn& c) { return c.id == column.id; });
        if (it != kept.columns.end()) {
          *it = column;
        } else {
          kept.columns.push_back(column);
        }
      }
      kept.rating = row.rating;
      if (!row.gamertag.empty()) kept.gamertag = row.gamertag;
      return;
    }
  }
  if (rows_.size() >= kMaxStatsRows) {
    xmsg::LogLineOnce("online: stats store full, a new row not kept");
    return;
  }
  rows_.push_back({Key{title_id, view, row.xuid}, row});
}

void MemoryStats::Reset(uint32_t title_id, uint32_t view, uint64_t xuid) {
  std::lock_guard lock(mutex_);
  std::erase_if(rows_, [&](const auto& entry) {
    return entry.first.title_id == title_id && entry.first.view == view && entry.first.xuid == xuid;
  });
}

namespace {
MemoryDirectory g_directory;
}  // namespace
Parts g_online{&g_directory, nullptr, nullptr};

}  // namespace any360::sys::online
