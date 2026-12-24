// An unhandled exception's report in the title's log (code, address, module and offset of each frame), for titles that
// have no crash reporter of their own: installed with the system binding, chained to the filter it replaces. After
// the thread that crashed, where every other thread of the process is: a title's crash is often one thread reading
// what another has not made yet, or has just taken away, and the other one is then the half of it that the crashing
// thread's frames do not show. tools/crash_names.ps1 gives the names of a report's addresses.
#include <rex/exception_handler.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/thread_state.h>
#include <spdlog/spdlog.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "any360/host/guest_fault.h"
#include "any360/sys/guest.h"
#include "any360/sys/scheduler.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#else
#include <signal.h>
#endif

namespace any360::host::rexglue {

#if defined(_WIN32)
namespace {

LPTOP_LEVEL_EXCEPTION_FILTER g_previous = nullptr;

std::string Where(const void* address) {
  HMODULE module = nullptr;
  char name[MAX_PATH] = "?";
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<LPCSTR>(address), &module) && module) {
    GetModuleFileNameA(module, name, sizeof name);
  }
  const char* base = std::strrchr(name, '\\');
  char text[MAX_PATH + 48];
  std::snprintf(text, sizeof text, "%016llX %s+0x%llX", static_cast<unsigned long long>(uintptr_t(address)),
                base ? base + 1 : name,
                static_cast<unsigned long long>(uintptr_t(address) - uintptr_t(module)));
  return text;
}

// "module+0xoffset", the short form of Where.
std::string Short(const void* address) {
  const std::string where = Where(address);
  const size_t space = where.find(' ');
  return space == std::string::npos ? where : where.substr(space + 1);
}

#if defined(_M_X64)
// Where each other thread is, one line a thread. A thread is stopped only while its frames are read into an array
// on this stack: nothing is allocated or logged meanwhile, since the stopped thread may hold the heap's lock or
// the log's.
void OtherThreads() {
  const DWORD self = GetCurrentThreadId(), process = GetCurrentProcessId();
  const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return;
  THREADENTRY32 entry{};
  entry.dwSize = sizeof entry;
  uint32_t threads = 0;
  for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
    if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self) continue;
    const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
    if (!thread) continue;
    constexpr int kFrames = 20;
    DWORD64 frames[kFrames];
    int count = 0;
    if (SuspendThread(thread) != DWORD(-1)) {
      CONTEXT context{};
      context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
      if (GetThreadContext(thread, &context)) {
        while (count < kFrames && context.Rip) {
          frames[count++] = context.Rip;
          DWORD64 image = 0;
          const PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &image, nullptr);
          if (function) {
            void* handler_data = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, context.Rip, function, &context, &handler_data, &establisher, nullptr);
          } else {
            // A leaf function, or code with no unwind data: the return address is at the stack pointer, if that
            // is memory at all.
            MEMORY_BASIC_INFORMATION memory{};
            if (!VirtualQuery(reinterpret_cast<void*>(context.Rsp), &memory, sizeof memory) || memory.State != MEM_COMMIT ||
                (memory.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
              break;
            }
            context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
            context.Rsp += 8;
          }
        }
      }
      ResumeThread(thread);
    }
    CloseHandle(thread);
    std::string line;
    for (int i = 0; i < count; ++i) line += (i ? " < " : "") + Short(reinterpret_cast<void*>(frames[i]));
    REXLOG_ERROR("Any360 crash report: thread {}: {}", entry.th32ThreadID, line);
    ++threads;
  }
  CloseHandle(snapshot);
  REXLOG_ERROR("Any360 crash report: {} other threads", threads);
}
#else
void OtherThreads() {}
#endif

LONG WINAPI Report(EXCEPTION_POINTERS* info) {
  const EXCEPTION_RECORD* record = info->ExceptionRecord;
  REXLOG_ERROR("Any360 crash report: exception {:08X} at {} on thread {}", record->ExceptionCode, Where(record->ExceptionAddress),
               GetCurrentThreadId());
  if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2) {
    REXLOG_ERROR("Any360 crash report: {} of {:016X}", record->ExceptionInformation[0] ? "write" : "read",
                 record->ExceptionInformation[1]);
  }
  void* frames[48];
  const USHORT count = RtlCaptureStackBackTrace(0, 48, frames, nullptr);
  for (USHORT i = 0; i < count; ++i) REXLOG_ERROR("Any360 crash report:   #{:02} {}", i, Where(frames[i]));
  // The crashing thread's report is on disk before the other threads are touched.
  spdlog::apply_all([](const std::shared_ptr<spdlog::logger>& logger) { logger->flush(); });
  static bool others_done = false;  // once: a second crash while the first is reported adds nothing
  if (!others_done) {
    others_done = true;
    OtherThreads();
    spdlog::apply_all([](const std::shared_ptr<spdlog::logger>& logger) { logger->flush(); });
  }
  return g_previous ? g_previous(info) : EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

