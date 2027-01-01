// The dispatcher against a host that watches guest pages and handles their write faults under its own global lock,
// as the reference runtime does (its MMIO handler takes the global critical region; its interrupt thread holds that
// region while the guest's ISR signals an event). Physical memory is mapped twice: the physical views the title
// addresses (0xA0000000 up, the watched mapping) and the runtime's own mapping of it (no watch). Each dispatcher
// routine that writes an object's header runs on one thread while another holds the global lock and then enters the
// dispatcher, the order that froze Far Cry 3: both must finish within the time limit, the bytes must land, and the
// write must reach the host's write hook.
#include "any360/sys/guest.h"
#include "any360/sys/guest_writes.h"
#include "any360/sys/objects.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

using namespace any360::sys;

constexpr size_t kPage = 0x1000, kSize = 16 * kPage;
constexpr uint32_t kView = 0xA0000000u;
constexpr auto kLimit = std::chrono::seconds(10);

uint8_t* g_view = nullptr;      // the physical view, as the title sees it (watched)
uint8_t* g_physical = nullptr;  // the runtime's mapping of the same pages
std::recursive_mutex g_global;  // the runtime's global lock
std::atomic<int> g_faults{0}, g_told{0};
int g_failures = 0;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

void Protect(size_t offset, size_t length, bool writable) {
#ifdef _WIN32
  DWORD before = 0;
  VirtualProtect(g_view + offset, length, writable ? PAGE_READWRITE : PAGE_READONLY, &before);
#else
  mprotect(g_view + offset, length, writable ? PROT_READ | PROT_WRITE : PROT_READ);
#endif
}

void OpenFaultedPage(uint8_t* at) {
  std::lock_guard lock(g_global);
  Protect(size_t(at - g_view) & ~(kPage - 1), kPage, true);
  ++g_faults;
}

