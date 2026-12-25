// xdk_own_code_tests_<title> [control]: every C runtime, XAPI and XAudio fill address the title binds, or is about to
// (tools/own_code_checks.py lists them and writes the models), the title's own recompiled function against the native
// its bind runs, one row an address.
//
// A call: the registers a function may read get random values, their upper halves too, then the handler's inputs put
// its arguments and its memory. The native runs first, on what its handler of any360/host/xdk_natives.h does; the
// memory is put back and the title's function runs. Compared: r3 whole, the registers the handler says it leaves (f1,
// f0, r5, r12, the flush mode), r1, r2, r13-r31 and f14-f31, every byte of the arena from r1 up and of its data, and the
// bytes below r1 where the handler writes the function's frame (elsewhere the calls that leave other bytes there are
// counted). A declined call must have written nothing. A call in which the title's function reports an error, traps,
// faults or calls what its model does not hold must be one the native declines.
//
// A row fails when a call differs, when the native took no call, or when a way of a branch of the title's function was
// never taken and tools/own_code_unreached.json gives no reason for it. The addresses with no row are printed as not
// proven.
//
// control: each row again with the native's result changed in one call, then with one byte changed, and natives run
// against another address's code: each must be reported different.
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "any360/xdk/crt.h"
#include "any360/xdk/crt_math.h"
#include "any360/xdk/d3d_state.h"
#include "any360/xdk/libpng.h"
#include "any360/xdk/xapi.h"
#include "any360/xdk/xaudio.h"
#include "any360/xdk/zlib.h"
#include "xdk_zlib_streams.h"

namespace any360::xdk::ppc_model {
struct Ctx;
}
namespace own_code {
struct Counts {
  uint64_t taken[2];
};
inline Counts* g_counts = nullptr;
inline bool Took(int path, bool condition) {
  ++g_counts[path].taken[condition];
  return condition;
}
void External(any360::xdk::ppc_model::Ctx& ctx, uint32_t address);
}  // namespace own_code
#define ANY360_PPC_MODEL_EXTERNAL(ctx, base, address) ::own_code::External(ctx, address)
#define ANY360_CPU_TRAP(ctx, base, type) ::own_code::External(ctx, 0)
#include "any360/xdk/ppc_model.h"
#include "own_code_models.h"

