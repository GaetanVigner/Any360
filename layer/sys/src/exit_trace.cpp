#include "any360/sys/exit_trace.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <mutex>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <execinfo.h>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace any360::sys {

namespace {

std::mutex g_mutex;
ExitTraceOptions g_options;
std::string g_cause;
int64_t g_code = 0;
bool g_has_cause = false, g_last_written = false;
std::atomic<bool> g_installed{false};
std::terminate_handler g_previous_terminate = nullptr;

void WriteDurably(const std::string& line) {
  if (g_options.path.empty()) return;
#if defined(_WIN32)
  HANDLE file = CreateFileA(g_options.path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(file, line.data(), DWORD(line.size()), &written, nullptr);
  FlushFileBuffers(file);
  CloseHandle(file);
#else
  const int fd = open(g_options.path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (fd < 0) return;
  ssize_t ignored = write(fd, line.data(), line.size());
  (void)ignored;
  fsync(fd);
  close(fd);
#endif
}

std::string Stamp() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t t = std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
#if defined(_WIN32)
  localtime_s(&tm, &t);
  const unsigned long pid = GetCurrentProcessId(), tid = GetCurrentThreadId();
#else
  localtime_r(&t, &tm);
  const unsigned long pid = (unsigned long)getpid(), tid = 0;
#endif
  const int ms = int(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
  char text[96];
  std::snprintf(text, sizeof text, "%04d-%02d-%02d %02d:%02d:%02d.%03d pid %lu thread %lu", tm.tm_year + 1900,
                tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, ms, pid, tid);
  return text;
}

void Emit(const std::string& text) {
  WriteDurably("[" + Stamp() + "] " + text + "\n");
  if (g_options.log) g_options.log(text);
}

// Records the first cause; the line is written for every distinct one.
void Record(const std::string& cause, int64_t code, int skip) {
  std::lock_guard lock(g_mutex);
  if (g_has_cause && g_code == code && cause.rfind("ExitProcess", 0) == 0) return;  // the end of an exit already noted
  if (!g_has_cause) {
    g_cause = cause;
    g_code = code;
    g_has_cause = true;
  }
  char code_text[48];
  std::snprintf(code_text, sizeof code_text, "%lld (0x%llX)", (long long)code, (unsigned long long)code);
  Emit("exit: " + cause + ", code " + code_text + "; stack " + ShortStack(skip + 1, 12));
}

void LastLine() {
  std::lock_guard lock(g_mutex);
  if (g_last_written) return;
  g_last_written = true;
  if (g_has_cause) {
    char code_text[48];
    std::snprintf(code_text, sizeof code_text, "%lld (0x%llX)", (long long)g_code, (unsigned long long)g_code);
    Emit("exit: last line, " + g_cause + ", code " + code_text);
  } else {
    Emit("exit: last line, returned from main or exit not seen (code unknown)");
  }
}

[[noreturn]] void OnTerminate() {
  std::string what = "std::terminate";
  if (const std::exception_ptr current = std::current_exception()) {
    try {
      std::rethrow_exception(current);
    } catch (const std::exception& e) {
      what += " (uncaught " + std::string(e.what()) + ")";
    } catch (...) {
      what += " (uncaught exception of unknown type)";
    }
  }
  Record(what, 3, 1);
  if (g_previous_terminate) g_previous_terminate();
  std::abort();
}

void OnAbort(int) {
  Record("abort (SIGABRT)", 3, 1);
  LastLine();
  std::signal(SIGABRT, SIG_DFL);
}

#if defined(_WIN32)
using ExitProcessFn = void(WINAPI*)(UINT);
using TerminateProcessFn = BOOL(WINAPI*)(HANDLE, UINT);
using ExitFn = void(__cdecl*)(int);

ExitProcessFn g_exit_process = nullptr;
TerminateProcessFn g_terminate_process = nullptr;
ExitFn g_exit = nullptr, g_underscore_exit = nullptr, g_capital_exit = nullptr, g_quick_exit = nullptr;

void WINAPI HookExitProcess(UINT code) {
  Record("ExitProcess", code, 1);
  LastLine();
  g_exit_process(code);
}

BOOL WINAPI HookTerminateProcess(HANDLE process, UINT code) {
  if (process == GetCurrentProcess() || GetProcessId(process) == GetCurrentProcessId()) {
    Record("TerminateProcess of this process", code, 1);
    LastLine();
  }
  return g_terminate_process(process, code);
}

void __cdecl HookExit(int code) {
  Record("exit", code, 1);
  g_exit(code);
}
void __cdecl HookUnderscoreExit(int code) {
  Record("_exit", code, 1);
  LastLine();
  g_underscore_exit(code);
}
void __cdecl HookCapitalExit(int code) {
  Record("_Exit", code, 1);
  LastLine();
  g_capital_exit(code);
}
void __cdecl HookQuickExit(int code) {
  Record("quick_exit", code, 1);
  g_quick_exit(code);
}

struct Swap {
  void* original;
  void* hook;
};

Swap g_swaps[7] = {};
HMODULE g_kernel32 = nullptr, g_kernelbase = nullptr;
LPTOP_LEVEL_EXCEPTION_FILTER g_previous_filter = nullptr;

void PatchModule(HMODULE module, const Swap* swaps, size_t count) {
  auto* base = reinterpret_cast<uint8_t*>(module);
  auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress) return;
  for (auto* desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name; ++desc) {
    for (auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk); thunk->u1.Function; ++thunk) {
      for (size_t i = 0; i < count; ++i) {
        if (!swaps[i].original || reinterpret_cast<void*>(thunk->u1.Function) != swaps[i].original) continue;
        DWORD old = 0;
        if (VirtualProtect(&thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) {
          thunk->u1.Function = reinterpret_cast<ULONG_PTR>(swaps[i].hook);
          VirtualProtect(&thunk->u1.Function, sizeof(void*), old, &old);
        }
      }
    }
  }
}

struct DllLoaded {
  ULONG flags;
  const void* full_name;
  const void* base_name;
  void* base;
  ULONG size;
};
using DllNotification = void(CALLBACK*)(ULONG reason, const DllLoaded* data, void* context);
using RegisterDllNotification = LONG(NTAPI*)(ULONG flags, DllNotification callback, void* context, void** cookie);

void CALLBACK OnDllLoaded(ULONG reason, const DllLoaded* data, void*) {
  constexpr ULONG kLoaded = 1;
  if (reason != kLoaded || !data || !data->base) return;
  const auto module = static_cast<HMODULE>(data->base);
  if (module == g_kernel32 || module == g_kernelbase) return;
  PatchModule(module, g_swaps, sizeof g_swaps / sizeof g_swaps[0]);
}

LONG WINAPI OnUnhandled(EXCEPTION_POINTERS* info) {
  constexpr DWORD kCppException = 0xE06D7363;
  const EXCEPTION_RECORD* record = info ? info->ExceptionRecord : nullptr;
  if (record && record->ExceptionCode != kCppException) {
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(record->ExceptionAddress), &module) && module) {
      GetModuleFileNameA(module, name, sizeof name);
    }
    const char* leaf = std::strrchr(name, '\\');
    char cause[MAX_PATH + 96];
    std::snprintf(cause, sizeof cause, "unhandled exception 0x%08lX at %s+0x%llX", record->ExceptionCode,
                  leaf ? leaf + 1 : name, (unsigned long long)(uintptr_t(record->ExceptionAddress) - uintptr_t(module)));
    Record(cause, int64_t(record->ExceptionCode), 1);
    LastLine();
  }
  return g_previous_filter ? g_previous_filter(info) : EXCEPTION_CONTINUE_SEARCH;
}

