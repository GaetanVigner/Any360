// The session search messages (app 0xFB): XSessionSearch 0xB0016, XSessionSearchByID 0xB001B, XSessionSearchEx
// 0xB001C, XSessionSearchByIds 0xB0060. Each takes the message's buffer as the XDK wrapper builds it and returns its
// X_HRESULT.
#pragma once

#include <cstdint>

#include "guest.h"

namespace any360::sys::online {

// XSessionSearchByID, 20 bytes: the results' size at +12 and address at +16. Writes XSESSION_SEARCHRESULT_HEADER
// {count, results pointer} as 0, 0: no session. Nothing when the buffer has another length, the address is 0 or the
// size is under the header's 8 bytes.
uint32_t EmptySearchById(Guest g, uint32_t buffer, uint32_t length);

// XSessionSearchEx, 36 bytes: the results' size at +24 and address at +28. The same answer.
uint32_t EmptySearchEx(Guest g, uint32_t buffer, uint32_t length);

}  // namespace any360::sys::online