namespace own_code {

namespace xdk = any360::xdk;
using any360::xdk::Memory;
using any360::xdk::ppc_model::Ctx;
using any360::xdk::ppc_model::Reg;
using Function = void (*)(Ctx&, const Memory&);

struct ImageFile {
  const char* path;
  uint32_t base;
};
struct Path {
  uint32_t function, address;
  const char* instruction;
  const char* reason[2];  // why the branch is never not taken, never taken (null: it must be)
};
struct NotProven {
  uint32_t address;
  const char *name, *reason;
};
struct Model {
  uint32_t address;
  const char *name, *what;
  Function title;
  std::vector<int> paths;
  // Why nothing in the title reads the r3 the function leaves (tools/own_code_checks.py); null: it is compared.
  const char* r3_unread = nullptr;
};

Memory g_memory;
uint8_t* H(uint32_t address) { return g_memory.Host(address); }

struct Random {
  uint64_t state;
  uint64_t Next() {
    uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t Below(uint32_t n) { return uint32_t(Next() % n); }
  bool OneIn(uint32_t n) { return Below(n) == 0; }
  template <typename T, size_t N>
  T Of(const T (&values)[N]) {
    return values[Below(uint32_t(N))];
  }
};

// Where a call's memory is: a stack with r1 in it and errno's word above, then the data; nothing mapped around it.
constexpr uint32_t kStackSize = 0x2000, kStackPointer = 0x1800, kErrnoWord = 0x1F00;
struct Arena {
  uint32_t base, size;
  uint32_t Stack() const { return base + kStackPointer; }
  uint32_t Data() const { return base + kStackSize; }
  uint32_t End() const { return base + size; }
};
constexpr Arena kLow{0x00010000, 0xC000}, kHigh{0xA0010000, 0xC000}, kLarge{0x20000000, 0x34000};
Arena g_arena = kLow;

// The state one call starts from, its number, and the inputs' randomness.
struct Call {
  Ctx& c;
  Random& r;
  uint32_t i;
};
void Set(Reg& reg, uint32_t value) { reg.u64 = (reg.u64 & 0xFFFFFFFF00000000ull) | value; }

// What a native leaves besides r3 and the arena.
enum Leaves : uint32_t { kF1 = 1, kF0 = 2, kR5 = 4, kR12 = 8, kFlush = 16, kFrame = 32 };

struct Row {
  Model m;
  uint32_t leaves = 0, calls = 0;
  std::function<void(const Call&)> put;
  std::function<bool(Ctx&, const Memory&)> native;
  bool large = false;
  // What the calls that leave the title's model do (false: the call is not one of them), and the words of the image the
  // function writes: the inputs set them, they are compared and put back.
  std::function<bool(Ctx&, uint32_t)> answer = nullptr;
  std::vector<uint32_t> globals = {};
  bool ComparesR3() const { return !m.r3_unread; }
};

// ---------------------------------------------------------------------------------------------------------- inputs

void FillRandom(uint32_t at, uint32_t size, Random& r) {
  uint8_t* p = H(at);
  while (size >= 8) {
    const uint64_t v = r.Next();
    std::memcpy(p, &v, 8), p += 8, size -= 8;
  }
  for (; size; --size) *p++ = uint8_t(r.Next());
}
void Put32(uint32_t at, uint32_t value) { any360::xdk::ppc_model::Store32(g_memory, at, value); }
uint32_t Get32(uint32_t at) { return any360::xdk::ppc_model::Load32(g_memory, at); }

// An address of `size` bytes of data in [from, to): one in four ends at the end, one in four near a 4 KB page's end.
uint32_t Place(Random& r, uint32_t size, uint32_t from, uint32_t to) {
  const uint32_t room = to - from - size;
  const uint32_t kind = r.Below(4);
  if (kind == 0) return to - size;
  if (kind == 1) {
    const uint32_t page = ((from + r.Below(to - from)) & ~0xFFFu) + 0x1000u + r.Below(33) - 16u - size;
    if (page >= from && page + size <= to) return page;
  }
  return from + r.Below(room + 1);
}
uint32_t Middle() { return g_arena.Data() + (g_arena.End() - g_arena.Data()) / 2; }
uint32_t PlaceLow(Random& r, uint32_t size) { return Place(r, size, g_arena.Data(), Middle()); }
uint32_t PlaceHigh(Random& r, uint32_t size) { return Place(r, size, Middle(), g_arena.End()); }

// Sizes: 0 to 299 in turn, then around the powers of two, then any up to `most`.
uint32_t SizeOf(const Call& k, uint32_t most) {
  const uint32_t n = k.i % 600;
  if (n < 300) return n;
  if (n < 400) return std::min(most, std::max(0, (1 << k.r.Below(14)) + int(k.r.Below(35)) - 17) + 0u);
  return k.r.Below(n < 590 ? 2048 : most + 1);
}
struct Span2 {
  uint32_t dest, source;
};
// Two ranges: apart, the same, overlapping by any amount either way, touching.
Span2 TwoRanges(const Call& k, uint32_t size) {
  Random& r = k.r;
  const uint32_t kind = r.Below(8);
  if (kind < 4) {
    const uint32_t a = PlaceLow(r, size), b = PlaceHigh(r, size);
    return kind & 1 ? Span2{a, b} : Span2{b, a};
  }
  const uint32_t apart = kind == 4 ? 0 : kind == 5 ? size : r.OneIn(2) ? r.Below(33) : r.Below(size + 2);
  const uint32_t a = Place(r, size + apart, g_arena.Data(), g_arena.End());
  return r.OneIn(2) ? Span2{a, a + apart} : Span2{a + apart, a};
}

// Strings of 8 or 16-bit elements.
void PutElement(uint32_t at, uint32_t width, uint32_t value) {
  if (width == 1) *H(at) = uint8_t(value);
  else any360::xdk::ppc_model::Store16(g_memory, at, uint16_t(value));
}
uint32_t GetElement(uint32_t at, uint32_t width) {
  return width == 1 ? *H(at) : any360::xdk::ppc_model::Load16(g_memory, at);
}
constexpr uint32_t kEdgeElements[] = {1, 0x20, 0x30, 0x40, 0x41, 0x5A, 0x5B, 0x60, 0x61, 0x7A, 0x7B, 0x7F, 0x80, 0xC1, 0xE1, 0xFF};
constexpr uint32_t kEdgeWide[] = {0x0041, 0x0061, 0x4100, 0x0100, 0x005A, 0x007A, 0x0141, 0x7FFF, 0x8000, 0xFFFF, 0x8041, 0x00FF};
uint32_t SomeElement(Random& r, uint32_t width, uint32_t kind) {
  if (kind == 0) return 'a' + r.Below(2);
  if (kind == 1) return "abAB"[r.Below(4)];
  if (width == 2 && r.OneIn(2)) return r.Of(kEdgeWide);
  if (kind == 2) return r.Of(kEdgeElements);
  return 1 + r.Below(width == 1 ? 255 : 65535);
}
uint32_t LengthOf(const Call& k) {
  const uint32_t n = k.i % 100;
  return n < 70 ? n : n < 98 ? k.r.Below(300) : k.r.Below(4500);
}
void PutText(uint32_t at, uint32_t width, uint32_t length, Random& r) {
  const uint32_t kind = r.Below(4);
  for (uint32_t i = 0; i < length; ++i) PutElement(at + i * width, width, SomeElement(r, width, kind));
  PutElement(at + length * width, width, 0);
}
// The second string of a comparison: the first with, most times, one element changed, a letter's case changed, cut
// short, or both changed far apart.
struct Two {
  uint32_t left, right, length;
};
Two TwoTexts(const Call& k, uint32_t width) {
  Random& r = k.r;
  const uint32_t length = LengthOf(k), bytes = (length + 1) * width;
  const uint32_t left = PlaceLow(r, bytes), right = PlaceHigh(r, bytes);
  PutText(left, width, length, r);
  for (uint32_t i = 0; i <= length; ++i) PutElement(right + i * width, width, GetElement(left + i * width, width));
  if (length) {
    const auto flip_case = [&](uint32_t i) {
      const uint32_t at = (r.OneIn(2) ? left : right) + i * width, c = GetElement(at, width);
      if ((c | 32) - 'a' < 26u) PutElement(at, width, c ^ 32);
    };
    const uint32_t kind = r.Below(8);
    if (kind == 1 || kind == 2 || kind == 6) {
      PutElement(right + r.Below(length) * width, width, SomeElement(r, width, 2 + r.Below(2)));
    } else if (kind == 3) {
      PutElement((r.OneIn(2) ? left : right) + r.Below(length) * width, width, 0);
    } else if (kind == 4) {
      for (uint32_t i = 0; i < length; ++i) flip_case(i);
    }
    if (kind == 5 || kind == 6) flip_case(r.Below(length));
  }
  if (r.OneIn(50)) return {left, left, length};
  return {left, right, length};
}
uint32_t CountNear(Random& r, uint32_t length) {
  switch (r.Below(5)) {
    case 0: return r.Below(4);
    case 1: return length;
    case 2: return length + 1 + r.Below(20);
    default: return r.Below(length + 3);
  }
}

constexpr uint64_t kDoubles[] = {
    0x0000000000000000, 0x8000000000000000, 0x7FF0000000000000, 0xFFF0000000000000, 0x7FF8000000000000,
    0xFFF8000000000000, 0x7FF0000000000001, 0xFFF0000000000001, 0x7FF7FFFFFFFFFFFF, 0x7FF0000100000000,
    0x7FF8000000000001, 0x7FFFFFFFFFFFFFFF, 0xFFFFFFFFFFFFFFFF, 0x0000000000000001, 0x8000000000000001,
    0x000FFFFFFFFFFFFF, 0x800FFFFFFFFFFFFF, 0x0008000000000000, 0x0010000000000000, 0x8010000000000000,
    0x7FEFFFFFFFFFFFFF, 0xFFEFFFFFFFFFFFFF, 0x3FF0000000000000, 0xBFF0000000000000, 0x3FEFFFFFFFFFFFFF,
    0x3FF0000000000001, 0x3FE0000000000000, 0xBFE0000000000000, 0x3FDFFFFFFFFFFFFF, 0x3FE0000000000001,
    0x4330000000000000, 0xC330000000000000, 0x432FFFFFFFFFFFFF, 0xC32FFFFFFFFFFFFF, 0x4340000000000000,
    0x41DFFFFFFFC00000, 0x41E0000000000000, 0xC1E0000000000000, 0x43E0000000000000, 0xC3E0000000000000,
    0x0007FFFFFFFFFFFF, 0x7FF4000000000000};
// Any double: the list above, any bits, a denormal, one near 1, a small whole or half number, a wide range of scales.
uint64_t AnyDouble(const Call& k) {
  Random& r = k.r;
  if (k.i < std::size(kDoubles)) return kDoubles[k.i];
  const uint64_t sign = r.Next() & 0x8000000000000000ull, fraction = r.Next() & 0x000FFFFFFFFFFFFFull;
  switch (r.Below(8)) {
    case 0: return r.Of(kDoubles);
    case 1: return r.Next();
    case 2: return sign | fraction >> r.Below(52);
    case 3: return sign | uint64_t(1015 + r.Below(16)) << 52 | fraction;
    case 4: return std::bit_cast<uint64_t>((int(r.Below(4001)) - 2000) * 0.5);
    case 5: return sign | uint64_t(1023 + r.Below(70)) << 52 | (fraction & ~0ull << r.Below(52));
    case 6: return sign | uint64_t(1003 + r.Below(40)) << 52 | fraction;
    default: return sign | uint64_t(r.Below(2048)) << 52 | fraction;
  }
}
double Uniform(Random& r, double lowest, double highest) {
  return lowest + (highest - lowest) * (double(r.Next() >> 11) * 0x1p-53);
}
double Near(Random& r, double v) { return std::bit_cast<double>(std::bit_cast<uint64_t>(v) + r.Below(7) - 3); }

// ------------------------------------------------------------------------------------- one function for each handler

// The handler's SaveGprLr: the registers from `first` and lr below r1, r12 the return address.
void SaveFrame(Ctx& c, const Memory& m, uint32_t first) {
  const uint64_t gpr[10] = {c.r22.u64, c.r23.u64, c.r24.u64, c.r25.u64, c.r26.u64,
                            c.r27.u64, c.r28.u64, c.r29.u64, c.r30.u64, c.r31.u64};
  xdk::detail::StoreGprSave(m, c.r1.u32, gpr, first, uint32_t(c.lr));
  c.r12.u64 = uint32_t(c.lr);
}
using Native = std::function<bool(Ctx&, const Memory&)>;
// A native that gives r3 alone.
template <typename F>
Native ToR3(F f) {
  return [f](Ctx& c, const Memory& m) {
    uint64_t r3;
    if (!f(c, m, r3)) return false;
    c.r3.u64 = r3;
    return true;
  };
}
// A native that gives f1, the flush mode turned off whether it takes the call or not.
template <typename F>
Native ToF1(F f) {
  return [f](Ctx& c, const Memory& m) {
    double result;
    c.fpscr.disableFlushMode();
    if (!f(c, m, result)) return false;
    c.f1.f64 = result;
    return true;
  };
}

void PutCopy(const Call& k) {
  const uint32_t size = SizeOf(k, 12000);
  const Span2 s = TwoRanges(k, size);
  FillRandom(s.source, size, k.r);
  Set(k.c.r3, s.dest), Set(k.c.r4, s.source), Set(k.c.r5, size);
}
Row CrtMemcpy(Model m) {
  return {m, kFrame, 9000, PutCopy, [](Ctx& c, const Memory& g) {
            return xdk::CrtMemcpy(g, c.r3.u64, c.r4.u32, c.r5.u32, c.r1.u32);
          }};
}
Row CrtCopyForward(Model m) {
  return {m, 0, 9000, PutCopy, [](Ctx& c, const Memory& g) { return xdk::CrtCopyForward(g, c.r3.u32, c.r4.u32, c.r5.u32); }};
}
Row CrtMemmove(Model m) {
  return {m, kFrame, 9000, PutCopy, [](Ctx& c, const Memory& g) {
            return xdk::CrtMemmove(g, c.r3.u64, c.r4.u32, c.r5.u64, c.r1.u32, c.r3.u64);
          }};
}
void PutFill(const Call& k) {
  const uint32_t size = SizeOf(k, 12000);
  Set(k.c.r3, Place(k.r, size, g_arena.Data(), g_arena.End())), Set(k.c.r5, size);
  if (k.r.OneIn(4)) Set(k.c.r4, 0);
}
Row CrtMemset(Model m) {
  return {m, 0, 9000, PutFill, [](Ctx& c, const Memory& g) { return xdk::CrtMemset(g, c.r3.u32, c.r4.u32, c.r5.u32); }};
}
Row XMemSet(Model m, uint32_t step = 0) {
  return {m, 0, 9000, PutFill, [step](Ctx& c, const Memory& g) {
            return xdk::XMemSet(g, c.r3.u32, c.r4.u32, c.r5.u32, c.r5.u32 < 16 || (step && Get32(step) == 16));
          }};
}
Row XMemCpy(Model m, uint32_t step = 0) {
  return {m, 0, 12000,
          [](const Call& k) {
            PutCopy(k);
            const uint32_t apart = (k.c.r3.u32 - k.c.r4.u32) & 3;
            if (apart && !k.r.OneIn(4)) Set(k.c.r3, k.c.r3.u32 - apart);
            if (k.c.r3.u32 < g_arena.Data()) Set(k.c.r3, k.c.r3.u32 + 4);
          },
          [step](Ctx& c, const Memory& g) {
            return xdk::XMemCpy(g, c.r3.u32, c.r4.u32, c.r5.u32, c.r5.u32 >= 16 || (step && Get32(step) == 1));
          }};
}
// r3 destination, r4 its size, r5 source, r6 count; one call in ten one that the function refuses.
void PutChecked(const Call& k) {
  PutCopy(k);
  const uint32_t source = k.c.r4.u32, count = k.c.r5.u32;
  Set(k.c.r4, count + (k.r.OneIn(2) ? 0 : k.r.Below(1000)));
  Set(k.c.r5, source), Set(k.c.r6, count);
  if (k.r.OneIn(10)) {
    const uint32_t kind = k.r.Below(4);
    if (kind == 0) Set(k.c.r3, 0);
    if (kind == 1 && count) Set(k.c.r4, k.r.Below(count));
    if (kind == 2) Set(k.c.r5, 0), Set(k.c.r4, count);
    if (kind == 3) Set(k.c.r6, 0), Set(k.c.r3, k.r.OneIn(2) ? 0 : k.c.r3.u32);
  }
}
Row CrtMemcpySNative(Model m) {
  return {m, kFrame | kR12, 9000, PutChecked, [](Ctx& c, const Memory& g) {
            const uint32_t r1 = c.r1.u32;
            if (r1 < 120 || !xdk::IsPlainMemory(r1 - 120, 120)) return false;
            if (c.r6.u32 && (!c.r3.u32 || !c.r5.u32 || c.r4.u32 < c.r6.u32 ||
                             !xdk::CrtMemcpyAccepts(c.r3.u32, c.r5.u32, c.r6.u32))) {
              return false;
            }
            SaveFrame(c, g, 29);
            Put32(r1 - 112, r1);
            uint64_t r3 = 0;
            xdk::CrtMemcpyS(g, c.r3.u64, c.r4.u32, c.r5.u32, c.r6.u32, r1, r3);
            c.r3.u64 = r3;
            return true;
          }};
}
Row CrtMemmoveSNative(Model m) {
  return {m, kFrame | kR12, 9000, PutChecked, [](Ctx& c, const Memory& g) {
            const uint32_t r1 = c.r1.u32;
            if (r1 < 104 || !xdk::IsPlainMemory(r1 - 104, 104)) return false;
            if (c.r6.u32 && (!c.r3.u32 || !c.r5.u32 || c.r4.u32 < c.r6.u32 ||
                             !xdk::CrtMemmoveAccepts(c.r3.u32, c.r5.u32, c.r6.u32))) {
              return false;
            }
            Put32(r1 - 8, uint32_t(c.lr));
            any360::xdk::ppc_model::Store64(g, r1 - 16, c.r31.u64);
            Put32(r1 - 96, r1);
            c.r12.u64 = uint32_t(c.lr);
            uint64_t r3 = 0;
            xdk::CrtMemmoveS(g, c.r3.u64, c.r4.u32, c.r5.u32, c.r6.u32, r1, r3);
            c.r3.u64 = r3;
            return true;
          }};
}

template <uint32_t kWidth>
void PutOneText(const Call& k) {
  const uint32_t length = LengthOf(k);
  const uint32_t at = Place(k.r, (length + 1) * kWidth, g_arena.Data(), g_arena.End());
  PutText(at, kWidth, length, k.r);
  Set(k.c.r3, at);
}
Row CrtWcslen(Model m) {
  return {m, 0, 6000, PutOneText<2>, ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtWcslen(g, c.r3.u32, r3); })};
}
Row CrtStrlen(Model m) {
  return {m, 0, 6000, PutOneText<1>, ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtStrlen(g, c.r3.u32, r3); })};
}
Row CrtStrlenWordsNative(Model m) { return CrtStrlen(m); }
// The character looked for: one of the string's, the terminator, one that is not there, one with more bits than an
// element, the negative of a signed char.
template <uint32_t kWidth>
void PutTextAndCharacter(const Call& k) {
  PutOneText<kWidth>(k);
  Random& r = k.r;
  uint32_t length = 0;
  while (GetElement(k.c.r3.u32 + length * kWidth, kWidth)) ++length;
  uint32_t c = length ? GetElement(k.c.r3.u32 + r.Below(length) * kWidth, kWidth) : 'a';
  const uint32_t kind = r.Below(10);
  if (kind == 0) c = 0;
  if (kind == 1) c = SomeElement(r, kWidth, 3);
  if (kind == 2) c |= r.OneIn(2) ? 0x10000u : 0x100u;
  if (kind == 3) c = kWidth == 1 ? uint32_t(int32_t(int8_t(c))) : uint32_t(int32_t(int16_t(c)));
  if (kind == 4) c = r.OneIn(2) ? 0xFFFFFFFFu : 0xFFFFFF00u;
  Set(k.c.r4, c);
}
Row CrtStrchr(Model m) {
  return {m, 0, 9000, PutTextAndCharacter<1>,
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtStrchr(g, c.r3.u64, c.r4.u32, r3); })};
}
Row CrtStrrchr(Model m) {
  return {m, 0, 9000, PutTextAndCharacter<1>,
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtStrrchr(g, c.r3.u64, c.r4.u32, r3); })};
}
Row CrtWcschrNative(Model m) {
  return {m, 0, 9000, PutTextAndCharacter<2>,
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtWcschr(g, c.r3.u64, c.r4.u32, r3); })};
}
template <uint32_t kWidth>
void PutTwoTexts(const Call& k) {
  const Two t = TwoTexts(k, kWidth);
  Set(k.c.r3, t.left), Set(k.c.r4, t.right);
  const uint32_t kind = k.r.Below(12);
  Set(k.c.r5, kind == 0 ? 0xFFFFFFFFu : kind == 1 ? 0x7FFFFFFFu : kind == 2 ? 0x80000000u : CountNear(k.r, t.length));
}
Row CrtStrncmp(Model m) {
  return {m, 0, 12000, PutTwoTexts<1>,
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtStrncmp(g, c.r3.u32, c.r4.u32, c.r5.u32, r3); })};
}
// Each pair of the two strings' places in a 16-byte block in turn, eight times; then PutTwoTexts' strings, either one
// the first.
void PutStrcmp(const Call& k) {
  Random& r = k.r;
  if (k.i >= 2048) {
    PutTwoTexts<1>(k);
    if (r.OneIn(2)) std::swap(k.c.r3.u64, k.c.r4.u64);
    return;
  }
  const uint32_t left = (g_arena.Data() + 0x100u) + (k.i & 15), right = (Middle() & ~15u) + 0x100u + (k.i >> 4 & 15);
  const uint32_t length = r.Below(48);
  PutText(left, 1, length, r);
  std::memcpy(H(right), H(left), length + 1);
  if (length && r.OneIn(2)) PutElement(right + r.Below(length), 1, r.Below(256));
  if (r.OneIn(4)) PutElement((r.OneIn(2) ? left : right) + r.Below(length + 1), 1, 0);
  Set(k.c.r3, left), Set(k.c.r4, right);
}
Row CrtStrcmp(Model m) {
  return {m, 0, 9000, PutStrcmp,
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtStrcmp(g, c.r3.u32, c.r4.u32, r3); })};
}
Row CrtStricmp(Model m) {
  return {m, 0, 12000, PutTwoTexts<1>,
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtStricmp(g, c.r3.u32, c.r4.u32, r3); })};
}
Row CrtWcscmp(Model m) {
  return {m, 0, 9000, PutTwoTexts<2>,
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtWcscmp(g, c.r3.u32, c.r4.u32, r3); })};
}
Row CrtWcsicmpNative(Model m) {
  return {m, kFrame | kR12, 12000,
          [](const Call& k) {
            PutTwoTexts<2>(k);
            if (k.r.OneIn(200)) Set(k.r.OneIn(2) ? k.c.r3 : k.c.r4, 0);
          },
          [](Ctx& c, const Memory& g) {
            const uint32_t r1 = c.r1.u32;
            uint64_t r3;
            if (r1 < 96 || !xdk::IsPlainMemory(r1 - 96, 96) || !xdk::CrtWcsicmp(g, c.r3.u32, c.r4.u32, r3)) return false;
            Put32(r1 - 8, uint32_t(c.lr));
            Put32(r1 - 96, r1);
            c.r12.u64 = uint32_t(c.lr);
            c.r3.u64 = r3;
            return true;
          }};
}
Row CrtWcsicmpUncheckedNative(Model m) { return CrtWcsicmpNative(m); }