void PatchImports() {
  HMODULE kernel32 = GetModuleHandleA("kernel32.dll"), kernelbase = GetModuleHandleA("kernelbase.dll");
  g_kernel32 = kernel32;
  g_kernelbase = kernelbase;
  HMODULE ucrt = GetModuleHandleA("ucrtbase.dll");
  g_exit_process = reinterpret_cast<ExitProcessFn>(GetProcAddress(kernel32, "ExitProcess"));
  g_terminate_process = reinterpret_cast<TerminateProcessFn>(GetProcAddress(kernel32, "TerminateProcess"));
  void* terminate_base = kernelbase ? reinterpret_cast<void*>(GetProcAddress(kernelbase, "TerminateProcess")) : nullptr;
  if (ucrt) {
    g_exit = reinterpret_cast<ExitFn>(GetProcAddress(ucrt, "exit"));
    g_underscore_exit = reinterpret_cast<ExitFn>(GetProcAddress(ucrt, "_exit"));
    g_capital_exit = reinterpret_cast<ExitFn>(GetProcAddress(ucrt, "_Exit"));
    g_quick_exit = reinterpret_cast<ExitFn>(GetProcAddress(ucrt, "quick_exit"));
  }
  if (terminate_base && !g_terminate_process) g_terminate_process = reinterpret_cast<TerminateProcessFn>(terminate_base);
  const Swap swaps[] = {
      {reinterpret_cast<void*>(g_exit_process), reinterpret_cast<void*>(&HookExitProcess)},
      {reinterpret_cast<void*>(g_terminate_process), reinterpret_cast<void*>(&HookTerminateProcess)},
      {terminate_base, reinterpret_cast<void*>(&HookTerminateProcess)},
      {reinterpret_cast<void*>(g_exit), reinterpret_cast<void*>(&HookExit)},
      {reinterpret_cast<void*>(g_underscore_exit), reinterpret_cast<void*>(&HookUnderscoreExit)},
      {reinterpret_cast<void*>(g_capital_exit), reinterpret_cast<void*>(&HookCapitalExit)},
      {reinterpret_cast<void*>(g_quick_exit), reinterpret_cast<void*>(&HookQuickExit)},
  };
  std::copy(std::begin(swaps), std::end(swaps), g_swaps);
  if (HMODULE ntdll = GetModuleHandleA("ntdll.dll")) {
    auto reg = reinterpret_cast<RegisterDllNotification>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "LdrRegisterDllNotification")));
    void* cookie = nullptr;
    if (reg) reg(0, &OnDllLoaded, nullptr, &cookie);
  }
  HMODULE modules[1024];
  DWORD needed = 0;
  if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof modules, &needed)) return;
  const size_t n = std::min<size_t>(needed / sizeof(HMODULE), 1024);
  for (size_t i = 0; i < n; ++i) {
    if (modules[i] == kernel32 || modules[i] == kernelbase) continue;
    PatchModule(modules[i], g_swaps, sizeof g_swaps / sizeof g_swaps[0]);
  }
}
#endif

}  // namespace

