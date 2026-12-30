// Unit tests of the C runtime replacements (any360/xdk/crt.h) against their reference models (crt_reference.h):
// every accepted call must leave memory exactly as the model does, every declined call must leave it untouched, and
// a call is declined only for the reasons the header gives (so a replacement cannot pass by declining). Sizes and
// alignments exhaustively where they are small, then at random; the ranges that are not plain memory; the physical
// view's host offset.
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef small
#undef near
#undef far
#else
#include <sys/mman.h>
#endif

#include "any360/xdk/crt.h"
#include "any360/xdk/crt_reference.h"
#include "xdk_test.h"

namespace {

using any360::xdk::Memory;
using xdk_test::kStack;
using xdk_test::Pair;
namespace xdk = any360::xdk;

enum Function { kMemcpy, kCopyForward, kMemset, kMemmove };

// One call on both memories. Returns whether the replacement accepted it. `upper` is the high half of the
// destination's register (memcpy saves the whole register).
bool Call(Pair& p, Function f, uint32_t dest, uint32_t source_or_value, uint32_t size, uint32_t upper = 0) {
  bool accepted = false;
  uint64_t r3 = 0;
  switch (f) {
    case kMemcpy:
      accepted = xdk::CrtMemcpy(p.a, uint64_t(upper) << 32 | dest, source_or_value, size, kStack);
      if (accepted) xdk::reference::Memcpy(p.b, uint64_t(upper) << 32 | dest, source_or_value, size, kStack);
      break;
    case kCopyForward:
      accepted = xdk::CrtCopyForward(p.a, dest, source_or_value, size);
      if (accepted) xdk::reference::CopyForward(p.b, dest, source_or_value, size);
      break;
    case kMemset:
      accepted = xdk::CrtMemset(p.a, dest, source_or_value, size);
      if (accepted) xdk::reference::Memset(p.b, dest, source_or_value, size);
      break;
    case kMemmove:
      accepted = xdk::CrtMemmove(p.a, uint64_t(upper) << 32 | dest, source_or_value, uint64_t(~upper) << 32 | size, kStack, r3);
      if (accepted) {
        CHECK(r3 == xdk::reference::Memmove(p.b, uint64_t(upper) << 32 | dest, source_or_value, uint64_t(~upper) << 32 | size, kStack));
      }
      break;
  }
  return accepted;
}

void Predicates() {
  // Plain memory: below the GPU's registers, between them and the physical view, inside the physical view.
  CHECK(xdk::IsPlainMemory(0, 0));
  CHECK(xdk::IsPlainMemory(0x1000, 0x1000));
  CHECK(xdk::IsPlainMemory(0x7EFFFFF0, 0x10));
  CHECK(!xdk::IsPlainMemory(0x7EFFFFF0, 0x11));
  CHECK(!xdk::IsPlainMemory(0x7F000000, 1));
  CHECK(!xdk::IsPlainMemory(0x7FC80000, 4));
  CHECK(!xdk::IsPlainMemory(0x7FFFFFFF, 1));
  CHECK(!xdk::IsPlainMemory(0x7FFFFFFF, 2));
  CHECK(xdk::IsPlainMemory(0x80000000, 0x1000));
  CHECK(xdk::IsPlainMemory(0xDFFFFFF0, 0x10));
  CHECK(!xdk::IsPlainMemory(0xDFFFFFF0, 0x11));
  CHECK(xdk::IsPlainMemory(0xE0000000, 0x1000));
  CHECK(xdk::IsPlainMemory(0xFFFFFFF0, 0x10));
  CHECK(!xdk::IsPlainMemory(0xFFFFFFF0, 0x11));
  CHECK(!xdk::IsPlainMemory(0x10, 0xFFFFFFFF));
  // Forward copies that equal memmove: destination at or below the source, or past its end.
  CHECK(xdk::IsPlainForwardCopy(100, 100, 50));
  CHECK(xdk::IsPlainForwardCopy(100, 101, 50));
  CHECK(xdk::IsPlainForwardCopy(100, 200, 50));
  CHECK(xdk::IsPlainForwardCopy(150, 100, 50));
  CHECK(!xdk::IsPlainForwardCopy(149, 100, 50));
  CHECK(!xdk::IsPlainForwardCopy(101, 100, 50));
  CHECK(xdk::IsPlainForwardCopy(101, 100, 1));
  CHECK(xdk::IsPlainForwardCopy(101, 100, 0));
  // The functions' own tests are those. memmove compares its two addresses as signed: a destination from
  // 0x80000000 is "below" a source under it, and takes memcpy's side.
  CHECK(xdk::CrtMemcpyAccepts(100, 200, 50) && !xdk::CrtMemcpyAccepts(120, 100, 50) && !xdk::CrtMemcpyAccepts(0x7F000000, 100, 4));
  CHECK(xdk::CrtMemsetAccepts(100, 50) && !xdk::CrtMemsetAccepts(0x7FC80000, 4));
  CHECK(xdk::CrtMemmoveAccepts(100, 100, 50) && xdk::CrtMemmoveAccepts(0x7F000000, 0x7F000000, 4));
  CHECK(xdk::CrtMemmoveAccepts(120, 100, 50) && xdk::CrtMemmoveAccepts(100, 120, 50));
  CHECK(xdk::CrtMemmoveAccepts(0x80001000, 0x1000, 64) && xdk::CrtMemmoveAccepts(0x1000, 0x80001000, 64));
  CHECK(!xdk::CrtMemmoveAccepts(0x7F000000, 100, 4) && !xdk::CrtMemmoveAccepts(100, 0x7F000000, 4));
  CHECK(!xdk::CrtMemmoveAccepts(0x7EFFFFF0, 0x80000000, 0x20) && !xdk::CrtMemmoveAccepts(0x80000000, 0x7EFFFFF0, 0x20));
}

// memmove: every size up to 160 with the source every distance below and above the destination. All accepted; the
// stack slot is written exactly when the destination is below the source (memcpy's side), as the model does.
void Moves() {
  Pair p(41);
  for (uint32_t size = 0; size <= 160; ++size) {
    for (int32_t distance = -170; distance <= 170; ++distance) {
      const uint32_t dest = 0x8000 + (size & 15), source = uint32_t(int32_t(dest) + distance);
      CHECK(Call(p, kMemmove, dest, source, size, size & 1 ? 0x12345678u : 0));
      CHECK(p.Same(dest < source ? dest : source, (dest < source ? source : dest) + size));
    }
    CHECK(p.SameEverywhere());
  }
  // Long ones, the two ranges overlapping by a little and by most of their length.
  for (uint32_t size : {1000u, 4096u, 65537u}) {
    for (int32_t distance : {-1, 1, -7, 7, -129, 129, -int32_t(size) + 1, int32_t(size) - 1, -int32_t(size), int32_t(size)}) {
      const uint32_t dest = 0x40000, source = uint32_t(int32_t(dest) + distance);
      CHECK(Call(p, kMemmove, dest, source, size));
    }
    CHECK(p.SameEverywhere());
  }
  // Not plain memory: declined on both sides, nothing touched.
  const Memory nowhere{};
  uint64_t r3;
  for (uint32_t address : {0x7F000000u, 0x7FC80000u, 0x7EFFFFF8u}) {
    CHECK(!xdk::CrtMemmove(nowhere, address, 0x1000, 64, kStack, r3));
    CHECK(!xdk::CrtMemmove(nowhere, 0x1000, address, 64, kStack, r3));
  }
}

// Every size up to 160 at every pair of alignments, apart and overlapping from below: accepted, and as the model.
void SmallCopies(Function f) {
  Pair p(1 + f);
  for (uint32_t size = 0; size <= 160; ++size) {
    for (uint32_t dest_align = 0; dest_align < 16; ++dest_align) {
      for (uint32_t source_align = 0; source_align < 16; ++source_align) {
        const uint32_t dest = 0x1000 + dest_align, source = 0x3000 + source_align;
        CHECK(Call(p, f, dest, source, size));
        CHECK(p.Same(dest, dest + size));
      }
    }
    // The destination below the source, the two overlapping by every distance: a forward copy, as memmove.
    for (uint32_t distance = 0; distance <= 140; ++distance) {
      const uint32_t dest = 0x8000 + (size & 7), source = dest + distance;
      CHECK(Call(p, f, dest, source, size));
      CHECK(p.Same(dest, source + size));
    }
  }
  CHECK(p.SameEverywhere());
}

// The destination inside the source: declined, nothing written (the stack slot neither).
void DeclinedCopies(Function f) {
  Pair p(11 + f);
  for (uint32_t size = 2; size <= 160; ++size) {
    for (uint32_t distance = 1; distance < size; ++distance) {
      CHECK(!Call(p, f, 0x4000 + distance, 0x4000, size));
    }
  }
  CHECK(p.SameEverywhere());
  // Not plain memory: declined before anything is touched (there is no memory behind these addresses here).
  const Memory nowhere{};
  for (uint32_t address : {0x7F000000u, 0x7FC80000u, 0x7EFFFFF8u, 0xDFFFFFF8u, 0xFFFFFFF8u}) {
    if (f == kMemcpy) {
      CHECK(!xdk::CrtMemcpy(nowhere, address, 0x1000, 64, kStack));
      CHECK(!xdk::CrtMemcpy(nowhere, 0x1000, address, 64, kStack));
    } else {
      CHECK(!xdk::CrtCopyForward(nowhere, address, 0x1000, 64));
      CHECK(!xdk::CrtCopyForward(nowhere, 0x1000, address, 64));
    }
  }
}

void Fills() {
  Pair p(21);
  for (uint32_t size = 0; size <= 300; ++size) {
    for (uint32_t align = 0; align < 16; ++align) {
      const uint32_t dest = 0x2000 + align;
      // Only the low byte of the value counts.
      CHECK(Call(p, kMemset, dest, 0x12345600u | (size * 7 + align), size));
      CHECK(p.Same(dest, dest + size));
    }
  }
  CHECK(p.SameEverywhere());
  const Memory nowhere{};
  for (uint32_t address : {0x7F000000u, 0x7FC80000u, 0x7EFFFFF8u, 0xDFFFFFF8u, 0xFFFFFFF8u}) {
    CHECK(!xdk::CrtMemset(nowhere, address, 0, 64));
  }
}

// Calls at random: sizes mostly small, some up to 64 KB; a call is accepted exactly when the header says so.
void Random(uint32_t seed, uint32_t count) {
  Pair p(seed);
  std::mt19937 rng(seed * 7919u);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t kind = rng() % 8;
    const uint32_t size = kind < 3 ? rng() % 64 : kind < 5 ? rng() % 200 : kind < 7 ? rng() % 2048 : rng() % 65536;
    const uint32_t limit = kStack - 64 - size;
    const uint32_t dest = 64 + rng() % (limit - 64);
    // Half of the copies near their destination, so that overlaps of every kind come up.
    uint32_t source = 64 + rng() % (limit - 64);
    if (rng() & 1) {
      const int32_t delta = int32_t(rng() % 129) - 64;
      const int64_t near = int64_t(dest) + delta;
      if (near >= 64 && near < limit) source = uint32_t(near);
    }
    const Function f = Function(rng() % 4);
    const uint32_t second = f == kMemset ? rng() : source;
    // One call in four with a destination register whose high half is not zero.
    const bool accepted = Call(p, f, dest, second, size, rng() % 4 ? 0 : rng());
    CHECK(accepted == (f == kMemset || f == kMemmove || xdk::IsPlainForwardCopy(dest, source, size)));
    CHECK(p.Same(dest, dest + size));
    if (i % 4096 == 0) CHECK(p.SameEverywhere());
  }
  CHECK(p.SameEverywhere());
}