// A copy of a string with a count: any count for a source shorter or longer than it, apart from the destination most
// times.
template <uint32_t kWidth>
void PutCountedCopy(const Call& k) {
  Random& r = k.r;
  const uint32_t length = LengthOf(k) % 1500, count = CountNear(r, length);
  const uint32_t source = PlaceLow(r, (length + 1) * kWidth);
  uint32_t dest = PlaceHigh(r, std::max(count, length + 1) * kWidth);
  if (r.OneIn(10)) dest = std::max(g_arena.Data(), source + r.Below(65) - 32);
  if (dest + std::max(count, length + 1) * kWidth > g_arena.End()) dest = Middle();
  PutText(source, kWidth, length, r);
  Set(k.c.r3, dest), Set(k.c.r4, source), Set(k.c.r5, count);
}
Row CrtStrncpy(Model m) {
  return {m, 0, 9000, PutCountedCopy<1>, [](Ctx& c, const Memory& g) { return xdk::CrtStrncpy(g, c.r3.u32, c.r4.u32, c.r5.u32); }};
}
Row CrtWcsncpy(Model m) {
  return {m, 0, 9000, PutCountedCopy<2>, [](Ctx& c, const Memory& g) { return xdk::CrtWcsncpy(g, c.r3.u32, c.r4.u32, c.r5.u32); }};
}
Row CrtWcscpy(Model m) {
  return {m, 0, 9000,
          [](const Call& k) {
            PutCountedCopy<2>(k);
            if (k.c.r3.u32 > k.c.r4.u32 && k.c.r3.u32 < Middle()) Set(k.c.r3, k.c.r4.u32 & ~1u);
          },
          [](Ctx& c, const Memory& g) { return xdk::CrtWcscpy(g, c.r3.u32, c.r4.u32); }};
}
Row CrtStrncat(Model m) {
  return {m, 0, 9000,
          [](const Call& k) {
            Random& r = k.r;
            const uint32_t length = LengthOf(k) % 1500, before = r.Below(r.OneIn(4) ? 600 : 40), count = CountNear(r, length);
            const uint32_t source = PlaceLow(r, length + 1);
            const uint32_t dest = PlaceHigh(r, before + std::max(count, length) + 2);
            PutText(source, 1, length, r);
            PutText(dest, 1, before, r);
            Set(k.c.r3, dest), Set(k.c.r4, source), Set(k.c.r5, count);
          },
          [](Ctx& c, const Memory& g) { return xdk::CrtStrncat(g, c.r3.u32, c.r4.u32, c.r5.u32); }};
}
// A string of two letters and a needle: a piece of it, that piece with its last element changed, another, empty.
template <uint32_t kWidth>
void PutSearch(const Call& k) {
  Random& r = k.r;
  const uint32_t length = LengthOf(k) % 2000, text = PlaceLow(r, (length + 1) * kWidth);
  PutText(text, kWidth, length, r);
  if (r.OneIn(2)) {
    for (uint32_t i = 0; i < length; ++i) PutElement(text + i * kWidth, kWidth, 'a' + (r.OneIn(6) ? 1 : 0));
  }
  const uint32_t kind = r.Below(8);
  const uint32_t wanted = kind == 0 ? 0 : kind == 1 ? length + 1 + r.Below(3) : 1 + r.Below(r.OneIn(3) ? 40 : 5);
  const uint32_t needle = PlaceHigh(r, (wanted + 1) * kWidth);
  PutText(needle, kWidth, wanted, r);
  if (kind >= 3 && wanted <= length) {
    const uint32_t from = r.OneIn(3) ? length - wanted : r.Below(length - wanted + 1);
    for (uint32_t i = 0; i < wanted; ++i) PutElement(needle + i * kWidth, kWidth, GetElement(text + (from + i) * kWidth, kWidth));
    if (kind == 3) PutElement(needle + (wanted - 1) * kWidth, kWidth, 'z');
  }
  Set(k.c.r3, text), Set(k.c.r4, needle);
}
Row CrtStrstr(Model m) {
  return {m, 0, 12000, PutSearch<1>,
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtStrstr(g, c.r3.u64, c.r4.u32, r3); })};
}
Row CrtWcsstrNative(Model m) {
  return {m, 0, 12000, PutSearch<2>,
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtWcsstr(g, c.r3.u64, c.r4.u32, r3); })};
}
Row CrtMbtowc(Model m) {
  return {m, 0, 4000,
          [](const Call& k) {
            Random& r = k.r;
            const uint32_t source = PlaceLow(r, 4);
            FillRandom(source, 4, r);
            if (r.OneIn(6)) *H(source) = 0;
            Set(k.c.r3, r.OneIn(5) ? 0 : PlaceHigh(r, 2)), Set(k.c.r4, r.OneIn(8) ? 0 : source);
            Set(k.c.r5, r.Below(4) ? 1 + r.Below(5) : r.OneIn(2) ? 0 : 0xFFFFFFFFu);
          },
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtMbtowc(g, c.r3.u32, c.r4.u32, c.r5.u32, r3); })};
}

