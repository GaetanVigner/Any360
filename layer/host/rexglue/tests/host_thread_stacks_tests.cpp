// Thread stacks (any360/host/thread_stacks.h) on threads the unwinder cannot fully read, and the names when another
// module of the process already holds dbghelp's session.
#include <cstdio>
#include <string>

#include "any360/host/thread_stacks.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// clang-format off
#include <dbghelp.h>
// clang-format on

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    ++g_failures;
    std::printf("FAILED: %s\n", what);
  }
}

__declspec(noinline) int LargeFrame(int n) {
  volatile char big[0x10000];
  big[n & 0xFFFF] = char(n);
  return big[(n + 1) & 0xFFFF];
}

DWORD WINAPI Idle(void*) { return 0; }

// A thread stopped past LargeFrame's prologue with its stack pointer at the end of what is committed: unwinding that
// frame reads the return address 64 KB further on, in reserved memory.
void UnreadableFrame() {
  DWORD64 image_base = 0;
  const auto start = reinterpret_cast<DWORD64>(&LargeFrame);
  PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(start, &image_base, nullptr);
  Check(entry != nullptr, "LargeFrame has unwind data");
  if (!entry) return;
  const auto* info = reinterpret_cast<const unsigned char*>(image_base + entry->UnwindData);
  constexpr size_t kReserved = 0x40000, kCommitted = 0x1000;
  auto* stack = static_cast<char*>(VirtualAlloc(nullptr, kReserved, MEM_RESERVE, PAGE_NOACCESS));
  VirtualAlloc(stack, kCommitted, MEM_COMMIT, PAGE_READWRITE);
  HANDLE thread = CreateThread(nullptr, 0, &Idle, nullptr, CREATE_SUSPENDED, nullptr);
  CONTEXT context{};
  context.ContextFlags = CONTEXT_CONTROL;
  GetThreadContext(thread, &context);
  context.Rip = image_base + entry->BeginAddress + info[1];
  context.Rsp = reinterpret_cast<DWORD64>(stack) + kCommitted - 64;
  Check(SetThreadContext(thread, &context) != FALSE, "the thread's context set");
  std::printf("host_thread_stacks_tests: stopped at LargeFrame+0x%X, stack pointer 0x%llX\n", unsigned(info[1]),
              static_cast<unsigned long long>(context.Rsp));
  any360::host::diagnostics::ThreadHandle handle(GetThreadId(thread));
  any360::host::diagnostics::ThreadStack captured;
  const bool read = handle.Capture(captured);
  Check(read && captured.count == 1 && captured.frames[0] == context.Rip, "the frame it is in, and no further");
  Check(SuspendThread(thread) == 1, "the thread left suspended once, as it was");
  std::printf("host_thread_stacks_tests: unreadable frame: %zu frame(s), at LargeFrame+0x%llX\n", captured.count,
              static_cast<unsigned long long>(captured.count ? captured.frames[0] - start : 0));
  TerminateThread(thread, 0);
  WaitForSingleObject(thread, INFINITE);
  CloseHandle(thread);
  VirtualFree(stack, 0, MEM_RELEASE);
}

void NamesBesideAnotherSession() {
  Check(SymInitializeW(GetCurrentProcess(), nullptr, TRUE) != FALSE, "another dbghelp session on the process");
  SymRefreshModuleList(GetCurrentProcess());
  const std::string name = any360::host::diagnostics::Describe(reinterpret_cast<uint64_t>(&LargeFrame) + 4);
  Check(name.find("LargeFrame") != std::string::npos, "a function named beside another dbghelp session");
  std::printf("host_thread_stacks_tests: named beside another session: %s\n", name.c_str());
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  NamesBesideAnotherSession();
  UnreadableFrame();
  std::printf("host_thread_stacks_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
#else
int main() { return 0; }
#endif
