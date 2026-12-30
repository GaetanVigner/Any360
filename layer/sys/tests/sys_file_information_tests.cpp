// NtSetInformationFile on a file kept on the host: what a title sets (FileBasicInformation's times and attributes, the
// mode, the allocation size) is what every later question about the file answers: by its handle, by its path, in a
// directory listing, through XAM's Win32 calls, after its last handle closed and in the next start of the title.
// (Timed in sys_kernel_bench.)
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "any360/sys/files.h"
#include "any360/sys/objects.h"

namespace {

using namespace any360::sys;
namespace fs = std::filesystem;

std::vector<uint8_t> g_memory(0x80000);
const Guest g{g_memory.data()};
constexpr uint32_t kHeap = 0x20000, kOut = 0x1000, kIosb = 0x1100, kInfo = 0x1200, kName = 0x1800, kBuffer = 0x2000;
constexpr uint32_t kRead = 0x80000000, kWrite = 0x40000000;
constexpr uint64_t kUnixEpoch = 116444736000000000ull;
// 2008-04-29 12:34:56.1234567, and others apart from it: a disc's and a copy's dates, down to 100 ns.
constexpr uint64_t kCreated = kUnixEpoch + 12094724961234567ull, kAccessed = kCreated + 864000000001ull,
                   kWritten = kCreated + 1728000000003ull;
int g_failures = 0;
std::vector<std::string> g_log;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

const fs::path& Root() {
  static const fs::path root = fs::temp_directory_path() / "any360_sys_file_information_tests";
  return root;
}

// A start of the title: nothing kept but the host's folders.
void Start() {
  Files().Reset();
  std::memset(g_memory.data(), 0, g_memory.size());
  Objects().SetKernelHeap(kHeap, 0x40000);
  Objects().SetGuest(g);
  Objects().Reset();
  Files().Reset();
  Files().Mount("\\Device\\Cdrom0", Root() / "disc", true);
  Files().MountVolume("\\Device\\Harddisk0\\Cache1", Root() / "cache", kCachePartitionBytes, "\\Device\\cache1");
  Files().Link("game:", "\\Device\\Cdrom0");
  Files().Link("cache:", "\\Device\\cache1");
  Files().MountNull("\\Device\\Null");
  Files().SetLog([](const std::string& line) { g_log.push_back(line); });
}

uint32_t Path(const std::string& path) {
  g.Store32(kName, 0);
  g.Store32(kName + 4, kName + 16);
  g.Store32(kName + 8, 0x40);
  g.Store16(kName + 16, uint16_t(path.size()));
  g.Store16(kName + 18, uint16_t(path.size()));
  g.Store32(kName + 20, kName + 32);
  std::memcpy(g.host(kName + 32), path.c_str(), path.size() + 1);
  return kName;
}

uint32_t Open(const std::string& path, uint32_t access, uint32_t disposition = kOpen, uint32_t options = 0x20) {
  CHECK(Files().CreateFile(g, kOut, access, Path(path), kIosb, 0, disposition, options) == 0);
  return g.Load32(kOut);
}
void Close(uint32_t handle) { CHECK(Objects().Close(handle) == 0); }

void Write(uint32_t handle, const std::string& text) {
  std::memcpy(g.host(kBuffer), text.data(), text.size());
  CHECK(Files().WriteFile(g, handle, 0, kIosb, kBuffer, uint32_t(text.size()), 0) == 0);
}

struct Basic {
  uint64_t creation = 0, access = 0, write = 0, change = 0;
  uint32_t attributes = 0;
  bool operator==(const Basic&) const = default;
};

uint32_t Set(uint32_t handle, const Basic& b) {
  std::memset(g.host(kInfo), 0, 40);
  g.Store64(kInfo, b.creation);
  g.Store64(kInfo + 8, b.access);
  g.Store64(kInfo + 16, b.write);
  g.Store64(kInfo + 24, b.change);
  g.Store32(kInfo + 32, b.attributes);
  g.Store64(kIosb, 0xEEEEEEEEEEEEEEEEull);
  return Files().SetInformation(g, handle, kIosb, kInfo, 40, kFileBasicInformation);
}

Basic Load(uint32_t at, uint32_t attributes) {
  return {g.Load64(at), g.Load64(at + 8), g.Load64(at + 16), g.Load64(at + 24), g.Load32(attributes)};
}

Basic ByHandle(uint32_t handle) {
  std::memset(g.host(kInfo), 0xEE, 64);
  CHECK(Files().QueryInformation(g, handle, kIosb, kInfo, 40, kFileBasicInformation) == 0 && g.Load32(kIosb + 4) == 40);
  CHECK(g.Load32(kInfo + 36) == 0 && g.Load32(kInfo + 40) == 0xEEEEEEEE);
  const Basic b = Load(kInfo, kInfo + 32);
  CHECK(Files().QueryInformation(g, handle, kIosb, kInfo, 56, kFileNetworkOpenInformation) == 0);
  CHECK(Load(kInfo, kInfo + 48) == b);
  return b;
}

// The file "<directory>\<name>" by every question a title can ask without opening it, which
// must all answer the same.
Basic ByPath(const std::string& directory, const std::string& name) {
  const std::string path = directory + "\\" + name;
  std::memset(g.host(kInfo), 0xEE, 64);
  CHECK(Files().QueryFullAttributes(g, Path(path), kInfo) == 0 && g.Load32(kInfo + 56) == 0xEEEEEEEE);
  const Basic b = Load(kInfo, kInfo + 48);
  // NtQueryDirectoryFile, as XAPI's FindFirstFile asks.
  const uint32_t folder = Open(directory, kRead, kOpen, 0x21), pattern = kName + 0x200;
  g.Store16(pattern, uint16_t(name.size()));
  g.Store32(pattern + 4, pattern + 8);
  std::memcpy(g.host(pattern + 8), name.data(), name.size());
  CHECK(Files().QueryDirectory(g, folder, kIosb, kInfo, 0x148, pattern, 0) == 0);
  CHECK(Load(kInfo + 8, kInfo + 0x38) == b);
  Close(folder);
  const uint32_t text = kName + 0x300;
  std::memcpy(g.host(text), path.c_str(), path.size() + 1);
  CHECK(Files().Win32GetFileAttributes(g, text) == b.attributes);
  // The three times of the Win32 forms, whatever the order of their words.
  const auto win32 = [&](uint32_t at) {
    const uint64_t times[3] = {b.creation, b.access, b.write};
    CHECK(g.Load32(at) == b.attributes);
    for (uint32_t i = 0; i < 3; ++i) {
      const uint32_t w0 = g.Load32(at + 4 + 8 * i), w1 = g.Load32(at + 8 + 8 * i), low = uint32_t(times[i]), high = uint32_t(times[i] >> 32);
      CHECK((w0 == low && w1 == high) || (w0 == high && w1 == low));
    }
  };
  CHECK(Files().Win32GetFileAttributesEx(g, text, kInfo) == 1);
  win32(kInfo);
  const uint32_t search = Files().Win32FindFirstFile(g, text, kInfo);
  CHECK(search != 0xFFFFFFFF);
  win32(kInfo);
  Close(search);
  return b;
}

// GTA IV's start: an archive copied to the cache, closed, then opened again to stamp the source's last write time
// (XAPI's SetFileTime: 40 bytes, 0 but the time given); the next start finds it by a directory query.
void StampedCopySurvivesTheNextStart() {
  Start();
  uint32_t f = Open("cache:\\audio.rpf", kRead | kWrite, kCreate);
  Write(f, "archive");
  Close(f);
  const Basic before = ByPath("cache:\\", "audio.rpf");
  f = Open("cache:\\audio.rpf", kRead | kWrite);
  CHECK(Set(f, {0, 0, kWritten, 0, 0}) == 0);
  CHECK(g.Load32(kIosb) == 0 && g.Load32(kIosb + 4) == 40);
  Basic expected = before;
  expected.write = expected.change = kWritten;
#ifndef _WIN32
  if (before.creation == before.write) expected.creation = kWritten;  // no creation time kept unless one is set
#endif
  CHECK(ByHandle(f) == expected);
  Close(f);
  CHECK(ByPath("cache:\\", "audio.rpf") == expected);
  Start();
  CHECK(ByPath("cache:\\", "audio.rpf") == expected);
  f = Open("cache:\\audio.rpf", kRead);
  CHECK(ByHandle(f) == expected);
  Close(f);
}

void EachTimeAndAttribute() {
  Start();
  uint32_t f = Open("cache:\\times.bin", kRead | kWrite, kCreate);
  Write(f, "0123456789");
  CHECK(ByHandle(f).attributes == kAttributeNormal);
  // All of them; 0 leaves each as it is.
  Basic now{kCreated, kAccessed, kWritten, kWritten, kAttributeNormal};
  CHECK(Set(f, {kCreated, kAccessed, kWritten, 0, 0}) == 0 && ByHandle(f) == now);
  CHECK(Set(f, {}) == 0 && g.Load32(kIosb) == 0 && g.Load32(kIosb + 4) == 40 && ByHandle(f) == now);
  now.access = kAccessed + 7;
  CHECK(Set(f, {0, kAccessed + 7, 0, 0, 0}) == 0 && ByHandle(f) == now);
  now.creation = kCreated + 5;
  CHECK(Set(f, {kCreated + 5, 0, 0, 0, 0}) == 0 && ByHandle(f) == now);
  // The attributes: a byte's four that a title may set, NORMAL alone when there is none of them (XAPI's
  // SetFileAttributes adds NORMAL to every word); the times stay.
  for (uint32_t bits = 0; bits < 16; ++bits) {
    const uint32_t word = (bits & 7) | (bits & 8) << 2;
    now.attributes = word ? word : kAttributeNormal;
    CHECK(Set(f, {0, 0, 0, 0, word | kAttributeNormal}) == 0 && ByHandle(f) == now);
    CHECK(ByPath("cache:\\", "times.bin") == now);
    if (word) CHECK(Set(f, {0, 0, 0, 0, word}) == 0 && ByHandle(f) == now);
  }
  CHECK(Set(f, {0, 0, 0, 0, 0}) == 0 && ByHandle(f) == now);
  // Read-only and set together with the times; the handle that is open goes on writing.
  now = {kCreated + 9, kAccessed + 9, kWritten + 9, kWritten + 9, 0x23};
  CHECK(Set(f, {now.creation, now.access, now.write, 0, 0x23}) == 0 && ByHandle(f) == now);
  Close(f);
  Start();
  CHECK(ByPath("cache:\\", "times.bin") == now);
  f = Open("cache:\\times.bin", kRead | kWrite);
  Write(f, "ab");
  Basic after = ByHandle(f);
  CHECK(after.write != now.write && after.attributes == 0x23 && after.creation == now.creation);
  // Back to normal: nothing of it is left on the host file.
  CHECK(Set(f, {0, 0, 0, 0, kAttributeNormal}) == 0 && ByHandle(f).attributes == kAttributeNormal);
  Close(f);
  CHECK(fs::file_size(Root() / "cache" / "times.bin") == 10);
}

// The host puts no time of its own back: the layer has no host file open for writing between two calls, and the one it
// keeps for reading does not move the time when it closes.
void NothingPutsAnotherTimeBack() {
  Start();
  const uint32_t f = Open("cache:\\open.bin", kRead | kWrite, kCreate), other = Open("cache:\\open.bin", kRead);
  Write(f, "0123456789");
  g.Store64(kInfo + 0x80, 2);
  CHECK(Files().ReadFile(g, other, 0, kIosb, kBuffer, 4, kInfo + 0x80) == 0 && std::memcmp(g.host(kBuffer), "2345", 4) == 0);
  CHECK(Files().ReadFile(g, f, 0, kIosb, kBuffer, 4, kInfo + 0x80) == 0);
  CHECK(Set(f, {0, 0, kWritten, 0, 0}) == 0);
  CHECK(ByHandle(f).write == kWritten && ByHandle(other).write == kWritten);
  // The other handle's kept host file still reads.
  CHECK(Files().ReadFile(g, other, 0, kIosb, kBuffer, 4, kInfo + 0x80) == 0 && std::memcmp(g.host(kBuffer), "2345", 4) == 0);
  CHECK(Files().Flush(g, f, kIosb) == 0);
  Close(f);
  CHECK(ByPath("cache:\\", "open.bin").write == kWritten);
  Close(other);
  CHECK(ByPath("cache:\\", "open.bin").write == kWritten);
}

void RenamesDeletionsAndDirectories() {
  Start();
  uint32_t f = Open("cache:\\from.bin", kRead | kWrite, kCreate);
  const Basic set{kCreated, kAccessed, kWritten, kWritten, 0x21};
  CHECK(Set(f, {kCreated, kAccessed, kWritten, 0, 0x21}) == 0);
  const std::string to = "cache:\\to.bin";
  g.Store64(kInfo, 0);
  g.Store16(kInfo + 8, uint16_t(to.size()));
  g.Store32(kInfo + 12, kInfo + 16);
  std::memcpy(g.host(kInfo + 16), to.data(), to.size());
  CHECK(Files().SetInformation(g, f, kIosb, kInfo, 16, kFileRenameInformation) == 0);
  CHECK(ByPath("cache:\\", "to.bin") == set);
  g.Store8(kInfo, 1);
  CHECK(Files().SetInformation(g, f, kIosb, kInfo, 1, kFileDispositionInformation) == 0);
  Close(f);
  CHECK(!fs::exists(Root() / "cache" / "to.bin"));
  f = Open("cache:\\to.bin", kRead | kWrite, kCreate);
  CHECK(ByHandle(f).attributes == kAttributeNormal);
  Close(f);
  // A directory; the names kept of its files are read again though its time went back.
  f = Open("cache:\\folder", kRead | kWrite, kCreate, 0x21);
  Close(Open("cache:\\folder\\One.bin", kRead | kWrite, kCreate));
  CHECK(Files().QueryFullAttributes(g, Path("cache:\\folder\\ONE.BIN"), kInfo) == 0);
  CHECK(Set(f, {kCreated, kAccessed, kWritten, 0, kAttributeNormal | 0x2}) == 0);
  const Basic folder{kCreated, kAccessed, kWritten, kWritten, kAttributeDirectory | 0x2};
  CHECK(ByHandle(f) == folder);
  Close(f);
  CHECK(ByPath("cache:\\", "folder") == folder);
  Close(Open("cache:\\folder\\Two.bin", kRead | kWrite, kCreate));
  CHECK(Files().QueryFullAttributes(g, Path("cache:\\folder\\TWO.BIN"), kInfo) == 0);
}

// What is not applied is refused or said in the log, never written to the host as something else.
void WhatIsNotApplied() {
  Start();
  const fs::path disc = Root() / "disc" / "data.bin";
  uint32_t f = Open("game:\\data.bin", kRead);
  const Basic before = ByHandle(f);
  const auto host_time = fs::last_write_time(disc);
  CHECK(Set(f, {kCreated, 0, kWritten, 0, 0x81}) == 0xC0000022 && g.Load32(kIosb) == 0xC0000022 && g.Load32(kIosb + 4) == 0);
  CHECK(Set(f, {}) == 0);
  CHECK(ByHandle(f) == before && fs::last_write_time(disc) == host_time);
  Close(f);
  f = Open("cache:\\times2.bin", kRead | kWrite, kCreate);
  CHECK(Set(f, {kCreated, kAccessed, kWritten, 0, 0}) == 0);
  const Basic now = ByHandle(f);
  g_log.clear();
  CHECK(Set(f, {~0ull, ~1ull, 0x8000000000000000ull, 0, 0}) == 0 && ByHandle(f) == now);
  CHECK(g_log.size() == 1);
  CHECK(Set(f, {0, 0, 0, kWritten + 1, 0}) == 0 && ByHandle(f) == now && g_log.size() == 2);
  CHECK(Set(f, {0, 0, 0, 0, 0x3180}) == 0 && ByHandle(f) == now && g_log.size() == 3);
  Close(f);
  f = Open("\\Device\\Null", kRead | kWrite);
  g_log.clear();
  CHECK(Set(f, {0, 0, kWritten, 0, 0}) == 0 && g_log.size() == 1);
  Close(f);
  // The kernel's checks, before the file is looked at.
  CHECK(Files().SetInformation(g, 0x12345678, kIosb, kInfo, 39, kFileBasicInformation) == kStatusInfoLengthMismatch);
  CHECK(Files().SetInformation(g, 0x12345678, kIosb, kInfo, 40, kFileBasicInformation) == kStatusInvalidHandle);
}

uint32_t Mode(uint32_t handle) {
  g.Store32(kInfo, 0xEEEEEEEE);
  CHECK(Files().QueryInformation(g, handle, kIosb, kInfo, 4, kFileModeInformation) == 0 && g.Load32(kIosb + 4) == 4);
  return g.Load32(kInfo);
}
uint32_t SetMode(uint32_t handle, uint32_t mode) {
  g.Store32(kInfo, mode);
  return Files().SetInformation(g, handle, kIosb, kInfo, 4, kFileModeInformation);
}

// FILE_MODE_INFORMATION as NT documents it: the create options' mode bits, of which write through, sequential only and
// the kind of synchronous I/O may be set again.
void ModeAndAllocation() {
  Start();
  uint32_t f = Open("cache:\\mode.bin", kRead | kWrite, kCreate, 0x20 | 0x2 | 0x40);
  CHECK(Mode(f) == 0x22);
  CHECK(SetMode(f, 0x14) == 0 && g.Load32(kIosb + 4) == 4 && Mode(f) == 0x14);
  for (const uint32_t bad : {0x0u, 0x30u, 0x21u, 0x1020u, 0x40u, 0x28u}) {
    CHECK(SetMode(f, bad) == kStatusInvalidParameter && g.Load32(kIosb + 4) == 0 && Mode(f) == 0x14);
  }
  // The allocation: cut below the end of the file it cuts the file; above, the end of the file does not move.
  Write(f, "0123456789");
  const auto allocate = [&](uint64_t bytes) {
    g.Store64(kInfo, bytes);
    return Files().SetInformation(g, f, kIosb, kInfo, 8, kFileAllocationInformation);
  };
  const fs::path host = Root() / "cache" / "mode.bin";
  CHECK(allocate(0x10000) == 0 && fs::file_size(host) == 10);
  CHECK(allocate(10) == 0 && fs::file_size(host) == 10);
  CHECK(allocate(4) == 0 && fs::file_size(host) == 4);
  g.Store64(kInfo, 100);
  CHECK(Files().SetInformation(g, f, kIosb, kInfo, 8, kFileEndOfFileInformation) == 0 && fs::file_size(host) == 100);
  Close(f);
  f = Open("cache:\\mode.bin", kRead, kOpen, 0x8);
  CHECK(Mode(f) == 0x8);
  CHECK(SetMode(f, 0x20) == kStatusInvalidParameter && SetMode(f, 0x4) == 0 && Mode(f) == 0xC);
  Close(f);
}

}  // namespace

int main() {
  std::error_code error;
  fs::remove_all(Root(), error);
  fs::create_directories(Root() / "disc");
  fs::create_directories(Root() / "cache");
  std::ofstream(Root() / "disc" / "data.bin", std::ios::binary) << "disc";
  StampedCopySurvivesTheNextStart();
  EachTimeAndAttribute();
  NothingPutsAnotherTimeBack();
  RenamesDeletionsAndDirectories();
  WhatIsNotApplied();
  ModeAndAllocation();
  std::printf("sys_file_information_tests: %d failures\n", g_failures);
  Files().SetLog({});
  Files().Reset();
  fs::remove_all(Root(), error);
  return g_failures ? 1 : 0;
}
