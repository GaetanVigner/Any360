// sys_memory_bench: NtAllocateVirtualMemory / NtFreeVirtualMemory and MmAllocatePhysicalMemoryEx / MmFreePhysicalMemory,
// the reference runtime's `__imp__<name>` against Any360's adapter, both through the PowerPC ABI on a guest thread of the
// reference runtime (tool mode). Any360's manager shares the address space with the runtime as a title's host sets it:
// each range it hands out is reserved and committed in the runtime's heap first and released there when released.
//
//   fresh      pages no call has committed before (each row keeps what it allocates)
//   recycled   the same pages again: allocate, free, allocate
//
// "+ write" adds one byte written in every 4 KB page of the block. Times are medians of single calls, read on the time
// stamp counter and scaled against steady_clock. The runtime's
// share of Any360's time (the claim and the release in its heap) is measured in a pass of its own, with timers inside
// the two callbacks, and printed under each Any360 row (fresh rows are timed with them on). "free after write" is the free of the "+ write" pass. "batched"
// is the time of 256 frees in a row divided by 256, for the blocks a single timer read is too coarse for.
//
//   sys_memory_bench [rows]   (rows: only those whose name holds this text)
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>

#include <x86intrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/exports.h"
#include "any360/sys/guest.h"
#include "any360/sys/memory.h"

#define MEMORY_CALLS(X) X(NtAllocateVirtualMemory) X(NtFreeVirtualMemory) X(MmAllocatePhysicalMemoryEx) X(MmFreePhysicalMemory)
#define REFERENCE(name) extern "C" void __imp__##name(PPCContext& ctx, uint8_t* base);
MEMORY_CALLS(REFERENCE)

