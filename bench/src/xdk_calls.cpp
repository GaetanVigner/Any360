#include "xdk_calls.h"

#include "call_table.h"

#include <bit>
#include <chrono>
#include <cstring>

#include "any360/xdk/crt.h"
#include "any360/xdk/crt_reference.h"
#include "any360/xdk/d3d.h"
#include "any360/xdk/d3d_reference.h"
#include "any360/xdk/xapi.h"
#include "any360/xdk/xapi_reference.h"

namespace any360::bench {

const char* const XdkCalls::kGroupNames[kGroupCount] = {
    "memcpy/memmove/memset", "XMemCpy/XMemSet", "str* and toupper/tolower", "wcs* and mbtowc",
    "_finite/_isnan/_get_exp", "XAPI last error", "D3D resource AddRef/Release", "D3D types, sizes, format blocks",
};

namespace {

namespace xdk = any360::xdk;
namespace ref = any360::xdk::reference;
using Clock = std::chrono::steady_clock;

// A half's layout (offsets from the half), the two halves one after the other, the two stacks after them.
enum : uint32_t {
  kMem = 0x0000,       // the memory groups' first destinations, one area a size
  kMem2 = 0x6000,      // their second destinations
  kSrc = 0xC000,       // 16 KB + 256 of pattern
  kStr = 0x11000,      // the strings read
  kStrOut = 0x12000,   // the strings written
  kRes = 0x13000,      // the D3D resources and the sizes written
  kPcr = 0x14000,      // a processor control region: +256 the thread, +336 0
  kThread = 0x14100,   // its thread: the last error at +352
  kHalf = 0x18000,
  kStacks = 2 * kHalf, // the natives' stack pointer at +0x100, the reference's at +0x300
};
constexpr uint32_t kSizes[5] = {64, 256, 1024, 4096, 16384};
constexpr uint32_t kSizeAt[5] = {0, 128, 448, 1536, 5696};  // each area a size + 64 past the one before

// The strings read, the same in both halves.
constexpr const char* kS0 = "game:\\Data\\Textures\\city_block_07.dds";
constexpr const char* kS1 = "GAME:\\data\\textures\\CITY_BLOCK_07.DDS";
constexpr const char* kS2 = "game:\\Data\\Textures\\city_block_08.dds";
constexpr const char* kS3 = "block_0";
constexpr const char* kS4 = "missing";
constexpr const char* kS5 = "_hud";
constexpr const char16_t* kW0 = u"Save Game 01";
constexpr const char16_t* kW1 = u"Save Game 02";
enum : uint32_t {
  kAtS0 = kStr, kAtS1 = kStr + 0x40, kAtS2 = kStr + 0x80, kAtS3 = kStr + 0xC0, kAtS4 = kStr + 0xE0, kAtS5 = kStr + 0x100,
  kAtW0 = kStr + 0x200, kAtW1 = kStr + 0x240, kAtM0 = kStr + 0x280, kAtM1 = kStr + 0x284,
  kAtOut0 = kStrOut, kAtOut1 = kStrOut + 0x100, kAtOut2 = kStrOut + 0x180, kAtOut3 = kStrOut + 0x200,
};

// The D3D resources: a surface of a volume texture (its parent), a plain surface, 2D, array, cube and line textures.
enum : uint32_t {
  kSurface = kRes, kVolume = kRes + 0x100, kTexture2d = kRes + 0x200, kArray = kRes + 0x280, kCube = kRes + 0x300,
  kLine = kRes + 0x380, kPlainSurface = kRes + 0x400, kSizesOut = kRes + 0x800, kBlocksOut = kRes + 0xA00,
};

// One side: the natives (R false) or the reference (R true) on its half.
struct Side {
  Side(xdk::Memory memory, uint32_t half, uint32_t stack) : m(memory), h(half), sp(stack) {}
  xdk::Memory m;
  uint32_t h, sp;
  uint64_t out[256];
  uint32_t n = 0;
  uint64_t declined = 0;
  struct Destroyed { uint32_t resource, depth; } destroyed[8];
  uint32_t destroys = 0;

