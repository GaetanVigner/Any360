// The local session table behind XamSessionCreateHandle and the XGI session messages (app 0xFB): XSessionCreate,
// Delete, Join, Leave, Start, End, Modify, GetDetails and MigrateHost on this console alone, with no server and no other console.
//
// A message's buffer starts with the session object XamSessionRefObjByHandle gave. A session is found by that object
// and leaves the table, its key forgotten, when the object's memory goes back to the heap. An object the table does
// not hold, a full session and a full table answer E_FAIL with one log line: the console's codes for them are not
// known. A call the session's state does not apply to, and a join of a user not signed in, succeed with nothing done
// and one log line. A buffer of another length than the XDK wrappers send is accepted the same way.
#pragma once

#include <array>
#include <cstdint>
#include <mutex>

#include "guest.h"
#include "instance.h"

namespace any360::sys {

class Sessions {
 public:
  static constexpr uint32_t kCapacity = 32, kMembers = 32;

  // Each takes a message's buffer and its length and answers its X_HRESULT.
  uint32_t Create(Guest g, uint32_t buffer, uint32_t length);
  uint32_t Delete(Guest g, uint32_t buffer, uint32_t length);
  uint32_t Join(Guest g, uint32_t buffer, uint32_t length);
  uint32_t Leave(Guest g, uint32_t buffer, uint32_t length);
  uint32_t Start(Guest g, uint32_t buffer, uint32_t length);
  uint32_t End(Guest g, uint32_t buffer, uint32_t length);
  uint32_t Modify(Guest g, uint32_t buffer, uint32_t length);
  uint32_t GetDetails(Guest g, uint32_t buffer, uint32_t length);
  uint32_t MigrateHost(Guest g, uint32_t buffer, uint32_t length);
  void Reset();
  // The object manager's free hook; true when the object was a session's.
  bool OnFree(uint32_t object);

 private:
  struct Member {
    uint64_t xuid;
    uint32_t user;  // 0xFE (XUSER_INDEX_NONE) for a remote one
    bool is_private;
  };
  struct Session {
    uint32_t object = 0;  // 0: the entry is free
    uint32_t flags = 0, state = 0, user = 0, public_slots = 0, private_slots = 0, members = 0;
    uint64_t nonce = 0;
    std::array<uint8_t, 60> info{};  // XSESSION_INFO, as the title reads it
    bool key_registered = false;
    std::array<Member, kMembers> member{};
  };

  Session* Find(Guest g, uint32_t buffer);
  uint32_t Used(const Session& s, bool is_private) const;
  void Release(Session& s);

  std::mutex mutex_;
  std::array<Session, kCapacity> sessions_{};
};

inline Sessions& LocalSessions() { return Instance<Sessions>::Get(); }

}  // namespace any360::sys
