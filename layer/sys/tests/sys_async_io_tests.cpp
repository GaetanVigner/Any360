// Overlapped reads (FileSystem::ReadFileOverlapped): a read on an asynchronous handle with its offset answers
// STATUS_PENDING and completes on the layer's I/O threads, each of its completions once (the I/O status block, the
// event, the completion port's packet, the APC); cancellation with reads queued, and close (the reads go on); many
// reads in flight on one file and across files; completions in the order the reads were asked; the APC's thread kept
// until its APC is queued; the bytes, through the guest write hook; the synchronous cases left synchronous.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#include "any360/sys/files.h"
#include "any360/sys/guest.h"
#include "any360/sys/guest_writes.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"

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

constexpr uint32_t kStatusPending = 0x103, kStatusCancelled = 0xC0000120, kStatusTimeout = 0x102;
constexpr uint32_t kFileBytes = 0x40000, kFiles = 4;
constexpr uint32_t kThread = 0x7000;  // the KTHREAD the APCs go to
std::vector<uint8_t> g_memory(0x2000000);
const Guest g{g_memory.data()};
std::atomic<uint32_t> g_told{0};

uint32_t Path(const char* name) {
  constexpr uint32_t attributes = 0x1000, string = 0x1020, text = 0x1040;
  g.Store32(attributes, 0);
  g.Store32(attributes + 4, string);
  g.Store32(attributes + 8, 0);
  g.Store16(string, uint16_t(std::strlen(name)));
  g.Store16(string + 2, uint16_t(std::strlen(name) + 1));
  g.Store32(string + 4, text);
  std::memcpy(g.host(text), name, std::strlen(name) + 1);
  return attributes;
}

uint8_t Byte(uint32_t file, uint32_t at) { return uint8_t(at * 13 + (at >> 9) + file * 71); }

// A handle on file `index`: asynchronous (no FILE_SYNCHRONOUS_IO_*) or synchronous.
uint32_t Open(uint32_t index, bool asynchronous) {
  char name[64];
  std::snprintf(name, sizeof name, "hdd:\\file_%u.bin", index);
  constexpr uint32_t out = 0x1100, iosb = 0x1108;
  CHECK(Files().CreateFile(g, out, 0x80000000, Path(name), iosb, 0, 1, 0x40 | (asynchronous ? 0 : 0x20)) == 0);
  return g.Load32(out);
}

uint32_t Event() {
  constexpr uint32_t out = 0x1110;
  CHECK(Objects().CreateEvent(g, out, 0, 0 /* notification */, 0) == 0);
  return g.Load32(out);
}

// Whether `handle` is signalled now (a zero wait).
bool Signalled(uint32_t handle) {
  const int64_t zero = 0;
  return Objects().WaitForHandle(g, handle, 0, &zero) == 0;
}

bool Bytes(uint32_t file, uint32_t buffer, uint32_t offset, uint32_t length) {
  for (uint32_t i = 0; i < length; ++i) {
    if (g.Load8(buffer + i) != Byte(file, offset + i)) return false;
  }
  return true;
}