void PutCharacter(const Call& k) {
  if (k.i < 2048) {
    if (k.i < 1024) k.c.r3.u64 = uint64_t(int64_t(k.i) - 512);
    else Set(k.c.r3, k.i - 1024 - 512);
  }
}
Row CrtTolower(Model m) {
  return {m, 0, 6000, PutCharacter, [](Ctx& c, const Memory&) { return c.r3.u64 = xdk::CrtTolower(c.r3.u64), true; }};
}
Row CrtToupper(Model m) {
  return {m, 0, 6000, PutCharacter, [](Ctx& c, const Memory&) { return c.r3.u64 = xdk::CrtToupper(c.r3.u64), true; }};
}
Row CrtCtypeNative(Model m, xdk::CrtCtypeBuild build) {
  return {m, 0, 3072,
          [](const Call& k) {
            const uint32_t n = k.i % 1536;
            if (n < 768) k.c.r3.u64 = uint64_t(int64_t(n) - 256);
            else Set(k.c.r3, n - 768 - 256);
          },
          ToR3([build](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::CrtCtype(g, build, c.r3.u32, r3); })};
}

void PutDouble(const Call& k) { k.c.f1.u64 = AnyDouble(k); }
#define ANY360_OWN_CODE_DOUBLE_TO_R3(Name)                                                   \
  Row Name(Model m) {                                                                        \
    return {m, kFlush | kF1, 12000, PutDouble, [](Ctx& c, const Memory& g) {                 \
              uint64_t r3;                                                                   \
              if (!xdk::Name(g, c.r1.u32, c.f1.u64, r3)) return false;                       \
              c.fpscr.disableFlushMode();                                                    \
              c.r3.u64 = r3;                                                                 \
              return true;                                                                   \
            }};                                                                              \
  }
ANY360_OWN_CODE_DOUBLE_TO_R3(CrtFinite)
ANY360_OWN_CODE_DOUBLE_TO_R3(CrtIsnan)
ANY360_OWN_CODE_DOUBLE_TO_R3(CrtSptype)
ANY360_OWN_CODE_DOUBLE_TO_R3(CrtGetExp)
#undef ANY360_OWN_CODE_DOUBLE_TO_R3
void PutDoubleAndExponent(const Call& k) {
  k.c.f1.u64 = AnyDouble(k);
  if (!k.r.OneIn(4)) Set(k.c.r4, k.r.Below(4401) - 2200);
}
#define ANY360_OWN_CODE_DOUBLE_TO_F1(Name)                                                   \
  Row Name(Model m) {                                                                        \
    return {m, kFlush | kF1, 12000, PutDoubleAndExponent, [](Ctx& c, const Memory& g) {      \
              uint64_t f1;                                                                   \
              if (!xdk::Name(g, c.r1.u32, c.f1.u64, c.r4.u32, f1)) return false;             \
              c.fpscr.disableFlushMode();                                                    \
              c.f1.u64 = f1;                                                                 \
              return true;                                                                   \
            }};                                                                              \
  }
ANY360_OWN_CODE_DOUBLE_TO_F1(CrtSetExp)
ANY360_OWN_CODE_DOUBLE_TO_F1(CrtAddExp)
#undef ANY360_OWN_CODE_DOUBLE_TO_F1

Row CrtFloorNative(Model m) {
  return {m, kFlush | kF1, 20000, PutDouble, [](Ctx& c, const Memory&) {
            c.fpscr.disableFlushMode();
            c.f1.u64 = xdk::CrtFloor(c.f1.u64);
            return true;
          }};
}
Row CrtCeilNative(Model m) {
  return {m, kFlush | kF1, 20000, PutDouble, [](Ctx& c, const Memory&) {
            c.fpscr.disableFlushMode();
            c.f1.u64 = xdk::CrtCeil(c.f1.u64);
            return true;
          }};
}
Row CrtUint64ToDoubleNative(Model m) {
  return {m, kFlush | kF1 | kR5 | kFrame, 12000,
          [](const Call& k) {
            if (k.i < 195) k.c.r3.u64 = k.i < 3 ? k.i - 1ull : (1ull << (k.i / 3 - 1)) + k.i % 3 - 1;
            else k.c.r3.u64 >>= k.r.Below(64);
          },
          [](Ctx& c, const Memory& g) {
            uint64_t f1, r5;
            if (!xdk::CrtUint64ToDouble(g, c.r1.u32, c.r3.u64, f1, r5)) return false;
            c.r5.u64 = r5, c.r3.u64 = f1;
            c.fpscr.disableFlushMode();
            c.f1.u64 = f1;
            return true;
          }};
}
Row CrtExpNative(Model m, xdk::CrtExpBuild build) {
  return {m, kFlush | kF1 | kFrame, 20000,
          [](const Call& k) {
            Random& r = k.r;
            switch (r.Below(5)) {
              case 0: PutDouble(k); break;
              case 1: k.c.f1.f64 = Uniform(r, -760, 720); break;
              case 2: k.c.f1.f64 = Near(r, (int(r.Below(2200)) - 1100) * 0.34657359027997264); break;
              case 3: k.c.f1.f64 = Uniform(r, r.OneIn(2) ? 709 : -746, r.OneIn(2) ? 710 : -707); break;
              default: k.c.f1.f64 = Uniform(r, -2, 2); break;
            }
          },
          ToF1([build](Ctx& c, const Memory& g, double& v) { return xdk::CrtExp(g, build, c.r1.u32, c.f1.f64, v); })};
}
void PutAngle(const Call& k) {
  Random& r = k.r;
  switch (r.Below(5)) {
    case 0: PutDouble(k); break;
    case 1: k.c.f1.f64 = Uniform(r, -7, 7); break;
    case 2: k.c.f1.f64 = Near(r, (int(r.Below(4001)) - 2000) * 0.78539816339744831); break;
    case 3: k.c.f1.f64 = Uniform(r, -1e6, 1e6); break;
    default: k.c.f1.f64 = Uniform(r, -4e9, 4e9); break;
  }
}
Row CrtSin(Model m, xdk::CrtTrigBuild build) {
  return {m, kFlush | kF1 | kFrame, 20000, PutAngle, ToF1([build](Ctx& c, const Memory& g, double& v) {
            const xdk::CrtTrigSaved saved{c.f30.u64, c.f31.u64};
            return xdk::CrtSin(g, build, c.r1.u32, c.f1.f64, v, &saved);
          })};
}
Row CrtCos(Model m, xdk::CrtTrigBuild build) {
  return {m, kFlush | kF1 | kFrame, 20000, PutAngle, ToF1([build](Ctx& c, const Memory& g, double& v) {
            const xdk::CrtTrigSaved saved{c.f30.u64, c.f31.u64};
            return xdk::CrtCos(g, build, c.r1.u32, c.f1.f64, v, &saved);
          })};
}
// The numbers asin and acos are for, their limits, and few past 1; r4 the core's 0 or 1, rarely another.
void PutRatio(const Call& k) {
  Random& r = k.r;
  switch (r.Below(8)) {
    case 0: PutDouble(k); break;
    case 1: k.c.f1.f64 = Near(r, r.OneIn(2) ? 0.5 : -0.5); break;
    case 2: k.c.f1.f64 = Near(r, r.OneIn(2) ? 1.0 : -1.0); break;
    default: k.c.f1.f64 = Uniform(r, -1, 1); break;
  }
  if (!r.OneIn(50)) Set(k.c.r4, r.Below(2));
}
Row CrtAsin(Model m, xdk::CrtAsinBuild build) {
  return {m, kFlush | kF1, 20000, PutRatio,
          ToF1([build](Ctx& c, const Memory& g, double& v) { return xdk::CrtAsin(g, build, c.f1.f64, v); })};
}
Row CrtAsinAcosNative(Model m, xdk::CrtAsinBuild build) {
  return {m, kFlush | kF1, 20000, PutRatio,
          ToF1([build](Ctx& c, const Memory& g, double& v) { return xdk::CrtAsinAcos(g, build, c.f1.f64, c.r4.u32, v); })};
}
Row CrtAsinAcosMergedNative(Model m, xdk::CrtAsinBuild build) { return CrtAsinAcosNative(m, build); }
Row CrtAtan2(Model m, xdk::CrtAtan2Build build) {
  return {m, kFlush | kF1, 30000,
          [](const Call& k) {
            Random& r = k.r;
            PutDouble(k);
            const Call second{k.c, k.r, uint32_t(std::size(kDoubles))};
            switch (r.Below(6)) {
              case 0: k.c.f2.u64 = r.Of(kDoubles); break;
              case 1: k.c.f2.u64 = AnyDouble(second); break;
              case 2: k.c.f1.f64 = Uniform(r, -1, 1), k.c.f2.f64 = Uniform(r, -1, 1); break;
              case 3: k.c.f2.f64 = Uniform(r, -1e3, 1e3), k.c.f1.f64 = Near(r, k.c.f2.f64 * 0.26794919243112270647); break;
              case 4: k.c.f2.f64 = Uniform(r, -1e3, 1e3), k.c.f1.f64 = Near(r, r.OneIn(2) ? k.c.f2.f64 : -k.c.f2.f64); break;
              default: k.c.f2.u64 = r.OneIn(2) ? 0 : 0x8000000000000000ull; break;
            }
          },
          ToF1([build](Ctx& c, const Memory& g, double& v) {
            return xdk::CrtAtan2(g, build, c.r1.u32, c.f1.f64, c.f2.f64, v);
          })};
}
Row CrtPow(Model m, xdk::CrtPowBuild build) {
  return {m, kFlush | kF1, 60000,
          [](const Call& k) {
            Random& r = k.r;
            const Call other{k.c, k.r, uint32_t(std::size(kDoubles))};
            double x = std::bit_cast<double>(AnyDouble(k)), y = std::bit_cast<double>(AnyDouble(other));
            switch (r.Below(12)) {
              case 0: break;
              case 1: x = std::bit_cast<double>(r.Of(kDoubles)), y = std::bit_cast<double>(r.Of(kDoubles)); break;
              case 2: x = int(r.Below(41)) - 20, y = int(r.Below(41)) - 20; break;
              case 3: x = int(r.Below(2001)) - 1000, y = r.Below(70); break;
              case 4: x = Uniform(r, 0, 4), y = Uniform(r, -30, 30); break;
              case 5: x = Near(r, std::exp2(-double(r.Below(17)) / 16) * std::exp2(int(r.Below(9)) - 4)), y = Uniform(r, -300, 300); break;
              case 6: x = -Uniform(r, 0, 100), y = r.OneIn(2) ? int(r.Below(21)) - 10 : Uniform(r, -10, 10); break;
              case 7: x = Near(r, r.OneIn(2) ? 1.0 : -1.0), y = std::bit_cast<double>(AnyDouble(other)); break;
              case 8: x = Uniform(r, 0.5, 2), y = (r.OneIn(2) ? 1 : -1) * std::exp2(Uniform(r, 5, 64)); break;
              case 9: x = std::bit_cast<double>((r.Next() & 0x800FFFFFFFFFFFFFull) >> r.Below(2)), y = Uniform(r, -3, 3); break;
              case 10: x = std::exp2(int(r.Below(2000)) - 1000), y = r.OneIn(2) ? double(r.Below(9)) : Uniform(r, -2, 2); break;
              default: x = double(r.Next() >> r.Below(60)), y = r.Below(60); break;
            }
            k.c.f1.f64 = x, k.c.f2.f64 = y;
          },
          ToF1([build](Ctx& c, const Memory& g, double& v) {
            return xdk::CrtPow(g, build, c.r1.u32, c.f1.f64, c.f2.f64, v);
          })};
}
Row CrtPowNative(Model m, xdk::CrtPowBuild build) { return CrtPow(m, build); }