// memcpy saves the 64 bits of the destination's register, not the address alone: found in game (Test Drive
// Unlimited calls it with a register whose high half its own arithmetic left set), kept here.
void SavedRegister() {
  Pair p(31);
  CHECK(Call(p, kMemcpy, 0x1000, 0x2000, 13, 0xDEADBEEFu));
  const uint8_t slot[8] = {0xDE, 0xAD, 0xBE, 0xEF, 0, 0, 0x10, 0};
  CHECK(std::memcmp(&p.native[kStack - 8], slot, 8) == 0);
  CHECK(std::memcmp(&p.native[0x1000], &p.native[0x2000], 13) == 0);
  CHECK(p.SameEverywhere());
  // The address is the register's low half whatever the high half holds: still declined where it should be.
  CHECK(!Call(p, kMemcpy, 0x4004, 0x4000, 64, 1));
  CHECK(p.SameEverywhere());
}

// The physical view (guest addresses from 0xE0000000) at its host offset; the rest of memory at none.
void PhysicalView() {
  constexpr uint32_t kOffset = 0x1000, kBytes = 0x8000;
  std::vector<uint8_t> view(kBytes + kOffset), low(kBytes);
  for (uint32_t i = 0; i < kBytes; ++i) low[i] = uint8_t(i * 13 + 1);
  // One base cannot serve both buffers: each memory maps the one its test touches.
  Memory physical;
  physical.base = reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(view.data()) - 0xE0000000u);
  physical.physical_offset = kOffset;
  CHECK(physical.Host(0xE0000010u) == view.data() + kOffset + 0x10);
  CHECK(xdk::CrtMemset(physical, 0xE0000100u, 0x5A, 300));
  bool filled = true;
  for (uint32_t i = 0; i < 300; ++i) filled = filled && view[kOffset + 0x100 + i] == 0x5A;
  CHECK(filled && view[kOffset + 0x100 - 1] == 0 && view[kOffset + 0x100 + 300] == 0);
  CHECK(xdk::CrtCopyForward(physical, 0xE0001000u, 0xE0000100u, 300));
  CHECK(std::memcmp(&view[kOffset + 0x1000], &view[kOffset + 0x100], 300) == 0);
  Memory plain;
  plain.base = low.data();
  plain.physical_offset = kOffset;
  CHECK(plain.Host(0x10) == low.data() + 0x10);
  CHECK(xdk::CrtMemcpy(plain, 0x2000, 0x100, 500, 0x7000));
  CHECK(std::memcmp(&low[0x2000], &low[0x100], 500) == 0);
  const uint8_t slot[8] = {0, 0, 0, 0, 0, 0, 0x20, 0};
  CHECK(std::memcmp(&low[0x7000 - 8], slot, 8) == 0);
}

// A string of `length` bytes that are never zero (nor `avoid`), then a terminator, at `address` of both memories.
void PutString(Pair& p, uint32_t address, uint32_t length, std::mt19937& rng, uint8_t avoid = 0) {
  for (uint32_t i = 0; i <= length; ++i) {
    uint8_t byte = i == length ? 0 : uint8_t(1 + rng() % 255);
    if (i != length && byte == avoid) byte = uint8_t(avoid == 1 ? 2 : 1);
    p.native[address + i] = p.model[address + i] = byte;
  }
}

// wcslen, strchr and strncmp only read: the value each leaves in r3 against the model's, nothing written.
void StringReads() {
  Pair p(51);
  std::mt19937 rng(52);
  uint64_t r3 = 0;
  // wcslen: every length up to 300 at even and odd addresses.
  for (uint32_t length = 0; length <= 300; ++length) {
    for (uint32_t offset = 0; offset < 4; ++offset) {
      const uint32_t at = 0x1000 + offset;
      for (uint32_t i = 0; i < length; ++i) {
        const uint16_t unit = uint16_t(1 + rng() % 0xFFFF);
        p.native[at + 2 * i] = p.model[at + 2 * i] = uint8_t(unit >> 8);
        p.native[at + 2 * i + 1] = p.model[at + 2 * i + 1] = uint8_t(unit);
      }
      p.native[at + 2 * length] = p.model[at + 2 * length] = 0;
      p.native[at + 2 * length + 1] = p.model[at + 2 * length + 1] = 0;
      CHECK(xdk::CrtWcslen(p.a, at, r3) && r3 == length && r3 == xdk::reference::Wcslen(p.b, at));
    }
  }
  // strchr: a byte that is there at every position, one that is not, the terminator, values no byte equals; the
  // register's high half kept in the address found.
  for (uint32_t length = 0; length <= 200; ++length) {
    const uint32_t at = 0x4000 + (length & 7);
    PutString(p, at, length, rng, 0x41);
    const uint64_t reg = 0xABCD000000000000ull | at;
    CHECK(xdk::CrtStrchr(p.a, reg, 0x41, r3) && r3 == 0 && xdk::reference::Strchr(p.b, reg, 0x41) == 0);
    CHECK(xdk::CrtStrchr(p.a, reg, 0, r3) && r3 == reg + length && r3 == xdk::reference::Strchr(p.b, reg, 0));
    for (uint32_t character : {0x141u, 0xFFFFFF41u, 0x80000000u}) {
      CHECK(xdk::CrtStrchr(p.a, reg, character, r3) && r3 == 0 && xdk::reference::Strchr(p.b, reg, character) == 0);
    }
    for (uint32_t where = 0; where < length; where += 1 + length / 16) {
      p.native[at + where] = p.model[at + where] = 0x41;
      CHECK(xdk::CrtStrchr(p.a, reg, 0x41, r3) && r3 == reg + where && r3 == xdk::reference::Strchr(p.b, reg, 0x41));
      p.native[at + where] = p.model[at + where] = 0x42;
    }
  }
  // strncmp: equal strings, a difference at every position (both signs), every count around it, counts that are
  // not positive, strings that end before the count.
  for (uint32_t length = 0; length <= 120; ++length) {
    const uint32_t left = 0x8000 + (length & 3), right = 0xA000 + (length & 5);
    PutString(p, left, length, rng);
    std::memcpy(&p.native[right], &p.native[left], length + 1);
    std::memcpy(&p.model[right], &p.model[left], length + 1);
    for (uint32_t count : {0u, 1u, length, length + 1, length + 50, 0x80000000u, 0xFFFFFFFFu}) {
      CHECK(xdk::CrtStrncmp(p.a, left, right, count, r3) && r3 == 0 && xdk::reference::Strncmp(p.b, left, right, count) == 0);
    }
    for (uint32_t where = 0; where < length; where += 1 + length / 12) {
      const uint8_t was = p.native[right + where];
      for (uint8_t other : {uint8_t(was == 255 ? 254 : was + 1), uint8_t(was == 1 ? 2 : was - 1), uint8_t(0)}) {
        p.native[right + where] = p.model[right + where] = other;
        for (uint32_t count : {where, where + 1, length + 5}) {
          CHECK(xdk::CrtStrncmp(p.a, left, right, count, r3) && r3 == xdk::reference::Strncmp(p.b, left, right, count));
          CHECK(count <= where ? r3 == 0 : r3 == uint64_t(int64_t(was) - int64_t(other)));
        }
      }
      p.native[right + where] = p.model[right + where] = was;
    }
  }
  CHECK(p.SameEverywhere());
  // A string in the GPU's register window: declined.
  const Memory nowhere{};
  CHECK(!xdk::CrtWcslen(nowhere, 0x7FC80000, r3) && !xdk::CrtStrchr(nowhere, 0x7F000000, 0x41, r3));
  CHECK(!xdk::CrtStrncmp(nowhere, 0x7FC80000, 0x1000, 4, r3) && xdk::CrtStrncmp(nowhere, 0x7FC80000, 0x1000, 0, r3));
}

// strncpy: every source length against every count around it, apart and with the destination inside the source
// (a byte at a time from the first, as its code: the bytes it has just written are the ones it reads next).
void StringCopies() {
  Pair p(61);
  std::mt19937 rng(62);
  for (uint32_t length = 0; length <= 80; ++length) {
    for (uint32_t count : {0u, 1u, length / 2, length, length + 1, length + 2, length + 40}) {
      const uint32_t source = 0x2000 + (length & 7), dest = 0x6000 + (count & 3);
      PutString(p, source, length, rng);
      CHECK(xdk::CrtStrncpy(p.a, dest, source, count));
      xdk::reference::Strncpy(p.b, dest, source, count);
      CHECK(p.Same(dest, dest + count));
      for (int32_t distance : {-9, -1, 1, 2, 7, 33}) {
        const uint32_t inside = uint32_t(int32_t(source) + distance);
        PutString(p, source, length, rng);
        CHECK(xdk::CrtStrncpy(p.a, inside, source, count));
        xdk::reference::Strncpy(p.b, inside, source, count);
        CHECK(p.Same(source < inside ? source : inside, (source < inside ? inside : source) + count + length + 1));
      }
    }
    CHECK(p.SameEverywhere());
  }
  const Memory nowhere{};
  CHECK(!xdk::CrtStrncpy(nowhere, 0x7F000000, 0x1000, 8) && !xdk::CrtStrncpy(nowhere, 0x1000, 0x7EFFFFFC, 8));
  CHECK(xdk::CrtStrncpyAccepts(0x1000, 0x2000, 64) && !xdk::CrtStrncpyAccepts(0xDFFFFFF0, 0x2000, 64));
}