void Tests() {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "any360-sys-async-io";
  std::error_code ec;
  fs::remove_all(root, ec);
  fs::create_directories(root);
  for (uint32_t f = 0; f < kFiles; ++f) {
    std::vector<uint8_t> bytes(kFileBytes);
    for (uint32_t i = 0; i < kFileBytes; ++i) bytes[i] = Byte(f, i);
    std::ofstream(root / ("file_" + std::to_string(f) + ".bin"), std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), kFileBytes);
  }
  Objects().SetGuest(g);
  Objects().SetKernelHeap(0x10000, 0x100000);
  Objects().Reset();
  Files().Reset();
  Files().SetAsyncIo(true);
  Files().Mount("\\Device\\Harddisk0\\Partition1", root, true);
  Files().Link("hdd:", "\\Device\\Harddisk0\\Partition1");
  SetGuestWriteHook([](uint32_t, uint32_t, void*) { g_told.fetch_add(1); }, nullptr);
  constexpr uint32_t kIosb = 0x2000, kOffsets = 0x3000, kKey = 0x3800, kApc = 0x3804, kPortIosb = 0x3810, kBuffers = 0x400000;
  const int64_t zero = 0;

  // One read: pending at once; completed later with its I/O status block, its event set, one port packet with the
  // file's key and the APC context, one APC on the thread that asked, the bytes there.
  {
    const uint32_t file = Open(0, true), event = Event();
    constexpr uint32_t port_out = 0x1200, info = 0x1210;
    CHECK(Objects().CreateIoCompletion(g, port_out) == 0);
    const uint32_t port = g.Load32(port_out);
    g.Store32(info, port);
    g.Store32(info + 4, 0x55);
    CHECK(Files().SetInformation(g, file, kIosb + 0x100, info, 8, kFileCompletionInformation) == 0);
    g.Store64(kOffsets, 0x1000);
    g.Store64(kIosb, 0xFFFFFFFFFFFFFFFFull);
    const uint32_t told = g_told.load();
    const size_t apcs = Threads().PendingApcs(kThread);
    bool queued = false;
    const uint32_t status = Files().ReadFileOverlapped(g, file, event, {0x82001000, 0x99, kThread}, kIosb, kBuffers, 0x8000,
                                                        kOffsets, queued);
    CHECK(status == kStatusPending && queued);
    Files().DrainIo();
    CHECK(g.Load32(kIosb) == 0 && g.Load32(kIosb + 4) == 0x8000 && Bytes(0, kBuffers, 0x1000, 0x8000));
    CHECK(Signalled(event) && g_told.load() == told + 1);
    CHECK(Objects().RemoveIoCompletion(g, port, kKey, kApc, kPortIosb, &zero) == 0 && g.Load32(kKey) == 0x55 &&
          g.Load32(kApc) == 0x99 && g.Load32(kPortIosb) == 0 && g.Load32(kPortIosb + 4) == 0x8000);
    CHECK(Objects().RemoveIoCompletion(g, port, kKey, kApc, kPortIosb, &zero) == kStatusTimeout);  // once
    CHECK(Threads().PendingApcs(kThread) == apcs + 1);
    // Past the end: STATUS_END_OF_FILE in the block, nothing read, the event set once more; the call answered
    // STATUS_PENDING, so its APC is queued all the same, with a context of 0 (the XAPI cache manager's NtWriteFile).
    // The file object is cleared when the read is queued and set when it completes.
    const uint32_t object = Objects().Lookup(file);
    const auto object_set = [&] { return Objects().guest().Load32(object + 4) != 0; };
    CHECK(object_set());
    CHECK(Objects().NtClearEvent(g, event) == 0 && !Signalled(event));
    g.Store64(kOffsets, kFileBytes);
    Files().HoldIo(true);
    CHECK(Files().ReadFileOverlapped(g, file, event, {0x82001000, 0, kThread}, kIosb, kBuffers, 0x100, kOffsets, queued) ==
              kStatusPending && queued);
    CHECK(!object_set());
    Files().HoldIo(false);
    Files().DrainIo();
    CHECK(g.Load32(kIosb) == 0xC0000011 && g.Load32(kIosb + 4) == 0 && Signalled(event) && object_set());
    CHECK(Threads().PendingApcs(kThread) == apcs + 2);
    CHECK(Objects().RemoveIoCompletion(g, port, kKey, kApc, kPortIosb, &zero) == 0 && g.Load32(kPortIosb) == 0xC0000011);
    CHECK(Objects().Close(file) == 0 && Objects().Close(event) == 0 && Objects().Close(port) == 0);
  }

  // Left synchronous: a synchronous handle, a read at the file's position, the switch off.
  {
    const uint32_t sync = Open(1, false), async = Open(1, true);
    bool queued = true;
    g.Store64(kOffsets, 0x2000);
    CHECK(Files().ReadFileOverlapped(g, sync, 0, {}, kIosb, kBuffers, 0x1000, kOffsets, queued) == 0 && !queued &&
          Bytes(1, kBuffers, 0x2000, 0x1000));
    CHECK(Files().ReadFileOverlapped(g, async, 0, {}, kIosb, kBuffers, 0x1000, 0, queued) == kStatusPending && !queued &&
          g.Load32(kIosb + 4) == 0x1000 && Bytes(1, kBuffers, 0, 0x1000));
    // Nothing to tell the title it ended (no event, APC routine or port): completed in the call.
    CHECK(Files().ReadFileOverlapped(g, async, 0, {}, kIosb, kBuffers, 0x1000, kOffsets, queued) == kStatusPending && !queued &&
          g.Load32(kIosb + 4) == 0x1000 && Bytes(1, kBuffers, 0x2000, 0x1000));
    const uint32_t event = Event();
    Files().SetAsyncIo(false);
    CHECK(Files().ReadFileOverlapped(g, async, event, {}, kIosb, kBuffers, 0x1000, kOffsets, queued) == kStatusPending && !queued &&
          Bytes(1, kBuffers, 0x2000, 0x1000) && Signalled(event));
    Files().SetAsyncIo(true);
    CHECK(Objects().Close(sync) == 0 && Objects().Close(async) == 0 && Objects().Close(event) == 0);
  }

  // Many reads in flight, on one file and across files: 64 reads of 16 KB into separate buffers, each with its own
  // event; every one complete, its bytes right, its event set; none left in flight.
  {
    uint32_t files[kFiles], events[64];
    for (uint32_t f = 0; f < kFiles; ++f) files[f] = Open(f, true);
    for (uint32_t i = 0; i < 64; ++i) events[i] = Event();
    const uint64_t queued_before = Files().reads_queued();
    for (uint32_t i = 0; i < 64; ++i) {
      const uint32_t f = i % kFiles, offset = (i * 0x3000) % (kFileBytes - 0x4000);
      g.Store64(kOffsets + 8 * i, offset);
      bool queued = false;
      CHECK(Files().ReadFileOverlapped(g, files[f], events[i], {}, kIosb + 8 * i, kBuffers + i * 0x4000, 0x4000, kOffsets + 8 * i,
                                       queued) == kStatusPending && queued);
    }
    Files().DrainIo();
    CHECK(Files().reads_in_flight() == 0 && Files().reads_queued() == queued_before + 64);
    for (uint32_t i = 0; i < 64; ++i) {
      const uint32_t f = i % kFiles, offset = (i * 0x3000) % (kFileBytes - 0x4000);
      CHECK(g.Load32(kIosb + 8 * i) == 0 && g.Load32(kIosb + 8 * i + 4) == 0x4000 && Signalled(events[i]) &&
            Bytes(f, kBuffers + i * 0x4000, offset, 0x4000));
    }
    for (uint32_t f = 0; f < kFiles; ++f) CHECK(Objects().Close(files[f]) == 0);
    for (uint32_t e : events) CHECK(Objects().Close(e) == 0);
  }

  // Cancelled with reads queued (the I/O thread held): each completes once with STATUS_CANCELLED, its event set, its
  // port packet queued, nothing written into the buffer. Closed with reads queued: each still completes once, with its
  // bytes and STATUS_SUCCESS, as a title that closes its handle and then waits for the read expects.
  for (const bool close : {false, true}) {
    const uint32_t file = Open(2, true), event = Event();
    constexpr uint32_t port_out = 0x1200, info = 0x1210;
    CHECK(Objects().CreateIoCompletion(g, port_out) == 0);
    const uint32_t port = g.Load32(port_out);
    g.Store32(info, port);
    g.Store32(info + 4, 7);
    CHECK(Files().SetInformation(g, file, kIosb + 0x100, info, 8, kFileCompletionInformation) == 0);
    std::memset(g.host(kBuffers), 0xCC, 0x4000);
    Files().HoldIo(true);
    for (uint32_t i = 0; i < 4; ++i) {
      g.Store64(kOffsets + 8 * i, i * 0x1000);
      bool queued = false;
      CHECK(Files().ReadFileOverlapped(g, file, i == 0 ? event : 0, {}, kIosb + 8 * i, kBuffers + i * 0x1000, 0x1000,
                                       kOffsets + 8 * i, queued) == kStatusPending);
    }
    CHECK(Files().reads_in_flight() == 4);
    if (close) {
      CHECK(Objects().Close(file) == 0);
    } else {
      CHECK(Files().CancelIo(file) == 0);
    }
    Files().HoldIo(false);
    Files().DrainIo();
    const uint32_t status = close ? 0 : kStatusCancelled, done = close ? 0x1000 : 0;
    for (uint32_t i = 0; i < 4; ++i) CHECK(g.Load32(kIosb + 8 * i) == status && g.Load32(kIosb + 8 * i + 4) == done);
    CHECK(Signalled(event));
    CHECK(close ? Bytes(2, kBuffers, 0, 0x4000) : g.Load8(kBuffers) == 0xCC && g.Load8(kBuffers + 0x3FFF) == 0xCC);
    uint32_t packets = 0;
    while (Objects().RemoveIoCompletion(g, port, kKey, kApc, kPortIosb, &zero) == 0) {
      CHECK(g.Load32(kPortIosb) == status && g.Load32(kKey) == 7);
      ++packets;
    }
    CHECK(packets == 4);
    if (!close) CHECK(Objects().Close(file) == 0);
    CHECK(Objects().Close(event) == 0 && Objects().Close(port) == 0);
  }
  // Closed with a read queued, then a new handle opened (it may take the closed one's value) and read from: the queued
  // read holds its own host file, so it reads the file it was asked on, and the new handle reads its own.
  {
    const uint32_t file = Open(2, true), event = Event(), event2 = Event();
    std::memset(g.host(kBuffers), 0xCC, 0x8000);
    Files().HoldIo(true);
    g.Store64(kOffsets, 0x2000);
    bool queued = false;
    CHECK(Files().ReadFileOverlapped(g, file, event, {}, kIosb, kBuffers, 0x4000, kOffsets, queued) == kStatusPending &&
          queued);
    CHECK(Objects().Close(file) == 0);
    const uint32_t other = Open(3, true);
    g.Store64(kOffsets + 8, 0x1000);
    CHECK(Files().ReadFileOverlapped(g, other, event2, {}, kIosb + 8, kBuffers + 0x4000, 0x4000, kOffsets + 8,
                                     queued) == kStatusPending && queued);
    Files().HoldIo(false);
    Files().DrainIo();
    CHECK(g.Load32(kIosb) == 0 && g.Load32(kIosb + 4) == 0x4000 && Signalled(event) &&
          Bytes(2, kBuffers, 0x2000, 0x4000));
    CHECK(g.Load32(kIosb + 8) == 0 && g.Load32(kIosb + 12) == 0x4000 && Signalled(event2) &&
          Bytes(3, kBuffers + 0x4000, 0x1000, 0x4000));
    CHECK(Objects().Close(other) == 0 && Objects().Close(event) == 0 && Objects().Close(event2) == 0);
  }

  // In the order asked: a 192 KB read, then seven of 256 bytes, all queued while the I/O thread is held, on a file bound
  // to a completion port; the packets come out in the order the reads were asked, so a title that waits for the last
  // read finds the earlier buffers whole.
  {
    const uint32_t file = Open(3, true);
    constexpr uint32_t port_out = 0x1200, info = 0x1210;
    CHECK(Objects().CreateIoCompletion(g, port_out) == 0);
    const uint32_t port = g.Load32(port_out);
    g.Store32(info, port);
    g.Store32(info + 4, 9);
    CHECK(Files().SetInformation(g, file, kIosb + 0x100, info, 8, kFileCompletionInformation) == 0);
    Files().HoldIo(true);
    for (uint32_t i = 0; i < 8; ++i) {
      g.Store64(kOffsets + 8 * i, i * 0x100);
      bool queued = false;
      CHECK(Files().ReadFileOverlapped(g, file, 0, {0, i + 1, 0}, kIosb + 8 * i, i ? kBuffers + 0x40000 + i * 0x1000 : kBuffers,
                                       i ? 0x100 : 0x30000, kOffsets + 8 * i, queued) == kStatusPending && queued);
    }
    Files().HoldIo(false);
    Files().DrainIo();
    for (uint32_t i = 0; i < 8; ++i) {
      CHECK(Objects().RemoveIoCompletion(g, port, kKey, kApc, kPortIosb, &zero) == 0 && g.Load32(kApc) == i + 1);
    }
    CHECK(Bytes(3, kBuffers, 0, 0x30000) && Bytes(3, kBuffers + 0x41000, 0x100, 0x100));
    CHECK(Objects().Close(file) == 0 && Objects().Close(port) == 0);
  }

  // The thread an APC goes to stays referenced until the APC is queued: a thread that ends with its read in flight keeps
  // its KTHREAD block, so no new object takes that address and the late APC cannot land on another thread.
  {
    const uint32_t probe = Objects().AllocateObject(0x200, true);
    Objects().ReferenceObject(probe);
    Objects().DereferenceObject(g, probe);
    const uint32_t again = Objects().AllocateObject(0x200, true);
    CHECK(again == probe);  // the heap gives a freed block's address back: what the reference must prevent
    const uint32_t thread = again;
    Objects().ReferenceObject(thread);  // the thread's own reference
    const uint32_t file = Open(3, true), event = Event();
    Files().HoldIo(true);
    g.Store64(kOffsets, 0);
    bool queued = false;
    CHECK(Files().ReadFileOverlapped(g, file, event, {0x82001000, 0x77, thread}, kIosb, kBuffers, 0x1000, kOffsets, queued) ==
              kStatusPending && queued);
    Objects().DereferenceObject(g, thread);  // the thread ends
    const uint32_t next = Objects().AllocateObject(0x200, true);
    CHECK(next != thread);
    const size_t apcs = Threads().PendingApcs(thread);
    Files().HoldIo(false);
    Files().DrainIo();
    CHECK(Threads().PendingApcs(thread) == apcs + 1 && Signalled(event));
    Objects().ReferenceObject(next);
    Objects().DereferenceObject(g, next);
    CHECK(Objects().Close(file) == 0 && Objects().Close(event) == 0);
  }

  CHECK(Files().CancelIo(0x1234) == kStatusInvalidHandle);
  CHECK(Files().reads_in_flight() == 0);
  std::printf("sys_async_io_tests: %llu reads went to the I/O threads\n", (unsigned long long)Files().reads_queued());
  SetGuestWriteHook(nullptr, nullptr);
  Files().Reset();
  fs::remove_all(root, ec);
}

}  // namespace

int main() {
  Tests();
  std::printf("sys_async_io_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