// any360/host/xdk_natives.h's CrtParseBuild and its Parse.
struct ParseBuild {
  uint32_t locale_pointer;
  bool wide64;
  int8_t string_register, end_register, base_register, flags_register;
  uint32_t base, flags, save_first;
};
void PutParsed(const Call& k, const ParseBuild& b) {
  static constexpr const char* kEdges[] = {
      "0x", "0xg", "0X1F", "08", "077", "0", "-0", "+0x7fffffff", "-0x80000000", "2147483647", "2147483648",
      "-2147483648", "-2147483649", "4294967295", "4294967296", "42949672950", "9223372036854775807",
      "9223372036854775808", "-9223372036854775808", "-9223372036854775809", "18446744073709551615",
      "18446744073709551616", "0xFFFFFFFFFFFFFFFF", "0x10000000000000000", "0x100000000", "  \t\n-1", "z", "Z9", "zz", "-",
      "+", "", " ", "1z", "0x0x1", "0b101", "00000000000000000000000000000001", "\xB2", "\x80\x31", "1\xFF", "+-1", "--1",
      "\v\f\r 12", "\xA0 5", "1 2", "1.5", "0X", "0x-1", "[", "`", "{", "@", "/", ":"};
  constexpr uint32_t kBases[] = {0, 2, 8, 10, 16, 36, 3, 35};
  Random& r = k.r;
  std::string text;
  if (r.OneIn(3)) {
    text = kEdges[r.Below(uint32_t(std::size(kEdges)))];
  } else {
    for (uint32_t i = r.OneIn(3) ? r.Below(6) : 0; i; --i) text += " \t\n\v\f\r"[r.Below(6)];
    if (r.OneIn(3)) text += r.OneIn(2) ? '-' : '+';
    if (r.OneIn(4)) text += r.OneIn(3) ? "0" : r.OneIn(2) ? "0x" : "0X";
    const uint32_t alphabet = r.OneIn(2) ? 10 : r.OneIn(2) ? 16 : 36, digits = r.Below(r.OneIn(4) ? 26 : 12);
    for (uint32_t i = 0; i < digits; ++i) {
      const uint32_t d = r.Below(alphabet);
      text += char(d < 10 ? '0' + d : (r.OneIn(2) ? 'a' : 'A') + d - 10);
    }
    if (r.OneIn(3)) text += char(1 + r.Below(255));
  }
  const uint32_t at = PlaceLow(r, uint32_t(text.size()) + 1), end = PlaceHigh(r, 4);
  std::memcpy(H(at), text.c_str(), text.size() + 1);
  uint32_t base = r.Of(kBases);
  if (r.OneIn(40)) base = r.OneIn(2) ? 1 : r.OneIn(2) ? 37 : uint32_t(r.Next());
  const auto put = [&](int8_t reg, uint32_t value) {
    if (reg >= 3) Set(k.c.Gpr(reg), value);
  };
  put(b.string_register, r.OneIn(200) ? 0 : at);
  put(b.end_register, r.OneIn(3) ? 0 : end);
  put(b.base_register, base);
  put(b.flags_register, r.Below(2));
  // One call in fifty with a locale of characters of two bytes at most (info + 172), the image's 1 put back after it.
  if (k.i % 50 == 7 || k.i % 50 == 8) Put32(Get32(b.locale_pointer) + 172, k.i % 50 == 7 ? 2 : 1);
}
Row CrtParseNative(Model m, ParseBuild b) {
  return {m, kFrame | kR12, 30000, [b](const Call& k) { PutParsed(k, b); }, [b](Ctx& c, const Memory& g) {
            const uint32_t r1 = c.r1.u32;
            const auto argument = [&c](int8_t reg, uint32_t constant) { return reg >= 3 ? c.Gpr(reg).u32 : constant; };
            const uint32_t string = argument(b.string_register, 0), end = argument(b.end_register, 0);
            const uint32_t base = argument(b.base_register, b.base), flags = argument(b.flags_register, b.flags);
            uint64_t r3;
            if (!(b.wide64 ? xdk::CrtStrtoi64(g, b.locale_pointer, string, end, base, flags, r1, r3)
                           : xdk::CrtStrtol(g, b.locale_pointer, string, end, base, flags, r1, r3))) {
              return false;
            }
            SaveFrame(c, g, b.save_first);
            Put32(r1 - 160, r1);
            c.r3.u64 = r3;
            return true;
          }};
}

// The control region r13 names: the thread's address at +256, whether a DPC runs at +336.
void PutThread(const Call& k) {
  const uint32_t region = PlaceLow(k.r, 512) & ~3u, thread = PlaceHigh(k.r, 512) & ~3u;
  k.c.r13.u64 = region;
  FillRandom(thread, 512, k.r);
  Put32(region + 256, thread);
  Put32(region + 336, k.r.OneIn(3) ? (k.r.OneIn(2) ? 1 : uint32_t(k.r.Next())) : 0);
}
Row XapiGetLastError(Model m) {
  return {m, 0, 4000, PutThread,
          ToR3([](Ctx& c, const Memory& g, uint64_t& r3) { return xdk::XapiGetLastError(g, c.r13.u32, r3); })};
}
Row XapiSetLastError(Model m) {
  return {m, 0, 4000, PutThread, [](Ctx& c, const Memory& g) { return xdk::XapiSetLastError(g, c.r13.u32, c.r3.u32); }};
}

Row XAudioFill(Model m, uint32_t floats) {
  Row row{m, kFlush | kF0, 1500,
          [floats](const Call& k) {
            static constexpr uint32_t kFloats[] = {0, 0x80000000, 0x3F800000, 0xBF800000, 0x7F800000, 0xFF800000, 0x7FC00000,
                                                   0xFFC00000, 0x7F800001, 0xFFBFFFFF, 1, 0x80000001, 0x007FFFFF, 0x00800000,
                                                   0x7F7FFFFF};
            const uint32_t block = Place(k.r, 8 + 4 * floats, g_arena.Data(), g_arena.End()) & (k.i % 4 ? ~3u : ~0u);
            Set(k.c.r3, block);
            Put32(block, uint32_t(k.r.Next()));
            Put32(block + 4, k.i < 2 * std::size(kFloats) ? kFloats[k.i / 2] : uint32_t(k.r.Next()));
          },
          [floats](Ctx& c, const Memory& g) {
            uint32_t bits;
            if (!xdk::XAudioFill(g, c.r3.u32, floats, bits)) return false;
            c.fpscr.disableFlushMode();
            c.f0.f64 = double(std::bit_cast<float>(bits));
            return true;
          }};
  row.large = 8 + 4 * floats > (kLow.size - kStackSize) / 2;
  return row;
}

