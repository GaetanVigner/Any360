#include "title.h"

#include <rex/ppc.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <mutex>
#include <thread>
#include <vector>

#include "any360/sys/activity.h"
#include "any360/sys/audio.h"
#include "any360/sys/exports.h"
#include "any360/sys/files.h"
#include "any360/sys/graphics.h"
#include "any360/sys/guest.h"
#include "any360/sys/guest_writes.h"
#include "any360/sys/memory.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/xam.h"
#include "gpu.h"
#include "guest_space.h"
#include "xma_voices.h"
#include "kernel_calls.h"
#include "load_calls.h"
#if ANY360_BENCH_XMA
#include "any360/sys/xma.h"
#endif
#include "stream.h"

namespace any360::bench {

namespace {

using Fn = void (*)(PPCContext& ctx, uint8_t* base);
using Clock = std::chrono::steady_clock;

// Guest addresses of the title's code (the dispatcher's table) and data (the image's data section).
constexpr uint32_t kMainEntry = 0x82000000, kRenderEntry = 0x82000010, kWorkerEntry = 0x82000020,
                   kAudioEntry = 0x82000030, kInterruptEntry = 0x82000040, kJobWorkerEntry = 0x82000050,
                   kTimerEntry = 0x82000060;
constexpr uint32_t kData = 0x83000000, kKernelHeap = 0x88000000, kKernelHeapSize = 16 << 20;
constexpr uint32_t kMaxWorkers = 4;
constexpr uint32_t kGpuRegisterRbWptr = 0x01C5;

// The data section: kernel objects and the title's words, at fixed offsets from kData.
enum : uint32_t {
  kEvJobStart = kData + 0x000,   // kMaxWorkers KEVENTs (16 bytes)
  kEvJobDone = kData + 0x100,    // kMaxWorkers KEVENTs
  kSemQueued = kData + 0x200,    // KSEMAPHORE (20 bytes): frames ready for the render thread
  kSemSlots = kData + 0x220,     // KSEMAPHORE: object slot buffers free for the main thread
  kCritical = kData + 0x240,     // RTL_CRITICAL_SECTION (28 bytes)
  kDoneArray = kData + 0x280,    // kMaxWorkers pointers to the job done events
  kHandles = kData + 0x2C0,      // thread handles: render, workers
  kAudioClient = kData + 0x300,  // {callback, argument}
  kAudioDriver = kData + 0x308,
  kZeroInterval = kData + 0x310,  // 64-bit 0: a delay that yields
  kSwapArgs = kData + 0x320,      // VdSwap's pointers' targets: front buffer, format, colour space, width, height
  kFetch = kData + 0x340,         // the front buffer's fetch constant (6 dwords)
  kAllocBase = kData + 0x360,     // NtAllocateVirtualMemory's in/out words
  kAllocSize = kData + 0x364,
  kAudioBuffer = kData + 0x1000,  // 6 x 256 floats
  kSlotsPointer = kData + 0x3000,
  // stream: a path (OBJECT_ATTRIBUTES, ANSI_STRING, its text), a file's network open information, the reads' I/O status
  // blocks and offsets, the handles (pack files, completion port, events), the completion's outputs and timeout, the
  // LDI context's words.
  kStreamAttributes = kData + 0x4000, kStreamString = kData + 0x4010, kStreamName = kData + 0x4020,
  kStreamInfo = kData + 0x4100, kStreamIosb = kData + 0x4140, kStreamOffsets = kData + 0x4180,
  kStreamFileA = kData + 0x41C0, kStreamFileB = kData + 0x41C4, kStreamPort = kData + 0x41C8, kStreamEvents = kData + 0x41D0,
  kStreamLevel = kData + 0x41D8, kStreamKey = kData + 0x41E0, kStreamApc = kData + 0x41E4, kStreamTimeout = kData + 0x41E8,
  kStreamPortInfo = kData + 0x41F0, kStreamLdiBlock = kData + 0x4200, kStreamLdiConfig = kData + 0x4204,
  kStreamLdiSourceMin = kData + 0x420C, kStreamLdiHandle = kData + 0x4210, kStreamLdiSize = kData + 0x4214,
  kStreamMiscIosb = kData + 0x4220,
  // jobs: the ring (its spin lock, head, tail, job numbers), the critical sections, the read/write lock, the frame's
  // table, the done count and event, handles (semaphore, timer, threads), the TLS slot, the timer's times, the workers'
  // virtual allocation words, the results.
  kJobSpin = kData + 0x5000, kJobHead = kData + 0x5004, kJobTail = kData + 0x5008, kJobRing = kData + 0x5100,
  kJobCritical = kData + 0x5200, kJobStatsCritical = kData + 0x5240, kJobRwLock = kData + 0x5280, kJobTable = kData + 0x5300,
  kJobDone = kData + 0x5304, kJobStats = kData + 0x5308, kEvJobsDone = kData + 0x5310, kJobSemaphore = kData + 0x5320,
  kJobTimer = kData + 0x5324, kJobTls = kData + 0x5328, kJobTimerDue = kData + 0x5330, kJobTimerLimit = kData + 0x5338,
  kJobDelay = kData + 0x5340, kJobHandles = kData + 0x5360, kJobAlloc = kData + 0x5400, kJobResults = kData + 0x5500,
};
constexpr uint32_t kMaxImports = 192;

struct Title {
  std::chrono::steady_clock::time_point started{}, first_frame{}, measured{};
  TitleOptions o;
  City city{CityOptions{}};
  CityMemory mem;
  uint8_t* base = nullptr;
  Fn imports[kMaxImports] = {};
  uint32_t ring = 0, ring_physical = 0, ring_dwords = 0, write_back = 0, fence = 0, fence_physical = 0;
  uint32_t command_buffers[2] = {}, command_physical[2] = {}, front = 0;
  uint32_t slots[2] = {};  // the object slot buffers (virtual)
  std::atomic<uint32_t> job_frame{0}, render_frame{0}, produced{0};
  std::atomic<bool> stop{false}, quit{false}, finished{false};
  uint64_t audio_sample = 0;
  std::atomic<uint64_t> audio_frames{0};  // frames the audio client submitted
  double audio_callback_ns = 0;
  // xma: the voices, rendered by the audio callback until the main thread asks it to stop.
  XmaVoices voices;
  std::atomic<bool> xma_stop{false}, xma_stopped{false}, xma_failed{false};
  LoadCalls load;  // the load scene's calls, made by the main thread before the first frame
  XdkCalls xdk;  // the xdk scene's calls, made by the main thread each frame
  KernelCalls kernel;  // the kernel scene's calls, made by the main thread each frame
  bool kernel_failed = false;
  std::atomic<uint64_t> calls{0};
  uint64_t pm4_hash = 0xCBF29CE484222325ull, pm4_dwords = 0;
  double main_ns = 0, render_ns = 0;
  std::atomic<uint64_t> vblanks{0};
  std::vector<uint32_t> written;
  // Where each title thread is (main, render, workers): the wait it is in, or "running".
  std::atomic<const char*> sites[2 + kMaxWorkers] = {};
  // msaa: the occlusion queries read (GetData-style), a frame later when the GPU had answered, else two.
  uint64_t queries_read = 0, queries_answered_next_frame = 0, query_samples = 0, query_frames = 0, query_polls = 0;
  uint64_t memexport_frames = 0, memexport_wrong = 0;
  uint64_t exports_frames = 0, exports_wrong_b = 0, exports_wrong_c = 0, exports_wrong_cpu = 0, exports_wrong_a = 0;
  uint32_t exports_marker = 0;  // exports: the marker's virtual address (CityMemory::exports_marker)
  uint64_t xs_frames = 0, xs_wrong = 0, xs_wrong_guard = 0, xs_wrong_drawn = 0;
  uint32_t texture_virtual[kTextureCount] = {};
  // stream: the pack's entries, the staging buffer (an entry's LZX chunks), the blob pools, the LDI scratch.
  std::vector<StreamEntry> entries;
  uint32_t staging = 0, pools[2] = {}, ldi_scratch = 0, transfer = 0;
  uint64_t stream_hash = 0xCBF29CE484222325ull;
  uint64_t file_ns_at_measure = 0, host_reads_at_measure = 0;
  TitleResult stream;  // its stream_* figures
  // jobs: the workers' scratch blocks, the frame published, the stop flag, counts, the folded results.
  uint32_t job_scratch[8] = {};
  std::atomic<uint32_t> job_frame_published{0};
  std::atomic<bool> jobs_stop{false};
  std::atomic<uint64_t> jobs_done{0}, job_failures{0}, job_spin_misses{0}, job_try_misses{0}, timer_ticks{0};
  uint64_t jobs_hash = 0xCBF29CE484222325ull;
  // Every system call's count and ns (call_stats).
  std::atomic<uint64_t> call_count[kMaxImports] = {}, call_ns[kMaxImports] = {};
  std::string error;
};
Title* g_title = nullptr;

constexpr uint32_t kMainSite = 0, kRenderSite = 1, kWorkerSite = 2;
class Site {
 public:
  Site(uint32_t slot, const char* what) : slot_(slot) { g_title->sites[slot_].store(what, std::memory_order_relaxed); }
  ~Site() { g_title->sites[slot_].store("running", std::memory_order_relaxed); }

