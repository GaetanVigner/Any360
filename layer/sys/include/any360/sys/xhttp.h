// xam.xex XHTTP (NetDll_XHttp*): the console's WinHTTP. No session opens (XHttpOpen fails), so every call on a
// session, connection or request handle fails with ERROR_INVALID_HANDLE; XHttpCrackUrl is WinHTTP's URL cracker on
// an ANSI string.
#pragma once

#include <cstdint>
#include <string_view>

#include "guest.h"

namespace any360::sys {

inline constexpr uint32_t kXHttpUrlComponentsSize = 60;
inline constexpr uint32_t kIcuDecode = 0x10000000, kIcuEscape = 0x80000000, kIcuRejectUserPwd = 0x00004000;

// One component of a cracked URL: its offset and length in the URL, as written by the parser before any decoding.
struct UrlSpan {
  uint32_t offset = 0, length = 0;
  bool present = false;
};
struct CrackedUrl {
  UrlSpan scheme, host, user, password, path, extra;
  int32_t scheme_id = 0;
  uint16_t port = 0;
};

// Splits `url` as WinHttpCrackUrl does. Returns 0, ERROR_WINHTTP_INVALID_URL (12005) or
// ERROR_WINHTTP_UNRECOGNIZED_SCHEME (12006).
uint32_t CrackUrlSpans(std::string_view url, uint32_t flags, CrackedUrl& out);

// NetDll_XHttpCrackUrl(url, length, flags, XHTTP_URL_COMPONENTS*): the Win32 error (0 on success). Fields left as
// the caller set them on failure, except the copy-mode buffers a too-small buffer reports (ERROR_INSUFFICIENT_BUFFER).
uint32_t XHttpCrackUrl(Guest g, uint32_t url, uint32_t length, uint32_t flags, uint32_t components);

}  // namespace any360::sys