Row PngReadFilterRow(Model m) {
  return {m, kFrame | kR12, 12000,
          [](const Call& k) {
            static constexpr uint8_t kDepths[] = {1, 2, 4, 8, 16, 24, 32, 48, 64, 40};
            Random& r = k.r;
            const uint32_t depth = r.OneIn(100) ? 0 : r.Of(kDepths), pixel = (depth + 7) >> 3, filter = k.i % 6;
            uint32_t bytes = r.OneIn(8) ? r.Below(2000) : r.Below(100);
            if (filter >= 3) bytes = std::max(bytes, pixel);
            const uint32_t info = g_arena.Data() + 16 * r.Below(8);
            const uint32_t row = Place(r, bytes, g_arena.Data() + 256, Middle()), previous = PlaceHigh(r, bytes);
            FillRandom(info, 12, r), FillRandom(row, bytes, r), FillRandom(previous, bytes, r);
            if (r.OneIn(3)) {
              for (uint32_t i = 0; i < bytes; ++i) *H(row + i) &= 3, *H(previous + i) &= 3;
            }
            Put32(info + 4, bytes);
            *H(info + 11) = uint8_t(depth);
            Set(k.c.r4, info), Set(k.c.r5, row), Set(k.c.r6, previous);
            Set(k.c.r7, filter < 5 ? filter : r.OneIn(2) ? 5 : 5 + uint32_t(r.Next() >> 33));
          },
          [](Ctx& c, const Memory& g) {
            const uint32_t r1 = c.r1.u32;
            if (!xdk::IsPlainMemory(r1 - 112, 112) || !xdk::PngReadFilterRow(g, c.r4.u32, c.r5.u32, c.r6.u32, c.r7.u32)) return false;
            SaveFrame(c, g, 29);
            Put32(r1 - 112, r1);
            return true;
          }};
}
// The title's function run on the native's side, its branches not counted.
void RunTitleUncounted(const Model& m, Ctx& c, const Memory& g);
// Deflate streams of random symbols, the tables huft_build makes of random codes; one in four with codes made invalid,
// one in twenty short of input or of room (declined). Where the native hands a call back, the title's function goes on
// from the state it left, as the handler does.
Row ZlibInflateFast(Model m) {
  return {m, kFrame | kR12, 6000,
          [](const Call& k) {
            Random& r = k.r;
            std::mt19937 rng(uint32_t(r.Next()));
            const uint32_t symbols = r.OneIn(4) ? r.Below(4) : 20 + r.Below(300);
            xdk_zlib::Case z = xdk_zlib::MakeCase(rng, k.i % 4 == 0, symbols, 32768);
            xdk_zlib::RandomWindow(z, rng);
            for (uint32_t n = 0; n < 10; ++n) z.input.push_back(uint8_t(r.Next()));
            if (r.OneIn(4)) {
              const uint32_t share = 1 + r.Below(60);
              for (uint32_t n = 0; n < z.tables.size(); ++n) {
                if (r.OneIn(share)) z.tables[n].exop = 128 + 64;
              }
            }
            const uint32_t state = g_arena.Data(), stream = state + 0x80, tables = state + 0x100, input = state + 0x4000;
            const uint32_t window = state + 0x8000 + r.Below(0x4000), end = window + z.window_size;
            const uint32_t kind = r.Below(40);
            FillRandom(state, 0x100, r);
            for (uint32_t n = 0; n < z.tables.size(); ++n) {
              *H(tables + n * 8) = z.tables[n].exop, *H(tables + n * 8 + 1) = z.tables[n].bits;
              Put32(tables + n * 8 + 4, z.tables[n].base);
            }
            for (uint32_t n = 0; n < z.input.size(); ++n) *H(input + n) = z.input[n];
            Put32(stream, input), Put32(stream + 4, kind == 0 ? 9 : uint32_t(z.input.size()));
            Put32(state + 28, z.k), Put32(state + 32, z.b);
            Put32(state + 40, window), Put32(state + 44, end);
            Put32(state + 48, kind == 1 ? window : window + z.read);
            Put32(state + 52, kind == 1 ? end - 257 : window + z.write);
            Set(k.c.r3, z.bl), Set(k.c.r4, z.bd), Set(k.c.r5, tables + z.tl * 8), Set(k.c.r6, tables + z.td * 8);
            Set(k.c.r7, state), Set(k.c.r8, stream);
          },
          [m](Ctx& c, const Memory& g) {
            if (!xdk::IsPlainMemory(c.r1.u32 - 88, 88)) return false;
            uint32_t result = 0;
            const xdk::InflateOutcome outcome =
                xdk::InflateFast(g, {c.r3.u32, c.r4.u32, c.r5.u32, c.r6.u32, c.r7.u32, c.r8.u32}, result);
            if (outcome == xdk::InflateOutcome::kDeclined) return false;
            if (outcome == xdk::InflateOutcome::kHandedOff) {
              RunTitleUncounted(m, c, g);
              return true;
            }
            SaveFrame(c, g, 22);
            c.r3.u64 = result;
            return true;
          },
          true};
}
// r3 the start, r4 the end: any start (the function returns at once for 0x7F000000 to 0x86FFFFFF or so), an end up to
// 9000 bytes after it.
Row FlushCpuRange(Model m) {
  return {m, 0, 6000,
          [](const Call& k) {
            static constexpr uint32_t kEdges[] = {0, 0x7F000000, 0x7EFFFFFF, 0x7F0FFFFF, 0x7FFFFFFF, 0x80000000, 0x86FFFFFF, 0x87000000, 0xFFFFFFFF};
            Set(k.c.r3, k.i % 8 == 0 ? k.r.Of(kEdges) : k.i % 8 == 1 ? uint32_t(k.r.Next()) : PlaceLow(k.r, 1));
            Set(k.c.r4, k.c.r3.u32 + (k.r.OneIn(8) ? 0 : 1 + k.r.Below(k.r.OneIn(2) ? 300 : 9000)));
          },
          [](Ctx&, const Memory&) { return xdk::D3dFlushCpuRange(); }};
}
// r3 the format: 0 to 255, then large ones, each with its outputs *r4 and *r5 apart, the same, and overlapping by two
// bytes either way.
constexpr uint32_t kLargeFormats[] = {0x100, 0x10B, 0x112, 0x10000, 0x7FFFFFFF, 0x80000000, 0x80000012, 0xFFFFFFFF};
constexpr uint32_t kFormatCalls = (256 + uint32_t(std::size(kLargeFormats))) * 4;
Row FormatBlock(Model m) {
  return {m, 0, kFormatCalls * 4,
          [](const Call& k) {
            const uint32_t n = k.i / 4 % (kFormatCalls / 4), at = PlaceLow(k.r, 6);
            Set(k.c.r3, n < 256 ? n : kLargeFormats[n - 256]);
            const uint32_t width_at[] = {at, at, at, at + 2}, height_at[] = {PlaceHigh(k.r, 4), at, at + 2, at};
            Set(k.c.r4, width_at[k.i % 4]), Set(k.c.r5, height_at[k.i % 4]);
          },
          [](Ctx& c, const Memory& m) {
            if (!xdk::IsPlainMemory(c.r4.u32, 4) || !xdk::IsPlainMemory(c.r5.u32, 4)) return false;
            uint32_t width, height;
            xdk::D3dFormatBlock(c.r3.u32, width, height);
            xdk::detail::Set32(m.Host(c.r4.u32), width);
            xdk::detail::Set32(m.Host(c.r5.u32), height);
            return true;
          }};
}

// The D3D runtime's GPU wait step (tools/own_code_checks.py, wait_form): the device's fields it reads, the state's, its
// time-out (milliseconds, or a word of the image), whether the hang handler's 0 restarts the wait, the function whose
// result the idle words are compared with, the hang handler, the device's other words compared with 0, the globals
// written.
struct WaitForm {
  uint32_t stop_flag, stop_mask, read_pointer, idle_value, idle_on, state_read_pointer, state_time, timeout_ms, timeout_word;
  bool retry;
  uint32_t idle, handler;
  std::vector<uint32_t> zero_words, globals;
};
const char* g_wrong_binding = nullptr;  // what a native did that no byte or register shows
struct WaitPlaces {
  uint32_t device = g_arena.Data(), thread = device + 0x5400, region = device + 0x5800, state = device + 0x5C00,
           write_back = device + 0x5D00, idle_result = device + 0x5E00, handler_result = device + 0x5E08, log = device + 0x6000;
};
// The step's calls: logged in the arena (the address, the site, r3, r4), r3 back from the inputs, every other volatile
// register spoiled.
bool AnswerWait(const WaitForm& f, Ctx& c, uint32_t address) {
  const WaitPlaces at;
  const uint32_t n = Get32(at.log), entry = at.log + 16 + n % 16 * 24;
  Put32(at.log, n + 1);
  Put32(entry, address), Put32(entry + 4, uint32_t(c.lr));
  if (address == f.handler || address == 0) Put32(entry + 8, c.r3.u32);
  const uint32_t site = uint32_t(c.lr);
  for (int r : {0, 4, 5, 6, 7, 8, 9, 10, 11, 12}) c.Gpr(r).u64 = (site + r) * 0x9E3779B97F4A7C15ull;
  c.r3.u64 = address == f.idle      ? any360::xdk::ppc_model::Load64(g_memory, at.idle_result)
             : address == f.handler ? any360::xdk::ppc_model::Load64(g_memory, at.handler_result)
                                    : site * 0xBF58476D1CE4E5B9ull;
  return true;
}
// The binding (xdk_natives.h, D3dGpuWaitStep): the title's own step, then D3dGpuWait::Sleep on a stand-in for the GPU's
// progress while it returns nonzero. r3 is also what the step's inputs ask for, and a 0 never sleeps.
Row D3dGpuWaitStep(Model m, WaitForm f, bool sleeps_after_zero = false) {
  Row row{m, kF1 | kF0 | kR5 | kR12 | kFlush | kFrame, 8000,
          [f](const Call& k) {
            Random& r = k.r;
            const WaitPlaces at;
            const uint32_t timeout = f.timeout_ms ? f.timeout_ms : Get32(f.timeout_word), now = uint32_t(r.Next());
            const uint32_t elapsed[] = {0, 10, timeout - 1, timeout, timeout + 1, timeout * 2, 0u - 5, uint32_t(r.Next())};
            const uint32_t idle_result = uint32_t(r.Next()), pointer = uint32_t(r.Next()) & ~31u;
            Set(k.c.r3, at.state), Set(k.c.r13, at.region);
            Put32(at.region + 256, at.thread), Put32(at.thread + 88, now);
            Put32(at.state, at.device), Put32(at.state + f.state_time, now - elapsed[k.i % 8]);
            Put32(at.write_back, pointer), Put32(at.state + f.state_read_pointer, k.i / 8 % 2 ? pointer : pointer + 32);
            Put32(at.device + f.read_pointer, at.write_back);
            Put32(at.device + f.idle_value, k.i / 16 % 2 ? idle_result : ~idle_result);
            Put32(at.device + f.idle_on, k.i / 32 % 2 ? 1 + r.Below(3) : 0);
            uint8_t* flag = H(at.device + f.stop_flag);
            *flag = uint8_t((r.Next() & ~f.stop_mask) | (k.i / 64 % 8 == 0 ? f.stop_mask : 0));
            for (uint32_t zero : f.zero_words) Put32(at.device + zero, r.OneIn(2) ? 0 : uint32_t(r.Next()) | 1);
            for (uint32_t global : f.globals) Put32(global, r.OneIn(2) ? 0 : uint32_t(r.Next()) | 1);
            Put32(at.idle_result, uint32_t(r.Next())), Put32(at.idle_result + 4, idle_result);
            Put32(at.handler_result, uint32_t(r.Next())), Put32(at.handler_result + 4, r.OneIn(2) ? 0 : r.OneIn(2) ? 1 : uint32_t(r.Next()) | 1);
            Put32(at.log, 0);
          },
          [m, f, sleeps_after_zero](Ctx& c, const Memory& g) {
            struct Gpu {
              uint64_t count = 1;
              uint32_t sleeps = 0;
              uint64_t Progress() { return count; }
              void WaitProgress(uint64_t, std::chrono::microseconds) { ++sleeps, ++count; }
            } gpu;
            const WaitPlaces at;
            const uint32_t timeout = f.timeout_ms ? f.timeout_ms : Get32(f.timeout_word), now = Get32(at.thread + 88);
            const bool stopping = *H(at.device + f.stop_flag) & f.stop_mask;
            const bool restarts = Get32(at.write_back) != Get32(at.state + f.state_read_pointer) ||
                                  (Get32(at.device + f.idle_value) == Get32(at.idle_result + 4) && Get32(at.device + f.idle_on));
            const uint32_t waited = restarts ? 0 : now - Get32(at.state + f.state_time);
            const bool goes_on = !stopping && (waited < timeout || (f.retry && !Get32(at.handler_result + 4)));
            RunTitleUncounted(m, c, g);
            xdk::D3dGpuWait wait;
            if (c.r3.u32 || sleeps_after_zero) wait.Sleep(gpu, std::chrono::microseconds(2000));
            if (c.r3.u64 != uint64_t(goes_on)) g_wrong_binding = "the step's r3 is not what its inputs ask for";
            else if (gpu.sleeps != uint32_t(goes_on)) g_wrong_binding = "a sleep after a step that returned 0, or none after a 1";
            return true;
          }};
  row.answer = [f](Ctx& c, uint32_t address) { return AnswerWait(f, c, address); };
  row.globals = f.globals;
  return row;
}

}  // namespace own_code