namespace {

namespace sys = any360::sys;
using sys::AllocCounts;
using sys::Guest;
using sys::ThreadAllocations;
using Function = void (*)(PPCContext&, uint8_t*);
using Clock = std::chrono::steady_clock;

constexpr uint32_t kEntry = 0x82000000;

struct Side {
  const char* name;
  bool any360;
#define FIELD(name) Function name;
  MEMORY_CALLS(FIELD)
#undef FIELD
};

Function Native(const char* name) {
  for (unsigned i = 0; i < sys::kExportCount; ++i) {
    if (!std::strcmp(sys::kExports[i].name, name)) return sys::kExports[i].function;
  }
  std::printf("sys_memory_bench: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

Side g_reference, g_native;
const char* g_only = nullptr;
std::atomic<bool> g_done{false};
int g_failures = 0;
uint32_t g_io = 0;

double g_ns_per_tick = 0;
double g_claim_ns = 0, g_release_ns = 0;
bool g_time_shared = false;

uint64_t Now() { return __rdtsc(); }
double Ns(uint64_t ticks) { return double(ticks) * g_ns_per_tick; }
void Calibrate() {
  const auto start = Clock::now();
  const uint64_t first = Now();
  while (Clock::now() - start < std::chrono::milliseconds(200)) {
  }
  g_ns_per_tick = std::chrono::duration<double, std::nano>(Clock::now() - start).count() / double(Now() - first);
}

void ImportRuntimeRange(uint32_t low, uint32_t size) {
  auto* memory = rex::Runtime::instance()->memory();
  const uint64_t end = uint64_t(low) + size;
  for (uint64_t address = low; address < end;) {
    rex::memory::BaseHeap* heap = memory->LookupHeap(uint32_t(address));
    rex::memory::HeapAllocationInfo info{};
    if (!heap || !heap->QueryRegionInfo(uint32_t(address), &info) || !info.region_size) {
      address += 0x1000;
      continue;
    }
    if (info.state) sys::Memory().MarkForeign(uint32_t(address), uint32_t(std::min<uint64_t>(info.region_size, end - address)));
    address += info.region_size;
  }
}

bool Claim(uint32_t address, uint32_t size, uint32_t, void*) {
  const uint64_t start = g_time_shared ? Now() : 0;
  rex::memory::BaseHeap* heap = rex::Runtime::instance()->memory()->LookupHeap(address);
  const bool claimed = !heap || heap->AllocFixed(address, size, heap->page_size(),
                                                 rex::memory::kMemoryAllocationReserve | rex::memory::kMemoryAllocationCommit,
                                                 rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite);
  if (!claimed) ImportRuntimeRange(address, size);
  if (g_time_shared) g_claim_ns += Ns(Now() - start);
  return claimed;
}

void Release(uint32_t address, void*) {
  const uint64_t start = g_time_shared ? Now() : 0;
  if (rex::memory::BaseHeap* heap = rex::Runtime::instance()->memory()->LookupHeap(address)) heap->Release(address);
  if (g_time_shared) g_release_ns += Ns(Now() - start);
}

uint32_t Call(Function f, PPCContext& ctx, uint8_t* base, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0, uint32_t d = 0,
              uint32_t e = 0, uint32_t f6 = 0) {
  ctx.r3.u64 = a, ctx.r4.u64 = b, ctx.r5.u64 = c, ctx.r6.u64 = d;
  ctx.r7.u64 = e, ctx.r8.u64 = f6;
  f(ctx, base);
  return ctx.r3.u32;
}

enum class Kind { kVirtual, kCommit, kPhysical };
struct Row {
  Kind kind;
  uint32_t size;
  uint32_t type;  // NtAllocateVirtualMemory's allocation type
  const char* label;
};

constexpr uint32_t kCommit = sys::kMemCommit, kReserve = sys::kMemReserve, kNoZero = sys::kMemNoZero,
                   kLarge = sys::kMemLargePages;

std::string Size(uint32_t size) {
  return size >= 0x100000 ? std::to_string(size >> 20) + " MB" : std::to_string(size >> 10) + " KB";
}

std::string Name(const Row& row, const char* call, const char* state) {
  std::string name = std::string(call) + " " + Size(row.size) + " " + state;
  if (*row.label) name += std::string(", ") + row.label;
  return name;
}

uint32_t Allocate(const Side& side, PPCContext& ctx, uint8_t* base, const Row& row, uint32_t at) {
  const Guest g{base};
  if (row.kind == Kind::kPhysical) {
    return Call(side.MmAllocatePhysicalMemoryEx, ctx, base, 0, row.size, sys::kPageReadWrite, 0, 0xFFFFFFFF, 0);
  }
  g.Store32(g_io, at);
  g.Store32(g_io + 4, row.size);
  const uint32_t status = Call(side.NtAllocateVirtualMemory, ctx, base, g_io, g_io + 4, row.type, sys::kPageReadWrite, 0);
  return status ? 0 : g.Load32(g_io);
}

void Free(const Side& side, PPCContext& ctx, uint8_t* base, const Row& row, uint32_t address) {
  const Guest g{base};
  if (row.kind == Kind::kPhysical) {
    Call(side.MmFreePhysicalMemory, ctx, base, 0, address);
    return;
  }
  g.Store32(g_io, address);
  g.Store32(g_io + 4, row.kind == Kind::kCommit ? row.size : 0);
  const uint32_t type = row.kind == Kind::kCommit ? sys::kMemDecommit : sys::kMemRelease;
  if (Call(side.NtFreeVirtualMemory, ctx, base, g_io, g_io + 4, type, 0)) ++g_failures;
}

// A reservation of `bytes` the fixed-base commit rows commit into.
uint32_t Reservation(const Side& side, PPCContext& ctx, uint8_t* base, uint32_t bytes) {
  const Row reserve{Kind::kVirtual, bytes, kReserve, ""};
  const uint32_t address = Allocate(side, ctx, base, reserve, 0);
  if (!address) ++g_failures;
  return address;
}

void Touch(uint8_t* base, uint32_t address, uint32_t size) {
  for (uint32_t i = 0; i < size; i += 0x1000) *reinterpret_cast<volatile uint8_t*>(base + address + i) = 1;
}

struct Times {
  double alloc = 0, free = 0, written = 0, claim = 0, release = 0, bytes = 0, allocations = 0, free_bytes = 0,
         free_allocations = 0;
};

double Median(std::vector<double>& v) {
  if (v.empty()) return 0;
  std::nth_element(v.begin(), v.begin() + ptrdiff_t(v.size() / 2), v.end());
  return v[v.size() / 2];
}

// `count` calls that each take pages no call has had: nothing is freed.
Times Fresh(const Side& side, PPCContext& ctx, uint8_t* base, const Row& row, bool write) {
  const uint32_t count = std::clamp<uint32_t>(0x1000000 / row.size, 2, 256);
  const uint32_t region = row.kind == Kind::kCommit ? Reservation(side, ctx, base, count * row.size) : 0;
  std::vector<double> alloc, written;
  alloc.reserve(count), written.reserve(count);
  Times t;
  uint64_t bytes = 0, allocations = 0;
  g_claim_ns = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const AllocCounts before = ThreadAllocations();
    const uint64_t start = Now();
    const uint32_t address = Allocate(side, ctx, base, row, region ? region + i * row.size : 0);
    const uint64_t allocated = Now();
    const AllocCounts spent = ThreadAllocations() - before;
    bytes += spent.bytes, allocations += spent.count;
    if (!address) {
      ++g_failures;
      break;
    }
    if (write) Touch(base, address, row.size);
    alloc.push_back(Ns(allocated - start));
    written.push_back(Ns(Now() - start));
  }
  t.alloc = Median(alloc), t.written = Median(written);
  t.claim = g_claim_ns / count;
  t.bytes = double(bytes) / count, t.allocations = double(allocations) / count;
  return t;
}

Times Recycled(const Side& side, PPCContext& ctx, uint8_t* base, const Row& row, bool write) {
  const uint32_t count = std::clamp<uint32_t>(0x10000000 / row.size, 24, 2000);
  const uint32_t region = row.kind == Kind::kCommit ? Reservation(side, ctx, base, row.size + 0x10000) : 0;
  std::vector<double> alloc, free, written;
  alloc.reserve(count), free.reserve(count), written.reserve(count);
  Times t;
  uint64_t bytes = 0, allocations = 0, free_bytes = 0, free_allocations = 0;
  for (uint32_t i = 0; i < count + 4; ++i) {
    if (i == 4) g_claim_ns = g_release_ns = 0, bytes = allocations = free_bytes = free_allocations = 0;
    const AllocCounts before = ThreadAllocations();
    const uint64_t start = Now();
    const uint32_t address = Allocate(side, ctx, base, row, region);
    const uint64_t allocated = Now();
    const AllocCounts spent = ThreadAllocations() - before;
    if (!address) {
      ++g_failures;
      break;
    }
    if (write) Touch(base, address, row.size);
    const uint64_t touched = Now();
    const AllocCounts before_free = ThreadAllocations();
    const uint64_t freeing = Now();
    Free(side, ctx, base, row, address);
    const uint64_t freed = Now();
    const AllocCounts spent_free = ThreadAllocations() - before_free;
    bytes += spent.bytes, allocations += spent.count;
    free_bytes += spent_free.bytes, free_allocations += spent_free.count;
    if (i < 4) continue;
    alloc.push_back(Ns(allocated - start));
    written.push_back(Ns(touched - start));
    free.push_back(Ns(freed - freeing));
  }
  if (region) {
    const Row reserve{Kind::kVirtual, row.size + 0x10000, kReserve, ""};
    Free(side, ctx, base, reserve, region);
  }
  t.alloc = Median(alloc), t.free = Median(free), t.written = Median(written);
  t.claim = g_claim_ns / count, t.release = g_release_ns / count;
  t.bytes = double(bytes) / count, t.allocations = double(allocations) / count;
  t.free_bytes = double(free_bytes) / count, t.free_allocations = double(free_allocations) / count;
  return t;
}

// `count` blocks allocated, then freed in the order they came: the mean time of a free.
double BatchedFree(const Side& side, PPCContext& ctx, uint8_t* base, const Row& row, AllocCounts& per_round) {
  constexpr uint32_t kCount = 256, kRounds = 25;
  std::vector<uint32_t> blocks(kCount);
  std::vector<double> rounds;
  rounds.reserve(kRounds);
  for (uint32_t round = 0; round < kRounds; ++round) {
    for (uint32_t& block : blocks) {
      block = Allocate(side, ctx, base, row, 0);
      if (!block) {
        ++g_failures;
        return 0;
      }
    }
    const AllocCounts before = ThreadAllocations();
    const uint64_t start = Now();
    for (const uint32_t block : blocks) Free(side, ctx, base, row, block);
    rounds.push_back(Ns(Now() - start) / kCount);
    const AllocCounts spent = ThreadAllocations() - before;
    per_round.count += spent.count, per_round.bytes += spent.bytes;
  }
  return Median(rounds);
}

void Print(const std::string& name, double original, double ours, double bytes, double allocations) {
  std::printf("  %-64s | %11.1f | %11.1f %9.1f %7.2f | %8.2fx\n", name.c_str(), original, ours, bytes, allocations,
              original / ours);
}

const char* Call(const Row& row, bool free) {
  if (row.kind == Kind::kPhysical) return free ? "MmFreePhysicalMemory" : "MmAllocatePhysicalMemoryEx";
  return free ? "NtFreeVirtualMemory" : "NtAllocateVirtualMemory";
}

bool Wanted(const Row& row, const char* state) { return !g_only || Name(row, Call(row, false), state).find(g_only) != std::string::npos; }

void Entry(PPCContext& ctx, uint8_t* base) {
  auto* memory = rex::Runtime::instance()->memory();
  g_io = memory->SystemHeapAlloc(0x1000, 0x1000);
  Calibrate();
  sys::Memory().SetSharedOwner({&Claim, &Release, nullptr});

  std::vector<Row> rows;
  for (const uint32_t size : {0x10000u, 0x100000u, 0x1000000u}) {
    rows.push_back({Kind::kVirtual, size, kReserve | kCommit, ""});
    rows.push_back({Kind::kVirtual, size, kReserve | kCommit | kNoZero, "no zero"});
    rows.push_back({Kind::kVirtual, size, kReserve | kCommit | kLarge, "64 KB pages"});
    rows.push_back({Kind::kVirtual, size, kReserve, "reserve only"});
  }
  for (const uint32_t size : {0x1000u, 0x10000u, 0x100000u, 0x1000000u}) {
    rows.push_back({Kind::kCommit, size, kCommit, "commit at a base"});
    rows.push_back({Kind::kPhysical, size, 0, ""});
  }

  std::printf("sys_memory_bench: medians of single calls through the PowerPC ABI; the reference's host allocations are not "
              "seen by the meter (its heap is in its DLL)\n");
  std::printf("  %-64s | %11s | %11s %9s %7s | %9s\n", "call", "original", "Any360", "B/call", "allocs", "speed");
  for (const bool write : {false, true}) {
    for (const Row& row : rows) {
      if (!Wanted(row, "fresh") || (write && !(row.type & kCommit) && row.kind != Kind::kPhysical)) continue;
      const Times original = Fresh(g_reference, ctx, base, row, write);
      g_time_shared = true;
      const Times ours = Fresh(g_native, ctx, base, row, write);
      g_time_shared = false;
      const std::string name = Name(row, Call(row, false), "fresh");
      Print(write ? name + " + write" : name, write ? original.written : original.alloc, write ? ours.written : ours.alloc,
            ours.bytes, ours.allocations);
      std::printf("      the runtime's claim %.1f ns of it\n", ours.claim);
    }
  }
  for (const Row& row : rows) {
    if (!Wanted(row, "recycled")) continue;
    const bool commits = (row.type & kCommit) || row.kind == Kind::kPhysical;
    for (const bool write : {false, true}) {
      if (write && !commits) continue;
      const Times original = Recycled(g_reference, ctx, base, row, write);
      const Times ours = Recycled(g_native, ctx, base, row, write);
      g_time_shared = true;
      const Times split = Recycled(g_native, ctx, base, row, write);
      g_time_shared = false;
      const std::string name = Name(row, Call(row, false), "recycled");
      if (write) {
        Print(name + " + write", original.written, ours.written, ours.bytes, ours.allocations);
        Print(Name(row, Call(row, true), "recycled") + ", free after write", original.free, ours.free, ours.free_bytes,
              ours.free_allocations);
        continue;
      }
      Print(name, original.alloc, ours.alloc, ours.bytes, ours.allocations);
      std::printf("      the runtime's claim %.1f ns of it\n", split.claim);
      Print(Name(row, Call(row, true), "recycled"), original.free, ours.free, ours.free_bytes, ours.free_allocations);
      std::printf("      the runtime's release %.1f ns of it\n", split.release);
      if (row.size <= 0x10000 && row.kind != Kind::kCommit) {
        AllocCounts reference_spent{}, native_spent{};
        const double reference_free = BatchedFree(g_reference, ctx, base, row, reference_spent);
        const double native_free = BatchedFree(g_native, ctx, base, row, native_spent);
        Print(Name(row, Call(row, true), "recycled") + ", batched", reference_free, native_free,
              double(native_spent.bytes) / (25 * 256), double(native_spent.count) / (25 * 256));
      }
    }
  }
  std::printf("sys_memory_bench: done, %d failed calls\n", g_failures);
}

void EntryAndSignal(PPCContext& ctx, uint8_t* base) {
  Entry(ctx, base);
  g_done = true;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc > 1) g_only = argv[1];
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360-sys-memory-bench";
  std::filesystem::create_directories(root);
  rex::Runtime runtime(root);
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != 0) {
    std::printf("sys_memory_bench: the reference runtime did not set up\n");
    return 2;
  }
  g_reference = {"original", false,
#define TAKE(name) &__imp__##name,
                 MEMORY_CALLS(TAKE)
#undef TAKE
  };
  g_native = {"Any360", true,
#define TAKE(name) Native(#name),
              MEMORY_CALLS(TAKE)
#undef TAKE
  };
  auto* dispatcher = runtime.function_dispatcher();
  if (!dispatcher->InitializeFunctionTable(kEntry, 0x10000, kEntry, 0x20000, true) ||
      !dispatcher->SetFunction(kEntry, &EntryAndSignal)) {
    std::printf("sys_memory_bench: cannot register the entry function\n");
    return 2;
  }
  auto thread = rex::system::make_object<rex::system::XThread>(runtime.kernel_state(), 256 * 1024, 0, kEntry, 0, 0, true, true);
  if (thread->Create() != 0) {
    std::printf("sys_memory_bench: cannot create the guest thread\n");
    return 2;
  }
  const auto deadline = Clock::now() + std::chrono::minutes(5);
  while (!g_done && Clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  std::fflush(stdout);
  std::_Exit(!g_done ? 3 : g_failures ? 1 : 0);
}