// strrchr, tolower, toupper (they only read), then wcsncpy, wcscpy and strncat against their models.
void MoreStrings() {
  Pair p(71);
  std::mt19937 rng(72);
  uint64_t r3 = 0;
  for (uint32_t length = 0; length <= 160; ++length) {
    const uint32_t at = 0x4000 + (length & 7);
    PutString(p, at, length, rng, 0x41);
    const uint64_t reg = 0x1234000000000000ull | at;
    CHECK(xdk::CrtStrrchr(p.a, reg, 0x41, r3) && r3 == 0 && xdk::reference::Strrchr(p.b, reg, 0x41) == 0);
    CHECK(xdk::CrtStrrchr(p.a, reg, 0, r3) && r3 == reg + length && r3 == xdk::reference::Strrchr(p.b, reg, 0));
    CHECK(xdk::CrtStrrchr(p.a, reg, 0x141, r3) && r3 == 0 && xdk::reference::Strrchr(p.b, reg, 0x141) == 0);
    uint32_t last = 0;
    for (uint32_t where = 0; where < length; where += 1 + length / 9) {
      p.native[at + where] = p.model[at + where] = 0x41;  // one more occurrence, further on: the last one wins
      last = where;
      CHECK(xdk::CrtStrrchr(p.a, reg, 0x41, r3) && r3 == reg + last && r3 == xdk::reference::Strrchr(p.b, reg, 0x41));
    }
  }
  for (uint64_t value = 0; value < 600; ++value) {
    for (uint64_t high : {0ull, 0xFFFFFFFF00000000ull}) {
      const uint64_t reg = high | value;
      CHECK(xdk::CrtTolower(reg) == xdk::reference::Tolower(reg) && xdk::CrtToupper(reg) == xdk::reference::Toupper(reg));
    }
    CHECK(xdk::CrtTolower(value) == (value >= 65 && value <= 90 ? value + 32 : value));
    CHECK(xdk::CrtToupper(value) == (value >= 97 && value <= 122 ? value - 32 : value));
  }
  CHECK(xdk::CrtTolower(0xFFFFFFFFull) == 0xFFFFFFFFull && xdk::CrtToupper(0x100000061ull) == 0x100000041ull);

  // A 16-bit string of `length` elements at `address`.
  const auto put_wide = [&](uint32_t address, uint32_t length) {
    for (uint32_t i = 0; i <= length; ++i) {
      const uint16_t unit = i == length ? 0 : uint16_t(1 + rng() % 0xFFFF);
      p.native[address + 2 * i] = p.model[address + 2 * i] = uint8_t(unit >> 8);
      p.native[address + 2 * i + 1] = p.model[address + 2 * i + 1] = uint8_t(unit);
    }
  };
  for (uint32_t length = 0; length <= 60; ++length) {
    const uint32_t source = 0x10000 + (length & 3);
    put_wide(source, length);
    // wcsncpy: counts around the length, apart and with the destination inside the source.
    for (uint32_t count : {0u, 1u, length / 2, length, length + 1, length + 2, length + 20}) {
      const uint32_t dest = 0x20000 + (count & 1);
      CHECK(xdk::CrtWcsncpy(p.a, dest, source, count));
      xdk::reference::Wcsncpy(p.b, dest, source, count);
      CHECK(p.Same(dest, dest + 2 * count));
      for (int32_t distance : {-6, -2, 2, 4, 30}) {
        put_wide(source, length);
        const uint32_t inside = uint32_t(int32_t(source) + distance);
        CHECK(xdk::CrtWcsncpy(p.a, inside, source, count));
        xdk::reference::Wcsncpy(p.b, inside, source, count);
      }
      put_wide(source, length);
    }
    CHECK(p.SameEverywhere());
    // wcscpy: apart; a destination that overlaps the source is declined, nothing written.
    xdk::Range write;
    CHECK(xdk::CrtWcscpyPlan(p.a, 0x30000, source, write) && write.at == 0x30000 && write.size == 2 * (length + 1));
    CHECK(xdk::CrtWcscpy(p.a, 0x30000 + (length & 1), source));
    xdk::reference::Wcscpy(p.b, 0x30000 + (length & 1), source);
    CHECK(p.Same(0x30000, 0x30000 + 2 * length + 3));
    if (length) CHECK(!xdk::CrtWcscpy(p.a, source + 2, source) && !xdk::CrtWcscpy(p.a, source - 2, source));
    CHECK(p.SameEverywhere());
  }
  // strncat: destination strings of several lengths, counts around the source's length.
  for (uint32_t source_length = 0; source_length <= 40; ++source_length) {
    for (uint32_t dest_length : {0u, 1u, 7u, 100u}) {
      for (uint32_t count : {0u, 1u, source_length, source_length + 1, source_length + 9, 0xFFFFFFFFu}) {
        const uint32_t dest = 0x50000 + (dest_length & 3), source = 0x60000 + (source_length & 5);
        PutString(p, dest, dest_length, rng);
        PutString(p, source, source_length, rng);
        xdk::Range write;
        CHECK(xdk::CrtStrncatPlan(p.a, dest, source, count, write) && write.at == dest + dest_length &&
              write.size == (source_length < count ? source_length : count) + 1);
        CHECK(xdk::CrtStrncat(p.a, dest, source, count));
        xdk::reference::Strncat(p.b, dest, source, count);
        CHECK(p.Same(dest, dest + dest_length + source_length + 2));
      }
    }
    CHECK(p.SameEverywhere());
  }
  // A source inside what would be written: declined.
  PutString(p, 0x70000, 20, rng);
  CHECK(!xdk::CrtStrncat(p.a, 0x70000, 0x70000 + 22, 50) && p.SameEverywhere());
  const Memory nowhere{};
  CHECK(!xdk::CrtStrrchr(nowhere, 0x7FC80000, 1, r3) && !xdk::CrtWcsncpy(nowhere, 0x7F000000, 0x1000, 4));
  CHECK(xdk::AreApart(100, 200, 100) && !xdk::AreApart(100, 199, 100) && xdk::AreApart(200, 100, 100) && !xdk::AreApart(5, 5, 1));
}

// wcscmp, strlen and strcmp (they only read), then mbtowc against its model.
void Comparisons() {
  Pair p(81);
  std::mt19937 rng(82);
  uint64_t r3 = 0;
  const auto put_wide = [&](uint32_t address, uint32_t length) {
    for (uint32_t i = 0; i <= length; ++i) {
      const uint16_t unit = i == length ? 0 : uint16_t(2 + rng() % 0xFFFC);  // room for one below and one above
      p.native[address + 2 * i] = p.model[address + 2 * i] = uint8_t(unit >> 8);
      p.native[address + 2 * i + 1] = p.model[address + 2 * i + 1] = uint8_t(unit);
    }
  };
  const auto set_wide = [&](uint32_t address, uint16_t unit) {
    p.native[address] = p.model[address] = uint8_t(unit >> 8);
    p.native[address + 1] = p.model[address + 1] = uint8_t(unit);
  };
  // wcscmp: equal strings; an element above, below, and the terminator at every position of the second string.
  for (uint32_t length = 0; length <= 100; ++length) {
    const uint32_t left = 0x8000 + (length & 3), right = 0xA000 + (length & 5);
    put_wide(left, length);
    std::memcpy(&p.native[right], &p.native[left], 2 * length + 2);
    std::memcpy(&p.model[right], &p.model[left], 2 * length + 2);
    CHECK(xdk::CrtWcscmp(p.a, left, right, r3) && r3 == 0 && xdk::reference::Wcscmp(p.b, left, right) == 0);
    for (uint32_t where = 0; where < length; where += 1 + length / 12) {
      const uint16_t was = uint16_t(p.native[right + 2 * where] << 8 | p.native[right + 2 * where + 1]);
      for (uint16_t other : {uint16_t(was + 1), uint16_t(was - 1), uint16_t(0), uint16_t(was ^ 0x8000), uint16_t(was ^ 0x0100)}) {
        set_wide(right + 2 * where, other);
        CHECK(xdk::CrtWcscmp(p.a, left, right, r3) && r3 == xdk::reference::Wcscmp(p.b, left, right));
        CHECK(r3 == (was < other ? ~0ull : 1ull));
        CHECK(xdk::CrtWcscmp(p.a, right, left, r3) && r3 == (other < was ? ~0ull : 1ull) && r3 == xdk::reference::Wcscmp(p.b, right, left));
      }
      set_wide(right + 2 * where, was);
    }
  }
  // strlen: every length up to 400 at every alignment.
  for (uint32_t length = 0; length <= 400; ++length) {
    const uint32_t at = 0x10000 + (length & 7);
    PutString(p, at, length, rng);
    CHECK(xdk::CrtStrlen(p.a, at, r3) && r3 == length && r3 == xdk::reference::Strlen(p.b, at));
  }
  // strcmp: equal strings, a difference at every position (both signs), a string that ends first.
  for (uint32_t length = 0; length <= 120; ++length) {
    const uint32_t left = 0x18000 + (length & 3), right = 0x1A000 + (length & 5);
    PutString(p, left, length, rng);
    std::memcpy(&p.native[right], &p.native[left], length + 1);
    std::memcpy(&p.model[right], &p.model[left], length + 1);
    CHECK(xdk::CrtStrcmp(p.a, left, right, r3) && r3 == 0 && xdk::reference::Strcmp(p.b, left, right) == 0);
    for (uint32_t where = 0; where < length; where += 1 + length / 12) {
      const uint8_t was = p.native[right + where];
      for (uint8_t other : {uint8_t(was == 255 ? 254 : was + 1), uint8_t(was == 1 ? 2 : was - 1), uint8_t(0)}) {
        p.native[right + where] = p.model[right + where] = other;
        CHECK(xdk::CrtStrcmp(p.a, left, right, r3) && r3 == xdk::reference::Strcmp(p.b, left, right));
        CHECK(r3 == uint64_t(int64_t(was) - int64_t(other)));
        CHECK(xdk::CrtStrcmp(p.a, right, left, r3) && r3 == uint64_t(int64_t(other) - int64_t(was)) &&
              r3 == xdk::reference::Strcmp(p.b, right, left));
      }
      p.native[right + where] = p.model[right + where] = was;
    }
  }
  CHECK(p.SameEverywhere());
  // mbtowc: every byte, with and without a destination, with and without a source and a count.
  for (uint32_t byte = 0; byte < 256; ++byte) {
    const uint32_t source = 0x20000 + byte, dest = 0x30000 + 3 * byte;
    p.native[source] = p.model[source] = uint8_t(byte);
    for (uint32_t to : {dest, 0u}) {
      for (uint32_t count : {1u, 5u, 0xFFFFFFFFu}) {
        xdk::Range write;
        CHECK(xdk::CrtMbtowcPlan(to, source, count, write) && write.at == to && write.size == (to ? 2u : 0u));
        CHECK(xdk::CrtMbtowc(p.a, to, source, count, r3) && r3 == (byte ? 1u : 0u) && r3 == xdk::reference::Mbtowc(p.b, to, source, count));
        if (to) CHECK(p.native[to] == 0 && p.native[to + 1] == byte);
      }
      xdk::Range write;
      CHECK(xdk::CrtMbtowcPlan(to, source, 0, write) && write.size == 0 && xdk::CrtMbtowcPlan(to, 0, 4, write) && write.size == 0);
      CHECK(xdk::CrtMbtowc(p.a, to, source, 0, r3) && r3 == 0 && xdk::reference::Mbtowc(p.b, to, source, 0) == 0);
      CHECK(xdk::CrtMbtowc(p.a, to, 0, 4, r3) && r3 == 0 && xdk::reference::Mbtowc(p.b, to, 0, 4) == 0);
    }
    CHECK(p.Same(dest, dest + 2));
  }
  CHECK(p.SameEverywhere());
  // Strings in the GPU's register window, a destination that is not plain memory: declined.
  const Memory nowhere{};
  CHECK(!xdk::CrtWcscmp(nowhere, 0x7FC80000, 0x1000, r3) && !xdk::CrtStrlen(nowhere, 0x7F000000, r3));
  CHECK(!xdk::CrtStrcmp(nowhere, 0x7FFFFFFF, 0x1000, r3) && !xdk::CrtMbtowc(nowhere, 0x1000, 0x7F000010, 1, r3));
  CHECK(!xdk::CrtMbtowc(p.a, 0x7EFFFFFF, 0x20001, 1, r3) && p.SameEverywhere());
  // How far plain reads may go from an address: to the register window, to the physical view, to the end.
  CHECK(xdk::PlainSpan(0) == 0x7F000000u && xdk::PlainSpan(0x7EFFFFFF) == 1 && xdk::PlainSpan(0x7F000000) == 0);
  CHECK(xdk::PlainSpan(0x7FFFFFFF) == 0 && xdk::PlainSpan(0x80000000) == 0x60000000u && xdk::PlainSpan(0xDFFFFFFF) == 1);
  CHECK(xdk::PlainSpan(0xE0000000) == 0x20000000u && xdk::PlainSpan(0xFFFFFFFF) == 1);
  // A string that has not ended where plain memory does: declined (here the last bytes below the register window,
  // none of them zero, on a memory whose base makes that address the arena's).
  {
    std::vector<uint8_t> edge(64, 0x41);
    Memory at_edge{};
    at_edge.base = edge.data() + 64 - 0x7F000000ull;
    CHECK(!xdk::CrtStrlen(at_edge, 0x7F000000 - 64, r3) && !xdk::CrtStrchr(at_edge, 0x7F000000 - 64, 0x42, r3));
    CHECK(!xdk::CrtStrrchr(at_edge, 0x7F000000 - 64, 0x41, r3) && !xdk::CrtStrcmp(at_edge, 0x7F000000 - 64, 0x7F000000 - 32, r3));
    CHECK(!xdk::CrtStrncmp(at_edge, 0x7F000000 - 64, 0x7F000000 - 32, 100, r3));
    CHECK(xdk::CrtStrncmp(at_edge, 0x7F000000 - 64, 0x7F000000 - 32, 32, r3) && r3 == 0);
    edge[63] = 0;
    CHECK(xdk::CrtStrlen(at_edge, 0x7F000000 - 64, r3) && r3 == 63 && xdk::CrtStrchr(at_edge, 0x7F000000 - 64, 0, r3) && r3 == 0x7EFFFFFFu);
  }
}

