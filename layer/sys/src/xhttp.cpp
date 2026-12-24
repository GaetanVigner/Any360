#include "any360/sys/xhttp.h"

#include <cstring>
#include <string>

namespace any360::sys {

namespace {

constexpr uint32_t kErrorInvalidParameter = 87, kErrorInsufficientBuffer = 122, kInvalidUrl = 12005,
                   kUnrecognizedScheme = 12006;

bool SameIgnoringCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const char x = char(a[i] >= 'A' && a[i] <= 'Z' ? a[i] + 32 : a[i]);
    if (x != b[i]) return false;
  }
  return true;
}

int Hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool Escaped(uint8_t c, bool extra) {
  if (c <= 0x20 || c >= 0x7F) return true;
  switch (c) {
    case '"': case '%': case '<': case '>': case '[': case '\\': case ']': case '^': case '`': case '{': case '|':
    case '}': case '~':
      return true;
    case '#':
      return extra;
    default:
      return false;
  }
}

// Percent-decodes `in`; false when a %00 would end the string.
bool Decode(std::string_view in, std::string& out) {
  out.clear();
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '%' && i + 2 < in.size() && Hex(in[i + 1]) >= 0 && Hex(in[i + 2]) >= 0) {
      const char c = char(Hex(in[i + 1]) * 16 + Hex(in[i + 2]));
      if (c == 0) return false;
      out += c;
      i += 2;
    } else {
      out += in[i];
    }
  }
  return true;
}

void Escape(std::string_view in, bool extra, std::string& out) {
  static constexpr char kDigits[] = "0123456789ABCDEF";
  out.clear();
  for (const char ch : in) {
    const uint8_t c = uint8_t(ch);
    if (Escaped(c, extra)) {
      out += '%';
      out += kDigits[c >> 4];
      out += kDigits[c & 15];
    } else {
      out += ch;
    }
  }
}

}  // namespace

uint32_t CrackUrlSpans(std::string_view url, uint32_t flags, CrackedUrl& out) {
  out = {};
  const size_t colon = url.find(':');
  if (colon == std::string_view::npos || colon == 0) return kUnrecognizedScheme;
  const std::string_view scheme = url.substr(0, colon);
  int32_t id = 0;
  uint16_t port = 0;
  if (SameIgnoringCase(scheme, "http")) id = 1, port = 80;
  else if (SameIgnoringCase(scheme, "https")) id = 2, port = 443;
  else if (SameIgnoringCase(scheme, "ftp")) id = 3;
  else if (SameIgnoringCase(scheme, "gopher")) id = -1;
  else return kUnrecognizedScheme;
  if (url.substr(colon + 1, 2) != "//") return kInvalidUrl;
  const size_t start = colon + 3;
  size_t end = url.find_first_of("/?#", start);
  if (end == std::string_view::npos) end = url.size();
  size_t host = start;
  const size_t at = url.substr(start, end - start).find('@');
  if (at != std::string_view::npos) {
    if (flags & kIcuRejectUserPwd) return kInvalidUrl;
    const size_t user_end = start + at;
    const size_t user_colon = url.substr(start, at).find(':');
    if (user_colon == std::string_view::npos) {
      if (at) out.user = {uint32_t(start), uint32_t(at), true};
    } else {
      if (user_colon) out.user = {uint32_t(start), uint32_t(user_colon), true};
      const size_t pass = start + user_colon + 1;
      if (user_end > pass) out.password = {uint32_t(pass), uint32_t(user_end - pass), true};
    }
    host = user_end + 1;
  }
  size_t host_end = end;
  size_t search = host;
  if (host < end && url[host] == '[') {
    const size_t close = url.substr(host, end - host).find(']');
    if (close != std::string_view::npos) search = host + close;
  }
  const size_t port_colon = url.substr(search, end - search).find(':');
  if (port_colon != std::string_view::npos) {
    host_end = search + port_colon;
    const std::string_view digits = url.substr(host_end + 1, end - host_end - 1);
    if (!digits.empty()) {
      uint32_t value = 0;
      for (const char c : digits) {
        if (c < '0' || c > '9') return kInvalidUrl;
        value = value * 10 + uint32_t(c - '0');
        if (value > 65535) return kInvalidUrl;
      }
      port = uint16_t(value);
    }
  }
  if (host_end == host) return kInvalidUrl;
  out.scheme = {0, uint32_t(colon), true};
  out.host = {uint32_t(host), uint32_t(host_end - host), true};
  size_t extra = url.find_first_of("?#", end);
  if (extra == std::string_view::npos) extra = url.size();
  out.path = {uint32_t(end), uint32_t(extra - end), true};
  out.extra = {uint32_t(extra), uint32_t(url.size() - extra), true};
  out.scheme_id = id;
  out.port = port;
  return 0;
}