void InstallCrashReport() {
  static bool installed = false;
  if (installed) return;
  installed = true;
  g_previous = SetUnhandledExceptionFilter(&Report);
}
#else
void InstallCrashReport() {}
#endif

namespace {

uintptr_t g_guest_base = 0;
const PPCContext* (*g_current_dispatch)(uint32_t& entry) = nullptr;

bool ReportGuestFault(rex::arch::Exception* ex, void*) {
  if (ex->code() != rex::arch::Exception::Code::kAccessViolation) return false;
  const uint64_t host = ex->fault_address();
  if (!g_guest_base || host < g_guest_base || host - g_guest_base >= (uint64_t(1) << 32)) return false;
  if (diagnostics::TakeFirstGuestFault()) {
    diagnostics::GuestFault fault;
    fault.write = ex->access_violation_operation() == rex::arch::Exception::AccessViolationOperation::kWrite;
    fault.address = uint32_t(host - g_guest_base);
    fault.host_pc = uintptr_t(ex->pc());
    fault.host_where = diagnostics::HostWhere(fault.host_pc);
    const sys::Guest g{reinterpret_cast<uint8_t*>(g_guest_base)};
    sys::Scheduler::ThreadInfo info;
    const PPCContext* ctx = g_current_dispatch ? g_current_dispatch(fault.entry) : nullptr;
    // A thread of the runtime runs guest code on its own context; an any360::sys thread's is only the dispatch's.
    if (!ctx && !sys::Threads().CurrentThreadInfo(g, info)) {
      if (const rex::runtime::ThreadState* state = rex::runtime::ThreadState::Get()) ctx = state->context();
    }
    if (ctx) {
      fault.registers = true;
      const PPCRegister* const gpr[32] = {&ctx->r0,  &ctx->r1,  &ctx->r2,  &ctx->r3,  &ctx->r4,  &ctx->r5,  &ctx->r6,  &ctx->r7,
                                          &ctx->r8,  &ctx->r9,  &ctx->r10, &ctx->r11, &ctx->r12, &ctx->r13, &ctx->r14, &ctx->r15,
                                          &ctx->r16, &ctx->r17, &ctx->r18, &ctx->r19, &ctx->r20, &ctx->r21, &ctx->r22, &ctx->r23,
                                          &ctx->r24, &ctx->r25, &ctx->r26, &ctx->r27, &ctx->r28, &ctx->r29, &ctx->r30, &ctx->r31};
      for (int r = 0; r < 32; ++r) fault.gpr[r] = gpr[r]->u64;
      fault.lr = uint32_t(ctx->lr);
      fault.ctr = ctx->ctr.u32;
    }
    fault.thread = sys::Threads().DescribeCurrentThread(g);
#if defined(_WIN32)
    fault.outcome = "left to the crash handlers";
#else
    fault.outcome = "the process ends here (the runtime would run the faulting instruction again forever)";
#endif
    for (const std::string& line : diagnostics::GuestFaultLines(fault)) REXLOG_ERROR("{}", line);
    if (const diagnostics::GuestFaultNotes notes = diagnostics::CurrentGuestFaultNotes())
      for (const std::string& line : notes()) REXLOG_ERROR("Any360 guest fault: {}", line);
    spdlog::apply_all([](const std::shared_ptr<spdlog::logger>& logger) { logger->flush(); });
  }
#if !defined(_WIN32)
  // Declined, the instruction runs again: under the default action it ends the process (and leaves a core dump).
  struct sigaction action {};
  action.sa_handler = SIG_DFL;
  sigemptyset(&action.sa_mask);
  sigaction(SIGSEGV, &action, nullptr);
  sigaction(SIGBUS, &action, nullptr);
#endif
  return false;
}

}  // namespace

void InstallGuestFaultReport(uint8_t* base, const PPCContext* (*current_dispatch)(uint32_t& entry)) {
  static bool installed = false;
  g_guest_base = reinterpret_cast<uintptr_t>(base);
  g_current_dispatch = current_dispatch;
  if (installed || !base) return;
  installed = true;
  rex::arch::ExceptionHandler::Install(&ReportGuestFault, nullptr);
}

}  // namespace any360::host::rexglue