 private:
  uint32_t slot_;
};
bool TraceOn() {
  char* value = nullptr;
  size_t size = 0;
  const bool on = _dupenv_s(&value, &size, "ANY360_BENCH_TRACE") == 0 && value;
  std::free(value);
  return on;
}
const bool g_trace = TraceOn();
void Trace(const char* what, uint32_t value) {
  if (g_trace) std::fprintf(stderr, "trace: %s %u\n", what, value), std::fflush(stderr);
}

enum Import : uint32_t {
  kNtAllocateVirtualMemory, kNtFreeVirtualMemory, kMmAllocatePhysicalMemoryEx, kMmGetPhysicalAddress, kExCreateThread,
  kKeInitializeEvent, kKeSetEvent, kKeWaitForSingleObject, kKeWaitForMultipleObjects, kKeInitializeSemaphore,
  kKeReleaseSemaphore, kKeDelayExecutionThread, kNtWaitForSingleObjectEx, kNtClose, kRtlInitializeCriticalSection,
  kRtlEnterCriticalSection, kRtlLeaveCriticalSection, kVdInitializeEngines, kVdInitializeRingBuffer,
  kVdEnableRingBufferRPtrWriteBack, kVdSetGraphicsInterruptCallback, kVdSwap, kXAudioRegisterRenderDriverClient,
  kXAudioUnregisterRenderDriverClient, kXAudioSubmitRenderDriverFrame, kKeQueryPerformanceFrequency, kNtCreateFile, kNtReadFile,
  kNtWriteFile, kNtSetInformationFile, kNtQueryFullAttributesFile, kNtCreateEvent, kNtWaitForMultipleObjectsEx,
  kNtCreateIoCompletion, kNtRemoveIoCompletion, kLDICreateDecompression, kLDIDecompress, kLDIResetDecompression,
  kLDIDestroyDecompression, kKeTryToAcquireSpinLockAtRaisedIrql, kKeAcquireSpinLockAtRaisedIrql,
  kKeReleaseSpinLockFromRaisedIrql, kRtlTryEnterCriticalSection, kRtlInitializeCriticalSectionAndSpinCount,
  kExInitializeReadWriteLock, kExAcquireReadWriteLockShared, kExAcquireReadWriteLockExclusive, kExReleaseReadWriteLock,
  kKeTlsAlloc, kKeTlsGetValue, kKeTlsSetValue, kExAllocatePool, kExFreePool, kNtCreateTimer, kNtSetTimerEx,
  kNtCreateSemaphore, kNtReleaseSemaphore, kXmaFirst,
  kKernelFirst = kXmaFirst + XmaVoices::kImportCount,
  kLoadFirst = kKernelFirst + KernelCalls::kImportCount,
  kImportCount = kLoadFirst + LoadCalls::kImportCount
};
const char* const kImportNames[kXmaFirst] = {
    "NtAllocateVirtualMemory", "NtFreeVirtualMemory", "MmAllocatePhysicalMemoryEx", "MmGetPhysicalAddress", "ExCreateThread",
    "KeInitializeEvent", "KeSetEvent", "KeWaitForSingleObject", "KeWaitForMultipleObjects", "KeInitializeSemaphore",
    "KeReleaseSemaphore", "KeDelayExecutionThread", "NtWaitForSingleObjectEx", "NtClose", "RtlInitializeCriticalSection",
    "RtlEnterCriticalSection", "RtlLeaveCriticalSection", "VdInitializeEngines", "VdInitializeRingBuffer",
    "VdEnableRingBufferRPtrWriteBack", "VdSetGraphicsInterruptCallback", "VdSwap", "XAudioRegisterRenderDriverClient",
    "XAudioUnregisterRenderDriverClient", "XAudioSubmitRenderDriverFrame", "KeQueryPerformanceFrequency", "NtCreateFile",
    "NtReadFile", "NtWriteFile", "NtSetInformationFile", "NtQueryFullAttributesFile", "NtCreateEvent",
    "NtWaitForMultipleObjectsEx", "NtCreateIoCompletion", "NtRemoveIoCompletion", "LDICreateDecompression", "LDIDecompress",
    "LDIResetDecompression", "LDIDestroyDecompression", "KeTryToAcquireSpinLockAtRaisedIrql", "KeAcquireSpinLockAtRaisedIrql",
    "KeReleaseSpinLockFromRaisedIrql", "RtlTryEnterCriticalSection", "RtlInitializeCriticalSectionAndSpinCount",
    "ExInitializeReadWriteLock", "ExAcquireReadWriteLockShared", "ExAcquireReadWriteLockExclusive", "ExReleaseReadWriteLock",
    "KeTlsAlloc", "KeTlsGetValue", "KeTlsSetValue", "ExAllocatePool", "ExFreePool", "NtCreateTimer", "NtSetTimerEx",
    "NtCreateSemaphore", "NtReleaseSemaphore"};
static_assert(kImportCount <= kMaxImports);
const char* ImportName(uint32_t i) {
  return i < kXmaFirst      ? kImportNames[i]
         : i < kKernelFirst ? XmaVoices::kImportNames[i - kXmaFirst]
         : i < kLoadFirst   ? KernelCalls::kImportNames[i - kKernelFirst]
                            : LoadCalls::kImportNames[i - kLoadFirst];
}

sys::Guest G() { return sys::Guest{g_title->base}; }

// A system call as an import thunk makes it: the arguments in r3 onwards (the 9th and 10th in the caller's frame),
// the export run on the caller's context, r3 returned.
uint64_t Call(PPCContext& ctx, Import import, std::initializer_list<uint64_t> args, std::initializer_list<uint32_t> stack = {}) {
  PPCRegister* const r[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  uint32_t i = 0;
  for (uint64_t v : args) r[i++]->u64 = v;
  const uint32_t frame = stack.size() ? 0x80 : 0;
  ctx.r1.u32 -= frame;
  i = 0;
  for (uint32_t v : stack) G().Store32(ctx.r1.u32 + 0x54 + 8 * i++, v);
  if (g_title->o.call_stats) {
    const auto start = std::chrono::steady_clock::now();
    g_title->imports[import](ctx, g_title->base);
    g_title->call_ns[import].fetch_add(uint64_t((std::chrono::steady_clock::now() - start).count()), std::memory_order_relaxed);
    g_title->call_count[import].fetch_add(1, std::memory_order_relaxed);
  } else {
    g_title->imports[import](ctx, g_title->base);
  }
  ctx.r1.u32 += frame;
  g_title->calls.fetch_add(1, std::memory_order_relaxed);
  return ctx.r3.u64;
}

// The voices' system calls, made as Call makes the title's.
uint32_t XmaCall(PPCContext& ctx, XmaVoices::Import import, std::initializer_list<uint32_t> args) {
  PPCRegister* const r[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  uint32_t i = 0;
  for (uint32_t v : args) r[i++]->u64 = v;
  const uint32_t index = uint32_t(kXmaFirst) + uint32_t(import);
  if (g_title->o.call_stats) {
    const auto start = std::chrono::steady_clock::now();
    g_title->imports[index](ctx, g_title->base);
    g_title->call_ns[index].fetch_add(uint64_t((std::chrono::steady_clock::now() - start).count()), std::memory_order_relaxed);
    g_title->call_count[index].fetch_add(1, std::memory_order_relaxed);
  } else {
    g_title->imports[index](ctx, g_title->base);
  }
  g_title->calls.fetch_add(1, std::memory_order_relaxed);
  return ctx.r3.u32;
}
LoadCalls::Call LoadCallsOf(PPCContext& ctx) {
  return [&ctx](LoadCalls::Import import, std::initializer_list<uint32_t> args, std::initializer_list<uint32_t> stack) {
    PPCRegister* const r[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
    uint32_t i = 0;
    for (uint32_t v : args) r[i++]->u64 = v;
    const uint32_t frame = stack.size() ? 0x80 : 0;
    ctx.r1.u32 -= frame;
    i = 0;
    for (uint32_t v : stack) G().Store32(ctx.r1.u32 + 0x54 + 8 * i++, v);
    const uint32_t index = uint32_t(kLoadFirst) + uint32_t(import);
    if (g_title->o.call_stats) {
      const auto start = std::chrono::steady_clock::now();
      g_title->imports[index](ctx, g_title->base);
      g_title->call_ns[index].fetch_add(uint64_t((std::chrono::steady_clock::now() - start).count()), std::memory_order_relaxed);
      g_title->call_count[index].fetch_add(1, std::memory_order_relaxed);
    } else {
      g_title->imports[index](ctx, g_title->base);
    }
    ctx.r1.u32 += frame;
    g_title->calls.fetch_add(1, std::memory_order_relaxed);
    return ctx.r3.u32;
  };
}
KernelCalls::Call KernelCallsOf(PPCContext& ctx) {
  return [&ctx](KernelCalls::Import import, std::initializer_list<uint32_t> args) {
    PPCRegister* const r[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
    uint32_t i = 0;
    for (uint32_t v : args) r[i++]->u64 = v;
    const uint32_t index = uint32_t(kKernelFirst) + uint32_t(import);
    if (g_title->o.call_stats) {
      const auto start = std::chrono::steady_clock::now();
      g_title->imports[index](ctx, g_title->base);
      g_title->call_ns[index].fetch_add(uint64_t((std::chrono::steady_clock::now() - start).count()), std::memory_order_relaxed);
      g_title->call_count[index].fetch_add(1, std::memory_order_relaxed);
    } else {
      g_title->imports[index](ctx, g_title->base);
    }
    g_title->calls.fetch_add(1, std::memory_order_relaxed);
    return ctx.r3.u32;
  };
}
XmaVoices::Call XmaCalls(PPCContext& ctx) {
  return [&ctx](XmaVoices::Import import, std::initializer_list<uint32_t> args) { return XmaCall(ctx, import, args); };
}

uint32_t AllocatePhysical(PPCContext& ctx, uint32_t bytes) {
  const uint32_t size = (bytes + 0xFFFF) & ~0xFFFFu;
  return uint32_t(Call(ctx, kMmAllocatePhysicalMemoryEx, {0, size, 0x20000004u /* read-write, 64 KB pages */, 0, 0xFFFFFFFF, 0x10000}));
}
uint32_t Physical(PPCContext& ctx, uint32_t address) { return uint32_t(Call(ctx, kMmGetPhysicalAddress, {address})); }
void Yield(PPCContext& ctx) { Call(ctx, kKeDelayExecutionThread, {1, 0, kZeroInterval}); }
uint64_t Fnv(uint64_t h, const uint8_t* p, size_t n) {
  for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}
double Ns(Clock::time_point a, Clock::time_point b) { return double(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count()); }

// stream: the pack and the level files on the title's cache: device (a host folder RunTitle mounts), the reads a frame
// makes from it, the LZX textures decompressed through LDI, the attribute and open churn.
constexpr uint32_t kStatusPending = 0x103, kGenericRead = 0x80000000u, kGenericWrite = 0x40000000u, kSynchronize = 0x100000;
constexpr uint32_t kShareRead = 1, kOpenExisting = 1, kOverwriteIf = 5, kSynchronousIo = 0x20, kNonDirectory = 0x40;
constexpr uint32_t kFileCompletionInformation = 30;
constexpr int64_t kStreamWaitLimit = -50000000;  // 5 s: only a read that never completes reaches it

uint32_t StreamPath(const char* name) {
  const size_t n = std::strlen(name);
  std::memcpy(G().host(kStreamName), name, n + 1);
  G().Store16(kStreamString, uint16_t(n));
  G().Store16(kStreamString + 2, uint16_t(n + 1));
  G().Store32(kStreamString + 4, kStreamName);
  G().Store32(kStreamAttributes, 0);
  G().Store32(kStreamAttributes + 4, kStreamString);
  G().Store32(kStreamAttributes + 8, 0);
  return kStreamAttributes;
}

uint64_t SizeOf(PPCContext& ctx, const char* name) {
  if (Call(ctx, kNtQueryFullAttributesFile, {StreamPath(name), kStreamInfo}) != 0) return ~0ull;
  return G().Load64(kStreamInfo + 40);
}

// A file of the cache: device opened for reading (asynchronous: no FILE_SYNCHRONOUS_IO_*) or written whole.
uint32_t OpenStreamFile(PPCContext& ctx, const char* name, bool write, bool asynchronous) {
  const uint32_t access = write ? kGenericWrite | kSynchronize : kGenericRead | kSynchronize;
  const uint32_t options = kNonDirectory | (asynchronous ? 0 : kSynchronousIo);
  if (Call(ctx, kNtCreateFile, {kStreamLevel, access, StreamPath(name), kStreamMiscIosb, 0, 0x80, write ? 0u : kShareRead,
                                write ? kOverwriteIf : kOpenExisting},
           {options}) != 0) {
    return 0;
  }
  return G().Load32(kStreamLevel);
}

// `bytes` written to a new `name` through a guest buffer, the last piece last (a pack's trailer).
bool WriteStreamFile(PPCContext& ctx, const char* name, const std::vector<uint8_t>& bytes) {
  Title& t = *g_title;
  const uint32_t file = OpenStreamFile(ctx, name, true, false);
  if (!file) return false;
  bool ok = true;
  constexpr uint32_t kPiece = 0x100000;
  for (size_t at = 0; ok && at < bytes.size(); at += kPiece) {
    const uint32_t n = uint32_t(std::min<size_t>(kPiece, bytes.size() - at));
    std::memcpy(G().host(t.transfer), bytes.data() + at, n);
    G().Store64(kStreamOffsets, at);
    ok = Call(ctx, kNtWriteFile, {file, 0, 0, 0, kStreamMiscIosb, t.transfer, n, kStreamOffsets}) == 0 &&
         G().Load32(kStreamMiscIosb + 4) == n;
  }
  Call(ctx, kNtClose, {file});
  return ok;
}

const char* PackPath() {
  if (g_title->o.stream_uncompressed) return PreconvertedTextures() ? "cache:\\stream_converted_raw.pak" : "cache:\\stream_raw.pak";
  return PreconvertedTextures() ? "cache:\\stream_converted.pak" : "cache:\\stream.pak";
}

// The pack's header and trailer read back and parsed; false when the pack is missing, cut short or of another version.
bool ReadPackHeader(PPCContext& ctx) {
  Title& t = *g_title;
  const uint64_t size = SizeOf(ctx, PackPath());
  if (size == ~0ull || size < kPackHeaderBytes + kPackTrailerBytes) return false;
  const uint32_t file = OpenStreamFile(ctx, PackPath(), false, false);
  if (!file) return false;
  G().Store64(kStreamOffsets, 0);
  bool ok = Call(ctx, kNtReadFile, {file, 0, 0, 0, kStreamMiscIosb, t.transfer, kPackHeaderBytes, kStreamOffsets}) == 0;
  G().Store64(kStreamOffsets, size - kPackTrailerBytes);
  ok = ok && Call(ctx, kNtReadFile, {file, 0, 0, 0, kStreamMiscIosb, t.transfer + kPackHeaderBytes, kPackTrailerBytes,
                                     kStreamOffsets}) == 0;
  Call(ctx, kNtClose, {file});
  return ok && ParsePack(G().host(t.transfer), G().host(t.transfer + kPackHeaderBytes), size, t.entries);
}

bool SetUpStream(PPCContext& ctx) {
  Title& t = *g_title;
  t.staging = AllocatePhysical(ctx, kStreamBlobMaxBytes);
  for (uint32_t& pool : t.pools) pool = AllocatePhysical(ctx, kStreamBlobMaxBytes);
  t.ldi_scratch = AllocatePhysical(ctx, 0x10000);
  t.transfer = AllocatePhysical(ctx, 0x100000);
  // The pack and the level files, made once (by the title, through its file calls) and kept in the cache folder.
  if (!ReadPackHeader(ctx)) {
    std::string error;
    const std::vector<uint8_t> pack = BuildPack(error, t.o.stream_uncompressed);
    if (pack.empty()) return t.error = error, false;
    if (!WriteStreamFile(ctx, PackPath(), pack) || !ReadPackHeader(ctx)) return t.error = "the stream pack was not written", false;
    t.stream.stream_pack_made = true;
  }
  for (uint32_t i = 0; i < kLevelFiles; ++i) {
    char name[64];
    std::snprintf(name, sizeof name, "cache:\\level_%02u.bin", i);
    if (SizeOf(ctx, name) != kLevelFileBytes && !WriteStreamFile(ctx, name, LevelFile(i))) return t.error = "a level file was not written", false;
  }
  // The pack opened twice for asynchronous reads: the first signals an event a read, the second posts to a completion port.
  const uint32_t a = OpenStreamFile(ctx, PackPath(), false, true), b = OpenStreamFile(ctx, PackPath(), false, true);
  G().Store32(kStreamFileA, a);
  G().Store32(kStreamFileB, b);
  if (!a || !b || Call(ctx, kNtCreateIoCompletion, {kStreamPort, 0, 0, 0}) != 0) return t.error = "the stream pack was not opened", false;
  G().Store32(kStreamPortInfo, G().Load32(kStreamPort));
  G().Store32(kStreamPortInfo + 4, 2);
  if (Call(ctx, kNtSetInformationFile, {b, kStreamMiscIosb, kStreamPortInfo, 8, kFileCompletionInformation}) != 0) {
    return t.error = "the completion port was not associated", false;
  }
  for (uint32_t i = 0; i < 2; ++i) {
    if (Call(ctx, kNtCreateEvent, {kStreamEvents + 4 * i, 0, 1 /* synchronization */, 0}) != 0) return t.error = "no event", false;
  }
  G().Store64(kStreamTimeout, uint64_t(kStreamWaitLimit));
  // LDI: a context in the title's scratch memory, a 32 KiB window.
  G().Store32(kStreamLdiBlock, kLzxFrameBytes);
  G().Store32(kStreamLdiConfig, 1u << kLzxWindowBits);
  G().Store32(kStreamLdiConfig + 4, 1);
  if (Call(ctx, kLDICreateDecompression, {kStreamLdiBlock, kStreamLdiConfig, 0, 0, t.ldi_scratch, kStreamLdiSourceMin,
                                          kStreamLdiHandle}) != 0) {
    return t.error = "LDICreateDecompression failed", false;
  }
  return true;
}

uint64_t HashWords(uint64_t h, const uint8_t* p, uint32_t n) {
  for (uint32_t i = 0; i + 8 <= n; i += 8) {
    uint64_t w;
    std::memcpy(&w, p + i, 8);
    h = (h ^ w) * 0x100000001B3ull;
  }
  return h;
}

// A frame's streaming: its four entries read (the textures' on the event file, the blobs' on the completion port's),
// waited for, the LZX texture decompressed into its texture (none when the pack holds it decompressed), then a level's attributes, a missing file's, and a level
// file opened and closed.
void StreamFrame(PPCContext& ctx, uint32_t frame, bool measured) {
  Title& t = *g_title;
  TitleResult& r = t.stream;
  uint32_t destination[kStreamPerFrame];
  for (uint32_t slot = 0; slot < kStreamPerFrame; ++slot) {
    const StreamEntry& e = t.entries[StreamEntryIndex(frame, slot)];
    destination[slot] = e.kind == kStreamRawTexture ? t.texture_virtual[e.target] : e.kind == kStreamLzxTexture ? t.staging : t.pools[e.target];
    G().Store64(kStreamOffsets + 8 * slot, e.offset);
    G().Store64(kStreamIosb + 8 * slot, 0xFFFFFFFFFFFFFFFFull);
    const uint32_t file = G().Load32(slot < 2 ? kStreamFileA : kStreamFileB);
    const uint32_t event = slot < 2 ? G().Load32(kStreamEvents + 4 * slot) : 0;
    const Clock::time_point start = Clock::now();
    const uint32_t status = uint32_t(Call(ctx, kNtReadFile, {file, event, 0, slot, kStreamIosb + 8 * slot, destination[slot], e.stored,
                                                             kStreamOffsets + 8 * slot}));
    if (measured) r.stream_read_ns += uint64_t(Ns(start, Clock::now())), ++r.stream_reads, r.stream_bytes += e.stored;
    if (measured && status == kStatusPending) ++r.stream_pending;
    if (status != 0 && status != kStatusPending) ++r.stream_failures;
  }
  if (measured) r.stream_in_flight += sys::Files().reads_in_flight();
  {
    const Site site(kMainSite, "waiting for the stream's reads");
    const Clock::time_point start = Clock::now();
    if (Call(ctx, kNtWaitForMultipleObjectsEx, {2, kStreamEvents, 0 /* all */, 1, 0, kStreamTimeout}) != 0) ++r.stream_failures;
    for (uint32_t k = 0; k < 2; ++k) {
      if (Call(ctx, kNtRemoveIoCompletion, {G().Load32(kStreamPort), kStreamKey, kStreamApc, kStreamMiscIosb, kStreamTimeout}) != 0 ||
          G().Load32(kStreamKey) != 2 || G().Load32(kStreamApc) < 2) {
        ++r.stream_failures;
      }
    }
    if (measured) r.stream_wait_ns += uint64_t(Ns(start, Clock::now()));
  }
  for (uint32_t slot = 0; slot < kStreamPerFrame; ++slot) {
    const StreamEntry& e = t.entries[StreamEntryIndex(frame, slot)];
    if (G().Load32(kStreamIosb + 8 * slot) != 0 || G().Load32(kStreamIosb + 8 * slot + 4) != e.stored) ++r.stream_failures;
  }
  const StreamEntry& lzx = t.entries[StreamEntryIndex(frame, 1)];
  {
    const Clock::time_point start = Clock::now();
    const uint32_t handle = G().Load32(kStreamLdiHandle);
    Call(ctx, kLDIResetDecompression, {handle});
    uint32_t source = t.staging, to = t.texture_virtual[lzx.target];
    for (uint32_t c = 0; c < lzx.chunks; ++c) {
      uint16_t sizes[2];
      std::memcpy(sizes, G().host(source), 4);
      G().Store32(kStreamLdiSize, sizes[1]);
      if (Call(ctx, kLDIDecompress, {handle, source + 4, sizes[0], to, kStreamLdiSize}) != 0 || G().Load32(kStreamLdiSize) != sizes[1]) {
        ++r.stream_failures;
      }
      source += 4 + sizes[0], to += sizes[1];
    }
    if (measured) r.stream_decompress_ns += uint64_t(Ns(start, Clock::now())), r.stream_chunks += lzx.chunks;
  }
  if (t.o.hash_stream) {
    for (uint32_t slot = 0; slot < kStreamPerFrame; ++slot) {
      const StreamEntry& e = t.entries[StreamEntryIndex(frame, slot)];
      const uint32_t from = slot == 1 ? t.texture_virtual[e.target] : destination[slot];
      t.stream_hash = HashWords(t.stream_hash, G().host(from), e.raw);
    }
  }
  if (measured) {
    for (uint32_t slot = 0; slot < kStreamPerFrame; ++slot) r.stream_delivered += t.entries[StreamEntryIndex(frame, slot)].raw;
  }
  {
    const Clock::time_point start = Clock::now();
    char name[64];
    std::snprintf(name, sizeof name, "cache:\\level_%02u.bin", frame % kLevelFiles);
    if (SizeOf(ctx, name) != kLevelFileBytes) ++r.stream_failures;
    std::snprintf(name, sizeof name, "cache:\\missing_%02u.bin", frame % kLevelFiles);
    if (SizeOf(ctx, name) != ~0ull) ++r.stream_failures;
    std::snprintf(name, sizeof name, "cache:\\level_%02u.bin", (frame * 7) % kLevelFiles);
    const uint32_t level = OpenStreamFile(ctx, name, false, false);
    if (level) Call(ctx, kNtClose, {level});
    else ++r.stream_failures;
    if (measured) r.stream_churn_ns += uint64_t(Ns(start, Clock::now())), r.stream_churn_calls += 4;
  }
  if (measured) ++r.stream_frames;
}

// jobs: a job system as engines build one, beside the city. Each frame the main thread publishes kJobsPerFrame jobs
// in a ring guarded by a spin lock and wakes the job workers through a semaphore; a worker spins on the ring
// (KeTryToAcquireSpinLockAtRaisedIrql) before it waits. A job reads the frame's table under a read/write lock (shared;
// the main thread writes it exclusive before publishing), takes its scratch block from a TLS slot, allocates a pool
// block (and every eighth job a virtual block), hashes generated data, and counts itself done under a contended
// critical section; the last one sets the frame's done event. A timer thread waits on a periodic timer and delays
// itself now and then. Every job's result depends only on (frame, job): the results are folded in job order.
constexpr uint32_t kJobsPerFrame = 64, kMaxJobWorkers = 8, kJobScratchBytes = 0x1000;

uint32_t JobMix(uint32_t x) {
  x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
  return x;
}

uint32_t JobPoolBytes(uint32_t frame, uint32_t job) { return (64 + JobMix(frame * 977 + job) % 961) & ~7u; }

// A job's work: its scratch block and its pool block filled from (frame, job, version), then hashed.
uint64_t JobWork(uint32_t frame, uint32_t job, uint32_t version, uint8_t* scratch, uint8_t* pool, uint32_t pool_bytes) {
  uint32_t x = frame * 2654435761u ^ job * 40503u ^ version * 97u;
  for (uint32_t i = 0; i < kJobScratchBytes; i += 4) {
    x = JobMix(x + i);
    std::memcpy(scratch + i, &x, 4);
  }
  for (uint32_t i = 0; i < pool_bytes; ++i) pool[i] = uint8_t(scratch[(i * 7) % kJobScratchBytes] ^ i);
  uint64_t h = 0xCBF29CE484222325ull;
  h = HashWords(h, scratch, kJobScratchBytes);
  return HashWords(h, pool, pool_bytes);
}

bool JobTryPop(PPCContext& ctx, uint32_t& job, bool& empty) {
  Title& t = *g_title;
  if (!Call(ctx, kKeTryToAcquireSpinLockAtRaisedIrql, {kJobSpin})) {
    t.job_spin_misses.fetch_add(1, std::memory_order_relaxed);
    empty = false;
    return false;
  }
  const uint32_t head = G().Load32(kJobHead), tail = G().Load32(kJobTail);
  empty = head == tail;
  if (!empty) {
    job = G().Load32(kJobRing + 4 * (head % kJobsPerFrame));
    G().Store32(kJobHead, head + 1);
  }
  Call(ctx, kKeReleaseSpinLockFromRaisedIrql, {kJobSpin});
  return !empty;
}

void JobWorkerThread(PPCContext& ctx, uint8_t*) {
  Title& t = *g_title;
  const uint32_t w = ctx.r3.u32;
  Call(ctx, kKeTlsSetValue, {G().Load32(kJobTls), t.job_scratch[w]});
  const uint32_t alloc_words = kJobAlloc + 8 * w;
  for (;;) {
    uint32_t job = 0;
    bool got = false, empty = false;
    for (uint32_t spin = 0; spin < 64 && !got; ++spin) {
      got = JobTryPop(ctx, job, empty);
      if (empty) break;
    }
    if (!got) {
      if (!empty) continue;  // the ring's lock was held: spin again
      if (t.jobs_stop.load(std::memory_order_acquire)) break;
      Call(ctx, kNtWaitForSingleObjectEx, {G().Load32(kJobSemaphore), 1, 0, 0});
      continue;
    }
    const uint32_t frame = t.job_frame_published.load(std::memory_order_acquire);
    Call(ctx, kExAcquireReadWriteLockShared, {kJobRwLock});
    const uint32_t version = G().Load32(kJobTable);
    Call(ctx, kExReleaseReadWriteLock, {kJobRwLock});
    const uint32_t scratch = uint32_t(Call(ctx, kKeTlsGetValue, {G().Load32(kJobTls)}));
    const uint32_t pool_bytes = JobPoolBytes(frame, job);
    const uint32_t pool = uint32_t(Call(ctx, kExAllocatePool, {pool_bytes}));
    const bool usable = pool && scratch == t.job_scratch[w];
    if (!usable) t.job_failures.fetch_add(1, std::memory_order_relaxed);
    if (usable && job % 8 == 0) {
      G().Store32(alloc_words, 0);
      G().Store32(alloc_words + 4, 0x10000);
      if (Call(ctx, kNtAllocateVirtualMemory, {alloc_words, alloc_words + 4, 0x3000, 4, 0}) == 0) {
        std::memset(G().host(G().Load32(alloc_words)), int(job), 0x10000);
        G().Store32(alloc_words + 4, 0);
        Call(ctx, kNtFreeVirtualMemory, {alloc_words, alloc_words + 4, 0x8000, 0});
      } else {
        t.job_failures.fetch_add(1, std::memory_order_relaxed);
      }
    }
    const uint64_t h = usable ? JobWork(frame, job, version, G().host(scratch), G().host(pool), pool_bytes) : 0;
    if (pool) Call(ctx, kExFreePool, {pool});
    G().Store64(kJobResults + 8 * job, h);
    if (Call(ctx, kRtlTryEnterCriticalSection, {kJobStatsCritical})) {
      G().Store32(kJobStats, G().Load32(kJobStats) + 1);
      Call(ctx, kRtlLeaveCriticalSection, {kJobStatsCritical});
    } else {
      t.job_try_misses.fetch_add(1, std::memory_order_relaxed);
    }
    Call(ctx, kRtlEnterCriticalSection, {kJobCritical});
    const uint32_t done = G().Load32(kJobDone) + 1;
    G().Store32(kJobDone, done);
    Call(ctx, kRtlLeaveCriticalSection, {kJobCritical});
    t.jobs_done.fetch_add(1, std::memory_order_relaxed);
    if (done == kJobsPerFrame) Call(ctx, kKeSetEvent, {kEvJobsDone, 1, 0});
  }
}

void TimerThread(PPCContext& ctx, uint8_t*) {
  Title& t = *g_title;
  const uint32_t timer = G().Load32(kJobTimer);
  for (uint32_t tick = 0; !t.jobs_stop.load(std::memory_order_acquire); ++tick) {
    if (Call(ctx, kNtWaitForSingleObjectEx, {timer, 1, 0, kJobTimerLimit}) == 0) t.timer_ticks.fetch_add(1, std::memory_order_relaxed);
    if (tick % 4 == 3) Call(ctx, kKeDelayExecutionThread, {1, 0, kJobDelay});
  }
}

void SetUpJobs(PPCContext& ctx) {
  Title& t = *g_title;
  const uint32_t workers = t.o.job_workers;
  for (uint32_t w = 0; w < workers; ++w) t.job_scratch[w] = AllocatePhysical(ctx, kJobScratchBytes);
  G().Store32(kJobSpin, 0);
  G().Store32(kJobHead, 0);
  G().Store32(kJobTail, 0);
  Call(ctx, kRtlInitializeCriticalSection, {kJobCritical});
  Call(ctx, kRtlInitializeCriticalSectionAndSpinCount, {kJobStatsCritical, 256});
  Call(ctx, kExInitializeReadWriteLock, {kJobRwLock});
  Call(ctx, kKeInitializeEvent, {kEvJobsDone, 1 /* synchronization */, 0});
  G().Store32(kJobTls, uint32_t(Call(ctx, kKeTlsAlloc, {})));
  Call(ctx, kNtCreateSemaphore, {kJobSemaphore, 0, 0, kMaxJobWorkers * 4});
  Call(ctx, kNtCreateTimer, {kJobTimer, 0, 1 /* synchronization */});
  G().Store64(kJobTimerDue, uint64_t(int64_t(-20000)));       // 2 ms
  G().Store64(kJobTimerLimit, uint64_t(int64_t(-500000)));    // 50 ms
  G().Store64(kJobDelay, uint64_t(int64_t(-10000)));          // 1 ms
  Call(ctx, kNtSetTimerEx, {G().Load32(kJobTimer), kJobTimerDue, 0, 1, 0, 0, 2, 0});
  for (uint32_t w = 0; w < workers; ++w) Call(ctx, kExCreateThread, {kJobHandles + 4 * w, 0x20000, 0, 0, kJobWorkerEntry, w, 0});
  Call(ctx, kExCreateThread, {kJobHandles + 4 * workers, 0x10000, 0, 0, kTimerEntry, 0, 0});
}

void PublishJobs(PPCContext& ctx, uint32_t frame) {
  Title& t = *g_title;
  Call(ctx, kExAcquireReadWriteLockExclusive, {kJobRwLock});
  G().Store32(kJobTable, frame);
  Call(ctx, kExReleaseReadWriteLock, {kJobRwLock});
  t.job_frame_published.store(frame, std::memory_order_release);
  G().Store32(kJobDone, 0);
  Call(ctx, kKeAcquireSpinLockAtRaisedIrql, {kJobSpin});
  const uint32_t tail = G().Load32(kJobTail);
  for (uint32_t j = 0; j < kJobsPerFrame; ++j) G().Store32(kJobRing + 4 * ((tail + j) % kJobsPerFrame), j);
  G().Store32(kJobTail, tail + kJobsPerFrame);
  Call(ctx, kKeReleaseSpinLockFromRaisedIrql, {kJobSpin});
  Call(ctx, kNtReleaseSemaphore, {G().Load32(kJobSemaphore), t.o.job_workers, 0});
}

void FinishJobs(PPCContext& ctx) {
  Title& t = *g_title;
  {
    const Site site(kMainSite, "KeWaitForSingleObject(jobs done event)");
    Call(ctx, kKeWaitForSingleObject, {kEvJobsDone, 0, 1, 0, 0});
  }
  for (uint32_t j = 0; j < kJobsPerFrame; ++j) {
    const uint64_t h = G().Load64(kJobResults + 8 * j);
    t.jobs_hash = HashWords(t.jobs_hash, reinterpret_cast<const uint8_t*>(&h), 8);
  }
}

void StopJobs(PPCContext& ctx) {
  Title& t = *g_title;
  t.jobs_stop.store(true, std::memory_order_release);
  Call(ctx, kNtReleaseSemaphore, {G().Load32(kJobSemaphore), t.o.job_workers, 0});
  for (uint32_t i = 0; i <= t.o.job_workers; ++i) {
    const uint32_t handle = G().Load32(kJobHandles + 4 * i);
    Call(ctx, kNtWaitForSingleObjectEx, {handle, 1, 0, 0});
    Call(ctx, kNtClose, {handle});
  }
  Call(ctx, kNtClose, {G().Load32(kJobTimer)});
  Call(ctx, kNtClose, {G().Load32(kJobSemaphore)});
}

// The jobs' results again, without the job system: the same work on host buffers, in job order.
uint64_t JobsReference(uint32_t frames) {
  std::vector<uint8_t> scratch(kJobScratchBytes), pool(1024);
  uint64_t hash = 0xCBF29CE484222325ull;
  for (uint32_t frame = 0; frame < frames; ++frame) {
    for (uint32_t j = 0; j < kJobsPerFrame; ++j) {
      const uint64_t h = JobWork(frame, j, frame, scratch.data(), pool.data(), JobPoolBytes(frame, j));
      hash = HashWords(hash, reinterpret_cast<const uint8_t*>(&h), 8);
    }
  }
  return hash;
}

void WorkerThread(PPCContext& ctx, uint8_t*) {
  Title& t = *g_title;
  const uint32_t w = ctx.r3.u32, n = t.o.city.objects;
  const uint32_t begin = n * w / t.o.workers, end = n * (w + 1) / t.o.workers;
  for (;;) {
    {
      const Site site(kWorkerSite + w, "KeWaitForSingleObject(job start event)");
      Call(ctx, kKeWaitForSingleObject, {kEvJobStart + 16 * w, 0, 1, 0, 0});
    }
    if (t.stop.load(std::memory_order_acquire)) break;
    const uint32_t frame = t.job_frame.load(std::memory_order_acquire);
    if (t.o.city.gpu && frame >= 2) {
      // The GPU reads the slots by address (LOAD_ALU_CONSTANT): the slot frame - 2 used is rewritten once its fence passed.
      const Site site(kWorkerSite + w, "yielding until the fence of two frames ago");
      while (G().Load32(t.fence) < frame - 1 && !t.stop.load(std::memory_order_acquire)) Yield(ctx);
    }
    t.city.Animate(frame, begin, end, reinterpret_cast<ObjectSlot*>(G().host(t.slots[frame & 1])));
    Call(ctx, kKeSetEvent, {kEvJobDone + 16 * w, 1, 0});
  }
}

void RenderThread(PPCContext& ctx, uint8_t*) {
  Title& t = *g_title;
  constexpr uint32_t kFrameRingDwords = 3 + 64 + 3;
  uint32_t write = 0;
  for (uint32_t frame = 0;; ++frame) {
    {
      const Site site(kRenderSite, "KeWaitForSingleObject(frames queued semaphore)");
      Call(ctx, kKeWaitForSingleObject, {kSemQueued, 0, 1, 0, 0});
    }
    if (frame >= t.produced.load(std::memory_order_acquire)) break;
    Trace("render frame", frame);
    const Clock::time_point start = Clock::now();
    // The command buffer this frame reuses was last run two frames ago: wait for that frame's fence.
    {
      const Site site(kRenderSite, "yielding until the fence of two frames ago");
      while (frame >= 2 && G().Load32(t.fence) < frame - 1) Yield(ctx);
    }
    if (t.o.city.memexport && frame >= 2) {
      // The buffer frame - 2 wrote, read back once its fence has passed (this frame writes it again).
      const uint8_t* buffer = t.mem.physical + t.mem.memexport[frame & 1];
      for (uint32_t i = 0; i < kMemexportElements; ++i) {
        float e[4];
        std::memcpy(e, buffer + 16 * i, 16);
        t.memexport_wrong += !(e[0] == float(i) && e[1] == float(frame - 2) && e[2] == 20 && e[3] == 30);
      }
      ++t.memexport_frames;
    }
    if (t.o.city.exports_stream && frame >= 2) {
      // Frame - 2's CPU-read exports and its guard bands, once its fence has passed (this frame writes the same half).
      const uint32_t was = frame - 2;
      const uint8_t* stream = t.mem.physical + t.mem.stream;
      for (uint32_t k = 0; k < kStreamExports; ++k) {
        const uint32_t offset = StreamExportOffset(was, k);
        if (k >= kStreamExportsDrawn) {
          for (uint32_t i = 0; i < kStreamExportWrite; ++i) {
            float e[4];
            std::memcpy(e, stream + 16 * (offset + i), 16);
            t.xs_wrong += !(e[0] == float(i) && e[1] == float(was) && e[2] == float(k) && e[3] == 60);
          }
        }
        for (uint32_t i = 0; i < kStreamGuard * 4; ++i) {
          uint32_t word;
          std::memcpy(&word, stream + 16 * (offset + kStreamExportWrite) + 4 * i, 4);
          t.xs_wrong_guard += word != ExportPatternC(was, k * 64 + i);
        }
      }
      ++t.xs_frames;
    }
    if (t.o.city.exports && frame >= 2) {
      // Frame - 2's exports, read once its fence has passed (this frame writes the same buffers again): (b)'s elements,
      // (c)'s window, and the rest of (c)'s range as the CPU wrote it that frame.
      const uint32_t was = frame - 2, parity = frame & 1;
      const uint8_t* b = t.mem.physical + t.mem.exports_b[parity];
      for (uint32_t k = 0; k < kExportsB; ++k) {
        for (uint32_t i = 0; i < kExportElementsB; ++i) {
          float e[4];
          std::memcpy(e, b + 16 * (k * kExportElementsB + i), 16);
          t.exports_wrong_b += !(e[0] == float(i) && e[1] == float(was) && e[2] == float(20 + k) && e[3] == 30);
        }
      }
      const uint8_t* c = t.mem.physical + t.mem.exports_c[parity];
      const uint32_t window = ExportWindowC(was);
      for (uint32_t i = 0; i < kExportRangeC; ++i) {
        if (i >= window && i < window + kExportWindowC) {
          float e[4];
          std::memcpy(e, c + 16 * i, 16);
          t.exports_wrong_c += !(e[0] == float(i - window) && e[1] == float(was) && e[2] == 40 && e[3] == 50);
          continue;
        }
        for (uint32_t w = 0; w < 4; ++w) {
          uint32_t word;
          std::memcpy(&word, c + 16 * i + 4 * w, 4);
          t.exports_wrong_cpu += word != ExportPatternC(was, 4 * i + w);
        }
      }
      ++t.exports_frames;
    }
    if (t.o.city.samples > 1) {
      // The occlusion queries of two frames ago, polled as D3D's GetData until every one is answered (a query's
      // counts land with its draws' batch, which may be after the frame's fence), before this frame reuses their
      // blocks.
      if (frame >= 2) {
        const uint32_t expected = t.city.Bands() * kQueryGroups;
        QueryResults done = t.city.ReadQueries(t.mem, frame - 2);
        if (done.answered < expected) {
          const Site site(kRenderSite, "polling the occlusion queries of two frames ago");
          while (done.answered < expected && !t.quit.load(std::memory_order_relaxed)) {
            Yield(ctx);
            ++t.query_polls;
            done = t.city.ReadQueries(t.mem, frame - 2);
          }
        }
        t.queries_read += done.answered, t.query_samples += done.samples, ++t.query_frames;
      }
    }
    const uint32_t cb = frame & 1;
    const uint32_t dwords = t.city.WriteFrame(frame, t.mem, reinterpret_cast<const ObjectSlot*>(G().host(t.slots[frame & 1])),
                                              G().host(t.command_buffers[cb]));
    Call(ctx, kKeReleaseSemaphore, {kSemSlots, 1, 1, 0});
    t.pm4_hash = Fnv(t.pm4_hash, G().host(t.command_buffers[cb]), 4 * dwords);
    t.pm4_dwords += dwords;
    // The ring: room for the frame's packets (wrapping with type-2 padding), the command buffer, the swap, the fence.
    auto room = [&] {
      const uint32_t read = G().Load32(t.write_back);
      return (read + t.ring_dwords - write - 1) % t.ring_dwords;
    };
    if (write + kFrameRingDwords > t.ring_dwords) {
      const Site site(kRenderSite, "yielding for ring space to wrap");
      while (room() < t.ring_dwords - write) Yield(ctx);
      while (write < t.ring_dwords) G().Store32(t.ring + 4 * write++, 0x80000000u);
      write = 0;
      sys::Graphics().WriteRegister(kGpuRegisterRbWptr, 0);
    }
    const Clock::time_point waited = Clock::now();
    {
      const Site site(kRenderSite, "yielding for ring space");
      while (room() < kFrameRingDwords) Yield(ctx);
    }
    const Clock::time_point resumed = Clock::now();
    auto put = [&](uint32_t v) { G().Store32(t.ring + 4 * write++, v); };
    put(3u << 30 | (2u - 1) << 16 | 0x3Fu << 8);  // INDIRECT_BUFFER
    put(t.command_physical[cb]);
    put(dwords);
    Call(ctx, kVdSwap, {t.ring + 4 * write, kFetch, 0, 0, 0, kSwapArgs, kSwapArgs + 4, kSwapArgs + 8},
         {kSwapArgs + 12, kSwapArgs + 16});
    write += 64;
    put(3u << 30 | (2u - 1) << 16 | 0x3Du << 8);  // MEM_WRITE
    put(t.fence_physical | 2);
    put(frame + 1);
    Call(ctx, kRtlEnterCriticalSection, {kCritical});
    t.render_frame.store(frame + 1, std::memory_order_release);
    Call(ctx, kRtlLeaveCriticalSection, {kCritical});
    sys::Graphics().WriteRegister(kGpuRegisterRbWptr, write);
    Trace("kicked", write);
    if (t.o.city.exports_stream) {
      // The guard bands after every window, written once the GPU has taken the frame's exports.
      {
        const Site site(kRenderSite, "yielding until the GPU has taken the frame's exports");
        while (G().Load32(t.exports_marker) < frame + 1) Yield(ctx);
      }
      uint8_t* stream = t.mem.physical + t.mem.stream;
      for (uint32_t k = 0; k < kStreamExports; ++k) {
        const uint32_t offset = StreamExportOffset(frame, k);
        for (uint32_t i = 0; i < kStreamGuard * 4; ++i) {
          const uint32_t word = ExportPatternC(frame, k * 64 + i);
          std::memcpy(stream + 16 * (offset + kStreamExportWrite) + 4 * i, &word, 4);
        }
      }
    }
    if (t.o.city.exports) {
      // (c): the CPU writes the rest of the large range once the GPU has taken the frame's export into it.
      {
        const Site site(kRenderSite, "yielding until the GPU has taken the frame's export");
        while (G().Load32(t.exports_marker) < frame + 1) Yield(ctx);
      }
      uint8_t* c = t.mem.physical + t.mem.exports_c[frame & 1];
      const uint32_t window = ExportWindowC(frame);
      for (uint32_t i = 0; i < kExportRangeC; ++i) {
        if (i >= window && i < window + kExportWindowC) continue;
        for (uint32_t w = 0; w < 4; ++w) {
          const uint32_t word = ExportPatternC(frame, 4 * i + w);
          std::memcpy(c + 16 * i + 4 * w, &word, 4);
        }
      }
    }
    // Last frame's occlusion queries, polled once this frame is kicked, as a title polls them a frame later.
    if (t.o.city.samples > 1 && frame >= 1) t.queries_answered_next_frame += t.city.ReadQueries(t.mem, frame - 1).answered;
    t.render_ns += Ns(start, Clock::now()) - Ns(waited, resumed);
  }
  // Every frame done on the GPU before the title ends.
  const uint32_t last = t.render_frame.load(std::memory_order_acquire);
  const Site site(kRenderSite, "yielding until the last frame's fence");
  while (G().Load32(t.fence) < last) Yield(ctx);
  if (t.o.city.exports_stream && last) {
    // The drawn exports of the last frame, which only the GPU read, as exported.
    const uint32_t frame = last - 1;
    const uint8_t* stream = t.mem.physical + t.mem.stream;
    for (uint32_t k = 0; k < kStreamExportsDrawn; ++k) {
      float origin[2], step[2];
      ExportPointsA(frame, k, origin, step);
      for (uint32_t i = 0; i < kStreamExportWrite; ++i) {
        float e[4];
        std::memcpy(e, stream + 16 * (StreamExportOffset(frame, k) + i), 16);
        t.xs_wrong_drawn += !(std::fabs(e[0] - (float(i) * step[0] * 0.5f + origin[0])) <= 1e-5f &&
                                  std::fabs(e[1] - (float(i) * step[1] * 0.5f + origin[1] - 0.05f)) <= 1e-5f && e[2] == 0 && e[3] == 1);
      }
    }
  }
  if (t.o.city.exports && last) {
    // (a): the last frame's vertices, which only the GPU read, as exported.
    const uint32_t frame = last - 1;
    const uint8_t* a = t.mem.physical + t.mem.exports_a[frame & 1];
    for (uint32_t k = 0; k < kExportDrawsA; ++k) {
      float origin[2], step[2];
      ExportPointsA(frame, k, origin, step);
      for (uint32_t i = 0; i < kExportPointsA; ++i) {
        float e[4];
        std::memcpy(e, a + 16 * (k * kExportPointsA + i), 16);
        t.exports_wrong_a += !(std::fabs(e[0] - (float(i) * step[0] + origin[0])) <= 1e-5f &&
                               std::fabs(e[1] - (float(i) * step[1] + origin[1])) <= 1e-5f && e[2] == 0 && e[3] == 1);
      }
    }
  }
}

void AudioCallback(PPCContext& ctx, uint8_t*) {
  Title& t = *g_title;
  const Clock::time_point start = Clock::now();
  City::Mix(t.audio_sample, G().host(kAudioBuffer));
  if (t.o.xma) {
    if (!t.xma_stop.load(std::memory_order_acquire)) t.voices.Render(G(), XmaCalls(ctx), G().host(kAudioBuffer));
    else t.xma_stopped.store(true, std::memory_order_release);
  }
  t.audio_callback_ns += Ns(start, Clock::now());
  t.audio_sample += 256;
  Call(ctx, kXAudioSubmitRenderDriverFrame, {G().Load32(kAudioDriver), kAudioBuffer});
  t.audio_frames.fetch_add(1, std::memory_order_release);
}

void GraphicsInterrupt(PPCContext&, uint8_t*) { g_title->vblanks.fetch_add(1, std::memory_order_relaxed); }

void TitleMain(PPCContext& ctx, uint8_t*) {
  Title& t = *g_title;
  Trace("main start", 0);
  const CityOptions& c = t.o.city;
  // Memory: the GPU's buffers in physical memory, the object slots in virtual memory.
  t.ring = AllocatePhysical(ctx, 0x10000);
  t.ring_dwords = 0x10000 / 4;
  t.ring_physical = Physical(ctx, t.ring);
  const uint32_t misc = AllocatePhysical(ctx, 0x10000);
  t.write_back = misc, t.fence = misc + 0x100, t.fence_physical = Physical(ctx, t.fence);
  const uint32_t rects = misc + 0x1000;
  for (uint32_t i = 0; i < 2; ++i) {
    t.command_buffers[i] = AllocatePhysical(ctx, 4 * t.city.MaxFrameDwords());
    t.command_physical[i] = Physical(ctx, t.command_buffers[i]);
  }
  const uint32_t geometry = AllocatePhysical(ctx, GeometryBytes());
  t.mem.physical = GuestSpace::Get().base() + 0xA0000000u;  // the CPU's view: its writes go through the watch
  t.mem.geometry = Physical(ctx, geometry);
  for (uint32_t i = 0; i < kTextureCount; ++i) {
    t.texture_virtual[i] = AllocatePhysical(ctx, TextureBytes(i));
    t.mem.textures[i] = Physical(ctx, t.texture_virtual[i]);
  }
  t.mem.minimap = Physical(ctx, AllocatePhysical(ctx, kMinimapSize * kMinimapSize * 4));
  t.front = AllocatePhysical(ctx, c.width * c.height * 4);
  t.mem.front = Physical(ctx, t.front);
  t.mem.rects = Physical(ctx, rects);
  for (uint32_t& slots : t.slots) {
    if (c.gpu) {
      slots = AllocatePhysical(ctx, c.objects * uint32_t(sizeof(ObjectSlot)));
      continue;
    }
    G().Store32(kAllocBase, 0);
    G().Store32(kAllocSize, c.objects * uint32_t(sizeof(ObjectSlot)));
    Call(ctx, kNtAllocateVirtualMemory, {kAllocBase, kAllocSize, 0x3000 /* reserve, commit */, 4, 0});
    slots = G().Load32(kAllocBase);
  }
  if (c.samples > 1) {
    t.mem.queries = Physical(ctx, misc) + 0x4000;
    t.mem.depth = Physical(ctx, AllocatePhysical(ctx, c.width * c.height * 4));
  }
  if (c.memexport) {
    for (uint32_t& buffer : t.mem.memexport) buffer = Physical(ctx, AllocatePhysical(ctx, kMemexportBytes));
  }
  if (c.exports) {
    for (uint32_t parity = 0; parity < 2; ++parity) {
      t.mem.exports_a[parity] = Physical(ctx, AllocatePhysical(ctx, kExportBytesA));
      t.mem.exports_b[parity] = Physical(ctx, AllocatePhysical(ctx, kExportBytesB));
      t.mem.exports_c[parity] = Physical(ctx, AllocatePhysical(ctx, kExportBytesC));
    }
    t.exports_marker = AllocatePhysical(ctx, 0x1000);
    t.mem.exports_marker = Physical(ctx, t.exports_marker);
  }
  if (c.gpu) {
    t.mem.shader_blob = Physical(ctx, AllocatePhysical(ctx, kShaderBlobBytes));
    for (uint32_t parity = 0; parity < 2; ++parity) t.mem.slots[parity] = Physical(ctx, t.slots[parity]);
    t.mem.gpu_fence = Physical(ctx, AllocatePhysical(ctx, 0x1000));
    t.mem.gpu_geometry = Physical(ctx, AllocatePhysical(ctx, kGpuGeometryBytes));
    t.mem.gpu_textures = Physical(ctx, AllocatePhysical(ctx, kGpuTextureBytes));
  }
  if (c.exports_stream) {
    t.mem.stream = Physical(ctx, AllocatePhysical(ctx, kStreamExportBytes));
    t.exports_marker = AllocatePhysical(ctx, 0x1000);
    t.mem.exports_marker = Physical(ctx, t.exports_marker);
  }
  if (c.hdr) {
    t.mem.hdr_scene = Physical(ctx, AllocatePhysical(ctx, t.city.HdrSceneBytes()));
    for (uint32_t level = 0; level < kBloomLevels; ++level) t.mem.bloom[level] = Physical(ctx, AllocatePhysical(ctx, City::BloomBytes(level)));
  }
  Trace("memory", t.ring);
  t.city.Build(t.mem);
  Trace("built", 0);
  if (t.o.jobs) SetUpJobs(ctx);
  if (t.o.kernel) {
    G().Store32(kAllocBase, 0);
    G().Store32(kAllocSize, 0x10000);
    Call(ctx, kNtAllocateVirtualMemory, {kAllocBase, kAllocSize, 0x3000, 4, 0});
    if (!t.kernel.Setup(G(), KernelCallsOf(ctx), G().Load32(kAllocBase))) {
      t.kernel_failed = true;
      t.finished.store(true, std::memory_order_release);
      return;
    }
  }
  if (t.o.load) {
    G().Store32(kAllocBase, 0);
    G().Store32(kAllocSize, 0x10000);
    Call(ctx, kNtAllocateVirtualMemory, {kAllocBase, kAllocSize, 0x3000, 4, 0});
    t.load.Run(G(), LoadCallsOf(ctx), G().Load32(kAllocBase));
  }
  if (t.o.xdk) {
    G().Store32(kAllocBase, 0);
    G().Store32(kAllocSize, XdkCalls::kScratchBytes);
    Call(ctx, kNtAllocateVirtualMemory, {kAllocBase, kAllocSize, 0x3000, 4, 0});
    if (!t.xdk.Setup(G(), G().Load32(kAllocBase))) {
      t.kernel_failed = true;
      t.finished.store(true, std::memory_order_release);
      return;
    }
  }
  if (t.o.stream && !SetUpStream(ctx)) {
    t.finished.store(true, std::memory_order_release);
    return;
  }
  // The GPU: engines, the ring and its read pointer write-back, the interrupt callback; the swap's arguments.
  Call(ctx, kVdInitializeEngines, {0, 0, 0});
  Call(ctx, kVdSetGraphicsInterruptCallback, {kInterruptEntry, 0});
  Call(ctx, kVdInitializeRingBuffer, {t.ring, 13});
  Call(ctx, kVdEnableRingBufferRPtrWriteBack, {t.write_back, 6});
  uint32_t fetch[6];
  t.city.FrontBufferFetch(t.front, fetch);
  for (uint32_t i = 0; i < 6; ++i) G().Store32(kFetch + 4 * i, fetch[i]);
  const uint32_t swap_args[5] = {t.front, 6, 0, c.width, c.height};
  for (uint32_t i = 0; i < 5; ++i) G().Store32(kSwapArgs + 4 * i, swap_args[i]);
  // Synchronization: job events, the frame queue and the slot buffers' semaphores, a critical section.
  for (uint32_t w = 0; w < t.o.workers; ++w) {
    Call(ctx, kKeInitializeEvent, {kEvJobStart + 16 * w, 1, 0});
    Call(ctx, kKeInitializeEvent, {kEvJobDone + 16 * w, 1, 0});
    G().Store32(kDoneArray + 4 * w, kEvJobDone + 16 * w);
  }
  Call(ctx, kKeInitializeSemaphore, {kSemQueued, 0, 3});  // up to 2 frames ready, and the stop release
  Call(ctx, kKeInitializeSemaphore, {kSemSlots, 2, 2});
  Call(ctx, kRtlInitializeCriticalSection, {kCritical});
  G().Store64(kZeroInterval, 0);
  // xma: the voices' clips encoded, their contexts created, initialized and fed, before the audio starts.
  if (t.o.xma && !t.voices.Setup(G(), XmaCalls(ctx), [&ctx](uint32_t bytes) { return AllocatePhysical(ctx, bytes); }, &City::Mix)) {
    t.xma_failed.store(true, std::memory_order_release);
    t.finished.store(true, std::memory_order_release);
    return;
  }
  // Audio: a render driver client mixing its own voices.
  G().Store32(kAudioClient, kAudioEntry);
  G().Store32(kAudioClient + 4, 0);
  Call(ctx, kXAudioRegisterRenderDriverClient, {kAudioClient, kAudioDriver});
  // Threads: the render thread and the animation workers.
  Call(ctx, kExCreateThread, {kHandles, 0x40000, 0, 0, kRenderEntry, 0, 0});
  for (uint32_t w = 0; w < t.o.workers; ++w) Call(ctx, kExCreateThread, {kHandles + 4 + 4 * w, 0x20000, 0, 0, kWorkerEntry, w, 0});

  for (uint32_t frame = 0; frame < t.o.frames && !t.quit.load(std::memory_order_relaxed); ++frame) {
    if (frame == 0) t.first_frame = std::chrono::steady_clock::now();
    if (frame == t.o.warmup) {
      t.measured = std::chrono::steady_clock::now();
      if (t.o.on_measure) t.o.on_measure();
      t.file_ns_at_measure = sys::SysActivity().file_ns.load();
      t.host_reads_at_measure = sys::SysActivity().file_reads.load();
    }
    Trace("main frame", frame);
    {
      const Site site(kMainSite, "KeWaitForSingleObject(free slots semaphore)");
      Call(ctx, kKeWaitForSingleObject, {kSemSlots, 0, 1, 0, 0});
    }
    const Clock::time_point start = Clock::now();
    t.job_frame.store(frame, std::memory_order_release);
    for (uint32_t w = 0; w < t.o.workers; ++w) Call(ctx, kKeSetEvent, {kEvJobStart + 16 * w, 1, 0});
    if (t.o.jobs) PublishJobs(ctx, frame);
    // While the workers animate: the textures the CPU rewrites this frame, and allocation churn.
    t.written.clear();
    if (t.o.stream) {
      StreamFrame(ctx, frame, frame >= t.o.warmup);
    } else {
      t.city.Stream(frame, t.mem, t.written);
    }
    for (uint32_t k = 0; k < 3; ++k) {
      G().Store32(kAllocBase, 0);
      G().Store32(kAllocSize, (16u << 10) << (k + frame % 4));
      if (Call(ctx, kNtAllocateVirtualMemory, {kAllocBase, kAllocSize, 0x3000, 4, 0}) == 0) {
        const uint32_t block = G().Load32(kAllocBase);
        std::memset(G().host(block), int(frame), G().Load32(kAllocSize));
        G().Store32(kAllocSize, 0);
        Call(ctx, kNtFreeVirtualMemory, {kAllocBase, kAllocSize, 0x8000, 0});
      }
    }
    if (t.o.kernel) t.kernel.Frame(G(), KernelCallsOf(ctx), frame);
    if (t.o.xdk) t.xdk.Frame(G(), frame);
    const Clock::time_point waiting = Clock::now();
    {
      const Site site(kMainSite, "KeWaitForMultipleObjects(job done events)");
      Call(ctx, kKeWaitForMultipleObjects, {t.o.workers, kDoneArray, 0, 0, 1, 0, 0, 0});
    }
    if (t.o.jobs) FinishJobs(ctx);
    const Clock::time_point resumed = Clock::now();
    t.produced.store(frame + 1, std::memory_order_release);
    Call(ctx, kKeReleaseSemaphore, {kSemQueued, 1, 1, 0});
    t.main_ns += Ns(start, waiting) + Ns(resumed, Clock::now());
  }
  if (t.o.stream) {
    t.stream.stream_file_ns = sys::SysActivity().file_ns.load() - t.file_ns_at_measure;
    t.stream.stream_host_reads = sys::SysActivity().file_reads.load() - t.host_reads_at_measure;
    Call(ctx, kLDIDestroyDecompression, {G().Load32(kStreamLdiHandle)});
    for (const uint32_t handle : {uint32_t(kStreamFileA), uint32_t(kStreamFileB), uint32_t(kStreamPort), uint32_t(kStreamEvents), uint32_t(kStreamEvents + 4)}) {
      Call(ctx, kNtClose, {G().Load32(handle)});
    }
  }
  if (t.o.jobs) StopJobs(ctx);
  if (t.o.kernel) t.kernel.Release(G(), KernelCallsOf(ctx));
  t.stop.store(true, std::memory_order_release);
  for (uint32_t w = 0; w < t.o.workers; ++w) Call(ctx, kKeSetEvent, {kEvJobStart + 16 * w, 1, 0});
  Call(ctx, kKeReleaseSemaphore, {kSemQueued, 1, 1, 0});
  for (uint32_t i = 0; i <= t.o.workers; ++i) {
    const uint32_t handle = G().Load32(kHandles + 4 * i);
    {
      const Site site(kMainSite, i ? "NtWaitForSingleObjectEx(a worker thread)" : "NtWaitForSingleObjectEx(the render thread)");
      Call(ctx, kNtWaitForSingleObjectEx, {handle, 1, 0, 0});
    }
    Call(ctx, kNtClose, {handle});
  }
  // The audio the check hashes, mixed whatever the frame rate (a fast run ends before the audio clock reaches it).
  {
    const Site site(kMainSite, "yielding until the audio client has submitted its hashed frames");
    while (!t.quit.load(std::memory_order_relaxed) && t.audio_frames.load(std::memory_order_acquire) < t.o.audio_hash_frames) Yield(ctx);
  }
  if (t.o.xma) {
    t.xma_stop.store(true, std::memory_order_release);
    {
      const Site site(kMainSite, "yielding until the audio callback has stopped rendering the voices");
      while (!t.quit.load(std::memory_order_relaxed) && !t.xma_stopped.load(std::memory_order_acquire)) Yield(ctx);
    }
    if (t.xma_stopped.load(std::memory_order_acquire)) t.voices.Release(XmaCalls(ctx));
  }
  Call(ctx, kXAudioUnregisterRenderDriverClient, {G().Load32(kAudioDriver)});
  t.finished.store(true, std::memory_order_release);
}

struct Entry {
  uint32_t address;
  Fn function;
};
const Entry kEntries[] = {{kMainEntry, &TitleMain}, {kRenderEntry, &RenderThread}, {kWorkerEntry, &WorkerThread},
                          {kAudioEntry, &AudioCallback}, {kInterruptEntry, &GraphicsInterrupt},
                          {kJobWorkerEntry, &JobWorkerThread}, {kTimerEntry, &TimerThread}};

uint64_t Dispatch(uint32_t address, uint32_t stack_top, uint32_t pcr, const uint64_t* args, uint32_t count, void*) {
  for (const Entry& e : kEntries) {
    if (e.address != address) continue;
    alignas(64) PPCContext ctx{};
    ctx.fpscr.InitHost();
    ctx.r1.u64 = stack_top;
    ctx.r13.u64 = pcr;
    PPCRegister* const registers[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
    for (uint32_t i = 0; i < count && i < sys::kMaxDispatchArguments; ++i) registers[i]->u64 = args[i];
    e.function(ctx, g_title->base);
    return ctx.r3.u64;
  }
  std::fprintf(stderr, "any360_bench: no title function at %08X\n", address);
  std::abort();
}

class Sink : public sys::AudioSink {
 public:
  explicit Sink(uint32_t hashed) : hashed_(hashed) {}
  void Submit(uint32_t, const float* interleaved) override {
    const uint64_t n = frames_.fetch_add(1, std::memory_order_relaxed);
    if (n < hashed_.size()) {
      std::lock_guard lock(mutex_);
      hashed_[n] = Fnv(0xCBF29CE484222325ull, reinterpret_cast<const uint8_t*>(interleaved),
                       sizeof(float) * sys::kAudioChannels * sys::kAudioFrameSamples);
    }
  }
  uint64_t frames() const { return frames_.load(std::memory_order_relaxed); }
  uint64_t hash() {
    std::lock_guard lock(mutex_);
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint64_t v : hashed_) h = Fnv(h, reinterpret_cast<const uint8_t*>(&v), 8);
    return h;
  }

 private:
  std::atomic<uint64_t> frames_{0};
  std::mutex mutex_;
  std::vector<uint64_t> hashed_;
};

}  // namespace

bool RunTitle(const TitleOptions& options, BenchGpu& gpu, TitleResult& result, std::string& error) {
  GuestSpace& space = GuestSpace::Get();
  Title title;
  title.o = options;
  title.started = std::chrono::steady_clock::now();
  title.o.workers = std::clamp(options.workers, 1u, kMaxWorkers);
  title.city = City(options.city);
  title.base = space.base();
  g_title = &title;
  for (uint32_t i = 0; i < kImportCount; ++i) {
    for (unsigned e = 0; e < sys::kExportCount; ++e) {
      if (!std::strcmp(sys::kExports[e].name, ImportName(i))) title.imports[i] = sys::kExports[e].function;
    }
    if (!title.imports[i]) {
      error = std::string("any360::sys has no export ") + ImportName(i);
      return false;
    }
  }
  const sys::Guest g{space.base()};
  sys::SetPhysicalHostOffset(GuestSpace::kPhysicalHostOffset);
  sys::Objects().SetGuest(g);
  sys::Objects().SetKernelHeap(kKernelHeap, kKernelHeapSize);
  sys::Objects().Reset();
  sys::Files().Reset();
  sys::Memory().Reset();
  sys::Threads().SetDispatcher(&Dispatch, nullptr);
  sys::Graphics().Reset();
  sys::Graphics().SetBackend(gpu.backend());
  Sink sink(options.audio_hash_frames);
  sys::Audio().Reset();
  sys::Audio().SetSink(&sink);
#if ANY360_BENCH_XMA
  sys::XmaDecoder xma;
  if (options.xma) sys::Audio().SetXmaBackend(&xma);
#else
  if (options.xma) {
    error = "this build has no XMA decoder (any360_sys_xma)";
    return false;
  }
#endif
  sys::Audio().Start();
  sys::Graphics().StartVblank(options.vblank_hz);
  sys::SetGuestWriteHook([](uint32_t address, uint32_t length, void* user) {
    static_cast<GuestSpace*>(user)->BeforeLayerWrite(address, length);
  }, &space);
  sys::Files().SetAsyncIo(!options.sync_io);
  if (options.stream || options.load) {
    std::error_code made;
    std::filesystem::create_directories(options.cache, made);
    sys::Files().Mount("\\Device\\Harddisk0\\Partition1", options.cache, false);
    sys::Files().Link("cache:", "\\Device\\Harddisk0\\Partition1");
  }
  const std::filesystem::path load_content = std::filesystem::path(options.cache) / "load_content";
  if (options.load) {
    std::error_code ignored;
    std::filesystem::remove_all(load_content, ignored);
    std::filesystem::create_directories(load_content, ignored);
    sys::XamState().title().content_root = load_content;
    const std::filesystem::path folder = std::filesystem::path(options.cache) / LoadCalls::kFolder;
    std::filesystem::create_directories(folder, ignored);
    for (const auto& [file, bytes] : {std::pair{"load_probe.bin", LoadCalls::kProbeBytes}, std::pair{"load_other.bin", 100u}}) {
      std::vector<char> data(bytes);
      for (uint32_t i = 0; i < bytes; ++i) data[i] = char(i * 13);
      std::ofstream(folder / file, std::ios::binary).write(data.data(), std::streamsize(data.size()));
    }
  }

  uint32_t handle = 0;
  if (sys::Threads().CreateThreadHandle(g, &handle, 0x100000, 0, 0, kMainEntry, 0, 0) != 0) {
    error = "the main thread was not created";
    return false;
  }
  const auto started = std::chrono::steady_clock::now();
  while (!title.finished.load(std::memory_order_acquire)) {
    if (!gpu.PumpWindow()) title.quit = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (options.timeout_seconds > 0 &&
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() > options.timeout_seconds) {
      std::printf("any360_bench: TIMEOUT after %.0f s: %u frames produced, %u kicked, fence %u, ring read %u, %llu audio frames, "
                  "%llu frames swapped\n",
                  options.timeout_seconds, title.produced.load(), title.render_frame.load(), title.fence ? g.Load32(title.fence) : 0,
                  title.write_back ? g.Load32(title.write_back) : 0, (unsigned long long)title.audio_frames.load(),
                  (unsigned long long)gpu.frames());
      const char* names[] = {"main", "render", "worker 0", "worker 1", "worker 2", "worker 3"};
      for (uint32_t i = 0; i < 2 + title.o.workers; ++i) {
        const char* where = title.sites[i].load();
        std::printf("any360_bench: TIMEOUT: %s thread: %s\n", names[i], where ? where : "not started");
      }
      std::fflush(stdout);
      std::_Exit(3);
    }
  }
  sys::Graphics().StopVblank();
  sys::Audio().Stop();
  sys::Audio().SetXmaBackend(nullptr);
  sys::Threads().Shutdown();
  if (title.xma_failed.load()) {
    error = "the xma scene's voices were not set up";
    g_title = nullptr;
    return false;
  }
  if (!title.error.empty()) {
    error = "stream: " + title.error;
    g_title = nullptr;
    return false;
  }
  if (title.kernel_failed) {
    error = "the kernel scene's event, mutant, timer or TLS slot, or the xdk scene's scratch, were not set up";
    g_title = nullptr;
    return false;
  }
  if (options.kernel) result.kernel = title.kernel.stats();
  if (options.xdk) result.xdk = title.xdk.stats();
  if (options.load) {
    result.load = title.load.stats();
    sys::XamState().title().content_root.clear();
    std::error_code ignored;
    std::filesystem::remove_all(load_content, ignored);
  }
  if (options.jobs) {
    result.jobs_hash = title.jobs_hash;
    result.jobs_reference = JobsReference(uint32_t(title.jobs_done.load() / kJobsPerFrame));
    result.jobs_done = title.jobs_done.load();
    result.jobs_per_frame = kJobsPerFrame;
    result.job_failures = title.job_failures.load();
    result.job_spin_misses = title.job_spin_misses.load();
    result.job_try_misses = title.job_try_misses.load();
    result.timer_ticks = title.timer_ticks.load();
  }
  if (options.call_stats) {
    for (uint32_t i = 0; i < kImportCount; ++i) {
      const uint64_t n = title.call_count[i].load();
      if (!n) continue;
      auto same = std::find_if(result.calls.begin(), result.calls.end(),
                               [&](const TitleResult::CallStat& c) { return !std::strcmp(c.name, ImportName(i)); });
      if (same != result.calls.end()) {
        same->count += n, same->ns += title.call_ns[i].load();
      } else {
        result.calls.push_back({ImportName(i), n, title.call_ns[i].load()});
      }
    }
  }
  if (options.stream) {
    const TitleResult& st = title.stream;
    result.stream_frames = st.stream_frames, result.stream_bytes = st.stream_bytes, result.stream_delivered = st.stream_delivered;
    result.stream_reads = st.stream_reads, result.stream_pending = st.stream_pending, result.stream_failures = st.stream_failures;
    result.stream_chunks = st.stream_chunks, result.stream_churn_calls = st.stream_churn_calls;
    result.stream_read_ns = st.stream_read_ns, result.stream_wait_ns = st.stream_wait_ns;
    result.stream_decompress_ns = st.stream_decompress_ns, result.stream_churn_ns = st.stream_churn_ns;
    result.stream_file_ns = st.stream_file_ns, result.stream_host_reads = st.stream_host_reads;
    result.stream_hash = title.stream_hash, result.stream_pack_made = st.stream_pack_made;
    result.stream_in_flight = st.stream_in_flight;
  }

  result.frames = title.render_frame.load();
  result.pm4_hash = title.pm4_hash;
  result.pm4_dwords = title.pm4_dwords;
  result.audio_hash = sink.hash();
  result.audio_frames = sink.frames();
  result.vblanks = title.vblanks.load();
  result.memexport_frames = title.memexport_frames, result.memexport_wrong = title.memexport_wrong;
  result.exports_frames = title.exports_frames, result.exports_wrong_b = title.exports_wrong_b;
  result.exports_wrong_c = title.exports_wrong_c, result.exports_wrong_cpu = title.exports_wrong_cpu;
  result.exports_wrong_a = title.exports_wrong_a;
  result.xs_frames = title.xs_frames, result.xs_wrong = title.xs_wrong;
  result.xs_wrong_guard = title.xs_wrong_guard, result.xs_wrong_drawn = title.xs_wrong_drawn;
  result.gpu_fence = title.mem.gpu_fence;
  result.gpu_textures = title.mem.gpu_textures;
  const XmaVoices::Stats& xma_stats = title.voices.stats();
  result.xma_frames = xma_stats.frames, result.xma_short_reads = xma_stats.short_reads, result.xma_refills = xma_stats.refills;
  result.xma_kick_ms = double(xma_stats.kick_ns) / double(std::max<uint64_t>(1, xma_stats.frames)) / 1e6;
  result.xma_mix_ms = double(xma_stats.mix_ns) / double(std::max<uint64_t>(1, xma_stats.frames)) / 1e6;
  auto ms_between = [](std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b) {
    return a.time_since_epoch().count() && b > a ? std::chrono::duration<double, std::milli>(b - a).count() : 0.0;
  };
  result.setup_ms = ms_between(title.started, title.first_frame);
  result.warmup_ms = ms_between(title.first_frame, title.measured);
  result.audio_callback_ms = title.audio_callback_ns / double(std::max<uint64_t>(1, title.audio_frames.load())) / 1e6;
  if (title.query_frames) {
    result.queries_read = double(title.queries_read) / double(title.query_frames);
    result.queries_next_frame = double(title.queries_answered_next_frame) / double(title.query_frames);
    result.query_samples = double(title.query_samples) / double(title.query_frames);
    result.query_polls = double(title.query_polls) / double(title.query_frames);
  }
  result.write_faults = space.write_faults();
  result.layer_writes = space.layer_writes();
  sys::SetGuestWriteHook(nullptr, nullptr);
  const double frames = std::max(1u, result.frames);
  result.main_ms = title.main_ns / frames / 1e6;
  result.render_ms = title.render_ns / frames / 1e6;
  result.kernel_calls = double(title.calls.load()) / frames;
  g_title = nullptr;
  return true;
}

}  // namespace any360::bench