uint32_t XHttpCrackUrl(Guest g, uint32_t url, uint32_t length, uint32_t flags, uint32_t components) {
  if (!url || !components || g.Load32(components) != kXHttpUrlComponentsSize) return kErrorInvalidParameter;
  struct Field {
    uint32_t pointer, length;
    UrlSpan CrackedUrl::*span;
    bool escape, extra;
  };
  static constexpr Field kFields[] = {
      {4, 8, &CrackedUrl::scheme, false, false},    {16, 20, &CrackedUrl::host, false, false},
      {28, 32, &CrackedUrl::user, false, false},    {36, 40, &CrackedUrl::password, false, false},
      {44, 48, &CrackedUrl::path, true, false},     {52, 56, &CrackedUrl::extra, true, true},
  };
  const bool transform = flags & (kIcuDecode | kIcuEscape);
  if (transform) {
    for (const Field& f : kFields) {
      if (g.Load32(components + f.length) && !g.Load32(components + f.pointer)) return kErrorInvalidParameter;
    }
  }
  const char* host_url = reinterpret_cast<const char*>(g.host(url));
  const std::string_view text = length ? std::string_view(host_url, length) : std::string_view(host_url);
  CrackedUrl cracked;
  if (const uint32_t error = CrackUrlSpans(text, flags, cracked)) return error;
  uint32_t result = 0;
  thread_local std::string decoded, escaped;
  for (const Field& f : kFields) {
    const uint32_t wanted = g.Load32(components + f.length);
    if (!wanted) continue;
    const UrlSpan& span = cracked.*f.span;
    const uint32_t pointer = g.Load32(components + f.pointer);
    if (!pointer) {
      g.Store32(components + f.pointer, span.present ? url + span.offset : 0);
      g.Store32(components + f.length, span.length);
      continue;
    }
    std::string_view value = text.substr(span.offset, span.length);
    const bool escape = (flags & kIcuEscape) && f.escape;
    if (span.length >= wanted) {
      if (escape) Escape(value, f.extra, escaped);
      g.Store8(pointer, 0);
      g.Store32(components + f.length, uint32_t((escape ? escaped.size() : value.size()) + 1));
      result = kErrorInsufficientBuffer;
      continue;
    }
    if (flags & kIcuDecode) {
      if (!Decode(value, decoded)) return kInvalidUrl;
      value = decoded;
    }
    if (escape) {
      Escape(value, f.extra, escaped);
      value = escaped;
    }
    if (value.size() >= wanted) {
      g.Store8(pointer, 0);
      g.Store32(components + f.length, uint32_t(value.size() + 1));
      result = kErrorInsufficientBuffer;
      continue;
    }
    uint8_t* to = g.host(pointer);
    std::memcpy(to, value.data(), value.size());
    to[value.size()] = 0;
    g.Store32(components + f.length, uint32_t(value.size()));
  }
  g.Store32(components + 12, uint32_t(cracked.scheme_id));
  g.Store16(components + 24, cracked.port);
  return result;
}

}  // namespace any360::sys
