// any360::sys's guest write hook (any360/sys/guest_writes.h) on a host that watches guest memory the way a renderer
// does: pages armed read-only, the first CPU write to one faults, opens it and reports it. A file read and an LDI
// decompression into watched pages, with and without the hook: the bytes written, the faults taken, the ranges the
// hook was told and the host reads made.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#include "any360/sys/activity.h"
#include "any360/sys/files.h"
#include "any360/sys/guest.h"
#include "any360/sys/guest_writes.h"
#include "any360/sys/ldi.h"
#include "any360/sys/objects.h"

#if defined(_WIN32)
#include "lzx_cab.h"
#endif

using namespace any360::sys;

namespace {

int g_failures = 0;
#define CHECK(condition)                                              \
  do {                                                                \
    if (!(condition)) {                                               \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);     \
      ++g_failures;                                                   \
    }                                                                 \
  } while (0)

#if defined(_WIN32)

constexpr uint32_t kGuestBytes = 0x1000000, kPage = 0x1000;
constexpr uint32_t kStatusPending = 0x103;  // an asynchronous file's read, complete when the call returns

// The test host: guest memory with a one-shot write watch a page, as the bench's GuestSpace and the runtime keep one.
struct Host {
  uint8_t* base = nullptr;
  std::vector<std::atomic<uint8_t>> watched = std::vector<std::atomic<uint8_t>>(kGuestBytes / kPage);
  std::atomic<uint64_t> faults{0};
  std::vector<std::pair<uint32_t, uint32_t>> reported;  // ranges the hook reported as written
  uint32_t told = 0;                                    // ranges the hook was told
  bool protected_when_told = false;                     // the range's first page still protected then

  void Watch(uint32_t begin, uint32_t end) {
    for (uint32_t p = begin; p < end; p += kPage) watched[p / kPage] = 1;
    DWORD old;
    VirtualProtect(base + begin, end - begin, PAGE_READONLY, &old);
  }
  bool Protected(uint32_t page) const {
    MEMORY_BASIC_INFORMATION info{};
    return VirtualQuery(base + page, &info, sizeof info) && info.Protect == PAGE_READONLY;
  }
  // The hook: the watched pages of the range opened, the range reported once.
  void Told(uint32_t address, uint32_t length) {
    ++told;
    protected_when_told = Protected(address & ~(kPage - 1));
    const uint32_t begin = address & ~(kPage - 1), end = (address + length + kPage - 1) & ~(kPage - 1);
    uint32_t first = end, last = begin;
    for (uint32_t p = begin; p < end; p += kPage) {
      if (watched[p / kPage].exchange(0) != 1) continue;
      DWORD old;
      VirtualProtect(base + p, kPage, PAGE_READWRITE, &old);
      first = std::min(first, p), last = p + kPage;
    }
    if (first < last) reported.push_back({first, last});
  }
};
Host g_host;

LONG CALLBACK OnFault(EXCEPTION_POINTERS* info) {
  if (info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || info->ExceptionRecord->ExceptionInformation[0] != 1) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  const auto* address = reinterpret_cast<const uint8_t*>(info->ExceptionRecord->ExceptionInformation[1]);
  if (address < g_host.base || address >= g_host.base + kGuestBytes) return EXCEPTION_CONTINUE_SEARCH;
  const uint32_t page = uint32_t(address - g_host.base) & ~(kPage - 1);
  if (g_host.watched[page / kPage].exchange(0) != 1) return EXCEPTION_CONTINUE_SEARCH;
  DWORD old;
  VirtualProtect(g_host.base + page, kPage, PAGE_READWRITE, &old);
  g_host.faults.fetch_add(1);
  return EXCEPTION_CONTINUE_EXECUTION;
}

uint32_t NoCall(uint32_t, uint32_t, void*) { return 0; }