  void Put(uint64_t v) { out[n++ & 255] = v; }
  void Rel(uint64_t address) { Put(address ? address - h : ~0ull); }
  void Take(bool accepted) { declined += !accepted; }
};

template <bool R>
void MemoryCalls(Side& s, uint32_t frame) {
  const uint32_t o = frame % 16, o2 = (frame * 5) % 32;
  for (uint32_t i = 0; i < 5; ++i) {
    const uint32_t size = kSizes[i], d = s.h + kMem + kSizeAt[i] + o, src = s.h + kSrc + o2;
    if constexpr (R) {
      ref::Memcpy(s.m, d, src, size, s.sp);
      ref::Memmove(s.m, d + 5, d, size - 8, s.sp);
      ref::Memmove(s.m, d, d + 3, size - 8, s.sp);
      ref::Memset(s.m, d + size / 2, frame & 0xFF, size / 4);
    } else {
      s.Take(xdk::CrtMemcpy(s.m, d, src, size, s.sp));
      s.Take(xdk::CrtMemmove(s.m, d + 5, d, size - 8, s.sp));
      s.Take(xdk::CrtMemmove(s.m, d, d + 3, size - 8, s.sp));
      s.Take(xdk::CrtMemset(s.m, d + size / 2, frame & 0xFF, size / 4));
    }
  }
}

template <bool R>
void XMem(Side& s, uint32_t frame) {
  const uint32_t o = frame % 16;
  for (uint32_t i = 0; i < 5; ++i) {
    const uint32_t size = kSizes[i], d = s.h + kMem + kSizeAt[i] + o, d2 = s.h + kMem2 + kSizeAt[i] + (o ^ 8);
    if constexpr (R) {
      ref::XMemCpy(s.m, d2, d, size);
      ref::XMemSet(s.m, d2 + size / 4, (frame * 7) & 0xFF, size / 2);
      ref::XMemCpy(s.m, d2 + 1, s.h + kSrc + 3, 13);
    } else {
      s.Take(xdk::XMemCpy(s.m, d2, d, size, true));
      s.Take(xdk::XMemSet(s.m, d2 + size / 4, (frame * 7) & 0xFF, size / 2, true));
      s.Take(xdk::XMemCpy(s.m, d2 + 1, s.h + kSrc + 3, 13, true));
    }
  }
}

template <bool R>
void Strings(Side& s, uint32_t frame) {
  const uint32_t h = s.h;
  constexpr char kChars[4] = {'\\', '.', '_', 'x'};
  const uint32_t ch = uint8_t(kChars[frame % 4]), copied = 40 + frame % 8, appended = 1 + frame % 6;
  uint64_t r3 = ~0ull;
  if constexpr (R) {
    s.Put(ref::Strlen(s.m, h + kAtS0));
    s.Put(ref::Strlen(s.m, h + kAtS3));
    s.Put(ref::Strcmp(s.m, h + kAtS0, h + kAtS0));
    s.Put(ref::Strcmp(s.m, h + kAtS0, h + kAtS2));
    s.Put(ref::Strcmp(s.m, h + kAtS2, h + kAtS0));
    s.Put(ref::Stricmp(s.m, h + kAtS0, h + kAtS1));
    s.Put(ref::Stricmp(s.m, h + kAtS0, h + kAtS2));
    s.Put(ref::Strncmp(s.m, h + kAtS0, h + kAtS2, 28));
    s.Put(ref::Strncmp(s.m, h + kAtS0, h + kAtS2, 40));
    s.Rel(ref::Strchr(s.m, h + kAtS0, ch));
    s.Rel(ref::Strrchr(s.m, h + kAtS0, ch));
    s.Rel(ref::Strrchr(s.m, h + kAtS0, '\\'));
    s.Rel(ref::Strstr(s.m, h + kAtS0, h + kAtS3));
    s.Rel(ref::Strstr(s.m, h + kAtS0, h + kAtS4));
    ref::Strncpy(s.m, h + kAtOut0, h + kAtS0, copied);
    ref::Strncat(s.m, h + kAtOut0, h + kAtS5, appended);
    s.Put(ref::Strlen(s.m, h + kAtOut0));
    for (uint32_t i = 0; i < 16; ++i) {
      const uint64_t c = (frame + 5 * i) & 0x7F;
      s.Put(ref::Tolower(c));
      s.Put(ref::Toupper(c));
    }
  } else {
    s.Take(xdk::CrtStrlen(s.m, h + kAtS0, r3)), s.Put(r3);
    s.Take(xdk::CrtStrlen(s.m, h + kAtS3, r3)), s.Put(r3);
    s.Take(xdk::CrtStrcmp(s.m, h + kAtS0, h + kAtS0, r3)), s.Put(r3);
    s.Take(xdk::CrtStrcmp(s.m, h + kAtS0, h + kAtS2, r3)), s.Put(r3);
    s.Take(xdk::CrtStrcmp(s.m, h + kAtS2, h + kAtS0, r3)), s.Put(r3);
    s.Take(xdk::CrtStricmp(s.m, h + kAtS0, h + kAtS1, r3)), s.Put(r3);
    s.Take(xdk::CrtStricmp(s.m, h + kAtS0, h + kAtS2, r3)), s.Put(r3);
    s.Take(xdk::CrtStrncmp(s.m, h + kAtS0, h + kAtS2, 28, r3)), s.Put(r3);
    s.Take(xdk::CrtStrncmp(s.m, h + kAtS0, h + kAtS2, 40, r3)), s.Put(r3);
    s.Take(xdk::CrtStrchr(s.m, h + kAtS0, ch, r3)), s.Rel(r3);
    s.Take(xdk::CrtStrrchr(s.m, h + kAtS0, ch, r3)), s.Rel(r3);
    s.Take(xdk::CrtStrrchr(s.m, h + kAtS0, '\\', r3)), s.Rel(r3);
    s.Take(xdk::CrtStrstr(s.m, h + kAtS0, h + kAtS3, r3)), s.Rel(r3);
    s.Take(xdk::CrtStrstr(s.m, h + kAtS0, h + kAtS4, r3)), s.Rel(r3);
    s.Take(xdk::CrtStrncpy(s.m, h + kAtOut0, h + kAtS0, copied));
    s.Take(xdk::CrtStrncat(s.m, h + kAtOut0, h + kAtS5, appended));
    s.Take(xdk::CrtStrlen(s.m, h + kAtOut0, r3)), s.Put(r3);
    for (uint32_t i = 0; i < 16; ++i) {
      const uint64_t c = (frame + 5 * i) & 0x7F;
      s.Put(xdk::CrtTolower(c));
      s.Put(xdk::CrtToupper(c));
    }
  }
}

template <bool R>
void Wide(Side& s, uint32_t frame) {
  const uint32_t h = s.h, count = 6 + frame % 10;
  uint64_t r3 = ~0ull;
  if constexpr (R) {
    s.Put(ref::Wcslen(s.m, h + kAtW0));
    s.Put(ref::Wcscmp(s.m, h + kAtW0, h + kAtW0));
    s.Put(ref::Wcscmp(s.m, h + kAtW0, h + kAtW1));
    s.Put(ref::Wcscmp(s.m, h + kAtW1, h + kAtW0));
    ref::Wcsncpy(s.m, h + kAtOut1, h + kAtW0, count);
    ref::Wcscpy(s.m, h + kAtOut2, h + kAtW1);
    s.Put(ref::Wcslen(s.m, h + kAtOut2));
    s.Put(ref::Mbtowc(s.m, h + kAtOut3, h + kAtM0, 1));
    s.Put(ref::Mbtowc(s.m, h + kAtOut3 + 2, h + kAtM1, 1));
    s.Put(ref::Mbtowc(s.m, h + kAtOut3 + 4, h + kAtM0, 0));
  } else {
    s.Take(xdk::CrtWcslen(s.m, h + kAtW0, r3)), s.Put(r3);
    s.Take(xdk::CrtWcscmp(s.m, h + kAtW0, h + kAtW0, r3)), s.Put(r3);
    s.Take(xdk::CrtWcscmp(s.m, h + kAtW0, h + kAtW1, r3)), s.Put(r3);
    s.Take(xdk::CrtWcscmp(s.m, h + kAtW1, h + kAtW0, r3)), s.Put(r3);
    s.Take(xdk::CrtWcsncpy(s.m, h + kAtOut1, h + kAtW0, count));
    s.Take(xdk::CrtWcscpy(s.m, h + kAtOut2, h + kAtW1));
    s.Take(xdk::CrtWcslen(s.m, h + kAtOut2, r3)), s.Put(r3);
    s.Take(xdk::CrtMbtowc(s.m, h + kAtOut3, h + kAtM0, 1, r3)), s.Put(r3);
    s.Take(xdk::CrtMbtowc(s.m, h + kAtOut3 + 2, h + kAtM1, 1, r3)), s.Put(r3);
    s.Take(xdk::CrtMbtowc(s.m, h + kAtOut3 + 4, h + kAtM0, 0, r3)), s.Put(r3);
  }
}

void Doubles(uint32_t frame, uint64_t (&f)[8]) {
  f[0] = std::bit_cast<uint64_t>(1.5 * (frame + 1));
  f[1] = std::bit_cast<uint64_t>(1e300 * (1 + frame % 3));
  f[2] = 0x7FF0000000000000ull, f[3] = 0xFFF0000000000000ull, f[4] = 0x7FF8000000000000ull;
  f[5] = 0x7FF0000000000001ull, f[6] = 0x8000000000000000ull, f[7] = 1 + frame % 7;
}

template <bool R>
void DoubleCalls(Side& s, uint32_t frame) {
  uint64_t f[8];
  Doubles(frame, f);
  uint64_t r3 = ~0ull;
  for (const uint64_t f1 : f) {
    if constexpr (R) {
      s.Put(ref::Finite(s.m, s.sp, f1));
      s.Put(ref::Isnan(s.m, s.sp, f1));
      s.Put(ref::GetExp(s.m, s.sp, f1));
    } else {
      s.Take(xdk::CrtFinite(s.m, s.sp, f1, r3)), s.Put(r3);
      s.Take(xdk::CrtIsnan(s.m, s.sp, f1, r3)), s.Put(r3);
      s.Take(xdk::CrtGetExp(s.m, s.sp, f1, r3)), s.Put(r3);
    }
  }
}

template <bool R>
void LastError(Side& s, uint32_t frame) {
  uint64_t r3 = ~0ull;
  for (uint32_t i = 0; i < 8; ++i) {
    const uint32_t error = frame * 8 + i;
    if constexpr (R) {
      ref::SetLastError(s.m, s.h + kPcr, error);
      s.Put(ref::GetLastError(s.m, s.h + kPcr));
    } else {
      s.Take(xdk::XapiSetLastError(s.m, s.h + kPcr, error));
      s.Take(xdk::XapiGetLastError(s.m, s.h + kPcr, r3)), s.Put(r3);
    }
  }
}

template <bool R>
void RefCounts(Side& s) {
  auto destroy = [&s](uint32_t resource, uint32_t depth) {
    if (s.destroys < 8) s.destroyed[s.destroys] = {resource - s.h, depth};
    ++s.destroys;
  };
  uint64_t r3 = ~0ull;
  const auto add = [&](uint32_t resource) {
    if constexpr (R) {
      s.Put(ref::refcount::AddRef(s.m, resource));
    } else {
      s.Take(xdk::D3dResourceAddRef(s.m, resource, r3)), s.Put(r3);
    }
  };
  const auto release = [&](uint32_t resource) {
    if constexpr (R) {
      s.Put(ref::refcount::Release(s.m, resource, destroy));
    } else {
      s.Take(xdk::D3dResourceRelease(s.m, resource, destroy, r3)), s.Put(r3);
    }
  };
  for (uint32_t i = 0; i < 4; ++i) add(s.h + kSurface);
  for (uint32_t i = 0; i < 4; ++i) release(s.h + kSurface);
  add(s.h + kVolume);
  release(s.h + kVolume);
}

template <bool R>
void Resources(Side& s) {
  const uint32_t h = s.h;
  for (const uint32_t r : {kTexture2d, kArray, kCube, kVolume, kLine, kSurface, kPlainSurface}) {
    if constexpr (R) {
      s.Put(ref::resource::GetType(s.m, h + r));
    } else {
      uint32_t type = ~0u;
      s.Take(xdk::D3dResourceType(s.m, h + r, type)), s.Put(type);
    }
  }
  uint32_t k = 0;
  for (const uint32_t t : {kTexture2d, kArray, kCube, kVolume, kLine}) {
    const uint32_t at = h + kSizesOut + 16 * k++;
    if constexpr (R) {
      ref::resource::TextureDimensions(s.m, h + t, at, at + 4, at + 8);
    } else {
      s.Take(xdk::D3dTextureDimensions(s.m, h + t, at, at + 4, at + 8));
    }
  }
  for (uint32_t format = 0; format < 64; ++format) {
    const uint32_t at = h + kBlocksOut + 8 * format;
    if constexpr (R) {
      ref::resource::FormatBlock(s.m, format, at, at + 4);
    } else {
      uint32_t w, height;
      xdk::D3dFormatBlock(format, w, height);
      xdk::detail::Set32(s.m.Host(at), w), xdk::detail::Set32(s.m.Host(at + 4), height);
    }
  }
}

constexpr uint32_t kCalls[XdkCalls::kGroupCount] = {20, 15, 49, 10, 24, 16, 10, 76};

struct Timed {
  XdkCalls::Stats& s;
  XdkCalls::Group group;
  CallMeter meter{};
  ~Timed() {
    const CallMeter::Spent spent = meter.Stop();
    s.ns[group] += spent.ns, s.bytes[group] += spent.bytes, s.allocations[group] += spent.allocations;
    s.calls[group] += kCalls[group];
  }
};

}  // namespace

void XdkCalls::Check(bool ok, const char* what) {
  ++stats_.checks;
  if (ok) return;
  if (!stats_.wrong++) stats_.first_wrong = std::string(what) + " (frame " + std::to_string(frame_) + ")";
  if (stats_.first_wrong.find(what) == std::string::npos && stats_.first_wrong.size() < 600) {
    stats_.first_wrong += "; " + std::string(what);
  }
}

bool XdkCalls::Setup(sys::Guest g, uint32_t scratch) {
  if (!scratch) return false;
  s_ = scratch;
  std::memset(g.host(s_), 0, kScratchBytes);
  for (uint32_t half = s_; half < s_ + 2 * kHalf; half += kHalf) {
    for (uint32_t i = 0; i < 16384 + 256; ++i) g.Store8(half + kSrc + i, uint8_t(i * 131 + 7));
    const std::pair<uint32_t, const char*> strings[] = {{kAtS0, kS0}, {kAtS1, kS1}, {kAtS2, kS2}, {kAtS3, kS3}, {kAtS4, kS4},
                                                        {kAtS5, kS5}, {kAtM0, "Az"}};
    for (const auto& [at, text] : strings) std::memcpy(g.host(half + at), text, std::strlen(text) + 1);
    for (const auto& [at, text] : {std::pair{kAtW0, kW0}, std::pair{kAtW1, kW1}}) {
      for (uint32_t i = 0;; ++i) {
        g.Store16(half + at + 2 * i, uint16_t(text[i]));
        if (!text[i]) break;
      }
    }
    g.Store32(half + kPcr + 256, half + kThread);
    g.Store32(half + kSurface, 0x40000004u), g.Store32(half + kSurface + 24, half + kVolume);
    g.Store32(half + kVolume, 3), g.Store32(half + kVolume + 4, 1), g.Store32(half + kVolume + 48, 2u << 9);
    g.Store32(half + kVolume + 36, 63u | 31u << 11 | 15u << 22);
    g.Store32(half + kTexture2d, 3), g.Store32(half + kTexture2d + 48, 1u << 9);
    g.Store32(half + kTexture2d + 36, 1279u | 719u << 13);
    g.Store32(half + kArray, 3), g.Store32(half + kArray + 48, 1u << 9), g.Store32(half + kArray + 32, 0x400);
    g.Store32(half + kArray + 36, 255u | 127u << 13);
    g.Store32(half + kCube, 3), g.Store32(half + kCube + 48, 3u << 9), g.Store32(half + kCube + 36, 255u | 255u << 13);
    g.Store32(half + kLine, 3), g.Store32(half + kLine + 36, 4095);
    g.Store32(half + kPlainSurface, 4);
  }
  return true;
}

void XdkCalls::Frame(sys::Guest g, uint32_t frame) {
  frame_ = frame;
  const xdk::Memory m{g.base, sys::g_physical_host_offset};
  Side a{m, s_, s_ + kStacks + 0x100}, b{m, s_ + kHalf, s_ + kStacks + 0x300};
  const auto same_bytes = [&](uint32_t from, uint32_t to) {
    return std::memcmp(g.host(s_ + from), g.host(s_ + kHalf + from), to - from) == 0;
  };
  const auto same_out = [&](uint32_t from, const char* what) {
    bool same = a.n == b.n;
    for (uint32_t i = from; same && i < a.n; ++i) same = a.out[i] == b.out[i];
    Check(same, what);
  };
  Clock::time_point checks;
  const auto check_time = [&] {
    stats_.check_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - checks).count());
  };
  uint32_t from = 0;

  { Timed t{stats_, kMemory}; MemoryCalls<false>(a, frame); }
  { Timed t{stats_, kXMem}; XMem<false>(a, frame); }
  checks = Clock::now();
  MemoryCalls<true>(b, frame);
  XMem<true>(b, frame);
  Check(same_bytes(kMem, kSrc), "memcpy/memmove/memset and XMemCpy/XMemSet bytes as the reference's");
  Check(g.Load32(a.sp - 4) == s_ + kMem + kSizeAt[4] + frame % 16 && g.Load32(a.sp - 8) == 0,
        "memmove's destination register stored below the stack pointer");
  check_time();

  from = a.n;
  { Timed t{stats_, kStrings}; Strings<false>(a, frame); }
  checks = Clock::now();
  Strings<true>(b, frame);
  same_out(from, "str* answers as the reference's");
  Check(a.out[from] == std::strlen(kS0) && a.out[from + 2] == 0 && a.out[from + 5] == 0 &&
            a.out[from + 12] == uint64_t(std::strstr(kS0, kS3) - kS0) + kAtS0 && a.out[from + 13] == ~0ull,
        "strlen/strcmp/_stricmp/strstr known answers");
  Check(same_bytes(kStrOut, kStrOut + 0x100), "strncpy/strncat bytes as the reference's");
  check_time();

  from = a.n;
  { Timed t{stats_, kWide}; Wide<false>(a, frame); }
  checks = Clock::now();
  Wide<true>(b, frame);
  same_out(from, "wcs*/mbtowc answers as the reference's");
  Check(a.out[from] == 12 && a.out[from + 1] == 0 && a.out[from + 4] == 12 && a.out[from + 5] == 1 && a.out[from + 7] == 0,
        "wcslen/wcscmp/mbtowc known answers");
  Check(same_bytes(kStrOut + 0x100, kStrOut + 0x300), "wcsncpy/wcscpy/mbtowc bytes as the reference's");
  check_time();

  from = a.n;
  { Timed t{stats_, kDoubles}; DoubleCalls<false>(a, frame); }
  checks = Clock::now();
  DoubleCalls<true>(b, frame);
  same_out(from, "_finite/_isnan/_get_exp answers as the reference's");
  Check(a.out[from] == 1 && a.out[from + 1] == 0 && a.out[from + 6] == 0 && a.out[from + 13] == 1,
        "_finite/_isnan known answers");
  Check(std::memcmp(g.host(a.sp + 16), g.host(b.sp + 16), 8) == 0, "the doubles' stack word as the reference's");
  check_time();

  from = a.n;
  { Timed t{stats_, kLastError}; LastError<false>(a, frame); }
  checks = Clock::now();
  LastError<true>(b, frame);
  same_out(from, "GetLastError answers as the reference's");
  Check(a.out[from + 7] == frame * 8 + 7 && g.Load32(s_ + kThread + 352) == frame * 8 + 7, "SetLastError then GetLastError");
  check_time();

  from = a.n;
  { Timed t{stats_, kRefCounts}; RefCounts<false>(a); }
  checks = Clock::now();
  RefCounts<true>(b);
  same_out(from, "AddRef/Release counts as the reference's");
  Check(a.destroys == 1 && b.destroys == 1 && a.destroyed[0].resource == kSurface && a.destroyed[0].depth == 0 &&
            b.destroyed[0].resource == kSurface,
        "the surface destroyed once a frame, its volume kept");
  Check(a.out[from] == 1 && a.out[from + 3] == 4 && a.out[from + 7] == 0 && a.out[from + 8] == 2 &&
            g.Load32(s_ + kVolume + 4) == 1,
        "AddRef/Release known counts");
  check_time();

  from = a.n;
  { Timed t{stats_, kResources}; Resources<false>(a); }
  checks = Clock::now();
  Resources<true>(b);
  same_out(from, "D3D resource types as the reference's");
  Check(a.out[from] == 3 && a.out[from + 1] == 19 && a.out[from + 2] == 18 && a.out[from + 3] == 17 && a.out[from + 4] == 20 &&
            a.out[from + 5] == 16 && a.out[from + 6] == 4,
        "D3D resource types known answers");
  Check(same_bytes(kSizesOut, kRes + 0x1000) && same_bytes(kSurface + 4, kSurface + 8) && same_bytes(kVolume + 4, kVolume + 8),
        "D3D counts, sizes and format blocks as the reference's");
  Check(g.Load32(s_ + kSizesOut) == 1280 && g.Load32(s_ + kSizesOut + 4) == 720 && g.Load32(s_ + kSizesOut + 48) == 64 &&
            g.Load32(s_ + kSizesOut + 52) == 32 && g.Load32(s_ + kSizesOut + 56) == 16 &&
            g.Load32(s_ + kSizesOut + 64) == 4096 && g.Load32(s_ + kBlocksOut + 8 * 18) == 4,
        "texture sizes and the DXT1 block known answers");
  Check(a.declined == 0, "no native declined");
  check_time();

  stats_.declined += a.declined;
  ++stats_.frames;
}

}  // namespace any360::bench