std::string ShortStack(int skip, int frames) {
  std::string out;
#if defined(_WIN32)
  void* addresses[64];
  const USHORT got = CaptureStackBackTrace(DWORD(skip + 1), DWORD(std::min(frames, 64)), addresses, nullptr);
  for (USHORT i = 0; i < got; ++i) {
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(addresses[i]), &module) && module) {
      GetModuleFileNameA(module, name, sizeof name);
    }
    const char* leaf = std::strrchr(name, '\\');
    char frame[MAX_PATH + 32];
    std::snprintf(frame, sizeof frame, "%s%s+0x%llX", out.empty() ? "" : " < ", leaf ? leaf + 1 : name,
                  (unsigned long long)(uintptr_t(addresses[i]) - uintptr_t(module)));
    out += frame;
  }
#else
  void* addresses[64];
  const int got = backtrace(addresses, std::min(frames + skip + 1, 64));
  for (int i = skip + 1; i < got; ++i) {
    char frame[32];
    std::snprintf(frame, sizeof frame, "%s%p", out.empty() ? "" : " < ", addresses[i]);
    out += frame;
  }
#endif
  return out.empty() ? "(none)" : out;
}

void InstallExitTrace(ExitTraceOptions options) {
  {
    std::lock_guard lock(g_mutex);
    g_options = std::move(options);
  }
  if (g_installed.exchange(true)) return;
  std::atexit(&LastLine);
  std::at_quick_exit(&LastLine);
  g_previous_terminate = std::set_terminate(&OnTerminate);
  std::signal(SIGABRT, &OnAbort);
#if defined(_WIN32)
  PatchImports();
  g_previous_filter = SetUnhandledExceptionFilter(&OnUnhandled);
#endif
}

void NoteExit(const std::string& cause, int64_t code) { Record(cause, code, 1); }

void NoteGpuFailure(const std::string& what) {
  std::lock_guard lock(g_mutex);
  Emit("GPU failure: " + what + "; stack " + ShortStack(1, 12));
}

}  // namespace any360::sys
