// The session search messages (app 0xFB): XSessionSearch 0xB0016, XSessionSearchByID 0xB001B, XSessionSearchEx
// 0xB001C, XSessionSearchByIds 0xB0060. Each takes the message's buffer as the XDK wrapper builds it and returns its
// X_HRESULT.
#pragma once

#include <cstdint>

#include "guest.h"
#include "online.h"

namespace any360::sys::online {

// The same messages answered from `directory` with the sessions of `title_id`, newest first.
//
// The results: XSESSION_SEARCHRESULT_HEADER {count, records pointer, 0 when the count is}, count records of 92 bytes
// (XSESSION_INFO, open public and private slots, filled public and private slots, property count, context count,
// properties pointer, contexts pointer), then each result's properties (24 bytes each, 8-byte aligned), contexts
// (8 bytes each) and string and binary bytes (2-byte aligned, a wide NUL after a string). A result whose data does not
// fit in the size left keeps its record, with both counts and pointers 0. The records of all the results come first, so
// every result the size holds at 92 bytes is sent. Nothing is read or written past the size. Always success. Nothing is
// written when the buffer has another length, the address is 0 or the size is under 8.

// XSessionSearch (0xB0016), 32 bytes: procedure +0, results asked for +8, property and context counts +12 and +14,
// their addresses +16 and +20, results' size +24 and address +28. Every session of the title: the query is not applied,
// the first query of each procedure logs one line naming it and the ids it asks for.
uint32_t Search(Guest g, uint32_t buffer, uint32_t length, const Directory& directory, uint32_t title_id);

// XSessionSearchEx (0xB001C), 36 bytes: XSessionSearch's, then the number of users +32. Of the sessions of the title,
// those with that many open slots, public and private together.
uint32_t SearchEx(Guest g, uint32_t buffer, uint32_t length, const Directory& directory, uint32_t title_id);

// XSessionSearchByID (0xB001B), 20 bytes: XNKID +4, results' size +12 and address +16. That session when it is the
// title's, full or not.
uint32_t SearchById(Guest g, uint32_t buffer, uint32_t length, const Directory& directory, uint32_t title_id);

}  // namespace any360::sys::online