#include "own_code_rows.h"

namespace own_code {

// --------------------------------------------------------------------------------------------------------- the run

struct Left {
  uint32_t address;
};
uint32_t g_reports = 0;
const Row* g_row = nullptr;
void External(Ctx& ctx, uint32_t address) {
  if (g_row && g_row->answer && g_row->answer(ctx, address)) return;
  if (std::find(kErrnoFunctions.begin(), kErrnoFunctions.end(), address) != kErrnoFunctions.end()) {
    ++g_reports;
    ctx.r3.u64 = g_arena.base + kErrnoWord;
    return;
  }
  if (std::find(kReportFunctions.begin(), kReportFunctions.end(), address) != kReportFunctions.end()) {
    ++g_reports;
    return;
  }
  throw Left{address};
}

void RunTitleUncounted(const Model& m, Ctx& c, const Memory& g) {
  static std::vector<Counts> uncounted(kPaths.size());
  g_counts = uncounted.data();
  m.title(c, g);
}

bool Commit(uint32_t at, uint32_t size) {
#if defined(_WIN32)
  return VirtualAlloc(g_memory.base + at, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
  return mprotect(g_memory.base + at, size, PROT_READ | PROT_WRITE) == 0;
#endif
}
struct LoadedImage {
  uint32_t base;
  std::vector<uint8_t> bytes;
};
std::vector<LoadedImage> g_images;
bool MapGuest() {
  constexpr uint64_t kSpan = 1ull << 32;
#if defined(_WIN32)
  g_memory.base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSpan, MEM_RESERVE, PAGE_NOACCESS));
  if (!g_memory.base) return false;
#else
  void* base = mmap(nullptr, kSpan, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (base == MAP_FAILED) return false;
  g_memory.base = static_cast<uint8_t*>(base);
#endif
  for (const Arena& a : {kLow, kHigh, kLarge}) {
    if (!Commit(a.base, a.size)) return false;
  }
  for (const ImageFile& image : kImages) {
    std::ifstream f(image.path, std::ios::binary | std::ios::ate);
    if (!f) {
      std::printf("no image %s\n", image.path);
      return false;
    }
    LoadedImage loaded{image.base, std::vector<uint8_t>(size_t(f.tellg()))};
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(loaded.bytes.data()), std::streamsize(loaded.bytes.size()))) return false;
    if (!Commit(image.base, uint32_t((loaded.bytes.size() + 0xFFFF) & ~size_t(0xFFFF)))) return false;
    std::memcpy(H(image.base), loaded.bytes.data(), loaded.bytes.size());
    g_images.push_back(std::move(loaded));
  }
  return true;
}
// Whether a row left the images as they were (put back if not).
bool ImagesUnchanged() {
  bool same = true;
  for (const LoadedImage& image : g_images) {
    if (std::memcmp(H(image.base), image.bytes.data(), image.bytes.size()) == 0) continue;
    same = false;
    std::memcpy(H(image.base), image.bytes.data(), image.bytes.size());
  }
  return same;
}

std::atomic<int64_t> g_row_started{0};
std::atomic<const char*> g_row_name{""};
std::atomic<uint32_t> g_row_address{0}, g_row_call{0};
int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void StartWatchdog() {
  std::thread([] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      const int64_t started = g_row_started.load();
      if (started && NowMs() - started > 120000) {
        std::printf("ABORTED: %08X %s still running after 120 s, at call %u\n", g_row_address.load(), g_row_name.load(),
                    g_row_call.load());
        std::fflush(stdout);
        std::_Exit(3);
      }
    }
  }).detach();
}

enum class Ended { kReturned, kLeft, kFaulted };
template <typename F>
__attribute__((noinline)) Ended Catching(F& f) {
  try {
    f();
    return Ended::kReturned;
  } catch (const Left&) {
    return Ended::kLeft;
  }
}
#if defined(_WIN32)
template <typename F>
__attribute__((noinline)) Ended Guarded(F& f) {
  __try {
    return Catching(f);
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    return Ended::kFaulted;
  }
}
#else
template <typename F>
Ended Guarded(F& f) {
  return Catching(f);
}
#endif

constexpr uint32_t kFlushBits = 0x8040;
struct Side {
  Ctx ctx;
  Ended ended;
  bool flush;
};
template <typename F>
Side RunSide(const Ctx& start, uint32_t csr, F&& f) {
  Side s{start, Ended::kReturned, false};
  _mm_setcsr(csr);
  auto call = [&] { f(s.ctx); };
  s.ended = Guarded(call);
  s.flush = (_mm_getcsr() & kFlushBits) != 0;
  return s;
}

struct Result {
  uint64_t calls = 0, accepted = 0, different = 0, refused = 0, frames = 0;
  uint64_t r3_alone = 0, r3_upper = 0;  // of the different calls: in r3 only, and those in its upper half only
  bool image_changed = false;
};
// What the control does to a row's native: nothing, its result changed in one call, one byte of the arena changed.
enum class Harm { kNone, kResult, kByte };

const char* FirstDifference(const Row& row, const Side& native, const Side& title, char (&text)[160]) {
  const auto differ = [&text](const char* name, uint64_t a, uint64_t b) -> const char* {
    if (a == b) return nullptr;
    std::snprintf(text, sizeof text, "%s: title %016llx, native %016llx", name, (unsigned long long)b, (unsigned long long)a);
    return text;
  };
  Ctx a = native.ctx, b = title.ctx;
  if (row.ComparesR3()) if (const char* d = differ("r3", a.r3.u64, b.r3.u64)) return d;
  if (row.leaves & kF1) if (const char* d = differ("f1", a.f1.u64, b.f1.u64)) return d;
  if (row.leaves & kF0) if (const char* d = differ("f0", a.f0.u64, b.f0.u64)) return d;
  if (row.leaves & kR5) if (const char* d = differ("r5", a.r5.u64, b.r5.u64)) return d;
  if (row.leaves & kR12) if (const char* d = differ("r12", a.r12.u64, b.r12.u64)) return d;
  if (row.leaves & kFlush) if (const char* d = differ("flush mode", native.flush, title.flush)) return d;
  for (int n : {1, 2}) if (const char* d = differ("r1 or r2", a.Gpr(n).u64, b.Gpr(n).u64)) return d;
  for (int n = 13; n < 32; ++n) if (const char* d = differ("a register of r13-r31", a.Gpr(n).u64, b.Gpr(n).u64)) return d;
  for (int n = 14; n < 32; ++n) if (const char* d = differ("a register of f14-f31", a.Fpr(n).u64, b.Fpr(n).u64)) return d;
  return nullptr;
}
const char* FirstByte(const std::vector<uint8_t>& native, uint32_t from, uint32_t to, char (&text)[160]) {
  const uint8_t* title = H(g_arena.base);
  if (std::memcmp(native.data() + from, title + from, to - from) == 0) return nullptr;
  uint32_t i = from;
  while (native[i] == title[i]) ++i;
  std::snprintf(text, sizeof text, "byte at %08X (r1 %+d): title %02x, native %02x", g_arena.base + i, int(i) - int(kStackPointer),
                title[i], native[i]);
  return text;
}
void PrintCall(const Row& row, uint32_t i, const Ctx& c, const std::vector<uint8_t>& before, const char* what) {
  std::printf("DIFFERENT: %08X %s call %u: %s\n", row.m.address, row.m.name, i, what);
  std::printf("  r3 %016llx r4 %016llx r5 %016llx r6 %016llx r7 %016llx r13 %08x f1 %016llx f2 %016llx\n",
              (unsigned long long)c.r3.u64, (unsigned long long)c.r4.u64, (unsigned long long)c.r5.u64,
              (unsigned long long)c.r6.u64, (unsigned long long)c.r7.u64, c.r13.u32, (unsigned long long)c.f1.u64,
              (unsigned long long)c.f2.u64);
  for (const auto& [name, reg] : {std::pair{"r3", c.r3.u32}, std::pair{"r4", c.r4.u32}, std::pair{"r5", c.r5.u32}, std::pair{"r6", c.r6.u32}}) {
    if (reg < g_arena.base || reg >= g_arena.End()) continue;
    std::printf("  at %s:", name);
    for (uint32_t at = reg - g_arena.base; at < g_arena.size && at < reg - g_arena.base + 48; ++at) std::printf(" %02x", before[at]);
    std::printf("\n");
  }
}