// _stricmp and strstr against their models and against what they must give.
void Searches() {
  Pair p(101);
  std::mt19937 rng(102);
  uint64_t r3 = 0;
  const auto put = [&](uint32_t address, const std::vector<uint8_t>& bytes) {
    for (size_t i = 0; i < bytes.size(); ++i) p.native[address + i] = p.model[address + i] = bytes[i];
    p.native[address + bytes.size()] = p.model[address + bytes.size()] = 0;
  };
  const auto lower = [](int c) { return c >= 65 && c <= 90 ? c + 32 : c; };
  // _stricmp: strings over a few bytes that fold onto each other (A a B b), the bytes next to the letters'
  // range (@ [ ` {) and two above 127, so that most pairs are equal for a while.
  const uint8_t alphabet[] = {'A', 'a', 'B', 'b', 'Z', 'z', '@', '[', '`', '{', 0x80, 0xC1, '1'};
  for (uint32_t round = 0; round < 60000; ++round) {
    std::vector<uint8_t> a(rng() % 12), b;
    for (uint8_t& c : a) c = alphabet[rng() % sizeof alphabet];
    b = a;
    if (rng() % 3) {  // the same text in another case, then perhaps a change
      for (uint8_t& c : b) c = uint8_t(rng() % 2 && c >= 'A' && c <= 'Z' ? c + 32 : rng() % 2 && c >= 'a' && c <= 'z' ? c - 32 : c);
      if (rng() % 2 && !b.empty()) b[rng() % b.size()] = alphabet[rng() % sizeof alphabet];
      if (rng() % 4 == 0) b.resize(rng() % (b.size() + 1));
      if (rng() % 4 == 0) b.push_back(alphabet[rng() % sizeof alphabet]);
    }
    const uint32_t left = 0x2000 + (round & 7), right = 0x4000 + (round & 3);
    put(left, a);
    put(right, b);
    CHECK(xdk::CrtStricmp(p.a, left, right, r3) && r3 == xdk::reference::Stricmp(p.b, left, right));
    // What it must give: the first place where the lowered bytes differ, or where the second string ends.
    size_t i = 0;
    while (i < b.size() && i < a.size() && lower(a[i]) == lower(b[i])) ++i;
    const int64_t first = i < a.size() ? a[i] : 0, second = i < b.size() ? b[i] : 0;
    CHECK(r3 == uint64_t(second == 0 ? first : int64_t(lower(int(first))) - int64_t(lower(int(second)))));
  }
  CHECK(xdk::CrtStricmp(p.a, 0x2000, 0x2000, r3) && r3 == 0);
  // strstr: strings and needles over three bytes, so that needles are found, found late, and not found.
  for (uint32_t round = 0; round < 60000; ++round) {
    std::vector<uint8_t> hay(rng() % 40), needle(rng() % 6);
    for (uint8_t& c : hay) c = uint8_t("ab\xE9"[rng() % 3]);
    for (uint8_t& c : needle) c = uint8_t("ab\xE9"[rng() % 3]);
    const uint32_t at = 0x8000 + (round & 7), wanted = 0xA000 + (round & 3);
    put(at, hay);
    put(wanted, needle);
    const uint64_t reg = 0x5A5A000000000000ull | at;
    CHECK(xdk::CrtStrstr(p.a, reg, wanted, r3) && r3 == xdk::reference::Strstr(p.b, reg, wanted));
    const auto found = std::search(hay.begin(), hay.end(), needle.begin(), needle.end());
    CHECK(r3 == (needle.empty() ? reg : found == hay.end() ? 0 : reg + uint64_t(found - hay.begin())));
  }
  // strstr over longer strings: needles cut from the string late (found), then perhaps changed a byte.
  for (uint32_t round = 0; round < 20000; ++round) {
    std::vector<uint8_t> hay(rng() % 300), needle(1 + rng() % 12);
    for (uint8_t& c : hay) c = uint8_t("aab\xE9"[rng() % 4]);
    if (hay.size() >= needle.size() && rng() % 2) {
      const size_t from = hay.size() - needle.size() - rng() % (hay.size() - needle.size() + 1) / 4;
      std::copy(hay.begin() + from, hay.begin() + from + needle.size(), needle.begin());
      if (rng() % 2) needle[rng() % needle.size()] = uint8_t("ab\xE9"[rng() % 3]);
    } else {
      for (uint8_t& c : needle) c = uint8_t("ab\xE9"[rng() % 3]);
    }
    const uint32_t at = 0x8000 + (round & 7), wanted = 0xA000 + (round & 3);
    put(at, hay);
    put(wanted, needle);
    const uint64_t reg = 0x5A5A000000000000ull | at;
    CHECK(xdk::CrtStrstr(p.a, reg, wanted, r3) && r3 == xdk::reference::Strstr(p.b, reg, wanted));
    const auto found = std::search(hay.begin(), hay.end(), needle.begin(), needle.end());
    CHECK(r3 == (found == hay.end() ? 0 : reg + uint64_t(found - hay.begin())));
  }
  CHECK(p.SameEverywhere());
  // Strings that reach the register window, or do not end before it: declined.
  const Memory nowhere{};
  CHECK(!xdk::CrtStricmp(nowhere, 0x7F000000, 0x1000, r3) && !xdk::CrtStrstr(nowhere, 0x1000, 0x7FC80000, r3));
  {
    std::vector<uint8_t> edge(64, 0x41);
    Memory at_edge{};
    at_edge.base = edge.data() + 64 - 0x7F000000ull;
    CHECK(!xdk::CrtStricmp(at_edge, 0x7F000000 - 64, 0x7F000000 - 32, r3));
    CHECK(!xdk::CrtStrstr(at_edge, 0x7F000000 - 64, 0x7F000000 - 8, r3));
    edge[63] = 0;
    CHECK(xdk::CrtStrstr(at_edge, 0x7F000000 - 64, 0x7F000000 - 4, r3) && r3 == 0x7F000000 - 64);
    CHECK(xdk::CrtStricmp(at_edge, 0x7F000000 - 8, 0x7F000000 - 8, r3) && r3 == 0);
  }
}

// The helpers on a double's bits: against their models (value and memory) and against what the host's own
// functions say of the same double.
void Doubles() {
  Pair p(111);
  std::mt19937_64 rng(112);
  const uint64_t special[] = {0, 0x8000000000000000ull, 0x7FF0000000000000ull, 0xFFF0000000000000ull, 0x7FF8000000000000ull,
                              0xFFF8000000000000ull, 0x7FF0000000000001ull, 0xFFF0000000000001ull, 0x7FF4000000000000ull,
                              0x7FF0000080000000ull, 0x7FFFFFFFFFFFFFFFull, 0x0000000000000001ull, 0x000FFFFFFFFFFFFFull,
                              0x0010000000000000ull, 0x7FEFFFFFFFFFFFFFull, 0x3FF0000000000000ull, 0xBFE0000000000000ull};
  for (uint32_t round = 0; round < 60000; ++round) {
    uint64_t bits = round < sizeof special / sizeof special[0] ? special[round] : rng();
    if (round % 7 == 3) bits |= 0x7FF0000000000000ull;        // more infinities and NaNs
    if (round % 11 == 5) bits &= 0x800FFFFFFFFFFFFFull;       // more zeros and denormals
    double d;
    std::memcpy(&d, &bits, 8);
    const uint32_t stack = kStack - 64 - (round & 7) * 8;
    uint64_t r3 = 0, out = 0;
    CHECK(xdk::CrtFinite(p.a, stack, bits, r3) && r3 == xdk::reference::Finite(p.b, stack, bits) && r3 == (std::isfinite(d) ? 1u : 0u));
    CHECK(xdk::CrtIsnan(p.a, stack, bits, r3) && r3 == xdk::reference::Isnan(p.b, stack, bits) && r3 == (std::isnan(d) ? 1u : 0u));
    CHECK(xdk::CrtSptype(p.a, stack, bits, r3) && r3 == xdk::reference::Sptype(p.b, stack, bits));
    CHECK(r3 == (std::isinf(d) ? (d > 0 ? 1u : 2u) : std::isnan(d) ? (bits & 0x0008000000000000ull ? 3u : 4u) : 0u));
    CHECK(xdk::CrtGetExp(p.a, stack, bits, r3) && r3 == xdk::reference::GetExp(p.b, stack, bits));
    if (std::isnormal(d)) CHECK(int64_t(r3) == int64_t(std::ilogb(d)) + 1);
    CHECK(p.Same(stack - 16, stack + 24));
    // _set_exp and _add_exp: exponents that keep the field in range, then any 32 bits.
    for (uint32_t r4 : {uint32_t(int32_t(rng() % 2046) - 1021), uint32_t(rng())}) {
      CHECK(xdk::CrtSetExp(p.a, stack, bits, r4, out) && out == xdk::reference::SetExp(p.b, stack, bits, r4));
      if (std::isnormal(d) && int32_t(r4) >= -1021 && int32_t(r4) <= 1024) {
        int exponent = 0;
        const double fraction = std::frexp(d, &exponent), wanted = std::ldexp(fraction, int32_t(r4));
        CHECK(std::memcmp(&out, &wanted, 8) == 0);
      }
      CHECK(p.Same(stack - 16, stack + 24));
      CHECK(xdk::CrtAddExp(p.a, stack, bits, r4, out) && out == xdk::reference::AddExp(p.b, stack, bits, r4));
      if (std::isnormal(d) && int32_t(r4) > -900 && int32_t(r4) < 900) {
        const double wanted = std::ldexp(d, int32_t(r4));
        if (std::isnormal(wanted)) CHECK(std::memcmp(&out, &wanted, 8) == 0);
      }
      CHECK(p.Same(stack - 16, stack + 24));
    }
  }
  CHECK(p.SameEverywhere());
  // A stack that is not plain memory, or with no room below it: declined, nothing written.
  const Memory nowhere{};
  uint64_t r3 = 0, out = 0;
  xdk::Range write;
  CHECK(xdk::CrtDoublePlan(0x1000, write) && write.at == 0x1010 && write.size == 8);
  CHECK(!xdk::CrtFinite(nowhere, 0x7F000008, 1, r3) && !xdk::CrtIsnan(nowhere, 8, 1, r3) && !xdk::CrtSptype(nowhere, 0x7EFFFFF0, 1, r3));
  CHECK(!xdk::CrtGetExp(nowhere, 0xDFFFFFF8, 1, r3) && !xdk::CrtSetExp(nowhere, 0x7F000010, 1, 2, out) && !xdk::CrtAddExp(nowhere, 0, 1, 2, out));
}

}  // namespace