#ifdef _WIN32
LONG CALLBACK OnFault(EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD* record = info->ExceptionRecord;
  if (record->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || record->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
  uint8_t* at = reinterpret_cast<uint8_t*>(record->ExceptionInformation[1]);
  if (at < g_view || at >= g_view + kSize) return EXCEPTION_CONTINUE_SEARCH;
  OpenFaultedPage(at);
  return EXCEPTION_CONTINUE_EXECUTION;
}
#else
void OnFault(int, siginfo_t* info, void*) {
  uint8_t* at = static_cast<uint8_t*>(info->si_addr);
  if (at < g_view || at >= g_view + kSize) {
    signal(SIGSEGV, SIG_DFL);
    return;
  }
  OpenFaultedPage(at);
}
#endif

bool MapTwice() {
#ifdef _WIN32
  HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(kSize), nullptr);
  if (!section) return false;
  g_view = static_cast<uint8_t*>(MapViewOfFile(section, FILE_MAP_ALL_ACCESS, 0, 0, kSize));
  g_physical = static_cast<uint8_t*>(MapViewOfFile(section, FILE_MAP_ALL_ACCESS, 0, 0, kSize));
  AddVectoredExceptionHandler(1, &OnFault);
#else
  const std::string name = "/any360-dispatcher-watch-" + std::to_string(getpid());
  const int fd = shm_open(name.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
  if (fd < 0) return false;
  shm_unlink(name.c_str());
  if (ftruncate(fd, off_t(kSize)) != 0) return false;
  void* view = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  void* physical = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  if (view == MAP_FAILED || physical == MAP_FAILED) return false;
  g_view = static_cast<uint8_t*>(view);
  g_physical = static_cast<uint8_t*>(physical);
  struct sigaction action {};
  action.sa_sigaction = &OnFault;
  action.sa_flags = SA_SIGINFO;
  sigemptyset(&action.sa_mask);
  sigaction(SIGSEGV, &action, nullptr);
#endif
  return g_view && g_physical;
}

// `routine` on one thread while another holds the global lock and then sets an event: both must end.
void Race(const char* name, Guest g, uint32_t isr_event, const std::function<void()>& routine) {
  Protect(0, kSize, true);
  std::memset(g_view, 0, kSize);
  Objects().InitializeEvent(g, isr_event, kSynchronizationEvent, 0);
  g_faults = 0;
  g_told = 0;
  auto finished = std::make_shared<std::atomic<int>>(0);
  std::promise<void> holding;
  std::thread isr([g, isr_event, finished, &holding] {
    std::lock_guard lock(g_global);
    holding.set_value();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    Objects().SetEvent(g, isr_event);
    finished->fetch_add(1);
  });
  holding.get_future().wait();
  std::thread worker([&routine, finished] {
    routine();
    finished->fetch_add(1);
  });
  const auto until = std::chrono::steady_clock::now() + kLimit;
  while (finished->load() < 2 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  if (finished->load() < 2) {
    std::printf("%s: deadlock between the dispatcher and the global lock (no end within %lld s)\n", name,
                static_cast<long long>(kLimit.count()));
    std::fflush(stdout);
    std::_Exit(1);
  }
  isr.join();
  worker.join();
  CHECK(g.Load32(isr_event + kHeaderSignalState) == 1);
}

}  // namespace

int main() {
  if (!MapTwice()) {
    std::printf("cannot map the physical pages twice\n");
    return 2;
  }
  const Guest g{g_view - kView};
  SetPhysicalMembase(g_physical);
  SetGuestWriteHook(
      [](uint32_t address, uint32_t length, void*) {
        std::lock_guard lock(g_global);
        const size_t first = size_t(address - kView) & ~(kPage - 1);
        const size_t last = (size_t(address - kView) + length + kPage - 1) & ~(kPage - 1);
        Protect(first, last - first, true);
        ++g_told;
      },
      nullptr);
  Objects().Reset();

  CHECK(g.unwatched(kView + 0x123) == g_physical + 0x123);
  CHECK(g.unwatched(0x40000010u) == g.host(0x40000010u));
  CHECK(g.unwatched(0xE0000100u) == g_physical + 0x1100);
  CHECK(g.unwatched(0xFFFFFFF0u) == g.host(0xFFFFFFF0u));

  const uint32_t isr_event = kView + 8 * kPage;  // an unwatched page
  const uint32_t object = kView + 0x100;          // in the watched page 0
  constexpr uint32_t kThread = 0x8000;
  const int64_t zero = 0;
  struct Case {
    const char* name;
    std::function<void()> prepare, routine;
    uint32_t offset, expected;
  };
  uint32_t status = 0;
  const Case cases[] = {
      {"SetEvent", [&] { Objects().InitializeEvent(g, object, kSynchronizationEvent, 0); },
       [&] { Objects().SetEvent(g, object); }, kHeaderSignalState, 1},
      {"ResetEvent", [&] { Objects().InitializeEvent(g, object, kNotificationEvent, 1); },
       [&] { Objects().ResetEvent(g, object); }, kHeaderSignalState, 0},
      {"PulseEvent", [&] { Objects().InitializeEvent(g, object, kNotificationEvent, 1); },
       [&] { Objects().PulseEvent(g, object); }, kHeaderSignalState, 0},
      {"ReleaseSemaphore", [&] { Objects().InitializeSemaphore(g, object, 0, 4); },
       [&] { Objects().ReleaseSemaphore(g, object, 2, status); }, kHeaderSignalState, 2},
      {"ReleaseMutant", [&] { Objects().InitializeMutant(g, object, kThread); },
       [&] { Objects().ReleaseMutant(g, object, kThread, status); }, kMutantOwner, 0},
      {"wait on a synchronization event", [&] { Objects().InitializeEvent(g, object, kSynchronizationEvent, 1); },
       [&] { Objects().WaitForObject(g, object, kThread, &zero); }, kHeaderSignalState, 0},
      {"70 waits on a semaphore", [&] { Objects().InitializeSemaphore(g, object, 70, 70); },
       [&] {
         for (int i = 0; i < 70; ++i) Objects().WaitForObject(g, object, kThread, &zero);
         CHECK(g_told.load() >= 70);
       }, kHeaderSignalState, 0},
      {"wait on a mutant", [&] { Objects().InitializeMutant(g, object, 0); },
       [&] { Objects().WaitForObjects(g, 1, &object, 0, kThread, &zero); }, kMutantOwner, kThread},
      {"SetTimer", [&] { Objects().InitializeTimer(g, object, 0, 0); },
       [&] { Objects().SetTimer(g, object, -10'000'000, 0); }, 3, 1},
      {"timer due", [&] {
         Objects().InitializeTimer(g, object, 0, 0);
         Objects().SetTimer(g, object, -1, 0);
         std::this_thread::sleep_for(std::chrono::milliseconds(2));
       },
       [&] { Objects().Poll(g); }, kHeaderSignalState, 1},
  };
  for (const Case& c : cases) {
    Race(c.name, g, isr_event, [&] {
      c.prepare();
      Protect(0, kPage, false);
      g_faults = 0;
      g_told = 0;
      c.routine();
    });
    const uint32_t got = c.offset == 3 ? g.Load8(object + 3) : g.Load32(object + c.offset);
    if (got != c.expected) std::printf("%s: 0x%X at +%u, expected 0x%X\n", c.name, got, c.offset, c.expected);
    CHECK(got == c.expected);
    if (g_faults.load() != 0 || g_told.load() == 0) {
      std::printf("%s: %d write fault(s), %d range(s) told to the host\n", c.name, g_faults.load(), g_told.load());
    }
    CHECK(g_faults.load() == 0 && g_told.load() > 0);
    Objects().CancelTimer(g, object);
  }
  SetGuestWriteHook(nullptr, nullptr);
  SetPhysicalMembase(nullptr);
  if (g_failures) {
    std::printf("%d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("dispatcher against a watched page: all passed\n");
  return 0;
}