Result Run(const Row& row, Harm harm, uint32_t limit, bool print, std::vector<Counts>& accepted_paths,
           std::vector<Counts>& declined_paths) {
  Result result;
  g_row_name = row.m.name, g_row_address = row.m.address, g_row_started = NowMs();
  g_row = &row;
  const auto globals = [&row] {
    std::vector<uint32_t> values;
    for (uint32_t at : row.globals) values.push_back(Get32(at));
    return values;
  };
  const auto put_globals = [&row](const std::vector<uint32_t>& values) {
    for (size_t n = 0; n < values.size(); ++n) Put32(row.globals[n], values[n]);
  };
  const std::vector<uint32_t> image_globals = globals();
  Random random{0x5EED0000ull + row.m.address};
  std::vector<Arena> arenas = row.large ? std::vector<Arena>{kLarge} : std::vector<Arena>{kLow, kHigh};
  std::vector<uint8_t> before, after;
  char text[160];
  bool harmed = false;
  for (const Arena& arena : arenas) {
    g_arena = arena;
    FillRandom(arena.base, arena.size, random);
    const uint32_t calls = std::min(limit, row.calls / uint32_t(arenas.size()));
    for (uint32_t i = 0; i < calls; ++i) {
      g_row_call = i;
      _mm_setcsr(0x1F80);
      Ctx start;
      for (int n = 0; n < 32; ++n) {
        start.Gpr(n).u64 = random.Next();
        start.Fpr(n).u64 = std::bit_cast<uint64_t>(double(int64_t(random.Next())));
      }
      start.r1.u64 = arena.Stack();
      start.lr = 0x82000000u | (uint32_t(random.Next()) & 0xFFFFFC);
      start.r12.u64 = uint32_t(start.lr);
      start.ctr.u64 = random.Next();
      row.put({start, random, i});
      const uint32_t csr = 0x1F80 | (random.OneIn(2) ? kFlushBits : 0);
      start.fpscr.csr = csr;
      before.assign(H(arena.base), H(arena.base) + arena.size);
      const std::vector<uint32_t> globals_before = globals();
      g_wrong_binding = nullptr;

      bool taken = false;
      const Side native = RunSide(start, csr, [&](Ctx& c) {
        taken = row.native(c, g_memory);
        if (taken && harm != Harm::kNone && !harmed && i >= 10) {
          harmed = true;
          if (harm == Harm::kByte) *H(arena.Data() + random.Below(arena.size - kStackSize)) ^= 0x10;
          else if (row.leaves & kF1) c.f1.u64 ^= 1;
          else if (!row.ComparesR3()) c.r12.u64 ^= 1;
          else c.r3.u64 ^= 0x100000000ull;
        }
      });
      after.assign(H(arena.base), H(arena.base) + arena.size);
      std::memcpy(H(arena.base), before.data(), arena.size);
      const std::vector<uint32_t> globals_after = globals();
      put_globals(globals_before);

      g_counts = (taken ? accepted_paths : declined_paths).data();
      g_reports = 0;
      const Side title = RunSide(start, csr, [&](Ctx& c) { row.m.title(c, g_memory); });
      const bool refused = title.ended != Ended::kReturned || g_reports;
      _mm_setcsr(0x1F80);

      ++result.calls;
      result.accepted += taken, result.refused += refused;
      const char* what = nullptr;
      if (native.ended != Ended::kReturned) {
        what = "the native faults";
      } else if (!taken) {
        if (after != before) what = "the native declined after writing";
      } else if (refused) {
        what = title.ended == Ended::kFaulted ? "the native took a call the title's function faults on"
               : title.ended == Ended::kLeft  ? "the native took a call that leaves the title's model"
                                              : "the native took a call the title's function reports";
      } else {
        what = FirstDifference(row, native, title, text);
        const uint64_t mine = native.ctx.r3.u64, its = title.ctx.r3.u64;
        if (what && mine != its) {
          Side same = native;
          same.ctx.r3 = title.ctx.r3;
          char other[160];
          if (!FirstDifference(row, same, title, other) &&
              !FirstByte(after, row.leaves & kFrame ? 0 : kStackPointer, arena.size, other)) {
            ++result.r3_alone, result.r3_upper += uint32_t(mine) == uint32_t(its);
          }
        }
        if (!what) what = FirstByte(after, kStackPointer, arena.size, text);
        if (!what && globals_after != globals()) what = "a word of the image";
        if (!what) what = g_wrong_binding;
        if (!what) {
          if (const char* below = FirstByte(after, 0, kStackPointer, text)) {
            if (row.leaves & kFrame) what = below;
            else ++result.frames;
          }
        }
      }
      if (what) {
        if (print && result.different < 3) PrintCall(row, i, start, before, what);
        ++result.different;
      }
      if (title.ended != Ended::kReturned) std::memcpy(H(arena.base), before.data(), arena.size);
    }
  }
  put_globals(image_globals);
  g_row = nullptr;
  result.image_changed = !ImagesUnchanged();
  g_row_started = 0;
  return result;
}

int Check() {
  std::vector<Row> rows;
  AddRows(rows);
  std::vector<Counts> accepted, declined;
  uint32_t failed = 0, different = 0;
  for (const Row& row : rows) {
    accepted.assign(kPaths.size(), {}), declined.assign(kPaths.size(), {});
    const Result r = Run(row, Harm::kNone, ~0u, true, accepted, declined);
    uint32_t reached = 0, declined_only = 0, excused = 0, missing = 0;
    for (int n : row.m.paths) {
      for (int way = 0; way < 2; ++way) {
        if (accepted[n].taken[way]) ++reached;
        else if (declined[n].taken[way]) ++declined_only;
        else if (kPaths[n].reason[way]) ++excused;
        else ++missing;
      }
    }
    const bool ok = !r.different && r.accepted && !missing && !r.image_changed;
    failed += !ok, different += r.different != 0;
    std::printf("%s %08X %s (%s): %llu calls, %llu taken by the native, %llu different; ways of its branches: %zu, %u in calls "
                "taken, %u only in calls declined, %u not covered (never run, by reading alone), %u NOT REACHED",
                ok ? "ok    " : "FAILED", row.m.address, row.m.name, row.m.what, (unsigned long long)r.calls,
                (unsigned long long)r.accepted, (unsigned long long)r.different, 2 * row.m.paths.size(), reached, declined_only,
                excused, missing);
    if (r.different) std::printf("; of the different calls %llu differ in r3 alone, %llu of them in its upper half alone",
                                 (unsigned long long)r.r3_alone, (unsigned long long)r.r3_upper);
    if (!row.ComparesR3()) std::printf("; r3 not compared: %s", row.m.r3_unread);
    if (r.refused) std::printf("; %llu calls the title's function refuses", (unsigned long long)r.refused);
    if (r.frames) std::printf("; below r1 other bytes in %llu calls", (unsigned long long)r.frames);
    if (!r.accepted) std::printf("; THE NATIVE TOOK NO CALL");
    if (r.image_changed) std::printf("; THE IMAGE WAS WRITTEN");
    std::printf("\n");
    for (int n : row.m.paths) {
      for (int way = 0; way < 2; ++way) {
        if (accepted[n].taken[way]) continue;
        const Path& p = kPaths[n];
        const char* how = way ? "taken" : "not taken";
        if (declined[n].taken[way]) std::printf("  only declined: %08X %s, %s\n", p.address, p.instruction, how);
        else if (p.reason[way]) std::printf("  not covered, by reading: %08X %s, %s: %s\n", p.address, p.instruction, how, p.reason[way]);
        else std::printf("  NOT REACHED: %08X %s, %s\n", p.address, p.instruction, how);
      }
    }
    std::fflush(stdout);
  }
  for (const NotProven& n : kElsewhere) std::printf("compared by %s: %08X %s\n", n.reason, n.address, n.name);
  for (const NotProven& n : kNotProven) std::printf("not proven: %08X %s %s\n", n.address, n.name, n.reason);
  std::printf("%s: %zu addresses checked on the title's own code, %u failed (%u with a difference), %zu compared by another "
              "program, %zu not proven, %u other binds of the port not of these libraries\n",
              kTitle, rows.size(), failed, different, kElsewhere.size(), kNotProven.size(), kOtherBinds);
  return failed || rows.empty() ? 1 : 0;
}

int Control() {
  std::vector<Row> rows, wrong;
  AddRows(rows);
  AddWrongAddresses(wrong);
  std::vector<Counts> accepted(kPaths.size()), declined(kPaths.size());
  uint32_t missed = 0;
  for (const Row& row : rows) {
    for (const Harm harm : {Harm::kResult, Harm::kByte}) {
      const Result r = Run(row, harm, 1500, false, accepted, declined);
      if (r.different) continue;
      ++missed;
      std::printf("MISSED: %08X %s with %s changed: 0 different\n", row.m.address, row.m.name,
                  harm == Harm::kByte ? "a byte" : "the result");
    }
  }
  for (const Row& row : wrong) {
    const Result r = Run(row, Harm::kNone, ~0u, false, accepted, declined);
    std::printf("%s: %08X %s: %llu of %llu calls different\n", r.different ? "caught" : "MISSED", row.m.address, row.m.name,
                (unsigned long long)r.different, (unsigned long long)r.calls);
    missed += !r.different;
  }
  std::printf("%s control: %zu rows changed twice, %zu wrong addresses, %u missed\n", kTitle, rows.size(), wrong.size(), missed);
  return missed || wrong.empty() ? 1 : 0;
}

}  // namespace own_code

int main(int argc, char** argv) {
  if (!own_code::MapGuest()) {
    std::printf("the guest memory or an image could not be mapped\n");
    return 2;
  }
  own_code::StartWatchdog();
  return argc > 1 && std::strcmp(argv[1], "control") == 0 ? own_code::Control() : own_code::Check();
}