// The functions that read strings 16 bytes at a time read nothing past the page their string ends in: strings that
// end on the last bytes before a page nothing may read, every length to 70 and at both ends of a comparison, each
// against its model; and _stricmp on long strings in mixed case (its blocks compare the lowered bytes).
void BlocksAtPageEnds() {
  constexpr uint32_t kPage = 4096, kGuest = 0x10000;
#if defined(_WIN32)
  auto* pages = static_cast<uint8_t*>(VirtualAlloc(nullptr, 2 * kPage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  DWORD old = 0;
  CHECK(pages && VirtualProtect(pages + kPage, kPage, PAGE_NOACCESS, &old));
#else
  auto* pages = static_cast<uint8_t*>(mmap(nullptr, 2 * kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
  CHECK(pages != MAP_FAILED && mprotect(pages + kPage, kPage, PROT_NONE) == 0);
#endif
  Memory m{};
  m.base = pages - kGuest;
  std::mt19937 rng(121);
  uint64_t r3 = 0;
  const auto put = [&](uint32_t at, uint32_t length, uint32_t width) {
    for (uint32_t i = 0; i < length * width; ++i) *m.Host(at + i) = uint8_t("AbcDeFghIjKlmnOp"[rng() % 16]);
    for (uint32_t i = 0; i < width; ++i) *m.Host(at + length * width + i) = 0;
  };
  for (uint32_t length = 0; length <= 300; length += length < 70 ? 1 : 7) {
    for (uint32_t width : {1u, 2u}) {
      const uint32_t end = kGuest + kPage - (length + 1) * width, start = kGuest + (length & 7);
      put(end, length, width);
      std::memcpy(m.Host(start), m.Host(end), (length + 1) * width);
      for (int flip = 0; flip < 2; ++flip) {
        if (flip && length) *m.Host(start + rng() % (length * width)) ^= 0x20;
        for (auto [left, right] : {std::pair{end, start}, std::pair{start, end}}) {
          if (width == 2) {
            CHECK(xdk::CrtWcslen(m, left, r3) && r3 == xdk::reference::Wcslen(m, left));
            CHECK(xdk::CrtWcscmp(m, left, right, r3) && r3 == xdk::reference::Wcscmp(m, left, right));
            CHECK(xdk::CrtWcsicmp(m, left, right, r3) && r3 == xdk::reference::Wcsicmp(m, left, right));
            continue;
          }
          CHECK(xdk::CrtStrlen(m, left, r3) && r3 == xdk::reference::Strlen(m, left));
          CHECK(xdk::CrtStrcmp(m, left, right, r3) && r3 == xdk::reference::Strcmp(m, left, right));
          CHECK(xdk::CrtStricmp(m, left, right, r3) && r3 == xdk::reference::Stricmp(m, left, right));
          for (uint32_t count : {length, length + 1, length + 40}) {
            CHECK(xdk::CrtStrncmp(m, left, right, count, r3) && r3 == xdk::reference::Strncmp(m, left, right, count));
          }
          for (uint32_t character : {0u, uint32_t('b'), uint32_t('Z'), 0x162u}) {
            CHECK(xdk::CrtStrchr(m, left, character, r3) && r3 == xdk::reference::Strchr(m, left, character));
            CHECK(xdk::CrtStrrchr(m, left, character, r3) && r3 == xdk::reference::Strrchr(m, left, character));
          }
          const uint32_t needle = kGuest + 0xC00, size = length ? 1 + rng() % (length < 12 ? length : 12) : 0;
          if (size) std::memcpy(m.Host(needle), m.Host(left + rng() % (length - size + 1)), size);
          if (size && rng() % 2) *m.Host(needle + rng() % size) ^= 0x20;
          *m.Host(needle + size) = 0;
          CHECK(xdk::CrtStrstr(m, left, needle, r3) && r3 == xdk::reference::Strstr(m, left, needle));
        }
      }
    }
  }
  for (uint32_t round = 0; round < 20000; ++round) {
    const uint32_t length = rng() % 100, left = kGuest + 0x100 + (round & 15), right = kGuest + 0x800 + (round & 7);
    put(left, length, 1);
    for (uint32_t i = 0; i <= length; ++i) {
      const uint8_t c = *m.Host(left + i);
      *m.Host(right + i) = uint8_t(rng() % 2 && ((c | 32) - 'a') < 26u ? c ^ 32 : c);
    }
    if (rng() % 2 && length) *m.Host(right + rng() % length) = uint8_t("@[`{1aZ"[rng() % 7]);
    if (rng() % 4 == 0) *m.Host(right + rng() % (length + 1)) = 0;
    CHECK(xdk::CrtStricmp(m, left, right, r3) && r3 == xdk::reference::Stricmp(m, left, right));
    CHECK(xdk::CrtStricmp(m, right, left, r3) && r3 == xdk::reference::Stricmp(m, right, left));
  }
#if defined(_WIN32)
  VirtualFree(pages, 0, MEM_RELEASE);
#else
  munmap(pages, 2 * kPage);
#endif
}

// floor, ceil, the unsigned 64-bit to double helper, memcpy_s, memmove_s and _wcsicmp against their models, and
// against what the host gives where the function means the same.
// strchr, strrchr and strstr at every length to 4096: each string ending on the last byte before a page that cannot
// be read, and starting at every alignment of 64 (lengths to 80 and every 61st, one alignment for the others).
void ScanSweep() {
  constexpr uint32_t kPage = 4096, kGuest = 0x10000, kPages = 4;
#if defined(_WIN32)
  auto* pages = static_cast<uint8_t*>(VirtualAlloc(nullptr, (kPages + 1) * kPage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  DWORD old = 0;
  CHECK(pages && VirtualProtect(pages + kPages * kPage, kPage, PAGE_NOACCESS, &old));
#else
  auto* pages = static_cast<uint8_t*>(
      mmap(nullptr, (kPages + 1) * kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
  CHECK(pages != MAP_FAILED && mprotect(pages + kPages * kPage, kPage, PROT_NONE) == 0);
#endif
  Memory m{};
  m.base = pages - kGuest;
  const uint32_t limit = kGuest + kPages * kPage, needle = kGuest;
  std::mt19937 rng(131);
  uint64_t r3 = 0;
  const auto check = [&](uint32_t at, uint32_t length) {
    for (uint32_t i = 0; i < length; ++i) *m.Host(at + i) = uint8_t("AbcDeFghIjKlmnOp"[rng() % 16]);
    *m.Host(at + length) = 0;
    const uint32_t present = length ? *m.Host(at + rng() % length) : 'b';
    for (uint32_t character : {0u, present, uint32_t('z'), 0x161u}) {
      CHECK(xdk::CrtStrchr(m, at, character, r3) && r3 == xdk::reference::Strchr(m, at, character));
      CHECK(xdk::CrtStrrchr(m, at, character, r3) && r3 == xdk::reference::Strrchr(m, at, character));
    }
    for (uint32_t count : {length + 1, length + 1 + uint32_t(rng() % 8), 1 + uint32_t(rng() % 40)}) {
      const uint32_t to = kGuest + 0x1100, guard = 16;
      if (count + guard > 0x1000) continue;
      std::vector<uint8_t> model(count + guard), native(count + guard);
      for (uint32_t i = 0; i < count + guard; ++i) *m.Host(to + i) = uint8_t(0xA5 ^ i);
      xdk::reference::Strncpy(m, to, at, count);
      std::memcpy(model.data(), m.Host(to), count + guard);
      for (uint32_t i = 0; i < count + guard; ++i) *m.Host(to + i) = uint8_t(0xA5 ^ i);
      CHECK(xdk::CrtStrncpy(m, to, at, count));
      std::memcpy(native.data(), m.Host(to), count + guard);
      CHECK(model == native);
    }
    for (int round = 0; round < 3; ++round) {
      uint32_t size = 1 + rng() % 12;
      if (length && size <= length) {
        const uint32_t from = round == 0 ? length - size : rng() % (length - size + 1);
        std::memcpy(m.Host(needle), m.Host(at + from), size);
        if (round == 2) *m.Host(needle + rng() % size) ^= 0x20;
      } else {
        for (uint32_t i = 0; i < size; ++i) *m.Host(needle + i) = uint8_t("AbcD"[rng() % 4]);
      }
      *m.Host(needle + size) = 0;
      CHECK(xdk::CrtStrstr(m, at, needle, r3) && r3 == xdk::reference::Strstr(m, at, needle));
    }
  };
  for (uint32_t length = 0; length <= 4096; ++length) {
    check(limit - (length + 1), length);
    if (length <= 80 || length % 61 == 0) {
      for (uint32_t align = 0; align < 64; ++align) check(kGuest + 64 + align, length);
    } else {
      check(kGuest + 64 + length % 64, length);
    }
  }
}

// strlen (the build that reads words), wcschr and wcsstr against their models: random strings over a few elements
// (so that characters and needles are found, found late and not found), 64-bit string registers, and every length
// to 2048 ending on the last element before a page that cannot be read, at every alignment of 64 for the short ones.
// Declined: a string that reaches the register window or does not end before it.
void WordsAndWide() {
  constexpr uint32_t kPage = 4096, kGuest = 0x10000, kPages = 2;
#if defined(_WIN32)
  auto* pages = static_cast<uint8_t*>(VirtualAlloc(nullptr, (kPages + 1) * kPage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  DWORD old = 0;
  CHECK(pages && VirtualProtect(pages + kPages * kPage, kPage, PAGE_NOACCESS, &old));
#else
  auto* pages = static_cast<uint8_t*>(
      mmap(nullptr, (kPages + 1) * kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
  CHECK(pages != MAP_FAILED && mprotect(pages + kPages * kPage, kPage, PROT_NONE) == 0);
#endif
  Memory m{};
  m.base = pages - kGuest;
  const uint32_t limit = kGuest + kPages * kPage, needle = kGuest;
  std::mt19937 rng(141);
  uint64_t r3 = 0;
  const auto element = [&](uint32_t alphabet) { return uint16_t((rng() % 2 ? 0x100 : 0) | ("abc"[rng() % alphabet])); };
  const auto put_wide = [&](uint32_t at, uint32_t length, uint32_t alphabet) {
    for (uint32_t i = 0; i < length; ++i) {
      const uint16_t e = element(alphabet);
      *m.Host(at + 2 * i) = uint8_t(e >> 8), *m.Host(at + 2 * i + 1) = uint8_t(e);
    }
    *m.Host(at + 2 * length) = *m.Host(at + 2 * length + 1) = 0;
  };
  const auto check = [&](uint32_t at, uint32_t length) {
    for (uint32_t i = 0; i < length; ++i) *m.Host(at + i) = uint8_t("AbcDeFghIjKlmnOp\x80\xFF"[rng() % 18]);
    *m.Host(at + length) = 0;
    CHECK(xdk::CrtStrlen(m, at, r3) && r3 == xdk::reference::StrlenWords(m, at) && r3 == length);
    for (uint32_t character : {0u, uint32_t('b'), uint32_t('z'), uint32_t(*m.Host(at + length / 2)), 0x1FFu}) {
      CHECK(xdk::CrtStrchr(m, at, character, r3) && r3 == xdk::reference::Strchr(m, at, character));
    }
    if ((at - kGuest) < 0x400 || limit - at < 2) return;
    const uint32_t wide_length = (limit - at) / 2 - 1 < length ? (limit - at) / 2 - 1 : length;
    put_wide(at, wide_length, 3);
    const uint64_t reg = (uint64_t(rng()) << 32) | at;
    const uint32_t present = wide_length ? (uint32_t(*m.Host(at + 2 * (rng() % wide_length))) << 8) : 'b';
    for (uint32_t character : {0u, 0xFFFF0000u, present | 'a', present | 'c', 0x10061u, uint32_t('z')}) {
      CHECK(xdk::CrtWcschr(m, reg, character, r3) && r3 == xdk::reference::Wcschr(m, reg, character));
    }
    for (int round = 0; round < 3; ++round) {
      const uint32_t size = 1 + rng() % 6;
      if (wide_length && size <= wide_length) {
        const uint32_t from = round == 0 ? wide_length - size : rng() % (wide_length - size + 1);
        std::memcpy(m.Host(needle), m.Host(at + 2 * from), 2 * size);
        if (round == 2) *m.Host(needle + 2 * (rng() % size) + 1) ^= 0x20;
      } else {
        for (uint32_t i = 0; i < size; ++i) *m.Host(needle + 2 * i) = 0, *m.Host(needle + 2 * i + 1) = 'a';
      }
      *m.Host(needle + 2 * size) = *m.Host(needle + 2 * size + 1) = 0;
      CHECK(xdk::CrtWcsstr(m, reg, needle, r3) && r3 == xdk::reference::Wcsstr(m, reg, needle));
    }
  };
  for (uint32_t length = 0; length <= 2048; ++length) {
    check(limit - (length + 1), length);
    check(limit - 2 * (length + 1), length);
    if (length <= 80 || length % 61 == 0) {
      for (uint32_t align = 0; align < 64; ++align) check(kGuest + 0x400 + align, length);
    }
  }
  // Random strings over two or three elements, short needles, the empty string and the empty needle.
  for (uint32_t round = 0; round < 100000; ++round) {
    const uint32_t at = kGuest + 0x400 + (round & 63), length = rng() % 40, alphabet = 2 + rng() % 2;
    put_wide(at, length, alphabet);
    const uint32_t size = rng() % 5;
    put_wide(needle, size, alphabet);
    const uint64_t reg = (uint64_t(rng()) << 32) | at;
    CHECK(xdk::CrtWcsstr(m, reg, needle, r3) && r3 == xdk::reference::Wcsstr(m, reg, needle));
    const uint32_t high = uint32_t(rng()) & 0xFFFF0000u;
    const uint32_t character = rng() % 8 == 0 ? high : high | element(alphabet);
    CHECK(xdk::CrtWcschr(m, reg, character, r3) && r3 == xdk::reference::Wcschr(m, reg, character));
  }
  // Long strings over two or three elements at any address, across the page between the two pages, needles taken
  // from them (one element changed in some): every block and line a match can start in, and the page's last line.
  for (uint32_t round = 0; round < 20000; ++round) {
    const uint32_t at = kGuest + kPage - 1 - rng() % 700, length = rng() % 600, alphabet = 2 + rng() % 2;
    put_wide(at, length, alphabet);
    const uint32_t size = 1 + rng() % 4;
    if (size <= length && rng() % 4) {
      std::memcpy(m.Host(needle), m.Host(at + 2 * (rng() % (length - size + 1))), 2 * size);
      if (rng() % 3 == 0) *m.Host(needle + 2 * (rng() % size) + 1) ^= 1;
      *m.Host(needle + 2 * size) = *m.Host(needle + 2 * size + 1) = 0;
    } else {
      put_wide(needle, size, alphabet);
    }
    const uint64_t reg = (uint64_t(rng()) << 32) | at;
    CHECK(xdk::CrtWcsstr(m, reg, needle, r3) && r3 == xdk::reference::Wcsstr(m, reg, needle));
    const uint32_t character = element(alphabet + 1);
    CHECK(xdk::CrtWcschr(m, reg, character, r3) && r3 == xdk::reference::Wcschr(m, reg, character));
  }
  // A needle whose first element is the last one before the page that cannot be read (its second element, which the
  // function reads only where the first is found, past it), not in the string: neither side reads past the needle's
  // first element.
  for (const uint32_t at_needle : {limit - 2, limit - 3}) {
    for (uint32_t length : {0u, 1u, 7u, 8u, 15u, 16u, 31u, 33u, 64u, 200u, 1000u}) {
      for (uint32_t align = 0; align < 64; align += 2) {
        const uint32_t at = kGuest + 0x400 + align;
        put_wide(at, length, 3);
        *m.Host(at_needle) = 0x01, *m.Host(at_needle + 1) = 'z';
        const uint64_t reg = (uint64_t(rng()) << 32) | at;
        CHECK(xdk::CrtWcsstr(m, reg, at_needle, r3) && r3 == 0 && xdk::reference::Wcsstr(m, reg, at_needle) == 0);
      }
    }
  }
  // Declined: no terminator before the register window, a string or needle in it.
  {
    std::vector<uint8_t> edge(64, 0x41);
    Memory at_edge{};
    at_edge.base = edge.data() + 64 - 0x7F000000ull;
    CHECK(!xdk::CrtStrlen(at_edge, 0x7F000000 - 16, r3));
    CHECK(!xdk::CrtWcschr(at_edge, 0x7F000000 - 16, 'b', r3) && !xdk::CrtWcsstr(at_edge, 0x7F000000 - 64, 0x7F000000 - 16, r3));
    edge[0] = edge[1] = 0;
    CHECK(xdk::CrtWcsstr(at_edge, 0x7F000000 - 16, 0x7F000000 - 64, r3) && r3 == 0x7F000000 - 16);
    CHECK(!xdk::CrtWcsstr(at_edge, 0x7F000000 - 64 + 2, 0x7F000000 - 16, r3));
    edge[62] = edge[63] = 0;
    CHECK(xdk::CrtWcschr(at_edge, 0x7F000000 - 16, 'b', r3) && r3 == 0);
    CHECK(xdk::CrtStrlen(at_edge, 0x7F000000 - 16, r3) && r3 == 14);
  }
  const Memory nowhere{};
  CHECK(!xdk::CrtStrlen(nowhere, 0x7F000000, r3) && !xdk::CrtWcschr(nowhere, 0x7FC80000, 'a', r3) &&
        !xdk::CrtWcsstr(nowhere, 0x1000, 0x7F000000, r3));
  put_wide(needle, 2, 2);
  CHECK(!xdk::CrtWcsstr(m, 0x7F000000, needle, r3));
  *m.Host(needle) = *m.Host(needle + 1) = 0;
  CHECK(xdk::CrtWcsstr(m, 0x7F000000, needle, r3) && r3 == 0x7F000000);
#if defined(_WIN32)
  VirtualFree(pages, 0, MEM_RELEASE);
#else
  munmap(pages, 2 * kPage);
#endif
}

void UnnamedFirst() {
  std::mt19937_64 rng(131);
  const auto bits = [](double d) { return std::bit_cast<uint64_t>(d); };
  std::vector<uint64_t> doubles;
  for (double d : {0.0, -0.0, 0.5, -0.5, 1.0, -1.0, 1.5, -1.5, 2.5, -2.5, 0.9999999999999999, -0.9999999999999999,
                   4503599627370495.5, -4503599627370495.5, 4503599627370496.0, -4503599627370496.0, 1e18, -1e18,
                   1e18 + 4096, -1e18 - 4096, 9.2e18, -9.2e18, 9.3e18, -9.3e18, 5e-324, -5e-324, HUGE_VAL, -HUGE_VAL})
    doubles.push_back(bits(d));
  doubles.push_back(0x7FF8000000000000ull);
  doubles.push_back(0xFFF8000000000001ull);
  doubles.push_back(0x7FF0000000000001ull);
  for (int i = 0; i < 200000; ++i) {
    const uint64_t exponent = 1023 - 60 + rng() % 130;
    doubles.push_back((rng() & 0x800FFFFFFFFFFFFFull) | exponent << 52);
    doubles.push_back(rng());
  }
  for (uint64_t b : doubles) {
    const uint64_t down = xdk::CrtFloor(b), up = xdk::CrtCeil(b);
    CHECK(down == xdk::reference::Floor(b) && up == xdk::reference::Ceil(b));
    CHECK(xdk::detail::RoundBySse41(b, false) == down && xdk::detail::RoundBySse41(b, true) == up);
    CHECK(xdk::detail::RoundThroughInteger(b, false) == down && xdk::detail::RoundThroughInteger(b, true) == up);
    const double x = std::bit_cast<double>(b);
    if (std::isfinite(x) && std::fabs(x) <= 1e18 && x != 0) {
      CHECK(down == bits(std::floor(x)));
      CHECK(up == (x > -1 && x < 0 ? bits(0.0) : bits(std::ceil(x))));
    } else {
      CHECK(down == b && up == b);
    }
  }
  // The unsigned 64-bit helper: exact below 2^53, the low bits dropped above; the bits at r1 - 8.
  Pair p(132);
  std::vector<uint64_t> values = {0, 1, 2, 3, (1ull << 53) - 1, 1ull << 53, (1ull << 53) + 1, ~0ull, 1ull << 63};
  for (int i = 0; i < 200000; ++i) values.push_back(rng() >> (rng() % 64));
  for (uint64_t v : values) {
    uint64_t f1 = 0;
    CHECK(xdk::CrtUint64ToDouble(p.a, kStack, v, f1) && f1 == xdk::reference::Uint64ToDouble(p.b, kStack, v));
    if (v < (1ull << 53)) CHECK(f1 == bits(double(v)));
    if (v) CHECK(std::bit_cast<double>(f1) <= double(v) &&
                 std::bit_cast<double>(f1) >= std::nextafter(std::nextafter(double(v), 0.0), 0.0));
  }
  CHECK(p.Same(kStack - 16, kStack));
  uint64_t unused = 0;
  CHECK(!xdk::CrtUint64ToDouble(p.a, 4, 1, unused) && !xdk::CrtUint64ToDouble(p.a, 0x7F000004, 1, unused));
  // memcpy_s and memmove_s: ranges apart and overlapping, sizes below, at and above the count, null pointers.
  for (uint32_t round = 0; round < 40000; ++round) {
    const uint32_t count = rng() % 3 ? rng() % 200 : 0, dest = rng() % 8 ? 0x20000 + rng() % 512 : 0;
    const uint32_t source = rng() % 8 ? 0x20000 + rng() % 512 : 0;
    const uint32_t size = rng() % 4 ? count + rng() % 8 : (count ? rng() % count : 0);
    const uint64_t dest_register = uint64_t(rng() % 2 ? 0x89ABCDEFu : 0) << 32 | dest;
    const bool move = rng() % 2;
    uint64_t r3 = 5;
    const bool taken = move ? xdk::CrtMemmoveS(p.a, dest_register, size, source, count, kStack, r3)
                            : xdk::CrtMemcpyS(p.a, dest_register, size, source, count, kStack, r3);
    const bool valid = !count || (dest && source && size >= count &&
                                  (move ? xdk::CrtMemmoveAccepts(dest, source, count)
                                        : xdk::CrtMemcpyAccepts(dest, source, count)));
    CHECK(taken == valid);
    if (taken) {
      const uint64_t model = move ? xdk::reference::MemmoveS(p.b, dest_register, size, source, count, kStack)
                                  : xdk::reference::MemcpyS(p.b, dest_register, size, source, count, kStack);
      CHECK(r3 == model);
    } else {
      CHECK(r3 == 5);
    }
    if (round % 1000 == 0) CHECK(p.SameEverywhere());
  }
  CHECK(p.SameEverywhere());
  // _wcsicmp: strings over a few elements that fold onto each other, their neighbours and elements above 255.
  const uint16_t alphabet[] = {'A', 'a', 'Z', 'z', '@', '[', '`', '{', 0x141, 0x161, 0xC0, 0xE0, '1', 0x4141};
  const auto put = [&](uint32_t at, const std::vector<uint16_t>& e) {
    for (size_t i = 0; i <= e.size(); ++i) {
      const uint16_t c = i < e.size() ? e[i] : 0;
      p.native[at + 2 * i] = p.model[at + 2 * i] = uint8_t(c >> 8);
      p.native[at + 2 * i + 1] = p.model[at + 2 * i + 1] = uint8_t(c);
    }
  };
  for (uint32_t round = 0; round < 60000; ++round) {
    const bool long_run = round % 3 == 0;
    std::vector<uint16_t> a(long_run ? rng() % 700 : rng() % 80), b;
    for (uint16_t& c : a) c = alphabet[rng() % std::size(alphabet)];
    b = a;
    if (long_run) {
      if (!b.empty() && rng() % 2) {
        uint16_t& c = b[rng() % b.size()];
        if (((c | 32) - 'a') < 26u) c ^= 32;
      }
    } else {
      for (uint16_t& c : b) {
        if (rng() % 2 && ((c | 32) - 'a') < 26u) c ^= 32;
      }
    }
    if (rng() % 2 && !b.empty()) b[rng() % b.size()] = alphabet[rng() % std::size(alphabet)];
    if (rng() % 4 == 0) b.resize(rng() % (b.size() + 1));
    const uint32_t left = 0x30000 + 2 * (round & 7), right = 0x31000 + 2 * (round & 3);
    put(left, a);
    put(right, b);
    uint64_t r3 = 0;
    CHECK(xdk::CrtWcsicmp(p.a, left, right, r3) && r3 == xdk::reference::Wcsicmp(p.b, left, right));
    CHECK(xdk::CrtWcsicmp(p.a, right, left, r3) && r3 == xdk::reference::Wcsicmp(p.b, right, left));
  }
  // Strings longer than a page: every block path crosses a 4 KB boundary of the host's memory, with the difference
  // (or none) before it, on it or after it.
  for (uint32_t round = 0; round < 3000; ++round) {
    std::vector<uint16_t> a(2050 + rng() % 300), b;
    for (uint16_t& c : a) c = alphabet[rng() % 4];
    b = a;
    const uint32_t kind = rng() % 4, at = rng() % uint32_t(a.size());
    if (kind == 1) b[at] ^= 32;
    if (kind == 2) b[at] = alphabet[4 + rng() % (std::size(alphabet) - 4)];
    if (kind == 3) b.resize(at);
    const uint32_t left = 0x40000 + rng() % 4096, right = 0x48000 + rng() % 4096;
    put(left, a);
    put(right, b);
    uint64_t r3 = 0;
    CHECK(xdk::CrtWcsicmp(p.a, left, right, r3) && r3 == xdk::reference::Wcsicmp(p.b, left, right));
    CHECK(xdk::CrtWcsicmp(p.a, right, left, r3) && r3 == xdk::reference::Wcsicmp(p.b, right, left));
  }
  uint64_t r3 = 7;
  CHECK(!xdk::CrtWcsicmp(p.a, 0, 0x30000, r3) && !xdk::CrtWcsicmp(p.a, 0x30000, 0, r3) && r3 == 7);
  const Memory nowhere{};
  CHECK(!xdk::CrtWcsicmp(nowhere, 0x7F000000, 0x1000, r3));
  CHECK(p.SameEverywhere());
}

// The C runtime's class table of the "C" locale (the CRT's bits: upper 1, lower 2, digit 4, space 8, punctuation
// 0x10, control 0x20, blank 0x40, hex 0x80, alpha 0x100), 256 big-endian words.
std::vector<uint8_t> CLocaleClasses() {
  std::vector<uint8_t> t(512);
  for (uint32_t c = 0; c < 256; ++c) {
    uint32_t k = 0;
    if (c < 0x20 || c == 0x7F) k |= 0x20;
    if ((c >= 9 && c <= 13) || c == ' ') k |= 8;
    if (c == 9 || c == ' ') k |= 0x40;
    if (c >= '0' && c <= '9') k |= 0x84;
    if (c >= 'A' && c <= 'Z') k |= 0x101 | (c <= 'F' ? 0x80 : 0);
    if (c >= 'a' && c <= 'z') k |= 0x102 | (c <= 'f' ? 0x80 : 0);
    if (c > ' ' && c < 0x7F && !(k & 0x184)) k |= 0x10;
    t[2 * c] = uint8_t(k >> 8), t[2 * c + 1] = uint8_t(k);
  }
  return t;
}

// The character classes and the strtol core: the "C" locale's table and random tables, every index of the table
// and indexes far out (EOF, c above 255, a negative int), strings of spaces, signs, prefixes, digits and letters in
// every base, values at the edges of the ranges, the end pointer apart, null, inside the string and inside the
// function's frame; locales of multibyte characters; null strings and bad bases and flags. Every call taken leaves
// what the model leaves (r3 and the end pointer); every call declined leaves memory untouched and is one the header
// gives a reason for.
void Parsers() {
  std::mt19937_64 rng(141);
  Pair p(142);
  constexpr uint32_t kTable = 0x40000, kInfo = 0x41000, kPointer = 0x42000, kEnd = 0x43000, kString = 0x50000;
  const auto put32 = [&](uint32_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) p.native[at + i] = p.model[at + i] = uint8_t(v >> (24 - 8 * i));
  };
  uint32_t table_at = kTable;
  const auto put_table = [&](const std::vector<uint8_t>& t) {
    std::memcpy(&p.native[table_at], t.data(), 512);
    std::memcpy(&p.model[table_at], t.data(), 512);
  };
  // The table moved to `to` (its bytes copied, its old place filled with other classes), the locale's info pointing
  // there.
  const auto move_table = [&](uint32_t to) {
    std::memmove(&p.native[to], &p.native[table_at], 512);
    std::memmove(&p.model[to], &p.model[table_at], 512);
    for (uint32_t i = 0; i < 512; ++i) p.native[table_at + i] = p.model[table_at + i] = uint8_t(p.native[to + i] ^ 0x0C);
    table_at = to;
    put32(kInfo + 200, to);
  };
  put32(kPointer, kInfo);
  put32(kInfo + 172, 1);
  put32(kInfo + 200, kTable);
  const std::vector<uint8_t> c_locale = CLocaleClasses();
  put_table(c_locale);
  // Classes: the static locale's table at +200.
  for (uint32_t mask : {2u, 4u, 8u, 0x80u, 0x103u, 0x107u, 0x10u, 0xFFFFu}) {
    const xdk::CrtCtypeBuild build{kInfo, mask};
    for (uint32_t c = 0; c < 256; ++c) {
      uint64_t r3 = 0;
      CHECK(xdk::CrtCtype(p.a, build, c, r3) && r3 == xdk::reference::Ctype(p.b, kInfo, mask, c));
      CHECK(r3 == ((uint32_t(c_locale[2 * c]) << 8 | c_locale[2 * c + 1]) & mask));
    }
    for (uint64_t c : {0xFFFFFFFFull, 0xFFFFFFFFFFFFFFFFull, 256ull, 0x1000ull, 0x1200000100ull, 0x7FFFull}) {
      uint64_t r3 = 0;
      CHECK(xdk::CrtCtype(p.a, build, c, r3) && r3 == xdk::reference::Ctype(p.b, kInfo, mask, c));
    }
    uint64_t r3 = 9;
    CHECK(!xdk::CrtCtype(p.a, {0x7F000000u - 200, mask}, 1, r3) && r3 == 9);
  }
  if (true) {
    uint64_t r3 = 0;
    CHECK(!xdk::CrtCtype(p.a, {kInfo, 4}, uint32_t(0x7F000000u - kTable) / 2, r3));
  }
  for (const bool wide : {false, true}) {
  // strtol: what the model says of a call, on a copy of the model's memory.
  const auto model_of = [&](uint32_t string, uint32_t end, uint32_t base, uint32_t flags) {
    std::vector<uint8_t> saved(p.model.begin() + (end ? end : 0), p.model.begin() + (end ? end + 4 : 0));
    const xdk::reference::StrtolResult r = (wide ? xdk::reference::Strtoi64 : xdk::reference::Strtol)(p.b, kPointer, string, end, base, flags);
    return std::make_pair(r, saved);
  };
  const auto run = [&](uint32_t string, uint32_t end, uint32_t base, uint32_t flags, uint32_t stack, bool aliased) {
    uint64_t r3 = 0x5555;
    const bool taken = (wide ? xdk::CrtStrtoi64 : xdk::CrtStrtol)(p.a, kPointer, string, end, base, flags, stack, r3);
    const bool sane = string && flags <= 1 && (base == 0 || (int32_t(base) >= 2 && int32_t(base) <= 36));
    if (taken) {
      const auto [r, saved] = model_of(string, end, base, flags);
      CHECK(r.path == xdk::reference::StrtolResult::kDone && r3 == r.r3);
      CHECK(p.SameEverywhere());
      return std::make_pair(true, r3);
    }
    CHECK(r3 == 0x5555);
    CHECK(p.SameEverywhere());
    if (sane) {
      const auto [r, saved] = model_of(string, end, base, flags);
      CHECK(r.path != xdk::reference::StrtolResult::kDone || aliased);
      if (end) std::memcpy(&p.model[end], &p.native[end], 4);
    }
    return std::make_pair(false, r3);
  };
  const auto write_string = [&](uint32_t at, const std::string& text) {
    std::memcpy(&p.native[at], text.data(), text.size() + 1);
    std::memcpy(&p.model[at], text.data(), text.size() + 1);
  };
  const char* fixed[] = {"0", "1", "-1", "+1", "  42", "\t\n\v\f\r 42z", "2147483647", "2147483648", "-2147483648",
                         "-2147483649", "4294967295", "4294967296", "-4294967295", "0x", "0X1F", "0x1g", "0xg", "  -0x7fffffff",
                         "0x80000000", "077", "08", "z", "Z", "zz", "-", "+", " ", "", "+-1", "--1", "00000000000000000001",
                         "99999999999999999999", "1z", "0b101", "\xB2", "\x80\x31", "1\xFF", "0x0x1", "  +0xFFFFFFFF",
                         "  -0xFFFFFFFF", "12345678901234567890", "000000000000000000000000000000000000000000000000000007", "9223372036854775807",
                         "9223372036854775808", "-9223372036854775808", "-9223372036854775809", "18446744073709551615",
                         "18446744073709551616", "0x7FFFFFFFFFFFFFFF", "-0x8000000000000000", "0xFFFFFFFFFFFFFFFF"};
  for (const char* text : fixed) {
    write_string(kString, text);
    for (uint32_t base : {0u, 2u, 8u, 10u, 16u, 36u, 1u, 37u, 0xFFFFFFFFu}) {
      for (uint32_t flags : {0u, 1u, 2u}) {
        for (uint32_t end : {0u, kEnd}) {
          const auto [taken, r3] = run(kString, end, base, flags, kStack, false);
          if (taken && base == 10 && flags == 0) {
            const long long host = std::strtoll(text, nullptr, 10);
            CHECK(int64_t(r3) == host);
          }
          if (taken && wide && flags == 1 && !std::strchr(text, '-')) CHECK(r3 == std::strtoull(text, nullptr, int(base)));
          if (taken && base == 16 && flags == 1) {
            const unsigned long long host = std::strtoull(text, nullptr, 16);
            if (!wide && !std::strchr(text, '-')) CHECK(r3 == host);
          }
        }
      }
    }
  }
  // Random strings over the characters the scan looks at, random tables.
  const char alphabet[] = " \t\n+-0123456789abcdefxyzABCDEFXYZ\x80\xB0\xFF.";
  for (uint32_t round = 0; round < 300000; ++round) {
    if (round % 50000 == 25000) {
      std::vector<uint8_t> t(512);
      for (uint8_t& b : t) b = uint8_t(rng());
      put_table(t);
    } else if (round % 50000 == 0) {
      put_table(c_locale);
    }
    if (round % 997 == 500) move_table(table_at == kTable ? kTable + 0x800 : kTable);
    std::string text;
    const uint32_t length = rng() % 24;
    for (uint32_t i = 0; i < length; ++i) text += alphabet[rng() % (sizeof(alphabet) - 1)];
    if (rng() % 4 == 0) text = std::string(rng() % 4, ' ') + (rng() % 2 ? "-" : "") + std::to_string(rng() >> (rng() % 64));
    const uint32_t at = kString + uint32_t(rng() % 64);
    write_string(at, text);
    const uint32_t base = rng() % 8 ? (rng() % 3 ? (rng() % 2 ? 0 : 10) : rng() % 37) : uint32_t(rng());
    const uint32_t flags = rng() % 10 ? uint32_t(rng() % 2) : uint32_t(rng());
    uint32_t end = rng() % 3 ? kEnd + uint32_t(rng() % 8) : 0;
    bool aliased = false;
    if (rng() % 20 == 0) {
      end = at + uint32_t(rng() % (text.size() + 4));
      aliased = true;
    }
    const uint32_t stack = rng() % 20 ? kStack : at + uint32_t(rng() % 200);
    aliased = aliased || stack != kStack;
    run(rng() % 50 ? at : 0, end, base, flags, stack, aliased);
  }
  move_table(kTable);
  put_table(c_locale);
  // A locale of multibyte characters, a locale pointer, a table, a string, an end pointer that is not plain memory.
  write_string(kString, "123");
  put32(kInfo + 172, 2);
  run(kString, kEnd, 10, 0, kStack, false);
  put32(kInfo + 172, 1);
  uint64_t r3 = 0;
  CHECK(!xdk::CrtStrtol(p.a, 0x7F000000, kString, kEnd, 10, 0, kStack, r3));
  CHECK(!xdk::CrtStrtol(p.a, kPointer, 0x7F000000, kEnd, 10, 0, kStack, r3));
  CHECK(!xdk::CrtStrtol(p.a, kPointer, kString, 0x7EFFFFFE, 10, 0, kStack, r3));
  CHECK(!xdk::CrtStrtol(p.a, kPointer, kString, kEnd, 10, 0, 100, r3));
  put32(kInfo + 200, 0x7EFFFF00);
  CHECK(!xdk::CrtStrtol(p.a, kPointer, kString, kEnd, 10, 0, kStack, r3));
  put32(kInfo + 200, kTable);
  }
  CHECK(p.SameEverywhere());
}

// The register save's frame: for each first register, r`first`-r31 as big-endian doublewords from
// r1 - 8 * (33 - first) and lr as a big-endian word at r1 - 8, nothing else written.
void GprSave() {
  std::mt19937_64 rng(151);
  for (uint32_t first = 22; first < 32; ++first) {
    for (uint32_t round = 0; round < 64; ++round) {
      Pair p(uint32_t(152 + round));
      uint64_t gpr[10];
      for (uint64_t& g : gpr) g = rng();
      const uint32_t lr = uint32_t(rng());
      const uint32_t r1 = 0x20000 + 8 * uint32_t(rng() % 512) + (round & 7);
      xdk::detail::StoreGprSave(p.a, r1, gpr, first, lr);
      for (uint32_t n = first; n < 32; ++n) {
        for (uint32_t i = 0; i < 8; ++i) p.model[r1 - 8 * (33 - n) + i] = uint8_t(gpr[n - 22] >> (56 - 8 * i));
      }
      for (uint32_t i = 0; i < 4; ++i) p.model[r1 - 8 + i] = uint8_t(lr >> (24 - 8 * i));
      CHECK(p.SameEverywhere());
    }
  }
}

// Runs `call` and says whether it touched a page nothing may touch (elsewhere than on Windows the test stops there).
template <class Call>
[[gnu::noinline]] void Run(Call& call) { call(); }
template <class Call>
bool Faults(Call call) {
#if defined(_WIN32)
  __try {
    Run(call);
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    return true;
  }
#else
  Run(call);
#endif
  return false;
}

// A call whose string starts in the GPU's register window, or runs into it, is declined before a byte of the window
// is touched: the window here is pages nothing may touch, below it one page of memory.
void RegisterWindowUntouched() {
  constexpr uint32_t kWindow = 0x7F000000, kPage = 4096, kLow = 0x10000, kLowBytes = 0x10000;
  constexpr size_t kSize = 0x80000000u;
#if defined(_WIN32)
  auto* pages = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_RESERVE, PAGE_NOACCESS));
  CHECK(pages && VirtualAlloc(pages + kLow, kLowBytes, MEM_COMMIT, PAGE_READWRITE) &&
        VirtualAlloc(pages + kWindow - kPage, kPage, MEM_COMMIT, PAGE_READWRITE));
#else
  auto* pages = static_cast<uint8_t*>(
      mmap(nullptr, kSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
  CHECK(pages != MAP_FAILED && mprotect(pages + kLow, kLowBytes, PROT_READ | PROT_WRITE) == 0 &&
        mprotect(pages + kWindow - kPage, kPage, PROT_READ | PROT_WRITE) == 0);
#endif
  Memory m{};
  m.base = pages;
  uint8_t* const below = pages + kWindow - kPage;
  uint8_t* const low = pages + kLow;
  CHECK(Faults([&] { *static_cast<volatile uint8_t*>(pages + kWindow); }));
  // In low memory: a long string of 'A' at kText, an empty one at kEmpty, room at kRoom, the C locale at kPointer.
  constexpr uint32_t kText = kLow + 0x100, kEmpty = kLow + 0x1000, kRoom = kLow + 0x2000, kPointer = kLow + 0x4000;
  constexpr uint32_t kInfo = kLow + 0x4100, kTable = kLow + 0x5000, kOwnStack = kLow + 0x8000;
  std::memset(low + 0x100, 'A', 1000);
  const auto put32 = [&](uint32_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) pages[at + i] = uint8_t(v >> (24 - 8 * i));
  };
  put32(kPointer, kInfo), put32(kInfo + 172, 1), put32(kInfo + 200, kTable);
  std::memcpy(pages + kTable, CLocaleClasses().data(), 512);

  std::vector<uint8_t> low_before, below_before;
  const auto keep = [&] { low_before.assign(low, low + kLowBytes), below_before.assign(below, below + kPage); };
  const auto kept = [&] {
    return !std::memcmp(low, low_before.data(), kLowBytes) && !std::memcmp(below, below_before.data(), kPage);
  };
  uint32_t at = 0;
  const char* name = "";
  const auto declined = [&](const char* called, auto call) {
    name = called;
    keep();
    bool taken = true;
    const bool touched = Faults([&] { taken = call(); });
    CHECK(!touched && !taken && kept());
    if (touched || taken) std::printf("  %s at %08X: %s\n", name, at, touched ? "touched the window" : "taken");
  };
  const auto refused = [&](uint32_t string, uint8_t fill) {
    at = string;
    uint64_t r3 = 0;
    if (fill == '1') {
      declined("strtol", [&] { return xdk::CrtStrtol(m, kPointer, string, 0, 2, 1, kOwnStack, r3); });
      declined("strtoi64", [&] { return xdk::CrtStrtoi64(m, kPointer, string, 0, 0, 0, kOwnStack, r3); });
      return;
    }
    declined("strncat, destination", [&] { return xdk::CrtStrncat(m, string, kText, 5); });
    declined("strncat, destination and nothing to add", [&] { return xdk::CrtStrncat(m, string, kEmpty, 5); });
    declined("strncat, destination and a count of 0", [&] { return xdk::CrtStrncat(m, string, kText, 0); });
    declined("strncat, source", [&] { return xdk::CrtStrncat(m, kEmpty, string, 0xFFFFFFFF); });
    declined("strncat, source after a long destination", [&] { return xdk::CrtStrncat(m, kText, string, 5000); });
    declined("strncat, both", [&] { return xdk::CrtStrncat(m, string, string, 5000); });
    declined("strlen", [&] { return xdk::CrtStrlen(m, string, r3); });
    declined("strchr", [&] { return xdk::CrtStrchr(m, string, 'B', r3); });
    declined("strrchr", [&] { return xdk::CrtStrrchr(m, string, 'A', r3); });
    declined("strcmp, left", [&] { return xdk::CrtStrcmp(m, string, kText, r3); });
    declined("strcmp, right", [&] { return xdk::CrtStrcmp(m, kText, string, r3); });
    declined("strncmp, left", [&] { return xdk::CrtStrncmp(m, string, kText, 5000, r3); });
    declined("strncmp, right", [&] { return xdk::CrtStrncmp(m, kText, string, 5000, r3); });
    declined("_stricmp, left", [&] { return xdk::CrtStricmp(m, string, kText, r3); });
    declined("_stricmp, right", [&] { return xdk::CrtStricmp(m, kText, string, r3); });
    declined("strstr, string", [&] { return xdk::CrtStrstr(m, string, kText, r3); });
    declined("strstr, needle", [&] { return xdk::CrtStrstr(m, kText, string, r3); });
    declined("strncpy, destination", [&] { return xdk::CrtStrncpy(m, string, kText, 5000); });
    declined("strncpy, source", [&] { return xdk::CrtStrncpy(m, kRoom, string, 5000); });
    declined("wcslen", [&] { return xdk::CrtWcslen(m, string, r3); });
    declined("wcschr", [&] { return xdk::CrtWcschr(m, string, 'B', r3); });
    declined("wcscmp, left", [&] { return xdk::CrtWcscmp(m, string, kText, r3); });
    declined("wcscmp, right", [&] { return xdk::CrtWcscmp(m, kText, string, r3); });
    declined("_wcsicmp, left", [&] { return xdk::CrtWcsicmp(m, string, kText, r3); });
    declined("_wcsicmp, right", [&] { return xdk::CrtWcsicmp(m, kText, string, r3); });
    declined("wcsstr, string", [&] { return xdk::CrtWcsstr(m, string, kText, r3); });
    declined("wcsstr, needle", [&] { return xdk::CrtWcsstr(m, kText, string, r3); });
    declined("wcscpy, source", [&] { return xdk::CrtWcscpy(m, kRoom, string); });
    declined("wcscpy, destination", [&] { return xdk::CrtWcscpy(m, string, kText); });
    declined("wcsncpy, source", [&] { return xdk::CrtWcsncpy(m, kRoom, string, 5000); });
    declined("wcsncpy, destination", [&] { return xdk::CrtWcsncpy(m, string, kText, 5000); });
  };
  for (uint32_t length = 0; length <= 300; length += length < 140 ? 1 : 13) {
    for (uint8_t fill : {uint8_t('A'), uint8_t('1')}) {
      std::memset(below, fill, kPage);
      refused(kWindow - length, fill);
    }
  }
  std::memset(below, 'A', kPage);
  for (uint32_t string : {kWindow + 1, 0x7FC80000u, 0x7FEA1940u, 0x7FFFFFF0u, 0x7FFFFFFFu}) {
    for (uint8_t fill : {uint8_t('A'), uint8_t('1')}) refused(string, fill);
  }
  // Strings whose terminator is the last byte below the window are taken, and so is a source of `count` bytes there.
  for (uint32_t length = 0; length <= 100; ++length) {
    std::memset(below, 'A', kPage);
    const uint32_t string = kWindow - 1 - length;
    uint64_t r3 = 0;
    bool taken = false;
    low[kRoom - kLow] = 0;
    CHECK(!Faults([&] { taken = xdk::CrtStrncat(m, kRoom, string, length + 1); }) && taken);
    CHECK(!std::memcmp(pages + kRoom, pages + string, length + 1) && pages[kRoom + length + 1] == 0);
    below[kPage - 1] = 0;
    low[kRoom - kLow] = 0;
    CHECK(!Faults([&] { taken = xdk::CrtStrncat(m, kRoom, string, 0xFFFFFFFF); }) && taken);
    CHECK(!std::memcmp(pages + kRoom, pages + string, length + 1));
    keep();
    CHECK(!Faults([&] { taken = xdk::CrtStrncat(m, string, kEmpty, 9); }) && taken && kept());
    CHECK(!Faults([&] { taken = xdk::CrtStrncat(m, string, kText, 1); }) && !taken && kept());
    CHECK(!Faults([&] { taken = xdk::CrtStrlen(m, string, r3); }) && taken && r3 == length);
  }
#if defined(_WIN32)
  VirtualFree(pages, 0, MEM_RELEASE);
#else
  munmap(pages, kSize);
#endif
}

int main() {
  GprSave();
  Predicates();
  UnnamedFirst();
  Parsers();
  for (Function f : {kMemcpy, kCopyForward}) {
    SmallCopies(f);
    DeclinedCopies(f);
  }
  Fills();
  Moves();
  StringReads();
  StringCopies();
  MoreStrings();
  Comparisons();
  Searches();
  BlocksAtPageEnds();
  ScanSweep();
  WordsAndWide();
  Doubles();
  SavedRegister();
  for (uint32_t seed = 1; seed <= 4; ++seed) Random(seed, 100000);
  PhysicalView();
  RegisterWindowUntouched();
  return xdk_test::Finish("xdk_crt_tests");
}
