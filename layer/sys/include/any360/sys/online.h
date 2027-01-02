// The games other consoles advertise, behind the session search messages (online_search.h): an advert's XSESSION_INFO
// (session id, XNADDR, key), its slots, properties and contexts. An XNADDR never carries an address (ValidAdvert); the
// peer is named by an opaque identifier the transport gives. The directory is an interface, so the searches run on
// the in-memory one in the tests and on the console until a transport exists.
// Also the interfaces of the player's friends and accepted invite (online_friends.h) and of the statistics
// (online_stats.h).
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace any360::sys::online {

using SessionId = std::array<uint8_t, 8>;     // XNKID
using SessionInfo = std::array<uint8_t, 60>;  // XSESSION_INFO: XNKID (8), XNADDR (36), XNKEY (16)

// XUSER_DATA as the title writes it: the type byte and the 8 value bytes, big-endian. A string or binary value keeps
// its bytes in `blob`.
struct UserData {
  uint8_t type = 0;
  uint64_t value = 0;
  std::vector<uint8_t> blob;
};
struct Property {
  uint32_t id = 0;
  UserData data;
};
struct Context {
  uint32_t id = 0, value = 0;
};

// One game open to join, as its host advertises it.
struct Advert {
  uint32_t title_id = 0;
  SessionInfo info{};
  uint32_t flags = 0;  // XSESSION_CREATE flags
  uint32_t open_public = 0, open_private = 0, filled_public = 0, filled_private = 0;
  std::vector<Property> properties;
  std::vector<Context> contexts;
  uint64_t host_xuid = 0;
  SessionId id() const;
};

// A published advert: never changed once published, shared by the directory and the searches that return it.
using AdvertRef = std::shared_ptr<const Advert>;

// XUSER_DATA's types. A property id's top nibble is its type.
inline constexpr uint8_t kUserDataInt32 = 1, kUserDataInt64 = 2, kUserDataDouble = 3, kUserDataUnicode = 4,
                         kUserDataFloat = 5, kUserDataBinary = 6, kUserDataDateTime = 7;

// What a directory keeps. A string is UTF-16BE: at most kMaxStringBytes in `blob`, the terminating NUL included; the
// cap is the one the callers of property 0x40008109 allow, applied to every string property (Fable II declares its
// gamertag property 0x40008002 with 64 bytes: not yet settled). kMaxSlots is Any360's own limit on each slot count.
inline constexpr size_t kMaxAdverts = 256, kMaxProperties = 64, kMaxContexts = 64, kMaxStringBytes = 32,
                        kMaxBinaryBytes = 1024;
inline constexpr uint32_t kMaxSlots = 255;

// Whether a directory takes `advert`; when not, `why` (may be null) says what is wrong with it.
//   - The XNADDR in `info` carries no address: ina, inaOnline, wPortOnline and abEnet are all zero. abOnline is the
//     transport's opaque random identifier of the peer, never an address nor anything derived from one.
//   - Each of the four slot counts at most kMaxSlots.
//   - At most kMaxProperties properties and kMaxContexts contexts.
//   - Each property's type is a known XUSER_DATA type, the one its id's top nibble names.
//   - A string has an even size, at most kMaxStringBytes, and at most 15 characters before its NUL; a binary value at
//     most kMaxBinaryBytes; every other type has no blob.
bool ValidAdvert(const Advert& advert, std::string* why);

class Directory {
 public:
  virtual ~Directory() = default;
  virtual void Publish(const Advert& advert) = 0;
  virtual void Withdraw(const SessionId& id) = 0;
  // The adverts of `title_id` with at least `open_slots` open public and private slots together (0: full sessions
  // too), newest first, at most `limit`.
  virtual std::vector<AdvertRef> Search(uint32_t title_id, uint32_t limit, uint64_t open_slots = 0) const = 0;
  virtual AdvertRef Find(const SessionId& id) const = 0;
};

// The in-memory directory: the tests', and the console's until a transport exists.
class MemoryDirectory final : public Directory {
 public:
  // Ignores an advert ValidAdvert refuses (one log line a reason). Past kMaxAdverts, the oldest is dropped.
  void Publish(const Advert& advert) override;
  void Withdraw(const SessionId& id) override;
  std::vector<AdvertRef> Search(uint32_t title_id, uint32_t limit, uint64_t open_slots = 0) const override;
  AdvertRef Find(const SessionId& id) const override;

 private:
  mutable std::mutex mutex_;
  std::vector<AdvertRef> adverts_;  // oldest first
};

struct Friend {
  uint64_t xuid = 0;
  std::string gamertag;       // at most 15 characters
  uint32_t state = 0;         // XONLINE_FRIENDSTATE flags
  uint32_t title_id = 0;      // the title it plays, 0 when offline
  SessionId session{};        // the game it is in, zero when none
};

struct Invite {
  uint64_t from_xuid = 0;
  std::string from_gamertag;
  uint32_t title_id = 0;
  SessionInfo info{};
};

class Friends {
 public:
  virtual ~Friends() = default;
  virtual std::vector<Friend> List(uint32_t user) const = 0;
  // The invite `user` accepted and has not yet been taken by the title.
  virtual std::optional<Invite> AcceptedInvite(uint32_t user) const = 0;
  // The same invite, no longer kept once returned.
  virtual std::optional<Invite> TakeAcceptedInvite(uint32_t user) = 0;
};

struct StatsColumn {
  uint16_t id = 0;
  UserData data;
};
struct StatsRow {
  uint64_t xuid = 0;
  uint32_t rank = 0;
  int64_t rating = 0;
  std::string gamertag;
  std::vector<StatsColumn> columns;
};

// The rows of the leaderboard views this console keeps.
class Stats {
 public:
  virtual ~Stats() = default;
  virtual std::vector<StatsRow> Read(uint32_t title_id, uint32_t view, const std::vector<uint64_t>& xuids) const = 0;
  virtual void Write(uint32_t title_id, uint32_t view, const StatsRow& row) = 0;
  virtual void Reset(uint32_t title_id, uint32_t view, uint64_t xuid) = 0;
};

// The in-memory friends and invites of the four users: the tests'. A gamertag is cut to 15 characters. At most
// kMaxFriends friends a user (Any360's own limit); a friend past it is not kept, nor is an invite whose XNADDR carries
// an address (one log line a reason). A user above 3 is ignored.
class MemoryFriends final : public Friends {
 public:
  static constexpr size_t kMaxFriends = 100;
  void Add(uint32_t user, Friend f);
  void Accept(uint32_t user, Invite invite);
  std::vector<Friend> List(uint32_t user) const override;
  std::optional<Invite> AcceptedInvite(uint32_t user) const override;
  std::optional<Invite> TakeAcceptedInvite(uint32_t user) override;

 private:
  mutable std::mutex mutex_;
  std::array<std::vector<Friend>, 4> friends_;
  std::array<std::optional<Invite>, 4> invites_;
};

// The in-memory rows: the tests', and the console's until they are kept on the host.
// At most kMaxStatsRows rows; a new row past it is not kept (one log line).
class MemoryStats final : public Stats {
 public:
  static constexpr size_t kMaxStatsRows = 4096;
  std::vector<StatsRow> Read(uint32_t title_id, uint32_t view, const std::vector<uint64_t>& xuids) const override;
  void Write(uint32_t title_id, uint32_t view, const StatsRow& row) override;
  void Reset(uint32_t title_id, uint32_t view, uint64_t xuid) override;

 private:
  struct Key {
    uint32_t title_id, view;
    uint64_t xuid;
  };
  mutable std::mutex mutex_;
  std::vector<std::pair<Key, StatsRow>> rows_;
};

// The console's parts, set once at start: the in-memory directory, no stats store (the stats messages then answer as
// before: no rows, the rest accepted) and no friends source (the friends and invite messages then answer E_FAIL) until
// one is set.
struct Parts {
  Directory* directory;
  Stats* stats;
  Friends* friends;
};
extern Parts g_online;
inline Parts& Online() { return g_online; }

}  // namespace any360::sys::online
