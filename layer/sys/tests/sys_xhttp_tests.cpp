// any360::sys XHTTP: NetDll_XHttpCrackUrl against WinHttpCrackUrl (Windows), on a generated corpus of URLs (schemes,
// user info, hosts, ports, paths, extra info, every ASCII byte) in pointer, copy and too-small-buffer modes, with the
// flags 0, ICU_DECODE, ICU_ESCAPE, both and ICU_REJECT_USERPWD: the result, the error, and every field written.
// Not compared: the length WinHTTP asks for when an escaped path or extra info does not fit (a fixed 109 of its own
// buffers whatever the URL); Any360 gives the escaped length plus the NUL.
// Everywhere: Far Cry 3's call shape and the fixed cases (bytes 0x80 and up escaped as themselves, bad arguments).
// Run: sys_xhttp_tests
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "any360/sys/xhttp.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif

using any360::sys::Guest;

namespace {

int failures = 0;
#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      ++failures;                                                       \
      if (failures < 40) std::printf("FAILED line %d: %s\n", __LINE__, #cond); \
    }                                                                   \
  } while (0)

std::vector<uint8_t> memory(1 << 16);
Guest G() { return Guest{memory.data()}; }
constexpr uint32_t kUrl = 0x1000, kComponents = 0x2000, kBuffers = 0x3000, kBufferSize = 0x400;

void PutString(uint32_t at, const std::string& s) {
  for (size_t i = 0; i < s.size(); ++i) G().Store8(at + uint32_t(i), uint8_t(s[i]));
  G().Store8(at + uint32_t(s.size()), 0);
}
std::string GetString(uint32_t at) {
  std::string s;
  while (G().Load8(at + uint32_t(s.size()))) s += char(G().Load8(at + uint32_t(s.size())));
  return s;
}

constexpr uint32_t kPointer[6] = {4, 16, 28, 36, 44, 52}, kLength[6] = {8, 20, 32, 40, 48, 56};

// mode: 0 pointer, 1 copy, 2 copy with a buffer of `small` for every component.
void SetUp(int mode, uint32_t small) {
  std::memset(memory.data() + kComponents, 0, 64);
  G().Store32(kComponents, 60);
  for (int i = 0; i < 6; ++i) {
    G().Store32(kComponents + kPointer[i], mode ? kBuffers + uint32_t(i) * kBufferSize : 0);
    G().Store32(kComponents + kLength[i], mode == 2 ? small : mode ? kBufferSize : 1);
    G().Store8(kBuffers + uint32_t(i) * kBufferSize, '#');
  }
}

#if defined(_WIN32)
uint32_t compared = 0;

void Compare(const std::string& url, uint32_t flags, int mode, uint32_t small) {
  std::wstring wide(url.begin(), url.end());
  URL_COMPONENTS c{};
  c.dwStructSize = sizeof c;
  std::vector<wchar_t> buffers(6 * kBufferSize, L'#');
  LPWSTR* pointers[6] = {&c.lpszScheme, &c.lpszHostName, &c.lpszUserName, &c.lpszPassword, &c.lpszUrlPath, &c.lpszExtraInfo};
  DWORD* lengths[6] = {&c.dwSchemeLength, &c.dwHostNameLength, &c.dwUserNameLength, &c.dwPasswordLength, &c.dwUrlPathLength, &c.dwExtraInfoLength};
  for (int i = 0; i < 6; ++i) {
    *pointers[i] = mode ? buffers.data() + i * kBufferSize : nullptr;
    *lengths[i] = mode == 2 ? small : mode ? kBufferSize : 1;
  }
  SetLastError(0);
  const BOOL ok = WinHttpCrackUrl(wide.c_str(), 0, flags, &c);
  const DWORD expected = ok ? 0 : GetLastError();
  PutString(kUrl, url);
  SetUp(mode, small);
  const uint32_t error = any360::sys::XHttpCrackUrl(G(), kUrl, 0, flags, kComponents);
  ++compared;
  bool same = error == expected;
  if (same && (expected == 0 || expected == 122)) {
    same = int32_t(G().Load32(kComponents + 12)) == int32_t(c.nScheme) && G().Load16(kComponents + 24) == c.nPort;
    for (int i = 0; i < 6 && same; ++i) {
      const uint32_t length = G().Load32(kComponents + kLength[i]);
      const bool escaped_too_small = i >= 4 && (flags & any360::sys::kIcuEscape) && expected == 122 && *lengths[i] >= small;
      if (escaped_too_small) continue;
      same = length == *lengths[i];
      const uint32_t pointer = G().Load32(kComponents + kPointer[i]);
      if (!mode) {
        same = same && (*pointers[i] ? pointer == kUrl + uint32_t(*pointers[i] - wide.c_str()) : pointer == 0);
      } else if (expected == 0 || length < small) {
        const std::wstring want = buffers.data() + i * kBufferSize;
        same = same && GetString(pointer) == std::string(want.begin(), want.end());
      } else {
        same = same && G().Load8(pointer) == uint8_t(buffers[i * kBufferSize]);
      }
    }
  }
  if (!same) {
    ++failures;
    if (failures < 40) std::printf("FAILED \"%s\" flags %08X mode %d small %u: error %u, WinHTTP %lu\n", url.c_str(), flags, mode, small, error, expected);
  }
}