void Tests() {
  g_host.base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kGuestBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  CHECK(g_host.base);
  if (!g_host.base) return;
  AddVectoredExceptionHandler(1, OnFault);
  const Guest g{g_host.base};
  Objects().SetGuest(g);
  Objects().SetKernelHeap(0x10000, 0x70000);
  Objects().Reset();
  Files().Reset();

  // A 256 KB file on a mounted folder, opened as a title opens it.
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "any360-sys-guest-writes";
  std::error_code ec;
  fs::remove_all(root, ec);
  fs::create_directories(root);
  constexpr uint32_t kFileBytes = 0x40000;
  std::vector<uint8_t> content(kFileBytes);
  for (uint32_t i = 0; i < kFileBytes; ++i) content[i] = uint8_t(i * 7 + (i >> 12));
  std::ofstream(root / "data.bin", std::ios::binary).write(reinterpret_cast<const char*>(content.data()), kFileBytes);
  Files().Mount("\\Device\\Harddisk0\\Partition1", root, true);
  Files().Link("hdd:", "\\Device\\Harddisk0\\Partition1");
  constexpr uint32_t kName = 0x80000, kIosb = 0x80100, kOffset = 0x80110;
  std::memcpy(g.host(kName), "hdd:\\data.bin", 14);
  const uint32_t file = Files().Win32CreateFile(g, kName, 0x80000000, 3);
  CHECK(file != 0xFFFFFFFF);
  g.Store64(kOffset, 0);

  constexpr uint32_t kTexture = 0x200000, kPlain = 0x400000;
  auto read_into = [&](uint32_t buffer) {
    const uint64_t reads = SysActivity().file_reads.load(), bytes = SysActivity().file_bytes.load();
    const uint64_t ns = SysActivity().file_ns.load();
    SysActivity().file_slowest_ns.exchange(0);
    const uint32_t status = Files().ReadFile(g, file, 0, kIosb, buffer, kFileBytes, kOffset);
    CHECK(status == 0 || status == kStatusPending);
    CHECK(g.Load32(kIosb) == 0 && g.Load32(kIosb + 4) == kFileBytes);
    CHECK(std::memcmp(g.host(buffer), content.data(), kFileBytes) == 0);
    const uint64_t done = SysActivity().file_reads.load() - reads, spent = SysActivity().file_ns.load() - ns;
    const uint64_t slowest = SysActivity().file_slowest_ns.exchange(0);
    CHECK(SysActivity().file_bytes.load() - bytes == done * kFileBytes);
    CHECK(slowest > 0 && slowest <= spent && slowest * done >= spent);
    CHECK(SysActivity().file_slowest_ns.load() == 0);
    return done;
  };

  // Without the hook: the host kernel's read into the protected pages gives nothing, the layer reads again into its
  // own memory and copies, a fault a page.
  g_host.Watch(kTexture, kTexture + kFileBytes);
  const uint64_t reads_without = read_into(kTexture);
  const uint64_t faults_without = g_host.faults.exchange(0);
  std::printf("sys_guest_write_tests: a 256 KB read into watched pages without the hook: %llu host reads, %llu faults\n",
              (unsigned long long)reads_without, (unsigned long long)faults_without);
  CHECK(reads_without == 2 && faults_without == kFileBytes / kPage);

  // With it: told once, before the write (the pages still protected then), the range reported once; one host read
  // straight into the pages, no fault.
  SetGuestWriteHook([](uint32_t address, uint32_t length, void*) { g_host.Told(address, length); }, nullptr);
  g_host.Watch(kTexture, kTexture + kFileBytes);
  const uint64_t told_before = GuestWriteState().told.load();
  const uint64_t reads_with = read_into(kTexture);
  std::printf("sys_guest_write_tests: with the hook: %llu host reads, %llu faults, %u range(s) told, %zu reported\n",
              (unsigned long long)reads_with, (unsigned long long)g_host.faults.load(), g_host.told, g_host.reported.size());
  CHECK(reads_with == 1 && g_host.faults.load() == 0 && g_host.told == 1 && GuestWriteState().told.load() == told_before + 1);
  CHECK(g_host.protected_when_told);
  CHECK(g_host.reported.size() == 1 && g_host.reported[0].first == kTexture && g_host.reported[0].second == kTexture + kFileBytes);

  // Unwatched memory: told, nothing reported, nothing changed.
  g_host.told = 0, g_host.reported.clear();
  CHECK(read_into(kPlain) == 1 && g_host.faults.load() == 0 && g_host.told == 1 && g_host.reported.empty());
  CHECK(!g_host.Protected(kPlain));

  // A read past the file's end: told the asked range, the bytes there written, the rest left.
  g_host.told = 0, g_host.reported.clear();
  g_host.Watch(kTexture, kTexture + 2 * kPage);
  g.Store64(kOffset, kFileBytes - 0x800);
  const uint32_t tail = Files().ReadFile(g, file, 0, kIosb, kTexture, 2 * kPage, kOffset);
  CHECK((tail == 0 || tail == kStatusPending) && g.Load32(kIosb) == 0 && g.Load32(kIosb + 4) == 0x800);
  CHECK(g_host.faults.load() == 0 && g_host.told == 1 && g_host.reported.size() == 1);
  CHECK(std::memcmp(g.host(kTexture), content.data() + kFileBytes - 0x800, 0x800) == 0);

  // LDI's output into watched pages: told the frame's range before decoding, no fault.
  const std::vector<uint8_t> frame(content.begin(), content.begin() + 0x8000);
  const std::vector<any360::test::cab::Chunk> chunks = any360::test::cab::CabChunks(frame, 15);
  CHECK(chunks.size() == 1);
  if (chunks.size() == 1) {
    constexpr uint32_t kIo = 0x81000, kConfig = 0x81100, kScratch = 0x82000, kSource = 0x90000, kOut = 0x600000;
    Ldi().Reset();
    g.Store32(kIo, 0x8000);
    g.Store32(kConfig, 0x8000);
    g.Store32(kConfig + 4, 1);
    CHECK(Ldi().Create(g, kIo, kConfig, 0, 0, kScratch, 0, kIo + 8, NoCall, nullptr) == 0);
    std::memcpy(g.host(kSource), chunks[0].data.data(), chunks[0].data.size());
    g_host.told = 0, g_host.reported.clear();
    g_host.Watch(kOut, kOut + 0x8000);
    g.Store32(kIo + 12, 0x8000);
    CHECK(Ldi().Decompress(g, g.Load32(kIo + 8), kSource, uint32_t(chunks[0].data.size()), kOut, kIo + 12) == 0);
    CHECK(g.Load32(kIo + 12) == 0x8000 && std::memcmp(g.host(kOut), frame.data(), 0x8000) == 0);
    std::printf("sys_guest_write_tests: LDI into 32 KB of watched pages with the hook: %llu faults, %u told, %zu reported\n",
                (unsigned long long)g_host.faults.load(), g_host.told, g_host.reported.size());
    CHECK(g_host.faults.load() == 0 && g_host.told == 1 && g_host.reported.size() == 1 &&
          g_host.reported[0].second - g_host.reported[0].first == 0x8000);
  }
  SetGuestWriteHook(nullptr, nullptr);
  Files().Reset();
  fs::remove_all(root, ec);
}

#else

void Tests() { std::printf("sys_guest_write_tests: Windows only (its watch is the test host's VirtualProtect)\n"); }

#endif

}  // namespace

int main() {
  Tests();
  std::printf("sys_guest_write_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
