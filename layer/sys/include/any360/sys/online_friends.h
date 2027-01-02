// The friends and invite messages (app 0xFC): XFriendsCreateEnumerator 0x58020 and XInviteGetAcceptedInfo 0x58023.
// `buffer` is the Live request the XDK wrapper allocates (not read); `length` is the address of the wrapper's argument
// list: 16 bytes an argument (the type 4, then at +8 an address, 64 bits), the arguments' count at +512. A number is
// passed as the address of a word holding it, an output as its own address. Returns the message's X_HRESULT.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "guest.h"
#include "online.h"

namespace any360::sys::online {

inline constexpr uint32_t kFriendBytes = 196;      // XONLINE_FRIEND
inline constexpr uint32_t kInviteInfoBytes = 84;   // XINVITE_INFO
inline constexpr uint32_t kMaxFriendsPerCall = 100;

// The XONLINE_FRIEND items of `friends` from index `start`, at most `count`: XUID at +0, gamertag (at most 15
// characters, NUL padded) at +8, state flags at +24, session id at +28, title id at +36, every other byte 0.
std::vector<std::vector<uint8_t>> FriendItems(const std::vector<Friend>& friends, uint32_t start, uint32_t count);

// Makes an enumerator that hands `items`, each of `item_size` bytes, out `per_call` at a time, as Xam::CreateEnumerator
// does; returns its handle, 0 when none could be made.
using EnumeratorCreator = std::function<uint32_t(Guest g, uint32_t item_size, uint32_t per_call,
                                                 std::vector<std::vector<uint8_t>> items)>;

// XFriendsCreateEnumerator, arguments: user, starting index, friends to return, buffer size out, handle out. Writes the
// size (friends to return * 196) and the handle of an enumerator of the user's friends from the starting index, which
// may hold none (its first XamEnumerate then gives 0 items and ERROR_NO_MORE_FILES). E_FAIL with nothing written: a list
// that is not the five arguments, a null address, a user other than 0 (the one signed in), a count of 0 or above 100,
// no handle.
uint32_t FriendsCreateEnumerator(Guest g, uint32_t buffer, uint32_t length, const Friends& friends,
                                 const EnumeratorCreator& create);

// XInviteGetAcceptedInfo, arguments: user, XINVITE_INFO out. With an accepted invite, writes it (invitee XUID
// `invitee_xuid` at +0, inviter XUID at +8, title id at +16, XSESSION_INFO at +20, from-game-invite 1 at +80), takes
// it and succeeds. E_FAIL with nothing written and nothing cleared: a list that is not the two arguments, a null
// address, a user above 3, no invite; so a second call for the same invite fails (the console's answer to it is
// unknown).
uint32_t InviteGetAcceptedInfo(Guest g, uint32_t buffer, uint32_t length, Friends& friends, uint64_t invitee_xuid);

}  // namespace any360::sys::online