void Corpus() {
  const char* schemes[] = {"http", "HTTPS", "ftp", "Gopher", "file", "abc", "", "http:", "https:x"};
  const char* separators[] = {"://", ":/", ":", "//", ""};
  const char* users[] = {"", "u@", "u:p@", "@", "u:@", ":p@", "a@b@", "u%41:p%42@", "u:p:q@"};
  const char* hosts[] = {"h", "Host.com", "", "[::1]", "h%41", "h\\p", "h%3a1", "x-y.z"};
  const char* ports[] = {"", ":", ":80", ":8443", ":0", ":65535", ":65536", ":abc", ":80:90", ":-1", ":00080"};
  const char* paths[] = {"", "/", "/p", "/a/b", "/a%20b", "/%41%zz%4", "/p;x", "/p@x", "/%00x", "/a b"};
  const char* extras[] = {"", "?", "?q=1", "?q=1#f", "#f", "#a?b", "?a?b", "?x y", "?c%20d"};
  const uint32_t flag_sets[] = {0, any360::sys::kIcuDecode, any360::sys::kIcuEscape,
                                any360::sys::kIcuDecode | any360::sys::kIcuEscape, any360::sys::kIcuRejectUserPwd};
  std::mt19937 rng(360);
  for (int n = 0; n < 6000; ++n) {
    std::string url = std::string(schemes[rng() % 9]) + separators[rng() % 5] + users[rng() % 9] + hosts[rng() % 8] +
                      ports[rng() % 11] + paths[rng() % 10] + extras[rng() % 9];
    if (rng() % 4 == 0) {
      const size_t at = url.empty() ? 0 : rng() % url.size();
      url.insert(url.begin() + at, char(1 + rng() % 127));
    }
    const uint32_t flags = flag_sets[rng() % 5];
    Compare(url, flags, 0, 0);
    Compare(url, flags, 1, 0);
    Compare(url, flags, 2, 1 + rng() % 6);
  }
  for (int ch = 1; ch < 128; ++ch) {
    if (ch == '?' || ch == '#') continue;
    for (const uint32_t flags : flag_sets) {
      Compare(std::string("http://h/a") + char(ch) + "b", flags, 1, 0);
      Compare(std::string("http://h/p?a") + char(ch) + "b", flags, 1, 0);
      Compare(std::string("http://u") + char(ch) + "@h" + char(ch) + "/p", flags, 1, 0);
    }
  }
}
#endif

