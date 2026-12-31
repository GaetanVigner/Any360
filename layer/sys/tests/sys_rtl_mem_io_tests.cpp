// The counted-string calls, NtQuerySemaphore, NtQueryMutant, NtDeleteFile, XMemCpy, XMemCpyStreaming, XMemSet and
// the last error RtlSetLastError stores, against the documented NT and XDK contracts: every returned value and byte
// written, the refused calls, the bytes around each destination and the host heap.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/files.h"
#include "any360/sys/memory.h"
#include "any360/sys/object_queries.h"
#include "any360/sys/objects.h"
#include "any360/sys/rtl.h"
#include "any360/sys/rtl_strings.h"
#include "any360/sys/win32.h"
#include "any360/sys/xmem.h"
#include "guest_memory.h"

#if defined(_WIN32)
#undef CreateMutant
#undef CreateSemaphore
#endif

namespace {

using namespace any360::sys;
namespace fs = std::filesystem;

int g_failures = 0;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kA = 0x40010000, kB = 0x40010100, kOut = 0x40010200, kAttributes = 0x40010300,
                   kTextA = 0x40011000, kTextB = 0x40012000, kBuffer = 0x40013000, kHeap = 0x40020000,
                   kBig = 0x40100000;
constexpr uint8_t kFill = 0xEE;

Guest G() { return Guest{any360::test::GuestMemory::Get().base()}; }

void Clear() { any360::test::GuestMemory::Get().Fill(kA, kHeap - kA, kFill); }

bool Filled(uint32_t at, uint32_t size) {
  for (uint32_t i = 0; i < size; ++i) {
    if (G().Load8(at + i) != kFill) return false;
  }
  return true;
}

void Bytes(uint32_t at, const std::string& text) { std::memcpy(G().host(at), text.data(), text.size()); }

void Wide(uint32_t at, const std::u16string& text) {
  for (uint32_t i = 0; i < text.size(); ++i) G().Store16(at + 2 * i, text[i]);
  G().Store16(at + uint32_t(2 * text.size()), 0);
}

std::u16string ReadWide(uint32_t at, uint32_t characters) {
  std::u16string text;
  for (uint32_t i = 0; i < characters; ++i) text += char16_t(G().Load16(at + 2 * i));
  return text;
}

void Counted(uint32_t at, uint16_t length, uint16_t maximum, uint32_t buffer) {
  G().Store16(at, length);
  G().Store16(at + 2, maximum);
  G().Store32(at + 4, buffer);
}

void UnicodeFromAnsi() {
  const Guest g = G();
  Clear();
  Bytes(kTextA, "Ab\xE9");
  Counted(kA, 3, 4, kTextA);
  Counted(kB, 0, 8, kBuffer);
  CHECK(RtlAnsiStringToUnicodeString(g, kB, kA, 0) == 0);
  CHECK(g.Load16(kB) == 6 && g.Load16(kB + 2) == 8 && g.Load32(kB + 4) == kBuffer);
  CHECK(ReadWide(kBuffer, 4) == std::u16string(u"Ab\u00E9\0", 4) && Filled(kBuffer + 8, 8));

  Clear();
  Bytes(kTextA, "abc");
  Counted(kA, 3, 3, kTextA);
  Counted(kB, 0, 7, kBuffer);
  CHECK(RtlAnsiStringToUnicodeString(g, kB, kA, 0) == 0x80000005);
  CHECK(g.Load16(kB) == 6 && g.Load16(kB + 2) == 7 && Filled(kBuffer, 16));

  Counted(kB, 0, 0, 0);
  CHECK(RtlAnsiStringToUnicodeString(g, kB, kA, 1) == 0);
  const uint32_t buffer = g.Load32(kB + 4);
  CHECK(buffer && g.Load16(kB) == 6 && g.Load16(kB + 2) == 8 && ReadWide(buffer, 4) == std::u16string(u"abc\0", 4));
  RtlFreeUnicodeString(g, kB);
  CHECK(g.Load32(kB + 4) == 0 && g.Load16(kB) == 0);

  Clear();
  Counted(kA, 32767, 32767, kTextA);
  CHECK(RtlAnsiStringToUnicodeString(g, kB, kA, 1) == 0xC00000F0 && Filled(kB, 8));
}

void Appends() {
  const Guest g = G();
  Clear();
  Bytes(kTextA, "xyz");
  Bytes(kBuffer, "ab");
  Counted(kA, 3, 3, kTextA);
  Counted(kB, 2, 5, kBuffer);
  CHECK(RtlAppendStringToString(g, kB, kA) == 0);
  CHECK(g.Load16(kB) == 5 && std::memcmp(g.host(kBuffer), "abxyz", 5) == 0 && Filled(kBuffer + 5, 8));
  CHECK(RtlAppendStringToString(g, kB, kA) == 0xC0000023);
  CHECK(g.Load16(kB) == 5 && Filled(kBuffer + 5, 8));
  Counted(kA, 0, 0, 0);
  CHECK(RtlAppendStringToString(g, kB, kA) == 0 && g.Load16(kB) == 5);

  Clear();
  Wide(kTextA, u"cd");
  Wide(kBuffer, u"ab");
  G().Store16(kBuffer + 4, 0xEEEE);
  Counted(kA, 4, 6, kTextA);
  Counted(kB, 4, 10, kBuffer);
  CHECK(RtlAppendUnicodeStringToString(g, kB, kA) == 0);
  CHECK(g.Load16(kB) == 8 && ReadWide(kBuffer, 5) == std::u16string(u"abcd\0", 5) && Filled(kBuffer + 10, 8));
  CHECK(RtlAppendUnicodeStringToString(g, kB, kA) == 0xC0000023 && g.Load16(kB) == 8);
  Counted(kB, 4, 8, kBuffer);
  g.Store16(kBuffer + 8, 0xEEEE);
  CHECK(RtlAppendUnicodeStringToString(g, kB, kA) == 0 && g.Load16(kB) == 8 && Filled(kBuffer + 8, 8));

  Counted(kB, 4, 10, kBuffer);
  CHECK(RtlAppendUnicodeToString(g, kB, 0) == 0 && g.Load16(kB) == 4);
  CHECK(RtlAppendUnicodeToString(g, kB, kTextA) == 0);
  CHECK(g.Load16(kB) == 8 && ReadWide(kBuffer, 5) == std::u16string(u"abcd\0", 5) && Filled(kBuffer + 10, 8));
  CHECK(RtlAppendUnicodeToString(g, kB, kTextA) == 0xC0000023 && g.Load16(kB) == 8);
  Wide(kTextB, u"");
  g.Store16(kBuffer + 8, 0xEEEE);
  Counted(kB, 8, 10, kBuffer);
  CHECK(RtlAppendUnicodeToString(g, kB, kTextB) == 0 && g.Load16(kBuffer + 8) == 0);
}

int32_t Compare(const std::u16string& a, const std::u16string& b, uint32_t insensitive) {
  Wide(kTextA, a);
  Wide(kTextB, b);
  Counted(kA, uint16_t(2 * a.size()), uint16_t(2 * a.size()), kTextA);
  Counted(kB, uint16_t(2 * b.size()), uint16_t(2 * b.size()), kTextB);
  return int32_t(RtlCompareUnicodeString(G(), kA, kB, insensitive));
}

void UnicodeStrings() {
  const Guest g = G();
  Clear();
  CHECK(Compare(u"abc", u"abc", 0) == 0);
  CHECK(Compare(u"abc", u"abd", 0) < 0 && Compare(u"abd", u"abc", 0) > 0);
  CHECK(Compare(u"ABC", u"abc", 0) < 0 && Compare(u"ABC", u"abc", 1) == 0 && Compare(u"ABC", u"abc", 0x100) < 0);
  CHECK(Compare(u"\u00E9t\u00E9", u"\u00C9T\u00C9", 1) == 0);
  CHECK(Compare(u"ab", u"abc", 0) < 0 && Compare(u"abc", u"ab", 1) > 0 && Compare(u"", u"", 0) == 0);
  CHECK(Compare(u"\u0100", u"a", 0) > 0);

  Clear();
  Wide(kTextA, u"name");
  CHECK(RtlCreateUnicodeString(g, kB, kTextA) == 1);
  const uint32_t buffer = g.Load32(kB + 4);
  CHECK(buffer && buffer != kTextA && g.Load16(kB) == 8 && g.Load16(kB + 2) == 10);
  CHECK(ReadWide(buffer, 5) == std::u16string(u"name\0", 5) && Filled(kB + 8, 8));
  RtlFreeUnicodeString(g, kB);
  Wide(kBig, std::u16string(32767, u'a'));
  Clear();
  CHECK(RtlCreateUnicodeString(g, kB, kBig) == 0 && Filled(kB, 8));

  CHECK(RtlMultiByteToUnicodeSize(g, kOut, kTextA, 7) == 0 && g.Load32(kOut) == 14 && Filled(kOut + 4, 4));
  CHECK(RtlUnicodeToMultiByteSize(g, kOut, kTextA, 14) == 0 && g.Load32(kOut) == 7 && Filled(kOut + 4, 4));
  CHECK(RtlUnicodeToMultiByteSize(g, kOut, kTextA, 7) == 0 && g.Load32(kOut) == 3);
}

void Queries() {
  const Guest g = G();
  Clear();
  constexpr uint32_t kThread = 0x40014000;
  CHECK(Objects().CreateSemaphore(g, kOut, 0, 2, 5) == 0);
  const uint32_t semaphore = g.Load32(kOut);
  CHECK(Objects().CreateMutant(g, kOut, 0, 1, kThread) == 0);
  const uint32_t mutant = g.Load32(kOut);

  CHECK(NtQuerySemaphore(g, semaphore, kBuffer) == 0);
  CHECK(g.Load32(kBuffer) == 2 && g.Load32(kBuffer + 4) == 5 && Filled(kBuffer + 8, 8));
  CHECK(Objects().NtReleaseSemaphore(g, semaphore, 3, 0) == 0);
  CHECK(NtQuerySemaphore(g, semaphore, kBuffer) == 0 && g.Load32(kBuffer) == 5);

  Clear();
  CHECK(NtQueryMutant(g, mutant, kBuffer, kThread) == 0);
  CHECK(g.Load32(kBuffer) == 0 && g.Load8(kBuffer + 4) == 1 && g.Load8(kBuffer + 5) == 0 && Filled(kBuffer + 6, 8));
  CHECK(NtQueryMutant(g, mutant, kBuffer, kThread + 0x100) == 0 && g.Load8(kBuffer + 4) == 0);
  CHECK(Objects().NtReleaseMutant(g, mutant, kThread) == 0);
  CHECK(NtQueryMutant(g, mutant, kBuffer, kThread) == 0 && g.Load32(kBuffer) == 1 && g.Load8(kBuffer + 4) == 0);

  Clear();
  CHECK(NtQuerySemaphore(g, mutant, kBuffer) == 0xC0000024 && NtQueryMutant(g, semaphore, kBuffer, kThread) == 0xC0000024);
  CHECK(NtQuerySemaphore(g, 0x1234, kBuffer) == 0xC0000008 && NtQueryMutant(g, 0, kBuffer, kThread) == 0xC0000008);
  CHECK(Objects().Close(semaphore) == 0 && Objects().Close(mutant) == 0);
  CHECK(NtQuerySemaphore(g, semaphore, kBuffer) == 0xC0000008 && Filled(kBuffer, 16));
}

uint32_t Attributes(const std::string& path) {
  const Guest g = G();
  g.Store32(kAttributes, 0);
  g.Store32(kAttributes + 4, kAttributes + 16);
  g.Store32(kAttributes + 8, 0x40);
  Counted(kAttributes + 16, uint16_t(path.size()), uint16_t(path.size()), kAttributes + 32);
  Bytes(kAttributes + 32, path);
  return kAttributes;
}

void Delete() {
  const Guest g = G();
  const fs::path root = fs::temp_directory_path() / "any360_sys_rtl_mem_io_tests";
  fs::remove_all(root);
  fs::create_directories(root / "full");
  fs::create_directories(root / "empty");
  std::ofstream(root / "file.bin") << "data";
  std::ofstream(root / "full" / "kept.bin") << "data";
  Files().Mount("\\Device\\DeleteTest", root, false);
  Files().Mount("\\Device\\DeleteRead", root, true);
  Files().MountNull("\\Device\\DeleteNull");

  CHECK(Files().NtDeleteFile(g, 0) == 0xC000000D);
  CHECK(Files().NtDeleteFile(g, Attributes("\\Device\\DeleteRead\\file.bin")) == 0xC0000022);
  CHECK(Files().NtDeleteFile(g, Attributes("\\Device\\DeleteTest")) == 0xC0000022);
  CHECK(Files().NtDeleteFile(g, Attributes("\\Device\\DeleteNull")) == 0xC0000022);
  CHECK(Files().NtDeleteFile(g, Attributes("\\Device\\NoSuch\\file.bin")) == 0xC000003A);
  CHECK(Files().NtDeleteFile(g, Attributes("\\Device\\DeleteTest\\no\\file.bin")) == 0xC000003A);
  CHECK(Files().NtDeleteFile(g, Attributes("\\Device\\DeleteTest\\no.bin")) == 0xC0000034);
  CHECK(Files().NtDeleteFile(g, Attributes("\\Device\\DeleteTest\\full")) == 0xC0000101);
  CHECK(fs::exists(root / "file.bin") && fs::exists(root / "full" / "kept.bin"));
  CHECK(Files().NtDeleteFile(g, Attributes("\\Device\\DeleteTest\\file.bin")) == 0 && !fs::exists(root / "file.bin"));
  CHECK(Files().NtDeleteFile(g, Attributes("\\Device\\DeleteTest\\empty")) == 0 && !fs::exists(root / "empty"));
  fs::remove_all(root);
}

void Memories() {
  const Guest g = G();
  Clear();
  Bytes(kTextA, "0123456789");
  CHECK(XMemCpy(g, kBuffer, kTextA, 10) == kBuffer);
  CHECK(std::memcmp(g.host(kBuffer), "0123456789", 10) == 0 && Filled(kBuffer - 8, 8) && Filled(kBuffer + 10, 8));
  CHECK(XMemCpy(g, kBuffer + 2, kBuffer, 8) == kBuffer + 2 && std::memcmp(g.host(kBuffer), "0101234567", 10) == 0);
  Clear();
  Bytes(kTextA, "0123456789");
  CHECK(XMemCpyStreaming(g, kBuffer, kTextA, 10) == kBuffer);
  CHECK(std::memcmp(g.host(kBuffer), "0123456789", 10) == 0 && Filled(kBuffer + 10, 8));
  Clear();
  CHECK(XMemSet(g, kBuffer, 0x1234, 9) == kBuffer);
  for (uint32_t i = 0; i < 9; ++i) CHECK(g.Load8(kBuffer + i) == 0x34);
  CHECK(Filled(kBuffer - 8, 8) && Filled(kBuffer + 9, 8));
  CHECK(XMemSet(g, kTextB, 1, 0) == kTextB && XMemCpy(g, kTextB, kTextA, 0) == kTextB && Filled(kTextB, 8));
}

void LastError() {
  const Guest g = G();
  Clear();
  SetWin32LastError(g, kBuffer, 87);
  CHECK(Win32LastError(g, kBuffer) == 87 && g.Load32(kBuffer + kKThreadLastError) == 87);
  CHECK(Filled(kBuffer, kKThreadLastError) && Filled(kBuffer + kKThreadLastError + 4, 8));
}

void NoHostHeap() {
  const Guest g = G();
  Clear();
  Wide(kTextA, u"Path");
  Bytes(kTextB, "Path");
  Counted(kA, 8, 10, kTextA);
  CHECK(Objects().CreateSemaphore(g, kOut, 0, 1, 1) == 0);
  const uint32_t semaphore = g.Load32(kOut);
  const auto before = ThreadAllocations();
  for (int i = 0; i < 100; ++i) {
    Counted(kB, 0, 64, kBuffer);
    RtlAppendUnicodeStringToString(g, kB, kA);
    RtlAppendUnicodeToString(g, kB, kTextA);
    RtlAppendStringToString(g, kB, kA);
    RtlCompareUnicodeString(g, kA, kB, 1);
    Counted(kA + 8, 4, 4, kTextB);
    RtlAnsiStringToUnicodeString(g, kB, kA + 8, 0);
    RtlMultiByteToUnicodeSize(g, kOut, kTextB, 4);
    RtlUnicodeToMultiByteSize(g, kOut, kTextA, 8);
    NtQuerySemaphore(g, semaphore, kOut);
    XMemCpy(g, kBuffer, kTextA, 8);
    XMemCpyStreaming(g, kBuffer, kTextA, 8);
    XMemSet(g, kBuffer, 0, 64);
  }
  const auto spent = ThreadAllocations() - before;
  CHECK(spent.count == 0 && spent.bytes == 0);
  CHECK(Objects().Close(semaphore) == 0);
}

}  // namespace

int main() {
  const Guest g = G();
  Memory().Reset();
  Objects().SetKernelHeap(kHeap, 0x40000);
  Objects().SetGuest(g);
  Objects().Reset();
  Files().Reset();

  UnicodeFromAnsi();
  Appends();
  UnicodeStrings();
  Queries();
  Delete();
  Memories();
  LastError();
  NoHostHeap();

  if (g_failures) std::printf("sys_rtl_mem_io_tests: %d failure(s)\n", g_failures);
  else std::printf("sys_rtl_mem_io_tests: all passed\n");
  return g_failures ? 1 : 0;
}