void FixedCases() {
  // Far Cry 3 (sub_83B8FD20): a 60-byte structure, host and path copied into the caller's buffers, flags 0.
  PutString(kUrl, "http://ubi.example.com:8080/news/feed.xml?lang=en");
  std::memset(memory.data() + kComponents, 0, 64);
  G().Store32(kComponents, 60);
  G().Store32(kComponents + 16, kBuffers);
  G().Store32(kComponents + 20, 64);
  G().Store32(kComponents + 44, kBuffers + 0x100);
  G().Store32(kComponents + 48, 128);
  CHECK(any360::sys::XHttpCrackUrl(G(), kUrl, 0, 0, kComponents) == 0);
  CHECK(GetString(kBuffers) == "ubi.example.com" && G().Load32(kComponents + 20) == 15);
  CHECK(GetString(kBuffers + 0x100) == "/news/feed.xml" && G().Load32(kComponents + 48) == 14);
  CHECK(G().Load32(kComponents + 12) == 1 && G().Load16(kComponents + 24) == 8080);
  CHECK(G().Load32(kComponents + 4) == 0 && G().Load32(kComponents + 52) == 0);
  // Its length argument: only the first bytes are the URL.
  SetUp(0, 0);
  CHECK(any360::sys::XHttpCrackUrl(G(), kUrl, 22, 0, kComponents) == 0);
  CHECK(G().Load32(kComponents + 16) == kUrl + 7 && G().Load32(kComponents + 20) == 15 && G().Load32(kComponents + 48) == 0);
  // Bad arguments: ERROR_INVALID_PARAMETER, nothing written.
  G().Store32(kComponents, 59);
  CHECK(any360::sys::XHttpCrackUrl(G(), kUrl, 0, 0, kComponents) == 87);
  G().Store32(kComponents, 60);
  CHECK(any360::sys::XHttpCrackUrl(G(), 0, 0, 0, kComponents) == 87);
  CHECK(any360::sys::XHttpCrackUrl(G(), kUrl, 0, 0, 0) == 87);
  SetUp(0, 0);
  CHECK(any360::sys::XHttpCrackUrl(G(), kUrl, 0, any360::sys::kIcuDecode, kComponents) == 87);
  // An ANSI byte 0x80 and up: escaped as that byte.
  PutString(kUrl, "http://h/a\xE9" "b?c\x80");
  SetUp(1, 0);
  CHECK(any360::sys::XHttpCrackUrl(G(), kUrl, 0, any360::sys::kIcuEscape, kComponents) == 0);
  CHECK(GetString(kBuffers + 4 * kBufferSize) == "/a%E9b" && GetString(kBuffers + 5 * kBufferSize) == "?c%80");
}

}  // namespace

int main() {
  FixedCases();
#if defined(_WIN32)
  Corpus();
  std::printf("sys_xhttp_tests: %u calls compared with WinHttpCrackUrl\n", compared);
  // Far Cry 3's call, the components set again each time: Any360's cracker against the host's.
  {
    const char* url = "http://ubi.example.com:8080/news/feed.xml?lang=en";
    const std::wstring wide(url, url + std::strlen(url));
    PutString(kUrl, url);
    wchar_t host[64], path[128];
    double ours = 1e30, theirs = 1e30;
    for (int r = 0; r < 9; ++r) {
      auto start = std::chrono::steady_clock::now();
      for (int i = 0; i < 20000; ++i) {
        std::memset(memory.data() + kComponents, 0, 64);
        G().Store32(kComponents, 60);
        G().Store32(kComponents + 16, kBuffers), G().Store32(kComponents + 20, 64);
        G().Store32(kComponents + 44, kBuffers + 0x100), G().Store32(kComponents + 48, 128);
        any360::sys::XHttpCrackUrl(G(), kUrl, 0, 0, kComponents);
      }
      ours = std::min(ours, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / 20000);
      start = std::chrono::steady_clock::now();
      for (int i = 0; i < 20000; ++i) {
        URL_COMPONENTS c{};
        c.dwStructSize = sizeof c;
        c.lpszHostName = host, c.dwHostNameLength = 64, c.lpszUrlPath = path, c.dwUrlPathLength = 128;
        WinHttpCrackUrl(wide.c_str(), 0, 0, &c);
      }
      theirs = std::min(theirs, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / 20000);
    }
    std::printf("sys_xhttp_tests: Far Cry 3's crack: Any360 %.1f ns, host WinHttpCrackUrl %.1f ns a call (fastest of 9)\n", ours, theirs);
  }
#endif
  std::printf("sys_xhttp_tests: %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
